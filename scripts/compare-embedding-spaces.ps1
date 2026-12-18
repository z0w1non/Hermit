[CmdletBinding(DefaultParameterSetName = 'Files')]
param(
    [Parameter(Mandatory, ParameterSetName = 'Files')][string]$Previous,
    [Parameter(Mandatory, ParameterSetName = 'Files')][string]$Current,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

if (!('ReplayJson' -as [type])) {
    Add-Type -Path (Join-Path $PSScriptRoot 'ReplayJson.cs')
}

function Read-EmbeddingMetadata {
    param([string]$Json)
    $fields = [ReplayJson]::Read($Json, @())
    if (!$fields.ContainsKey('') -or $fields[''] -cne 'object') { throw 'Expected embedding metadata object.' }
    $value = ConvertFrom-Json -InputObject $Json
    $converted = [ReplayJson]::Read((ConvertTo-Json -InputObject $value -Depth 100 -Compress), @())
    if (![string]::Equals([ReplayJson]::Subtree($fields, ''), [ReplayJson]::Subtree($converted, ''),
        [StringComparison]::Ordinal)) { throw 'Embedding metadata JSON conversion changed the input.' }
    return $value
}

# Metadata must be supplied by the caller. Matching metadata alone cannot prove equivalence.
function Compare-EmbeddingSpaces {
    param($Before, $After)
    $unknown = @()
    $different = @()
    foreach ($name in 'backend', 'model', 'revision', 'dimensions', 'normalization', 'input_purpose') {
        $left = $null
        $right = $null
        if ($Before -is [System.Management.Automation.PSCustomObject]) {
            foreach ($property in $Before.PSObject.Properties) {
                if ($property.Name -ceq $name) { $left = $property; break }
            }
        }
        if ($After -is [System.Management.Automation.PSCustomObject]) {
            foreach ($property in $After.PSObject.Properties) {
                if ($property.Name -ceq $name) { $right = $property; break }
            }
        }
        if ($null -eq $left -or $null -eq $right -or $null -eq $left.Value -or $null -eq $right.Value -or
            ($left.Value -is [string] -and [string]::IsNullOrWhiteSpace($left.Value)) -or
            ($right.Value -is [string] -and [string]::IsNullOrWhiteSpace($right.Value))) {
            $unknown += $name
            continue
        }
        $leftInteger = $left.Value -is [int] -or $left.Value -is [long]
        $rightInteger = $right.Value -is [int] -or $right.Value -is [long]
        if (($name -eq 'dimensions' -and (!$leftInteger -or !$rightInteger -or $left.Value -le 0 -or $right.Value -le 0)) -or
            ($name -ne 'dimensions' -and ($left.Value -isnot [string] -or $right.Value -isnot [string]))) {
            $unknown += $name
            continue
        }
        if ((ConvertTo-Json -InputObject $left.Value -Compress) -cne
            (ConvertTo-Json -InputObject $right.Value -Compress)) { $different += $name }
    }
    $state = if ($different.Count) { 'different' } elseif ($unknown.Count) { 'unknown' } else { 'matching-metadata' }
    [pscustomobject]@{ State = $state; Different = $different; Unknown = $unknown }
}

if ($SelfTest) {
    foreach ($invalidInput in @('{"model":"a","mod\u0065l":"b"}', '[]',
        '{"dimensions":0.12345678901234567890123456789}')) {
        $rejected = $false
        try { Read-EmbeddingMetadata $invalidInput | Out-Null } catch { $rejected = $true }
        if (!$rejected) { throw 'Ambiguous embedding metadata must be rejected.' }
    }
    $a = '{"backend":"a","model":"m","revision":"r","dimensions":2,"normalization":"l2","input_purpose":"query"}' | ConvertFrom-Json
    $b = '{"backend":"a","model":"m","revision":"s","dimensions":2,"normalization":"l2","input_purpose":"query"}' | ConvertFrom-Json
    $partial = '{"dimensions":2}' | ConvertFrom-Json
    $invalid = '{"dimensions":{"value":2},"model":false}' | ConvertFrom-Json
    $wrongCase = '{"Dimensions":2,"Model":"m"}' | ConvertFrom-Json
    if ((Compare-EmbeddingSpaces $a $a).State -ne 'matching-metadata' -or
        (Compare-EmbeddingSpaces $a $b).Different -notcontains 'revision' -or
        (Compare-EmbeddingSpaces $partial $partial).State -ne 'unknown' -or
        (Compare-EmbeddingSpaces $invalid $invalid).Unknown -notcontains 'dimensions' -or
        (Compare-EmbeddingSpaces $wrongCase $wrongCase).Unknown -notcontains 'dimensions' -or
        (Compare-EmbeddingSpaces $wrongCase $wrongCase).Unknown -notcontains 'model') { throw 'Embedding space comparison failed.' }
    'Embedding space comparison self-test passed.'
} else {
    $before = Read-EmbeddingMetadata (Get-Content -LiteralPath $Previous -Raw -Encoding UTF8)
    $after = Read-EmbeddingMetadata (Get-Content -LiteralPath $Current -Raw -Encoding UTF8)
    Compare-EmbeddingSpaces $before $after
}
