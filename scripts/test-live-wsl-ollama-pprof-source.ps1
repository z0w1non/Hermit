[CmdletBinding()]
param([int]$TimeoutSeconds = 90, [switch]$DllPprof)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$linux = '/mnt/' + $root.Substring(0,1).ToLowerInvariant() + $root.Substring(2).Replace('\','/')
$listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
$listener.Start()
try { $port = $listener.LocalEndpoint.Port } finally { $listener.Stop() }
$info = [Diagnostics.ProcessStartInfo]::new('wsl.exe')
$info.UseShellExecute = $false
$info.CreateNoWindow = $true
$info.RedirectStandardOutput = $true
$info.RedirectStandardError = $true
foreach ($arg in @('-d','Hermit-vLLM','-u','root','--','bash',"$linux/scripts/run-live-ollama-pprof-source.sh","$port","$linux/.tools/live-backends")) { $info.ArgumentList.Add($arg) }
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
    if (!$ready) { throw 'Ollama source build readiness failed.' }
    $oldPath = $env:PATH
    try
    {
        $env:PATH = (Join-Path $root '.tools/msys64/ucrt64/bin') + ';' + (Join-Path $root '.tools/msys64/usr/bin') + ';' + $oldPath
        $group = if ($DllPprof) { 'dll-live-ollama-pprof' } else { 'ollama-pprof-source' }
        $evidence = if ($DllPprof) { 'ollama-dll-pprof-operations.json' } else { 'ollama-pprof-source-operations.json' }
        & (Join-Path $runtime 'python/cpython-3.12-local/python.exe') (Join-Path $PSScriptRoot 'probe-live-operations.py') ollama "$port" (Join-Path $root 'build-network/hermit.exe') (Join-Path $PSScriptRoot 'live-operation-cases.json') (Join-Path $runtime "evidence/$evidence") --group $group
        if ($LASTEXITCODE) { throw 'Ollama source pprof probes failed.' }
    }
    finally { $env:PATH = $oldPath }
}
finally
{
    & wsl.exe -d Hermit-vLLM -u root -- bash "$linux/scripts/stop-live-ollama-linux.sh" "$port"
    if (!$server.HasExited) { $server.Kill($true); $server.WaitForExit() }
    $server.Dispose()
}
