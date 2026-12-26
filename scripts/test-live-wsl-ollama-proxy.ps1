[CmdletBinding()]
param([int]$TimeoutSeconds = 90, [switch]$Account, [switch]$Dll)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$linux = '/mnt/' + $root.Substring(0,1).ToLowerInvariant() + $root.Substring(2).Replace('\','/')
function Get-AvailableLoopbackPort
{
    $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
    $listener.Start()
    try { return $listener.LocalEndpoint.Port } finally { $listener.Stop() }
}
$port = Get-AvailableLoopbackPort
do { $fixturePort = Get-AvailableLoopbackPort } while ($fixturePort -eq $port)
$info = [Diagnostics.ProcessStartInfo]::new('wsl.exe')
$info.UseShellExecute = $false
$info.CreateNoWindow = $true
$info.RedirectStandardOutput = $true
$info.RedirectStandardError = $true
foreach ($arg in @('-d','Hermit-vLLM','-u','root','--','bash',"$linux/scripts/run-live-ollama-proxy-fixture.sh","$port","$fixturePort",$linux)) { $info.ArgumentList.Add($arg) }
if ($Account) { $info.ArgumentList.Add('account') }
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
    if (!$ready) { throw 'Ollama proxy fixture readiness failed.' }
    $oldPath = $env:PATH
    try
    {
        $env:PATH = (Join-Path $root '.tools/msys64/ucrt64/bin') + ';' + (Join-Path $root '.tools/msys64/usr/bin') + ';' + $oldPath
        $group = if ($Account) { 'ollama-account-fixture' } else { 'ollama-proxy-fixture' }
        $python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
        if ($Dll)
        {
            if ($Account) { & $python (Join-Path $PSScriptRoot 'test-live-ollama-dll-account.py') "$port" }
            else { & $python (Join-Path $PSScriptRoot 'test-live-ollama-dll-proxy.py') "$port" }
        }
        else
        {
            & $python (Join-Path $PSScriptRoot 'probe-live-operations.py') ollama "$port" (Join-Path $root 'build-network/hermit.exe') (Join-Path $PSScriptRoot 'live-operation-cases.json') (Join-Path $runtime "evidence/$group-operations.json") --group $group
        }
        if ($LASTEXITCODE) { throw 'Ollama proxy fixture probes failed.' }
    }
    finally { $env:PATH = $oldPath }
}
finally
{
    & wsl.exe -d Hermit-vLLM -u root -- bash "$linux/scripts/stop-live-ollama-proxy-fixture.sh" "$port"
    if (!$server.WaitForExit(10000)) { $server.Kill($true); $server.WaitForExit() }
    $server.Dispose()
}
