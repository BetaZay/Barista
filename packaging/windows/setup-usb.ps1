# Installs the optional transport for a USB radio. No devices are shared here.
$ErrorActionPreference = 'Stop'
$package = Join-Path $PSScriptRoot 'usbipd-win.msi'
$digest = '1c984914aec944de19b64eff232421439629699f8138e3ddc29301175bc6d938'
if ((Get-FileHash -LiteralPath $package).Hash -ne $digest -or
    (Get-AuthenticodeSignature -LiteralPath $package).Status -ne 'Valid') {
    throw 'The bundled USB installer could not be authenticated.'
}
$bin = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'usbipd-win\usbipd.exe'
if ((Test-Path -LiteralPath $bin) -and (Get-Service usbipd -ErrorAction SilentlyContinue)) {
    $version = [version](Get-Item -LiteralPath $bin).VersionInfo.FileVersion
    if ($version.Major -ne 5 -or $version -lt [version]'5.3.0') {
        throw "An existing usbipd-win installation ($version) needs a compatibility review."
    }
    Write-Output "USB support already installed (usbipd-win $version)."
    exit 0
}
$install = Start-Process "$env:SystemRoot\System32\msiexec.exe" -Verb RunAs -WindowStyle Hidden -PassThru -Wait `
    -ArgumentList @('/i', ('"' + $package + '"'), '/qn', '/norestart', 'ADDLOCAL=Server,Drivers')
if ($install.ExitCode -notin 0,3010) { throw "USB installer returned $($install.ExitCode)." }
if ($install.ExitCode -eq 3010) { Write-Output 'USB support installed. Restart Windows to load the driver.' }
else { Write-Output 'USB support installed.' }
