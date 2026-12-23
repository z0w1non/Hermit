[CmdletBinding()]
param([switch]$Install)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$directory = Join-Path $root '.tools/live-backends/wsl-vllm'
$archive = Join-Path $directory 'rootfs-verified.tar.gz'
$name = 'Hermit-vLLM'
$env:WSL_UTF8 = '1'
$installed = ((& wsl.exe --list --quiet 2>$null) -join '') -replace "`0", ''
if ($installed -split '\r?\n' -contains $name) { throw 'Distribution already registered. Existing installation retained.' }
if (!$Install) { throw 'Specify -Install to register the project-local WSL distribution.' }
$null = New-Item -ItemType Directory -Force -Path $directory
if (!(Test-Path -LiteralPath $archive))
{
    $python = Join-Path $root '.tools/live-backends/python/cpython-3.12-local/python.exe'
    & $python (Join-Path $PSScriptRoot 'download-ranged.py') 'https://cloud-images.ubuntu.com/wsl/releases/24.04/current/ubuntu-noble-wsl-amd64-24.04lts.rootfs.tar.gz' $archive '2a790896740b14d637dbdc583cce1ba081ac53b9e9cdb46dc09a2f73abbd9934'
    if ($LASTEXITCODE) { throw 'Rootfs download failed.' }
}
if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne '2a790896740b14d637dbdc583cce1ba081ac53b9e9cdb46dc09a2f73abbd9934') { throw 'Rootfs checksum mismatch.' }
$distro = Join-Path $directory 'distro'
if (Test-Path -LiteralPath $distro) { throw 'Distribution directory already exists. Inspect before retrying.' }
$null = New-Item -ItemType Directory -Path $distro
& wsl.exe --import $name $distro $archive --version 2
if ($LASTEXITCODE) { throw 'WSL import failed.' }
$wheel = 'uv-0.11.20-py3-none-manylinux_2_17_x86_64.manylinux2014_x86_64.whl'
$wheelPath = Join-Path $directory $wheel
if (!(Test-Path -LiteralPath $wheelPath))
{
    Invoke-WebRequest 'https://files.pythonhosted.org/packages/7e/38/f844d125db277d8ce0c921f0219078d292d0ee72d314d0c12f4cf510aa40/uv-0.11.20-py3-none-manylinux_2_17_x86_64.manylinux2014_x86_64.whl' -OutFile $wheelPath
}
if ((Get-FileHash -LiteralPath $wheelPath -Algorithm SHA256).Hash -ne '61588768f04a24b0b4d87b43f03b4521ba66d5eec3ab1aca37cb59b1d52337db') { throw 'uv wheel checksum mismatch.' }
$linuxWheel = '/mnt/' + $wheelPath.Substring(0, 1).ToLowerInvariant() + $wheelPath.Substring(2).Replace('\', '/')
$linuxRoot = '/mnt/' + $root.Substring(0, 1).ToLowerInvariant() + $root.Substring(2).Replace('\', '/')
& wsl.exe -d $name -u root -- bash "$linuxRoot/scripts/setup-live-vllm.sh" $linuxWheel
if ($LASTEXITCODE) { throw 'vLLM installation failed. The registered distribution is retained for inspection.' }
