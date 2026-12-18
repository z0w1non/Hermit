[CmdletBinding(DefaultParameterSetName = 'File')]
param(
    [Parameter(Mandatory, ParameterSetName = 'File')][string]$Request,
    [Parameter(Mandatory, ParameterSetName = 'File')][ValidateSet('responses','chat','ollama')][string]$Format,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

if (!('ReplayJson' -as [type])) {
    Add-Type -Path (Join-Path $PSScriptRoot 'ReplayJson.cs')
}

function Read-StructuredRequest {
    param([string]$Json)
    $fields = [ReplayJson]::Read($Json, @())
    if (!$fields.ContainsKey('') -or $fields[''] -cne 'object') { throw 'Expected a request object.' }
    $request = ConvertFrom-Json -InputObject $Json
    $converted = [ReplayJson]::Read((ConvertTo-Json -InputObject $request -Depth 100 -Compress), @())
    if (![string]::Equals([ReplayJson]::Subtree($fields, ''), [ReplayJson]::Subtree($converted, ''),
        [StringComparison]::Ordinal)) { throw 'Structured request JSON conversion changed the input.' }
    return $request
}

function Get-ExactJsonProperty {
    param($Object, [string]$Name)
    if ($Object -isnot [System.Management.Automation.PSCustomObject]) { return $null }
    foreach ($property in $Object.PSObject.Properties) {
        if ($property.Name -ceq $Name) { return $property }
    }
    return $null
}

function Get-StructuredOutputFinding {
    param($Body, [string]$Format)
    if ($Body -isnot [System.Management.Automation.PSCustomObject]) { throw 'Expected a request object.' }
    $mode = 'unspecified'
    $issues = @()
    $formatProperty = switch ($Format) {
        'responses' {
            $text = Get-ExactJsonProperty $Body 'text'
            if ($null -ne $text -and $null -ne $text.Value -and
                $text.Value -isnot [System.Management.Automation.PSCustomObject]) { $issues += 'invalid-text' }
            Get-ExactJsonProperty $text.Value 'format'
        }
        'chat' { Get-ExactJsonProperty $Body 'response_format' }
        'ollama' { Get-ExactJsonProperty $Body 'format' }
    }
    $formatValue = if ($null -ne $formatProperty) { $formatProperty.Value } else { $null }
    if ($null -ne $formatValue) {
        if ($Format -eq 'ollama') {
            if ($formatValue -is [string] -and $formatValue -ceq 'json') { $mode = 'json' }
            elseif ($formatValue -is [System.Management.Automation.PSCustomObject]) { $mode = 'schema' }
            else { $issues += 'invalid-format' }
        } else {
            $type = (Get-ExactJsonProperty $formatValue 'type').Value
            if ($formatValue -isnot [System.Management.Automation.PSCustomObject] -or $type -isnot [string]) {
                $issues += 'invalid-format'
            } elseif ($type -ceq 'text') { $mode = 'text' }
            elseif ($type -ceq 'json_object') { $mode = 'json' }
            elseif ($type -ceq 'json_schema') {
                $mode = 'schema'
                $schema = if ($Format -eq 'chat') { (Get-ExactJsonProperty $formatValue 'json_schema').Value } else { $formatValue }
                $name = (Get-ExactJsonProperty $schema 'name').Value
                $definition = (Get-ExactJsonProperty $schema 'schema').Value
                $strict = (Get-ExactJsonProperty $schema 'strict').Value
                if ($schema -isnot [System.Management.Automation.PSCustomObject] -or
                    $name -isnot [string] -or [string]::IsNullOrEmpty($name) -or
                    $definition -isnot [System.Management.Automation.PSCustomObject]) { $issues += 'missing-schema-or-name' }
                if ($null -ne $strict -and $strict -isnot [bool]) { $issues += 'invalid-strict' }
            } else { $issues += 'unknown-format' }
        }
    }
    $choice = (Get-ExactJsonProperty $Body 'tool_choice').Value
    $tools = (Get-ExactJsonProperty $Body 'tools').Value
    if ($null -ne $choice -and !($choice -is [string] -and $choice -ceq 'none') -and
        ($tools -isnot [array] -or $tools.Count -eq 0)) { $issues += 'tool-choice-without-tools' }
    [pscustomobject]@{ Format = $Format; Mode = $mode; Findings = @($issues) }
}

if ($SelfTest) {
    $responses = '{"text":{"format":{"type":"json_schema","name":"private","schema":{"type":"object"},"strict":true}}}' | ConvertFrom-Json
    $chat = '{"response_format":{"type":"json_schema","json_schema":{"name":"private","schema":{"type":"object"}}}}' | ConvertFrom-Json
    $ollama = '{"format":{"type":"object"}}' | ConvertFrom-Json
    foreach ($case in @(@{ Body = $responses; Format = 'responses' }, @{ Body = $chat; Format = 'chat' },
        @{ Body = $ollama; Format = 'ollama' })) {
        $result = Get-StructuredOutputFinding $case.Body $case.Format
        if ($result.Mode -ne 'schema' -or $result.Findings.Count -ne 0 -or
            ($result | ConvertTo-Json -Compress) -match 'private') { throw 'Schema inspection failed.' }
    }
    $bad = '{"response_format":{"type":"json_schema","json_schema":{"strict":"yes"}},"tool_choice":"required"}' | ConvertFrom-Json
    $result = Get-StructuredOutputFinding $bad 'chat'
    foreach ($issue in 'missing-schema-or-name','invalid-strict','tool-choice-without-tools') {
        if ($result.Findings -notcontains $issue) { throw 'Invalid format was not reported.' }
    }
    $none = '{"tool_choice":"none"}' | ConvertFrom-Json
    $json = '{"format":"json"}' | ConvertFrom-Json
    $invalid = '{"format":true}' | ConvertFrom-Json
    if ((Get-StructuredOutputFinding $none 'chat').Findings.Count -ne 0 -or
        (Get-StructuredOutputFinding $json 'ollama').Mode -ne 'json' -or
        (Get-StructuredOutputFinding $invalid 'ollama').Findings -notcontains 'invalid-format') {
        throw 'Format boundary inspection failed.'
    }
    $wrongCase = '{"response_format":{"Type":"json_schema"}}' | ConvertFrom-Json
    $wrongParent = '{"text":"json_schema"}' | ConvertFrom-Json
    $wrongSchema = '{"response_format":{"type":"json_schema","json_schema":{"Name":"x","schema":{}}}}' | ConvertFrom-Json
    if ((Get-StructuredOutputFinding $wrongCase 'chat').Findings -notcontains 'invalid-format' -or
        (Get-StructuredOutputFinding $wrongParent 'responses').Findings -notcontains 'invalid-text' -or
        (Get-StructuredOutputFinding $wrongSchema 'chat').Findings -notcontains 'missing-schema-or-name') {
        throw 'JSON property case and parent boundaries failed.'
    }
    foreach ($invalid in @('{"format":"json","format":"text"}',
        '{"response_format":{"type":"text","ty\u0070e":"json_schema"}}',
        '{"temperature":0.12345678901234567890123456789}', '[]')) {
        $rejected = $false
        try { Read-StructuredRequest $invalid | Out-Null } catch { $rejected = $true }
        if (!$rejected) { throw 'Ambiguous structured request must be rejected.' }
    }
    'Structured output inspection self-test passed.'
} else {
    $body = Read-StructuredRequest (Get-Content -LiteralPath $Request -Raw -Encoding UTF8)
    Get-StructuredOutputFinding $body $Format
}
