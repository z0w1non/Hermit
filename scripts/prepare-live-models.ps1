[CmdletBinding()]
param(
    [string[]]$Group = @(),
    [string[]]$Path = @(),
    [string[]]$OllamaModel = @(),
    [string[]]$VerifyGroup = @(),
    [string[]]$VerifyPath = @(),
    [string[]]$VerifyOllama = @(),
    [string]$StageOllama,
    [string]$StageDirectory,
    [string]$ModelsDirectory = $env:MODELS_DIRECTORY,
    [switch]$ConfigOnly,
    [switch]$ReplaceMismatched,
    [switch]$ImportExisting,
    [switch]$VerifyLocal
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$python = Join-Path $root '.tools/live-backends/python/cpython-3.12-local/python.exe'
$arguments = @((Join-Path $PSScriptRoot 'prepare-live-models.py'))
foreach ($name in $Group) { $arguments += @('--group', $name) }
foreach ($name in $Path) { $arguments += @('--path', $name) }
foreach ($name in $OllamaModel) { $arguments += @('--ollama-model', $name) }
foreach ($name in $VerifyGroup) { $arguments += @('--verify-group', $name) }
foreach ($name in $VerifyPath) { $arguments += @('--verify-path', $name) }
foreach ($name in $VerifyOllama) { $arguments += @('--verify-ollama', $name) }
if ($StageOllama) { $arguments += @('--stage-ollama', $StageOllama, '--stage-directory', $StageDirectory) }
if ($ModelsDirectory) { $arguments += @('--models-directory', $ModelsDirectory) }
if ($ConfigOnly) { $arguments += '--config-only' }
if ($ReplaceMismatched) { $arguments += '--replace-mismatched' }
if ($ImportExisting) { $arguments += '--import-existing' }
if ($VerifyLocal) { $arguments += '--verify-local' }
& $python @arguments
if ($LASTEXITCODE) { throw 'Live model preparation failed.' }
