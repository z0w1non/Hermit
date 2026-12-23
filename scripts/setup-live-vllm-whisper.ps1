[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$python = Join-Path $root '.tools/live-backends/python/cpython-3.12-local/python.exe'
$directory = Join-Path $root '.tools/live-backends/models/transformers/whisper-tiny'
$null = New-Item -ItemType Directory -Force -Path $directory
$base = 'https://huggingface.co/openai/whisper-tiny/resolve/169d4a4341b33bc18d8881c4b69c2e104e1cc0af'
foreach ($file in @('config.json', 'generation_config.json', 'preprocessor_config.json', 'tokenizer.json', 'tokenizer_config.json', 'special_tokens_map.json', 'vocab.json', 'merges.txt', 'normalizer.json', 'added_tokens.json'))
{
    $target = Join-Path $directory $file
    if (!(Test-Path -LiteralPath $target)) { Invoke-WebRequest "$base/$file" -OutFile $target }
}
$weights = Join-Path $directory 'model.safetensors'
$hash = '7ebd0e69e78190ffe1438491fa05cc1f5c1aa3a4c4db3bc1723adbb551ea2395'
if (!(Test-Path -LiteralPath $weights))
{
    & $python (Join-Path $PSScriptRoot 'download-ranged.py') "$base/model.safetensors" $weights $hash
    if ($LASTEXITCODE) { throw 'Model download failed.' }
}
if ((Get-FileHash -LiteralPath $weights -Algorithm SHA256).Hash -ne $hash) { throw 'Model checksum mismatch.' }
