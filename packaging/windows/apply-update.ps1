# Run the verified download after the frontend has exited. The private copy of
# this script survives Windows Installer replacing the original installation.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Directory,
    [Parameter(Mandatory)][ValidateSet('online','offline')][string]$Kind,
    [Parameter(Mandatory)][int]$AppPid
)
$ErrorActionPreference = 'Stop'

function Get-RegisteredBarista {
    $service = [Microsoft.Win32.Registry]::GetValue('HKEY_LOCAL_MACHINE\SYSTEM\CurrentControlSet\Services\Barista','ImagePath','')
    if (!$service) { throw 'The installed Barista service could not be located.' }
    $hostPath = $service.Trim('"')
    if (![IO.Path]::IsPathRooted($hostPath) -or [IO.Path]::GetFileName($hostPath) -ine 'barista-host.exe') {
        throw 'The registered Barista service path is invalid.'
    }
    $app = [IO.Path]::Combine([IO.Path]::GetDirectoryName($hostPath), 'Barista.exe')
    if (![IO.File]::Exists($app)) { throw 'The installed Barista app could not be located.' }
    return $app
}

function Show-UpdateMessage([string]$Message) {
    Add-Type -AssemblyName System.Windows.Forms
    [void][System.Windows.Forms.MessageBox]::Show($Message, 'Barista')
}

function Get-UpdateStage([string]$Root, [string]$Directory, [string]$ScriptDirectory) {
    $stage = [IO.DirectoryInfo]::new($Directory)
    $id = [guid]::Empty
    if (!$stage.Parent -or $stage.Parent.FullName -ine $root -or
        ![guid]::TryParseExact($stage.Name, 'D', [ref]$id) -or
        $stage.FullName -ine [IO.Path]::GetFullPath($ScriptDirectory) -or
        ($stage.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        ($stage.Parent.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'Barista could not verify the update working directory.'
    }
    return $stage
}

function Get-InstallerCommand([IO.DirectoryInfo]$Stage, [string]$Kind, [string]$InstalledApp) {
    $online = $Kind -eq 'online'
    $name = if ($online) { 'BaristaSetup.exe' } else { 'Barista.msi' }
    $payload = [IO.FileInfo]::new([IO.Path]::Combine($stage.FullName, $name))
    if (!$payload.Exists -or ($payload.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'The verified Barista installer is missing.'
    }
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.UseShellExecute = $false
    $start.WorkingDirectory = $stage.FullName
    if ($online) {
        $start.FileName = $payload.FullName
        $start.Arguments = '--install-only'
    } else {
        $start.FileName = [IO.Path]::Combine([Environment]::SystemDirectory,'msiexec.exe')
        $installRoot = [IO.Directory]::GetParent([IO.Path]::GetDirectoryName($InstalledApp)).FullName
        $start.Arguments = '/i "' + $payload.FullName + '" /passive /norestart INSTALL_ROOT="' + $installRoot + '"'
    }
    return $start
}

function Clear-UpdateStage([IO.DirectoryInfo]$Stage) {
    foreach ($file in 'apply-update.ps1','windows-v1.json','windows-v1.json.asc','build.json','build.json.asc',
                      'BaristaSetup.exe','BaristaSetup.exe.asc','Barista.msi','Barista.msi.asc') {
        [IO.File]::Delete([IO.Path]::Combine($Stage.FullName, $file))
    }
    [IO.Directory]::Delete($Stage.FullName)
    try { [IO.Directory]::Delete($Stage.Parent.FullName) } catch [IO.IOException] { } # Other active checks.
}

if ($MyInvocation.InvocationName -eq '.') { return }
$stage = $null
$result = 1
try {
    $root = [IO.Path]::Combine([Environment]::GetFolderPath('ProgramFiles'), 'Barista Updates')
    $stage = Get-UpdateStage $root $Directory $PSScriptRoot
    try { $frontend = [Diagnostics.Process]::GetProcessById($AppPid) } catch [ArgumentException] { $frontend = $null }
    if ($frontend) {
        try {
            if (!$frontend.HasExited -and $frontend.ProcessName -ieq 'Barista' -and !$frontend.WaitForExit(45000)) {
                throw 'Barista is still open. Close it before retrying the update.'
            }
        } finally { $frontend.Dispose() }
    }
    $installer = [Diagnostics.Process]::Start((Get-InstallerCommand $stage $Kind (Get-RegisteredBarista)))
    try { $installer.WaitForExit(); $result = $installer.ExitCode } finally { $installer.Dispose() }
    switch ($result) {
        0    { [void][Diagnostics.Process]::Start((Get-RegisteredBarista)) }
        1602 { [void][Diagnostics.Process]::Start((Get-RegisteredBarista)) }
        3010 { Show-UpdateMessage 'Barista was updated. Restart Windows to finish, then reopen Barista.' }
        default { throw ("Windows Installer returned {0}. {1}" -f $result, [ComponentModel.Win32Exception]::new($result).Message) }
    }
} catch {
    Show-UpdateMessage $_.Exception.Message
    $result = 1
} finally {
    if ($stage) { Clear-UpdateStage $stage }
}
exit $result
