[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$directory = Join-Path $root '.tools/live-backends/llama-b13603'
$null = New-Item -ItemType Directory -Force -Path $directory
$release = Invoke-RestMethod 'https://api.github.com/repos/ggml-org/llama.cpp/releases/tags/b13603'
$asset = @($release.assets | Where-Object name -eq 'llama-b13603-bin-win-cpu-x64.zip')
$expected = 'e6fe60f28035115261acb700709151f354750a941258ba544184abfe185f8aee'
if ($asset.Count -ne 1) { throw 'Official release asset unavailable.' }
$archive = Join-Path $directory 'release.zip'
if (!(Test-Path -LiteralPath $archive) -or (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expected)
{
    Invoke-WebRequest $asset[0].url -Headers @{ Accept = 'application/octet-stream' } -OutFile $archive
}
if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expected) { throw 'Release digest mismatch.' }
Expand-Archive -LiteralPath $archive -DestinationPath (Join-Path $directory 'bin') -Force
if (!(Test-Path -LiteralPath (Join-Path $directory 'bin/llama-server.exe'))) { throw 'Server executable missing.' }
Write-Output 'llama.cpp b13603 ready; SHA-256 verified.'
