# Tests for the kit's v4 path set (tools/release/kit/scripts/kit-paths.ps1, "v4 kit paths: ONE layout source";
# design-longshot4-install phase I1b) and the guard: no Windows kit script but kit-paths.ps1 names a game place itself.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\kit_v4_paths_test.ps1
# Exits 1 when a check fails.
$ErrorActionPreference = 'Stop'
$scripts = Join-Path (Split-Path -Parent $PSScriptRoot) 'kit\scripts'
$env:KIT_FREE_MEMORY_GB = '999'   # (a CI runner short of memory must not fill the problem line)
. (Join-Path $scripts 'local-coop.ps1')   # (dot-sources kit-paths.ps1)
$script:KitGpuMemoryOf = { @() }   # (no card read: this PC's own card never refuses the starts below, fix-local-games-memory-share-0143)

$failed = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}
function Write-Text([string]$Path, [string]$Text) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    [System.IO.File]::WriteAllText($Path, $Text, (New-Object System.Text.UTF8Encoding($false)))
}

# --- The guard: the v3/v4 game places are named only in kit-paths.ps1 (allowed: game-core-files.txt until the Linux
# build.sh goes in phase I6's second part, discord_status.py until I5).
$guard = 'bin.longshot|longshot_log|longshot_options\.ini|bug-reports|builds.default|language\.txt|longshot_vk|hs-cache|longshot_version\.txt'
$allow = @('kit-paths.ps1', 'game-core-files.txt', 'discord_status.py')
$hits = @(Get-ChildItem -LiteralPath $scripts -File | Where-Object { $allow -notcontains $_.Name } |
    Select-String -Pattern $guard | ForEach-Object { "$($_.Filename):$($_.LineNumber)" })
Check ($hits.Count -eq 0) "guard: no game place outside kit-paths.ps1 ($($hits -join ', '))"

$tmp = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-v4paths-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
try {
    # --- install.json -> the install
    $sq = Join-Path $tmp 'Squadala'
    $ver = Join-Path $sq 'longshot\4.0.0'
    Check ($null -eq (Get-KitV4Install $sq)) 'no install.json: no v4 install'
    Write-Text (Join-Path $ver 'Longshot.exe') ''
    $cache = Join-Path $sq 'cache'
    Write-Text (Join-Path $sq 'install.json') (@{ version_dir = $ver; cache = $cache; kit = 'k' } | ConvertTo-Json)
    $inst = Get-KitV4Install $sq
    Check ($inst -and $inst.Program -eq (Join-Path $ver 'Longshot.exe') -and $inst.Cache -eq $cache) 'install.json: program and cache'
    Check ((Get-KitV4ProfileDir $inst 1) -eq (Join-Path $sq 'profile') -and (Get-KitV4ProfileDir $inst 3) -eq (Join-Path $sq 'profileC')) 'profiles: profile, profileB-D'

    # --- module homes: the install's own and each longshot-<version>\squadala (coop-kit.txt, kit-v4-home.ps1)
    New-Item -ItemType Directory -Force -Path (Join-Path $ver 'squadala'), (Join-Path $sq 'longshot-3.9.0\squadala') | Out-Null
    $mh = @(Get-KitV4ModuleHomes $sq)
    Check ($mh.Count -eq 2 -and $mh[0] -eq (Join-Path $ver 'squadala')) "module homes: the install's first, then the others [$($mh -join ', ')]"

    # --- the builder's answer -> the layout
    $gameA = Join-Path $cache 'builds\default'
    $gameB = Join-Path $cache 'builds\20261207-stamp'
    Write-Text (Join-Path $gameA 'data\image.bin') 'x'
    New-Item -ItemType Directory -Force -Path $gameB | Out-Null
    $script:answer = @{}
    $script:asked = 0
    $script:KitV4InfoRun = { param($exe, $prof, $c) $script:asked++; $script:answer[$prof] }
    $p1 = Get-KitV4ProfileDir $inst 1
    $p2 = Get-KitV4ProfileDir $inst 2
    $script:answer[$p1] = (@{ build = @{ folder = $gameA; present = $true; up_to_date = $true } } | ConvertTo-Json)
    $l = Get-KitV4Layout $inst $p1
    Check ($l.GameDir -eq $gameA -and $l.Present -and $l.UpToDate) 'layout: game folder from info build.folder'
    Check ($l.GameExe -eq (Join-Path $gameA 'longshot-game.exe')) 'layout: longshot-game.exe'
    Check ($l.LogDir -eq (Join-Path $gameA 'diagnostics\logs') -and $l.Log -eq (Join-Path $gameA 'diagnostics\logs\longshot_log.txt')) 'layout: an image.bin game logs in diagnostics\logs'
    Check ($l.BugPending -eq (Join-Path $gameA 'diagnostics\bug-reports\pending')) 'layout: bug-reports pending'
    Check ($l.Settings -eq (Join-Path $p1 'settings\settings.toml') -and $l.RunLog -eq (Join-Path $p1 'squadala-run.log')) 'layout: settings and run log in the profile'
    Check ($l.ModuleHome -eq (Join-Path $ver 'squadala') -and $l.CoopIni -eq (Join-Path $ver 'squadala\coop.ini')) 'layout: coop.ini of the module home when the profile has none'
    $script:answer[$p1] = (@{ build = @{ folder = $gameB; present = $true; up_to_date = $false } } | ConvertTo-Json)
    $n = $script:asked
    Check ((Get-KitV4Layout $inst $p1).GameDir -eq $gameA -and $script:asked -eq $n) 'layout: asked once per start'
    Write-Text (Join-Path $p1 'squadala\coop.ini') ''
    $l = Get-KitV4Layout $inst $p1 -Fresh
    Check ($l.GameDir -eq $gameB -and -not $l.UpToDate -and $script:asked -eq $n + 1) 'layout: -Fresh asks again (builds\<stamp>)'
    Check ($l.LogDir -eq (Join-Path $gameB 'logs')) 'layout: a game without image.bin logs in logs'
    Check ($l.CoopIni -eq (Join-Path $p1 'squadala\coop.ini')) "layout: the profile's coop.ini first"
    $script:answer[$p2] = (@{ build = @{ folder = $null; present = $false; up_to_date = $false } } | ConvertTo-Json)
    $l2 = Get-KitV4Layout $inst $p2
    Check ($l2.GameDir -eq '' -and $l2.GameExe -eq '' -and $l2.Log -eq '' -and -not $l2.Present) 'layout: not built -> no game places'
    $script:answer[$p2] = 'not json'
    Check ((Get-KitV4Layout $inst $p2 -Fresh).GameDir -eq '') 'layout: a broken answer -> no game places'

    # --- Get-KitV4Layouts: the profiles that exist
    Write-Text (Join-Path $p1 'profile.json') '{}'
    Check (@(Get-KitV4Layouts $inst).Count -eq 1) 'layouts: one profile'
    Write-Text (Join-Path $p2 'profile.json') '{}'
    Check (@(Get-KitV4Layouts $inst).Count -eq 2) 'layouts: two profiles'

    # --- two plays keep two whole run logs
    $script:plays = @()
    $script:KitV4PlayRun = { param($prog, $a, $run) $script:plays += , @($a); Write-Text $run "run $($script:plays.Count)`n"; [pscustomobject]@{ Id = 1 } }
    $l = Get-KitV4Layout $inst $p1
    [void](Start-KitV4Play $l @('system/graphics:fullscreen=0'))
    [void](Start-KitV4Play $l)
    Check ((Get-Content -LiteralPath $l.RunLog -Raw) -eq "run 2`n") 'play: the run log is this run whole'
    Check ((Get-Content -LiteralPath (Join-Path $p1 'squadala-run.1.log') -Raw) -eq "run 1`n") 'play: the run before kept as .1'
    Check ((($script:plays[0]) -join ' ') -eq "play --profile $p1 --set system/graphics:fullscreen=0 --output user") 'play: arguments'
    Check ((($script:plays[1]) -join ' ') -eq "play --profile $p1 --output user") 'play: no --set'

    # --- fix-local-games-vram-over-allowance-0144: every play reads its share of the card from the profile's vram-share.txt
    $vf = Join-Path $p1 'squadala\vram-share.txt'
    $hadAf = $env:RX_VK_TEST_ALLOWED_FILE
    $script:seenAf = @()
    $script:KitV4PlayRun = { param($prog, $a, $run) $script:seenAf += , @("$env:RX_VK_TEST_ALLOWED_FILE", [System.IO.File]::ReadAllText((Join-Path $p1 'squadala\vram-share.txt')).Trim()); Write-Text $run "run`n"; [pscustomobject]@{ Id = 1 } }
    [void](Start-KitV4Play $l)
    Check ($script:seenAf[0][0] -eq $vf -and $script:seenAf[0][1] -eq '0') "vram file: one game plays with the profile's file at 0, the driver's allowance ($($script:seenAf[0] -join ' | '))"
    Check ("$env:RX_VK_TEST_ALLOWED_FILE" -eq "$hadAf") 'vram file: the name put back after the start'
    $script:KitV4VramShareMB = 4096
    [void](Start-KitV4Play $l)
    Check ($script:seenAf[1][1] -eq '4096' -and $script:KitV4VramShareMB -eq 0) "vram file: a local session's share written for its start, then 0 again ($($script:seenAf[1][1]))"
    [void](Start-KitV4Play $l)
    Check ($script:seenAf[2][1] -eq '0') 'vram file: the next one-game start is back at 0 (no share left over from a session)'
    Write-Text (Join-Path $p1 'longshot_env.txt') "RX_VK_TEST_ALLOWED_FILE=C:\mine.txt`r`n"
    $script:KitV4VramShareMB = 4096
    $script:KitV4PlayRun = { param($prog, $a, $run) $script:seenAf += , @("$env:RX_VK_TEST_ALLOWED_FILE"); Write-Text $run "run`n"; [pscustomobject]@{ Id = 1 } }
    [void](Start-KitV4Play $l)
    Check ("$($script:seenAf[3][0])" -eq "$hadAf" -and -not (Test-KitV4VramFileOurs $p1 $l.GameDir)) "vram file: the player's own RX_VK_TEST_ALLOWED_FILE in the profile's longshot_env.txt is kept"
    Remove-Item -LiteralPath (Join-Path $p1 'longshot_env.txt') -Force
    Write-Text (Join-Path $p1 'longshot_env.txt') "# RX_VK_TEST_ALLOWED_FILE=C:\mine.txt`r`n"
    Check (Test-KitV4VramFileOurs $p1 $l.GameDir) 'vram file: a note naming it is not the player''s value'
    Remove-Item -LiteralPath (Join-Path $p1 'longshot_env.txt') -Force
    $script:KitV4VramShareMB = 0
    # (Test-KitGpuPresent: an entry of a card no longer in the PC is not counted; nothing known: every entry)
    $pnp = @('PCI\VEN_1002&DEV_7312&SUBSYS_0B0C1002&REV_00\6&1234&0&0008')
    Check (Test-KitGpuPresent 'pci\ven_1002&dev_7312&subsys_0b0c1002' $pnp) 'gpu present: the card there (any case)'
    Check (-not (Test-KitGpuPresent 'pci\ven_10de&dev_2204' $pnp)) 'gpu present: a card taken out is not'
    Check ((Test-KitGpuPresent 'pci\ven_10de&dev_2204' @()) -and (Test-KitGpuPresent '' $pnp)) 'gpu present: no list or no id: counted, as before'
    $script:KitV4PlayRun = { param($prog, $a, $run) $script:plays += , @($a); Write-Text $run "run $($script:plays.Count)`n"; [pscustomobject]@{ Id = 1 } }

    # --- play --set replaces LONGSHOT_SET in the builder: the kit's run values go into the --set list, --set wins per key
    $hadSet = $env:LONGSHOT_SET
    try {
        $env:LONGSHOT_SET = 'system/skip-title:skip_title_screen=0,system/fov:field_of_view=150,system/graphics:fullscreen=1'
        [void](Start-KitV4Play $l @('system/graphics:fullscreen=0'))
        $sets = @(); $pa = @($script:plays[-1]); for ($i = 0; $i -lt $pa.Count - 1; $i++) { if ($pa[$i] -eq '--set') { $sets += $pa[$i + 1] } }
        Check ((($sets | Sort-Object) -join ',') -eq 'system/fov:field_of_view=150,system/graphics:fullscreen=0,system/skip-title:skip_title_screen=0') "play: LONGSHOT_SET folded into --set, --set wins [$($sets -join ',')]"
        [void](Start-KitV4Play $l)
        Check (((@($script:plays[-1])) -join ' ') -eq "play --profile $p1 --output user") 'play: no --set leaves LONGSHOT_SET to the environment'
    } finally { $env:LONGSHOT_SET = $hadSet }

    # --- Original game (design-longshot4-p4 2.9 P-B kit): profile.json in step before the builder (Start-KitV4Play's
    # play builds first). The switch: the kit's coop-options.ini (where the game saves it: coop-kit.txt in the module
    # home names the kit), not the home's own. The saved list: <profile>\squadala for every profile (module SavedHome).
    $mh1 = $l.ModuleHome
    $kitO = Join-Path $tmp 'kit'
    $hadKit = $env:OOT_COOP_KIT
    $env:OOT_COOP_KIT = ''
    try {
        Write-Text (Join-Path $mh1 'coop-kit.txt') "$kitO`n"
        Write-Text (Join-Path $kitO 'coop-options.ini') "original_game = on`n"
        Write-Text (Join-Path $mh1 'coop-options.ini') "original_game = off`n"   # (a stale home file: not the one read)
        Check ((Get-KitV4OptionsFile $mh1) -eq (Join-Path $kitO 'coop-options.ini')) 'original game: the switch is read from the kit the home names'
        Write-Text (Join-Path $p1 'profile.json') '{ "mods": [ { "id": "local/grass", "path": "mods/grass" }, { "id": "system/graphics", "on": true } ] }'
        $script:KitV4PlayRun = { param($prog, $a, $run) $script:seenList = [System.IO.File]::ReadAllText((Join-Path $p1 'profile.json')); Write-Text $run "run`n"; [pscustomobject]@{ Id = 1 } }
        [void](Start-KitV4Play $l)
        Check ($script:seenList -ceq '{ "mods": [ { "id": "local/grass", "on": false, "path": "mods/grass" }, { "id": "system/graphics", "on": true } ] }') "original game: the builder sees the list switched (system mods kept) [$script:seenList]"
        Check (([System.IO.File]::ReadAllText((Join-Path $p1 'squadala\coop-original.txt'))).Contains("`nlocal/grass`n") -and -not (Test-Path (Join-Path $mh1 'coop-original.txt'))) 'original game: the main profile saves in <profile>\squadala'
        # player 2's profile: its own saved list, the main profile's untouched
        Write-Text (Join-Path $p2 'profile.json') '{ "mods": [ { "id": "local/rocks", "path": "mods/rocks" } ] }'
        [void](Sync-KitV4OriginalGame $p2 $mh1)
        Check (([System.IO.File]::ReadAllText((Join-Path $p2 'squadala\coop-original.txt'))).Contains("`nlocal/rocks`n") -and -not ([System.IO.File]::ReadAllText((Join-Path $p1 'squadala\coop-original.txt'))).Contains('rocks')) 'original game: profileB keeps its own saved list'
        Write-Text (Join-Path $kitO 'coop-options.ini') "original_game = off`n"
        [void](Start-KitV4Play $l)
        Check ($script:seenList -ceq '{ "mods": [ { "id": "local/grass", "on": true, "path": "mods/grass" }, { "id": "system/graphics", "on": true } ] }' -and -not (Test-Path (Join-Path $p1 'squadala\coop-original.txt'))) "original game: off -> back on before the builder [$script:seenList]"
        Check (Test-Path (Join-Path $p2 'squadala\coop-original.txt')) "original game: the main profile's OFF leaves profileB's list"
        # OOT_COOP_KIT first (longshot-install sets it)
        $kitE = Join-Path $tmp 'kitE'
        Write-Text (Join-Path $kitE 'coop-options.ini') "original_game = on`n"
        $env:OOT_COOP_KIT = $kitE
        Check ((Get-KitV4OptionsFile $mh1) -eq (Join-Path $kitE 'coop-options.ini')) 'original game: OOT_COOP_KIT first'
        $env:OOT_COOP_KIT = ''
        Remove-Item -LiteralPath (Join-Path $mh1 'coop-kit.txt')
        Check ((Get-KitV4OptionsFile $mh1) -eq (Join-Path $mh1 'coop-options.ini')) "original game: no kit -> the home's own file"
    } finally { $env:OOT_COOP_KIT = $hadKit }
    $script:KitV4PlayRun = { param($prog, $a, $run) $script:plays += , @($a); Write-Text $run "run $($script:plays.Count)`n"; [pscustomobject]@{ Id = 1 } }
    # longshot-install's build step: the sync comes before the builder's build call
    $inst4 = [System.IO.File]::ReadAllText((Join-Path $scripts 'longshot-install.ps1'))
    $at = $inst4.IndexOf('Sync-KitV4OriginalGame $profileDir'); $bt = $inst4.IndexOf("@('build', '--profile'")
    Check ($at -gt 0 -and $bt -gt $at) "original game: longshot-install syncs before the build [$at < $bt]"

    # --- logs of a profile
    Write-Text (Join-Path $gameB 'logs\longshot_log.txt') 'x'
    Write-Text (Join-Path $gameB 'logs\longshot_log.1.txt') 'x'
    $f = @(Get-KitV4LogFiles $l)
    Check (@($f | Where-Object { $_.Sub -eq 'run' }).Count -eq 2 -and @($f | Where-Object { $_.Sub -eq 'game' }).Count -eq 2) 'log files: two run logs, two game logs'
    Check (@(Get-KitV4LogFiles $l2).Count -eq 0) 'log files: none for a profile without a game or runs'

    # --- crash records: v4 diagnostics\bug-reports, v3 bug-reports
    Write-Text (Join-Path $gameA 'diagnostics\bug-reports\pending\crash-20261207T010203Z.txt') 'x'
    Check ((Get-KitCrashPendingDir $gameA) -eq (Join-Path $gameA 'diagnostics\bug-reports\pending')) 'crash dir: v4'
    Check ((Get-KitCrashPendingDir $gameB) -eq (Join-Path $gameB 'bug-reports\pending')) 'crash dir: v3'
    $c = @(Get-KitGameCrashFiles $gameA)
    Check ($c.Count -eq 1 -and $c[0].Sub -eq 'diagnostics\bug-reports\pending') 'crash files: v4 pending record found'

    # --- v3 exe names
    $old = Join-Path $tmp 'oldgame'
    Write-Text (Join-Path $old 'hookshot.exe') ''
    Check ($null -eq (Get-KitHookshotExe $old) -and (Get-KitHookshotExe $old -Old) -eq (Join-Path $old 'hookshot.exe')) 'exe: hookshot.exe only with -Old'

    # --- local co-op run settings and running profiles
    Check (((Get-KitV4LocalSet 1 30) -join ' ') -eq 'system/graphics:fullscreen=0') 'local set: player 1 window only'
    Check (((Get-KitV4LocalSet 2 30) -join ' ') -eq 'system/graphics:fullscreen=0 system/controls:mouse_camera=2 system/graphics:frame_rate_cap=-1') 'local set: player 2 at 30'
    Check (((Get-KitV4LocalSet 3 60) -join ' ') -match 'frame_rate_cap=0$') 'local set: 60 = 0'
    Check (((Get-KitV4LocalSet 2 0) -join ' ') -notmatch 'frame_rate_cap') 'local set: no cap'
    $cmds = @("Longshot.exe play --profile $p1 --output user", "Longshot.exe play --profile `"$(Get-KitV4ProfileDir $inst 3)`" --set a=b --output user")
    Check ((@(Get-KitV4LocalRunning $inst 4 $cmds) -join ',') -eq '3') 'running: profileC found, profile is not profileB'
    & {
        # (made-up builders: profile 3's runs a game; the running-window placement takes that game's process)
        function Get-CimInstance { return @(@{ ProcessId = 101; CommandLine = $cmds[0] }, @{ ProcessId = 103; CommandLine = $cmds[1] }) }
        function Get-KitV4GameProcess($Builder, $Seconds) { return @{ Id = $Builder.Id + 1000 } }
        $ids = Get-KitV4LocalRunningIds $inst @(3)
        Check ($ids.Count -eq 1 -and $ids[3] -eq 1103) "running ids: player 3 -> the game of profileC's builder"
    }

    # --- fix-live-v420-prepare-child-0144: a builder's game is never its shader preparation (v4.1.0 "--prepare-shaders",
    # v4.2.0 build\prepare\longshot-game.exe), nor a child that has ended while its builder holds it (nothing known)
    Check (-not (Test-KitV4GameProgram 'C:\w\build\prepare\longshot-game.exe' '')) 'game program: v4.2.0 preparation by its folder'
    Check (-not (Test-KitV4GameProgram 'C:/w/build/Prepare/longshot-game.exe' '"C:/w/build/Prepare/longshot-game.exe" --compile-shaders most')) 'game program: folder, / and case'
    Check (-not (Test-KitV4GameProgram 'C:\b\longshot-game.exe' '"C:\b\longshot-game.exe" --prepare-shaders --compile-shaders most')) 'game program: v4.1.0 preparation by its flag'
    Check (-not (Test-KitV4GameProgram '' '')) 'game program: nothing known (ended) is not the game'
    Check (Test-KitV4GameProgram 'C:\h\builds\710d\longshot-game.exe' '"C:\h\builds\710d\longshot-game.exe"') 'game program: the game'
    Check (Test-KitV4GameProgram 'C:\prepared\longshot-game.exe' '') 'game program: a folder only named like it is the game'
    & {
        $prepFlag = @{ ProcessId = 50; ExecutablePath = 'C:\b\longshot-game.exe'; CommandLine = '"C:\b\longshot-game.exe" --prepare-shaders' }
        $prepPath = @{ ProcessId = 51; ExecutablePath = 'C:\w\build\prepare\longshot-game.exe'; CommandLine = '"C:\w\build\prepare\longshot-game.exe" --compile-shaders most' }
        $ended = @{ ProcessId = 53; ExecutablePath = $null; CommandLine = $null }
        $game = @{ ProcessId = 52; ExecutablePath = 'C:\h\builds\710d\longshot-game.exe'; CommandLine = '"C:\h\builds\710d\longshot-game.exe"' }
        $script:cim = @()
        function Get-CimInstance { return $script:cim }
        function Get-Process { param($Id) return [pscustomobject]@{ Id = $Id } }
        function Start-Sleep { }
        $b = [pscustomobject]@{ Id = 40; HasExited = $false }
        $script:cim = @($prepFlag, $prepPath, $ended, $game)
        Check ((Get-KitV4GameProcess $b 0).Id -eq 52) 'game process: preparation alive + game alive -> the game'
        $script:cim = @($game)
        Check ((Get-KitV4GameProcess $b 0).Id -eq 52) 'game process: preparation ended + game alive -> the game'
        $script:cim = @($prepFlag, $prepPath, $ended)
        Check ($null -eq (Get-KitV4GameProcess $b 0)) 'game process: only the preparation -> none (game 1 not taken as closed)'
        $script:cim = @()
        Check ($null -eq (Get-KitV4GameProcess $b 0)) 'game process: the game ended -> none'
        # (a preparation longer than the wait: its time is not counted, the game after it is taken)
        $script:polls = 0
        function Get-CimInstance { $script:polls++; if ($script:polls -le 4) { return @($prepPath) } return @($game) }
        function Start-Sleep { [System.Threading.Thread]::Sleep(400) }
        Check ((Get-KitV4GameProcess $b 1).Id -eq 52) 'game process: a preparation longer than the wait -> the game after it'
    }

    # --- row 446 on v4: game 1 closed and played again with player 1's host variables; kept when the close is not taken
    $ping = Join-Path $env:SystemRoot 'System32\PING.EXE'
    $lr = @{ GameExe = $ping; GameDir = (Split-Path -Parent $ping); Profile = (Join-Path $tmp 'mirror\profile'); RunLog = 'run.log' }
    $old = Start-Process -FilePath $ping -ArgumentList '-n', '60', '127.0.0.1' -WindowStyle Hidden -PassThru
    $env:OOT_COOP_LOCAL_HOST = $null
    $script:seen = ''
    $r = Restart-KitLocalHostV4 $lr $old.Id 50123 'pw' 30 @{} -CloseSeconds 5 -Close { param($g) $g.Kill(); $true } -Launch { $script:seen = $env:OOT_COOP_LOCAL_HOST; 'new game' }
    Check ($r.State -eq 'restarted' -and $r.Game -eq 'new game' -and $script:seen -eq '50123:pw' -and -not $env:OOT_COOP_LOCAL_HOST) 'restart v4: closed, played again as the host, variables put back'
    $old = Start-Process -FilePath $ping -ArgumentList '-n', '60', '127.0.0.1' -WindowStyle Hidden -PassThru
    $r = Restart-KitLocalHostV4 $lr $old.Id 50123 'pw' 30 @{} -Close { param($g) $false } -Launch { 'never' }
    Check ($r.State -eq 'kept' -and -not $old.HasExited) 'restart v4: a close not taken keeps the game'
    $old.Kill()
    $r = Restart-KitLocalHostV4 @{ GameExe = (Join-Path $tmp 'other.exe') } $PID 1 'pw' 0 @{} -Close { $true } -Launch { 'never' }
    Check ($r.State -eq 'kept') 'restart v4: another program''s process is not closed'
    # (the profile's lock still held, as a builder with its crash window open holds it: nothing started, 'lost')
    New-Item -ItemType Directory -Force -Path $lr.Profile | Out-Null
    $lk = [System.IO.File]::Open((Join-Path $lr.Profile '.longshot.lock'), 'OpenOrCreate', 'ReadWrite', 'ReadWrite')
    try {
        $lk.Lock(0, [long]::MaxValue)
        $old = Start-Process -FilePath $ping -ArgumentList '-n', '60', '127.0.0.1' -WindowStyle Hidden -PassThru
        $script:launched = $false
        $r = Restart-KitLocalHostV4 $lr $old.Id 50123 'pw' 30 @{} -CloseSeconds 5 -Close { param($g) $g.Kill(); $true } -Launch { $script:launched = $true; 'new game' } -LetGoSeconds 1
        Check ($r.State -eq 'lost' -and -not $script:launched -and $r.Why -match 'still holds its profile') 'restart v4: a profile still held starts no second builder'
    } finally { $lk.Dispose() }
    Check (-not (Test-KitV4ProfileHeld $lr.Profile)) 'profile lock: let go is not held'
    # (PR 354 follow-up: the builder gets its own wait to let go of the profile after the game ended, not what is left of
    # the game's close: a lock let go 3 s after a close that used up the game's wait is a restart, not 'lost')
    $lockFile = Join-Path $lr.Profile '.longshot.lock'
    $holdCmd = "`$s = [System.IO.File]::Open('$lockFile', 'OpenOrCreate', 'ReadWrite', 'ReadWrite'); `$s.Lock(0, [long]::MaxValue); Start-Sleep -Seconds 3; `$s.Dispose()"
    $holder = Start-Process -FilePath 'powershell' -ArgumentList '-NoProfile', '-Command', $holdCmd -WindowStyle Hidden -PassThru
    $t0 = Get-Date
    while (-not (Test-KitV4ProfileHeld $lr.Profile) -and ((Get-Date) - $t0).TotalSeconds -lt 15) { Start-Sleep -Milliseconds 100 }
    $old = Start-Process -FilePath $ping -ArgumentList '-n', '60', '127.0.0.1' -WindowStyle Hidden -PassThru
    $script:launched = $false
    $r = Restart-KitLocalHostV4 $lr $old.Id 50123 'pw' 30 @{} -CloseSeconds 1 -Close { param($g) $g.Kill(); $true } -Launch { $script:launched = $true; 'new game' }
    Check ($r.State -eq 'restarted' -and $script:launched) "restart v4: a builder letting go after the game's close is waited for ($($r.State): $($r.Why))"
    try { $holder.WaitForExit(10000) | Out-Null } catch { }

    # --- fix-local-coop-builder-held-0152: after the game ended its builder's state decides, not a time. The builder is made
    # up ($bw: Alive polls until it ends, Titles its windows, New a game it starts again); the games are ping.exe.
    & {
        $bw = @{ Alive = 0; Titles = @(); Class = 'Window Class'; New = 0; Polls = 0 }
        function Get-CimInstance {
            [CmdletBinding()]param([Parameter(Position = 0)]$ClassName, $Filter)
            if ($Filter -like 'ProcessId = *') { return [pscustomobject]@{ ParentProcessId = 999001 } }
            if ($Filter -like 'ParentProcessId = 999001 *') {
                # (the ended game still listed, and a shader preparation: neither is a new game)
                [pscustomobject]@{ ProcessId = $script:bwOld; ExecutablePath = 'C:\b\longshot-game.exe'; CommandLine = 'longshot-game.exe' }
                [pscustomobject]@{ ProcessId = 999002; ExecutablePath = 'C:\w\prepare\longshot-game.exe'; CommandLine = 'x' }
                if ($bw.New) { [pscustomobject]@{ ProcessId = $bw.New; ExecutablePath = 'C:\b\longshot-game.exe'; CommandLine = 'longshot-game.exe' } }
            }
        }
        function Get-Process {
            [CmdletBinding()]param([int]$Id)
            if ($Id -ne 999001) { return (Microsoft.PowerShell.Management\Get-Process -Id $Id) }
            $o = [pscustomobject]@{ Id = 999001; ProcessName = 'Longshot' }
            $o | Add-Member ScriptProperty HasExited { $bw.Polls++; $bw.Polls -gt $bw.Alive }
            return $o
        }
        function Get-KitV4BuilderWindows([int]$Id) { foreach ($x in $bw.Titles) { [pscustomobject]@{ Class = $bw.Class; Title = $x } } }
        function Write-KitLocalPlayer { }
        function Try-Seat([int]$Player, [int]$Limit) {
            $bw.Polls = 0; $script:bwLaunched = 0; $script:bwSaid = @()
            $g = Start-Process -FilePath $ping -ArgumentList '-n', '60', '127.0.0.1' -WindowStyle Hidden -PassThru
            $script:bwOld = $g.Id
            $a = @{ CloseSeconds = 5; Close = { param($x) $x.Kill(); $true }; Launch = { $script:bwLaunched++; 'new game' }; LetGoSeconds = $Limit; Say = { param($l) $script:bwSaid += $l } }
            if ($Player -eq 1) { return (Restart-KitLocalHostV4 $lr $g.Id 50123 'pw' 30 @{} @a) }
            return (Restart-KitLocalSeatV4 $lr $Player $g.Id 50123 'pw' 30 @{} @a)
        }
        foreach ($p in 1, 2) {
            $bw.Alive = 100000; $bw.Titles = @('Longshot closed unexpectedly', 'C:\Users\someone\x'); $bw.New = 0
            $t0 = Get-Date
            $r = Try-Seat $p 60
            Check ($r.State -eq 'lost' -and -not $script:bwLaunched -and ((Get-Date) - $t0).TotalSeconds -lt 30) "builder, game $($p): its window is said at once, nothing started"
            Check ($r.Why -match 'process 999001\) still holds its profile' -and $r.Why -match 'Close its window' -and $r.Why -match 'waited \d+ s, game exit code -?\d+, windows: "Longshot closed unexpectedly", "<path>"\)$' -and $r.Why -notmatch 'someone') "builder, game $($p): the line has windows, seconds, exit code, no path ($($r.Why))"
            $bw.Alive = 24; $bw.Titles = @()
            $r = Try-Seat $p 60
            Check ($r.State -eq 'restarted' -and $script:bwLaunched -eq 1) "builder, game $($p): no window, ends later: started again once ($($r.State): $($r.Why))"
            Check ($script:bwSaid.Count -ge 1 -and $script:bwSaid[0] -match "^Game $p is closing \(\d+ s\)\.\.\.$" -and $script:bwSaid[0].Length -le 46) "builder, game $($p): the wait is shown ($($script:bwSaid -join '|'))"
            $bw.Alive = 100000; $bw.Titles = @('Longshot')
            $r = Try-Seat $p 1
            Check ($r.State -eq 'lost' -and -not $script:bwLaunched -and $r.Why -match 'is still closing' -and $r.Why -match 'Try again in a moment' -and $r.Why -notmatch 'Close its window') "builder, game $($p): the limit reached asks for no window's close ($($r.Why))"
            $bw.Class = '#32770'
            $r = Try-Seat $p 60
            Check ($r.State -eq 'lost' -and $r.Why -match 'Close its window') "builder, game $($p): a message box titled Longshot waits for the player"
            $bw.Class = 'Window Class'; $bw.Titles = @(); $bw.New = $PID
            $r = Try-Seat $p 60
            Check ($r.State -eq 'restarted' -and $r.Game.Id -eq $PID -and $r.Since -and -not $script:bwLaunched) "builder, game $($p): a game it started again itself is taken, no second start ($($r.State): $($r.Why))"
        }
    }
    Check (@(Get-KitV4BuilderWindows $PID | Where-Object { $_.Class -eq 'ConsoleWindowClass' }).Count -eq 0) 'builder windows: the real list, no console'
    $titles = ConvertTo-KitLocalTitleText @('a "b" Ann', '\\pc\share\x') 'Ann'
    Check ($titles -eq '"a  b  <user>", "<path>"') "builder titles: user name and paths left out ($titles)"

    # (a process just started: for a moment Windows PowerShell's Path names the first module loaded, ntdll.dll, not its
    # program (Build 51062914822). The program is not known yet then and its name decides: the game is never "another
    # program", on v3 and v4; another .exe, or another name with no .exe known, still is one and is not asked to close.)
    $old = Start-Process -FilePath $ping -ArgumentList '-n', '60', '127.0.0.1' -WindowStyle Hidden -PassThru
    $script:early = Join-Path $env:SystemRoot 'System32\ntdll.dll'
    & {
        function Get-Process {
            [CmdletBinding()]param([int]$Id)
            $p = Microsoft.PowerShell.Management\Get-Process -Id $Id
            $p.PSObject.Members.Add((New-Object System.Management.Automation.PSNoteProperty 'Path', $script:early), $true)   # (Add-Member does not replace a type's own member)
            return $p
        }
        $r = Restart-KitLocalHostV4 $lr $old.Id 1 'pw' 0 @{} -Close { param($g) $false } -Launch { 'never' }
        Check ($r.State -eq 'kept' -and $r.Why -match 'did not take the close') "restart v4: a process just started is not another program ($($r.Why))"
        $r = Restart-KitLocalHost $ping $old.Id 1 'pw' 0 @{} -Close { param($g) $false } -Launch { 'never' }
        Check ($r.State -eq 'kept' -and $r.Why -match 'did not take the close') "restart v3: a process just started is not another program ($($r.Why))"
        $script:asked = 0
        foreach ($script:early in @($script:early, '')) {
            $r = Restart-KitLocalHostV4 $lr $PID 1 'pw' 0 @{} -Close { param($g) $script:asked++; $false } -Launch { 'never' }
            Check ($r.Why -match 'another program') 'restart v4: another name with no .exe known is another program'
            $r = Restart-KitLocalHost $ping $PID 1 'pw' 0 @{} -Close { param($g) $script:asked++; $false } -Launch { 'never' }
            Check ($r.Why -match 'another program') 'restart v3: another name with no .exe known is another program'
        }
        Check ($script:asked -eq 0) 'restart: another program is not asked to close'
        $script:early = Join-Path $env:SystemRoot 'System32\cmd.exe'
        $r = Restart-KitLocalHostV4 $lr $PID 1 'pw' 0 @{} -Close { param($g) $false } -Launch { 'never' }
        Check ($r.Why -match 'another program') 'restart v4: another .exe is another program'
        $r = Restart-KitLocalHost $ping $PID 1 'pw' 0 @{} -Close { param($g) $false } -Launch { 'never' }
        Check ($r.Why -match 'another program') 'restart v3: another .exe is another program'
    }
    $old.Kill()

    # --- row 508 on v4: a game 1 that closes at once (after its restart, or at the start) starts no other game
    $dead = Start-Process -FilePath $ping -ArgumentList '-n', '1', '127.0.0.1' -WindowStyle Hidden -PassThru
    $dead.WaitForExit()
    $kit4 = Join-Path $tmp 'kit4'
    New-Item -ItemType Directory -Force -Path $kit4 | Out-Null
    Write-Text (Join-Path $p1 'profile.json') '{ "name": "Squadala" }'
    $script:answer[$p2] = $script:answer[$p1]
    $script:answer[(Get-KitV4ProfileDir $inst 3)] = $script:answer[$p1]
    $saveFn = @{}
    foreach ($n in 'Restart-KitLocalHostV4', 'Get-KitLocalPlayerShape', 'Get-KitV4GameProcess', 'Wait-KitV4LocalHost') { $saveFn[$n] = (Get-Item "function:$n").ScriptBlock }
    $script:plays = @()
    $script:KitV4PlayRun = { param($exe, $a, $run) $script:plays += $a[2]; [pscustomobject]@{ Id = 0; HasExited = $true; Profile = $a[2] } }
    $script:notes = @()
    $script:KitLocalNotify = { param($t) $script:notes += $t }
    try {
        Set-Item function:Get-KitLocalPlayerShape { param($Layout, $Player, $Folder) @{ HOS_ASPECT = '16:18' } }
        Set-Item function:Restart-KitLocalHostV4 { @{ State = 'restarted'; Game = $dead; Why = ''; Since = (Get-Date).AddSeconds(-30) } }
        Set-Item function:Get-KitV4GameProcess { param($Builder, $Seconds) if ($Builder.Profile -eq $p1) { $dead } else { $null } }
        $res = Join-Path $tmp 'result4.txt'
        $null = @(Add-KitLocalCoopV4 $kit4 $inst 3 50123 'pw' 4242 $res -Restart -PlaceSeconds 2 -Settle 0 6>$null)
        $txt = if (Test-Path -LiteralPath $res) { [System.IO.File]::ReadAllText($res) } else { '' }
        $inst4 = Join-Path $inst.Version 'squadala\local-players\instances.txt'
        $listed = if (Test-Path -LiteralPath $inst4) { [System.IO.File]::ReadAllText($inst4) } else { '' }
        Check ($listed -match "(?m)^2=$([regex]::Escape($p2))\r?$" -and $listed -match "(?m)^3=$([regex]::Escape((Get-KitV4ProfileDir $inst 3)))\r?$") "add v4: instances.txt in the module home lists the session's profiles for game 1's page [$($listed -replace '\r?\n', ' | ')]"
        Remove-Item -LiteralPath $inst4 -Force -ErrorAction SilentlyContinue
        Check ($script:plays.Count -eq 0 -and $txt -match 'failed=2,3' -and $txt -match 'problem=Local co-op: game 1 \(the host\) closed right after its start' -and ($script:notes -join ' ') -match 'closed after its restart') "add v4: a restarted game 1 that closed at once fails the others [$($txt -replace '\r?\n', ' | ')]"
        $script:plays = @()
        $script:KitLocalClosed = @()
        $out = @(Start-KitLocalCoopV4 $kit4 $inst 3 -PlaceSeconds 2 -Settle 0 6>$null)
        Check ($out.Count -eq 0 -and ($script:plays -join ',') -eq $p1 -and ($script:KitLocalClosed -join ',') -eq '1') "start v4: a game 1 that closed at once starts no other game [$($script:plays -join ',')]"
        $listed = if (Test-Path -LiteralPath $inst4) { [System.IO.File]::ReadAllText($inst4) } else { '' }
        Check (@($listed -split "\r?\n" | Where-Object { $_ }).Count -eq 2 -and $listed -match "(?m)^3=$([regex]::Escape((Get-KitV4ProfileDir $inst 3)))\r?$") "start v4: instances.txt lists players 2-3 (game 1 counts 3 games, not 2) [$($listed -replace '\r?\n', ' | ')]"
        # (fix-354 round 2: game 1 up through Wait-KitV4LocalHost, then closed while 2..N are placed: said as a closed game,
        # no error. The old `1 + @(...)` threw op_Addition here: no closed line, no KitLocalClosed, no games returned)
        $live2 = Start-Process -FilePath $ping -ArgumentList '-n', '60', '127.0.0.1' -WindowStyle Hidden -PassThru
        try {
            Set-Item function:Wait-KitV4LocalHost { $true }
            Set-Item function:Get-KitV4GameProcess { param($Builder, $Seconds) if ($Builder.Profile -eq $p1) { $dead } elseif ($Builder.Profile -eq $p2) { $live2 } else { $null } }
            $script:plays = @()
            $script:KitLocalClosed = @()
            $said = @(); $err = ''
            try { $said = @(Start-KitLocalCoopV4 $kit4 $inst 3 -PlaceSeconds 1 -Settle 0 6>&1) } catch { $err = $_.Exception.Message }
            $text = (@($said | Where-Object { $_ -is [System.Management.Automation.InformationRecord] } | ForEach-Object { "$($_.MessageData)" }) -join ' | ')
            $games = @($said | Where-Object { $_ -is [System.Diagnostics.Process] })
            Check (-not $err -and $script:plays.Count -eq 3 -and ($script:KitLocalClosed -join ',') -eq '1,3' -and $games.Count -eq 2 -and $text -match 'game 1 \(the host\) closed' -and $text -match 'game 3 did not start') "start v4: a game 1 that closed after its wait is said as closed, no error [$err] [$($script:KitLocalClosed -join ',')] [$text]"
        } finally { try { $live2.Kill() } catch { } }
    } finally {
        foreach ($n in $saveFn.Keys) { Set-Item "function:$n" $saveFn[$n] }
        $script:KitV4PlayRun = $null
        $script:KitLocalNotify = $null
    }
} finally {
    $script:KitV4InfoRun = $null
    $script:KitV4PlayRun = $null
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}

if ($failed) { Write-Host "$failed check(s) failed"; exit 1 }
Write-Host 'all kit v4 path checks passed'
