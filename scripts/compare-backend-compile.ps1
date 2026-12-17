[CmdletBinding()]
param([string]$Base = 'HEAD', [string]$Source = 'Hermit/llm_embedding_api.cpp', [int]$Rounds = 2)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$build = (Resolve-Path (Join-Path $repo 'build-network')).Path
$sourcePath = (Resolve-Path (Join-Path $repo $Source)).Path
if (!$sourcePath.StartsWith((Join-Path $repo 'Hermit') + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase) -or
    [IO.Path]::GetExtension($sourcePath) -ne '.cpp' -or $Rounds -lt 1 -or $Rounds -gt 10) { throw 'Invalid source or round count.' }
$compiler = (Resolve-Path (Join-Path $repo '.tools/msys64/ucrt64/bin/g++.exe')).Path
$directory = Join-Path $build ('compile-comparison-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $directory | Out-Null
$previousPath = $env:PATH
try {
    $archive = Join-Path $directory 'baseline.tar'
    & git -C $repo archive --format=tar "--output=$archive" $Base
    if ($LASTEXITCODE -ne 0) { throw 'Git archive failed.' }
    & tar -xf $archive -C $directory
    if ($LASTEXITCODE -ne 0) { throw 'Archive extraction failed.' }
    $env:PATH = (Join-Path $repo '.tools/msys64/ucrt64/bin') + ';' + (Join-Path $repo '.tools/msys64/usr/bin') + ';' + $previousPath
    for ($round = 1; $round -le $Rounds; $round++) {
        $variants = if ($round % 2) { @('baseline', 'current') } else { @('current', 'baseline') }
        foreach ($variant in $variants) {
            $root = if ($variant -eq 'baseline') { $directory } else { $repo }
            $inputPath = Join-Path $root $Source
            if (!(Test-Path -LiteralPath $inputPath)) { throw 'Source missing from selected revision.' }
            $timer = [Diagnostics.Stopwatch]::StartNew()
            & $compiler -std=c++20 -O1 -DNDEBUG -pipe -D_WIN32_WINNT=0x0A00 -I (Join-Path $root 'Hermit') -I (Join-Path $root 'third_party') -c $inputPath -o (Join-Path $directory "$variant.obj")
            $result = $LASTEXITCODE
            $timer.Stop()
            if ($result -ne 0) { throw 'Compilation failed.' }
            [pscustomobject]@{ Round = $round; Variant = $variant; Seconds = [math]::Round($timer.Elapsed.TotalSeconds, 2) }
        }
    }
} finally {
    $env:PATH = $previousPath
    $resolved = (Resolve-Path -LiteralPath $directory).Path
    if ([IO.Path]::GetDirectoryName($resolved) -ne $build -or [IO.Path]::GetFileName($resolved) -notmatch '^compile-comparison-[0-9a-f]{32}$') {
        throw 'Unexpected measurement directory.'
    }
    Remove-Item -LiteralPath $resolved -Recurse -Force
}
