# tools/dev/gate-slot.ps1: machine-wide gate slots (tooling-gate-machine-slots-0143). Dot-sourced by tools/dev/gate.ps1.
# 12-12: ~8 gates at once ran ~1100 python.exe (pytest-xdist per core per step) and died by load (WinError 1455/1450,
# MemoryError, ctest 0xc0000142). Now at most N gates run their heavy steps at a time on this PC; the rest queue.
#
# N = $env:COOP_GATE_SLOTS (default 3). Slot k is the file <dir>\slot-k.lock held open for writing (share: read only)
# for the whole gate. Windows closes the handle when the process ends in any way (exit, throw, Stop-Process, a killed
# console), so a slot of a dead gate is free at once: the next gate just opens it (the pid line in it is only info).
# Others read the holder line (pid, worktree, sha, since) to print who holds the slots while they wait.
# <dir> = $env:COOP_GATE_SLOT_DIR or <OOT REMAKE>\gate-slots.

function Get-GateSlotCount {
    $n = 0
    if (-not [int]::TryParse("$env:COOP_GATE_SLOTS", [ref]$n) -or $n -lt 1) { $n = 3 }
    return $n
}

function Get-GateSlotHolders([string]$Dir, [int]$Count) {
    # "slot k: <holder line>" for each slot whose file is held open now
    $out = @()
    for ($k = 1; $k -le $Count; $k++) {
        $p = Join-Path $Dir "slot-$k.lock"
        if (-not (Test-Path -LiteralPath $p)) { continue }
        try {
            $f = [IO.File]::Open($p, 'Open', 'Read', 'ReadWrite')
            try { $t = (New-Object IO.StreamReader($f)).ReadToEnd().Trim() } finally { $f.Dispose() }
            $out += "slot $k`: $t"
        } catch { $out += "slot $k`: (busy)" }
    }
    return ,$out
}

function Enter-GateSlot([string]$Dir, [int]$Count, [string]$What, [int]$PollMs = 1000) {
    # Blocks until a slot is free; returns @{ Stream; Slot; Count; WaitS }. Prints one line when it has to wait and one
    # when it starts. The caller keeps .Stream open for the gate and disposes it at the end (Exit-GateSlot).
    New-Item -ItemType Directory -Force $Dir | Out-Null
    $sw = [Diagnostics.Stopwatch]::StartNew(); $said = $false
    $rnd = New-Object Random($PID)
    while ($true) {
        foreach ($k in (1..$Count | Sort-Object { $rnd.Next() })) {
            $p = Join-Path $Dir "slot-$k.lock"
            $s = $null
            try { $s = [IO.File]::Open($p, 'OpenOrCreate', 'ReadWrite', 'Read') } catch { continue }
            $line = "pid $PID $What since $((Get-Date).ToUniversalTime().ToString('HH:mm:ss')) UTC"
            $s.SetLength(0); $b = [Text.Encoding]::UTF8.GetBytes($line); $s.Write($b, 0, $b.Length); $s.Flush()
            $wait = [math]::Round($sw.Elapsed.TotalSeconds, 1)
            Write-Host ("gate: machine slot {0}/{1} taken (pid {2}, {3}) after {4} s wait" -f $k, $Count, $PID, $What, $wait)
            return @{ Stream = $s; Slot = $k; Count = $Count; WaitS = $wait }
        }
        if (-not $said) {
            $h = Get-GateSlotHolders $Dir $Count
            Write-Host ("gate: all {0} machine slots busy, pid {1} ({2}) waits [{3}] (COOP_GATE_SLOTS={0})" -f $Count, $PID, $What, ($h -join '; '))
            $said = $true
        }
        Start-Sleep -Milliseconds ($PollMs + $rnd.Next(0, 500))
    }
}

function Exit-GateSlot($Slot) {
    if ($Slot -and $Slot.Stream) { try { $Slot.Stream.SetLength(0) } catch { }; $Slot.Stream.Dispose(); $Slot.Stream = $null }
}

function Get-GateWorkerCap([int]$Count) {
    # pytest-xdist workers (and ctest -j) per gate: the PC's threads shared by the slots, 2..8
    return [Math]::Max(2, [Math]::Min(8, [int][Math]::Floor([Environment]::ProcessorCount / [Math]::Max(1, $Count))))
}
