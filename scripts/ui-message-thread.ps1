# Runs one `EngineLab --ui-bench` scene and reads, from outside the process,
# the message thread's CPU over the bench's measured window: its cycles
# (QueryThreadCycleTime) at the TSC rate, which are exact, where the bench's
# own column is charged in 15.6 ms scheduler ticks. Nothing is added to the app.
#
#   scripts/ui-message-thread.ps1 -Exe <EngineLab.exe> -Csv <out.csv> [-BenchArgs '...'] [-Seconds 20]
#
# Prints one line: the message thread's ms/s from its cycles, the same window's
# tick-charged ms/s (GetThreadTimes), the process's Mcycles/s and the bench
# CSV's own median. The message thread is the main window's thread. Compare two
# builds interleaved, round 0 discarded, the minimum of the rounds (CLAUDE.md,
# Instruments); between rounds of one build it moves by about 2 %.
param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [Parameter(Mandatory = $true)][string]$Csv,
    [string]$BenchArgs = '--engine 2JZ --dyno --tab dyno --width 1440 --height 860 --warmup 8 --seconds 20',
    [double]$Seconds = 20
)
$ErrorActionPreference = 'Stop'
if (-not ('EngineLabUiBench.ThreadCycles' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
namespace EngineLabUiBench {
public static class ThreadCycles {
    [DllImport("kernel32.dll")] static extern IntPtr OpenThread(uint access, bool inherit, uint id);
    [DllImport("kernel32.dll")] static extern IntPtr OpenProcess(uint access, bool inherit, uint id);
    [DllImport("kernel32.dll")] static extern bool QueryThreadCycleTime(IntPtr thread, out ulong cycles);
    [DllImport("kernel32.dll")] static extern bool QueryProcessCycleTime(IntPtr process, out ulong cycles);
    [DllImport("kernel32.dll")] static extern bool GetThreadTimes(IntPtr thread, out long created, out long exited,
                                                                  out long kernel, out long user);
    [DllImport("kernel32.dll")] static extern IntPtr GetCurrentThread();
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
    // Handles travel as long: PowerShell's binder refuses some IntPtr returns.
    public static long WindowThread(long window) { uint process; return GetWindowThreadProcessId(new IntPtr(window), out process); }
    public static long OpenThreadForQuery(long id) { return OpenThread(0x0800, false, (uint)id).ToInt64(); }
    public static long OpenProcessForQuery(long id) { return OpenProcess(0x1000, false, (uint)id).ToInt64(); }
    public static double Cycles(long thread) { ulong c; QueryThreadCycleTime(new IntPtr(thread), out c); return c; }
    public static double ProcessCycles(long process) { ulong c; QueryProcessCycleTime(new IntPtr(process), out c); return c; }
    public static double Ticks(long thread) { long c, e, k, u; GetThreadTimes(new IntPtr(thread), out c, out e, out k, out u); return k + u; }
    // The rate the cycle counter runs at, measured on a spinning thread.
    public static double CyclesPerSecond() {
        IntPtr self = GetCurrentThread();
        ulong start, end;
        var watch = Stopwatch.StartNew();
        QueryThreadCycleTime(self, out start);
        while (watch.Elapsed.TotalSeconds < 0.5) { }
        QueryThreadCycleTime(self, out end);
        return (end - start) / watch.Elapsed.TotalSeconds;
    }
}
}
'@
}
New-Item -ItemType Directory -Force (Split-Path $Csv) | Out-Null
$marker = "$Csv.marker"
Remove-Item -ErrorAction SilentlyContinue $Csv, $marker
$rate = [EngineLabUiBench.ThreadCycles]::CyclesPerSecond()
$process = Start-Process -FilePath $Exe -PassThru `
    -ArgumentList "--ui-bench $BenchArgs --out `"$Csv`" --capture-marker `"$marker`" --capture-hold 1"
$watch = [System.Diagnostics.Stopwatch]::StartNew()
$threadId = 0
while ($threadId -eq 0) {
    if ($process.HasExited) { throw 'EngineLab exited before its window opened' }
    $process.Refresh()
    if ($process.MainWindowHandle -ne [IntPtr]::Zero) {
        $threadId = [EngineLabUiBench.ThreadCycles]::WindowThread($process.MainWindowHandle.ToInt64())
    }
    Start-Sleep -Milliseconds 50
}
$thread = [EngineLabUiBench.ThreadCycles]::OpenThreadForQuery($threadId)
$whole = [EngineLabUiBench.ThreadCycles]::OpenProcessForQuery($process.Id)
# Read every 100 ms until the app quits; the bench writes the marker when its
# measured window ends, so the window is the `Seconds` before the marker.
$rows = New-Object System.Collections.Generic.List[object]
$markerAt = $null
while (-not $process.HasExited) {
    $rows.Add([pscustomobject]@{
        t = $watch.Elapsed.TotalSeconds
        cycles = [EngineLabUiBench.ThreadCycles]::Cycles($thread)
        ticks = [EngineLabUiBench.ThreadCycles]::Ticks($thread)
        process = [EngineLabUiBench.ThreadCycles]::ProcessCycles($whole) })
    if ($null -eq $markerAt -and (Test-Path $marker)) { $markerAt = $watch.Elapsed.TotalSeconds }
    Start-Sleep -Milliseconds 100
}
Remove-Item -ErrorAction SilentlyContinue $marker
if ($null -eq $markerAt) { throw 'the bench never reached the end of its measured window' }
$a = $rows | Where-Object { $_.t -ge $markerAt - $Seconds + 0.5 } | Select-Object -First 1
$b = $rows | Where-Object { $_.t -le $markerAt - 0.3 } | Select-Object -Last 1
$span = $b.t - $a.t
$exact = ($b.cycles - $a.cycles) / $rate / $span * 1000.0
$ticked = ($b.ticks - $a.ticks) * 1.0e-4 / $span
$processRate = ($b.process - $a.process) / $span / 1.0e6
$median = ((Get-Content $Csv | Select-Object -Last 1).Split(','))[5]
'message thread {0:F2} ms/s (cycles)  {1:F1} ms/s (ticks)  process {2:F0} Mcycles/s  bench median {3}  over {4:F1} s' -f `
    $exact, $ticked, $processRate, $median, $span
