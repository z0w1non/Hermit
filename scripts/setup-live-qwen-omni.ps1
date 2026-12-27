[CmdletBinding()]
param([switch]$ConfigOnly)
$ErrorActionPreference = 'Stop'
& (Join-Path $PSScriptRoot 'prepare-live-models.ps1') -Group 'qwen-omni' -ConfigOnly:$ConfigOnly
