[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
& (Join-Path $PSScriptRoot 'prepare-live-models.ps1') -Group 'lm-studio-decision'
$directory = Join-Path $runtime 'models/transformers'
$file = Join-Path $directory 'd3-mini-Artemis-Q5_K_S.gguf'
$linuxFile = '/mnt/' + $file.Substring(0, 1).ToLowerInvariant() + $file.Substring(2).Replace('\', '/')
& wsl.exe -d Hermit-vLLM -u root -- /root/.lmstudio/bin/lms import $linuxFile --user-repo hermit-live/d3-mini-artemis --symbolic-link --yes
if ($LASTEXITCODE) { throw 'Decision model import failed.' }
Write-Output 'Decision model verified.'
