# Tests for Tools\Add to Steam.bat (tools/release/kit/scripts/steam-shortcut.ps1, build-steam-launch-0143) and the
# update's retarget of a Steam entry whose kit folder is gone (update.ps1 -Tidy, Update-KitStartLinks).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\steam_shortcut_test.ps1
# No real Steam: the lists are made here byte by byte (by this test's own writer, not the script's), in a fake Steam
# folder (OOT_COOP_STEAM_DIR); "Steam is running" and the Enter key are injected. Never a copy of a real file.
# Exits 1 when a check fails.
$ErrorActionPreference = 'Stop'
$release = Split-Path -Parent $PSScriptRoot
$scripts = Join-Path $release 'kit\scripts'
. (Join-Path $scripts 'steam-shortcut.ps1')

$failed = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}
$utf8 = New-Object System.Text.UTF8Encoding $false
$q = [string][char]34
function Z([string]$S) { , ([byte[]]($utf8.GetBytes($S) + [byte[]]@(0))) }
# The binary fields (ValvePython/vdf's layout): 0x01 text, 0x02 number, 0x00 list ... 0x08.
function FStr([string]$K, [string]$V) { , ([byte[]]([byte[]]@(1) + (Z $K) + (Z $V))) }
function FInt([string]$K, [int]$V) { , ([byte[]]([byte[]]@(2) + (Z $K) + [BitConverter]::GetBytes([int32]$V))) }
function FMap([string]$K, [object[]]$Fields) {
    $b = [byte[]]@(0) + (Z $K)
    foreach ($f in $Fields) { $b += [byte[]]$f }
    , ([byte[]]($b + [byte[]]@(8)))
}
# One entry as Steam writes it when a game is added in its window (the field names of the references).
function Entry([string]$Key, [string]$Name, [string]$Exe, [int]$AppId = 123456) {
    FMap $Key @((FInt 'appid' $AppId), (FStr 'AppName' $Name), (FStr 'Exe' ($q + $Exe + $q)), (FStr 'StartDir' ($q + (Split-Path -Parent $Exe) + '\' + $q)),
        (FStr 'icon' ''), (FStr 'ShortcutPath' ''), (FStr 'LaunchOptions' ''), (FInt 'IsHidden' 0), (FInt 'AllowDesktopConfig' 1),
        (FInt 'AllowOverlay' 1), (FInt 'OpenVR' 0), (FInt 'Devkit' 0), (FStr 'DevkitGameID' ''), (FInt 'DevkitOverrideAppID' 0),
        (FInt 'LastPlayTime' 1700000000), (FStr 'FlatpakAppID' ''), (FMap 'tags' @(, (FStr '0' 'favorite'))))
}
function List([object[]]$Entries) {
    $b = [byte[]]@(0) + (Z 'shortcuts')
    foreach ($e in $Entries) { $b += [byte[]]$e }
    , ([byte[]]($b + [byte[]]@(8, 8)))
}
function Same([byte[]]$A, [byte[]]$B) { Test-SteamVdfSame $A $B }
function Contains([byte[]]$Hay, [byte[]]$Needle) {
    $h = [System.BitConverter]::ToString($Hay); $nd = [System.BitConverter]::ToString($Needle)
    return $h.Contains($nd)
}

$root = Join-Path ([System.IO.Path]::GetTempPath()) ('steam-sc-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
$kit = Join-Path $root 'My Games\Squadala'
New-Item -ItemType Directory -Force -Path $kit | Out-Null
$bat = Join-Path $kit 'Start Squadala.bat'
[System.IO.File]::WriteAllText($bat, '@echo off')
$ico = Join-Path $kit 'Squadala files\scripts\squadala.ico'
$script:n = 0
function New-Vdf($Bytes) {
    $script:n++
    $d = Join-Path $root "lists\$($script:n)\config"
    New-Item -ItemType Directory -Force -Path $d | Out-Null
    $f = Join-Path $d 'shortcuts.vdf'
    if ($null -ne $Bytes) { [System.IO.File]::WriteAllBytes($f, [byte[]]$Bytes) }
    return $f
}
function Read-Entries([string]$Vdf) { $l = (Read-SteamVdfBytes ([System.IO.File]::ReadAllBytes($Vdf))).Items[0].Value.Items; , $l.ToArray() }
function Untouched([string]$Vdf, [byte[]]$Before, [string]$What) {
    Check ((Same ([System.IO.File]::ReadAllBytes($Vdf)) $Before) -and -not (Test-Path -LiteralPath "$Vdf.squadala-bak") -and
        -not (Test-Path -LiteralPath "$Vdf.squadala-new")) "$($What): nothing written (the list as it was, no backup, no temp file)"
}
function Text($Entry, [string]$Name) { Get-SteamVdfText (Get-SteamVdfField $Entry $Name).Value }
function Num($Entry, [string]$Name) { [BitConverter]::ToInt32((Get-SteamVdfField $Entry $Name).Value, 0) }

try {
    Check ('{0:x8}' -f (Get-SteamShortcutCrc32 ([System.Text.Encoding]::ASCII.GetBytes('123456789'))) -eq 'cbf43926') 'CRC-32 check value of "123456789" (zlib.crc32)'
    $id = Get-SteamShortcutAppId ($q + $bat + $q) 'Squadala'
    Check (($id -band [uint32]2147483648) -ne 0 -and $id -eq (Get-SteamShortcutAppId ($q + $bat + $q) 'Squadala')) 'appid: top bit set, the same for the same start file'

    # --- No file yet (an account that never added a non-Steam game): made, one entry.
    $v = New-Vdf $null
    $r = Update-SteamShortcutList $v $kit $ico
    $e = Read-Entries $v
    Check ($r.Result -eq 'added' -and $e.Count -eq 1 -and (Get-SteamVdfText $e[0].Key) -eq '0' -and -not (Test-Path -LiteralPath "$v.squadala-bak")) "no file: made with one entry [$($r.Result) $($r.Why)]"
    $f = $e[0].Value
    Check ((Text $f 'exe') -eq ($q + $bat + $q) -and (Text $f 'StartDir') -eq ($q + $kit + '\' + $q) -and (Text $f 'AppName') -eq 'Squadala' -and
        (Text $f 'icon') -eq $ico) 'the entry: name Squadala, exe and StartDir quoted, the icon'
    Check ((Get-SteamVdfField $f 'AllowOverlay').Type -eq 2 -and (Num $f 'AllowOverlay') -eq 1 -and
        [BitConverter]::ToUInt32((Get-SteamVdfField $f 'appid').Value, 0) -eq $id -and (Get-SteamVdfField $f 'tags').Type -eq 0) 'the entry: overlay allowed, the stable appid, a tags list'
    $once = [System.IO.File]::ReadAllBytes($v)
    $r = Update-SteamShortcutList $v $kit $ico
    Check ($r.Result -eq 'already' -and (Same ([System.IO.File]::ReadAllBytes($v)) $once) -and (Read-Entries $v).Count -eq 1) 'second run: already there, still one entry, nothing written'

    # --- An empty file: no entries (steam-rom-manager reads it so); the empty file kept as the backup.
    $v = New-Vdf (New-Object byte[] 0)
    $r = Update-SteamShortcutList $v $kit $ico
    Check ($r.Result -eq 'added' -and (Read-Entries $v).Count -eq 1 -and (Test-Path -LiteralPath "$v.squadala-bak") -and (Get-Item -LiteralPath "$v.squadala-bak").Length -eq 0) "empty file: one entry, the backup made [$($r.Why)]"

    # --- One other game: kept byte for byte; the backup is the old file.
    $other = Entry '0' 'Other Game' 'D:\Games\Other\other.exe' 77
    $old = List @(, $other)
    $v = New-Vdf $old
    $r = Update-SteamShortcutList $v $kit $ico
    $new = [System.IO.File]::ReadAllBytes($v)
    $e = Read-Entries $v
    Check ($r.Result -eq 'added' -and $e.Count -eq 2 -and (Get-SteamVdfText $e[1].Key) -eq '1' -and (Contains $new $other) -and
        (Same ([System.IO.File]::ReadAllBytes("$v.squadala-bak")) $old)) "one other game: added as entry 1, the other's bytes as they were, backup = the old list [$($r.Why)]"
    Check (Same ([byte[]]$new[0..($old.Length - 3)]) ([byte[]]$old[0..($old.Length - 3)])) 'one other game: the new list starts with the old one byte for byte (ours appended)'

    # --- 20 games.
    $many = New-Object System.Collections.Generic.List[object]
    foreach ($i in 0..19) { $many.Add((Entry "$i" "Game $i" "C:\Games\g$i\game$i.exe" (1000 + $i))) }
    $old = List $many.ToArray()
    $v = New-Vdf $old
    $r = Update-SteamShortcutList $v $kit $ico
    $new = [System.IO.File]::ReadAllBytes($v)
    $e = Read-Entries $v
    $kept = @($many | Where-Object { Contains $new $_ }).Count
    Check ($r.Result -eq 'added' -and $e.Count -eq 21 -and (Get-SteamVdfText $e[20].Key) -eq '20' -and $kept -eq 20) "20 games: ours is entry 20, all 20 others byte for byte ($kept) [$($r.Why)]"

    # --- Already ours (as Steam writes it: "Exe"), among others.
    $old = List @((Entry '0' 'Other Game' 'D:\Games\Other\other.exe'), (Entry '1' 'Squadala' $bat))
    $v = New-Vdf $old
    $r = Update-SteamShortcutList $v $kit $ico
    Check ($r.Result -eq 'already') "already ours: already there [$($r.Result)]"
    Untouched $v $old 'already ours'

    # --- Ours at an old kit folder: that entry starts this kit, its name, appid and play time kept; the others as they were.
    $oldKit = 'C:\Old Place\Squadala-v0.14.2\Start Squadala.bat'
    $a = Entry '0' 'Other Game' 'D:\Games\Other\other.exe'; $c = Entry '2' 'Third' 'E:\t\t.exe'
    $old = List @($a, (Entry '1' 'My Squadala' $oldKit 4242), $c)
    $v = New-Vdf $old
    $r = Update-SteamShortcutList $v $kit $ico
    $new = [System.IO.File]::ReadAllBytes($v)
    $e = Read-Entries $v
    $f = $e[1].Value
    Check ($r.Result -eq 'retargeted' -and $e.Count -eq 3 -and (Get-SteamShortcutTarget $f) -eq $bat -and (Text $f 'StartDir') -eq ($q + $kit + '\' + $q) -and
        (Text $f 'AppName') -eq 'My Squadala' -and (Num $f 'appid') -eq 4242 -and (Num $f 'LastPlayTime') -eq 1700000000) "old kit folder: that entry starts this kit, name/appid/play time kept, no duplicate [$($r.Why)]"
    Check ((Contains $new $a) -and (Contains $new $c) -and (Same ([System.IO.File]::ReadAllBytes("$v.squadala-bak")) $old)) 'old kit folder: the other entries byte for byte, backup made'

    # --- Refused, nothing written: an unknown field type, a cut-off file, data after the end, not one shortcuts list, read-only.
    $u = FMap '0' @((FInt 'appid' 1), (FStr 'AppName' 'X'), ([byte[]]([byte[]]@(7) + (Z 'big') + [byte[]](1..8))))
    $good = List @(, (Entry '0' 'A' 'C:\a\a.exe'))
    $cases = [ordered]@{
        'unknown field type' = (List @((Entry '0' 'A' 'C:\a\a.exe'), $u))
        'cut-off file' = [byte[]]$good[0..($good.Length - 6)]
        'cut-off in a number' = [byte[]]([byte[]]@(0) + (Z 'shortcuts') + [byte[]]@(0) + (Z '0') + [byte[]]@(2) + (Z 'appid') + [byte[]]@(1, 2))
        'data after the end' = [byte[]]($good + [byte[]]@(1, 2, 3))
        'not one shortcuts list' = [byte[]]((FMap 'other' @(, (FStr 'a' 'b'))) + [byte[]]@(8))
    }
    foreach ($name in $cases.Keys) {
        $old = [byte[]]$cases[$name]
        $v = New-Vdf $old
        $r = Update-SteamShortcutList $v $kit $ico
        Check ($r.Result -eq 'refused' -and $r.Why -match 'not understood') "$($name): refused [$($r.Why)]"
        Untouched $v $old $name
    }
    $v = New-Vdf $good
    (Get-Item -LiteralPath $v).IsReadOnly = $true
    $r = Update-SteamShortcutList $v $kit $ico
    Check ($r.Result -eq 'refused' -and $r.Why -match 'read-only') "read-only list: refused [$($r.Why)]"
    Untouched $v $good 'read-only list'
    (Get-Item -LiteralPath $v).IsReadOnly = $false

    # --- A kit path with spaces, ' and letters outside ASCII: written as UTF-8, read back the same.
    $odd = Join-Path $root ("Jeux d'" + [char]0xE9 + 't' + [char]0xE9 + '\Squadala ' + [char]0xF1 + ' ' + [char]0x65E5 + [char]0x672C)
    New-Item -ItemType Directory -Force -Path $odd | Out-Null
    $oddBat = Join-Path $odd 'Start Squadala.bat'
    [System.IO.File]::WriteAllText($oddBat, '@echo off')
    $v = New-Vdf $good
    $r = Update-SteamShortcutList $v $odd ''
    $e = Read-Entries $v
    Check ($r.Result -eq 'added' -and (Get-SteamShortcutTarget $e[1].Value) -eq $oddBat -and
        (Contains ([System.IO.File]::ReadAllBytes($v)) $utf8.GetBytes($q + $oddBat + $q))) "path with spaces, ' and non-ASCII: the exe in UTF-8, read back the same [$($r.Why)]"

    # --- The helper: Steam found through OOT_COOP_STEAM_DIR; two accounts (and 0 / no config skipped); Steam running.
    $steam = Join-Path $root 'Steam Folder'
    foreach ($a in '111', '222') { New-Item -ItemType Directory -Force -Path (Join-Path $steam "userdata\$a\config") | Out-Null }
    New-Item -ItemType Directory -Force -Path (Join-Path $steam 'userdata\0\config'), (Join-Path $steam 'userdata\333') | Out-Null
    $l222 = List @(, (Entry '0' 'Other Game' 'D:\Games\Other\other.exe'))
    [System.IO.File]::WriteAllBytes((Join-Path $steam 'userdata\222\config\shortcuts.vdf'), $l222)
    $env:OOT_COOP_STEAM_DIR = $steam
    try {
        $lists = @(Get-SteamShortcutLists (Get-SteamShortcutSteamDir))
        Check ($lists.Count -eq 2 -and $lists[0] -like '*\111\config\shortcuts.vdf' -and $lists[1] -like '*\222\config\shortcuts.vdf') "two accounts: both lists, account 0 and one without config skipped [$($lists -join ', ')]"
        # Steam running and the player gives up (no answer): nothing written.
        $out = (Invoke-SteamShortcutAdd $kit $ico { $true } { $null } 6>&1 | Out-String)
        Check (-not (Test-Path -LiteralPath $lists[0]) -and (Same ([System.IO.File]::ReadAllBytes($lists[1])) $l222) -and $out -match 'Close Steam first' -and
            $out -match 'Add a Non-Steam Game') "Steam running, no answer: nothing written, the steps by hand [$($out.Trim() -replace '\s+', ' ')]"
        # Steam running, then closed after Enter: both accounts get it.
        $script:runs = 0
        $code = Invoke-SteamShortcutAdd $kit $ico { $script:runs++; $script:runs -lt 2 } { '' } 6>$null
        Check ($code -eq 0 -and $script:runs -eq 2 -and (Read-Entries $lists[0]).Count -eq 1 -and (Read-Entries $lists[1]).Count -eq 2) "Steam running, closed, Enter: re-checked, both accounts have the entry [code $code, checks $($script:runs)]"
        $b0 = [System.IO.File]::ReadAllBytes($lists[0]); $b1 = [System.IO.File]::ReadAllBytes($lists[1])
        $out = (Invoke-SteamShortcutAdd $kit $ico { $false } { '' } 6>&1 | Out-String)
        Check ($out -match 'account 1 of 2: Squadala is already there' -and $out -match 'account 2 of 2: Squadala is already there' -and
            (Same ([System.IO.File]::ReadAllBytes($lists[0])) $b0) -and (Same ([System.IO.File]::ReadAllBytes($lists[1])) $b1)) 'run again: already there for both, nothing written'
        Check ($out -notmatch '111|222') 'the helper never says the Steam account numbers'
        # A refused list: said, the others done, the steps by hand.
        [System.IO.File]::WriteAllBytes($lists[0], [byte[]]@(0, 1, 2))
        $out = (Invoke-SteamShortcutAdd $odd '' { $false } { '' } 6>&1 | Out-String)
        Check ($out -match 'account 1 of 2: nothing changed: not understood' -and $out -match 'account 2 of 2: Your Squadala entry in Steam now starts this kit folder' -and
            $out -match 'Add a Non-Steam Game') "one list not understood: said, the other done, steps by hand [$($out.Trim() -replace '\s+', ' ')]"
        # No Steam on this PC (no userdata): one line and the steps by hand.
        $env:OOT_COOP_STEAM_DIR = Join-Path $root 'no-steam'
        $out = (Invoke-SteamShortcutAdd $kit $ico { $false } { '' } 6>&1 | Out-String)
        Check ($out -match 'Steam is not installed' -and $out -match 'Add a Non-Steam Game' -and $out.Contains($bat)) 'no Steam: one line and the steps by hand'
        if (-not (Get-PSDrive -Name Q -ErrorAction SilentlyContinue)) {
            $env:OOT_COOP_STEAM_DIR = 'Q:\Steam'
            Check ((Get-SteamShortcutSteamDir) -eq '') 'Steam on a drive that is gone: no Steam'
        }
    } finally { Remove-Item env:OOT_COOP_STEAM_DIR -ErrorAction SilentlyContinue }

    # --- Retarget only (update.ps1 -Tidy): an entry whose kit is gone follows; one whose kit is there is left; never adds.
    $live = Join-Path $root 'Live Kit'
    New-Item -ItemType Directory -Force -Path $live | Out-Null
    [System.IO.File]::WriteAllText((Join-Path $live 'Start Squadala.bat'), '@echo off')
    $old = List @(, (Entry '0' 'Squadala' (Join-Path $live 'Start Squadala.bat')))
    $v = New-Vdf $old
    $r = Update-SteamShortcutList $v $kit $ico 'retarget'
    Check ($r.Result -eq 'none') "retarget: an entry of a kit that is still there is left [$($r.Result)]"
    Untouched $v $old 'retarget, other kit there'
    $old = List @(, (Entry '0' 'Other Game' 'D:\Games\Other\other.exe'))
    $v = New-Vdf $old
    $r = Update-SteamShortcutList $v $kit $ico 'retarget'
    Check ($r.Result -eq 'none') 'retarget: no entry of ours: nothing added'
    Untouched $v $old 'retarget, none of ours'
    $v = New-Vdf (List @(, (Entry '0' 'Squadala' (Join-Path $root 'Gone Kit\Start Squadala.bat'))))
    $r = Update-SteamShortcutList $v $kit $ico 'retarget'
    Check ($r.Result -eq 'retargeted' -and (Get-SteamShortcutTarget (Read-Entries $v)[0].Value) -eq $bat) "retarget: the entry of a gone kit starts this one [$($r.Why)]"
    Check ((Update-SteamShortcutList (Join-Path $root 'none\shortcuts.vdf') $kit $ico 'retarget').Result -eq 'none') 'retarget: no list: nothing made'
} finally {
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}
if ($failed) { Write-Host "$failed check(s) failed"; exit 1 }
Write-Host 'all steam shortcut checks passed'
