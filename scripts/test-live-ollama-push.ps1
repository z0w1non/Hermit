[CmdletBinding()]
param([int]$TimeoutSeconds = 1200, [switch]$Dll)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$linux = '/mnt/' + $root.Substring(0, 1).ToLowerInvariant() + $root.Substring(2).Replace('\', '/')
function Get-AvailablePort
{
    $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
    $listener.Start()
    try { return $listener.LocalEndpoint.Port } finally { $listener.Stop() }
}
function Start-RegistryProcess([string]$Executable, [string[]]$Arguments, $Environment)
{
    $info = [Diagnostics.ProcessStartInfo]::new($Executable)
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    foreach ($arg in $Arguments) { $info.ArgumentList.Add($arg) }
    foreach ($key in $Environment.Keys) { $info.Environment[$key] = $Environment[$key] }
    return [Diagnostics.Process]::Start($info)
}
$registryPort = Get-AvailablePort
$ollamaPort = Get-AvailablePort
while ($ollamaPort -eq $registryPort) { $ollamaPort = Get-AvailablePort }
$config = Join-Path $runtime "oci-registry/config-$registryPort.yml"
& wsl.exe -d Hermit-vLLM -u root -- bash "$linux/scripts/setup-live-registry-cert.sh"
if ($LASTEXITCODE) { throw 'Local registry certificate setup failed.' }
& wsl.exe -d Hermit-vLLM -u root -- cp /opt/hermit-live-profiles/oci-registry/localhost.crt "$linux/.tools/live-backends/oci-registry/localhost.crt"
if ($LASTEXITCODE) { throw 'Local registry certificate export failed.' }
@"
version: 0.1
log:
  level: error
storage:
  filesystem:
    rootdirectory: $linux/.tools/live-backends/oci-registry/data
http:
  addr: 127.0.0.1:$registryPort
  tls:
    certificate: /opt/hermit-live-profiles/oci-registry/localhost.crt
    key: /opt/hermit-live-profiles/oci-registry/localhost.key
"@ | Set-Content -LiteralPath $config -Encoding utf8NoBOM
$registry = $null
$ollama = $null
$oldPath = $env:PATH
try
{
    $registry = Start-RegistryProcess 'wsl.exe' @('-d','Hermit-vLLM','-u','root','--','/opt/hermit-live-profiles/oci-registry/registry','serve',"$linux/.tools/live-backends/oci-registry/config-$registryPort.yml") @{}
    $registryOut = $registry.StandardOutput.ReadToEndAsync()
    $registryErr = $registry.StandardError.ReadToEndAsync()
    $ollama = Start-RegistryProcess 'wsl.exe' @('-d','Hermit-vLLM','-u','root','--','bash',"$linux/scripts/run-live-ollama-push.sh","$ollamaPort",$linux,"$registryPort") @{}
    $ollamaOut = $ollama.StandardOutput.ReadToEndAsync()
    $ollamaErr = $ollama.StandardError.ReadToEndAsync()
    $deadline = [DateTime]::UtcNow.AddSeconds(120)
    $ready = $false
    while ([DateTime]::UtcNow -lt $deadline -and !$registry.HasExited -and !$ollama.HasExited)
    {
        try
        {
            $null = Invoke-RestMethod "https://127.0.0.1:$registryPort/v2/" -SkipCertificateCheck -TimeoutSec 3
            $null = Invoke-RestMethod "http://127.0.0.1:$ollamaPort/api/version" -TimeoutSec 3
            $ready = $true
            break
        }
        catch { Start-Sleep 1 }
    }
    if (!$ready) { throw 'Local registry or Ollama did not become ready.' }
    $env:PATH = (Join-Path $root '.tools/msys64/ucrt64/bin') + ';' + (Join-Path $root '.tools/msys64/usr/bin') + ';' + $oldPath
    $env:HERMIT_LIVE_REGISTRY_PORT = "$registryPort"
    $group = if ($Dll) { 'dll-live-ollama-push' } else { 'ollama-registry-push' }
    $evidence = if ($Dll) { 'ollama-dll-push-operations.json' } else { 'ollama-registry-push-operations.json' }
    & (Join-Path $runtime 'python/cpython-3.12-local/python.exe') (Join-Path $PSScriptRoot 'probe-live-operations.py') ollama "$ollamaPort" (Join-Path $root 'build-network/hermit.exe') (Join-Path $PSScriptRoot 'live-operation-cases.json') (Join-Path $runtime "evidence/$evidence") --group $group
    if ($LASTEXITCODE)
    {
        throw 'Ollama registry push probe failed.'
    }
}
finally
{
    $env:PATH = $oldPath
    Remove-Item Env:HERMIT_LIVE_REGISTRY_PORT -ErrorAction SilentlyContinue
    & wsl.exe -d Hermit-vLLM -u root -- bash "$linux/scripts/stop-live-ollama-push.sh" $linux "$registryPort" "$ollamaPort"
    if ($ollama -and !$ollama.HasExited) { $ollama.Kill($true); $ollama.WaitForExit() }
    if ($registry -and !$registry.HasExited) { $registry.Kill($true); $registry.WaitForExit() }
    if ($ollama) { $ollama.Dispose() }
    if ($registry) { $registry.Dispose() }
}
