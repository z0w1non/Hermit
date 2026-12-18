[CmdletBinding(DefaultParameterSetName = 'Files')]
param(
    [Parameter(Mandatory, ParameterSetName = 'Files')][string]$Previous,
    [Parameter(Mandatory, ParameterSetName = 'Files')][string]$Current,
    [Parameter(ParameterSetName = 'Files')][string]$BuildDirectory,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'
function Read-PackageVersions {
    param([string[]]$Lines)
    $packages = [System.Collections.Generic.Dictionary[string,string]]::new([StringComparer]::Ordinal)
    foreach ($line in $Lines) {
        if ([string]::IsNullOrWhiteSpace($line)) { continue }
        if ($line.Trim() -notmatch '^([^\s]+)\s+([^\s]+)$') { throw 'Invalid package record.' }
        $name = $Matches[1]; $version = $Matches[2]
        if ($packages.ContainsKey($name)) { throw 'Duplicate package record.' }
        $packages.Add($name, $version)
    }
    if ($packages.Count -eq 0) { throw 'Package snapshot is empty.' }
    return $packages
}

function Compare-PackageVersions {
    param($Before, $After)
    $names = [System.Collections.Generic.HashSet[string]]::new($Before.Keys, [StringComparer]::Ordinal)
    $names.UnionWith($After.Keys)
    foreach ($name in $names | Sort-Object) {
        $old = if ($Before.ContainsKey($name)) { $Before[$name] } else { $null }
        $new = if ($After.ContainsKey($name)) { $After[$name] } else { $null }
        if ($old -ceq $new) { continue }
        [pscustomobject]@{ Package = $name; Previous = $old; Current = $new
            Review = if ($name -match 'gcc|boost|cmake|gtest|make|ccache') {
                'Review build, tests, licenses and runtime dependencies'
            } else { 'Review transitive dependency impact' } }
    }
}

function Get-DependencyPattern {
    param([string]$Package)
    if ($Package -match 'boost') { '/boost/' }
        elseif ($Package -match 'gtest') { '/(gtest|gmock)/' }
        elseif ($Package -match 'gcc') { '/(include/c\+\+|lib/gcc)/' }
}

function Get-DependencyImpact {
    param([string]$Package, $DependencyState)
    if ($null -eq $DependencyState.Files) {
        $root = Join-Path $DependencyState.Directory 'CMakeFiles'
        $DependencyState.Files = @(Get-ChildItem -LiteralPath $root -Recurse -Filter '*.obj.d' -File)
        if (!$DependencyState.Files.Count) { throw 'No GCC dependency files found.' }
    }
    $pattern = Get-DependencyPattern $Package
    if (!$pattern) { return [pscustomobject]@{ Scope = 'Build tool or unknown: review manually'; TranslationUnits = $null } }
    if (!$DependencyState.Counts.ContainsKey($pattern)) {
        $count = 0
        foreach ($file in $DependencyState.Files) {
            if ((Get-Content -LiteralPath $file.FullName -Raw) -match $pattern) { ++$count }
        }
        $DependencyState.Counts.Add($pattern, $count)
    }
    [pscustomobject]@{ Scope = 'Current dependency files; direct and transitive includes'; TranslationUnits = $DependencyState.Counts[$pattern] }
}

if ($SelfTest) {
    $before = Read-PackageVersions @('gcc 1', 'boost 2', 'old 1')
    $after = Read-PackageVersions @('gcc 2', 'boost 2', 'new 1')
    $changes = @(Compare-PackageVersions $before $after)
    if ($changes.Count -ne 3 -or ($changes | Where-Object Package -eq 'gcc').Current -ne '2') { throw 'Comparison failed.' }
    $rejected = $false
    try { $null = Read-PackageVersions @('gcc 1', 'gcc 2') } catch { $rejected = $true }
    if (!$rejected) { throw 'Duplicate record accepted.' }
    if (@(Compare-PackageVersions $before $before).Count -ne 0) { throw 'Unchanged packages reported.' }
    if ('/usr/include/boost/asio.hpp' -notmatch (Get-DependencyPattern 'boost') -or
        '/usr/include/gtest/gtest.h' -notmatch (Get-DependencyPattern 'gtest') -or
        (Get-DependencyPattern 'cmake')) { throw 'Dependency scope detection failed.' }
    $state = @{ Directory = ''; Files = @(Get-Item -LiteralPath $PSCommandPath); Counts = [System.Collections.Generic.Dictionary[string,int]]::new() }
    $firstImpact = Get-DependencyImpact 'boost' $state
    $secondImpact = Get-DependencyImpact 'boost-libs' $state
    if ($firstImpact.TranslationUnits -ne $secondImpact.TranslationUnits -or $state.Counts.Count -ne 1) {
        throw 'Dependency impact cache failed.'
    }
    'Package comparison self-test passed.'
} else {
    $before = Read-PackageVersions (Get-Content -LiteralPath $Previous -Encoding UTF8)
    $after = Read-PackageVersions (Get-Content -LiteralPath $Current -Encoding UTF8)
    $dependencyState = @{ Directory = $BuildDirectory; Files = $null; Counts = [System.Collections.Generic.Dictionary[string,int]]::new() }
    foreach ($change in Compare-PackageVersions $before $after) {
        if ($BuildDirectory) {
            $change | Add-Member -NotePropertyName Impact -NotePropertyValue (Get-DependencyImpact $change.Package $dependencyState)
        }
        $change
    }
}
