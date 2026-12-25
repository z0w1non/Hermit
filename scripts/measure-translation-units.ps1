[CmdletBinding()]
param([string]$BuildDirectory = 'build-network',
    [string[]]$Sources = @('Hermit/lru.cpp', 'Hermit/log.cpp', 'Hermit/parser.cpp'))

$ErrorActionPreference = 'Stop'
if (!('HermitProcessTree' -as [type])) {
    Add-Type @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public static class HermitProcessTree {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct Entry {
        public uint size, usage, pid;
        public UIntPtr heap;
        public uint module, threads, parent;
        public int priority;
        public uint flags;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string exe;
    }
    [DllImport("kernel32.dll")] private static extern IntPtr CreateToolhelp32Snapshot(uint flags, uint pid);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] private static extern bool Process32FirstW(IntPtr h, ref Entry e);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] private static extern bool Process32NextW(IntPtr h, ref Entry e);
    [DllImport("kernel32.dll")] private static extern bool CloseHandle(IntPtr h);
    public static int[] Descendants(int root) {
        var parents = new Dictionary<int,int>();
        var handle = CreateToolhelp32Snapshot(2, 0);
        if (handle == new IntPtr(-1)) return new int[] { root };
        try {
            var e = new Entry(); e.size = (uint)Marshal.SizeOf<Entry>();
            if (Process32FirstW(handle, ref e)) do { parents[(int)e.pid] = (int)e.parent; }
            while (Process32NextW(handle, ref e));
        } finally { CloseHandle(handle); }
        var found = new HashSet<int> { root };
        bool changed;
        do {
            changed = false;
            foreach (var pair in parents)
                if (found.Contains(pair.Value) && found.Add(pair.Key)) changed = true;
        } while (changed);
        var result = new int[found.Count]; found.CopyTo(result); return result;
    }
}
'@
}
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$build = (Resolve-Path (Join-Path $root $BuildDirectory)).Path
if (!$build.StartsWith($root + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Build directory must be inside the repository.'
}
$compiler = Join-Path $root '.tools/msys64/ucrt64/bin/g++.exe'
$flagsFile = Join-Path $build 'CMakeFiles/hermit_core.dir/flags.make'
$flags = [IO.File]::ReadAllLines($flagsFile)
$arguments = @()
foreach ($key in @('CXX_DEFINES', 'CXX_INCLUDES', 'CXX_FLAGS')) {
    $line = $flags | Where-Object { $_ -match "^$key = " } | Select-Object -First 1
    if (!$line) { throw 'Missing CMake compiler flags.' }
    $arguments += @($line.Substring($line.IndexOf('=') + 1).Trim() -split '\s+' | Where-Object { $_ })
}
$parent = Join-Path $root 'build-profile-output'
$null = New-Item -ItemType Directory -Path $parent -Force
$directory = Join-Path $parent ('translation-units-' + [guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $directory
try {
    foreach ($source in $Sources) {
        if ($source -notmatch '^Hermit/[a-zA-Z0-9_]+\.cpp$') { throw 'Invalid source name.' }
        $inputFile = Join-Path $root $source
        if (!(Test-Path -LiteralPath $inputFile -PathType Leaf)) { throw 'Source missing.' }
        $start = [Diagnostics.ProcessStartInfo]::new($compiler)
        $start.WorkingDirectory = $build
        $start.UseShellExecute = $false
        $start.CreateNoWindow = $true
        $start.RedirectStandardError = $true
        $start.RedirectStandardOutput = $true
        $start.EnvironmentVariables['PATH'] = (Join-Path $root '.tools/msys64/ucrt64/bin') + ';' +
            (Join-Path $root '.tools/msys64/usr/bin') + ';' + $env:PATH
        foreach ($argument in $arguments + @('-c', $inputFile, '-o', (Join-Path $directory 'unit.obj'))) {
            $start.ArgumentList.Add($argument)
        }
        $timer = [Diagnostics.Stopwatch]::StartNew()
        $process = [Diagnostics.Process]::Start($start)
        try {
            $null = $process.Handle
            $stdout = $process.StandardOutput.ReadToEndAsync()
            $stderr = $process.StandardError.ReadToEndAsync()
            $peak = 0L
            while (!$process.HasExited) {
                foreach ($pidValue in [HermitProcessTree]::Descendants($process.Id)) {
                    try {
                        $child = [Diagnostics.Process]::GetProcessById($pidValue)
                        try { $peak = [math]::Max($peak, $child.PeakWorkingSet64) } finally { $child.Dispose() }
                    } catch [InvalidOperationException] {} catch [ArgumentException] {}
                }
                Start-Sleep -Milliseconds 50
            }
            $process.WaitForExit()
            try { $peak = [math]::Max($peak, $process.PeakWorkingSet64) } catch [InvalidOperationException] {}
            $timer.Stop()
            $null = $stdout.GetAwaiter().GetResult()
            $null = $stderr.GetAwaiter().GetResult()
            if ($process.ExitCode) { throw 'Translation unit compilation failed.' }
            [pscustomobject]@{ Source = $source; Seconds = [math]::Round($timer.Elapsed.TotalSeconds, 2)
                MaxProcessPeakWorkingSetBytes = $peak; Cache = 'disabled' }
        } finally { $process.Dispose() }
    }
} finally {
    $resolved = (Resolve-Path -LiteralPath $directory).Path
    if ([IO.Path]::GetDirectoryName($resolved) -ne $parent -or
        [IO.Path]::GetFileName($resolved) -notmatch '^translation-units-[0-9a-f]{32}$') {
        throw 'Unexpected measurement directory.'
    }
    Remove-Item -LiteralPath $resolved -Recurse -Force
}
