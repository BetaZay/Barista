# Installs the optional transport for a USB radio. No devices are shared here.
$ErrorActionPreference = 'Stop'
$package = Join-Path $PSScriptRoot 'usbipd-win.msi'
$digest = '1c984914aec944de19b64eff232421439629699f8138e3ddc29301175bc6d938'
$bin = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'usbipd-win\usbipd.exe'
$installed = Test-Path -LiteralPath $bin -PathType Leaf
$service = Get-Service usbipd -ErrorAction SilentlyContinue
if ($installed -or $service) {
    if (!$installed -or !$service) {
        throw 'Repair the existing usbipd-win installation in Windows Settings before continuing.'
    }
    $version = [version](Get-Item -LiteralPath $bin).VersionInfo.FileVersion
    if ($version.Major -ne 5 -or $version -lt [version]'5.3.0') {
        throw "An existing usbipd-win installation ($version) needs a compatibility review."
    }
    if ($service.Status -ne 'Running') {
        throw 'Start the existing usbipd service in Windows Services before continuing.'
    }
    Write-Output "USB support already installed (usbipd-win $version)."
    exit 0
}
# A custom or damaged installation can still have an MSI registration even
# when both the default executable and service are missing.
$products = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*',
    'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*' -ErrorAction SilentlyContinue
if ($products | Where-Object { $_.DisplayName -like 'usbipd-win*' }) {
    throw 'Windows already lists usbipd-win as installed. Repair it in Windows Settings before continuing.'
}
if ((Get-FileHash -LiteralPath $package).Hash -ne $digest -or
    (Get-AuthenticodeSignature -LiteralPath $package).Status -ne 'Valid') {
    throw 'The bundled USB installer could not be authenticated.'
}
$install = Start-Process "$env:SystemRoot\System32\msiexec.exe" -Verb RunAs -WindowStyle Hidden -PassThru -Wait `
    -ArgumentList @('/i', ('"' + $package + '"'), '/qn', '/norestart', 'ADDLOCAL=Server,Drivers')
if ($install.ExitCode -notin 0,3010) { throw "USB installer returned $($install.ExitCode)." }
if ($install.ExitCode -eq 3010) { Write-Output 'USB support installed. Restart Windows to load the driver.'; exit 3010 }
else { Write-Output 'USB support installed.' }
