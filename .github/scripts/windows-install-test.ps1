param(
    [Parameter(Mandatory)][string]$Msi,
    [Parameter(Mandatory)][string]$OnlineMsi,
    [Parameter(Mandatory)][string]$Setup,
    [Parameter(Mandatory)][string]$Version
)
$ErrorActionPreference = 'Stop'
$Msi = (Resolve-Path -LiteralPath $Msi).Path
$OnlineMsi = (Resolve-Path -LiteralPath $OnlineMsi).Path
$out = Split-Path -Parent $Msi
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'This machine-wide install test requires a disposable GitHub-hosted Windows runner'
}
if (Get-Service -Name Barista -ErrorAction SilentlyContinue) { throw 'Expected a clean runner without a Barista service' }

function Invoke-Installer([string]$action, [string]$package, [string]$log) {
    $process = Start-Process msiexec.exe -ArgumentList "$action `"$package`" /qn /norestart /L*v `"$out/$log`"" -WindowStyle Hidden -Wait -PassThru
    if ($process.ExitCode -notin 0,3010) { throw "Windows Installer returned $($process.ExitCode); see $log" }
}
$setupExe = (Resolve-Path -LiteralPath $Setup).Path
$shortcutPath = Join-Path ([Environment]::GetFolderPath('CommonPrograms')) 'Barista/Uninstall Barista.lnk'
function Invoke-Setup([string]$mode) {
    $process = Start-Process -FilePath $setupExe -ArgumentList $mode -WindowStyle Hidden -Wait -PassThru
    if ($process.ExitCode -notin 0,3010) { throw "Barista Setup $mode returned $($process.ExitCode)" }
}
function Assert-RemovalRegistration([string]$package) {
    $db = (New-Object -ComObject WindowsInstaller.Installer).OpenDatabase($package, 0)
    $view = $db.OpenView('SELECT `Value` FROM `Property` WHERE `Property`=''ProductCode''')
    [void]$view.Execute()
    $code = $view.Fetch().StringData(1)
    [void]$view.Close()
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
Invoke-Setup '--install-only'
$installed = $OnlineMsi
$runtime = "$env:ProgramFiles/Barista/runtime"
$cli = "$env:ProgramFiles/Barista/bin/barista-cli.exe"
$sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
$profileDir = "$env:windir/ServiceProfiles/LocalService/AppData/Local/barista-host/users/$sid"
$profileMarker = Join-Path $profileDir ('uninstall-check-' + [guid]::NewGuid().ToString('N'))
try {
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
    if (Get-ChildItem -LiteralPath $runtime -Filter '*.qcow2') { throw 'Fresh online setup already contains a guest' }
    foreach ($name in 'recipe.json', 'provision-guest.ps1', 'seed.iso') {
        if (!(Test-Path -LiteralPath "$runtime/provision/$name" -PathType Leaf)) { throw "Online setup omitted $name" }
    }
    $recipe = Get-Content -LiteralPath "$runtime/provision/recipe.json" -Raw | ConvertFrom-Json
    $seedDigest = (Get-FileHash -LiteralPath "$runtime/provision/seed.iso").Hash.ToLowerInvariant()
    if ($seedDigest -cne $recipe.seedSha256) { throw 'Installed seed checksum differs from the recipe' }
    $generated = "$runtime/guest-$seedDigest.qcow2"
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
    }
    [IO.File]::WriteAllText("$runtime/provision/download.partial", 'test')
    Invoke-Installer '/i' $Msi 'windows-install-upgrade.log'
    $installed = $Msi
    $offlineArp = Assert-RemovalRegistration $Msi
    if (Test-Path -LiteralPath $onlineArp) { throw 'Upgrade left a stale Installed apps entry' }
    if ((Test-Path -LiteralPath $generated) -or (Test-Path -LiteralPath "$runtime/provision") -or
        !(Test-Path -LiteralPath "$runtime/guest.qcow2" -PathType Leaf)) {
        throw 'Upgrade from online to offline did not replace the provisioned guest cleanly'
    }
    if ($whpx) {
        & $cli --initialize-guest
        if ($LASTEXITCODE) { throw 'Installed Barista service could not initialize the GamePad profile' }
    } else { Write-Host 'Guest initialization skipped on this runner because WHPX is unavailable.' }
    # Reopening the online setup EXE can remove either registered edition.
    Invoke-Setup '--uninstall-only'
    $installed = $null
    if ((Test-Path -LiteralPath $offlineArp) -or (Test-Path -LiteralPath $shortcutPath) -or
        (Test-Path -LiteralPath $runtime)) { throw 'Offline uninstall left an entry, shortcut or runtime' }
    Invoke-Setup '--install-only'
    $installed = $OnlineMsi
    $onlineArp = Assert-RemovalRegistration $OnlineMsi
    [IO.File]::WriteAllText($generated, 'test')
    [IO.File]::WriteAllText("$runtime/provision/download.partial", 'test')
    Invoke-Setup '--uninstall-only'
    $installed = $null
    if ((Test-Path -LiteralPath $onlineArp) -or (Test-Path -LiteralPath $shortcutPath) -or
        (Test-Path -LiteralPath $runtime)) { throw 'Online uninstall left an entry, shortcut or runtime' }
    if ([IO.File]::ReadAllText($profileMarker) -cne 'saved user profile') { throw 'The saved GamePad profile was changed' }
} finally {
    if ($installed) { Invoke-Installer '/x' $installed 'windows-install-remove.log' }
    [IO.File]::Delete($profileMarker)
}
if (Get-Service -Name Barista -ErrorAction SilentlyContinue) { throw 'Windows Installer left the service registered' }
