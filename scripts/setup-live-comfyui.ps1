[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$directory = Join-Path $root '.tools/live-backends/comfyui'
$commit = 'dd235f0d0f3b43079258702d99e97f6ceba9f1d9'
$oldCache = $env:UV_CACHE_DIR
$oldPython = $env:UV_PYTHON_INSTALL_DIR
try
{
    $env:UV_CACHE_DIR = Join-Path $root '.tools/live-backends/uv-cache'
    $env:UV_PYTHON_INSTALL_DIR = Join-Path $root '.tools/live-backends/python'
    $pythonHome = Join-Path $root '.tools/live-backends/python/cpython-3.12-local/python.exe'
    if (!(Test-Path -LiteralPath $pythonHome))
    {
        & uv python install --no-bin 3.12
        if ($LASTEXITCODE -ne 0) { throw 'Project Python installation failed.' }
        $pythonHome = (& uv python find --managed-python 3.12).Trim()
        if ($LASTEXITCODE -ne 0) { throw 'Project Python not found.' }
    }
    if (!(Test-Path -LiteralPath (Join-Path $directory '.git')))
    {
        & git clone --no-checkout https://github.com/Comfy-Org/ComfyUI.git $directory
        if ($LASTEXITCODE -ne 0) { throw 'ComfyUI clone failed.' }
        & git -C $directory checkout --detach $commit
        if ($LASTEXITCODE -ne 0) { throw 'ComfyUI checkout failed.' }
    }
    $actual = (& git -C $directory rev-parse HEAD).Trim()
    if ($LASTEXITCODE -ne 0 -or $actual -ne $commit) { throw 'Unexpected ComfyUI revision.' }
    $venv = Join-Path $directory '.venv'
    $python = Join-Path $venv 'Scripts/python.exe'
    if (!(Test-Path -LiteralPath $python))
    {
        & uv venv --python $pythonHome $venv
        if ($LASTEXITCODE -ne 0) { throw 'Virtual environment creation failed.' }
    }
    & uv pip install --python $python --index-url https://download.pytorch.org/whl/cpu 'torch==2.16.0+cpu' 'torchvision==0.29.2+cpu' 'torchaudio==2.11.1+cpu'
    if ($LASTEXITCODE -ne 0) { throw 'CPU PyTorch installation failed.' }
    & uv pip install --python $python -r (Join-Path $directory 'requirements.txt')
    if ($LASTEXITCODE -ne 0) { throw 'ComfyUI dependency installation failed.' }
    Write-Output 'ComfyUI CPU environment ready.'
}
finally
{
    $env:UV_CACHE_DIR = $oldCache
    $env:UV_PYTHON_INSTALL_DIR = $oldPython
}
