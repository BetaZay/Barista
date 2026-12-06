param(
    [Parameter(Mandatory)][string]$OnlineMsi,
    [Parameter(Mandatory)][string]$Setup,
    [Parameter(Mandatory)][string]$Version
)
$ErrorActionPreference = 'Stop'
$OnlineMsi = (Resolve-Path -LiteralPath $OnlineMsi).Path
$out = Split-Path -Parent $OnlineMsi
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'This machine-wide install test requires a disposable GitHub-hosted Windows runner'
}
if (Get-Service -Name Barista -ErrorAction SilentlyContinue) { throw 'Expected a clean runner without a Barista service' }

function Invoke-Installer([string]$action, [string]$package, [string]$log, [int[]]$expected = @(0,3010), [string]$InstallRoot) {
    $arguments = "$action `"$package`" /qn /norestart /L*v `"$out/$log`""
    if ($InstallRoot) { $arguments += " INSTALL_ROOT=`"$InstallRoot`"" }
    $process = Start-Process msiexec.exe -ArgumentList $arguments -WindowStyle Hidden -Wait -PassThru
    if ($process.ExitCode -notin $expected) { throw "Windows Installer returned $($process.ExitCode); see $log" }
}
# Give an actual copy of the production MSI a distinct identity in the same upgrade family.
# An alternate backend fixture gives only its generated runtime disk an older identity.
function New-UpgradeFixture([string]$path, [switch]$FailAfterRemoval, [string]$OlderBackend) {
    [IO.File]::Copy($OnlineMsi, $path)
    $installer = New-Object -ComObject WindowsInstaller.Installer
    $db = $installer.OpenDatabase($path, 1)
    $product = [guid]::NewGuid().ToString('B').ToUpperInvariant()
    $package = [guid]::NewGuid().ToString('B').ToUpperInvariant()
    try {
        $queries = @("UPDATE ``Property`` SET ``Value``='$product' WHERE ``Property``='ProductCode'")
        if ($OlderBackend) {
            if ($OlderBackend -cnotmatch '^[0-9a-f]{64}$') { throw 'Expected a backend digest for the MSI fixture' }
            $guid = [guid]::NewGuid().ToString('B').ToUpperInvariant()
            $queries += "UPDATE ``Component`` SET ``ComponentId``='$guid' WHERE ``Component``='BaristaGuestDisk'"
            $queries += "UPDATE ``Registry`` SET ``Name``='$OlderBackend' WHERE ``Registry``='BaristaGuestRegistration'"
            $queries += "UPDATE ``RemoveFile`` SET ``FileName``='OLDGUEST.QCW|guest-$OlderBackend.qcow2' WHERE ``FileKey``='BaristaProvisionedGuest'"
        }
        if ($FailAfterRemoval) {
            $view = $db.OpenView('SELECT `Sequence` FROM `InstallExecuteSequence` WHERE `Action`=''RemoveExistingProducts''')
            [void]$view.Execute()
            $removal = $view.Fetch()
            $afterRemoval = $removal.IntegerData(1) + 1
            [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($removal)
            [void]$view.Close()
            [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($view)
            $queries += "INSERT INTO ``CustomAction`` (``Action``, ``Type``, ``Target``) VALUES ('BaristaRollbackTest', 19, 'Intentional rollback test')"
            $queries += "INSERT INTO ``InstallExecuteSequence`` (``Action``, ``Condition``, ``Sequence``) VALUES ('BaristaRollbackTest', 'NOT Installed', $afterRemoval)"
        }
        foreach ($sql in $queries) {
            $view = $db.OpenView($sql)
            try { [void]$view.Execute() } finally {
                [void]$view.Close()
                [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($view)
            }
        }
        $summary = $db.SummaryInformation(1)
        $summary.Property(9) = $package
        [void]$summary.Persist()
        [void]$db.Commit()
    } finally {
        if ($summary) { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($summary) }
        [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($db)
        [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($installer)
    }
}
$setupExe = (Resolve-Path -LiteralPath $Setup).Path
$shortcutPath = Join-Path ([Environment]::GetFolderPath('CommonPrograms')) 'Barista/Uninstall Barista.lnk'
function Invoke-Setup([string]$mode) {
    $process = Start-Process -FilePath $setupExe -ArgumentList $mode -WindowStyle Hidden -Wait -PassThru
    if ($process.ExitCode -notin 0,3010) { throw "Barista Setup $mode returned $($process.ExitCode)" }
}
function Assert-Removed([string]$registration, [string]$runtimePath) {
    foreach ($path in $registration, $shortcutPath, $runtimePath) {
        if (Test-Path -LiteralPath $path) {
            if ($path -eq $runtimePath) {
                Get-ChildItem -LiteralPath $path -Force -Recurse | ForEach-Object { Write-Host $_.FullName }
            }
            throw "Online uninstall left $path"
        }
    }
}
function Assert-RemovalRegistration([string]$package) {
    $db = (New-Object -ComObject WindowsInstaller.Installer).OpenDatabase($package, 0)
    $view = $db.OpenView('SELECT `Value` FROM `Property` WHERE `Property`=''ProductCode''')
    [void]$view.Execute()
    $product = $view.Fetch()
    $code = $product.StringData(1)
    [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($product)
    [void]$view.Close()
    [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($view)
    [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($db)
    $arp = "HKLM:/Software/Microsoft/Windows/CurrentVersion/Uninstall/$code"
    $entry = Get-ItemProperty -LiteralPath $arp
    if ($entry.DisplayName -cne 'Barista' -or $entry.WindowsInstaller -ne 1 -or $entry.NoRemove -or
        $entry.SystemComponent -or !$entry.UninstallString) { throw 'Barista is missing from Installed apps' }
    if (!(Test-Path -LiteralPath $shortcutPath -PathType Leaf)) { throw 'Uninstall Barista shortcut is missing' }
    $link = (New-Object -ComObject WScript.Shell).CreateShortcut($shortcutPath)
    if ($link.TargetPath -notin "$env:WINDIR\System32\msiexec.exe","$env:WINDIR\SysWOW64\msiexec.exe" -or
        $link.Arguments -ine "/x $code") { throw 'Uninstall shortcut points to an unexpected product' }
    return $arp
}
$installed = $null
$customRoot = Join-Path $env:ProgramFiles 'Barista CI custom location'
$runtime = Join-Path $customRoot 'runtime'
$cli = Join-Path $customRoot 'bin/barista-cli.exe'
$sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
$profileDir = "$env:windir/ServiceProfiles/LocalService/AppData/Local/barista-host/users/$sid"
$profileMarker = Join-Path $profileDir ('uninstall-check-' + [guid]::NewGuid().ToString('N'))
$previous = Join-Path $out 'windows-install-previous.msi'
$older = Join-Path $out 'windows-install-older-backend.msi'
$failing = Join-Path $out 'windows-install-failing.msi'
try {
    New-UpgradeFixture $previous
    New-UpgradeFixture $failing -FailAfterRemoval
    $olderBackend = 'a' * 64
    New-UpgradeFixture $older -OlderBackend $olderBackend
    Invoke-Installer '/i' $older 'windows-install-older-backend.log' -InstallRoot $customRoot
    $installed = $older
    $olderArp = Assert-RemovalRegistration $older
    $recipe = Get-Content -Raw -LiteralPath "$runtime/provision/recipe.json" | ConvertFrom-Json
    if (Get-ChildItem -LiteralPath $runtime -Filter '*.qcow2') { throw 'Fresh online setup already contains a guest' }
    if ($recipe.environmentId) {
        $environment = "$runtime/environment-$($recipe.environmentId).qcow2"
        [IO.File]::WriteAllText($environment, 'reusable Ubuntu environment')
    }
    $olderGuest = "$runtime/guest-$olderBackend.qcow2"
    [IO.File]::WriteAllText($olderGuest, 'old backend')
    Invoke-Installer '/i' $failing 'windows-install-backend-rollback.log' @(1603)
    if ((Assert-RemovalRegistration $older) -cne $olderArp -or
        [IO.File]::ReadAllText($olderGuest) -cne 'old backend' -or
        ($environment -and [IO.File]::ReadAllText($environment) -cne 'reusable Ubuntu environment')) {
        throw 'Backend upgrade rollback failed to restore the previous runtime and environment'
    }
    Invoke-Installer '/i' $previous 'windows-install-previous.log' -InstallRoot $customRoot
    $installed = $previous
    if ((Test-Path -LiteralPath $olderArp) -or (Test-Path -LiteralPath $olderGuest) -or
        ($environment -and [IO.File]::ReadAllText($environment) -cne 'reusable Ubuntu environment')) {
        throw 'A backend upgrade must retire the previous runtime and retain its shared environment'
    }
    $previousArp = Assert-RemovalRegistration $previous
    $previousRecipe = Get-Content -Raw -LiteralPath "$runtime/provision/recipe.json" | ConvertFrom-Json
    $generated = "$runtime/guest-$($previousRecipe.backendId).qcow2"
    [IO.File]::WriteAllText($generated, 'existing Linux environment')
    Invoke-Installer '/i' $failing 'windows-install-rollback.log' @(1603)
    if ((Assert-RemovalRegistration $previous) -cne $previousArp -or
        !(Get-Service Barista -ErrorAction SilentlyContinue) -or
        [IO.File]::ReadAllText($generated) -cne 'existing Linux environment') {
        throw 'A rolled-back upgrade failed to restore the previous product, service and guest'
    }
    # Change bytes without changing the PE version resource. A same-version host update
    # must refresh Barista's binaries even when its guest stays the same.
    $cliHash = (Get-FileHash -LiteralPath $cli).Hash
    $previousCli = [IO.File]::Open($cli, 'Append', 'Write', 'None')
    try { $previousCli.WriteByte(0) } finally { $previousCli.Dispose() }
    Invoke-Installer '/i' $OnlineMsi 'windows-install-upgrade.log'
    $installed = $OnlineMsi
    if ((Test-Path -LiteralPath $previousArp) -or (Get-FileHash -LiteralPath $cli).Hash -cne $cliHash -or
        [IO.File]::ReadAllText($generated) -cne 'existing Linux environment') {
        throw 'The MSI upgrade must replace the previous host and reuse its guest at its original location'
    }
    [IO.File]::Delete($generated)
    if ($environment) {
        if ([IO.File]::ReadAllText($environment) -cne 'reusable Ubuntu environment') { throw 'Frontend upgrade lost its environment' }
        [IO.File]::Delete($environment)
    }
    [void][IO.Directory]::CreateDirectory($profileDir)
    [IO.File]::WriteAllText($profileMarker, 'saved user profile')
    $onlineArp = Assert-RemovalRegistration $OnlineMsi
    $service = Get-CimInstance Win32_Service -Filter "Name='Barista'"
    if (!$service -or $service.StartMode -ne 'Manual' -or $service.StartName -ne 'NT AUTHORITY\LocalService') {
        throw 'The installed service is missing or has unexpected startup/account settings'
    }
    # The packaged binaries need to work without the SDK and development tools.
    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    Remove-Item Env:QT_PLUGIN_PATH -ErrorAction SilentlyContinue
    $actual = & $cli --version
    if ($LASTEXITCODE -ne 0 -or $actual -cne "Barista $Version") { throw "Installed CLI version mismatch: $actual" }
    $emulator = & "$runtime/qemu/qemu-system-x86_64.exe" --version
    if ($LASTEXITCODE -ne 0 -or $emulator[0] -notmatch '^QEMU emulator version 10\.1\.0\b') { throw 'Installed QEMU runtime did not load' }
    $imageTool = & "$runtime/qemu/qemu-img.exe" --version
    if ($LASTEXITCODE -ne 0 -or $imageTool[0] -notmatch '^qemu-img version 10\.1\.0\b') { throw 'Installed qemu-img did not load' }
    $gpg = & "$runtime/update-tools/gpgv.exe" --version
    if ($LASTEXITCODE -ne 0 -or $gpg[0] -notmatch '^gpgv \(GnuPG\) ') { throw 'Installed update signature verifier did not load' }
    foreach ($name in 'recipe.json', 'provision-guest.ps1', 'backend-seed.iso') {
        if (!(Test-Path -LiteralPath "$runtime/provision/$name" -PathType Leaf)) { throw "Online setup omitted $name" }
    }
    $recipe = Get-Content -LiteralPath "$runtime/provision/recipe.json" -Raw | ConvertFrom-Json
    $seedDigest = (Get-FileHash -LiteralPath "$runtime/provision/backend-seed.iso").Hash.ToLowerInvariant()
    if ($seedDigest -cne $recipe.seedSha256) { throw 'Installed seed checksum differs from the recipe' }
    if ($recipe.backendId -cnotmatch '^[0-9a-f]{64}$' -or $recipe.backendId -cne $previousRecipe.backendId) {
        throw 'Installed guest identity differs from its previous backend'
    }
    $report = & $cli --diagnostics
    if ($LASTEXITCODE -ne 0 -or !($report -match '^Windows Hypervisor Platform: ')) { throw 'Installed CLI could not report hypervisor availability' }
    $whpx = $report -contains 'Windows Hypervisor Platform: present'
    if ($whpx) {
        & "$env:SystemRoot/System32/WindowsPowerShell/v1.0/powershell.exe" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "$runtime/provision/provision-guest.ps1"
        if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $generated -PathType Leaf)) { throw 'First-launch provisioning failed' }
        & $cli --initialize-guest
        if ($LASTEXITCODE) { throw 'Installed service could not start the locally built guest' }
    } else {
        Write-Host 'WHPX unavailable. Checking MSI cleanup with a fixture disk.'
        [IO.File]::WriteAllText($generated, 'test')
        if ($environment) { [IO.File]::WriteAllText($environment, 'test') }
    }
    [IO.File]::WriteAllText("$runtime/provision/download.partial", 'test')
    Invoke-Setup '--uninstall-only'
    $installed = $null
    Assert-Removed $onlineArp $runtime
    Invoke-Setup '--install-only'
    $installed = $OnlineMsi
    $onlineArp = Assert-RemovalRegistration $OnlineMsi
    $runtime = "$env:ProgramFiles/Barista/runtime"
    $generated = "$runtime/guest-$($recipe.backendId).qcow2"
    [IO.File]::WriteAllText($generated, 'test')
    if ($recipe.environmentId) { [IO.File]::WriteAllText("$runtime/environment-$($recipe.environmentId).qcow2", 'test') }
    [IO.File]::WriteAllText("$runtime/backend-candidate.qcow2", 'test')
    [IO.File]::WriteAllText("$runtime/provision/update-console.log", 'test')
    [IO.File]::WriteAllText("$runtime/provision/update-result.txt", 'test')
    [IO.File]::WriteAllText("$runtime/provision/download.partial", 'test')
    Invoke-Installer '/x' $OnlineMsi 'windows-install-remove.log'
    $installed = $null
    Assert-Removed $onlineArp $runtime
    if ([IO.File]::ReadAllText($profileMarker) -cne 'saved user profile') { throw 'The saved GamePad profile was changed' }
} finally {
    if ($installed) { Invoke-Installer '/x' $installed 'windows-install-remove.log' }
    [IO.File]::Delete($profileMarker)
    [IO.File]::Delete($previous)
    [IO.File]::Delete($older)
    [IO.File]::Delete($failing)
}
if (Get-Service -Name Barista -ErrorAction SilentlyContinue) { throw 'Windows Installer left the service registered' }
