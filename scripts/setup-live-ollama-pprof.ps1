[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$archive = Join-Path $runtime 'ollama-v0.40.14.zip'
$destination = Join-Path $runtime 'ollama-v0.40.14'
$hash = '65d68cade6cf6375f398b518224f8c8a15e062387f38cf477abfc848de7e7e29'
if (!(Test-Path -LiteralPath $archive))
{
    & (Join-Path $runtime 'python/cpython-3.12-local/python.exe') (Join-Path $PSScriptRoot 'download-ranged.py') 'https://github.com/ollama/ollama/releases/download/v0.40.14/ollama-windows-amd64.zip' $archive $hash --size 1601954968
    if ($LASTEXITCODE) { throw 'Ollama download failed.' }
}
if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $hash) { throw 'Ollama checksum mismatch.' }
if (!(Test-Path -LiteralPath (Join-Path $destination 'ollama.exe')))
{
    Expand-Archive -LiteralPath $archive -DestinationPath $destination
}
