[CmdletBinding()]
param([int]$TimeoutSeconds = 300, [switch]$ProbeOperations, [switch]$DownloadProbe, [switch]$DllDownload, [switch]$DllDownloadJob, [switch]$DllOpenAiChat, [switch]$DllModels, [switch]$DllChat, [switch]$DllStream, [switch]$DllMessages, [switch]$DllGeneration, [switch]$DllGenerationStream, [switch]$DllLifecycle, [switch]$Catalog, [switch]$DllCatalog, [switch]$DllResponses, [switch]$DllDecisions, [switch]$DllLegacy, [switch]$DllLegacyStream)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$hermit = Join-Path $root 'build-network/hermit.exe'
if (!(Test-Path -LiteralPath $hermit -PathType Leaf)) { throw 'Build Hermit first.' }
$listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
$listener.Start()
try { $port = $listener.LocalEndpoint.Port } finally { $listener.Stop() }
function Invoke-LiveLms([string[]]$Arguments)
{
    $info = [Diagnostics.ProcessStartInfo]::new('wsl.exe')
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    foreach ($arg in @('-d', 'Hermit-vLLM', '-u', 'root', '--', '/root/.lmstudio/bin/lms') + $Arguments) { $info.ArgumentList.Add($arg) }
    $process = [Diagnostics.Process]::Start($info)
    $out = $process.StandardOutput.ReadToEndAsync()
    $err = $process.StandardError.ReadToEndAsync()
    try
    {
        if (!$process.WaitForExit($TimeoutSeconds * 1000)) { $process.Kill($true); throw 'llmster command timed out.' }
        if ($process.ExitCode)
        {
            throw "llmster $($Arguments[0]) failed with exit $($process.ExitCode). Inspect the dedicated WSL runtime."
        }
        return $out.GetAwaiter().GetResult()
    }
    finally { $process.Dispose() }
}
$status = Invoke-LiveLms @('server', 'status', '--json') | ConvertFrom-Json
$loaded = Invoke-LiveLms @('ps', '--json') | ConvertFrom-Json
if ($status.running -or @($loaded | Where-Object { $_ }).Count) { throw 'Dedicated llmster already has a running server or loaded model.' }
$started = $false
$modelLoaded = $false
$oldPath = $env:PATH
try
{
    $modelLoaded = $true
    $null = Invoke-LiveLms @('load', 'gemma', '--gpu', 'off', '--context-length', '2048', '--identifier', 'hermit-live', '-y')
    $null = Invoke-LiveLms @('server', 'start', '--port', "$port", '--bind', '127.0.0.1')
    $started = $true
    $env:PATH = (Join-Path $root '.tools/msys64/ucrt64/bin') + ';' + (Join-Path $root '.tools/msys64/usr/bin') + ';' + $oldPath
    if ($ProbeOperations)
    {
        if ($DllLegacy)
        {
            $null = Invoke-LiveLms @('load', 'text-embedding-nomic-embed-text-v1.5', '--gpu', 'off', '--context-length', '512', '--identifier', 'hermit-embedding', '-y')
        }
        $decisionFile = Join-Path $root '.tools/live-backends/models/transformers/d3-mini-Artemis-Q5_K_S.gguf'
        if (!$DllLegacy -and (Test-Path -LiteralPath $decisionFile))
        {
            $null = Invoke-LiveLms @('load', 'd3-mini-artemis', '--gpu', 'off', '--context-length', '16384', '--identifier', 'hermit-decision', '-y')
        }
        $runtime = Join-Path $root '.tools/live-backends'
        $python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
        $group = if ($DownloadProbe) { @('--group', 'lm-studio-download') } else { @() }
        $evidenceName = if ($DownloadProbe) { 'lm-studio-download' } else { 'lm-studio' }
        if ($DllDownload) { $group = @('--group', 'dll-live-lms-download'); $evidenceName = 'lm-studio-dll-download' }
        if ($DllDownloadJob) { $group = @('--group', 'dll-live-lms-download-job'); $evidenceName = 'lm-studio-dll-download-job' }
        if ($DllOpenAiChat) { $group = @('--group', 'dll-live-lms-openai-chat'); $evidenceName = 'lm-studio-dll-openai-chat' }
        if ($Catalog) { $group = @('--group', 'lm-studio-catalog'); $evidenceName = 'lm-studio-catalog' }
        if ($DllCatalog) { $group = @('--group', 'dll-live-lms-catalog'); $evidenceName = 'lm-studio-dll-catalog' }
        if ($DllResponses) { $group = @('--group', 'dll-live-lms-responses'); $evidenceName = 'lm-studio-dll-responses' }
        if ($DllDecisions) { $group = @('--group', 'dll-live-lms-decisions'); $evidenceName = 'lm-studio-dll-decisions' }
        if ($DllLegacy) { $group = @('--group', 'dll-live-lms-legacy'); $evidenceName = 'lm-studio-dll-legacy' }
        if ($DllLegacyStream) { $group = @('--group', 'dll-live-lms-legacy-stream'); $evidenceName = 'lm-studio-dll-legacy-stream' }
        if ($DllModels) { $group = @('--group', 'dll-live-models'); $evidenceName = 'lm-studio-dll-models' }
        if ($DllChat) { $group = @('--group', 'dll-live-chat'); $evidenceName = 'lm-studio-dll-chat' }
        if ($DllStream) { $group = @('--group', 'dll-live-stream'); $evidenceName = 'lm-studio-dll-stream' }
        if ($DllMessages) { $group = @('--group', 'dll-live-messages'); $evidenceName = 'lm-studio-dll-messages' }
        if ($DllGeneration) { $group = @('--group', 'dll-live-generation'); $evidenceName = 'lm-studio-dll-generation' }
        if ($DllGenerationStream) { $group = @('--group', 'dll-live-generation-stream'); $evidenceName = 'lm-studio-dll-generation-stream' }
        if ($DllLifecycle) { $group = @('--group', 'dll-live-lm-model-lifecycle'); $evidenceName = 'lm-studio-dll-lm-model-lifecycle' }
        & $python (Join-Path $PSScriptRoot 'probe-live-operations.py') lm-studio "$port" $hermit (Join-Path $PSScriptRoot 'live-operation-cases.json') (Join-Path $runtime "evidence/$evidenceName-operations.json") @group
        if ($LASTEXITCODE) { throw 'LM Studio operation probes failed.' }
    }
    $common = @('--backend', 'lm-studio', '--backend-host', '127.0.0.1', '--backend-port', "$port", '--config', '')
    $native = & $hermit models list @common
    if ($LASTEXITCODE -or ($native -join '') -notmatch 'hermit-live') { throw 'Native models failed.' }
    $models = & $hermit models list @common --models-target /v1/models
    if ($LASTEXITCODE -or ($models -join '') -notmatch 'hermit-live') { throw 'OpenAI models failed.' }
    $body = @{ model = 'hermit-live'; messages = @(@{ role = 'user'; content = 'Reply with OK.' }); max_tokens = 32; stream = $false }
    $response = & $hermit chat-completions create @common --request-json ($body | ConvertTo-Json -Depth 8 -Compress)
    if ($LASTEXITCODE -or !(($response -join '') | ConvertFrom-Json).choices) { throw 'Chat failed.' }
    $body.stream = $true
    $stream = & $hermit chat-completions create @common --request-json ($body | ConvertTo-Json -Depth 8 -Compress)
    if ($LASTEXITCODE -or ($stream -join '') -notmatch '\[DONE\]') { throw 'Stream failed.' }
    $artifact = Join-Path $root '.tools/live-backends/lm-studio-test.txt'
    if ((Test-Path -LiteralPath $artifact) -or (Test-Path -LiteralPath "$artifact.chat.json")) { throw 'Test artifact already exists.' }
    try
    {
        $result = & $hermit generate @common --generation-mode chat-completions --model hermit-live --prompt 'Reply with OK.' --max-tokens 256 --output-file $artifact --chat-file "$artifact.chat.json"
        $exitCode = $LASTEXITCODE
        if ($exitCode -or !(Test-Path -LiteralPath $artifact -PathType Leaf) -or !(Test-Path -LiteralPath "$artifact.chat.json" -PathType Leaf)) { throw 'Generate failed to write output or chat history.' }
        $generated = Get-Content -LiteralPath $artifact -Raw
        $history = Get-Content -LiteralPath "$artifact.chat.json" -Raw | ConvertFrom-Json
        if ([string]::IsNullOrWhiteSpace($generated) -or $history[-1].role -ne 'assistant' -or $history[-1].content -ne $generated) { throw 'Generate returned no text or inconsistent chat history.' }
    }
    finally { foreach ($file in @($artifact, "$artifact.chat.json")) { if (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file } } }
    Write-Output 'lm-studio PASS native-models openai-models chat stream generate'
}
finally
{
    $env:PATH = $oldPath
    if ($started) { $null = Invoke-LiveLms @('server', 'stop') }
    if ($modelLoaded)
    {
        $remaining = Invoke-LiveLms @('ps', '--json') | ConvertFrom-Json
        foreach ($item in @($remaining))
        {
            if ($item.identifier -in @('hermit-live', 'hermit-decision', 'hermit-embedding', 'text-embedding-nomic-embed-text-v1.5'))
            { $null = Invoke-LiveLms @('unload', $item.identifier) }
        }
    }
}
