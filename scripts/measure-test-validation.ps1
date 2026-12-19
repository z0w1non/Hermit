[CmdletBinding()]
param([switch]$Serial)

$ErrorActionPreference = 'Stop'
$previousJobs = $env:CTEST_JOBS
try {
    if ($Serial) { $env:CTEST_JOBS = '1' }
    $launcher = Join-Path $PSScriptRoot '../build.ps1'
    $buildTimer = [Diagnostics.Stopwatch]::StartNew()
    $buildOutput = @(& $launcher build-tests)
    $buildExitCode = $LASTEXITCODE
    $buildTimer.Stop()
    if ($buildExitCode -ne 0) {
        $buildOutput | Select-Object -Last 60 | Write-Output
        exit $buildExitCode
    }
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $output = @(& $launcher test)
    $exitCode = $LASTEXITCODE
    $timer.Stop()
    $match = [regex]::Match(($output -join "`n"), 'Total Test time \(real\) =\s*([\d.]+) sec')
    Write-Output ("Build launcher elapsed: {0:F2} s" -f $buildTimer.Elapsed.TotalSeconds)
    Write-Output ("Test launcher elapsed: {0:F2} s; exit: {1}" -f $timer.Elapsed.TotalSeconds, $exitCode)
    if ($match.Success) {
        Write-Output ("CTest wall time: {0} s" -f $match.Groups[1].Value)
    }
    if ($exitCode -ne 0) {
        $output | Select-Object -Last 60 | Write-Output
        exit $exitCode
    }
    if (!$match.Success) { throw 'CTest wall time was not reported.' }
}
finally
{
    $env:CTEST_JOBS = $previousJobs
}
