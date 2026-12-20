[CmdletBinding()]
param([string]$BuildDirectory = 'build-network', [switch]$SelfTest)
$ErrorActionPreference = 'Stop'

function Get-ExportNames
{
    param([string[]]$Lines)
    $inside = $false
    $names = @()
    foreach ($line in $Lines)
    {
        if ($line -match '^\s*\[Ordinal/Name Pointer\] Table') { $inside = $true; continue }
        if (!$inside) { continue }
        if ($line -match '^\s*$') { if ($names.Count) { break }; continue }
        if ($line -match '^\s*\[\s*\d+\]\s+\+base\[\s*\d+\]\s+[0-9A-Fa-f]+\s+(\S+)\s*$')
        { $names += $Matches[1] }
    }
    return $names
}

if ($SelfTest)
{
    $sample = @('[Ordinal/Name Pointer] Table', ' [ 0] +base[ 1] 0000 hermit_get_api_v1', '')
    $names = @(Get-ExportNames $sample)
    if ($names.Count -ne 1 -or $names[0] -ne 'hermit_get_api_v1' -or @(Get-ExportNames @('missing')).Count)
    { throw 'Export parser self-test failed.' }
    'SDK export self-test passed.'
    return
}
if ($BuildDirectory -notmatch '^build-[A-Za-z0-9_-]+$') { throw 'Invalid build directory.' }
$root = (Resolve-Path (Split-Path $PSScriptRoot)).Path
$manifest = Import-PowerShellDataFile (Join-Path $PSScriptRoot 'distribution-manifest.psd1')
if (@($manifest.Sdk).Count -ne 1 -or $manifest.Sdk[0] -notmatch '^[A-Za-z0-9_.+-]+\.dll$')
{ throw 'Invalid SDK manifest.' }
$objdump = Join-Path $root '.tools/msys64/ucrt64/bin/objdump.exe'
$dll = Join-Path (Join-Path $root $BuildDirectory) $manifest.Sdk[0]
if (!(Test-Path -LiteralPath $objdump) -or !(Test-Path -LiteralPath $dll)) { throw 'Build the Windows SDK first.' }
$output = @(& $objdump -p $dll 2>$null)
if ($LASTEXITCODE -ne 0) { throw 'SDK PE inspection failed.' }
$addressCounts = @($output | Where-Object { $_ -match '^\s*Export Address Table\s+([0-9A-Fa-f]{8})\s*$' } |
    ForEach-Object { [Convert]::ToUInt32(([regex]::Match($_, '[0-9A-Fa-f]{8}\s*$').Value.Trim()), 16) })
$names = @(Get-ExportNames $output)
if ($addressCounts.Count -ne 1 -or $addressCounts[0] -ne 1 -or $names.Count -ne 1 -or $names[0] -ne 'hermit_get_api_v1')
{ throw 'SDK exports differ from the v1 contract.' }
"SDK exports verified: $($names.Count)."
