[CmdletBinding(DefaultParameterSetName = 'Files')]
param(
    [Parameter(Mandatory, ParameterSetName = 'Files')][string]$Previous,
    [Parameter(Mandatory, ParameterSetName = 'Files')][string]$Current,
    [Parameter(ParameterSetName = 'Files')][string[]]$IgnorePath = @(),
    [Parameter(ParameterSetName = 'Files')][switch]$FailOnDifference,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

if (!('ReplayJson' -as [type])) {
    Add-Type -Path (Join-Path $PSScriptRoot 'ReplayJson.cs')
}

function Compare-Replay {
    param([string]$Before, [string]$After, [string[]]$Ignored = @())
    $left = [ReplayJson]::Read($Before, $Ignored)
    $right = [ReplayJson]::Read($After, $Ignored)
    $keys = [System.Collections.Generic.HashSet[string]]::new($left.Keys, [StringComparer]::Ordinal)
    $keys.UnionWith($right.Keys)
    $ordered = [string[]]@($keys)
    [Array]::Sort($ordered, [StringComparer]::Ordinal)
    foreach ($key in $ordered) {
        $change = if (!$left.ContainsKey($key)) { 'added' }
            elseif (!$right.ContainsKey($key)) { 'removed' }
            elseif (![string]::Equals($left[$key], $right[$key], [StringComparison]::Ordinal)) { 'changed' } else { $null }
        if ($change) {
            $review = switch -Regex ($key) {
                '^/[^/]+/outcome$' { 'outcome'; break }
                '^/[^/]+/request(/|$)' { 'request'; break }
                '^/[^/]+/calls$' { 'call-count'; break }
                '^/[^/]+/(output|bytes)(/|$)' { 'output'; break }
                default { 'manual-review' }
            }
            $compatibility = 'manual-review'
            if ($review -eq 'outcome' -and $change -eq 'changed') {
                $oldOutcome = $left[$key]
                $newOutcome = $right[$key]
                if (($oldOutcome -ceq 'string:success' -or $oldOutcome -ceq 'string:cancelled') -and
                    $newOutcome -cin @('string:http-error', 'string:contract-error', 'string:exception')) {
                    $compatibility = 'breaking-candidate'
                } elseif ($oldOutcome -ceq 'string:cancelled' -and $newOutcome -ceq 'string:success') {
                    $compatibility = 'breaking-candidate'
                } elseif ($oldOutcome -cin @('string:http-error', 'string:contract-error', 'string:exception') -and
                    $newOutcome -cin @('string:success', 'string:cancelled')) {
                    $compatibility = 'conditional-review'
                }
            }
            [pscustomobject]@{ Path = $key; Change = $change; Review = $review; Compatibility = $compatibility }
        }
    }
}
if ($SelfTest) {
    foreach ($invalid in @('', '1,"extra":2', '{', '{"x":1,"\u0078":2}', '[01]', '1.', '1e', '"\uD800"', '[1,]')) {
        $rejected = $false
        try { $null = [ReplayJson]::Read($invalid, @()) } catch { $rejected = $true }
        if (!$rejected) { throw 'Invalid JSON document was accepted.' }
    }
    foreach ($pair in @(
        @{ Before = '{"a":1,"b":[null,{"x":"\u0061"}]}'; After = '{"b":[null,{"x":"a"}],"a":1.00e0}' },
        @{ Before = '-0.000'; After = '0' },
        @{ Before = '{"A":1,"a":2}'; After = '{"a":2,"A":1}' },
        @{ Before = '"\uD83D\uDE00"'; After = '"\uD83D\uDE00"' },
        @{ Before = '100000000000000000000000000001e-30'; After = '0.100000000000000000000000000001' }
    )) {
        if (@(Compare-Replay $pair.Before $pair.After).Count) { throw 'Equivalent JSON values differed.' }
    }
    foreach ($pair in @(
        @{ Before = '[1]'; After = '1'; Path = '' },
        @{ Before = '{"A":1}'; After = '{"a":1}'; Path = '/A' },
        @{ Before = '9007199254740992'; After = '9007199254740993'; Path = '' },
        @{ Before = '0.10000000000000000001'; After = '0.10000000000000000002'; Path = '' },
        @{ Before = '{"a/b~":true}'; After = '{"a/b~":false}'; Path = '/a~1b~0' },
        @{ Before = '"1"'; After = '1'; Path = '' },
        @{ Before = 'true'; After = '1'; Path = '' },
        @{ Before = '[1,2]'; After = '[2,1]'; Path = '/0' }
    )) {
        $diff = @(Compare-Replay $pair.Before $pair.After)
        if (!($diff | Where-Object { $_.Path -ceq $pair.Path })) { throw 'JSON difference was missed.' }
    }
    if (@(Compare-Replay '{"a":{"b":1}}' '{"a":{"b":2}}' @('/a')).Count) {
        throw 'Ignored subtree was compared.'
    }
    $classified = @(Compare-Replay '{"b/x":{"outcome":"success","request":{"x":1},"calls":1,"output":"a","other":0}}' '{"b/x":{"outcome":"cancelled","request":{"x":2},"calls":2,"output":"b","other":1}}')
    foreach ($case in @(
        @{ Path = '/b~1x/outcome'; Review = 'outcome' },
        @{ Path = '/b~1x/request/x'; Review = 'request' },
        @{ Path = '/b~1x/calls'; Review = 'call-count' },
        @{ Path = '/b~1x/output'; Review = 'output' },
        @{ Path = '/b~1x/other'; Review = 'manual-review' }
    )) {
        if (!($classified | Where-Object { $_.Path -ceq $case.Path -and $_.Review -ceq $case.Review })) {
            throw 'Replay review classification failed.'
        }
    }
    foreach ($case in @(
        @{ Before = 'success'; After = 'contract-error'; Expected = 'breaking-candidate' },
        @{ Before = 'cancelled'; After = 'success'; Expected = 'breaking-candidate' },
        @{ Before = 'contract-error'; After = 'cancelled'; Expected = 'conditional-review' },
        @{ Before = 'unknown'; After = 'success'; Expected = 'manual-review' }
    )) {
        $before = '{"scenario":{"outcome":"' + $case.Before + '"}}'
        $after = '{"scenario":{"outcome":"' + $case.After + '"}}'
        $difference = @(Compare-Replay $before $after)
        if ($difference.Count -ne 1 -or $difference[0].Compatibility -cne $case.Expected) {
            throw 'Replay compatibility review failed.'
        }
    }
    $rejected = $false
    try { $null = [ReplayJson]::Read('{"a":{"x":1,"x":2}}', @('/a')) } catch { $rejected = $true }
    if (!$rejected) { throw 'Invalid ignored subtree was accepted.' }
    'Backend replay comparison self-test passed.'
} else {
    $before = Get-Content -LiteralPath $Previous -Raw -Encoding UTF8
    $after = Get-Content -LiteralPath $Current -Raw -Encoding UTF8
    $differences = @(Compare-Replay $before $after $IgnorePath)
    $differences
    if ($FailOnDifference -and $differences.Count) { throw 'Backend replay differences detected.' }
}
