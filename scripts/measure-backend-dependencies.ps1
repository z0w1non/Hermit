[CmdletBinding()]
param(
    [string]$BuildDirectory = 'build-network',
    [string]$Header
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $BuildDirectory).Path
$dependencyRoot = Join-Path $root 'CMakeFiles/hermit_core.dir/Hermit'
$files = @(Get-ChildItem -LiteralPath $dependencyRoot -Recurse -Filter '*.obj.d' -File)
if (!$files.Count) { throw 'No GCC dependency files found. Build hermit_core first.' }
$headers = if ($Header) {
    if ([IO.Path]::GetFileName($Header) -ne $Header -or $Header -notmatch '^[a-zA-Z0-9_.-]+\.hpp$') {
        throw 'Header must be a header filename.'
    }
    @($Header)
} else { @('text_backend_catalog.hpp', 'backend_operation_contract.hpp', 'app_types.hpp', 'tg_kc_config.hpp', 'config.hpp') }
$matchesByHeader = [System.Collections.Generic.Dictionary[string,object]]::new([StringComparer]::OrdinalIgnoreCase)
foreach ($name in $headers) { $matchesByHeader.Add($name, [System.Collections.Generic.List[object]]::new()) }
foreach ($file in $files) {
    $contents = Get-Content -LiteralPath $file.FullName -Raw
    $seen = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($match in [regex]::Matches($contents, '/([a-zA-Z0-9_.-]+\.hpp)(?=\s|$)', [Text.RegularExpressions.RegexOptions]::IgnoreCase)) {
        $name = $match.Groups[1].Value
        if ($matchesByHeader.ContainsKey($name) -and $seen.Add($name)) { $matchesByHeader[$name].Add($file) }
    }
}
foreach ($name in $headers) {
    $matches = $matchesByHeader[$name]
    [pscustomobject]@{ Header = $name; TranslationUnits = $matches.Count; Total = $files.Count
        Sources = if ($Header) { @($matches | ForEach-Object {
            $_.FullName.Substring($dependencyRoot.Length + 1) -replace '\.obj\.d$', '' -replace '\\', '/'
        }) } else { @() } }
}
