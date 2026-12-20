# Fingerprints are advisory. Runtime state and external services can change independently.
function Get-ValidationHash
{
    param([string]$Text)
    $sha = [Security.Cryptography.SHA256]::Create()
    try { return [BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($Text))).Replace('-', '') }
    finally { $sha.Dispose() }
}

function Get-ValidationFileHash
{
    param([string]$Path)
    $stream = [IO.File]::OpenRead($Path)
    $sha = [Security.Cryptography.SHA256]::Create()
    try { return [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-', '') }
    finally { $sha.Dispose(); $stream.Dispose() }
}

function Get-ValidationBuildPath
{
    param([string]$BuildDirectory)
    if ($BuildDirectory -notmatch '^build-[A-Za-z0-9_-]+$') { throw 'Expected a repository-local build directory name.' }
    $root = (Resolve-Path (Split-Path $PSScriptRoot)).Path
    $path = Join-Path $root $BuildDirectory
    if ((Test-Path -LiteralPath $path) -and ((Get-Item -LiteralPath $path).Attributes -band [IO.FileAttributes]::ReparsePoint))
    { throw 'Build directory must not be a reparse point.' }
    return $path
}

function Get-ValidationFingerprint
{
    param([string]$BuildDirectory)
    try
    {
        $root = (Resolve-Path (Split-Path $PSScriptRoot)).Path
        $build = Get-ValidationBuildPath $BuildDirectory
        $index = @(& git -C $root -c core.quotepath=false ls-files --stage 2>$null)
        if ($LASTEXITCODE -ne 0) { return $null }
        $changed = @(& git -C $root -c core.quotepath=false diff --name-only --no-renames HEAD -- 2>$null)
        if ($LASTEXITCODE -ne 0) { return $null }
        $untracked = @(& git -C $root -c core.quotepath=false ls-files --others --exclude-standard 2>$null)
        if ($LASTEXITCODE -ne 0) { return $null }
        $parts = [Collections.Generic.List[string]]::new()
        $parts.Add('index:' + (Get-ValidationHash ($index -join [char]10)))
        foreach ($name in @($changed + $untracked | Sort-Object -Unique))
        {
            # Unusual or escaping paths cannot be fingerprinted safely here.
            if ($name -notmatch '^[A-Za-z0-9_./ -]+$' -or $name -match '(^|/)\.\.(/|$)') { return $null }
            $path = Join-Path $root $name
            if (!(Test-Path -LiteralPath $path)) { $parts.Add($name + ':deleted'); continue }
            $item = Get-Item -LiteralPath $path
            if ($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) { return $null }
            $parts.Add($name + ':' + (Get-ValidationFileHash $path))
        }
        foreach ($relative in @("$BuildDirectory/CMakeCache.txt", 'build-toolchain/packages.txt',
            '.tools/msys64/ucrt64/bin/g++.exe', '.tools/msys64/ucrt64/bin/cmake.exe', '.tools/msys64/usr/bin/make.exe'))
        {
            $path = Join-Path $root $relative
            if (!(Test-Path -LiteralPath $path -PathType Leaf)) { return $null }
            $parts.Add($relative + ':' + (Get-ValidationFileHash $path))
        }
        $parts.Add('os:' + [Environment]::OSVersion.VersionString)
        foreach ($name in @('BUILD_JOBS','CTEST_JOBS','CMAKE_RELEASE_FLAGS','CMAKE_CXX_COMPILER_LAUNCHER'))
        { $parts.Add($name + ':' + [Environment]::GetEnvironmentVariable($name)) }
        return Get-ValidationHash ($parts -join [char]10)
    }
    catch { return $null }
}

function Get-ValidationRecordPath
{
    param([string]$BuildDirectory, [string]$Target, [string[]]$TestTargets, [string]$TestFilter)
    if ($Target -notmatch '^[a-z][a-z-]+$') { throw 'Invalid target.' }
    $build = Get-ValidationBuildPath $BuildDirectory
    $key = Get-ValidationHash ($Target + [char]10 + (($TestTargets | Sort-Object) -join ',') + [char]10 + $TestFilter)
    $path = Join-Path $build ('validation-' + $key + '.json')
    if ((Test-Path -LiteralPath $path) -and ((Get-Item -LiteralPath $path).Attributes -band [IO.FileAttributes]::ReparsePoint))
    { throw 'Validation record must not be a reparse point.' }
    return $path
}

function Write-ValidationRecord
{
    param([string]$BuildDirectory, [string]$Target, [string[]]$TestTargets, [string]$TestFilter,
        [string]$Before, [string]$After, [int]$ExitCode, [double]$Seconds)
    $path = Get-ValidationRecordPath $BuildDirectory $Target $TestTargets $TestFilter
    $root = (Resolve-Path (Split-Path $PSScriptRoot)).Path
    & git -C $root check-ignore -q -- $path
    if ($LASTEXITCODE -ne 0) { throw 'Validation records require an ignored build directory.' }
    $stable = [bool]($Before -and $After -and $Before -ceq $After)
    $record = @{ version = 1; target = $Target; fingerprint = $(if ($stable) { $After } else { $null })
        exit_code = $ExitCode; seconds = $Seconds; recorded_utc = [DateTime]::UtcNow.ToString('o') }
    $record | ConvertTo-Json -Compress | Set-Content -LiteralPath $path -Encoding UTF8
    'recorded=true'
}
function Test-ValidationRecord
{
    param($Record, [string]$Fingerprint)
    if (!$Record) { return 'missing' }
    if ($Record.version -ne 1 -or $null -eq $Record.exit_code) { return 'invalid' }
    if ($Record.exit_code -ne 0) { return 'failed' }
    if (!$Fingerprint -or !$Record.fingerprint -or $Record.fingerprint -cne $Fingerprint) { return 'stale' }
    return 'matching-success'
}
