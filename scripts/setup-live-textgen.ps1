[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$directory = Join-Path $root '.tools/live-backends/textgen-v4.9'
$python = Join-Path $root '.tools/live-backends/python/cpython-3.12-local/python.exe'
$archive = Join-Path $directory 'portable.zip'
$hash = '736da6403d4d54f6ee4836b1789c6c2e35f7ceef840d341c921643f262f3dcdc'
if (!(Test-Path -LiteralPath $archive) -or (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $hash)
{
    & $python (Join-Path $PSScriptRoot 'download-ranged.py') 'https://github.com/oobabooga/textgen/releases/download/v4.9/textgen-portable-4.9-windows-cpu.zip' $archive $hash
    if ($LASTEXITCODE) { throw 'TextGen download failed.' }
}
Expand-Archive -LiteralPath $archive -DestinationPath $directory -Force
Write-Output 'TextGen v4.9 portable ready.'
