param([Parameter(Mandatory)][string]$Msi, [Parameter(Mandatory)][string]$Setup, [Parameter(Mandatory)][string]$Version)
$ErrorActionPreference = 'Stop'
$Msi = (Resolve-Path -LiteralPath $Msi).Path
$out = Split-Path -Parent $Msi
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'This machine-wide install test requires a disposable GitHub-hosted Windows runner'
}
if (Get-Service -Name Barista -ErrorAction SilentlyContinue) { throw 'Expected a clean runner without a Barista service' }

$install = Start-Process -FilePath (Resolve-Path -LiteralPath $Setup).Path -ArgumentList '--install-only' -WindowStyle Hidden -Wait -PassThru
if ($install.ExitCode -notin 0,3010) { throw "Barista Setup returned $($install.ExitCode)" }
try {
    $service = Get-CimInstance Win32_Service -Filter "Name='Barista'"
    if (!$service -or $service.StartMode -ne 'Manual' -or $service.StartName -ne 'NT AUTHORITY\LocalService') {
        throw 'The installed service is missing or has unexpected startup/account settings'
    }
    # Exercise the installed payload without the Qt SDK, VC build tools or
    # downloaded QEMU filling missing DLLs from the runner's development PATH.
    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    Remove-Item Env:QT_PLUGIN_PATH -ErrorAction SilentlyContinue
    $cli = "$env:ProgramFiles/Barista/bin/barista-cli.exe"
    $actual = & $cli --version
    if ($LASTEXITCODE -ne 0 -or $actual -cne "Barista $Version") { throw "Installed CLI version mismatch: $actual" }
    $emulator = & "$env:ProgramFiles/Barista/runtime/qemu/qemu-system-x86_64.exe" --version
    if ($LASTEXITCODE -ne 0 -or $emulator[0] -notmatch '^QEMU emulator version 10\.1\.0\b') {
        throw 'Installed QEMU runtime did not load'
    }
    $report = & $cli --diagnostics
    if (!($report -match '^Windows Hypervisor Platform: ')) { throw 'Installed CLI could not report hypervisor availability' }
    if ($report -contains 'Windows Hypervisor Platform: present') {
        & $cli --initialize-guest
        if ($LASTEXITCODE) { throw 'Installed Barista service could not initialize the GamePad profile' }
    } else { Write-Host 'Guest initialization skipped on this runner because WHPX is unavailable.' }
} finally {
    $uninstall = Start-Process msiexec.exe -ArgumentList "/x `"$Msi`" /qn /norestart /L*v `"$out/windows-install-remove.log`"" -WindowStyle Hidden -Wait -PassThru
    if ($uninstall.ExitCode -notin 0,3010) { throw "Windows Installer removal returned $($uninstall.ExitCode)" }
}
if (Get-Service -Name Barista -ErrorAction SilentlyContinue) { throw 'Windows Installer left the service registered' }
