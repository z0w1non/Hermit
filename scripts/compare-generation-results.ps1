[CmdletBinding(DefaultParameterSetName = 'Files')]
param(
    [Parameter(Mandatory, ParameterSetName = 'Files')][string]$Previous,
    [Parameter(Mandatory, ParameterSetName = 'Files')][string]$Current,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

function Get-ResultMetrics {
    param($Result)
    $metrics = [ordered]@{}
    foreach ($name in 'input_tokens', 'output_tokens', 'total_tokens', 'cached_input_tokens', 'reasoning_tokens', 'elapsed_ms', 'request_bytes', 'response_bytes', 'peak_memory_bytes') {
        $property = $Result.PSObject.Properties[$name]
        if ($null -eq $property -or $null -eq $property.Value) { $metrics[$name] = $null; continue }
        if ($property.Value -is [string] -or $property.Value -is [bool] -or $property.Value -lt 0) {
            throw 'Metrics must be non-negative numbers or null.'
        }
        $metrics[$name] = $property.Value
    }
    return $metrics
}

function Compare-GenerationResults {
    param($Before, $After)
    $first = Get-ResultMetrics $Before
    $second = Get-ResultMetrics $After
    foreach ($name in $first.Keys) {
        [pscustomobject]@{
            Metric = $name
            Previous = $first[$name]
            Current = $second[$name]
            Difference = if ($null -ne $first[$name] -and $null -ne $second[$name]) { $second[$name] - $first[$name] } else { $null }
        }
    }
}

if ($SelfTest) {
    $first = '{"input_tokens":0,"output_tokens":3,"elapsed_ms":20}' | ConvertFrom-Json
    $second = '{"input_tokens":2,"output_tokens":5,"elapsed_ms":15}' | ConvertFrom-Json
    $result = @(Compare-GenerationResults $first $second)
    if (($result | Where-Object Metric -eq 'input_tokens').Difference -ne 2 -or
        $null -ne ($result | Where-Object Metric -eq 'total_tokens').Difference -or
        ($result | Where-Object Metric -eq 'elapsed_ms').Difference -ne -5) { throw 'Comparison failed.' }
    'Generation comparison self-test passed.'
} else {
    $first = Get-Content -LiteralPath $Previous -Raw -Encoding UTF8 | ConvertFrom-Json
    $second = Get-Content -LiteralPath $Current -Raw -Encoding UTF8 | ConvertFrom-Json
    Compare-GenerationResults $first $second
}
