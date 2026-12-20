[CmdletBinding()]
param(
    [ValidateSet('build', 'build-library', 'build-replay', 'build-tests', 'test', 'test-affected', 'test-package', 'check-cli-option-inventory', 'check-runtime-dispatch', 'test-integration-gates')]
    [string]$Target,
    [string[]]$TestTargets = @(),
    [string]$TestFilter = '*',
    [string]$BuildDirectory = 'build-network',
    [switch]$Record,
    [switch]$Measure,
    [switch]$SelfTest
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'validation-output.ps1')
if ($SelfTest)
{
    $event = Get-ValidationEvent '100% tests passed, 0 tests failed out of 17'
    if ($event.Total -ne 17 -or $event.Failed -ne 0) { throw 'CTest parsing failed.' }
    $event = Get-ValidationEvent '100% tests passed out of 1'
    if ($event.Total -ne 1 -or $event.Failed -ne 0) { throw 'CTest success parsing failed.' }
    $event = Get-ValidationEvent 'F:/private/Hermit/example.cpp:42:3: error: sensitive text'
    if ($event.Location -ne 'Hermit/example.cpp:42' -or ($event | Out-String) -match 'sensitive|private') { throw 'Error redaction failed.' }
    $event = Get-ValidationEvent ' 2/17 Test #2: hermit_test_core ....***Failed 0.1 sec'
    if ($event.Name -ne 'hermit_test_core') { throw 'Failure parsing failed.' }
    $event = Get-ValidationEvent 'make[2]: *** No rule to make target'
    if ($event.Location -ne 'build') { throw 'Build failure parsing failed.' }
    if ($null -ne (Get-ValidationEvent 'arbitrary secret output')) { throw 'Unexpected output retained.' }
    'Compact validation self-test passed.'
    return
}
if (!$Target) { throw 'Target is required.' }
$launcher = Join-Path (Split-Path $PSScriptRoot) 'build.ps1'
$arguments = @{ Target = $Target; TestTargets = $TestTargets; TestFilter = $TestFilter; BuildDirectory = $BuildDirectory }
$before = $null
if ($Record)
{
    . (Join-Path $PSScriptRoot 'validation-record.ps1')
    $before = Get-ValidationFingerprint -BuildDirectory $BuildDirectory
}
$state = @{ InputChars = 0L; Compile = 0; Link = 0; CTest = $null; Errors = @{}; Failures = @{} }
$timer = [Diagnostics.Stopwatch]::StartNew()
$code = 1
try
{
    & $launcher @arguments *>&1 | ForEach-Object {
        $line = [string]$_
        $state.InputChars += $line.Length + 1
        $event = Get-ValidationEvent $line
        if ($null -ne $event)
        {
            switch ($event.Kind)
            {
                'compile' { $state.Compile++ }
                'link' { $state.Link++ }
                'ctest' { $state.CTest = $event }
                'test-failure' { $state.Failures[$event.Name] = $true }
                'case-failure' { $state.Failures[$event.Name] = $true }
                'error' { $state.Errors[([string]$event.Location)] = $true }
            }
        }
    }
    $code = $LASTEXITCODE
}
catch
{
    # Exception text may contain paths or command arguments.
    $state.Errors[''] = $true
    $code = 1
}
finally { $timer.Stop() }
$seconds = [math]::Round($timer.Elapsed.TotalSeconds, 2)
$lines = [Collections.Generic.List[string]]::new()
$lines.Add("target=$Target exit=$code seconds=$seconds compiled=$($state.Compile) linked=$($state.Link)")
if ($state.CTest) { $lines.Add("ctest_total=$($state.CTest.Total) failed=$($state.CTest.Failed)") }
if ($code -ne 0)
{
    foreach ($name in @($state.Failures.Keys | Sort-Object | Select-Object -First 20)) { $lines.Add("failed=$name") }
    foreach ($name in @($state.Errors.Keys | Sort-Object | Select-Object -First 20))
    {
        if ($name -eq 'build') { $lines.Add('error=build') }
        elseif ($name) { $lines.Add("error_at=$name") }
        else { $lines.Add('error=unclassified') }
    }
    $lines.Add('Use the original launcher without -Compact for detailed diagnostics.')
}
foreach ($line in $lines) { $line }
if ($Measure)
{
    $outputChars = 0L
    foreach ($line in $lines) { $outputChars += $line.Length + 1 }
    "input_chars=$($state.InputChars) summary_chars=$outputChars"
}
if ($Record)
{
    $after = Get-ValidationFingerprint -BuildDirectory $BuildDirectory
    $recordArguments = @{ BuildDirectory = $BuildDirectory; Target = $Target; TestTargets = $TestTargets; TestFilter = $TestFilter; Before = $before; After = $after; ExitCode = $code; Seconds = $seconds }
    Write-ValidationRecord @recordArguments
}
exit $code
