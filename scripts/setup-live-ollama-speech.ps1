[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$exe = Join-Path $runtime 'ollama-v0.40.24/ollama.exe'
$store = Join-Path $runtime 'models/ollama'
$blobs = Join-Path $store 'blobs'
$null = New-Item -ItemType Directory -Force -Path $blobs
foreach ($file in @(
    @{ Name = 'LFM3-Audio-2B-Q4_K_M.gguf'; Hash = '9a773289bd321ed879cd3a76545f6aca506e403851a45fb315420aee45625be2' },
    @{ Name = 'sha256-c20fced222c6b7e7bcd32eb0480fad5108f9ea26cadca4f106fac37747868ed9'; Hash = 'c20fced222c6b7e7bcd32eb0480fad5108f9ea26cadca4f106fac37747868ed9' }
))
{
    $source = Join-Path $runtime ('models/llama-stream-audio/' + $file.Name)
    $target = Join-Path $blobs ('sha256-' + $file.Hash)
    if (!(Test-Path -LiteralPath $target))
    {
        if ($file.Name.StartsWith('sha256-'))
        {
            $python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
            $partial = Join-Path $blobs ($file.Name + '-partial')
            if ((Test-Path -LiteralPath $partial) -and (Get-Item -LiteralPath $partial).Length -eq 570846400 -and
                (Get-FileHash -LiteralPath $partial -Algorithm SHA256).Hash -eq $file.Hash)
            { Copy-Item -LiteralPath $partial -Destination $target }
            else
            {
                & $python (Join-Path $PSScriptRoot 'download-ranged.py') "https://registry.ollama.ai/v2/library/lfm3-audio/blobs/sha256:$($file.Hash)" $target $file.Hash
                if ($LASTEXITCODE) { throw 'Ollama projector download failed.' }
            }
        }
        else
        {
            if (!(Test-Path -LiteralPath $source)) { throw 'Run setup-live-llama-stream-audio.ps1 first.' }
            Copy-Item -LiteralPath $source -Destination $target
        }
    }
    if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ne $file.Hash) { throw 'Ollama model checksum mismatch.' }
}
$python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
& $python (Join-Path $PSScriptRoot 'import-live-ollama-audio.py')
if ($LASTEXITCODE) { throw 'Ollama audio model import failed.' }


