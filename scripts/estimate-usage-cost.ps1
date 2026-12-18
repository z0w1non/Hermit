[CmdletBinding(DefaultParameterSetName = 'Files')]
param(
    [Parameter(Mandatory, ParameterSetName = 'Files')][string]$Usage,
    [Parameter(Mandatory, ParameterSetName = 'Files')][string]$Rates,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

if (!('ReplayJson' -as [type])) {
    Add-Type -Path (Join-Path $PSScriptRoot 'ReplayJson.cs')
}

function Read-CostInput {
    param([string]$Json, [string]$Kind)
    $fields = [ReplayJson]::Read($Json, @())
    if (!$fields.ContainsKey('') -or $fields[''] -cne $Kind) { throw 'Unexpected cost input shape.' }
    $options = @{ InputObject = $Json }
    if ((Get-Command ConvertFrom-Json).Parameters.ContainsKey('DateKind')) { $options.DateKind = 'String' }
    $value = ConvertFrom-Json @options
    if ($Kind -ceq 'array') {
        if ($fields.Count -eq 1) { $value = @() }
        elseif ($value -isnot [array]) { $value = ,$value }
        $plain = [object[]]::new($value.Count)
        [Array]::Copy($value, $plain, $value.Count)
        $value = $plain
    }
    $converted = [ReplayJson]::Read((ConvertTo-Json -InputObject $value -Depth 100 -Compress), @())
    if (![string]::Equals([ReplayJson]::Subtree($fields, ''), [ReplayJson]::Subtree($converted, ''),
        [StringComparison]::Ordinal)) { throw 'Cost input JSON conversion changed the input.' }
    return ,$value
}

function Read-CostObject { param([Parameter(ValueFromPipeline)][string]$Json) process { Read-CostInput $Json 'object' } }

function Get-ExactProperty {
    param($Object, [string]$Name)
    if ($Object -isnot [System.Management.Automation.PSCustomObject]) { return $null }
    foreach ($property in $Object.PSObject.Properties) {
        if ($property.Name -ceq $Name) { return $property }
    }
    return $null
}

function ConvertTo-RateInstant {
    param($Value)
    if ($Value -isnot [string] -or $Value -notmatch 'T\d{2}:\d{2}:\d{2}(?:\.\d+)?(?:Z|[+-]\d{2}:\d{2})$') {
        throw 'Timestamps require an explicit offset.'
    }
    return [DateTimeOffset]::Parse($Value, [Globalization.CultureInfo]::InvariantCulture,
        [Globalization.DateTimeStyles]::None)
}

# Inputs explicitly identify the reporting source, billing units and time interval.
function Get-UsageCostEstimate {
    param($Record, $RateTable)
    if ($Record -isnot [System.Management.Automation.PSCustomObject] -or
        $RateTable -isnot [array]) { throw 'Expected a usage object and a rate array.' }
    $sourceProperty = @($Record.PSObject.Properties | Where-Object { $_.Name -ceq 'source' })
    if ($sourceProperty.Count -ne 1 -or $sourceProperty[0].Value -isnot [string] -or
        $sourceProperty[0].Value -cne 'measured') {
        return [pscustomobject]@{ Status = 'unknown'; Reason = 'usage-not-measured'; Currency = $null; Amount = $null }
    }
    foreach ($field in 'backend','model','timestamp','units') {
        $property = Get-ExactProperty $Record $field
        if ($null -eq $property -or $null -eq $property.Value) {
            return [pscustomobject]@{ Status = 'unknown'; Reason = 'missing-usage-metadata'; Currency = $null; Amount = $null }
        }
    }
    if ($Record.backend -isnot [string] -or [string]::IsNullOrWhiteSpace($Record.backend) -or
        $Record.model -isnot [string] -or [string]::IsNullOrWhiteSpace($Record.model) -or
        $Record.timestamp -isnot [string] -or $Record.timestamp -notmatch '(Z|[+-]\d{2}:\d{2})$') {
        throw 'Usage requires a backend, model and timestamp with an explicit offset.'
    }
    if ($Record.units -isnot [System.Management.Automation.PSCustomObject]) { throw 'Usage units must be an object.' }
    $instant = ConvertTo-RateInstant $Record.timestamp
    $total = [decimal]0
    $currency = $null
    $fields = @($Record.units.PSObject.Properties)
    if (!$fields.Count) {
        return [pscustomobject]@{ Status = 'unknown'; Reason = 'missing-usage-units'; Currency = $null; Amount = $null }
    }
    if (($fields.Name -ccontains 'total_tokens') -and
        (($fields.Name -ccontains 'input_tokens') -or ($fields.Name -ccontains 'output_tokens') -or
         ($fields.Name -ccontains 'cached_input_tokens') -or ($fields.Name -ccontains 'reasoning_tokens'))) {
        return [pscustomobject]@{ Status = 'unknown'; Reason = 'overlapping-units'; Currency = $null; Amount = $null }
    }
    if ((($fields.Name -ccontains 'cached_input_tokens') -and ($fields.Name -ccontains 'input_tokens')) -or
        (($fields.Name -ccontains 'reasoning_tokens') -and ($fields.Name -ccontains 'output_tokens'))) {
        return [pscustomobject]@{ Status = 'unknown'; Reason = 'overlapping-units'; Currency = $null; Amount = $null }
    }
    $ratesByUnit = [System.Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
    $canIndex = $true
    foreach ($rate in $RateTable) {
        $unitProperty = Get-ExactProperty $rate 'unit'
        if ($null -eq $unitProperty -or $unitProperty.Value -isnot [string]) { $canIndex = $false; break }
        if (!$ratesByUnit.ContainsKey($rate.unit)) {
            $ratesByUnit.Add($rate.unit, [System.Collections.Generic.List[object]]::new())
        }
        $ratesByUnit[$rate.unit].Add($rate)
    }
    foreach ($unit in $fields) {
        if ($null -eq $unit.Value) {
            return [pscustomobject]@{ Status = 'unknown'; Reason = 'missing-usage-units'; Currency = $null; Amount = $null }
        }
        if ($unit.Value -isnot [ValueType] -or $unit.Value -is [bool] -or $unit.Value -is [datetime] -or $unit.Value -is [char]) {
            throw 'Usage units must be non-negative numbers.'
        }
        $quantity = [decimal]$unit.Value
        if ($quantity -lt 0) { throw 'Usage units must be non-negative numbers.' }
        if ($unit.Name.EndsWith('_tokens', [StringComparison]::Ordinal) -and $quantity -ne [decimal]::Truncate($quantity)) {
            throw 'Token counts must be integers.'
        }
        $candidates = if (!$canIndex) { $RateTable }
            elseif ($ratesByUnit.ContainsKey($unit.Name)) { $ratesByUnit[$unit.Name] }
            else { @() }
        $matches = @()
        foreach ($candidate in $candidates) {
            $backend = Get-ExactProperty $candidate 'backend'
            $model = Get-ExactProperty $candidate 'model'
            $rateUnit = Get-ExactProperty $candidate 'unit'
            if ($null -eq $backend -or $null -eq $model -or $null -eq $rateUnit -or
                $backend.Value -cne $Record.backend -or $model.Value -cne $Record.model -or $rateUnit.Value -cne $unit.Name) { continue }
            $from = Get-ExactProperty $candidate 'from'
            $until = Get-ExactProperty $candidate 'until'
            if ($null -eq $from -or $null -eq $until) { throw 'Rate interval is missing.' }
            $start = ConvertTo-RateInstant $from.Value
            $end = ConvertTo-RateInstant $until.Value
            if ($end -le $start) { throw 'Invalid rate interval.' }
            if ($start -le $instant -and $end -gt $instant) { $matches += $candidate }
        }
        if ($matches.Count -ne 1) {
            return [pscustomobject]@{ Status = 'unknown'; Reason = 'missing-or-overlapping-rate'; Currency = $null; Amount = $null }
        }
        $rate = $matches[0]
        foreach ($field in 'currency','price','per') {
            if ($null -eq (Get-ExactProperty $rate $field)) { throw 'Invalid rate field.' }
        }
        if ($rate.currency -isnot [string] -or [string]::IsNullOrWhiteSpace($rate.currency) -or
            $rate.price -isnot [ValueType] -or $rate.price -is [bool] -or
            $rate.per -isnot [ValueType] -or $rate.per -is [bool]) { throw 'Invalid rate.' }
        $price = [decimal]$rate.price
        $per = [decimal]$rate.per
        if ($price -lt 0 -or $per -le 0) { throw 'Invalid rate.' }
        if ($null -ne $currency -and $currency -cne $rate.currency) {
            return [pscustomobject]@{ Status = 'unknown'; Reason = 'mixed-currencies'; Currency = $null; Amount = $null }
        }
        $currency = $rate.currency
        $total += $quantity * $price / $per
    }
    [pscustomobject]@{ Status = 'estimate'; Reason = 'local-rates'; Currency = $currency; Amount = $total }
}

if ($SelfTest) {
    $dated = Read-CostInput '{"timestamp":"2026-01-01T00:00:00Z"}' 'object'
    if ($dated.timestamp -isnot [string] -or $dated.timestamp -cne '2026-01-01T00:00:00Z') {
        throw 'Cost timestamps must remain strings.'
    }
    $record = '{"source":"measured","backend":"a","model":"private","timestamp":"2026-01-01T00:00:00Z","units":{"input_tokens":1000,"audio_seconds":2}}' | Read-CostObject
    $testRates = @(
        ('{"backend":"a","model":"private","unit":"input_tokens","from":"2026-01-01T00:00:00Z","until":"2027-01-01T00:00:00Z","currency":"USD","price":2,"per":1000}' | Read-CostObject),
        ('{"backend":"a","model":"private","unit":"audio_seconds","from":"2026-01-01T00:00:00Z","until":"2027-01-01T00:00:00Z","currency":"USD","price":0.5,"per":1}' | Read-CostObject)
    )
    $result = Get-UsageCostEstimate $record $testRates
    if ($result.Status -ne 'estimate' -or $result.Amount -ne 3 -or $result.Currency -ne 'USD') { throw 'Estimate failed.' }
    $wrongSource = '{"Source":"measured","backend":"a","model":"private","timestamp":"2026-01-01T00:00:00Z","units":{"input_tokens":1000}}' | Read-CostObject
    if ((Get-UsageCostEstimate $wrongSource $testRates).Reason -ne 'usage-not-measured') {
        throw 'Source field names must be case-sensitive.'
    }
    $unrelated = '{"backend":"a","model":"private","unit":"other","from":"invalid","until":"invalid"}' | Read-CostObject
    $indexed = Get-UsageCostEstimate $record @($testRates + $unrelated)
    if ($indexed.Status -ne $result.Status -or $indexed.Amount -ne $result.Amount) { throw 'Rate indexing failed.' }
    if ((Get-UsageCostEstimate $record @($testRates[0])).Status -ne 'unknown' -or
        (Get-UsageCostEstimate $record @($testRates + $testRates[0])).Status -ne 'unknown') { throw 'Rate ambiguity was accepted.' }
    $record.timestamp = '2026-01-01T09:00:00+09:00'
    if ((Get-UsageCostEstimate $record $testRates).Amount -ne 3) { throw 'Offset boundary failed.' }
    $badRate = '{"Backend":"a","model":"private","unit":"input_tokens","from":"2026-01-01T00:00:00Z","until":"2027-01-01T00:00:00Z","currency":"USD","price":2,"per":1000}' | Read-CostObject
    if ((Get-UsageCostEstimate $record @($badRate, $testRates[1])).Status -ne 'unknown') {
        throw 'Rate field names must be case-sensitive.'
    }
    $badRate = '{"backend":"a","model":"private","unit":"input_tokens","from":"2026-01-01T00:00:00","until":"2027-01-01T00:00:00Z","currency":"USD","price":2,"per":1000}' | Read-CostObject
    $rejected = $false
    try { $null = Get-UsageCostEstimate $record @($badRate, $testRates[1]) } catch { $rejected = $true }
    if (!$rejected) { throw 'Rate without an offset was accepted.' }
    $badRate.from = '2027-01-01T00:00:00Z'
    $rejected = $false
    try { $null = Get-UsageCostEstimate $record @($badRate, $testRates[1]) } catch { $rejected = $true }
    if (!$rejected) { throw 'Empty rate interval was accepted.' }
    $fractional = '{"source":"measured","backend":"a","model":"private","timestamp":"2026-01-01T00:00:00Z","units":{"input_tokens":0.5}}' | Read-CostObject
    $rejected = $false
    try { $null = Get-UsageCostEstimate $fractional $testRates } catch { $rejected = $true }
    if (!$rejected) { throw 'Fractional token counts were accepted.' }
    $record.timestamp = '2027-01-01T00:00:00Z'
    if ((Get-UsageCostEstimate $record $testRates).Status -ne 'unknown') { throw 'Expired rate was accepted.' }
    $record.source = 'estimated'
    if ((Get-UsageCostEstimate $record $testRates).Status -ne 'unknown') { throw 'Estimated usage was treated as measured.' }
    $record.source = 'measured'
    $record.timestamp = '2026-01-01T00:00:00Z'
    $record.units | Add-Member -NotePropertyName total_tokens -NotePropertyValue 1000
    if ((Get-UsageCostEstimate $record $testRates).Reason -ne 'overlapping-units') { throw 'Overlapping usage was accepted.' }
    $record.units.PSObject.Properties.Remove('total_tokens')
    $testRates[1].currency = 'EUR'
    if ((Get-UsageCostEstimate $record $testRates).Reason -ne 'mixed-currencies') { throw 'Mixed currencies were accepted.' }
    foreach ($invalid in @('{"units":{"input_tokens":1,"input_\u0074okens":2}}',
        '{"price":0.12345678901234567890123456789}')) {
        $rejected = $false
        try { Read-CostInput $invalid 'object' | Out-Null } catch { $rejected = $true }
        if (!$rejected) { throw 'Ambiguous cost input must be rejected.' }
    }
    $single = Read-CostInput '[{"price":2}]' 'array'
    $empty = Read-CostInput '[]' 'array'
    if ($single -isnot [array] -or $single.Count -ne 1 -or $empty.Count -ne 0) { throw 'Rate array shape failed.' }
    'Usage cost estimate self-test passed.'
} else {
    $record = Read-CostInput (Get-Content -LiteralPath $Usage -Raw -Encoding UTF8) 'object'
    $rateJson = Get-Content -LiteralPath $Rates -Raw -Encoding UTF8
    $rateObjects = Read-CostInput $rateJson 'array'
    Get-UsageCostEstimate $record $rateObjects
}
