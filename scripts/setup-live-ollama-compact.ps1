[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
& $python (Join-Path $PSScriptRoot 'import-live-ollama-compact.py')
if ($LASTEXITCODE) { throw 'Ollama compact model preparation failed.' }
