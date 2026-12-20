# tools/dev/patch-owner.ps1: put a module fix in the owner's game in seconds (design-dev-speed 3.2 item 1, row dev-speed-2).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\dev\patch-owner.ps1 -Ref <sha|branch> [-CloseGames] [-Open] [-WhatIf]
# 1. Resolves -Ref in the standing worktree (wt-dev) and checks the diff from the sha now in the owner's game (-Base, else the
#    last <kit root>\patch-owner.json, else the 'coop: build hookshot ...-g<sha>' line of the game's run log). A diff that
#    touches hookshot/patches*, hookshot/PIN* or tools/puppet_pack needs a game/pack rebuild (PATCH TRAIN): refused, exit 2.
# 2. Refuses while any program under the owner's home or kit folder runs (exit 3), unless -CloseGames (CloseMainWindow,
#    then Stop-Process after -CloseWaitSec, only processes whose exe lies under those two folders).
# 3. tools/dev/dev-build.ps1 -Ref <sha> -Targets hookshot_coop,coop_server -Linker link in wt-dev/build-dev (module + server,
#    no tests; link.exe as in kits and CI, never dev-build's local lld-link).
# 4. Backs up the installed files to scratch-ogs\backup-bin-<stamp>, copies hookshot_coop.dll to home\<longshot>\squadala and
#    the kit's "Squadala files\hookshot", coop_server.exe to "Squadala files\server", checks every SHA-256, moves
#    diagnostics\bug-reports\pending reports aside (a pending report blocks the kit start), writes <kit root>\patch-owner.json.
# 5. ONE COORD-LOG line (tools/log-line.ps1), then tools/dev/gate.ps1 -Ref <sha> -Tier fix in the background when it exists.
# 6. -Open (only when the owner asked for games): starts the kit's local co-op pair and logs the seconds to the title screen.
# -WhatIf: reads and checks everything, builds/copies/moves/logs nothing, prints what it would do.
# Exit: 0 ok, 1 usage/ref/base, 2 patch train, 3 games running, 4 build failed, 5 copy/hash failed, 6 kit layout missing.
[CmdletBinding(SupportsShouldProcess = $true)]
param(
    [Parameter(Mandatory = $true)][string]$Ref,
    [string]$Base = '',
    [string]$KitRoot = '',
    [string]$GameHome = '',
    [string]$KitDir = '',
    [string]$LongshotDir = 'longshot-4.1.0',
    [string]$Worktree = '',
    [string]$BuildDir = '',
    [string]$BackupRoot = '',
    [switch]$CloseGames,
    [int]$CloseWaitSec = 40,
    [switch]$Open,
    [int]$TitleWaitSec = 180,
    [switch]$NoGate,
    [string]$LogName = 'patch-owner',
    [string]$DevBuild = '',
    [string]$LogScript = '',
    [string]$GateScript = ''
)
$ErrorActionPreference = 'Continue'   # native tools write to stderr (PS 5.1 turns that into errors under Stop); writes use -ErrorAction Stop
$dry = [bool]$WhatIfPreference
$WhatIfPreference = $false          # every write below is guarded by $dry
$sw = [Diagnostics.Stopwatch]::StartNew()
$repoTop = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$Root = Split-Path -Parent $repoTop                              # ...\OOT REMAKE
function Full([string]$p) { [IO.Path]::GetFullPath($p) }
if (-not $KitRoot) { $KitRoot = Join-Path $Root 'coop-kit\rc-0140-play' }
$KitRoot = Full $KitRoot
if (-not $GameHome) { $GameHome = Join-Path $KitRoot 'home' }
$GameHome = Full $GameHome
if (-not $KitDir) {
    $KitDir = @(Get-ChildItem -LiteralPath $KitRoot -Directory -ErrorAction SilentlyContinue |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'Squadala files') } | Sort-Object LastWriteTime -Descending | ForEach-Object { $_.FullName })[0]
}
if (-not $Worktree) { $Worktree = Join-Path $Root 'wt-dev' }
$Worktree = Full $Worktree
if (-not $BuildDir) { $BuildDir = Join-Path $Root ('build-' + ((Split-Path -Leaf $Worktree) -replace '^wt-', '')) }
$BuildDir = Full $BuildDir
if (-not $BackupRoot) { $BackupRoot = Join-Path $Root 'scratch-ogs' }
if (-not $DevBuild) { $DevBuild = Join-Path $PSScriptRoot 'dev-build.ps1' }
if (-not $LogScript) { $LogScript = Join-Path $Root 'coord-multiplayer\tools\log-line.ps1' }
if (-not $GateScript) { $GateScript = Join-Path $Worktree 'tools\dev\gate.ps1' }
$statePath = Join-Path $KitRoot 'patch-owner.json'
$tag = if ($dry) { 'patch-owner (WhatIf)' } else { 'patch-owner' }
function Say([string]$t) { Write-Host "$($tag): $t" }
function Quit([int]$code, [string]$t) { Write-Host "$($tag): $t"; exit $code }
function Hash([string]$p) { if ($p -and (Test-Path -LiteralPath $p)) { (Get-FileHash -Algorithm SHA256 -LiteralPath $p).Hash.ToLowerInvariant() } else { '' } }
function GitW { $o = & git.exe -C $Worktree @args 2>$null; if ($LASTEXITCODE) { return $null }; return $o }

# ---------- the kit layout (refuse before anything changes) ----------
$sqDir = Join-Path $GameHome "$LongshotDir\squadala"
if (-not $KitDir -or -not (Test-Path -LiteralPath $sqDir)) { Quit 6 "no owner kit at $KitRoot (need home\$LongshotDir\squadala and a folder with 'Squadala files')" }
$sqFiles = Join-Path $KitDir 'Squadala files'
$dests = @(
    @{ Src = 'hookshot\hookshot_coop.dll'; Dst = (Join-Path $sqDir 'hookshot_coop.dll') },
    @{ Src = 'hookshot\hookshot_coop.dll'; Dst = (Join-Path $sqFiles 'hookshot\hookshot_coop.dll') },
    @{ Src = 'server\coop_server.exe';     Dst = (Join-Path $sqFiles 'server\coop_server.exe') }
)
foreach ($d in $dests) { if (-not (Test-Path -LiteralPath (Split-Path -Parent $d.Dst))) { Quit 6 "kit folder missing: $(Split-Path -Parent $d.Dst)" } }

# ---------- ref + base + PATCH TRAIN ----------
if (-not (Test-Path -LiteralPath (Join-Path $Worktree '.git'))) { Quit 1 "$Worktree is not a worktree (make it with tools\dev\dev-build.ps1 -Ref <ref>)" }
if (-not $dry) { & git.exe -C $Worktree fetch -q origin 2>$null }
$sha = GitW rev-parse --verify --quiet "$Ref^{commit}"
if (-not $sha) { Quit 1 "unknown ref $Ref" }
$sha = "$sha".Trim(); $short = $sha.Substring(0, 9)
$baseFrom = '-Base'
if (-not $Base -and (Test-Path -LiteralPath $statePath)) { try { $Base = (Get-Content -Raw -LiteralPath $statePath | ConvertFrom-Json).sha; $baseFrom = 'patch-owner.json' } catch { $Base = '' } }
if (-not $Base) {
    $logs = @(Get-ChildItem -LiteralPath $GameHome -Directory -ErrorAction SilentlyContinue | ForEach-Object { Join-Path $_.FullName 'squadala-run.log' } |
        Where-Object { Test-Path -LiteralPath $_ } | ForEach-Object { Get-Item -LiteralPath $_ } | Sort-Object LastWriteTime -Descending)
    foreach ($log in $logs) {
        $m = Select-String -LiteralPath $log.FullName -Pattern 'coop: build hookshot v\S*-g([0-9a-f]{7,40})\b' | Select-Object -First 1
        if ($m) { $Base = $m.Matches[0].Groups[1].Value; $baseFrom = "run log $($log.Directory.Name)"; break }
    }
}
if (-not $Base) { Quit 1 "no base: give -Base <sha now in the owner's game> (no patch-owner.json, no build line in a run log)" }
$baseSha = GitW rev-parse --verify --quiet "$Base^{commit}"
if (-not $baseSha) { Quit 1 "base $Base ($baseFrom) is not in the repo; give -Base" }
$baseSha = "$baseSha".Trim()
# git.exe direct: a PowerShell function eats the '--' that ends the revisions
$train = @(& git.exe -C $Worktree diff --name-only $baseSha $sha -- ':(glob)hookshot/patches*/**' ':(glob)hookshot/PIN*' 'tools/puppet_pack' 2>$null | Where-Object { $_ })
if ($LASTEXITCODE) { Quit 1 "git diff $($baseSha.Substring(0,9))..$short failed" }
if ($train.Count) {
    Quit 2 ("$($baseSha.Substring(0,9))..$short changes the game or pack ($($train.Count) files, first $($train[0])): PATCH TRAIN, needs the Squadala builder + a Longshot/pack rebuild, not patch-owner")
}
Say "ref $Ref = $short, base $($baseSha.Substring(0,9)) from $baseFrom, module-only diff"

# ---------- running games (own folders only) ----------
function Get-OwnProcs {   # callers wrap it in @(): one CimInstance has no .Count
    $roots = @($GameHome, $KitDir) | ForEach-Object { (Full $_).TrimEnd('\') + '\' }
    @(Get-CimInstance Win32_Process -ErrorAction SilentlyContinue | Where-Object {
        $p = $_.ExecutablePath; $p -and @($roots | Where-Object { $p.StartsWith($_, [StringComparison]::OrdinalIgnoreCase) }).Count })
}
$procs = @(Get-OwnProcs)
if ($procs.Count) {
    $names = ($procs | ForEach-Object { "$($_.Name) $($_.ProcessId)" }) -join ', '
    if (-not $CloseGames) { Quit 3 "games running from the owner's kit ($names): close them or give -CloseGames" }
    if ($dry) { Say "would close $names" }
    else {
        foreach ($p in $procs) { try { [void](Get-Process -Id $p.ProcessId -ErrorAction Stop).CloseMainWindow() } catch {} }
        $until = (Get-Date).AddSeconds($CloseWaitSec)
        while (@(Get-OwnProcs).Count -and (Get-Date) -lt $until) { Start-Sleep -Milliseconds 500 }
        $left = @(Get-OwnProcs)
        foreach ($p in $left) { Stop-Process -Id $p.ProcessId -Force -ErrorAction SilentlyContinue }
        Start-Sleep -Milliseconds 500
        if (@(Get-OwnProcs).Count) { Quit 3 "could not close $names" }
        Say ("closed $names" + $(if ($left.Count) { " ($($left.Count) stopped after $CloseWaitSec s)" } else { '' }))
    }
}

# ---------- build module + server in the standing build folder ----------
$buildS = 0
if ($dry) { Say "would run dev-build.ps1 -Worktree $Worktree -BuildDir $BuildDir -Ref $short -Targets hookshot_coop,coop_server" }
else {
    $t0 = $sw.Elapsed.TotalSeconds
    & powershell -NoProfile -ExecutionPolicy Bypass -File $DevBuild -Worktree $Worktree -BuildDir $BuildDir -Ref $sha -Targets 'hookshot_coop,coop_server' -Linker link -Quiet | Write-Host
    $rc = $LASTEXITCODE
    $buildS = $sw.Elapsed.TotalSeconds - $t0
    if ($rc) { Quit 4 "dev-build.ps1 failed (exit $rc); nothing installed" }
    $head = "$(GitW rev-parse HEAD)".Trim()
    if ($head -ne $sha) { Quit 4 "worktree is at $head after the build, not $sha; nothing installed" }
}

# ---------- back up, copy, check ----------
$stamp = (Get-Date).ToUniversalTime().ToString('yyyyMMdd-HHmmss')
$backup = Join-Path $BackupRoot "backup-bin-$stamp"
$want = @{}
foreach ($d in $dests) {
    $src = Join-Path $BuildDir $d.Src
    if (-not $dry -and -not (Test-Path -LiteralPath $src)) { Quit 5 "build output missing: $src" }
    $want[$d.Src] = Hash $src
}
$i = 0
foreach ($d in $dests) {
    $i++
    $old = Hash $d.Dst
    if ($dry) { Say "would copy $($d.Src) -> $($d.Dst) (now $(if ($old) { $old.Substring(0,8) } else { 'absent' }))"; continue }
    if ($old) {
        $bdir = Join-Path $backup "$i-$(Split-Path -Leaf (Split-Path -Parent $d.Dst))"
        New-Item -ItemType Directory -Force -Path $bdir | Out-Null
        Copy-Item -LiteralPath $d.Dst -Destination $bdir -Force -ErrorAction Stop
    }
    try { Copy-Item -LiteralPath (Join-Path $BuildDir $d.Src) -Destination $d.Dst -Force -ErrorAction Stop }
    catch { Quit 5 "copy to $($d.Dst) failed: $($_.Exception.Message) (old files in $backup)" }
    $now = Hash $d.Dst
    if ($now -ne $want[$d.Src]) { Quit 5 "hash check failed for $($d.Dst): $now, want $($want[$d.Src]) (old files in $backup)" }
}

# ---------- pending bug reports (Longshot then shows only them and never starts the game) ----------
$pending = @()
$buildsDir = Join-Path $GameHome "$LongshotDir\builds"
foreach ($b in @(Get-ChildItem -LiteralPath $buildsDir -Directory -ErrorAction SilentlyContinue)) {
    foreach ($rel in @('diagnostics\bug-reports\pending', 'bug-reports\pending')) {
        foreach ($f in @(Get-ChildItem -LiteralPath (Join-Path $b.FullName $rel) -File -ErrorAction SilentlyContinue)) {
            $pending += $f
            if ($dry) { Say "would move pending report $($f.Name) ($($b.Name)) aside"; continue }
            $pd = Join-Path $backup "bug-reports-pending\$($b.Name)"
            New-Item -ItemType Directory -Force -Path $pd | Out-Null
            Move-Item -LiteralPath $f.FullName -Destination $pd -Force -ErrorAction Stop
        }
    }
}

# ---------- receipt + the one COORD-LOG line ----------
$dll8 = if ($want['hookshot\hookshot_coop.dll']) { $want['hookshot\hookshot_coop.dll'].Substring(0, 8) } else { 'unbuilt' }
$srv8 = if ($want['server\coop_server.exe']) { $want['server\coop_server.exe'].Substring(0, 8) } else { 'unbuilt' }
$line = ("owner game patched {0} dll {1} server {2} (base {3}, {4} pending report(s) moved, build {5:N1}s, total {6:N1}s, backup {7})" -f
    $short, $dll8, $srv8, $baseSha.Substring(0, 9), $pending.Count, $buildS, $sw.Elapsed.TotalSeconds, (Split-Path -Leaf $backup))
if ($dry) { Say "would log (dll/server hashes = build-dev outputs before the build): $line"; Say "would write $statePath" }
else {
    [ordered]@{ sha = $sha; ref = $Ref; base = $baseSha; dll = $want['hookshot\hookshot_coop.dll']; server = $want['server\coop_server.exe']
        utc = (Get-Date).ToUniversalTime().ToString('o'); backup = $backup; files = @($dests | ForEach-Object { $_.Dst }) } |
        ConvertTo-Json | Set-Content -Encoding utf8 -LiteralPath $statePath
    & powershell -NoProfile -ExecutionPolicy Bypass -File $LogScript -Name $LogName -Text $line | Out-Null
    Say $line
}

# ---------- the gate in the background (the owner does not wait for it) ----------
if ($NoGate) { }
elseif (-not (Test-Path -LiteralPath $GateScript)) { Say "no gate yet ($GateScript, row dev-speed-4): skipped" }
elseif ($dry) { Say "would start $GateScript -Ref $short -Tier fix in the background" }
else {
    $gp = Start-Process -FilePath powershell -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', ('"' + $GateScript + '"'), '-Ref', $sha, '-Tier', 'fix') -WindowStyle Hidden -PassThru
    Say "gate started in the background (pid $($gp.Id))"
}

# ---------- -Open: the owner's pair, visible, + seconds to the title screen ----------
if ($Open) {
    $bat = Join-Path $KitDir 'Start Squadala Local Co-op.bat'
    if (-not (Test-Path -LiteralPath $bat)) { Quit 6 "no $bat" }
    if ($dry) { Say "would start '$bat' 2 with SQUADALA_HOME=$GameHome and wait for the title line"; exit 0 }
    $env:SQUADALA_HOME = $GameHome; $env:OOT_COOP_LOCAL_PLAYERS = '2'
    $runLog = Join-Path $GameHome 'profile\squadala-run.log'
    $t0 = Get-Date
    Start-Process -FilePath cmd.exe -ArgumentList ('/c ""' + $bat + '" 2"') -WorkingDirectory $KitDir | Out-Null
    $title = $null
    while (-not $title -and ((Get-Date) - $t0).TotalSeconds -lt $TitleWaitSec) {
        Start-Sleep -Milliseconds 500
        if ((Test-Path -LiteralPath $runLog) -and (Get-Item -LiteralPath $runLog).LastWriteTime -ge $t0) {
            if (Select-String -LiteralPath $runLog -Pattern 'coop: title menu: the title screen' -Quiet) { $title = ((Get-Date) - $t0).TotalSeconds }
        }
    }
    $msg = if ($title) { "owner games started {0}; title screen after {1:N1}s (run log)" -f $short, $title } else { "owner games started $short; no title line in $TitleWaitSec s" }
    & powershell -NoProfile -ExecutionPolicy Bypass -File $LogScript -Name $LogName -Text $msg | Out-Null
    Say $msg
}
exit 0
