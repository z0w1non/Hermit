[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$directory = Join-Path $runtime 'style-bert-vits2'
$commit = '66de777e06392c0f313600be03c43ef96658b244'
$oldCache = $env:UV_CACHE_DIR
try
{
    $env:UV_CACHE_DIR = Join-Path $runtime 'uv-cache'
    if (!(Test-Path -LiteralPath (Join-Path $directory '.git')))
    {
        & git clone https://github.com/litagin02/Style-Bert-VITS2.git $directory
        if ($LASTEXITCODE) { throw 'Clone failed.' }
        & git -C $directory checkout --detach $commit
        if ($LASTEXITCODE) { throw 'Checkout failed.' }
    }
    if ((& git -C $directory rev-parse HEAD).Trim() -ne $commit) { throw 'Unexpected revision.' }
    $venv = Join-Path $directory '.venv'
    $python = Join-Path $venv 'Scripts/python.exe'
    if (!(Test-Path -LiteralPath $python))
    {
        & uv venv --python (Join-Path $runtime 'python/cpython-3.10-local/python.exe') $venv
        if ($LASTEXITCODE) { throw 'Virtual environment creation failed.' }
    }
    & uv pip install --python $python --no-deps -e $directory
    if ($LASTEXITCODE) { throw 'Package installation failed.' }
    & uv pip install --python $python --index-url https://pypi.org/simple --extra-index-url https://download.pytorch.org/whl/cpu --index-strategy unsafe-best-match 'torch==2.1.2+cpu' cmudict cn2an g2p_en jieba loguru 'nltk<=3.8.1' num2words numba 'numpy<2' onnxruntime 'pydantic>=2' pyopenjtalk-dict pypinyin pyworld-prebuilt safetensors 'transformers==4.44.2' 'fastapi<0.116' uvicorn GPUtil psutil scipy pyyaml sentencepiece protobuf librosa soundfile accelerate
    if ($LASTEXITCODE) { throw 'Dependency installation failed.' }
    & (Join-Path $PSScriptRoot 'prepare-live-models.ps1') -Group 'style-bert'
    Write-Output 'Style-Bert-VITS2 CPU environment ready.'
}
finally { $env:UV_CACHE_DIR = $oldCache }
