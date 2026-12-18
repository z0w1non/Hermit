[CmdletBinding(DefaultParameterSetName = 'File')]
param(
    [Parameter(Mandatory, ParameterSetName = 'File')][string]$Path,
    [Parameter(Mandatory, ParameterSetName = 'File')][string[]]$Keep,
    [Parameter(ParameterSetName = 'File')][switch]$SyntheticValues,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

function ConvertTo-SyntheticValue {
    param($Value)
    if ($null -eq $Value) { return $null }
    if ($Value -is [System.Management.Automation.PSCustomObject] -or $Value -is [System.Collections.IDictionary]) {
        $result = [ordered]@{}
        if ($Value -is [System.Collections.IDictionary]) {
            foreach ($key in $Value.Keys) { $result[$key] = ConvertTo-SyntheticValue $Value[$key] }
        } else {
            foreach ($property in $Value.PSObject.Properties) { $result[$property.Name] = ConvertTo-SyntheticValue $property.Value }
        }
        return $result
    }
    if ($Value -is [array]) {
        $items = [System.Collections.Generic.List[object]]::new()
        foreach ($item in $Value) { $items.Add((ConvertTo-SyntheticValue $item)) }
        return ,$items.ToArray()
    }
    if ($Value -is [string]) { return 'synthetic' }
    if ($Value -is [bool]) { return $false }
    return 0
}

function Select-ContractFields {
    param($Object, [string[]]$Fields)
    if ($Object -isnot [System.Management.Automation.PSCustomObject]) { throw 'Expected a JSON object.' }
    $result = [ordered]@{}
    foreach ($field in $Fields) {
        $property = $null
        foreach ($candidate in $Object.PSObject.Properties) {
            if ($candidate.Name -ceq $field) { $property = $candidate; break }
        }
        if ($null -eq $property) { throw "Requested field is missing: $field" }
        $result[$field] = $property.Value
    }
    return $result
}

if ($SelfTest) {
    $sample = '{"model":"sample","prompt":"synthetic","stream":false}' | ConvertFrom-Json
    $result = Select-ContractFields $sample @('stream')
    if (($result | ConvertTo-Json -Compress) -ne '{"stream":false}') { throw 'Field selection failed.' }
    $rejected = $false
    try { $null = Select-ContractFields $sample @('missing') } catch { $rejected = $true }
    if (!$rejected) { throw 'Missing field was accepted.' }
    $rejected = $false
    try { $null = Select-ContractFields $sample @('Stream') } catch { $rejected = $true }
    if (!$rejected) { throw 'Field names must be case-sensitive.' }
    $nested = '{"items":[{"secret":"private"},42]}' | ConvertFrom-Json
    $safe = ConvertTo-SyntheticValue $nested
    if (($safe | ConvertTo-Json -Depth 100 -Compress).Contains('private')) { throw 'Value was retained.' }
    $arrays = '{"items":[[],[["private"]],null]}' | ConvertFrom-Json
    $safeArrays = ConvertTo-SyntheticValue $arrays
    if ((ConvertTo-Json -InputObject $safeArrays -Depth 100 -Compress) -cne '{"items":[[],[["synthetic"]],null]}') {
        throw 'Nested array shape was not preserved.'
    }
    'Contract minimization self-test passed.'
} else {
    $document = Get-Content -LiteralPath $Path -Raw -Encoding UTF8 | ConvertFrom-Json
    $selected = Select-ContractFields $document $Keep
    if ($SyntheticValues) { $selected = ConvertTo-SyntheticValue $selected }
    $selected | ConvertTo-Json -Depth 100
}
