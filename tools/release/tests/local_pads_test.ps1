# Tests for the local co-op controller claim (tools/release/kit/scripts/local-pads.ps1, design-local-coop-layouts phase 3).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\local_pads_test.ps1
# No controller and no game: the key is the game's (hookshot patch 0050 pad_sdl.c pad_number_key, vectors worked out
# with the same FNV-1a, start 1469598103934665603 as host/pad_numbers.h has it), the table functions on a fake byte[]
# table, the Problems for each fake pad count, each player's controller at a start, and the files it is written to.
# Exits 1 when a check fails.
$ErrorActionPreference = 'Stop'
$release = Split-Path -Parent $PSScriptRoot
$scripts = Join-Path $release 'kit\scripts'
. (Join-Path $scripts 'local-coop.ps1')
Initialize-KitLocalPads

$failed = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}
function Hex([uint64]$k) { Get-KitLocalPadText $k }

$root = Join-Path $env:TEMP "oot-local-pads-test-$PID"
$kit = Join-Path $root 'kit'
New-Item -ItemType Directory -Force -Path $kit | Out-Null
try {
    # --- The key (pad_number_key) ---
    $a = [KitPads]::Hash([System.Text.Encoding]::ASCII.GetBytes('a'))
    Check ((Hex $a) -eq '44bd8ad473cd9906') "FNV-1a from the game's start: 'a' -> $(Hex $a)"
    $pk = [KitPads]::PathKey('HID#VID_045E&PID_0B13&IG_00#7&1a2b3c4d&0&0000')
    Check ((Hex $pk) -eq 'cc435cdf942bb18d') "a path's key ('path' + path + twins 0) -> $(Hex $pk)"
    $nb = [KitPads]::Base([byte[]]@(), [System.Text.Encoding]::UTF8.GetBytes('Xbox Controller'), 0x045e, 0x0b13, 0)
    $twins = [KitPads]::Keys([uint64[]]@($nb, $nb))
    Check ((Hex $twins[0]) -eq '00fa641f955e9d97' -and (Hex $twins[1]) -eq '60ffb8173f28e106') "no path: 'pad' + name + USB ids + index; two of one model: the second counts 1 ($(Hex $twins[0]), $(Hex $twins[1]))"
    # Longshot 4 (the builder's pads: no path, index -1, name cut to 127 bytes on a character's edge)
    $xb = [System.Text.Encoding]::UTF8.GetBytes('Xbox Controller')
    $bb = [KitPads]::BuilderBase($xb, 0x045e, 0x0b13)
    Check ($bb -eq [KitPads]::Base($null, $xb, 0x045e, 0x0b13, -1) -and $bb -ne $nb) "Longshot 4: the no-path key with index -1 ($(Hex $bb))"
    $long = [System.Text.Encoding]::UTF8.GetBytes(('a' * 126) + [char]0xe9 + 'b')   # (the e9 takes bytes 126-127: cut before it)
    $cut = [KitPads]::BuilderName($long)
    Check ($cut.Length -eq 126 -and [KitPads]::BuilderBase($long, 1, 2) -eq [KitPads]::Base($null, $cut, 1, 2, -1) -and [KitPads]::BuilderName($xb).Length -eq 15) 'Longshot 4: a name over 127 bytes cut as the builder cuts it'

    # --- The table (pad_numbers.h on a fake byte[]) ---
    $t = New-Object byte[] ([KitPads]::Size)
    Check ([KitPads]::Size -eq 648 -and [KitPads]::Ready($t) -eq 0 -and [BitConverter]::ToUInt32($t, 0) -eq 0x50414431) 'a fresh table: 648 bytes, magic PAD1'
    $launcher = [KitPads]::Join($t, 100, $null)
    $game1 = [KitPads]::Join($t, 200, $null)
    Check ($launcher -eq 0 -and $game1 -eq 1 -and [KitPads]::Join($t, 100, $null) -eq 0) 'join: a slot each, the same slot again'
    $k1 = [uint64]0x1111; $k2 = [uint64]0x2222; $k3 = [uint64]0x3333
    $n2 = [KitPads]::Take($t, $launcher, $k2); $n1 = [KitPads]::Take($t, $launcher, $k1)
    Check ($n2 -eq 1 -and $n1 -eq 2) "the launcher claims player 1's pad then player 2's: numbers $n2, $n1"
    Check ([BitConverter]::ToUInt64($t, 136) -eq $k2 -and [BitConverter]::ToInt32($t, 144) -eq 1) 'the first entry at offset 136 (key, number)'
    $g3 = [KitPads]::Take($t, $game1, $k3); $g2 = [KitPads]::Take($t, $game1, $k2); $g1 = [KitPads]::Take($t, $game1, $k1)
    Check ($g3 -eq 3 -and $g2 -eq 1 -and $g1 -eq 2) "a game opening the pads in another order gets the claimed numbers ($g2, $g1) and the next for the other ($g3)"
    Check ([KitPads]::HeldByOthers($t, $k1, 100) -eq 1 -and [KitPads]::HeldByOthers($t, 0x9999, 100) -eq 0) 'held by a game: yes for a claimed pad the game has, no for a key nobody has'
    [KitPads]::Leave($t, $launcher)
    Check ([KitPads]::Pid($t, 0) -eq 0 -and [KitPads]::Take($t, $game1, $k1) -eq 2) 'the launcher leaves: the game keeps its numbers'
    $dead = [KitPads]::Join($t, 300, [Func[uint32, bool]] { param($x) $x -ne 200 })
    Check ($dead -eq 0 -and [KitPads]::Pid($t, 1) -eq 0 -and [KitPads]::HeldByOthers($t, $k1, 300) -eq 0) 'a game that is gone is cleared at the next join'

    # --- Problems for each fake pad count (3 players: keyboard, a saved pad, none saved) ---
    $pa = @{ Key = 'aaaaaaaaaaaaaaaa'; Name = 'Pad A' }; $pb = @{ Key = 'bbbbbbbbbbbbbbbb'; Name = 'Pad B' }; $pc = @{ Key = 'cccccccccccccccc'; Name = 'Pad C' }
    $saved = @('keyboard', 'bbbbbbbbbbbbbbbb', '')
    $p0 = @(Get-KitLocalPadProblems 3 $saved @())
    Check (($p0 -join '|') -eq "Player 2's controller is not plugged in.|Player 2 has no controller.|Player 3 has no controller.") "0 pads: $($p0 -join ' ')"
    $p1 = @(Get-KitLocalPadProblems 3 $saved @($pb))
    Check (($p1 -join '|') -eq 'Player 3 has no controller.') "1 pad: $($p1 -join ' ')"
    $p2 = @(Get-KitLocalPadProblems 3 $saved @($pa, $pb))
    Check ($p2.Count -eq 0) '2 pads: no Problems'
    Check (@(Get-KitLocalPadProblems 3 $saved $null).Count -eq 0) 'pads that cannot be listed: no Problems'
    $dup = @(Get-KitLocalPadProblems 2 @('aaaaaaaaaaaaaaaa', 'aaaaaaaaaaaaaaaa') @($pa, $pb))
    Check (($dup -join '|') -eq 'Player 1 and player 2 have the same controller.') "the same pad twice: $($dup -join ' ')"

    # --- Each player's controller ---
    $r = Resolve-KitLocalPads 3 @('', 'cccccccccccccccc', '') @($pa, $pb, $pc)
    Check (($r -join ',') -eq 'aaaaaaaaaaaaaaaa,cccccccccccccccc,bbbbbbbbbbbbbbbb') "a claim stays, the others take the next free pad: $($r -join ',')"
    $r = Resolve-KitLocalPads 3 @('keyboard', '', '3') $null
    Check (($r -join ',') -eq 'keyboard,1,3') "no list (claim by order): keyboard, the lowest free number, a saved number: $($r -join ',')"
    # --- The setup window's controller list (Get-KitLocalPadItems; rc-0144-4: a saved controller not listed is kept) ---
    $it = Get-KitLocalPadItems 2 @($pa, $pb) '2'
    Check ($it.Values[$it.Index] -eq 'bbbbbbbbbbbbbbbb' -and $it.Values -notcontains 'keyboard') "setup list: a saved number is that listed pad's key; keyboard is player 1's only ($($it.Values[$it.Index]))"
    $it = Get-KitLocalPadItems 2 @() '1'
    Check ($it.Values[$it.Index] -eq '1' -and $it.Items[$it.Index] -match 'not plugged in') "setup list (rc-0144-4): saved controller 1 with no controller listed stays chosen, so Start saves it again ($($it.Items[$it.Index]))"
    $it = Get-KitLocalPadItems 2 @($pa) 'cccccccccccccccc'
    Check ($it.Values[$it.Index] -eq 'cccccccccccccccc') 'setup list: a saved key not plugged in stays chosen'
    $it = Get-KitLocalPadItems 1 @($pa) 'keyboard'
    Check ($it.Values[$it.Index] -eq 'keyboard' -and $it.Values.Count -eq 3) 'setup list: player 1 keyboard; nothing added'
    $it = Get-KitLocalPadItems 2 $null '3'
    Check ($it.Values[$it.Index] -eq '3' -and $it.Values.Count -eq 5) 'setup list: no list: controller 1-4 by number'
    $it = Get-KitLocalPadItems 2 @($pa) ''
    Check ($it.Index -eq 0 -and $it.Values.Count -eq 2) 'setup list: nothing saved: Press A or B'

    # --- A start: saved in coop-options.ini, claimed in the table, written for each game ---
    $script:KitLocalPadsFake = @($pa, $pb)
    $script:KitLocalSetupLooks = $null
    $null = Save-KitLocalSetup $kit @{ Players = 2; Layout = 'auto'; Monitors = @(); Share = 'side'; Fit = 'fill'; Looks = @(); Pads = @('keyboard', 'bbbbbbbbbbbbbbbb', 'aaaaaaaaaaaaaaaa') }
    $ini = [System.IO.File]::ReadAllText((Join-Path $kit 'coop-options.ini'))
    Check ($ini -match '(?m)^local_pads = keyboard,bbbbbbbbbbbbbbbb\r?$') 'Start saves local_pads (the players in play only, keys not paths)'
    Check ((@((Get-KitLocalChoice $kit).Pads) -join ',') -eq 'keyboard,bbbbbbbbbbbbbbbb') 'local_pads read back'
    $fake = New-Object byte[] ([KitPads]::Size)
    $script:KitLocalPadTable = { , $fake }
    $nums = @(Lock-KitLocalPads $kit 2)
    Check (($nums -join ',') -eq '0,1' -and [KitPads]::HeldByOthers($fake, [Convert]::ToUInt64('bbbbbbbbbbbbbbbb', 16), 1) -eq 1) "the start: player 1 keyboard (0), player 2's pad held in the table as number 1 ($($nums -join ','))"
    $script:KitLocalPadHeld = $null
    $skip = @(Lock-KitLocalPads $kit 2 -Skip1)
    Check (($skip -join ',') -eq '-1,1') "-Skip1: player 1 not claimed, player 2 is ($($skip -join ','))"
    # (fix-local-pad-assign-0151: a running game 1 is told player 1's claimed controller, on v3 and Longshot 4: with player 1
    # on the keyboard here player 2's pad is number 1, the "controller 1" game 1 took when it asked for the start)
    Check ((ConvertTo-KitLocalPad1 $nums[0]) -eq 'none' -and (ConvertTo-KitLocalPad1 2) -eq '2' -and (ConvertTo-KitLocalPad1 -1) -eq '' -and (ConvertTo-KitLocalPad1 9) -eq '') 'pad1: 0 = none (keyboard), N, nothing claimed = no line'
    foreach ($f in 'Add-KitLocalCoopV4', 'Add-KitLocalCoop') {
        $src = (Get-Command $f).Definition
        Check ($src -notmatch 'Lock-KitLocalPads[^\r\n]*-Skip1' -and $src -match '\$script:KitLocalPad1 = ConvertTo-KitLocalPad1 @\(\$script:KitLocalPadNumbers\)\[0\]' -and
            $src -match '\$script:KitLocalPad1 = ''''' -and $src -match 'Get-KitLocalPad1Line') "${f}: player 1 claimed, its number in the result file"
    }
    $rf = Join-Path $root 'start-result.txt'
    $script:KitLocalPad1 = 'none'
    Write-KitLocalWorking $rf 'Starting game 2...'
    $w = [System.IO.File]::ReadAllText($rf)
    Check ($w -eq "working=Starting game 2...`r`npad1=none`r`n") 'the working line carries pad1'
    $script:KitLocalPad1 = ''
    Write-KitLocalWorking $rf 'Starting game 2...'
    Check ([System.IO.File]::ReadAllText($rf) -eq "working=Starting game 2...`r`n") 'nothing claimed: the working line alone, as before'
    # (Longshot 4 claims as Longshot 0.13 does, with the builder's keys; game 1 lost at a start: the launcher lets go at once)
    foreach ($f in 'Start-KitLocalCoopV4', 'Add-KitLocalCoopV4') {
        $src = (Get-Command $f).Definition
        Check ($src -match 'Lock-KitLocalPads \$Kit \$Players\)' -and $src -match '-V4 -Pad \$script:KitLocalPadNumbers\[\$p - 1\]' -and $src -match 'Unlock-KitLocalPads \$Kit') "Longshot 4 ${f}: claims, writes each player's number, lets go"
    }
    Check ((Get-Command Start-KitLocalCoopV4).Definition -match 'KitLocalClosed = @\(1\)\s+Unlock-KitLocalPads \$Kit 0[^
]*\s+return @\(\)') 'Longshot 4 start, game 1 lost: Unlock before the early return'
    $sd = Join-Path $root 'sdl'; $vd = Join-Path $sd 'ver'; $gd = Join-Path $sd 'game'
    New-Item -ItemType Directory -Force -Path $vd, $gd | Out-Null
    [System.IO.File]::WriteAllText((Join-Path $gd 'SDL3.dll'), '')
    $d1 = Get-KitLocalV4PadDir ([pscustomobject]@{ Version = $vd; GameDir = $gd })
    [System.IO.File]::WriteAllText((Join-Path $vd 'SDL3.dll'), '')
    $d2 = Get-KitLocalV4PadDir ([pscustomobject]@{ Version = $vd; GameDir = $gd })
    Check ($d1 -eq $gd -and $d2 -eq $vd) "Longshot 4: the SDL3 beside the builder first, else the game folder's"
    Unlock-KitLocalPads $kit 0
    Check ($null -eq $script:KitLocalPadHeld -and [KitPads]::HeldByOthers($fake, [Convert]::ToUInt64('bbbbbbbbbbbbbbbb', 16), 1) -eq 0) 'Unlock 0 s: the launcher leaves the table at once (its claim gone)'
    $inst = Join-Path $root 'p2'
    New-Item -ItemType Directory -Force -Path $inst | Out-Null
    [System.IO.File]::WriteAllText((Join-Path $inst 'coop-player.ini'), "LICHII_COOP_PAD = 2`r`n")
    Write-KitLocalPlayer $inst $kit 2 27560 'pw' 0 -V4 -Pad $nums[1]
    Check ((Get-KitLocalIniValue ([System.IO.File]::ReadAllText((Join-Path $inst 'coop-player.ini'))) 'LICHII_COOP_PAD') -eq '1') "player 2's coop-player.ini: the claimed number over the player's own"
    $keep = @{}; foreach ($k in $script:KitLocalRunKeys) { $keep[$k] = [Environment]::GetEnvironmentVariable($k) }
    $script:KitLocalPadNumbers = $nums
    Set-KitLocalEnvironment 1 27560 'pw' 0
    $p1pad = $env:LICHII_COOP_PAD
    $script:KitLocalPadNumbers = @(-1, -1)
    Set-KitLocalEnvironment 1 27560 'pw' 0
    $p1old = $env:LICHII_COOP_PAD
    foreach ($k in $keep.Keys) { [Environment]::SetEnvironmentVariable($k, $keep[$k]) }
    Check ($p1pad -eq 'none' -and $p1old -eq '1') "player 1's start: keyboard = LICHII_COOP_PAD none ($p1pad); nothing claimed = 1 as before ($p1old)"
    # (the real shared table, as a start opens it: Join and both Takes must land in the same table, two numbers)
    $script:KitLocalPadTable = $null; $script:KitLocalPadHeld = $null
    $null = Save-KitLocalSetup $kit @{ Players = 2; Layout = 'auto'; Monitors = @(); Share = 'side'; Fit = 'fill'; Looks = @(); Pads = @('bbbbbbbbbbbbbbbb', 'aaaaaaaaaaaaaaaa') }
    $real = @(Lock-KitLocalPads $kit 2)
    Unlock-KitLocalPads $kit 0
    Check ($real.Count -eq 2 -and $real[0] -ge 1 -and $real[1] -ge 1 -and $real[0] -ne $real[1]) "the shared table: two players' controllers get two numbers ($($real -join ','))"
    $script:KitLocalPadTable = $null; $script:KitLocalPadHeld = $null
    [System.IO.File]::WriteAllText((Join-Path $kit 'coop-options.ini'), "local_layout = auto`r`n")
    Check (((Lock-KitLocalPads $kit 2) -join ',') -eq '-1,-1') 'nothing saved: no claim, every game numbers its controllers as before'
} finally {
    $script:KitLocalPadsFake = $null
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}
if ($failed) { Write-Host "$failed failed"; exit 1 }
Write-Host 'all passed'
