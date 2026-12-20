# "Start Squadala.bat": the kit's one entry point (Hookshot only). It checks what could go wrong first and
# says it in plain words (start-checks.ps1), then hands over to play.ps1 choose -Hookshot, which updates
# the kit when a new version is out, builds the Hookshot game from the player's own game the first time
# (asks once for the game file) or brings it up to date, and starts it. Host and Join are in the game.
#   -NoUpdate   skip the update check (as play.ps1)
param([switch]$NoUpdate, [switch]$Repair, [switch]$ChooseGame)
$ErrorActionPreference = 'Stop'
# QuickEdit off first: a click in this window would pause the start (issue #68; console-mode.ps1, never fails).
$consoleMode = Join-Path $PSScriptRoot 'console-mode.ps1'
if (Test-Path -LiteralPath $consoleMode) { . $consoleMode; [void](Disable-KitQuickEdit) }
# Squadala.exe's hidden console (console-mode.ps1 Show-KitConsole): whatever ends this start with an error shows it.
function Show-KitStartConsole { if (Get-Command Show-KitConsole -ErrorAction SilentlyContinue) { [void](Show-KitConsole) } }
trap { Show-KitStartConsole; break }
. (Join-Path $PSScriptRoot 'start-checks.ps1')
. (Join-Path $PSScriptRoot 'kit-paths.ps1')
# Restart from the game's menu (rows 472 + 473, reports/design-restart-472.md): the game started this file and gave its
# own process id (OOT_COOP_RESTART_OF, the game's host/hos_relaunch.c, patch 0072). Taken out at once, so the game this
# start makes does not get it; every step below runs as at a double-click.
$restartOf = Get-KitRestartOf
$kit = Split-Path -Parent $PSScriptRoot
$kitTop = Get-KitTop $kit   # (the folder the player sees: Start Squadala.bat, Tools\, "Squadala files\" = $kit)
$ps = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe"

function Stop-Start([string[]]$Lines) {
    Show-KitStartConsole
    Write-Host ''
    foreach ($l in $Lines) { Write-Host $l -ForegroundColor Yellow }
    exit 1
}
function Read-Yes([string]$Question) {
    [void](Clear-KitKeysAhead)   # (kit-paths.ps1: keys typed during the start are not the answer; a local co-op digit is kept)
    $line = Read-Host "$Question [Y/n]"
    return -not ($line -and $line.Trim() -match '^(?i)(n|no)$')
}

# 1. Still in the zip: nothing can be built or saved there.
if (Test-KitInZip $kit) {
    Stop-Start @('This kit is still inside its zip file.',
        'Right-click the zip, choose "Extract All...", extract it to a short folder such as C:\Squadala,',
        'then open that folder and double-click "Start Squadala.bat" there.')
}

# The old game saves and closes as this window opens: waited for before the start lock (its game folder and log are in use)
if ($restartOf -gt 0) {
    Write-Host 'Restart from the game''s menu: Squadala starts the game again (the same steps as a double-click on Start Squadala).'
    if (-not (Wait-KitProcessGone $restartOf 30)) {
        Stop-Start @('The game did not close. Close it, then start Start Squadala.')
    }
}

# 2. One start at a time for this folder.
$lock = Enter-KitStartLock $kit
if (-not $lock) { Stop-Start @('Squadala is already starting in another window (it may be building the game). Wait for that window.') }
# (this window's lines from here on into hookshot\logs\start-log.txt, the start before kept as start-log.1.txt: kit-paths.ps1
# Start-KitStartLog; play.ps1 and update.ps1 add theirs; collect-logs.ps1 zips both)
[void](Start-KitStartLog $kit -Fresh)
# 2b. A new kit unzipped or copied over an old kit folder (design-kit-cleanup K2): the old top is tidied into Tools\ and
# "Squadala files\" before anything else uses the kit (kit-layout.ps1 Invoke-KitLayoutMove: moves only, nothing of the
# player's deleted, a stopped tidy-up finished here; a clean top: nothing to do). Never for an old-layout kit itself.
if ($kitTop -ne $kit) {
    . (Join-Path $PSScriptRoot 'kit-layout.ps1')
    $tidy = $null
    try { $tidy = Invoke-KitLayoutMove $kitTop } catch {
        Stop-Start @("Squadala could not tidy this folder: $($_.Exception.Message)",
            'Close the game and any window or program that uses files in this folder, then start Start Squadala again.')
    }
    foreach ($l in @($tidy.Text)) { Write-Host $l }
}
# fix-519 3.3 item 2 (design-longshot4-p4 2.9 P-B): the kit's folder in each v4 module home (<version>\squadala\coop-kit.txt),
# where the game's own start merge looks for the kit first; at every start, so a moved kit is found. Never stops the start.
$v4Home = Join-Path $PSScriptRoot 'kit-v4-home.ps1'
if (Test-Path -LiteralPath $v4Home) {
    try {
        . $v4Home
        foreach ($f in @(Write-KitCoopKitFile $kit (Get-KitV4ModuleHomes))) { Write-Host "The game's start merge finds this kit: $f" }
    } catch { }
}
# Players on this PC (local co-op, local-coop.ps1): said now, so a digit 2 to 4 pressed while the start goes on makes play.ps1
# ask the question before the game starts (C2-2: only its answer starts more games). Every key read of the start keeps
# such a digit (kit-paths.ps1 Save-KitLocalDigit, row 302); a quick start keeps the hint up 3 s (local-coop.ps1).
$localCoop = Join-Path $PSScriptRoot 'local-coop.ps1'
# (not at a restart from the game's menu: one game restarts, no players question; play.ps1 -RestartOf)
if ($restartOf -le 0 -and (Test-Path -LiteralPath $localCoop)) { try { . $localCoop; Show-KitLocalPlayersHint $kit } catch { } }
elseif ($restartOf -gt 0) { $env:OOT_COOP_LOCAL_PRESSED = ''; $env:OOT_COOP_LOCAL_HINT_AT = '' }   # (the first start's hint, inherited)

# 3. Files an antivirus or a broken unzip took.
$missing = @(Get-KitMissingFiles $kit)
if ($missing) { Stop-Start (Get-KitMissingFilesText $missing) }
$launcherGone = Get-KitLauncherGone $kit
if ($launcherGone) { Write-Host $launcherGone }
$runtime = @(Get-KitMissingRuntime $kit)
if ($runtime) {
    Stop-Start @("The Microsoft Visual C++ runtime is missing ($($runtime -join ', ')).",
        'Install it (free, from Microsoft): https://aka.ms/vs/17/release/vc_redist.x64.exe',
        'then start "Start Squadala.bat" again.')
}
$hsGame = Get-KitHookshotGame $kit
$gone = Get-KitGameQuarantined $hsGame
if ($gone) {
    Stop-Start @("Your antivirus has most likely removed $gone from the co-op game ($hsGame).",
        'Windows Security: Virus & threat protection > Protection history: restore it, and add this kit''s folder under',
        '"Exclusions". Then start "Start Squadala.bat" again (the game is not built again).')
}

# 4. A folder the game build cannot use (only before the first build: a game built here shows it works).
# (the path checks measure the TOP, the folder the player picked, as every kit up to 0.13.x did: a clean kit's home is
# 15 letters deeper, and measuring it sent tops of 66-80 letters, fine in 0.13.x, to C:\Squadala. Nothing builds in a
# clean kit's home: a 0.14 kit puts its game in the player's own Longshot (play.ps1 Invoke-SquadalaV4Start), and its own
# files stay 81 + their depth below 260 (make_kit_hookshot.ps1 N1). The write test is on the home, where it writes.)
$problem = ''
if (-not (Get-KitHookshotExe $hsGame)) {
    $problem = Get-KitPathProblem $kitTop
    if (-not $problem -and -not (Test-KitWritable $kit)) { $problem = 'readonly' }
}
if ($problem) {
    $to = Get-KitMoveTarget
    Write-Host (Get-KitPathProblemText $problem) -ForegroundColor Yellow
    if (-not $to) { Stop-Start @('Move this kit folder to a short folder such as C:\Squadala, then start it there.') }
    if (-not (Read-Yes "Copy the kit to $to and start it from there?")) {
        Stop-Start @("Move this kit folder to a short folder such as $to yourself, then start it there.")
    }
    # (/XJD: no folder link followed, such as local co-op's links of a game into hookshot\game\local-players: a copy of
    # each would be a whole game; the players' own files there are copied)
    & robocopy $kitTop $to /E /XJD /R:1 /W:1 /NFL /NDL /NJH /NJS /NP /XD (Join-Path $kit 'logs') | Out-Null
    if ($LASTEXITCODE -ge 8 -or -not (Test-Path -LiteralPath (Join-Path $to 'Start Squadala.bat'))) {
        Stop-Start @("Copying to $to failed. Move this kit folder there yourself, then start it there.")
    }
    Write-Host "Copied. From now on use $to (this folder can be deleted: $kitTop)."
    $lock.ReleaseMutex()
    Start-Process -FilePath "$env:SystemRoot\System32\cmd.exe" -WorkingDirectory $to -ArgumentList @('/c', "`"$(Join-Path $to 'Start Squadala.bat')`"")
    exit 0
}

# 5. Other kits on this PC: an old one next to this, or a second copy. Said once; its game file is reused.
$others = @()
try { $others = @(Register-KitFolder (Join-Path $env:LOCALAPPDATA 'OoT-Coop\kits.txt') $kit) } catch { }
foreach ($o in $others) {
    $running = @(Get-Process longshot, hookshot -ErrorAction SilentlyContinue | Where-Object {
        $_.Path -and $_.Path.StartsWith(([System.IO.Path]::GetFullPath($o).TrimEnd('\') + '\'), [StringComparison]::OrdinalIgnoreCase) })
    $what = Get-KitName $o
    if ($running) { Write-Host "Note: the co-op game of another kit is running ($o)." }
    elseif ($what -and $what -ne (Get-KitName $kit)) { Write-Host "Note: another co-op kit is on this PC ($what in $o). This one is $(Get-KitName $kit); the other folder can be deleted once this one works." }
}
$reused = Copy-KitGameFilesFrom $kit $others
if ($reused) { Write-Host "Your game file (from the other kit): $reused" }

# 5b. Problem reports (problem-send.ps1, problem-report.ps1, docs/problem-reports.md): asked once (default yes, 20 s; owner 2026-12-08):
# send the masked report of a game that had a co-op problem or a crash to the Squadala! team after it closes. With yes,
# the sessions since the last report are queued and sent in a hidden window (never waited for); with no, the local
# reports as before (problem-report.cmd on). Nothing here stops the start.
try { & (Join-Path $PSScriptRoot 'problem-send.ps1') -AtStart } catch { }

# 6. The rest: update, game build, start (play.ps1). The desktop shortcut follows the kit started last. Its name up to
# v0.11.2, "Play OoT Co-op", becomes "Play Squadala" (when there is no such one yet; else the old one is left as it is).
try {
    $desk = if ($env:OOT_COOP_DESKTOP) { $env:OOT_COOP_DESKTOP } else { [Environment]::GetFolderPath('Desktop') }   # (tests: a folder of their own)
    $link = Join-Path $desk 'Play Squadala.lnk'
    $oldLink = Join-Path $desk 'Play OoT Co-op.lnk'
    if (-not (Test-Path -LiteralPath $link) -and (Test-Path -LiteralPath $oldLink)) {
        try { Move-Item -LiteralPath $oldLink -Destination $link -ErrorAction Stop } catch { $link = $oldLink }
    }
    if (Test-Path -LiteralPath $link) {
        $shell = New-Object -ComObject WScript.Shell
        $s = $shell.CreateShortcut($link)
        $mine = Join-Path $kitTop 'Start Squadala.bat'
        if ($s.TargetPath -ine $mine) { $s.TargetPath = $mine; $s.WorkingDirectory = $kitTop; $s.Save() }
    }
} catch { }
$env:OOT_COOP_KIT = $kit
# 0.14.0 (design-longshot4-install I1, I4): play.ps1 checks for an update first (as every start), then a kit carrying
# Squadala's Longshot 4 program goes onto the player's own Longshot (longshot-install.ps1); any other kit as before.
$next = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $PSScriptRoot 'play.ps1'), '-Mode', 'choose', '-Hookshot')
if ($NoUpdate) { $next += '-NoUpdate' }
if ($Repair) { $next += '-Repair' }
if ($ChooseGame -and $restartOf -le 0) { $next += '-ChooseGame' }   # (Tools\Choose Game File.bat; never at a restart)
if ($restartOf -gt 0) { $next += @('-RestartOf', "$restartOf") }
[void](Suspend-KitStartLog)   # (play.ps1 writes the file itself from here: one writer at a time)
& $ps @next
$code = $LASTEXITCODE
if ($code -ne 0) { Show-KitStartConsole }   # (play.ps1 stopped: its words are in the window)
$lock.ReleaseMutex()
exit $code
