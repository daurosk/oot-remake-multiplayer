# Tests for tools/dev/gate-slot.ps1 (machine-wide gate slots, tooling-gate-machine-slots-0143). No build, no game.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\dev\tests\gate_slot_test.ps1
# 6 fake gates start at the same time with 3 slots while a 7th process holds one slot and is killed: at most 3 run at
# once, the killed holder's slot is taken over, all 6 finish, each waiter printed its wait and start lines. Exits 1 on a FAIL.
# Each fake gate writes its own events file (<name>.ev): one shared log made AppendAllText fail by sharing (a lost 'end').
$ErrorActionPreference = 'Stop'
$lib = Join-Path (Split-Path -Parent $PSScriptRoot) 'gate-slot.ps1'
. $lib
$failed = 0
function Check([bool]$Ok, [string]$What) { if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ } }
$root = Join-Path $env:TEMP "gate-slot-test-$PID"
if (Test-Path $root) { Remove-Item -Recurse -Force $root }
$dir = Join-Path $root 'slots'; New-Item -ItemType Directory -Force $root | Out-Null
$env:COOP_GATE_SLOTS = '3'
$fake = Join-Path $root 'fake-gate.ps1'
Set-Content -Encoding utf8 $fake @'
param([string]$Lib, [string]$Dir, [string]$Name, [string]$Log, [int]$HoldMs)
. $Lib
$s = Enter-GateSlot $Dir (Get-GateSlotCount) $Name 200
[IO.File]::AppendAllText($Log, "$Name start $([DateTime]::UtcNow.Ticks) $($s.Slot)`r`n")
Start-Sleep -Milliseconds $HoldMs
[IO.File]::AppendAllText($Log, "$Name end $([DateTime]::UtcNow.Ticks) $($s.Slot)`r`n")
Exit-GateSlot $s
'@
function Launch([string]$Name, [int]$HoldMs) {
    $out = Join-Path $root "$Name.out"
    Start-Process powershell -PassThru -WindowStyle Hidden -RedirectStandardOutput $out -ArgumentList ('-NoProfile -ExecutionPolicy Bypass -File "{0}" -Lib "{1}" -Dir "{2}" -Name {3} -Log "{4}" -HoldMs {5}' -f $fake, $lib, $dir, $Name, (Join-Path $root "$Name.ev"), $HoldMs)
}
try {
    # a holder that will be killed while it holds slot (Stop-Process: no finally, no Exit-GateSlot)
    $holder = Launch 'holder' 600000
    $t = [Diagnostics.Stopwatch]::StartNew()
    $hev = Join-Path $root 'holder.ev'
    while (-not ((Test-Path $hev) -and (Get-Content $hev | Where-Object { $_ -like 'holder start*' }))) { if ($t.Elapsed.TotalSeconds -gt 60) { throw 'holder never took a slot' }; Start-Sleep -Milliseconds 100 }
    $procs = @(1..6 | ForEach-Object { Launch "g$_" 2500 })
    Start-Sleep -Seconds 3
    $held = Get-GateSlotHolders $dir 3
    Check (($held | Where-Object { $_ -match 'holder' }).Count -eq 1) "a waiter can read who holds the slots: $($held -join ' | ')"
    Stop-Process -Id $holder.Id -Force
    $killT = [DateTime]::UtcNow.Ticks
    foreach ($p in $procs) { if (-not $p.WaitForExit(120000)) { $p.Kill(); Check $false "$($p.Id) finished" } }
    $ev = @(Get-ChildItem -LiteralPath $root -Filter '*.ev' | Get-Content | Where-Object { $_ } | ForEach-Object { $a = $_ -split ' '; [pscustomobject]@{ n = $a[0]; e = $a[1]; t = [long]$a[2]; slot = [int]$a[3] } })
    $ev += [pscustomobject]@{ n = 'holder'; e = 'end'; t = $killT; slot = 0 }
    $cur = 0; $max = 0
    foreach ($e in ($ev | Sort-Object t, @{ e = { if ($_.e -eq 'end') { 0 } else { 1 } } })) { if ($e.e -eq 'start') { $cur++; $max = [Math]::Max($max, $cur) } else { $cur-- } }
    Check ($max -le 3) "at most 3 at once (max $max)"
    Check ($max -eq 3) "the 3 slots were all used (max $max)"
    Check (@($ev | Where-Object { $_.e -eq 'end' -and $_.n -like 'g*' }).Count -eq 6) 'all 6 fake gates finished'
    $starts = @($ev | Where-Object { $_.e -eq 'start' -and $_.n -like 'g*' })
    Check (@($starts | Where-Object { $_.t -gt $killT }).Count -ge 1) 'the killed holder''s slot was taken over'
    $outs = @(1..6 | ForEach-Object { Get-Content -Raw (Join-Path $root "g$_.out") })
    Check (@($outs | Where-Object { $_ -match 'all 3 machine slots busy, pid \d+ \(g\d\) waits \[slot' }).Count -ge 3) 'each waiter printed one wait line naming the holders'
    Check (@($outs | Where-Object { ([regex]::Matches($_, 'machine slots busy')).Count -gt 1 }).Count -eq 0) 'no waiter printed its wait line twice'
    Check (@($outs | Where-Object { $_ -match 'machine slot \d/3 taken \(pid \d+, g\d\)' }).Count -eq 6) 'each fake gate printed its start line'
    $env:COOP_GATE_SLOTS = 'junk'; Check ((Get-GateSlotCount) -eq 3) 'bad COOP_GATE_SLOTS falls back to 3'
    $env:COOP_GATE_SLOTS = '5'; Check ((Get-GateSlotCount) -eq 5) 'COOP_GATE_SLOTS=5 gives 5'
    $c = Get-GateWorkerCap 3; Check ($c -ge 2 -and $c -le 8) "worker cap $c within 2..8 ($([Environment]::ProcessorCount) threads, 3 slots)"
} finally {
    if ($holder -and -not $holder.HasExited) { Stop-Process -Id $holder.Id -Force -ErrorAction SilentlyContinue }
    Remove-Item Env:COOP_GATE_SLOTS -ErrorAction SilentlyContinue
    Remove-Item -Recurse -Force $root -ErrorAction SilentlyContinue
}
if ($failed) { Write-Host "gate_slot_test: $failed FAILED"; exit 1 }
Write-Host 'gate_slot_test: all ok'
exit 0
