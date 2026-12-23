[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
$directory = Join-Path $runtime 'models/da3-small'
$revision = 'e08cab65ca0ec38e7826075418411ab90cab4da3'
$base = "https://huggingface.co/depth-anything/DA3-SMALL/resolve/$revision"
$null = New-Item -ItemType Directory -Force -Path $directory
$config = Join-Path $directory 'config.json'
if (!(Test-Path -LiteralPath $config)) { Invoke-WebRequest "$base/config.json" -OutFile $config }
& $python -c "import hashlib,pathlib,sys; b=pathlib.Path(sys.argv[1]).read_bytes(); sys.exit(hashlib.sha1(b'blob '+str(len(b)).encode()+bytes([0])+b).hexdigest() != 'd2fb247e43e97657fa2b8c7613848f567e8ee556')" $config
if ($LASTEXITCODE) { throw 'DA3 configuration checksum mismatch.' }
$weights = Join-Path $directory 'model.safetensors'
$hash = '364492e38a3a06d221ac75da7f6621ada3f2361cd24fde11ba79091e9f40efcf'
if (!(Test-Path -LiteralPath $weights))
{
    & $python (Join-Path $PSScriptRoot 'download-ranged.py') "$base/model.safetensors" $weights $hash
    if ($LASTEXITCODE) { throw 'DA3 download failed.' }
}
if ((Get-FileHash -LiteralPath $weights -Algorithm SHA256).Hash -ne $hash) { throw 'DA3 checksum mismatch.' }
& (Join-Path $PSScriptRoot 'setup-live-vllm-depth.ps1')
