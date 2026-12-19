[CmdletBinding()]
param(
    [Parameter(ParameterSetName = 'Paths', Mandatory)][string[]]$Paths,
    [Parameter(ParameterSetName = 'Paths')][string]$BuildDirectory,
    [Parameter(ParameterSetName = 'Paths')][switch]$Quick,
    [Parameter(ParameterSetName = 'Test', Mandatory)][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'
function Get-DependencyTarget
{
    param([string]$File)
    if ($File -match '[\\/]CMakeFiles[\\/](hermit_[a-z0-9_]+)\.dir[\\/]') {
        $target = $Matches[1]
        if ($target -in @('hermit_core', 'hermit_test_main')) { return 'FULL' }
        if ($target -match '^hermit_test_') { return $target }
    }
}

function Get-DependencyObjects {
    param([string]$Directory)
    $root = (Resolve-Path -LiteralPath $Directory).Path
    $makefiles = @(Get-ChildItem -LiteralPath (Join-Path $root 'CMakeFiles') -Filter 'build.make' -Recurse -File |
        Where-Object { $_.Directory.Name -match '^hermit_(core|test_.*)\.dir$' })
    if (!$makefiles.Count) { throw 'No target build rules found.' }
    foreach ($makefile in $makefiles) {
        $found = $false
        foreach ($line in [System.IO.File]::ReadLines($makefile.FullName)) {
            if ($line -match '^(CMakeFiles/[^:]+\.obj): .*flags\.make\s*$') {
                $found = $true
                $dependency = Join-Path $root ($Matches[1] + '.d')
                $dependency
            }
        }
        if (!$found) { throw 'Unrecognized target build rules.' }
    }
}

function Get-MissingDependencyObjects {
    param([string]$Directory)
    Get-DependencyObjects $Directory | Where-Object { !(Test-Path -LiteralPath $_ -PathType Leaf) }
}

function Get-RecordedDependencies {
    param([string]$Content)
    $text = $Content -replace '\\\r?\n', ' '
    $text = $text -replace '^[^\r\n]*?:\s*', ''
    foreach ($token in ($text -split '(?<!\\)\s+')) {
        if ($token) { $token.Replace('\ ', ' ').Replace([char]92, [char]47) }
    }
}

function Test-RecordedDependencyFreshness {
    param([string]$Dependency, [datetime]$RecordedAt)
    if (!(Test-Path -LiteralPath $Dependency -PathType Leaf)) { return $false }
    return (Get-Item -LiteralPath $Dependency).LastWriteTimeUtc -le $RecordedAt
}

function Test-IncludedDependency {
    param([string]$Dependency, [string]$Requested, [bool]$IsTranslationUnit)
    return [string]::Equals($Dependency, $Requested, [StringComparison]::OrdinalIgnoreCase) -and
        !($IsTranslationUnit -and $Requested.EndsWith('.cpp', [StringComparison]::OrdinalIgnoreCase))
}

function ConvertTo-RepositoryPath {
    param([string]$Path)
    $normalized = $Path.Replace([char]92, [char]47)
    while ($normalized.StartsWith('./', [StringComparison]::Ordinal)) { $normalized = $normalized.Substring(2) }
    if ([string]::IsNullOrWhiteSpace($normalized) -or [System.IO.Path]::IsPathRooted($normalized) -or
        $normalized.Split('/') -contains '..') { return $null }
    return $normalized
}

function Test-DependencyCompleteness {
    $root = Join-Path (Get-Location).Path ('.test-dependencies-' + [guid]::NewGuid().ToString('N'))
    $target = Join-Path $root 'CMakeFiles/hermit_core.dir'
    $rule = Join-Path $target 'build.make'
    try {
        [void][System.IO.Directory]::CreateDirectory($target)
        [System.IO.File]::WriteAllText($rule, "CMakeFiles/hermit_core.dir/a.obj: CMakeFiles/hermit_core.dir/flags.make`n")
        if (@(Get-MissingDependencyObjects $root).Count -ne 1) { throw 'Missing dependency was not detected.' }
        [System.IO.File]::WriteAllText((Join-Path $target 'a.obj.d'), 'a.obj: a.hpp')
        if (@(Get-MissingDependencyObjects $root).Count -ne 0) { throw 'Complete dependency was rejected.' }
        $sample = Join-Path $target 'sample header.hpp'
        [System.IO.File]::WriteAllText($sample, '')
        try {
            $now = [datetime]::UtcNow
            if (!(Test-RecordedDependencyFreshness $sample $now) -or
                (Test-RecordedDependencyFreshness $sample $now.AddMinutes(-1)) -or
                (Test-RecordedDependencyFreshness ($sample + '.missing') $now)) { throw 'Freshness test failed.' }
            $dependencies = @(Get-RecordedDependencies "a.obj: \`n C:/some\ header.hpp \`n C:/other.hpp`n")
            if ($dependencies.Count -ne 2 -or $dependencies[0] -ne 'C:/some header.hpp') { throw 'Dependency parsing failed.' }
            if ((Test-IncludedDependency 'a.cpp' 'a.cpp' $true) -or
                !(Test-IncludedDependency 'a.cpp' 'a.cpp' $false) -or
                !(Test-IncludedDependency 'a.hpp' 'a.hpp' $true)) { throw 'Included source selection failed.' }
        } finally { [System.IO.File]::Delete($sample) }
    } finally {
        foreach ($file in @((Join-Path $target 'a.obj.d'), $rule)) {
            if ([System.IO.File]::Exists($file)) { [System.IO.File]::Delete($file) }
        }
        foreach ($directory in @($target, (Join-Path $root 'CMakeFiles'), $root)) {
            if ([System.IO.Directory]::Exists($directory)) { [System.IO.Directory]::Delete($directory) }
        }
    }
}

function Get-DependentTestTargets {
    param([string]$Directory, [string]$Path)
    $root = (Resolve-Path -LiteralPath $Directory).Path
    if (@(Get-MissingDependencyObjects $Directory).Count) { throw 'Incomplete GCC dependency files.' }
    $files = @(Get-DependencyObjects $Directory | ForEach-Object { Get-Item -LiteralPath $_ })
    if (!$files.Count) { throw 'No GCC dependency files found. Build the relevant targets first.' }
    $projectRoot = (Get-Location).Path.Replace([char]92, [char]47).TrimEnd('/') + '/'
    $buildRoot = $root.Replace([char]92, [char]47).TrimEnd('/') + '/'
    $timestamps = [System.Collections.Generic.Dictionary[string,datetime]]::new([StringComparer]::OrdinalIgnoreCase)
    $requested = (Join-Path (Get-Location).Path $Path).Replace([char]92, [char]47)
    foreach ($file in $files) {
        $content = Get-Content -LiteralPath $file.FullName -Raw
        $matchesRequested = $false
        $firstDependency = $true
        foreach ($dependency in (Get-RecordedDependencies $content)) {
            # The translation unit itself is handled by the static mapping below.
            if (Test-IncludedDependency $dependency $requested $firstDependency) { $matchesRequested = $true }
            $firstDependency = $false
            if (!$dependency.StartsWith($projectRoot, [StringComparison]::OrdinalIgnoreCase) -or
                $dependency.StartsWith($buildRoot, [StringComparison]::OrdinalIgnoreCase)) { continue }
            # A changed source file is the requested input. Its recorded consumers remain useful.
            if ($requested.EndsWith('.cpp', [StringComparison]::OrdinalIgnoreCase) -and
                [string]::Equals($dependency, $requested, [StringComparison]::OrdinalIgnoreCase)) { continue }
            if (!$timestamps.ContainsKey($dependency)) {
                if (!(Test-RecordedDependencyFreshness $dependency $file.LastWriteTimeUtc)) {
                    throw ('GCC dependency is missing or stale: ' + $dependency)
                }
                $timestamps.Add($dependency, (Get-Item -LiteralPath $dependency).LastWriteTimeUtc)
            }
            if ($timestamps[$dependency] -gt $file.LastWriteTimeUtc) { throw ('GCC dependency files are stale: ' + $dependency) }
        }
        if (!$matchesRequested) { continue }
        $target = Get-DependencyTarget $file.FullName
        if ($target) { $target }
    }
}
if ($SelfTest) {
    Test-DependencyCompleteness
    $scriptPath = $PSCommandPath
    $known = @(& $scriptPath -Paths 'Hermit/cli/command_line.cpp')
    $unknown = @(& $scriptPath -Paths 'Hermit/core.cpp')
    $sharedSource = @(& $scriptPath -Paths 'Hermit/llm_chat_output.cpp')
    $quickResult = @(& $scriptPath -Paths 'Hermit/cli/command_line.cpp' -Quick)
    $quickUnknown = @(& $scriptPath -Paths 'Hermit/core.cpp' -Quick)
    $missing = @(& $scriptPath -Paths 'Hermit/removed_backend.hpp' -BuildDirectory 'missing-build')
    $missingDependencies = @(& $scriptPath -Paths 'Hermit/llm_api.hpp' -BuildDirectory 'missing-build')
    $docs = @(& $scriptPath -Paths 'docs/SPECIFICATION.md')
    $traversal = @(& $scriptPath -Paths '../test/core/cli.cpp')
    $hidden = @(& $scriptPath -Paths '.unknown.cpp')
    $header = @(& $scriptPath -Paths 'test/core/cli_test_support.hpp')
    if ((Get-DependencyTarget 'build/CMakeFiles/hermit_core.dir/Hermit/a.obj.d') -ne 'FULL' -or
        (Get-DependencyTarget 'build/CMakeFiles/hermit_test_main.dir/test/test_main.cpp.obj.d') -ne 'FULL' -or
        (Get-DependencyTarget 'build/CMakeFiles/hermit_test_core_runtime.dir/test/a.obj.d') -ne 'hermit_test_core_runtime' -or
        !($known -match 'Full validation') -or !($known -match 'check-runtime-dispatch') -or
        !($unknown -match 'Full validation') -or !($sharedSource -match 'Full validation') -or !($missing -match 'Full validation') -or
        !($quickResult -match 'test-affected') -or !($quickResult -match 'Scoped feedback') -or !($quickUnknown -match 'Full validation') -or
        !($missingDependencies -match 'Full validation') -or !($traversal -match 'Full validation') -or
        !($hidden -match 'Full validation') -or !($header -match 'Full validation') -or $docs.Count -ne 0 -or
        (ConvertTo-RepositoryPath './test/core/cli.cpp') -ne 'test/core/cli.cpp') { throw 'Test selection self-test failed.' }
    'Test selection self-test passed.'
    return
}

$targets = [System.Collections.Generic.HashSet[string]]::new()
$gates = [System.Collections.Generic.HashSet[string]]::new()
$documents = [System.Collections.Generic.HashSet[string]]::new()
$full = $false
foreach ($path in $Paths) {
    $normalized = ConvertTo-RepositoryPath $path
    if (!$normalized) { $full = $true; continue }
    # Deleted or unknown source paths cannot be resolved safely from current dependency files.
    if (!(Test-Path -LiteralPath $normalized -PathType Leaf) -and $normalized -notmatch '^(docs/|.*\.md$)') {
        $full = $true
        continue
    }
    # Production translation units are linked through hermit_core. Their runtime
    # consumers cannot be determined from compiler include dependencies alone.
    # Scoped runs provide fast feedback for mapped areas. They never replace full validation.
    $scopedProduction = $Quick -and ($normalized -match '^Hermit/(cli/|llm|tg|kc)')
    if ($normalized -match '^Hermit/.*\.cpp$' -and !$scopedProduction) { $full = $true }
    if (!$BuildDirectory -and $normalized -match '\.(hpp|h)$') { $full = $true }
    if ($BuildDirectory -and $normalized -notmatch '^Hermit/.*\.cpp$' -and $normalized -match '\.(hpp|h|cpp)$') {
        try { $dependencies = @(Get-DependentTestTargets $BuildDirectory $normalized) }
        catch { Write-Verbose $_.Exception.Message; $dependencies = @(); $full = $true }
        if ((!$dependencies.Count -and $normalized -notmatch '\.cpp$') -or $dependencies -contains 'FULL') { $full = $true }
        foreach ($target in $dependencies) {
            if ($target -ne 'FULL') { [void]$targets.Add($target) }
        }
    }
    if ($normalized -in @('Hermit/backend_operation_contract.hpp', 'Hermit/chat_media_contract_internal.hpp', 'Hermit/backend_failure_internal.hpp',
        'Hermit/token_usage.cpp', 'Hermit/token_usage_internal.hpp', 'Hermit/stream_buffer_internal.hpp')) {
        foreach ($target in 'hermit_test_core_cli', 'hermit_test_core_runtime', 'hermit_test_llm', 'hermit_test_llm_backend') { [void]$targets.Add($target) }
        [void]$gates.Add('check-runtime-dispatch')
        [void]$gates.Add('check-cli-option-inventory')
        [void]$documents.Add('docs/DEVELOPMENT_REFERENCE.md')
    }
    elseif ($normalized -match '^Hermit/cli/' -or $normalized -eq 'Hermit/text_backend_catalog.hpp') {
        [void]$targets.Add('hermit_test_core_cli')
        [void]$targets.Add('hermit_test_core')
        [void]$targets.Add('hermit_test_core_runtime')
        [void]$gates.Add('check-cli-option-inventory')
        [void]$gates.Add('check-runtime-dispatch')
        [void]$documents.Add('docs/CLI_OPTION_INVENTORY.md')
        [void]$documents.Add('docs/DEVELOPMENT_REFERENCE.md')
    }
    elseif ($normalized -match '^Hermit/(llm|tg|kc)') {
        foreach ($target in 'hermit_test_llm', 'hermit_test_llm_backend', 'hermit_test_core_cli', 'hermit_test_core_runtime') {
            [void]$targets.Add($target)
        }
        [void]$documents.Add('docs/BACKEND_WEB_API_COVERAGE.md')
    }
    elseif ($normalized -match '^test/llm_backend/.*\.cpp$') { [void]$targets.Add('hermit_test_llm_backend') }
    elseif ($normalized -match '^test/core/foundation_') { [void]$targets.Add('hermit_test_core') }
    elseif ($normalized -match '^test/core/(cli|config)') { [void]$targets.Add('hermit_test_core_cli') }
    elseif ($normalized -match '^test/core/([^/]+_api|text_media|runtime)\.cpp$') { [void]$targets.Add('hermit_test_core_runtime') }
    elseif ($normalized -match '^test/core/') { $full = $true }
    elseif ($normalized -match '^test/test_([a-z0-9_]+)\.cpp$') {
        $module = $Matches[1]
        if ($module -eq 'main' -or $module -eq 'core') { $full = $true }
        else { [void]$targets.Add('hermit_test_' + $module) }
    }
    elseif ($normalized -match '^(docs/|.*\.md$)') { continue }
    else { $full = $true }
}
if ($full) {
    'Full validation recommended: .\build.ps1 test'
} elseif ($targets.Count -gt 0) {
    '.\build.ps1 test-affected -TestTargets ' + (($targets | Sort-Object) -join ',')
    if ($Quick) { 'Scoped feedback only. Run full validation before completion: .\build.ps1 test' }
}
foreach ($gate in $gates | Sort-Object) { '.\build.ps1 ' + $gate }
foreach ($document in $documents | Sort-Object) { 'Review documentation: ' + $document }
