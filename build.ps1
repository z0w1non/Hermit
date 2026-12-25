[CmdletBinding()]
param(
    [Parameter(Position = 0)]
    [ValidateSet('build', 'build-library', 'build-replay', 'build-tests', 'benchmark', 'test', 'test-affected', 'test-package', 'check-cli-option-inventory', 'check-runtime-dispatch', 'test-integration-gates', 'toolchain-info', 'clean')]
    [string]$Target = 'build',
    [string[]]$TestTargets = @(),
    [string]$TestFilter = '*',
    [string]$BuildDirectory = 'build-network',
    [switch]$Compact,
    [switch]$Record,
    [switch]$Measure,
    [ValidateSet('all', 'media', 'escape', 'lookup', 'transport')]
    [string]$BenchmarkGroup = 'all'
)
$ErrorActionPreference = 'Stop'
if ($PSBoundParameters.ContainsKey('BenchmarkGroup') -and $Target -ne 'benchmark') { throw 'BenchmarkGroup requires benchmark.' }
if ($Compact)
{
    if ($Target -in @('clean', 'toolchain-info', 'benchmark')) { throw 'Compact mode is unavailable for this target.' }
    $arguments = @{ Target = $Target; TestTargets = $TestTargets; TestFilter = $TestFilter; BuildDirectory = $BuildDirectory }
    if ($Record) { $arguments.Record = $true }
    if ($Measure) { $arguments.Measure = $true }
    & (Join-Path $PSScriptRoot 'scripts/invoke-compact-validation.ps1') @arguments
    exit $LASTEXITCODE
}
if ($Record -or $Measure) { throw 'Record and Measure require Compact.' }
$repoRoot = (Resolve-Path $PSScriptRoot).Path
$msysRoot = Join-Path $repoRoot '.tools\msys64'
& (Join-Path $PSScriptRoot 'bootstrap-toolchain.ps1')
$cmake = Join-Path $msysRoot 'ucrt64\bin\cmake.exe'
$make = (Join-Path $msysRoot 'usr\bin\make.exe').Replace([char]92, [char]47)
$compiler = (Join-Path $msysRoot 'ucrt64\bin\g++.exe').Replace([char]92, [char]47)
$prefix = (Join-Path $msysRoot 'ucrt64').Replace([char]92, [char]47)
$env:PATH = (Join-Path $msysRoot 'ucrt64\bin') + ';' + (Join-Path $msysRoot 'usr\bin') + ';' + $env:PATH
$env:CMAKE = $cmake
$env:CMAKE_GENERATOR = 'Unix Makefiles'
$env:CMAKE_ARGS = "-DCMAKE_CXX_COMPILER=`"$compiler`" -DCMAKE_MAKE_PROGRAM=`"$make`" -DCMAKE_PREFIX_PATH=`"$prefix`" -DBoost_ROOT=`"$prefix`""
$env:BUILD_DIR = $BuildDirectory
if ($Target -eq 'clean') {
    $resolvedBuildDirectory = [IO.Path]::GetFullPath((Join-Path $repoRoot $BuildDirectory))
    if (-not $resolvedBuildDirectory.StartsWith($repoRoot + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'BuildDirectory for clean must be inside the repository.'
    }
}
$env:TEST_BUILD_DIR = $BuildDirectory
if ($Target -eq 'benchmark') {
    & $cmake -S . -B $BuildDirectory
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $cmake --build $BuildDirectory --config Release --target hermit_performance_benchmark hermit hermit_shared
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & (Join-Path $BuildDirectory 'hermit_performance_benchmark.exe') $BenchmarkGroup
    exit $LASTEXITCODE
}
$makeArgs = @($Target)
if ($Target -eq 'test-affected') {
    if ($TestTargets.Count -eq 0) { throw 'Pass -TestTargets hermit_test_<module> for test-affected.' }
    if ($TestTargets | Where-Object { $_ -notmatch '^hermit_test_[a-z0-9_]+$' }) { throw 'Invalid test target name.' }
    if ($TestFilter -ne '*' -and $TestTargets -contains 'hermit_test_library') { throw 'The library test does not support Google Test filters.' }
    $env:TEST_TARGETS = $TestTargets -join ' '
    $env:TEST_FILTER = $TestFilter
}
if ($Target -eq 'toolchain-info') {
    Write-Output "Make: $make"
    & $make --version
    Write-Output "CMake: $cmake"
    & $cmake --version
    Write-Output "C++ compiler: $compiler"
    & $compiler --version
    exit 0
}
& $make @makeArgs
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }



