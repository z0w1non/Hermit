[CmdletBinding(DefaultParameterSetName = 'File')]
param(
    [Parameter(Mandatory, ParameterSetName = 'File')][string]$InputFile,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

if (!('ReplayJson' -as [type])) {
    Add-Type -Path (Join-Path $PSScriptRoot 'ReplayJson.cs')
}

function Read-ContextBudgetJson {
    param([string]$Json)
    $fields = [ReplayJson]::Read($Json, @())
    if (!$fields.ContainsKey('') -or $fields[''] -cne 'object') { throw 'Expected a context budget object.' }
    $record = ConvertFrom-Json -InputObject $Json
    $roundTrip = [ReplayJson]::Read((ConvertTo-Json -InputObject $record -Depth 100 -Compress), @())
    if (![string]::Equals([ReplayJson]::Subtree($fields, ''), [ReplayJson]::Subtree($roundTrip, ''),
        [StringComparison]::Ordinal)) { throw 'Context budget JSON conversion changed the input.' }
    return $record
}

function Get-ExactBudgetField {
    param($Record, [string]$Name)
    foreach ($property in $Record.PSObject.Properties) {
        if ($property.Name -ceq $Name) { return ,$property.Value }
    }
    return $null
}

function Get-ContextBudget {
    param($Record)
    if ($Record -isnot [System.Management.Automation.PSCustomObject]) { throw 'Expected a context budget object.' }
    $values = @{}
    foreach ($field in 'context_limit','input_tokens','reserved_output_tokens','template_tokens') {
        $value = Get-ExactBudgetField $Record $field
        if ($null -eq $value) { $values[$field] = $null; continue }
        if (($value -isnot [int] -and $value -isnot [long]) -or $value -lt 0) {
            throw 'Token counts must be non-negative integers.'
        }
        $values[$field] = [decimal]$value
    }
    $inputSource = Get-ExactBudgetField $Record 'input_source'
    $templateSource = Get-ExactBudgetField $Record 'template_source'
    if ($null -eq $values.context_limit -or $null -eq $values.input_tokens -or
        $null -eq $values.reserved_output_tokens -or $null -eq $values.template_tokens -or
        $inputSource -isnot [string] -or $templateSource -isnot [string] -or
        $inputSource -cne 'backend' -or $templateSource -cne 'backend') {
        return [pscustomobject]@{ Status = 'unknown'; Remaining = $null }
    }
    # Counts must describe disjoint parts of the same request.
    $disjoint = Get-ExactBudgetField $Record 'counts_disjoint'
    if ($disjoint -isnot [bool] -or !$disjoint) {
        return [pscustomobject]@{ Status = 'unknown'; Remaining = $null }
    }
    $remaining = $values.context_limit - $values.input_tokens - $values.reserved_output_tokens - $values.template_tokens
    $status = if ($remaining -lt 0) { 'exceeded' } else { 'fits' }
    return [pscustomobject]@{ Status = $status; Remaining = $remaining }
}

if ($SelfTest) {
    $record = '{"context_limit":10,"input_tokens":6,"reserved_output_tokens":3,"template_tokens":1,"input_source":"backend","template_source":"backend","counts_disjoint":true}' | ConvertFrom-Json
    $result = Get-ContextBudget $record
    if ($result.Status -ne 'fits' -or $result.Remaining -ne 0) { throw 'Exact limit failed.' }
    $record.reserved_output_tokens = 4
    $result = Get-ContextBudget $record
    if ($result.Status -ne 'exceeded' -or $result.Remaining -ne -1) { throw 'Overflow boundary failed.' }
    $record.template_tokens = $null
    if ((Get-ContextBudget $record).Status -ne 'unknown') { throw 'Missing count failed.' }
    $record.template_tokens = -1
    $rejected = $false
    try { Get-ContextBudget $record | Out-Null } catch { $rejected = $true }
    if (!$rejected) { throw 'Negative count must be rejected.' }
    $record.template_tokens = 1
    $record.input_source = 'estimated'
    if ((Get-ContextBudget $record).Status -ne 'unknown') { throw 'Estimate must remain unknown.' }
    $wrongCase = '{"Context_limit":10,"input_tokens":1,"reserved_output_tokens":1,"template_tokens":1,"Input_source":"backend","template_source":"backend","counts_disjoint":true}' | ConvertFrom-Json
    if ((Get-ContextBudget $wrongCase).Status -ne 'unknown') { throw 'Field names must be case sensitive.' }
    $wrongSource = '{"context_limit":10,"input_tokens":1,"reserved_output_tokens":1,"template_tokens":1,"input_source":"backend","template_source":"backend","Counts_disjoint":true}' | ConvertFrom-Json
    if ((Get-ContextBudget $wrongSource).Status -ne 'unknown') { throw 'Disjoint evidence must use the exact field.' }
    $wrongType = '{"context_limit":10,"input_tokens":1,"reserved_output_tokens":1,"template_tokens":1,"input_source":["backend"],"template_source":"backend","counts_disjoint":true}' | ConvertFrom-Json
    if ((Get-ContextBudget $wrongType).Status -ne 'unknown') { throw 'Source must be a string.' }
    foreach ($invalid in @(
        '{"context_limit":10,"context_limit":20}',
        '{"context_limit":10,"context_\u006cimit":20}',
        '{"context_limit":10.5}',
        '[{"context_limit":10}]'
    )) {
        $rejected = $false
        try { Get-ContextBudget (Read-ContextBudgetJson $invalid) | Out-Null } catch { $rejected = $true }
        if (!$rejected) { throw 'Ambiguous or invalid budget input must be rejected.' }
    }
    $maximum = Read-ContextBudgetJson '{"context_limit":9223372036854775807,"input_tokens":9223372036854775807,"reserved_output_tokens":1,"template_tokens":0,"input_source":"backend","template_source":"backend","counts_disjoint":true}'
    if ((Get-ContextBudget $maximum).Remaining -ne -1) { throw 'Large integer boundary failed.' }
    'Context budget inspection self-test passed.'
} else {
    $record = Read-ContextBudgetJson (Get-Content -LiteralPath $InputFile -Raw -Encoding UTF8)
    Get-ContextBudget $record
}
