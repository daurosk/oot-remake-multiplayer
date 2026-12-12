# Fake test of tools\dev\gate-slot.ps1 (tooling-gate-global-cap-0143): no real gate, no real memory pressure.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\dev\tests\gate_slot_test.ps1
# 1. slots: 6 fake gates with -Max 2 never run more than 2 at once, and the waiters print the wait line.
# 2. memory: free commit (fake file) 5 GB < 20 GB -> the step waits, logs why, starts once the file says 30 GB.
# 3. start gap: a second heavy start within -StartGapSec waits for the gap.
# 4. lone gate: no other slot held + waited -LoneAfterSec -> starts below the floor (never waits forever on itself).
# 5. Test-MemoryFailure reads WinError 1455 / paging-file logs, not plain test failures.
# Exit 0 = all ok.
$ErrorActionPreference = 'Stop'
$lib = Join-Path (Split-Path -Parent $PSScriptRoot) 'gate-slot.ps1'
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("gate-slot-test-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Force $tmp | Out-Null
$fails = 0
function Check([bool]$ok, [string]$what) { if ($ok) { Write-Host "ok   $what" } else { Write-Host "FAIL $what"; $script:fails++ } }
try {
    # ---- 1. slots ----
    $slots = Join-Path $tmp 'slots1'; $marks = Join-Path $tmp 'marks'; New-Item -ItemType Directory -Force $marks | Out-Null
    $child = Join-Path $tmp 'child.ps1'
    Set-Content -LiteralPath $child -Encoding utf8 -Value @'
param($Lib, $Dir, $Marks, $Id)
. $Lib
$s = Enter-GateSlot -Dir $Dir -Max 2 -Who "fake$Id" -PollMs 100 -SayEverySec 1
$a = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()
Start-Sleep -Milliseconds 1500
$b = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()
Set-Content -LiteralPath (Join-Path $Marks "$Id.txt") -Value "$a $b"
$s.Dispose()
'@
    $procs = @(1..6 | ForEach-Object {
        $pa = '-NoProfile -ExecutionPolicy Bypass -File "{0}" "{1}" "{2}" "{3}" {4}' -f $child, $lib, $slots, $marks, $_
        Start-Process powershell -PassThru -WindowStyle Hidden -RedirectStandardOutput (Join-Path $tmp "out$_.txt") -ArgumentList $pa
    })
    $procs | Wait-Process -Timeout 120
    $iv = @(Get-ChildItem $marks -Filter *.txt | ForEach-Object { $p = (Get-Content $_.FullName).Split(' '); , @([long]$p[0], [long]$p[1]) })
    Check ($iv.Count -eq 6) "slots: all 6 fake gates ran ($($iv.Count))"
    $peak = 0
    foreach ($x in $iv) { $n = @($iv | Where-Object { $_[0] -le $x[0] -and $x[0] -lt $_[1] }).Count; if ($n -gt $peak) { $peak = $n } }
    Check ($peak -le 2 -and $peak -ge 1) "slots: at most 2 at once (peak $peak)"
    $waited = @(1..6 | Where-Object { (Get-Content (Join-Path $tmp "out$_.txt") -Raw) -match 'all 2 gate slots busy' }).Count
    Check ($waited -ge 3) "slots: $waited waiters logged 'all 2 gate slots busy'"
    $got = @(1..6 | Where-Object { (Get-Content (Join-Path $tmp "out$_.txt") -Raw) -match 'got gate slot \d of 2 after waiting' }).Count
    Check ($got -ge 3) "slots: $got waiters logged 'got gate slot'"

    . $lib
    # ---- 2. memory wait ----
    $d2 = Join-Path $tmp 'slots2'; $fake = Join-Path $tmp 'free.txt'; Set-Content $fake '5'
    $env:SQUADALA_GATE_FAKE_FREE_FILE = $fake
    $job = Start-Job { Start-Sleep -Seconds 3; Set-Content $using:fake '30' }
    $out = & { Wait-GateMemory -Dir $d2 -MinFreeGB 20 -Step 'python' -StartGapSec 0 -PollMs 200 -SayEverySec 1 } 6>&1 | Out-String
    $job | Wait-Job | Remove-Job
    Check ($out -match 'python waits: free commit 5\.0 GB < 20 GB') "memory: wait logged"
    Check ($out -match 'python starts after waiting \d+ s for memory \(free commit 30\.0 GB\)') "memory: start logged after the file says 30 GB"
    # ---- 3. start gap ----
    $t = [Diagnostics.Stopwatch]::StartNew()
    $out = & { Wait-GateMemory -Dir $d2 -MinFreeGB 20 -Step 'build-test' -StartGapSec 3 -PollMs 200 -SayEverySec 1 } 6>&1 | Out-String
    Check ($t.Elapsed.TotalSeconds -ge 2 -and $out -match 'another gate started a heavy step') "start gap: second start waited $([int]$t.Elapsed.TotalSeconds) s"
    # ---- 4. lone gate ----
    Set-Content $fake '5'
    $out = & { Wait-GateMemory -Dir (Join-Path $tmp 'slots4') -MinFreeGB 20 -Step 'kit' -StartGapSec 0 -LoneAfterSec 2 -PollMs 200 -SayEverySec 1 } 6>&1 | Out-String
    Check ($out -match 'the only gate, waited 2 s') "lone gate: starts below the floor after LoneAfterSec"
    # a held slot of another gate keeps it waiting
    $d5 = Join-Path $tmp 'slots5'; New-Item -ItemType Directory -Force $d5 | Out-Null
    $other = [IO.File]::Open((Join-Path $d5 'slot-3.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
    $job = Start-Job { Start-Sleep -Seconds 4; Set-Content $using:fake '25' }
    $t = [Diagnostics.Stopwatch]::StartNew()
    $out = & { Wait-GateMemory -Dir $d5 -MinFreeGB 20 -Step 'kit' -StartGapSec 0 -LoneAfterSec 1 -PollMs 200 -SayEverySec 1 } 6>&1 | Out-String
    $job | Wait-Job | Remove-Job; $other.Dispose()
    Check ($t.Elapsed.TotalSeconds -ge 3 -and $out -notmatch 'the only gate') "lone gate: another gate's slot -> keeps waiting for memory"
    Remove-Item Env:\SQUADALA_GATE_FAKE_FREE_FILE
    # ---- 5. memory failure reading ----
    $l = Join-Path $tmp 'a.log'
    Set-Content $l "OSError: [WinError 1455] The paging file is too small for this operation to complete"
    Check (Test-MemoryFailure $l) "Test-MemoryFailure: WinError 1455"
    Set-Content $l "FAILED tools/x/test_x.py::T::test_a - AssertionError"
    Check (-not (Test-MemoryFailure $l)) "Test-MemoryFailure: a plain test failure is not memory"
    Check ((Get-FreeCommitGB) -gt 0) "Get-FreeCommitGB reads the real machine ($([math]::Round((Get-FreeCommitGB), 1)) GB)"
} finally {
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}
if ($fails) { Write-Host "gate_slot_test: $fails FAIL"; exit 1 }
Write-Host 'gate_slot_test: all ok'; exit 0
