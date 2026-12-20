[CmdletBinding()]
param([string[]]$Paths, [switch]$SelfTest)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Split-Path $PSScriptRoot)).Path
function Get-MarkdownProblems
{
    param([string[]]$Lines, [string]$Directory, [string]$Root, [switch]$SkipLinks)
    $fence = $null
    $columns = 0
    for ($i = 0; $i -lt $Lines.Count; ++$i)
    {
        $line = $Lines[$i]
        if ($line -match '^\s*(\x60{3,}|~{3,})')
        {
            $marker = $Matches[1]
            if (!$fence) { $fence = $marker }
            elseif ($marker[0] -eq $fence[0] -and $marker.Length -ge $fence.Length) { $fence = $null }
            $columns = 0
            continue
        }
        if ($fence) { continue }
        if ($line -match '^\s*\|')
        {
            $trimmed = $line.Trim()
            $count = ([regex]::Split($trimmed, '(?<!\\)\|')).Count - 2
            if (!$trimmed.EndsWith('|') -or $count -lt 1 -or ($columns -and $count -ne $columns))
            { @{ Line = $i + 1; Kind = 'table-columns' } }
            if (!$columns) { $columns = $count }
        }
        else { $columns = 0 }
        if ($SkipLinks) { continue }
        foreach ($match in [regex]::Matches($line, '\[[^\]]*\]\(([^)\s]+)(?:\s+[^)]*)?\)'))
        {
            $link = $match.Groups[1].Value.Split('#')[0]
            if (!$link -or $link -match '^[A-Za-z][A-Za-z0-9+.-]*:') { continue }
            try
            {
                $link = [Uri]::UnescapeDataString($link)
                $destination = [IO.Path]::GetFullPath((Join-Path $Directory $link))
                if (!$destination.StartsWith($Root + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase) -or
                    !(Test-Path -LiteralPath $destination))
                { @{ Line = $i + 1; Kind = 'local-link' } }
            }
            catch { @{ Line = $i + 1; Kind = 'local-link' } }
        }
    }
    if ($fence) { @{ Line = $Lines.Count; Kind = 'unclosed-fence' } }
}
if ($SelfTest)
{
    $good = @('| a | b |', '| --- | --- |', '| a\|b | c |')
    $bad = @('| a | b |', '| --- | --- |', '| a |', '[missing](missing-file.md)')
    if (@(Get-MarkdownProblems $good $root $root -SkipLinks).Count -ne 0 -or
        @(Get-MarkdownProblems $bad $root $root).Count -ne 2)
    { throw 'Markdown validation self-test failed.' }
    'Markdown validation self-test passed.'
    return
}
if (!$Paths) { throw 'Provide repository-relative Markdown paths.' }
$errors = 0
foreach ($path in $Paths)
{
    $full = [IO.Path]::GetFullPath((Join-Path $root $path))
    if (!$full.StartsWith($root + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase) -or
        [IO.Path]::GetExtension($full) -ne '.md' -or !(Test-Path -LiteralPath $full -PathType Leaf))
    { throw 'Invalid Markdown path.' }
    $problems = @(Get-MarkdownProblems (Get-Content -LiteralPath $full) (Split-Path $full) $root)
    foreach ($problem in $problems)
    {
        "$path" + ':' + $problem.Line + ' ' + $problem.Kind
        ++$errors
    }
}
"documents=$($Paths.Count) problems=$errors"
if ($errors) { exit 1 }
