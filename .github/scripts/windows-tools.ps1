param([Parameter(Mandatory)][string]$Tools)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
[void][IO.Directory]::CreateDirectory($Tools)
$Tools = (Resolve-Path -LiteralPath $Tools).Path

# Use the versions exercised by the physical Windows trial. Keep installers
# as build inputs; extracting QEMU and embedding usbipd installs no drivers.
$qemuSetup = Join-Path $Tools 'qemu-w64-setup-20250826.exe'
Invoke-WebRequest 'https://qemu.weilnetz.de/w64/2025/qemu-w64-setup-20250826.exe' -OutFile $qemuSetup
$qemuDigest = '5e6b88318ab1233e6d9cea187f657a8d69c5007fbaaee18c57383abbadf080c2731ccdcfe5c12b021b344b285b4bf2d69f6c80124714a2ac7d5f6a46b7297ccc'
if ((Get-FileHash $qemuSetup -Algorithm SHA512).Hash -ne $qemuDigest) { throw 'Unexpected QEMU 10.1.0 installer' }
$qemu = Join-Path $Tools 'qemu'
& "$env:ProgramFiles/7-Zip/7z.exe" x -y "-o$qemu" $qemuSetup 'qemu-system-x86_64.exe' 'qemu-img.exe' '*.dll' 'COPYING*' 'share\*.bin' 'share\*.rom'
& "$qemu/qemu-system-x86_64.exe" --version

$usbipd = Join-Path $Tools 'usbipd-win_5.3.0_x64.msi'
Invoke-WebRequest 'https://github.com/dorssel/usbipd-win/releases/download/v5.3.0/usbipd-win_5.3.0_x64.msi' -OutFile $usbipd
if ((Get-FileHash $usbipd).Hash -ne '1c984914aec944de19b64eff232421439629699f8138e3ddc29301175bc6d938') { throw 'Unexpected usbipd-win 5.3.0 installer' }

python -m pip install --disable-pip-version-check aqtinstall==3.3.0
python -m aqt install-qt windows desktop 6.8.3 win64_msvc2022_64 -O "$Tools/qt" -m qtmultimedia
$qt = "$Tools/qt/6.8.3/msvc2022_64"

$wix = Join-Path $Tools 'wix'
dotnet tool install wix --tool-path $wix --version 4.0.6
Push-Location $wix
try { & "$wix/wix.exe" extension add WixToolset.UI.wixext/4.0.6 } finally { Pop-Location }
$wixUi = (Resolve-Path "$wix/.wix/extensions/WixToolset.UI.wixext/4.0.6/wixext4/WixToolset.UI.wixext.dll").Path
@("$qt/bin", $wix) >> $env:GITHUB_PATH
@("CMAKE_PREFIX_PATH=$qt", "QT_PLUGIN_PATH=$qt/plugins", "BARISTA_QEMU=$qemu",
  "BARISTA_USBIPD_MSI=$usbipd", "BARISTA_WIX=$wix/wix.exe", "BARISTA_WIX_UI=$wixUi") >> $env:GITHUB_ENV
