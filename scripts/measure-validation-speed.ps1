[CmdletBinding()]
param(
    [ValidateSet('build', 'build-tests', 'test', 'test-affected', 'check-cli-option-inventory', 'check-runtime-dispatch')]
    [string]$Target = 'build',
    [string[]]$TestTargets = @(),
    [string]$TestFilter = '*',
    [string]$BuildDirectory = 'build-network',
    [ValidateRange(1, 5)][int]$Repeat = 1,
    [switch]$SerialSteps,
    [switch]$CacheStats,
    [switch]$SelfTest
)
$ErrorActionPreference = 'Stop'

function Get-BuildStepMarker
{
    param([string]$Line)
    if ($Line -match 'Building CXX object\s+.*?CMakeFiles/([A-Za-z0-9_]+)\.dir[/\\](.+?\.cpp)\.(?:obj|o)(?:\s|$)')
    {
        $source = $Matches[2].Replace('\', '/')
        if ($source -match '^(?:Hermit|test|library|tools)/[A-Za-z0-9_./-]+$' -and $source -notmatch '\.\.')
        { return @{ Kind = 'compile'; Name = $source } }
        return @{ Kind = 'compile'; Name = $Matches[1] }
    }
    if ($Line -match 'Linking CXX')
    {
        $name = 'target'
        if ($Line -match 'CMakeFiles/([A-Za-z0-9_]+)\.dir') { $name = $Matches[1] }
        elseif ($Line -match 'Linking CXX .*? ([A-Za-z0-9_.-]+)\s*$') { $name = $Matches[1] }
        return @{ Kind = 'link'; Name = $name }
    }
    if ($Line -match '\[\s*\d+%\]\s+Built target') { return @{ Kind = 'end'; Name = '' } }
}

function Get-CacheCounters
{
    param([string]$Executable)
    if (!(Test-Path -LiteralPath $Executable -PathType Leaf)) { return $null }
    $lines = @(& $Executable --print-stats 2>$null)
    if ($LASTEXITCODE -ne 0) { return $null }
    $stats = @{}
    foreach ($line in $lines)
    {
        if ($line -match '^(direct_cache_hit|preprocessed_cache_hit|cache_miss)\s+(\d+)$')
        { $stats[$Matches[1]] = [long]$Matches[2] }
    }
    if ($stats.Count -ne 3) { return $null }
    return $stats
}

if ($SelfTest)
{
    $marker = Get-BuildStepMarker ' [ 12%] Building CXX object CMakeFiles/hermit_core.dir/Hermit/example.cpp.obj'
    if ($marker.Kind -ne 'compile' -or $marker.Name -ne 'Hermit/example.cpp') { throw 'Compile marker failed.' }
    $marker = Get-BuildStepMarker '[ 90%] Linking CXX static library libhermit_core.a'
    if ($marker.Kind -ne 'link' -or $marker.Name -ne 'libhermit_core.a') { throw 'Link marker failed.' }
    if ((Get-BuildStepMarker '[100%] Built target hermit').Kind -ne 'end') { throw 'End marker failed.' }
    'Speed measurement self-test passed.'
    return
}
if ($SerialSteps -and $Target -notin @('build', 'build-tests')) { throw 'SerialSteps requires a build target.' }
if ($Target -eq 'test-affected' -and !$TestTargets.Count) { throw 'TestTargets are required.' }
$root = (Resolve-Path (Split-Path $PSScriptRoot)).Path
$launcher = Join-Path $root 'build.ps1'
$cache = Join-Path $root '.tools/msys64/ucrt64/bin/ccache.exe'
$oldJobs = $env:BUILD_JOBS
$durations = @()
try
{
    if ($SerialSteps) { $env:BUILD_JOBS = '1' }
    for ($round = 1; $round -le $Repeat; ++$round)
    {
        $before = if ($CacheStats) { Get-CacheCounters $cache } else { $null }
        $arguments = @{ Target = $Target; BuildDirectory = $BuildDirectory }
        if ($Target -eq 'test-affected') { $arguments.TestTargets = $TestTargets; $arguments.TestFilter = $TestFilter }
        if (!$SerialSteps) { $arguments.Compact = $true }
        $steps = [Collections.Generic.List[object]]::new()
        $step = @{ Active = $null; Timer = $null }
        $timer = [Diagnostics.Stopwatch]::StartNew()
        & $launcher @arguments *>&1 | ForEach-Object {
            if ($SerialSteps)
            {
                $marker = Get-BuildStepMarker ([string]$_)
                if ($marker)
                {
                    if ($step.Timer)
                    {
                        $step.Timer.Stop()
                        $steps.Add([pscustomobject]@{ Kind = $step.Active.Kind; Name = $step.Active.Name; Seconds = $step.Timer.Elapsed.TotalSeconds })
                        $step.Timer = $null
                    }
                    if ($marker.Kind -ne 'end')
                    { $step.Active = $marker; $step.Timer = [Diagnostics.Stopwatch]::StartNew() }
                }
            }
        }
        $code = $LASTEXITCODE
        $timer.Stop()
        if ($step.Timer)
        {
            $step.Timer.Stop()
            $steps.Add([pscustomobject]@{ Kind = $step.Active.Kind; Name = $step.Active.Name; Seconds = $step.Timer.Elapsed.TotalSeconds })
        }
        if ($code -ne 0) { "round=$round exit=$code"; 'Run the launcher without Compact for diagnostics.'; exit $code }
        $durations += $timer.Elapsed.TotalSeconds
        "round=$round target=$Target seconds=$($timer.Elapsed.TotalSeconds.ToString('F2', [Globalization.CultureInfo]::InvariantCulture)) exit=0"
        if ($SerialSteps)
        {
            "steps=$($steps.Count) timing=serial-output-interval"
            $steps | Sort-Object Seconds -Descending | Select-Object -First 10 | ForEach-Object {
                "$($_.Kind) $($_.Name) seconds=$($_.Seconds.ToString('F2', [Globalization.CultureInfo]::InvariantCulture))"
            }
        }
        if ($CacheStats)
        {
            $after = Get-CacheCounters $cache
            if (!$before -or !$after) { 'cache_delta=unavailable' }
            else
            {
                $direct = $after.direct_cache_hit - $before.direct_cache_hit
                $preprocessed = $after.preprocessed_cache_hit - $before.preprocessed_cache_hit
                $miss = $after.cache_miss - $before.cache_miss
                if ($direct -lt 0 -or $preprocessed -lt 0 -or $miss -lt 0) { 'cache_delta=invalid' }
                else { "cache_direct_hits=$direct cache_preprocessed_hits=$preprocessed cache_misses=$miss" }
            }
        }
    }
    $sorted = @($durations | Sort-Object)
    $mid = [int][math]::Floor($sorted.Count / 2)
    $median = if ($sorted.Count % 2) { $sorted[$mid] } else { ($sorted[$mid - 1] + $sorted[$mid]) / 2 }
    "median_seconds=$($median.ToString('F2', [Globalization.CultureInfo]::InvariantCulture))"
}
finally { $env:BUILD_JOBS = $oldJobs }
