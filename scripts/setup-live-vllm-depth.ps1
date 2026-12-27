[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
& (Join-Path $PSScriptRoot 'prepare-live-models.ps1') -Group 'vllm-depth'
$runtime = Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..')).Path '.tools/live-backends'
$fixture = Join-Path $runtime 'fixtures/depth-input.mp4'
if (!(Test-Path -LiteralPath $fixture))
{
    $null = New-Item -ItemType Directory -Force -Path (Split-Path $fixture)
    & ffmpeg -hide_banner -loglevel error -f lavfi -i 'testsrc2=size=128x128:rate=8:duration=1' -c:v libx264 -pix_fmt yuv420p $fixture
    if ($LASTEXITCODE -ne 0) { throw 'Video fixture creation failed.' }
}
