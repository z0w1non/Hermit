[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
& (Join-Path $PSScriptRoot 'prepare-live-models.ps1') -Group 'da3'
& (Join-Path $PSScriptRoot 'setup-live-vllm-depth.ps1')
