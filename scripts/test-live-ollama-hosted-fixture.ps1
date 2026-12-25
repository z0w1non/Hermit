[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$CertificatePem,
    [Parameter(Mandatory = $true)][string]$PrivateKeyPem,
    [switch]$Dll
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$certificatePath = (Resolve-Path -LiteralPath $CertificatePem).Path
$keyPath = (Resolve-Path -LiteralPath $PrivateKeyPem).Path
# Require an already trusted localhost certificate. Never modify an OS trust store.
$certificate = [Security.Cryptography.X509Certificates.X509Certificate2]::new($certificatePath)
$chain = [Security.Cryptography.X509Certificates.X509Chain]::new()
try
{
    $chain.ChainPolicy.RevocationMode = [Security.Cryptography.X509Certificates.X509RevocationMode]::NoCheck
    $chain.ChainPolicy.ApplicationPolicy.Add([Security.Cryptography.Oid]::new('1.3.6.1.5.5.7.3.1'))
    if (!$chain.Build($certificate)) { throw 'The fixture certificate must already have a trusted server authentication chain.' }
    $probeArguments = @((Join-Path $PSScriptRoot 'test-live-ollama-hosted-fixture.py'), $certificatePath, $keyPath)
    if ($Dll) { $probeArguments += '--dll' }
    & (Join-Path $root '.tools/live-backends/python/cpython-3.12-local/python.exe') @probeArguments
    if ($LASTEXITCODE) { throw 'Hosted fixture probes failed.' }
}
finally
{
    $chain.Dispose()
    $certificate.Dispose()
}
