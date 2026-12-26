[CmdletBinding()]
param([int]$TimeoutSeconds = 180, [switch]$Dll)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
$serverPython = Join-Path $runtime 'gradio-modern-venv/Scripts/python.exe'
$hermit = Join-Path $root 'build-network/hermit.exe'
if (!(Test-Path -LiteralPath $serverPython) -or !(Test-Path -LiteralPath $hermit)) { throw 'Build Hermit and run setup-live-gradio-modern.ps1 first.' }
$fixture = Join-Path $runtime 'fixtures/gradio-modern.txt'
$null = New-Item -ItemType Directory -Path (Split-Path $fixture) -Force
[IO.File]::WriteAllText($fixture, 'hermit modern fixture')
$listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
$listener.Start()
try { $port = $listener.LocalEndpoint.Port } finally { $listener.Stop() }
$info = [Diagnostics.ProcessStartInfo]::new($serverPython)
$info.UseShellExecute = $false
$info.CreateNoWindow = $true
$info.RedirectStandardOutput = $true
$info.RedirectStandardError = $true
foreach ($arg in @((Join-Path $PSScriptRoot 'fixtures/gradio-modern-live.py'), '--port', "$port", '--fixture', $fixture)) { $info.ArgumentList.Add($arg) }
$server = [Diagnostics.Process]::Start($info)
$out = $server.StandardOutput.ReadToEndAsync()
$err = $server.StandardError.ReadToEndAsync()
try
{
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    $ready = $false
    while ([DateTime]::UtcNow -lt $deadline -and !$server.HasExited)
    {
        try { $null = Invoke-RestMethod "http://127.0.0.1:$port/config" -TimeoutSec 3; $ready = $true; break }
        catch { Start-Sleep -Milliseconds 500 }
    }
    if (!$ready) { throw 'Gradio startup failed.' }
    $group = if ($Dll) { 'dll-live-gradio-modern' } else { 'gradio-modern' }
    $evidence = if ($Dll) { 'gradio-modern-dll-operations.json' } else { 'gradio-modern-operations.json' }
    & $python (Join-Path $PSScriptRoot 'probe-live-operations.py') stable-diffusion-webui "$port" $hermit (Join-Path $PSScriptRoot 'live-operation-cases.json') (Join-Path $runtime "evidence/$evidence") --group $group
    if ($LASTEXITCODE -ne 0) { throw 'Modern Gradio probes failed.' }
}
finally
{
    if (!$server.HasExited) { $server.Kill($true); $server.WaitForExit() }
    $server.Dispose()
}
