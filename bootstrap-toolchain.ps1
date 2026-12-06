[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path $PSScriptRoot).Path
$msysRoot = Join-Path $repoRoot '.tools\msys64'
$toolsRoot = Join-Path $repoRoot '.tools'
$downloadRoot = Join-Path $repoRoot '.tools\downloads'
$installerVersion = '20261120'
$installerName = "msys2-base-x86_64-$installerVersion.sfx.exe"
$installerUrl = 'https://github.com/msys2/msys2-installer/releases/download/2026-11-20/' + $installerName
$expectedHash = '4f6dadfdb2c9be5fc1938e30b635cb72bb4344c35e8b6fd225bc3250fcab5897'
$installerPath = Join-Path $downloadRoot $installerName
if (-not [Environment]::Is64BitOperatingSystem -or $env:PROCESSOR_ARCHITECTURE -ne 'AMD64') { throw 'Automatic bootstrap currently supports Windows x64 only.' }
New-Item -ItemType Directory -Force -Path $downloadRoot | Out-Null
if (-not (Test-Path (Join-Path $msysRoot 'usr\bin\bash.exe'))) {
    Write-Host "Downloading pinned MSYS2 base release $installerVersion..."
    Invoke-WebRequest -Uri $installerUrl -OutFile $installerPath
    $actual = (Get-FileHash -Algorithm SHA256 -LiteralPath $installerPath).Hash
    if ($actual -ne $expectedHash.ToUpperInvariant()) { Remove-Item -LiteralPath $installerPath -Force; throw "MSYS2 SHA-256 mismatch: expected $expectedHash, received $actual" }
    & $installerPath -y "-o$toolsRoot"
    if ($LASTEXITCODE -ne 0) { throw "MSYS2 extraction failed ($LASTEXITCODE)." }
}
$bash = Join-Path $msysRoot 'usr\bin\bash.exe'
$mingwMirror = Join-Path $msysRoot 'etc\pacman.d\mirrorlist.mingw'
$msysMirror = Join-Path $msysRoot 'etc\pacman.d\mirrorlist.msys'
if (Test-Path $mingwMirror) {
    $lines = Get-Content $mingwMirror | Where-Object { $_ -notmatch '^Server = https://(mirror|repo)\.msys2\.org/mingw/' }
    $desiredLines = @('Server = https://mirror.msys2.org/mingw/$repo/', 'Server = https://repo.msys2.org/mingw/$repo/') + $lines
    if (Compare-Object -ReferenceObject @(Get-Content $mingwMirror) -DifferenceObject $desiredLines -SyncWindow 0) {
        $desiredLines | Set-Content -Encoding ascii $mingwMirror
    }
}
if (Test-Path $msysMirror) {
    $lines = Get-Content $msysMirror | Where-Object { $_ -notmatch '^Server = https://(mirror|repo)\.msys2\.org/msys/' }
    $desiredLines = @('Server = https://mirror.msys2.org/msys/$arch/', 'Server = https://repo.msys2.org/msys/$arch/') + $lines
    if (Compare-Object -ReferenceObject @(Get-Content $msysMirror) -DifferenceObject $desiredLines -SyncWindow 0) {
        $desiredLines | Set-Content -Encoding ascii $msysMirror
    }
}
$pacmanLock = Join-Path $msysRoot 'var\lib\pacman\db.lck'
if (Test-Path $pacmanLock) {
    $runningPacman = @(Get-Process -Name pacman -ErrorAction SilentlyContinue)
    if ($runningPacman.Count -gt 0) { throw 'MSYS2 package manager is already running.' }
    Remove-Item -LiteralPath $pacmanLock -Force
}
$packages = @('make', 'mingw-w64-ucrt-x86_64-cmake', 'mingw-w64-ucrt-x86_64-gcc', 'mingw-w64-ucrt-x86_64-boost', 'mingw-w64-ucrt-x86_64-ccache')
$packages += 'mingw-w64-ucrt-x86_64-gtest'
$packageList = $packages -join ' '
# pacman keeps upstream package signature verification enabled.
$installedPackageOutput = @(& $bash -lc "pacman -Q $packageList" 2>&1)
$packageQueryExitCode = $LASTEXITCODE
$packagesInstalled = ($packageQueryExitCode -eq 0)
if (-not $packagesInstalled) {
    $packageNotFoundMessages = @($installedPackageOutput | Where-Object { $_ -match "^error: package '.+' was not found$" })
    $packageQueryErrors = @($installedPackageOutput | Where-Object { $_ -notmatch "^error: package '.+' was not found$" })
    if ($packageQueryExitCode -ne 1 -or $packageNotFoundMessages.Count -eq 0 -or $packageQueryErrors.Count -gt 0) {
        $details = ($installedPackageOutput -join [Environment]::NewLine).Trim()
        throw "MSYS2 package query failed ($packageQueryExitCode): $details"
    }
}
if (-not $packagesInstalled) {
    & $bash -lc 'pacman -Syu --noconfirm'
    if ($LASTEXITCODE -ne 0) { throw 'MSYS2 system update failed; rerun the bootstrap to complete pending updates.' }
    & $bash -lc 'pacman -Syu --noconfirm'
    if ($LASTEXITCODE -ne 0) { throw 'MSYS2 system update did not complete after the restart pass.' }
    & $bash -lc "pacman -S --needed --noconfirm $packageList"
    if ($LASTEXITCODE -ne 0) { throw "MSYS2 package installation failed ($LASTEXITCODE)." }
}
$recordDir = Join-Path $repoRoot 'build-toolchain'
New-Item -ItemType Directory -Force -Path $recordDir | Out-Null
if ($packagesInstalled) {
    $packageRecord = Join-Path $recordDir 'packages.txt'
    $recordText = $installedPackageOutput -join [Environment]::NewLine
    if (-not (Test-Path $packageRecord) -or [IO.File]::ReadAllText($packageRecord).Trim() -ne $recordText.Trim()) {
        $installedPackageOutput | Set-Content -Encoding utf8 $packageRecord
    }
}
else {
    $installedPackageOutput = @(& $bash -lc "pacman -Q $packageList" 2>$null)
    if ($LASTEXITCODE -ne 0) { throw 'Could not record installed package versions.' }
    $installedPackageOutput | Set-Content -Encoding utf8 (Join-Path $recordDir 'packages.txt')
}
Write-Output "MSYS_ROOT=$msysRoot"
Write-Output "MSYS_MAKE=$(Join-Path $msysRoot 'usr\bin\make.exe')"
Write-Output "CMAKE=$(Join-Path $msysRoot 'ucrt64\bin\cmake.exe')"
Write-Output "GCC=$(Join-Path $msysRoot 'ucrt64\bin\g++.exe')"





