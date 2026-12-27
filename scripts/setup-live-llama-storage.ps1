[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$directory = Join-Path $root '.tools/live-backends/llama-b13735'
$archive = Join-Path $directory 'release.zip'
$expected = '00c6c040dd4937e81dd1a0c9960a2e7c26d6b72eb80c0c69d4c42e1f679c21fc'
$null = New-Item -ItemType Directory -Force -Path $directory
if (!(Test-Path -LiteralPath $archive) -or (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expected)
{
    $release = Invoke-RestMethod 'https://api.github.com/repos/ggml-org/llama.cpp/releases/tags/b13735'
    $asset = @($release.assets | Where-Object name -eq 'llama-b13735-bin-win-cpu-x64.zip')
    if ($asset.Count -ne 1) { throw 'Official release asset unavailable.' }
    Invoke-WebRequest -Uri $asset[0].browser_download_url -OutFile $archive
}
if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expected) { throw 'Release digest mismatch.' }
if (!(Test-Path -LiteralPath (Join-Path $directory 'bin/llama-server.exe')))
{
    Expand-Archive -LiteralPath $archive -DestinationPath (Join-Path $directory 'bin')
}
Write-Output 'llama.cpp b13735 ready; SHA-256 verified.'
