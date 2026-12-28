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
    [string]$Scope = $( if ($env:RIGHTSTAMP_SCOPE)
{
    $env:RIGHTSTAMP_SCOPE
}
else
{
    ''
} ),

    [string]$Version = $( if ($env:RIGHTSTAMP_VERSION)
{
    $env:RIGHTSTAMP_VERSION
}
else
{
    'latest'
} ),

    [string]$InstallDir = $( if ($env:RIGHTSTAMP_INSTALL_DIR)
{
    $env:RIGHTSTAMP_INSTALL_DIR
}
else
{
    ''
} ),

    [switch]$NoModifyPath,

    [switch]$Uninstall,

    [switch]$Yes,

    [string]$ElevatedStatusFile = ''
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$Repo = 'itergen-systems/Rightstamp'
$VendorName = 'Itergen Systems'
$AppName = 'Rightstamp'

function Test-IsAdministrator
{
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Get-WindowsTarget
{
    $archStr = ''
    try
    {
        $archStr = [System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()
    }
    catch
    {
        $archStr = if ($env:PROCESSOR_ARCHITEW6432)
        {
            $env:PROCESSOR_ARCHITEW6432
        }
        else
        {
            $env:PROCESSOR_ARCHITECTURE
        }
    }

    switch -Regex ($archStr)
    {
        '^(X64|AMD64)$' {
            return 'windows-x86_64'
        }
        '^ARM64$'       {
            return 'windows-arm64'
        }
        default         {
            throw "Unsupported Windows CPU architecture '$archStr'."
        }
    }
}

function Get-VendorPaths
{
    param([Parameter(Mandatory)][string]$TargetScope)

    if ($TargetScope -ieq 'System')
    {
        $base = Join-Path $env:ProgramFiles $VendorName
    }
    else
    {
        $base = Join-Path (Join-Path $env:LOCALAPPDATA 'Programs') $VendorName
    }
    $appDir = Join-Path $base $AppName
    $binDir = Join-Path $appDir 'bin'
    return @{
        VendorDir = $base
        AppDir = $appDir
        BinDir = $binDir
        ExePath = (Join-Path $binDir 'rightstamp.exe')
    }
}

function Select-InstallScopeInteractive
{
    param([bool]$IsUninstall)

    $actionWord = if ($IsUninstall)
    {
        'Uninstall'
    }
    else
    {
        'Install'
    }
    $userPaths = Get-VendorPaths -TargetScope 'User'
    $sysPaths = Get-VendorPaths -TargetScope 'System'

    $options = @(
        @{
            Scope = 'User'
            Title = 'User-scoped (Recommended, no admin required)'
            Path = $userPaths.BinDir
        },
        @{
            Scope = 'System'
            Title = 'System-wide (All users, requires UAC Administrator)'
            Path = $sysPaths.BinDir
        }
    )

    $canUseTui = $false
    try
    {
        if ([Environment]::UserInteractive -and -not [Console]::IsInputRedirected -and -not [Console]::IsOutputRedirected)
        {
            $null = [Console]::CursorTop
            $canUseTui = $true
        }
    }
    catch
    {
        $canUseTui = $false
    }

    if ($canUseTui)
    {
        $selected = 0
        Write-Host ''
        Write-Host "Rightstamp - Choose $actionWord Scope " -ForegroundColor White -NoNewline
        Write-Host '(Up/Down arrows, Enter to confirm, Esc to cancel)' -ForegroundColor DarkGray

        $menuTop = [Console]::CursorTop
        $prevCursorVisible = $true
        try
        {
            $prevCursorVisible = [Console]::CursorVisible
            [Console]::CursorVisible = $false
        }
        catch
        {
        }

        try
        {
            while ($true)
            {
                [Console]::SetCursorPosition(0, $menuTop)
                $width = [Math]::Max(40, [Console]::WindowWidth - 1)
                for ($i = 0; $i -lt $options.Count; $i++) {
                    $opt = $options[$i]
                    if ($i -eq $selected)
                    {
                        $line1 = "  > $( $opt.Title )"
                        Write-Host ($line1.PadRight($width)) -ForegroundColor Cyan
                    }
                    else
                    {
                        $line1 = "    $( $opt.Title )"
                        Write-Host ($line1.PadRight($width)) -ForegroundColor Gray
                    }
                    $line2 = "      $( $opt.Path )"
                    Write-Host ($line2.PadRight($width)) -ForegroundColor DarkGray
                }

                $keyInfo = [Console]::ReadKey($true)
                switch ($keyInfo.Key)
                {
                    'UpArrow'   {
                        $selected = 0
                    }
                    'DownArrow' {
                        $selected = 1
                    }
                    'D1'        {
                        $selected = 0
                    }
                    'NumPad1'   {
                        $selected = 0
                    }
                    'D2'        {
                        $selected = 1
                    }
                    'NumPad2'   {
                        $selected = 1
                    }
                    'Enter'     {
                        Write-Host ''; return $options[$selected].Scope
                    }
                    'Escape'    {
                        Write-Host ''; throw 'Installation cancelled by user.'
                    }
                }
            }
        }
        finally
        {
            try
            {
                [Console]::CursorVisible = $prevCursorVisible
            }
            catch
            {
            }
        }
    }

    # Fallback when raw console TUI is unavailable
    Write-Host ''
    Write-Host "Rightstamp - Choose $actionWord Scope:"
    Write-Host "  [1] $( $options[0].Title ): $( $options[0].Path )"
    Write-Host "  [2] $( $options[1].Title ): $( $options[1].Path )"
    while ($true)
    {
        $reply = Read-Host 'Select [1/2] (default: 1)'
        if ([string]::IsNullOrWhiteSpace($reply) -or $reply -in @('1', 'u', 'U', 'user', 'User'))
        {
            return 'User'
        }
        if ($reply -in @('2', 's', 'S', 'system', 'System'))
        {
            return 'System'
        }
        Write-Host 'Please enter 1 or 2.' -ForegroundColor Yellow
    }
}

function Broadcast-EnvironmentChange
{
    try
    {
        if (-not ('RightstampNative.EnvBroadcast' -as [type]))
        {
            Add-Type -Namespace 'RightstampNative' -Name 'EnvBroadcast' -MemberDefinition @'
                [System.Runtime.InteropServices.DllImport("user32.dll", SetLastError = true, CharSet = System.Runtime.InteropServices.CharSet.Auto)]
                public static extern System.IntPtr SendMessageTimeout(
                    System.IntPtr hWnd, uint Msg, System.UIntPtr wParam, string lParam,
                    uint fuFlags, uint uTimeout, out System.UIntPtr lpdwResult);
'@
        }
        $result = [System.UIntPtr]::Zero
        [void][RightstampNative.EnvBroadcast]::SendMessageTimeout(
                [System.IntPtr]0xffff, 0x001A, [System.UIntPtr]::Zero, 'Environment', 0x0002, 2000, [ref]$result
        )
    }
    catch
    {
        # Best-effort notification only
    }
}

function Update-RegistryPath
{
    param(
        [Parameter(Mandatory)][ValidateSet('Add', 'Remove')][string]$Action,
        [Parameter(Mandatory)][ValidateSet('User', 'Machine')][string]$Target,
        [Parameter(Mandatory)][string]$Directory
    )

    $normalized = $Directory.TrimEnd('\')
    $current = [Environment]::GetEnvironmentVariable('Path', $Target)
    $entries = @()
    if (-not [string]::IsNullOrEmpty($current))
    {
        $entries = @($current -split ';' | Where-Object { -not [string]::IsNullOrWhiteSpace($_) })
    }

    if ($Action -eq 'Add')
    {
        $alreadyPresent = $entries | Where-Object { $_.TrimEnd('\') -ieq $normalized }
        if (-not $alreadyPresent)
        {
            $updated = ($entries + $normalized) -join ';'
            [Environment]::SetEnvironmentVariable('Path', $updated, $Target)
            Broadcast-EnvironmentChange
        }
        $sessionEntries = @($env:Path -split ';' | Where-Object { -not [string]::IsNullOrWhiteSpace($_) })
        if (-not ($sessionEntries | Where-Object { $_.TrimEnd('\') -ieq $normalized }))
        {
            $env:Path = "$normalized;$env:Path"
        }
    }
    else
    {
        $remaining = @($entries | Where-Object { $_.TrimEnd('\') -ine $normalized })
        if ($remaining.Count -ne $entries.Count)
        {
            [Environment]::SetEnvironmentVariable('Path', ($remaining -join ';'), $Target)
            Broadcast-EnvironmentChange
        }
        $sessionRemaining = @($env:Path -split ';' | Where-Object { $_.TrimEnd('\') -ine $normalized })
        $env:Path = ($sessionRemaining -join ';')
    }
}

function Resolve-ReleaseVersion
{
    param([Parameter(Mandatory)][string]$Requested)

    $clean = $Requested.Trim()
    if ( $clean.StartsWith('v'))
    {
        $clean = $clean.Substring(1)
    }
    if ($clean -ine 'latest')
    {
        if ($clean -notmatch '^[0-9]+\.[0-9]+\.[0-9]+(-rc\.[0-9]+)?$')
        {
            throw "Invalid Rightstamp version '$Requested' (expected 'X.Y.Z', 'X.Y.Z-rc.N', or 'latest')."
        }
        return $clean
    }

    $headers = @{ 'User-Agent' = 'Rightstamp-Installer' }
    $token = if ($env:GITHUB_TOKEN)
    {
        $env:GITHUB_TOKEN
    }
    elseif ($env:GH_TOKEN)
    {
        $env:GH_TOKEN
    }
    else
    {
        ''
    }
    if ($token)
    {
        $headers['Authorization'] = "Bearer $token"
    }

    $resp = Invoke-RestMethod -Uri "https://api.github.com/repos/$Repo/releases/latest" -Headers $headers
    $tag = [string]$resp.tag_name
    if ( $tag.StartsWith('v'))
    {
        $tag = $tag.Substring(1)
    }
    if ($tag -notmatch '^[0-9]+\.[0-9]+\.[0-9]+(-rc\.[0-9]+)?$')
    {
        throw "Could not resolve a valid latest SemVer release tag from GitHub (got '$( $resp.tag_name )')."
    }
    return $tag
}

function Invoke-ElevatedSelf
{
    param([string]$ChosenScope)

    $tempId = [Guid]::NewGuid().ToString('N')
    $tempScript = Join-Path $env:TEMP "rightstamp-elevated-$tempId.ps1"
    $statusFile = Join-Path $env:TEMP "rightstamp-status-$tempId.json"

    try
    {
        $scriptBody = $MyInvocation.MyCommand.ScriptBlock.ToString()
        if ([string]::IsNullOrWhiteSpace($scriptBody) -and $PSCommandPath -and (Test-Path -LiteralPath $PSCommandPath))
        {
            Copy-Item -LiteralPath $PSCommandPath -Destination $tempScript -Force
        }
        else
        {
            # Re-wrap scriptblock body when invoked via irm | iex
            Set-Content -LiteralPath $tempScript -Value $MyInvocation.MyCommand.Definition -Encoding UTF8
        }

        $psExe = (Get-Process -Id $PID).Path
        if (-not $psExe)
        {
            $psExe = 'powershell.exe'
        }

        $argList = @(
            '-NoProfile',
            '-ExecutionPolicy', 'Bypass',
            '-File', "`"$tempScript`"",
            '-Scope', $ChosenScope,
            '-Version', "`"$Version`"",
            '-Yes',
            '-ElevatedStatusFile', "`"$statusFile`""
        )
        if ($InstallDir)
        {
            $argList += @('-InstallDir', "`"$InstallDir`"")
        }
        if ($NoModifyPath)
        {
            $argList += '-NoModifyPath'
        }
        if ($Uninstall)
        {
            $argList += '-Uninstall'
        }

        Write-Host 'Requesting Administrator privileges via Windows UAC...' -ForegroundColor Cyan
        $proc = Start-Process -FilePath $psExe -Verb RunAs -ArgumentList $argList -Wait -PassThru

        if (Test-Path -LiteralPath $statusFile)
        {
            $status = Get-Content -LiteralPath $statusFile -Raw | ConvertFrom-Json
            foreach ($msg in $status.Messages)
            {
                Write-Host $msg
            }
            if (-not $status.Success)
            {
                throw $status.Error
            }
        }
        elseif ($proc.ExitCode -ne 0)
        {
            throw "Elevated installer exited with code $( $proc.ExitCode )."
        }

        # Refresh current session PATH from Machine + User Registry
        $machinePath = [Environment]::GetEnvironmentVariable('Path', 'Machine')
        $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
        $env:Path = (@($machinePath, $userPath) | Where-Object { $_ }) -join ';'
    }
    finally
    {
        Remove-Item -LiteralPath $tempScript -Force -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath $statusFile -Force -ErrorAction SilentlyContinue
    }
}

$logMessages = New-Object System.Collections.Generic.List[string]
function Write-StepMessage
{
    param([string]$Message)
    $logMessages.Add($Message)
    Write-Host $Message
}

function ConvertTo-TomlString
{
    param([string]$Value)
    return $Value.Replace('\', '\\').Replace('"', '\"')
}

function Write-InstallReceipt
{
    param(
        [Parameter(Mandatory)][hashtable]$VendorInfo,
        [Parameter(Mandatory)][string]$ReceiptScope,
        [Parameter(Mandatory)][bool]$PathModified
    )

    $isCustom = [string]::IsNullOrEmpty($VendorInfo.AppDir)
    $receiptPath = if ($isCustom)
    {
        Join-Path $VendorInfo.BinDir '.rightstamp-install.toml'
    }
    else
    {
        Join-Path $VendorInfo.AppDir 'install.toml'
    }

    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add('schema_version = 1')
    $lines.Add('install_method = "standalone"')
    $lines.Add("scope = `"$( ConvertTo-TomlString $ReceiptScope.ToLowerInvariant() )`"")
    $lines.Add("modify_path = $( if ($PathModified) { 'true' } else { 'false' } )")
    if (-not $isCustom)
    {
        $lines.Add("app_dir = `"$( ConvertTo-TomlString $VendorInfo.AppDir )`"")
    }
    $lines.Add("bin_dir = `"$( ConvertTo-TomlString $VendorInfo.BinDir )`"")

    $content = ($lines -join "`n") + "`n"
    [System.IO.File]::WriteAllText($receiptPath, $content, (New-Object System.Text.UTF8Encoding($false)))
}

try
{
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

    if (-not $InstallDir -and [string]::IsNullOrWhiteSpace($Scope))
    {
        if (-not $Yes -and [Environment]::UserInteractive)
        {
            $Scope = Select-InstallScopeInteractive -IsUninstall ([bool]$Uninstall)
        }
        else
        {
            $Scope = 'User'
        }
    }

    if ($Scope -ieq 'System' -and -not (Test-IsAdministrator))
    {
        Invoke-ElevatedSelf -ChosenScope 'System'
        return
    }

    $regScope = if ($Scope -ieq 'System')
    {
        'Machine'
    }
    else
    {
        'User'
    }
    if ($InstallDir)
    {
        $vendorInfo = @{
            VendorDir = ''
            AppDir = ''
            BinDir = $InstallDir
            ExePath = (Join-Path $InstallDir 'rightstamp.exe')
        }
    }
    else
    {
        $effectiveScope = if ($Scope)
        {
            $Scope
        }
        else
        {
            'User'
        }
        $vendorInfo = Get-VendorPaths -TargetScope $effectiveScope
    }

    if ($Uninstall)
    {
        if ($vendorInfo.AppDir -and (Test-Path -LiteralPath $vendorInfo.AppDir))
        {
            Remove-Item -LiteralPath $vendorInfo.AppDir -Recurse -Force
            Write-StepMessage "  Removed $( $vendorInfo.AppDir )"
            if ($vendorInfo.VendorDir -and (Test-Path -LiteralPath $vendorInfo.VendorDir))
            {
                $remainingItems = @(Get-ChildItem -LiteralPath $vendorInfo.VendorDir -Force -ErrorAction SilentlyContinue)
                if ($remainingItems.Count -eq 0)
                {
                    Remove-Item -LiteralPath $vendorInfo.VendorDir -Force -ErrorAction SilentlyContinue
                }
            }
        }
        elseif (Test-Path -LiteralPath $vendorInfo.ExePath)
        {
            Remove-Item -LiteralPath $vendorInfo.ExePath -Force
            $customReceipt = Join-Path $vendorInfo.BinDir '.rightstamp-install.toml'
            if (Test-Path -LiteralPath $customReceipt)
            {
                Remove-Item -LiteralPath $customReceipt -Force -ErrorAction SilentlyContinue
            }
            Write-StepMessage "  Removed $( $vendorInfo.ExePath )"
        }
        else
        {
            Write-StepMessage "  Rightstamp was not installed at $( $vendorInfo.ExePath )"
        }

        if (-not $NoModifyPath -and -not $InstallDir)
        {
            Update-RegistryPath -Action 'Remove' -Target $regScope -Directory $vendorInfo.BinDir
            Write-StepMessage "  Removed '$( $vendorInfo.BinDir )' from Windows $regScope PATH."
        }
        Write-StepMessage 'Rightstamp uninstalled.'
    }
    else
    {
        $target = Get-WindowsTarget
        $resolvedVersion = Resolve-ReleaseVersion -Requested $Version
        $releaseTag = "v$resolvedVersion"
        $archiveName = "rightstamp-$resolvedVersion-$target.zip"
        $baseUrl = "https://github.com/$Repo/releases/download/$releaseTag"

        $tmpDir = Join-Path $env:TEMP ("rightstamp-install-" + [Guid]::NewGuid().ToString('N'))
        New-Item -ItemType Directory -Path $tmpDir -Force | Out-Null

        try
        {
            Write-StepMessage "Installing Rightstamp $resolvedVersion ($target)..."
            $archivePath = Join-Path $tmpDir $archiveName
            $sumsPath = Join-Path $tmpDir 'SHA256SUMS'

            Invoke-WebRequest -Uri "$baseUrl/$archiveName" -OutFile $archivePath -UseBasicParsing
            Invoke-WebRequest -Uri "$baseUrl/SHA256SUMS" -OutFile $sumsPath -UseBasicParsing

            $expectedSha = $null
            foreach ($line in (Get-Content -LiteralPath $sumsPath))
            {
                if ($line -match '^([0-9a-fA-F]{64})\s+\*?(.+)$')
                {
                    if ($Matches[2].Trim() -eq $archiveName)
                    {
                        $expectedSha = $Matches[1].ToLowerInvariant()
                        break
                    }
                }
            }
            if (-not $expectedSha)
            {
                throw "Could not find checksum entry for '$archiveName' in SHA256SUMS."
            }

            $actualSha = (Get-FileHash -LiteralPath $archivePath -Algorithm SHA256).Hash.ToLowerInvariant()
            if ($actualSha -ne $expectedSha)
            {
                throw "SHA-256 checksum mismatch for '$archiveName' (expected $expectedSha, got $actualSha)."
            }

            $extractDir = Join-Path $tmpDir 'extracted'
            Expand-Archive -LiteralPath $archivePath -DestinationPath $extractDir -Force

            $extractedExe = Join-Path $extractDir 'rightstamp.exe'
            if (-not (Test-Path -LiteralPath $extractedExe))
            {
                throw "Extracted archive did not contain 'rightstamp.exe'."
            }

            New-Item -ItemType Directory -Path $vendorInfo.BinDir -Force | Out-Null
            Copy-Item -LiteralPath $extractedExe -Destination $vendorInfo.ExePath -Force
            Write-StepMessage "  Installed binary: $( $vendorInfo.ExePath )"

            $receiptScope = if ($InstallDir)
            {
                'custom'
            }
            elseif ($Scope)
            {
                $Scope
            }
            else
            {
                'user'
            }
            $pathWillBeModified = (-not $NoModifyPath) -and (-not $InstallDir)
            Write-InstallReceipt -VendorInfo $vendorInfo -ReceiptScope $receiptScope -PathModified $pathWillBeModified

            if ($pathWillBeModified)
            {
                Update-RegistryPath -Action 'Add' -Target $regScope -Directory $vendorInfo.BinDir
                Write-StepMessage "  Added '$( $vendorInfo.BinDir )' to Windows $regScope PATH."
            }
            Write-StepMessage "Rightstamp $resolvedVersion is ready!"
        }
        finally
        {
            Remove-Item -LiteralPath $tmpDir -Recurse -Force -ErrorAction SilentlyContinue
        }
    }

    if ($ElevatedStatusFile)
    {
        @{
            Success = $true
            Messages = $logMessages.ToArray()
            Error = ''
        } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $ElevatedStatusFile -Encoding UTF8
    }
}
catch
{
    if ($ElevatedStatusFile)
    {
        @{
            Success = $false
            Messages = $logMessages.ToArray()
            Error = $_.Exception.Message
        } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $ElevatedStatusFile -Encoding UTF8
        exit 1
    }
    throw
}
