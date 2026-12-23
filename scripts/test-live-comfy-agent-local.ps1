[CmdletBinding()]
param([int]$TimeoutSeconds = 120)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$run = Join-Path $runtime ('comfy-agent-run-' + [guid]::NewGuid().ToString('N'))
$packages = Join-Path $runtime 'comfy-agent-packages'
$null = New-Item -ItemType Directory -Path $run
$listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
$listener.Start()
try { $port = $listener.LocalEndpoint.Port } finally { $listener.Stop() }
$info = [Diagnostics.ProcessStartInfo]::new((Join-Path $runtime 'comfyui/.venv/Scripts/python.exe'))
$info.UseShellExecute = $false
$info.CreateNoWindow = $true
$info.RedirectStandardOutput = $true
$info.RedirectStandardError = $true
foreach ($arg in @((Join-Path $runtime 'comfyui/main.py'), '--listen', '127.0.0.1', '--port', "$port", '--cpu', '--disable-auto-launch', '--disable-all-custom-nodes', '--offline', '--enable-agent', '--user-directory', $run, '--input-directory', $run, '--output-directory', $run)) { $info.ArgumentList.Add($arg) }
$info.Environment['PYTHONPATH'] = $packages
$info.Environment['COMFY_BIN'] = Join-Path $packages 'bin/comfy-cli-slim.exe'
$info.Environment['AGENT_NODE_BIN'] = Join-Path $packages 'comfy_agent_node/_bin/node.exe'
$info.Environment['AGENT_NODE_AUTOINSTALL'] = 'false'
$info.Environment['DO_NOT_TRACK'] = '1'
$info.Environment['POSTHOG_DISABLED'] = '1'
$info.Environment['ANTHROPIC_BASE_URL'] = 'http://127.0.0.1:1'
$info.Environment.Remove('ANTHROPIC_API_KEY') | Out-Null
$info.Environment.Remove('COMFY_API_KEY') | Out-Null
$info.Environment.Remove('COMFY_CLOUD_API_KEY') | Out-Null
$server = [Diagnostics.Process]::Start($info)
$stdout = $server.StandardOutput.ReadToEndAsync()
$stderr = $server.StandardError.ReadToEndAsync()
try
{
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    $ready = $false
    while ([DateTime]::UtcNow -lt $deadline -and !$server.HasExited)
    {
        try { $null = Invoke-RestMethod "http://127.0.0.1:$port/api/workflows" -TimeoutSec 3; $ready = $true; break }
        catch { Start-Sleep 1 }
    }
    if (!$ready) { throw 'Comfy agent readiness failed.' }
    & (Join-Path $runtime 'python/cpython-3.12-local/python.exe') (Join-Path $PSScriptRoot 'probe-live-comfy-agent.py') "$port" (Join-Path $root 'build-network/hermit.exe')
    if ($LASTEXITCODE) { throw 'Comfy agent local probe failed.' }
}
finally
{
    if (!$server.HasExited) { $server.Kill($true); $server.WaitForExit() }
    $server.Dispose()
    $resolved = (Resolve-Path -LiteralPath $run).Path
    if ($resolved.StartsWith($runtime + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) { Remove-Item -LiteralPath $resolved -Recurse -Force }
}
