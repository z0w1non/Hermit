[CmdletBinding()]
param([Parameter(Mandatory)][string]$CMake, [string]$BuildDirectory = 'build-network')

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$parent = (Resolve-Path (Join-Path $repo $BuildDirectory)).Path
if (!$parent.StartsWith($repo + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Build directory must be inside the repository.'
}
$directory = Join-Path $parent ('gate-test-' + [guid]::NewGuid().ToString('N'))

function Invoke-Gate {
    param([string]$Script, [string]$ExpectedFailure = '')
    $output = (& $CMake "-Drepository_root=$directory" -P (Join-Path $PSScriptRoot $Script) 2>&1 | Out-String)
    $status = $LASTEXITCODE
    if ($ExpectedFailure) {
        if ($status -eq 0 -or !$output.Contains($ExpectedFailure)) { throw "Expected gate failure was not detected. $output" }
    } elseif ($status -ne 0) { throw "Baseline gate failed. $output" }
}

New-Item -ItemType Directory -Path $directory | Out-Null
try {
    foreach ($name in @('Hermit', 'test', 'docs')) {
        Copy-Item -LiteralPath (Join-Path $repo $name) -Destination $directory -Recurse
    }
    Invoke-Gate 'check_cli_option_inventory.cmake'
    Invoke-Gate 'check_runtime_dispatch_coverage.cmake'

    $inventory = Join-Path $directory 'docs/CLI_OPTION_INVENTORY.md'
    $original = [IO.File]::ReadAllText($inventory)
    $mutated = [regex]::Replace($original, '(?m)^\| `--network-connect-timeout` \|[^\r\n]*(?:\r?\n|$)', '', 1)
    if ($mutated -ceq $original) { throw 'Could not remove the inventory entry.' }
    [IO.File]::WriteAllText($inventory, $mutated)
    Invoke-Gate 'check_cli_option_inventory.cmake' 'CLI option inventory differs from source'
    [IO.File]::WriteAllText($inventory, $original)

    $runtime = Join-Path $directory 'Hermit/runtime_main.cpp'
    $original = [IO.File]::ReadAllText($runtime)
    $marker = '|| cfg.command_mode == CommandMode::kGetOpenAiModel'
    $mutated = $original.Replace($marker, '|| cfg.command_mode == CommandMode::kMissingFixtureHandler ' + $marker)
    if ($mutated -ceq $original) { throw 'Could not insert the dispatch mutation.' }
    [IO.File]::WriteAllText($runtime, $mutated)
    Invoke-Gate 'check_runtime_dispatch_coverage.cmake' 'HTTP dispatch admits command modes without a handler reference'
    $removedSource = Join-Path $directory 'removed-backend.cpp'
    [IO.File]::WriteAllText($removedSource, '"fixture-backend" "fixture-backend-extra"')
    $references = @(& (Join-Path $PSScriptRoot 'check-backend-removal.ps1') -Backend fixture-backend -Paths $removedSource)
    if ($references.Count -ne 1 -or $references[0].Line -ne 1) { throw 'Residual backend reference was not detected.' }
    [IO.File]::WriteAllText($removedSource, '"fixture-backend-extra"')
    $references = @(& (Join-Path $PSScriptRoot 'check-backend-removal.ps1') -Backend fixture-backend -Paths $removedSource)
    if ($references.Count) { throw 'Unrelated backend reference was reported.' }
    'Integration gates passed baseline and rejected registration, dispatch and removal mutations.'
} finally {
    $resolved = (Resolve-Path -LiteralPath $directory).Path
    if ([IO.Path]::GetDirectoryName($resolved) -ne $parent -or
        [IO.Path]::GetFileName($resolved) -notmatch '^gate-test-[0-9a-f]{32}$') { throw 'Unexpected gate test directory.' }
    Remove-Item -LiteralPath $resolved -Recurse -Force
}
