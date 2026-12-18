[CmdletBinding(DefaultParameterSetName = 'File')]
param(
    [Parameter(Mandatory, ParameterSetName = 'File')][string]$Observations,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

if (!('ReplayJson' -as [type])) {
    Add-Type -Path (Join-Path $PSScriptRoot 'ReplayJson.cs')
}

function Read-DownloadObservations {
    param([string]$Json)
    $fields = [ReplayJson]::Read($Json, @())
    if (!$fields.ContainsKey('') -or $fields[''] -cne 'array') { throw 'Expected a JSON array.' }
    $records = ConvertFrom-Json -InputObject $Json
    if ($records -isnot [array]) { $records = ,$records }
    # Remove the PowerShell wrapper that Windows PowerShell adds to JSON arrays.
    $plainRecords = [object[]]::new($records.Count)
    [Array]::Copy($records, $plainRecords, $records.Count)
    $converted = [ReplayJson]::Read((ConvertTo-Json -InputObject $plainRecords -Depth 100 -Compress), @())
    if (![string]::Equals([ReplayJson]::Subtree($fields, ''), [ReplayJson]::Subtree($converted, ''),
        [StringComparison]::Ordinal)) { throw 'Download observations JSON conversion changed the input.' }
    return ,$plainRecords
}

function Get-DownloadLifecycleFinding {
    param($Records)
    if ($Records -isnot [array] -or !$Records.Count) { throw 'Expected a non-empty observation array.' }
    $job = $null
    $terminal = $false
    $findings = [System.Collections.Generic.List[object]]::new()
    for ($index = 0; $index -lt $Records.Count; $index++) {
        $record = $Records[$index]
        $fields = [System.Collections.Generic.Dictionary[string,object]]::new([StringComparer]::Ordinal)
        if ($record -is [System.Management.Automation.PSCustomObject]) {
            foreach ($property in $record.PSObject.Properties) { $fields.Add($property.Name, $property.Value) }
        }
        $status = $fields['status']
        $id = $fields['job_id']
        $state = if ($terminal) { 'after-terminal' }
            elseif ($status -isnot [string] -or $status -cnotin @('downloading','paused','completed','failed','already_downloaded')) { 'unknown-status' }
            elseif ($status -ceq 'already_downloaded') {
                if ($index -eq 0 -and !$fields.ContainsKey('job_id')) { 'already-downloaded' } else { 'invalid-observation' }
            }
            elseif ($id -isnot [string] -or [string]::IsNullOrEmpty($id)) { 'missing-job-id' }
            elseif ($null -ne $job -and ![string]::Equals($job, $id, [StringComparison]::Ordinal)) { 'different-job' }
            else { $status }
        if ($state -cin @('downloading','paused','completed','failed')) {
            if ($null -eq $job) { $job = $id }
        }
        if ($state -cin @('completed','failed','already-downloaded')) { $terminal = $true }
        $findings.Add([pscustomobject]@{ Index = $index; State = $state })
        if ($state -cin @('unknown-status','invalid-observation','missing-job-id','different-job','after-terminal')) { break }
    }
    [pscustomobject]@{ Terminal = $terminal; Observations = $findings.ToArray() }
}

if ($SelfTest) {
    $valid = '[{"job_id":"private","status":"downloading"},{"job_id":"private","status":"paused"},{"job_id":"private","status":"downloading"},{"job_id":"private","status":"completed"}]' | ConvertFrom-Json
    $result = Get-DownloadLifecycleFinding $valid
    if (!$result.Terminal -or $result.Observations.Count -ne 4 -or $result.Observations[3].State -ne 'completed') { throw 'Completion failed.' }
    foreach ($case in @(
        @{ Json = '[{"status":"already_downloaded"}]'; State = 'already-downloaded'; Terminal = $true },
        @{ Json = '[{"job_id":"a","status":"downloading"},{"job_id":"b","status":"completed"}]'; State = 'different-job'; Terminal = $false },
        @{ Json = '[{"job_id":"a","status":"failed"},{"job_id":"a","status":"completed"}]'; State = 'after-terminal'; Terminal = $true },
        @{ Json = '[{"job_id":"a","Status":"completed"}]'; State = 'unknown-status'; Terminal = $false },
        @{ Json = '[{"status":"downloading"}]'; State = 'missing-job-id'; Terminal = $false })) {
        $records = ConvertFrom-Json -InputObject $case.Json
        if ($records -isnot [array]) { $records = ,$records }
        $finding = Get-DownloadLifecycleFinding $records
        if ($finding.Terminal -ne $case.Terminal -or $finding.Observations[-1].State -ne $case.State) { throw 'Lifecycle boundary failed.' }
    }
    foreach ($invalid in @('[{"job_id":"a","status":"failed","sta\u0074us":"completed"}]',
        '{"status":"completed"}', '[{"extra":0.12345678901234567890123456789}]')) {
        $rejected = $false
        try { Read-DownloadObservations $invalid | Out-Null } catch { $rejected = $true }
        if (!$rejected) { throw 'Ambiguous download observations must be rejected.' }
    }
    $single = Read-DownloadObservations '[{"status":"already_downloaded"}]'
    if ($single -isnot [array] -or !(Get-DownloadLifecycleFinding $single).Terminal) { throw 'Single observation failed.' }
    'Download lifecycle inspection self-test passed.'
} else {
    $json = Get-Content -LiteralPath $Observations -Raw -Encoding UTF8
    $records = Read-DownloadObservations $json
    Get-DownloadLifecycleFinding $records
}
