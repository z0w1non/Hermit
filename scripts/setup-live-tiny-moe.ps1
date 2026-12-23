[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$linux = '/mnt/' + $root.Substring(0, 1).ToLowerInvariant() + $root.Substring(2).Replace('\', '/')
$models = "$linux/.tools/live-backends/models/transformers"
& wsl.exe -d Hermit-vLLM -u root -- /opt/hermit-venv/bin/python "$linux/scripts/create-live-tiny-moe.py" "$models/qwen2_5_0_5b_instruct" "$models/tiny-moe-fixture"
if ($LASTEXITCODE) { throw 'Tiny MoE fixture generation failed.' }
