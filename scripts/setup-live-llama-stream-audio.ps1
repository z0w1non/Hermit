[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
$artifacts = @(
    @{ Repo = 'LiquidAI/LFM3-Audio-2B-GGUF'; Revision = '16545e15b5d3a32fb419bc7a35a5874eff7ff830'; Folder = 'llama-stream-audio'; Name = 'LFM3-Audio-2B-Q4_0.gguf'; Hash = '112e4acb79be79dcd8df5749495614817e51c064cd9ca576aead02b64b2b7584' },
    @{ Repo = 'LiquidAI/LFM3-Audio-2B-GGUF'; Revision = '16545e15b5d3a32fb419bc7a35a5874eff7ff830'; Folder = 'llama-stream-audio'; Name = 'LFM3-Audio-2B-Q4_K_M.gguf'; Hash = '9a773289bd321ed879cd3a76545f6aca506e403851a45fb315420aee45625be2' },
    @{ Repo = 'LiquidAI/LFM3-Audio-2B-GGUF'; Revision = '16545e15b5d3a32fb419bc7a35a5874eff7ff830'; Folder = 'llama-stream-audio'; Name = 'mmproj-LFM3-Audio-2B-Q4_0.gguf'; Hash = 'd869f00a6b761c437d7c6dd1aeb46c394625fd4458df90d7585f1a070775d595' },
    @{ Repo = 'ggml-org/Kokoro-82M-GGUF'; Revision = 'ed4a98eab16351c7d803ff011e88267a5b036666'; Folder = 'llama-tts'; Name = 'Kokoro-82M-F32.gguf'; Hash = 'be19298184f1a2577eb20e4689f1e2b315cbf474c39e113f192991fef3c85c6e' },
    @{ Repo = 'ggml-org/Kokoro-82M-GGUF'; Revision = 'ed4a98eab16351c7d803ff011e88267a5b036666'; Folder = 'llama-tts'; Name = 'mmproj-Kokoro-82M-F16.gguf'; Hash = '071d20f53b7c5d64b08a24bff5dfb77c2ea0df843a7c6c2356998a735ec6929d' }
)
foreach ($artifact in $artifacts)
{
    $destination = Join-Path $runtime ('models/' + $artifact.Folder + '/' + $artifact.Name)
    if (!(Test-Path -LiteralPath $destination))
    {
        $url = "https://huggingface.co/$($artifact.Repo)/resolve/$($artifact.Revision)/$($artifact.Name)"
        & $python (Join-Path $PSScriptRoot 'download-ranged.py') $url $destination $artifact.Hash
        if ($LASTEXITCODE) { throw 'llama.cpp audio download failed.' }
    }
    if ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -ne $artifact.Hash) { throw 'llama.cpp audio checksum mismatch.' }
}
Write-Output 'llama.cpp streaming and synthesis models ready.'
