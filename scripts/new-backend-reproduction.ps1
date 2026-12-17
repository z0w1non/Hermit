[CmdletBinding(DefaultParameterSetName = 'Record')]
param(
    [Parameter(Mandatory, ParameterSetName = 'Record')][string]$InputFile,
    [Parameter(Mandatory, ParameterSetName = 'Record')][string]$Backend,
    [Parameter(Mandatory, ParameterSetName = 'Record')][string]$Operation,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'
function ConvertTo-SyntheticShape {
    param($Value, [int]$Depth = 0)
    if ($null -eq $Value) { return $null }
    if ($Depth -ge 8) { throw 'Request exceeds the reproduction depth limit.' }
    if ($Value -is [bool]) { return $false }
    if ($Value -is [string]) { return 'synthetic' }
    if ($Value -is [array]) {
        $items = @()
        foreach ($item in ($Value | Select-Object -First 3)) { $items += ,(ConvertTo-SyntheticShape $item ($Depth + 1)) }
        return ,$items
    }
    if ($Value -is [pscustomobject]) {
        $result = [ordered]@{}
        foreach ($key in 'model', 'prompt', 'input', 'messages', 'stream', 'options', 'temperature', 'max_tokens',
            'role', 'content', 'name', 'type', 'text', 'top_p', 'seed', 'stop') {
            $property = $Value.PSObject.Properties[$key]
            if ($null -ne $property) { $result[$key] = ConvertTo-SyntheticShape $property.Value ($Depth + 1) }
        }
        return $result
    }
    if ($Value -is [ValueType]) { return 0 }
    throw 'Unsupported JSON value.'
}

function New-SyntheticReproduction {
    param($Request, [string]$BackendName, [string]$OperationName)
    # Names are restricted to project identifiers. Request keys and values may contain private data.
    if ($BackendName -notmatch '^[a-z][a-z0-9-]{0,63}$' -or $OperationName -notmatch '^[a-z][a-z0-9-]{0,63}$') {
        throw 'Backend and operation must be non-sensitive project identifiers.'
    }
    if ($Request -isnot [pscustomobject]) { throw 'Expected a JSON object.' }
    $shape = ConvertTo-SyntheticShape $Request
    [pscustomobject]@{ backend = $BackendName; operation = $OperationName; request = $shape }
}

if ($SelfTest) {
    $sample = '{"model":"private-model","prompt":"private text","stream":true,"authorization":"secret","private-key":{"secret":"value"},"messages":[{"content":"private"}]}' | ConvertFrom-Json
    $record = New-SyntheticReproduction $sample 'ollama' 'generate'
    $json = $record | ConvertTo-Json -Depth 20 -Compress
    if ($json -match 'private|secret|authorization' -or !$record.request.Contains('stream') -or $record.request.stream) {
        throw 'Synthetic reproduction retained sensitive input or lost a field.'
    }
    if ($record.request.messages[0].content -ne 'synthetic') { throw 'Nested shape was lost.' }
    $rejected = $false
    try { $null = New-SyntheticReproduction $sample 'invalid/name' 'generate' } catch { $rejected = $true }
    if (!$rejected) { throw 'Invalid identifier accepted.' }
    'Synthetic reproduction self-test passed.'
} else {
    $request = Get-Content -LiteralPath $InputFile -Raw -Encoding UTF8 | ConvertFrom-Json
    New-SyntheticReproduction $request $Backend $Operation | ConvertTo-Json -Depth 20
}
