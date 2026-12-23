[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$linux = '/mnt/' + $root.Substring(0, 1).ToLowerInvariant() + $root.Substring(2).Replace('\', '/')
$target = '/opt/hermit-live-profiles/omni-035-rc1'
$uv = '/opt/hermit-omni/bootstrap/bin/uv'
$python = '/opt/hermit-venv/bin/python'
# Keep the release candidate and its dependencies separate from existing environments.
$packages = @('vllm-omni==0.35.0rc1', 'aenum==3.1.16', 'omegaconf==2.4.0', 'antlr4-python3-runtime==4.9.3',
    'diffusers==0.42.1', 'cache-dit==1.5.0', 'torchsde==0.2.6', 'openai-whisper==20250625',
    'imageio==2.39.0', 'x-transformers==2.35.18', 'prettytable==3.19.0', 'janus==2.1.1',
    'msgpack==1.2.4', 'gguf==0.19.0', 's3tokenizer==0.3.0', 'trampoline==0.1.2')
& wsl.exe -d Hermit-vLLM -u root -- $uv pip install --python $python --target $target --no-deps @packages
if ($LASTEXITCODE) { throw 'Isolated Omni release candidate installation failed.' }
& wsl.exe -d Hermit-vLLM -u root -- env "PYTHONPATH=$target" $python "$linux/scripts/check-live-omni-dependencies.py"
if ($LASTEXITCODE) { throw 'Omni dependency inspection failed.' }
