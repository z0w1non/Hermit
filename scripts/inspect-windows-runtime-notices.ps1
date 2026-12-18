[CmdletBinding(DefaultParameterSetName = 'Files')]
param(
    [Parameter(Mandatory, ParameterSetName = 'Files')][string[]]$DllNames,
    [Parameter(Mandatory, ParameterSetName = 'Test')][switch]$SelfTest
)

$ErrorActionPreference = 'Stop'

function Get-PackageSection {
    param([string]$Text, [string]$Name)
    $match = [regex]::Match($Text, '(?ms)^%' + [regex]::Escape($Name) + '%\r?\n(.*?)(?=^%[A-Z_]+%\r?$|\z)')
    if ($match.Success) { return $match.Groups[1].Value.Trim() }
    return $null
}

function Get-RuntimeNoticeFindings {
    param([string[]]$Names, [string]$PackageDirectory, [string]$Prefix)
    $wanted = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($name in $Names) {
        if ($name -notmatch '^[^/\\:]+\.dll$') { throw 'Expected DLL basenames.' }
        [void]$wanted.Add($name)
    }
    $owners = [System.Collections.Generic.Dictionary[string,object]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($directory in Get-ChildItem -LiteralPath $PackageDirectory -Directory) {
        $filesPath = Join-Path $directory.FullName 'files'
        $descPath = Join-Path $directory.FullName 'desc'
        if (!(Test-Path -LiteralPath $filesPath) -or !(Test-Path -LiteralPath $descPath)) { continue }
        $files = Get-Content -LiteralPath $filesPath -Encoding UTF8
        $ownedFiles = @($files | Where-Object { $_ -match '^ucrt64/bin/[^/]+\.dll$' -and $wanted.Contains([IO.Path]::GetFileName($_)) })
        if (!$ownedFiles.Count) { continue }
        $desc = Get-Content -LiteralPath $descPath -Raw -Encoding UTF8
        $noticePaths = @($files | Where-Object { $_ -match '^ucrt64/share/licenses/.+[^/]$' } | ForEach-Object {
            $candidate = Join-Path $Prefix $_.Substring('ucrt64/'.Length)
            if (Test-Path -LiteralPath $candidate -PathType Leaf) { $candidate }
        })
        foreach ($file in $ownedFiles) {
            $name = [IO.Path]::GetFileName($file)
            if ($owners.ContainsKey($name)) { $owners[$name] = $null; continue }
            $owners.Add($name, @{ Package = (Get-PackageSection $desc 'NAME'); Version = (Get-PackageSection $desc 'VERSION');
                License = (Get-PackageSection $desc 'LICENSE'); Notices = $noticePaths.Count })
        }
    }
    foreach ($name in $Names) {
        $owner = $owners[$name]
        [pscustomobject]@{ Dll = $name; Package = $(if ($owner) { $owner.Package }); Version = $(if ($owner) { $owner.Version });
            License = $(if ($owner) { $owner.License }); NoticeFiles = $(if ($owner) { $owner.Notices } else { 0 });
            Status = $(if (!$owner) { 'unresolved' } elseif (!$owner.License -or !$owner.Notices) { 'review-required' } else { 'notice-available' }) }
    }
}

if ($SelfTest) {
    $desc = "%NAME%`nexample`n`n%VERSION%`n1.2`n`n%LICENSE%`nspdx:MIT`n"
    if ((Get-PackageSection $desc 'NAME') -ne 'example' -or (Get-PackageSection $desc 'LICENSE') -ne 'spdx:MIT' -or
        $null -ne (Get-PackageSection $desc 'MISSING')) { throw 'Package metadata parsing failed.' }
    'Runtime notice metadata self-test passed.'
} else {
    $msys = Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..')).Path '.tools/msys64'
    Get-RuntimeNoticeFindings $DllNames (Join-Path $msys 'var/lib/pacman/local') (Join-Path $msys 'ucrt64')
}
