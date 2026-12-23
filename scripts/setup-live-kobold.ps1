[CmdletBinding()]
param([ValidateSet('1.127', '1.127.1')][string]$Version = '1.127')
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$directory = Join-Path $root ".tools/live-backends/koboldcpp-v$Version"
$null = New-Item -ItemType Directory -Force -Path $directory
$release = Invoke-RestMethod "https://api.github.com/repos/LostRuins/koboldcpp/releases/tags/v$Version"
$asset = @($release.assets | Where-Object name -eq 'koboldcpp-nocuda.exe')
$expected = if ($Version -eq '1.127.1') { '29485b8d5310a56e0c764e5ec493f8dc09a18e48f43559cb5876ba22e70e1cb8' } else { '9171e56a8df658df5cb77fe49a9df3a9d400cd6ff79cea001cea1145d67d7ca8' }
if ($asset.Count -ne 1) { throw 'Official release asset unavailable.' }
$executable = Join-Path $directory 'koboldcpp-nocuda.exe'
if (!(Test-Path -LiteralPath $executable) -or (Get-FileHash -LiteralPath $executable -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expected)
{
    Invoke-WebRequest $asset[0].url -Headers @{ Accept = 'application/octet-stream' } -OutFile $executable
}
if ((Get-FileHash -LiteralPath $executable -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expected) { throw 'Release digest mismatch.' }
Write-Output "KoboldCpp v$Version ready; SHA-256 verified."
