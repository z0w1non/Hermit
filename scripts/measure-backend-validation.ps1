[CmdletBinding()]
param(
    [string]$BuildDirectory = 'build-network',
    [string]$RecompileSource,
    [string[]]$TestTargets = @('hermit_test_core_cli', 'hermit_test_core_runtime', 'hermit_test_public_api')
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$build = [IO.Path]::GetFullPath((Join-Path $repo $BuildDirectory))
if (!$build.StartsWith($repo + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Build directory must be inside the repository.'
}
function Get-ObjectTimestamps {
    $timestamps = @{}
    $core = Join-Path $build 'CMakeFiles/hermit_core.dir'
    if (Test-Path -LiteralPath $core) {
        foreach ($file in Get-ChildItem -LiteralPath $core -Recurse -Filter '*.obj' -File) {
            $timestamps[$file.FullName] = $file.LastWriteTimeUtc.Ticks
        }
    }
    return $timestamps
}

$before = Get-ObjectTimestamps
$timer = [Diagnostics.Stopwatch]::StartNew()
if ($BuildDirectory -notmatch '^[a-zA-Z0-9_./-]+$' -or ($TestTargets | Where-Object { $_ -notmatch '^hermit_test_[a-z0-9_]+$' })) {
    throw 'Invalid build directory or test target.'
}
$launcher = (Join-Path $repo 'build.ps1').Replace("'", "''")
$targetList = ($TestTargets | ForEach-Object { "'$_'" }) -join ','
$command = "& '$launcher' test-affected -BuildDirectory '$BuildDirectory' -TestTargets @($targetList); exit `$LASTEXITCODE"
$source = $null
if ($RecompileSource) {
    $source = (Resolve-Path -LiteralPath (Join-Path $repo $RecompileSource)).Path
    if (!$source.StartsWith((Join-Path $repo 'Hermit') + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase) -or
        [IO.Path]::GetExtension($source) -notin @('.cpp', '.hpp')) { throw 'RecompileSource must be a Hermit C++ source or header.' }
    $originalTime = [IO.File]::GetLastWriteTimeUtc($source)
    [IO.File]::SetLastWriteTimeUtc($source, [datetime]::UtcNow)
    $markedTime = [IO.File]::GetLastWriteTimeUtc($source)
}
try {
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -Command $command | Out-Host
    $exitCode = $LASTEXITCODE
} finally {
    if ($source -and [IO.File]::GetLastWriteTimeUtc($source) -eq $markedTime) {
        [IO.File]::SetLastWriteTimeUtc($source, $originalTime)
    }
}
$timer.Stop()
$after = Get-ObjectTimestamps
$changed = @($after.Keys | Where-Object { !$before.ContainsKey($_) -or $before[$_] -ne $after[$_] })
Write-Output ("Validation exit={0}, elapsed_seconds={1:F2}, core_objects_rebuilt={2}" -f $exitCode, $timer.Elapsed.TotalSeconds, $changed.Count)
if ($exitCode -ne 0) { throw 'Validation failed.' }
