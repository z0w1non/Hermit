[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$linux = '/mnt/' + $root.Substring(0, 1).ToLowerInvariant() + $root.Substring(2).Replace('\', '/')
& wsl.exe -d Hermit-vLLM -u root -- /opt/hermit-omni/venv/bin/python "$linux/scripts/create-live-tiny-wan.py" "$linux/.tools/live-backends/models/transformers/tiny-wan-fixture"
if ($LASTEXITCODE) { throw 'Tiny Wan fixture generation failed.' }
