[CmdletBinding()]
param(
    [string]$Source = $env:MODELS_DIRECTORY,
    [string]$LlamaModel = 'LLM/GGUF/Text/Gemma-4/Base/gemma-4-E4B-it-Q4_K_M.gguf',
    [string]$EmbeddingModel = 'embeddings/nomic-embed-text-v1.5.Q8_0.gguf',
    [string]$Checkpoint = 'checkpoints/sd_xl_base_1.0.safetensors',
    [string]$VllmModel = 'transformers/qwen2_5_0_5b_instruct',
    [string]$OllamaModel = 'qwen2.5vl:7b',
    [switch]$ReplaceMismatched
)
$ErrorActionPreference = 'Stop'
$paths = @($LlamaModel, $EmbeddingModel, $Checkpoint, $VllmModel) | ForEach-Object { 'models/' + $_.Replace('\', '/') }
& (Join-Path $PSScriptRoot 'prepare-live-models.ps1') -Path $paths -OllamaModel $OllamaModel -ModelsDirectory $Source -ReplaceMismatched:$ReplaceMismatched
