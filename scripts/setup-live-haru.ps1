[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
& (Join-Path $PSScriptRoot 'prepare-live-models.ps1') -Group 'haru'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$linuxRoot = '/mnt/' + $root.Substring(0, 1).ToLowerInvariant() + $root.Substring(2).Replace('\', '/')
& wsl.exe -d Hermit-vLLM -u root -- /opt/hermit-omni/venv/bin/python "$linuxRoot/scripts/patch-live-haru-omni.py"
if ($LASTEXITCODE) { throw 'Haru validation hook setup failed.' }
