[CmdletBinding()]
param([int]$TimeoutSeconds = 60)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$exe = Join-Path $runtime 'ollama-v0.40.14/ollama.exe'
$hermit = Join-Path $root 'build-network/hermit.exe'
if (!(Test-Path -LiteralPath $exe) -or !(Test-Path -LiteralPath $hermit)) { throw 'Ollama or Hermit build missing.' }
$listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
$listener.Start()
try { $port = $listener.LocalEndpoint.Port } finally { $listener.Stop() }
$info = [Diagnostics.ProcessStartInfo]::new($exe)
$info.UseShellExecute = $false
$info.CreateNoWindow = $true
$info.RedirectStandardOutput = $true
$info.RedirectStandardError = $true
$info.ArgumentList.Add('serve')
$info.Environment['OLLAMA_HOST'] = "127.0.0.1:$port"
$info.Environment['OLLAMA_MODELS'] = Join-Path $runtime 'models/ollama'
$info.Environment['OLLAMA_NO_CLOUD'] = '1'
$info.Environment['OLLAMA_NO_PRUNE'] = '1'
$server = [Diagnostics.Process]::Start($info)
$stdout = $server.StandardOutput.ReadToEndAsync()
$stderr = $server.StandardError.ReadToEndAsync()
try
{
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    $ready = $false
    while ([DateTime]::UtcNow -lt $deadline -and !$server.HasExited)
    {
        try { $null = Invoke-RestMethod "http://127.0.0.1:$port/api/version" -TimeoutSec 3; $ready = $true; break }
        catch { Start-Sleep 1 }
    }
    if (!$ready) { throw 'Ollama readiness failed.' }
    $oldPath = $env:PATH
    try
    {
        $env:PATH = (Join-Path $root '.tools/msys64/ucrt64/bin') + ';' + (Join-Path $root '.tools/msys64/usr/bin') + ';' + $oldPath
        & (Join-Path $runtime 'python/cpython-3.12-local/python.exe') (Join-Path $PSScriptRoot 'probe-live-operations.py') ollama "$port" $hermit (Join-Path $PSScriptRoot 'live-operation-cases.json') (Join-Path $runtime 'evidence/ollama-pprof-operations.json') --group ollama-pprof
        if ($LASTEXITCODE) { throw 'Ollama pprof probes failed.' }
    }
    finally { $env:PATH = $oldPath }
}
finally
{
    if (!$server.HasExited) { $server.Kill($true); $server.WaitForExit() }
    $server.Dispose()
}
