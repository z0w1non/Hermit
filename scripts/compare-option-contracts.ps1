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

function Get-OptionContracts {
    param($Snapshot)
    $json = if ($Snapshot -is [string]) { $Snapshot } else { ConvertTo-Json -InputObject $Snapshot -Depth 100 -Compress }
    $values = [ReplayJson]::Read($json, @())
    if (!$values.ContainsKey('/options') -or $values['/options'] -cne 'object') { throw 'Expected an options object.' }
    $contracts = [System.Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
    foreach ($entry in $values.Keys | Where-Object { $_ -cmatch '^/options/[^/]*$' }) {
        if ($values[$entry] -cne 'object') { throw 'Invalid option contract.' }
        $name = $entry.Substring(9).Replace('~1', '/').Replace('~0', '~')
        $fields = [System.Collections.Generic.Dictionary[string,string]]::new([StringComparer]::Ordinal)
        foreach ($field in 'default', 'scope', 'type', 'replacement') {
            $path = $entry + '/' + $field
            $fields.Add($field, $(if (!$values.ContainsKey($path)) { 'missing' }
                elseif ($values[$path].StartsWith('string:', [StringComparison]::Ordinal)) { 'value:' + $values[$path] }
                elseif ($values[$path] -ceq 'null') { 'value:null' }
                else { 'tree:' + [ReplayJson]::Subtree($values, $path) }))
        }
        $contracts.Add($name, $fields)
    }
    return $contracts
}
function Get-RemovalGuidance {
    param($Contract, $CurrentContracts)
    $replacement = $Contract['replacement']
    if ($replacement -ceq 'value:null') { return 'retired' }
    if (!$replacement.StartsWith('value:')) { return 'manual-review' }
    # Only an explicitly named, existing option can be a rename candidate.
    if (!$replacement.StartsWith('value:string:', [StringComparison]::Ordinal)) { return 'manual-review' }
    $name = $replacement.Substring(13)
    if ($name -isnot [string] -or $name -cnotmatch '^--[a-z][a-z0-9-]*$' -or
        !$CurrentContracts.ContainsKey($name)) { return 'manual-review' }
    $target = $CurrentContracts[$name]
    foreach ($field in 'default', 'scope', 'type') {
        if ($Contract[$field] -eq 'missing' -or ![string]::Equals($Contract[$field], $target[$field], [StringComparison]::Ordinal)) {
            return 'manual-review'
        }
    }
    return 'rename-candidate'
}

function Compare-OptionContracts {
    param($Before, $After)
    $left = Get-OptionContracts $Before
    $right = Get-OptionContracts $After
    $names = [System.Collections.Generic.HashSet[string]]::new($left.Keys, [StringComparer]::Ordinal)
    $names.UnionWith($right.Keys)
    $ordered = [string[]]@($names)
    [Array]::Sort($ordered, [StringComparer]::Ordinal)
    foreach ($name in $ordered) {
        if (!$left.ContainsKey($name)) {
            [pscustomobject]@{ Option = $name; Change = 'added'; Field = $null; Migration = 'none'; Replacement = $null }
        } elseif (!$right.ContainsKey($name)) {
            $migration = Get-RemovalGuidance $left[$name] $right
            $replacement = if ($migration -eq 'rename-candidate') {
                $left[$name]['replacement'].Substring(13)
            } else { $null }
            [pscustomobject]@{ Option = $name; Change = 'removed'; Field = $null
                Migration = $migration; Replacement = $replacement }
        } else {
            foreach ($field in 'default', 'scope', 'type', 'replacement') {
                if (![string]::Equals($left[$name][$field], $right[$name][$field], [StringComparison]::Ordinal)) {
                    [pscustomobject]@{ Option = $name; Change = 'changed'; Field = $field; Migration = 'manual-review'; Replacement = $null }
                }
            }
        }
    }
}

if ($SelfTest) {
    $preciseA = '{"options":{"--x":{"default":9007199254740992,"scope":{"A":1,"a":2}}}}'
    $preciseB = '{"options":{"--x":{"default":9007199254740993,"scope":{"a":2,"A":1}}}}'
    $preciseChanges = @(Compare-OptionContracts $preciseA $preciseB)
    if ($preciseChanges.Count -ne 1 -or $preciseChanges[0].Field -cne 'default') {
        throw 'Exact numeric or case-sensitive object comparison failed.'
    }
    $rejected = $false
    try { $null = Get-OptionContracts '{"options":{"--x":{"default":1,"default":2}}}' } catch { $rejected = $true }
    if (!$rejected) { throw 'Duplicate contract keys were accepted.' }
    $ordered = '{"options":{"--x":{"default":{"a":1,"b":[null,2]},"scope":["a","b"]}}}' | ConvertFrom-Json
    $reordered = '{"options":{"--x":{"scope":["a","b"],"default":{"b":[null,2],"a":1}}}}' | ConvertFrom-Json
    if (@(Compare-OptionContracts $ordered $reordered).Count) { throw 'Object ordering changed the contract.' }
    $changed = '{"options":{"--x":{"scope":["b","a"],"default":{"b":[null,2],"a":1}}}}' | ConvertFrom-Json
    $orderChanges = @(Compare-OptionContracts $ordered $changed)
    if ($orderChanges.Count -ne 1 -or $orderChanges[0].Field -ne 'scope') { throw 'Array order was lost.' }
    $empty = '{"options":{"--x":{"default":[],"scope":[null]}}}' | ConvertFrom-Json
    $nullValue = '{"options":{"--x":{"default":null,"scope":[]}}}' | ConvertFrom-Json
    if (@(Compare-OptionContracts $empty $nullValue).Count -ne 2) { throw 'Empty arrays and null were conflated.' }
    $unicodeA = [pscustomobject]@{ options = [pscustomobject]@{ '--x' = [pscustomobject]@{ default = [string][char]0x00e9 } } }
    $unicodeB = [pscustomobject]@{ options = [pscustomobject]@{ '--x' = [pscustomobject]@{ default = 'e' + [char]0x0301 } } }
    if (@(Compare-OptionContracts $unicodeA $unicodeB).Count -ne 1) { throw 'Distinct Unicode values were conflated.' }
    $before = '{"options":{"--a":{"default":"private","scope":["one"]},"--old":{}}}' | ConvertFrom-Json
    $after = '{"options":{"--a":{"default":null,"scope":["two"]},"--new":{}}}' | ConvertFrom-Json
    $changes = @(Compare-OptionContracts $before $after)
    $actual = @($changes | ForEach-Object { "$($_.Option)/$($_.Change)/$($_.Field)" })
    foreach ($expected in '--a/changed/default', '--a/changed/scope', '--old/removed/', '--new/added/') {
        if ($expected -notin $actual) { throw 'Option contract comparison failed.' }
    }
    if (($changes | ConvertTo-Json -Compress) -match 'private' -or
        @(Compare-OptionContracts $before $before).Count -ne 0) { throw 'Option contract isolation failed.' }
    $old = '{"options":{"--old":{"default":0,"scope":["generate"],"type":"int","replacement":"--new"},"--gone":{"replacement":null},"--changed":{"default":1,"scope":["generate"],"type":"int","replacement":"--new"},"--unknown":{}}}' | ConvertFrom-Json
    $new = '{"options":{"--new":{"default":0,"scope":["generate"],"type":"int"}}}' | ConvertFrom-Json
    $guidance = @(Compare-OptionContracts $old $new | Where-Object Change -eq 'removed')
    $actualGuidance = @($guidance | ForEach-Object { '{0}/{1}' -f $_.Option, $_.Migration })
    if (($guidance | Where-Object Option -eq '--old').Replacement -cne '--new') {
        throw 'Rename candidate target missing.'
    }
    foreach ($expected in '--old/rename-candidate', '--gone/retired', '--changed/manual-review', '--unknown/manual-review') {
        if ($expected -notin $actualGuidance) {
            throw "Migration guidance failed for $expected. Actual: $($actualGuidance -join ', ')"
        }
    }
    $wrongCase = '{"Options":{"--old":{}}}' | ConvertFrom-Json
    $rejected = $false
    try { $null = Get-OptionContracts $wrongCase } catch { $rejected = $true }
    if (!$rejected) { throw 'Snapshot field names must be case-sensitive.' }
    $caseFields = '{"options":{"--a":{"Default":1}}}' | ConvertFrom-Json
    $exactFields = '{"options":{"--a":{"default":1}}}' | ConvertFrom-Json
    if (@(Compare-OptionContracts $caseFields $exactFields | Where-Object Field -eq 'default').Count -ne 1) {
        throw 'Contract field names must be case-sensitive.'
    }
    'Option contract comparison self-test passed.'
} else {
    $before = Get-Content -LiteralPath $Previous -Raw -Encoding UTF8
    $after = Get-Content -LiteralPath $Current -Raw -Encoding UTF8
    Compare-OptionContracts $before $after
}
