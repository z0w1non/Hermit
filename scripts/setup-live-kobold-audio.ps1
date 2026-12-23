[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
$files = @(
    @{ Name = 'whisper-tiny.en-q5_1.bin'; Url = 'https://huggingface.co/koboldcpp/whisper/resolve/b1c7420e5e1d0789d29c4ce81bbf9fb56a7a2e98/whisper-tiny.en-q5_1.bin'; Hash = 'c77c5766f1cef09b6b7d47f21b546cbddd4157886b3b5d6d4f709e91e66c7c2b' },
    @{ Name = 'Kokoro_no_espeak_Q4.gguf'; Url = 'https://huggingface.co/koboldcpp/tts/resolve/1e11c4d9ae4df7c648287344e65c2b9e6f9e6ba1/Kokoro_no_espeak_Q4.gguf'; Hash = '70c1c2afa5f2ca60008b180ac942ddaab011371372745e6f45265da3d2a7a852' }
)
foreach ($file in $files)
{
    $destination = Join-Path $runtime ('models/kobold-audio/' + $file.Name)
    if (!(Test-Path -LiteralPath $destination))
    {
        & $python (Join-Path $PSScriptRoot 'download-ranged.py') $file.Url $destination $file.Hash
        if ($LASTEXITCODE) { throw 'KoboldCpp audio download failed.' }
    }
    if ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -ne $file.Hash) { throw 'KoboldCpp audio checksum mismatch.' }
}
Write-Output 'KoboldCpp audio models ready.'
