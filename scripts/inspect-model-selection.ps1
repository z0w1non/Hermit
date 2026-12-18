[CmdletBinding(DefaultParameterSetName = 'File')]
param(
    [Parameter(Mandatory, ParameterSetName = 'File')][string]$Models,
    [Parameter(Mandatory, ParameterSetName = 'File')][string]$RequestModel,
    [Parameter(ParameterSetName = 'File')][string]$ResponseInstance,
    [Parameter(ParameterSetName = 'File')][string]$RefreshModels,
    [Parameter(ParameterSetName = 'File')][switch]$RefreshFailed,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

if (!('ReplayJson' -as [type])) {
    Add-Type -Path (Join-Path $PSScriptRoot 'ReplayJson.cs')
}

function Read-ModelSnapshot {
    param([string]$Json)
    $fields = [ReplayJson]::Read($Json, @())
    if (!$fields.ContainsKey('') -or $fields[''] -cne 'object') { throw 'Expected a model snapshot object.' }
    $snapshot = ConvertFrom-Json -InputObject $Json
    $converted = [ReplayJson]::Read((ConvertTo-Json -InputObject $snapshot -Depth 100 -Compress), @())
    if (![string]::Equals([ReplayJson]::Subtree($fields, ''), [ReplayJson]::Subtree($converted, ''),
        [StringComparison]::Ordinal)) { throw 'Model snapshot JSON conversion changed the input.' }
    return $snapshot
}

function Get-ExactModelField {
    param($Object, [string]$Name)
    if ($Object -isnot [System.Management.Automation.PSCustomObject]) { return $null }
    foreach ($property in $Object.PSObject.Properties) {
        if ($property.Name -ceq $Name) { return ,$property.Value }
    }
    return $null
}

function Get-ModelSelectionFinding {
    param($Snapshot, [string]$Requested, [string]$ResponseId)
    $models = Get-ExactModelField $Snapshot 'models'
    if ($models -isnot [array] -or [string]::IsNullOrEmpty($Requested)) {
        throw 'Expected a model list and a non-empty request identifier.'
    }
    $matches = [System.Collections.Generic.List[object]]::new()
    $responseMatches = [System.Collections.Generic.List[object]]::new()
    $invalid = [System.Collections.Generic.List[int]]::new()
    $invalidRows = [System.Collections.Generic.HashSet[int]]::new()
    for ($index = 0; $index -lt $models.Count; $index++) {
        $model = $models[$index]
        $key = Get-ExactModelField $model 'key'
        $instances = Get-ExactModelField $model 'loaded_instances'
        if ($key -isnot [string] -or [string]::IsNullOrEmpty($key) -or $instances -isnot [array]) {
            if ($invalidRows.Add($index)) { $invalid.Add($index) }
            continue
        }
        $keyMatch = [string]::Equals($key, $Requested, [StringComparison]::Ordinal)
        $instanceMatch = $false
        $loadedCount = 0
        $instanceIds = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
        foreach ($instance in $instances) {
            $id = Get-ExactModelField $instance 'id'
            if ($id -isnot [string] -or [string]::IsNullOrEmpty($id)) {
                if ($invalidRows.Add($index)) { $invalid.Add($index) }
                continue
            }
            if (-not $instanceIds.Add($id) -and $invalidRows.Add($index)) { $invalid.Add($index) }
            $loadedCount++
            if ([string]::Equals($id, $Requested, [StringComparison]::Ordinal)) { $instanceMatch = $true }
            if ($ResponseId -and [string]::Equals($id, $ResponseId, [StringComparison]::Ordinal)) {
                $responseMatches.Add([pscustomobject]@{ Index = $index; RequestedId = [string]::Equals($id, $Requested, [StringComparison]::Ordinal) })
            }
        }
        if ($keyMatch -or $instanceMatch) {
            $capabilities = Get-ExactModelField $model 'capabilities'
            $vision = Get-ExactModelField $capabilities 'vision'
            $tools = Get-ExactModelField $capabilities 'trained_for_tool_use'
            $matches.Add([pscustomobject]@{
                Index = $index; KeyMatch = $keyMatch; InstanceMatch = $instanceMatch; LoadedCount = $loadedCount
                Vision = $(if ($vision -is [bool]) { $vision } else { $null })
                Tools = $(if ($tools -is [bool]) { $tools } else { $null })
            })
        }
    }
    $state = if ($invalid.Count) { 'incomplete-snapshot' }
        elseif ($matches.Count -eq 0) { 'unmatched' }
        elseif ($matches.Count -gt 1) { 'ambiguous' }
        elseif ($matches[0].LoadedCount -eq 0) { 'unloaded' }
        elseif ($matches[0].KeyMatch -and -not $matches[0].InstanceMatch -and $matches[0].LoadedCount -gt 1) { 'multiple-loaded' }
        else { 'matched' }
    $responseState = if (-not $ResponseId) { 'unspecified' }
        elseif ($responseMatches.Count -eq 0) { 'absent-from-snapshot' }
        elseif ($responseMatches.Count -gt 1) { 'ambiguous' }
        elseif ($matches.Count -ne 1 -or $matches[0].Index -ne $responseMatches[0].Index) { 'outside-request-match' }
        elseif ($matches[0].InstanceMatch -and -not $responseMatches[0].RequestedId) { 'different-instance' }
        else { 'in-request-model' }
    [pscustomobject]@{ State = $state; Candidates = $matches.ToArray(); InvalidRows = $invalid.ToArray(); Response = $responseState }
}

function Get-ModelSnapshotSignature {
    param($Snapshot)
    $models = Get-ExactModelField $Snapshot 'models'
    if ($models -isnot [array]) { return $null }
    $rows = [System.Collections.Generic.List[string]]::new()
    $keys = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    $ids = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    foreach ($model in $models) {
        $key = Get-ExactModelField $model 'key'
        $instances = Get-ExactModelField $model 'loaded_instances'
        if ($key -isnot [string] -or !$key.Length -or !$keys.Add($key) -or $instances -isnot [array]) { return $null }
        $instanceIds = [System.Collections.Generic.List[string]]::new()
        foreach ($instance in $instances) {
            $id = Get-ExactModelField $instance 'id'
            if ($id -isnot [string] -or !$id.Length -or !$ids.Add($id)) { return $null }
            $instanceIds.Add($id)
        }
        $instanceIds.Sort([StringComparer]::Ordinal)
        $capabilities = Get-ExactModelField $model 'capabilities'
        $vision = Get-ExactModelField $capabilities 'vision'
        $tools = Get-ExactModelField $capabilities 'trained_for_tool_use'
        $row = [ordered]@{ key = $key; instances = $instanceIds.ToArray()
            vision = $(if ($vision -is [bool]) { $vision } else { $null })
            tools = $(if ($tools -is [bool]) { $tools } else { $null }) }
        $rows.Add((ConvertTo-Json -InputObject $row -Compress -Depth 5))
    }
    $rows.Sort([StringComparer]::Ordinal)
    return ConvertTo-Json -InputObject $rows.ToArray() -Compress -Depth 5
}

function Compare-ModelSnapshots {
    param($Previous, $Refreshed, [bool]$RefreshFailed)
    if ($RefreshFailed) { return 'refresh-failed' }
    if ($null -eq $Refreshed) { return 'not-refreshed' }
    $before = Get-ModelSnapshotSignature $Previous
    $after = Get-ModelSnapshotSignature $Refreshed
    if ($null -eq $before -or $null -eq $after) { return 'incomplete-snapshot' }
    if (![string]::Equals($before, $after, [StringComparison]::Ordinal)) { return 'changed' }
    return 'same-observed-state'
}

if ($SelfTest) {
    $snapshot = '{"models":[{"key":"a","loaded_instances":[{"id":"i1"},{"id":"i2"}],"capabilities":{"vision":false}},{"key":"b","loaded_instances":[]}]}' | ConvertFrom-Json
    foreach ($case in @(
        @{ Request = 'a'; Response = 'i2'; State = 'multiple-loaded'; Result = 'in-request-model' },
        @{ Request = 'i1'; Response = 'i2'; State = 'matched'; Result = 'different-instance' },
        @{ Request = 'b'; Response = 'new'; State = 'unloaded'; Result = 'absent-from-snapshot' },
        @{ Request = 'A'; Response = ''; State = 'unmatched'; Result = 'unspecified' })) {
        $finding = Get-ModelSelectionFinding $snapshot $case.Request $case.Response
        if ($finding.State -ne $case.State -or $finding.Response -ne $case.Result) { throw 'Selection inspection failed.' }
    }
    $snapshot.models[1].loaded_instances = @([pscustomobject]@{ id = 'a' })
    if ((Get-ModelSelectionFinding $snapshot 'a' '').State -ne 'ambiguous') { throw 'Identifier collision was missed.' }
    $snapshot.models[1].loaded_instances = @([pscustomobject]@{ id = $null })
    if ((Get-ModelSelectionFinding $snapshot 'a' '').State -ne 'incomplete-snapshot') { throw 'Invalid instance was missed.' }
    $snapshot.models[1].loaded_instances = @()
    $snapshot.models[0].loaded_instances += [pscustomobject]@{ id = 'i1' }
    if ((Get-ModelSelectionFinding $snapshot 'a' 'i1').State -ne 'incomplete-snapshot') { throw 'Duplicate instance was missed.' }
    $wrongCase = '{"models":[{"Key":"a","loaded_instances":[]},{"key":"b","loaded_instances":[{"ID":"i"}]}]}' | ConvertFrom-Json
    if ((Get-ModelSelectionFinding $wrongCase 'a' '').State -ne 'incomplete-snapshot') { throw 'Field names must be case-sensitive.' }
    $wrongCapability = '{"models":[{"key":"a","loaded_instances":[{"id":"i"}],"capabilities":{"Vision":true}}]}' | ConvertFrom-Json
    if ($null -ne (Get-ModelSelectionFinding $wrongCapability 'a' '').Candidates[0].Vision) { throw 'Unknown capability was accepted.' }
    $before = '{"models":[{"key":"a","loaded_instances":[{"id":"i1"},{"id":"i2"}],"capabilities":{"vision":true}},{"key":"b","loaded_instances":[]}]}' | ConvertFrom-Json
    $reordered = '{"models":[{"key":"b","loaded_instances":[]},{"key":"a","loaded_instances":[{"id":"i2"},{"id":"i1"}],"capabilities":{"vision":true}}]}' | ConvertFrom-Json
    if ((Compare-ModelSnapshots $before $reordered $false) -ne 'same-observed-state') { throw 'Ordering changed state.' }
    $reordered.models[1].capabilities.vision = $false
    if ((Compare-ModelSnapshots $before $reordered $false) -ne 'changed') { throw 'Capability change was missed.' }
    $reordered.models[1].loaded_instances = @()
    if ((Compare-ModelSnapshots $before $reordered $false) -ne 'changed') { throw 'Unload was missed.' }
    $reordered.models[0].loaded_instances = @([pscustomobject]@{ id = 'i1' }, [pscustomobject]@{ id = 'i1' })
    if ((Compare-ModelSnapshots $before $reordered $false) -ne 'incomplete-snapshot' -or
        (Compare-ModelSnapshots $before $null $true) -ne 'refresh-failed' -or
        (Compare-ModelSnapshots $before $null $false) -ne 'not-refreshed') { throw 'Uncertain freshness was accepted.' }
    foreach ($invalid in @('{"models":[],"mod\u0065ls":[]}',
        '{"models":[{"key":"a","key":"b"}]}', '[]',
        '{"models":[],"extra":0.12345678901234567890123456789}')) {
        $rejected = $false
        try { Read-ModelSnapshot $invalid | Out-Null } catch { $rejected = $true }
        if (!$rejected) { throw 'Ambiguous model snapshot must be rejected.' }
    }
    if ((Compare-ModelSnapshots (Read-ModelSnapshot '{"models":[]}') (Read-ModelSnapshot '{"models":[]}') $false) -ne 'same-observed-state') {
        throw 'Empty snapshot failed.'
    }
    'Model selection inspection self-test passed.'
} else {
    if ($RefreshFailed -and $RefreshModels) { throw 'Specify either a refresh snapshot or a failed refresh.' }
    $snapshot = Read-ModelSnapshot (Get-Content -LiteralPath $Models -Raw -Encoding UTF8)
    $refreshed = if ($RefreshModels) { Read-ModelSnapshot (Get-Content -LiteralPath $RefreshModels -Raw -Encoding UTF8) } else { $null }
    [pscustomobject]@{
        Selection = Get-ModelSelectionFinding $snapshot $RequestModel $ResponseInstance
        Freshness = Compare-ModelSnapshots $snapshot $refreshed ([bool]$RefreshFailed)
    }
}
