[CmdletBinding(DefaultParameterSetName = 'Files')]
param(
    [Parameter(Mandatory, ParameterSetName = 'Files')][string]$Previous,
    [Parameter(Mandatory, ParameterSetName = 'Files')][string]$Current,
    [Parameter(Mandatory, ParameterSetName = 'Files')][ValidateSet('openai', 'ollama')][string]$PreviousFormat,
    [Parameter(Mandatory, ParameterSetName = 'Files')][ValidateSet('openai', 'ollama')][string]$CurrentFormat,
    [Parameter(Mandatory, ParameterSetName = 'RoundTrip')][switch]$CheckRoundTrip,
    [Parameter(Mandatory, ParameterSetName = 'RoundTrip')][string]$InputFile,
    [Parameter(Mandatory, ParameterSetName = 'RoundTrip')][ValidateSet('openai', 'ollama')][string]$Format,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

if (!('ReplayJson' -as [type])) {
    Add-Type -Path (Join-Path $PSScriptRoot 'ReplayJson.cs')
}

function Read-GenerationRequest {
    param([string]$Json)
    $fields = [ReplayJson]::Read($Json, @())
    if (!$fields.ContainsKey('') -or $fields[''] -cne 'object') { throw 'Expected a JSON object.' }
    $request = ConvertFrom-Json -InputObject $Json
    $serialized = ConvertTo-Json -InputObject $request -Depth 100 -Compress
    $roundTrip = [ReplayJson]::Read($serialized, @())
    if (![string]::Equals([ReplayJson]::Subtree($fields, ''), [ReplayJson]::Subtree($roundTrip, ''),
        [StringComparison]::Ordinal)) {
        throw 'JSON conversion changed the request; exact comparison is unavailable.'
    }
    return $request
}

function ConvertTo-SettingValue {
    param($Value)
    if ($Value -is [int] -or $Value -is [long] -or $Value -is [double] -or $Value -is [decimal]) {
        $json = ConvertTo-Json -InputObject $Value -Compress
        # Normalize the JSON representation without rounding through Decimal.
        $match = [regex]::Match($json, '^(-?)(\d+)(?:\.(\d+))?(?:[eE]([+-]?\d+))?$')
        if (!$match.Success) { return $json }
        $digits = ($match.Groups[2].Value + $match.Groups[3].Value).TrimStart('0')
        if (!$digits.Length) { return '0' }
        $trimmed = $digits.TrimEnd('0')
        $exponent = 0
        if ($match.Groups[4].Success) {
            $exponent = [int]::Parse($match.Groups[4].Value, [Globalization.CultureInfo]::InvariantCulture)
        }
        $exponent += $digits.Length - $trimmed.Length - $match.Groups[3].Value.Length
        return $match.Groups[1].Value + $trimmed + 'e' + $exponent.ToString([Globalization.CultureInfo]::InvariantCulture)
    }
    return ConvertTo-Json -InputObject $Value -Compress -Depth 20
}

function Get-GenerationFieldMapping {
    param([string]$Format)
    $fieldMapping = if ($Format -eq 'ollama') {
        @{ temperature = 'temperature'; top_p = 'top_p'; seed = 'seed'; num_predict = 'max_tokens'
           frequency_penalty = 'frequency_penalty'; presence_penalty = 'presence_penalty'; stop = 'stop' }
    } else {
        @{ temperature = 'temperature'; top_p = 'top_p'; seed = 'seed'; max_tokens = 'max_tokens'
           frequency_penalty = 'frequency_penalty'; presence_penalty = 'presence_penalty'; stop = 'stop' }
    }
    $mapping = [System.Collections.Generic.Dictionary[string,string]]::new([StringComparer]::Ordinal)
    foreach ($name in $fieldMapping.Keys) { $mapping.Add($name, $fieldMapping[$name]) }
    return $mapping
}

# Compare only fields with an established common meaning in Hermit's generation adapters.
function Get-GenerationSettings {
    param($Request, [string]$Format)
    if ($Request -isnot [System.Management.Automation.PSCustomObject]) { throw 'Expected a JSON object.' }
    $settings = [ordered]@{}
    $rawSettings = [ordered]@{}
    $sourceFields = [System.Collections.Generic.Dictionary[string,string]]::new([StringComparer]::Ordinal)
    $mapping = Get-GenerationFieldMapping $Format
    $source = $Request
    if ($Format -eq 'ollama') {
        $source = $null
        foreach ($property in $Request.PSObject.Properties) {
            if ($property.Name -ceq 'options') {
                if ($null -eq $property.Value) { throw 'Expected a settings object.' }
                $source = $property.Value
                break
            }
        }
    }
    if ($null -ne $source -and $source -isnot [System.Management.Automation.PSCustomObject]) {
        throw 'Expected a settings object.'
    }
    $unmapped = [System.Collections.Generic.List[string]]::new()
    $conditional = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    $hasChatLimit = $false
    $hasLegacyLimit = $false
    if ($Format -eq 'openai') {
        foreach ($property in $Request.PSObject.Properties) {
            if ($property.Name -ceq 'max_completion_tokens') { $hasChatLimit = $true }
            if ($property.Name -ceq 'max_tokens') { $hasLegacyLimit = $true }
        }
    }
    if ($Format -eq 'ollama') {
        foreach ($property in $Request.PSObject.Properties) {
            if ($property.Name -cnotin @('model','prompt','messages','stream','input','options')) {
                $unmapped.Add($property.Name)
            }
        }
    }
    if ($null -ne $source) {
        foreach ($property in $source.PSObject.Properties) {
            if ($Format -eq 'openai' -and $hasChatLimit -and $hasLegacyLimit -and
                $property.Name -cin @('max_tokens','max_completion_tokens')) {
                $unmapped.Add($property.Name)
                continue
            }
            $fieldName = if ($Format -eq 'openai' -and $property.Name -ceq 'max_completion_tokens') {
                'max_tokens'
            } else { $property.Name }
            if ($mapping.ContainsKey($fieldName)) {
                $value = $property.Value
                $integer = $value -is [int] -or $value -is [long]
                $number = $integer -or $value -is [double] -or $value -is [decimal]
                $valid = switch ($fieldName) {
                    { $_ -in @('num_predict','max_tokens') } { $integer -and $value -gt 0 -and $value -le [int]::MaxValue; break }
                    'seed' { $integer -and $value -ge 1 -and $value -le 999999; break }
                    'stop' {
                        ($Format -eq 'openai' -and $value -is [string] -and $value.Length -gt 0) -or
                        ($value -is [array] -and $value.Count -ge 1 -and $value.Count -le 4 -and
                        @($value | Where-Object { $_ -isnot [string] -or $_.Length -eq 0 }).Count -eq 0)
                        break
                    }
                    { $_ -in @('temperature','top_p') } {
                        $number -and ![double]::IsNaN([double]$value) -and $value -ge 0 -and $value -le 1
                        break
                    }
                    default {
                        $number -and ![double]::IsNaN([double]$value) -and $value -ge -2 -and $value -le 2
                    }
                }
                if (!$valid) {
                    # Invalid or backend-specific sentinel values cannot be translated losslessly.
                    $unmapped.Add($property.Name)
                    continue
                }
                # OpenAI permits a single stop string; Ollama represents stops as an array.
                if ($property.Name -eq 'stop' -and $value -is [string]) { $value = @($value) }
                $settings[$mapping[$fieldName]] = ConvertTo-SettingValue $value
                $rawSettings[$mapping[$fieldName]] = $value
                $sourceFields[$mapping[$fieldName]] = $property.Name
                # Chat completion limits may include reasoning tokens.
                if ($property.Name -ceq 'max_completion_tokens') { $null = $conditional.Add($mapping[$fieldName]) }
            } elseif ($Format -eq 'ollama' -or $property.Name -cnotin @('model', 'prompt', 'messages', 'stream', 'input')) {
                $unmapped.Add($property.Name)
            }
        }
    }
    [pscustomobject]@{ Settings = $settings; RawSettings = $rawSettings; SourceFields = $sourceFields; Unmapped = $unmapped.ToArray(); Conditional = $conditional }
}

function Compare-GenerationSettings {
    param($Before, [string]$BeforeFormat, $After, [string]$AfterFormat)
    $left = Get-GenerationSettings $Before $BeforeFormat
    $right = Get-GenerationSettings $After $AfterFormat
    $names = @($left.Settings.Keys + $right.Settings.Keys | Sort-Object -Unique)
    foreach ($name in $names) {
        $state = if (!$left.Settings.Contains($name)) { 'added' }
            elseif (!$right.Settings.Contains($name)) { 'removed' }
            elseif (![string]::Equals($left.Settings[$name], $right.Settings[$name], [StringComparison]::Ordinal)) { 'different' }
            elseif (($left.Conditional.Contains($name) -or $right.Conditional.Contains($name)) -and
                !($BeforeFormat -eq $AfterFormat -and $left.SourceFields[$name] -ceq $right.SourceFields[$name])) { 'conditional' } else { 'equal' }
        [pscustomobject]@{ Setting = $name; State = $state }
    }
    foreach ($name in $left.Unmapped) { [pscustomobject]@{ Setting = $name; State = 'unmapped-previous' } }
    foreach ($name in $right.Unmapped) { [pscustomobject]@{ Setting = $name; State = 'unmapped-current' } }
}

# Translate only the common settings; request content and provider-specific fields
# are deliberately excluded and reported by the caller.
function Convert-GenerationSettings {
    param($Request, [string]$From, [string]$To)
    $source = Get-GenerationSettings $Request $From
    $mapping = Get-GenerationFieldMapping $To
    $target = [ordered]@{}
    foreach ($name in $source.Settings.Keys) {
        # A reasoning-inclusive limit cannot be converted losslessly.
        if ($source.Conditional.Contains($name)) { continue }
        $targetName = @($mapping.Keys | Where-Object { $mapping[$_] -ceq $name })
        if ($targetName.Count -ne 1) { throw 'Ambiguous common setting mapping.' }
        $value = $source.RawSettings[$name]
        if ($name -ceq 'stop') { $value = @($value) }
        $target[$targetName[0]] = $value
    }
    if ($To -eq 'ollama') { return [pscustomobject]@{ options = [pscustomobject]$target } }
    return [pscustomobject]$target
}

function Test-GenerationSettingsRoundTrip {
    param($Request, [string]$Format)
    $other = if ($Format -eq 'openai') { 'ollama' } else { 'openai' }
    $translated = Convert-GenerationSettings $Request $Format $other
    $restored = Convert-GenerationSettings $translated $other $Format
    $source = Get-GenerationSettings $Request $Format
    foreach ($finding in Compare-GenerationSettings $Request $Format $restored $Format) {
        if ($source.Conditional.Contains($finding.Setting) -and $finding.State -eq 'removed') {
            [pscustomobject]@{ Setting = $finding.Setting; State = 'conditional-unconverted' }
        } else { $finding }
    }
}

if ($SelfTest) {
    $rejected = $false
    try { $null = Read-GenerationRequest '{"temperature":0,"temperature":1}' } catch { $rejected = $true }
    if (!$rejected) { throw 'Duplicate generation fields were accepted.' }
    $rejected = $false
    try { $null = Read-GenerationRequest '{"temperature":0.1000000000000000000000000000000000000001}' } catch { $rejected = $true }
    if (!$rejected) { throw 'A lossy numeric conversion was accepted.' }
    $a = '{"temperature":0,"max_tokens":8,"top_p":0.5}' | ConvertFrom-Json
    $b = '{"options":{"temperature":0,"num_predict":9,"new_sampler":true}}' | ConvertFrom-Json
    $result = @(Compare-GenerationSettings $a 'openai' $b 'ollama')
    foreach ($expected in @('temperature:equal','max_tokens:different','top_p:removed','new_sampler:unmapped-current')) {
        if ($expected -notin @($result | ForEach-Object { "$($_.Setting):$($_.State)" })) { throw 'Settings comparison failed.' }
    }
    $roundTrip = '{"options":{"temperature":0,"num_predict":8,"stop":["end"]}}' | ConvertFrom-Json
    $openai = '{"temperature":0,"max_tokens":8,"stop":["end"]}' | ConvertFrom-Json
    foreach ($direction in @(
        @(Compare-GenerationSettings $openai 'openai' $roundTrip 'ollama'),
        @(Compare-GenerationSettings $roundTrip 'ollama' $openai 'openai')
    )) {
        if ($direction.Count -ne 3 -or @($direction | Where-Object State -ne 'equal').Count -ne 0) {
            throw 'Common settings did not compare symmetrically.'
        }
    }
    $unknown = '{"options":{"num_ctx":4096}}' | ConvertFrom-Json
    if ((Compare-GenerationSettings $openai 'openai' $unknown 'ollama' | Where-Object Setting -eq 'num_ctx').State -ne 'unmapped-current') {
        throw 'Provider-specific settings were not reported.'
    }
    $singleStop = '{"stop":"end"}' | ConvertFrom-Json
    if ((Compare-GenerationSettings $singleStop 'openai' $roundTrip 'ollama' | Where-Object Setting -eq 'stop').State -ne 'equal') {
        throw 'Equivalent stop representations were not normalized.'
    }
    $chatLimit = Read-GenerationRequest '{"max_completion_tokens":8}'
    $nativeLimit = Read-GenerationRequest '{"options":{"num_predict":8}}'
    if ((Compare-GenerationSettings $chatLimit 'openai' $chatLimit 'openai').State -ne 'equal') {
        throw 'Identical qualified fields must compare equal.'
    }
    $legacyLimit = Read-GenerationRequest '{"max_tokens":8}'
    if ((Compare-GenerationSettings $chatLimit 'openai' $legacyLimit 'openai').State -ne 'conditional') {
        throw 'Different limit fields must retain their qualification.'
    }
    if ((Compare-GenerationSettings $chatLimit 'openai' $nativeLimit 'ollama').State -ne 'conditional') {
        throw 'Chat completion limits must retain their reasoning-token qualification.'
    }
    $differentLimit = Read-GenerationRequest '{"options":{"num_predict":9}}'
    if ((Compare-GenerationSettings $chatLimit 'openai' $differentLimit 'ollama').State -ne 'different') {
        throw 'Different chat completion limits must be reported.'
    }
    $roundTripLimit = @(Test-GenerationSettingsRoundTrip $chatLimit 'openai')
    if ($roundTripLimit.Count -ne 1 -or $roundTripLimit[0].State -ne 'conditional-unconverted') {
        throw 'Reasoning-inclusive limits must not be converted losslessly.'
    }
    $bothLimits = Read-GenerationRequest '{"max_tokens":8,"max_completion_tokens":9}'
    $limitFindings = @(Compare-GenerationSettings $bothLimits 'openai' $nativeLimit 'ollama')
    foreach ($name in @('max_tokens','max_completion_tokens')) {
        if (@($limitFindings | Where-Object { $_.Setting -ceq $name -and $_.State -eq 'unmapped-previous' }).Count -ne 1) {
            throw 'Conflicting token limits were silently merged.'
        }
    }
    $numeric = '{"temperature":1.0,"top_p":0.50}' | ConvertFrom-Json
    $numericOther = '{"options":{"temperature":1,"top_p":0.5}}' | ConvertFrom-Json
    if (@(Compare-GenerationSettings $numeric 'openai' $numericOther 'ollama' |
        Where-Object State -ne 'equal').Count -ne 0) { throw 'Equivalent numeric values differed.' }
    $small = '{"temperature":1e-40}' | ConvertFrom-Json
    $zero = '{"options":{"temperature":0}}' | ConvertFrom-Json
    if ((Compare-GenerationSettings $small 'openai' $zero 'ollama').State -ne 'different') {
        throw 'Small numeric values were rounded to zero.'
    }
    if ((ConvertTo-SettingValue ([long]9007199254740992)) -ceq (ConvertTo-SettingValue ([long]9007199254740993))) {
        throw 'Distinct integer values compared equal.'
    }
    $invalidStop = '{"options":{"stop":"end"}}' | ConvertFrom-Json
    if (@(Compare-GenerationSettings $singleStop 'openai' $invalidStop 'ollama' |
        Where-Object { $_.Setting -ceq 'stop' -and $_.State -eq 'unmapped-current' }).Count -ne 1) {
        throw 'Ollama stop must be an array.'
    }
    $sentinel = '{"options":{"num_predict":-1}}' | ConvertFrom-Json
    if ((Compare-GenerationSettings $openai 'openai' $sentinel 'ollama' | Where-Object Setting -eq 'num_predict').State -ne 'unmapped-current') {
        throw 'Backend-specific token limits were treated as equivalent.'
    }
    $invalid = '{"options":{"temperature":false,"top_p":"0.5","seed":1.5,"stop":["end",3],"num_predict":0}}' | ConvertFrom-Json
    $invalidFindings = @(Compare-GenerationSettings $invalid 'ollama' $invalid 'ollama')
    foreach ($name in @('temperature','top_p','seed','stop','num_predict')) {
        if (@($invalidFindings | Where-Object { $_.Setting -ceq $name -and $_.State -like 'unmapped-*' }).Count -ne 2) {
            throw 'Invalid settings were treated as equivalent.'
        }
    }
    $topLevel = '{"options":{"temperature":0},"think":false,"format":"json"}' | ConvertFrom-Json
    $topFindings = @(Compare-GenerationSettings $openai 'openai' $topLevel 'ollama')
    foreach ($name in @('think','format')) {
        if (!($topFindings | Where-Object { $_.Setting -ceq $name -and $_.State -eq 'unmapped-current' })) {
            throw 'Provider-specific top-level settings were lost.'
        }
    }
    $differentCase = '{"Temperature":0}' | ConvertFrom-Json
    $caseResult = @(Compare-GenerationSettings $differentCase 'openai' $a 'openai')
    if (!($caseResult | Where-Object { $_.Setting -ceq 'Temperature' -and $_.State -eq 'unmapped-previous' }) -or
        !($caseResult | Where-Object { $_.Setting -ceq 'temperature' -and $_.State -eq 'added' })) {
        throw 'JSON field names must be compared case-sensitively.'
    }
    $wrongScope = '{"Options":{"temperature":0}}' | ConvertFrom-Json
    $scopeResult = @(Compare-GenerationSettings $a 'openai' $wrongScope 'ollama')
    if (!($scopeResult | Where-Object { $_.Setting -ceq 'Options' -and $_.State -eq 'unmapped-current' }) -or
        !($scopeResult | Where-Object { $_.Setting -ceq 'temperature' -and $_.State -eq 'removed' })) {
        throw 'Options scope must be case-sensitive.'
    }
    $wrongInput = '{"Model":"m","Prompt":"x","Stream":false,"Input":"y"}' | ConvertFrom-Json
    $inputFindings = @(Compare-GenerationSettings $wrongInput 'openai' $wrongInput 'openai')
    foreach ($name in @('Model','Prompt','Stream','Input')) {
        if (@($inputFindings | Where-Object { $_.Setting -ceq $name -and $_.State -like 'unmapped-*' }).Count -ne 2) {
            throw 'Input fields must be case-sensitive.'
        }
    }
    foreach ($case in @(
        @{ Format = 'openai'; Json = '{"temperature":0,"top_p":1,"max_tokens":8,"stop":"end","seed":1,"frequency_penalty":-2,"presence_penalty":2}' },
        @{ Format = 'ollama'; Json = '{"options":{"temperature":0.5,"top_p":0,"num_predict":8,"stop":["a","b"],"seed":999999,"frequency_penalty":2,"presence_penalty":-2}}' }
    )) {
        $roundTripFindings = @(Test-GenerationSettingsRoundTrip ($case.Json | ConvertFrom-Json) $case.Format)
        if ($roundTripFindings.Count -ne 7 -or @($roundTripFindings | Where-Object State -ne 'equal').Count) {
            throw 'Common settings failed round-trip validation.'
        }
    }
    $loss = @(Test-GenerationSettingsRoundTrip ('{"options":{"num_predict":-1,"num_ctx":4096}}' | ConvertFrom-Json) 'ollama')
    if ($loss.Count -ne 2 -or @($loss | Where-Object State -ne 'unmapped-previous').Count) {
        throw 'Round-trip did not report unsupported settings.'
    }
    $outside = '{"temperature":1.1,"top_p":-0.1,"frequency_penalty":2.1,"presence_penalty":-2.1,"seed":0,"stop":["","a"]}' | ConvertFrom-Json
    $outsideFindings = @(Test-GenerationSettingsRoundTrip $outside 'openai')
    if ($outsideFindings.Count -ne 6 -or @($outsideFindings | Where-Object State -ne 'unmapped-previous').Count) {
        throw 'Settings outside the common CLI range were translated.'
    }
    $tooManyStops = '{"options":{"stop":["a","b","c","d","e"]}}' | ConvertFrom-Json
    if ((Test-GenerationSettingsRoundTrip $tooManyStops 'ollama').State -ne 'unmapped-previous') {
        throw 'Too many stops were translated.'
    }
    $largeLimit = Read-GenerationRequest '{"options":{"num_predict":2147483648}}'
    if ((Test-GenerationSettingsRoundTrip $largeLimit 'ollama').State -ne 'unmapped-previous') {
        throw 'A token limit outside the CLI integer range was translated.'
    }
    foreach ($invalidOptions in @('{"options":null}', '{"options":[]}', '{"options":false}')) {
        $rejected = $false
        try { $null = Get-GenerationSettings (Read-GenerationRequest $invalidOptions) 'ollama' } catch { $rejected = $true }
        if (!$rejected) { throw 'Invalid options were treated as omitted.' }
    }
    $composed = [pscustomobject]@{ stop = @([string][char]0x00e9) }
    $decomposed = [pscustomobject]@{ stop = @('e' + [char]0x0301) }
    if ((Compare-GenerationSettings $composed 'openai' $decomposed 'openai').State -ne 'different') {
        throw 'Distinct stop strings compared equal.'
    }
    'Generation settings comparison self-test passed.'
} elseif ($CheckRoundTrip) {
    $request = Read-GenerationRequest (Get-Content -LiteralPath $InputFile -Raw -Encoding UTF8)
    Test-GenerationSettingsRoundTrip $request $Format
} else {
    $before = Read-GenerationRequest (Get-Content -LiteralPath $Previous -Raw -Encoding UTF8)
    $after = Read-GenerationRequest (Get-Content -LiteralPath $Current -Raw -Encoding UTF8)
    Compare-GenerationSettings $before $PreviousFormat $after $CurrentFormat
}
