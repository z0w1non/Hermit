[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$destination = Join-Path $root '.tools/live-backends/ollama'
$source = Split-Path (Get-Command ollama -ErrorAction Stop).Source
if (!(Test-Path -LiteralPath (Join-Path $source 'lib') -PathType Container)) { throw 'Ollama runtime directory missing.' }
$null = New-Item -ItemType Directory -Force -Path $destination
Copy-Item -LiteralPath (Join-Path $source 'ollama.exe') -Destination $destination -Force
Copy-Item -LiteralPath (Join-Path $source 'lib') -Destination $destination -Recurse -Force
Write-Output 'Project-local Ollama runtime copied.'
