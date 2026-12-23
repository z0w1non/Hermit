[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
$target = Join-Path $runtime 'models/video-depth-small/video_depth_anything_vits.pth'
$hash = '13379300b739e659f076a59d52e9801bd8d38c541a7e71f73bbca4dcfb013609'
if (!(Test-Path -LiteralPath $target))
{
    & $python (Join-Path $PSScriptRoot 'download-ranged.py') 'https://huggingface.co/depth-anything/Video-Depth-Anything-Small/resolve/256875362cff76724b920335dfb4b29dd611f66e/video_depth_anything_vits.pth' $target $hash
    if ($LASTEXITCODE -ne 0) { throw 'Video depth download failed.' }
}
if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ne $hash) { throw 'Video depth checksum mismatch.' }
$fixture = Join-Path $runtime 'fixtures/depth-input.mp4'
if (!(Test-Path -LiteralPath $fixture))
{
    $null = New-Item -ItemType Directory -Force -Path (Split-Path $fixture)
    & ffmpeg -hide_banner -loglevel error -f lavfi -i 'testsrc2=size=128x128:rate=8:duration=1' -c:v libx264 -pix_fmt yuv420p $fixture
    if ($LASTEXITCODE -ne 0) { throw 'Video fixture creation failed.' }
}
