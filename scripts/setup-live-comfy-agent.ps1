[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$python = Join-Path $runtime 'comfyui/.venv/Scripts/python.exe'
$target = Join-Path $runtime 'comfy-agent-packages'
if (!(Test-Path -LiteralPath $python)) { throw 'Run setup-live-comfyui.ps1 first.' }
$oldCache = $env:UV_CACHE_DIR
try
{
    $env:UV_CACHE_DIR = Join-Path $runtime 'uv-cache'
    & uv pip install --python $python --target $target 'comfy-agent[go-nonfree]==0.2.3'
    if ($LASTEXITCODE -ne 0) { throw 'Comfy agent installation failed.' }
}
finally { $env:UV_CACHE_DIR = $oldCache }
