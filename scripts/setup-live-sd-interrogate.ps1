[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
$directory = Join-Path $runtime 'sd-interrogate'
& (Join-Path $PSScriptRoot 'prepare-live-models.ps1') -Group 'sd-interrogate'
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
