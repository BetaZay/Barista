param(
    [Parameter(Mandatory)][string]$Msi,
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
$db = $installer.OpenDatabase($Msi, 0)
function Read-MsiColumn([string]$sql) {
    $view = $db.OpenView($sql)
    [void]$view.Execute()
    while ($record = $view.Fetch()) { $record.StringData(1) }
    [void]$view.Close()
}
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
$files = @(Read-MsiColumn 'SELECT `FileName` FROM `File`') | ForEach-Object { ($_ -split '\|')[-1] }
foreach ($name in 'Qt6Core.dll','Qt6Widgets.dll','Qt6Multimedia.dll','Qt6Svg.dll','qwindows.dll',
    'msvcp140.dll','vcruntime140.dll','vcruntime140_1.dll','bios-256k.bin','setup-usb.ps1') {
    if ($name -notin $files) { throw "Missing runtime dependency: $name" }
}

# Stream the embedded cabinet members. Checking the staging directory alone
# would accept a stale or incomplete MSI. The guest is over a gigabyte.
function Get-CabinetSha256([string]$member) {
    $process = [Diagnostics.Process]::new()
    $process.StartInfo.FileName = "$env:ProgramFiles/7-Zip/7z.exe"
    $process.StartInfo.UseShellExecute = $false
    $process.StartInfo.RedirectStandardOutput = $true
    foreach ($arg in 'x','-so',$Msi,$member) { $process.StartInfo.ArgumentList.Add($arg) }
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
    'CM_FP_runtime.guest.qcow2' = $Guest
    'CM_FP_runtime.qemu.qemu_system_x86_64.exe' = "$Qemu/qemu-system-x86_64.exe"
    'CM_FP_runtime.usb.usbipd_win.msi' = $Usbipd
}
foreach ($entry in $expected.GetEnumerator()) {
    $payload = Get-CabinetSha256 $entry.Key
    if ($payload -ne (Get-FileHash -LiteralPath $entry.Value).Hash) { throw "Packaged bytes differ for $($entry.Key)" }
    if ($entry.Key -eq 'CM_FP_runtime.guest.qcow2') { $guestDigest = $payload }
    Write-Host "$($entry.Key) $payload"
}
[ordered]@{
    version = $Version
    source = $Source.ToLowerInvariant()
    guest_sha256 = $guestDigest
    msi_sha256 = (Get-FileHash -LiteralPath $Msi).Hash.ToLowerInvariant()
    setup_sha256 = (Get-FileHash -LiteralPath $Setup).Hash.ToLowerInvariant()
} | ConvertTo-Json | Set-Content -LiteralPath $Manifest -Encoding utf8NoBOM
