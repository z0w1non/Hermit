[CmdletBinding()]
param([int]$TimeoutSeconds = 600, [ValidateRange(0.01, 0.99)][double]$GpuMemoryUtilization = 0.75, [switch]$ProbeOperations, [switch]$ProbeReadOnly, [switch]$DevMode, [switch]$ScaleOut, [switch]$ScoreAlias, [switch]$RerankAliases, [switch]$DllModels, [switch]$DllChat, [switch]$DllStream, [switch]$DllTokenization, [switch]$DllMessages, [switch]$DllTokenCounts, [switch]$DllGeneration, [switch]$DllGenerationStream, [switch]$DllResponses,
    [switch]$CaptureOpenApi, [switch]$EnableAutoToolChoice,
    [switch]$DllSystemOne,
    [switch]$DllPooling,
    [switch]$DllDecisions,
    [switch]$DllScore,
    [switch]$DllGenerativeScore,
    [switch]$DllCohere,
    [switch]$DllWhisper,
    [switch]$DllRealtime,
    [switch]$DllServerCatalog,
    [switch]$DllBatchChat,
    [switch]$DllRerank,
    [switch]$DllDerender,
    [switch]$DllServerActions,
    [switch]$DllSleepLifecycle,
    [switch]$DllPauseLifecycle,
    [switch]$DllAdapters,
    [switch]$DllScoreAliases,
    [switch]$DllRerankAliases,
    [switch]$DllClassify,
    [switch]$DllRender,
    [switch]$DllWeightChecker,
    [switch]$DllScaleOut,
    [switch]$DllControls,
    [switch]$DllBasic,
    [switch]$DllDocs,
    [switch]$DllControlExtras,
    [switch]$DllCheckpoint,
    [switch]$DllDraftControl,
    [switch]$DllWeightControl,
    [switch]$DllPlugin,
    [ValidateSet('nixl_ep', 'mooncake_ep')][string]$FaultBackend = 'nixl_ep',
    [ValidateSet('generation', 'responses', 'responses-json', 'embedding', 'rerank', 'whisper', 'controls', 'adapters', 'weight-control', 'weight-checker', 'weight-checker-reset', 'sleep-lifecycle', 'pause-lifecycle', 'draft-control', 'plugin', 'realtime', 'generative-score', 'derender', 'cohere', 'docs-head', 'docs-content', 'decisions', 'abort', 'abort-legacy', 'checkpoint', 'fault', 'fault-disabled', 'kv-sources')][string]$Task = 'generation')
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$runtime = Join-Path $root '.tools/live-backends'
$hermit = Join-Path $root 'build-network/hermit.exe'
$model = Join-Path $runtime 'models/transformers/qwen2_5_0_5b_instruct'
if ($Task -eq 'embedding') { $model = Join-Path $runtime 'models/transformers/bge-small-en-v1.5' }
if ($Task -eq 'rerank') { $model = Join-Path $runtime 'models/transformers/ms-marco-MiniLM-L-6-v2' }
if ($Task -eq 'whisper') { $model = Join-Path $runtime 'models/transformers/whisper-tiny' }
if ($Task -eq 'realtime') { $model = Join-Path $runtime 'models/transformers/qwen3-asr' }
if ($Task -eq 'decisions' -or ($DllSystemOne -and $Task -eq 'generation')) { $model = Join-Path $runtime 'models/transformers/qwen3-0.6b' }
if ($Task -eq 'fault') { $model = Join-Path $runtime 'models/transformers/tiny-moe-fixture' }
if ($Task -ne 'fault') {
    & (Join-Path $PSScriptRoot 'prepare-live-models.ps1') -VerifyPath ("models/transformers/" + (Split-Path $model -Leaf)) | Out-Null
}
if (!(Test-Path -LiteralPath "$model/config.json") -or !(Test-Path -LiteralPath $hermit)) { throw 'Model or Hermit build missing.' }
$listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
$listener.Start()
try { $port = $listener.LocalEndpoint.Port } finally { $listener.Stop() }
$linuxRoot = '/mnt/' + $root.Substring(0, 1).ToLowerInvariant() + $root.Substring(2).Replace('\', '/')
$linuxModel = "$linuxRoot/.tools/live-backends/models/transformers/$(Split-Path $model -Leaf)"
$pidFile = "/tmp/hermit-vllm-$port.pid"
$info = [Diagnostics.ProcessStartInfo]::new('wsl.exe')
$info.UseShellExecute = $false
$info.CreateNoWindow = $true
$info.RedirectStandardOutput = $true
$info.RedirectStandardError = $true
if ($Task -eq 'fault')
{
    $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
    $listener.Start()
    try { $peerPort = $listener.LocalEndpoint.Port } finally { $listener.Stop() }
    $listener.Start()
    try { $rpcPort = $listener.LocalEndpoint.Port } finally { $listener.Stop() }
    $peerInfo = [Diagnostics.ProcessStartInfo]::new('wsl.exe')
    $peerInfo.UseShellExecute = $false
    $peerInfo.CreateNoWindow = $true
    $peerInfo.RedirectStandardOutput = $true
    $peerInfo.RedirectStandardError = $true
    foreach ($arg in @('-d','Hermit-vLLM','-u','root','--','bash',"$linuxRoot/scripts/run-live-vllm.sh","$peerPort",$linuxModel,"/tmp/hermit-vllm-$peerPort.pid","$DevMode","$ScaleOut",$Task,'1',"$rpcPort",$FaultBackend)) { $peerInfo.ArgumentList.Add($arg) }
    $peer = [Diagnostics.Process]::Start($peerInfo)
    $peerOut = $peer.StandardOutput.ReadToEndAsync()
    $peerErr = $peer.StandardError.ReadToEndAsync()
}
$launchTask = if ($DllSystemOne -and $Task -eq 'generation') { 'decisions' }
    elseif ($DllResponses -and $Task -eq 'generation') { 'responses' } else { $Task }
if ($DllSleepLifecycle -and $Task -ne 'sleep-lifecycle') { throw 'DllSleepLifecycle requires the sleep-lifecycle task.' }
if ($DllPauseLifecycle -and $Task -ne 'pause-lifecycle') { throw 'DllPauseLifecycle requires the pause-lifecycle task.' }
if ($DllAdapters -and $Task -ne 'adapters') { throw 'DllAdapters requires the adapters task.' }
if (($DllScoreAliases -or $DllRerankAliases) -and $Task -ne 'rerank') { throw 'Score and rerank aliases require the rerank task.' }
if ($DllClassify -and $Task -ne 'rerank') { throw 'DllClassify requires the rerank task.' }
if ($DllRender -and (!$ScaleOut -or $Task -ne 'generation')) { throw 'DllRender requires the generation task with ScaleOut.' }
if ($DllWeightChecker -and $Task -ne 'weight-checker-reset') { throw 'DllWeightChecker requires the isolated weight-checker-reset task.' }
if ($DllScaleOut -and (!$ScaleOut -or $Task -ne 'generation')) { throw 'DllScaleOut requires the generation task with ScaleOut.' }
if ($DllControls -and $Task -ne 'controls') { throw 'DllControls requires the isolated controls task.' }
if ($DllControlExtras -and $Task -ne 'controls') { throw 'DllControlExtras requires the isolated controls task.' }
if ($DllWeightControl -and $Task -ne 'weight-control') { throw 'DllWeightControl requires the isolated weight-control task.' }
if ($DllCheckpoint -and $Task -ne 'checkpoint') { throw 'DllCheckpoint requires the isolated checkpoint task.' }
if ($DllDraftControl -and $Task -ne 'draft-control') { throw 'DllDraftControl requires the isolated draft-control task.' }
if ($DllPlugin -and $Task -ne 'plugin') { throw 'DllPlugin requires the isolated plugin task.' }
$launchArgs = @('-d', 'Hermit-vLLM', '-u', 'root', '--', 'bash', "$linuxRoot/scripts/run-live-vllm.sh", "$port", $linuxModel, $pidFile, "$DevMode", "$ScaleOut", $launchTask)
if ($Task -eq 'fault') { $launchArgs += @('0', "$rpcPort", $FaultBackend) }
else { $launchArgs += @('0', '29500', 'nixl_ep') }
$memoryUtilization = if ($Task -eq 'fault' -and !$PSBoundParameters.ContainsKey('GpuMemoryUtilization')) { 0.35 } else { $GpuMemoryUtilization }
$launchArgs += $memoryUtilization.ToString([Globalization.CultureInfo]::InvariantCulture)
$launchArgs += ($EnableAutoToolChoice.IsPresent -or $DllMessages.IsPresent).ToString()
foreach ($arg in $launchArgs) { $info.ArgumentList.Add($arg) }
$server = [Diagnostics.Process]::Start($info)
$stdout = $server.StandardOutput.ReadToEndAsync()
$stderr = $server.StandardError.ReadToEndAsync()
try
{
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    $ready = $false
    while ([DateTime]::UtcNow -lt $deadline -and !$server.HasExited)
    {
        try { $null = Invoke-RestMethod "http://127.0.0.1:$port/health" -TimeoutSec 3; $ready = $true; break }
        catch { Start-Sleep 2 }
    }
    if (!$ready)
    {
        if ($server.HasExited)
        {
            $diagnostic = $stderr.GetAwaiter().GetResult() + $stdout.GetAwaiter().GetResult()
            $categories = [regex]::Matches($diagnostic, '(?m)\b(?:[A-Za-z]+(?:Error|Exception)|OutOfMemoryError)\b') | ForEach-Object Value | Sort-Object -Unique
            if ($Task -eq 'fault' -and $peer.HasExited)
            {
                $diagnostic += $peerErr.GetAwaiter().GetResult() + $peerOut.GetAwaiter().GetResult()
            }
            $safeErrors = @('Free memory on device','is less than desired GPU memory utilization','not enough GPU memory','No available memory for the cache blocks','No available memory for the cache','KV cache','No space left on device','Failed to load','No such device','out of memory','Invalid device ordinal','NCCL is not available','not support','requires','must be','unrecognized','failed to','cannot','Cannot','Triton','CUDA','FlashAttention','FlashInfer','Gloo','NCCL','NIXL','connect_ranks','UCX','duplicate GPU','attention heads','vocab size','expert','SM version','data_parallel_rank','data_parallel_size','Fault tolerance','extra inputs are not permitted') | Where-Object { $diagnostic -match [regex]::Escape($_) }
            $rootCategories = [regex]::Matches($diagnostic, '(?im)^\s*(?:[A-Za-z.]*)(?:RuntimeError|ValueError|OSError|AssertionError|ImportError|ModuleNotFoundError):[^\r\n]*') | ForEach-Object { if ($_.Value -match '(?i)memory') { 'memory' } elseif ($_.Value -match '(?i)cuda|gpu') { 'gpu' } elseif ($_.Value -match '(?i)triton') { 'triton' } elseif ($_.Value -match '(?i)cache') { 'cache' } elseif ($_.Value -match '(?i)import|module') { 'dependency' } else { 'other' } } | Sort-Object -Unique
            $locations = [regex]::Matches($diagnostic, 'File "[^"\r\n]*[/\\]([A-Za-z_0-9]+\.py)", line (\d+), in ([A-Za-z_][A-Za-z_0-9]*)') | ForEach-Object { "$($_.Groups[1].Value):$($_.Groups[2].Value):$($_.Groups[3].Value)" } | Select-Object -Unique | Select-Object -Last 12
            throw "vLLM exited before readiness (exit $($server.ExitCode); categories: $($categories -join ', '); root categories: $($rootCategories -join ', '); locations: $($locations -join ', '); errors: $($safeErrors -join ' / '))."
        }
        throw 'vLLM readiness timed out.'
    }
    if ($CaptureOpenApi)
    {
        & (Join-Path $PSScriptRoot 'capture-live-openapi.ps1') -Backend vllm -Port $port
    }
    $oldPath = $env:PATH
    try
    {
        $env:PATH = (Join-Path $root '.tools/msys64/ucrt64/bin') + ';' + (Join-Path $root '.tools/msys64/usr/bin') + ';' + $oldPath
        if ($ProbeReadOnly)
        {
            $python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
            & $python (Join-Path $PSScriptRoot 'probe-live-readonly.py') vllm "$port" (Join-Path $root 'docs/BACKEND_WEB_API_COVERAGE.md') (Join-Path $runtime 'evidence/vllm-readonly.json') --hermit $hermit
            if ($LASTEXITCODE) { throw 'vLLM read-only probes failed.' }
        }
        if ($ProbeOperations)
        {
            $python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
            $group = @()
            $evidence = 'vllm-operations.json'
            if ($ScaleOut) { $group = @('--group', 'vllm-scale-out'); $evidence = 'vllm-scale-out-operations.json' }
            if ($Task -ne 'generation') { $group = @('--group', "vllm-$Task"); $evidence = "vllm-$Task-operations.json" }
            if ($ScoreAlias) { $group = @('--group', 'vllm-score-alias'); $evidence = 'vllm-score-alias-operations.json' }
            if ($RerankAliases) { $group = @('--group', 'vllm-rerank-aliases'); $evidence = 'vllm-rerank-aliases-operations.json' }
            if ($DllModels) { $group = @('--group', 'dll-live-models'); $evidence = 'vllm-dll-models-operations.json' }
            if ($DllChat) { $group = @('--group', 'dll-live-chat'); $evidence = 'vllm-dll-chat-operations.json' }
            if ($DllStream) { $group = @('--group', 'dll-live-stream'); $evidence = 'vllm-dll-stream-operations.json' }
            if ($DllTokenization) { $group = @('--group', 'dll-live-tokenization'); $evidence = 'vllm-dll-tokenization-operations.json' }
            if ($DllMessages) { $group = @('--group', 'dll-live-messages'); $evidence = 'vllm-dll-messages-operations.json' }
            if ($DllTokenCounts) { $group = @('--group', 'dll-live-token-counts'); $evidence = 'vllm-dll-token-counts-operations.json' }
            if ($DllGeneration) { $group = @('--group', 'dll-live-generation'); $evidence = 'vllm-dll-generation-operations.json' }
            if ($DllGenerationStream) { $group = @('--group', 'dll-live-generation-stream'); $evidence = 'vllm-dll-generation-stream-operations.json' }
            if ($DllSystemOne) { $group = @('--group', 'dll-live-systemone'); $evidence = 'vllm-dll-systemone-operations.json' }
            if ($DllPooling) {
                if ($Task -ne 'embedding') { throw 'DllPooling requires the embedding task.' }
                $group = @('--group', 'dll-live-vllm-pooling'); $evidence = 'vllm-dll-pooling-operations.json'
            }
            if ($DllDecisions) {
                if ($Task -ne 'decisions') { throw 'DllDecisions requires the decisions task.' }
                $group = @('--group', 'dll-live-vllm-decisions'); $evidence = 'vllm-dll-decisions-operations.json'
            }
            if ($DllScore) {
                if ($Task -ne 'rerank') { throw 'DllScore requires the rerank task.' }
                $group = @('--group', 'dll-live-vllm-score'); $evidence = 'vllm-dll-score-operations.json'
            }
            if ($DllGenerativeScore) {
                if ($Task -ne 'generative-score') { throw 'DllGenerativeScore requires the generative-score task.' }
                $group = @('--group', 'dll-live-vllm-generative-score'); $evidence = 'vllm-dll-generative-score-operations.json'
            }
            if ($DllCohere) {
                if ($Task -ne 'cohere') { throw 'DllCohere requires the cohere task.' }
                $group = @('--group', 'dll-live-vllm-cohere'); $evidence = 'vllm-dll-cohere-operations.json'
            }
            if ($DllWhisper) {
                if ($Task -ne 'whisper') { throw 'DllWhisper requires the whisper task.' }
                $group = @('--group', 'dll-live-vllm-whisper'); $evidence = 'vllm-dll-whisper-operations.json'
            }
            if ($DllRealtime) {
                if ($Task -ne 'realtime') { throw 'DllRealtime requires the realtime task.' }
                $group = @('--group', 'dll-live-vllm-realtime'); $evidence = 'vllm-dll-realtime-operations.json'
            }
            if ($DllServerCatalog) { $group = @('--group', 'dll-live-server-catalog'); $evidence = 'vllm-dll-server-catalog-operations.json' }
            if ($DllBatchChat) { $group = @('--group', 'dll-live-batch-chat'); $evidence = 'vllm-dll-batch-chat-operations.json' }
            if ($DllRerank) { $group = @('--group', 'dll-live-rerank'); $evidence = 'vllm-dll-rerank-operations.json' }
            if ($DllServerActions) { $group = @('--group', 'dll-live-server-actions'); $evidence = 'vllm-dll-server-actions-operations.json' }
            if ($DllBasic) { $group = @('--group', 'dll-live-vllm-basic'); $evidence = 'vllm-dll-basic-operations.json' }
if ($DllDocs) { $group = @('--group', 'dll-live-vllm-docs'); $evidence = 'vllm-dll-docs-operations.json' }
if ($DllControlExtras) { $group = @('--group', 'dll-live-vllm-control-extras'); $evidence = 'vllm-dll-control-extras-operations.json' }
if ($DllWeightControl) { $group = @('--group', 'dll-live-vllm-weight-control'); $evidence = 'vllm-dll-weight-control-operations.json' }
if ($DllCheckpoint) { $group = @('--group', 'dll-live-vllm-checkpoint'); $evidence = 'vllm-dll-checkpoint-operations.json' }
if ($DllDraftControl) { $group = @('--group', 'dll-live-vllm-draft-control'); $evidence = 'vllm-dll-draft-control-operations.json' }
if ($DllPlugin) { $group = @('--group', 'dll-live-vllm-plugin'); $evidence = 'vllm-dll-plugin-operations.json' }
            if ($DllSleepLifecycle) { $group = @('--group', 'dll-live-vllm-sleep-lifecycle'); $evidence = 'vllm-dll-sleep-lifecycle-operations.json' }
            if ($DllPauseLifecycle) { $group = @('--group', 'dll-live-vllm-pause-lifecycle'); $evidence = 'vllm-dll-pause-lifecycle-operations.json' }
            if ($DllAdapters) { $group = @('--group', 'dll-live-vllm-adapters'); $evidence = 'vllm-dll-adapters-operations.json' }
            if ($DllScoreAliases) { $group = @('--group', 'dll-live-vllm-score-aliases'); $evidence = 'vllm-dll-score-aliases-operations.json' }
            if ($DllRerankAliases) { $group = @('--group', 'dll-live-vllm-rerank-aliases'); $evidence = 'vllm-dll-rerank-aliases-operations.json' }
            if ($DllClassify) { $group = @('--group', 'dll-live-vllm-classify'); $evidence = 'vllm-dll-classify-operations.json' }
            if ($DllRender) { $group = @('--group', 'dll-live-vllm-render'); $evidence = 'vllm-dll-render-operations.json' }
            if ($DllWeightChecker) { $group = @('--group', 'dll-live-vllm-weight-checker'); $evidence = 'vllm-dll-weight-checker-operations.json' }
            if ($DllScaleOut) { $group = @('--group', 'dll-live-vllm-scale-out'); $evidence = 'vllm-dll-scale-out-operations.json' }
            if ($DllControls) { $group = @('--group', 'dll-live-vllm-controls'); $evidence = 'vllm-dll-controls-operations.json' }
            if ($DllDerender) { $group = @('--group', 'dll-live-derender'); $evidence = 'vllm-dll-derender-operations.json' }
            if ($DllResponses) { $group = @('--group', 'vllm-dll-responses'); $evidence = 'vllm-dll-responses-operations.json' }
            & $python (Join-Path $PSScriptRoot 'probe-live-operations.py') vllm "$port" $hermit (Join-Path $PSScriptRoot 'live-operation-cases.json') (Join-Path $runtime "evidence/$evidence") @group
            if ($LASTEXITCODE) { throw 'vLLM operation probes failed.' }
        }
        if ($Task -ne 'generation') { return }
        $common = @('--backend', 'vllm', '--backend-host', '127.0.0.1', '--backend-port', "$port", '--config', '')
        $models = & $hermit models list @common
        if ($LASTEXITCODE -or ($models -join '') -notmatch 'hermit-live') { throw 'vLLM models failed.' }
        $body = @{ model = 'hermit-live'; messages = @(@{ role = 'user'; content = 'Reply with OK.' }); max_tokens = 8; stream = $false }
        $response = & $hermit chat-completions create @common --request-json ($body | ConvertTo-Json -Depth 8 -Compress)
        if ($LASTEXITCODE -or !(($response -join '') | ConvertFrom-Json).choices) { throw 'vLLM chat failed.' }
        $body.stream = $true
        $stream = & $hermit chat-completions create @common --request-json ($body | ConvertTo-Json -Depth 8 -Compress)
        if ($LASTEXITCODE -or ($stream -join '') -notmatch '\[DONE\]') { throw 'vLLM streaming failed.' }
        $artifact = Join-Path $runtime 'vllm-test.txt'
        if ((Test-Path -LiteralPath $artifact) -or (Test-Path -LiteralPath "$artifact.chat.json")) { throw 'Test artifact already exists.' }
        try
        {
            $generated = & $hermit generate @common --generation-mode chat-completions --model hermit-live --prompt 'Reply with OK.' --max-tokens 256 --output-file $artifact --chat-file "$artifact.chat.json"
            $exitCode = $LASTEXITCODE
            if ($exitCode -or !(Test-Path -LiteralPath $artifact -PathType Leaf) -or !(Test-Path -LiteralPath "$artifact.chat.json" -PathType Leaf)) { throw 'vLLM generate failed to write output or chat history.' }
            $text = Get-Content -LiteralPath $artifact -Raw
            $history = Get-Content -LiteralPath "$artifact.chat.json" -Raw | ConvertFrom-Json
            if ([string]::IsNullOrWhiteSpace($text) -or $history[-1].role -ne 'assistant' -or $history[-1].content -ne $text) { throw 'vLLM generate returned no text or inconsistent chat history.' }
        }
        finally { foreach ($file in @($artifact, "$artifact.chat.json")) { if (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file } } }
        Write-Output 'vllm PASS health models chat stream generate'
    }
    finally { $env:PATH = $oldPath }
}
finally
{
    & wsl.exe -d Hermit-vLLM -u root -- bash "$linuxRoot/scripts/stop-live-vllm.sh" $pidFile | Out-Null
    if (!$server.WaitForExit(15000)) { $server.Kill($true); $server.WaitForExit() }
    $server.Dispose()
    if ($Task -eq 'fault')
    {
        & wsl.exe -d Hermit-vLLM -u root -- bash "$linuxRoot/scripts/stop-live-vllm.sh" "/tmp/hermit-vllm-$peerPort.pid" | Out-Null
        if (!$peer.WaitForExit(15000)) { $peer.Kill($true); $peer.WaitForExit() }
        $peer.Dispose()
    }
}
