[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$target = Join-Path $root '.tools/live-backends/mcp-everything'
New-Item -ItemType Directory -Path $target -Force | Out-Null
& npm.cmd install --prefix $target --ignore-scripts --no-audit --no-fund --save-exact '@modelcontextprotocol/server-everything@1.0.0'
if ($LASTEXITCODE) { throw 'MCP package installation failed.' }
