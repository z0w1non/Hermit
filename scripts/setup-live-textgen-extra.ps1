[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$python = Join-Path $runtime 'textgen-v4.9/textgen-4.9/app/portable_env/python.exe'
$target = Join-Path $runtime 'textgen-extra'
$cache = Join-Path $runtime 'uv-cache'
if (!(Test-Path -LiteralPath $python)) { throw 'Run setup-live-textgen.ps1 first.' }
if (!(Test-Path -LiteralPath (Join-Path $runtime 'models/transformers/bge-small-en-v1.5/model.safetensors')))
{ throw 'Run setup-live-vllm-pooling.ps1 first.' }
& uv pip install --python $python --target $target --cache-dir $cache --link-mode copy --index-url https://download.pytorch.org/whl/cpu --extra-index-url https://pypi.org/simple 'sentence-transformers==6.3.0' 'speechrecognition==3.18.0' 'openai-whisper==20250625' 'torch==2.16.0' 'peft==0.18.1' 'accelerate==1.12.0' 'psutil==7.2.2' 'soundfile==0.13.1'
if ($LASTEXITCODE) { throw 'TextGen extra dependency installation failed.' }
& (Join-Path $PSScriptRoot 'prepare-live-models.ps1') -Group 'textgen-extra'
Write-Output 'TextGen optional API dependencies ready.'
