[CmdletBinding()]
param(
    [string]$BuildDirectory = 'build-network',
    [ValidateRange(1, 1000)][int]$Top = 15,
    [switch]$SelfTest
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
if ($SelfTest) {
    $sample = "1/2 Testing: example`n[       OK ] suite.case (12 ms)`nTest time = 1.25 sec`n2/2 Testing: failed`nTest time = 0 sec"
    $parsed = Read-TestTimings $sample
    if ($parsed.Modules.Count -ne 2 -or $parsed.Modules[0].Seconds -ne 1.25 -or
        $parsed.Cases.Count -ne 1 -or $parsed.Cases[0].Milliseconds -ne 12 -or
        (Read-TestTimings '').Modules.Count -ne 0) { throw 'Timing parser self-test failed.' }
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
