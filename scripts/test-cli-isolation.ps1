[CmdletBinding()]
param([string]$BuildDirectory = 'build-network')

$ErrorActionPreference = 'Stop'
$project = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
if (!$build.StartsWith($project + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Build directory must be inside the project.'
}
$exe = Join-Path $build 'hermit.exe'
$bin = Join-Path $project '.tools/msys64/ucrt64/bin'
if (!(Test-Path -LiteralPath $exe)) { throw 'Build hermit first.' }
$stage = Join-Path $build ('config-smoke-' + [guid]::NewGuid().ToString('N'))

function Remove-ChildProxySettings {
    param([Diagnostics.ProcessStartInfo]$Start)
    foreach ($key in @('HTTP_PROXY','HTTPS_PROXY','ALL_PROXY','NO_PROXY')) {
        $Start.EnvironmentVariables.Remove($key)
    }
}

function Invoke-IsolatedCommand {
    param([string]$Arguments)
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = $exe
    $start.Arguments = $Arguments
    $start.WorkingDirectory = $stage
    $start.UseShellExecute = $false
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $start.EnvironmentVariables['PATH'] = $bin + ';' + [Environment]::SystemDirectory + ';' + $env:SystemRoot
    Remove-ChildProxySettings $start
    $process = [Diagnostics.Process]::Start($start)
    try {
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (!$process.WaitForExit(15000)) { $process.Kill(); $process.WaitForExit(); throw 'CLI smoke timed out.' }
        [pscustomobject]@{ Status = $process.ExitCode; Output = $stdout.Result; Error = $stderr.Result }
    } finally { $process.Dispose() }
}

try {
    [void](New-Item -ItemType Directory -Path $stage)
    # The deliberately invalid backend proves that the local INI was read.
    [IO.File]::WriteAllText((Join-Path $stage 'config.ini'), "backend=invalid-backend`n")
    $invalid = Invoke-IsolatedCommand 'backend-api request --http-path /fixture --request-inspect validate'
    if ($invalid.Status -ne 2 -or $invalid.Output.Length -ne 0 -or !$invalid.Error.Length) {
        throw 'Default INI selection was not observed.'
    }
    $override = Invoke-IsolatedCommand 'backend-api request --backend ollama --http-path /fixture --request-inspect validate'
    if ($override.Status -ne 0 -or $override.Error.Length -ne 0 -or !($override.Output | ConvertFrom-Json).valid) {
        throw 'CLI did not override INI.'
    }
    $disabled = Invoke-IsolatedCommand 'backend-api request --config "" --backend ollama --http-path /fixture --request-inspect validate'
    if ($disabled.Status -ne 0 -or $disabled.Error.Length -ne 0 -or !($disabled.Output | ConvertFrom-Json).valid) {
        throw 'Explicit configuration disable failed.'
    }
    $scopedHelp = Invoke-IsolatedCommand 'generate --config "" --backend ollama --help'
    if ($scopedHelp.Status -ne 0 -or $scopedHelp.Error.Length -ne 0 -or
        $scopedHelp.Output -notmatch 'ollama:' -or $scopedHelp.Output -match 'Hermit comfyui request') {
        throw 'Scoped help or backend option mapping failed.'
    }
    $sources = Invoke-IsolatedCommand 'generate --config "" --backend ollama --prompt fixture-private --temperature 0.5 --request-inspect sources'
    if ($sources.Status -ne 0 -or $sources.Error.Length -ne 0 -or $sources.Output.Contains('fixture-private')) {
        throw 'Generation source inspection failed or exposed input.'
    }
    $sourceReport = $sources.Output | ConvertFrom-Json
    if ($sourceReport.input_sources.prompt.kind -ne 'inline' -or
        $sourceReport.common_option_sources.temperature -ne 'cli') { throw 'Incorrect generation sources.' }
    $defaultSources = Invoke-IsolatedCommand 'generate --config "" --backend stable-diffusion-webui --request-inspect sources'
    if ($defaultSources.Status -ne 0 -or $defaultSources.Error.Length -ne 0) { throw 'Media source inspection failed.' }
    $mediaSources = $defaultSources.Output | ConvertFrom-Json
    if ($mediaSources.input_sources.negative_prompt.kind -ne 'file' -or
        $mediaSources.input_sources.negative_prompt.origin -ne 'default') { throw 'Incorrect implicit file source.' }
    $wire = Invoke-IsolatedCommand 'embeddings create --config "" --backend ollama --model fixture-model --prompt fixture-prompt --request-inspect wire'
    if ($wire.Status -ne 0 -or $wire.Error.Length -ne 0) { throw 'Wire inspection failed.' }
    $wireSummary = $wire.Output | ConvertFrom-Json
    if ($wireSummary.known_field_types.model -ne 'string' -or $wireSummary.known_field_types.input -ne 'string' -or
        $wire.Output.Contains('fixture-model') -or $wire.Output.Contains('fixture-prompt')) {
        throw 'Wire field summary or redaction failed.'
    }
    $apiWire = Invoke-IsolatedCommand 'backend-api request --config "" --backend ollama --http-path /fixture --request-json "{\"messages\":[],\"temperature\":0.5,\"private\":\"secret\"}" --request-inspect wire'
    if ($apiWire.Status -ne 0 -or $apiWire.Error.Length -ne 0) { throw 'API wire inspection failed.' }
    $apiSummary = $apiWire.Output | ConvertFrom-Json
    if ($apiSummary.known_field_types.messages -ne 'array' -or $apiSummary.known_field_types.temperature -ne 'number' -or
        $apiSummary.field_sources.temperature -ne 'request-json' -or
        $apiWire.Output.Contains('private') -or $apiWire.Output.Contains('secret')) {
        throw 'API wire field summary or redaction failed.'
    }
    $tokenWire = Invoke-IsolatedCommand 'tokenize encode --config "" --backend llama-cpp --prompt fixture-token-secret --request-inspect wire'
    if ($tokenWire.Status -ne 0 -or $tokenWire.Error.Length -ne 0) { throw 'Tokenizer wire inspection failed.' }
    $tokenSummary = $tokenWire.Output | ConvertFrom-Json
    if ($tokenSummary.known_field_types.content -ne 'string' -or $tokenSummary.explicit_options.prompt -ne 'cli' -or
        $tokenSummary.field_sources.content -ne 'cli' -or
        $tokenWire.Output.Contains('fixture-token-secret')) {
        throw 'Tokenizer wire field summary or redaction failed.'
    }
    $decodeWire = Invoke-IsolatedCommand 'tokenize decode --config "" --backend llama-cpp --token-ids 123 --request-inspect wire'
    if ($decodeWire.Status -ne 0 -or $decodeWire.Error.Length -ne 0) { throw 'Detokenizer wire inspection failed.' }
    $decodeSummary = $decodeWire.Output | ConvertFrom-Json
    if ($decodeSummary.known_field_types.tokens -ne 'array' -or $decodeSummary.explicit_options.'token-ids' -ne 'cli' -or
        $decodeWire.Output.Contains('123')) {
        throw 'Detokenizer wire field summary or redaction failed.'
    }
    $modelWire = Invoke-IsolatedCommand 'models delete --config "" --backend ollama --model-action-json "{\"model\":\"fixture-secret\"}" --request-inspect wire'
    if ($modelWire.Status -ne 0 -or $modelWire.Error.Length -ne 0) { throw 'Model action wire inspection failed.' }
    $modelSummary = $modelWire.Output | ConvertFrom-Json
    if ($modelSummary.known_field_types.model -ne 'string' -or $modelSummary.explicit_options.'model-action-json' -ne 'cli' -or
        $modelWire.Output.Contains('fixture-secret')) {
        throw 'Model action wire field summary or redaction failed.'
    }
    $studioWire = Invoke-IsolatedCommand 'models load --config "" --backend lm-studio --model-action-json "{\"model\":\"fixture-secret\"}" --request-inspect wire'
    if ($studioWire.Status -ne 0 -or $studioWire.Error.Length -ne 0 -or
        ($studioWire.Output | ConvertFrom-Json).known_field_types.model -ne 'string' -or $studioWire.Output.Contains('fixture-secret')) {
        throw 'Studio wire field summary or redaction failed.'
    }
    $routerWire = Invoke-IsolatedCommand 'models unload --config "" --backend llama-cpp --model fixture-secret --request-inspect wire'
    if ($routerWire.Status -ne 0 -or $routerWire.Error.Length -ne 0 -or
        ($routerWire.Output | ConvertFrom-Json).known_field_types.model -ne 'string' -or $routerWire.Output.Contains('fixture-secret')) {
        throw 'Router wire field summary or redaction failed.'
    }
    foreach ($macros in @('false', 'true')) {
        $start = [Diagnostics.ProcessStartInfo]::new()
        $start.FileName = $exe
        $start.Arguments = "generate --config `"`" --backend ollama --model fixture --macros-enabled $macros --prompt-file missing-prompt.txt"
        $start.WorkingDirectory = $stage
        $start.UseShellExecute = $false
        $start.RedirectStandardInput = $true
        $start.RedirectStandardOutput = $true
        $start.RedirectStandardError = $true
        $start.EnvironmentVariables['PATH'] = $bin + ';' + [Environment]::SystemDirectory + ';' + $env:SystemRoot
        Remove-ChildProxySettings $start
        $process = [Diagnostics.Process]::Start($start)
        try {
            $stdout = $process.StandardOutput.ReadToEndAsync()
            $stderr = $process.StandardError.ReadToEndAsync()
            if ($macros -eq 'false') {
                if (!$process.WaitForExit(15000)) { throw 'Disabled macros unexpectedly waited for stdin.' }
            } else {
                if ($process.WaitForExit(1000)) { throw 'Enabled macros did not wait for stdin.' }
                $process.StandardInput.Close()
                if (!$process.WaitForExit(15000)) { throw 'Enabled macros did not finish after stdin EOF.' }
            }
            if ($process.ExitCode -ne 1 -or $stderr.Result -notmatch 'runtime error' -or $stdout.Result.Length -ne 0) {
                throw "Macro stdin smoke failed (exit $($process.ExitCode))."
            }
        } finally {
            if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }
            $process.Dispose()
        }
    }
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = $exe
    $start.Arguments = 'backend-api request --config "" --backend ollama --http-path /fixture --request-inspect validate --request-json-file -'
    $start.WorkingDirectory = $stage
    $start.UseShellExecute = $false
    $start.RedirectStandardInput = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $start.EnvironmentVariables['PATH'] = $bin + ';' + [Environment]::SystemDirectory + ';' + $env:SystemRoot
    Remove-ChildProxySettings $start
    $process = [Diagnostics.Process]::Start($start)
    try {
        # Hold the command on stdin until the output pipe has been closed.
        $process.StandardOutput.Close()
        $process.StandardInput.Write('{}')
        $process.StandardInput.Close()
        $errorTask = $process.StandardError.ReadToEndAsync()
        if (!$process.WaitForExit(15000)) { $process.Kill(); $process.WaitForExit(); throw 'Closed pipe smoke timed out.' }
        if ($process.ExitCode -ne 1 -or $errorTask.Result -notmatch 'Unable to write standard output') {
            throw "Closed output pipe was not reported (exit $($process.ExitCode)): $($errorTask.Result)"
        }
    } finally { $process.Dispose() }
    foreach ($mode in @('stream', 'request', 'text-request')) {
        $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
        $listener.Start()
        $client = $null
        $process = $null
        try {
            $port = $listener.LocalEndpoint.Port
            $start = [Diagnostics.ProcessStartInfo]::new()
            $start.FileName = $exe
            $command = if ($mode -eq 'text-request') { 'request' } else { $mode }
            $start.Arguments = 'backend-api {1} --config "" --backend ollama --backend-host 127.0.0.1 --backend-port {0} --http-method GET --http-path /fixture' -f $port, $command
            $start.WorkingDirectory = $stage
            $start.UseShellExecute = $false
            $start.RedirectStandardOutput = $true
            $start.RedirectStandardError = $true
            $start.EnvironmentVariables['PATH'] = $bin + ';' + [Environment]::SystemDirectory + ';' + $env:SystemRoot
            Remove-ChildProxySettings $start
            $accept = $listener.AcceptTcpClientAsync()
            $process = [Diagnostics.Process]::Start($start)
            $process.StandardOutput.Close()
            $errorTask = $process.StandardError.ReadToEndAsync()
            if (!$accept.Wait(15000)) { throw 'Stream smoke did not connect.' }
            $client = $accept.Result
            $stream = $client.GetStream()
            $stream.ReadTimeout = 15000
            $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::ASCII, $false, 1024, $true)
            try {
                while ($true) {
                    $line = $reader.ReadLine()
                    if ($null -eq $line) { throw 'Stream request ended early.' }
                    if ($line.Length -eq 0) { break }
                }
                $contentType = if ($mode -eq 'request') { 'application/octet-stream' } else { 'text/plain' }
                $length = if ($mode -eq 'stream') { 1048576 } else { 4096 }
                $response = [Text.Encoding]::ASCII.GetBytes("HTTP/1.1 200 OK`r`nContent-Type: $contentType`r`nContent-Length: $length`r`n`r`n" + ('x' * 4096))
                $stream.Write($response, 0, $response.Length)
                if (!$process.WaitForExit(15000)) { throw 'Stream did not stop after output failure.' }
                if ($process.ExitCode -ne 1 -or $errorTask.Result -notmatch 'Unable to write standard output' -or $listener.Pending()) {
                    throw "Stream output failure was not reported without retry (exit $($process.ExitCode))."
                }
            } finally { $reader.Dispose() }
        } finally {
            if ($null -ne $client) { $client.Dispose() }
            $listener.Stop()
            if ($null -ne $process) {
                if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }
                $process.Dispose()
            }
        }
    }
    $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
    $listener.Start()
    $client = $null
    $process = $null
    $sha1 = [Security.Cryptography.SHA1]::Create()
    try {
        $port = $listener.LocalEndpoint.Port
        $start = [Diagnostics.ProcessStartInfo]::new()
        $start.FileName = $exe
        $start.Arguments = 'backend-api websocket --config "" --backend ollama --backend-host 127.0.0.1 --backend-port {0} --http-path /fixture --websocket-receive-count 1' -f $port
        $start.WorkingDirectory = $stage
        $start.UseShellExecute = $false
        $start.RedirectStandardOutput = $true
        $start.RedirectStandardError = $true
        $start.EnvironmentVariables['PATH'] = $bin + ';' + [Environment]::SystemDirectory + ';' + $env:SystemRoot
        Remove-ChildProxySettings $start
        $accept = $listener.AcceptTcpClientAsync()
        $process = [Diagnostics.Process]::Start($start)
        $process.StandardOutput.Close()
        $errorTask = $process.StandardError.ReadToEndAsync()
        if (!$accept.Wait(15000)) { throw 'WebSocket smoke did not connect.' }
        $client = $accept.Result
        $stream = $client.GetStream()
        $stream.ReadTimeout = 15000
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::ASCII, $false, 1024, $true)
        try {
            $key = $null
            while ($true) {
                $line = $reader.ReadLine()
                if ($null -eq $line) { throw 'WebSocket upgrade ended early.' }
                if ($line.Length -eq 0) { break }
                if ($line -match '^Sec-WebSocket-Key:\s*(.+)$') { $key = $Matches[1].Trim() }
            }
            if (!$key) { throw 'WebSocket upgrade key missing.' }
            $digest = $sha1.ComputeHash([Text.Encoding]::ASCII.GetBytes($key + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11'))
            $acceptKey = [Convert]::ToBase64String($digest)
            $upgrade = [Text.Encoding]::ASCII.GetBytes("HTTP/1.1 101 Switching Protocols`r`nUpgrade: websocket`r`nConnection: Upgrade`r`nSec-WebSocket-Accept: $acceptKey`r`n`r`n")
            $stream.Write($upgrade, 0, $upgrade.Length)
            # A single unmasked server text frame.
            $frame = [byte[]]@(0x81, 0x07) + [Text.Encoding]::ASCII.GetBytes('fixture')
            $stream.Write($frame, 0, $frame.Length)
            if (!$process.WaitForExit(15000)) { throw 'WebSocket did not stop after output failure.' }
            if ($process.ExitCode -ne 1 -or $errorTask.Result -notmatch 'Unable to write standard output' -or $listener.Pending()) {
                throw "WebSocket output failure was not reported without retry (exit $($process.ExitCode)): $($errorTask.Result)"
            }
        } finally { $reader.Dispose() }
    } finally {
        $sha1.Dispose()
        if ($null -ne $client) { $client.Dispose() }
        $listener.Stop()
        if ($null -ne $process) {
            if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }
            $process.Dispose()
        }
    }
    'Isolated CLI configuration and output smoke passed.'
} finally {
    if (Test-Path -LiteralPath $stage) {
        $resolved = (Resolve-Path -LiteralPath $stage).Path
        if (!$resolved.StartsWith($build + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
            throw 'Refusing to remove staging directory outside build directory.'
        }
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
