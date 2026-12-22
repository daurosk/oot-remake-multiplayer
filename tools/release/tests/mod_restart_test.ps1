# Tests for what a kit start does again after a mod change (player report 210, kit-paths.ps1): the puppet packs kept per
# characters (Save-KitPuppetPack) and the randomizer seeds' size tables by content (Get-KitStaleRandoSeeds,
# Get-KitSeedTablesText). (The 0.13 game builds kept per stamp went with that build: design-longshot4-install I6.)
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\mod_restart_test.ps1
# Exits 1 when a check fails.
$ErrorActionPreference = 'Stop'
$scripts = Join-Path (Split-Path -Parent $PSScriptRoot) 'kit\scripts'
. (Join-Path $scripts 'kit-paths.ps1')

$failed = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}
function Write-File([string]$Path, [string]$Text) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    [System.IO.File]::WriteAllText($Path, $Text)
}
function Read-File([string]$Path) { if (Test-Path -LiteralPath $Path) { [System.IO.File]::ReadAllText($Path) } else { $null } }

$tmp = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-mod-restart-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
try {
    # (the game's builds kept per stamp went with the 0.13 game build, design-longshot4-install I6)
    $kit = Join-Path $tmp 'kit'
    $g = Join-Path $kit 'hookshot\game'
    Write-File (Join-Path $g 'hookshot_coop.dll') 'MODULE'
    Write-File (Join-Path $g 'user\save\slot0.bin') 'MY SAVE'
    Write-File (Join-Path $g 'mods\contents\0400486024DEC000\coop-puppet\coop_puppet.json') '{"sound": true, "tunics": {"red": ["x"]}}'
    Write-File (Join-Path $g 'mods\contents\0400486024DEC000\coop-puppet\romfs\x') 'tunic'
    Write-File (Join-Path $g 'mods\OoT Character Select\exefs\E0F3CCFAF50065AE.ips') 'PATCHEOF'   # (Character Select in, as the pack cases below expect)

    # --- Puppet packs, kept per characters ---------------------------------------------------------------
    $tools = Join-Path $tmp 'tools'
    Write-File (Join-Path $tools 'build.py') 'print(1)'
    $toolHash = Get-PuppetToolHash $tools
    $mod = Join-Path $g 'mods\contents\0400486024DEC000\coop-puppet'
    $manifest = Join-Path $mod 'coop_puppet.json'
    function Set-Pack([string]$Tag, [string]$Characters) {
        if (Test-Path -LiteralPath $mod) { Remove-Item -LiteralPath $mod -Recurse -Force }
        Write-File $manifest ('{"sound": true, "hud_icons": 0, "tunics": {"red": ["x"]}, "look_files": {"gear": "coop_look/gear.bin"}, "tool_sha256": "' + $toolHash + '"' + $Characters + '}')
        Write-File (Join-Path $mod 'coop_look\gear.bin') "gear $Tag"
        Write-File (Join-Path $mod 'romfs\x') "tunic $Tag"
        Write-File (Join-Path $mod 'coop_self\green.Angin_Tile_S_Alb.bntx.zs') "green $Tag"
        Write-File (Join-Path $mod 'romfs\System\Resource\ResourceSizeTable.Product.rsizetable.zs') "table $Tag"
    }
    Remove-Item -LiteralPath (Join-Path $g 'mods\OoT Character Select') -Recurse -Force
    Set-Pack 'plain' ''
    Check (-not (Test-KitPuppetPackStale $manifest $tools)) 'pack: made for this tool and no Character Select -> current (not made again)'
    # A pack made for other characters (Character Select on) is there; the plain one was kept when it was made.
    $keptPlain = Save-KitPuppetPack $kit $mod
    Check ([bool]$keptPlain -and -not (Test-Path -LiteralPath $mod)) 'pack: kept (moved out) before it is made again'
    Set-Pack 'cs' ', "characters": {"mod": "OoT Character Select", "numbers": {"1": 1}}'
    Check ([bool](Test-KitPuppetPackStale $manifest $tools)) 'pack: made with Character Select, the mod not there -> stale'
    $table = Get-Item -LiteralPath (Join-Path $mod 'romfs\System\Resource\ResourceSizeTable.Product.rsizetable.zs')
    Check ($table.LastWriteTimeUtc -gt [DateTime]::UtcNow.AddMinutes(-1)) 'pack: its size table dated now (seeds without a content stamp are built again)'
    $cs = @(Get-ChildItem -LiteralPath (Get-KitPackKeepRoot $kit) -Directory)
    # Another pack tool: nothing kept fits (the pack is made).
    if (Test-Path -LiteralPath $mod) { Remove-Item -LiteralPath $mod -Recurse -Force }
    [void](Save-KitPuppetPack $kit $mod)
    Set-Pack 'cs2' ', "characters": {"mod": "OoT Character Select", "numbers": {"1": 1}}'
    [void](Save-KitPuppetPack $kit $mod)
    Write-File (Join-Path $tools 'build.py') 'print(2)'
    Check (@(Get-ChildItem -LiteralPath (Get-KitPackKeepRoot $kit) -Directory).Count -le 2) 'pack: at most 2 kept'
    # An incomplete pack is never kept.
    Set-Pack 'gap' ''
    Remove-Item -LiteralPath (Join-Path $mod 'coop_look\gear.bin') -Force
    Check ((Save-KitPuppetPack $kit $mod) -eq '' -and (Test-Path -LiteralPath $manifest)) 'pack: an incomplete pack is not kept'
    # The build script: the pack is made only when stale, a kept one goes back first; -PackOnly always makes it.
    # (what that branch does: the kept pack moved back over a half-made one)
    Set-Pack 'old' ''
    $k2 = Save-KitPuppetPack $kit $mod
    Write-File (Join-Path $mod 'half.bin') 'half made'
    Remove-Item -LiteralPath $mod -Recurse -Force
    Check ((Move-KitFolder (Join-Path $k2 'coop-puppet') $mod) -and (Read-File (Join-Path $mod 'coop_look\gear.bin')) -eq 'gear old') 'pack: the kept pack moves back in place'

    # --- Randomizer seeds: their size tables by content --------------------------------------------------
    $exe = Join-Path $tmp 'seedgame'
    $mods = Join-Path $exe 'mods'
    $other = Join-Path $mods 'contents\0400486024DEC000\coop-puppet\romfs\System\Resource\ResourceSizeTable.Product.rsizetable.zs'
    Write-File $other 'PACK TABLE 1'
    $seed = Join-Path $mods 'randomizer-abc'
    Write-File (Join-Path $seed 'coop-seed.txt') 'seed'
    Write-File (Join-Path $seed 'coop-rando.txt') 'preset'
    Write-File (Join-Path $seed 'romfs\System\Resource\ResourceSizeTable.Product.rsizetable.zs') 'SEED TABLE'
    (Get-Item -LiteralPath (Join-Path $seed 'romfs\System\Resource\ResourceSizeTable.Product.rsizetable.zs')).LastWriteTimeUtc = [DateTime]::UtcNow.AddHours(-1)
    Check (@(Get-KitStaleRandoSeeds $exe) -contains 'randomizer-abc') 'seeds: no content stamp, an older seed table -> stale (the date rule, as before)'
    $text = Get-KitSeedTablesText $mods
    Check ($text -like 'contents/0400486024DEC000/coop-puppet/romfs/System/Resource/ResourceSizeTable.Product.rsizetable.zs *') "seeds: the stamp names the other tables by path and hash ($($text.Trim()))"
    Write-File (Join-Path $seed 'coop-seed-tables.txt') $text
    Check (@(Get-KitStaleRandoSeeds $exe).Count -eq 0) 'seeds: built beside these tables (content stamp) -> not stale, though older by date'
    (Get-Item -LiteralPath $other).LastWriteTimeUtc = [DateTime]::UtcNow.AddMinutes(5)
    Check (@(Get-KitStaleRandoSeeds $exe).Count -eq 0) 'seeds: a table written again with the same bytes -> not stale (no module step)'
    Write-File $other 'PACK TABLE 2'
    (Get-Item -LiteralPath $other).LastWriteTimeUtc = [DateTime]::UtcNow.AddHours(-5)
    Check (@(Get-KitStaleRandoSeeds $exe) -contains 'randomizer-abc') 'seeds: a table changed though dated older (a pack put back) -> stale'
    Write-File (Join-Path $mods 'Other Mod\romfs\System\Resource\ResourceSizeTable.Product.rsizetable.zs') 'OTHER'
    Write-File (Join-Path $seed 'coop-seed-tables.txt') (Get-KitSeedTablesText $mods)
    Check (@(Get-KitStaleRandoSeeds $exe).Count -eq 0) 'seeds: two other tables, both as built -> not stale'
    Remove-Item -LiteralPath (Join-Path $mods 'Other Mod') -Recurse -Force
    Check (@(Get-KitStaleRandoSeeds $exe) -contains 'randomizer-abc') 'seeds: a mod with a table taken out -> stale'
    # Row 522: merge_tables.py raises other mods' actor entries in the pack's own table (row 506) and keeps the shipped
    # one in _coop-size-table (with its merged.txt stamp); a later start puts it back. Neither makes the seed stale.
    Write-File (Join-Path $seed 'coop-seed-tables.txt') (Get-KitSeedTablesText $mods)
    $packMod = Join-Path $mods 'contents\0400486024DEC000\coop-puppet'
    $shipped = Read-File $other
    Write-File (Join-Path $packMod '_coop-size-table\ResourceSizeTable.Product.rsizetable.zs') $shipped
    Write-File (Join-Path $packMod '_coop-size-table\merged.txt') "coop-merged 1`nout x`n"
    Write-File $other 'PACK TABLE 2 RAISED'
    Check (@(Get-KitStaleRandoSeeds $exe).Count -eq 0) 'seeds: the pack table raised in place, shipped one kept -> not stale (row 522)'
    Write-File $other $shipped
    Remove-Item -LiteralPath (Join-Path $packMod '_coop-size-table') -Recurse -Force
    Check (@(Get-KitStaleRandoSeeds $exe).Count -eq 0) 'seeds: the raise gone, the shipped table back -> not stale (row 522: no loop)'
    Write-File (Join-Path $packMod '_coop-size-table\ResourceSizeTable.Product.rsizetable.zs') $shipped
    Write-File $other 'PACK TABLE 2 RAISED'
    Check (@(Get-KitStaleRandoSeeds $exe) -contains 'randomizer-abc') 'seeds: a kept copy without its merged.txt stamp -> the file as it is (changed: stale)'
    Remove-Item -LiteralPath (Join-Path $packMod '_coop-size-table') -Recurse -Force
    Write-File $other 'PACK TABLE 3'
    Check (@(Get-KitStaleRandoSeeds $exe) -contains 'randomizer-abc') 'seeds: a new shipped pack table -> stale (as before)'
    $kp = [System.IO.File]::ReadAllText((Join-Path $scripts 'kit-paths.ps1'))
    Check ($kp -match "WriteAllText\(\(Join-Path \`$built 'coop-seed-tables.txt'\), \(Get-KitSeedTablesText \`$mods\)\)") 'seeds: a seed built again by the kit gets its content stamp'

    # --- Restart from the game's menu through Start Squadala (rows 472 + 473, design-restart-472 phase 1) ---------
    $env:OOT_COOP_RESTART_OF = '1234'
    Check ((Get-KitRestartOf) -eq 1234) 'restart: the old game''s id read from OOT_COOP_RESTART_OF'
    Check (-not (Test-Path 'env:OOT_COOP_RESTART_OF')) 'restart: OOT_COOP_RESTART_OF taken out (the new game never gets it)'
    Check ((Get-KitRestartOf) -eq 0) 'restart: a double-click (no variable) -> 0'
    $env:OOT_COOP_RESTART_OF = '12; calc'
    Check ((Get-KitRestartOf) -eq 0 -and -not (Test-Path 'env:OOT_COOP_RESTART_OF')) 'restart: not a number -> 0, taken out too'
    Check (Wait-KitProcessGone 0 1) 'restart: no old game -> nothing waited for'
    $ps = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe"
    $gone = Start-Process -FilePath $ps -ArgumentList '-NoProfile', '-Command', 'exit 0' -WindowStyle Hidden -PassThru
    $gone.WaitForExit()
    Check (Wait-KitProcessGone $gone.Id 1) 'restart: an old game already gone -> true at once'
    $slow = Start-Process -FilePath $ps -ArgumentList '-NoProfile', '-Command', 'Start-Sleep -Seconds 20' -WindowStyle Hidden -PassThru
    try {
        $t0 = Get-Date
        Check (-not (Wait-KitProcessGone $slow.Id 1)) 'restart: an old game still there after the wait -> false (start.ps1 stops with "Close it")'
        Check (((Get-Date) - $t0).TotalSeconds -lt 10) 'restart: the wait ends at its limit'
    } finally { try { $slow.Kill() } catch { } }
    $quick = Start-Process -FilePath $ps -ArgumentList '-NoProfile', '-Command', 'Start-Sleep -Milliseconds 1500' -WindowStyle Hidden -PassThru
    Check (Wait-KitProcessGone $quick.Id 30) 'restart: an old game that closes within the wait -> true'

    # The first start's option variables, inherited by the restart: a key taken out of coop-options.ini is gone.
    $env:LICHII_COOP_GONE_KEY = 'on'
    $env:LICHII_COOP_KEPT_KEY = '1'
    $env:LICHII_COOP_NOT_MINE = 'x'
    $env:OOT_COOP_KIT_OPTION_KEYS = 'LICHII_COOP_GONE_KEY;LICHII_COOP_KEPT_KEY;bad name;'
    Clear-KitOptionVariables
    Check (-not (Test-Path 'env:LICHII_COOP_GONE_KEY') -and -not (Test-Path 'env:LICHII_COOP_KEPT_KEY')) 'restart: the first start''s option variables taken away before the options are read again'
    Check ("$env:LICHII_COOP_NOT_MINE" -eq 'x') 'restart: a variable the kit did not set from coop-options.ini stays'
    Check (-not (Test-Path 'env:OOT_COOP_KIT_OPTION_KEYS')) 'restart: the key list taken away too'
    Clear-KitOptionVariables
    Check ("$env:LICHII_COOP_NOT_MINE" -eq 'x') 'restart: a double-click (no key list) changes nothing'
    Save-KitOptionKeys @('LICHII_COOP_KEPT_KEY', 'color_key', '')
    Check ("$env:OOT_COOP_KIT_OPTION_KEYS" -eq 'LICHII_COOP_KEPT_KEY;color_key') 'restart: the keys set are written for the next restart'
    Remove-Item 'env:LICHII_COOP_NOT_MINE', 'env:OOT_COOP_KIT_OPTION_KEYS' -ErrorAction SilentlyContinue
    $play = [System.IO.File]::ReadAllText((Join-Path $scripts 'play.ps1'))
    $set = $play.Substring($play.IndexOf('function Set-KitOptionVariables {'))
    $set = $set.Substring(0, $set.IndexOf("`n}") + 2)
    Check ($set.IndexOf('Clear-KitOptionVariables') -ge 0 -and $set.IndexOf('Clear-KitOptionVariables') -lt $set.IndexOf('Read-KitOptions')) 'restart: play.ps1 clears the old option variables before it reads coop-options.ini'
    Check ($set -match 'Save-KitOptionKeys @\(\$options\.Keys\)') 'restart: play.ps1 writes the keys it set'
    Check ($play -match "if \(\`$RestartOf -gt 0\) \{ \`$next \+= @\('-RestartOf', `"\`$RestartOf`"\) \}") 'restart: play.ps1 passes -RestartOf on after an update'
    $start = [System.IO.File]::ReadAllText((Join-Path $scripts 'start.ps1'))
    $lockAt = $start.IndexOf('$lock = Enter-KitStartLock $kit')
    Check ($start.IndexOf('$restartOf = Get-KitRestartOf') -ge 0 -and $start.IndexOf('$restartOf = Get-KitRestartOf') -lt $start.IndexOf('$kit = Split-Path')) 'restart: start.ps1 takes OOT_COOP_RESTART_OF out first'
    Check ($start.IndexOf('Wait-KitProcessGone $restartOf 30') -gt 0 -and $start.IndexOf('Wait-KitProcessGone $restartOf 30') -lt $lockAt) 'restart: start.ps1 waits for the old game before the start lock'
    Check ($start -match 'if \(\$restartOf -le 0 -and \(Test-Path -LiteralPath \$localCoop\)\)') 'restart: start.ps1 shows no local co-op hint at a restart'
    Check ($start -match "if \(\`$restartOf -gt 0\) \{ \`$next \+= @\('-RestartOf', `"\`$restartOf`"\) \}") 'restart: start.ps1 passes -RestartOf to play.ps1'
    Check ($start -notmatch 'NoUpdate.*restartOf|restartOf.*NoUpdate') 'restart: the update check runs at a restart too (owner Q1)'
} finally {
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
if ($failed) { Write-Host "$failed check(s) failed"; exit 1 }
Write-Host 'all mod restart checks passed'
