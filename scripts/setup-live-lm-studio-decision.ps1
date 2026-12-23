[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
$directory = Join-Path $runtime 'models/transformers'
$null = New-Item -ItemType Directory -Force -Path $directory
$file = Join-Path $directory 'd3-mini-Artemis-Q5_K_S.gguf'
$revision = 'cc963e9b74e3e3468ea93b9c6f1df3120b47666d'
$hash = '92094007a672e0f8448b8b26aeee81c7fb9f36dde1d80070d6f72867faaf7984'
$url = "https://huggingface.co/turintech/d3-mini-Artemis-GGUF/resolve/$revision/d3-mini-Artemis-Q5_K_S.gguf"
& $python (Join-Path $PSScriptRoot 'download-ranged.py') $url $file $hash --size 3295547872
if ($LASTEXITCODE) { throw 'Decision model download failed.' }
$linuxFile = '/mnt/' + $file.Substring(0, 1).ToLowerInvariant() + $file.Substring(2).Replace('\', '/')
& wsl.exe -d Hermit-vLLM -u root -- /root/.lmstudio/bin/lms import $linuxFile --user-repo hermit-live/d3-mini-artemis --symbolic-link --yes
if ($LASTEXITCODE) { throw 'Decision model import failed.' }
Write-Output 'Decision model verified.'
