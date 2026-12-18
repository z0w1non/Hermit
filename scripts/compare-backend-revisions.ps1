[CmdletBinding()]
param([string]$Base = 'HEAD', [switch]$FailOnDifference)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$parent = (Resolve-Path (Join-Path $repo 'build-network')).Path
$directory = Join-Path $parent ('revision-replay-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $directory | Out-Null
try {
    $archive = Join-Path $directory 'baseline.tar'
    $baseline = Join-Path $directory 'source'
    New-Item -ItemType Directory -Path $baseline | Out-Null
    & git -C $repo archive --format=tar "--output=$archive" $Base
    if ($LASTEXITCODE -ne 0) { throw 'Git archive failed.' }
    & tar -xf $archive -C $baseline
    if ($LASTEXITCODE -ne 0) { throw 'Archive extraction failed.' }

    # Compile identical capture scenarios against the selected revision.
    New-Item -ItemType Directory -Path (Join-Path $baseline 'tools') -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $repo 'tools/backend_replay.cpp') -Destination (Join-Path $baseline 'tools/backend_replay.cpp')
    $baselineCmake = Join-Path $baseline 'CMakeLists.txt'
    if (!(Get-Content -LiteralPath $baselineCmake -Raw).Contains('add_executable(hermit_backend_replay ')) {
        Add-Content -LiteralPath $baselineCmake -Encoding UTF8 -Value @(
            '', 'add_executable(hermit_backend_replay EXCLUDE_FROM_ALL tools/backend_replay.cpp)',
            'target_link_libraries(hermit_backend_replay PRIVATE hermit_core)'
        )
    }
    Copy-Item -LiteralPath (Join-Path $repo 'Makefile') -Destination (Join-Path $baseline 'Makefile')
    $baselineBuild = Join-Path $directory 'build'
    Push-Location $baseline
    try {
        & (Join-Path $repo 'build.ps1') build-replay -BuildDirectory $baselineBuild | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'Baseline replay build failed.' }
    } finally { Pop-Location }
    Push-Location $repo
    try {
        & (Join-Path $repo 'build.ps1') build-replay | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'Current replay build failed.' }
        $comparison = @(& (Join-Path $PSScriptRoot 'test-backend-replay.ps1') `
            -PreviousExecutable (Join-Path $baselineBuild 'hermit_backend_replay.exe') `
            -CurrentExecutable (Join-Path $parent 'hermit_backend_replay.exe') -FailOnDifference:$FailOnDifference)
        if (!$comparison.Count) { throw 'Replay comparison produced no result.' }
        foreach ($line in $comparison) { Write-Host $line }
    } finally { Pop-Location }
} finally {
    $resolved = (Resolve-Path -LiteralPath $directory).Path
    if ([IO.Path]::GetDirectoryName($resolved) -ne $parent -or
        [IO.Path]::GetFileName($resolved) -notmatch '^revision-replay-[0-9a-f]{32}$') {
        throw 'Unexpected revision replay directory.'
    }
    Remove-Item -LiteralPath $resolved -Recurse -Force
}
