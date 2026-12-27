[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$linuxRoot = '/mnt/' + $root.Substring(0, 1).ToLowerInvariant() + $root.Substring(2).Replace('\', '/')
$output = Join-Path $root '.tools/live-backends/image-edit-upstream.sse'
$oldPath = $env:PATH
$oldFixture = $env:HERMIT_IMAGE_EDIT_SSE
try
{
    & wsl.exe -d Hermit-vLLM -u root -- env HF_HUB_OFFLINE=1 VLLM_NO_USAGE_STATS=1 PYTHONNOUSERSITE=1 `
        /opt/hermit-omni/venv/bin/python "$linuxRoot/scripts/generate-live-image-edit-stream.py" `
        "$linuxRoot/.tools/live-backends/image-edit-upstream.sse"
    if ($LASTEXITCODE) { throw 'Upstream image edit serialization failed.' }
    $env:PATH = (Join-Path $root '.tools/msys64/ucrt64/bin') + ';' + (Join-Path $root '.tools/msys64/usr/bin') + ';' + $oldPath
    $env:HERMIT_IMAGE_EDIT_SSE = $output
    & node (Join-Path $root 'tools/test_sdk_image_edit_stream.cjs') `
        (Join-Path $root 'build-network/library-package-test/installed-consumer') `
        (Join-Path $root 'build-network/hermit_library.dll') (Join-Path $root 'library/validate.cjs')
    if ($LASTEXITCODE) { throw 'DLL image edit stream verification failed.' }
}
finally
{
    $env:PATH = $oldPath
    $env:HERMIT_IMAGE_EDIT_SSE = $oldFixture
}
