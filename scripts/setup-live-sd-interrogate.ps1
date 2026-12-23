[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
$directory = Join-Path $runtime 'sd-interrogate'
$models = @(
    @{ File = 'CLIP/ViT-L-14.pt'; Url = 'https://openaipublic.azureedge.net/clip/models/b8cca3fd41ae0c99ba7e8951adf17d267cdb84cd88be6f7c2e0eca1737a03836/ViT-L-14.pt'; Hash = 'b8cca3fd41ae0c99ba7e8951adf17d267cdb84cd88be6f7c2e0eca1737a03836' }
)
foreach ($model in $models)
{
    $file = Join-Path $directory $model.File
    if (!(Test-Path -LiteralPath $file) -or (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $model.Hash)
    {
        & $python (Join-Path $PSScriptRoot 'download-ranged.py') $model.Url $file $model.Hash
        if ($LASTEXITCODE) { throw 'CLIP download failed.' }
    }
}
$blip = Join-Path $directory 'BLIP/model_base_caption_capfilt_large.pth'
$null = New-Item -ItemType Directory -Force -Path (Split-Path $blip)
$blipHash = '96ac8749bd0a568c274ebe302b3a3748ab9be614c737f3d8c529697139174086'
if (!(Test-Path -LiteralPath $blip) -or (Get-FileHash -LiteralPath $blip -Algorithm SHA256).Hash -ne $blipHash)
{
    & $python (Join-Path $PSScriptRoot 'download-ranged.py') 'https://storage.googleapis.com/sfr-vision-language-research/BLIP/models/model_base_caption_capfilt_large.pth' $blip $blipHash
    if ($LASTEXITCODE) { throw 'BLIP download failed.' }
}
$categories = @{
    artists = '01e4b30f6d7cfdb62f4582c5bec658e02d79bf9c19052949ce3336d6eff4d395'
    flavors = 'c99d83a7a435157339f3b60a34794c524de37159a9b72f3a2034df8245c4a2f1'
    mediums = '91f26b9d0d7d93f8e30139a94f895ba5a97744033ec0b174539f3a88bc49cd2c'
    movements = '16d60ecb48901885e877ca9243b3c32bc84a2477c4d3f0a1cf6d66086ce47483'
}
foreach ($name in $categories.Keys)
{
    $file = Join-Path $directory "categories/$name.txt"
    if (!(Test-Path -LiteralPath $file) -or (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $categories[$name])
    {
        $null = New-Item -ItemType Directory -Force -Path (Split-Path $file)
        Invoke-WebRequest "https://raw.githubusercontent.com/pharmapsychotic/clip-interrogator/main/clip_interrogator/data/$name.txt" -OutFile $file
        if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $categories[$name]) { throw 'Category checksum mismatch.' }
    }
}
Write-Output 'Interrogation models ready.'
