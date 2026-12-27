[CmdletBinding()]
param([ValidateRange(3, 100)][int]$Runs = 15)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$exe = Join-Path $root 'build-network/hermit.exe'
$env:PATH = (Join-Path $root '.tools/msys64/ucrt64/bin') + ';' + (Join-Path $root '.tools/msys64/usr/bin') + ';' + $env:PATH
function Measure-HelpInvocation
{
    $start = [Diagnostics.ProcessStartInfo]::new($exe)
    $start.ArgumentList.Add('--help')
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $process = [Diagnostics.Process]::Start($start)
    try
    {
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (!$process.WaitForExit(15000)) { $process.Kill($true); throw 'Startup timed out.' }
        $watch.Stop()
        if ($process.ExitCode -ne 0 -or !$stdout.Result -or $stderr.Result) { throw 'Help invocation failed.' }
        $watch.Elapsed.TotalMilliseconds
    }
    finally { $process.Dispose() }
}
$null = Measure-HelpInvocation
$samples = @(for ($i = 0; $i -lt $Runs; ++$i) { Measure-HelpInvocation }) | Sort-Object
[pscustomobject]@{
    Runs = $Runs
    MinimumMs = [math]::Round($samples[0], 2)
    MedianMs = [math]::Round(($samples[[int][math]::Floor(($Runs - 1) / 2)] + $samples[[int][math]::Floor($Runs / 2)]) / 2, 2)
    MaximumMs = [math]::Round($samples[-1], 2)
    ExecutableBytes = (Get-Item -LiteralPath $exe).Length
}
