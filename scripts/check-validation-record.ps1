[CmdletBinding()]
param(
    [ValidateSet('build', 'build-library', 'build-replay', 'build-tests', 'test', 'test-affected', 'test-package', 'check-cli-option-inventory', 'check-runtime-dispatch', 'test-integration-gates')]
    [string]$Target,
    [string[]]$TestTargets = @(),
    [string]$TestFilter = '*',
    [string]$BuildDirectory = 'build-network',
    [switch]$SelfTest
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'validation-record.ps1')
if ($SelfTest)
{
    if ((Test-ValidationRecord $null 'a') -ne 'missing' -or
        (Test-ValidationRecord @{version=1; exit_code=1; fingerprint='a'} 'a') -ne 'failed' -or
        (Test-ValidationRecord @{version=1; exit_code=0; fingerprint='a'} 'b') -ne 'stale' -or
        (Test-ValidationRecord @{version=1; exit_code=0; fingerprint='a'} 'a') -ne 'matching-success')
    { throw 'Record comparison self-test failed.' }
    'Validation record self-test passed.'
    return
}
if (!$Target) { throw 'Target is required.' }
$path = Get-ValidationRecordPath $BuildDirectory $Target $TestTargets $TestFilter
if (!(Test-Path -LiteralPath $path -PathType Leaf)) { 'status=missing'; return }
if ((Get-Item -LiteralPath $path).Attributes -band [IO.FileAttributes]::ReparsePoint) { 'status=invalid'; return }
try
{
    $record = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
    if ($record.target -cne $Target) { 'status=invalid'; return }
    $fingerprint = Get-ValidationFingerprint -BuildDirectory $BuildDirectory
    'status=' + (Test-ValidationRecord $record $fingerprint)
}
catch { 'status=invalid' }
# A matching record is advisory and never skips a requested validation.
