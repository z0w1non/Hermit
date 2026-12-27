[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$linuxRoot = '/mnt/' + $root.Substring(0, 1).ToLowerInvariant() + $root.Substring(2).Replace('\', '/')
$cases = Join-Path $root '.tools/live-backends/schema-cases.jsonl'
try
{
    # Write UTF-8 explicitly, including on Windows PowerShell.
    $lines = & node (Join-Path $root 'tools/generate-schema-comparison.cjs')
    if ($LASTEXITCODE) { throw 'SDK schema case generation failed.' }
    [IO.File]::WriteAllLines($cases, [string[]]$lines, [Text.UTF8Encoding]::new($false))
    & wsl.exe -d Hermit-vLLM -u root -- env PYTHONNOUSERSITE=1 /opt/hermit-omni/venv/bin/python `
        "$linuxRoot/tools/compare-json-schema.py" "$linuxRoot/.tools/live-backends/schema-cases.jsonl"
    if ($LASTEXITCODE) { throw 'Independent JSON Schema comparison failed.' }
}
finally
{
    if (Test-Path -LiteralPath $cases) { Remove-Item -LiteralPath $cases }
}
