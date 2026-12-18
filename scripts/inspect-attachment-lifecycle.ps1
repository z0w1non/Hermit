[CmdletBinding(DefaultParameterSetName = 'File')]
param(
    [Parameter(Mandatory, ParameterSetName = 'File')][string]$Observations,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'
if (!('ReplayJson' -as [type])) { Add-Type -Path (Join-Path $PSScriptRoot 'ReplayJson.cs') }

function Read-AttachmentObservations {
    param([string]$Json)
    $fields = [ReplayJson]::Read($Json, @())
    if (!$fields.ContainsKey('') -or $fields[''] -cne 'array') { throw 'Expected an observation array.' }
    $records = ConvertFrom-Json -InputObject $Json
    if ($records -isnot [array]) { $records = ,$records }
    $plain = [object[]]::new($records.Count)
    [Array]::Copy($records, $plain, $records.Count)
    $converted = [ReplayJson]::Read((ConvertTo-Json -InputObject $plain -Depth 100 -Compress), @())
    if (![string]::Equals([ReplayJson]::Subtree($fields, ''), [ReplayJson]::Subtree($converted, ''),
        [StringComparison]::Ordinal)) { throw 'Observation conversion changed the input.' }
    return ,$plain
}

function Get-AttachmentFindings {
    param($Records)
    if ($Records -isnot [array] -or !$Records.Count) { throw 'Expected observations.' }
    $resources = [System.Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
    $findings = [System.Collections.Generic.List[object]]::new()
    for ($index = 0; $index -lt $Records.Count; ++$index) {
        $fields = [System.Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
        if ($Records[$index] -is [System.Management.Automation.PSCustomObject]) {
            foreach ($property in $Records[$index].PSObject.Properties) { $fields.Add($property.Name, $property.Value) }
        }
        $id = $fields['reference']; $backend = $fields['backend']; $connection = $fields['connection']
        $kind = $fields['kind']; $event = $fields['event']; $owner = $fields['owner']; $freshness = $fields['freshness']
        $state = 'unknown'
        if ($id -is [string] -and $id.Length -gt 0 -and $backend -is [string] -and $backend.Length -gt 0 -and
            $connection -is [string] -and $connection.Length -gt 0 -and
            $kind -is [string] -and $kind -cin @('server-id','url','local-file') -and
            $event -is [string] -and $event -cin @('created','use','deleted') -and
            $owner -is [string] -and $owner -cin @('user','server')) {
            # JSON encodes the tuple without ambiguous delimiter collisions.
            $key = ConvertTo-Json -InputObject @($backend, $connection, $kind, $id) -Compress
            if ($event -ceq 'created') {
                if ($resources.ContainsKey($key)) { $state = 'duplicate-creation' }
                else { $resources.Add($key, @{ Owner = $owner; Deleted = $false }); $state = 'created' }
            } elseif (!$resources.ContainsKey($key)) {
                $state = if ($event -ceq 'deleted') { 'unknown-ownership' } else { 'unknown-reference' }
            } else {
                $resource = $resources[$key]
                if ($resource.Deleted) { $state = 'deleted-reference' }
                elseif ($owner -cne $resource.Owner) { $state = 'ownership-mismatch' }
                elseif ($event -ceq 'deleted' -and $owner -ceq 'user') { $state = 'user-resource-deletion' }
                elseif ($event -ceq 'deleted') { $resource.Deleted = $true; $state = 'deleted' }
                elseif ($freshness -is [string] -and $freshness -ceq 'expired') { $state = 'expired-reference' }
                elseif ($freshness -is [string] -and $freshness -ceq 'current') { $state = 'usable' }
                else { $state = 'freshness-unknown' }
            }
        }
        $findings.Add([pscustomobject]@{ Index = $index; State = $state })
    }
    return ,$findings.ToArray()
}

if ($SelfTest) {
    $json = '[{"reference":"a","backend":"b","connection":"one","kind":"server-id","owner":"server","event":"created"},
    {"reference":"a","backend":"b","connection":"two","kind":"server-id","owner":"server","event":"use"},
    {"reference":"a","backend":"b","connection":"one","kind":"server-id","owner":"server","event":"use","freshness":"expired"},
    {"reference":"a","backend":"b","connection":"one","kind":"server-id","owner":"server","event":"deleted"},
    {"reference":"a","backend":"b","connection":"one","kind":"server-id","owner":"server","event":"use"},
    {"reference":"x","backend":"b","connection":"one","kind":"local-file","owner":"user","event":"created"},
    {"reference":"x","backend":"b","connection":"one","kind":"local-file","owner":"user","event":"deleted"}]'
    $states = @(Get-AttachmentFindings (Read-AttachmentObservations $json) | ForEach-Object { $_.State })
    if (($states -join ',') -cne 'created,unknown-reference,expired-reference,deleted,deleted-reference,created,user-resource-deletion') {
        throw 'Attachment lifecycle boundary failed.'
    }
    $rejected = $false
    try { Read-AttachmentObservations '[{"event":"use","event":"deleted"}]' | Out-Null } catch { $rejected = $true }
    if (!$rejected) { throw 'Duplicate keys must be rejected.' }
    'Attachment lifecycle inspection self-test passed.'
} else {
    Get-AttachmentFindings (Read-AttachmentObservations (Get-Content -LiteralPath $Observations -Raw -Encoding UTF8))
}
