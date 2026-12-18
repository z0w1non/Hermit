[CmdletBinding()]
param([string]$Base = 'HEAD', [switch]$SelfTest)

$ErrorActionPreference = 'Stop'

function Get-ContractCounts
{
    param([string]$Source)
    $counts = [ordered]@{}
    foreach ($kind in @('EmbeddingContract', 'TokenContract', 'ModelActionContract')) {
        # Count entries only, excluding the type declarations and lookup functions.
        $pattern = '(?m)^\s*' + $kind + '\s*\{\s*"'
        $counts[$kind] = [regex]::Matches($Source, $pattern).Count
    }
    return $counts
}

if ($SelfTest) {
    $sample = 'struct TokenContract {}; ' + "`n" +
        ' TokenContract{ "a" },' + "`n" + ' TokenContract{ "b" },' + "`n" +
        ' ModelActionContract{ "a" },' + "`n" + ' EmbeddingContract{ "a" },'
    $counts = Get-ContractCounts $sample
    if ($counts.TokenContract -ne 2 -or $counts.ModelActionContract -ne 1 -or $counts.EmbeddingContract -ne 1) {
        throw 'Contract counting self-test failed.'
    }
    'Registration comparison self-test passed.'
    return
}

# Simulate registration edits in memory. Backend-specific implementation is excluded.
$rules = @(
    @{ File = 'Hermit/core.cpp'; Anchor = '{ "text-generation-webui", CommandMode::kTg }'; Added = '{ "example-backend", CommandMode::kExample }' },
    @{ File = 'Hermit/iteration.cpp'; Anchor = 'mode == CommandMode::kTg'; Added = 'mode == CommandMode::kExample' },
    @{ File = 'Hermit/runtime_main.cpp'; Anchor = 'cfg.command_mode == CommandMode::kTg'; Added = 'cfg.command_mode == CommandMode::kExample' },
    @{ File = 'Hermit/cli/command_line_generation.cpp'; Anchor = 'backend == "text-generation-webui"'; Added = 'backend == "example-backend"' },
    @{ File = 'Hermit/cli/command_line_text_generation.cpp'; Anchor = 'backend_name == "text-generation-webui"'; Added = 'backend_name == "example-backend"' },
    @{ File = 'Hermit/text_backend_catalog.hpp'; Anchor = 'TextBackendInfo{ "text-generation-webui", CommandMode::kTg'; Added = 'TextBackendInfo{ "example-backend", CommandMode::kExample' }
)

$results = foreach ($revision in 'baseline', 'current') {
    $edits = foreach ($rule in $rules) {
        if ($revision -eq 'baseline') {
            $exists = & git ls-tree --name-only $Base -- $rule.File
            if ($LASTEXITCODE -ne 0) { throw 'Could not inspect baseline revision.' }
            if (!$exists) { continue }
            $source = & git show "${Base}:$($rule.File)"
            if ($LASTEXITCODE -ne 0) { continue }
            $source = $source -join "`n"
        } else {
            if (!(Test-Path -LiteralPath $rule.File)) { continue }
            $source = Get-Content -LiteralPath $rule.File -Raw -Encoding UTF8
        }
        if ($source.Contains($rule.Anchor)) {
            $replacement = if ($rule.File -eq 'Hermit/text_backend_catalog.hpp') {
                $suffix = $source.Substring($source.IndexOf($rule.Anchor) + $rule.Anchor.Length).Split([char]10)[0].TrimEnd([char]13)
                "$($rule.Added)$suffix" +
                    [char]10 + '        ' + $rule.Anchor
            } else { "$($rule.Anchor) || $($rule.Added)" }
            $modified = $source.Replace($rule.Anchor, $replacement)
            if ($modified -ne $source) { $rule.File }
        }
    }
    [pscustomobject]@{ Revision = $revision; RegistrationFiles = @($edits).Count; Files = @($edits) }
}
if ($results[0].RegistrationFiles -eq 0 -or $results[1].RegistrationFiles -eq 0) {
    throw 'No matching registration anchors found.'
}
$results

$contractFile = 'Hermit/backend_operation_contract.hpp'
$oldContract = & git show "${Base}:$contractFile" 2>$null
if ($LASTEXITCODE -ne 0) {
    [pscustomobject]@{ ContractComparison = 'baseline-unavailable'; File = $contractFile }
} else {
    $before = Get-ContractCounts ($oldContract -join "`n")
    $after = Get-ContractCounts (Get-Content -LiteralPath $contractFile -Raw -Encoding UTF8)
    foreach ($kind in $before.Keys) {
        [pscustomobject]@{ Contract = $kind; Before = $before[$kind]; After = $after[$kind] }
    }
}
