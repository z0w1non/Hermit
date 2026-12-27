[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('ollama', 'llama-cpp')][string]$Backend,
    [Parameter(Mandatory)][string]$Model,
    [Parameter(Mandatory)][string]$Prompt,
    [string]$Hermit = 'hermit.exe',
    [string]$BackendHost = '127.0.0.1',
    [int]$Port = 0
)
$ErrorActionPreference = 'Stop'
$connection = @('--backend-host', $BackendHost)
if ($Port) { $connection += @('--backend-port', "$Port") }
$catalog = & $Hermit models list --config '' --backend $Backend @connection
if ($LASTEXITCODE -ne 0) { throw 'Model listing failed.' }
$parsed = $catalog | ConvertFrom-Json
$records = if ($Backend -eq 'ollama') { @($parsed.models) } else { @($parsed.data) }
foreach ($record in $records) {
    $id = if ($Backend -eq 'ollama') { $record.name } else { $record.id }
    if ($id -isnot [string]) { throw 'Invalid model list.' }
}
$models = if ($Backend -eq 'ollama') { @($parsed.models | ForEach-Object { $_.name }) }
          else { @($parsed.data | ForEach-Object { $_.id }) }
if ($models -cnotcontains $Model) { throw 'Model unavailable.' }
$body = @{ model = $Model; messages = @(@{ role = 'user'; content = $Prompt }); stream = $false } | ConvertTo-Json -Depth 8 -Compress
$response = & $Hermit chat-completions create --config '' --macros-enabled false --backend $Backend --request-json $body @connection
if ($LASTEXITCODE -ne 0) { throw 'Chat failed.' }
$content = ($response | ConvertFrom-Json).choices[0].message.content
if ($content -isnot [string] -or [string]::IsNullOrWhiteSpace($content)) { throw 'Invalid chat response.' }
$content
