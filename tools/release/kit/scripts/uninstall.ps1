# "Uninstall Squadala.bat" (design-longshot4-install phase I4, section 4.4 "Uninstall"): Squadala's Longshot 4 install
# goes from this PC: the Squadala home (Get-SquadalaHome: SQUADALA_HOME, else %LOCALAPPDATA%\Squadala) with every
# version folder (our program, its game folders, the module home <version>\squadala\), the profiles (settings, the
# puppet pack and mods in profile*\mods), install.json and the desktop shortcut "Squadala". It asks once whether to keep
# the saves (profile*\saves, default keep): kept, they stay where they are and a later Squadala uses them again.
# Never touched: the player's Longshot (its launcher, versions, profiles) and the builder cache (theirs, or the
# per-user default a later Longshot uses), nor this kit folder (the player deletes it).
#   -Saves keep|delete   no question (tests, scripts)
# Tests: tools/release/tests/longshot_install_test.ps1 (section 15).
param([ValidateSet('', 'keep', 'delete')][string]$Saves = '', [switch]$NoRun)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'longshot-find.ps1')   # (Get-SquadalaHome, Read-LongshotJson)

# Programs that run from the Squadala home (our Longshot.exe, the game it plays): their names, '' when none.
function Get-SquadalaRunning([string]$SqHome) {
    $full = [System.IO.Path]::GetFullPath($SqHome).TrimEnd('\') + '\'
    $names = @(Get-Process -ErrorAction SilentlyContinue | Where-Object {
            $p = $null; try { $p = $_.Path } catch { }
            $p -and $p.StartsWith($full, [StringComparison]::OrdinalIgnoreCase)
        } | ForEach-Object { $_.Name + '.exe' } | Sort-Object -Unique)
    return ($names -join ', ')
}

# Removes Squadala from $SqHome. $Saves: 'keep' or 'delete'. $Desktop: where the shortcut is. Returns the lines said;
# throws when a program still runs from it after $WaitSeconds (a game closed a moment ago still ending; nothing removed).
function Invoke-SquadalaUninstall([string]$SqHome, [string]$Saves, [string]$Desktop, [int]$WaitSeconds = 10) {
    $say = @()
    if (-not $SqHome -or -not (Test-Path -LiteralPath $SqHome -PathType Container)) { return @("Squadala is not installed on this PC (no $SqHome).") }
    $running = Get-SquadalaRunning $SqHome
    $until = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
    while ($running -and [DateTime]::UtcNow -lt $until) { Start-Sleep -Milliseconds 250; $running = Get-SquadalaRunning $SqHome }
    if ($running) { throw "Squadala is running ($running): close the game, then start Uninstall Squadala.bat again. Nothing was removed." }
    $keep = $Saves -ne 'delete'
    $kept = @()
    foreach ($e in @(Get-ChildItem -LiteralPath $SqHome -Force -ErrorAction SilentlyContinue)) {
        if ($keep -and $e.PSIsContainer -and $e.Name -like 'profile*') {
            # (a profile: everything but its saves\)
            foreach ($p in @(Get-ChildItem -LiteralPath $e.FullName -Force -ErrorAction SilentlyContinue)) {
                if ($p.PSIsContainer -and $p.Name -eq 'saves') { $kept += $p.FullName; continue }
                Remove-Item -LiteralPath $p.FullName -Recurse -Force
            }
            if (-not @(Get-ChildItem -LiteralPath $e.FullName -Force -ErrorAction SilentlyContinue).Count) { Remove-Item -LiteralPath $e.FullName -Force }
            continue
        }
        Remove-Item -LiteralPath $e.FullName -Recurse -Force
    }
    if (-not @(Get-ChildItem -LiteralPath $SqHome -Force -ErrorAction SilentlyContinue).Count) { Remove-Item -LiteralPath $SqHome -Force }
    if ($Desktop) {
        $lnk = Join-Path $Desktop 'Squadala.lnk'
        if (Test-Path -LiteralPath $lnk) {
            $target = ''
            try { $target = (New-Object -ComObject WScript.Shell).CreateShortcut($lnk).TargetPath } catch { }
            if ($target -like '*Start Squadala.bat') { Remove-Item -LiteralPath $lnk -Force; $say += 'The desktop shortcut "Squadala" was removed.' }
        }
    }
    if ($kept.Count) {
        $say += "Squadala was removed. Your saves are kept in $(($kept) -join ', ') (a later Squadala uses them again; delete that folder to remove them)."
    } else {
        $say += "Squadala was removed ($SqHome is gone)."
    }
    $say += 'Your Longshot and its launcher are not changed. You can delete this kit folder too.'
    return $say
}

# After the uninstall of a home the start put off %LOCALAPPDATA% (fix-disk-path-follows-longshot-0142): the pointer
# %LOCALAPPDATA%\Squadala-home.txt goes with the home (it stays while kept saves are there, so a later Squadala uses
# them), and the spare copy a move left in %LOCALAPPDATA%\Squadala (MOVED.txt) is named, never removed: the player's.
function Complete-SquadalaUninstallPlace([string]$SqHome) {
    $say = @()
    $default = Get-SquadalaDefaultHome
    if ([System.IO.Path]::GetFullPath($SqHome).TrimEnd('\') -ieq [System.IO.Path]::GetFullPath($default).TrimEnd('\')) { return $say }
    $ptr = Get-SquadalaHomePointer
    if (-not (Test-Path -LiteralPath $SqHome) -and (Test-Path -LiteralPath $ptr -PathType Leaf)) { Remove-Item -LiteralPath $ptr -Force -ErrorAction SilentlyContinue }
    if (Test-Path -LiteralPath (Join-Path $default 'MOVED.txt')) { $say += "$default holds a spare copy of your saves, settings and mods from before Squadala moved; delete it yourself if you do not need it." }
    return $say
}

if (-not $NoRun) {
    try {
        $sq = Get-SquadalaHome
        if (-not (Test-Path -LiteralPath $sq -PathType Container)) { Write-Host "Squadala is not installed on this PC (no $sq)."; exit 0 }
        Write-Host "This removes Squadala from this PC: $sq (its game, program and settings). Your Longshot is not touched."
        $a = Read-Host 'Remove Squadala? [y/N]'
        if ($a.Trim() -notmatch '^(?i)(y|yes)$') { Write-Host 'Nothing changed.'; exit 0 }
        if (-not $Saves) {
            $k = Read-Host 'Keep your Squadala saves? [Y/n]'
            $Saves = if ($k.Trim() -match '^(?i)(n|no)$') { 'delete' } else { 'keep' }
        }
        $desk = if ($env:OOT_COOP_DESKTOP) { $env:OOT_COOP_DESKTOP } else { [Environment]::GetFolderPath('Desktop') }
        foreach ($l in Invoke-SquadalaUninstall $sq $Saves $desk) { Write-Host $l }
        foreach ($l in Complete-SquadalaUninstallPlace $sq) { Write-Host $l }
        exit 0
    } catch {
        Write-Host $_.Exception.Message -ForegroundColor Yellow
        exit 1
    }
}
