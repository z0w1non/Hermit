[CmdletBinding()]
param(
    [string]$BuildDirectory = 'build-network',
    [ValidateRange(1, 10)][int]$Runs = 3,
    [ValidateSet('all', 'media', 'escape', 'lookup')][string]$Group = 'all'
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$build = [IO.Path]::GetFullPath((Join-Path $repo $BuildDirectory))
if (!$build.StartsWith($repo + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Build directory must be inside the repository.'
}
$executable = Join-Path $build 'hermit_performance_benchmark.exe'
if (!(Test-Path -LiteralPath $executable -PathType Leaf)) { throw 'Build the benchmark first.' }
$msys = Join-Path $repo '.tools/msys64'
for ($run = 1; $run -le $Runs; ++$run) {
    $start = [Diagnostics.ProcessStartInfo]::new($executable, $Group)
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $start.EnvironmentVariables['PATH'] = (Join-Path $msys 'ucrt64/bin') + ';' + (Join-Path $msys 'usr/bin') + ';' + $env:PATH
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $process = [Diagnostics.Process]::Start($start)
    try {
        $null = $process.Handle
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        $peak = 0L
        while (!$process.HasExited) {
            try { $process.Refresh(); $peak = [math]::Max($peak, $process.PeakWorkingSet64) } catch [InvalidOperationException] {}
            Start-Sleep -Milliseconds 5
        }
        $process.WaitForExit()
        try { $peak = [math]::Max($peak, $process.PeakWorkingSet64) } catch [InvalidOperationException] {}
        $timer.Stop()
        $output = $stdout.GetAwaiter().GetResult()
        $errors = $stderr.GetAwaiter().GetResult()
        if ($process.ExitCode -ne 0 -or $errors -or ($Group -in @('all', 'media') -and $output -notmatch 'large video bodies multipart') -or !$output) {
            throw 'Benchmark failed.'
        }
        "Run=$run elapsed_seconds=$($timer.Elapsed.TotalSeconds.ToString('F3', [Globalization.CultureInfo]::InvariantCulture)) peak_working_set_bytes=$peak"
        $output -split '\r?\n' | Where-Object { $_ -match '^(small|large) (openpi|video bodies|parse)' -or ($Group -in @('escape', 'lookup') -and $_ -match 'median_ms=') }
    } finally { $process.Dispose() }
}
