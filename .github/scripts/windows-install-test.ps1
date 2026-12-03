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
$install = Start-Process -FilePath (Resolve-Path -LiteralPath $Setup).Path -ArgumentList '--install-only' -WindowStyle Hidden -Wait -PassThru
if ($install.ExitCode -notin 0,3010) { throw "Barista Setup returned $($install.ExitCode)" }
$installed = $OnlineMsi
$runtime = "$env:ProgramFiles/Barista/runtime"
$cli = "$env:ProgramFiles/Barista/bin/barista-cli.exe"
try {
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
    if (Get-ChildItem -LiteralPath $runtime -Filter '*.qcow2') { throw 'Fresh online setup already contains a guest' }
    foreach ($name in 'recipe.json', 'provision-guest.ps1', 'seed.iso') {
        if (!(Test-Path -LiteralPath "$runtime/provision/$name" -PathType Leaf)) { throw "Online setup omitted $name" }
    }
    $recipe = Get-Content -LiteralPath "$runtime/provision/recipe.json" -Raw | ConvertFrom-Json
    $seedDigest = (Get-FileHash -LiteralPath "$runtime/provision/seed.iso").Hash.ToLowerInvariant()
    if ($seedDigest -cne $recipe.seedSha256) { throw 'Installed seed checksum differs from the recipe' }
    # Create named fixtures to exercise cleanup of a finished and an interrupted build.
    $generated = "$runtime/guest-$seedDigest.qcow2"
    [IO.File]::WriteAllText($generated, 'test')
    [IO.File]::WriteAllText("$runtime/provision/download.partial", 'test')
    Invoke-Installer '/i' $Msi 'windows-install-upgrade.log'
    $installed = $Msi
    if ((Test-Path -LiteralPath $generated) -or (Test-Path -LiteralPath "$runtime/provision") -or
        !(Test-Path -LiteralPath "$runtime/guest.qcow2" -PathType Leaf)) {
        throw 'Upgrade from online to offline did not replace the provisioned guest cleanly'
    }
    $report = & $cli --diagnostics
    if (!($report -match '^Windows Hypervisor Platform: ')) { throw 'Installed CLI could not report hypervisor availability' }
    if ($report -contains 'Windows Hypervisor Platform: present') {
        & $cli --initialize-guest
        if ($LASTEXITCODE) { throw 'Installed Barista service could not initialize the GamePad profile' }
    } else { Write-Host 'Guest initialization skipped on this runner because WHPX is unavailable.' }
} finally {
    Invoke-Installer '/x' $installed 'windows-install-remove.log'
}
if (Get-Service -Name Barista -ErrorAction SilentlyContinue) { throw 'Windows Installer left the service registered' }
