[CmdletBinding(DefaultParameterSetName = 'File')]
param(
    [Parameter(Mandatory, ParameterSetName = 'File')][string]$Messages,
    [Parameter(Mandatory, ParameterSetName = 'File')][ValidateSet('openai','ollama')][string]$Destination,
    [Parameter(ParameterSetName = 'File')][switch]$CheckTextRoundTrip,
    [Parameter(ParameterSetName = 'File')][switch]$CheckToolRoundTrip,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

if (!('ReplayJson' -as [type])) {
    Add-Type -Path (Join-Path $PSScriptRoot 'ReplayJson.cs')
}

function ConvertFrom-ToolArguments {
    param([string]$Json)
    $fields = [ReplayJson]::Read($Json, @())
    if (!$fields.ContainsKey('') -or $fields[''] -cne 'object') { throw 'Arguments must be an object.' }
    $value = ConvertFrom-Json -InputObject $Json
    $converted = [ReplayJson]::Read((ConvertTo-Json -InputObject $value -Depth 100 -Compress), @())
    if (![string]::Equals([ReplayJson]::Subtree($fields, ''), [ReplayJson]::Subtree($converted, ''),
        [StringComparison]::Ordinal)) { throw 'Tool argument JSON conversion changed the input.' }
    return $value
}

function ConvertTo-MessageHistory {
    param([string]$Json)
    try {
        $fields = [ReplayJson]::Read($Json, @())
        if (!$fields.ContainsKey('') -or $fields[''] -cne 'array') { throw 'Expected a messages array.' }
        $messages = @(ConvertFrom-Json -InputObject $Json -ErrorAction Stop)
        $plain = [object[]]::new($messages.Count)
        [Array]::Copy($messages, $plain, $messages.Count)
        $converted = [ReplayJson]::Read((ConvertTo-Json -InputObject $plain -Depth 100 -Compress), @())
        if (![string]::Equals([ReplayJson]::Subtree($fields, ''), [ReplayJson]::Subtree($converted, ''),
            [StringComparison]::Ordinal)) { throw 'Messages JSON conversion changed the input.' }
    } catch {
        throw 'Invalid messages JSON.'
    }
    return ,$plain
}

function Get-ExactJsonProperty {
    param($Object, [string]$Name)
    if ($Object -isnot [System.Management.Automation.PSCustomObject]) { return $null }
    foreach ($property in $Object.PSObject.Properties) {
        if ($property.Name -ceq $Name) { return $property }
    }
    return $null
}

# Check the structural subset of OpenAI Chat content parts. Do not print values.
function Get-OpenAiContentPartFinding {
    param($Part, [string]$Role)
    $type = Get-ExactJsonProperty $Part 'type'
    if ($null -eq $type -or $type.Value -isnot [string] -or [string]::IsNullOrEmpty($type.Value)) {
        return 'invalid-content-part'
    }
    $allowed = switch -CaseSensitive ($Role) {
        'user' { @('text','image_url','input_audio','file') }
        'assistant' { @('text','refusal') }
        'system' { @('text') }
        'developer' { @('text') }
        'tool' { @('text') }
        default { @() }
    }
    if ($type.Value -cnotin @('text','image_url','input_audio','file','refusal')) {
        return 'unsupported-content-part'
    }
    if ($type.Value -cnotin $allowed) { return 'content-part-role' }
    $outerFields = @('type', $type.Value)
    if ($type.Value -cne 'refusal') { $outerFields += 'prompt_cache_breakpoint' }
    foreach ($property in $Part.PSObject.Properties) {
        if ($property.Name -cnotin $outerFields) { return 'unverified-content-part-field' }
    }
    $field = Get-ExactJsonProperty $Part $type.Value
    if ($null -eq $field) { return 'invalid-content-part' }
    $nestedFields = switch -CaseSensitive ($type.Value) {
        'image_url' { @('url','detail') }
        'input_audio' { @('data','format') }
        'file' { @('file_data','file_id','filename') }
        default { @() }
    }
    if ($nestedFields -and $field.Value -is [System.Management.Automation.PSCustomObject]) {
        foreach ($property in $field.Value.PSObject.Properties) {
            if ($property.Name -cnotin $nestedFields) { return 'unverified-content-part-field' }
        }
    }
    if ($type.Value -cin @('text','refusal')) {
        if ($field.Value -isnot [string]) { return 'invalid-content-part' }
    } elseif ($type.Value -ceq 'image_url') {
        $url = Get-ExactJsonProperty $field.Value 'url'
        $detail = Get-ExactJsonProperty $field.Value 'detail'
        if ($null -eq $url -or $url.Value -isnot [string] -or [string]::IsNullOrEmpty($url.Value) -or
            ($null -ne $detail -and $detail.Value -cnotin @('auto','low','high','original'))) {
            return 'invalid-content-part'
        }
    } elseif ($type.Value -ceq 'input_audio') {
        $data = Get-ExactJsonProperty $field.Value 'data'
        $format = Get-ExactJsonProperty $field.Value 'format'
        if ($null -eq $data -or $data.Value -isnot [string] -or [string]::IsNullOrEmpty($data.Value) -or
            $null -eq $format -or $format.Value -cnotin @('wav','mp3')) { return 'invalid-content-part' }
    } else {
        $data = Get-ExactJsonProperty $field.Value 'file_data'
        $id = Get-ExactJsonProperty $field.Value 'file_id'
        if (($null -eq $data -or $data.Value -isnot [string] -or [string]::IsNullOrEmpty($data.Value)) -and
            ($null -eq $id -or $id.Value -isnot [string] -or [string]::IsNullOrEmpty($id.Value))) {
            return 'invalid-content-part'
        }
    }
    return $null
}

# Inspect a proposed migration without rewriting messages or printing their contents.
function Get-MigrationFindings {
    param($History, [string]$Target)
    if ($History -isnot [array]) { throw 'Expected a messages array.' }
    $pending = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    $seen = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    $pendingNames = [System.Collections.Generic.Dictionary[string,int]]::new([StringComparer]::Ordinal)
    $callNames = [System.Collections.Generic.Dictionary[string,string]]::new([StringComparer]::Ordinal)
    for ($index = 0; $index -lt $History.Length; ++$index) {
        $message = $History[$index]
        $reasons = [System.Collections.Generic.List[string]]::new()
        $reasonSet = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
        $roleProperty = Get-ExactJsonProperty $message 'role'
        if ($null -eq $roleProperty -or $roleProperty.Value -isnot [string]) {
            if ($reasonSet.Add('invalid-role')) { $reasons.Add('invalid-role') }
        } else {
            if ($message.role -cnotin @('system','user','assistant','tool') -and
                !($Target -eq 'openai' -and $message.role -ceq 'developer')) { if ($reasonSet.Add('unsupported-role')) { $reasons.Add('unsupported-role') } }
            $contentProperty = Get-ExactJsonProperty $message 'content'
            $callsProperty = Get-ExactJsonProperty $message 'tool_calls'
            if (($null -eq $contentProperty -or $null -eq $contentProperty.Value) -and
                !($message.role -ceq 'assistant' -and $null -ne $callsProperty -and
                    $callsProperty.Value -is [array] -and $callsProperty.Value.Count -gt 0)) {
                if ($reasonSet.Add('missing-content')) { $reasons.Add('missing-content') }
            }
            if ($message.content -is [array] -and $Target -eq 'ollama') { if ($reasonSet.Add('multipart-content')) { $reasons.Add('multipart-content') } }
            if ($message.content -is [array] -and $Target -eq 'openai') {
                foreach ($part in $message.content) {
                    $finding = Get-OpenAiContentPartFinding $part $message.role
                    if ($null -ne $finding -and $reasonSet.Add($finding)) { $reasons.Add($finding) }
                }
                if ($message.content.Count -eq 0) { if ($reasonSet.Add('empty-content-parts')) { $reasons.Add('empty-content-parts') } }
            }
            if ($message.role -cne 'tool' -and $null -ne $message.tool_call_id) {
                if ($reasonSet.Add('unexpected-tool-result-id')) { $reasons.Add('unexpected-tool-result-id') }
            }
            if ($message.role -cne 'assistant' -and $null -ne $message.tool_calls) {
                if ($reasonSet.Add('invalid-tool-calls')) { $reasons.Add('invalid-tool-calls') }
            }
            if ($Target -eq 'ollama' -and $null -ne $message.images -and
                ($message.role -cne 'user' -or $message.images -isnot [array] -or
                    @($message.images | Where-Object { $_ -isnot [string] }).Count -gt 0)) {
                if ($reasonSet.Add('invalid-images')) { $reasons.Add('invalid-images') }
            }
            if ($Target -eq 'ollama' -and $message.role -ceq 'tool' -and $null -ne $message.tool_call_id) {
                if ($message.tool_call_id -isnot [string] -or !$pending.Remove($message.tool_call_id)) {
                    if ($reasonSet.Add('unmatched-tool-result')) { $reasons.Add('unmatched-tool-result') }
                } elseif ($null -ne $message.tool_name -and ($message.tool_name -isnot [string] -or
                    $message.tool_name -cne $callNames[$message.tool_call_id])) {
                    if ($reasonSet.Add('mismatched-tool-name')) { $reasons.Add('mismatched-tool-name') }
                }
            }
            if ($Target -eq 'ollama' -and $message.role -ceq 'tool' -and
                [string]::IsNullOrEmpty([string]$message.tool_call_id) -and $message.tool_name -is [string]) {
                if (!$pendingNames.ContainsKey($message.tool_name) -or $pendingNames[$message.tool_name] -le 0) {
                    if ($reasonSet.Add('unmatched-tool-result')) { $reasons.Add('unmatched-tool-result') }
                } else { $pendingNames[$message.tool_name]-- }
            }
            if ($Target -eq 'ollama' -and $message.role -ceq 'tool' -and
                [string]::IsNullOrEmpty([string]$message.tool_call_id) -and
                ($message.tool_name -isnot [string] -or [string]::IsNullOrEmpty($message.tool_name))) {
                if ($reasonSet.Add('missing-tool-reference')) { $reasons.Add('missing-tool-reference') }
            }
            foreach ($property in $message.PSObject.Properties) {
                if ($property.Name -cnotin @('role','content','tool_calls','tool_call_id','tool_name','name','images','thinking')) {
                    if ($reasonSet.Add('unmapped-message-field')) { $reasons.Add('unmapped-message-field') }
                }
                if ($Target -eq 'openai' -and $property.Name -cin @('images','thinking','tool_name')) {
                    if ($reasonSet.Add('provider-specific-field')) { $reasons.Add('provider-specific-field') }
                }
            }
            if ($null -ne $message.content -and $message.content -isnot [string] -and $message.content -isnot [array]) {
                if ($reasonSet.Add('invalid-content')) { $reasons.Add('invalid-content') }
            }
            if ($null -ne $message.tool_calls) {
                if ($message.role -cne 'assistant' -or $message.tool_calls -isnot [array]) { if ($reasonSet.Add('invalid-tool-calls')) { $reasons.Add('invalid-tool-calls') } }
                else {
                    foreach ($call in $message.tool_calls) {
                        if ($call -isnot [System.Management.Automation.PSCustomObject] -or
                            $call.function -isnot [System.Management.Automation.PSCustomObject] -or
                            $call.function.name -isnot [string] -or [string]::IsNullOrEmpty($call.function.name)) {
                            if ($reasonSet.Add('invalid-tool-function')) { $reasons.Add('invalid-tool-function') }
                            continue
                        }
                        foreach ($property in $call.PSObject.Properties) {
                            if ($property.Name -cnotin @('id','type','function')) {
                                if ($reasonSet.Add('unmapped-tool-field')) { $reasons.Add('unmapped-tool-field') }
                            }
                        }
                        foreach ($property in $call.function.PSObject.Properties) {
                            if ($property.Name -cnotin @('name','arguments') -and
                                !($Target -eq 'ollama' -and $property.Name -ceq 'index')) {
                                if ($reasonSet.Add('unmapped-tool-field')) { $reasons.Add('unmapped-tool-field') }
                            }
                        }
                        if ($null -ne $call.type -and $call.type -cne 'function') {
                            if ($reasonSet.Add('unsupported-tool-type')) { $reasons.Add('unsupported-tool-type') }
                        }
                        if ($Target -eq 'openai' -or $null -ne $call.id) {
                            if ($call.id -isnot [string] -or [string]::IsNullOrEmpty($call.id)) { if ($reasonSet.Add('missing-call-id')) { $reasons.Add('missing-call-id') } }
                            elseif (!$seen.Add($call.id)) { if ($reasonSet.Add('duplicate-call-id')) { $reasons.Add('duplicate-call-id') } }
                            else {
                                [void]$pending.Add($call.id)
                                $callNames.Add($call.id, $call.function.name)
                            }
                        } else {
                            $name = $call.function.name
                            if (!$pendingNames.ContainsKey($name)) { $pendingNames.Add($name, 0) }
                            $pendingNames[$name]++
                        }
                        if ($Target -eq 'openai') {
                            if ($call.function.arguments -isnot [string]) { if ($reasonSet.Add('arguments-representation')) { $reasons.Add('arguments-representation') } }
                            else {
                                try {
                                    $arguments = ConvertFrom-ToolArguments $call.function.arguments
                                    if ($arguments -isnot [System.Management.Automation.PSCustomObject]) {
                                        if ($reasonSet.Add('invalid-arguments-json')) { $reasons.Add('invalid-arguments-json') }
                                    }
                                } catch { if ($reasonSet.Add('invalid-arguments-json')) { $reasons.Add('invalid-arguments-json') } }
                            }
                        } elseif ($call.function.arguments -isnot [System.Management.Automation.PSCustomObject]) {
                            if ($reasonSet.Add('arguments-representation')) { $reasons.Add('arguments-representation') }
                        }
                    }
                }
            }
            if ($message.role -ceq 'tool' -and $Target -eq 'openai') {
                if ($message.tool_call_id -isnot [string] -or !$pending.Remove($message.tool_call_id)) {
                    if ($reasonSet.Add('unmatched-tool-result')) { $reasons.Add('unmatched-tool-result') }
                }
            }
        }
        foreach ($reason in $reasons) {
            [pscustomobject]@{ Index = $index; Reason = $reason }
        }
    }
    if ($pending.Count -or @($pendingNames.Values | Where-Object { $_ -gt 0 }).Count) {
        [pscustomobject]@{ Index = $null; Reason = 'pending-tool-results' }
    }
}

# Verify the common text-only subset without emitting message contents.
function Test-TextHistoryRoundTrip {
    param($History)
    if ($History -isnot [array]) { return $false }
    if ($History.Length -eq 0) { return $true }
    foreach ($message in $History) {
        if ($message -isnot [System.Management.Automation.PSCustomObject] -or
            $message.role -cnotin @('system','user','assistant') -or $message.content -isnot [string] -or
            @($message.PSObject.Properties | Where-Object { $_.Name -cnotin @('role','content') }).Count -gt 0) {
            return $false
        }
    }
    $items = [System.Collections.Generic.List[object]]::new()
    foreach ($message in $History) { $items.Add($message) }
    $wire = ConvertTo-Json -InputObject ($items.ToArray()) -Depth 10 -Compress
    $restored = ConvertTo-MessageHistory $wire
    if ($restored.Length -ne $History.Length) { return $false }
    for ($index = 0; $index -lt $History.Length; ++$index) {
        if (![string]::Equals($restored[$index].role, $History[$index].role, [StringComparison]::Ordinal) -or
            ![string]::Equals($restored[$index].content, $History[$index].content, [StringComparison]::Ordinal)) { return $false }
    }
    return $true
}

# Exercise only the subset whose identifiers and fields can survive both wire formats.
function Convert-ToolHistory {
    param($History, [string]$From, [string]$To)
    if ($History -isnot [array] -or @(Get-MigrationFindings $History $From).Count) {
        throw 'History cannot be represented.'
    }
    $result = [System.Collections.Generic.List[object]]::new()
    foreach ($message in $History) {
        if ($message.role -cnotin @('system','user','assistant','tool') -or $message.content -isnot [string]) {
            throw 'Message cannot be represented.'
        }
        foreach ($property in $message.PSObject.Properties) {
            if ($property.Name -cnotin @('role','content','tool_calls','tool_call_id')) {
                throw 'Message field cannot be represented.'
            }
        }
        if ($null -ne $message.tool_call_id -and $message.role -cne 'tool') {
            throw 'Tool result ID cannot be represented on this role.'
        }
        $converted = [ordered]@{ role = $message.role; content = $message.content }
        if ($null -ne $message.tool_call_id) { $converted.tool_call_id = $message.tool_call_id }
        if ($null -ne $message.tool_calls) {
            $calls = [System.Collections.Generic.List[object]]::new()
            foreach ($call in $message.tool_calls) {
                if ($call.id -isnot [string] -or [string]::IsNullOrEmpty($call.id)) { throw 'Tool ID is required.' }
                if ($From -eq 'openai') {
                    if ($call.type -cne 'function') { throw 'Tool type cannot be represented.' }
                    $arguments = ConvertFrom-ToolArguments $call.function.arguments
                    if ($arguments -isnot [System.Management.Automation.PSCustomObject]) { throw 'Arguments must be an object.' }
                    $calls.Add([ordered]@{ id = $call.id; function = [ordered]@{ name = $call.function.name; arguments = $arguments } })
                } else {
                    if ($null -ne $call.type -or $null -ne $call.function.index) { throw 'Tool field cannot be represented.' }
                    $arguments = ConvertTo-Json -InputObject $call.function.arguments -Depth 100 -Compress
                    $calls.Add([ordered]@{ id = $call.id; type = 'function'
                        function = [ordered]@{ name = $call.function.name; arguments = $arguments } })
                }
            }
            $converted.tool_calls = $calls.ToArray()
        }
        $result.Add($converted)
    }
    $json = ConvertTo-Json -InputObject $result.ToArray() -Depth 100 -Compress
    $messages = ConvertTo-MessageHistory $json
    return ,$messages
}

function Test-ToolHistoryRoundTrip {
    param($History, [string]$Destination)
    $source = if ($Destination -eq 'ollama') { 'openai' } else { 'ollama' }
    try {
        $converted = Convert-ToolHistory $History $source $Destination
        $restored = Convert-ToolHistory $converted $Destination $source
        $before = Get-CanonicalHistory $History $source
        $after = Get-CanonicalHistory $restored $source
        return [string]::Equals($before, $after, [StringComparison]::Ordinal)
    } catch { return $false }
}

function ConvertTo-CanonicalJson {
    param($Value)
    if ($Value -is [array]) {
        $parts = foreach ($item in $Value) { ConvertTo-CanonicalJson $item }
        return '[' + ($parts -join ',') + ']'
    }
    if ($Value -is [System.Management.Automation.PSCustomObject]) {
        [string[]]$names = @($Value.PSObject.Properties | ForEach-Object { $_.Name })
        [Array]::Sort($names, [StringComparer]::Ordinal)
        $parts = foreach ($name in $names) {
            (ConvertTo-Json -InputObject $name -Compress) + ':' + (ConvertTo-CanonicalJson $Value.PSObject.Properties[$name].Value)
        }
        return '{' + ($parts -join ',') + '}'
    }
    return ConvertTo-Json -InputObject $Value -Depth 100 -Compress
}

function Get-CanonicalHistory {
    param($History, [string]$Format)
    $serialized = '[' + (@(foreach ($message in $History) {
        ConvertTo-Json -InputObject $message -Depth 100 -Compress
    }) -join ',') + ']'
    $copy = ConvertTo-MessageHistory $serialized
    if ($Format -eq 'openai') {
        foreach ($message in $copy) {
            foreach ($call in $message.tool_calls) {
                $arguments = ConvertFrom-ToolArguments $call.function.arguments
                $call.function.arguments = ConvertTo-CanonicalJson $arguments
            }
        }
    }
    return ConvertTo-CanonicalJson $copy
}

if ($SelfTest) {
    foreach ($invalid in @('[{"role":"user","ro\u006ce":"assistant"}]',
        '[{"role":"user","content":0.12345678901234567890123456789}]')) {
        $rejected = $false
        try { ConvertTo-MessageHistory $invalid | Out-Null } catch { $rejected = $true }
        if (!$rejected) { throw 'Ambiguous message input must be rejected.' }
    }
    $rejected = $false
    try { ConvertFrom-ToolArguments '{"x":1,"\u0078":2}' | Out-Null } catch { $rejected = $true }
    if (!$rejected) { throw 'Duplicate tool arguments must be rejected.' }
    $single = ConvertTo-MessageHistory '[{"role":"user","content":"private"}]'
    $empty = ConvertTo-MessageHistory '[]'
    if ($single -isnot [array] -or $single.Count -ne 1 -or $empty -isnot [array] -or $empty.Count -ne 0 -or
        @(Get-MigrationFindings $single 'openai').Count -ne 0) { throw 'Array input handling failed.' }
    $rejected = $false
    try { ConvertTo-MessageHistory '{"role":"user"}' | Out-Null } catch { $rejected = $true }
    if (!$rejected) { throw 'Object input must be rejected.' }
    $parseError = $null
    try { ConvertTo-MessageHistory '[{"secret":"private"' | Out-Null } catch { $parseError = $_.Exception.Message }
    if ($null -eq $parseError -or $parseError -match 'private|secret') { throw 'JSON error isolation failed.' }
    $history = '[{"role":"assistant","tool_calls":[{"id":"a","function":{"name":"lookup","arguments":"{}"}},{"id":"a","function":{"name":"lookup","arguments":"{}"}}]},{"role":"tool","tool_call_id":"b","content":"private"},{"role":"user","content":[{"type":"text","text":"private"}]}]' | ConvertFrom-Json
    $openai = @(Get-MigrationFindings $history 'openai')
    $ollama = @(Get-MigrationFindings $history 'ollama')
    foreach ($reason in 'duplicate-call-id','unmatched-tool-result','pending-tool-results') {
        if ($openai.Reason -notcontains $reason) { throw 'OpenAI migration finding missing.' }
    }
    if ($ollama.Reason -notcontains 'multipart-content' -or $ollama.Reason -notcontains 'arguments-representation' -or
        ($openai | ConvertTo-Json -Compress) -match 'private') { throw 'Migration isolation test failed.' }
    $valid = '[{"role":"assistant","tool_calls":[{"id":"a","function":{"name":"lookup","arguments":"{}"}}]},{"role":"tool","tool_call_id":"a","content":"private"}]' | ConvertFrom-Json
    if (@(Get-MigrationFindings $valid 'openai').Count -ne 0 -or
        @(Get-MigrationFindings $valid 'ollama').Reason -notcontains 'arguments-representation' -or
        @(Get-MigrationFindings $valid 'ollama').Reason -contains 'unmatched-tool-result') {
        throw 'Tool result mapping was not detected.'
    }
    $ollamaTools = ConvertTo-MessageHistory '[{"role":"assistant","tool_calls":[{"id":"a","function":{"name":"lookup","arguments":{"x":1}}}]},{"role":"tool","tool_call_id":"a","tool_name":"lookup","content":"result"}]'
    if (@(Get-MigrationFindings $ollamaTools 'ollama').Count -ne 0) { throw 'Ollama tool IDs must be preserved.' }
    $parallel = ConvertTo-MessageHistory '[{"role":"assistant","content":"","tool_calls":[{"id":"a","function":{"name":"first","arguments":{}}},{"id":"b","function":{"name":"second","arguments":{}}}]},{"role":"tool","tool_call_id":"b","tool_name":"second","content":"result"},{"role":"tool","tool_call_id":"a","tool_name":"first","content":"result"}]'
    if (@(Get-MigrationFindings $parallel 'ollama').Count -ne 0) { throw 'Parallel tool results must match by ID.' }
    $parallel[1].tool_name = 'first'
    if (@(Get-MigrationFindings $parallel 'ollama').Reason -notcontains 'mismatched-tool-name') {
        throw 'Conflicting tool name was not detected.'
    }
    $parallel[1].tool_name = 'second'
    $parallel[2].tool_call_id = 'b'
    $parallelFindings = @(Get-MigrationFindings $parallel 'ollama')
    if ($parallelFindings.Reason -notcontains 'unmatched-tool-result' -or
        $parallelFindings.Reason -notcontains 'pending-tool-results') { throw 'Duplicate results must leave the other call pending.' }
    $named = ConvertTo-MessageHistory '[{"role":"assistant","tool_calls":[{"function":{"name":"lookup","arguments":{}}}]},{"role":"tool","tool_name":"lookup","content":"result"}]'
    if (@(Get-MigrationFindings $named 'ollama').Count -ne 0) { throw 'Named tool results must match.' }
    $unmatched = ConvertTo-MessageHistory '[{"role":"tool","tool_name":"other","content":"result"}]'
    if (@(Get-MigrationFindings $unmatched 'ollama').Reason -notcontains 'unmatched-tool-result') { throw 'Unmatched tool name was not detected.' }
    $invalid = ConvertTo-MessageHistory '[{"role":"assistant","tool_calls":[{"id":"a","function":{"name":"lookup","arguments":"{"}}]}]'
    if (@(Get-MigrationFindings $invalid 'openai').Reason -notcontains 'invalid-arguments-json') {
        throw 'Malformed tool arguments were not detected.'
    }
    $missing = ConvertTo-MessageHistory '[{"role":"user"},{"role":"user","content":[{}],"tool_call_id":"a"},{"role":"assistant","tool_calls":[]}]'
    $findings = @(Get-MigrationFindings $missing 'openai')
    foreach ($reason in 'missing-content','invalid-content-part','unexpected-tool-result-id') {
        if ($findings.Reason -notcontains $reason) { throw 'Incomplete message was not detected.' }
    }
    $images = ConvertTo-MessageHistory '[{"role":"assistant","content":"text","images":[1]}]'
    if (@(Get-MigrationFindings $images 'ollama').Reason -notcontains 'invalid-images') {
        throw 'Invalid image fields were not detected.'
    }
    $parts = ConvertTo-MessageHistory '[{"role":"user","content":[{"type":"text","text":""},{"type":"image_url","image_url":{"url":"data:image/png;base64,AA","detail":"high"}},{"type":"input_audio","input_audio":{"data":"AA","format":"wav"}},{"type":"file","file":{"file_id":"example"}}]},{"role":"assistant","content":[{"type":"refusal","refusal":"example"}]}]'
    if (@(Get-MigrationFindings $parts 'openai').Count -ne 0) { throw 'Valid content parts were rejected.' }
    $badParts = ConvertTo-MessageHistory '[{"role":"user","content":[{"Type":"text","text":"private"},{"type":"text","Text":"private"},{"type":"image_url","image_url":{"url":7}},{"type":"input_audio","input_audio":{"data":"AA","format":"ogg"}},{"type":"file","file":{}},{"type":"future"}]},{"role":"system","content":[{"type":"image_url","image_url":{"url":"private"}}]},{"Role":"user","content":"private"}]'
    $partFindings = @(Get-MigrationFindings $badParts 'openai')
    foreach ($reason in 'invalid-content-part','unsupported-content-part','content-part-role','invalid-role') {
        if ($partFindings.Reason -notcontains $reason) { throw 'Invalid content part finding missing.' }
    }
    if (($partFindings | ConvertTo-Json -Compress) -match 'private') { throw 'Content part privacy test failed.' }
    $wrongContent = ConvertTo-MessageHistory '[{"role":"user","Content":"private"},{"role":"assistant","Tool_calls":[{"id":"a"}]}]'
    $wrongFindings = @(Get-MigrationFindings $wrongContent 'openai')
    foreach ($index in 0,1) {
        if (!($wrongFindings | Where-Object { $_.Index -eq $index -and $_.Reason -eq 'missing-content' })) {
            throw 'Field names must be case-sensitive.'
        }
    }
    $extensions = ConvertTo-MessageHistory '[{"role":"user","content":[{"type":"text","text":"private","extra":1},{"type":"image_url","image_url":{"url":"private","extra":1}}]}]'
    if (@(Get-MigrationFindings $extensions 'openai').Reason -notcontains 'unverified-content-part-field') {
        throw 'Unknown content part fields were not detected.'
    }
    $text = ConvertTo-MessageHistory '[{"role":"system","content":"\u6307\u793a"},{"role":"user","content":"a\nb"},{"role":"assistant","content":"\u2713"}]'
    if (!(Test-TextHistoryRoundTrip $text) -or !(Test-TextHistoryRoundTrip $empty) -or
        (Test-TextHistoryRoundTrip $valid) -or (Test-TextHistoryRoundTrip $images)) {
        throw 'Text history round-trip boundaries failed.'
    }
    $unicodeHistory = ConvertTo-MessageHistory '[{"role":"user","content":"\u00e9"}]'
    if (!(Test-TextHistoryRoundTrip $unicodeHistory) -or
        [string]::Equals((Get-CanonicalHistory $unicodeHistory 'openai'),
            (Get-CanonicalHistory (ConvertTo-MessageHistory '[{"role":"user","content":"e\u0301"}]') 'openai'),
            [StringComparison]::Ordinal)) {
        throw 'Distinct Unicode message contents must remain distinct.'
    }
    $toolHistory = ConvertTo-MessageHistory '[{"role":"assistant","content":"","tool_calls":[{"id":"a","type":"function","function":{"name":"lookup","arguments":"{\"x\":1}"}}]},{"role":"tool","content":"result","tool_call_id":"a"}]'
    if (!(Test-ToolHistoryRoundTrip $toolHistory 'ollama') -or (Test-ToolHistoryRoundTrip $named 'openai')) {
        throw 'Tool history round-trip boundaries failed.'
    }
    $ollamaHistory = Convert-ToolHistory $toolHistory 'openai' 'ollama'
    if (!(Test-ToolHistoryRoundTrip $ollamaHistory 'openai')) { throw 'Reverse tool history round-trip failed.' }
    $reordered = ConvertTo-MessageHistory '[{"tool_calls":[{"function":{"arguments":"{ \"b\":2, \"a\":1 }","name":"lookup"},"type":"function","id":"a"}],"content":"","role":"assistant"},{"tool_call_id":"a","content":"result","role":"tool"}]'
    if (!(Test-ToolHistoryRoundTrip $reordered 'ollama')) { throw 'Equivalent JSON ordering must round-trip.' }
    'Conversation migration inspection self-test passed.'
} else {
    $history = ConvertTo-MessageHistory (Get-Content -LiteralPath $Messages -Raw -Encoding UTF8)
    Get-MigrationFindings $history $Destination
    if ($CheckTextRoundTrip) {
        [pscustomobject]@{ Check = 'text-json-round-trip'; Supported = (Test-TextHistoryRoundTrip $history) }
    }
    if ($CheckToolRoundTrip) {
        [pscustomobject]@{ Check = 'tool-json-round-trip'; Supported = (Test-ToolHistoryRoundTrip $history $Destination) }
    }
}
