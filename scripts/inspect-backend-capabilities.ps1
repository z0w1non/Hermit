[CmdletBinding(DefaultParameterSetName = 'File')]
param(
    [Parameter(Mandatory, ParameterSetName = 'File')][string]$Schema,
    [Parameter(Mandatory, ParameterSetName = 'File')][string]$Route,
    [Parameter(Mandatory, ParameterSetName = 'File')][ValidateSet('get','post','put','patch','delete','head','options','trace')][string]$Method,
    [Parameter(ParameterSetName = 'File')][switch]$CompleteSchema,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

if (!('ReplayJson' -as [type])) {
    Add-Type -Path (Join-Path $PSScriptRoot 'ReplayJson.cs')
}

function Get-RouteEvidence {
    param([string]$Document, [string]$Path, [string]$Verb, [bool]$Complete)
    $Verb = $Verb.ToLowerInvariant()
    $fields = [ReplayJson]::Read($Document, @())
    if (!$fields.ContainsKey('/paths') -or $fields['/paths'] -cne 'object') { throw 'Expected an OpenAPI paths object.' }
    $version = $null
    if ($fields.ContainsKey('/info/version') -and $fields['/info/version'].StartsWith('string:', [StringComparison]::Ordinal)) {
        $version = $fields['/info/version'].Substring(7)
    }
    $pathKey = '/paths/' + $Path.Replace('~', '~0').Replace('/', '~1')
    if ($fields.ContainsKey($pathKey) -and $fields[$pathKey] -cne 'object') {
        return [pscustomobject]@{ Route = $Path; Method = $Verb; Evidence = 'invalid-schema'; SchemaVersion = $version }
    }
    $methodKey = $pathKey + '/' + $Verb
    $state = if ($fields.ContainsKey($methodKey) -and $fields[$methodKey] -ceq 'object') { 'documented' }
        elseif ($fields.ContainsKey($methodKey)) { 'invalid-schema' }
        elseif ($fields.ContainsKey($pathKey + '/$ref')) { 'unknown' }
        elseif ($Complete) { 'absent-from-complete-schema' } else { 'unknown' }
    [pscustomobject]@{ Route = $Path; Method = $Verb; Evidence = $state; SchemaVersion = $version }
}

if ($SelfTest) {
    $doc = '{"info":{"version":"fixture"},"paths":{"/a":{"post":{}}}}'
    if ((Get-RouteEvidence $doc '/a' 'post' $false).Evidence -ne 'documented' -or
        (Get-RouteEvidence $doc '/a' 'get' $false).Evidence -ne 'unknown' -or
        (Get-RouteEvidence $doc '/b' 'get' $true).Evidence -ne 'absent-from-complete-schema' -or
        (Get-RouteEvidence $doc '/A' 'post' $false).Evidence -ne 'unknown') { throw 'Capability evidence self-test failed.' }
    $malformed = '{"Info":{"version":"wrong"},"paths":{"/a":{"post":null},"/b":false}}'
    foreach ($path in '/a', '/b') {
        $finding = Get-RouteEvidence $malformed $path 'post' $true
        if ($finding.Evidence -ne 'invalid-schema' -or $null -ne $finding.SchemaVersion) {
            throw 'Malformed schema was treated as capability evidence.'
        }
    }
    $wrongCase = '{"Paths":{"/a":{"post":{}}}}'
    $rejected = $false
    try { $null = Get-RouteEvidence $wrongCase '/a' 'post' $true } catch { $rejected = $true }
    if (!$rejected) { throw 'OpenAPI field names must be case-sensitive.' }
    if ((Get-RouteEvidence $doc '/a' 'POST' $false).Evidence -ne 'documented') {
        throw 'HTTP method input was not normalized.'
    }
    $reference = '{"paths":{"/a":{"$ref":"#/components/pathItems/A"},"/A":{"get":{}}}}'
    if ((Get-RouteEvidence $reference '/a' 'get' $true).Evidence -ne 'unknown' -or
        (Get-RouteEvidence $reference '/A' 'get' $true).Evidence -ne 'documented') {
        throw 'Unresolved references or case-sensitive paths were misclassified.'
    }
    $rejected = $false
    try { $null = Get-RouteEvidence '{"paths":{"/a":{"get":{},"get":{}}}}' '/a' 'get' $true }
    catch { $rejected = $true }
    if (!$rejected) { throw 'Duplicate schema keys were accepted.' }
    'Capability evidence self-test passed.'
} else {
    $document = Get-Content -LiteralPath $Schema -Raw -Encoding UTF8
    Get-RouteEvidence $document $Route $Method ([bool]$CompleteSchema)
}
