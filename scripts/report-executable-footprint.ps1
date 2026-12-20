[CmdletBinding()]
param(
    [string]$BuildDirectory = 'build-network',
    [switch]$InspectPe,
    [switch]$RequireDistribution,
    [switch]$SaveSnapshot,
    [switch]$CompareLatest,
    [string]$CompareSnapshot,
    [switch]$Json,
    [switch]$SelfTest
)
$ErrorActionPreference = 'Stop'

function Get-ArtifactKind
{
    param([string]$Target)
    if ($Target -eq 'hermit') { return 'application' }
    if ($Target -eq 'hermit_shared') { return 'sdk' }
    if ($Target -like 'hermit_test_*') { return 'test' }
    if ($Target -in @('hermit_backend_replay', 'hermit_performance_benchmark')) { return 'tool' }
    return 'other'
}

function Get-TargetArtifact
{
    param([string]$BuildRule)
    $match = [regex]::Match($BuildRule, '(?m)^([A-Za-z0-9_.+-]+\.(?:exe|dll)):')
    if ($match.Success) { return $match.Groups[1].Value }
    return $null
}

function Compare-Footprint
{
    param($Previous, $Current)
    if ($Previous.Version -ne 1 -or $Current.Version -ne 1) { throw 'Unsupported footprint snapshot.' }
    $before = @{}
    foreach ($entry in $Previous.Targets) { $before[$entry.Target] = $entry }
    $after = @{}
    foreach ($entry in $Current.Targets) { $after[$entry.Target] = $entry }
    foreach ($name in @($before.Keys + $after.Keys | Sort-Object -Unique))
    {
        $old = $before[$name]
        $new = $after[$name]
        $status = if (!$new) { 'removed-target' } elseif (!$old) { 'added-target' }
            elseif (!$new.Exists) { 'not-built' } elseif (!$old.Exists) { 'newly-built' } else { 'compared' }
        $delta = if ($status -eq 'compared') { [long]$new.Bytes - [long]$old.Bytes } else { $null }
        [pscustomobject]@{ Target = $name; Status = $status; DeltaBytes = $delta }
    }
}

if ($SelfTest)
{
    if ((Get-TargetArtifact 'hermit.exe: input') -ne 'hermit.exe' -or
        (Get-TargetArtifact 'libcore.a: x') -or (Get-ArtifactKind 'hermit_test_core') -ne 'test')
    { throw 'Artifact parsing self-test failed.' }
    $old = @{ Version = 1; Targets = @(@{ Target = 'a'; Exists = $true; Bytes = 10 }, @{ Target = 'b'; Exists = $false }) }
    $new = @{ Version = 1; Targets = @(@{ Target = 'a'; Exists = $true; Bytes = 15 }, @{ Target = 'c'; Exists = $true; Bytes = 1 }) }
    $delta = @(Compare-Footprint $old $new)
    if ($delta.Count -ne 3 -or !($delta | Where-Object { $_.Target -eq 'a' -and $_.DeltaBytes -eq 5 }) -or
        !($delta | Where-Object Status -eq 'removed-target')) { throw 'Footprint comparison self-test failed.' }
    'Executable footprint self-test passed.'
    return
}

$root = (Resolve-Path (Split-Path $PSScriptRoot)).Path
if ($BuildDirectory -notmatch '^build-[A-Za-z0-9_-]+$') { throw 'Expected a repository-local build directory name.' }
$build = (Resolve-Path -LiteralPath (Join-Path $root $BuildDirectory)).Path
if ((Get-Item -LiteralPath $build).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Build directory must not be a reparse point.' }
$manifest = Import-PowerShellDataFile (Join-Path $PSScriptRoot 'distribution-manifest.psd1')
$directories = Join-Path $build 'CMakeFiles/TargetDirectories.txt'
if (!(Test-Path -LiteralPath $directories -PathType Leaf)) { throw 'Configure the project through build.ps1 first.' }
$makefile = Join-Path $build 'CMakeFiles/Makefile2'
if (!(Test-Path -LiteralPath $makefile -PathType Leaf)) { throw 'Unix Makefiles generator is required.' }
$defaultRules = @(Get-Content -LiteralPath $makefile | Where-Object { $_ -match '^all:' }) -join ' '
$targets = @()
foreach ($directory in Get-Content -LiteralPath $directories)
{
    $name = [IO.Path]::GetFileName($directory.Replace('/', '\'))
    if ($name -notmatch '^([A-Za-z0-9_]+)\.dir$') { continue }
    $target = $Matches[1]
    $rule = Join-Path $build "CMakeFiles/$target.dir/build.make"
    if (!(Test-Path -LiteralPath $rule -PathType Leaf)) { continue }
    $artifact = Get-TargetArtifact (Get-Content -LiteralPath $rule -Raw)
    if (!$artifact) { continue }
    $file = Join-Path $build $artifact
    $exists = Test-Path -LiteralPath $file -PathType Leaf
    $bytes = if ($exists) { (Get-Item -LiteralPath $file).Length } else { $null }
    $excluded = $defaultRules -notmatch ('CMakeFiles/' + [regex]::Escape($target) + '\.dir/all')
    $targets += [pscustomobject]@{ Target = $target; Artifact = $artifact; Kind = (Get-ArtifactKind $target); Exists = $exists; Bytes = $bytes; ExcludedFromDefault = $excluded }
}
if (!$targets.Count) { throw 'No executable or DLL target rules found.' }
$expected = @($manifest.Application) + @($manifest.Sdk)
if ($manifest.Runtime -ne 'transitive-toolchain') { throw 'Unsupported distribution runtime policy.' }
foreach ($name in $expected)
{
    if ($name -notmatch '^[A-Za-z0-9_.+-]+\.(exe|dll)$') { throw 'Invalid distribution artifact.' }
    $entry = @($targets | Where-Object Artifact -EQ $name)
    if ($entry.Count -ne 1 -or $entry[0].Kind -notin @('application', 'sdk')) { throw 'Distribution manifest does not match CMake targets.' }
    if ($RequireDistribution -and !$entry[0].Exists) { throw 'A distribution artifact has not been built.' }
}
if (@($targets | Where-Object { $_.Artifact -eq $manifest.Application -and $_.Kind -eq 'application' }).Count -ne 1 -or
    @($targets | Where-Object { $_.Artifact -in $manifest.Sdk -and $_.Kind -eq 'sdk' }).Count -ne @($manifest.Sdk).Count)
{ throw 'Distribution roles do not match CMake targets.' }
$unregistered = @(Get-ChildItem -LiteralPath $build -File | Where-Object {
    $_.Extension -in @('.exe', '.dll') -and $_.Name -notin $targets.Artifact
} | Select-Object -ExpandProperty Name)
$peFiles = @()
if ($InspectPe -or $RequireDistribution)
{
    $bin = Join-Path $root '.tools/msys64/ucrt64/bin'
    $objdump = Join-Path $bin 'objdump.exe'
    if (!(Test-Path -LiteralPath $objdump -PathType Leaf)) { throw 'Project-local objdump is required.' }
    $pending = [Collections.Generic.Queue[string]]::new()
    foreach ($name in $expected) { if (Test-Path -LiteralPath (Join-Path $build $name) -PathType Leaf) { $pending.Enqueue((Join-Path $build $name)) } }
    $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    while ($pending.Count)
    {
        $file = $pending.Dequeue()
        $name = [IO.Path]::GetFileName($file)
        if (!$seen.Add($name)) { continue }
        $output = @(& $objdump -h -p $file 2>$null)
        if ($LASTEXITCODE -ne 0) { throw 'PE inspection failed.' }
        $sections = @()
        $dependencies = @()
        foreach ($line in $output)
        {
            if ($line -match '^\s*\d+\s+([A-Za-z0-9_.$+-]+)\s+([0-9A-Fa-f]+)\s')
            { $sections += [pscustomobject]@{ Name = $Matches[1]; Bytes = [Convert]::ToInt64($Matches[2], 16) } }
            if ($line -notmatch '^\s*DLL Name:') { continue }
            if ($line -notmatch '^\s*DLL Name:\s*([A-Za-z0-9_.+-]+\.dll)\s*$') { throw 'Invalid PE dependency name.' }
            $dependency = $Matches[1]
            $local = Join-Path $bin $dependency
            if (Test-Path -LiteralPath $local -PathType Leaf)
            {
                $kind = 'toolchain'
                $pending.Enqueue($local)
            }
            elseif ($dependency -match '^(api-ms-|ext-ms-)' -or
                (Test-Path -LiteralPath (Join-Path ([Environment]::SystemDirectory) $dependency) -PathType Leaf))
            { $kind = 'system' }
            else { $kind = 'unresolved' }
            $dependencies += [pscustomobject]@{ Name = $dependency; Kind = $kind }
            if ($RequireDistribution -and $kind -eq 'unresolved') { throw 'Unresolved distribution dependency.' }
        }
        if (!$sections.Count) { throw 'PE sections could not be inspected.' }
        $peFiles += [pscustomobject]@{ Name = $name; Bytes = (Get-Item -LiteralPath $file).Length; Sections = $sections; Dependencies = $dependencies }
    }
}
$result = @{ Version = 1; Targets = @($targets | Sort-Object Target); Unregistered = @($unregistered | Sort-Object); PeFiles = $peFiles }
$distributionTargets = @($targets | Where-Object { $_.Artifact -in $expected -and $_.Exists })
$testTargets = @($targets | Where-Object { $_.Kind -eq 'test' -and $_.Exists })
$result.Summary = @{
    BuiltTargets = @($targets | Where-Object Exists).Count
    TestTargets = $testTargets.Count
    TestBytes = [long](($testTargets | Measure-Object Bytes -Sum).Sum)
    ApplicationSdkBytes = [long](($distributionTargets | Measure-Object Bytes -Sum).Sum)
    PeInspected = [bool]($InspectPe -or $RequireDistribution)
    DistributionBytes = $(if ($InspectPe -or $RequireDistribution) { [long](($peFiles | Measure-Object Bytes -Sum).Sum) } else { $null })
    UnresolvedDependencies = @($peFiles | ForEach-Object { $_.Dependencies } | Where-Object Kind -eq 'unresolved').Count
}
$cache = Join-Path $build 'CMakeCache.txt'
if (Test-Path -LiteralPath $cache -PathType Leaf)
{
    $strip = @(Get-Content -LiteralPath $cache | Where-Object { $_ -match '^HERMIT_STRIP_RELEASE:BOOL=(ON|OFF)$' })
    $result.Summary.StripRelease = if ($strip.Count) { ($strip[0] -split '=', 2)[1] } else { 'unknown' }
}
if ($CompareLatest -and $CompareSnapshot) { throw 'Select one comparison snapshot.' }
if ($SaveSnapshot -or $CompareLatest)
{
    $history = Join-Path $build 'footprint-history'
    if ((Test-Path -LiteralPath $history) -and ((Get-Item -LiteralPath $history).Attributes -band [IO.FileAttributes]::ReparsePoint))
    { throw 'History must not be a reparse point.' }
    & git -C $root check-ignore -q -- (Join-Path $history 'snapshot.json')
    if ($LASTEXITCODE -ne 0) { throw 'History requires an ignored build directory.' }
}
if ($CompareLatest -or $CompareSnapshot)
{
    $previous = if ($CompareSnapshot) { Get-Item -LiteralPath $CompareSnapshot }
        elseif (Test-Path -LiteralPath $history) { Get-ChildItem -LiteralPath $history -Filter '*.json' -File | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1 }
    if (!$previous -or $previous.PSIsContainer -or $previous.Length -gt 16MB -or
        ($previous.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Invalid or missing footprint snapshot.' }
    $previousResult = Get-Content -LiteralPath $previous.FullName -Raw | ConvertFrom-Json
    $result.Delta = @(Compare-Footprint $previousResult $result)
    if ($previousResult.Summary.PeInspected -and $result.Summary.PeInspected)
    { $result.DistributionDeltaBytes = $result.Summary.DistributionBytes - $previousResult.Summary.DistributionBytes }
}
if ($SaveSnapshot)
{
    if ($SaveSnapshot)
    {
        [void](New-Item -ItemType Directory -Path $history -Force)
        $snapshot = Join-Path $history ([DateTime]::UtcNow.ToString('yyyyMMddTHHmmssfffffffZ') + '-' + [guid]::NewGuid().ToString('N') + '.json')
        $result | ConvertTo-Json -Depth 8 -Compress | Set-Content -LiteralPath $snapshot -Encoding UTF8
    }
}
if ($Json) { $result | ConvertTo-Json -Depth 8; return }
$result.Targets | Format-Table Target, Artifact, Kind, Exists, Bytes, ExcludedFromDefault -AutoSize
"built_targets=$($result.Summary.BuiltTargets) test_targets=$($result.Summary.TestTargets) test_bytes=$($result.Summary.TestBytes)"
"application_sdk_bytes=$($result.Summary.ApplicationSdkBytes)"
if ($result.Summary.PeInspected) { "distribution_bytes=$($result.Summary.DistributionBytes) unresolved=$($result.Summary.UnresolvedDependencies)" }
"unregistered=$($result.Unregistered.Count)"
foreach ($name in $result.Unregistered) { "unregistered_artifact=$name" }
foreach ($file in $result.PeFiles)
{
    "pe=$($file.Name) bytes=$($file.Bytes)"
    $file.Sections | Format-Table Name, Bytes -AutoSize
    $file.Dependencies | Format-Table Name, Kind -AutoSize
}
if ($result.ContainsKey('Delta')) { $result.Delta | Format-Table -AutoSize }
if ($result.ContainsKey('DistributionDeltaBytes')) { "distribution_delta_bytes=$($result.DistributionDeltaBytes)" }
