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
$whisper = Join-Path $runtime 'textgen-cache/whisper/tiny.pt'
$hash = '65147644a518d12f04e32d6f3b26facc3f8dd46e5390956a9424a650c0ce22b9'
if (!(Test-Path -LiteralPath $whisper) -or (Get-FileHash -LiteralPath $whisper -Algorithm SHA256).Hash -ne $hash)
{
    $url = "https://openaipublic.azureedge.net/main/whisper/models/$hash/tiny.pt"
    & (Join-Path $runtime 'python/cpython-3.12-local/python.exe') (Join-Path $PSScriptRoot 'download-ranged.py') $url $whisper $hash
    if ($LASTEXITCODE) { throw 'Whisper model download failed.' }
}
Write-Output 'TextGen optional API dependencies ready.'
