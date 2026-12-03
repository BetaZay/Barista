# Build the release guest using inbox Windows tools and the QEMU shipped with Barista.
[CmdletBinding()]
param([string]$CancelFile)

$ErrorActionPreference = 'Stop'
# CI and desktop launchers can pass down a PowerShell 7 module search path.
# Load the cmdlets matching the interpreter that actually runs this script.
Import-Module "$PSHOME/Modules/Microsoft.PowerShell.Utility"
Import-Module "$PSHOME/Modules/Microsoft.PowerShell.Management"

function Write-SetupProgress([string]$Message) {
    [Console]::Out.WriteLine("BARISTA_PROGRESS $Message")
    [Console]::Out.Flush()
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
                Write-SetupProgress 'Waiting for the other Barista setup to finish.'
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

function Invoke-SetupTool([string]$Executable, [string[]]$Arguments, [int]$Timeout, [string]$Status) {
    # All arguments are constants or validated paths/URLs; no interpolated shell commands.
    $quoted = foreach ($arg in $Arguments) {
        if ($arg.Contains('"')) { throw 'Invalid quote in tool argument.' }
        '"' + ($arg -replace '(\\+)$', '$1$1') + '"'
    }
    $process = New-Object Diagnostics.Process
    $start = $process.StartInfo
    $start.FileName = $Executable
    $start.Arguments = $quoted -join ' '
    $start.WorkingDirectory = $WorkDir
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
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        $timer = [Diagnostics.Stopwatch]::StartNew()
        $nextUpdate = 15
        while (!$process.WaitForExit(500)) {
            Test-Cancellation
            $elapsed = $timer.Elapsed.TotalSeconds
            if ($elapsed -gt $Timeout) { throw "$Status timed out." }
            if ($elapsed -ge $nextUpdate) {
                $detail = '{0}m {1}s' -f [int][Math]::Floor($elapsed / 60), $timer.Elapsed.Seconds
                $partial = [IO.FileInfo](Join-Path $WorkDir 'download.partial')
                if ($partial.Exists) { $detail += ', {0:N0} MiB downloaded' -f ($partial.Length / 1MB) }
                Write-SetupProgress "$Status ($detail)"
                $nextUpdate += 15
            }
        }
        $output = $stdout.GetAwaiter().GetResult()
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

function Get-VerifiedBase([string]$Url, [string]$Hash) {
    $base = Join-Path $WorkDir 'ubuntu.img'
    if (Test-MatchingHash $base $Hash) { Write-SetupProgress 'Reusing the verified Ubuntu download.'; return }
    [IO.File]::Delete($base)
    $partial = Join-Path $WorkDir 'download.partial'
    [IO.File]::Delete($partial)
    Write-SetupProgress 'Downloading Ubuntu from Canonical.'
    try {
        $curl = Join-Path ([Environment]::SystemDirectory) 'curl.exe'
        # -q as the first argument disables per-user curl configuration.
        $null = Invoke-SetupTool $curl @('-q', '--fail', '--silent', '--show-error', '--location', '--proto', '=https',
            '--proto-redir', '=https', '--connect-timeout', '30', '--max-time', '3600', '--retry', '2',
            '--output', 'download.partial', '--', $Url) 5400 'Downloading Ubuntu'
        Write-SetupProgress 'Checking the Ubuntu download.'
        if (!(Test-MatchingHash $partial $Hash)) { throw 'The Ubuntu download failed SHA-256 verification. Retry setup.' }
        [IO.File]::Move($partial, $base)
    } finally { [IO.File]::Delete($partial) }
}

function Start-ProvisionBoot([string]$Stage) {
    $serial = "$Stage-result.txt"
    $report = Join-Path $WorkDir $serial
    [IO.File]::Delete($report)
    $arguments = @('-L', (Join-Path $QemuDir 'share'), '-accel', 'whpx', '-m', '3072', '-smp', '2', '-display', 'none',
        '-monitor', 'none', '-no-reboot', '-drive', 'file=overlay.qcow2,if=virtio,format=qcow2,discard=unmap',
        '-serial', "file:$Stage-console.log", '-serial', "file:$serial")
    if ($Stage -eq 'prepare') {
        $arguments += @('-drive', 'file=seed.iso,media=cdrom,readonly=on', '-nic', 'user,model=virtio-net-pci')
        $timeout = 5400
        $status = 'Installing the Linux service and wireless drivers'
    } else {
        $arguments += @('-nic', 'none')
        $timeout = 900
        $status = 'Starting the Linux service offline to verify it'
    }
    Write-SetupProgress "$status."
    $null = Invoke-SetupTool $Qemu $arguments $timeout $status
    if (![IO.File]::Exists($report) -or [IO.File]::ReadAllLines($report) -cnotcontains "BARISTA $Stage OK") {
        throw "The Linux guest failed its $Stage check. See $(Join-Path $WorkDir "$Stage-console.log")."
    }
}

function Install-BaristaGuest([string]$WorkDir) {
    $runtime = Split-Path -Parent $WorkDir
    $QemuDir = Join-Path $runtime 'qemu'
    $Qemu = Join-Path $QemuDir 'qemu-system-x86_64.exe'
    $imageTool = Join-Path $QemuDir 'qemu-img.exe'
    $recipe = [IO.File]::ReadAllText((Join-Path $WorkDir 'recipe.json')) | ConvertFrom-Json
    if ($recipe.seedSha256 -notmatch '\A[0-9a-f]{64}\z' -or $recipe.baseSha256 -notmatch '\A[0-9a-f]{64}\z' -or
        $recipe.baseUrl -cnotmatch '\Ahttps://cloud-images\.ubuntu\.com/releases/[a-z0-9./_-]+\.img\z') {
        throw 'Invalid Ubuntu provisioning recipe. Repair the Barista installation.'
    }
    $final = Join-Path $runtime ("guest-" + $recipe.seedSha256.ToLowerInvariant() + '.qcow2')
    $base = Join-Path $WorkDir 'ubuntu.img'
    $overlay = Join-Path $WorkDir 'overlay.qcow2'
    $candidate = Join-Path $WorkDir 'candidate.qcow2'
    $lock = Open-BuildLock (Join-Path $WorkDir 'build.lock')
    try {
        if ([IO.File]::Exists($final)) { Write-SetupProgress 'The Linux environment is ready.'; return }
        Write-SetupProgress 'Checking the Barista provisioning files.'
        if (!(Test-MatchingHash (Join-Path $WorkDir 'seed.iso') $recipe.seedSha256)) {
            throw 'The Barista seed failed SHA-256 verification. Repair the Barista installation.'
        }
        if (![IO.File]::Exists($imageTool) -or ![IO.File]::Exists($Qemu)) { throw 'Repair Barista to restore the bundled QEMU tools.' }
        [IO.File]::Delete($overlay)
        [IO.File]::Delete($candidate)
        $volume = [IO.DriveInfo]::new([IO.Path]::GetPathRoot($WorkDir))
        if ($volume.AvailableFreeSpace -lt 7GB) { throw 'Free at least 7 GiB on the Barista installation drive and retry setup.' }
        $JobHandle = New-ChildJob
        try {
            Get-VerifiedBase $recipe.baseUrl $recipe.baseSha256
            Write-SetupProgress 'Creating the Linux virtual disk.'
            $null = Invoke-SetupTool $imageTool @('create', '-q', '-f', 'qcow2', '-F', 'qcow2', '-b', 'ubuntu.img', 'overlay.qcow2', '16G') 120 'Creating the Linux disk'
            Start-ProvisionBoot 'prepare'
            Start-ProvisionBoot 'check'
            Write-SetupProgress 'Saving the verified Linux environment.'
            $null = Invoke-SetupTool $imageTool @('convert', '-c', '-f', 'qcow2', '-O', 'qcow2', 'overlay.qcow2', 'candidate.qcow2') 1800 'Saving the Linux environment'
            $info = Invoke-SetupTool $imageTool @('info', '--output=json', 'candidate.qcow2') 120 'Reading the saved disk' | ConvertFrom-Json
            if ($info.format -ne 'qcow2' -or $info.'backing-filename' -or $info.'format-specific'.data.'data-file') { throw 'QEMU did not produce a standalone Linux disk.' }
            $null = Invoke-SetupTool $imageTool @('check', '-q', '-f', 'qcow2', 'candidate.qcow2') 900 'Checking the saved disk'
            Test-Cancellation
            [IO.File]::Move($candidate, $final)
            [IO.File]::Delete($base)
            Write-SetupProgress 'The Linux environment is ready.'
        } finally {
            $JobHandle.Dispose()
            [IO.File]::Delete($candidate)
            [IO.File]::Delete($overlay)
        }
    } finally { $lock.Dispose() }
}

if ($MyInvocation.InvocationName -ne '.') {
    try { Install-BaristaGuest $PSScriptRoot }
    catch { [Console]::Error.WriteLine($_.Exception.Message); exit 1 }
}
