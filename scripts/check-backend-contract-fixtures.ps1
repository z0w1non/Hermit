[CmdletBinding()]
param([string]$Path, [switch]$SelfTest)

$ErrorActionPreference = 'Stop'

function Test-ContractFixtures {
    param($Contracts)
    if ($null -eq $Contracts -or $Contracts.PSObject.Properties.Count -eq 0) { throw 'No contracts found.' }
    foreach ($entry in $Contracts.PSObject.Properties) {
        $contract = $entry.Value
        $uri = $null
        if (![Uri]::TryCreate([string]$contract.source, [UriKind]::Absolute, [ref]$uri) -or $uri.Scheme -ne 'https' -or
            $contract.source_checked -notmatch '^\d{4}-\d{2}-\d{2}$' -or
            [string]::IsNullOrWhiteSpace($contract.operation) -or $contract.target -notmatch '^/' -or
            $contract.request -isnot [pscustomobject] -or
            ($contract.response -isnot [pscustomobject] -and [string]::IsNullOrWhiteSpace($contract.response_content_type))) {
            throw "Invalid contract metadata: $($entry.Name)"
        }
        $date = [datetime]::MinValue
        if (![datetime]::TryParseExact($contract.source_checked, 'yyyy-MM-dd', [Globalization.CultureInfo]::InvariantCulture,
            [Globalization.DateTimeStyles]::None, [ref]$date)) { throw "Invalid source date: $($entry.Name)" }
        if ($contract.source_revision -and ($contract.source_revision -notmatch '^[0-9a-f]{40}$' -or
            (!$contract.source.Contains("/blob/$($contract.source_revision)/") -and
             !$contract.source.Contains('/wiki/')))) { throw "Invalid source revision: $($entry.Name)" }
    }
}

if ($SelfTest) {
    $valid = '{"sample":{"source":"https://example.org/api","source_checked":"2026-12-16","operation":"test","target":"/test","request":{},"response":{}}}' | ConvertFrom-Json
    Test-ContractFixtures $valid
    $valid.sample.target = 'invalid'
    $rejected = $false
    try { Test-ContractFixtures $valid } catch { $rejected = $true }
    if (!$rejected) { throw 'Invalid fixture was accepted.' }
    'Fixture validation self-test passed.'
} else {
    if (!$Path) { $Path = Join-Path $PSScriptRoot '../test/core/fixtures/backend-contracts.json' }
    $contracts = Get-Content -LiteralPath $Path -Raw -Encoding UTF8 | ConvertFrom-Json
    Test-ContractFixtures $contracts
    'Contract fixture metadata validated.'
}
