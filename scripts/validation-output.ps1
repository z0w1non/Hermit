# Parse only structured build and test markers. Arbitrary output can contain secrets.
function Get-ValidationEvent
{
    param([string]$Line)
    if ($Line -match '^\s*(\d+)% tests passed(?:, (\d+) tests failed)? out of (\d+)')
    {
        return @{ Kind = 'ctest'; PassedPercent = [int]$Matches[1]; Failed = [int]$Matches[2]; Total = [int]$Matches[3] }
    }
    if ($Line -match '^\s*\d+/\d+ Test\s+#\d+:\s+([a-zA-Z0-9_]+).*?\*\*\*(Failed|Timeout|Exception|Not Run)')
    {
        return @{ Kind = 'test-failure'; Name = $Matches[1] }
    }
    if ($Line -match '^\[\s*FAILED\s*\]\s+([A-Za-z0-9_./]+)(?:\s|$)' -and $Matches[1] -match '\.')
    {
        return @{ Kind = 'case-failure'; Name = $Matches[1] }
    }
    if ($Line -match 'Building CXX object') { return @{ Kind = 'compile' } }
    if ($Line -match 'Linking CXX') { return @{ Kind = 'link' } }
    if ($Line -match '^\s*(?:make|mingw32-make)(?:\[\d+\])?: \*\*\*')
    {
        return @{ Kind = 'error'; Location = 'build' }
    }
    if ($Line -match '(?i)(fatal error|error:|error [A-Z]\d{4})')
    {
        $location = $null
        if ($Line -match '(?:^|[\\/ ])((?:Hermit|test|library|tools)[\\/][A-Za-z0-9_./\\-]+\.(?:cpp|hpp|h|cxx)):(\d+)(?::\d+)?' -and $Matches[1] -notmatch '\.\.')
        {
            $location = $Matches[1].Replace('\', '/') + ':' + $Matches[2]
        }
        return @{ Kind = 'error'; Location = $location }
    }
}
