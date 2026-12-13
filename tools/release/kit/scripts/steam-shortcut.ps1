# Tools\Add to Steam.bat: puts Squadala in the Steam library as a non-Steam game (docs/setup.md "Start from Steam"), so
# a start from Steam gets what Steam gives a game it starts (overlay, screenshots, controller layouts, "playing").
# Steam's list of non-Steam games is userdata\<account>\config\shortcuts.vdf under the Steam folder named in the registry
# (HKCU\Software\Valve\Steam, SteamPath; never a guessed folder), one list per Steam account that signed in on this PC.
# Each list gets ONE entry: added, or an entry that starts a "Start Squadala.bat" elsewhere (an older kit folder) now
# starts this kit's; one that already starts this kit's: "already there", nothing written. Steam writes the list again
# when it closes, so Steam must be closed (asked; never closed for you). The list is kept as shortcuts.vdf.squadala-bak,
# the new one written beside it, read back and checked, then moved in place. Anything not understood (a field type not
# below, a list cut off or with data after its end, a list that does not read back to its own bytes): NOTHING is
# written and the steps by hand are printed. Dot-source it for its functions (tools\release\tests\steam_shortcut_test.ps1,
# update.ps1 -Tidy).
#
# The file format, from open references (no code taken from them; written here from what they describe):
# - Binary KeyValues: ValvePython/vdf (MIT), vdf/__init__.py binary_load and _binary_dump_gen: a field is a type byte,
#   its name (UTF-8, ended by a 0 byte) and its value; 0x00 = a nested list of fields ended by 0x08, 0x01 = text (UTF-8,
#   ended by a 0 byte), 0x02 = a 32-bit little-endian number; the whole file is a list of fields ended by 0x08 (so
#   shortcuts.vdf ends 0x08 0x08). Other type bytes exist in that format (float, 64-bit, ...): never in this file per the
#   next reference, so here they are "not understood".
# - shortcuts.vdf: tirish/steam-shortcut-editor (MIT), README "Data Contract" and lib/parser.js, lib/writer.js: one list
#   "shortcuts" whose entries are lists named "0", "1", ...; types object, string, int only; exe and StartDir in
#   quotes (StartDir as "<folder>\"), icon, IsHidden, AllowDesktopConfig, OpenVR, LastPlayTime, tags (a list); an
#   empty file is no entries (SteamGridDB/steam-rom-manager, src/lib/vdf-shortcuts-file.ts read()).
# - Field names and the entry's appid: SteamGridDB/steam-rom-manager (GPL-3.0), src/lib/vdf-shortcuts-file.ts (appid,
#   appname, exe, StartDir, LaunchOptions, icon, tags; IsHidden, AllowOverlay, LastPlayTime; Steam itself writes
#   "AppName" and "Exe", so names are matched without case) and src/lib/helpers/steam/generate-app-id.ts
#   generateShortcutId: crc32(exe + appname) with the top bit set, as a 32-bit number.
$script:SteamShortcutBat = 'Start Squadala.bat'
$script:SteamShortcutName = 'Squadala'

# The steps by hand (also when this helper cannot do it).
function Get-SteamShortcutManual([string]$KitTop) {
    @('To add it by hand: in Steam, Games > Add a Non-Steam Game to My Library > Browse, pick',
      "  $(Join-Path $KitTop $script:SteamShortcutBat)",
      '  then Add Selected Programs. Start Squadala from your Steam library (docs\SETUP.md, "Start from Steam").')
}

# ---- Binary KeyValues: read and write without losing a byte ----
# A list: @{ Items = List of @{ Type; Key = byte[]; Value } }: Value is a list (0x00), byte[] without its 0 (0x01) or the
# 4 bytes (0x02). Throws "not understood: ..." on anything else.
function Read-SteamVdfBytes([byte[]]$Bytes) {
    $st = @{ B = $Bytes; P = 0 }
    $root = Read-SteamVdfList $st 0
    if ($st.P -ne $Bytes.Length) { throw "not understood: data after the end (byte $($st.P) of $($Bytes.Length))" }
    return $root
}
function Read-SteamVdfZ($St) {
    $i = [Array]::IndexOf($St.B, [byte]0, $St.P)
    if ($i -lt 0) { throw 'not understood: the file is cut off (a name or text has no end)' }
    $n = $i - $St.P
    $out = New-Object byte[] $n
    if ($n) { [Array]::Copy($St.B, $St.P, $out, 0, $n) }
    $St.P = $i + 1
    return ,$out
}
function Read-SteamVdfList($St, [int]$Depth) {
    if ($Depth -gt 32) { throw 'not understood: lists nested too deep' }
    $items = New-Object System.Collections.Generic.List[object]
    while ($true) {
        if ($St.P -ge $St.B.Length) { throw 'not understood: the file is cut off (a list has no end)' }
        $t = $St.B[$St.P]; $St.P++
        if ($t -eq 8) { return @{ Items = $items } }
        $key = Read-SteamVdfZ $St
        switch ($t) {
            0 { $v = Read-SteamVdfList $St ($Depth + 1) }
            1 { $v = Read-SteamVdfZ $St }
            2 {
                if ($St.P + 4 -gt $St.B.Length) { throw 'not understood: the file is cut off (a number)' }
                $v = New-Object byte[] 4; [Array]::Copy($St.B, $St.P, $v, 0, 4); $St.P += 4
            }
            default { throw ("not understood: field type 0x{0:x2} at byte {1}" -f $t, ($St.P - 1)) }
        }
        $items.Add(@{ Type = [byte]$t; Key = $key; Value = $v })
    }
}
function Write-SteamVdfList($List, [System.IO.MemoryStream]$Ms) {
    foreach ($it in $List.Items) {
        $Ms.WriteByte($it.Type)
        $Ms.Write($it.Key, 0, $it.Key.Length); $Ms.WriteByte(0)
        switch ($it.Type) {
            0 { Write-SteamVdfList $it.Value $Ms }
            1 { $Ms.Write($it.Value, 0, $it.Value.Length); $Ms.WriteByte(0) }
            2 { $Ms.Write($it.Value, 0, 4) }
        }
    }
    $Ms.WriteByte(8)
}
function Write-SteamVdfBytes($List) {
    $ms = New-Object System.IO.MemoryStream
    Write-SteamVdfList $List $ms
    return ,$ms.ToArray()
}
function Get-SteamVdfText([byte[]]$B) { [System.Text.Encoding]::UTF8.GetString($B) }
function Get-SteamVdfField($Entry, [string]$Name) {
    foreach ($it in $Entry.Items) { if ((Get-SteamVdfText $it.Key) -ieq $Name) { return $it } }
    return $null
}
function Set-SteamVdfText($Entry, [string]$Name, [string]$Text) {
    $b = [System.Text.Encoding]::UTF8.GetBytes($Text)
    $it = Get-SteamVdfField $Entry $Name
    if ($it) {
        if ($it.Type -ne 1) { throw "not understood: the entry's $Name is not text" }
        $it.Value = $b
    } else { $Entry.Items.Add(@{ Type = [byte]1; Key = [System.Text.Encoding]::UTF8.GetBytes($Name); Value = $b }) }
}
function New-SteamVdfItem([byte]$Type, [string]$Key, $Value) {
    $v = switch ($Type) {
        1 { , [System.Text.Encoding]::UTF8.GetBytes([string]$Value) }
        2 { , [BitConverter]::GetBytes([uint32]$Value) }
        default { $Value }
    }
    @{ Type = $Type; Key = [System.Text.Encoding]::UTF8.GetBytes($Key); Value = $v }
}
function Test-SteamVdfSame([byte[]]$A, [byte[]]$B) {
    if ($A.Length -ne $B.Length) { return $false }
    for ($i = 0; $i -lt $A.Length; $i++) { if ($A[$i] -ne $B[$i]) { return $false } }
    return $true
}

# CRC-32 (IEEE, the one zlib and steam-rom-manager's crc32 use; check value of "123456789" is 0xCBF43926).
function Get-SteamShortcutCrc32([byte[]]$Bytes) {
    [uint32]$c = [uint32]::MaxValue
    foreach ($b in $Bytes) {
        $c = $c -bxor $b
        for ($k = 0; $k -lt 8; $k++) {
            if ($c -band 1) { $c = [uint32](($c -shr 1) -bxor [uint32]3988292384) } else { $c = [uint32]($c -shr 1) }
        }
    }
    return [uint32]($c -bxor [uint32]::MaxValue)
}
# The appid steam-rom-manager gives a shortcut (generateShortcutId): stable for the same start file and name.
function Get-SteamShortcutAppId([string]$Exe, [string]$Name) {
    return [uint32]((Get-SteamShortcutCrc32 ([System.Text.Encoding]::UTF8.GetBytes($Exe + $Name))) -bor [uint32]2147483648)
}

# The start file an entry runs (its exe, quotes off), or ''.
function Get-SteamShortcutTarget($Entry) {
    $e = Get-SteamVdfField $Entry 'exe'
    if (-not $e -or $e.Type -ne 1) { return '' }
    return (Get-SteamVdfText $e.Value).Trim().Trim('"')
}
function Test-SteamShortcutSamePath([string]$A, [string]$B) {
    try { $a1 = [System.IO.Path]::GetFullPath($A); $b1 = [System.IO.Path]::GetFullPath($B) } catch { return $false }
    return $a1.Equals($b1, [StringComparison]::OrdinalIgnoreCase)
}

# One Steam list. $Mode: 'add' (Tools\Add to Steam.bat: add or retarget) or 'retarget' (update.ps1 -Tidy: only an entry
# whose kit folder is gone now starts this kit's; never adds). Returns @{ Result = added|retargeted|already|none|refused;
# Why = text }. Nothing is written unless the result is added or retargeted.
function Update-SteamShortcutList([string]$Vdf, [string]$KitTop, [string]$Icon, [string]$Mode = 'add') {
    $bat = Join-Path $KitTop $script:SteamShortcutBat
    try {
        $had = Test-Path -LiteralPath $Vdf -PathType Leaf
        if (-not $had -and $Mode -ne 'add') { return @{ Result = 'none'; Why = 'no list' } }
        if ($had -and (Get-Item -LiteralPath $Vdf -Force).IsReadOnly) { return @{ Result = 'refused'; Why = 'the list is read-only' } }
        [byte[]]$old = if ($had) { [System.IO.File]::ReadAllBytes($Vdf) } else { New-Object byte[] 0 }
        if ($old.Length -eq 0) {
            $root = @{ Items = New-Object System.Collections.Generic.List[object] }
            $root.Items.Add((New-SteamVdfItem 0 'shortcuts' @{ Items = New-Object System.Collections.Generic.List[object] }))
        } else {
            $root = Read-SteamVdfBytes $old
            if (-not (Test-SteamVdfSame (Write-SteamVdfBytes $root) $old)) { return @{ Result = 'refused'; Why = 'not understood: the list does not read back to its own bytes' } }
        }
        if ($root.Items.Count -ne 1 -or $root.Items[0].Type -ne 0 -or (Get-SteamVdfText $root.Items[0].Key) -ine 'shortcuts') {
            return @{ Result = 'refused'; Why = 'not understood: the file is not one "shortcuts" list' }
        }
        $list = $root.Items[0].Value
        foreach ($it in $list.Items) { if ($it.Type -ne 0) { return @{ Result = 'refused'; Why = 'not understood: an entry is not a list' } } }
        $before = New-Object System.Collections.Generic.List[object]
        foreach ($it in $list.Items) { $before.Add((Write-SteamVdfBytes $it.Value)) }
        $ours = @()
        for ($i = 0; $i -lt $list.Items.Count; $i++) {
            $t = Get-SteamShortcutTarget $list.Items[$i].Value
            if ($t -and (Split-Path -Leaf $t) -ieq $script:SteamShortcutBat) { $ours += $i }
        }
        foreach ($i in $ours) {
            if (Test-SteamShortcutSamePath (Get-SteamShortcutTarget $list.Items[$i].Value) $bat) { return @{ Result = 'already'; Why = '' } }
        }
        $exe = '"' + $bat + '"'
        $dir = '"' + $KitTop.TrimEnd('\') + '\"'
        $changed = -1
        if ($Mode -eq 'retarget') {
            foreach ($i in $ours) {
                $t = Get-SteamShortcutTarget $list.Items[$i].Value
                try { $gone = -not (Test-Path -LiteralPath $t) } catch { $gone = $false }
                if ($gone) { $changed = $i; break }
            }
            if ($changed -lt 0) { return @{ Result = 'none'; Why = '' } }
        } elseif ($ours.Count) {
            $changed = $ours[0]
        }
        if ($changed -ge 0) {
            $e = $list.Items[$changed].Value
            Set-SteamVdfText $e 'exe' $exe
            Set-SteamVdfText $e 'StartDir' $dir
            if ($Icon) { Set-SteamVdfText $e 'icon' $Icon }
            $result = 'retargeted'
        } else {
            $n = 0
            foreach ($it in $list.Items) { $k = Get-SteamVdfText $it.Key; if ($k -match '^\d{1,6}$' -and [int]$k -ge $n) { $n = [int]$k + 1 } }
            $e = @{ Items = New-Object System.Collections.Generic.List[object] }
            foreach ($f in @(
                    @(2, 'appid', (Get-SteamShortcutAppId $exe $script:SteamShortcutName)), @(1, 'AppName', $script:SteamShortcutName),
                    @(1, 'Exe', $exe), @(1, 'StartDir', $dir), @(1, 'icon', $Icon), @(1, 'LaunchOptions', ''),
                    @(2, 'IsHidden', 0), @(2, 'AllowDesktopConfig', 1), @(2, 'AllowOverlay', 1), @(2, 'OpenVR', 0),
                    @(2, 'LastPlayTime', 0))) {
                $e.Items.Add((New-SteamVdfItem ([byte]$f[0]) $f[1] $f[2]))
            }
            $e.Items.Add((New-SteamVdfItem 0 'tags' @{ Items = New-Object System.Collections.Generic.List[object] }))
            $list.Items.Add((New-SteamVdfItem 0 "$n" $e))
            $result = 'added'
        }
        [byte[]]$new = Write-SteamVdfBytes $root
        # Proof before any write: the new list reads back, every other entry byte for byte as it was, ours starts this kit.
        $check = Read-SteamVdfBytes $new
        $cl = $check.Items[0].Value
        $want = if ($result -eq 'added') { $before.Count + 1 } else { $before.Count }
        if ($cl.Items.Count -ne $want) { return @{ Result = 'refused'; Why = 'not understood: the new list has the wrong number of entries' } }
        $mine = if ($result -eq 'added') { $want - 1 } else { $changed }
        for ($i = 0; $i -lt $before.Count; $i++) {
            if ($i -eq $mine) { continue }
            if (-not (Test-SteamVdfSame (Write-SteamVdfBytes $cl.Items[$i].Value) $before[$i])) { return @{ Result = 'refused'; Why = 'not understood: another entry would change' } }
        }
        if (-not (Test-SteamShortcutSamePath (Get-SteamShortcutTarget $cl.Items[$mine].Value) $bat)) { return @{ Result = 'refused'; Why = 'not understood: the new entry does not start this kit' } }
        $tmp = "$Vdf.squadala-new"
        try {
            if ($had) { Copy-Item -LiteralPath $Vdf -Destination "$Vdf.squadala-bak" -Force -ErrorAction Stop }
            [System.IO.File]::WriteAllBytes($tmp, $new)
            if (-not (Test-SteamVdfSame ([System.IO.File]::ReadAllBytes($tmp)) $new)) { throw 'the new list did not read back' }
            Move-Item -LiteralPath $tmp -Destination $Vdf -Force -ErrorAction Stop
        } catch {
            Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
            return @{ Result = 'refused'; Why = "could not write: $($_.Exception.Message)" }
        }
        return @{ Result = $result; Why = '' }
    } catch {
        return @{ Result = 'refused'; Why = "$($_.Exception.Message)" }
    }
}

# The Steam folder from the registry (or OOT_COOP_STEAM_DIR, tests), '' when there is none (or its drive is gone).
function Get-SteamShortcutSteamDir {
    $steam = $env:OOT_COOP_STEAM_DIR
    if (-not $steam) {
        try { $steam = (Get-ItemProperty -LiteralPath 'HKCU:\Software\Valve\Steam' -ErrorAction Stop).SteamPath } catch { return '' }
    }
    if (-not $steam) { return '' }
    if ($steam -match '^([A-Za-z]):' -and -not (Get-PSDrive -Name $Matches[1] -PSProvider FileSystem -ErrorAction SilentlyContinue)) { return '' }
    try { $steam = [System.IO.Path]::GetFullPath($steam) } catch { return '' }
    if (-not (Test-Path -LiteralPath (Join-Path $steam 'userdata') -PathType Container)) { return '' }
    return $steam
}
# Each Steam account that signed in here (userdata\<number>\config; 0 is no account): its list's path (it may not exist yet).
function Get-SteamShortcutLists([string]$Steam) {
    @(Get-ChildItem -LiteralPath (Join-Path $Steam 'userdata') -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^\d+$' -and $_.Name -ne '0' -and (Test-Path -LiteralPath (Join-Path $_.FullName 'config') -PathType Container) } |
        Sort-Object Name | ForEach-Object { Join-Path $_.FullName 'config\shortcuts.vdf' })
}

# The helper. $SteamRunning, $ReadLine: injected by the tests. Returns the exit code (0 when every list has the entry).
function Invoke-SteamShortcutAdd([string]$KitTop, [string]$Icon,
        [scriptblock]$SteamRunning = { [bool](Get-Process -Name 'steam' -ErrorAction SilentlyContinue) },
        [scriptblock]$ReadLine = { Read-Host }) {
    $manual = Get-SteamShortcutManual $KitTop
    $steam = Get-SteamShortcutSteamDir
    $lists = if ($steam) { @(Get-SteamShortcutLists $steam) } else { @() }
    if (-not $lists.Count) {
        Write-Host $(if ($steam) { 'Steam has no account signed in on this PC yet: sign in to Steam once, close it, then run this again.' } else { 'Steam is not installed on this PC (or was never started).' })
        $manual | ForEach-Object { Write-Host $_ }
        return 1
    }
    while ($true) {
        $on = $false
        try { $on = [bool](& $SteamRunning) } catch { $on = $true }
        if (-not $on) { break }
        Write-Host 'Close Steam first (Steam > Exit; closing its window is not enough), then press Enter.' -ForegroundColor Yellow
        $line = $null
        try { $line = & $ReadLine } catch { $line = $null }
        if ($null -eq $line) { Write-Host 'Nothing changed.'; $manual | ForEach-Object { Write-Host $_ }; return 1 }
    }
    $bad = 0
    for ($i = 0; $i -lt $lists.Count; $i++) {
        $who = if ($lists.Count -gt 1) { "Steam account $($i + 1) of $($lists.Count): " } else { '' }
        $r = Update-SteamShortcutList $lists[$i] $KitTop $Icon 'add'
        switch ($r.Result) {
            'added' { Write-Host "$($who)Squadala added to your Steam library." -ForegroundColor Green }
            'retargeted' { Write-Host "$($who)Your Squadala entry in Steam now starts this kit folder." -ForegroundColor Green }
            'already' { Write-Host "$($who)Squadala is already there (it starts this kit folder): nothing changed." }
            default { $bad++; Write-Host "$($who)nothing changed: $($r.Why)" -ForegroundColor Yellow }
        }
    }
    if ($bad) { $manual | ForEach-Object { Write-Host $_ }; return 1 }
    Write-Host 'Start Steam: Squadala is in your library. Start it from there for the Steam overlay (Shift+Tab) and screenshots (F12).'
    return 0
}

if ($MyInvocation.InvocationName -eq '.') { return }   # (dot-sourced: the functions only)

$home_ = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'kit-layout.ps1')
$top = Resolve-KitTop $home_
$code = 1
try {
    $code = Invoke-SteamShortcutAdd $top (Join-Path $PSScriptRoot 'squadala.ico')
} catch {
    Write-Host "Add to Steam stopped: $($_.Exception.Message)" -ForegroundColor Yellow
    Get-SteamShortcutManual $top | ForEach-Object { Write-Host $_ }
}
exit $code
