[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('generate', 'image', 'audio')][string]$Command,
    [string]$AudioFile,
    [Parameter(Mandatory)][string]$TextFile,
    [string]$ImageFile,
    [string]$Model,
    [string]$Prompt,
    [string]$Hermit = 'hermit.exe',
    [string]$BackendHost = '127.0.0.1',
    [int]$LlamaPort = 0,
    [int]$DiffusionPort = 0,
    [int]$ImageSteps = 0,
    [int]$ImageWidth = 0,
    [int]$ImageHeight = 0,
    [ValidateRange(0, 2147483647)][int]$MaxDescriptionLength = 0,
    [int]$VoicePort = 0
)
$ErrorActionPreference = 'Stop'
if ($Command -eq 'generate' -and (!$ImageFile -or !$Model -or !$Prompt)) {
    throw 'Generation requires ImageFile, Model and Prompt.'
}
if ($Command -eq 'image' -and !$ImageFile) { throw 'Image requires ImageFile.' }
if ($Command -ne 'image' -and !$AudioFile) { throw 'AudioFile is required.' }
$outputs = if ($Command -eq 'generate') { @($TextFile, $ImageFile, $AudioFile) }
    elseif ($Command -eq 'image') { @($ImageFile) } else { @($AudioFile) }
$paths = @($outputs | ForEach-Object { [IO.Path]::GetFullPath($_).ToLowerInvariant() })
if (@($paths | Select-Object -Unique).Count -ne $paths.Count) { throw 'Output paths must differ.' }
foreach ($file in $outputs) {
    if (Test-Path -LiteralPath $file) { throw 'Output already exists.' }
}
$llamaConnection = @()
$diffusionConnection = @()
$voiceConnection = @()
if ($LlamaPort) { $llamaConnection = @('--backend-host', $BackendHost, '--backend-port', "$LlamaPort") }
if ($DiffusionPort) { $diffusionConnection = @('--stable-diffusion-webui-host', $BackendHost, '--stable-diffusion-webui-port', "$DiffusionPort") }
if ($VoicePort) { $voiceConnection = @('--style-bert-vits2-host', $BackendHost, '--style-bert-vits2-port', "$VoicePort") }
$imageSettings = @()
if ($ImageSteps) { $imageSettings += @('--stable-diffusion-webui-steps', "$ImageSteps") }
if ($ImageWidth) { $imageSettings += @('--stable-diffusion-webui-width', "$ImageWidth") }
if ($ImageHeight) { $imageSettings += @('--stable-diffusion-webui-height', "$ImageHeight") }
if ($Command -eq 'generate') {
    $request = @{ model = $Model; messages = @(@{ role = 'user'; content = $Prompt }); stream = $false } | ConvertTo-Json -Depth 8 -Compress
    $encoding = [Console]::OutputEncoding
    try {
        [Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
        $response = & $Hermit chat-completions create --config '' --backend llama-cpp --request-json $request @llamaConnection
    } finally { [Console]::OutputEncoding = $encoding }
    if ($LASTEXITCODE -ne 0) { throw 'Text generation failed.' }
    $description = ($response | ConvertFrom-Json).choices[0].message.content
    if ($description -isnot [string] -or [string]::IsNullOrWhiteSpace($description)) { throw 'Empty text response.' }
    if ($MaxDescriptionLength -gt 0 -and $description.Length -gt $MaxDescriptionLength) {
        $length = $MaxDescriptionLength
        if ([char]::IsHighSurrogate($description[$length - 1])) { --$length }
        $description = $description.Substring(0, $length)
    }
    $stream = [IO.File]::Open($TextFile, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write)
    try {
        $bytes = [Text.UTF8Encoding]::new($false).GetBytes($description)
        $stream.Write($bytes, 0, $bytes.Length)
    } finally { $stream.Dispose() }
    & $Hermit generate --config '' --macros-enabled false --backend stable-diffusion-webui --stable-diffusion-webui-prompt $description --stable-diffusion-webui-negative-prompt none --stable-diffusion-webui-output-file $ImageFile @diffusionConnection @imageSettings
    if ($LASTEXITCODE -ne 0) { throw 'Image generation failed.' }
} else {
    $description = Get-Content -LiteralPath $TextFile -Raw -Encoding utf8
    if ([string]::IsNullOrWhiteSpace($description)) { throw 'Empty text response.' }
}
if ($Command -eq 'image') {
    & $Hermit generate --config '' --macros-enabled false --backend stable-diffusion-webui --stable-diffusion-webui-prompt $description --stable-diffusion-webui-negative-prompt none --stable-diffusion-webui-output-file $ImageFile @diffusionConnection @imageSettings
    if ($LASTEXITCODE -ne 0) { throw 'Image generation failed.' }
    return
}
& $Hermit generate --config '' --macros-enabled false --backend style-bert-vits2 --style-bert-vits2-text $description --style-bert-vits2-output-file $AudioFile @voiceConnection
if ($LASTEXITCODE -ne 0) { throw 'Audio generation failed.' }
