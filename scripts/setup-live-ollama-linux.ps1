[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$archive = Join-Path $runtime 'ollama-linux-v0.40.24.tar.zst'
$hash = '0c19ca9dd31b1c942442ddbe2eb901a9961ee55d127e3d0828f34cb4beef2245'
$python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
if (!(Test-Path -LiteralPath $archive))
{
    & $python (Join-Path $PSScriptRoot 'download-ranged.py') 'https://github.com/ollama/ollama/releases/download/v0.40.24/ollama-linux-amd64.tar.zst' $archive $hash --size 1727167319
    if ($LASTEXITCODE) { throw 'Ollama download failed.' }
}
if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $hash) { throw 'Ollama checksum mismatch.' }
$linux = '/mnt/' + $root.Substring(0, 1).ToLowerInvariant() + $root.Substring(2).Replace('\', '/')
& wsl.exe -d Hermit-vLLM -u root -- /opt/hermit-venv/bin/python -m pip install --no-deps --target "$linux/.tools/live-backends/python-linux-packages" zstandard==0.25.0
if ($LASTEXITCODE) { throw 'zstandard installation failed.' }
& wsl.exe -d Hermit-vLLM -u root -- env "PYTHONPATH=$linux/.tools/live-backends/python-linux-packages" /opt/hermit-venv/bin/python "$linux/scripts/extract-live-ollama-linux.py" "$linux/.tools/live-backends/ollama-linux-v0.40.24.tar.zst" "$linux/.tools/live-backends/ollama-linux-v0.40.24"
if ($LASTEXITCODE) { throw 'Ollama extraction failed.' }
