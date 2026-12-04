param(
    [Parameter(Mandatory)][string]$Msi,
    [Parameter(Mandatory)][ValidatePattern('^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$')][string]$Version,
    [Parameter(Mandatory)][string]$Output
)
$ErrorActionPreference = 'Stop'
$numeric = [version]$Version
if ($numeric.Major -gt 255 -or $numeric.Minor -gt 255 -or $numeric.Build -gt 65535) { throw 'Invalid MSI version' }
$source = (Resolve-Path -LiteralPath "$PSScriptRoot/../../packaging/windows/online").Path
$icon = (Resolve-Path -LiteralPath "$PSScriptRoot/../../barista-logo.ico").Path
$msiPath = (Resolve-Path -LiteralPath $Msi).Path
$destination = [IO.Path]::GetFullPath($Output)
if ([IO.Path]::GetExtension($destination) -ine '.exe' -or $destination -ieq $msiPath) { throw 'Expected an executable output path' }
$parent = [IO.Path]::GetDirectoryName($destination)
$work = [IO.Directory]::CreateDirectory([IO.Path]::Combine($parent, "setup-$([guid]::NewGuid().ToString('N'))")).FullName
$buildInfo = Join-Path $work 'BuildInfo.cs'
$compiled = Join-Path $work 'BaristaSetup.exe'
try {
    $package = [IO.File]::Open($msiPath, 'Open', 'Read', 'Read')
    try {
        $installer = New-Object -ComObject WindowsInstaller.Installer
        $db = $installer.OpenDatabase($msiPath, 0)
        function Read-Value([string]$query) {
            $view = $db.OpenView($query)
            try {
                [void]$view.Execute()
                $row = $view.Fetch()
                if (!$row) { throw "Missing MSI record: $query" }
                $row.StringData(1)
            } finally { $view.Close() }
        }
        function Property([string]$key) { Read-Value "SELECT ``Value`` FROM ``Property`` WHERE ``Property``='$key'" }
        $upgrade = '{B5D551E3-4526-44E6-893E-A71355CB6A7F}'
        if ((Property 'ProductName') -cne 'Barista' -or (Property 'ProductVersion') -cne $Version -or
            (Property 'UpgradeCode') -ine $upgrade) { throw 'The MSI product, family or version does not match Barista' }
        $fileView = $db.OpenView('SELECT `File`, `FileName` FROM `File`')
        [void]$fileView.Execute()
        $members = @{}
        while ($file = $fileView.Fetch()) {
            $members[$file.StringData(1)] = ($file.StringData(2) -split '\|')[-1]
        }
        $fileView.Close()
        if (@('CM_FP_runtime.provision.seed.iso','CM_FP_runtime.provision.backend_seed.iso' |
                Where-Object { $members.ContainsKey($_) }).Count -ne 1) { throw 'Expected one online provisioning seed' }
        foreach ($required in 'CM_FP_runtime.provision.recipe.json',
            'CM_FP_runtime.provision.provision_guest.ps1','CM_FP_runtime.qemu.qemu_img.exe',
            'CM_FP_runtime.qemu.qemu_system_x86_64.exe') {
            if (!$members.ContainsKey($required)) { throw "Expected a first-run MSI containing $required" }
        }
        if ($members.Values -match '\.qcow2$') { throw 'The online setup must not embed a guest disk' }
        $product = [guid]::ParseExact((Property 'ProductCode'), 'B').ToString('B').ToUpperInvariant()
        $component = [guid]::ParseExact((Read-Value 'SELECT `ComponentId` FROM `Component` WHERE `KeyPath`=''CM_FP_bin.Barista.exe'''), 'B').ToString('B').ToUpperInvariant()
        $hash = (Get-FileHash -InputStream $package -Algorithm SHA256).Hash
        $length = $package.Length
        if ($length -le 0) { throw 'The MSI is empty' }
    } finally { $package.Dispose() }
    $definition = @"
namespace BaristaSetup {
    internal static class Build {
        internal const string Version = "$Version", Sha256 = "$hash";
        internal const string Product = "$product", Component = "$component", Upgrade = "$upgrade";
        internal const long Size = ${length}L;
    }
}
"@
    [IO.File]::WriteAllText($buildInfo, $definition)
    $vswhere = "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe"
    $compiler = if (Test-Path -LiteralPath $vswhere) { & $vswhere -latest -products '*' -find 'MSBuild/**/Roslyn/csc.exe' | Select-Object -First 1 }
    $options = @('/nologo','/noconfig','/nostdlib+','/optimize+','/platform:x64','/target:winexe','/codepage:65001')
    if ($compiler) {
        $options += '/deterministic+'
        $options += "/pathmap:$work=generated,$source=source"
    } else { $compiler = "$env:WINDIR/Microsoft.NET/Framework64/v4.0.30319/csc.exe" }
    $framework = Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319'
    foreach ($library in 'mscorlib','System','System.Core','System.Drawing','System.Windows.Forms') {
        $options += "/reference:$(Join-Path $framework "$library.dll")"
    }
    & $compiler @options "/out:$compiled" "/win32icon:$icon" "/win32manifest:$(Join-Path $source 'Barista.manifest')" "/resource:$msiPath,BaristaSetup.BaristaOnline.msi" (Join-Path $source 'Package.cs') (Join-Path $source 'Setup.cs') $buildInfo
    if ($LASTEXITCODE -ne 0) { throw "C# compiler returned $LASTEXITCODE" }
    [IO.File]::Copy($compiled, $destination, $true)
} finally {
    foreach ($temporary in $buildInfo, $compiled) {
        if ([IO.File]::Exists($temporary)) { [IO.File]::Delete($temporary) }
    }
    [IO.Directory]::Delete($work)
}
