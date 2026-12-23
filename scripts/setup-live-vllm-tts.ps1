[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$python = Join-Path $root '.tools/live-backends/python/cpython-3.12-local/python.exe'
$directory = Join-Path $root '.tools/live-backends/models/transformers/qwen3-tts-customvoice'
$null = New-Item -ItemType Directory -Force -Path (Join-Path $directory 'speech_tokenizer')
$base = 'https://huggingface.co/Qwen/Qwen3-TTS-12Hz-0.6B-CustomVoice/resolve/85e237c12c027371202489a0ec509ded67b5e4b5'
foreach ($file in @('config.json', 'generation_config.json', 'merges.txt', 'preprocessor_config.json', 'tokenizer_config.json', 'vocab.json', 'speech_tokenizer/config.json', 'speech_tokenizer/configuration.json', 'speech_tokenizer/preprocessor_config.json'))
{
    $target = Join-Path $directory $file
    if (!(Test-Path -LiteralPath $target)) { Invoke-WebRequest "$base/$file" -OutFile $target }
}
foreach ($entry in @(
    @{ File = 'model.safetensors'; Hash = 'bc3c7e785eb961179c25450d1acff03f839e0002f2f3a5aeb67b5735c0fa2adb' },
    @{ File = 'speech_tokenizer/model.safetensors'; Hash = '836b7b357f5ea43e889936a3709af68dfe3751881acefe4ecf0dbd30ba571258' }
))
{
    $target = Join-Path $directory $entry.File
    if (!(Test-Path -LiteralPath $target))
    {
        & $python (Join-Path $PSScriptRoot 'download-ranged.py') "$base/$($entry.File)" $target $entry.Hash
        if ($LASTEXITCODE) { throw 'Model download failed.' }
    }
    if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ne $entry.Hash) { throw 'Model checksum mismatch.' }
}
