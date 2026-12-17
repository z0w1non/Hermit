[CmdletBinding()]
param([string]$Base = 'HEAD')

$ErrorActionPreference = 'Stop'
$tracked = @(& git -c core.safecrlf=false diff --name-only $Base -- Hermit test scripts docs)
if ($LASTEXITCODE -ne 0) { throw 'Could not compare the requested revision.' }
$untracked = @(& git ls-files --others --exclude-standard -- Hermit test scripts docs)
if ($LASTEXITCODE -ne 0) { throw 'Could not list untracked files.' }
$paths = @($tracked + $untracked | Sort-Object -Unique)
$groups = [ordered]@{
    Production = @($paths | Where-Object { $_ -like 'Hermit/*' }).Count
    Tests = @($paths | Where-Object { $_ -like 'test/*' }).Count
    Scripts = @($paths | Where-Object { $_ -like 'scripts/*' }).Count
    Documentation = @($paths | Where-Object { $_ -like 'docs/*' }).Count
}
$representative = @(
    'Hermit/cli/command_line.cpp', 'Hermit/cli/command_line_backend_api.cpp',
    'Hermit/cli/command_line_backend_management.cpp', 'Hermit/cli/command_line_generation.cpp',
    'Hermit/cli/command_line_llm_task.cpp', 'Hermit/cli/command_line_models.cpp',
    'Hermit/cli/command_line_text_generation.cpp', 'Hermit/core.cpp', 'Hermit/iteration.cpp'
)
$pattern = '"(text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama)"'
$references = foreach ($file in $representative) {
    $previous = & git show "${Base}:$file"
    if ($LASTEXITCODE -ne 0) { throw "Could not read baseline file: $file" }
    $current = Get-Content -LiteralPath $file -Raw -Encoding UTF8
    [pscustomobject]@{
        File = $file
        Before = [regex]::Matches(($previous -join "`n"), $pattern).Count
        After = [regex]::Matches($current, $pattern).Count
    }
}
[pscustomobject]@{ Base = $Base; FileCounts = [pscustomobject]$groups; NameReferences = @($references); Paths = $paths }
