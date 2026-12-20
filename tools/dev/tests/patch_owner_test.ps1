# Tests for tools/dev/patch-owner.ps1 (row dev-speed-2) on a fake repo, fake build, fake kit and fake home. No game, no build.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\dev\tests\patch_owner_test.ps1
# Exits 1 when a check fails.
$ErrorActionPreference = 'Stop'
$script = Join-Path (Split-Path -Parent $PSScriptRoot) 'patch-owner.ps1'
$failed = 0
function Check([bool]$Ok, [string]$What) { if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ } }
function HashOf([string]$p) { if (Test-Path -LiteralPath $p) { (Get-FileHash -Algorithm SHA256 -LiteralPath $p).Hash.ToLowerInvariant() } else { '' } }
function Txt([string]$p) { if (Test-Path -LiteralPath $p) { (Get-Content -Raw -LiteralPath $p).Trim() } else { '' } }

$root = Join-Path $env:TEMP "patch-owner-test-$PID"
if (Test-Path $root) { Remove-Item -Recurse -Force $root }
$repo = Join-Path $root 'repo'; $build = Join-Path $root 'build'; $kitRoot = Join-Path $root 'kit'; $bak = Join-Path $root 'bak'
$fakes = Join-Path $root 'fakes'
New-Item -ItemType Directory -Force -Path $repo, $build, $bak, $fakes | Out-Null
$ping = $null
try {
    # --- fake repo: c1 (in the game), c2 module fix, c3 game patch, c4 another module fix ---
    function Gx { & git.exe -C $repo @args 2>&1 | Out-Null; if ($LASTEXITCODE) { throw "git $args failed" } }
    Gx init -q; Gx config user.email 't@example.invalid'; Gx config user.name 't'; Gx config commit.gpgsign false
    New-Item -ItemType Directory -Force -Path (Join-Path $repo 'hookshot\src'), (Join-Path $repo 'hookshot\patches-v4') | Out-Null
    Set-Content (Join-Path $repo 'hookshot\src\a.cpp') 'one'; Set-Content (Join-Path $repo 'hookshot\patches-v4\0001.patch') 'p1'; Set-Content (Join-Path $repo 'hookshot\PIN-v4') 'pin1'
    Gx add -A; Gx commit -q -m c1; $c1 = (& git -C $repo rev-parse HEAD).Trim()
    Set-Content (Join-Path $repo 'hookshot\src\a.cpp') 'two'; Gx commit -q -am c2; $c2 = (& git -C $repo rev-parse HEAD).Trim()
    Set-Content (Join-Path $repo 'hookshot\patches-v4\0001.patch') 'p2'; Gx commit -q -am c3; $c3 = (& git -C $repo rev-parse HEAD).Trim()
    Gx checkout -q --detach $c2
    Set-Content (Join-Path $repo 'hookshot\src\a.cpp') 'three'; Gx commit -q -am c4; $c4 = (& git -C $repo rev-parse HEAD).Trim()
    Gx checkout -q --detach $c1

    # --- fakes: dev-build (checkout + two outputs named by sha), log-line, gate ---
    $fakeBuild = Join-Path $fakes 'dev-build.ps1'
    Set-Content $fakeBuild @'
param([string]$Worktree, [string]$BuildDir, [string]$Ref, [string]$Targets, [string]$Linker, [switch]$Quiet)
if ($env:FAKE_BUILD_RC) { exit [int]$env:FAKE_BUILD_RC }
& git -C $Worktree checkout -q --detach $Ref 2>$null
New-Item -ItemType Directory -Force -Path (Join-Path $BuildDir 'hookshot'), (Join-Path $BuildDir 'server') | Out-Null
Set-Content (Join-Path $BuildDir 'hookshot\hookshot_coop.dll') "dll $Ref"
Set-Content (Join-Path $BuildDir 'server\coop_server.exe') "srv $Ref"
Add-Content $env:FAKE_BUILD_ARGS "$Targets $Linker"
exit 0
'@
    $fakeLog = Join-Path $fakes 'log-line.ps1'
    Set-Content $fakeLog 'param([string]$Name, [string]$Text) Add-Content $env:FAKE_LOG_FILE "$Name|$Text"'
    $fakeGate = Join-Path $fakes 'gate.ps1'
    Set-Content $fakeGate 'param([string]$Ref, [string]$Tier) Set-Content $env:FAKE_GATE_FILE "$Ref $Tier"'
    $env:FAKE_LOG_FILE = Join-Path $root 'coord-log.txt'; $env:FAKE_GATE_FILE = Join-Path $root 'gate.txt'; $env:FAKE_BUILD_ARGS = Join-Path $root 'build-args.txt'
    $env:FAKE_BUILD_RC = ''

    # --- fake kit + home (layout of coop-kit\rc-0140-play) ---
    $sq = Join-Path $kitRoot 'home\longshot-4.1.0\squadala'
    $kitFiles = Join-Path $kitRoot 'Squadala-v9.9.9-rc\Squadala files'
    New-Item -ItemType Directory -Force -Path $sq, (Join-Path $kitFiles 'hookshot'), (Join-Path $kitFiles 'server') | Out-Null
    $dDll = Join-Path $sq 'hookshot_coop.dll'; $kDll = Join-Path $kitFiles 'hookshot\hookshot_coop.dll'; $kSrv = Join-Path $kitFiles 'server\coop_server.exe'
    Set-Content $dDll 'old dll'; Set-Content $kDll 'old dll'; Set-Content $kSrv 'old srv'
    $pend = Join-Path $kitRoot 'home\longshot-4.1.0\builds\9286554bda110eeb\diagnostics\bug-reports\pending'
    New-Item -ItemType Directory -Force -Path $pend | Out-Null
    Set-Content (Join-Path $pend 'crash-20261210T075758Z.txt') 'crash'
    Set-Content (Join-Path $pend '..\shown.txt') 'kept'
    New-Item -ItemType Directory -Force -Path (Join-Path $kitRoot 'home\profile') | Out-Null
    Set-Content (Join-Path $kitRoot 'home\profile\squadala-run.log') ("[hos sead::MainThread] coop: build hookshot v0.13.6-731-g" + $c1.Substring(0, 9) + ", protocol 21")
    $state = Join-Path $kitRoot 'patch-owner.json'
    $oldHash = HashOf $dDll

    $common = @('-Worktree', $repo, '-BuildDir', $build, '-KitRoot', $kitRoot, '-BackupRoot', $bak, '-DevBuild', $fakeBuild, '-LogScript', $fakeLog, '-GateScript', $fakeGate, '-LogName', 'patch-owner-test')
    function Run([string[]]$extra) {
        $ErrorActionPreference = 'Continue'
        $out = & powershell -NoProfile -ExecutionPolicy Bypass -File $script @common @extra 2>&1 | Out-String
        $script:rc = $LASTEXITCODE
        return $out
    }

    # --- 1. -WhatIf: every check runs, nothing is built, copied, moved, logged or written ---
    $o = Run @('-Ref', $c2, '-WhatIf')
    Check ($rc -eq 0) "WhatIf exits 0 (rc $rc)"
    Check ($o -match 'base [0-9a-f]{9} from run log profile') 'WhatIf: base read from the run log build line'
    Check (([regex]::Matches($o, 'would copy')).Count -eq 3) 'WhatIf: names 3 copies (home dll, kit dll, kit server)'
    Check ($o -match 'would move pending report crash-20261210T075758Z.txt') 'WhatIf: names the pending report'
    Check ($o -match 'would run dev-build.ps1' -and -not (Test-Path $env:FAKE_BUILD_ARGS)) 'WhatIf: no build'
    Check ((HashOf $dDll) -eq $oldHash -and (HashOf $kDll) -eq $oldHash -and (Txt $kSrv) -eq 'old srv') 'WhatIf: installed files unchanged'
    Check ((Test-Path (Join-Path $pend 'crash-20261210T075758Z.txt')) -and -not (Test-Path $env:FAKE_LOG_FILE) -and -not (Test-Path $state)) 'WhatIf: report stays, no log line, no receipt'
    Check (@(Get-ChildItem $bak).Count -eq 0) 'WhatIf: no backup folder'
    Check ((& git -C $repo rev-parse HEAD).Trim() -eq $c1) 'WhatIf: worktree not moved'

    # --- 2. real patch: c1 -> c2 ---
    $o = Run @('-Ref', $c2)
    Check ($rc -eq 0) "patch exits 0 (rc $rc)"
    Check ((Txt $env:FAKE_BUILD_ARGS) -eq 'hookshot_coop,coop_server link') 'builds module + server only, with link.exe'
    $want = HashOf (Join-Path $build 'hookshot\hookshot_coop.dll')
    Check ((HashOf $dDll) -eq $want -and (HashOf $kDll) -eq $want -and (HashOf $kSrv) -eq (HashOf (Join-Path $build 'server\coop_server.exe'))) 'dll in home + kit, server in kit, hashes match the build'
    $bk = @(Get-ChildItem $bak -Directory)
    Check ($bk.Count -eq 1 -and $bk[0].Name -match '^backup-bin-\d{8}-\d{6}$') 'one backup-bin-<stamp> folder'
    Check (@(Get-ChildItem $bk[0].FullName -Recurse -File -Filter 'hookshot_coop.dll' | Where-Object { (Txt $_.FullName) -eq 'old dll' }).Count -eq 2 -and
           @(Get-ChildItem $bk[0].FullName -Recurse -File -Filter 'coop_server.exe' | Where-Object { (Txt $_.FullName) -eq 'old srv' }).Count -eq 1) 'old dll x2 + old server backed up'
    Check (-not (Test-Path (Join-Path $pend 'crash-20261210T075758Z.txt')) -and (Test-Path (Join-Path $bk[0].FullName 'bug-reports-pending\9286554bda110eeb\crash-20261210T075758Z.txt'))) 'pending report moved into the backup'
    Check ((Test-Path (Join-Path $pend '..\shown.txt'))) 'shown.txt left alone'
    $js = Get-Content -Raw $state | ConvertFrom-Json
    Check ($js.sha -eq $c2 -and $js.base -eq $c1 -and $js.dll -eq $want) 'receipt patch-owner.json: sha, base, dll hash'
    $logLines = @(Get-Content $env:FAKE_LOG_FILE)
    Check ($logLines.Count -eq 1 -and $logLines[0] -match ('^patch-owner-test\|owner game patched ' + $c2.Substring(0, 9) + ' dll ' + $want.Substring(0, 8) + ' server [0-9a-f]{8} \(base ' + $c1.Substring(0, 9) + ', 1 pending')) "ONE log line: $($logLines[0])"
    $t = 0; while (-not (Test-Path $env:FAKE_GATE_FILE) -and $t -lt 40) { Start-Sleep -Milliseconds 250; $t++ }
    Check ((Txt $env:FAKE_GATE_FILE) -eq "$c2 fix") 'gate started in the background on the same sha (fix tier)'

    # --- 3. PATCH TRAIN: c2 -> c3 touches hookshot/patches-v4 ---
    Remove-Item $env:FAKE_BUILD_ARGS -Force
    $o = Run @('-Ref', $c3)
    Check ($rc -eq 2 -and $o -match 'PATCH TRAIN' -and $o -match 'hookshot/patches-v4/0001.patch') "patch change refused, exit 2 (rc $rc)"
    Check (-not (Test-Path $env:FAKE_BUILD_ARGS) -and (HashOf $dDll) -eq $want) 'refused: no build, dll unchanged'
    $o = Run @('-Ref', $c4, '-Base', $c3)
    Check ($rc -eq 2) "c3 -> c4 reverts the patch file: still the train (rc $rc)"
    # PIN change
    Gx checkout -q --detach $c2; Set-Content (Join-Path $repo 'hookshot\PIN-v4') 'pin2'; Gx commit -q -am pin; $cp = (& git -C $repo rev-parse HEAD).Trim(); Gx checkout -q --detach $c2
    $o = Run @('-Ref', $cp)
    Check ($rc -eq 2 -and $o -match 'hookshot/PIN-v4') "PIN-v4 change refused (rc $rc)"

    # --- 4. a running program from the owner's kit: refused; -CloseGames closes it ---
    $fakeGame = Join-Path $kitRoot 'home\longshot-4.1.0\Longshot.exe'
    Copy-Item (Join-Path $env:SystemRoot 'System32\PING.EXE') $fakeGame
    $ping = Start-Process -FilePath $fakeGame -ArgumentList '-n', '300', '127.0.0.1' -WindowStyle Hidden -PassThru
    Start-Sleep -Milliseconds 500
    $o = Run @('-Ref', $c4)
    Check ($rc -eq 3 -and $o -match "Longshot.exe $($ping.Id)") "running game refused, exit 3 (rc $rc)"
    Check ((HashOf $dDll) -eq $want) 'refused: dll unchanged'
    $o = Run @('-Ref', $c4, '-CloseGames', '-CloseWaitSec', '1')
    Check ($rc -eq 0 -and $o -match 'closed Longshot.exe') "-CloseGames closes it and patches (rc $rc)"
    Check ($ping.HasExited -or -not (Get-Process -Id $ping.Id -ErrorAction SilentlyContinue)) 'the fake game is gone'
    Check ((Txt $dDll) -eq "dll $c4" -and (Get-Content -Raw $state | ConvertFrom-Json).sha -eq $c4) 'c4 installed, receipt moved to c4'
    Check (@(Get-Content $env:FAKE_LOG_FILE).Count -eq 2) 'second patch: one more log line'

    # --- 5. build failure: nothing installed ---
    $env:FAKE_BUILD_RC = '3'
    Gx checkout -q --detach $c4; Set-Content (Join-Path $repo 'hookshot\src\a.cpp') 'five'; Gx commit -q -am c5; $c5 = (& git -C $repo rev-parse HEAD).Trim(); Gx checkout -q --detach $c4
    $o = Run @('-Ref', $c5)
    Check ($rc -eq 4 -and (Txt $dDll) -eq "dll $c4" -and (Get-Content -Raw $state | ConvertFrom-Json).sha -eq $c4) "build failure: exit 4, nothing installed (rc $rc)"
    $env:FAKE_BUILD_RC = ''

    # --- 6. bad input ---
    $o = Run @('-Ref', 'no-such-ref')
    Check ($rc -eq 1 -and $o -match 'unknown ref') "unknown ref: exit 1 (rc $rc)"
    Remove-Item $state -Force; Set-Content (Join-Path $kitRoot 'home\profile\squadala-run.log') 'no build line'
    $o = Run @('-Ref', $c4)
    Check ($rc -eq 1 -and $o -match 'no base') "no base anywhere: exit 1 (rc $rc)"
    $o = Run @('-Ref', $c4, '-Base', $c2, '-WhatIf')
    Check ($rc -eq 0 -and $o -match 'from -Base') "-Base given: used (rc $rc)"
    $ErrorActionPreference = 'Continue'
    $o = & powershell -NoProfile -ExecutionPolicy Bypass -File $script -Ref $c4 -Base $c2 -Worktree $repo -KitRoot (Join-Path $root 'nokit') -WhatIf 2>&1 | Out-String
    Check ($LASTEXITCODE -eq 6 -and $o -match 'no owner kit') "missing kit: exit 6 (rc $LASTEXITCODE)"
} finally {
    if ($ping -and -not $ping.HasExited) { Stop-Process -Id $ping.Id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Milliseconds 300
    Remove-Item -Recurse -Force $root -ErrorAction SilentlyContinue
}
if ($failed) { Write-Host "$failed check(s) failed"; exit 1 }
Write-Host 'all checks passed'
