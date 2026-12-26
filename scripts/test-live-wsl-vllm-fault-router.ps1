[CmdletBinding()]
param([switch]$Dll)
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
foreach ($arg in @('-d','Hermit-vLLM','-u','root','--','/opt/hermit-venv/bin/python',"$linux/scripts/fixtures/vllm-fault-router.py","$port")) { $info.ArgumentList.Add($arg) }
$info.Environment['VLLM_NO_USAGE_STATS'] = '1'
$server = [Diagnostics.Process]::Start($info)
$stdout = $server.StandardOutput.ReadToEndAsync()
$stderr = $server.StandardError.ReadToEndAsync()
try
{
    $deadline = [DateTime]::UtcNow.AddSeconds(90)
    $ready = $false
    while ([DateTime]::UtcNow -lt $deadline -and !$server.HasExited)
    {
        try { $null = Invoke-RestMethod "http://127.0.0.1:$port/v1/fault_tolerance/status" -TimeoutSec 3; $ready = $true; break }
        catch { Start-Sleep 1 }
    }
    if (!$ready) { throw 'vLLM router fixture readiness failed.' }
    $oldPath = $env:PATH
    try
    {
        $env:PATH = (Join-Path $root '.tools/msys64/ucrt64/bin') + ';' + (Join-Path $root '.tools/msys64/usr/bin') + ';' + $oldPath
        $group = if ($Dll) { 'dll-live-vllm-fault-router' } else { 'vllm-fault' }
        $evidence = if ($Dll) { 'vllm-dll-fault-router' } else { 'vllm-fault-router-fixture' }
        & (Join-Path $runtime 'python/cpython-3.12-local/python.exe') (Join-Path $PSScriptRoot 'probe-live-operations.py') vllm "$port" (Join-Path $root 'build-network/hermit.exe') (Join-Path $PSScriptRoot 'live-operation-cases.json') (Join-Path $runtime "evidence/$evidence-operations.json") --group $group
        if ($LASTEXITCODE) { throw 'vLLM router fixture probes failed.' }
    }
    finally { $env:PATH = $oldPath }
}
finally
{
    & wsl.exe -d Hermit-vLLM -u root -- pkill -f "^/opt/hermit-venv/bin/python $linux/scripts/fixtures/vllm-fault-router.py $port$" 2>$null | Out-Null
    if (!$server.WaitForExit(10000)) { $server.Kill($true); $server.WaitForExit() }
    $server.Dispose()
}
