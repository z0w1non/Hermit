[CmdletBinding()]
param(
    [string[]]$Paths,
    [ValidateSet('Edit', 'Final')][string]$Phase = 'Edit',
    [switch]$SelfTest
)
$ErrorActionPreference = 'Stop'
function Get-ValidationPlan
{
    param([string[]]$ChangedPaths, [string]$Phase)
    $commands = [Collections.Generic.List[string]]::new()
    $reasons = [Collections.Generic.List[string]]::new()
    $valid = @()
    $full = $false
    $scriptTests = [Collections.Generic.HashSet[string]]::new()
    $documents = [Collections.Generic.List[string]]::new()
    foreach ($path in $ChangedPaths)
    {
        $normalized = $path.Replace('\', '/')
        if ($normalized -notmatch '^[A-Za-z0-9_./ -]+$' -or $normalized -match '(^/|(^|/)\.\.(/|$))')
        { $full = $true; $reasons.Add('unrecognized path'); continue }
        $valid += $normalized
        if ($normalized -match '\.md$' -and (Test-Path -LiteralPath (Join-Path (Split-Path $PSScriptRoot) $normalized) -PathType Leaf))
        { $documents.Add($normalized) }
        if ($normalized -eq 'scripts/check-markdown.ps1')
        { [void]$scriptTests.Add('.\scripts/check-markdown.ps1 -SelfTest'); $full = $true; $reasons.Add('document validation changed') }
        if ($normalized -in @('scripts/measure-validation-speed.ps1', 'scripts/report-test-timings.ps1'))
        { [void]$scriptTests.Add(".\$normalized -SelfTest"); $full = $true; $reasons.Add('timing tooling changed') }
        if ($normalized -eq 'scripts/summarize-validation.ps1')
        { [void]$scriptTests.Add('.\scripts/summarize-validation.ps1 -SelfTest'); $reasons.Add('diagnostic summary changed') }
        if ($normalized -in @('scripts/report-executable-footprint.ps1', 'scripts/distribution-manifest.psd1',
                'scripts/check-windows-sdk-exports.ps1', 'scripts/test-windows-distribution.ps1'))
        {
            [void]$scriptTests.Add('.\scripts\report-executable-footprint.ps1 -SelfTest')
            [void]$scriptTests.Add('.\scripts\check-windows-sdk-exports.ps1 -SelfTest')
            [void]$commands.Add('.\build.ps1 build -Compact')
            [void]$commands.Add('.\scripts\check-windows-sdk-exports.ps1')
            [void]$commands.Add('.\scripts\report-executable-footprint.ps1 -RequireDistribution')
            [void]$commands.Add('.\scripts\test-windows-distribution.ps1')
            $reasons.Add('Windows distribution tooling changed')
        }
        if ($normalized -match '^library/include/hermit/abi\.h$|^test/abi_layout\.c$')
        {
            [void]$commands.Add('.\build.ps1 test-package -Compact')
            [void]$commands.Add('.\scripts\check-windows-sdk-exports.ps1')
            [void]$commands.Add('node tools/check_dll_documentation.cjs')
            $full = $true
            $reasons.Add('SDK ABI contract changed')
        }
        if ($normalized -match '^tools/(check_dll_documentation|generate_dll_.*|check_sdk_.*|check_schema_keywords|generate_sdk_.*)\.cjs$|^docs/DLL_.*\.md$|^library/(contracts/|reference/|SDK_GUIDE\.md|examples/requests\.jsonl)')
        { [void]$commands.Add('node tools/check_dll_documentation.cjs'); $reasons.Add('SDK documentation changed') }
        if ($normalized -match '^tools/test_sdk_.*\.cjs$|^library/(test_package\.cmake\.in|examples/.*\.cjs|validate\.cjs)$')
        {
            [void]$commands.Add('.\build.ps1 test-package -Compact')
            $reasons.Add('SDK package tests changed')
        }
        if ($normalized -in @('build.ps1', 'Makefile', 'CMakeLists.txt', 'bootstrap-toolchain.ps1') -or
            $normalized -match '^scripts/check_.*\.cmake$')
        {
            [void]$commands.Add('.\build.ps1 check-cli-option-inventory -Compact')
            [void]$commands.Add('.\build.ps1 check-runtime-dispatch -Compact')
            $full = $true
            $reasons.Add('build or gate configuration changed')
        }
        if ($normalized -eq 'docs/DEVELOPMENT_PLAN.md' -or $normalized -match '^(docs/(CLI_OPTION_INVENTORY|BACKEND_WEB_API_COVERAGE)\.md)$')
        { [void]$commands.Add('.\build.ps1 check-cli-option-inventory -Compact') }
        if ($normalized -match '^scripts/(invoke-compact-validation|validation-output|validation-record|check-validation-record)\.ps1$')
        {
            [void]$scriptTests.Add('scripts/invoke-compact-validation.ps1 -SelfTest')
            [void]$scriptTests.Add('scripts/check-validation-record.ps1 -SelfTest')
            $full = $true
            $reasons.Add('validation tooling changed')
        }
        elseif ($normalized -match '^scripts/plan-validation\.ps1$')
        { [void]$scriptTests.Add('scripts/plan-validation.ps1 -SelfTest'); $full = $true; $reasons.Add('selection tooling changed') }
    }
    if ($valid.Count)
    {
        $suggestions = @(& (Join-Path $PSScriptRoot 'suggest-affected-tests.ps1') -Paths $valid -Quick)
        foreach ($line in $suggestions)
        {
            if ($line -match '^Full validation recommended:') { $full = $true; $reasons.Add('shared or unmapped change') }
            elseif ($line -match '^(\.\\build\.ps1 (?:test-affected -TestTargets [a-z0-9_,]+|check-cli-option-inventory|check-runtime-dispatch))$')
            { [void]$commands.Add($Matches[1] + ' -Compact') }
        }
    }
    # Test-only changes can be validated by their mapped executables. Production,
    # tooling and unmapped changes still require the full final gate.
    $testOnly = $valid.Count -gt 0 -and !@($valid | Where-Object {
        $_ -notmatch '^(test/.*\.cpp|docs/.*\.md)$'
    }).Count
    if ($Phase -eq 'Final' -and ($full -or (!$testOnly -and @($valid | Where-Object { $_ -notmatch '^(docs/|.*\.md$)' }).Count)))
    { $full = $true; $reasons.Add('final validation') }
    $unique = @($commands | Select-Object -Unique)
    if ($full)
    {
        $unique = @($unique | Where-Object { $_ -notmatch 'test-affected' })
        $unique += '.\build.ps1 test -Compact'
    }
    elseif ($Phase -eq 'Final' -and !$testOnly)
    { $unique = @($unique | Where-Object { $_ -notmatch 'test-affected' }) }
    return @{ Commands = $unique; ScriptTests = @($scriptTests | Sort-Object); Documents = @($documents | Sort-Object -Unique); Reasons = @($reasons | Select-Object -Unique) }
}
if ($SelfTest)
{
    $docs = Get-ValidationPlan @('docs/TESTING.md') 'Final'
    $unknown = Get-ValidationPlan @('unknown/file.xyz') 'Edit'
    $cli = Get-ValidationPlan @('Hermit/cli/command_line.cpp') 'Edit'
    $final = Get-ValidationPlan @('Hermit/cli/command_line.cpp') 'Final'
    $unsafe = Get-ValidationPlan @('../outside') 'Edit'
    $distribution = Get-ValidationPlan @('scripts/distribution-manifest.psd1') 'Final'
    $testOnly = Get-ValidationPlan @('test/llm_backend/vllm.cpp') 'Final'
    $mixed = Get-ValidationPlan @('test/llm_backend/vllm.cpp', 'Hermit/llm_chat_output.cpp') 'Final'
    $discovery = Get-ValidationPlan @('library/examples/discover_operations.cjs') 'Edit'
    $sdkTest = Get-ValidationPlan @('tools/test_sdk_discovery.cjs') 'Edit'
    if ($docs.Commands.Count -ne 0 -or $unknown.Commands -notcontains '.\build.ps1 test -Compact' -or
        !($cli.Commands -match 'test-affected') -or $final.Commands -notcontains '.\build.ps1 test -Compact' -or
        $unsafe.Commands -notcontains '.\build.ps1 test -Compact' -or
        $distribution.Commands -notcontains '.\scripts\report-executable-footprint.ps1 -RequireDistribution' -or
        $distribution.ScriptTests -notcontains '.\scripts\report-executable-footprint.ps1 -SelfTest' -or
        $testOnly.Commands -notcontains '.\build.ps1 test-affected -TestTargets hermit_test_llm_backend -Compact' -or
        $mixed.Commands -notcontains '.\build.ps1 test -Compact' -or
        $discovery.Commands -notcontains '.\build.ps1 test-package -Compact' -or
        $sdkTest.Commands -notcontains '.\build.ps1 test-package -Compact')
    { throw 'Validation plan self-test failed.' }
    'Validation plan self-test passed.'
    return
}
if (!$PSBoundParameters.ContainsKey('Paths'))
{
    $root = (Resolve-Path (Split-Path $PSScriptRoot)).Path
    $changed = @(& git -C $root -c core.quotepath=false diff --name-only --no-renames HEAD --)
    if ($LASTEXITCODE -ne 0) { throw 'Cannot determine changed paths.' }
    $untracked = @(& git -C $root -c core.quotepath=false ls-files --others --exclude-standard)
    if ($LASTEXITCODE -ne 0) { throw 'Cannot determine untracked paths.' }
    $Paths = @($changed + $untracked | Sort-Object -Unique)
}
$plan = Get-ValidationPlan $Paths $Phase
"phase=$Phase"
foreach ($reason in $plan.Reasons) { "reason=$reason" }
foreach ($command in $plan.ScriptTests) { "run=$command" }
if ($plan.Documents.Count)
{
    $quoted = ($plan.Documents | ForEach-Object { "'$_'" }) -join ','
    "run=.\scripts/check-markdown.ps1 -Paths $quoted"
}
foreach ($command in $plan.Commands) { "run=$command" }
if (!$plan.Commands.Count -and !$plan.ScriptTests.Count) { 'No build or test suggested. Review changed documents.' }
