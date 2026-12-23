[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$run = Join-Path $runtime ('tls-fixture-' + [guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $run
$store = [Security.Cryptography.X509Certificates.X509Store]::new('Root', 'CurrentUser')
$cert = $null
$added = $false
try
{
    $openssl = Join-Path $root '.tools/msys64/ucrt64/bin/openssl.exe'
    $oldPath = $env:PATH
    $env:PATH = (Join-Path $root '.tools/msys64/ucrt64/bin') + ';' + (Join-Path $root '.tools/msys64/usr/bin') + ';' + $oldPath
    $pem = Join-Path $run 'localhost.pem'
    $key = Join-Path $run 'localhost.key'
    $der = Join-Path $run 'localhost.cer'
    & $openssl req -x509 -newkey rsa:2048 -nodes -keyout $key -out $pem -days 1 -subj '/CN=Hermit isolated localhost fixture' -addext 'subjectAltName=DNS:localhost' -addext 'basicConstraints=critical,CA:TRUE' -addext 'extendedKeyUsage=serverAuth' 2>$null
    if ($LASTEXITCODE) { throw 'Certificate creation failed.' }
    & $openssl x509 -in $pem -outform DER -out $der
    if ($LASTEXITCODE) { throw 'Certificate conversion failed.' }
    $cert = [Security.Cryptography.X509Certificates.X509Certificate2]::new($der)
    $store.Open([Security.Cryptography.X509Certificates.OpenFlags]::ReadWrite)
    $store.Add($cert)
    $added = $true
    & (Join-Path $runtime 'python/cpython-3.12-local/python.exe') (Join-Path $PSScriptRoot 'test-live-ollama-hosted-fixture.py') $pem $key
    if ($LASTEXITCODE) { throw 'Hosted fixture probes failed.' }
}
finally
{
    try
    {
        if ($added)
        {
            & certutil.exe -user -f -delstore Root $cert.Thumbprint | Out-Null
            if ($LASTEXITCODE) { throw 'Fixture certificate removal failed.' }
        }
    }
    finally
    {
        $store.Dispose()
        if ($null -ne $cert) { $cert.Dispose() }
        if ($null -ne $oldPath) { $env:PATH = $oldPath }
        $resolved = (Resolve-Path -LiteralPath $run).Path
        if (!$resolved.StartsWith($runtime + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) { throw 'Unexpected fixture directory.' }
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
