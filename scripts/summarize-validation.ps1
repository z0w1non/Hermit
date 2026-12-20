[CmdletBinding()]
param([string]$BuildDirectory = 'build-network', [switch]$InspectPe, [switch]$SelfTest)
$ErrorActionPreference = 'Stop'

function Get-CtestSummary
{
    param([string[]]$Lines)
    $passed = @($Lines | Where-Object { $_ -eq 'Test Passed.' }).Count
    $failed = @($Lines | Where-Object { $_ -eq 'Test Failed.' }).Count
    [pscustomobject]@{ Passed = $passed; Failed = $failed }
}

if ($SelfTest)
{
    $summary = Get-CtestSummary @('Test Passed.', 'Test Failed.', 'other', 'Test Passed.')
    if ($summary.Passed -ne 2 -or $summary.Failed -ne 1) { throw 'Diagnostic summary self-test failed.' }
    'Diagnostic summary self-test passed.'
    return
}
if ($BuildDirectory -notmatch '^build-[A-Za-z0-9_-]+$') { throw 'Invalid build directory.' }
$root = (Resolve-Path (Split-Path $PSScriptRoot)).Path
$build = Join-Path $root $BuildDirectory
if (!(Test-Path -LiteralPath $build -PathType Container) -or
    ((Get-Item -LiteralPath $build).Attributes -band [IO.FileAttributes]::ReparsePoint))
{ throw 'Expected a project build directory.' }
$log = Join-Path $build 'Testing/Temporary/LastTest.log'
if (Test-Path -LiteralPath $log -PathType Leaf)
{
    $summary = Get-CtestSummary (Get-Content -LiteralPath $log)
    "last_ctest_passed=$($summary.Passed) last_ctest_failed=$($summary.Failed)"
}
else { 'last_ctest=unavailable' }
$report = & (Join-Path $PSScriptRoot 'report-executable-footprint.ps1') -BuildDirectory $BuildDirectory -InspectPe:$InspectPe -Json | ConvertFrom-Json
"built_targets=$($report.Summary.BuiltTargets) test_targets=$($report.Summary.TestTargets) test_bytes=$($report.Summary.TestBytes)"
"application_sdk_bytes=$($report.Summary.ApplicationSdkBytes) unregistered=$($report.Unregistered.Count)"
if ($InspectPe) { "distribution_bytes=$($report.Summary.DistributionBytes) unresolved=$($report.Summary.UnresolvedDependencies)" }
$records = @(Get-ChildItem -LiteralPath $build -Filter 'validation-*.json' -File | Sort-Object LastWriteTimeUtc -Descending)
$seen = @{}
foreach ($file in $records)
{
    if ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) { continue }
    try { $record = Get-Content -LiteralPath $file.FullName -Raw | ConvertFrom-Json } catch { continue }
    if ($record.version -ne 1 -or $record.target -notmatch '^[a-z-]+$' -or $seen.ContainsKey($record.target)) { continue }
    $seen[$record.target] = $true
    "record_target=$($record.target) exit=$($record.exit_code) seconds=$($record.seconds)"
}
'Validation records and the last CTest log may be partial or stale.'
