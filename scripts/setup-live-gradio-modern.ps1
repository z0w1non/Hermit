[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$venv = Join-Path $runtime 'gradio-modern-venv'
$oldCache = $env:UV_CACHE_DIR
try
{
    $env:UV_CACHE_DIR = Join-Path $runtime 'uv-cache'
    if (!(Test-Path -LiteralPath (Join-Path $venv 'Scripts/python.exe')))
    {
        & uv venv --python (Join-Path $runtime 'python/cpython-3.12-local/python.exe') $venv
        if ($LASTEXITCODE -ne 0) { throw 'Gradio environment creation failed.' }
    }
    & uv pip install --python (Join-Path $venv 'Scripts/python.exe') 'gradio==5.49.1'
    if ($LASTEXITCODE -ne 0) { throw 'Gradio installation failed.' }
}
finally { $env:UV_CACHE_DIR = $oldCache }
