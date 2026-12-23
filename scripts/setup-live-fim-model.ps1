[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$python = Join-Path $root '.tools/live-backends/python/cpython-3.12-local/python.exe'
$destination = Join-Path $root '.tools/live-backends/models/transformers/qwen-coder-0.5b-q4.gguf'
$url = 'https://huggingface.co/Qwen/Qwen2.5-Coder-0.5B-Instruct-GGUF/resolve/ebb2015119c907b064c512bf053e945850b5875f/qwen2.5-coder-0.5b-instruct-q4_k_m.gguf'
$hash = '1d9614638d18024d0fbb36575a15f1302a3adf044df10345688ec4f6e1c4ff32'
if (!(Test-Path -LiteralPath $destination))
{
    & $python (Join-Path $PSScriptRoot 'download-ranged.py') $url $destination $hash --size 491400064
    if ($LASTEXITCODE) { throw 'FIM model download failed.' }
}
if ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -ne $hash) { throw 'FIM model checksum mismatch.' }
