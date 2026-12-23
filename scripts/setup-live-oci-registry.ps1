[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$directory = Join-Path $root '.tools/live-backends/oci-registry'
$null = New-Item -ItemType Directory -Force -Path $directory
$archive = Join-Path $directory 'registry.tar.gz'
$hash = '7f3a513972b879e16d3dda6f95699b71504c953f27516894c76c025472c1808b'
if (!(Test-Path -LiteralPath $archive) -or (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $hash)
{
    Invoke-WebRequest 'https://github.com/distribution/distribution/releases/download/v3.1.5/registry_3.1.5_linux_amd64.tar.gz' -OutFile $archive
    if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $hash) { throw 'Registry archive checksum mismatch.' }
}
$linuxArchive = '/mnt/' + $archive.Substring(0, 1).ToLowerInvariant() + $archive.Substring(2).Replace('\', '/')
& wsl.exe -d Hermit-vLLM -u root -- mkdir -p /opt/hermit-live-profiles/oci-registry
if ($LASTEXITCODE) { throw 'Registry directory creation failed.' }
& wsl.exe -d Hermit-vLLM -u root -- tar -xzf $linuxArchive -C /opt/hermit-live-profiles/oci-registry registry
if ($LASTEXITCODE) { throw 'Registry extraction failed.' }
