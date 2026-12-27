[CmdletBinding()]
param([string]$Model = 'qwen3:0.6b')
$ErrorActionPreference = 'Stop'
& (Join-Path $PSScriptRoot 'prepare-live-models.ps1') -OllamaModel $Model
