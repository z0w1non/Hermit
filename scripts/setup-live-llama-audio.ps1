[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
$revision = 'b98bf4381df3b400b929dcaff0dc83b6dafe221b'
$files = @(
    @{ Name = 'Qwen3-ASR-0.6B-Q8_0.gguf'; Hash = '05c9e10cecb37f6fc0cac0e786195dba82f12c15021f0b8a09473dbf3b6f090d' },
    @{ Name = 'mmproj-Qwen3-ASR-0.6B-Q8_0.gguf'; Hash = '3b5e371a03e7d14bc1b5a66f38ff3c5eec3a99b3f96deb72b3814da9adafb16d' }
)
foreach ($file in $files)
{
    $destination = Join-Path $runtime ('models/llama-audio/' + $file.Name)
    if (!(Test-Path -LiteralPath $destination))
    {
        $url = "https://huggingface.co/ggml-org/Qwen3-ASR-0.6B-GGUF/resolve/$revision/$($file.Name)"
        & $python (Join-Path $PSScriptRoot 'download-ranged.py') $url $destination $file.Hash
        if ($LASTEXITCODE) { throw 'llama.cpp audio download failed.' }
    }
    if ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -ne $file.Hash) { throw 'llama.cpp audio checksum mismatch.' }
}
Write-Output 'llama.cpp audio models ready.'
