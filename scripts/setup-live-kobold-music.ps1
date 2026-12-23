[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
$revision = 'c2fca6cf7bea16f9c91841678b509123039e5f97'
$files = @(
    @{ Name = 'Ace-Qwen3-Embedding-0.6B-Q8_0.gguf'; Hash = '972f23255e46adfe744a0eb9a0039f3c63988f65753b0968d776e8b27168c321' },
    @{ Name = 'acestep-5Hz-lm-0.6B-BF16.gguf'; Hash = '8bc3e1de50fc91751ab893965c78c17589323bf4d2a9c1be2750ada7c7fabfaa' },
    @{ Name = 'acestep-v15-sftturbo50-Q8_0.gguf'; Hash = '3fab14cf0d8efa249edf49b6fd0392bac54f1a80514567a5ae4164853339ecb3' },
    @{ Name = 'ace-vae-BF16.gguf'; Hash = '0599862ac5d15cd308e1d2e368373aea6c02e25ebd1737ad4a4562a0901b0ef8' },
    @{ Name = 'yue2/sheetsage2-orig.gguf'; Hash = 'd858bfdf5ac7be16261ac6ee38754d6fca502149131b44a5262b4039fb72876e' }
)
foreach ($file in $files)
{
    $destination = Join-Path $runtime ('models/kobold-music/' + $file.Name)
    if (!(Test-Path -LiteralPath $destination))
    {
        $url = "https://huggingface.co/koboldcpp/music/resolve/$revision/$($file.Name)"
        & $python (Join-Path $PSScriptRoot 'download-ranged.py') $url $destination $file.Hash
        if ($LASTEXITCODE) { throw 'KoboldCpp music model download failed.' }
    }
    if ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -ne $file.Hash) { throw 'KoboldCpp music model checksum mismatch.' }
}
Write-Output 'KoboldCpp music models ready.'
