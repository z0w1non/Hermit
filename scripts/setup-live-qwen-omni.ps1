[CmdletBinding()]
param([switch]$ConfigOnly)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
$directory = Join-Path $runtime 'models/transformers/qwen2_5_omni_3b'
$null = New-Item -ItemType Directory -Force -Path $directory
$base = 'https://huggingface.co/Qwen/Qwen2.5-Omni-3B/resolve/f75b40e3da2003cdd6e1829b1f420ca70797c34e'
foreach ($file in @('added_tokens.json', 'chat_template.json', 'config.json', 'generation_config.json', 'merges.txt', 'model.safetensors.index.json', 'preprocessor_config.json', 'special_tokens_map.json', 'spk_dict.pt', 'tokenizer.json', 'tokenizer_config.json', 'vocab.json'))
{
    $target = Join-Path $directory $file
    if (!(Test-Path -LiteralPath $target)) { Invoke-WebRequest "$base/$file" -OutFile $target }
}
if ($ConfigOnly) { return }
foreach ($entry in @(
    @{ File = 'model-00001-of-00003.safetensors'; Hash = '349972cebff443030e9e96e1e930d7230979c6961cf046fa29fc580e4bcf49a6' },
    @{ File = 'model-00002-of-00003.safetensors'; Hash = 'b29a76dfefb3aa33a5bd0faa19c681d039a44de57223653ea0e933df728c6d8c' },
    @{ File = 'model-00003-of-00003.safetensors'; Hash = '8f2138170a87ec604b53232491a96d6dcf19e0724aca37e69aace143e508b170' }
))
{
    $target = Join-Path $directory $entry.File
    if (!(Test-Path -LiteralPath $target) -or (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ne $entry.Hash)
    {
        & $python (Join-Path $PSScriptRoot 'download-ranged.py') "$base/$($entry.File)" $target $entry.Hash
        if ($LASTEXITCODE) { throw 'Omni model download failed.' }
    }
}
