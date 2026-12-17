[CmdletBinding()]
param([string]$Base = 'HEAD')

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$parent = (Resolve-Path (Join-Path $repo 'build-network')).Path
$directory = Join-Path $parent ('build-comparison-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $directory | Out-Null
$previousCacheSetting = $env:CCACHE_DISABLE
try {
    $archive = Join-Path $directory 'baseline.tar'
    $baseline = Join-Path $directory 'baseline'
    New-Item -ItemType Directory -Path $baseline | Out-Null
    & git -C $repo archive --format=tar "--output=$archive" $Base
    if ($LASTEXITCODE -ne 0) { throw 'Git archive failed.' }
    & tar -xf $archive -C $baseline
    if ($LASTEXITCODE -ne 0) { throw 'Archive extraction failed.' }
    $env:CCACHE_DISABLE = '1'
    foreach ($variant in 'baseline', 'current') {
        $source = if ($variant -eq 'baseline') { $baseline } else { $repo }
        $build = Join-Path $directory "$variant-build"
        Push-Location $source
        try {
            $timer = [Diagnostics.Stopwatch]::StartNew()
            & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $repo 'build.ps1') test -BuildDirectory $build | Out-Host
            $code = $LASTEXITCODE
            $timer.Stop()
            Write-Output ("{0} fresh_build_and_test_seconds={1:F2} exit={2}" -f $variant, $timer.Elapsed.TotalSeconds, $code)
            if ($code -ne 0) { throw 'Build or test failed.' }
        } finally { Pop-Location }
    }
} finally {
    $env:CCACHE_DISABLE = $previousCacheSetting
    $resolved = (Resolve-Path -LiteralPath $directory).Path
    if ([IO.Path]::GetDirectoryName($resolved) -ne $parent -or [IO.Path]::GetFileName($resolved) -notmatch '^build-comparison-[0-9a-f]{32}$') {
        throw 'Unexpected measurement directory.'
    }
    Remove-Item -LiteralPath $resolved -Recurse -Force
}
