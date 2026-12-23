[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
$directory = Join-Path $runtime 'models/transformers/haru-4b'
$null = New-Item -ItemType Directory -Force -Path $directory
$base = 'https://huggingface.co/higurashi-ai/Haru-4B/resolve/8d6e83bcd3701a76fc27a764965665da1df7da78'
foreach ($file in @('config.json', 'tokenizer_config.json'))
{
    $target = Join-Path $directory $file
    if (!(Test-Path -LiteralPath $target)) { Invoke-WebRequest "$base/$file" -OutFile $target }
}

foreach ($entry in @(
    @{ File = 'tokenizer.json'; Hash = '06b9509352d2af50381ab2247e083b80d32d5c0aba91c272ca9ff729b6a0e523' },
    @{ File = 'model.safetensors'; Hash = 'ad2c3534ef6bd88525e22e5da3ac4fb739368406bf3b1c852cbafbade647c0fa' }
))
{
    $target = Join-Path $directory $entry.File
    if (!(Test-Path -LiteralPath $target) -or (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ne $entry.Hash)
    {
        & $python (Join-Path $PSScriptRoot 'download-ranged.py') "$base/$($entry.File)" $target $entry.Hash
        if ($LASTEXITCODE) { throw 'Haru model download failed.' }
    }
}

# Keep the model on the dedicated WSL filesystem for efficient loading.
$linuxDirectory = '/opt/hermit-live-profiles/haru-4b'
$linuxSource = '/mnt/' + $directory.Substring(0, 1).ToLowerInvariant() + $directory.Substring(2).Replace('\', '/')
& wsl.exe -d Hermit-vLLM -u root -- mkdir -p $linuxDirectory
if ($LASTEXITCODE) { throw 'Haru WSL directory creation failed.' }
foreach ($file in @('config.json', 'tokenizer_config.json', 'tokenizer.json', 'model.safetensors'))
{
    & wsl.exe -d Hermit-vLLM -u root -- cp -u -- "$linuxSource/$file" "$linuxDirectory/$file"
    if ($LASTEXITCODE) { throw 'Haru WSL model copy failed.' }
}
$linuxRoot = '/mnt/' + $root.Substring(0, 1).ToLowerInvariant() + $root.Substring(2).Replace('\', '/')
& wsl.exe -d Hermit-vLLM -u root -- /opt/hermit-omni/venv/bin/python "$linuxRoot/scripts/patch-live-haru-omni.py"
if ($LASTEXITCODE) { throw 'Haru validation hook setup failed.' }
