[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$artifacts = @(
    @{ Name = 'go1.26.12.linux-amd64.tar.gz'; Url = 'https://go.dev/dl/go1.26.12.linux-amd64.tar.gz'; Hash = '625e6b3f7170876645a980a9c5813c1bba8b3182ba2d06f002b8dcbb599b9f1f' }
    @{ Name = 'ollama-f15458bf.tar.gz'; Url = 'https://codeload.github.com/ollama/ollama/tar.gz/f15458bf676886a48e2d8792f8cf6735fae19794'; Hash = 'd060ef97e19b98c300eafcee21f0b6468190a1393ca4313b0211145458679c12' }
)
foreach ($artifact in $artifacts)
{
    $file = Join-Path $runtime $artifact.Name
    if (!(Test-Path -LiteralPath $file)) { Invoke-WebRequest $artifact.Url -OutFile $file }
    if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant() -ne $artifact.Hash) { throw 'Archive checksum mismatch.' }
}
$linux = '/mnt/' + $root.Substring(0,1).ToLowerInvariant() + $root.Substring(2).Replace('\','/')
& wsl.exe -d Hermit-vLLM -u root -- bash "$linux/scripts/setup-live-ollama-pprof-source.sh" "$linux/.tools/live-backends"
if ($LASTEXITCODE) { throw 'Ollama pprof source build failed.' }
