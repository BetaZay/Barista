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

function Get-SetupEvents([scriptblock]$Action) {
    $original = [Console]::Out
    $capture = [IO.StringWriter]::new()
    try {
        [Console]::SetOut($capture)
        $null = & $Action
    } finally { [Console]::SetOut($original) }
    foreach ($line in $capture.ToString() -split '[\r\n]+' -ne '') {
        if (!$line.StartsWith('BARISTA_PROGRESS ')) { throw "Unexpected progress line: $line" }
        $event = $line.Substring(17) | ConvertFrom-Json
        if (($event.stage -notin 1, 2, 3) -or !$event.message -or
            (($null -eq $event.maximum) -ne ($null -eq $event.value)) -or
            ($event.maximum -and ($event.value -lt 0 -or $event.value -gt $event.maximum))) { throw "Invalid event: $line" }
        $event
    }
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
    $seed = Join-Path $WorkDir 'backend-seed.iso'
    $base = Join-Path $WorkDir 'ubuntu.img'
    [IO.File]::WriteAllText($seed, 'release seed')
    [IO.File]::WriteAllText($base, 'ubuntu base')
    $recipe = @{ baseSha256 = (Get-FileHash $base).Hash; seedSha256 = (Get-FileHash $seed).Hash; backendId = 'b' * 64
        baseUrl = 'https://cloud-images.ubuntu.com/releases/noble/release-20261017/test.img'; version = '1.2.3' }
    $recipePath = Join-Path $WorkDir 'recipe.json'
    [IO.File]::WriteAllText($recipePath, ($recipe | ConvertTo-Json))
    $final = Join-Path $root ('guest-' + $recipe.backendId + '.qcow2')

    # Replay cloud-init's actual APT/dpkg line formats, including partial serial writes and early configuration.
    $trace = Join-Path $WorkDir 'test-console.log'
    $progressState = New-GuestProgress
    $events = @(Get-SetupEvents {
        [IO.File]::WriteAllText($trace, '[   31.037694] cloud-init[1014]: 1 upgraded, 1 newly ins')
        Read-GuestProgress $trace $progressState
        [IO.File]::AppendAllText($trace, "talled, 0 to remove and 77 not upgraded.`n")
        Read-GuestProgress $trace $progressState
        foreach ($entry in 'Get:1 /tmp/barista.deb barista amd64 [5571 kB]', 'Get:2 https://snapshot.ubuntu.com/linux-modules [166 MB]',
            'Fetched 350 MB in 1min 8s (5156 kB/s)', 'Unpacking libaudit1:amd64 (1.0) ...', 'Setting up libaudit1:amd64 (1.0) ...',
            'Unpacking barista (1.0) ...', 'Setting up barista (1.0) ...', 'update-initramfs: Generating /boot/initrd.img-7.0') {
            [IO.File]::AppendAllText($trace, "[   35.199556] cloud-init[1014]: $entry`r`n")
            Read-GuestProgress $trace $progressState
            Read-GuestProgress $trace $progressState
        }
    })
    if ($events.Count -ne 8 -or $events[0].maximum -ne 2 -or $events[2].value -ne 1 -or $events[3].value -ne 2 -or
        $events[4].message -notlike 'Unpacking*' -or $events[5].value -ne 2 -or $events[6].message -notlike 'Configuring*' -or
        $events[6].value -ne 2 -or $events[7].message -notlike '*boot image*' -or $null -ne $events[7].maximum -or
        @($events | Where-Object stage -ne 3).Count) { throw 'Guest serial progress regression.' }

    # Exercise the real process runner under Windows PowerShell, including cancellation of a running child.
    $JobHandle = New-ChildJob
    $ps = Join-Path ([Environment]::SystemDirectory) 'WindowsPowerShell/v1.0/powershell.exe'
    try {
        $echoed = Invoke-SetupTool $ps @('-NoProfile', '-NonInteractive', '-Command', '[Environment]::CurrentDirectory') 10 'Reading working directory'
        if ($echoed.Trim() -ne $WorkDir) { throw 'Wrong child working directory.' }
        $diskEvents = @(Get-SetupEvents {
            Invoke-SetupTool $ps @('-NoProfile', '-NonInteractive', '-Command',
                "[Console]::Write('    (47.32/100%)'+[char]13); [Threading.Thread]::Sleep(1200); [Console]::Write('    (100.00/100%)'+[char]13+[char]13+[char]10)") 15 'Saving disk' -ImageProgress
        })
        if ($diskEvents.Count -ne 2 -or $diskEvents[0].value -ne 47 -or $diskEvents[1].value -ne 100 -or
                $diskEvents[1].maximum -ne 100 -or $diskEvents[1].stage -ne 3) { throw 'Image conversion progress regression.' }
        $CancelFile = Join-Path $WorkDir 'cancel.flag'
        Assert-Failure {
            Invoke-SetupTool $ps @('-NoProfile', '-NonInteractive', '-Command', "[IO.File]::WriteAllText('cancel.flag',''); [Threading.Thread]::Sleep(60000)") 10 'Cancellation probe'
        } 'cancelled'
        [IO.File]::Delete($CancelFile)
        $CancelFile = $null
    } finally { $JobHandle.Dispose() }

    function Invoke-SetupTool([string]$Executable, [string[]]$Arguments, [int]$Timeout, [string]$Status,
            [scriptblock]$Poll, [switch]$ImageProgress, [string]$Directory = $WorkDir) {
        if ($Executable.EndsWith('curl.exe')) {
            $fixture.downloads++
            $bytes = if ($fixture.badDownload) { 'wrong bytes' } else { 'ubuntu base' }
            [IO.File]::WriteAllText((Join-Path $WorkDir 'download.partial'), $bytes)
            & $Poll
        } elseif ($Executable.EndsWith('qemu-system-x86_64.exe')) {
            $fixture.boots++
            $stage = if ($Arguments -contains 'user,model=virtio-net-pci') { 'prepare' }
                elseif ($Arguments -contains 'name=opt/barista/update,string=1') { 'update' } else { 'check' }
            $expectedSeed = if ($null -ne $recipe.PSObject.Properties['backendId']) { 'backend-seed.iso' } else { 'seed.iso' }
            if ($stage -in 'prepare','update' -and ($Arguments -notcontains "file=$expectedSeed,media=cdrom,readonly=on")) { throw 'Unexpected provisioning seed.' }
            if ($stage -eq 'update' -and ($Arguments -notcontains 'file=../backend-candidate.qcow2,if=virtio,format=qcow2,discard=unmap' -or
                    $Arguments[$Arguments.IndexOf('-nic') + 1] -ne 'none' -or @($Arguments -eq '-drive').Count -ne 2)) {
                throw 'Update must use only an isolated candidate disk and read-only seed.'
            }
            if ($stage -eq 'check' -and (($Arguments -notcontains 'none') -or ($Arguments -like '*seed.iso*'))) { throw 'Unexpected offline boot arguments.' }
            if ($fixture.stage -ne $stage) {
                $versionLine = if ($stage -eq 'check' -and !$fixture.badVersion) { "barista`t$($recipe.packageVersion)`n" }
                [IO.File]::WriteAllText((Join-Path $WorkDir "$stage-result.txt"), "$($versionLine)BARISTA $stage OK")
            }
        } elseif ($Arguments[0] -eq 'create') {
            if ($Arguments[-1] -eq 'backend-candidate.qcow2') {
                $expectedName = "environment-$($recipe.environmentId).qcow2"
                if ($Directory -ne $root -or $Arguments[$Arguments.IndexOf('-b') + 1] -cne $expectedName) {
                    throw 'A movable overlay requires a relative backing filename in the runtime directory.'
                }
                if ($fixture.failOverlay) { throw 'Overlay creation failed.' }
                [IO.File]::WriteAllText((Join-Path $Directory $Arguments[-1]), 'backend overlay')
            } else {
                [IO.File]::WriteAllText((Join-Path $WorkDir 'overlay.qcow2'), 'writable overlay')
            }
        } elseif ($Arguments[0] -eq 'convert') {
            [IO.File]::WriteAllText((Join-Path $WorkDir 'candidate.qcow2'), 'standalone guest')
        } elseif ($Arguments[0] -eq 'info') {
            if ([IO.Path]::GetFileName($Arguments[-1]) -eq 'backend-candidate.qcow2') {
                $name = "environment-$($recipe.environmentId).qcow2"
                if ($fixture.wrongBacking) { $name = 'other.qcow2' }
                return (@{ format = 'qcow2'; 'backing-filename-format' = 'qcow2'; 'backing-filename' = $name
                    'full-backing-filename' = (Join-Path $root $name) } | ConvertTo-Json -Compress)
            }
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
    [IO.File]::Delete($base)
    $recipe.baseBytes = 11
    [IO.File]::WriteAllText($recipePath, ($recipe | ConvertTo-Json))
    $completed = @(Get-SetupEvents { Install-BaristaGuest $WorkDir })
    $phases = @(foreach ($event in $completed) { $event.stage }) | Get-Unique
    if (($phases -join ',') -ne '1,2,3' -or !($completed | Where-Object { $_.stage -eq 1 -and $_.value -eq 11 -and $_.maximum -eq 11 })) {
        throw 'Provisioning did not report three ordered stages and measured download bytes.'
    }
    $boots = $fixture.boots
    [IO.File]::WriteAllText($seed, 'repackaged seed for the same backend')
    $recipe.seedSha256 = (Get-FileHash $seed).Hash
    $recipe.version = '1.2.4'
    [IO.File]::WriteAllText($recipePath, ($recipe | ConvertTo-Json))
    Install-BaristaGuest $WorkDir
    if ($fixture.boots -ne $boots -or $fixture.downloads -ne 3 -or [IO.File]::ReadAllText($final) -ne 'standalone guest' -or
        [IO.File]::Exists($base) -or [IO.File]::Exists((Join-Path $WorkDir 'overlay.qcow2'))) { throw 'Cache, retry or publication regression.' }
    # Preserve the previous disk on failure. A different backend needs a new disk.
    $recipe.backendId = 'd' * 64
    [IO.File]::WriteAllText($recipePath, ($recipe | ConvertTo-Json))
    [IO.File]::WriteAllText($seed, 'changed')
    Assert-Failure { Install-BaristaGuest $WorkDir } 'seed failed SHA-256'
    if (![IO.File]::Exists($final)) { throw 'Failed provisioning removed the previous guest.' }
    $recipe.seedSha256 = (Get-FileHash $seed).Hash
    [IO.File]::WriteAllText($recipePath, ($recipe | ConvertTo-Json))
    Install-BaristaGuest $WorkDir
    if ($fixture.downloads -ne 4 -or $fixture.boots -ne $boots + 2 -or
        ![IO.File]::Exists((Join-Path $root ('guest-' + $recipe.backendId + '.qcow2')))) {
        throw 'A backend update did not provision its own disk.'
    }
    foreach ($invalidId in '../guest', $null, '', ('A' * 64)) {
        $recipe.backendId = $invalidId
        [IO.File]::WriteAllText($recipePath, ($recipe | ConvertTo-Json))
        Assert-Failure { Install-BaristaGuest $WorkDir } 'Invalid Linux backend identity'
    }
    $recipe.Remove('backendId')
    $legacy = Join-Path $root ('guest-' + $recipe.seedSha256.ToLowerInvariant() + '.qcow2')
    [IO.File]::WriteAllText($legacy, 'legacy guest')
    [IO.File]::WriteAllText($recipePath, ($recipe | ConvertTo-Json))
    Install-BaristaGuest $WorkDir
    if ($fixture.downloads -ne 4 -or $fixture.boots -ne $boots + 2 -or [IO.File]::ReadAllText($legacy) -ne 'legacy guest') {
        throw 'Legacy recipes must reuse the matching seed-named disk.'
    }
    [IO.File]::Delete($legacy)
    Assert-Failure { Install-BaristaGuest $WorkDir } 'seed failed SHA-256'
    [IO.File]::Move($seed, (Join-Path $WorkDir 'seed.iso'))
    Install-BaristaGuest $WorkDir
    if ($fixture.downloads -ne 5 -or $fixture.boots -ne $boots + 4 -or [IO.File]::ReadAllText($legacy) -ne 'standalone guest') {
        throw 'A legacy recipe without a guest must provision from its original seed.'
    }
    $recipe.baseUrl = 'https://example.org/unexpected.img'
    [IO.File]::WriteAllText($recipePath, ($recipe | ConvertTo-Json))
    Assert-Failure { Install-BaristaGuest $WorkDir } 'Invalid Ubuntu provisioning recipe'

    # A fresh layered guest creates a verified base and publishes an empty writable overlay.
    $recipe.baseUrl = 'https://cloud-images.ubuntu.com/releases/noble/release-20261017/test.img'
    $recipe.backendId = 'e' * 64
    $recipe.environmentId = 'f' * 64
    $recipe.packageVersion = '0.1.92-1'
    [IO.File]::Move((Join-Path $WorkDir 'seed.iso'), $seed)
    [IO.File]::WriteAllText($recipePath, ($recipe | ConvertTo-Json))
    $environment = Join-Path $root ("environment-" + $recipe.environmentId + '.qcow2')
    $first = Join-Path $root ("guest-" + $recipe.backendId + '.qcow2')
    $priorBoots = $fixture.boots
    $priorDownloads = $fixture.downloads
    Install-BaristaGuest $WorkDir
    if ($fixture.boots -ne $priorBoots + 2 -or $fixture.downloads -ne $priorDownloads + 1 -or
            [IO.File]::ReadAllText($environment) -ne 'standalone guest' -or [IO.File]::ReadAllText($first) -ne 'backend overlay') {
        throw 'Fresh layered install did not publish its base and backend.'
    }
    # A failed or cancelled backend update can be retried against the original, immutable base.
    $priorDownloads = $fixture.downloads
    $recipe.backendId = '9' * 64
    $recipe.packageVersion = '0.1.93-1'
    [IO.File]::WriteAllText($recipePath, ($recipe | ConvertTo-Json))
    $updated = Join-Path $root ("guest-" + $recipe.backendId + '.qcow2')
    $fixture.stage = 'update'
    Assert-Failure { Install-BaristaGuest $WorkDir } 'failed its update check'
    $fixture.stage = ''
    $fixture.badVersion = $true
    Assert-Failure { Install-BaristaGuest $WorkDir } 'expected Barista package'
    $fixture.badVersion = $false
    $fixture.wrongBacking = $true
    Assert-Failure { Install-BaristaGuest $WorkDir } 'reference its expected environment'
    $fixture.wrongBacking = $false
    if ([IO.File]::Exists($updated) -or [IO.File]::Exists((Join-Path $root 'backend-candidate.qcow2'))) {
        throw 'An invalid backend disk was published or retained.'
    }
    $priorBoots = $fixture.boots
    $null = Get-SetupEvents { Install-BaristaGuest $WorkDir }
    Install-BaristaGuest $WorkDir
    if ($fixture.downloads -ne $priorDownloads -or $fixture.boots -ne $priorBoots + 2 -or
            [IO.File]::ReadAllText($environment) -ne 'standalone guest' -or [IO.File]::ReadAllText($first) -ne 'backend overlay' -or
            [IO.File]::ReadAllText($updated) -ne 'backend overlay') { throw 'Offline guest update or idempotent retry failed.' }
    # If the base was lost, reject its orphaned layer and retry an interrupted publication.
    [IO.File]::Delete($environment)
    $fixture.failOverlay = $true
    Assert-Failure { Install-BaristaGuest $WorkDir } 'Overlay creation failed'
    if (![IO.File]::Exists($environment) -or [IO.File]::Exists($updated)) { throw 'Orphan overlay unexpectedly survived recovery.' }
    $fixture.failOverlay = $false
    $priorDownloads = $fixture.downloads
    Install-BaristaGuest $WorkDir
    if ($fixture.downloads -ne $priorDownloads -or ![IO.File]::Exists($updated)) { throw 'Did not reuse the completed base on retry.' }
    $recipe.environmentId = '../invalid'
    [IO.File]::WriteAllText($recipePath, ($recipe | ConvertTo-Json))
    Assert-Failure { Install-BaristaGuest $WorkDir } 'Invalid Linux environment identity'
    Write-Output 'Windows guest provisioning tests passed.'
} finally {
    if ([IO.Directory]::Exists($root) -and [IO.Path]::GetDirectoryName($root) -eq [IO.Path]::GetTempPath().TrimEnd('\')) {
        [IO.Directory]::Delete($root, $true)
    }
}
