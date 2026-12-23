[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$directory = Join-Path $root '.tools/live-backends/wsl-vllm'
$archive = Join-Path $directory 'llmster-linux.tar.gz'
$hash = 'db4f74999e214ee99db33e5898a1ebcfbd2491a0647c0145120cc9c239ef7e719c2cd6226038614e7acb5a81b74ec268eac48d3875c91830a117fcc64354756f8'
$model = Join-Path $root '.tools/live-backends/models/LLM/GGUF/Text/Gemma-4/Base/gemma-4-E4B-it-Q4_K_M.gguf'
if (!(Test-Path -LiteralPath $model -PathType Leaf)) { throw 'Run setup-live-models.ps1 first.' }
& wsl.exe -d Hermit-vLLM -u root -- /bin/true
if ($LASTEXITCODE) { throw 'Set up the dedicated WSL distribution first.' }
if (!(Test-Path -LiteralPath $archive))
{
    $python = Join-Path $root '.tools/live-backends/python/cpython-3.12-local/python.exe'
    & $python (Join-Path $PSScriptRoot 'download-ranged.py') 'https://llmster.lmstudio.ai/download/0.1.6-1-linux-x64.full+cuda12.tar.gz' $archive $hash --size 1396339812 --sha512
    if ($LASTEXITCODE) { throw 'llmster download failed.' }
}
if ((Get-FileHash -LiteralPath $archive -Algorithm SHA512).Hash -ne $hash) { throw 'llmster checksum mismatch.' }
$linuxArchive = '/mnt/' + $archive.Substring(0, 1).ToLowerInvariant() + $archive.Substring(2).Replace('\', '/')
$linuxModel = '/mnt/' + $model.Substring(0, 1).ToLowerInvariant() + $model.Substring(2).Replace('\', '/')
$linuxRoot = '/mnt/' + $root.Substring(0, 1).ToLowerInvariant() + $root.Substring(2).Replace('\', '/')
& wsl.exe -d Hermit-vLLM -u root -- bash "$linuxRoot/scripts/setup-live-llmster.sh" $linuxArchive $linuxModel
if ($LASTEXITCODE) { throw 'llmster setup failed.' }
Write-Output 'llmster 0.1.6-1 ready in dedicated WSL.'
