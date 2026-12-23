[CmdletBinding()]
param([ValidateSet('all', 'wan', 'audio', 'segment', 'edit')][string]$Task = 'all')
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$linux = '/mnt/' + $root.Substring(0, 1).ToLowerInvariant() + $root.Substring(2).Replace('\', '/')
$models = "$linux/.tools/live-backends/models/transformers"
$python = '/opt/hermit-omni/venv/bin/python'
if ($Task -in @('all', 'wan'))
{
    & wsl.exe -d Hermit-vLLM -u root -- $python "$linux/scripts/create-live-tiny-wan.py" "$models/tiny-wan-fixture"
    if ($LASTEXITCODE) { throw 'Wan fixture generation failed.' }
}
if ($Task -in @('all', 'audio'))
{
    if (!(Test-Path -LiteralPath (Join-Path $root '.tools/live-backends/models/transformers/tiny-wan-tokenizer/tokenizer.json')))
    {
        & wsl.exe -d Hermit-vLLM -u root -- $python "$linux/scripts/create-live-tiny-wan.py" "$models/tiny-wan-fixture"
        if ($LASTEXITCODE) { throw 'Wan tokenizer fixture generation failed.' }
    }
    & wsl.exe -d Hermit-vLLM -u root -- $python "$linux/scripts/create-live-tiny-audio.py" "$models/tiny-audio-fixture" "$models/tiny-wan-tokenizer"
    if ($LASTEXITCODE) { throw 'Audio fixture generation failed.' }
}
if ($Task -in @('all', 'segment'))
{
    & wsl.exe -d Hermit-vLLM -u root -- $python "$linux/scripts/create-live-tiny-sam3.py" "$models/tiny-sam3-fixture" "$linux/.tools/live-backends/models/omni-sdxl-converted/tokenizer"
    if ($LASTEXITCODE) { throw 'SAM3 fixture generation failed.' }
    & wsl.exe -d Hermit-vLLM -u root -- $python "$linux/scripts/create-live-tiny-sam3.py" "$models/tiny-sam3-legacy-fixture" "$linux/.tools/live-backends/models/omni-sdxl-converted/tokenizer" legacy
    if ($LASTEXITCODE) { throw 'Legacy SAM3 fixture generation failed.' }
}
if ($Task -in @('all', 'edit'))
{
    & wsl.exe -d Hermit-vLLM -u root -- $python "$linux/scripts/create-live-tiny-image-edit.py" "$models/tiny-image-edit-fixture" "$models/qwen2_5_0_5b_instruct"
    if ($LASTEXITCODE) { throw 'Image edit fixture generation failed.' }
}
