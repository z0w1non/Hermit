[CmdletBinding()]
param(
    [string]$BuildDirectory = 'build-network',
    [ValidateSet('stream-buffer','base64-payload','image-batch','image-multipart')][string]$Scenario = 'stream-buffer'
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$build = [IO.Path]::GetFullPath((Join-Path $repo $BuildDirectory))
if (!$build.StartsWith($repo + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Build directory must be inside the repository.'
}
$test = switch ($Scenario) {
    'stream-buffer' { @{ Executable = 'hermit_test_core_runtime.exe'; Filter = 'backend_contract.pending_stream_buffer_is_bounded' } }
    'base64-payload' { @{ Executable = 'hermit_test_core.exe'; Filter = 'string_utils.base64_round_trips_representative_binary_payload' } }
    'image-batch' { @{ Executable = 'hermit_test_llm_backend.exe'; Filter = 'llm_backend_parameters.koboldcpp_batch_preserves_large_binary_images' } }
    'image-multipart' { @{ Executable = 'hermit_test_llm_backend.exe'; Filter = 'llm_backend_parameters.koboldcpp_multipart_preserves_large_binary_inputs' } }
}
$executable = Join-Path $build $test.Executable
if (!(Test-Path -LiteralPath $executable)) { throw 'Build the runtime test target first.' }
$msys = Join-Path $repo '.tools/msys64'
$start = [Diagnostics.ProcessStartInfo]::new($executable, ('--gtest_filter=' + $test.Filter))
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.RedirectStandardOutput = $true
$start.RedirectStandardError = $true
$start.EnvironmentVariables['PATH'] = (Join-Path $msys 'ucrt64/bin') + ';' + (Join-Path $msys 'usr/bin') + ';' + $env:PATH
if ($Scenario -eq 'image-multipart') { $start.EnvironmentVariables['HERMIT_SAMPLE_MULTIPART_MEMORY'] = '1' }
$timer = [Diagnostics.Stopwatch]::StartNew()
$process = [Diagnostics.Process]::Start($start)
try {
    # Retain the process handle so peak counters remain available after a short test exits.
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
    if ($output -notmatch '\[  PASSED  \] 1 test' -or $errors) { throw 'Expected measurement test did not pass.' }
    Write-Output ("Scenario={0}, exit={1}, elapsed_seconds={2:F2}, sampled_process_peak_working_set_bytes={3}" -f $Scenario, $process.ExitCode, $timer.Elapsed.TotalSeconds, $peak)
    if ($process.ExitCode -ne 0) { throw 'Measurement test failed.' }
} finally { $process.Dispose() }
