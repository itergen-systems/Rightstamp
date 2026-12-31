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

param(
    [Parameter(Mandatory)][string]$RepoRoot
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Assert-True {
    param(
        [Parameter(Mandatory)][bool]$Condition,
        [Parameter(Mandatory)][string]$Message
    )
    if (-not $Condition) {
        throw "ASSERTION FAILED: $Message"
    }
}

function Assert-Throws {
    param(
        [Parameter(Mandatory)][scriptblock]$Action,
        [Parameter(Mandatory)][string]$Message
    )
    $threw = $false
    try {
        & $Action | Out-Null
    } catch {
        $threw = $true
    }
    if (-not $threw) {
        throw "ASSERTION FAILED (expected throw): $Message"
    }
}

$installScript = Join-Path $RepoRoot 'scripts\install.ps1'
Assert-True (Test-Path -LiteralPath $installScript -PathType Leaf) "install.ps1 not found at '$installScript'"

$tokens = $null
$parseErrors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile($installScript, [ref]$tokens, [ref]$parseErrors)
Assert-True ($parseErrors.Count -eq 0) ("install.ps1 parse errors: " + ($parseErrors | ForEach-Object { $_.Message } | Out-String))

$rawText = [System.IO.File]::ReadAllText($installScript)
Assert-True ($rawText.IndexOf('-ExecutionPolicy', [StringComparison]::OrdinalIgnoreCase) -lt 0) 'install.ps1 must not use -ExecutionPolicy'
Assert-True ($rawText.IndexOf('Bypass', [StringComparison]::OrdinalIgnoreCase) -lt 0) 'install.ps1 must not use Bypass'
Assert-True ($rawText.IndexOf('ElevatedStatusFile', [StringComparison]::OrdinalIgnoreCase) -lt 0) 'install.ps1 must not use ElevatedStatusFile'
Assert-True ($rawText.IndexOf('rightstamp-elevated-', [StringComparison]::OrdinalIgnoreCase) -lt 0) 'install.ps1 must not write elevated temp scripts'
Assert-True ($rawText.IndexOf('rightstamp-status-', [StringComparison]::OrdinalIgnoreCase) -lt 0) 'install.ps1 must not write status temp files'
Assert-True ($rawText.IndexOf([char]0x2014) -lt 0) 'install.ps1 must not contain Unicode em-dashes'
Assert-True ($rawText -notmatch 'Remove-Item[^\r\n]*-Recurse[^\r\n]*AppDir') 'install.ps1 must not recursively delete AppDir'
Assert-True ($rawText.Contains('TokenImpersonationLevel]::Identification')) 'install.ps1 must open named pipe with Identification impersonation level'
Assert-True ($rawText.Contains('SHA256]::Create()')) 'install.ps1 must verify payload SHA-256'

# Constants expected by extracted functions
$MaxPipePayloadBytes = 262144
$MaxPipeResponseBytes = 65536
$SystemSid = 'S-1-5-18'
$AdminsSid = 'S-1-5-32-544'

$functionNames = @(
    'New-CryptoHexToken',
    'Get-BytesSha256Hex',
    'Test-IsReparsePoint',
    'New-AdminOnlyDirectorySecurity',
    'Build-ElevatedBootstrapCommand',
    'Wait-AsyncTaskWithProcess',
    'Read-PipeExactAsync',
    'Invoke-NamedPipeElevatedTransfer',
    'Remove-EmptyDirectoryNoFollow',
    'Remove-RightstampInstallation'
)

$funcAsts = $ast.FindAll({
    param($node)
    $node -is [System.Management.Automation.Language.FunctionDefinitionAst]
}, $true)

foreach ($fnName in $functionNames) {
    $match = $funcAsts | Where-Object { $_.Name -eq $fnName } | Select-Object -First 1
    Assert-True ($null -ne $match) "Expected function '$fnName' not found in install.ps1 AST"
    . ([scriptblock]::Create($match.Extent.Text))
}

$psExe = (Get-Process -Id $PID).Path
if (-not $psExe) {
    $psExe = 'powershell.exe'
}

# 1. Bootstrap command invariants
$validPipe = 'rightstamp-elev-' + ('a' * 32)
$validHash = '0' * 64
$bootstrap = Build-ElevatedBootstrapCommand -PipeName $validPipe -ExpectedSha256 $validHash
Assert-True ($bootstrap.IndexOf('"') -lt 0) 'Bootstrap command must contain zero double quotes'
Assert-True ($bootstrap.IndexOf('-ExecutionPolicy', [StringComparison]::OrdinalIgnoreCase) -lt 0) 'Bootstrap command must not reference -ExecutionPolicy'
Assert-True ($bootstrap.IndexOf('Bypass', [StringComparison]::OrdinalIgnoreCase) -lt 0) 'Bootstrap command must not reference Bypass'
Assert-True ($bootstrap.IndexOf('%TEMP%', [StringComparison]::OrdinalIgnoreCase) -lt 0) 'Bootstrap command must not reference %TEMP%'

Assert-Throws { Build-ElevatedBootstrapCommand -PipeName 'bad-pipe' -ExpectedSha256 $validHash } 'Must reject invalid pipe name'
Assert-Throws { Build-ElevatedBootstrapCommand -PipeName $validPipe -ExpectedSha256 'not-a-hash' } 'Must reject invalid SHA-256'

# 2. Happy path named-pipe + SHA-256 transfer with special characters in InstallDir
$trickyDir = 'C:\Temp\Rightstamp "Test" $() `tick ''quote'''
$mockWorker = @'
param(
    [string]$Scope = '',
    [string]$Version = '',
    [string]$InstallDir = '',
    [switch]$NoModifyPath,
    [switch]$Uninstall,
    [switch]$Yes,
    [switch]$ElevatedWorker
)
return @{
    Success  = ($ElevatedWorker -and $Yes -and $NoModifyPath -and ($Scope -eq 'System') -and ($Version -eq '1.2.3'))
    Messages = @("DIR=$InstallDir")
    Error    = ''
}
'@
$okResult = Invoke-NamedPipeElevatedTransfer -PsExe $psExe -PayloadObj @{
    Script       = $mockWorker
    Scope        = 'System'
    Version      = '1.2.3'
    InstallDir   = $trickyDir
    NoModifyPath = $true
    Uninstall    = $false
    Yes          = $true
} -UseRunAs $false

Assert-True ($okResult.ExitCode -eq 0) "Expected exit code 0 from happy-path pipe transfer, got $($okResult.ExitCode)"
Assert-True ($null -ne $okResult.Status -and $okResult.Status.Success -eq $true) 'Expected Success=true from happy-path pipe transfer'
Assert-True (@($okResult.Status.Messages)[0] -eq "DIR=$trickyDir") "InstallDir did not round-trip verbatim: '$(@($okResult.Status.Messages)[0])'"

$tempRoot = Join-Path ([System.IO.Path]::GetTempPath()) ("rightstamp-ps1-test-" + [Guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $tempRoot -Force

try {
    # 3. SHA-256 tamper rejection (must never execute payload)
    $sentinelPath = Join-Path $tempRoot 'should-not-exist.txt'
    $evilWorker = "param([string]`$Scope='',[string]`$Version='',[string]`$InstallDir='',[switch]`$NoModifyPath,[switch]`$Uninstall,[switch]`$Yes,[switch]`$ElevatedWorker); [System.IO.File]::WriteAllText('$($sentinelPath.Replace("'", "''"))','pwned'); return @{Success=`$true;Messages=@();Error=''}"
    $evilBytes = [System.Text.Encoding]::UTF8.GetBytes((@{
        Script       = $evilWorker
        Scope        = 'System'
        Version      = '1.2.3'
        InstallDir   = ''
        NoModifyPath = $true
        Uninstall    = $false
        Yes          = $true
    } | ConvertTo-Json -Depth 4 -Compress))
    $wrongHash = 'f' * 64
    $tamperPipeName = 'rightstamp-elev-' + (New-CryptoHexToken)
    $tamperCmd = Build-ElevatedBootstrapCommand -PipeName $tamperPipeName -ExpectedSha256 $wrongHash

    $server = New-Object System.IO.Pipes.NamedPipeServerStream(
        $tamperPipeName,
        [System.IO.Pipes.PipeDirection]::InOut,
        1,
        [System.IO.Pipes.PipeTransmissionMode]::Byte,
        [System.IO.Pipes.PipeOptions]::Asynchronous
    )
    $cts = New-Object System.Threading.CancellationTokenSource
    try {
        $ct = $server.WaitForConnectionAsync($cts.Token)
        $proc = Start-Process -FilePath $psExe -ArgumentList @('-NoProfile', '-NonInteractive', '-Command', "`"$tamperCmd`"") -WindowStyle Hidden -PassThru
        Assert-True (Wait-AsyncTaskWithProcess -Task $ct -Process $proc -TimeoutMs 15000 -AllowPostExitDrain $false) 'Tamper test child failed to connect'
        $lenBuf = [BitConverter]::GetBytes([int]$evilBytes.Length)
        $server.Write($lenBuf, 0, 4)
        $server.Write($evilBytes, 0, $evilBytes.Length)
        $server.Flush()
        $rLenBuf = Read-PipeExactAsync -Pipe $server -Count 4 -Process $proc -TimeoutMs 15000 -CancelToken $cts.Token -AllowPostExitDrain $true
        Assert-True ($null -ne $rLenBuf) 'Tamper test child did not return status length'
        $rLen = [BitConverter]::ToInt32($rLenBuf, 0)
        $rBytes = Read-PipeExactAsync -Pipe $server -Count $rLen -Process $proc -TimeoutMs 15000 -CancelToken $cts.Token -AllowPostExitDrain $true
        Assert-True ($null -ne $rBytes) 'Tamper test child did not return status payload'
        $rStatus = [System.Text.Encoding]::UTF8.GetString($rBytes) | ConvertFrom-Json
        Assert-True ($proc.WaitForExit(10000)) 'Tamper test child did not exit'
        Assert-True ($proc.ExitCode -eq 1) "Expected exit code 1 on SHA-256 mismatch, got $($proc.ExitCode)"
        Assert-True ($rStatus.Success -eq $false -and $rStatus.Error -match 'SHA-256') "Expected SHA-256 error message, got '$($rStatus.Error)'"
        Assert-True (-not (Test-Path -LiteralPath $sentinelPath)) 'Tampered payload must never execute'
    } finally {
        try { $cts.Cancel() } catch {}
        $cts.Dispose()
        $server.Dispose()
    }

    # 4. Oversized length rejection
    $bigPipeName = 'rightstamp-elev-' + (New-CryptoHexToken)
    $bigCmd = Build-ElevatedBootstrapCommand -PipeName $bigPipeName -ExpectedSha256 $validHash
    $bigServer = New-Object System.IO.Pipes.NamedPipeServerStream(
        $bigPipeName,
        [System.IO.Pipes.PipeDirection]::InOut,
        1,
        [System.IO.Pipes.PipeTransmissionMode]::Byte,
        [System.IO.Pipes.PipeOptions]::Asynchronous
    )
    $bigCts = New-Object System.Threading.CancellationTokenSource
    try {
        $ct = $bigServer.WaitForConnectionAsync($bigCts.Token)
        $proc = Start-Process -FilePath $psExe -ArgumentList @('-NoProfile', '-NonInteractive', '-Command', "`"$bigCmd`"") -WindowStyle Hidden -PassThru
        Assert-True (Wait-AsyncTaskWithProcess -Task $ct -Process $proc -TimeoutMs 15000 -AllowPostExitDrain $false) 'Oversize test child failed to connect'
        $badLen = [BitConverter]::GetBytes([int]999999999)
        $bigServer.Write($badLen, 0, 4)
        $bigServer.Flush()
        $rLenBuf = Read-PipeExactAsync -Pipe $bigServer -Count 4 -Process $proc -TimeoutMs 15000 -CancelToken $bigCts.Token -AllowPostExitDrain $true
        Assert-True ($null -ne $rLenBuf) 'Oversize test child did not return status length'
        $rLen = [BitConverter]::ToInt32($rLenBuf, 0)
        $rBytes = Read-PipeExactAsync -Pipe $bigServer -Count $rLen -Process $proc -TimeoutMs 15000 -CancelToken $bigCts.Token -AllowPostExitDrain $true
        $rStatus = [System.Text.Encoding]::UTF8.GetString($rBytes) | ConvertFrom-Json
        Assert-True ($proc.WaitForExit(10000)) 'Oversize test child did not exit'
        Assert-True ($proc.ExitCode -eq 1) "Expected exit code 1 on oversize length, got $($proc.ExitCode)"
        Assert-True ($rStatus.Success -eq $false -and $rStatus.Error -match 'length') "Expected length error, got '$($rStatus.Error)'"
    } finally {
        try { $bigCts.Cancel() } catch {}
        $bigCts.Dispose()
        $bigServer.Dispose()
    }

    # 5. Admin-only DirectorySecurity invariants
    $sec = New-AdminOnlyDirectorySecurity
    Assert-True $sec.AreAccessRulesProtected 'Admin-only DirectorySecurity must disable inheritance'
    $rules = @($sec.GetAccessRules($true, $false, [System.Security.Principal.SecurityIdentifier]))
    Assert-True ($rules.Count -eq 2) "Expected exactly 2 ACEs, got $($rules.Count)"
    foreach ($rule in $rules) {
        $sidVal = $rule.IdentityReference.Value
        Assert-True ($sidVal -eq 'S-1-5-18' -or $sidVal -eq 'S-1-5-32-544') "Unexpected SID '$sidVal' in Admin-only DACL"
        Assert-True (($rule.FileSystemRights -band [System.Security.AccessControl.FileSystemRights]::FullControl) -eq [System.Security.AccessControl.FileSystemRights]::FullControl) 'ACE must grant FullControl'
    }

    # 6. Targeted uninstall preserves foreign files in vendor AppDir
    $vendorPreserve = Join-Path $tempRoot 'preserve\Itergen Systems'
    $appPreserve = Join-Path $vendorPreserve 'Rightstamp'
    $binPreserve = Join-Path $appPreserve 'bin'
    $null = New-Item -ItemType Directory -Path $binPreserve -Force
    [System.IO.File]::WriteAllText((Join-Path $binPreserve 'rightstamp.exe'), 'exe')
    [System.IO.File]::WriteAllText((Join-Path $binPreserve 'rightstamp.exe.old'), 'old')
    [System.IO.File]::WriteAllText((Join-Path $appPreserve 'install.toml'), 'schema_version = 1')
    $keepFile = Join-Path $appPreserve 'keep.txt'
    [System.IO.File]::WriteAllText($keepFile, 'preserve me')

    $removedPreserve = Remove-RightstampInstallation -VendorInfo @{
        VendorDir = $vendorPreserve
        AppDir    = $appPreserve
        BinDir    = $binPreserve
        ExePath   = (Join-Path $binPreserve 'rightstamp.exe')
    }
    Assert-True $removedPreserve 'Expected targeted uninstall to report removal'
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $binPreserve 'rightstamp.exe'))) 'rightstamp.exe should be removed'
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $binPreserve 'rightstamp.exe.old'))) 'rightstamp.exe.old should be removed'
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $appPreserve 'install.toml'))) 'install.toml should be removed'
    Assert-True (-not (Test-Path -LiteralPath $binPreserve)) 'Empty bin dir should be removed'
    Assert-True (Test-Path -LiteralPath $keepFile) 'Foreign file inside AppDir must be preserved'
    Assert-True (Test-Path -LiteralPath $appPreserve) 'Non-empty AppDir must be preserved'

    # 7. Clean vendor uninstall removes empty bin, AppDir, and VendorDir
    $vendorClean = Join-Path $tempRoot 'clean\Itergen Systems'
    $appClean = Join-Path $vendorClean 'Rightstamp'
    $binClean = Join-Path $appClean 'bin'
    $null = New-Item -ItemType Directory -Path $binClean -Force
    [System.IO.File]::WriteAllText((Join-Path $binClean 'rightstamp.exe'), 'exe')
    [System.IO.File]::WriteAllText((Join-Path $appClean 'install.toml'), 'schema_version = 1')

    $removedClean = Remove-RightstampInstallation -VendorInfo @{
        VendorDir = $vendorClean
        AppDir    = $appClean
        BinDir    = $binClean
        ExePath   = (Join-Path $binClean 'rightstamp.exe')
    }
    Assert-True $removedClean 'Expected clean vendor uninstall to report removal'
    Assert-True (-not (Test-Path -LiteralPath $binClean)) 'Empty bin dir should be removed'
    Assert-True (-not (Test-Path -LiteralPath $appClean)) 'Empty AppDir should be removed'
    Assert-True (-not (Test-Path -LiteralPath $vendorClean)) 'Empty VendorDir should be removed'

    # 8. Custom uninstall via direct script invocation and in-memory scriptblock execution
    foreach ($mode in @('direct', 'in-memory')) {
        $customDir = Join-Path $tempRoot "custom-$mode"
        $null = New-Item -ItemType Directory -Path $customDir -Force
        $customExe = Join-Path $customDir 'rightstamp.exe'
        $customReceipt = Join-Path $customDir '.rightstamp-install.toml'
        $sibling = Join-Path $customDir 'other.txt'
        [System.IO.File]::WriteAllText($customExe, 'exe')
        [System.IO.File]::WriteAllText($customReceipt, 'schema_version = 1')
        [System.IO.File]::WriteAllText($sibling, 'stay')

        if ($mode -eq 'direct') {
            & $installScript -InstallDir $customDir -Uninstall -Yes -NoModifyPath | Out-Null
        } else {
            & ([scriptblock]::Create($rawText)) -InstallDir $customDir -Uninstall -Yes -NoModifyPath | Out-Null
        }

        Assert-True (-not (Test-Path -LiteralPath $customExe)) "[$mode] custom rightstamp.exe should be removed"
        Assert-True (-not (Test-Path -LiteralPath $customReceipt)) "[$mode] custom receipt should be removed"
        Assert-True (Test-Path -LiteralPath $sibling) "[$mode] sibling file must be preserved"
        Assert-True (Test-Path -LiteralPath $customDir) "[$mode] custom directory must be preserved"
    }
} finally {
    Remove-Item -LiteralPath $tempRoot -Recurse -Force -ErrorAction SilentlyContinue
}

Write-Output 'installPs1Hardening: all checks passed.'
