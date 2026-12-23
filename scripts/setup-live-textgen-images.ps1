[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$python = Join-Path $runtime 'textgen-v4.9/textgen-4.9/app/portable_env/python.exe'
if (!(Test-Path -LiteralPath $python)) { throw 'Run setup-live-textgen.ps1 first.' }
& uv pip install --python $python --target (Join-Path $runtime 'textgen-image-extra') --cache-dir (Join-Path $runtime 'uv-cache') --link-mode copy --no-deps --index-url https://pypi.org/simple 'diffusers==0.38.0'
if ($LASTEXITCODE) { throw 'TextGen image dependency installation failed.' }
Write-Output 'TextGen image dependency ready.'
