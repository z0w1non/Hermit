[CmdletBinding()]
param(
    [string]$Source = $env:MODELS_DIRECTORY,
    [string]$LlamaModel = 'LLM/GGUF/Text/Gemma-4/Base/gemma-4-E4B-it-Q4_K_M.gguf',
    [string]$EmbeddingModel = 'embeddings/nomic-embed-text-v1.5.Q8_0.gguf',
    [string]$Checkpoint = 'checkpoints/sd_xl_base_1.0.safetensors',
    [string]$VllmModel = 'transformers/qwen2_5_0_5b_instruct',
    [string]$OllamaModel = 'qwen2.5vl:7b'
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (!$Source) { throw 'Specify Source or MODELS_DIRECTORY.' }
$sourceRoot = (Resolve-Path -LiteralPath $Source).Path
$destination = Join-Path $root '.tools/live-backends/models'
function Copy-ModelFile([string]$Relative)
{
    if ([IO.Path]::IsPathRooted($Relative) -or $Relative -match '(^|[\\/])\.\.([\\/]|$)') { throw 'Expected relative model path.' }
    $from = Join-Path $sourceRoot $Relative
    $to = Join-Path $destination $Relative
    $null = New-Item -ItemType Directory -Force -Path (Split-Path $to)
    if (!(Test-Path -LiteralPath $to) -or (Get-Item -LiteralPath $to).Length -ne (Get-Item -LiteralPath $from).Length)
    {
        Copy-Item -LiteralPath $from -Destination $to -Force
    }
    if ((Get-Item -LiteralPath $to).Length -ne (Get-Item -LiteralPath $from).Length) { throw 'Model copy incomplete.' }
}
foreach ($file in @($LlamaModel, $EmbeddingModel, $Checkpoint)) { Copy-ModelFile $file }
if ([IO.Path]::IsPathRooted($VllmModel) -or $VllmModel -match '(^|[\\/])\.\.([\\/]|$)') { throw 'Expected relative model directory.' }
Get-ChildItem -LiteralPath (Join-Path $sourceRoot $VllmModel) -File | ForEach-Object { Copy-ModelFile (Join-Path $VllmModel $_.Name) }
$parts = $OllamaModel.Split(':')
if ($parts.Count -ne 2 -or $OllamaModel -notmatch '^[a-zA-Z0-9._-]+:[a-zA-Z0-9._-]+$') { throw 'Expected local model:tag.' }
$manifest = "ollama/manifests/registry.ollama.ai/library/$($parts[0])/$($parts[1])"
$metadata = Get-Content -Raw -LiteralPath (Join-Path $sourceRoot $manifest) | ConvertFrom-Json
foreach ($entry in @($metadata.config) + @($metadata.layers))
{
    if ($entry.digest -notmatch '^sha256:[0-9a-f]{64}$') { throw 'Invalid model digest.' }
    Copy-ModelFile ('ollama/blobs/' + $entry.digest.Replace(':', '-'))
}
Copy-ModelFile $manifest
Write-Output 'Project-local model copies ready.'
