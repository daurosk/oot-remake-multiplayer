# Machine-wide cap for tools\dev\gate.ps1 (tooling-gate-global-cap-0143). Dot-sourced by gate.ps1 and its test.
# ~30 gates at once (each pytest with many xdist workers) pushed free commit to 1-4 GB and gates FAILED with
# WinError 1455 (paging file too small). Now a gate WAITS instead:
#  - slots: lock files <SlotDir>\slot-<i>.lock opened with FileShare None; at most -MaxGates gates hold one. Windows drops
#    the lock when a gate dies, so a killed gate never leaves a stale slot (no named semaphore: MSIX-virtualized
#    sessions and Global\ objects need no special rights this way, and any session on the machine sees the same files).
#  - memory: a heavy step (build+ctest, python tests, kit) starts only while free commit (commit limit - committed)
#    >= -MinFreeGB, and at least -StartGapSec after the last heavy start of any gate (its memory shows up first).
#  - a heavy step that still fails with a paging-file error waits for memory and runs again (never a memory FAIL).
# Fakes for tests: SQUADALA_GATE_FAKE_FREE_FILE names a file holding the free commit in GB.
if (-not ('Coop.MemStat' -as [type])) {
    Add-Type -Namespace Coop -Name MemStat -MemberDefinition @'
[StructLayout(LayoutKind.Sequential)] public struct MEMORYSTATUSEX { public uint dwLength; public uint dwMemoryLoad;
  public ulong ullTotalPhys; public ulong ullAvailPhys; public ulong ullTotalPageFile; public ulong ullAvailPageFile;
  public ulong ullTotalVirtual; public ulong ullAvailVirtual; public ulong ullAvailExtendedVirtual; }
[DllImport("kernel32.dll", SetLastError = true)] public static extern bool GlobalMemoryStatusEx(ref MEMORYSTATUSEX m);
public static double FreeCommitGB() { var m = new MEMORYSTATUSEX(); m.dwLength = (uint)Marshal.SizeOf(m);
  if (!GlobalMemoryStatusEx(ref m)) return -1; return m.ullAvailPageFile / 1073741824.0; }
'@
}

function Get-FreeCommitGB {
    $fake = $env:SQUADALA_GATE_FAKE_FREE_FILE
    if ($fake) { try { return [double]((Get-Content -LiteralPath $fake -TotalCount 1 -ErrorAction Stop).Trim()) } catch { return 0.0 } }
    return [Coop.MemStat]::FreeCommitGB()
}

function Open-Exclusive([string]$path) {
    try { return [IO.File]::Open($path, 'OpenOrCreate', 'ReadWrite', 'None') } catch { return $null }
}

# Slots other gates hold right now (a slot file we can open is free; we close it again at once).
function Get-BusySlots([string]$Dir, [int]$Count, $Mine = $null) {
    $busy = 0
    for ($i = 0; $i -lt [Math]::Max($Count, 8); $i++) {
        $p = Join-Path $Dir "slot-$i.lock"
        if ($Mine -and $Mine.Name -eq $p) { continue }
        if (-not (Test-Path -LiteralPath $p)) { continue }
        $s = Open-Exclusive $p
        if ($s) { $s.Dispose() } else { $busy++ }
    }
    return $busy
}

# Waits for one of -Max slots; returns the open FileStream (Dispose it to free the slot).
function Enter-GateSlot([string]$Dir, [int]$Max, [string]$Who, [int]$PollMs = 2000, [int]$SayEverySec = 60) {
    New-Item -ItemType Directory -Force $Dir | Out-Null
    $t = [Diagnostics.Stopwatch]::StartNew(); $said = -1
    while ($true) {
        for ($i = 0; $i -lt $Max; $i++) {
            $p = Join-Path $Dir "slot-$i.lock"
            $s = Open-Exclusive $p
            if ($s) {
                $w = New-Object IO.StreamWriter($s); $w.Write("pid $PID $Who $(Get-Date -Format o)"); $w.Flush()
                if ($said -ge 0) { Write-Host ("gate: got gate slot {0} of {1} after waiting {2:N0} s" -f $i, $Max, $t.Elapsed.TotalSeconds) }
                return $s
            }
        }
        $n = [int][Math]::Floor($t.Elapsed.TotalSeconds / $SayEverySec)
        if ($n -ne $said) {
            $said = $n
            Write-Host ("gate: all {0} gate slots busy ({1}); waiting {2:N0} s so far (a gate waits, it never fails for memory)" -f $Max, $Dir, $t.Elapsed.TotalSeconds)
        }
        Start-Sleep -Milliseconds $PollMs
    }
}

# Waits until a heavy step may start. Under <Dir>\start.lock: free commit >= MinFreeGB and the last heavy start of any
# gate is >= StartGapSec ago; then stamps last-start. A gate that is the only one holding a slot and has waited
# LoneAfterSec starts anyway (memory held by something else than gates; waiting for itself would never end).
function Wait-GateMemory([string]$Dir, [double]$MinFreeGB, [string]$Step, $Slot = $null, [int]$StartGapSec = 20,
                         [int]$LoneAfterSec = 900, [int]$PollMs = 3000, [int]$SayEverySec = 60) {
    New-Item -ItemType Directory -Force $Dir | Out-Null
    $startLock = Join-Path $Dir 'start.lock'; $stamp = Join-Path $Dir 'last-start.txt'
    $t = [Diagnostics.Stopwatch]::StartNew(); $said = -1; $why = ''
    while ($true) {
        $lk = Open-Exclusive $startLock
        if ($lk) {
            try {
                $free = Get-FreeCommitGB
                $last = 0.0
                if (Test-Path -LiteralPath $stamp) { try { $last = [double](Get-Content -LiteralPath $stamp -TotalCount 1) } catch { } }
                $now = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds() / 1000.0
                $gap = $now - $last
                $lone = ($t.Elapsed.TotalSeconds -ge $LoneAfterSec) -and ((Get-BusySlots $Dir 8 $Slot) -eq 0)
                if (($free -ge $MinFreeGB -or $lone) -and ($gap -ge $StartGapSec -or $gap -lt 0)) {
                    [IO.File]::WriteAllText($stamp, ('{0:F3}' -f $now))
                    if ($said -ge 0) {
                        Write-Host ("gate: {0} starts after waiting {1:N0} s for memory (free commit {2:N1} GB{3})" -f $Step, $t.Elapsed.TotalSeconds, $free, $(if ($free -lt $MinFreeGB) { ", below $MinFreeGB GB: the only gate, waited $LoneAfterSec s" } else { '' }))
                    }
                    return $t.Elapsed.TotalSeconds
                }
                $why = if ($free -lt $MinFreeGB) { "free commit {0:N1} GB < {1} GB" -f $free, $MinFreeGB } else { "another gate started a heavy step {0:N0} s ago" -f $gap }
            } finally { $lk.Dispose() }
        } else { $why = 'another gate is checking memory' }
        $n = [int][Math]::Floor($t.Elapsed.TotalSeconds / $SayEverySec)
        if ($n -ne $said) { $said = $n; Write-Host ("gate: {0} waits: {1} ({2:N0} s so far)" -f $Step, $why, $t.Elapsed.TotalSeconds) }
        Start-Sleep -Milliseconds $PollMs
    }
}

# A step log that shows the machine ran out of commit (not a test failure): the step is run again after a memory wait.
function Test-MemoryFailure([string]$LogPath) {
    if (-not (Test-Path -LiteralPath $LogPath)) { return $false }
    return [bool](Select-String -LiteralPath $LogPath -Quiet -Pattern 'WinError 1455|paging file is too small|0xC000012D|STATUS_COMMITMENT_LIMIT|compiler is out of heap space|fatal error C1060')
}
