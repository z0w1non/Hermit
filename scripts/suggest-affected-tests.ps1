[CmdletBinding()]
param(
    [Parameter(ParameterSetName = 'Paths', Mandatory)][string[]]$Paths,
    [Parameter(ParameterSetName = 'Test', Mandatory)][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'
if ($SelfTest) {
    $scriptPath = $PSCommandPath
    $known = @(& $scriptPath -Paths 'Hermit/cli/command_line.cpp')
    $unknown = @(& $scriptPath -Paths 'Hermit/core.cpp')
    $docs = @(& $scriptPath -Paths 'docs/SPECIFICATION.md')
    if (!($known -match 'hermit_test_core_cli') -or !($known -match 'check-runtime-dispatch') -or
        !($unknown -match 'Full validation') -or $docs.Count -ne 0) { throw 'Test selection self-test failed.' }
    'Test selection self-test passed.'
    return
}
$targets = [System.Collections.Generic.HashSet[string]]::new()
$gates = [System.Collections.Generic.HashSet[string]]::new()
$documents = [System.Collections.Generic.HashSet[string]]::new()
$full = $false
foreach ($path in $Paths) {
    $normalized = $path.Replace([char]92, [char]47).TrimStart('.', '/')
    if ($normalized -in @('Hermit/backend_operation_contract.hpp', 'Hermit/backend_failure_internal.hpp',
        'Hermit/token_usage.cpp', 'Hermit/token_usage_internal.hpp', 'Hermit/stream_buffer_internal.hpp')) {
        foreach ($target in 'hermit_test_core_cli', 'hermit_test_core_runtime', 'hermit_test_llm') { [void]$targets.Add($target) }
        [void]$gates.Add('check-runtime-dispatch')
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
    elseif ($normalized -match '^test/core/foundation_') { [void]$targets.Add('hermit_test_core') }
    elseif ($normalized -match '^test/core/(cli|config)') { [void]$targets.Add('hermit_test_core_cli') }
    elseif ($normalized -match '^test/core/') { [void]$targets.Add('hermit_test_core_runtime') }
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
}
foreach ($gate in $gates | Sort-Object) { '.\build.ps1 ' + $gate }
foreach ($document in $documents | Sort-Object) { 'Review documentation: ' + $document }
