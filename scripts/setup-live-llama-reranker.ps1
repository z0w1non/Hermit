[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$python = Join-Path $root '.tools/live-backends/python/cpython-3.12-local/python.exe'
$target = Join-Path $root '.tools/live-backends/models/transformers/bge-reranker-v2-m3-Q4_K_M.gguf'
$hash = 'efee6434f8b888b414a3765d8a531e9513a9fee64a0cf51126620d11e7bc71b6'
if (!(Test-Path -LiteralPath $target))
{
    $url = 'https://huggingface.co/smarttasks/bge-reranker-v2-m3-GGUF/resolve/fc50d873dcd84a7be9760cfecd31f513d5ebc436/bge-reranker-v2-m3-Q4_K_M.gguf'
    & $python (Join-Path $PSScriptRoot 'download-ranged.py') $url $target $hash
    if ($LASTEXITCODE) { throw 'Model download failed.' }
}
if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ne $hash) { throw 'Model checksum mismatch.' }
