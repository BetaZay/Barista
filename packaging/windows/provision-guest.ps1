# Build the release guest using inbox Windows tools and the QEMU shipped with Barista.
[CmdletBinding()]
param([string]$CancelFile)

$ErrorActionPreference = 'Stop'
# CI and desktop launchers can pass down a PowerShell 7 module search path.
# Load the cmdlets matching the interpreter that actually runs this script.
Import-Module "$PSHOME/Modules/Microsoft.PowerShell.Utility"
Import-Module "$PSHOME/Modules/Microsoft.PowerShell.Management"

function Write-SetupProgress([ValidateRange(1,3)][int]$Stage, [string]$Message, [long]$Value, [long]$Maximum) {
    $event = [ordered]@{stage = $Stage; message = $Message}
    if ($Maximum -gt 0 -and $Value -ge 0 -and $Value -le $Maximum) {
        $event.value = $Value
        $event.maximum = $Maximum
    }
    [Console]::Out.WriteLine('BARISTA_PROGRESS ' + (ConvertTo-Json $event -Compress))
    [Console]::Out.Flush()
}

function New-GuestProgress {
    @{offset = 0L; partial = ''; total = 0; unpacked = @{}; configuring = @{}; last = ''}
}

function Read-GuestProgress([string]$Path, [hashtable]$State) {
    # QEMU keeps this file open while running. Consume each complete serial line once.
    if (![IO.File]::Exists($Path)) { return }
    try {
        $file = [IO.File]::Open($Path, 'Open', 'Read', 'ReadWrite, Delete')
        try {
            $file.Position = $State.offset
            $count = [int][Math]::Min(262144, $file.Length - $file.Position)
            if ($count -le 0) { return }
            $bytes = [byte[]]::new($count)
            $read = $file.Read($bytes, 0, $bytes.Length)
            $State.offset = $file.Position
        } finally { $file.Dispose() }
    } catch [IO.IOException] { return }
    $lines = ($State.partial + [Text.Encoding]::ASCII.GetString($bytes, 0, $read)) -split "`n"
    $State.partial = $lines[-1]
    if ($State.partial.Length -gt 8192) { $State.partial = $State.partial.Substring($State.partial.Length - 8192) }
    $detail = $null
    for ($i = 0; $i -lt $lines.Count - 1; $i++) {
        if ($lines[$i] -notmatch 'cloud-init\[\d+\]: (.+)') { continue }
        $line = $Matches[1]
        if ($line -match '^(\d+) upgraded, (\d+) newly installed,') {
            $State.total = [int]$Matches[1] + [int]$Matches[2]
            $detail = @('Downloading Linux packages', 0, $State.total)
        } elseif ($line -match '^Get:(\d+) ') {
            $item = [int]$Matches[1]
            if ($State.total) {
                # APT announces an item as it starts. Reserve 100% for its transfer summary.
                $detail = @("Downloading Linux package $item of $($State.total)", ($item - 1), $State.total)
            } else { $detail = @('Reading the Ubuntu package index') }
        } elseif ($State.total -and $line -match '^Fetched ') {
            $detail = @('Linux packages downloaded.', $State.total, $State.total)
        } elseif ($line -match '^Unpacking (\S+) \(') {
            $State.unpacked[$Matches[1]] = $true
            $item = $State.unpacked.Count
            if ($State.total) {
                $detail = @("Unpacking Linux package $item of $($State.total)", $item, $State.total)
            } else { $detail = @('Unpacking Linux packages') }
        } elseif ($line -match '^Setting up (\S+) \(') {
            $State.configuring[$Matches[1]] = $true
            # dpkg configures some prerequisites before it finishes unpacking.
            if ($State.unpacked.Count -ge $State.total) {
                $item = $State.configuring.Count
                if ($State.total) {
                    $detail = @("Configuring Linux package $item of $($State.total)", $item, $State.total)
                } else { $detail = @('Configuring Linux packages') }
            }
        } elseif ($line -match '^update-initramfs: Generating ') {
            $detail = @('Building the Linux boot image')
        }
    }
    if ($detail -and $detail[0] -ne $State.last) {
        Write-SetupProgress 3 @detail
        $State.last = $detail[0]
    }
}

function Test-Cancellation {
    if ($CancelFile -and [IO.File]::Exists($CancelFile)) { throw 'Setup was cancelled.' }
}

function Open-BuildLock([string]$Path) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $waiting = $false
    while ($true) {
        Test-Cancellation
        try { return [IO.File]::Open($Path, 'OpenOrCreate', 'ReadWrite', 'None') }
        catch [IO.IOException] {
            if (($_.Exception.HResult -band 0xffff) -notin 32, 33) { throw }
            if (!$waiting) {
                Write-SetupProgress 1 'Waiting for the other Barista setup to finish.'
                $waiting = $true
            }
            if ($timer.Elapsed.TotalHours -gt 3) { throw 'Timed out waiting for the other Barista setup.' }
            Start-Sleep -Milliseconds 500
        }
    }
}

function New-ChildJob {
    # Windows closes this handle when the helper exits, even after forcible termination.
    if (!('Barista.ProvisionJob' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;
namespace Barista {
    public static class ProvisionJob {
        [StructLayout(LayoutKind.Sequential)] struct BasicLimits {
            public long ProcessTime, JobTime;
            public uint Flags;
            public UIntPtr MinimumWorkingSet, MaximumWorkingSet;
            public uint ActiveProcessLimit;
            public UIntPtr Affinity;
            public uint PriorityClass, SchedulingClass;
        }
        [StructLayout(LayoutKind.Sequential)] struct Limits {
            public BasicLimits Basic;
            public ulong ReadOps, WriteOps, OtherOps, ReadBytes, WriteBytes, OtherBytes;
            public UIntPtr ProcessMemory, JobMemory, PeakProcessMemory, PeakJobMemory;
        }
        [DllImport("kernel32.dll", SetLastError=true)] static extern SafeFileHandle CreateJobObject(IntPtr attributes, string name);
        [DllImport("kernel32.dll", SetLastError=true)] static extern bool SetInformationJobObject(SafeFileHandle job, int kind, ref Limits info, int size);
        [DllImport("kernel32.dll", SetLastError=true)] public static extern bool AssignProcessToJobObject(SafeFileHandle job, IntPtr process);
        public static SafeFileHandle Create() {
            var handle = CreateJobObject(IntPtr.Zero, null);
            if (handle.IsInvalid) throw new Win32Exception();
            var info = new Limits();
            info.Basic.Flags = 0x2000; // JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
            if (!SetInformationJobObject(handle, 9, ref info, Marshal.SizeOf(info))) {
                var error = new Win32Exception(); handle.Dispose(); throw error;
            }
            return handle;
        }
    }
}
'@
    }
    return [Barista.ProvisionJob]::Create()
}

function Invoke-SetupTool([string]$Executable, [string[]]$Arguments, [int]$Timeout, [string]$Status,
        [scriptblock]$Poll, [switch]$ImageProgress, [string]$Directory = $WorkDir) {
    # All arguments are constants or validated paths/URLs; no interpolated shell commands.
    $quoted = foreach ($arg in $Arguments) {
        if ($arg.Contains('"')) { throw 'Invalid quote in tool argument.' }
        '"' + ($arg -replace '(\\+)$', '$1$1') + '"'
    }
    $process = New-Object Diagnostics.Process
    $start = $process.StartInfo
    $start.FileName = $Executable
    $start.Arguments = $quoted -join ' '
    $start.WorkingDirectory = $Directory
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $started = $false
    try {
        Test-Cancellation
        $started = $process.Start()
        if (!$started) { throw "Unable to start $Executable." }
        if (!$process.HasExited -and ![Barista.ProvisionJob]::AssignProcessToJobObject($JobHandle, $process.Handle) -and !$process.HasExited) {
            throw 'Windows could not attach the setup process to its cleanup job.'
        }
        if ($ImageProgress) {
            $buffer = [char[]]::new(4096)
            $readTask = $process.StandardOutput.ReadAsync($buffer, 0, $buffer.Length)
            $tail = ''
            $lastPercent = -1
        } else { $stdout = $process.StandardOutput.ReadToEndAsync() }
        $stderr = $process.StandardError.ReadToEndAsync()
        $timer = [Diagnostics.Stopwatch]::StartNew()
        do {
            $exited = $process.WaitForExit(500)
            Test-Cancellation
            if ($timer.Elapsed.TotalSeconds -gt $Timeout) { throw "$Status timed out." }
            if ($Poll) { & $Poll }
            # qemu-img -p emits carriage-return-delimited percentages on stdout.
            if ($ImageProgress) {
                $percent = $lastPercent
                while ($readTask -and ($exited -or $readTask.IsCompleted)) {
                    $count = $readTask.GetAwaiter().GetResult()
                    if (!$count) { $readTask = $null; break }
                    $chunk = $tail + [string]::new($buffer, 0, $count)
                    $marks = [regex]::Matches($chunk, '\((\d+)(?:\.\d+)?/100%\)')
                    if ($marks.Count) { $percent = [int]$marks[$marks.Count - 1].Groups[1].Value }
                    $tail = $chunk.Substring([Math]::Max(0, $chunk.Length - 24))
                    $readTask = $process.StandardOutput.ReadAsync($buffer, 0, $buffer.Length)
                }
                if ($percent -ne $lastPercent) {
                    Write-SetupProgress 3 'Saving the Linux disk.' $percent 100
                    $lastPercent = $percent
                }
            }
        } while (!$exited)
        $output = if (!$ImageProgress) { $stdout.GetAwaiter().GetResult() }
        $errorText = $stderr.GetAwaiter().GetResult()
        if ($process.ExitCode -ne 0) { throw "$Status failed (exit $($process.ExitCode)). $($errorText.Trim())" }
        return $output
    }
    finally {
        if ($started -and !$process.HasExited) { $process.Kill(); [void]$process.WaitForExit(10000) }
        $process.Dispose()
    }
}

function Test-MatchingHash([string]$Path, [string]$Expected) {
    Test-Cancellation
    return [IO.File]::Exists($Path) -and (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -eq $Expected
}

function Get-VerifiedBase([string]$Url, [string]$Hash, [long]$BaseBytes) {
    $base = Join-Path $WorkDir 'ubuntu.img'
    if (Test-MatchingHash $base $Hash) { Write-SetupProgress 2 'Using the verified Ubuntu download.'; return }
    [IO.File]::Delete($base)
    $partial = Join-Path $WorkDir 'download.partial'
    [IO.File]::Delete($partial)
    Write-SetupProgress 1 'Downloading Ubuntu from Canonical' 0 $BaseBytes
    $download = @{last = -1L}
    $reportDownload = {
        $partialFile = [IO.FileInfo]::new($partial)
        if ($partialFile.Exists) {
            $received = $partialFile.Length
            if ($download.last -lt 0 -or [Math]::Abs($received - $download.last) -ge 1MB -or
                    ($received -eq $BaseBytes -and $received -ne $download.last)) {
                $message = if ($BaseBytes -gt 0) {
                    'Downloading Ubuntu ({0:N0} of {1:N0} MiB)' -f ($received / 1MB), ($BaseBytes / 1MB)
                } else { 'Downloading Ubuntu ({0:N0} MiB received)' -f ($received / 1MB) }
                Write-SetupProgress 1 $message $received $BaseBytes
                $download.last = $received
            }
        }
    }
    try {
        $curl = Join-Path ([Environment]::SystemDirectory) 'curl.exe'
        # -q as the first argument disables per-user curl configuration.
        $null = Invoke-SetupTool $curl @('-q', '--fail', '--silent', '--show-error', '--location', '--proto', '=https',
            '--proto-redir', '=https', '--connect-timeout', '30', '--max-time', '3600', '--retry', '2',
            '--output', 'download.partial', '--', $Url) 5400 'Downloading Ubuntu' $reportDownload
        Write-SetupProgress 2 'Verifying the Ubuntu download.'
        if (!(Test-MatchingHash $partial $Hash)) { throw 'The Ubuntu download failed SHA-256 verification. Retry setup.' }
        [IO.File]::Move($partial, $base)
    } finally { [IO.File]::Delete($partial) }
}

function Start-ProvisionBoot([string]$Stage, [string]$SeedName, [string]$Disk = 'overlay.qcow2', [string]$ExpectedVersion) {
    $serial = "$Stage-result.txt"
    $report = Join-Path $WorkDir $serial
    [IO.File]::Delete($report)
    $console = Join-Path $WorkDir "$Stage-console.log"
    [IO.File]::Delete($console)
    $poll = $null
    $arguments = @('-L', (Join-Path $QemuDir 'share'), '-accel', 'whpx', '-m', '3072', '-smp', '2', '-display', 'none',
        '-monitor', 'none', '-no-reboot', '-drive', "file=$Disk,if=virtio,format=qcow2,discard=unmap",
        '-serial', "file:$Stage-console.log", '-serial', "file:$serial")
    if ($Stage -eq 'prepare') {
        $arguments += @('-drive', "file=$SeedName,media=cdrom,readonly=on", '-nic', 'user,model=virtio-net-pci')
        $timeout = 5400
        $status = 'Starting Ubuntu to install Barista and the Wi-Fi drivers'
        $guestProgress = New-GuestProgress
        $poll = { Read-GuestProgress $console $guestProgress }
    } elseif ($Stage -eq 'update') {
        $arguments += @('-drive', "file=$SeedName,media=cdrom,readonly=on", '-nic', 'none',
            '-fw_cfg', 'name=opt/barista/update,string=1')
        $timeout = 900
        $status = 'Applying the bundled Barista backend offline'
    } else {
        $arguments += @('-nic', 'none')
        $timeout = 900
        $status = 'Starting the Linux service offline to verify it'
    }
    if ($Stage -eq 'prepare') { Write-SetupProgress 2 'Starting Ubuntu for the first time.' }
    elseif ($Stage -eq 'update') { Write-SetupProgress 2 'Installing the bundled Barista backend.' }
    else { Write-SetupProgress 3 'Checking that the Linux service starts offline.' }
    $null = Invoke-SetupTool $Qemu $arguments $timeout $status $poll
    $lines = if ([IO.File]::Exists($report)) { [IO.File]::ReadAllLines($report) }
    if ($lines -cnotcontains "BARISTA $Stage OK") {
        throw "The Linux guest failed its $Stage check. See $(Join-Path $WorkDir "$Stage-console.log")."
    }
    if ($ExpectedVersion -and $lines -cnotcontains "barista`t$ExpectedVersion") {
        throw "The Linux guest did not report the expected Barista package $ExpectedVersion."
    }
}

function Confirm-GuestDisk([string]$Disk, [string]$BackingName) {
    $info = Invoke-SetupTool $imageTool @('info', '-f', 'qcow2', '--output=json', $Disk) 120 'Reading the saved disk' | ConvertFrom-Json
    if ($info.format -ne 'qcow2' -or $info.'format-specific'.data.'data-file') { throw 'Invalid Linux disk format.' }
    if ($BackingName) {
        # An absolute Disk path lets QEMU resolve the relative reference against its actual parent.
        $expected = Join-Path ([IO.Path]::GetDirectoryName($Disk)) $BackingName
        if ($info.'backing-filename' -cne $BackingName -or $info.'backing-filename-format' -ne 'qcow2' -or
                !$info.'full-backing-filename' -or [IO.Path]::GetFullPath($info.'full-backing-filename') -ine $expected) {
            throw 'The backend disk does not reference its expected environment.'
        }
    } elseif ($info.'backing-filename') { throw 'QEMU did not produce a standalone Linux disk.' }
    $null = Invoke-SetupTool $imageTool @('check', '-q', '-f', 'qcow2', $Disk) 900 'Checking the saved disk'
}

function New-FullGuest([string]$Destination, [string]$ExpectedVersion) {
    $volume = [IO.DriveInfo]::new([IO.Path]::GetPathRoot($WorkDir))
    if ($volume.AvailableFreeSpace -lt 7GB) { throw 'Free at least 7 GiB on the Barista installation drive and retry setup.' }
    Get-VerifiedBase $recipe.baseUrl $recipe.baseSha256 $recipe.baseBytes
    Write-SetupProgress 2 'Creating the virtual disk.'
    $null = Invoke-SetupTool $imageTool @('create', '-q', '-f', 'qcow2', '-F', 'qcow2', '-b', 'ubuntu.img', 'overlay.qcow2', '16G') 120 'Creating the Linux disk'
    Start-ProvisionBoot 'prepare' $seedName
    Start-ProvisionBoot 'check' -ExpectedVersion $ExpectedVersion
    Write-SetupProgress 3 'Saving the Linux disk.'
    $null = Invoke-SetupTool $imageTool @('convert', '-p', '-c', '-f', 'qcow2', '-O', 'qcow2', 'overlay.qcow2', 'candidate.qcow2') 1800 'Saving the Linux environment' -ImageProgress
    Write-SetupProgress 3 'Checking the saved Linux disk.'
    Confirm-GuestDisk $candidate
    Test-Cancellation
    [IO.File]::Move($candidate, $Destination)
    [IO.File]::Delete((Join-Path $WorkDir 'ubuntu.img'))
}

function Install-BaristaGuest([string]$WorkDir) {
    $runtime = Split-Path -Parent $WorkDir
    $QemuDir = Join-Path $runtime 'qemu'
    $Qemu = Join-Path $QemuDir 'qemu-system-x86_64.exe'
    $imageTool = Join-Path $QemuDir 'qemu-img.exe'
    $recipe = [IO.File]::ReadAllText((Join-Path $WorkDir 'recipe.json')) | ConvertFrom-Json
    if ($recipe.seedSha256 -isnot [string] -or $recipe.seedSha256 -notmatch '\A[0-9a-f]{64}\z' -or
        $recipe.baseSha256 -isnot [string] -or $recipe.baseSha256 -notmatch '\A[0-9a-f]{64}\z' -or
        $recipe.baseUrl -cnotmatch '\Ahttps://cloud-images\.ubuntu\.com/releases/[a-z0-9./_-]+\.img\z') {
        throw 'Invalid Ubuntu provisioning recipe. Repair the Barista installation.'
    }
    $backendId = $recipe.seedSha256.ToLowerInvariant()
    $seedName = 'seed.iso'
    if ($null -ne $recipe.PSObject.Properties['backendId']) {
        $backendId = $recipe.backendId
        $seedName = 'backend-seed.iso'
        if ($backendId -isnot [string] -or $backendId -cnotmatch '\A[0-9a-f]{64}\z') {
            throw 'Invalid Linux backend identity. Repair the Barista installation.'
        }
    }
    $final = Join-Path $runtime "guest-$backendId.qcow2"
    $environment = $null
    if ($null -ne $recipe.PSObject.Properties['environmentId']) {
        if (!$recipe.backendId -or $recipe.environmentId -isnot [string] -or
                $recipe.environmentId -cnotmatch '\A[0-9a-f]{64}\z' -or
                $recipe.packageVersion -notmatch '\A[0-9]+\.[0-9]+\.[0-9]+-[0-9]+\z') {
            throw 'Invalid Linux environment identity or package version. Repair the Barista installation.'
        }
        $environmentName = "environment-$($recipe.environmentId).qcow2"
        $environment = Join-Path $runtime $environmentName
    }
    $overlay = Join-Path $WorkDir 'overlay.qcow2'
    $candidate = Join-Path $WorkDir 'candidate.qcow2'
    $backendCandidate = Join-Path $runtime 'backend-candidate.qcow2'
    $lock = Open-BuildLock (Join-Path $WorkDir 'build.lock')
    try {
        $reuseEnvironment = $environment -and [IO.File]::Exists($environment)
        if ([IO.File]::Exists($final) -and (!$environment -or $reuseEnvironment)) {
            Write-SetupProgress 3 'The Linux environment is ready.'
            return
        }
        if ($reuseEnvironment) { Write-SetupProgress 1 'Reusing the installed Linux environment.' }
        else { Write-SetupProgress 1 'Looking for a saved Ubuntu download.' }
        if (!(Test-MatchingHash (Join-Path $WorkDir $seedName) $recipe.seedSha256)) {
            throw 'The Barista seed failed SHA-256 verification. Repair the Barista installation.'
        }
        if (![IO.File]::Exists($imageTool) -or ![IO.File]::Exists($Qemu)) { throw 'Repair Barista to restore the bundled QEMU tools.' }
        [IO.File]::Delete($overlay)
        [IO.File]::Delete($candidate)
        [IO.File]::Delete($backendCandidate)
        $JobHandle = New-ChildJob
        try {
            if (!$environment) {
                New-FullGuest $final
            } else {
                if ($reuseEnvironment) {
                    Confirm-GuestDisk $environment
                } else {
                    # An orphaned overlay cannot be paired with a newly built base, even for the same recipe.
                    [IO.File]::Delete($final)
                    New-FullGuest $environment $recipe.packageVersion
                }
                $null = Invoke-SetupTool $imageTool @('create', '-q', '-f', 'qcow2', '-F', 'qcow2',
                    '-b', $environmentName, 'backend-candidate.qcow2') 120 'Creating the backend disk' -Directory $runtime
                if ($reuseEnvironment) {
                    Start-ProvisionBoot 'update' $seedName '../backend-candidate.qcow2'
                    Start-ProvisionBoot 'check' -Disk '../backend-candidate.qcow2' -ExpectedVersion $recipe.packageVersion
                }
                Confirm-GuestDisk $backendCandidate $environmentName
                Test-Cancellation
                [IO.File]::Move($backendCandidate, $final)
            }
            Write-SetupProgress 3 'The Linux environment is ready.'
        } finally {
            $JobHandle.Dispose()
            [IO.File]::Delete($candidate)
            [IO.File]::Delete($overlay)
            [IO.File]::Delete($backendCandidate)
        }
    } finally { $lock.Dispose() }
}

if ($MyInvocation.InvocationName -ne '.') {
    try { Install-BaristaGuest $PSScriptRoot }
    catch { [Console]::Error.WriteLine($_.Exception.Message); exit 1 }
}
