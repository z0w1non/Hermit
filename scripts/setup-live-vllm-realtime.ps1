[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$python = Join-Path $root '.tools/live-backends/python/cpython-3.12-local/python.exe'
$directory = Join-Path $root '.tools/live-backends/models/transformers/qwen3-asr'
$null = New-Item -ItemType Directory -Force -Path $directory
$base = 'https://huggingface.co/Qwen/Qwen3-ASR-0.6B/resolve/5eb144179a02acc5e5ba31e748d22b0cf3e303b0'
foreach ($file in @('chat_template.json', 'config.json', 'generation_config.json', 'merges.txt', 'preprocessor_config.json', 'tokenizer_config.json', 'vocab.json'))
{
    $target = Join-Path $directory $file
    if (!(Test-Path -LiteralPath $target)) { Invoke-WebRequest "$base/$file" -OutFile $target }
}
$weights = Join-Path $directory 'model.safetensors'
$hash = '79d6cbd4c98c7bbffe9db2edac07f56cd6637d0d5944b27f6c2b8353840323ea'
if (!(Test-Path -LiteralPath $weights))
{
    & $python (Join-Path $PSScriptRoot 'download-ranged.py') "$base/model.safetensors" $weights $hash
    if ($LASTEXITCODE) { throw 'Model download failed.' }
}
if ((Get-FileHash -LiteralPath $weights -Algorithm SHA256).Hash -ne $hash) { throw 'Model checksum mismatch.' }
