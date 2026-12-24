[CmdletBinding()]
param(
    [ValidateSet('ollama', 'llama-cpp', 'koboldcpp', 'comfyui', 'stable-diffusion-webui', 'text-generation-webui', 'style-bert-vits2')][string[]]$Backend = @('ollama', 'llama-cpp', 'koboldcpp', 'comfyui', 'stable-diffusion-webui', 'text-generation-webui', 'style-bert-vits2'),
    [string]$LlamaModel = 'LLM/GGUF/Text/Gemma-4/Base/gemma-4-E4B-it-Q4_K_M.gguf',
    [string]$OllamaModel = 'qwen2.5vl:7b',
    [string]$EmbeddingModel = 'embeddings/nomic-embed-text-v1.5.Q8_0.gguf',
    [string]$BuildDirectory = 'build-network',
    [ValidateSet('1.127', '1.127.1')][string]$KoboldVersion = '1.127',
    [switch]$CaptureOpenApi,
    [switch]$ProbeReadOnly,
    [switch]$ProbeOperations,
    [switch]$StyleEditor,
    [switch]$StyleExtension,
    [switch]$StyleNativeTransport,
    [switch]$StyleAudioAlias,
    [switch]$StyleDllSynthesis,
    [switch]$DllModels,
    [switch]$DllChat,
    [switch]$TextGenImages,
    [switch]$TextGenTokenCount,
    [switch]$TextGenCatalog,
    [switch]$ComfyAssets,
    [switch]$FimModel,
    [switch]$RerankModel,
    [switch]$LlamaTools,
    [switch]$LlamaMetrics,
    [switch]$LlamaCatalog,
    [switch]$LlamaAliases,
    [switch]$LlamaTtsAlias,
    [switch]$LlamaAudioAlias,
    [switch]$LlamaRerankAliases,
    [switch]$LlamaVertex,
    [switch]$LlamaProxy,
    [switch]$LlamaProxyPublic,
    [switch]$LlamaProxyDisabled,
    [switch]$LlamaTasks,
    [switch]$LlamaAudio,
    [switch]$LlamaStreamAudio,
    [switch]$LlamaTts,
    [switch]$LlamaSession,
    [switch]$LlamaSessionOffset,
    [switch]$LlamaControl,
    [switch]$LlamaRouter,
    [switch]$LlamaRouterLifecycle,
    [switch]$LlamaDownload,
    [switch]$LlamaDownloadEvents,
    [switch]$LlamaDownloadInterrupt,
    [switch]$LlamaSidecar,
    [switch]$StableDiffusionUi,
    [switch]$StableDiffusionKoboldBatchClient,
    [switch]$StableDiffusionOptionsMethods,
    [switch]$StableDiffusionGradio,
    [switch]$StableDiffusionExtension,
    [switch]$StableDiffusionTraining,
    [switch]$StableDiffusionAuth,
    [switch]$StableDiffusionControls,
    [switch]$StableDiffusionStop,
    [switch]$StableDiffusionKill,
    [switch]$StableDiffusionRestart,
    [switch]$StableDiffusionInterrogate,
    [switch]$CurrentOllama,
    [switch]$OllamaCatalog,
    [switch]$OllamaDecision,
    [switch]$OllamaAccountLocal,
    [switch]$OllamaWebOffline,
    [switch]$OllamaTools,
    [switch]$OllamaCompact,
    [switch]$OllamaPull,
    [switch]$OllamaHead,
    [switch]$OllamaAudio,
    [switch]$KoboldUtilities,
    [switch]$KoboldAuthenticatedGeneration,
    [switch]$KoboldMcpReal,
    [switch]$KoboldAliases,
    [switch]$KoboldModelAliases,
    [switch]$KoboldAudioAlias,
    [switch]$KoboldImageAliases,
    [switch]$KoboldViewAliases,
    [switch]$KoboldFeatures,
    [switch]$KoboldImages,
    [switch]$KoboldBatchUnavailable,
    [switch]$KoboldAudio,
    [switch]$KoboldMusic,
    [switch]$KoboldTranscribeMusic,
    [switch]$KoboldVision,
    [switch]$KoboldEmbedding,
    [switch]$KoboldShutdown,
    [switch]$ComfyUsers,
    [switch]$ComfyStatic,
    [switch]$ComfyExtension,
    [switch]$ComfyAgent,
    [switch]$ComfyDeploySummary,
    [int]$TimeoutSeconds = 240
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$localModels = Join-Path $root '.tools/live-backends/models'
$modelSource = if (Test-Path -LiteralPath $localModels -PathType Container) { $localModels } else { $env:MODELS_DIRECTORY }
if (!$modelSource) { throw 'Project-local models or MODELS_DIRECTORY is required.' }
$models = (Resolve-Path -LiteralPath $modelSource).Path
$build = [IO.Path]::GetFullPath((Join-Path $root $BuildDirectory))
if (!$build.StartsWith($root + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) { throw 'Build directory must be inside the project.' }
$hermit = Join-Path $build 'hermit.exe'
if (!(Test-Path -LiteralPath $hermit -PathType Leaf)) { throw 'Build Hermit with build.ps1 first.' }
$msys = Join-Path $root '.tools/msys64'
$runtimePath = (Join-Path $msys 'ucrt64/bin') + ';' + (Join-Path $msys 'usr/bin') + ';' + $env:PATH
$oldKcppPassword = $env:HERMIT_LIVE_KCPP_PASSWORD
$oldKcppAdminPassword = $env:HERMIT_LIVE_KCPP_ADMINPASSWORD
$runtime = Join-Path $root '.tools/live-backends'
$llama = Join-Path $runtime 'llama-b13603/bin/llama-server.exe'
            $kobold = Join-Path $runtime "koboldcpp-v$KoboldVersion/koboldcpp-nocuda.exe"
$comfy = Join-Path $runtime 'comfyui'
$sd = Join-Path $runtime 'stable-diffusion-webui'

function Start-LiveProcess($Executable, [string[]]$Arguments, $Environment = @{}, $WorkingDirectory = $root)
{
    $info = [Diagnostics.ProcessStartInfo]::new($Executable)
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.WorkingDirectory = $WorkingDirectory
    foreach ($argument in $Arguments) { $info.ArgumentList.Add($argument) }
    foreach ($key in $Environment.Keys) { $info.Environment[$key] = $Environment[$key] }
    $process = [Diagnostics.Process]::Start($info)
    return @{ Process = $process; Out = $process.StandardOutput.ReadToEndAsync(); Err = $process.StandardError.ReadToEndAsync() }
}
function Stop-LiveProcess($Job)
{
    if ($null -eq $Job) { return }
    try
    {
        if (!$Job.Process.HasExited) { $Job.Process.Kill($true); $Job.Process.WaitForExit() }
    }
    finally { $Job.Process.Dispose() }
}
function Invoke-LiveHermit([string[]]$Arguments)
{
    $job = Start-LiveProcess $hermit $Arguments @{ PATH = $runtimePath }
    try
    {
        if (!$job.Process.WaitForExit($TimeoutSeconds * 1000)) { throw 'Hermit operation timed out.' }
        $out = $job.Out.GetAwaiter().GetResult()
        if ($job.Process.ExitCode -ne 0)
        {
            $diagnostic = $job.Err.GetAwaiter().GetResult().Trim()
            throw "Hermit operation failed (exit $($job.Process.ExitCode)): $diagnostic"
        }
        return $out
    }
    finally { Stop-LiveProcess $job }
}
function Get-FreePort
{
    $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
    $listener.Start()
    try { return $listener.LocalEndpoint.Port } finally { $listener.Stop() }
}
function Initialize-OllamaStore([string]$Model = $OllamaModel)
{
    $source = Join-Path $models 'ollama'
    $store = Join-Path $runtime 'ollama-models'
    $parts = $Model.Split(':')
    if ($parts.Count -ne 2 -or $parts[0] -notmatch '^[a-zA-Z0-9._-]+$' -or $parts[1] -notmatch '^[a-zA-Z0-9._-]+$') { throw 'Use a local model:tag name.' }
    $relative = "manifests/registry.ollama.ai/library/$($parts[0])/$($parts[1])"
    $manifest = Join-Path $source $relative
    $metadata = Get-Content -Raw -LiteralPath $manifest | ConvertFrom-Json
    $blobDir = Join-Path $store 'blobs'
    $targetManifest = Join-Path $store $relative
    $null = New-Item -ItemType Directory -Force -Path $blobDir, (Split-Path $targetManifest)
    foreach ($item in @($metadata.config) + @($metadata.layers))
    {
        if ($item.digest -notmatch '^sha256:[0-9a-f]{64}$') { throw 'Invalid model digest.' }
        $blob = $item.digest.Replace(':', '-')
        $from = Join-Path (Join-Path $source 'blobs') $blob
        $to = Join-Path $blobDir $blob
        if (!(Test-Path -LiteralPath $to) -or (Get-Item -LiteralPath $to).Length -ne $item.size)
        {
            Copy-Item -LiteralPath $from -Destination $to -Force
            if ((Get-Item -LiteralPath $to).Length -ne $item.size) { throw 'Model copy size mismatch.' }
        }
    }
    Copy-Item -LiteralPath $manifest -Destination $targetManifest -Force
    return $store
}
$failures = 0
foreach ($name in $Backend)
{
    $server = $null
    $runDir = $null
    $step = 'startup'
    try
    {
        $port = Get-FreePort
        if ($name -eq 'ollama')
        {
            $exe = Join-Path $runtime $(if ($OllamaCatalog -or $CurrentOllama -or $OllamaDecision -or $OllamaTools -or $OllamaCompact -or $OllamaAccountLocal -or $OllamaWebOffline) { 'ollama-v0.40.24/ollama.exe' } else { 'ollama/ollama.exe' })
            if (!(Test-Path -LiteralPath $exe -PathType Leaf)) { throw 'Project-local Ollama runtime unavailable.' }
            $store = if ($OllamaAudio -or $OllamaCompact -or $OllamaTools) { Join-Path $runtime 'models/ollama' } else { Initialize-OllamaStore }
            if ($OllamaDecision) { $null = Initialize-OllamaStore 'tev1:0.8b-q8_0' }
            $ollamaEnv = @{ OLLAMA_HOST = "127.0.0.1:$port"; OLLAMA_MODELS = $store }
            if ($OllamaAudio -or $OllamaCompact -or $OllamaAccountLocal -or $OllamaWebOffline) { $ollamaEnv.OLLAMA_NO_CLOUD = '1' }
            $server = Start-LiveProcess $exe @('serve') $ollamaEnv
            $model = $OllamaModel
        }
        elseif ($name -eq 'llama-cpp')
        {
            $modelPath = if ($FimModel -and $name -eq 'llama-cpp') { Join-Path $runtime 'models/transformers/qwen-coder-0.5b-q4.gguf' } else { Join-Path $models $LlamaModel }
            if ($RerankModel -or $LlamaRerankAliases) { $modelPath = Join-Path $runtime 'models/transformers/bge-reranker-v2-m3-Q4_K_M.gguf' }
            if (!(Test-Path -LiteralPath $llama -PathType Leaf) -or !(Test-Path -LiteralPath $modelPath -PathType Leaf)) { throw 'llama.cpp executable or model unavailable.' }
            $model = 'hermit-live'
            if ($LlamaRouter -or $LlamaRouterLifecycle -or $LlamaDownload -or $LlamaDownloadEvents -or $LlamaDownloadInterrupt -or $LlamaSidecar)
            {
                $runDir = Join-Path $runtime ('llama-run-' + [guid]::NewGuid().ToString('N'))
                New-Item -ItemType Directory -Path "$runDir/hermit-live" -Force | Out-Null
                New-Item -ItemType HardLink -Path "$runDir/hermit-live/model.gguf" -Target $modelPath | Out-Null
                $server = Start-LiveProcess $llama @('--models-dir', $runDir, '--host', '127.0.0.1', '--port', "$port", '--ctx-size', '2048', '--parallel', '1', '--n-gpu-layers', '0', '--metrics') @{ LLAMA_CACHE = (Join-Path $runDir 'cache') }
            }
            else
            {
                $runDir = Join-Path $runtime ('llama-run-' + [guid]::NewGuid().ToString('N'))
                New-Item -ItemType Directory -Path $runDir | Out-Null
                $pooling = if ($RerankModel -or $LlamaRerankAliases) { 'rank' } else { 'last' }
                $llamaArgs = @('--model', $modelPath, '--alias', $model, '--host', '127.0.0.1', '--port', "$port", '--ctx-size', '2048', '--parallel', '1', '--n-gpu-layers', '0', '--pooling', $pooling, '--reasoning', 'off', '--metrics', '--props', '--slot-save-path', $runDir)
                if ($RerankModel -or $LlamaRerankAliases) { $llamaArgs += '--reranking' }
                if ($LlamaTools) { $llamaArgs += @('--tools', 'get_info,exec_shell_command') }
                if ($LlamaTasks) { $llamaArgs += @('--tools', 'exec_shell_command') }
                if ($LlamaAudio -or $LlamaAudioAlias)
                {
                    $modelPath = Join-Path $runtime 'models/llama-audio/Qwen3-ASR-0.6B-Q8_0.gguf'
                    $projector = Join-Path $runtime 'models/llama-audio/mmproj-Qwen3-ASR-0.6B-Q8_0.gguf'
                    if (!(Test-Path -LiteralPath $modelPath) -or !(Test-Path -LiteralPath $projector)) { throw 'Audio models unavailable.' }
                    $llamaArgs[1] = $modelPath
                    $llamaArgs += @('--mmproj', $projector, '--no-mmproj-offload')
                }
                if ($LlamaStreamAudio -or $LlamaTts -or $LlamaTtsAlias)
                {
                    $poolingIndex = [array]::IndexOf($llamaArgs, '--pooling')
                    $llamaArgs = @($llamaArgs[0..($poolingIndex - 1)]) + @($llamaArgs[($poolingIndex + 2)..($llamaArgs.Count - 1)])
                    $folder = if ($LlamaStreamAudio) { 'llama-stream-audio' } else { 'llama-tts' }
                    $modelFile = if ($LlamaStreamAudio) { 'LFM3-Audio-2B-Q4_0.gguf' } else { 'Kokoro-82M-F32.gguf' }
                    $projectorFile = if ($LlamaStreamAudio) { 'mmproj-LFM3-Audio-2B-Q4_0.gguf' } else { 'mmproj-Kokoro-82M-F16.gguf' }
                    $modelFilePath = Join-Path $runtime "models/$folder/$modelFile"
                    $projectorPath = Join-Path $runtime "models/$folder/$projectorFile"
                    if (!(Test-Path -LiteralPath $modelFilePath) -or !(Test-Path -LiteralPath $projectorPath)) { throw 'Audio models unavailable.' }
                    $llamaArgs[1] = $modelFilePath
                    $llamaArgs += @('--mmproj', $projectorPath, '--no-mmproj-offload')
                }
                if ($LlamaProxy) { $llamaArgs += @('--ui-mcp-proxy', '--ui-mcp-proxy-allow-private-urls') }
                if ($LlamaProxyPublic) { $llamaArgs += '--ui-mcp-proxy' }
                if ($LlamaVertex) { $server = Start-LiveProcess $llama $llamaArgs @{ AIP_MODE = 'PREDICTION'; AIP_HTTP_PORT = "$port"; AIP_PREDICT_ROUTE = '/predict' } }
                else { $server = Start-LiveProcess $llama $llamaArgs }
            }
        }
        elseif ($name -eq 'koboldcpp')
        {
            $modelPath = Join-Path $models $LlamaModel
            if (!(Test-Path -LiteralPath $kobold -PathType Leaf) -or !(Test-Path -LiteralPath $modelPath -PathType Leaf)) { throw 'KoboldCpp executable or model unavailable.' }
            $model = 'hermit-live'
            $koboldArgs = @('--model', $modelPath, '--host', '127.0.0.1', '--port', "$port", '--contextsize', '2048', '--usecpu', '--threads', '4', '--skiplauncher', '--quiet')
            if ($KoboldAuthenticatedGeneration)
            {
                $kcppPassword = [Convert]::ToHexString([Security.Cryptography.RandomNumberGenerator]::GetBytes(32))
                $env:HERMIT_LIVE_KCPP_PASSWORD = $kcppPassword
                $koboldArgs += @('--password', $kcppPassword)
            }
            $koboldEnvironment = @{}
            if ($KoboldFeatures)
            {
                $kcppAdminPassword = [Convert]::ToHexString([Security.Cryptography.RandomNumberGenerator]::GetBytes(32))
                $env:HERMIT_LIVE_KCPP_ADMINPASSWORD = $kcppAdminPassword
                $koboldEnvironment.KCPP_ADMINPASSWORD = $kcppAdminPassword
            }
            if ($KoboldMusic -or $KoboldTranscribeMusic)
            {
                $musicDir = Join-Path $runtime 'models/kobold-music'
                if ($KoboldMusic)
                {
                    foreach ($file in @('acestep-5Hz-lm-0.6B-BF16.gguf', 'Ace-Qwen3-Embedding-0.6B-Q8_0.gguf', 'acestep-v15-sftturbo50-Q8_0.gguf', 'ace-vae-BF16.gguf'))
                    { if (!(Test-Path -LiteralPath (Join-Path $musicDir $file))) { throw 'Music model unavailable.' } }
                    $koboldArgs += @('--musicllm', (Join-Path $musicDir 'acestep-5Hz-lm-0.6B-BF16.gguf'), '--musicembeddings', (Join-Path $musicDir 'Ace-Qwen3-Embedding-0.6B-Q8_0.gguf'), '--musicdiffusion', (Join-Path $musicDir 'acestep-v15-sftturbo50-Q8_0.gguf'), '--musicvae', (Join-Path $musicDir 'ace-vae-BF16.gguf'))
                }
                else
                {
                    $sheet = Join-Path $musicDir 'yue2/sheetsage2-orig.gguf'
                    if (!(Test-Path -LiteralPath $sheet)) { throw 'Music transcription model unavailable.' }
                    $koboldArgs += @('--transcribemodel', $sheet)
                }
            }
            if ($KoboldUtilities -or $KoboldMcpReal)
            {
                $runDir = Join-Path $runtime ('kobold-run-' + [guid]::NewGuid().ToString('N'))
                $null = New-Item -ItemType Directory -Path $runDir -Force
                $python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
                $fixture = Join-Path $PSScriptRoot 'live-kobold-mcp-fixture.py'
                $config = Join-Path $runDir 'mcp.json'
                $mcpCommand = $python
                $mcpArgs = @($fixture)
                if ($KoboldMcpReal)
                {
                    $mcpCommand = (Get-Command node.exe).Source
                    $mcpArgs = @((Join-Path $runtime 'mcp-everything/node_modules/@modelcontextprotocol/server-everything/dist/index.js'), 'stdio')
                    if (!(Test-Path -LiteralPath $mcpArgs[0])) { throw 'Official MCP server package missing.' }
                }
                @{ mcpServers = @{ hermit = @{ command = $mcpCommand; args = $mcpArgs } } } |
                    ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $config -Encoding utf8NoBOM
                $koboldArgs += @('--mcpfile', $config)
            }
            if ($KoboldFeatures)
            {
                $runDir = Join-Path $runtime ('kobold-run-' + [guid]::NewGuid().ToString('N'))
                $null = New-Item -ItemType Directory -Path (Join-Path $runDir 'admin') -Force
                $koboldArgs += @('--admin', '--admindir', (Join-Path $runDir 'admin'), '--multiplayer', '--savedatafile', (Join-Path $runDir 'saves.db'))
            }
            if ($KoboldEmbedding)
            {
                $embed = Join-Path $models $EmbeddingModel
                if (!(Test-Path -LiteralPath $embed)) { throw 'Embedding model unavailable.' }
                $koboldArgs += @('--embeddingsmodel', $embed)
            }
            if ($KoboldImages -or $KoboldImageAliases -or $KoboldViewAliases -or $KoboldBatchUnavailable)
            {
                $imageModel = Join-Path $runtime 'models/checkpoints/sd15-fp16.safetensors'
                if (!(Test-Path -LiteralPath $imageModel)) { throw 'Image checkpoint unavailable.' }
                $upscaler = Join-Path $models 'kobold-vision/RealESRGAN_x4plus.safetensors'
                $koboldArgs += @('--sdmodel', $imageModel, '--sdthreads', '4', '--sdclamped', '512')
                if (Test-Path -LiteralPath $upscaler) { $koboldArgs += @('--sdupscaler', $upscaler) }
            }
            if ($KoboldVision)
            {
                $vision = Join-Path $models 'kobold-vision/Gemma-4-E4B-Uncensored-HauhauCS-Aggressive-Q8_K_P.gguf'
                $projector = Join-Path $models 'kobold-vision/mmproj-Gemma-4-E4B-Uncensored-HauhauCS-Aggressive-f16.gguf'
                if (!(Test-Path -LiteralPath $vision) -or !(Test-Path -LiteralPath $projector)) { throw 'Vision models unavailable.' }
                $koboldArgs = @('--model', $vision, '--mmproj', $projector, '--host', '127.0.0.1', '--port', "$port", '--contextsize', '2048', '--usecpu', '--threads', '4', '--skiplauncher', '--quiet')
            }
            if ($KoboldAudio -or $KoboldAudioAlias)
            {
                $whisper = Join-Path $runtime 'models/kobold-audio/whisper-tiny.en-q5_1.bin'
                $tts = Join-Path $runtime 'models/kobold-audio/Kokoro_no_espeak_Q4.gguf'
                if (!(Test-Path -LiteralPath $whisper) -or !(Test-Path -LiteralPath $tts)) { throw 'Audio models unavailable.' }
                $koboldArgs += @('--whispermodel', $whisper, '--ttsmodel', $tts, '--ttsthreads', '4')
            }
            if ($KoboldShutdown) { $koboldArgs += '--singleinstance' }
            $server = Start-LiveProcess $kobold $koboldArgs $koboldEnvironment
        }
        elseif ($name -eq 'style-bert-vits2')
        {
            $style = Join-Path $runtime 'style-bert-vits2'
            $python = Join-Path $style '.venv/Scripts/python.exe'
            if (!(Test-Path -LiteralPath $python)) { throw 'Style-Bert environment unavailable.' }
            $runDir = Join-Path $runtime ('style-run-' + [guid]::NewGuid().ToString('N'))
            New-Item -ItemType Directory -Path "$runDir/configs" -Force | Out-Null
            $paths = (Get-Content -Raw -LiteralPath (Join-Path $style 'configs/default_paths.yml')) -replace 'assets_root: model_assets', "assets_root: '$($style.Replace('\', '/'))/model_assets'" -replace 'dataset_root: Data', "dataset_root: '$($runDir.Replace('\', '/'))/Data'"
            [IO.File]::WriteAllText("$runDir/configs/paths.yml", $paths)
            Copy-Item -LiteralPath (Join-Path $style 'dict_data') -Destination $runDir -Recurse
            $config = (Get-Content -Raw -LiteralPath (Join-Path $style 'default_config.yml')) -replace 'port: 5000', "port: $port" -replace 'origins:\s*\r?\n\s*- "\*"', 'origins: []'
            [IO.File]::WriteAllText("$runDir/config.yml", $config)
            $styleArguments = @((Join-Path $root 'scripts/run-live-style-bert.py'), $style)
            if ($StyleEditor) { $styleArguments += "$port" }
            $server = Start-LiveProcess $python $styleArguments @{ PYTHONPATH = $style; HF_HUB_OFFLINE = '1'; TRANSFORMERS_OFFLINE = '1'; HERMIT_LIVE_STYLE_EXTENSION = $(if ($StyleExtension) { '1' } else { '0' }) } $runDir
        }
        elseif ($name -eq 'text-generation-webui')
        {
            $app = Join-Path $runtime 'textgen-v4.9/textgen-4.9/app'
            $python = Join-Path $app 'portable_env/python.exe'
            $modelPath = Join-Path $models $LlamaModel
            if (!(Test-Path -LiteralPath $python) -or !(Test-Path -LiteralPath $modelPath)) { throw 'TextGen environment or model unavailable.' }
            $runDir = Join-Path $runtime ('textgen-run-' + [guid]::NewGuid().ToString('N'))
            New-Item -ItemType Directory -Path $runDir | Out-Null
            $characters = Join-Path $runDir 'characters'
            New-Item -ItemType Directory -Path $characters | Out-Null
            Copy-Item -LiteralPath (Join-Path $app '../user_data/characters/Assistant.yaml') -Destination $characters
            $model = Split-Path $modelPath -Leaf
            $textgenArgs = @((Join-Path $root 'scripts/run-live-textgen.py'), '--portable', '--api', '--nowebui', '--api-port', "$port", '--cpu', '--loader', 'llama.cpp', '--model-dir', (Split-Path $modelPath -Parent), '--model', $model, '--user-data-dir', $runDir)
            if ($TextGenImages)
            {
                $imageModel = Join-Path $runtime 'models/omni-sdxl-converted'
                if (!(Test-Path -LiteralPath (Join-Path $imageModel 'model_index.json'))) { throw 'Converted SDXL model unavailable.' }
                $textgenArgs += @('--image-model', $imageModel, '--image-dtype', 'bfloat16')
            }
            $server = Start-LiveProcess $python $textgenArgs @{ PYTHONUTF8 = '1' } $app
        }
        elseif ($name -eq 'comfyui')
        {
            $python = Join-Path $comfy '.venv/Scripts/python.exe'
            $main = Join-Path $comfy 'main.py'
            if (!(Test-Path -LiteralPath $python) -or !(Test-Path -LiteralPath $main)) { throw 'ComfyUI environment unavailable.' }
            $runDir = Join-Path $runtime ('comfy-run-' + [guid]::NewGuid().ToString('N'))
            New-Item -ItemType Directory -Path $runDir | Out-Null
            $null = New-Item -ItemType Directory -Path (Join-Path $runDir 'default/workflows') -Force
            $config = Join-Path $runDir 'models.yaml'
            $comfyModels = if ($ComfyAssets -or $ComfyUsers) { Join-Path $runDir 'models' } else { $models }
            if ($ComfyAssets -or $ComfyUsers) { $null = New-Item -ItemType Directory -Path $comfyModels }
            if ($ComfyUsers)
            {
                $checkpointDir = Join-Path $comfyModels 'checkpoints'
                $null = New-Item -ItemType Directory -Path $checkpointDir
                $header = [Text.Encoding]::UTF8.GetBytes('{"__metadata__":{"description":"hermit fixture"}}')
                $bytes = [BitConverter]::GetBytes([long]$header.Length) + $header
                [IO.File]::WriteAllBytes((Join-Path $checkpointDir 'hermit.safetensors'), $bytes)
                [IO.File]::WriteAllBytes((Join-Path $checkpointDir 'hermit.preview.png'), [Convert]::FromBase64String('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGP4z8AAAAMBAQDJ/pLvAAAAAElFTkSuQmCC'))
            }
            $modelPaths = @{ base_path = $comfyModels.Replace('\', '/'); checkpoints = 'checkpoints'; vae = 'vae'; loras = 'loras' }
            if ($ComfyUsers) { $modelPaths.is_default = $true }
            @{ hermit = $modelPaths } |
                ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $config -Encoding utf8NoBOM
            $assetArgs = if ($ComfyAssets) { @('--enable-assets', '--enable-asset-hashing') } else { @() }
            if ($ComfyUsers) { $assetArgs += '--multi-user' }
            if ($ComfyStatic)
            {
                $node = Join-Path $runDir 'custom_nodes/hermit_fixture'
                $null = New-Item -ItemType Directory -Path (Join-Path $node 'example_workflows') -Force
                Set-Content -LiteralPath (Join-Path $node '__init__.py') -Value 'NODE_CLASS_MAPPINGS = {}' -Encoding utf8NoBOM
                Set-Content -LiteralPath (Join-Path $node 'example_workflows/hermit.json') -Value '{}' -Encoding utf8NoBOM
                $assetArgs += @('--base-directory', $runDir, '--whitelist-custom-nodes', 'hermit_fixture')
            }
            if ($ComfyExtension)
            {
                $node = Join-Path $runDir 'custom_nodes/hermit_fixture'
                $null = New-Item -ItemType Directory -Path $node -Force
                Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'fixtures/comfyui-hermit-node.py') -Destination (Join-Path $node '__init__.py')
                $assetArgs += @('--base-directory', $runDir, '--whitelist-custom-nodes', 'hermit_fixture')
            }
            $comfyEnv = @{}
            if ($ComfyAgent)
            {
                $packages = Join-Path $runtime 'comfy-agent-packages'
                if (!(Test-Path -LiteralPath $packages)) { throw 'Install the project-local Comfy agent first.' }
                $assetArgs += '--enable-agent'
                $comfyEnv = @{ PYTHONPATH = $packages; COMFY_BIN = (Join-Path $packages 'bin/comfy-cli-slim.exe'); AGENT_NODE_BIN = (Join-Path $packages 'comfy_agent_node/_bin/node.exe'); AGENT_NODE_AUTOINSTALL = 'false'; DO_NOT_TRACK = '1'; POSTHOG_DISABLED = '1' }
            }
            $offlineArgs = if ($ComfyDeploySummary) { @() } else { @('--offline') }
            if ($ComfyDeploySummary) { $comfyEnv = @{ HF_HUB_OFFLINE = '1'; HF_HUB_DISABLE_TELEMETRY = '1'; DO_NOT_TRACK = '1'; POSTHOG_DISABLED = '1' } }
            $server = Start-LiveProcess $python (@($main, '--listen', '127.0.0.1', '--port', "$port", '--cpu', '--disable-auto-launch', '--disable-all-custom-nodes') + $offlineArgs + @('--extra-model-paths-config', $config, '--output-directory', $runDir, '--input-directory', $runDir, '--user-directory', $runDir) + $assetArgs) $comfyEnv
        }
        else
        {
            $python = Join-Path $sd '.venv/Scripts/python.exe'
            $launch = Join-Path $sd 'launch.py'
            $checkpoint = if ($StableDiffusionControls -or $StableDiffusionInterrogate -or $StableDiffusionTraining -or $StableDiffusionKoboldBatchClient) { Join-Path $runtime 'models/checkpoints/sd15-fp16.safetensors' } else { Join-Path $models 'checkpoints/sd_xl_base_1.0.safetensors' }
            if (!(Test-Path -LiteralPath $python) -or !(Test-Path -LiteralPath $checkpoint)) { throw 'Stable Diffusion environment or checkpoint unavailable.' }
            $runDir = Join-Path $runtime ('sd-run-' + [guid]::NewGuid().ToString('N'))
            New-Item -ItemType Directory -Path $runDir | Out-Null
            if ($StableDiffusionUi) { [IO.File]::WriteAllText((Join-Path $runDir 'config.json'), '{"auto_launch_browser":"Disabled"}') }
            $sdStopArgs = if ($StableDiffusionStop -or $StableDiffusionKill -or $StableDiffusionRestart) { @('--api-server-stop') } else { @() }
            $sdIsolation = if ($StableDiffusionControls -or $StableDiffusionTraining) { $null = New-Item -ItemType Directory -Path (Join-Path $runDir 'hypernetworks'), (Join-Path $runDir 'embeddings'); @('--hypernetwork-dir', (Join-Path $runDir 'hypernetworks'), '--embeddings-dir', (Join-Path $runDir 'embeddings')) } else { @() }
            if ($StableDiffusionInterrogate) { $sdIsolation += @('--clip-models-path', (Join-Path $runtime 'sd-interrogate/CLIP')) }
            $sdMode = if ($StableDiffusionUi -or $StableDiffusionOptionsMethods -or $StableDiffusionGradio -or $StableDiffusionExtension -or $StableDiffusionAuth) { @() } else { @('--nowebui') }
            $sdExtensions = @('--disable-all-extensions')
            if ($StableDiffusionExtension)
            {
                $extension = Join-Path $runDir 'extensions/hermit-fixture/scripts'
                $null = New-Item -ItemType Directory -Path $extension -Force
                Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'fixtures/stable-diffusion-hermit-extension.py') -Destination (Join-Path $extension 'fixture.py')
                $sdExtensions = @()
            }
            if ($StableDiffusionGradio -or $StableDiffusionExtension) { [IO.File]::WriteAllText((Join-Path $runDir 'config.json'), '{"auto_launch_browser":"Disabled"}') }
            if ($StableDiffusionAuth -or $StableDiffusionUi)
            {
                [IO.File]::WriteAllText((Join-Path $runDir 'config.json'), '{"auto_launch_browser":"Disabled"}')
                $sdMode += @('--gradio-auth', 'hermit-probe:local-fixture')
            }
            $sdModels = if ($StableDiffusionInterrogate) { Join-Path $runtime 'sd-interrogate' } else { Join-Path $sd 'models' }
            $sdWorkingDirectory = $root
            if ($StableDiffusionInterrogate)
            {
                $sdWorkingDirectory = $runDir
                Copy-Item -LiteralPath (Join-Path $runtime 'sd-interrogate/categories') -Destination (Join-Path $runDir 'interrogate') -Recurse
            }
            $sdEnv = @{ PYTHONNOUSERSITE = '1' }
            if ($StableDiffusionRestart)
            {
                if (Test-Path -LiteralPath (Join-Path $sd 'tmp/restart')) { throw 'A restart marker already exists.' }
                $sdEnv.SD_WEBUI_RESTART = '1'
            }
            $server = Start-LiveProcess $python (@($launch, '--skip-install', '--skip-torch-cuda-test', '--no-download-sd-model', '--api', '--server-name', '127.0.0.1', '--port', "$port", '--use-cpu', 'all', '--no-half', '--precision', 'full', '--data-dir', $runDir, '--models-dir', $sdModels, '--ckpt', $checkpoint) + $sdExtensions + $sdMode + $sdIsolation + $sdStopArgs) $sdEnv $sdWorkingDirectory
        }
        $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
        $ready = $false
        while ([DateTime]::UtcNow -lt $deadline -and !$server.Process.HasExited)
        {
            try
            {
                $route = if ($name -eq 'ollama') { '/api/version' } elseif ($name -eq 'koboldcpp') { '/ping' } elseif ($name -eq 'comfyui') { '/system_stats' } elseif ($name -eq 'stable-diffusion-webui') { '/sdapi/v1/progress' } elseif ($name -eq 'text-generation-webui') { '/v1/models' } elseif ($name -eq 'style-bert-vits2') { if ($StyleEditor) { '/api/version' } else { '/models/info' } } else { '/health' }
                $readiness = Invoke-RestMethod "http://127.0.0.1:$port$route" -TimeoutSec 3
                $ready = $true
                break
            }
            catch { Start-Sleep -Seconds 1 }
        }
        if (!$ready)
        {
            if ($server.Process.HasExited)
            {
                $errorText = $server.Err.GetAwaiter().GetResult() + $server.Out.GetAwaiter().GetResult()
                $types = [regex]::Matches($errorText, '(?m)^([A-Za-z_][A-Za-z0-9_.]*(?:Error|Exception))(?=:|\s*$)')
                if ($types.Count) { throw "Backend exited with $($types[$types.Count - 1].Groups[1].Value)." }
                throw "Backend exited with code $($server.Process.ExitCode)."
            }
            throw 'Backend readiness failed.'
        }
        if ($ProbeOperations)
        {
            $python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
            $caseBackend = if ($StyleEditor -and $name -eq 'style-bert-vits2') { 'style-bert-vits2-editor' } else { $name }
            $group = @()
            $evidenceName = $caseBackend
            if ($DllModels) { $group = @('--group', 'dll-live-models'); $evidenceName = "$name-dll-models" }
            if ($DllChat) { $group = @('--group', 'dll-live-chat'); $evidenceName = "$name-dll-chat" }
            if ($StyleAudioAlias -and $name -eq 'style-bert-vits2') { $group = @('--group', 'style-bert-audio-alias'); $evidenceName = 'style-bert-audio-alias' }
            if ($StyleDllSynthesis -and $name -eq 'style-bert-vits2') { $group = @('--group', 'style-bert-dll-synthesis'); $evidenceName = 'style-bert-dll-synthesis' }
            if ($StyleExtension -and $name -eq 'style-bert-vits2') { $group = @('--group', 'style-bert-extension'); $evidenceName = 'style-bert-extension' }
            if ($StyleNativeTransport -and $name -eq 'style-bert-vits2') { $group = @('--group', 'style-bert-native-transport'); $evidenceName = 'style-bert-native-transport' }
            if ($ComfyAssets -and $name -eq 'comfyui') { $group = @('--group', 'comfyui-assets'); $evidenceName = 'comfyui-assets' }
            if ($TextGenImages -and $name -eq 'text-generation-webui') { $group = @('--group', 'text-generation-webui-images'); $evidenceName = 'text-generation-webui-images' }
            if ($TextGenTokenCount -and $name -eq 'text-generation-webui') { $group = @('--group', 'text-generation-webui-token-count'); $evidenceName = 'text-generation-webui-token-count' }
            if ($TextGenCatalog -and $name -eq 'text-generation-webui') { $group = @('--group', 'text-generation-webui-catalog'); $evidenceName = 'text-generation-webui-catalog' }
            if ($ComfyUsers -and $name -eq 'comfyui') { $group = @('--group', 'comfyui-users'); $evidenceName = 'comfyui-users' }
            if ($ComfyStatic -and $name -eq 'comfyui') { $group = @('--group', 'comfyui-static'); $evidenceName = 'comfyui-static' }
            if ($ComfyExtension -and $name -eq 'comfyui') { $group = @('--group', 'comfyui-extension'); $evidenceName = 'comfyui-extension' }
            if ($ComfyAgent -and $name -eq 'comfyui') { $group = @('--group', 'comfyui-agent'); $evidenceName = 'comfyui-agent' }
            if ($ComfyDeploySummary -and $name -eq 'comfyui') { $group = @('--group', 'comfyui-deploy-summary'); $evidenceName = 'comfyui-deploy-summary' }
            if ($KoboldUtilities -and $name -eq 'koboldcpp') { $group = @('--group', 'koboldcpp-utilities'); $evidenceName = 'koboldcpp-utilities' }
            if ($KoboldAuthenticatedGeneration -and $name -eq 'koboldcpp') { $group = @('--group', 'koboldcpp-authenticated-generation'); $evidenceName = 'koboldcpp-authenticated-generation' }
            if ($KoboldMcpReal -and $name -eq 'koboldcpp') { $group = @('--group', 'koboldcpp-mcp-real'); $evidenceName = 'koboldcpp-mcp-real' }
            if ($KoboldFeatures -and $name -eq 'koboldcpp') { $group = @('--group', 'koboldcpp-features'); $evidenceName = 'koboldcpp-features' }
            if ($KoboldImages -and $name -eq 'koboldcpp') { $group = @('--group', 'koboldcpp-images'); $evidenceName = 'koboldcpp-images' }
            if ($KoboldBatchUnavailable -and $name -eq 'koboldcpp') { $group = @('--group', 'koboldcpp-batch-unavailable'); $evidenceName = 'koboldcpp-batch-unavailable' }
            if ($name -eq 'koboldcpp' -and $KoboldVersion -ne '1.127') { $evidenceName = "$evidenceName-v$KoboldVersion" }
            if ($KoboldAudio -and $name -eq 'koboldcpp') { $group = @('--group', 'koboldcpp-audio'); $evidenceName = 'koboldcpp-audio' }
            if ($KoboldMusic -and $name -eq 'koboldcpp') { $group = @('--group', 'koboldcpp-music'); $evidenceName = 'koboldcpp-music' }
            if ($KoboldTranscribeMusic -and $name -eq 'koboldcpp') { $group = @('--group', 'koboldcpp-music-transcribe'); $evidenceName = 'koboldcpp-music-transcribe' }
            if ($KoboldVision -and $name -eq 'koboldcpp') { $group = @('--group', 'koboldcpp-vision'); $evidenceName = 'koboldcpp-vision' }
            if ($KoboldEmbedding -and $name -eq 'koboldcpp') { $group = @('--group', 'koboldcpp-embedding'); $evidenceName = 'koboldcpp-embedding' }
            if ($KoboldShutdown -and $name -eq 'koboldcpp') { $group = @('--group', 'koboldcpp-shutdown'); $evidenceName = 'koboldcpp-shutdown' }
            if ($OllamaWebOffline -and $name -eq 'ollama') { $group = @('--group', 'ollama-web-offline'); $evidenceName = 'ollama-web-offline' }
            elseif ($OllamaAccountLocal -and $name -eq 'ollama') { $group = @('--group', 'ollama-account-local'); $evidenceName = 'ollama-account-local' }
            elseif ($OllamaTools -and $name -eq 'ollama') { $group = @('--group', 'ollama-compact'); $evidenceName = 'ollama-compact' }
            elseif ($OllamaCompact -and $name -eq 'ollama') { $group = @('--group', 'ollama-compact'); $evidenceName = 'ollama-compact' }
            elseif ($OllamaAudio -and $name -eq 'ollama') { $group = @('--group', 'ollama-audio'); $evidenceName = 'ollama-audio' }
            elseif ($OllamaHead -and $name -eq 'ollama') { $group = @('--group', 'ollama-head'); $evidenceName = 'ollama-head' }
            elseif ($OllamaPull -and $name -eq 'ollama') { $group = @('--group', 'ollama-pull'); $evidenceName = 'ollama-pull' }
            elseif ($OllamaCatalog -and $name -eq 'ollama') { $group = @('--group', 'ollama-catalog'); $evidenceName = 'ollama-catalog' }
            elseif ($OllamaDecision -and $name -eq 'ollama') { $group = @('--group', 'ollama-decision'); $evidenceName = 'ollama-decision' }
            elseif ($CurrentOllama -and $name -eq 'ollama') { $group = @('--group', 'ollama-current'); $evidenceName = 'ollama-current' }
            if ($FimModel -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-fim'); $evidenceName = 'llama-cpp-fim' }
            if ($RerankModel -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-rerank'); $evidenceName = 'llama-cpp-rerank' }
            if ($LlamaControl -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-control'); $evidenceName = 'llama-cpp-control' }
            if ($LlamaSession -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-session'); $evidenceName = 'llama-cpp-session' }
            if ($LlamaSessionOffset -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-session-offset'); $evidenceName = 'llama-cpp-session-offset' }
            if ($LlamaTools -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-tools'); $evidenceName = 'llama-cpp-tools' }
            if ($LlamaMetrics -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-metrics'); $evidenceName = 'llama-cpp-metrics' }
            if ($LlamaCatalog -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-catalog'); $evidenceName = 'llama-cpp-catalog' }
            if ($LlamaAliases -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-aliases'); $evidenceName = 'llama-cpp-aliases' }
            if ($LlamaTtsAlias -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-tts-alias'); $evidenceName = 'llama-cpp-tts-alias' }
            if ($LlamaAudioAlias -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-audio-alias'); $evidenceName = 'llama-cpp-audio-alias' }
            if ($LlamaRerankAliases -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-rerank-aliases'); $evidenceName = 'llama-cpp-rerank-aliases' }
            if ($KoboldAliases -and $name -eq 'koboldcpp') { $group = @('--group', 'koboldcpp-aliases'); $evidenceName = 'koboldcpp-aliases' }
            if ($KoboldModelAliases -and $name -eq 'koboldcpp') { $group = @('--group', 'koboldcpp-model-aliases'); $evidenceName = 'koboldcpp-model-aliases' }
            if ($StableDiffusionOptionsMethods -and $name -eq 'stable-diffusion-webui') { $group = @('--group', 'stable-diffusion-options-methods'); $evidenceName = 'stable-diffusion-options-methods' }
            if ($KoboldAudioAlias -and $name -eq 'koboldcpp') { $group = @('--group', 'koboldcpp-audio-aliases'); $evidenceName = 'koboldcpp-audio-aliases' }
            if ($KoboldImageAliases -and $name -eq 'koboldcpp') { $group = @('--group', 'koboldcpp-image-aliases'); $evidenceName = 'koboldcpp-image-aliases' }
            if ($KoboldViewAliases -and $name -eq 'koboldcpp') { $group = @('--group', 'koboldcpp-view-aliases'); $evidenceName = 'koboldcpp-view-aliases' }
            if ($LlamaVertex -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-vertex'); $evidenceName = 'llama-cpp-vertex' }
            if ($LlamaProxy -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-proxy'); $evidenceName = 'llama-cpp-proxy' }
            if ($LlamaProxyPublic -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-proxy-public'); $evidenceName = 'llama-cpp-proxy-public' }
            if ($LlamaProxyDisabled -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-proxy-disabled'); $evidenceName = 'llama-cpp-proxy-disabled' }
            if ($LlamaTasks -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-tasks'); $evidenceName = 'llama-cpp-tasks' }
            if ($LlamaAudio -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-audio'); $evidenceName = 'llama-cpp-audio' }
            if ($LlamaStreamAudio -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-stream-audio'); $evidenceName = 'llama-cpp-stream-audio' }
            if ($LlamaTts -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-tts'); $evidenceName = 'llama-cpp-tts' }
            if ($StableDiffusionStop -and $name -eq 'stable-diffusion-webui') { $group = @('--group', 'stable-diffusion-webui-stop'); $evidenceName = 'stable-diffusion-webui-stop' }
            if ($StableDiffusionKill -and $name -eq 'stable-diffusion-webui') { $group = @('--group', 'stable-diffusion-webui-kill'); $evidenceName = 'stable-diffusion-webui-kill' }
            if ($StableDiffusionRestart -and $name -eq 'stable-diffusion-webui') { $group = @('--group', 'stable-diffusion-webui-restart'); $evidenceName = 'stable-diffusion-webui-restart' }
            if ($StableDiffusionInterrogate -and $name -eq 'stable-diffusion-webui') { $group = @('--group', 'stable-diffusion-webui-interrogate'); $evidenceName = 'stable-diffusion-webui-interrogate' }
            if ($StableDiffusionControls -and $name -eq 'stable-diffusion-webui') { $group = @('--group', 'stable-diffusion-webui-controls'); $evidenceName = 'stable-diffusion-webui-controls' }
            if ($StableDiffusionUi -and $name -eq 'stable-diffusion-webui') { $group = @('--group', 'stable-diffusion-webui-ui'); $evidenceName = 'stable-diffusion-webui-ui' }
            if ($StableDiffusionKoboldBatchClient -and $name -eq 'stable-diffusion-webui') { $group = @('--group', 'stable-diffusion-kobold-batch-client'); $evidenceName = 'stable-diffusion-kobold-batch-client' }
            if ($StableDiffusionGradio -and $name -eq 'stable-diffusion-webui') { $group = @('--group', 'stable-diffusion-gradio'); $evidenceName = 'stable-diffusion-gradio' }
            if ($StableDiffusionExtension -and $name -eq 'stable-diffusion-webui') { $group = @('--group', 'stable-diffusion-extension'); $evidenceName = 'stable-diffusion-extension' }
            if ($StableDiffusionTraining -and $name -eq 'stable-diffusion-webui') { $group = @('--group', 'stable-diffusion-training'); $evidenceName = 'stable-diffusion-training' }
            if ($StableDiffusionAuth -and $name -eq 'stable-diffusion-webui') { $group = @('--group', 'stable-diffusion-auth'); $evidenceName = 'stable-diffusion-auth' }
            if ($LlamaRouter -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-router'); $evidenceName = 'llama-cpp-router' }
            if ($LlamaRouterLifecycle -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-router-lifecycle'); $evidenceName = 'llama-cpp-router-lifecycle' }
            if ($LlamaDownload -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-download'); $evidenceName = 'llama-cpp-download' }
            if ($LlamaDownloadEvents -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-download-events'); $evidenceName = 'llama-cpp-download-events' }
            if ($LlamaDownloadInterrupt -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-download-interrupt'); $evidenceName = 'llama-cpp-download-interrupt' }
            if ($LlamaSidecar -and $name -eq 'llama-cpp') { $group = @('--group', 'llama-cpp-sidecar'); $evidenceName = 'llama-cpp-sidecar' }
            $previousLiveModel = $env:HERMIT_LIVE_MODEL
            try
            {
                if ($name -eq 'text-generation-webui') { $env:HERMIT_LIVE_MODEL = $model }
                & $python (Join-Path $PSScriptRoot 'probe-live-operations.py') $caseBackend "$port" $hermit (Join-Path $PSScriptRoot 'live-operation-cases.json') (Join-Path $runtime "evidence/$evidenceName-operations.json") @group
            }
            finally { $env:HERMIT_LIVE_MODEL = $previousLiveModel }
            if ($LASTEXITCODE) { Write-Output "$name operation probes have failures."; $failures++ }
            if ($name -eq 'text-generation-webui' -and $LASTEXITCODE)
            {
                if (!$server.Process.HasExited) { $server.Process.Kill($true); $server.Process.WaitForExit() }
                $log = $server.Err.GetAwaiter().GetResult() + $server.Out.GetAwaiter().GetResult()
                $types = [regex]::Matches($log, '(?m)^([A-Za-z_][A-Za-z0-9_.]*(?:Error|Exception))(?=:|\s*$)')
                if ($types.Count) { Write-Output "Backend exception type=$($types[$types.Count - 1].Groups[1].Value)" }
                if ($TextGenImages)
                {
                    foreach ($marker in @('Image generation failed', 'TypeError', 'RuntimeError', 'ValueError', 'AttributeError', 'NotImplementedError', 'ImportError', 'ModuleNotFoundError', 'expected scalar type', 'out of memory', 'No image model loaded', 'Unexpected keyword argument', 'float16', 'bfloat16'))
                    { if ($log.Contains($marker)) { Write-Output "Backend diagnostic $marker" } }
                    $frames = [regex]::Matches($log, 'File "[^"]*[\\/]([A-Za-z0-9_.-]+\.py)", line (\d+), in ([A-Za-z0-9_<>]+)')
                    foreach ($frame in ($frames | Select-Object -Last 12)) { Write-Output "Backend frame $($frame.Groups[1].Value):$($frame.Groups[2].Value) $($frame.Groups[3].Value)" }
                }
                $modules = [regex]::Matches($log, "ModuleNotFoundError: No module named '([A-Za-z_][A-Za-z0-9_.]*)'")
                if ($modules.Count) { Write-Output "Missing dependency=$($modules[$modules.Count - 1].Groups[1].Value)" }
                throw 'TextGen operation probes failed.'
            }
            if ($StableDiffusionKill -and $name -eq 'stable-diffusion-webui' -and !$server.Process.WaitForExit(10000))
            {
                $evidencePath = Join-Path $runtime 'evidence/stable-diffusion-webui-kill-operations.json'
                if (Test-Path -LiteralPath $evidencePath) { Remove-Item -LiteralPath $evidencePath }
                throw 'Stable Diffusion server did not exit after kill.'
            }
            if ($StableDiffusionRestart -and $name -eq 'stable-diffusion-webui')
            {
                $marker = Join-Path $sd 'tmp/restart'
                if (!$server.Process.WaitForExit(10000) -or !(Test-Path -LiteralPath $marker))
                {
                    throw 'Stable Diffusion restart was not requested.'
                }
                Remove-Item -LiteralPath $marker
            }

        }
        if ($ProbeReadOnly)
        {
            $python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
            $probe = Join-Path $PSScriptRoot 'probe-live-readonly.py'
            & $python $probe $name "$port" (Join-Path $root 'docs/BACKEND_WEB_API_COVERAGE.md') (Join-Path $runtime "evidence/$name-readonly.json") --hermit $hermit
            if ($LASTEXITCODE) { throw 'Read-only probe failed.' }
        }
        if ($CaptureOpenApi)
        {
            $evidence = Join-Path $runtime 'openapi'
            $null = New-Item -ItemType Directory -Force -Path $evidence
            try
            {
                $schema = Invoke-RestMethod "http://127.0.0.1:$port/openapi.json" -TimeoutSec 15
                if (!$schema.paths) { throw 'OpenAPI paths missing.' }
                $schema | ConvertTo-Json -Depth 100 -Compress | Set-Content -LiteralPath (Join-Path $evidence "$name.json") -Encoding utf8NoBOM
                Write-Output "$name OpenAPI captured"
            }
            catch { Write-Output "$name OpenAPI unavailable" }
        }
        if ($name -eq 'ollama') { Write-Output "ollama version=$($readiness.version)" }
        elseif ($name -eq 'llama-cpp') { Write-Output 'llama-cpp distribution=b13603' }
            elseif ($name -eq 'koboldcpp') { Write-Output "koboldcpp distribution=v$KoboldVersion" }
        elseif ($name -eq 'text-generation-webui') { Write-Output 'text-generation-webui distribution=v4.9' }
        elseif ($name -eq 'comfyui')
        {
            $revision = (& git -C $comfy rev-parse HEAD).Trim()
            Write-Output "comfyui revision=$revision"
        }
        if ($name -eq 'style-bert-vits2')
        {
            if ($StyleEditor) { Write-Output 'style-bert-vits2 editor ready'; continue }
            $step = 'voice'
            $outputFile = (Join-Path $runDir 'voice.wav').Replace('\', '/')
            try { $null = Invoke-LiveHermit @('generate', '--backend', 'style-bert-vits2', '--style-bert-vits2-host', '127.0.0.1', '--style-bert-vits2-port', "$port", '--config', '', '--style-bert-vits2-text', 'こんにちは。', '--style-bert-vits2-output-file', $outputFile) }
            catch
            {
                if (!$server.Process.HasExited) { $server.Process.Kill($true); $server.Process.WaitForExit() }
                $log = $server.Err.GetAwaiter().GetResult() + $server.Out.GetAwaiter().GetResult()
                $types = [regex]::Matches($log, '(?m)^([A-Za-z_][A-Za-z0-9_.]*(?:Error|Exception))(?=:|\s*$)')
                if ($types.Count) { throw "Style server failed with $($types[$types.Count - 1].Groups[1].Value)." }
                throw
            }
            if (!(Test-Path -LiteralPath $outputFile) -or (Get-Item -LiteralPath $outputFile).Length -lt 44) { throw 'Missing WAV artifact.' }
            Write-Output 'style-bert-vits2 PASS models voice artifact'
            continue
        }
        if ($name -eq 'llama-cpp' -and ($LlamaRouter -or $LlamaRouterLifecycle -or $LlamaDownload -or $LlamaDownloadEvents -or $LlamaDownloadInterrupt -or $LlamaSidecar -or $LlamaProxyPublic -or $LlamaProxyDisabled)) { Write-Output 'llama-cpp router probes complete'; continue }
            if ($name -eq 'koboldcpp' -and ($KoboldModelAliases -or $KoboldViewAliases -or $KoboldAliases -or $KoboldAudioAlias -or $KoboldImageAliases -or $KoboldFeatures -or $KoboldEmbedding -or $KoboldShutdown -or $KoboldImages -or $KoboldBatchUnavailable -or $KoboldAudio -or $KoboldVision -or $KoboldMusic -or $KoboldTranscribeMusic -or $KoboldAuthenticatedGeneration)) { Write-Output 'koboldcpp feature probes complete'; continue }
        if ($name -eq 'ollama' -and ($OllamaCatalog -or $CurrentOllama -or $OllamaDecision -or $OllamaTools -or $OllamaCompact -or $OllamaPull -or $OllamaHead -or $OllamaAudio -or $OllamaAccountLocal -or $OllamaWebOffline)) { Write-Output 'ollama current probes complete'; continue }
        if ($name -eq 'llama-cpp' -and $RerankModel) { Write-Output 'llama-cpp rerank probes complete'; continue }
        if ($name -eq 'llama-cpp' -and ($LlamaCatalog -or $LlamaRerankAliases -or $LlamaTools -or $LlamaMetrics -or $LlamaAliases -or $LlamaTtsAlias -or $LlamaAudioAlias)) { Write-Output 'llama-cpp probes complete'; continue }
        if ($name -eq 'llama-cpp' -and ($LlamaAudio -or $LlamaStreamAudio -or $LlamaTts)) { Write-Output 'llama-cpp audio probes complete'; continue }
        if ($name -eq 'text-generation-webui' -and $TextGenImages) { Write-Output 'text-generation-webui image probes complete'; continue }
        if ($name -eq 'text-generation-webui' -and $TextGenTokenCount) { Write-Output 'text-generation-webui token-count probes complete'; continue }
        if ($name -eq 'text-generation-webui' -and $TextGenCatalog) { Write-Output 'text-generation-webui catalog probes complete'; continue }
        if ($name -eq 'stable-diffusion-webui')
        {
            if ($StableDiffusionOptionsMethods -or $StableDiffusionUi -or $StableDiffusionKoboldBatchClient -or $StableDiffusionGradio -or $StableDiffusionExtension -or $StableDiffusionTraining -or $StableDiffusionAuth -or $StableDiffusionControls -or $StableDiffusionStop -or $StableDiffusionKill -or $StableDiffusionRestart -or $StableDiffusionInterrogate) { Write-Output 'stable-diffusion-webui isolated probes complete'; continue }
            Write-Output 'stable-diffusion-webui revision=1937682a20f7f0442311a1ede68f9f0cb480163b'
            $step = 'routes'
            $null = (Invoke-LiveHermit @('stable-diffusion-api', 'routes', '--stable-diffusion-webui-host', '127.0.0.1', '--stable-diffusion-webui-port', "$port", '--config', '')) | ConvertFrom-Json
            $step = 'generate'
            $outputFile = (Join-Path $runDir 'generated.png').Replace('\', '/')
            $negativePromptFile = Join-Path $runDir 'negative-prompt.txt'
            [IO.File]::WriteAllText($negativePromptFile, '')
            $null = Invoke-LiveHermit @('generate', '--backend', 'stable-diffusion-webui', '--stable-diffusion-webui-host', '127.0.0.1', '--stable-diffusion-webui-port', "$port", '--config', '', '--stable-diffusion-webui-prompt', 'A blue square', '--stable-diffusion-webui-negative-prompt-file', $negativePromptFile.Replace('\', '/'), '--stable-diffusion-webui-steps', '2', '--stable-diffusion-webui-width', '256', '--stable-diffusion-webui-height', '256', '--stable-diffusion-webui-output-file', $outputFile)
            if (!(Test-Path -LiteralPath $outputFile) -or (Get-Item -LiteralPath $outputFile).Length -eq 0) { throw 'Missing generated image.' }
            Write-Output 'stable-diffusion-webui PASS routes generate artifact'
            continue
        }
        $common = @('--backend', $name, '--backend-host', '127.0.0.1', '--backend-port', "$port", '--config', '')
        if ($name -eq 'comfyui')
        {
            if ($ComfyUsers -or $ComfyStatic -or $ComfyExtension -or $ComfyAgent -or $ComfyDeploySummary) { Write-Output 'comfyui resource probes complete'; continue }
            $common = @('--comfyui-host', '127.0.0.1', '--comfyui-port', "$port", '--config', '')
            $step = 'system-stats'
            $stats = (Invoke-LiveHermit (@('comfyui', 'system-stats') + $common)) | ConvertFrom-Json
            if (!$stats.system) { throw 'Missing system stats.' }
            $step = 'models'
            $null = (Invoke-LiveHermit (@('comfyui', 'models') + $common)) | ConvertFrom-Json
            $step = 'workflow'
            $workflow = @{ '1' = @{ class_type = 'EmptyImage'; inputs = @{ width = 64; height = 64; batch_size = 1; color = 0 } }; '2' = @{ class_type = 'SaveImage'; inputs = @{ images = @('1', 0); filename_prefix = 'hermit-live' } } }
            $destination = (Join-Path $runDir 'download').Replace('\', '/')
            $null = Invoke-LiveHermit (@('generate', '--backend', 'comfyui') + $common + @('--comfyui-prompt', ($workflow | ConvertTo-Json -Depth 10 -Compress), '--comfyui-output-directory', $destination))
            if (!(Get-ChildItem -LiteralPath $destination -File -Filter '*.png' -ErrorAction SilentlyContinue)) { throw 'Missing workflow image.' }
            Write-Output 'comfyui PASS system-stats models workflow artifact'
            continue
        }
        $step = 'health'
        $null = Invoke-LiveHermit (@('health', 'check') + $common)
        $step = 'models'
        $null = (Invoke-LiveHermit (@('models', 'list') + $common)) | ConvertFrom-Json
        $body = @{ model = $model; messages = @(@{ role = 'user'; content = 'Reply with OK.' }); max_tokens = 8; stream = $false }
        $step = 'chat'
        $response = (Invoke-LiveHermit (@('chat-completions', 'create') + $common + @('--request-json', ($body | ConvertTo-Json -Depth 8 -Compress)))) | ConvertFrom-Json
        if (!$response.choices -or $null -eq $response.choices[0].message) { throw 'Invalid chat response.' }
        $body.stream = $true
        $step = 'stream'
        $stream = Invoke-LiveHermit (@('chat-completions', 'create') + $common + @('--request-json', ($body | ConvertTo-Json -Depth 8 -Compress)))
        if ($stream -notmatch '\[DONE\]') { throw 'Missing stream completion.' }
        $step = 'generate'
        if ($name -ne 'ollama')
        {
            $outputDir = Join-Path $runtime ('run-' + [guid]::NewGuid().ToString('N'))
            New-Item -ItemType Directory -Path $outputDir -Force | Out-Null
            try
            {
                $outputFile = (Join-Path $outputDir 'generated.txt').Replace('\', '/')
                $generated = Invoke-LiveHermit (@('generate') + $common + @('--generation-mode', 'chat-completions', '--model', $model, '--prompt', 'Reply with the single word OK.', '--max-tokens', '256', '--output-file', $outputFile, '--chat-file', "$outputFile.chat.json"))
                if ([string]::IsNullOrWhiteSpace($generated)) { throw 'Missing generated text.' }
            }
            finally { Remove-Item -LiteralPath $outputDir -Recurse -Force }
        }
        if ($name -ne 'ollama')
        {
            $tokens = (Invoke-LiveHermit (@('tokenize', 'encode') + $common + @('--prompt', 'Hello'))) | ConvertFrom-Json
            if ($null -eq $tokens.tokens -and $null -eq $tokens.ids) { throw 'Missing token response.' }
        }
        elseif ($name -eq 'ollama')
        {
            $native = @{ model = $model; prompt = 'Reply with OK.'; stream = $false; options = @{ num_predict = 8 } }
            $response = (Invoke-LiveHermit (@('native-generate', 'create') + $common + @('--request-json', ($native | ConvertTo-Json -Depth 8 -Compress)))) | ConvertFrom-Json
            if (!$response.done) { throw 'Missing native completion.' }
        }
        if ($name -eq 'llama-cpp')
        {
            $step = 'embeddings'
            Stop-LiveProcess $server
            $server = $null
            $embeddingPath = Join-Path $models $EmbeddingModel
            if (!(Test-Path -LiteralPath $embeddingPath -PathType Leaf)) { throw 'Embedding model unavailable.' }
            $server = Start-LiveProcess $llama @('--model', $embeddingPath, '--alias', 'hermit-embedding', '--host', '127.0.0.1', '--port', "$port", '--ctx-size', '2048', '--parallel', '1', '--n-gpu-layers', '0', '--embedding', '--pooling', 'mean')
            $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
            $ready = $false
            while ([DateTime]::UtcNow -lt $deadline -and !$server.Process.HasExited)
            {
                try { $null = Invoke-RestMethod "http://127.0.0.1:$port/health" -TimeoutSec 3; $ready = $true; break }
                catch { Start-Sleep -Seconds 1 }
            }
            if (!$ready) { throw 'Embedding server readiness failed.' }
            if ($ProbeOperations)
            {
                $python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
                & $python (Join-Path $PSScriptRoot 'probe-live-operations.py') llama-cpp "$port" $hermit (Join-Path $PSScriptRoot 'live-operation-cases.json') (Join-Path $runtime 'evidence/llama-cpp-embedding-operations.json') --group llama-cpp-embedding
                if ($LASTEXITCODE) { Write-Output 'llama.cpp embedding operation probes have failures.'; $failures++ }
            }
            $embedding = (Invoke-LiveHermit (@('embeddings', 'create') + $common + @('--model', 'hermit-embedding', '--prompt', 'Hello'))) | ConvertFrom-Json
            if (!$embedding.data) { throw 'Missing embedding response.' }
            Write-Output "$name PASS embeddings"
        }
        elseif ($name -eq 'ollama')
        {
            $step = 'embeddings'
            Stop-LiveProcess $server
            $server = $null
            $embeddingPath = Join-Path $models $EmbeddingModel
            if (!(Test-Path -LiteralPath $embeddingPath -PathType Leaf)) { throw 'Embedding model unavailable.' }
            $store = Join-Path $runtime 'ollama-models'
            New-Item -ItemType Directory -Force -Path $store | Out-Null
            $envConfig = @{ OLLAMA_HOST = "127.0.0.1:$port"; OLLAMA_MODELS = $store }
            $server = Start-LiveProcess $exe @('serve') $envConfig
            $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
            $ready = $false
            while ([DateTime]::UtcNow -lt $deadline -and !$server.Process.HasExited)
            {
                try { $null = Invoke-RestMethod "http://127.0.0.1:$port/api/version" -TimeoutSec 3; $ready = $true; break }
                catch { Start-Sleep -Seconds 1 }
            }
            if (!$ready) { throw 'Embedding server readiness failed.' }
            $modelfile = Join-Path $runtime 'embedding.Modelfile'
            [IO.File]::WriteAllText($modelfile, 'FROM "' + $embeddingPath.Replace('\', '/') + '"' + "`n")
            try
            {
                $create = Start-LiveProcess $exe @('create', 'hermit-live-embedding', '-f', $modelfile) $envConfig
                try
                {
                    if (!$create.Process.WaitForExit($TimeoutSeconds * 1000) -or $create.Process.ExitCode -ne 0) { throw 'Ollama embedding import failed.' }
                }
                finally { Stop-LiveProcess $create }
            }
            finally { Remove-Item -LiteralPath $modelfile -Force }
            if ($ProbeOperations)
            {
                $python = Join-Path $runtime 'python/cpython-3.12-local/python.exe'
                & $python (Join-Path $PSScriptRoot 'probe-live-operations.py') ollama "$port" $hermit (Join-Path $PSScriptRoot 'live-operation-cases.json') (Join-Path $runtime 'evidence/ollama-embedding-operations.json') --group ollama-embedding
                if ($LASTEXITCODE) { Write-Output 'Ollama embedding operation probes have failures.'; $failures++ }
            }
            $embedding = (Invoke-LiveHermit (@('embeddings', 'create') + $common + @('--model', 'hermit-live-embedding', '--prompt', 'Hello'))) | ConvertFrom-Json
            if (!$embedding.embeddings) { throw 'Missing embedding response.' }
            Write-Output "$name PASS embeddings"
        }
        Write-Output "$name PASS health models chat stream generate representative"
    }
    catch
    {
        $failures++
        Write-Output "$name FAIL $step $($_.Exception.Message)"
        if ($name -eq 'koboldcpp' -and $server -and $server.Process.HasExited)
        {
            $log = $server.Err.GetAwaiter().GetResult() + $server.Out.GetAwaiter().GetResult()
            $types = [regex]::Matches($log, '(?m)^([A-Za-z_][A-Za-z0-9_.]*(?:Error|Exception))(?=:)')
            if ($types.Count) { Write-Output "Backend exception type=$($types[$types.Count - 1].Groups[1].Value)" }
        }
        if ($name -eq 'text-generation-webui' -and $server -and !$server.Process.HasExited)
        {
            $server.Process.Kill($true); $server.Process.WaitForExit()
            $log = $server.Err.GetAwaiter().GetResult() + $server.Out.GetAwaiter().GetResult()
            $types = [regex]::Matches($log, '(?m)^([A-Za-z_][A-Za-z0-9_.]*(?:Error|Exception))(?=:|\s*$)')
            if ($types.Count) { Write-Output "Backend exception type=$($types[$types.Count - 1].Groups[1].Value)" }
        }
    }
    finally
    {
        Stop-LiveProcess $server
        $env:HERMIT_LIVE_KCPP_PASSWORD = $oldKcppPassword
        $env:HERMIT_LIVE_KCPP_ADMINPASSWORD = $oldKcppAdminPassword
        if ($runDir -and (Test-Path -LiteralPath $runDir))
        {
            $resolvedRunDir = (Resolve-Path -LiteralPath $runDir).Path
            if ((Split-Path $resolvedRunDir -Parent) -ne (Resolve-Path -LiteralPath $runtime).Path -or (Split-Path $resolvedRunDir -Leaf) -notmatch '^(comfy|sd|textgen|style|llama|kobold)-run-[0-9a-f]{32}$') { throw 'Unexpected temporary directory.' }
            Remove-Item -LiteralPath $resolvedRunDir -Recurse -Force
        }
    }
}
if ($failures) { exit 1 }
