[CmdletBinding()]
param([string]$Base = 'HEAD')

$ErrorActionPreference = 'Stop'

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
            $modified = $source.Replace($rule.Anchor, "$($rule.Anchor) || $($rule.Added)")
            if ($modified -ne $source) { $rule.File }
        }
    }
    [pscustomobject]@{ Revision = $revision; RegistrationFiles = @($edits).Count; Files = @($edits) }
}
if ($results[0].RegistrationFiles -eq 0 -or $results[1].RegistrationFiles -eq 0) {
    throw 'No matching registration anchors found.'
}
$results
