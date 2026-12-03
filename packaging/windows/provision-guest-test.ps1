# Exercise retry, failure, cancellation and atomic publication without network or hardware.
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/provision-guest.ps1"

function Assert-Failure([scriptblock]$Action, [string]$Expected) {
    try { & $Action }
    catch {
        if ($_.Exception.Message -notlike "*$Expected*") { throw }
        return
    }
    throw "Expected failure containing '$Expected'."
}

$root = Join-Path ([IO.Path]::GetTempPath()) ("Barista provision, test " + [guid]::NewGuid().ToString('N'))
$WorkDir = Join-Path $root 'provision'
$QemuDir = Join-Path $root 'qemu'
$fixture = @{ downloads = 0; boots = 0; stage = ''; failCheck = $false; badDownload = $false }
try {
    [void][IO.Directory]::CreateDirectory($WorkDir)
    [void][IO.Directory]::CreateDirectory($QemuDir)
    foreach ($name in 'qemu-img.exe', 'qemu-system-x86_64.exe') {
        [IO.File]::WriteAllText((Join-Path $QemuDir $name), '')
    }
    $seed = Join-Path $WorkDir 'seed.iso'
    $base = Join-Path $WorkDir 'ubuntu.img'
    [IO.File]::WriteAllText($seed, 'release seed')
    [IO.File]::WriteAllText($base, 'ubuntu base')
    $recipe = @{ baseSha256 = (Get-FileHash $base).Hash; seedSha256 = (Get-FileHash $seed).Hash
        baseUrl = 'https://cloud-images.ubuntu.com/releases/noble/release-20261017/test.img'; version = '1.2.3' }
    $recipePath = Join-Path $WorkDir 'recipe.json'
    [IO.File]::WriteAllText($recipePath, ($recipe | ConvertTo-Json))
    $final = Join-Path $root ('guest-' + $recipe.seedSha256.ToLowerInvariant() + '.qcow2')

    # Exercise the real process runner under Windows PowerShell, including cancellation of a running child.
    $JobHandle = New-ChildJob
    $ps = Join-Path ([Environment]::SystemDirectory) 'WindowsPowerShell/v1.0/powershell.exe'
    try {
        $echoed = Invoke-SetupTool $ps @('-NoProfile', '-NonInteractive', '-Command', '[Environment]::CurrentDirectory') 10 'Reading working directory'
        if ($echoed.Trim() -ne $WorkDir) { throw 'Wrong child working directory.' }
        $CancelFile = Join-Path $WorkDir 'cancel.flag'
        Assert-Failure {
            Invoke-SetupTool $ps @('-NoProfile', '-NonInteractive', '-Command', "[IO.File]::WriteAllText('cancel.flag',''); [Threading.Thread]::Sleep(60000)") 10 'Cancellation probe'
        } 'cancelled'
        [IO.File]::Delete($CancelFile)
        $CancelFile = $null
    } finally { $JobHandle.Dispose() }

    function Invoke-SetupTool([string]$Executable, [string[]]$Arguments, [int]$Timeout, [string]$Status) {
        if ($Executable.EndsWith('curl.exe')) {
            $fixture.downloads++
            $bytes = if ($fixture.badDownload) { 'wrong bytes' } else { 'ubuntu base' }
            [IO.File]::WriteAllText((Join-Path $WorkDir 'download.partial'), $bytes)
        } elseif ($Executable.EndsWith('qemu-system-x86_64.exe')) {
            $fixture.boots++
            $stage = if ($Arguments -contains 'user,model=virtio-net-pci') { 'prepare' } else { 'check' }
            if ($stage -eq 'check' -and (($Arguments -notcontains 'none') -or ($Arguments -like '*seed.iso*'))) { throw 'Unexpected offline boot arguments.' }
            if ($fixture.stage -ne $stage) {
                [IO.File]::WriteAllText((Join-Path $WorkDir "$stage-result.txt"), "BARISTA $stage OK")
            }
        } elseif ($Arguments[0] -eq 'create') {
            [IO.File]::WriteAllText((Join-Path $WorkDir 'overlay.qcow2'), 'writable overlay')
        } elseif ($Arguments[0] -eq 'convert') {
            [IO.File]::WriteAllText((Join-Path $WorkDir 'candidate.qcow2'), 'standalone guest')
        } elseif ($Arguments[0] -eq 'info') {
            return '{"format":"qcow2","format-specific":{"data":{}}}'
        } elseif ($Arguments[0] -eq 'check' -and $fixture.failCheck) {
            throw 'Disk check failed.'
        }
    }

    [IO.File]::Delete($base)
    $fixture.badDownload = $true
    Assert-Failure { Install-BaristaGuest $WorkDir } 'Ubuntu download failed SHA-256'
    if ([IO.File]::Exists($base) -or [IO.File]::Exists((Join-Path $WorkDir 'download.partial'))) { throw 'Unverified download survived.' }
    $fixture.badDownload = $false
    foreach ($stage in 'prepare', 'check') {
        $fixture.stage = $stage
        [IO.File]::WriteAllText((Join-Path $WorkDir "$stage-result.txt"), "BARISTA $stage OK")
        Assert-Failure { Install-BaristaGuest $WorkDir } "failed its $stage check"
        if ([IO.File]::Exists($final) -or ![IO.File]::Exists($base)) { throw 'Stage failure lost cache or published a disk.' }
    }
    $fixture.stage = ''
    $fixture.failCheck = $true
    Assert-Failure { Install-BaristaGuest $WorkDir } 'Disk check failed'
    if ([IO.File]::Exists($final) -or [IO.File]::Exists((Join-Path $WorkDir 'candidate.qcow2'))) { throw 'Invalid disk survived.' }
    $fixture.failCheck = $false
    Install-BaristaGuest $WorkDir
    $boots = $fixture.boots
    Install-BaristaGuest $WorkDir
    if ($fixture.boots -ne $boots -or $fixture.downloads -ne 2 -or [IO.File]::ReadAllText($final) -ne 'standalone guest' -or
        [IO.File]::Exists($base) -or [IO.File]::Exists((Join-Path $WorkDir 'overlay.qcow2'))) { throw 'Cache, retry or publication regression.' }
    [IO.File]::Delete($final)
    [IO.File]::WriteAllText($seed, 'changed')
    Assert-Failure { Install-BaristaGuest $WorkDir } 'seed failed SHA-256'
    $recipe.baseUrl = 'https://example.org/unexpected.img'
    [IO.File]::WriteAllText($recipePath, ($recipe | ConvertTo-Json))
    Assert-Failure { Install-BaristaGuest $WorkDir } 'Invalid Ubuntu provisioning recipe'
    Write-Output 'Windows guest provisioning tests passed.'
} finally {
    if ([IO.Directory]::Exists($root) -and [IO.Path]::GetDirectoryName($root) -eq [IO.Path]::GetTempPath().TrimEnd('\')) {
        [IO.Directory]::Delete($root, $true)
    }
}
