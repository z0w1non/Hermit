[CmdletBinding(DefaultParameterSetName = 'Files')]
param(
    [Parameter(Mandatory, ParameterSetName = 'Files')][string]$Backend,
    [Parameter(ParameterSetName = 'Files')][string[]]$Paths = @('Hermit', 'test', 'docs'),
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

function Find-BackendReferences {
    param([string]$Name, [string]$Text)
    if ($Name -notmatch '^[a-z][a-z0-9-]*$') { throw 'Expected a lowercase backend name.' }
    $pattern = '(?<![a-z0-9-])' + [regex]::Escape($Name) + '(?![a-z0-9-])'
    $lineNumber = 0
    foreach ($line in ($Text -split '\r?\n')) {
        ++$lineNumber
        if ($line -cmatch $pattern) { $lineNumber }
    }
}

if ($SelfTest) {
    $lines = @(Find-BackendReferences 'vllm' "vllm`nvllm-omni`n`"vllm`"")
    if ($lines.Count -ne 2 -or $lines[0] -ne 1 -or $lines[1] -ne 3) { throw 'Reference matching failed.' }
    'Backend removal reference self-test passed.'
    return
}

if ($Backend -notmatch '^[a-z][a-z0-9-]*$') { throw 'Expected a lowercase backend name.' }
foreach ($path in $Paths) {
    $files = if (Test-Path -LiteralPath $path -PathType Leaf) { Get-Item -LiteralPath $path }
        else { Get-ChildItem -LiteralPath $path -Recurse -File | Where-Object { $_.Extension -in '.cpp', '.hpp', '.md', '.json', '.cmake', '.ps1' } }
    foreach ($file in $files) {
        foreach ($line in @(Find-BackendReferences $Backend (Get-Content -LiteralPath $file.FullName -Raw -Encoding UTF8))) {
            [pscustomobject]@{ Path = $file.FullName; Line = $line; Review = 'Review remaining reference' }
        }
    }
}
