param([string]$Work = [IO.Path]::GetTempPath())
$ErrorActionPreference = 'Stop'
$source = (Resolve-Path -LiteralPath "$PSScriptRoot/../../packaging/windows/online").Path
$parent = (Resolve-Path -LiteralPath $Work).Path
$test = [IO.Directory]::CreateDirectory([IO.Path]::Combine($parent, "barista-setup-test-$([guid]::NewGuid().ToString('N'))")).FullName
$runner = Join-Path $test 'PackageTest.exe'
try {
    $csc = "$env:WINDIR/Microsoft.NET/Framework64/v4.0.30319/csc.exe"
    & $csc /nologo /platform:x64 /target:exe /codepage:65001 "/out:$runner" (Join-Path $source 'Package.cs') (Join-Path $source 'tests\PackageTest.cs')
    if ($LASTEXITCODE) { throw "Test compiler returned $LASTEXITCODE" }
    & $runner $test
    if ($LASTEXITCODE) { throw "Setup tests returned $LASTEXITCODE; fixtures at $test" }
    [IO.File]::Delete($runner)
    [IO.Directory]::Delete($test)
} catch { Write-Host "Setup test directory: $test"; throw }
