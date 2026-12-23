[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$python = Join-Path $root '.tools/live-backends/python/cpython-3.12-local/python.exe'
$models = Join-Path $root '.tools/live-backends/models/transformers'
$entries = @(
    @{ Repo = 'BAAI/bge-small-en-v1.5'; Revision = '5c38ec7c405ec4b44b94cc5a9bb96e735b38267a'; Directory = 'bge-small-en-v1.5'; Hash = '3c9f31665447c8911517620762200d2245a2518d6e7208acc78cd9db317e21ad' },
    @{ Repo = 'cross-encoder/ms-marco-MiniLM-L-6-v2'; Revision = '233902d25c440f23af6f7d6e94d2946bac0bee0a'; Directory = 'ms-marco-MiniLM-L-6-v2'; Hash = '821d1aa69520101d6e0737f78a042ae25b19e5cb9160701909d10434f4aeb0ae' }
)
foreach ($entry in $entries)
{
    $directory = Join-Path $models $entry.Directory
    $null = New-Item -ItemType Directory -Force -Path $directory
    $base = "https://huggingface.co/$($entry.Repo)/resolve/$($entry.Revision)"
    foreach ($file in @('config.json', 'tokenizer.json', 'tokenizer_config.json', 'special_tokens_map.json', 'vocab.txt'))
    {
        $target = Join-Path $directory $file
        if (!(Test-Path -LiteralPath $target)) { Invoke-WebRequest "$base/$file" -OutFile $target }
    }
    $weights = Join-Path $directory 'model.safetensors'
    if (!(Test-Path -LiteralPath $weights))
    {
        & $python (Join-Path $PSScriptRoot 'download-ranged.py') "$base/model.safetensors" $weights $entry.Hash
        if ($LASTEXITCODE) { throw 'Model download failed.' }
    }
    if ((Get-FileHash -LiteralPath $weights -Algorithm SHA256).Hash -ne $entry.Hash) { throw 'Model checksum mismatch.' }
}
