[CmdletBinding()]
param([string]$BuildDirectory = 'build-network', [switch]$Stream, [switch]$SwitchWorkflow)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$server = Join-Path $runtime 'llama-b13603/bin/llama-server.exe'
$model = Join-Path $runtime 'models/transformers/qwen-coder-0.5b-q4.gguf'
$hermit = Join-Path (Join-Path $root $BuildDirectory) 'hermit.exe'
if (!(Test-Path -LiteralPath $server -PathType Leaf) -or !(Test-Path -LiteralPath $model -PathType Leaf) -or !(Test-Path -LiteralPath $hermit -PathType Leaf))
{ throw 'Prepare the isolated server, model and Hermit build first.' }
& (Join-Path $PSScriptRoot 'prepare-live-models.ps1') -VerifyPath 'models/transformers/qwen-coder-0.5b-q4.gguf' | Out-Null
$listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
$listener.Start()
$port = $listener.LocalEndpoint.Port
$listener.Stop()
$info = [Diagnostics.ProcessStartInfo]::new($server)
$info.UseShellExecute = $false
$info.CreateNoWindow = $true
$info.RedirectStandardOutput = $true
$info.RedirectStandardError = $true
foreach ($arg in @('--model', $model, '--alias', 'hermit-compare', '--host', '127.0.0.1', '--port', "$port",
    '--ctx-size', '2048', '--parallel', '1', '--n-gpu-layers', '0', '--reasoning', 'off'))
{ $info.ArgumentList.Add($arg) }
$process = [Diagnostics.Process]::Start($info)
$stdout = $process.StandardOutput.ReadToEndAsync()
$stderr = $process.StandardError.ReadToEndAsync()
$oldPath = $env:PATH
try
{
    $env:PATH = (Join-Path $root '.tools/msys64/ucrt64/bin') + ';' + (Join-Path $root '.tools/msys64/usr/bin') + ';' + $oldPath
    $deadline = [DateTime]::UtcNow.AddSeconds(90)
    $ready = $false
    while (!$process.HasExited -and [DateTime]::UtcNow -lt $deadline)
    {
        try { $null = Invoke-RestMethod "http://127.0.0.1:$port/health" -TimeoutSec 2; $ready = $true; break }
        catch { Start-Sleep -Seconds 1 }
    }
    if (!$ready) { throw 'Isolated llama server did not become ready.' }
    if ($SwitchWorkflow -and $Stream) { throw 'Choose one comparison mode.' }
    if ($SwitchWorkflow) {
        & node (Join-Path $root 'tools/compare_live_switch.cjs') $hermit 'llama-cpp' "$port" 'hermit-compare'
        if ($LASTEXITCODE) { throw 'Live switching comparison failed.' }
        return
    }
    $mode = @()
    if ($Stream) { $mode = @('--stream') }
    & node (Join-Path $root 'tools/compare_live_chat.cjs') $hermit 'llama-cpp' "$port" 'hermit-compare' @mode
    if ($LASTEXITCODE) { throw 'Live comparison failed.' }
}
finally
{
    $env:PATH = $oldPath
    if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }
    $process.Dispose()
}
