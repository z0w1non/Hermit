[CmdletBinding(DefaultParameterSetName = 'Compare')]
param(
    [Parameter(Mandatory, ParameterSetName = 'Compare')][string]$Previous,
    [Parameter(Mandatory, ParameterSetName = 'Compare')][string]$Current,
    [Parameter(ParameterSetName = 'Compare')][string]$Coverage,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

function Get-SchemaLeaves {
    param($Value, [string]$Path, $Leaves)
    if ($null -eq $Value) { $Leaves[$Path] = 'null:'; return }
    if ($Value -is [System.Management.Automation.PSCustomObject]) {
        $Leaves[$Path] = 'object'
        foreach ($property in $Value.PSObject.Properties) {
            $segment = $property.Name.Replace('~', '~0').Replace('/', '~1')
            Get-SchemaLeaves $property.Value "$Path/$segment" $Leaves
        }
    } elseif ($Value -is [array]) {
        $Leaves[$Path] = 'array'
        for ($index = 0; $index -lt $Value.Length; $index++) {
            Get-SchemaLeaves $Value[$index] "$Path/$index" $Leaves
        }
    } else {
        $Leaves[$Path] = 'value:' + (ConvertTo-Json -InputObject $Value -Compress)
    }
}

function Compare-Schema {
    param($Before, $After)
    if ($null -eq $Before -or $null -eq $After -or $null -eq $Before.paths -or $null -eq $After.paths) {
        throw 'Both documents must contain OpenAPI paths.'
    }
    $left = [System.Collections.Generic.Dictionary[string,string]]::new([StringComparer]::Ordinal)
    $right = [System.Collections.Generic.Dictionary[string,string]]::new([StringComparer]::Ordinal)
    Get-SchemaLeaves $Before '' $left
    Get-SchemaLeaves $After '' $right
    $keys = [System.Collections.Generic.HashSet[string]]::new($left.Keys, [StringComparer]::Ordinal)
    $keys.UnionWith($right.Keys)
    $ordered = [string[]]@($keys)
    [Array]::Sort($ordered, [StringComparer]::Ordinal)
    foreach ($key in $ordered) {
        $change = if (!$left.ContainsKey($key)) { 'added' }
            elseif (!$right.ContainsKey($key)) { 'removed' }
            elseif ($left[$key] -cne $right[$key]) { 'changed' } else { $null }
        if ($change) { [pscustomobject]@{ Change = $change; Path = $key } }
    }
}

function Find-CoverageCandidates {
    param([string[]]$Rows, [string]$Route, [string]$Method)
    foreach ($row in $Rows) {
        $cells = $row -split '(?<!\\)\|'
        if ($cells.Length -lt 7) { continue }
        $paths = @([regex]::Matches($cells[3], '`([^`]+)`') | ForEach-Object { $_.Groups[1].Value })
        $methodMatches = !$Method -or $cells[3] -match "(?i)\b$([regex]::Escape($Method))\s+``"
        if ($paths -ccontains $Route -and $methodMatches) {
            $implementation = $cells[5].Trim()
            $references = @([regex]::Matches($implementation, '`([^`]+)`') | ForEach-Object { $_.Groups[1].Value })
            [pscustomobject]@{ Id = $cells[1].Trim(); Backend = $cells[2].Trim(); Implementation = $implementation
                OptionCandidates = @($references | Where-Object { $_ -match '^--[a-z][a-z0-9-]*$' })
                TestCandidates = @($references | Where-Object { $_ -match '^ExceptionSafeMain\.|^test/' }) }
        }
    }
}

if ($SelfTest) {
    $before = '{"paths":{"/generate":{"post":{"parameters":[{"name":"seed"}]}}},"components":{"schemas":{"A":{"type":"string"}}}}' | ConvertFrom-Json
    $same = '{"components":{"schemas":{"A":{"type":"string"}}},"paths":{"/generate":{"post":{"parameters":[{"name":"seed"}]}}}}' | ConvertFrom-Json
    if (@(Compare-Schema $before $same).Count -ne 0) { throw 'Object order affected comparison.' }
    $after = '{"paths":{"/generate":{"post":{"parameters":[{"name":"temperature"}],"required":true}}},"components":{"schemas":{"A":{"type":"integer"}}}}' | ConvertFrom-Json
    $diff = @(Compare-Schema $before $after)
    if ($diff.Count -ne 3 -or !($diff | Where-Object { $_.Path -eq '/components/schemas/A/type' -and $_.Change -eq 'changed' })) {
        throw 'Changed fields were not detected.'
    }
    $removed = '{"paths":{}}' | ConvertFrom-Json
    if (!(@(Compare-Schema $before $removed) | Where-Object { $_.Change -eq 'removed' })) { throw 'Removal was not detected.' }
    $caseBefore = '{"paths":{"/a":{}},"value":null}' | ConvertFrom-Json
    $caseAfter = '{"paths":{"/A":{}},"value":"null"}' | ConvertFrom-Json
    $caseDiff = @(Compare-Schema $caseBefore $caseAfter)
    if (!($caseDiff | Where-Object { $_.Path -eq '/value' -and $_.Change -eq 'changed' }) -or
        !($caseDiff | Where-Object { $_.Path -ceq '/paths/~1a' -and $_.Change -eq 'removed' })) {
        throw 'Case-sensitive paths or null types were not distinguished.'
    }
    $rows = @('| ABC-001 | sample | POST `/a` | input | adapter | status |', '| ABC-002 | sample | GET `/abc` | input | adapter | status |')
    $matches = @(Find-CoverageCandidates $rows '/a')
    if ($matches.Count -ne 1 -or $matches[0].Id -ne 'ABC-001') { throw 'Route matching failed.' }
    if (@(Find-CoverageCandidates $rows '/a' 'get').Count -ne 0 -or
        @(Find-CoverageCandidates $rows '/a' 'post').Count -ne 1) { throw 'Method matching failed.' }
    $references = @(Find-CoverageCandidates @('| ABC-003 | sample | POST `/b` | input | `--sample` `test/a.cpp` | status |') '/b')
    if ($references[0].OptionCandidates[0] -ne '--sample' -or $references[0].TestCandidates[0] -ne 'test/a.cpp') {
        throw 'Candidate references were not detected.'
    }
    'Schema comparison self-test passed.'
} else {
    $before = Get-Content -LiteralPath $Previous -Raw -Encoding UTF8 | ConvertFrom-Json
    $after = Get-Content -LiteralPath $Current -Raw -Encoding UTF8 | ConvertFrom-Json
    $changes = @(Compare-Schema $before $after)
    if (!$Coverage) { $changes; return }
    $rows = @(Get-Content -LiteralPath $Coverage -Encoding UTF8 | Where-Object { $_ -match '^\| [A-Z]+-\d+ \|' })
    foreach ($change in $changes) {
        $segments = $change.Path.Split('/')
        $route = if ($segments.Length -gt 2 -and $segments[1] -eq 'paths') {
            $segments[2].Replace('~1', '/').Replace('~0', '~')
        } else { $null }
        $method = if ($segments.Length -gt 3 -and $segments[3] -in @('get','post','put','patch','delete','head','options','trace')) { $segments[3] } else { $null }
        $candidates = @(if ($route) { Find-CoverageCandidates $rows $route $method })
        $ids = @($candidates | ForEach-Object { $_.Id })
        [pscustomobject]@{
            Change = $change.Change
            Path = $change.Path
            Route = $route
            Method = $method
            CandidateIds = $ids -join ','
            Candidates = @($candidates)
            Review = if ($null -eq $route) { 'Shared schema: review references manually' }
                elseif ($ids.Count -eq 0) { 'Unmapped route: review manually' }
                else { 'Review candidate adapters, options, tests and documentation' }
        }
    }
}
