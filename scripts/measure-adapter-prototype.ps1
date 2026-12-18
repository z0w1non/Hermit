[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$parent = (Resolve-Path (Join-Path $repo 'build-network')).Path
$directory = Join-Path $parent ('prototype-measure-' + [guid]::NewGuid().ToString('N'))
$relative = 'build-network/' + [IO.Path]::GetFileName($directory)
$previousLauncher = $env:CMAKE_CXX_COMPILER_LAUNCHER
try {
    $env:CMAKE_CXX_COMPILER_LAUNCHER = ''
    $timer = [Diagnostics.Stopwatch]::StartNew()
    & (Join-Path $repo 'build.ps1') test-affected -BuildDirectory $relative `
        -TestTargets hermit_test_adapter_prototype | Out-Host
    $status = $LASTEXITCODE
    $timer.Stop()
    if ($status -ne 0) { throw 'Prototype test failed.' }
    $coreObjects = @(Get-ChildItem -LiteralPath (Join-Path $directory 'CMakeFiles/hermit_core.dir') `
        -Recurse -Filter '*.obj' -File -ErrorAction SilentlyContinue)
    if ($coreObjects.Count) { throw 'Prototype unexpectedly built production core objects.' }
    $prototypeObjects = @(Get-ChildItem -LiteralPath (Join-Path $directory 'CMakeFiles/hermit_test_adapter_prototype.dir') `
        -Recurse -Filter '*.obj' -File)
    if (!$prototypeObjects.Count) { throw 'No prototype objects were built.' }
    [pscustomobject]@{ ElapsedSeconds = $timer.Elapsed.TotalSeconds; PrototypeObjects = $prototypeObjects.Count
        ProductionCoreObjects = $coreObjects.Count; CompilerCache = 'disabled' }
} finally {
    $env:CMAKE_CXX_COMPILER_LAUNCHER = $previousLauncher
    if (Test-Path -LiteralPath $directory) {
        $resolved = (Resolve-Path -LiteralPath $directory).Path
        if ([IO.Path]::GetDirectoryName($resolved) -ne $parent -or
            [IO.Path]::GetFileName($resolved) -notmatch '^prototype-measure-[0-9a-f]{32}$') {
            throw 'Unexpected prototype measurement directory.'
        }
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
