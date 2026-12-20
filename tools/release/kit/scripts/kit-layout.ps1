# kit-layout.ps1: the kit's folder layout (design reports/design-kit-cleanup.md, phase K1). Dot-sourced by the start and
# the updater; it makes no change by being loaded.
#
# The clean layout (0.14.0 on): the kit folder ("top") holds only Start Squadala.bat, Start Squadala Local Co-op.bat,
# collect-logs.cmd, Tools\ (files a player runs on purpose) and "Squadala files\" (the kit's data root, "home": every
# script finds it as the parent of its scripts\ folder, so home holds what the whole kit folder held before).
# An old layout (0.10.1-0.13.x) has scripts\, hookshot\, VERSION.txt ... at the top. Invoke-KitLayoutMove tidies an
# old or mixed top into the clean one, from a written plan (table A of the design):
#   - the player's items (coop-options.ini, logs\, previous\, backup-*\, emulator\ ...) are MOVED into home, whole;
#   - the old version's own files (its top MANIFEST.txt, plus every file name an old kit ever put at its top) are moved
#     to home\previous\<old version>\, kept at their old-layout paths, so a Revert can put that version back;
#   - downloads left at the top (release zips, .sha256, copies of Update.bat) go to home\leftovers\<old version>\;
#   - anything else (the player's own files and folders) is left where it is and named once.
# Nothing of the player's is deleted. Every step is a rename inside the kit folder (a folder on another volume, behind
# a junction, is copied, checked, then removed, and named), written to home\layout-move.txt
# BEFORE it is done, so a move that was stopped (window closed, power cut) is finished by the next run, an error
# puts back the steps done so far, and Undo-KitLayoutMove (Revert to an old-layout version) runs it backwards.
# update-in-progress.txt is never moved here: the updater owns it (it marks a stopped update at the top).

$KitHomeName = 'Squadala files'
$KitToolsName = 'Tools'
$KitLayoutJournal = 'layout-move.txt'
$KitLayoutLeftovers = 'leftovers'
$KitTab = [string][char]9
# The top of a clean kit, besides Tools\ and home. A file of these names stays at the top; an old-layout copy of it
# (no "Squadala files" in its text) is first copied to previous\<old>\ for Revert. Squadala.exe (0.15.0 on, the launcher
# window): no old kit had it.
$KitTopKeep = @('Start Squadala.bat', 'Start Squadala Local Co-op.bat', 'collect-logs.cmd', 'Squadala.exe')
# The player's items: moved into home whole, never opened, never rewritten (update.ps1 Test-KitPlayerPath; relay-join.txt
# and debug-log.txt are written by the kit's scripts at run time; emulator\ of the Lichii-era kits holds user\ = saves,
# keys, settings, so the whole folder moves untouched).
$KitLayoutPlayerItems = @('coop-options.ini', 'logs', 'previous', 'stay-on-version.txt', 'debug-log.txt', 'relay-join.txt', 'emulator')
$KitLayoutPlayerPattern = '^(?i)backup-.+$'
# Folders an old kit made at its top: its own files in them go to previous\<old>\, the rest (built python, caches, packs
# made in hookshot\ or tools\) is moved into home (merged: the newer file wins, the older goes to leftovers\<old>\).
$KitOldDirs = @('scripts', 'hookshot', 'server', 'tools', 'nucleus', 'assets', 'licenses', 'docs', 'longshot4', 'linux',
    'linux-longshot', 'python')
# Every file an old kit (v0.10.1-v0.13.7) put at its top (each tag's make_kit*.ps1; tests/fixtures/old-kit-tops.txt):
# the list when the old MANIFEST.txt is missing, and the own files an older version left behind.
$KitOldTopFiles = @('AMD FSR 4.bat', 'Build-Hookshot-Coop.bat', 'check-hosting.cmd', 'collect-logs.cmd', 'coop.ini.template',
    'Host-Hookshot.bat', 'Host.bat', 'Intel XeSS.bat', 'Join-Hookshot.bat', 'Join.bat', 'KNOWN-ISSUES.md', 'LICENSE.txt',
    'make-puppet-pack.cmd', 'MANIFEST.txt', 'NVIDIA DLSS.bat', 'PLAY-LAN.md', 'PLAY-ONLINE.md', 'Play-OoT-Coop.bat', 'play.cmd',
    'README.txt', 'Reinstall Character Select.bat', 'Revert.bat', 'SETUP.md', 'SOURCE.txt', 'Start OoT Co-op.bat',
    'Start Squadala Local Co-op.bat', 'Start Squadala.bat', 'start-join.cmd', 'start-relay.cmd', 'start-server.cmd',
    'TESTING.md', 'THIRD_PARTY_NOTICES.md', 'Uninstall Character Select.bat', 'Uninstall Squadala.bat', 'update-bat-head.cmd',
    'Update.bat', 'VERSION.txt', 'zstd-LICENSE.txt')
# Downloads a player left at the top: release zips and checksums, extra copies of Update.bat ("Update (1).bat").
$KitLayoutDownloadPattern = '^(?i)((oot-coop|Squadala)-.*\.zip|.*\.sha256|Update.+\.bat)$'
# Moved last when an old version's own files leave the top (R2 item 2: an Update.bat exists at every step).
$KitLayoutLastNames = @('Update.bat', 'Revert.bat')

# Lines for the player from the last move or undo: an item copied across volumes, an item that was back at its old place
# when an undo moved it back (the copy from home is kept in home\leftovers\undo\, named here).
$KitLayoutNotes = New-Object System.Collections.Generic.List[string]
function Add-KitLayoutNote([string]$Text) { [void]$KitLayoutNotes.Add($Text) }

class KitLayoutStop : System.Exception { KitLayoutStop([string]$m) : base($m) { } }

# Tests only: Undo-KitLayoutMove -StopAfter stops after that many moves (a closed window). Done counts every undo move.
$KitLayoutStopper = @{ At = -1; Done = 0 }
function Test-KitLayoutStop {
    $KitLayoutStopper.Done++
    if ($KitLayoutStopper.At -ge 0 -and $KitLayoutStopper.Done -ge $KitLayoutStopper.At) { throw [KitLayoutStop]::new("stopped after $($KitLayoutStopper.Done) undo moves") }
}

function Get-KitHome([string]$Top) { return (Join-Path $Top $KitHomeName) }

# The kit folder for a folder a kit file runs from: the top, Tools\ or home of a clean kit, or an old kit itself.
function Resolve-KitTop([string]$Dir) {
    $d = [System.IO.Path]::GetFullPath($Dir).TrimEnd('\')
    if (Test-Path -LiteralPath (Join-Path $d "$KitHomeName\scripts\start.ps1")) { return $d }
    $parent = Split-Path -Parent $d
    $leaf = Split-Path -Leaf $d
    if ($parent -and $leaf -ieq $KitToolsName -and (Test-Path -LiteralPath (Join-Path $parent $KitHomeName) -PathType Container)) { return $parent }
    if ($parent -and $leaf -ieq $KitHomeName -and (Test-Path -LiteralPath (Join-Path $d 'scripts\start.ps1')) -and
        (Test-Path -LiteralPath (Join-Path $parent $KitToolsName) -PathType Container)) { return $parent }
    # (an old kit's own tools folder, the same name as Tools: the release Update.bat dropped in there finds its kit)
    if ($parent -and $leaf -ieq $KitToolsName -and (Test-Path -LiteralPath (Join-Path $parent 'scripts\start.ps1') -PathType Leaf)) { return $parent }
    return $d
}

# The version a kit folder's VERSION.txt names, as update.ps1 Get-KitVersion reads it; '' when none or when it is not
# safe as a folder name (previous\<version>\).
function Get-KitLayoutVersion([string]$Dir) {
    $file = Join-Path $Dir 'VERSION.txt'
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { return '' }
    foreach ($line in [System.IO.File]::ReadAllLines($file)) {
        if ($line -match '\(release ([^)]+)\)') { $v = $Matches[1] }
        elseif ($line -match '^kit: (?:Squadala|oot-coop)-(v\d[^ ]*)') { $v = $Matches[1] }
        else { continue }
        if ($v -match '^v\d[0-9A-Za-z.+-]*$' -and -not $v.Contains('..') -and -not $v.EndsWith('.')) { return $v }
        return ''
    }
    return ''
}

function Test-KitNewLauncher([string]$File) {
    # (Squadala.exe: only a clean kit has it)
    if ($File -match '(?i)\.exe$') { return (Test-Path -LiteralPath $File -PathType Leaf) }
    return (Test-Path -LiteralPath $File -PathType Leaf) -and ([System.IO.File]::ReadAllText($File) -match '(?i)Squadala files')
}

# Files under a folder, as paths relative to $Root.
function Get-KitLayoutFiles([string]$Root, [string]$Rel) {
    $base = [System.IO.Path]::GetFullPath($Root).TrimEnd('\') + '\'
    $dir = Join-Path $Root $Rel
    if (-not (Test-Path -LiteralPath $dir -PathType Container)) { return @() }
    return @(Get-ChildItem -LiteralPath $dir -Recurse -File -Force | ForEach-Object { $_.FullName.Substring($base.Length) })
}

# The old version's own files at an old-layout top, top-relative: its MANIFEST.txt lines (a plain relative path to a
# file that exists) and every top file name an old kit ever shipped. Never a player's item, never emulator\ (moved
# whole), never a clean-layout folder.
function Get-KitOldOwnFiles([string]$Top) {
    $seen = @{}
    $out = New-Object System.Collections.Generic.List[string]
    $from = @($KitOldTopFiles)
    $manifest = Join-Path $Top 'MANIFEST.txt'
    if (Test-Path -LiteralPath $manifest -PathType Leaf) { $from += @([System.IO.File]::ReadAllLines($manifest) | ForEach-Object { $_.Trim() }) }
    foreach ($rel in $from) {
        if (-not $rel -or $rel.StartsWith('#')) { continue }
        $p = $rel.Replace('/', '\')
        if ($p.Contains(':') -or [System.IO.Path]::IsPathRooted($p) -or @($p.Split('\') | Where-Object { $_ -in '', '.', '..' }).Count) { continue }
        $first = $p.Split('\')[0]
        if ($KitLayoutPlayerItems -contains $first -or $first -match $KitLayoutPlayerPattern -or $first -ieq $KitHomeName -or
            $first -ieq 'update-in-progress.txt') { continue }
        if ($seen.ContainsKey($p.ToLowerInvariant())) { continue }
        if (-not (Test-Path -LiteralPath (Join-Path $Top $p) -PathType Leaf)) { continue }
        $seen[$p.ToLowerInvariant()] = $true
        $out.Add($p)
    }
    return , ([string[]]$out.ToArray())
}

# A home file that is only what the new kit shipped for a player's file: home\coop-options.ini as the zip brings it (the
# same text as scripts\coop-options.default.ini, make_kit_hookshot.ps1). The player's copy from the top wins over it,
# whatever the dates (K2: a new zip unzipped over an old kit folder is newer than every player file).
function Test-KitShippedDefault([string]$Top, [string]$To) {
    if ($To -ine (Join-Path $KitHomeName 'coop-options.ini')) { return $false }
    $def = Join-Path (Get-KitHome $Top) 'scripts\coop-options.default.ini'
    $dst = Join-Path $Top $To
    if (-not (Test-Path -LiteralPath $def -PathType Leaf) -or -not (Test-Path -LiteralPath $dst -PathType Leaf)) { return $false }
    return ([System.IO.File]::ReadAllText($def) -ceq [System.IO.File]::ReadAllText($dst))
}

# Steps that bring $From (top-relative) to $To (top-relative), merging when $To exists: a folder whose target is
# missing and that holds none of $Skip moves whole; else each entry moves, and the emptied folder goes (rmdir).
# Two files: with $NewerWins (the player's items) the newer wins, else (an old kit folder's rest) the file in home, the
# new kit's, stays; the other goes to $Older (top-relative folder) at its own relative path.
function Add-KitMergeSteps($Steps, [string]$Top, [string]$From, [string]$To, [hashtable]$Skip, [string]$Older, [bool]$NewerWins) {
    $src = Join-Path $Top $From
    $dst = Join-Path $Top $To
    if (-not (Test-Path -LiteralPath $src -PathType Container)) {
        if (-not (Test-Path -LiteralPath $dst)) { $Steps.Add(@('move', $From, $To)); return }
        if ($NewerWins -and ((Test-KitShippedDefault $Top $To) -or
                (Get-Item -LiteralPath $src -Force).LastWriteTimeUtc -gt (Get-Item -LiteralPath $dst -Force).LastWriteTimeUtc)) {
            $Steps.Add(@('move', $To, (Join-Path $Older $From))); $Steps.Add(@('move', $From, $To))
        } else { $Steps.Add(@('move', $From, (Join-Path $Older $From))) }
        return
    }
    $hasSkip = $false
    $prefix = $From.ToLowerInvariant() + '\'
    foreach ($k in $Skip.Keys) { if ($k.StartsWith($prefix)) { $hasSkip = $true; break } }
    if (-not $hasSkip -and -not (Test-Path -LiteralPath $dst)) { $Steps.Add(@('move', $From, $To)); return }
    foreach ($c in @(Get-ChildItem -LiteralPath $src -Force | Sort-Object Name)) {
        $rel = Join-Path $From $c.Name
        if ($Skip.ContainsKey($rel.ToLowerInvariant())) { continue }
        Add-KitMergeSteps $Steps $Top $rel (Join-Path $To $c.Name) $Skip $Older $NewerWins
    }
    $Steps.Add(@('rmdir', $From, ''))
}

# The plan for a top: @{ Old = <old version, or 'unknown'>; Steps = @(@(op, from, to) ...), top-relative; Unknown = the
# names left at the top }. ops: move (a rename), copy (an old launcher that keeps its place at the top: its old text
# is copied to previous\<old>\ first), rmdir (an old folder its moves emptied). Order (R2 item 2, steps 4-5): player
# items, old own files inside folders, the folders' rest, old own top files, downloads, the old Update.bat and
# Revert.bat last. No steps for a clean top.
function Get-KitLayoutPlan([string]$Top, [string]$Old = '') {
    if (-not $Old) { $Old = Get-KitLayoutVersion $Top }
    # After a move the old VERSION.txt is in previous\<old>\: the journal's last section names the old version, so a
    # later plan (old launchers still at the top) finds the launchers it already kept and plans no second copy.
    if (-not $Old) { $j = Read-KitLayoutJournal $Top; if ($j) { $Old = $j.Old } }
    if (-not $Old) { $Old = 'unknown' }
    $prev = Join-Path $KitHomeName "previous\$Old"
    $left = Join-Path $KitHomeName "$KitLayoutLeftovers\$Old"
    $own = Get-KitOldOwnFiles $Top
    $skip = @{}
    foreach ($f in $own) { $skip[$f.ToLowerInvariant()] = $true }
    $player = New-Object System.Collections.Generic.List[object]
    $dirs = New-Object System.Collections.Generic.List[object]
    $copies = New-Object System.Collections.Generic.List[object]
    $downloads = New-Object System.Collections.Generic.List[object]
    $unknown = New-Object System.Collections.Generic.List[string]
    $case = New-Object System.Collections.Generic.List[object]
    foreach ($item in @(Get-ChildItem -LiteralPath $Top -Force | Sort-Object Name)) {
        $n = $item.Name
        if ($n -ieq $KitHomeName -or $n -ieq 'update-in-progress.txt') { continue }
        # Old kits have tools\ (puppet_pack) at the top, the SAME folder as Tools\ on Windows: its old own files go to
        # previous\<old>\tools\ (below), its other folders to home\tools\; loose files (the new Tools\ files) stay; and a
        # folder still named "tools" is renamed "Tools" (two renames: a case-only rename is refused).
        if ($n -ieq $KitToolsName) {
            if (-not $item.PSIsContainer) { $unknown.Add($n); continue }
            foreach ($c in @(Get-ChildItem -LiteralPath $item.FullName -Directory -Force | Sort-Object Name)) {
                $rel = Join-Path $n $c.Name
                if (-not $skip.ContainsKey($rel.ToLowerInvariant())) { Add-KitMergeSteps $dirs $Top $rel (Join-Path $KitHomeName "tools\$($c.Name)") $skip $left $false }
            }
            if ($n -cne $KitToolsName) { $case.Add([object[]]@('move', $n, "$KitToolsName.case")); $case.Add([object[]]@('move', "$KitToolsName.case", $KitToolsName)) }
            continue
        }
        if ($KitTopKeep -contains $n) {
            if (-not $item.PSIsContainer -and $skip.ContainsKey($n.ToLowerInvariant()) -and -not (Test-KitNewLauncher $item.FullName) -and
                -not (Test-Path -LiteralPath (Join-Path (Join-Path $Top $prev) $n))) { $copies.Add(@('copy', $n, (Join-Path $prev $n))) }
            continue
        }
        if ($KitLayoutPlayerItems -contains $n -or $n -match $KitLayoutPlayerPattern) {
            Add-KitMergeSteps $player $Top $n (Join-Path $KitHomeName $n) @{} $left $true
            continue
        }
        if ($item.PSIsContainer) {
            if ($KitOldDirs -contains $n -or @($own | Where-Object { $_.StartsWith("$n\", [StringComparison]::OrdinalIgnoreCase) }).Count) {
                Add-KitMergeSteps $dirs $Top $n (Join-Path $KitHomeName $n) $skip $left $false
            } else { $unknown.Add($n) }
            continue
        }
        if ($skip.ContainsKey($n.ToLowerInvariant())) { continue }   # (an own top file: below)
        if ($n -match $KitLayoutDownloadPattern) { $downloads.Add(@('move', $n, (Join-Path $left $n))); continue }
        $unknown.Add($n)
    }
    $inner = New-Object System.Collections.Generic.List[object]
    $topOwn = New-Object System.Collections.Generic.List[object]
    $last = New-Object System.Collections.Generic.List[object]
    foreach ($f in $own) {
        if ($KitTopKeep -contains $f) { continue }
        $step = [object[]]@('move', $f, (Join-Path $prev $f))
        if ($f.Contains('\')) { $inner.Add($step) } elseif ($KitLayoutLastNames -contains $f) { $last.Add($step) } else { $topOwn.Add($step) }
    }
    $steps = New-Object System.Collections.Generic.List[object]
    foreach ($group in $player, $copies, $inner, $dirs, $case, $topOwn, $downloads, $last) { foreach ($s in $group) { $steps.Add($s) } }
    return @{ Old = $Old; Steps = $steps.ToArray(); Unknown = [string[]]$unknown.ToArray() }
}

# clean | old | mixed | none.
function Get-KitLayout([string]$Top) {
    $hasHome = Test-Path -LiteralPath (Join-Path (Get-KitHome $Top) 'scripts') -PathType Container
    $hasOld = (Test-Path -LiteralPath (Join-Path $Top 'scripts') -PathType Container) -or
        (Test-Path -LiteralPath (Join-Path $Top 'VERSION.txt') -PathType Leaf) -or (Test-Path -LiteralPath (Join-Path $Top 'MANIFEST.txt') -PathType Leaf)
    if (-not $hasHome) { if ($hasOld) { return 'old' } else { return 'none' } }
    if (@((Get-KitLayoutPlan $Top).Steps | Where-Object { $_[0] -ne 'copy' }).Count) { return 'mixed' }
    return 'clean'
}

# --- The journal, home\layout-move.txt. A section: 'begin<TAB><old version>', the plan's lines '<op><TAB><from><TAB><to>'
# (all written before the first step), 'mkdir<TAB><folder>' (a folder a step made, written before it is made), 'done';
# then, once Undo-KitLayoutMove has begun, 'undo<TAB><new version>' and its 'stage<TAB><file>' lines (written before the
# first undo move, so a stopped undo is run again from the same list).

# The last section, or with -Before the last section that starts before that line (to walk all sections newest first).
function Read-KitLayoutJournal([string]$Top, [int]$Before = -1) {
    $file = Join-Path (Get-KitHome $Top) $KitLayoutJournal
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { return $null }
    $lines = @([System.IO.File]::ReadAllLines($file))
    $end = if ($Before -ge 0) { [Math]::Min($Before, $lines.Count) } else { $lines.Count }
    $start = -1
    for ($i = $end - 1; $i -ge 0; $i--) { if ($lines[$i].StartsWith("begin$KitTab")) { $start = $i; break } }
    if ($start -lt 0) { return $null }
    $steps = New-Object System.Collections.Generic.List[object]
    $made = New-Object System.Collections.Generic.List[string]
    $stage = New-Object System.Collections.Generic.List[string]
    $done = $false
    $undoNew = ''
    for ($i = $start + 1; $i -lt $end; $i++) {
        $p = $lines[$i].Split($KitTab)
        if ($p[0] -eq 'done') { $done = $true }
        elseif ($p[0] -eq 'undo' -and $p.Count -ge 2) { $undoNew = $p[1] }
        elseif ($p[0] -eq 'stage' -and $p.Count -ge 2) { $stage.Add($p[1]) }
        elseif ($p[0] -eq 'mkdir' -and $p.Count -ge 2) { $made.Add($p[1]) }
        elseif ($p[0] -in 'move', 'copy', 'rmdir' -and $p.Count -ge 3) { $steps.Add(@($p[0], $p[1], $p[2])) }
    }
    return @{ File = $file; Old = $lines[$start].Split($KitTab)[1]; Steps = $steps.ToArray(); Made = $made.ToArray(); Done = $done; Start = $start
        UndoNew = $undoNew; Stage = $stage.ToArray() }
}

function Add-KitLayoutLine([string]$Top, [string]$Line) {
    [System.IO.File]::AppendAllText((Join-Path (Get-KitHome $Top) $KitLayoutJournal), $Line + [Environment]::NewLine)
}

# Makes the folder (and its parents) of a top-relative path; each one it makes is written to the journal first.
function New-KitLayoutDir([string]$Top, [string]$Rel) {
    if (-not $Rel -or (Test-Path -LiteralPath (Join-Path $Top $Rel) -PathType Container)) { return }
    New-KitLayoutDir $Top (Split-Path -Parent $Rel)
    Add-KitLayoutLine $Top "mkdir$KitTab$Rel"
    New-Item -ItemType Directory -Path (Join-Path $Top $Rel) | Out-Null
}

# True for Windows' ERROR_NOT_SAME_DEVICE (17, HRESULT 0x80070011): a folder renamed onto another volume. Both paths are
# under the kit folder, so the drive letters match; a junction or a mounted folder inside the kit is what makes it.
# (A file rename across volumes is copied by Windows itself; a folder rename is refused.)
function Test-KitLayoutOtherVolume($Err) {
    $e = if ($Err -is [System.Management.Automation.ErrorRecord]) { $Err.Exception } else { $Err }
    for (; $e; $e = $e.InnerException) {
        if ($e.HResult -eq -2147024879) { return $true }
        if ($e -is [System.Management.Automation.RuntimeException] -and $e.ErrorRecord -and $e.ErrorRecord.Exception -ne $e -and
            $e.ErrorRecord.Exception.HResult -eq -2147024879) { return $true }
    }
    return $false
}

# The other-volume move: copied to <to>.part, the file count and bytes compared, renamed to <to>, the source removed,
# and a note for the player. A stop half way leaves the source whole (a .part from an earlier try is copied again).
function Copy-KitLayoutAcross([string]$From, [string]$To) {
    # A link inside (or the folder itself a link): Copy-Item -Recurse copies what it points to and Remove-Item -Recurse
    # (PS 5.1) can delete it there, so the move stops before anything is copied.
    $links = @(@(Get-Item -LiteralPath $From -Force) + @(Get-ChildItem -LiteralPath $From -Recurse -Force -ErrorAction SilentlyContinue) |
        Where-Object { $_.Attributes -band [System.IO.FileAttributes]::ReparsePoint })
    if ($links.Count) { throw "Could not move $From to another drive: it holds a link ($($links[0].FullName)). Move that link out of the folder by hand, then run again; nothing was moved." }
    $part = "$To.part"
    if (Test-Path -LiteralPath $part) { Remove-Item -LiteralPath $part -Recurse -Force }
    Copy-Item -LiteralPath $From -Destination $part -Recurse -Force
    $a = @(Get-ChildItem -LiteralPath $From -Recurse -File -Force -ErrorAction SilentlyContinue)
    $b = @(Get-ChildItem -LiteralPath $part -Recurse -File -Force -ErrorAction SilentlyContinue)
    $sa = ($a | Measure-Object -Property Length -Sum).Sum
    $sb = ($b | Measure-Object -Property Length -Sum).Sum
    if ($a.Count -ne $b.Count -or $sa -ne $sb) {
        Remove-Item -LiteralPath $part -Recurse -Force -ErrorAction SilentlyContinue
        throw "Could not move $From to another drive: the copy is not complete ($($b.Count) of $($a.Count) files); nothing was moved."
    }
    Rename-KitLayoutItem $part $To
    Remove-Item -LiteralPath $From -Recurse -Force
    Add-KitLayoutNote "$From is on another drive (a link inside the folder): it was copied to $To, checked, then removed."
}

# A plain rename that never copies a folder. (Move-Item does not do: through a junction to another drive it copies the
# folder itself, unchecked, without an error; seen on PS 5.1 and 7 on windows-2025, CI run 47977692621.) A file on
# another volume is copied by Windows itself (MoveFile).
function Rename-KitLayoutItem([string]$From, [string]$To) {
    if ([System.IO.Directory]::Exists($From)) { [System.IO.Directory]::Move($From, $To) } else { [System.IO.File]::Move($From, $To) }
}

# Is a folder rename from $From to $To refused because the two places are on two volumes? The error does not tell:
# Windows gives ERROR_NOT_SAME_DEVICE or ACCESS_DENIED (through a junction), and ACCESS_DENIED is also a folder held
# open. So an empty folder made next to $From is renamed next to $To: only a volume change refuses that.
$KitLayoutVolumeCheck = '.kit-layout-volume-check'
function Test-KitLayoutAcross([string]$From, [string]$To) {
    $pa = Split-Path -Parent $From
    $pb = Split-Path -Parent $To
    if ($pa -eq $pb) { return $false }
    $a = Join-Path $pa $KitLayoutVolumeCheck
    $b = Join-Path $pb $KitLayoutVolumeCheck
    foreach ($d in @($a, $b)) { if ([System.IO.Directory]::Exists($d)) { try { [System.IO.Directory]::Delete($d) } catch { } } }
    try { [void][System.IO.Directory]::CreateDirectory($a) } catch { return $false }
    try { [System.IO.Directory]::Move($a, $b); [System.IO.Directory]::Delete($b); return $false }
    catch { return $true }
    finally { if ([System.IO.Directory]::Exists($a)) { try { [System.IO.Directory]::Delete($a) } catch { } } }
}

# A rename; one held open (game, server, antivirus) is tried again for 3 s, then the error names the item. A folder on
# another volume (a junction or a mounted folder inside the kit) is copied and checked (Copy-KitLayoutAcross).
function Move-KitLayoutItem([string]$From, [string]$To) {
    for ($i = 0; ; $i++) {
        try { Rename-KitLayoutItem $From $To; return }
        catch {
            $err = $_
            if ([System.IO.Directory]::Exists($From) -and ((Test-KitLayoutOtherVolume $err) -or (Test-KitLayoutAcross $From $To))) { Copy-KitLayoutAcross $From $To; return }
            if ($i -ge 6) { throw "Could not move $From (is it open in a program?): $($err.Exception.GetBaseException().Message)" }
            Start-Sleep -Milliseconds 500
        }
    }
}

# One step, unless it is done already (the folder tells: a move is done when its source is gone, a copy when its copy
# is there).
function Invoke-KitLayoutStep([string]$Top, $Step) {
    $from = Join-Path $Top $Step[1]
    $to = if ($Step[2]) { Join-Path $Top $Step[2] } else { '' }
    switch ($Step[0]) {
        'move' {
            if (-not (Test-Path -LiteralPath $from)) { return }
            if (Test-Path -LiteralPath $to) { throw "Cannot move $($Step[1]): $($Step[2]) is already there." }
            New-KitLayoutDir $Top (Split-Path -Parent $Step[2])
            Move-KitLayoutItem $from $to
        }
        'copy' {
            if ((Test-Path -LiteralPath $to) -or -not (Test-Path -LiteralPath $from)) { return }
            New-KitLayoutDir $Top (Split-Path -Parent $Step[2])
            Copy-Item -LiteralPath $from -Destination "$to.part" -Force
            Move-Item -LiteralPath "$to.part" -Destination $to
        }
        'rmdir' {
            if ((Test-Path -LiteralPath $from -PathType Container) -and -not @(Get-ChildItem -LiteralPath $from -Force).Count) { Remove-Item -LiteralPath $from }
        }
    }
}

# A move back (top-relative), merging when the old place is there again (a later section merged a new top logs\ into
# home\logs\, or the player made the folder again): a folder's entries go in one by one, never over an existing file;
# such a file (the one coming back) goes to home\leftovers\undo\<its old path> and is named. Nothing stays behind.
function Move-KitLayoutBack([string]$Top, [string]$From, [string]$To) {
    $src = Join-Path $Top $From
    $dst = Join-Path $Top $To
    if (-not (Test-Path -LiteralPath $dst)) {
        $parent = Split-Path -Parent $dst
        if (-not (Test-Path -LiteralPath $parent)) { New-Item -ItemType Directory -Force -Path $parent | Out-Null }
        Move-KitLayoutItem $src $dst
        return
    }
    if ((Test-Path -LiteralPath $src -PathType Container) -and (Test-Path -LiteralPath $dst -PathType Container)) {
        foreach ($c in @(Get-ChildItem -LiteralPath $src -Force | Sort-Object Name)) { Move-KitLayoutBack $Top (Join-Path $From $c.Name) (Join-Path $To $c.Name) }
        if (-not @(Get-ChildItem -LiteralPath $src -Force).Count) { Remove-Item -LiteralPath $src }
        return
    }
    $base = Join-Path $KitHomeName (Join-Path $KitLayoutLeftovers (Join-Path 'undo' $To))
    $keep = $base
    for ($n = 2; Test-Path -LiteralPath (Join-Path $Top $keep); $n++) { $keep = "$base ($n)" }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent (Join-Path $Top $keep)) | Out-Null
    Move-KitLayoutItem $src (Join-Path $Top $keep)
    Add-KitLayoutNote "$To was already back in its place; the one from $KitHomeName is kept as $keep."
}

# The step back: moved back (merged, Move-KitLayoutBack), the kept old launcher back over the top one, an emptied folder made again.
function Undo-KitLayoutStep([string]$Top, $Step) {
    $from = Join-Path $Top $Step[1]
    $to = if ($Step[2]) { Join-Path $Top $Step[2] } else { '' }
    switch ($Step[0]) {
        'move' { if (Test-Path -LiteralPath $to) { Move-KitLayoutBack $Top $Step[2] $Step[1] } }
        'copy' {
            if (-not (Test-Path -LiteralPath $to)) { return }
            if (Test-Path -LiteralPath $from) { Remove-Item -LiteralPath $from -Force }
            Move-KitLayoutItem $to $from
        }
        'rmdir' { if (-not (Test-Path -LiteralPath $from)) { New-Item -ItemType Directory -Path $from | Out-Null } }
    }
}

# The folders a section made, deepest first, each removed when empty.
function Remove-KitLayoutMade([string]$Top, [string[]]$Made) {
    foreach ($rel in @($Made | Sort-Object { $_.Length } -Descending)) {
        $d = Join-Path $Top $rel
        if ((Test-Path -LiteralPath $d -PathType Container) -and -not @(Get-ChildItem -LiteralPath $d -Force).Count) { Remove-Item -LiteralPath $d }
    }
}

# Removes a folder's empty folders, and the folder itself when it ends up empty.
function Remove-KitLayoutEmpty([string]$Dir) {
    if (-not (Test-Path -LiteralPath $Dir -PathType Container)) { return }
    foreach ($d in @(Get-ChildItem -LiteralPath $Dir -Directory -Force)) { Remove-KitLayoutEmpty $d.FullName }
    if (-not @(Get-ChildItem -LiteralPath $Dir -Force).Count) { Remove-Item -LiteralPath $Dir }
}

# A section's steps back, newest first (with -Count only its first $Count steps: the ones an error stopped after),
# then the folders it made. A made folder can sit inside an item an older step
# moved (home\previous\<old>\ inside the player's old previous\): its empty made folders go before that item moves back.
function Undo-KitLayoutSteps([string]$Top, $Section, [int]$Count = -1) {
    $last = if ($Count -ge 0) { [Math]::Min($Count, $Section.Steps.Count) - 1 } else { $Section.Steps.Count - 1 }
    for ($i = $last; $i -ge 0; $i--) {
        $st = $Section.Steps[$i]
        if ($st[0] -eq 'move' -and $st[2]) {
            $inside = @($Section.Made | Where-Object { $_.StartsWith($st[2] + '\', [StringComparison]::OrdinalIgnoreCase) })
            if ($inside.Count) { Remove-KitLayoutMade $Top $inside }
        }
        Undo-KitLayoutStep $Top $st
        Test-KitLayoutStop
    }
    Remove-KitLayoutMade $Top $Section.Made
}

# The journal's last section back (its first -Count steps: the ones done before an error; all by default), then the folders it made; the section leaves the
# journal (the journal goes when it was the only one, and home too when that leaves it empty).
function Undo-KitLayoutSection([string]$Top, $Journal, [int]$Count = -1) {
    Undo-KitLayoutSteps $Top $Journal $Count
    $lines = @([System.IO.File]::ReadAllLines($Journal.File))
    if ($Journal.Start -le 0) {
        Remove-Item -LiteralPath $Journal.File -Force
        $homeDir = Get-KitHome $Top
        if (-not @(Get-ChildItem -LiteralPath $homeDir -Force).Count) { Remove-Item -LiteralPath $homeDir }
    } else { [System.IO.File]::WriteAllLines($Journal.File, [string[]]$lines[0..($Journal.Start - 1)]) }
}

# A section's steps (a step found done is skipped: the resume of a stopped move), then 'done'. $Count counts the steps
# run; -StopAfter (tests) stops when it reaches that. An error puts back the steps done so far, then throws.
function Complete-KitLayoutSection([string]$Top, $J, [ref]$Count, [int]$StopAfter = -1) {
    $idx = 0
    try {
        foreach ($s in $J.Steps) {
            Invoke-KitLayoutStep $Top $s
            $idx++
            $Count.Value++
            if ($StopAfter -ge 0 -and $Count.Value -ge $StopAfter) { throw [KitLayoutStop]::new("stopped after $($Count.Value) steps") }
        }
    } catch [KitLayoutStop] { throw }
    catch {
        $err = $_
        # Only the steps done (or found done) before the one that failed: a later step's target may be a file in the way.
        try { Undo-KitLayoutSection $Top (Read-KitLayoutJournal $Top) $idx } catch { }
        throw $err
    }
    Add-KitLayoutLine $Top 'done'
}

# Tidies an old or mixed top into the clean layout (the start runs it every time; the updater after it wrote the new
# version's files). A stopped move is finished first. Returns @{ Moved = <steps run>; Old; Unknown = <names left at
# the top>; Text = <lines to show; none when nothing moved> }. An error puts back every step of the section it was in,
# then throws. -StopAfter (tests only): stops after that many steps, as a closed window would (nothing put back).
function Invoke-KitLayoutMove([string]$Top, [int]$StopAfter = -1) {
    $Top = [System.IO.Path]::GetFullPath($Top).TrimEnd('\')
    $homeDir = Get-KitHome $Top
    $count = 0
    $old = ''
    $KitLayoutNotes.Clear()
    $unknown = @()
    for ($round = 0; $round -lt 3; $round++) {
        $j = Read-KitLayoutJournal $Top
        # (A stopped Undo-KitLayoutMove is finished by running it again, never tidied forward over.)
        if ($j -and $j.UndoNew) { throw "Going back to an older version was stopped half way: run Revert.bat (in this folder or in Tools) again to finish it." }
        if (-not $j -or $j.Done) {
            $plan = Get-KitLayoutPlan $Top
            $unknown = $plan.Unknown
            if (-not $plan.Steps.Count) { break }
            if (-not (Test-Path -LiteralPath $homeDir)) { New-Item -ItemType Directory -Path $homeDir | Out-Null }
            $text = "begin$KitTab$($plan.Old)" + [Environment]::NewLine + (($plan.Steps | ForEach-Object { ($_ -join $KitTab) + [Environment]::NewLine }) -join '')
            [System.IO.File]::AppendAllText((Join-Path $homeDir $KitLayoutJournal), $text)
            $j = Read-KitLayoutJournal $Top
        }
        $old = $j.Old
        Complete-KitLayoutSection $Top $j ([ref]$count) $StopAfter
    }
    if (-not $count) { $unknown = (Get-KitLayoutPlan $Top).Unknown }
    $lines = @()
    if ($count) {
        $lines += 'Squadala tidied this folder: the tools are in Tools, everything else in Squadala files. Your saves, settings and game are where they were.'
        if ($unknown.Count) { $lines += "Not Squadala's, left as they are: $($unknown -join ', ')" }
    }
    $lines += @($KitLayoutNotes)
    return @{ Moved = $count; Old = $old; Unknown = $unknown; Text = $lines }
}

# Before an update writes the new top launchers over an old kit's (update.ps1, R2 item 2 step 3): the old launchers are
# kept for Revert first, as the plan's 'copy' steps, in a journal section of their own (done at once; Undo-KitLayoutMove
# puts them back). A stopped section is finished first (it only goes forward). Returns the number of launchers kept.
function Save-KitLayoutLaunchers([string]$Top) {
    $Top = [System.IO.Path]::GetFullPath($Top).TrimEnd('\')
    $homeDir = Get-KitHome $Top
    $n = 0
    $j = Read-KitLayoutJournal $Top
    if ($j -and $j.UndoNew) { throw "Going back to an older version was stopped half way: run Revert.bat (in this folder or in Tools) again to finish it." }
    if ($j -and -not $j.Done) { Complete-KitLayoutSection $Top $j ([ref]$n) }
    $plan = Get-KitLayoutPlan $Top
    $copies = @($plan.Steps | Where-Object { $_[0] -eq 'copy' })
    if (-not $copies.Count) { return 0 }
    if (-not (Test-Path -LiteralPath $homeDir)) { New-Item -ItemType Directory -Path $homeDir | Out-Null }
    $text = "begin$KitTab$($plan.Old)" + [Environment]::NewLine + (($copies | ForEach-Object { ($_ -join $KitTab) + [Environment]::NewLine }) -join '')
    [System.IO.File]::AppendAllText((Join-Path $homeDir $KitLayoutJournal), $text)
    $n = 0
    Complete-KitLayoutSection $Top (Read-KitLayoutJournal $Top) ([ref]$n)
    return $copies.Count
}

# A clean kit that was never moved (unzipped as 0.14 or newer) going back to an old-layout version: a journal section
# as if its player items had been moved into home from the top (done), so Undo-KitLayoutMove brings them to the top
# like any other. Nothing moves here. $false when the kit has a journal already (Undo-KitLayoutMove uses that).
function Add-KitLayoutHomeSection([string]$Top) {
    $Top = [System.IO.Path]::GetFullPath($Top).TrimEnd('\')
    $homeDir = Get-KitHome $Top
    if ((Read-KitLayoutJournal $Top) -or -not (Test-Path -LiteralPath $homeDir -PathType Container)) { return $false }
    $text = "begin$($KitTab)unknown" + [Environment]::NewLine
    foreach ($item in @(Get-ChildItem -LiteralPath $homeDir -Force | Sort-Object Name)) {
        $n = $item.Name
        if (-not ($KitLayoutPlayerItems -contains $n -or $n -match $KitLayoutPlayerPattern)) { continue }
        if (Test-Path -LiteralPath (Join-Path $Top $n)) { continue }
        $text += "move$KitTab$n$KitTab$(Join-Path $KitHomeName $n)" + [Environment]::NewLine
    }
    [System.IO.File]::AppendAllText((Join-Path $homeDir $KitLayoutJournal), $text + 'done' + [Environment]::NewLine)
    return $true
}

# Back to the old layout (Revert to 0.13.x or older): the new version's own files (home\MANIFEST.txt, top-relative
# lines; Tools\; the top launchers that call into home) go to top\previous\<new>\ at their clean-layout paths (so the
# updater can go forward again), every journal section runs backwards (newest first) (player items, previous\, backup-*\ back
# at the top; the old own files back from previous\<old>\), the journal goes to previous\<new>\layout-move.txt (the
# next forward move starts a fresh plan), and Tools\ and home are removed when empty (leftovers\ or the player's items
# keep them; the next forward move merges into them). A player item that is back at the top again is merged, never
# overwritten (Move-KitLayoutBack); $KitLayoutNotes names what went to home\leftovers\undo\. $false when no move was
# ever made.
function Undo-KitLayoutMove([string]$Top, [int]$StopAfter = -1) {
    $Top = [System.IO.Path]::GetFullPath($Top).TrimEnd('\')
    $homeDir = Get-KitHome $Top
    $j = Read-KitLayoutJournal $Top
    if (-not $j) { return $false }
    $KitLayoutNotes.Clear()
    # A stopped tidy-up (an update closed half way, then Revert) is finished first, the same resume the start does: the
    # pick below (Tools\ files, top launchers) and the steps back are only right for a done section (an unfinished one
    # still has the old tools\ files in Tools\ and the old launchers not yet kept).
    if (-not $j.Done -and -not $j.UndoNew) {
        $n = 0
        try { Complete-KitLayoutSection $Top $j ([ref]$n) }
        catch { throw "Could not finish the stopped tidy-up of this folder before going back ($($_.Exception.Message)): its steps were put back, nothing else changed." }
        $j = Read-KitLayoutJournal $Top
    }
    # The pick is written first ('undo' + 'stage' lines), so a stopped undo runs again from the same list and version (by
    # then home\VERSION.txt is staged and the old tools\ files are back in Tools\).
    if (-not $j.UndoNew) {
        $new = Get-KitLayoutVersion $homeDir
        if (-not $new) { $new = 'unknown' }
        $files = New-Object System.Collections.Generic.List[string]
        $manifest = Join-Path $homeDir 'MANIFEST.txt'
        if (Test-Path -LiteralPath $manifest -PathType Leaf) {
            foreach ($l in [System.IO.File]::ReadAllLines($manifest)) {
                $p = $l.Trim().Replace('/', '\')
                if (-not $p -or $p.StartsWith('#') -or $p.Contains('..') -or $p.Contains(':')) { continue }
                $files.Add($p)
            }
        }
        foreach ($f in @(Get-KitLayoutFiles $Top $KitToolsName)) { $files.Add($f) }
        foreach ($n in $KitTopKeep) { if (Test-KitNewLauncher (Join-Path $Top $n)) { $files.Add($n) } }
        foreach ($n in 'VERSION.txt', 'MANIFEST.txt') { $files.Add((Join-Path $KitHomeName $n)) }
        $seen = @{}
        $text = "undo$KitTab$new" + [Environment]::NewLine
        foreach ($rel in $files) {
            $k = $rel.ToLowerInvariant()
            if ($seen.ContainsKey($k) -or -not (Test-Path -LiteralPath (Join-Path $Top $rel) -PathType Leaf)) { continue }
            $seen[$k] = $true
            $text += "stage$KitTab$rel" + [Environment]::NewLine
        }
        [System.IO.File]::AppendAllText($j.File, $text)
        $j = Read-KitLayoutJournal $Top
    }
    $new = $j.UndoNew
    $stage = Join-Path $homeDir "undo-$new"
    $KitLayoutStopper.Done = 0
    $KitLayoutStopper.At = $StopAfter
    try {
        foreach ($rel in $j.Stage) {
            $src = Join-Path $Top $rel
            $dst = Join-Path $stage $rel
            if (-not (Test-Path -LiteralPath $src -PathType Leaf) -or (Test-Path -LiteralPath $dst)) { continue }
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
            Move-KitLayoutItem $src $dst
            Test-KitLayoutStop
        }
        # Every section back, newest first (a later start can add a section, e.g. a stopped update finished later). Run
        # again after a stop, a step already back is found back (its target is gone) and skipped.
        for ($sec = $j; $sec; ) {
            Undo-KitLayoutSteps $Top $sec
            $sec = if ($sec.Start -gt 0) { Read-KitLayoutJournal $Top $sec.Start } else { $null }
        }
        # What is left in home with no journal line goes to the top too, merged (Move-KitLayoutBack): player items made
        # after the move (an update's backup-*\, stay-on-version.txt, a new previous\<version>\ ...; old updaters look for
        # them at the top) and what the new version made inside its own folders (the staged own files are gone from them:
        # hookshot\built\ and hookshot\logs\ of a kit unzipped clean, never moved). Then home can go. Before the journal
        # leaves, so a stop here runs this again.
        foreach ($item in @(Get-ChildItem -LiteralPath $homeDir -Force -ErrorAction SilentlyContinue | Sort-Object Name)) {
            $n = $item.Name
            if (-not ($KitLayoutPlayerItems -contains $n -or $n -match $KitLayoutPlayerPattern -or ($item.PSIsContainer -and $KitOldDirs -contains $n))) { continue }
            Move-KitLayoutBack $Top (Join-Path $KitHomeName $n) $n
            Test-KitLayoutStop
        }
    } finally { $KitLayoutStopper.At = -1 }
    # The one delete: a top previous\<new>\ holds only the kit's own staged files of an earlier undo of the same version
    # (only while the stage is still in home: after a stop past its move, previous\<new>\ IS this undo's stage).
    $prevNew = Join-Path $Top "previous\$new"
    New-Item -ItemType Directory -Force -Path (Join-Path $Top 'previous') | Out-Null
    if (Test-Path -LiteralPath $stage) {
        if (Test-Path -LiteralPath $prevNew) { Remove-Item -LiteralPath $prevNew -Recurse -Force }
        Move-KitLayoutItem $stage $prevNew
    } elseif (-not (Test-Path -LiteralPath $prevNew)) { New-Item -ItemType Directory -Path $prevNew | Out-Null }
    Move-Item -LiteralPath $j.File -Destination (Join-Path $prevNew $KitLayoutJournal) -Force
    foreach ($d in (Join-Path $Top $KitToolsName), $homeDir) { Remove-KitLayoutEmpty $d }
    return $true
}
