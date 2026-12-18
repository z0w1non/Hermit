[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$PreviousExecutable,
    [Parameter(Mandatory)][string]$CurrentExecutable,
    [switch]$VerifyScenarios,
    [switch]$FailOnDifference
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$previous = (Resolve-Path -LiteralPath $PreviousExecutable).Path
$current = (Resolve-Path -LiteralPath $CurrentExecutable).Path
$parent = (Resolve-Path (Join-Path $repo 'build-network')).Path
$directory = Join-Path $parent ('replay-comparison-' + [guid]::NewGuid().ToString('N'))
$oldPath = $env:PATH
if (!('ReplayJson' -as [type])) {
    Add-Type -Path (Join-Path $PSScriptRoot 'ReplayJson.cs')
}
New-Item -ItemType Directory -Path $directory | Out-Null
try {
    $env:PATH = (Join-Path $repo '.tools/msys64/ucrt64/bin') + ';' +
        (Join-Path $repo '.tools/msys64/usr/bin') + ';' + $oldPath
    $files = @()
    foreach ($executable in @($previous, $current)) {
        $output = & $executable
        if ($LASTEXITCODE -ne 0) { throw 'Backend replay capture failed.' }
        $json = $output -join "`n"
        if ([string]::IsNullOrWhiteSpace($json)) { throw 'Backend replay capture was empty.' }
        $fields = [ReplayJson]::Read($json, @())
        $recordCount = @($fields.Keys | Where-Object { $_ -match '^/[^/]*$' }).Count
        if (!$fields.ContainsKey('') -or $fields[''] -cne 'object' -or $recordCount -eq 0) {
            throw 'Backend replay capture must contain records.'
        }
        if ($VerifyScenarios) {
            $capture = ConvertFrom-Json -InputObject $json
            $expected = @{
                'vllm/embeddings-success' = 'success'
                'vllm/embeddings-duplicate-index' = 'contract-error'
                'llama-cpp/responses-success' = 'success'
                'llama-cpp/responses-invalid' = 'contract-error'
                'llama-cpp/responses-stream-success' = 'success'
                'llama-cpp/responses-stream-incomplete' = 'contract-error'
                'llama-cpp/responses-stream-duplicate' = 'contract-error'
                'llama-cpp/responses-stream-cancel' = 'cancelled'
                'ollama/chat-success' = 'success'
                'ollama/chat-invalid' = 'contract-error'
                'ollama/chat-rate-limit' = 'http-error'
                'ollama/generate-stream-success' = 'success'
                'ollama/generate-stream-incomplete' = 'contract-error'
                'ollama/generate-stream-duplicate' = 'contract-error'
                'ollama/generate-stream-cancel' = 'cancelled'
                'lm-studio/download-status' = 'success'
                'lm-studio/download-wrong-id' = 'contract-error'
                'stable-diffusion/image' = 'success'
                'stable-diffusion/empty-image' = 'exception'
                'style-bert-vits2/voice' = 'success'
                'style-bert-vits2/invalid-audio' = 'exception'
            }
            foreach ($name in $expected.Keys) {
                $record = $capture.PSObject.Properties[$name]
                if ($null -eq $record -or $record.Value.outcome -cne $expected[$name] -or $record.Value.calls -ne 1) {
                    throw "Replay scenario failed: $name"
                }
            }
            $responseRequest = $capture.PSObject.Properties['llama-cpp/responses-success'].Value.request
            if (!$responseRequest.authorization_present -or $responseRequest.connect_timeout_ms -ne 3000 -or
                $responseRequest.request_timeout_ms -ne 7000 -or !$responseRequest.body.extension_field.enabled -or
                $responseRequest.headers.'X-Fixture-Trace' -cne 'fixture-trace') {
                throw 'Replay request transport or extension fields were not preserved.'
            }
        }
        $file = Join-Path $directory ("capture-{0}.json" -f $files.Count)
        [IO.File]::WriteAllText($file, $json, [Text.UTF8Encoding]::new($false))
        $files += $file
    }
    $differences = @(& (Join-Path $PSScriptRoot 'compare-backend-replay.ps1') -Previous $files[0] -Current $files[1])
    foreach ($difference in $differences) {
        Write-Output ("{0} {1} [{2}; {3}]" -f $difference.Change, $difference.Path, $difference.Review, $difference.Compatibility)
    }
    Write-Output ("Compared {0} records; {1} changed paths." -f $recordCount, $differences.Count)
    if ($FailOnDifference -and $differences.Count) { throw 'Backend replay differences detected.' }
} finally {
    $env:PATH = $oldPath
    $resolved = (Resolve-Path -LiteralPath $directory).Path
    if ([IO.Path]::GetDirectoryName($resolved) -ne $parent -or
        [IO.Path]::GetFileName($resolved) -notmatch '^replay-comparison-[0-9a-f]{32}$') {
        throw 'Unexpected replay directory.'
    }
    Remove-Item -LiteralPath $resolved -Recurse -Force
}
