# Exercise the actual setup script with simulated registry, service and MSI operations.
$ErrorActionPreference = 'Stop'
# Load Get-FileHash before defining the stand-in; the utility module exports
# it as a function and lazy importing it later would replace our stand-in.
Import-Module "$PSHOME\Modules\Microsoft.PowerShell.Utility"
$setup = Join-Path $PSScriptRoot 'setup-usb.ps1'
$version = '5.4.0'
$state = 'Running'
$binary = $true
$registered = $false
$signature = 'Valid'
$observed = @{ Installs = 0 }
function Test-Path { param($LiteralPath, $PathType) $binary }
function Get-Service { param($Name, $ErrorAction) if ($state) { @{ Status = $state } } }
function Get-Item { param($LiteralPath) @{ VersionInfo = @{ FileVersion = $version } } }
function Get-ItemProperty { param($Path, $ErrorAction) if ($registered) { @{ DisplayName = 'usbipd-win' } } }
function Get-FileHash { param($LiteralPath) @{ Hash = '1c984914aec944de19b64eff232421439629699f8138e3ddc29301175bc6d938' } }
function Get-AuthenticodeSignature { param($LiteralPath) @{ Status = $signature } }
function Start-Process {
    param($FilePath, $Verb, $WindowStyle, [switch]$PassThru, [switch]$Wait, $ArgumentList)
    if ($Verb -ne 'RunAs' -or $ArgumentList -notcontains '/norestart' -or
        $ArgumentList -notcontains 'ADDLOCAL=Server,Drivers') { throw 'Unexpected installer arguments.' }
    ++$observed.Installs
    @{ ExitCode = 3010 }
}
function Expect-Refusal($message) {
    try { & $setup | Out-Null } catch {
        if ($_.Exception.Message -notlike "*$message*") { throw }
        return
    }
    throw "Expected setup to report '$message'."
}

& $setup | Out-Null
if ($LASTEXITCODE -ne 0 -or $observed.Installs -ne 0) { throw 'Compatible USB installation was not reused.' }
$version = '6.0.0'
Expect-Refusal 'compatibility'
$version = '5.2.0'
Expect-Refusal 'compatibility'
$version = '5.3.0'
$state = 'Stopped'
Expect-Refusal 'Start the existing'
$state = ''
Expect-Refusal 'Repair the existing'
$binary = $false
$registered = $true
Expect-Refusal 'already lists'
$registered = $false
$signature = 'UnknownError'
Expect-Refusal 'authenticated'
if ($observed.Installs -ne 0) { throw 'Installer ran before the explicit fresh-install path.' }
$signature = 'Valid'
& $setup | Out-Null
if ($LASTEXITCODE -ne 3010 -or $observed.Installs -ne 1) { throw 'Installer restart requirement was lost.' }
exit 0
