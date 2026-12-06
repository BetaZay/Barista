param(
    [Parameter(Mandatory)][string]$OnlineMsi,
    [Parameter(Mandatory)][string]$Provision,
    [Parameter(Mandatory)][string]$Setup,
    [Parameter(Mandatory)][string]$Build,
    [Parameter(Mandatory)][string]$Qemu,
    [Parameter(Mandatory)][string]$Usbipd,
    [Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{40}$')][string]$Source,
    [Parameter(Mandatory)][string]$Manifest
)
$ErrorActionPreference = 'Stop'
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
# Read the embedded cabinet members to verify what users actually receive.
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
    'CM_FP_runtime.qemu.qemu_img.exe' = "$Qemu/qemu-img.exe"
    'CM_FP_runtime.provision.recipe.json' = "$Provision/recipe.json"
    'CM_FP_runtime.provision.backend_seed.iso' = "$Provision/seed.iso"
    'CM_FP_runtime.provision.provision_guest.ps1' = "$PSScriptRoot/../../packaging/windows/provision-guest.ps1"
}
$online = (Resolve-Path -LiteralPath $OnlineMsi).Path
$setupPath = (Resolve-Path -LiteralPath $Setup).Path
$seedDigest = (Get-FileHash -LiteralPath "$Provision/seed.iso").Hash.ToLowerInvariant()
$recipe = Get-Content -LiteralPath "$Provision/recipe.json" -Raw | ConvertFrom-Json
if ($recipe.backendId -cnotmatch '^[0-9a-f]{64}$' -or $recipe.seedSha256 -cne $seedDigest -or
    $recipe.version -cne $Version -or $recipe.source -cne $Source) {
    throw 'Provisioning recipe does not match the packaged version, source and seed'
}
if ($null -ne $recipe.PSObject.Properties['environmentId'] -and $recipe.environmentId -cnotmatch '^[0-9a-f]{64}$') {
    throw 'Invalid base environment identity'
}
function Assert-OnlineMsi([string]$path) {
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
    $sequence = @{}
    $actions = $db.OpenView('SELECT `Action`, `Sequence` FROM `InstallExecuteSequence`')
    [void]$actions.Execute()
    while ($row = $actions.Fetch()) { $sequence[$row.StringData(1)] = $row.IntegerData(2) }
    [void]$actions.Close()
    $previousRoot = Read-MsiColumn 'SELECT `Name` FROM `RegLocator` WHERE `Signature_`=''FindInstallLocation'''
    if ($previousRoot -cne 'InstallLocation' -or $sequence.FindRelatedProducts -ge $sequence.AppSearch) {
        throw 'MSI must find the previous Barista product before looking up its installation directory'
    }
    if (!$removesPrevious -or !$sequence.InstallExecute -or $sequence.RemoveExistingProducts -le $sequence.InstallExecute -or
        $sequence.RemoveExistingProducts -ge $sequence.InstallFinalize) {
        throw 'The incoming guest must be registered before previous-product removal, inside the upgrade transaction'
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

    if ($files -match '\.qcow2$') { throw 'Online package must not contain a guest disk' }
    $diskName = "guest-$($recipe.backendId).qcow2"
    $owners = @{ $diskName = 'BaristaGuestDisk'; 'backend-candidate.qcow2' = 'CM_CP_runtime.provision.backend_seed.iso' }
    if ($recipe.environmentId) {
        $owners["environment-$($recipe.environmentId).qcow2"] = 'BaristaBaseEnvironment'
        $view = $db.OpenView('SELECT `Root`, `Key`, `Name`, `Component_` FROM `Registry` WHERE `Registry`=''BaristaBaseRegistration''')
        [void]$view.Execute()
        $base = $view.Fetch()
        if (!$base -or $base.IntegerData(1) -ne 2 -or $base.StringData(2) -cne 'Software\Barista\BaseEnvironments' -or
            $base.StringData(3) -cne $recipe.environmentId -or $base.StringData(4) -cne 'BaristaBaseEnvironment' -or
            (Read-MsiColumn 'SELECT `KeyPath` FROM `Component` WHERE `Component`=''BaristaBaseEnvironment''') -cne 'BaristaBaseRegistration') {
            throw 'The cached environment must have its own registry key path'
        }
        [void]$view.Close()
    }
    $cleanup = $db.OpenView('SELECT `Component_`, `FileName`, `DirProperty`, `InstallMode` FROM `RemoveFile`')
    [void]$cleanup.Execute()
    $diskRemovals = @(while ($row = $cleanup.Fetch()) {
        $name = ($row.StringData(2) -split '\|')[-1]
        if ($row.StringData(3) -ceq 'CM_DP_runtime' -and $name -like '*.qcow2') {
            if (!$owners.ContainsKey($name) -or $row.StringData(1) -cne $owners[$name] -or $row.IntegerData(4) -ne 2) {
                throw "Invalid uninstall ownership for $name"
            }
            $name
        }
    })
    [void]$cleanup.Close()
    if (Compare-Object @($owners.Keys) $diskRemovals -CaseSensitive) {
        throw 'Guest uninstall rules differ from the files owned by this recipe'
    }
    $legacy = @($recipe.compatibleSeedSha256 | Where-Object { $_ -and $_ -cne $recipe.backendId })
    if ('MoveFile' -in @(Read-MsiColumn 'SELECT `Name` FROM `_Tables`')) {
        $moves = $db.OpenView('SELECT `Component_`, `SourceName`, `DestName`, `SourceFolder`, `DestFolder`, `Options` FROM `MoveFile`')
        [void]$moves.Execute()
        $migrated = @(while ($row = $moves.Fetch()) {
            if ($row.StringData(1) -cne 'BaristaGuestDisk' -or ($row.StringData(3) -split '\|')[-1] -cne $diskName -or
                $row.StringData(4) -cne 'CM_DP_runtime' -or $row.StringData(5) -cne 'CM_DP_runtime' -or
                $row.IntegerData(6) -ne 1) { throw 'Invalid legacy guest migration' }
            # SourceName in MoveFile stores the long filename directly.
            $row.StringData(2)
        })
        [void]$moves.Close()
    } else { $migrated = @() }
    $expectedMoves = @($legacy | ForEach-Object { "guest-$_.qcow2" })
    if (Compare-Object $migrated $expectedMoves -CaseSensitive) { throw 'Legacy migrations differ from the verified seeds in the recipe' }
    foreach ($entry in $expected.GetEnumerator()) {
        $payload = Get-CabinetSha256 $path $entry.Key
        if ($payload -ne (Get-FileHash -LiteralPath $entry.Value).Hash) { throw "Packaged bytes differ for $($entry.Key)" }
        Write-Host "$($entry.Key) $payload"
    }
}

Assert-OnlineMsi $online
$assembly = [Reflection.Assembly]::LoadFile($setupPath)
$embedded = $assembly.GetManifestResourceStream('BaristaSetup.BaristaOnline.msi')
if (!$embedded) { throw 'BaristaSetup.exe is missing its embedded online MSI' }
try { $embeddedHash = (Get-FileHash -InputStream $embedded -Algorithm SHA256).Hash }
finally { $embedded.Dispose() }
if ($embeddedHash -cne (Get-FileHash -LiteralPath $online).Hash) { throw 'Setup does not embed the verified online MSI' }
[ordered]@{
    version = $Version
    source = $Source.ToLowerInvariant()
    seed_sha256 = $seedDigest
    setup_sha256 = (Get-FileHash -LiteralPath $Setup).Hash.ToLowerInvariant()
} | ConvertTo-Json | Set-Content -LiteralPath $Manifest -Encoding utf8NoBOM
