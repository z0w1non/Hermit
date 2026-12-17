[CmdletBinding()]
param([string]$BuildDirectory = 'build-network')

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$build = [IO.Path]::GetFullPath((Join-Path $repo $BuildDirectory))
if (!$build.StartsWith($repo + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Build directory must be inside the repository.'
}
$executable = Join-Path $build 'hermit_test_core_runtime.exe'
if (!(Test-Path -LiteralPath $executable)) { throw 'Build the runtime test target first.' }
$msys = Join-Path $repo '.tools/msys64'
$start = [Diagnostics.ProcessStartInfo]::new($executable, '--gtest_filter=backend_contract.pending_stream_buffer_is_bounded')
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.RedirectStandardOutput = $true
$start.RedirectStandardError = $true
$start.EnvironmentVariables['PATH'] = (Join-Path $msys 'ucrt64/bin') + ';' + (Join-Path $msys 'usr/bin') + ';' + $env:PATH
$timer = [Diagnostics.Stopwatch]::StartNew()
$process = [Diagnostics.Process]::Start($start)
try {
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    $peak = 0L
    while (!$process.HasExited) {
        try { $process.Refresh(); $peak = [math]::Max($peak, $process.PeakWorkingSet64) } catch [InvalidOperationException] {}
        Start-Sleep -Milliseconds 5
    }
    $process.WaitForExit()
    $timer.Stop()
    $output = $stdout.GetAwaiter().GetResult()
    $errors = $stderr.GetAwaiter().GetResult()
    if ($output -notmatch '\[  PASSED  \] 1 test' -or $errors) { throw 'Expected stream buffer test did not pass.' }
    Write-Output ("Stream buffer test exit={0}, elapsed_seconds={1:F2}, sampled_process_peak_working_set_bytes={2}" -f $process.ExitCode, $timer.Elapsed.TotalSeconds, $peak)
    if ($process.ExitCode -ne 0) { throw 'Stream buffer test failed.' }
} finally { $process.Dispose() }
