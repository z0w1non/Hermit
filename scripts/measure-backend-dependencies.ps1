[CmdletBinding()]
param([string]$BuildDirectory = 'build-network')

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $BuildDirectory).Path
$dependencyRoot = Join-Path $root 'CMakeFiles/hermit_core.dir/Hermit'
$files = @(Get-ChildItem -LiteralPath $dependencyRoot -Recurse -Filter '*.obj.d' -File)
if (!$files.Count) { throw 'No GCC dependency files found. Build hermit_core first.' }
$headers = @('text_backend_catalog.hpp', 'app_types.hpp', 'tg_kc_config.hpp', 'config.hpp')
foreach ($header in $headers) {
    $pattern = '/' + [regex]::Escape($header) + '(?:\s|$)'
    $matches = @($files | Where-Object { (Get-Content -LiteralPath $_.FullName -Raw) -match $pattern })
    [pscustomobject]@{ Header = $header; TranslationUnits = $matches.Count; Total = $files.Count }
}
