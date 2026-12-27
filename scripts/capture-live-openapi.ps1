[CmdletBinding()]
param([Parameter(Mandatory)][string]$Backend, [Parameter(Mandatory)][int]$Port)
$ErrorActionPreference = 'Stop'
if ($Backend -notmatch '^[a-z0-9-]+$' -or $Port -lt 1 -or $Port -gt 65535) { throw 'Invalid capture target.' }
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$directory = Join-Path $runtime 'openapi'
$schema = Invoke-RestMethod "http://127.0.0.1:$Port/openapi.json" -TimeoutSec 15
if (!$schema.paths) { throw 'OpenAPI paths missing.' }
$null = New-Item -ItemType Directory -Force -Path $directory
$capture = Join-Path $directory "$Backend.json"
$schema | ConvertTo-Json -Depth 100 -Compress | Set-Content -LiteralPath $capture -Encoding utf8NoBOM
$python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
& $python (Join-Path $PSScriptRoot 'check-openapi-inventory.py') $capture (Join-Path $root 'docs/BACKEND_WEB_API_COVERAGE.md') --vllm-sdk-contract (Join-Path $root 'library/contracts/vllm.json') --textgen-sdk-contract (Join-Path $root 'library/contracts/text-generation-webui.json') --sd-sdk-contract (Join-Path $root 'library/contracts/stable-diffusion-webui.json') --style-sdk-contract (Join-Path $root 'library/contracts/style-bert-vits2.json')
if ($LASTEXITCODE -ne 0) { throw 'Captured OpenAPI contains routes missing from the inventory.' }
& $python (Join-Path $PSScriptRoot 'check-api-test-references.py')
if ($LASTEXITCODE -ne 0) { throw 'Backend inventory references missing tests.' }
