[CmdletBinding()]
param([string]$Model = 'qwen3:0.6b')
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$exe = Join-Path $runtime 'ollama-v0.40.24/ollama.exe'
$store = Join-Path $runtime 'models/ollama'
if (!(Test-Path -LiteralPath $exe)) { throw 'Run setup-live-ollama-current.ps1 first.' }
$null = New-Item -ItemType Directory -Force -Path $store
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
$info.Environment['OLLAMA_MODELS'] = $store
$info.Environment['OLLAMA_NO_CLOUD'] = '1'
$server = [Diagnostics.Process]::Start($info)
$out = $server.StandardOutput.ReadToEndAsync()
$err = $server.StandardError.ReadToEndAsync()
try
{
    $ready = $false
    for ($i = 0; $i -lt 120; $i++)
    {
        if ($server.HasExited) { throw 'Ollama exited during startup.' }
        try { $null = Invoke-RestMethod "http://127.0.0.1:$port/api/version" -TimeoutSec 2; $ready = $true; break }
        catch { Start-Sleep -Milliseconds 500 }
    }
    if (!$ready) { throw 'Ollama startup timed out.' }
    $body = @{ model = $Model; stream = $false } | ConvertTo-Json -Compress
    $null = Invoke-RestMethod "http://127.0.0.1:$port/api/pull" -Method Post -ContentType 'application/json' -Body $body -TimeoutSec 3600
    Write-Output 'Local tool model is ready.'
}
finally
{
    if (!$server.HasExited) { $server.Kill($true); $server.WaitForExit() }
    $server.Dispose()
}


