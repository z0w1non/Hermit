[CmdletBinding()]
param([string]$Source = $env:MODELS_DIRECTORY)
$ErrorActionPreference = 'Stop'
if (!$Source) { throw 'Specify Source or MODELS_DIRECTORY.' }
$sourceRoot = (Resolve-Path -LiteralPath $Source).Path
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$destination = Join-Path $root '.tools/live-backends/models/kobold-vision'
$names = @(
    'Gemma-4-E4B-Uncensored-HauhauCS-Aggressive-Q8_K_P.gguf',
    'mmproj-Gemma-4-E4B-Uncensored-HauhauCS-Aggressive-f16.gguf',
    'RealESRGAN_x4plus.safetensors'
)
foreach ($name in $names)
{
    $matches = @(Get-ChildItem -LiteralPath $sourceRoot -Recurse -File -Filter $name | Where-Object Name -eq $name)
    if ($matches.Count -ne 1) { throw 'Expected exactly one matching model file.' }
    $null = New-Item -ItemType Directory -Force -Path $destination
    $target = Join-Path $destination $name
    if (!(Test-Path -LiteralPath $target) -or (Get-Item -LiteralPath $target).Length -ne $matches[0].Length)
    {
        Copy-Item -LiteralPath $matches[0].FullName -Destination $target -Force
    }
    if ((Get-Item -LiteralPath $target).Length -ne $matches[0].Length) { throw 'Model copy incomplete.' }
}
Write-Output 'KoboldCpp vision and upscale model copies ready.'
