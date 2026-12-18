[CmdletBinding()]
param(
    [string]$Base = 'HEAD',
    [ValidateSet('all','generation','embedding','management')][string]$Operation = 'all',
    [string]$BuildDirectory
)

$ErrorActionPreference = 'Stop'
$tracked = @(& git -c core.safecrlf=false diff --name-only $Base -- Hermit test scripts docs)
if ($LASTEXITCODE -ne 0) { throw 'Could not compare the requested revision.' }
$untracked = @(& git ls-files --others --exclude-standard -- Hermit test scripts docs)
if ($LASTEXITCODE -ne 0) { throw 'Could not list untracked files.' }
$paths = @($tracked + $untracked | Sort-Object -Unique)
if ($Operation -ne 'all') {
    # Representative operation boundaries. Shared files may appear in several groups.
    $sourceGroups = @{
        generation = @('Hermit/llm_generation_api.cpp','Hermit/llm.cpp','Hermit/cli/command_line_generation.cpp','Hermit/text_backend_catalog.hpp')
        embedding = @('Hermit/llm_embedding_api.cpp','Hermit/backend_operation_contract.hpp','Hermit/text_backend_catalog.hpp')
        management = @('Hermit/llm_model_api.cpp','Hermit/llm_ollama_model_api.cpp','Hermit/llm_llamacpp_model_api.cpp','Hermit/backend_operation_contract.hpp')
    }
    $sources = $sourceGroups[$Operation]
    $changed = @($paths | Where-Object { $_ -cin $sources })
    $dependencyCounts = @()
    if ($BuildDirectory) {
        $root = (Resolve-Path -LiteralPath $BuildDirectory).Path
        $records = @(Get-ChildItem -LiteralPath (Join-Path $root 'CMakeFiles/hermit_core.dir') -Recurse -Filter '*.obj.d' -File)
        if (!$records.Count) { throw 'No GCC dependency records found.' }
        foreach ($source in $sources) {
            if (!$source.EndsWith('.hpp')) { continue }
            $suffix = '/' + $source
            $count = 0
            foreach ($record in $records) {
                $content = [IO.File]::ReadAllText($record.FullName).Replace([char]92, [char]47)
                if ($content -match ([regex]::Escape($suffix) + '(?=\s|$)')) { ++$count }
            }
            $dependencyCounts += [pscustomobject]@{ Header = $source; RecordedConsumers = $count; Total = $records.Count }
        }
    }
    [pscustomobject]@{
        Operation = $Operation
        Base = $Base
        RepresentativeSources = $sources
        ChangedSources = $changed
        HeaderDependencies = $dependencyCounts
    }
    return
}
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
