[CmdletBinding()]
param(
    [string]$BuildDirectory = 'build-network',
    [ValidateRange(1, 1000)][int]$Top = 15
)

$ErrorActionPreference = 'Stop'
$log = Join-Path $BuildDirectory 'Testing/Temporary/LastTest.log'
if (!(Test-Path -LiteralPath $log -PathType Leaf)) { throw 'Run CTest first to create LastTest.log.' }

$content = Get-Content -LiteralPath $log -Raw
$modules = @()
$cases = @()
foreach ($block in ($content -split '(?m)^\d+/\d+ Testing: ' | Select-Object -Skip 1)) {
    $name = ($block -split '\r?\n', 2)[0].Trim()
    if ($block -match 'Test time =\s*([\d.]+) sec') {
        $modules += [pscustomobject]@{ Module = $name; Seconds = [double]::Parse($Matches[1], [Globalization.CultureInfo]::InvariantCulture) }
    }
    foreach ($match in [regex]::Matches($block, '(?m)^\[       OK \] (\S+) \((\d+) ms\)')) {
        $cases += [pscustomobject]@{ Module = $name; Case = $match.Groups[1].Value; Milliseconds = [int]$match.Groups[2].Value }
    }
}
if (!$modules.Count) { throw 'No CTest module timings found.' }
'Slowest CTest modules (seconds)'
$modules | Sort-Object Seconds -Descending | Select-Object -First $Top | Format-Table -AutoSize
'Slowest successful Google Test cases (milliseconds)'
$cases | Sort-Object Milliseconds -Descending | Select-Object -First $Top | Format-Table -AutoSize
'Module durations overlap when CTest runs in parallel. Use the CTest summary for wall time.'
