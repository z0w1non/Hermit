[CmdletBinding(DefaultParameterSetName = 'Files')]
param(
    [Parameter(Mandatory, ParameterSetName = 'Files')][string]$Previous,
    [Parameter(Mandatory, ParameterSetName = 'Files')][string]$Current,
    [Parameter(ParameterSetName = 'Files')][switch]$CompareConditions,
    [Parameter(ParameterSetName = 'Files')][switch]$CompareUnixTimestamps,
    [Parameter(ParameterSetName = 'Files')][ValidateSet('seconds','milliseconds','nanoseconds')][string]$DurationUnit,
    [Parameter(ParameterSetName = 'Files')][ValidateSet('seconds','milliseconds','nanoseconds')][string]$PreviousDurationUnit,
    [Parameter(ParameterSetName = 'Files')][ValidateSet('seconds','milliseconds','nanoseconds')][string]$CurrentDurationUnit,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

if (!('ReplayJson' -as [type])) {
    Add-Type -Path (Join-Path $PSScriptRoot 'ReplayJson.cs')
}

function Read-GenerationResult {
    param([string]$Json)
    $fields = [ReplayJson]::Read($Json, @())
    if (!$fields.ContainsKey('') -or $fields[''] -cne 'object') { throw 'Expected a generation result object.' }
    $options = @{ InputObject = $Json }
    if ((Get-Command ConvertFrom-Json).Parameters.ContainsKey('DateKind')) { $options.DateKind = 'String' }
    $result = ConvertFrom-Json @options
    $converted = [ReplayJson]::Read((ConvertTo-Json -InputObject $result -Depth 100 -Compress), @())
    if (![string]::Equals([ReplayJson]::Subtree($fields, ''), [ReplayJson]::Subtree($converted, ''),
        [StringComparison]::Ordinal)) { throw 'Generation result JSON conversion changed the input.' }
    return $result
}

function Get-ExactResultProperty {
    param($Object, [string]$Name)
    if ($Object -isnot [System.Management.Automation.PSCustomObject]) { return $null }
    foreach ($property in $Object.PSObject.Properties) {
        if ($property.Name -ceq $Name) { return $property }
    }
    return $null
}

function Test-ResultNumber {
    param($Value)
    return $Value -is [byte] -or $Value -is [sbyte] -or $Value -is [int16] -or $Value -is [uint16] -or
        $Value -is [int] -or $Value -is [uint32] -or $Value -is [long] -or $Value -is [uint64] -or
        $Value -is [float] -or $Value -is [double] -or $Value -is [decimal]
}

function Get-ResultMetrics {
    param($Result)
    $metrics = [ordered]@{}
    foreach ($name in 'input_tokens', 'output_tokens', 'total_tokens', 'cached_input_tokens', 'reasoning_tokens', 'elapsed_ms', 'request_bytes', 'response_bytes', 'peak_memory_bytes') {
        $property = Get-ExactResultProperty $Result $name
        if ($null -eq $property -or $null -eq $property.Value) { $metrics[$name] = $null; continue }
        if (!(Test-ResultNumber $property.Value) -or
            [double]::IsNaN([double]$property.Value) -or [double]::IsInfinity([double]$property.Value) -or $property.Value -lt 0) {
            throw 'Metrics must be non-negative numbers or null.'
        }
        if ($name -cne 'elapsed_ms') {
            $number = $property.Value
            if (($number -is [double] -or $number -is [float]) -and [Math]::Truncate([double]$number) -ne [double]$number) {
                throw 'Token and byte metrics must be whole numbers.'
            }
            if ($number -is [decimal] -and [decimal]::Truncate($number) -ne $number) {
                throw 'Token and byte metrics must be whole numbers.'
            }
        }
        $metrics[$name] = $property.Value
    }
    return $metrics
}

function Convert-ReportedDuration {
    param($Value, [string]$Unit)
    if ($null -eq $Value) { return $null }
    if (!(Test-ResultNumber $Value)) {
        throw 'Duration must be a non-negative finite number or null.'
    }
    $number = [double]$Value
    if ([double]::IsNaN($number) -or [double]::IsInfinity($number) -or $number -lt 0) {
        throw 'Duration must be a non-negative finite number or null.'
    }
    switch ($Unit) {
        'seconds' {
            $milliseconds = $number * 1000
            if ([double]::IsInfinity($milliseconds)) { throw 'Duration exceeds the supported range.' }
            return $milliseconds
        }
        'milliseconds' { return $number }
        'nanoseconds' { return $number / 1000000 }
        default { throw 'Unknown duration unit.' }
    }
}

function Compare-ReportedDurations {
    param($Before, $After, [string]$BeforeUnit, [string]$AfterUnit)
    foreach ($name in 'total_duration', 'load_duration', 'prompt_eval_duration', 'eval_duration') {
        $left = Get-ExactResultProperty $Before $name
        $right = Get-ExactResultProperty $After $name
        $previousMs = Convert-ReportedDuration $left.Value $BeforeUnit
        $currentMs = Convert-ReportedDuration $right.Value $AfterUnit
        [pscustomobject]@{
            Metric = $name + '_ms'
            Previous = $previousMs
            Current = $currentMs
            Difference = if ($null -ne $previousMs -and $null -ne $currentMs) { $currentMs - $previousMs } else { $null }
        }
    }
}

function Get-ReportedGenerationRate {
    param($Record, [string]$Unit)
    $count = Get-ExactResultProperty $Record 'eval_count'
    $duration = Get-ExactResultProperty $Record 'eval_duration'
    if ($null -eq $count -or $null -eq $count.Value -or $null -eq $duration -or $null -eq $duration.Value) { return $null }
    $value = $count.Value
    if (!(Test-ResultNumber $value) -or [double]::IsNaN([double]$value) -or
        [double]::IsInfinity([double]$value) -or $value -lt 0 -or [Math]::Truncate([double]$value) -ne [double]$value) {
        throw 'Evaluation token count must be a non-negative integer.'
    }
    $milliseconds = Convert-ReportedDuration $duration.Value $Unit
    if ($milliseconds -eq 0) { return $null }
    $rate = [double]$value / $milliseconds * 1000
    if ([double]::IsInfinity($rate)) { throw 'Generation rate exceeds the supported range.' }
    return $rate
}

function Compare-GenerationRates {
    param($Before, $After, [string]$BeforeUnit, [string]$AfterUnit)
    $previous = Get-ReportedGenerationRate $Before $BeforeUnit
    $current = Get-ReportedGenerationRate $After $AfterUnit
    [pscustomobject]@{
        Metric = 'eval_tokens_per_second'
        Previous = $previous
        Current = $current
        Difference = if ($null -ne $previous -and $null -ne $current) { $current - $previous } else { $null }
    }
}

function Compare-UnixCreationTimes {
    param($Before, $After)
    $times = @()
    foreach ($record in $Before, $After) {
        $property = Get-ExactResultProperty $record 'created_at'
        if ($null -eq $property -or $null -eq $property.Value) { $times += $null; continue }
        $value = $property.Value
        if (!(Test-ResultNumber $value) -or [double]::IsNaN([double]$value) -or
            [double]::IsInfinity([double]$value) -or [double]$value -lt 0 -or
            [Math]::Truncate([double]$value) -ne [double]$value -or [double]$value -gt 253402300799) {
            throw 'Unix creation time must be a supported non-negative integer in seconds.'
        }
        $times += [DateTimeOffset]::FromUnixTimeSeconds([long]$value)
    }
    [pscustomobject]@{
        Metric = 'created_at_unix_seconds'
        Previous = $times[0]
        Current = $times[1]
        Difference = if ($null -ne $times[0] -and $null -ne $times[1]) { ($times[1] - $times[0]).TotalSeconds } else { $null }
    }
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

function Compare-GenerationConditions {
    param($Before, $After)
    foreach ($name in 'backend', 'model', 'model_revision', 'backend_version', 'seed', 'settings_digest') {
        $left = Get-ExactResultProperty $Before $name
        $right = Get-ExactResultProperty $After $name
        $valid = {
            param($Property)
            if ($null -eq $Property -or $null -eq $Property.Value) { return $false }
            $value = $Property.Value
            if ($name -ceq 'seed') {
                return ($value -is [int] -or $value -is [long] -or $value -is [uint32] -or $value -is [uint64])
            }
            return ($value -is [string] -and ![string]::IsNullOrWhiteSpace($value))
        }
        $state = if (!(& $valid $left) -or !(& $valid $right)) {
            'unknown'
        } elseif ((ConvertTo-Json -InputObject $left.Value -Compress) -ceq
            (ConvertTo-Json -InputObject $right.Value -Compress)) { 'equal' } else { 'different' }
        # Values may contain private identifiers; emit only the comparison result.
        [pscustomobject]@{ Condition = $name; State = $state }
    }
}

if ($SelfTest) {
    $dated = Read-GenerationResult '{"created_at":"2026-12-18T00:00:00Z"}'
    if ($dated.created_at -isnot [string] -or $dated.created_at -cne '2026-12-18T00:00:00Z') {
        throw 'JSON timestamp strings must be preserved.'
    }
    $time = Compare-UnixCreationTimes ('{"created_at":0}' | ConvertFrom-Json) ('{"created_at":60}' | ConvertFrom-Json)
    if ($time.Previous.ToUnixTimeSeconds() -ne 0 -or $time.Difference -ne 60 -or
        $null -ne (Compare-UnixCreationTimes ('{}' | ConvertFrom-Json) ('{"created_at":0}' | ConvertFrom-Json)).Difference) {
        throw 'Unix timestamp comparison failed.'
    }
    foreach ($invalid in -1, 0.5, '2026-01-01', 253402300800) {
        $rejected = $false
        try { Compare-UnixCreationTimes ([pscustomobject]@{ created_at = $invalid }) ([pscustomobject]@{}) | Out-Null } catch { $rejected = $true }
        if (!$rejected) { throw 'Invalid Unix timestamp accepted.' }
    }
    $rateBefore = '{"eval_count":10,"eval_duration":1000000000}' | ConvertFrom-Json
    $rateAfter = '{"eval_count":12,"eval_duration":500}' | ConvertFrom-Json
    $rate = Compare-GenerationRates $rateBefore $rateAfter 'nanoseconds' 'milliseconds'
    if ($rate.Previous -ne 10 -or $rate.Current -ne 24 -or $rate.Difference -ne 14 -or
        $null -ne (Get-ReportedGenerationRate ('{"eval_count":0,"eval_duration":0}' | ConvertFrom-Json) 'seconds') -or
        $null -ne (Get-ReportedGenerationRate ('{"eval_count":0}' | ConvertFrom-Json) 'seconds') -or
        (Get-ReportedGenerationRate ('{"eval_count":0,"eval_duration":1}' | ConvertFrom-Json) 'seconds') -ne 0) {
        throw 'Generation rate boundaries failed.'
    }
    foreach ($invalid in @('{"input_tokens":0.5}', '{"response_bytes":1.25}', '{"input_tokens":1e-30}')) {
        $rejected = $false
        try { Get-ResultMetrics (Read-GenerationResult $invalid) | Out-Null } catch { $rejected = $true }
        if (!$rejected) { throw 'Fractional token or byte counts must be rejected.' }
    }
    foreach ($invalid in @('{"input_tokens":1,"input_\u0074okens":2}', '[]',
        '{"elapsed_ms":0.12345678901234567890123456789}')) {
        $rejected = $false
        try { Read-GenerationResult $invalid | Out-Null } catch { $rejected = $true }
        if (!$rejected) { throw 'Ambiguous generation result must be rejected.' }
    }
    $validResult = Read-GenerationResult '{"input_tokens":0,"elapsed_ms":0.5}'
    if ((Get-ResultMetrics $validResult).elapsed_ms -ne 0.5) { throw 'Valid result failed.' }
    $first = '{"input_tokens":0,"output_tokens":3,"elapsed_ms":20}' | ConvertFrom-Json
    $wrongCase = '{"Input_tokens":5,"Backend":"a","Total_duration":1}' | ConvertFrom-Json
    if ($null -ne (Get-ResultMetrics $wrongCase)['input_tokens'] -or
        (Compare-GenerationConditions $wrongCase ('{"backend":"a"}' | ConvertFrom-Json) | Where-Object Condition -eq 'backend').State -ne 'unknown' -or
        $null -ne (Compare-ReportedDurations $wrongCase $wrongCase 'seconds' 'seconds' | Where-Object Metric -eq 'total_duration_ms').Previous) {
        throw 'Result field names must be case-sensitive.'
    }
    foreach ($invalid in $true, '2', [datetime]::UtcNow, [double]::PositiveInfinity, [double]::MaxValue) {
        $rejected = $false
        try { Convert-ReportedDuration $invalid 'seconds' | Out-Null } catch { $rejected = $true }
        if (!$rejected) { throw 'Invalid duration was accepted.' }
    }
    $second = '{"input_tokens":2,"output_tokens":5,"elapsed_ms":15}' | ConvertFrom-Json
    $result = @(Compare-GenerationResults $first $second)
    if (($result | Where-Object Metric -eq 'input_tokens').Difference -ne 2 -or
        $null -ne ($result | Where-Object Metric -eq 'total_tokens').Difference -or
        ($result | Where-Object Metric -eq 'elapsed_ms').Difference -ne -5) { throw 'Comparison failed.' }
    if ((Convert-ReportedDuration 1000000000 'nanoseconds') -ne 1000 -or
        (Convert-ReportedDuration 1 'seconds') -ne 1000 -or
        (Convert-ReportedDuration 0 'milliseconds') -ne 0 -or
        $null -ne (Convert-ReportedDuration $null 'nanoseconds')) { throw 'Duration conversion failed.' }
    $rejected = $false
    try { Convert-ReportedDuration 1 'unknown' | Out-Null } catch { $rejected = $true }
    if (!$rejected) { throw 'Unknown duration units must be rejected.' }
    $durations = @(Compare-ReportedDurations ('{"total_duration":1000000000}' | ConvertFrom-Json) ('{"total_duration":1.5}' | ConvertFrom-Json) 'nanoseconds' 'seconds')
    if (($durations | Where-Object Metric -eq 'total_duration_ms').Difference -ne 500 -or
        $null -ne ($durations | Where-Object Metric -eq 'load_duration_ms').Difference) { throw 'Mixed duration comparison failed.' }
    $before = '{"backend":"a","model":"private","seed":0,"backend_version":"v1"}' | ConvertFrom-Json
    $after = '{"backend":"a","model":"private","seed":0,"backend_version":"v2"}' | ConvertFrom-Json
    $conditions = @(Compare-GenerationConditions $before $after)
    if (($conditions | Where-Object Condition -eq 'seed').State -ne 'equal' -or
        ($conditions | Where-Object Condition -eq 'backend_version').State -ne 'different' -or
        ($conditions | Where-Object Condition -eq 'model_revision').State -ne 'unknown' -or
        ($conditions | ConvertTo-Json -Compress) -match 'private') { throw 'Condition comparison failed.' }
    foreach ($invalid in @(
        '{"seed":false,"model":"","backend":42}' | ConvertFrom-Json
        '{"seed":1.5,"model":{},"backend":null}' | ConvertFrom-Json
    )) {
        $findings = @(Compare-GenerationConditions $invalid $invalid | Where-Object { $_.Condition -in @('seed','model','backend') })
        if ($findings.Count -ne 3 -or @($findings | Where-Object State -ne 'unknown').Count) {
            throw 'Invalid conditions were treated as reproducible.'
        }
    }
    'Generation comparison self-test passed.'
} else {
    if ($DurationUnit -and ($PreviousDurationUnit -or $CurrentDurationUnit)) {
        throw 'Specify a shared duration unit or separate units, not both.'
    }
    if (($PreviousDurationUnit -and !$CurrentDurationUnit) -or ($CurrentDurationUnit -and !$PreviousDurationUnit)) {
        throw 'Specify both previous and current duration units.'
    }
    $first = Read-GenerationResult (Get-Content -LiteralPath $Previous -Raw -Encoding UTF8)
    $second = Read-GenerationResult (Get-Content -LiteralPath $Current -Raw -Encoding UTF8)
    Compare-GenerationResults $first $second
    if ($CompareConditions) { Compare-GenerationConditions $first $second }
    if ($CompareUnixTimestamps) { Compare-UnixCreationTimes $first $second }
    if ($DurationUnit) {
        Compare-ReportedDurations $first $second $DurationUnit $DurationUnit
        Compare-GenerationRates $first $second $DurationUnit $DurationUnit
    } elseif ($PreviousDurationUnit) {
        Compare-ReportedDurations $first $second $PreviousDurationUnit $CurrentDurationUnit
        Compare-GenerationRates $first $second $PreviousDurationUnit $CurrentDurationUnit
    }
}
