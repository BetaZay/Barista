# Exercise the detached install command without invoking Windows Installer.
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/apply-update.ps1" -Directory . -Kind online -AppPid $PID
$root = [IO.Directory]::CreateDirectory([IO.Path]::Combine([IO.Path]::GetTempPath(), 'Barista update ' + [guid]::NewGuid()))
$leaf = $root.CreateSubdirectory([guid]::NewGuid().ToString('D'))
$peer = $null
$installed = [IO.Path]::Combine($root.FullName, 'Custom Install', 'bin', 'Barista.exe')
try {
    $stage = Get-UpdateStage $root.FullName $leaf.FullName $leaf.FullName
    try {
        Get-UpdateStage $root.Parent.FullName $leaf.FullName $leaf.FullName
        throw 'Accepted an out-of-scope stage'
    } catch { if ($_.Exception.Message -notlike '*could not verify*') { throw } }
    try {
        Get-InstallerCommand $stage 'online' $installed
        throw 'Accepted an absent payload'
    } catch { if ($_.Exception.Message -notlike '*installer is missing*') { throw } }
    foreach ($name in 'BaristaSetup.exe','Barista.msi') { [IO.File]::WriteAllText([IO.Path]::Combine($stage.FullName, $name), 'fixture') }
    $online = Get-InstallerCommand $stage 'online' $installed
    $offline = Get-InstallerCommand $stage 'offline' $installed
    if ($online.FileName -ne [IO.Path]::Combine($stage.FullName, 'BaristaSetup.exe') -or $online.Arguments -ne '--install-only' -or
        $offline.FileName -ne [IO.Path]::Combine([Environment]::SystemDirectory, 'msiexec.exe') -or
        $offline.Arguments -ne ('/i "' + [IO.Path]::Combine($stage.FullName, 'Barista.msi') +
            '" /passive /norestart INSTALL_ROOT="' + [IO.Path]::Combine($root.FullName, 'Custom Install') + '"')) {
        throw 'The installer command did not preserve the selected edition or path.'
    }
    $peer = $root.CreateSubdirectory([guid]::NewGuid().ToString('D'))
    Clear-UpdateStage $stage
    if ([IO.Directory]::Exists($leaf.FullName) -or ![IO.Directory]::Exists($peer.FullName)) { throw 'Cleanup lost isolation.' }
    [IO.Directory]::Delete($peer.FullName)
} finally {
    if ([IO.Directory]::Exists($leaf.FullName)) { Clear-UpdateStage $leaf }
    if ($peer -and [IO.Directory]::Exists($peer.FullName)) { [IO.Directory]::Delete($peer.FullName) }
    if ([IO.Directory]::Exists($root.FullName)) { [IO.Directory]::Delete($root.FullName) }
}
