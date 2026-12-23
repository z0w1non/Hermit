[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$archive = Join-Path $runtime 'ollama-v0.40.24.zip'
$destination = Join-Path $runtime 'ollama-v0.40.24'
$hash = 'facd06d85ff7375a14e8f32a0b32295357a8325500090b7768ab3d3b05dbda7d'
if (!(Test-Path -LiteralPath $archive))
{
    Invoke-WebRequest 'https://github.com/ollama/ollama/releases/download/v0.40.24/ollama-windows-amd64.zip' -OutFile $archive
}
if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $hash) { throw 'Ollama archive checksum mismatch.' }
if (!(Test-Path -LiteralPath (Join-Path $destination 'ollama.exe')))
{
    Expand-Archive -LiteralPath $archive -DestinationPath $destination
}
