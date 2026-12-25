[CmdletBinding()]
param([string]$Revision = 'HEAD', [string]$Source = 'Hermit/iteration.cpp', [string]$BuildDirectory = 'build-network',
    [ValidateRange(1, 10)][int]$Repetitions = 3)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if ($Source -notmatch '^Hermit/[A-Za-z0-9_]+\.cpp$' -or $Revision -notmatch '^[A-Za-z0-9_./^-]+$' -or
    $BuildDirectory -notmatch '^[A-Za-z0-9_-]+$') { throw 'Invalid measurement arguments.' }
$build = Join-Path $root $BuildDirectory
$flags = [IO.File]::ReadAllLines((Join-Path $build 'CMakeFiles/hermit_core.dir/flags.make'))
$arguments = @()
foreach ($key in @('CXX_DEFINES', 'CXX_FLAGS')) {
    $line = $flags | Where-Object { $_ -match "^$key = " } | Select-Object -First 1
    if (!$line) { throw 'Missing compiler flags.' }
    $arguments += @($line.Substring($line.IndexOf('=') + 1).Trim() -split '\s+' | Where-Object { $_ })
}
$parent = Join-Path $root 'build-profile-output'
$null = New-Item -ItemType Directory -Force -Path $parent
$directory = Join-Path $parent ('header-comparison-' + [guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $directory
try {
    $archive = Join-Path $directory 'baseline.zip'
    & git -C $root archive --format=zip "--output=$archive" $Revision -- Hermit
    if ($LASTEXITCODE) { throw 'Cannot archive baseline.' }
    $baseline = Join-Path $directory 'baseline'
    Expand-Archive -LiteralPath $archive -DestinationPath $baseline
    $compiler = Join-Path $root '.tools/msys64/ucrt64/bin/g++.exe'
    for ($run = 1; $run -le $Repetitions; $run++) {
      $order = if ($run % 2) { @('baseline', 'current') } else { @('current', 'baseline') }
      foreach ($variant in $order) {
        $tree = if ($variant -eq 'baseline') { $baseline } else { $root }
        $start = [Diagnostics.ProcessStartInfo]::new($compiler)
        $start.UseShellExecute = $false
        $start.CreateNoWindow = $true
        $start.RedirectStandardError = $true
        $start.RedirectStandardOutput = $true
        $start.EnvironmentVariables['PATH'] = (Join-Path $root '.tools/msys64/ucrt64/bin') + ';' +
            (Join-Path $root '.tools/msys64/usr/bin') + ';' + $env:PATH
        foreach ($argument in $arguments + @("-I$(Join-Path $tree 'Hermit')", "-I$(Join-Path $root 'third_party')",
            '-c', (Join-Path $tree $Source), '-o', (Join-Path $directory 'unit.obj'))) {
            $start.ArgumentList.Add($argument)
        }
        $timer = [Diagnostics.Stopwatch]::StartNew()
        $process = [Diagnostics.Process]::Start($start)
        try {
            $stdout = $process.StandardOutput.ReadToEndAsync()
            $stderr = $process.StandardError.ReadToEndAsync()
            $process.WaitForExit()
            $timer.Stop()
            $null = $stdout.GetAwaiter().GetResult()
            $null = $stderr.GetAwaiter().GetResult()
            if ($process.ExitCode) { throw "Compilation failed for $variant." }
            [pscustomobject]@{ Variant = $variant; Source = $Source; Run = $run
                Seconds = [math]::Round($timer.Elapsed.TotalSeconds, 2) }
        } finally { $process.Dispose() }
      }
    }
} finally {
    $resolved = (Resolve-Path -LiteralPath $directory).Path
    if ([IO.Path]::GetDirectoryName($resolved) -ne $parent -or
        [IO.Path]::GetFileName($resolved) -notmatch '^header-comparison-[0-9a-f]{32}$') {
        throw 'Unexpected measurement directory.'
    }
    Remove-Item -LiteralPath $resolved -Recurse -Force
}
