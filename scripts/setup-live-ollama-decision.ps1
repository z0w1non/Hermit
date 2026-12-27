[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
& (Join-Path $PSScriptRoot 'prepare-live-models.ps1') -Group 'ollama-decision'
