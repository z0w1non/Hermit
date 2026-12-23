[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$python = Join-Path $root '.tools/live-backends/python/cpython-3.12-local/python.exe'
$directory = Join-Path $root '.tools/live-backends/models/transformers/qwen3-0.6b'
$null = New-Item -ItemType Directory -Force -Path $directory
$base = 'https://huggingface.co/Qwen/Qwen3-0.6B/resolve/c1899de289a04d12100db370d81485cdf75e47ca'
foreach ($file in @('config.json', 'generation_config.json', 'merges.txt', 'tokenizer.json', 'tokenizer_config.json', 'vocab.json'))
{
    $target = Join-Path $directory $file
    if (!(Test-Path -LiteralPath $target)) { Invoke-WebRequest "$base/$file" -OutFile $target }
}
$weights = Join-Path $directory 'model.safetensors'
$hash = 'f47f71177f32bcd101b7573ec9171e6a57f4f4d31148d38e382306f42996874b'
if (!(Test-Path -LiteralPath $weights))
{
    & $python (Join-Path $PSScriptRoot 'download-ranged.py') "$base/model.safetensors" $weights $hash
    if ($LASTEXITCODE) { throw 'Model download failed.' }
}
if ((Get-FileHash -LiteralPath $weights -Algorithm SHA256).Hash -ne $hash) { throw 'Model checksum mismatch.' }
