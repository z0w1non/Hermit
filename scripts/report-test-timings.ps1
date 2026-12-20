[CmdletBinding()]
param(
    [string]$BuildDirectory = 'build-network',
    [ValidateRange(1, 1000)][int]$Top = 15,
    [switch]$SelfTest,
    [switch]$SaveSnapshot,
    [switch]$CompareSnapshot
)

$ErrorActionPreference = 'Stop'
function Read-TestTimings
{
    param([string]$Content)
    $modules = @()
    $cases = @()
    foreach ($block in ($Content -split '(?m)^\d+/\d+ Testing: ' | Select-Object -Skip 1)) {
        $name = ($block -split '\r?\n', 2)[0].Trim()
        if ($block -match 'Test time =\s*(\d+(?:\.\d+)?) sec') {
            $modules += [pscustomobject]@{ Module = $name; Seconds = [double]::Parse($Matches[1], [Globalization.CultureInfo]::InvariantCulture) }
        }
        foreach ($match in [regex]::Matches($block, '(?m)^\[       OK \] (\S+) \((\d+) ms\)')) {
            $cases += [pscustomobject]@{ Module = $name; Case = $match.Groups[1].Value; Milliseconds = [int]$match.Groups[2].Value }
        }
    }
    return @{ Modules = $modules; Cases = $cases }
}
function Get-TimingSnapshotPath
{
    if ($BuildDirectory -notmatch '^build-[A-Za-z0-9_-]+$') { throw 'Invalid snapshot build directory.' }
    $root = (Resolve-Path (Split-Path $PSScriptRoot)).Path
    $directory = Join-Path $root $BuildDirectory
    $path = Join-Path $directory 'test-timings-snapshot.json'
    foreach ($item in @($directory, $path))
    {
        if ((Test-Path -LiteralPath $item) -and ((Get-Item -LiteralPath $item).Attributes -band [IO.FileAttributes]::ReparsePoint))
        { throw 'Snapshot must not use a reparse point.' }
    }
    & git -C $root check-ignore -q -- $path
    if ($LASTEXITCODE -ne 0) { throw 'Snapshot requires an ignored build directory.' }
    return $path
}

function Compare-TimingSnapshots
{
    param($Previous, $Current)
    if ($Previous.version -ne 1 -or $Current.version -ne 1) { throw 'Unsupported timing snapshot.' }
    $before = [Collections.Generic.Dictionary[string,double]]::new([StringComparer]::Ordinal)
    foreach ($module in $Previous.Modules) { $before['module:' + $module.Module] = [double]$module.Seconds }
    foreach ($case in $Previous.Cases) { $before['case:' + $case.Module + '/' + $case.Case] = [double]$case.Milliseconds / 1000 }
    $after = [Collections.Generic.Dictionary[string,double]]::new([StringComparer]::Ordinal)
    foreach ($module in $Current.Modules) { $after['module:' + $module.Module] = [double]$module.Seconds }
    foreach ($case in $Current.Cases) { $after['case:' + $case.Module + '/' + $case.Case] = [double]$case.Milliseconds / 1000 }
    $changes = foreach ($key in $after.Keys)
    {
        if ($before.ContainsKey($key))
        {
            [pscustomobject]@{ Name = $key; DeltaSeconds = $after[$key] - $before[$key]; Status = 'compared' }
        }
        else { [pscustomobject]@{ Name = $key; DeltaSeconds = $null; Status = 'added' } }
    }
    foreach ($key in $before.Keys)
    {
        if (!$after.ContainsKey($key)) { [pscustomobject]@{ Name = $key; DeltaSeconds = $null; Status = 'missing' } }
    }
    $changes
}
if ($SelfTest) {
    $sample = "1/2 Testing: example`n[       OK ] suite.case (12 ms)`nTest time = 1.25 sec`n2/2 Testing: failed`nTest time = 0 sec"
    $parsed = Read-TestTimings $sample
    if ($parsed.Modules.Count -ne 2 -or $parsed.Modules[0].Seconds -ne 1.25 -or
        $parsed.Cases.Count -ne 1 -or $parsed.Cases[0].Milliseconds -ne 12 -or
        (Read-TestTimings '').Modules.Count -ne 0) { throw 'Timing parser self-test failed.' }
    $old = @{ version = 1; Modules = @(@{ Module = 'a'; Seconds = 2 }); Cases = @() }
    $new = @{ version = 1; Modules = @(@{ Module = 'a'; Seconds = 3 }, @{ Module = 'b'; Seconds = 1 }); Cases = @() }
    $delta = @(Compare-TimingSnapshots $old $new)
    if ($delta.Count -ne 2 -or !($delta | Where-Object { $_.Name -eq 'module:a' -and $_.DeltaSeconds -eq 1 }) -or
        !($delta | Where-Object { $_.Status -eq 'added' })) { throw 'Timing comparison failed.' }
    'Timing parser self-test passed.'
    return
}
$log = Join-Path $BuildDirectory 'Testing/Temporary/LastTest.log'
if (!(Test-Path -LiteralPath $log -PathType Leaf)) { throw 'Run CTest first to create LastTest.log.' }
$parsed = Read-TestTimings (Get-Content -LiteralPath $log -Raw)
if (!$parsed.Modules.Count) { throw 'No CTest module timings found.' }
'Slowest CTest modules (seconds)'
$parsed.Modules | Sort-Object Seconds -Descending | Select-Object -First $Top | Format-Table -AutoSize
'Slowest successful Google Test cases (milliseconds)'
$parsed.Cases | Sort-Object Milliseconds -Descending | Select-Object -First $Top | Format-Table -AutoSize
'Module durations overlap when CTest runs in parallel. Use the CTest summary for wall time.'

if ($SaveSnapshot -or $CompareSnapshot)
{
    $snapshotPath = Get-TimingSnapshotPath
    $snapshot = @{ version = 1; Modules = @($parsed.Modules); Cases = @($parsed.Cases) }
    if ($CompareSnapshot)
    {
        if (!(Test-Path -LiteralPath $snapshotPath -PathType Leaf)) { throw 'No timing snapshot found.' }
        $previous = Get-Content -LiteralPath $snapshotPath -Raw | ConvertFrom-Json
        $changes = @(Compare-TimingSnapshots $previous $snapshot)
        "added=$(@($changes | Where-Object Status -eq 'added').Count) missing=$(@($changes | Where-Object Status -eq 'missing').Count)"
        $changes | Where-Object { $_.Status -eq 'compared' -and $_.DeltaSeconds -ne 0 } |
            Sort-Object @{ Expression = { [math]::Abs($_.DeltaSeconds) }; Descending = $true } |
            Select-Object -First $Top | Format-Table -AutoSize
    }
    if ($SaveSnapshot)
    {
        $snapshot | ConvertTo-Json -Depth 6 -Compress | Set-Content -LiteralPath $snapshotPath -Encoding UTF8
        'snapshot=saved'
    }
}
