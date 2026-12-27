[CmdletBinding()]
param([string]$BuildDirectory = 'build-network')
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$llama = Join-Path $runtime 'llama-b13603/bin/llama-server.exe'
$model = Join-Path $runtime 'models/transformers/qwen-coder-0.5b-q4.gguf'
$checkpoint = Join-Path $runtime 'models/checkpoints/sd15-fp16.safetensors'
$sd = Join-Path $runtime 'stable-diffusion-webui'
$style = Join-Path $runtime 'style-bert-vits2'
$hermit = Join-Path (Join-Path $root $BuildDirectory) 'hermit.exe'
$build = (Resolve-Path (Split-Path $hermit)).Path
if (!$build.StartsWith($root + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) { throw 'Invalid build directory.' }
foreach ($file in @($llama, $model, $checkpoint, $hermit, (Join-Path $sd '.venv/Scripts/python.exe'), (Join-Path $style '.venv/Scripts/python.exe')))
{ if (!(Test-Path -LiteralPath $file -PathType Leaf)) { throw 'Prepare the isolated models and servers first.' } }
& (Join-Path $PSScriptRoot 'prepare-live-models.ps1') -VerifyPath 'models/transformers/qwen-coder-0.5b-q4.gguf', 'models/checkpoints/sd15-fp16.safetensors' -VerifyGroup 'style-bert' | Out-Null
$jobs = @()
$run = Join-Path $runtime ('media-run-' + [guid]::NewGuid().ToString('N'))
$oldPath = $env:PATH
function Get-MediaPort
{
    $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
    $listener.Start()
    try { $listener.LocalEndpoint.Port } finally { $listener.Stop() }
}
function Start-MediaServer($Executable, $Arguments, $Directory, $Environment, $Port, $Route)
{
    $info = [Diagnostics.ProcessStartInfo]::new($Executable)
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.WorkingDirectory = $Directory
    foreach ($argument in $Arguments) { $info.ArgumentList.Add([string]$argument) }
    foreach ($key in $Environment.Keys) { $info.Environment[$key] = $Environment[$key] }
    $process = [Diagnostics.Process]::Start($info)
    $script:jobs += @{ Process = $process; Out = $process.StandardOutput.ReadToEndAsync(); Err = $process.StandardError.ReadToEndAsync() }
    $deadline = [DateTime]::UtcNow.AddMinutes(8)
    while (!$process.HasExited -and [DateTime]::UtcNow -lt $deadline)
    {
        try { $null = Invoke-RestMethod "http://127.0.0.1:$Port$Route" -TimeoutSec 3; return }
        catch { Start-Sleep -Seconds 2 }
    }
    throw 'An isolated media server did not become ready.'
}
try
{
    $env:PATH = (Join-Path $root '.tools/msys64/ucrt64/bin') + ';' + (Join-Path $root '.tools/msys64/usr/bin') + ';' + $oldPath
    New-Item -ItemType Directory -Path "$run/style/configs", "$run/sd" -Force | Out-Null
    $paths = (Get-Content -Raw (Join-Path $style 'configs/default_paths.yml')) -replace 'assets_root: model_assets', "assets_root: '$($style.Replace('\', '/'))/model_assets'" -replace 'dataset_root: Data', "dataset_root: '$($run.Replace('\', '/'))/Data'"
    [IO.File]::WriteAllText("$run/style/configs/paths.yml", $paths)
    Copy-Item -LiteralPath (Join-Path $style 'dict_data') -Destination "$run/style" -Recurse
    $lp = Get-MediaPort
    Start-MediaServer $llama @('--model', $model, '--alias', 'hermit-compare', '--host', '127.0.0.1', '--port', "$lp", '--ctx-size', '2048', '--parallel', '1', '--n-gpu-layers', '0', '--reasoning', 'off') $root @{} $lp '/health'
    $dp = Get-MediaPort
    Start-MediaServer (Join-Path $sd '.venv/Scripts/python.exe') @((Join-Path $sd 'launch.py'), '--skip-install', '--skip-torch-cuda-test', '--no-download-sd-model', '--api', '--server-name', '127.0.0.1', '--port', "$dp", '--use-cpu', 'all', '--no-half', '--precision', 'full', '--data-dir', "$run/sd", '--models-dir', (Join-Path $sd 'models'), '--ckpt', $checkpoint) $root @{ PYTHONNOUSERSITE = '1' } $dp '/sdapi/v1/progress'
    $vp = Get-MediaPort
    $config = (Get-Content -Raw (Join-Path $style 'default_config.yml')) -replace 'port: 5000', "port: $vp" -replace 'origins:\s*\r?\n\s*- "\*"', 'origins: []'
    [IO.File]::WriteAllText("$run/style/config.yml", $config)
    Start-MediaServer (Join-Path $style '.venv/Scripts/python.exe') @((Join-Path $PSScriptRoot 'run-live-style-bert.py'), $style) "$run/style" @{ PYTHONPATH = $style; HF_HUB_OFFLINE = '1'; TRANSFORMERS_OFFLINE = '1' } $vp '/models/info'
    & node (Join-Path $root 'tools/compare_live_media.cjs') $hermit "$lp" "$dp" "$vp" 'hermit-compare' $run
    if ($LASTEXITCODE) { throw 'Live media comparison failed.' }
}
finally
{
    foreach ($job in $jobs) { if (!$job.Process.HasExited) { $job.Process.Kill($true); $job.Process.WaitForExit() }; $job.Process.Dispose() }
    $env:PATH = $oldPath
    if (Test-Path -LiteralPath $run) {
        $resolved = (Resolve-Path -LiteralPath $run).Path
        if (!$resolved.StartsWith($runtime + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) { throw 'Invalid cleanup path.' }
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
