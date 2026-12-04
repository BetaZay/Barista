param(
    [Parameter(Mandatory)][string]$Msi,
    [Parameter(Mandatory)][string]$OnlineMsi,
    [Parameter(Mandatory)][string]$Provision,
    [Parameter(Mandatory)][string]$Setup,
    [Parameter(Mandatory)][string]$Build,
    [Parameter(Mandatory)][string]$Guest,
    [Parameter(Mandatory)][string]$Qemu,
    [Parameter(Mandatory)][string]$Usbipd,
    [Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{40}$')][string]$Source,
    [Parameter(Mandatory)][string]$Manifest
)
$ErrorActionPreference = 'Stop'
$Msi = (Resolve-Path -LiteralPath $Msi).Path
$info = Get-Content -LiteralPath "$Build/build-info"
if ($info.Count -ne 2 -or $info[0] -cne "version=$Version" -or $info[1] -cne "revision=$Source") {
    throw 'CMake build-info does not match the version and commit requested by Continuous'
}
$installer = New-Object -ComObject WindowsInstaller.Installer
function Read-MsiColumn([string]$sql) {
    $view = $db.OpenView($sql)
    [void]$view.Execute()
    while ($record = $view.Fetch()) { $record.StringData(1) }
    [void]$view.Close()
}
# Stream the embedded cabinet members. Checking the staging directory alone
# would accept a stale or incomplete MSI. The guest is over a gigabyte.
function Get-CabinetSha256([string]$path, [string]$member) {
    $process = [Diagnostics.Process]::new()
    $process.StartInfo.FileName = "$env:ProgramFiles/7-Zip/7z.exe"
    $process.StartInfo.UseShellExecute = $false
    $process.StartInfo.RedirectStandardOutput = $true
    foreach ($arg in 'x','-so',$path,$member) { $process.StartInfo.ArgumentList.Add($arg) }
    try {
        [void]$process.Start()
        $digest = [Security.Cryptography.SHA256]::HashData($process.StandardOutput.BaseStream)
        $process.WaitForExit()
        if ($process.ExitCode) { throw "7-Zip could not extract $member" }
        return [Convert]::ToHexString($digest).ToLowerInvariant()
    } finally { $process.Dispose() }
}
$expected = [ordered]@{
    'CM_FP_bin.Barista.exe' = "$Build/app/Barista.exe"
    'CM_FP_bin.barista_cli.exe' = "$Build/app/barista-cli.exe"
    'CM_FP_bin.barista_host.exe' = "$Build/app/barista-host.exe"
    'CM_FP_share.barista.build_info' = "$Build/build-info"
    'CM_FP_runtime.qemu.qemu_system_x86_64.exe' = "$Qemu/qemu-system-x86_64.exe"
    'CM_FP_runtime.usb.usbipd_win.msi' = $Usbipd
    'CM_FP_runtime.update_tools.barista.gpg' = "$PSScriptRoot/../../packaging/windows/barista.gpg"
    'CM_FP_runtime.update_tools.apply_update.ps1' = "$PSScriptRoot/../../packaging/windows/apply-update.ps1"
}
$online = (Resolve-Path -LiteralPath $OnlineMsi).Path
$setupPath = (Resolve-Path -LiteralPath $Setup).Path
$seedDigest = (Get-FileHash -LiteralPath "$Provision/seed.iso").Hash.ToLowerInvariant()
$recipe = Get-Content -LiteralPath "$Provision/recipe.json" -Raw | ConvertFrom-Json
if ($recipe.seedSha256 -cne $seedDigest -or $recipe.version -cne $Version -or $recipe.source -cne $Source) {
    throw 'Provisioning recipe does not match the packaged version, source and seed'
}
$productCodes = foreach ($path in $Msi, $online) {
    $db = $installer.OpenDatabase($path, 0)
    $upgradeFamily = '{B5D551E3-4526-44E6-893E-A71355CB6A7F}'
    if ((Read-MsiColumn "SELECT ``Value`` FROM ``Property`` WHERE ``Property``='ProductName'") -cne 'Barista' -or
        (Read-MsiColumn "SELECT ``Value`` FROM ``Property`` WHERE ``Property``='ProductVersion'") -cne $Version -or
        (Read-MsiColumn "SELECT ``Value`` FROM ``Property`` WHERE ``Property``='UpgradeCode'") -ne $upgradeFamily) {
        throw 'Incorrect MSI product metadata'
    }
    $upgrades = $db.OpenView('SELECT `UpgradeCode`, `VersionMin`, `VersionMax`, `Attributes`, `ActionProperty` FROM `Upgrade`')
    [void]$upgrades.Execute()
    $removesPrevious = $false
    while ($row = $upgrades.Fetch()) {
        $attributes = $row.IntegerData(4)
        # msidbUpgradeAttributesOnlyDetect = 2; VersionMaxInclusive = 512.
        if ($row.StringData(1) -eq $upgradeFamily -and !$row.StringData(2) -and $row.StringData(3) -ceq $Version -and
            !($attributes -band 2) -and ($attributes -band 512) -and $row.StringData(5) -ceq 'WIX_UPGRADE_DETECTED') {
            $removesPrevious = $true
        }
    }
    [void]$upgrades.Close()
    if (!$removesPrevious -or 'RemoveExistingProducts' -notin @(Read-MsiColumn 'SELECT `Action` FROM `InstallExecuteSequence`')) {
        throw 'MSI must remove an earlier or same-version Barista product during upgrade'
    }
    if ('Barista' -notin @(Read-MsiColumn 'SELECT `Name` FROM `ServiceInstall`') -or
        'Barista' -notin @(Read-MsiColumn 'SELECT `Name` FROM `ServiceControl`')) {
        throw 'Barista service registration is missing'
    }
    $shortcut = $db.OpenView('SELECT `Directory_`, `Name`, `Target`, `Arguments` FROM `Shortcut` WHERE `Shortcut`=''UNINSTALL''')
    [void]$shortcut.Execute()
    $row = $shortcut.Fetch()
    if (!$row -or $row.StringData(1) -cne 'PROGRAM_MENU_FOLDER' -or
        ($row.StringData(2) -split '\|')[-1] -cne 'Uninstall Barista' -or
        $row.StringData(3) -cne '[SystemFolder]msiexec.exe' -or $row.StringData(4) -cne '/x [ProductCode]') {
        throw 'Missing Start menu uninstaller for this MSI product'
    }
    [void]$shortcut.Close()
    if (Read-MsiColumn 'SELECT `Value` FROM `Property` WHERE `Property`=''ARPNOREMOVE'' OR `Property`=''ARPSYSTEMCOMPONENT''') {
        throw 'Barista must be removable through Windows Installed apps'
    }
    $files = @(Read-MsiColumn 'SELECT `FileName` FROM `File`') | ForEach-Object { ($_ -split '\|')[-1] }
    foreach ($name in 'Qt6Core.dll','Qt6Widgets.dll','Qt6Multimedia.dll','Qt6Svg.dll','qwindows.dll',
        'msvcp140.dll','vcruntime140.dll','vcruntime140_1.dll','bios-256k.bin','setup-usb.ps1') {
        if ($name -notin $files) { throw "Missing runtime dependency: $name" }
    }
    $updateFiles = @(Read-MsiColumn 'SELECT `File` FROM `File`')
    foreach ($member in 'gpgv.exe','libassuan_9.dll','libgcrypt_20.dll','libgpg_error_0.dll','libnpth_0.dll','zlib1.dll') {
        if ("CM_FP_runtime.update_tools.$member" -notin $updateFiles) { throw "Missing updater dependency: $member" }
    }

    if ($path -eq $online) {
        if ($files -match '\.qcow2$') { throw 'Online package must not contain a guest disk' }
        $remove = Read-MsiColumn 'SELECT `FileName` FROM `RemoveFile`' | ForEach-Object { ($_ -split '\|')[-1] }
        if ("guest-$seedDigest.qcow2" -notin $remove) { throw 'Online package must remove its generated guest' }
        $specific = @{
            'CM_FP_runtime.qemu.qemu_img.exe' = "$Qemu/qemu-img.exe"
            'CM_FP_runtime.provision.recipe.json' = "$Provision/recipe.json"
            'CM_FP_runtime.provision.seed.iso' = "$Provision/seed.iso"
            'CM_FP_runtime.provision.provision_guest.ps1' = "$PSScriptRoot/../../packaging/windows/provision-guest.ps1"
        }
    } else {
        if ('seed.iso' -in $files) { throw 'Offline package unexpectedly contains an online provisioning seed' }
        $specific = @{ 'CM_FP_runtime.guest.qcow2' = $Guest }
    }
    foreach ($entry in ($expected + $specific).GetEnumerator()) {
        $payload = Get-CabinetSha256 $path $entry.Key
        if ($payload -ne (Get-FileHash -LiteralPath $entry.Value).Hash) { throw "Packaged bytes differ for $($entry.Key)" }
        if ($entry.Key -eq 'CM_FP_runtime.guest.qcow2') { $guestDigest = $payload }
        Write-Host "$($entry.Key) $payload"
    }
    Read-MsiColumn "SELECT ``Value`` FROM ``Property`` WHERE ``Property``='ProductCode'"
}
if ($productCodes.Count -ne 2 -or $productCodes[0] -eq $productCodes[1]) { throw 'MSI variants must have different ProductCodes' }

$assembly = [Reflection.Assembly]::LoadFile($setupPath)
$embedded = $assembly.GetManifestResourceStream('BaristaSetup.BaristaOnline.msi')
if (!$embedded) { throw 'BaristaSetup.exe is missing its embedded online MSI' }
try { $embeddedHash = (Get-FileHash -InputStream $embedded -Algorithm SHA256).Hash }
finally { $embedded.Dispose() }
if ($embeddedHash -cne (Get-FileHash -LiteralPath $online).Hash) { throw 'Setup does not embed the verified online MSI' }
[ordered]@{
    version = $Version
    source = $Source.ToLowerInvariant()
    guest_sha256 = $guestDigest
    msi_sha256 = (Get-FileHash -LiteralPath $Msi).Hash.ToLowerInvariant()
    setup_sha256 = (Get-FileHash -LiteralPath $Setup).Hash.ToLowerInvariant()
} | ConvertTo-Json | Set-Content -LiteralPath $Manifest -Encoding utf8NoBOM
