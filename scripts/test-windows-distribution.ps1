[CmdletBinding()]
param([string]$BuildDirectory = 'build-network', [string]$ExecutablePath = '', [string]$SdkPath = '', [string]$ConsumerPath = '')

$ErrorActionPreference = 'Stop'
if (!$IsWindows -and $PSVersionTable.PSEdition -ne 'Desktop') { throw 'Windows is required.' }
$project = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
if (!$build.StartsWith($project + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Build directory must be inside the project.'
}
$bin = Join-Path $project '.tools/msys64/ucrt64/bin'
$objdump = Join-Path $bin 'objdump.exe'
$manifest = Import-PowerShellDataFile (Join-Path $PSScriptRoot 'distribution-manifest.psd1')
if ($manifest.Application -notmatch '^[A-Za-z0-9_.+-]+\.exe$' -or $manifest.Runtime -ne 'transitive-toolchain')
{ throw 'Invalid distribution manifest.' }
$exe = if ($ExecutablePath) { (Resolve-Path -LiteralPath $ExecutablePath).Path } else { Join-Path $build $manifest.Application }
if (!$exe.StartsWith($build + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase) -or
    [IO.Path]::GetFileName($exe) -ne $manifest.Application) { throw 'Executable must be the project build application.' }
if (!(Test-Path -LiteralPath $objdump) -or !(Test-Path -LiteralPath $exe)) {
    throw 'Build hermit and install the project-local toolchain first.'
}
$stage = Join-Path $build ('distribution-smoke-' + [guid]::NewGuid().ToString('N'))
$previousPath = $env:PATH
try {
    [void](New-Item -ItemType Directory -Path $stage)
    Copy-Item -LiteralPath $exe -Destination $stage
    $pending = [System.Collections.Generic.Queue[string]]::new()
    $pending.Enqueue($exe)
    if ($SdkPath) {
        $sdk = (Resolve-Path -LiteralPath $SdkPath).Path
        if (!$sdk.StartsWith($build + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase) -or
            $manifest.Sdk -notcontains [IO.Path]::GetFileName($sdk)) { throw 'SDK must be a project build library.' }
        Copy-Item -LiteralPath $sdk -Destination $stage
        $pending.Enqueue($sdk)
    }
    if ($ConsumerPath) {
        $consumer = (Resolve-Path -LiteralPath $ConsumerPath).Path
        if (!$SdkPath -or !$consumer.StartsWith($build + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase) -or
            [IO.Path]::GetFileName($consumer) -ne 'hermit_c_example.exe') { throw 'Invalid SDK consumer.' }
        Copy-Item -LiteralPath $consumer -Destination $stage
        $pending.Enqueue($consumer)
    }
    $seen = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    while ($pending.Count) {
        $binary = $pending.Dequeue()
        if (!$seen.Add([IO.Path]::GetFileName($binary))) { continue }
        $output = @(& $objdump -p $binary)
        if ($LASTEXITCODE -ne 0) { throw 'Dependency inspection failed.' }
        foreach ($line in $output) {
            if ($line -notmatch '^\s*DLL Name:\s*(.+?)\s*$') { continue }
            $name = $Matches[1]
            if ([IO.Path]::GetFileName($name) -ne $name) { throw 'Invalid DLL name.' }
            $source = Join-Path $bin $name
            if (Test-Path -LiteralPath $source -PathType Leaf) {
                if (!$seen.Contains($name)) {
                    Copy-Item -LiteralPath $source -Destination $stage -Force
                    $pending.Enqueue($source)
                }
            } elseif ($name -notmatch '^(api-ms-|ext-ms-)' -and
                !(Test-Path -LiteralPath (Join-Path ([Environment]::SystemDirectory) $name) -PathType Leaf)) {
                throw "Unresolved runtime dependency: $name"
            }
        }
    }
    # Only the selected binaries and their recursively resolved toolchain DLLs belong in the stage.
    $staged = @(Get-ChildItem -LiteralPath $stage -File)
    if ($staged.Count -ne $seen.Count -or @($staged | Where-Object { !$seen.Contains($_.Name) }).Count)
    { throw 'Unexpected distribution staging contents.' }
    $runtimeDlls = @(Get-ChildItem -LiteralPath $stage -Filter '*.dll' -File |
        Where-Object { !$SdkPath -or $_.Name -ne [IO.Path]::GetFileName($sdk) } | ForEach-Object { $_.Name })
    if ($runtimeDlls.Count) {
        $notices = @(& (Join-Path $PSScriptRoot 'inspect-windows-runtime-notices.ps1') -DllNames $runtimeDlls)
        if ($notices.Count -ne $runtimeDlls.Count -or @($notices | Where-Object Status -EQ 'unresolved').Count) {
            throw 'A staged runtime DLL has no unique package metadata.'
        }
        $reviewCount = @($notices | Where-Object Status -EQ 'review-required').Count
        "Runtime notice metadata: $($notices.Count) DLLs, $reviewCount requiring review."
        $notices | Select-Object Dll, Package, Version, License, NoticeFiles, Status | Format-Table -AutoSize | Out-String -Width 240 | Write-Output
    }
    $env:PATH = [Environment]::SystemDirectory + ';' + $env:SystemRoot
    Push-Location $stage
    try {
        if ($ConsumerPath) {
            & (Join-Path $stage 'hermit_c_example.exe') (Join-Path $stage ([IO.Path]::GetFileName($sdk))) --check
            if ($LASTEXITCODE -ne 0) { throw 'Isolated SDK load and release failed.' }
        }
        & (Join-Path $stage $manifest.Application) --help | Out-Null
        if ($LASTEXITCODE -ne 0) { throw 'Isolated help smoke failed.' }
        & (Join-Path $stage $manifest.Application) generate --help | Out-Null
        if ($LASTEXITCODE -ne 0) { throw 'Isolated command help smoke failed.' }
        $inspection = & (Join-Path $stage $manifest.Application) backend-api request --backend ollama --http-path /fixture --request-json '{}' --request-inspect wire
        if ($LASTEXITCODE -ne 0) { throw 'Isolated request inspection failed.' }
        $wire = ($inspection -join "`n") | ConvertFrom-Json
        if ($null -eq $wire -or $wire.scope -ne 'wire' -or $wire.body_bytes -ne 2 -or $wire.authenticated -or
            $wire.explicit_options.request_body -ne 'inline') {
            throw 'Isolated request inspection returned an invalid summary.'
        }
        $start = [Diagnostics.ProcessStartInfo]::new()
        $start.FileName = Join-Path $stage $manifest.Application
        $start.Arguments = 'generate --backend invalid'
        $start.UseShellExecute = $false
        $start.RedirectStandardOutput = $true
        $start.RedirectStandardError = $true
        $process = [Diagnostics.Process]::Start($start)
        try {
            $stdoutTask = $process.StandardOutput.ReadToEndAsync()
            $stderrTask = $process.StandardError.ReadToEndAsync()
            $process.WaitForExit()
            $stdout = $stdoutTask.GetAwaiter().GetResult()
            $stderr = $stderrTask.GetAwaiter().GetResult()
            if ($process.ExitCode -ne 2 -or $stdout.Length -ne 0 -or $stderr.Length -eq 0) {
                throw "Isolated CLI validation smoke failed (exit $($process.ExitCode))."
            }
        } finally { $process.Dispose() }
    } finally { Pop-Location }
    "Windows distribution smoke passed; inspected $($seen.Count) binaries."
} finally {
    $env:PATH = $previousPath
    if (Test-Path -LiteralPath $stage) {
        $resolved = (Resolve-Path -LiteralPath $stage).Path
        if (!$resolved.StartsWith($build + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
            throw 'Refusing to remove staging directory outside build directory.'
        }
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
