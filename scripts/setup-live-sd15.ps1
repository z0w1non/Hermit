[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$destination = Join-Path $runtime 'models/checkpoints/sd15-fp16.safetensors'
$hash = 'e9476a13728cd75d8279f6ec8bad753a66a1957ca375a1464dc63b37db6e3916'
if (!(Test-Path -LiteralPath $destination))
{
    $python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
    & $python (Join-Path $PSScriptRoot 'download-ranged.py') 'https://huggingface.co/Comfy-Org/stable-diffusion-v1-5-archive/resolve/9cfd069101959ca3828bf9c04a4419870832b74f/v1-5-pruned-emaonly-fp16.safetensors' $destination $hash --size 2132696762
    if ($LASTEXITCODE) { throw 'SD 1.5 download failed.' }
}
if ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -ne $hash) { throw 'SD 1.5 checksum mismatch.' }
'SD 1.5 checkpoint ready.'
