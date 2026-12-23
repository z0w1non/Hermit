[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$directory = Join-Path $root '.tools/live-backends/stable-diffusion-webui'
$commit = '1937682a20f7f0442311a1ede68f9f0cb480163b'
$oldCache = $env:UV_CACHE_DIR
$oldPython = $env:UV_PYTHON_INSTALL_DIR
$oldIsolation = $env:PIP_NO_BUILD_ISOLATION
try
{
    $env:UV_CACHE_DIR = Join-Path $root '.tools/live-backends/uv-cache'
    $env:UV_PYTHON_INSTALL_DIR = Join-Path $root '.tools/live-backends/python'
    $pythonHome = Join-Path $root '.tools/live-backends/python/cpython-3.10-local/python.exe'
    if (!(Test-Path -LiteralPath $pythonHome))
    {
        & uv python install --no-bin 3.10
        if ($LASTEXITCODE -ne 0) { throw 'Project Python installation failed.' }
        $pythonHome = (& uv python find --managed-python 3.10).Trim()
        if ($LASTEXITCODE -ne 0) { throw 'Project Python not found.' }
    }
    $env:PIP_NO_BUILD_ISOLATION = '1'
    if (!(Test-Path -LiteralPath (Join-Path $directory '.git')))
    {
        & git clone --no-checkout https://github.com/AUTOMATIC1111/stable-diffusion-webui.git $directory
        if ($LASTEXITCODE -ne 0) { throw 'Stable Diffusion WebUI clone failed.' }
        & git -C $directory checkout --detach $commit
        if ($LASTEXITCODE -ne 0) { throw 'Stable Diffusion WebUI checkout failed.' }
    }
    $actual = (& git -C $directory rev-parse HEAD).Trim()
    if ($LASTEXITCODE -ne 0 -or $actual -ne $commit) { throw 'Unexpected Stable Diffusion WebUI revision.' }
$venv = Join-Path $directory '.venv'
    $python = Join-Path $venv 'Scripts/python.exe'
    if (!(Test-Path -LiteralPath $python))
    {
        & uv venv --python $pythonHome $venv
        if ($LASTEXITCODE -ne 0) { throw 'Virtual environment creation failed.' }
    }
    & uv pip install --python $python --index-url https://download.pytorch.org/whl/cpu 'torch==2.1.2+cpu' 'torchvision==0.16.2+cpu'
    if ($LASTEXITCODE -ne 0) { throw 'CPU PyTorch installation failed.' }
    & uv pip install --python $python 'setuptools==69.5.1' 'numpy==1.26.2' wheel
    if ($LASTEXITCODE -ne 0) { throw 'Build dependency installation failed.' }
    Push-Location $directory
    try
    {
        & $python launch.py --skip-torch-cuda-test --no-download-sd-model --exit --data-dir (Join-Path $directory 'data') --models-dir (Join-Path $directory 'models')
        if ($LASTEXITCODE -ne 0) { throw 'Stable Diffusion WebUI dependency preparation failed.' }
    }
    finally { Pop-Location }
    Write-Output 'Stable Diffusion WebUI CPU environment ready.'
}
finally
{
    $env:UV_CACHE_DIR = $oldCache
    $env:UV_PYTHON_INSTALL_DIR = $oldPython
    $env:PIP_NO_BUILD_ISOLATION = $oldIsolation
}
