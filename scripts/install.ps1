# Copyright (c) 2026 Itergen Systems Ltd.
# SPDX-License-Identifier: Apache-2.0
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     https://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

<#
.SYNOPSIS
    Installs or uninstalls Rightstamp on Windows (User-scoped or System-wide).
.DESCRIPTION
    Vendor-scoped Windows installer for Rightstamp ('Itergen Systems\Rightstamp').
    Works both directly (.\install.ps1) and piped (irm .../install.ps1 | iex).
#>
[CmdletBinding()]
param(
    [ValidateSet('', 'User', 'System')]
    [string]$Scope = $( if ($env:RIGHTSTAMP_SCOPE) { $env:RIGHTSTAMP_SCOPE } else { '' } ),

    [string]$Version = $( if ($env:RIGHTSTAMP_VERSION) { $env:RIGHTSTAMP_VERSION } else { 'latest' } ),

    [string]$InstallDir = $( if ($env:RIGHTSTAMP_INSTALL_DIR) { $env:RIGHTSTAMP_INSTALL_DIR } else { '' } ),

    [switch]$NoModifyPath,

    [switch]$Uninstall,

    [switch]$Yes
)

$rightstampInstallerBody = {
    [CmdletBinding()]
    param(
        [string]$Scope = '',
        [string]$Version = 'latest',
        [string]$InstallDir = '',
        [switch]$NoModifyPath,
        [switch]$Uninstall,
        [switch]$Yes,
        [switch]$ElevatedWorker,
        [string]$InstallerSource = ''
    )

    Set-StrictMode -Version Latest
    $ErrorActionPreference = 'Stop'

    $Repo = 'itergen-systems/Rightstamp'
    $VendorName = 'Itergen Systems'
    $AppName = 'Rightstamp'
    $MaxPipePayloadBytes = 262144
    $MaxPipeResponseBytes = 65536
    $SystemSid = 'S-1-5-18'
    $AdminsSid = 'S-1-5-32-544'

    function Test-IsAdministrator {
        $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
        $principal = New-Object Security.Principal.WindowsPrincipal($identity)
        return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    }

    function Test-IsReparsePoint {
        param([Parameter(Mandatory)][string]$Path)
        if ([string]::IsNullOrEmpty($Path)) {
            return $false
        }
        try {
            $attrs = [System.IO.File]::GetAttributes($Path)
            return (($attrs -band [System.IO.FileAttributes]::ReparsePoint) -ne 0)
        } catch [System.IO.FileNotFoundException] {
            return $false
        } catch [System.IO.DirectoryNotFoundException] {
            return $false
        } catch {
            return $false
        }
    }

    function New-CryptoHexToken {
        param([int]$ByteCount = 16)
        $bytes = New-Object byte[] $ByteCount
        $rng = [System.Security.Cryptography.RandomNumberGenerator]::Create()
        try {
            $rng.GetBytes($bytes)
        } finally {
            $rng.Dispose()
        }
        return ([BitConverter]::ToString($bytes)).Replace('-', '').ToLowerInvariant()
    }

    function Get-BytesSha256Hex {
        param([Parameter(Mandatory)][byte[]]$Bytes)
        $sha = [System.Security.Cryptography.SHA256]::Create()
        try {
            $hash = $sha.ComputeHash($Bytes)
        } finally {
            $sha.Dispose()
        }
        return ([BitConverter]::ToString($hash)).Replace('-', '').ToLowerInvariant()
    }

    function New-AdminOnlyDirectorySecurity {
        $security = New-Object System.Security.AccessControl.DirectorySecurity
        $security.SetAccessRuleProtection($true, $false)

        $rights = [System.Security.AccessControl.FileSystemRights]::FullControl
        $inheritance = [System.Security.AccessControl.InheritanceFlags]::ContainerInherit -bor
            [System.Security.AccessControl.InheritanceFlags]::ObjectInherit
        $propagation = [System.Security.AccessControl.PropagationFlags]::None
        $allow = [System.Security.AccessControl.AccessControlType]::Allow

        foreach ($sidValue in @($SystemSid, $AdminsSid)) {
            $sid = New-Object System.Security.Principal.SecurityIdentifier($sidValue)
            $rule = New-Object System.Security.AccessControl.FileSystemAccessRule(
                $sid, $rights, $inheritance, $propagation, $allow
            )
            $security.AddAccessRule($rule)
        }
        return $security
    }

    function Assert-AdminOnlyDirectory {
        param([Parameter(Mandatory)][string]$Path)
        if (Test-IsReparsePoint -Path $Path) {
            throw "Staging directory '$Path' must not be a symbolic link or reparse point."
        }
        $acl = Get-Acl -LiteralPath $Path
        if (-not $acl.AreAccessRulesProtected) {
            throw "Staging directory '$Path' does not have a protected DACL."
        }
        $ownerSid = $acl.GetOwner([System.Security.Principal.SecurityIdentifier]).Value
        if ($ownerSid -ne $SystemSid -and $ownerSid -ne $AdminsSid) {
            throw "Staging directory '$Path' has unexpected owner SID '$ownerSid'."
        }
        $rules = $acl.GetAccessRules($true, $true, [System.Security.Principal.SecurityIdentifier])
        foreach ($rule in $rules) {
            $sidVal = $rule.IdentityReference.Value
            if ($sidVal -ne $SystemSid -and $sidVal -ne $AdminsSid) {
                throw "Staging directory '$Path' grants access to unexpected SID '$sidVal'."
            }
        }
    }

    function New-StagingDirectory {
        param([bool]$RequireAdminAcl)

        if ($RequireAdminAcl) {
            $winDir = [Environment]::GetFolderPath([Environment+SpecialFolder]::Windows)
            if ([string]::IsNullOrEmpty($winDir)) {
                $winDir = $env:SystemRoot
            }
            $baseDir = Join-Path $winDir 'Temp'
            if (-not (Test-Path -LiteralPath $baseDir -PathType Container)) {
                throw "Windows system Temp directory does not exist: '$baseDir'."
            }
            if (Test-IsReparsePoint -Path $baseDir) {
                throw "Windows system Temp directory must not be a reparse point: '$baseDir'."
            }

            $dirSecurity = New-AdminOnlyDirectorySecurity
            $aclExtType = 'System.IO.FileSystemAclExtensions' -as [type]
            for ($attempt = 0; $attempt -lt 64; $attempt++) {
                $candidate = Join-Path $baseDir ("rightstamp-install-" + (New-CryptoHexToken))
                if (Test-Path -LiteralPath $candidate) {
                    continue
                }
                try {
                    if ($null -ne $aclExtType) {
                        $null = [System.IO.FileSystemAclExtensions]::CreateDirectory($dirSecurity, $candidate)
                    } else {
                        $null = [System.IO.Directory]::CreateDirectory($candidate, $dirSecurity)
                    }
                } catch [System.IO.IOException] {
                    if (Test-Path -LiteralPath $candidate) {
                        continue
                    }
                    throw
                }
                Assert-AdminOnlyDirectory -Path $candidate
                return $candidate
            }
            throw 'Failed to create unique restricted staging directory after repeated collisions.'
        }

        $userTemp = $env:TEMP
        if ([string]::IsNullOrEmpty($userTemp)) {
            $userTemp = [System.IO.Path]::GetTempPath()
        }
        if (Test-IsReparsePoint -Path $userTemp) {
            throw "Temporary directory must not be a reparse point: '$userTemp'."
        }
        for ($attempt = 0; $attempt -lt 64; $attempt++) {
            $candidate = Join-Path $userTemp ("rightstamp-install-" + (New-CryptoHexToken))
            if (Test-Path -LiteralPath $candidate) {
                continue
            }
            try {
                $null = [System.IO.Directory]::CreateDirectory($candidate)
            } catch [System.IO.IOException] {
                if (Test-Path -LiteralPath $candidate) {
                    continue
                }
                throw
            }
            if (Test-IsReparsePoint -Path $candidate) {
                throw "Created staging directory '$candidate' must not be a reparse point."
            }
            return $candidate
        }
        throw 'Failed to create unique temporary directory after repeated collisions.'
    }

    function Get-WindowsTarget {
        $archStr = ''
        try {
            $archStr = [System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
        } catch {
            $archStr = if ($env:PROCESSOR_ARCHITEW6432) { $env:PROCESSOR_ARCHITEW6432 } else { $env:PROCESSOR_ARCHITECTURE }
        }

        switch -Regex ($archStr) {
            '^(X64|AMD64)$' { return 'windows-x86_64' }
            '^ARM64$'       { return 'windows-arm64' }
            default         { throw "Unsupported Windows CPU architecture '$archStr'." }
        }
    }

    function Get-VendorPaths {
        param([Parameter(Mandatory)][string]$TargetScope)

        if ($TargetScope -ieq 'System') {
            $root = [Environment]::GetFolderPath([Environment+SpecialFolder]::ProgramFiles)
            if ([string]::IsNullOrEmpty($root)) {
                $root = $env:ProgramFiles
            }
            $base = Join-Path $root $VendorName
        } else {
            $localApp = [Environment]::GetFolderPath([Environment+SpecialFolder]::LocalApplicationData)
            if ([string]::IsNullOrEmpty($localApp)) {
                $localApp = $env:LOCALAPPDATA
            }
            $base = Join-Path (Join-Path $localApp 'Programs') $VendorName
        }
        $appDir = Join-Path $base $AppName
        $binDir = Join-Path $appDir 'bin'
        return @{
            VendorDir = $base
            AppDir    = $appDir
            BinDir    = $binDir
            ExePath   = (Join-Path $binDir 'rightstamp.exe')
        }
    }

    function Select-InstallScopeInteractive {
        param([bool]$IsUninstall)

        $actionWord = if ($IsUninstall) { 'Uninstall' } else { 'Install' }
        $userPaths = Get-VendorPaths -TargetScope 'User'
        $sysPaths = Get-VendorPaths -TargetScope 'System'

        $options = @(
            @{
                Scope = 'User'
                Title = 'User-scoped (Recommended, no admin required)'
                Path  = $userPaths.BinDir
            },
            @{
                Scope = 'System'
                Title = 'System-wide (All users, requires UAC Administrator)'
                Path  = $sysPaths.BinDir
            }
        )

        $canUseTui = $false
        try {
            if ([Environment]::UserInteractive -and -not [Console]::IsInputRedirected -and -not [Console]::IsOutputRedirected) {
                $null = [Console]::CursorTop
                $canUseTui = $true
            }
        } catch {
            $canUseTui = $false
        }

        if ($canUseTui) {
            $selected = 0
            Write-Host ''
            Write-Host "Rightstamp - Choose $actionWord Scope " -ForegroundColor White -NoNewline
            Write-Host '(Up/Down arrows, Enter to confirm, Esc to cancel)' -ForegroundColor DarkGray

            $menuTop = [Console]::CursorTop
            $prevCursorVisible = $true
            try {
                $prevCursorVisible = [Console]::CursorVisible
                [Console]::CursorVisible = $false
            } catch {
            }

            try {
                while ($true) {
                    [Console]::SetCursorPosition(0, $menuTop)
                    $width = [Math]::Max(40, [Console]::WindowWidth - 1)
                    for ($i = 0; $i -lt $options.Count; $i++) {
                        $opt = $options[$i]
                        if ($i -eq $selected) {
                            $line1 = "  > $($opt.Title)"
                            Write-Host ($line1.PadRight($width)) -ForegroundColor Cyan
                        } else {
                            $line1 = "    $($opt.Title)"
                            Write-Host ($line1.PadRight($width)) -ForegroundColor Gray
                        }
                        $line2 = "      $($opt.Path)"
                        Write-Host ($line2.PadRight($width)) -ForegroundColor DarkGray
                    }

                    $keyInfo = [Console]::ReadKey($true)
                    switch ($keyInfo.Key) {
                        'UpArrow'   { $selected = 0 }
                        'DownArrow' { $selected = 1 }
                        'D1'        { $selected = 0 }
                        'NumPad1'   { $selected = 0 }
                        'D2'        { $selected = 1 }
                        'NumPad2'   { $selected = 1 }
                        'Enter'     { Write-Host ''; return $options[$selected].Scope }
                        'Escape'    { Write-Host ''; throw 'Installation cancelled by user.' }
                    }
                }
            } finally {
                try {
                    [Console]::CursorVisible = $prevCursorVisible
                } catch {
                }
            }
        }

        Write-Host ''
        Write-Host "Rightstamp - Choose $actionWord Scope:"
        Write-Host "  [1] $($options[0].Title): $($options[0].Path)"
        Write-Host "  [2] $($options[1].Title): $($options[1].Path)"
        while ($true) {
            $reply = Read-Host 'Select [1/2] (default: 1)'
            if ([string]::IsNullOrWhiteSpace($reply) -or $reply -in @('1', 'u', 'U', 'user', 'User')) {
                return 'User'
            }
            if ($reply -in @('2', 's', 'S', 'system', 'System')) {
                return 'System'
            }
            Write-Host 'Please enter 1 or 2.' -ForegroundColor Yellow
        }
    }

    function Broadcast-EnvironmentChange {
        try {
            if (-not ('RightstampNative.EnvBroadcast' -as [type])) {
                Add-Type -Namespace 'RightstampNative' -Name 'EnvBroadcast' -MemberDefinition @'
                    [System.Runtime.InteropServices.DllImport("user32.dll", SetLastError = true, CharSet = System.Runtime.InteropServices.CharSet.Auto)]
                    public static extern System.IntPtr SendMessageTimeout(
                        System.IntPtr hWnd, uint Msg, System.UIntPtr wParam, string lParam,
                        uint fuFlags, uint uTimeout, out System.UIntPtr lpdwResult);
'@
            }
            $result = [System.UIntPtr]::Zero
            $null = [RightstampNative.EnvBroadcast]::SendMessageTimeout(
                [System.IntPtr]0xffff, 0x001A, [System.UIntPtr]::Zero, 'Environment', 0x0002, 2000, [ref]$result
            )
        } catch {
        }
    }

    function Update-RegistryPath {
        param(
            [Parameter(Mandatory)][ValidateSet('Add', 'Remove')][string]$Action,
            [Parameter(Mandatory)][ValidateSet('User', 'Machine')][string]$Target,
            [Parameter(Mandatory)][string]$Directory
        )

        $normalized = $Directory.TrimEnd('\')
        $current = [Environment]::GetEnvironmentVariable('Path', $Target)
        $entries = @()
        if (-not [string]::IsNullOrEmpty($current)) {
            $entries = @($current -split ';' | Where-Object { -not [string]::IsNullOrWhiteSpace($_) })
        }

        if ($Action -eq 'Add') {
            $alreadyPresent = $entries | Where-Object { $_.TrimEnd('\') -ieq $normalized }
            if (-not $alreadyPresent) {
                $updated = ($entries + $normalized) -join ';'
                [Environment]::SetEnvironmentVariable('Path', $updated, $Target)
                Broadcast-EnvironmentChange
            }
            $sessionEntries = @($env:Path -split ';' | Where-Object { -not [string]::IsNullOrWhiteSpace($_) })
            if (-not ($sessionEntries | Where-Object { $_.TrimEnd('\') -ieq $normalized })) {
                $env:Path = "$normalized;$env:Path"
            }
        } else {
            $remaining = @($entries | Where-Object { $_.TrimEnd('\') -ine $normalized })
            if ($remaining.Count -ne $entries.Count) {
                [Environment]::SetEnvironmentVariable('Path', ($remaining -join ';'), $Target)
                Broadcast-EnvironmentChange
            }
            $sessionRemaining = @($env:Path -split ';' | Where-Object { $_.TrimEnd('\') -ine $normalized })
            $env:Path = ($sessionRemaining -join ';')
        }
    }

    function Resolve-ReleaseVersion {
        param([Parameter(Mandatory)][string]$Requested)

        $clean = $Requested.Trim()
        if ($clean.StartsWith('v')) {
            $clean = $clean.Substring(1)
        }
        if ($clean -ine 'latest') {
            if ($clean -notmatch '^[0-9]+\.[0-9]+\.[0-9]+(-rc\.[0-9]+)?$') {
                throw "Invalid Rightstamp version '$Requested' (expected 'X.Y.Z', 'X.Y.Z-rc.N', or 'latest')."
            }
            return $clean
        }

        $headers = @{ 'User-Agent' = 'Rightstamp-Installer' }
        $token = if ($env:GITHUB_TOKEN) { $env:GITHUB_TOKEN } elseif ($env:GH_TOKEN) { $env:GH_TOKEN } else { '' }
        if ($token) {
            $headers['Authorization'] = "Bearer $token"
        }

        $resp = Invoke-RestMethod -Uri "https://api.github.com/repos/$Repo/releases/latest" -Headers $headers
        $tag = [string]$resp.tag_name
        if ($tag.StartsWith('v')) {
            $tag = $tag.Substring(1)
        }
        if ($tag -notmatch '^[0-9]+\.[0-9]+\.[0-9]+(-rc\.[0-9]+)?$') {
            throw "Could not resolve a valid latest SemVer release tag from GitHub (got '$($resp.tag_name)')."
        }
        return $tag
    }

    function Build-ElevatedBootstrapCommand {
        param(
            [Parameter(Mandatory)][string]$PipeName,
            [Parameter(Mandatory)][string]$ExpectedSha256
        )

        if ($PipeName -notmatch '^rightstamp-elev-[0-9a-f]{32}$') {
            throw "Invalid named pipe identifier '$PipeName'."
        }
        if ($ExpectedSha256 -notmatch '^[0-9a-f]{64}$') {
            throw "Invalid SHA-256 digest '$ExpectedSha256'."
        }

        $parts = @(
            '$ErrorActionPreference=''Stop'';',
            '$p=$null;',
            'function Send-R([System.IO.Pipes.NamedPipeClientStream]$pipe,[hashtable]$obj){',
            '$jb=[System.Text.Encoding]::UTF8.GetBytes(($obj|ConvertTo-Json -Depth 4 -Compress));',
            '$lb=[BitConverter]::GetBytes([int]$jb.Length);',
            '$pipe.Write($lb,0,4);$pipe.Write($jb,0,$jb.Length);$pipe.Flush();',
            'try{$pipe.WaitForPipeDrain()}catch{}};',
            'function Read-Exact([System.IO.Pipes.NamedPipeClientStream]$pipe,[int]$n){',
            '$b=New-Object byte[] $n;$o=0;',
            'while($o -lt $n){$g=$pipe.Read($b,$o,$n-$o);if($g -le 0){throw ''Pipe closed unexpectedly.''};$o+=$g};',
            'return ,$b};',
            'try{',
            "`$p=New-Object System.IO.Pipes.NamedPipeClientStream('.','$PipeName',[System.IO.Pipes.PipeDirection]::InOut,[System.IO.Pipes.PipeOptions]::None,[System.Security.Principal.TokenImpersonationLevel]::Identification);",
            '$p.Connect(15000);',
            '$lb=Read-Exact $p 4;$len=[BitConverter]::ToInt32($lb,0);',
            "if(`$len -le 0 -or `$len -gt $MaxPipePayloadBytes){throw 'Invalid payload length received from pipe.'};",
            '$pb=Read-Exact $p $len;',
            '$s=[System.Security.Cryptography.SHA256]::Create();',
            'try{$h=([BitConverter]::ToString($s.ComputeHash($pb))).Replace(''-'','''').ToLowerInvariant()}finally{$s.Dispose()};',
            "if(`$h -ne '$ExpectedSha256'){throw 'SHA-256 mismatch for elevated installer payload.'};",
            '$e=[System.Text.Encoding]::UTF8.GetString($pb)|ConvertFrom-Json;',
            '$sb=[scriptblock]::Create([string]$e.Script);',
            '$res=& $sb -Scope ([string]$e.Scope) -Version ([string]$e.Version) -InstallDir ([string]$e.InstallDir) -NoModifyPath:([bool]$e.NoModifyPath) -Uninstall:([bool]$e.Uninstall) -Yes:([bool]$e.Yes) -ElevatedWorker;',
            '$ro=if($res -is [array]){$res[-1]}else{$res};',
            'if($null -eq $ro -or -not ($ro -is [hashtable])){$ro=@{Success=$false;Messages=@();Error=''Elevated worker returned an invalid status object.''}};',
            'Send-R $p $ro;',
            'if($ro.Success){exit 0}else{exit 1}',
            '}catch{',
            'if($null -ne $p -and $p.IsConnected){',
            'try{Send-R $p @{Success=$false;Messages=@();Error=$_.Exception.Message}}catch{}};',
            'exit 1',
            '}finally{if($null -ne $p){$p.Dispose()}}'
        )
        return ($parts -join ' ')
    }

    function Wait-AsyncTaskWithProcess {
        param(
            [Parameter(Mandatory)][System.Threading.Tasks.Task]$Task,
            [Parameter(Mandatory)][System.Diagnostics.Process]$Process,
            [Parameter(Mandatory)][int]$TimeoutMs,
            [bool]$AllowPostExitDrain = $false
        )

        $elapsed = 0
        $postExitElapsed = 0
        while (-not $Task.IsCompleted) {
            if ($Task.Wait(100)) {
                break
            }
            $elapsed += 100
            if ($Process.HasExited) {
                if (-not $AllowPostExitDrain) {
                    return $false
                }
                $postExitElapsed += 100
                if ($postExitElapsed -ge 500) {
                    return $false
                }
            }
            if ($elapsed -ge $TimeoutMs) {
                return $false
            }
        }
        return ($Task.Status -eq [System.Threading.Tasks.TaskStatus]::RanToCompletion)
    }

    function Read-PipeExactAsync {
        param(
            [Parameter(Mandatory)][System.IO.Pipes.NamedPipeServerStream]$Pipe,
            [Parameter(Mandatory)][int]$Count,
            [Parameter(Mandatory)][System.Diagnostics.Process]$Process,
            [Parameter(Mandatory)][int]$TimeoutMs,
            [Parameter(Mandatory)][System.Threading.CancellationToken]$CancelToken,
            [bool]$AllowPostExitDrain = $false
        )

        $buffer = New-Object byte[] $Count
        $offset = 0
        $sw = [System.Diagnostics.Stopwatch]::StartNew()
        while ($offset -lt $Count) {
            $remaining = $TimeoutMs - [int]$sw.ElapsedMilliseconds
            if ($remaining -le 0) {
                return $null
            }
            $readTask = $Pipe.ReadAsync($buffer, $offset, $Count - $offset, $CancelToken)
            if (-not (Wait-AsyncTaskWithProcess -Task $readTask -Process $Process -TimeoutMs $remaining -AllowPostExitDrain $AllowPostExitDrain)) {
                return $null
            }
            $got = $readTask.Result
            if ($got -le 0) {
                return $null
            }
            $offset += $got
        }
        return ,$buffer
    }

    function Invoke-NamedPipeElevatedTransfer {
        param(
            [Parameter(Mandatory)][string]$PsExe,
            [Parameter(Mandatory)][hashtable]$PayloadObj,
            [bool]$UseRunAs = $true
        )

        $payloadJson = $PayloadObj | ConvertTo-Json -Depth 4 -Compress
        $payloadBytes = [System.Text.Encoding]::UTF8.GetBytes($payloadJson)
        if ($payloadBytes.Length -le 0 -or $payloadBytes.Length -gt $MaxPipePayloadBytes) {
            throw "Elevated installer payload size ($($payloadBytes.Length) bytes) exceeds allowed limit ($MaxPipePayloadBytes bytes)."
        }

        $expectedSha = Get-BytesSha256Hex -Bytes $payloadBytes
        $pipeName = 'rightstamp-elev-' + (New-CryptoHexToken)
        $bootstrapCmd = Build-ElevatedBootstrapCommand -PipeName $pipeName -ExpectedSha256 $expectedSha

        $pipeServer = New-Object System.IO.Pipes.NamedPipeServerStream(
            $pipeName,
            [System.IO.Pipes.PipeDirection]::InOut,
            1,
            [System.IO.Pipes.PipeTransmissionMode]::Byte,
            [System.IO.Pipes.PipeOptions]::Asynchronous
        )
        $cts = New-Object System.Threading.CancellationTokenSource
        $proc = $null
        $parsedStatus = $null

        try {
            $connectTask = $pipeServer.WaitForConnectionAsync($cts.Token)

            $startArgs = @{
                FilePath     = $PsExe
                ArgumentList = @('-NoProfile', '-NonInteractive', '-Command', "`"$bootstrapCmd`"")
                WindowStyle  = 'Hidden'
                PassThru     = $true
            }
            if ($UseRunAs) {
                $startArgs['Verb'] = 'RunAs'
            }

            $proc = Start-Process @startArgs

            if (-not (Wait-AsyncTaskWithProcess -Task $connectTask -Process $proc -TimeoutMs 30000 -AllowPostExitDrain $false)) {
                $cts.Cancel()
                $null = $proc.WaitForExit(5000)
                throw 'Elevated installer did not connect to the handoff pipe.'
            }

            $lenBytes = [BitConverter]::GetBytes([int]$payloadBytes.Length)
            $writeLenTask = $pipeServer.WriteAsync($lenBytes, 0, 4, $cts.Token)
            if (-not (Wait-AsyncTaskWithProcess -Task $writeLenTask -Process $proc -TimeoutMs 15000 -AllowPostExitDrain $false)) {
                $cts.Cancel()
                throw 'Timed out sending payload header to elevated installer.'
            }
            $writeBodyTask = $pipeServer.WriteAsync($payloadBytes, 0, $payloadBytes.Length, $cts.Token)
            if (-not (Wait-AsyncTaskWithProcess -Task $writeBodyTask -Process $proc -TimeoutMs 15000 -AllowPostExitDrain $false)) {
                $cts.Cancel()
                throw 'Timed out sending payload to elevated installer.'
            }
            try {
                $pipeServer.Flush()
            } catch {
            }

            $respLenBytes = Read-PipeExactAsync -Pipe $pipeServer -Count 4 -Process $proc -TimeoutMs 300000 -CancelToken $cts.Token -AllowPostExitDrain $true
            if ($null -ne $respLenBytes) {
                $respLen = [BitConverter]::ToInt32($respLenBytes, 0)
                if ($respLen -gt 0 -and $respLen -le $MaxPipeResponseBytes) {
                    $respBytes = Read-PipeExactAsync -Pipe $pipeServer -Count $respLen -Process $proc -TimeoutMs 15000 -CancelToken $cts.Token -AllowPostExitDrain $true
                    if ($null -ne $respBytes) {
                        $respJson = [System.Text.Encoding]::UTF8.GetString($respBytes)
                        $parsedStatus = $respJson | ConvertFrom-Json
                    }
                }
            }

            $cts.Cancel()
            if (-not $proc.WaitForExit(15000)) {
                throw 'Timed out waiting for elevated installer process to exit.'
            }
            $exitCode = if ($null -ne $proc.ExitCode) { [int]$proc.ExitCode } else { 1 }
            return @{
                ExitCode = $exitCode
                Status   = $parsedStatus
            }
        } finally {
            try { $cts.Cancel() } catch {}
            $cts.Dispose()
            $pipeServer.Dispose()
        }
    }

    function Invoke-ElevatedSelf {
        param([string]$ChosenScope)

        if ($ChosenScope -ine 'System') {
            throw "Refusing to elevate for non-System scope '$ChosenScope'."
        }
        if ($InstallDir -match '[\x00\r\n]') {
            throw 'InstallDir must not contain control characters.'
        }
        if ([string]::IsNullOrWhiteSpace($InstallerSource)) {
            throw 'Unable to capture installer source for UAC elevation.'
        }

        $effectiveVersion = if ($Uninstall) { 'latest' } else { Resolve-ReleaseVersion -Requested $Version }
        $psExe = (Get-Process -Id $PID).Path
        if (-not $psExe) {
            $psExe = 'powershell.exe'
        }

        $payload = @{
            Script       = $InstallerSource
            Scope        = 'System'
            Version      = $effectiveVersion
            InstallDir   = $InstallDir
            NoModifyPath = [bool]$NoModifyPath
            Uninstall    = [bool]$Uninstall
            Yes          = $true
        }

        Write-Host 'Requesting Administrator privileges via Windows UAC...' -ForegroundColor Cyan
        $transfer = Invoke-NamedPipeElevatedTransfer -PsExe $psExe -PayloadObj $payload -UseRunAs $true

        if ($null -ne $transfer.Status -and $null -ne $transfer.Status.Messages) {
            foreach ($msg in @($transfer.Status.Messages)) {
                Write-Host ([string]$msg)
            }
        }

        if ($transfer.ExitCode -ne 0 -or $null -eq $transfer.Status -or $transfer.Status.Success -ne $true) {
            if ($null -ne $transfer.Status -and -not [string]::IsNullOrWhiteSpace([string]$transfer.Status.Error)) {
                throw ([string]$transfer.Status.Error)
            }
            throw "Elevated installer exited with code $($transfer.ExitCode)."
        }

        $machinePath = [Environment]::GetEnvironmentVariable('Path', 'Machine')
        $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
        $env:Path = (@($machinePath, $userPath) | Where-Object { $_ }) -join ';'
    }

    function Remove-EmptyDirectoryNoFollow {
        param([string]$Path)
        if ([string]::IsNullOrEmpty($Path) -or (Test-IsReparsePoint -Path $Path)) {
            return
        }
        if (-not (Test-Path -LiteralPath $Path -PathType Container)) {
            return
        }
        $remaining = @(Get-ChildItem -LiteralPath $Path -Force -ErrorAction SilentlyContinue)
        if ($remaining.Count -eq 0) {
            Remove-Item -LiteralPath $Path -Force -ErrorAction SilentlyContinue | Out-Null
        }
    }

    function Remove-RightstampInstallation {
        param([Parameter(Mandatory)][hashtable]$VendorInfo)

        $isCustom = [string]::IsNullOrEmpty($VendorInfo.AppDir)
        if (-not $isCustom -and (Test-IsReparsePoint -Path $VendorInfo.AppDir)) {
            throw "Refusing to uninstall through reparse point '$($VendorInfo.AppDir)'."
        }
        if (-not [string]::IsNullOrEmpty($VendorInfo.BinDir) -and (Test-IsReparsePoint -Path $VendorInfo.BinDir)) {
            throw "Refusing to uninstall through reparse point '$($VendorInfo.BinDir)'."
        }

        $removedAny = $false
        $knownFiles = @(
            $VendorInfo.ExePath,
            "$($VendorInfo.ExePath).old",
            "$($VendorInfo.ExePath).new"
        )
        $receiptFile = if ($isCustom) {
            Join-Path $VendorInfo.BinDir '.rightstamp-install.toml'
        } else {
            Join-Path $VendorInfo.AppDir 'install.toml'
        }
        $knownFiles += $receiptFile

        foreach ($file in $knownFiles) {
            if ([string]::IsNullOrEmpty($file)) {
                continue
            }
            if (Test-IsReparsePoint -Path $file) {
                throw "Refusing to remove reparse point '$file'."
            }
            if (Test-Path -LiteralPath $file -PathType Leaf) {
                Remove-Item -LiteralPath $file -Force | Out-Null
                $removedAny = $true
            }
        }

        if (-not $isCustom) {
            Remove-EmptyDirectoryNoFollow -Path $VendorInfo.BinDir
            Remove-EmptyDirectoryNoFollow -Path $VendorInfo.AppDir
            Remove-EmptyDirectoryNoFollow -Path $VendorInfo.VendorDir
        }

        return $removedAny
    }

    $logMessages = New-Object System.Collections.Generic.List[string]
    function Write-StepMessage {
        param([string]$Message)
        $logMessages.Add($Message)
        if (-not $ElevatedWorker) {
            Write-Host $Message
        }
    }

    function ConvertTo-TomlString {
        param([string]$Value)
        return $Value.Replace('\', '\\').Replace('"', '\"')
    }

    function Write-InstallReceipt {
        param(
            [Parameter(Mandatory)][hashtable]$VendorInfo,
            [Parameter(Mandatory)][string]$ReceiptScope,
            [Parameter(Mandatory)][bool]$PathModified
        )

        $isCustom = [string]::IsNullOrEmpty($VendorInfo.AppDir)
        $receiptPath = if ($isCustom) {
            Join-Path $VendorInfo.BinDir '.rightstamp-install.toml'
        } else {
            Join-Path $VendorInfo.AppDir 'install.toml'
        }

        if (Test-IsReparsePoint -Path $receiptPath) {
            throw "Refusing to write receipt through reparse point '$receiptPath'."
        }

        $lines = New-Object System.Collections.Generic.List[string]
        $lines.Add('schema_version = 1')
        $lines.Add('install_method = "standalone"')
        $lines.Add("scope = `"$(ConvertTo-TomlString $ReceiptScope.ToLowerInvariant())`"")
        $lines.Add("modify_path = $(if ($PathModified) { 'true' } else { 'false' })")
        if (-not $isCustom) {
            $lines.Add("app_dir = `"$(ConvertTo-TomlString $VendorInfo.AppDir)`"")
        }
        $lines.Add("bin_dir = `"$(ConvertTo-TomlString $VendorInfo.BinDir)`"")

        $content = ($lines -join "`n") + "`n"
        [System.IO.File]::WriteAllText($receiptPath, $content, (New-Object System.Text.UTF8Encoding($false)))
    }

    try {
        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

        if ($ElevatedWorker -and -not (Test-IsAdministrator)) {
            throw 'Elevated installer worker requires Administrator privileges.'
        }

        if (-not $InstallDir -and [string]::IsNullOrWhiteSpace($Scope)) {
            if (-not $Yes -and -not $ElevatedWorker -and [Environment]::UserInteractive) {
                $Scope = Select-InstallScopeInteractive -IsUninstall ([bool]$Uninstall)
            } else {
                $Scope = 'User'
            }
        }

        if ($Scope -ieq 'System' -and -not (Test-IsAdministrator)) {
            Invoke-ElevatedSelf -ChosenScope 'System'
            return
        }

        $regScope = if ($Scope -ieq 'System') { 'Machine' } else { 'User' }
        if ($InstallDir) {
            $vendorInfo = @{
                VendorDir = ''
                AppDir    = ''
                BinDir    = $InstallDir
                ExePath   = (Join-Path $InstallDir 'rightstamp.exe')
            }
        } else {
            $effectiveScope = if ($Scope) { $Scope } else { 'User' }
            $vendorInfo = Get-VendorPaths -TargetScope $effectiveScope
        }

        if ($Uninstall) {
            $removedAny = Remove-RightstampInstallation -VendorInfo $vendorInfo
            if ($removedAny) {
                $removedTarget = if ($vendorInfo.AppDir) { $vendorInfo.AppDir } else { $vendorInfo.ExePath }
                Write-StepMessage "  Removed $removedTarget"
            } else {
                Write-StepMessage "  Rightstamp was not installed at $($vendorInfo.ExePath)"
            }

            if (-not $NoModifyPath -and -not $InstallDir) {
                Update-RegistryPath -Action 'Remove' -Target $regScope -Directory $vendorInfo.BinDir
                Write-StepMessage "  Removed '$($vendorInfo.BinDir)' from Windows $regScope PATH."
            }
            Write-StepMessage 'Rightstamp uninstalled.'
        } else {
            $target = Get-WindowsTarget
            $resolvedVersion = Resolve-ReleaseVersion -Requested $Version
            $releaseTag = "v$resolvedVersion"
            $archiveName = "rightstamp-$resolvedVersion-$target.zip"
            $baseUrl = "https://github.com/$Repo/releases/download/$releaseTag"

            $requireAdminStaging = ($Scope -ieq 'System')
            $tmpDir = New-StagingDirectory -RequireAdminAcl $requireAdminStaging
            $prevTemp = $env:TEMP
            $prevTmp = $env:TMP

            try {
                if ($requireAdminStaging) {
                    $env:TEMP = $tmpDir
                    $env:TMP = $tmpDir
                }

                Write-StepMessage "Installing Rightstamp $resolvedVersion ($target)..."
                $archivePath = Join-Path $tmpDir $archiveName
                $sumsPath = Join-Path $tmpDir 'SHA256SUMS'

                Invoke-WebRequest -Uri "$baseUrl/$archiveName" -OutFile $archivePath -UseBasicParsing
                Invoke-WebRequest -Uri "$baseUrl/SHA256SUMS" -OutFile $sumsPath -UseBasicParsing

                $expectedSha = $null
                foreach ($line in (Get-Content -LiteralPath $sumsPath)) {
                    if ($line -match '^([0-9a-fA-F]{64})\s+\*?(.+)$') {
                        if ($Matches[2].Trim() -eq $archiveName) {
                            $expectedSha = $Matches[1].ToLowerInvariant()
                            break
                        }
                    }
                }
                if (-not $expectedSha) {
                    throw "Could not find checksum entry for '$archiveName' in SHA256SUMS."
                }

                $actualSha = (Get-FileHash -LiteralPath $archivePath -Algorithm SHA256).Hash.ToLowerInvariant()
                if ($actualSha -ne $expectedSha) {
                    throw "SHA-256 checksum mismatch for '$archiveName' (expected $expectedSha, got $actualSha)."
                }

                $extractDir = Join-Path $tmpDir 'extracted'
                Expand-Archive -LiteralPath $archivePath -DestinationPath $extractDir -Force

                $extractedExe = Join-Path $extractDir 'rightstamp.exe'
                if (-not (Test-Path -LiteralPath $extractedExe -PathType Leaf)) {
                    throw "Extracted archive did not contain 'rightstamp.exe'."
                }

                if ($vendorInfo.AppDir -and (Test-IsReparsePoint -Path $vendorInfo.AppDir)) {
                    throw "Refusing to install through reparse point '$($vendorInfo.AppDir)'."
                }
                if (Test-IsReparsePoint -Path $vendorInfo.BinDir) {
                    throw "Refusing to install through reparse point '$($vendorInfo.BinDir)'."
                }
                if (Test-IsReparsePoint -Path $vendorInfo.ExePath) {
                    throw "Refusing to overwrite reparse point '$($vendorInfo.ExePath)'."
                }

                $null = New-Item -ItemType Directory -Path $vendorInfo.BinDir -Force
                Copy-Item -LiteralPath $extractedExe -Destination $vendorInfo.ExePath -Force
                Write-StepMessage "  Installed binary: $($vendorInfo.ExePath)"

                $receiptScope = if ($InstallDir) {
                    'custom'
                } elseif ($Scope) {
                    $Scope
                } else {
                    'user'
                }
                $pathWillBeModified = (-not $NoModifyPath) -and (-not $InstallDir)
                Write-InstallReceipt -VendorInfo $vendorInfo -ReceiptScope $receiptScope -PathModified $pathWillBeModified

                if ($pathWillBeModified) {
                    Update-RegistryPath -Action 'Add' -Target $regScope -Directory $vendorInfo.BinDir
                    Write-StepMessage "  Added '$($vendorInfo.BinDir)' to Windows $regScope PATH."
                }
                Write-StepMessage "Rightstamp $resolvedVersion is ready!"
            } finally {
                if ($requireAdminStaging) {
                    $env:TEMP = $prevTemp
                    $env:TMP = $prevTmp
                }
                Remove-Item -LiteralPath $tmpDir -Recurse -Force -ErrorAction SilentlyContinue | Out-Null
            }
        }

        if ($ElevatedWorker) {
            return @{
                Success  = $true
                Messages = $logMessages.ToArray()
                Error    = ''
            }
        }
    } catch {
        if ($ElevatedWorker) {
            return @{
                Success  = $false
                Messages = $logMessages.ToArray()
                Error    = $_.Exception.Message
            }
        }
        throw
    }
}

& $rightstampInstallerBody -Scope $Scope -Version $Version -InstallDir $InstallDir -NoModifyPath:$NoModifyPath -Uninstall:$Uninstall -Yes:$Yes -InstallerSource $rightstampInstallerBody.ToString()
