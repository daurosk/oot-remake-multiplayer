# tools/dev/gate.ps1: the local gate (design-dev-speed 3.2 item 2, row dev-speed-4). Runs what CI runs, on this PC,
# and writes a RECEIPT only when every step passed: <OOT REMAKE>\gate\<code-tree-hash>.json.
#
# The code tree hash (tools/dev/code_tree.py) leaves out doc-only files, so a docs or notes commit on top of a gated
# commit has the same hash and the same receipt: it needs no new gate (-Force runs it anyway).
#
# Tiers
#   fix      incremental build of every target + ctest -j 8 (-TestJobs; tools/dev/dev-build.ps1 -Test, shared sccache);
#            python tests for the changed paths (tools/dev/pytools.py --changed <base> when it exists, else build.yml's
#            python-tools steps whose tools area changed; ALL of them when anything outside tools/ changed or the diff
#            is unknown); check_content on the changed files; brace-scan --grown when a C/C++ file changed; YAML load of
#            each changed workflow.
#   release  fix tier with EVERY python test, check_content on the whole tree, every workflow loaded, + build.yml's
#            windows-kit steps (the kit tests) + g++-13 -Wall -Wextra -Wpedantic -Werror syntax pass in WSL of the
#            changed .cpp files (the linux -Werror class of miss, rule B #209).
#   Changed = diff from the merge-base with the newest of origin/dev|main|integrate-*|release-* (-Base to name one).
#
# Examples
#   tools\dev\gate.ps1 -Ref origin/integrate-0141                    # move wt-dev there, fix tier in build-dev
#   tools\dev\gate.ps1 -Worktree ..\wt-fix-x                         # a fixer's worktree at its HEAD (must be clean)
#   tools\dev\gate.ps1 -Ref <sha> -Tier release -LogName integrator  # release tier, one COORD-LOG line at the end
# Prints one line at the end: GATE <tier> <sha> tree=<hash12> PASS|FAIL <steps> total=<s>s receipt=<file>|-
# Machine-wide cap (tools/dev/gate-slot.ps1): at most -MaxGates (8) gates run at once (others wait for a slot); a heavy
# step (build+ctest, python, kit) starts only while free commit >= -MinFreeGB (20) and reruns after a memory wait when
# it died of WinError 1455; pytest gets at most -XdistMax (8) xdist workers. Every wait is a 'gate: ...' line.
# Exit: 0 pass (or a receipt already there), 1 usage/worktree, 2 a step failed, 5 another gate runs on this worktree.
param(
    [string]$Ref = '',
    [ValidateSet('fix', 'release')][string]$Tier = 'fix',
    [string]$Worktree = '',
    [string]$BuildDir = '',
    [string]$Base = 'auto',
    [int]$Jobs = 0,
    [int]$TestJobs = 0,
    [switch]$Force,
    [switch]$NoBuild,          # skip build + ctest (only for trying the gate itself; such a run writes NO receipt)
    [string]$LogName = '',
    [string]$ReceiptDir = '',
    # machine-wide cap (tooling-gate-global-cap-0143; tools\dev\gate-slot.ps1): gates WAIT, they never fail for memory
    [int]$MaxGates = 0,        # gates at once on this machine (default $env:SQUADALA_GATE_MAX or 8; at most 8)
    [double]$MinFreeGB = -1,   # a heavy step starts only while free commit >= this (default $env:SQUADALA_GATE_MIN_FREE_GB or 20)
    [int]$XdistMax = 0,        # pytest xdist workers per pytest process (default $env:SQUADALA_XDIST_MAX or 8; was CPU/2 = 16)
    [string]$SlotDir = '',     # shared slot/lock dir (default <OOT REMAKE>\gate-slots)
    [switch]$NoCap             # no slot, no memory wait (trying the gate itself only)
)
$ErrorActionPreference = 'Continue'
$sw = [Diagnostics.Stopwatch]::StartNew()
$repoTop = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$Root = Split-Path -Parent $repoTop
$py = Join-Path $Root 'tools-venv\Scripts\python.exe'
$coord = Join-Path $Root 'coord-multiplayer'
if (-not $Worktree) { $Worktree = Join-Path $Root 'wt-dev' }
$Worktree = [IO.Path]::GetFullPath($Worktree)
$wtName = Split-Path -Leaf $Worktree
if (-not $BuildDir) { $BuildDir = Join-Path $Root ('build-' + ($wtName -replace '^wt-', '')) }
$BuildDir = [IO.Path]::GetFullPath($BuildDir)
if (-not $ReceiptDir) { $ReceiptDir = Join-Path $Root 'gate' }
if ($Jobs -le 0) { $Jobs = [Environment]::ProcessorCount }
if ($TestJobs -le 0) { $TestJobs = [Math]::Min(8, $Jobs) }
if ($MaxGates -le 0) { $MaxGates = if ($env:SQUADALA_GATE_MAX) { [int]$env:SQUADALA_GATE_MAX } else { 8 } }
$MaxGates = [Math]::Max(1, [Math]::Min(8, $MaxGates))
if ($MinFreeGB -lt 0) { $MinFreeGB = if ($env:SQUADALA_GATE_MIN_FREE_GB) { [double]$env:SQUADALA_GATE_MIN_FREE_GB } else { 20 } }
if ($XdistMax -le 0) { $XdistMax = if ($env:SQUADALA_XDIST_MAX) { [int]$env:SQUADALA_XDIST_MAX } else { 8 } }
if (-not $SlotDir) { $SlotDir = Join-Path $Root 'gate-slots' }
$memRetries = 3
. (Join-Path $PSScriptRoot 'gate-slot.ps1')
# every pytest this gate starts (pytools.py steps, '-n auto' steps of code_tree.py pysteps/kit) gets at most $XdistMax workers
$env:SQUADALA_XDIST_MAX = "$XdistMax"; $env:PYTEST_XDIST_AUTO_NUM_WORKERS = "$XdistMax"
# No Windows hard-error boxes (they take focus from the owner's game): ctest and every test exe inherit this process's
# error mode, so an exe that cannot start (0xc0000142, a missing DLL) or crashes just returns its exit code.
# 0x8003 = SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX
$k32 = Add-Type -Name ErrMode -Namespace Coop -PassThru -MemberDefinition '[DllImport("kernel32.dll")] public static extern uint SetErrorMode(uint mode);'
$prevMode = $k32::SetErrorMode(0x8003)
[void]$k32::SetErrorMode($prevMode -bor 0x8003)
if (-not (Test-Path $py)) { Write-Host "gate: no python at $py"; exit 1 }
if (-not (Test-Path -LiteralPath (Join-Path $Worktree '.git'))) { Write-Host "gate: $Worktree is not a worktree (tools\dev\dev-build.ps1 -Ref <ref> makes wt-dev)"; exit 1 }
function Say($t) { Write-Host $t }

# ---------- what is gated: the sha, its code tree, the changed files ----------
if ($Ref) {
    & git -C $Worktree fetch -q origin 2>$null
    $sha = (& git -C $Worktree rev-parse --verify "$Ref^{commit}" 2>$null)
    if (-not $sha) { Say "gate: $Ref is no commit"; exit 1 }
} else {
    $dirty = & git -C $Worktree status --porcelain --untracked-files=no
    if ($dirty) { Say "gate: $Worktree has uncommitted changes; a receipt is for a commit (commit first or give -Ref)"; exit 1 }
    $sha = (& git -C $Worktree rev-parse HEAD)
}
$sha = "$sha".Trim(); $short = $sha.Substring(0, 9)
$ctPy = Join-Path $PSScriptRoot 'code_tree.py'     # this checkout's tool: the same hash rules whatever commit is gated
$infoJson = (& $py -B $ctPy --repo $Worktree info --rev $sha --base $Base) -join ''
if ($LASTEXITCODE) { Say "gate: code_tree.py info failed for $sha"; exit 1 }
$info = $infoJson | ConvertFrom-Json
$tree = $info.code_tree; $tree12 = $tree.Substring(0, 12)
$changed = if ($null -eq $info.changed) { $null } else { @($info.changed) }
$known = ($null -ne $changed) -and ($changed.Count -gt 0)     # empty or unknown diff = everything runs
Say ("gate: {0} tier, {1}, code tree {2}, base {3} ({4})" -f $Tier, $short, $tree12, $info.base, $(if ($known) { "$($changed.Count) changed files" } else { 'diff empty or unknown: all checks' }))

New-Item -ItemType Directory -Force $ReceiptDir | Out-Null
if (-not $Force) {
    $have = (& $py -B $ctPy receipt --tree $tree --tier $Tier --dir $ReceiptDir) -join ''
    if ($LASTEXITCODE -eq 0) {
        Say ("GATE {0} {1} tree={2} PASS (receipt already there) total={3:N1}s receipt={4}" -f $Tier, $short, $tree12, $sw.Elapsed.TotalSeconds, (Split-Path -Leaf $have))
        exit 0
    }
}

# ---------- one gate per worktree at a time ----------
$lockPath = Join-Path $Root ("gate-" + ($wtName -replace '[^A-Za-z0-9_.-]', '_') + '.lock')
$lock = $null
try { $lock = [IO.File]::Open($lockPath, 'OpenOrCreate', 'ReadWrite', 'None') } catch { Say "gate: another gate runs on $wtName ($lockPath)"; exit 5 }
# ---------- machine-wide gate slot (waits; never fails) ----------
$slot = $null
if ($NoCap) { Say 'gate: -NoCap: no gate slot, no memory wait' }
else { $slot = Enter-GateSlot -Dir $SlotDir -Max $MaxGates -Who "$wtName $short $Tier" }
$steps = New-Object System.Collections.ArrayList
$work = Join-Path $ReceiptDir ("run-$short-$Tier")
New-Item -ItemType Directory -Force $work | Out-Null
$listFile = Join-Path $work 'changed.txt'
if ($known) { [IO.File]::WriteAllLines($listFile, [string[]]$changed) }

function Step([string]$name, [string]$cmd, [scriptblock]$body, [switch]$Heavy) {
    # $body runs the step; its exit code is $LASTEXITCODE; its output goes to <work>\<name>.log
    # A -Heavy step waits for free commit first, and runs again (after a memory wait) when it failed for the paging file.
    $t0 = $sw.Elapsed.TotalSeconds
    $log = Join-Path $work ($name + '.log')
    for ($try = 1; ; $try++) {
        if ($Heavy -and -not $NoCap) { [void](Wait-GateMemory -Dir $SlotDir -MinFreeGB $MinFreeGB -Step $name -Slot $slot) }
        $global:LASTEXITCODE = 0
        try { $out = & $body; $rc = $global:LASTEXITCODE; $out | Out-File -Encoding utf8 $log } catch { $rc = 99; "$_" | Out-File -Encoding utf8 $log }
        if ($null -eq $rc) { $rc = 0 }
        if ($rc -and $Heavy -and -not $NoCap -and $try -le $memRetries -and (Test-MemoryFailure $log)) {
            Copy-Item -LiteralPath $log (Join-Path $work ("$name.mem$try.log")) -Force -ErrorAction SilentlyContinue
            Say ("gate: {0} ran out of commit (paging file, WinError 1455 class); waits for memory and runs again ({1}/{2})" -f $name, $try, $memRetries)
            continue
        }
        break
    }
    $s = [math]::Round($sw.Elapsed.TotalSeconds - $t0, 1)
    $last = "$(Get-Content $log -Tail 1 -ErrorAction SilentlyContinue)".Trim()
    [void]$steps.Add([ordered]@{ name = $name; cmd = $cmd; exit = $rc; seconds = $s; last = $last })
    Say ("  {0} {1,-10} {2,7:N1} s  {3}" -f $(if ($rc) { 'FAIL' } else { 'ok  ' }), $name, $s, $last)
    if ($rc) { Get-Content $log -Tail 25 | ForEach-Object { Say "      $_" } }
}
function Skip([string]$name, [string]$why) {
    [void]$steps.Add([ordered]@{ name = $name; cmd = ''; exit = 0; seconds = 0; last = "skipped: $why" })
    Say ("  skip {0,-10}            {1}" -f $name, $why)
}

try {
    $w = New-Object IO.StreamWriter($lock); $w.Write("pid $PID $sha $Tier $(Get-Date -Format o)"); $w.Flush()
    $cpp = if ($known) { @($changed | Where-Object { $_ -match '\.(h|hpp|hh|cpp|cc|cxx|inc|ipp|c)$' }) } else { @() }
    $wf = if ($known) { @($changed | Where-Object { $_ -match '^\.github/workflows/.+\.ya?ml$' -and (Test-Path (Join-Path $Worktree $_)) }) } else { @() }

    # 1. build + ctest (dev-build.ps1 moves the worktree to the sha, takes the build lock, shared sccache)
    $db = Join-Path $PSScriptRoot 'dev-build.ps1'
    # a worktree already at the sha keeps its branch (a fixer's worktree is gated where it stands)
    $move = ((& git -C $Worktree rev-parse HEAD) -join '').Trim() -ne $sha
    if ($NoBuild) { Skip 'build-test' '-NoBuild (no receipt)'; if ($move) { & git -C $Worktree checkout -q --detach $sha } }
    else {
        $dba = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $db, '-Worktree', $Worktree, '-BuildDir', $BuildDir, '-Test', '-Jobs', $Jobs, '-TestJobs', $TestJobs)
        if ($move) { $dba += @('-Ref', $sha) }
        Step 'build-test' ("dev-build.ps1 -Test -Jobs $Jobs -TestJobs $TestJobs" + $(if ($move) { " -Ref $short" } else { '' })) { & powershell @dba 2>&1 } -Heavy
    }
    if (((& git -C $Worktree rev-parse HEAD) -join '').Trim() -ne $sha) { throw "worktree is not at $sha" }

    # 2. python tests
    $pyt = Join-Path $Worktree 'tools\dev\pytools.py'
    $pyJobs = [Math]::Min(8, [Math]::Max(4, [int]($Jobs / 2)))
    if (Test-Path $pyt) {
        $a = @('-B', $pyt, '--jobs', $pyJobs); if ($Tier -eq 'fix' -and $known) { $a += @('--changed', $info.merge_base) }
        Step 'python' ("pytools.py" + $(if ($a.Count -gt 4) { " --changed $($info.merge_base.Substring(0, 9))" } else { ' (all)' })) { & $py @a 2>&1 } -Heavy
    } else {
        $a = @('-B', $ctPy, '--repo', $Worktree, 'pysteps', '--run', '--jobs', $pyJobs, '--json', (Join-Path $work 'python.json'))
        if ($Tier -eq 'fix' -and $known) { $a += @('--changed', "@$listFile") }
        Step 'python' ("code_tree.py pysteps --run" + $(if ($Tier -eq 'fix' -and $known) { ' --changed <diff>' } else { ' (all)' })) { & $py @a 2>&1 } -Heavy
    }

    # 3. content check
    if ($Tier -eq 'fix' -and $known) {
        Step 'content' 'code_tree.py content <changed files>' { & $py -B $ctPy --repo $Worktree content "@$listFile" 2>&1 }
    } else {
        Step 'content' 'check_content.py (whole tree)' { & $py -B (Join-Path $Worktree 'tools\check_content.py') 2>&1 }
    }

    # 4. brace-scan: a struct that grew and a short aggregate init of it (gcc/clang -Werror, B #209/#219); only hits
    # the merge base does not already have fail the step
    $bs = Join-Path $coord 'tools\brace-scan.py'
    if (-not $known -or $cpp.Count -eq 0) { Skip 'brace-scan' 'no C/C++ file in a known diff' }
    elseif (-not (Test-Path $bs)) { Step 'brace-scan' $bs { "brace-scan.py not found at $bs"; $global:LASTEXITCODE = 1 } }
    else { Step 'brace-scan' "brace-scan.py --grown $($info.merge_base.Substring(0, 9)) --new-vs" { & $py -B $bs $Worktree --grown $info.merge_base --head $sha --new-vs $info.merge_base 2>&1 } }

    # 5. workflows load as YAML (B #220; tools-venv has no pyyaml)
    if ($Tier -eq 'release') { $wf = @(Get-ChildItem (Join-Path $Worktree '.github\workflows') -Filter *.yml | ForEach-Object { ".github/workflows/$($_.Name)" }) }
    if ($wf.Count -eq 0) { Skip 'yaml' 'no workflow in the diff' }
    else {
        Step 'yaml' ("yaml.safe_load " + ($wf -join ' ')) {
            $files = @($wf | ForEach-Object { Join-Path $Worktree $_ })
            & uv run -q --no-project --with pyyaml python -c "import sys,yaml; [yaml.safe_load(open(f, encoding='utf-8')) for f in sys.argv[1:]]; print('YAML OK', len(sys.argv) - 1)" @files 2>&1
        }
    }

    if ($Tier -eq 'release') {
        # 6. the kit tests (build.yml windows-kit steps)
        Step 'kit' 'code_tree.py pysteps --job windows-kit --run' {
            & $py -B $ctPy --repo $Worktree pysteps --job windows-kit --run --jobs 6 --json (Join-Path $work 'kit.json') 2>&1
        } -Heavy
        # 7. linux -Werror class: g++-13 syntax pass of the changed .cpp files in WSL
        $cpps = @($cpp | Where-Object { $_ -match '\.(cpp|cc|cxx)$' -and (Test-Path (Join-Path $Worktree $_)) })
        if ($cpps.Count -eq 0) { Skip 'gcc-syntax' 'no .cpp in a known diff' }
        elseif (-not (Test-Path (Join-Path $BuildDir 'build.ninja'))) { Skip 'gcc-syntax' 'no build dir' }
        else { Step 'gcc-syntax' "code_tree.py syntax ($($cpps.Count) files)" { & $py -B $ctPy --repo $Worktree syntax --build-dir $BuildDir @cpps 2>&1 } }
    }
} catch {
    [void]$steps.Add([ordered]@{ name = 'gate'; cmd = ''; exit = 98; seconds = 0; last = "$_" })
    Say "gate: $_"
} finally {
    if ($lock) { $lock.Dispose(); Remove-Item -LiteralPath $lockPath -Force -ErrorAction SilentlyContinue }
    if ($slot) { $slot.Dispose() }
}

# ---------- receipt: only when every step passed, the build ran and the worktree is still at the sha ----------
$failed = @($steps | Where-Object { $_.exit -ne 0 } | ForEach-Object { $_.name })
$headNow = ((& git -C $Worktree rev-parse HEAD) -join '').Trim()
if ($headNow -ne $sha) { $failed += 'moved'; Say "gate: $Worktree moved to $headNow during the gate" }
$total = [math]::Round($sw.Elapsed.TotalSeconds, 1)
$receipt = '-'
$doc = [ordered]@{
    code_tree = $tree; tier = $Tier; result = $(if ($failed.Count -or $NoBuild) { 'fail' } else { 'pass' }); sha = $sha
    base = $info.base; merge_base = $info.merge_base; changed = $(if ($known) { $changed.Count } else { $null })
    worktree = $wtName; build_dir = (Split-Path -Leaf $BuildDir); host = $env:COMPUTERNAME
    finished = (Get-Date).ToUniversalTime().ToString('o'); seconds = $total; steps = $steps
}
$json = $doc | ConvertTo-Json -Depth 5
if ($failed.Count -eq 0 -and -not $NoBuild) {
    $receipt = Join-Path $ReceiptDir "$tree.json"
    $tmp = "$receipt.tmp"; [IO.File]::WriteAllText($tmp, $json); Move-Item -Force $tmp $receipt
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
} else {
    [IO.File]::WriteAllText((Join-Path $work 'result.json'), $json)    # the logs stay for a failure (or a -NoBuild try)
}
$line = "GATE {0} {1} tree={2} {3}{4} total={5}s receipt={6}" -f $Tier, $short, $tree12, $(if ($failed.Count) { 'FAIL ' + ($failed -join ',') } else { 'PASS' }), $(if ($NoBuild) { ' (-NoBuild)' } else { '' }), $total, $(if ($receipt -ne '-') { Split-Path -Leaf $receipt } else { "- (logs gate\$(Split-Path -Leaf $work))" })
Say $line
if ($LogName) {
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $coord 'tools\log-line.ps1') -Name $LogName -Text ("W:{0}: {1}" -f $LogName, $line)
}
if ($failed.Count) { exit 2 }
exit 0
