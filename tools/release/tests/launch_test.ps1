# Tests for the update on launch (tools/release/kit/scripts/play.ps1 with update.ps1).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\launch_test.ps1
# Builds a small kit from this repo's own kit scripts, with a stub in place of the emulator
# (a copy of Windows' rundll32.exe, which does nothing and ends at once), and a fake newer
# release in a local folder (no network). Then starts play.ps1 the way play.cmd does, for:
# a newer release (asked, yes), declined, auto_update = yes and = no, none newer, no network,
# a damaged download (the update fails, the old kit starts) and an update that did not finish.
# Then "Start Squadala.bat" (start.ps1) and each check it makes before the game starts.
# Exits 1 when a check fails.
$ErrorActionPreference = 'Stop'
$env:OOT_COOP_PROBLEM_ADDRESS_LOOKUP = 'off'   # hermetic: no start here looks up main's problem-report address on GitHub
$release = Split-Path -Parent $PSScriptRoot
$kitSrc = Join-Path $release 'kit'
$ps = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'

$failed = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}
function Write-File([string]$Path, [string]$Text) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    [System.IO.File]::WriteAllText($Path, $Text)
}
function Read-File([string]$Path) { if (Test-Path -LiteralPath $Path) { [System.IO.File]::ReadAllText($Path) } else { '<none>' } }
# A kit file as make_kit_hookshot.ps1 writes it (its own copy function): Windows line ends, the port
# filled in, except in coop.ini.template.
. (Join-Path $release 'kit_text.ps1')
function Copy-KitFile([string]$From, [string]$To) { Copy-KitText $From $To 27510 }
# A kit of this repo's scripts. Tag: its release; Marker: a line its play.ps1 writes to
# played.txt when it runs, so a test sees which kit's play.ps1 started the game.
function New-Kit([string]$Dir, [string]$Tag, [string]$Marker) {
    foreach ($f in 'Host.bat', 'Join.bat', 'play.cmd', 'coop-options.ini') { Copy-KitFile (Join-Path $kitSrc $f) (Join-Path $Dir $f) }
    foreach ($f in Get-ChildItem (Join-Path $kitSrc 'scripts') -Filter *.ps1) { Copy-KitFile $f.FullName (Join-Path $Dir "scripts\$($f.Name)") }
    Copy-KitFile (Join-Path $kitSrc 'coop.ini.template') (Join-Path $Dir 'scripts\coop.ini.template')
    $play = Join-Path $Dir 'scripts\play.ps1'
    $text = [System.IO.File]::ReadAllText($play)
    $at = $text.IndexOf('$current = Read-CoopIni $ini')
    $text = $text.Insert($at, "Add-Content -LiteralPath (Join-Path `$kit 'played.txt') -Value ('$Marker' + `$(if (`$NoUpdate) { ' NoUpdate' } else { '' }))`r`n")
    [System.IO.File]::WriteAllText($play, $text)
    $stub = [System.IO.File]::ReadAllBytes((Join-Path $env:SystemRoot 'System32\rundll32.exe'))
    New-Item -ItemType Directory -Force -Path (Join-Path $Dir 'emulator\user\config'), (Join-Path $Dir 'emulator\user\keys') | Out-Null
    [System.IO.File]::WriteAllBytes((Join-Path $Dir 'emulator\lichii.exe'), $stub + [System.Text.Encoding]::ASCII.GetBytes("coop: loaded $Tag"))
    Write-File (Join-Path $Dir 'VERSION.txt') "kit: oot-coop-$Tag (release $Tag)`r`n"
    New-Item -ItemType Directory -Force -Path (Join-Path $Dir 'logs') | Out-Null
}

# --- The AMD rule and EDEN_NX2_* options (kit-paths.ps1, issue 118), with a fake card list.
. (Join-Path $kitSrc 'scripts\kit-paths.ps1')
function New-Card([string]$Name, [string]$Maker) { [pscustomobject]@{ Name = $Name; AdapterCompatibility = $Maker } }
$amdCard = { New-Card 'AMD Radeon RX 6750 XT' 'Advanced Micro Devices, Inc.' }
$nvCard = { New-Card 'NVIDIA GeForce RTX 3070' 'NVIDIA' }
$oldGpl = $env:EDEN_NX2_GPL
try {
    Check ((Get-AmdGpuKind $amdCard) -eq 'amd') 'an AMD card is found'
    Check ((Get-AmdGpuKind { New-Card 'Radeon RX 580 Series' '' }) -eq 'amd') 'a Radeon name alone is enough'
    Check ((Get-AmdGpuKind { New-Card 'Some card' 'Advanced Micro Devices, Inc.' }) -eq 'amd') 'the maker alone is enough'
    Check ((Get-AmdGpuKind $nvCard) -eq '') 'an NVIDIA card is not AMD'
    Check ((Get-AmdGpuKind { New-Card 'Intel(R) UHD Graphics' 'Intel Corporation'; New-Card 'AMD Radeon RX 7600' 'Advanced Micro Devices, Inc.' }) -eq 'amd') 'Intel and AMD: AMD'
    Check ((Get-AmdGpuKind { New-Card 'AMD Radeon(TM) Graphics' 'Advanced Micro Devices, Inc.'; New-Card 'NVIDIA GeForce RTX 5090' 'NVIDIA' }) -eq 'amd+nvidia') 'AMD and NVIDIA: told apart'
    Check ((Get-AmdGpuKind { throw 'no CIM' }) -eq '') 'a failing query counts as no AMD card'
    Check ((Get-AmdGpuKind { }) -eq '') 'no cards: no AMD card'

    $env:EDEN_NX2_GPL = $null
    $line = Set-AmdGplDefault $amdCard
    Check ($env:EDEN_NX2_GPL -eq '0' -and $line -eq 'AMD GPU found: shader libraries off (EDEN_NX2_GPL=0)') "AMD: EDEN_NX2_GPL=0 and one line [$line]"
    $env:EDEN_NX2_GPL = $null
    $line = Set-AmdGplDefault $nvCard
    Check (-not $env:EDEN_NX2_GPL -and -not $line) 'NVIDIA: nothing set, nothing said'
    $line = Set-AmdGplDefault { throw 'no CIM' }
    Check (-not $env:EDEN_NX2_GPL -and -not $line) 'a failing query: nothing set, nothing said'
    $line = Set-AmdGplDefault { New-Card 'AMD Radeon(TM) Graphics' 'Advanced Micro Devices, Inc.'; New-Card 'NVIDIA GeForce RTX 5090' 'NVIDIA' }
    Check (-not $env:EDEN_NX2_GPL -and $line -match 'NVIDIA.*EDEN_NX2_GPL=0') 'AMD and NVIDIA: left on, with a hint'
    $env:EDEN_NX2_GPL = '1'
    $line = Set-AmdGplDefault { New-Card 'AMD Radeon RX 6750 XT' '' }
    Check ($env:EDEN_NX2_GPL -eq '1' -and -not $line) 'the player''s EDEN_NX2_GPL wins over the AMD rule'
} finally {
    $env:EDEN_NX2_GPL = $oldGpl
}
# --- Built-in graphics only: the 30 FPS hint (kit-paths.ps1, docs/setup.md "Low frame rate").
function Test-Hint([scriptblock]$Cards) { [bool](Get-GpuSpeedHint $Cards) }
Check (Test-Hint { New-Card 'Intel(R) UHD Graphics 620' 'Intel Corporation' }) 'Intel UHD alone: hint'
Check (Test-Hint { New-Card 'Intel(R) Arc(TM) Graphics' 'Intel Corporation' }) 'Intel Arc built-in graphics: hint'
Check (Test-Hint { New-Card 'AMD Radeon(TM) Graphics' 'Advanced Micro Devices, Inc.' }) 'Ryzen built-in Radeon: hint'
Check (Test-Hint { New-Card 'AMD Radeon(TM) RX Vega 10 Graphics' 'Advanced Micro Devices, Inc.' }) 'Ryzen RX Vega 10: hint'
Check (Test-Hint { New-Card 'AMD Radeon 780M Graphics' 'Advanced Micro Devices, Inc.'; New-Card 'Microsoft Basic Display Adapter' '(Standard display types)' }) 'Radeon 780M and a basic adapter: hint'
Check ((Get-GpuSpeedHint { New-Card 'Intel(R) UHD Graphics' 'Intel Corporation' }) -match '30 FPS.*Low frame rate') 'the hint names the 30 FPS button and the setup section'
Check (-not (Test-Hint { New-Card 'Intel(R) UHD Graphics' 'Intel Corporation'; New-Card 'NVIDIA GeForce RTX 3050 Laptop GPU' 'NVIDIA' })) 'laptop with NVIDIA: no hint'
Check (-not (Test-Hint { New-Card 'AMD Radeon(TM) Graphics' 'Advanced Micro Devices, Inc.'; New-Card 'AMD Radeon RX 6600M' 'Advanced Micro Devices, Inc.' })) 'Ryzen with a Radeon RX: no hint'
Check (-not (Test-Hint { New-Card 'AMD Radeon RX 7900 XTX' 'Advanced Micro Devices, Inc.' })) 'Radeon RX: no hint'
Check (-not (Test-Hint { New-Card 'AMD Radeon RX Vega 64' 'Advanced Micro Devices, Inc.' })) 'Radeon RX Vega 64 card: no hint'
Check (-not (Test-Hint { New-Card 'Intel(R) Arc(TM) A770 Graphics' 'Intel Corporation' })) 'Intel Arc A770 card: no hint'
Check (-not (Test-Hint { New-Card 'Parsec Virtual Display Adapter' 'Parsec Cloud, Inc.' })) 'only a virtual adapter: no hint'
Check (-not (Test-Hint { })) 'no cards: no hint'
Check (-not (Test-Hint { throw 'no CIM' })) 'a failing query: no hint'
$fixedList = @(New-Card 'Intel(R) UHD Graphics' 'Intel Corporation')
Check (Test-Hint ({ $fixedList }.GetNewClosure())) 'a card list read once (play.ps1) works as the query'

# --- Steam Input outside Steam (kit-paths.ps1 Get-KitSteamInputHint, player report 202): a warning, never a stop.
$steamOn = { $true }
$steamOff = { $false }
$h = @(Get-KitSteamInputHint @{} $steamOn)
Check ($h.Count -eq 2 -and $h[0] -match 'Steam is open' -and $h[0] -match 'Steam Controller' -and $h[1] -match 'from Steam' -and
    $h[1] -match 'Steam Input off') "Steam running, not started by Steam: the warning [$($h -join ' | ')]"
foreach ($n in 'SteamGameId', 'SteamAppId', 'SteamClientLaunch', 'SteamOverlayGameId') {
    Check (-not (Get-KitSteamInputHint @{ $n = '12345' } $steamOn)) "started by Steam ($n set): no warning"
}
Check ([bool](Get-KitSteamInputHint @{ SteamGameId = '  ' } $steamOn)) 'a blank SteamGameId is not a Steam start: the warning'
Check (-not (Get-KitSteamInputHint @{} $steamOff)) 'Steam not running: no warning'
Check (-not (Get-KitSteamInputHint @{} { throw 'no process list' })) 'a failing check: no warning'

$opt = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-options-' + [Guid]::NewGuid().ToString('N').Substring(0, 8) + '.ini')
try {
    [System.IO.File]::WriteAllText($opt, "auto_update = ask`r`nLICHII_COOP_PUPPET=1`r`n# EDEN_NX2_GPL=1`r`nEDEN_NX2_GPL = 1`r`nEDEN_OTHER=1`r`n")
    $o = Read-KitOptions $opt 6>$null
    Check ((($o.Keys | ForEach-Object { "$_=$($o[$_])" }) -join ',') -eq 'LICHII_COOP_PUPPET=1,EDEN_NX2_GPL=1') "coop-options.ini passes EDEN_NX2_* lines, not other EDEN_ ones [$(($o.Keys | ForEach-Object { "$_=$($o[$_])" }) -join ',')]"
    # (coop-log-quiet: the owner's test kits write every log line with 'HOS_LOG_ALL = 1'; no other HOS_ line is passed)
    [System.IO.File]::WriteAllText($opt, "HOS_LOG_ALL = 1`r`nHOS_LOG_SYNC=1`r`n")
    $o = Read-KitOptions $opt 6>$null
    Check ((($o.Keys | ForEach-Object { "$_=$($o[$_])" }) -join ',') -eq 'HOS_LOG_ALL=1') "coop-options.ini passes HOS_LOG_ALL, not other HOS_ lines [$(($o.Keys | ForEach-Object { "$_=$($o[$_])" }) -join ',')]"
    # server_allow / server_bind (net-security): read for the server, never set for the emulator.
    [System.IO.File]::WriteAllText($opt, "# server_allow = 9.9.9.9`r`nserver_allow = 25.1.2.3, 26.0.0.0/8 `r`nserver_bind=25.1.2.3`r`nLICHII_COOP_PUPPET=1`r`n")
    $said = Read-KitOptions $opt 6>&1 | Where-Object { $_ -is [System.Management.Automation.InformationRecord] }
    $o = Read-KitOptions $opt 6>$null
    Check ((($o.Keys) -join ',') -eq 'LICHII_COOP_PUPPET' -and -not $said) 'server_allow and server_bind are not emulator switches and are not warned about'
    $a = Read-KitServerAccess $opt
    Check ($a.Allow -eq '25.1.2.3, 26.0.0.0/8' -and $a.Bind -eq '25.1.2.3') "server_allow and server_bind are read [$($a.Allow)|$($a.Bind)]"
    [System.IO.File]::WriteAllText($opt, "# server_allow = 9.9.9.9`r`n")
    $a = Read-KitServerAccess $opt
    Check ($a.Allow -eq '' -and $a.Bind -eq '') 'server_allow behind # is off'
    # 0.13.2 (row 438): Update-KitNativeOnce turns a forced '=0' on once at the start; a later 0 stays.
    [System.IO.File]::WriteAllText($opt, "LICHII_COOP_PUPPET=1`r`nLICHII_COOP_NATIVE_PLAYER=0`r`noptions_migrated_native = 0130`r`n")
    $said = Update-KitNativeOnce $opt
    $o = Read-KitOptions $opt 6>$null
    $txt = [System.IO.File]::ReadAllText($opt)
    Check ($o['LICHII_COOP_NATIVE_PLAYER'] -eq '1' -and $txt -match '(?m)^options_native_on = 0132\r$' -and $said -match 'on again' -and
        -not ($txt -match "[^\r]`n")) "native once: a forced =0 becomes =1, the marker added, CRLF kept [$said]"
    [System.IO.File]::WriteAllText($opt, ($txt -replace 'LICHII_COOP_NATIVE_PLAYER=1', 'LICHII_COOP_NATIVE_PLAYER=0'))
    $said = Update-KitNativeOnce $opt
    Check ((Read-KitOptions $opt 6>$null)['LICHII_COOP_NATIVE_PLAYER'] -eq '0' -and -not $said) 'native once: once only (a later 0 stays 0)'
    [System.IO.File]::WriteAllText($opt, "LICHII_COOP_PUPPET=1`r`n")
    $said = Update-KitNativeOnce $opt
    $txt = [System.IO.File]::ReadAllText($opt)
    Check (-not $said -and $txt -notmatch 'NATIVE_PLAYER' -and $txt -match 'options_native_on = 0132') 'native once: no line stays without one (the module default is on), the marker added'
    Check ((Update-KitNativeOnce (Join-Path $env:TEMP 'no-such-coop-options.ini')) -eq '') 'native once: no file, nothing'
    Check ($a.Pvp) 'no pvp line: PvP is on (row 309: on by default)'
    # pvp (the host's server only): read for the server, never set for the emulator.
    [System.IO.File]::WriteAllText($opt, "pvp = on`r`nLICHII_COOP_PUPPET=1`r`n")
    $said = Read-KitOptions $opt 6>&1 | Where-Object { $_ -is [System.Management.Automation.InformationRecord] }
    $o = Read-KitOptions $opt 6>$null
    Check ((($o.Keys) -join ',') -eq 'LICHII_COOP_PUPPET' -and -not $said) 'pvp is not an emulator switch and is not warned about'
    Check ((Read-KitServerAccess $opt).Pvp) 'pvp = on is read'
    [System.IO.File]::WriteAllText($opt, "# pvp = off`r`n")
    Check ((Read-KitServerAccess $opt).Pvp) "'# pvp = off' (no line): PvP is on"
    foreach ($off in 'pvp = off', 'pvp = maybe', 'pvp =') {
        [System.IO.File]::WriteAllText($opt, "$off`r`n")
        Check (-not (Read-KitServerAccess $opt).Pvp) "'$off': PvP is off"
    }
    # party_wait (defaults-show-0130: Host.bat passed none, so its sessions had Wait for the party off): on unless off.
    [System.IO.File]::WriteAllText($opt, "# party_wait = off`r`n")
    Check ((Read-KitServerAccess $opt).PartyWait) 'no party_wait line: Wait for the party is on'
    foreach ($on in 'party_wait = on', 'party_wait = yes') {
        [System.IO.File]::WriteAllText($opt, "$on`r`n")
        Check ((Read-KitServerAccess $opt).PartyWait) "'$on': Wait for the party is on"
    }
    foreach ($off in 'party_wait = off', 'party_wait = no', 'party_wait = 0') {
        [System.IO.File]::WriteAllText($opt, "$off`r`n")
        Check (-not (Read-KitServerAccess $opt).PartyWait) "'$off': Wait for the party is off"
    }
    $ss = [System.IO.File]::ReadAllText((Join-Path $PSScriptRoot '..\kit\scripts\start-server.ps1'))
    Check ($ss.Contains('@(''--pvp'', $(if ($kitAccess.Pvp) { ''on'' } else { ''off'' }))') -and $ss.Contains('@(''--party-wait'', $(if ($kitAccess.PartyWait) { ''on'' } else { ''off'' }))')) 'Host.bat names --pvp and --party-wait on or off for coop_server'
    [System.IO.File]::WriteAllText($opt, "# server_allow = 9.9.9.9`r`n")
    $a = Read-KitServerAccess $opt
    # server_password (join-password): $null when no line sets it or it is empty (Host.bat makes one).
    Check ($null -eq $a.Password) 'no server_password line: Password is $null (Host.bat makes one)'
    [System.IO.File]::WriteAllText($opt, "# --- Who may join ---`r`n# server_password = `r`nLICHII_COOP_PUPPET=1`r`n")
    Check ($null -eq (Read-KitServerAccess $opt).Password) 'server_password behind # is not set'
    # The made password is kept with its room name (kept_password), and used until either changes.
    [System.IO.File]::WriteAllText($opt, "relay_room = Forest-Gang`r`n")
    $a = Read-KitServerAccess $opt
    Check ((Get-KitKeptPassword $a) -eq '' -and (Get-KitPasswordRoom $a) -eq 'forest-gang') 'a file without the kept lines: none kept yet'
    Save-KitKeptPassword $opt $a 'ABCDEFGHJKLMNPQRSTUV'
    $a = Read-KitServerAccess $opt
    Check ((Get-KitKeptPassword $a) -ceq 'ABCDEFGHJKLMNPQRSTUV' -and $null -eq $a.Password -and $a.RelayRoom -ceq 'Forest-Gang') 'the same room name: the same password again'
    $said = Read-KitOptions $opt 6>&1 | Where-Object { $_ -is [System.Management.Automation.InformationRecord] }
    Check (-not $said) 'the kept lines are never printed as skipped'
    $a.RelayRoom = 'lake-house'
    Check ((Get-KitKeptPassword $a) -eq '') 'another room name: a new one'
    Save-KitKeptPassword $opt $a 'WXYZ23456789ABCDEFGH'
    Check ((Read-File $opt) -notmatch 'ABCDEFGHJKLMNPQRSTUV' -and ([regex]::Matches((Read-File $opt), '(?m)^kept_password')).Count -eq 2) 'one room name is kept at a time'
    foreach ($set in @{ Password = 'hunter2' }, @{ PublicGame = $true }, @{ FriendsOnly = $true }, @{ RelayRoom = '' }) {
        $a = Read-KitServerAccess $opt; $a.RelayRoom = 'lake-house'
        foreach ($k in $set.Keys) { $a[$k] = $set[$k] }
        $before = Read-File $opt
        Save-KitKeptPassword $opt $a 'NOTKEPTNOTKEPT'
        Check ((Get-KitKeptPassword $a) -eq '' -and (Read-File $opt) -ceq $before) "nothing kept or used: $($set.Keys)"
    }
    [System.IO.File]::WriteAllText($opt, "# --- Who may join ---`r`n# server_password = `r`nLICHII_COOP_PUPPET=1`r`n")
    Set-KitServerPassword $opt 'hunter2'
    $text = [System.IO.File]::ReadAllText($opt)
    Check ($text -match '(?m)^server_password = hunter2\r?$' -and $text -notmatch '# server_password' -and $text -match 'LICHII_COOP_PUPPET=1') "Set-KitServerPassword takes the place of the # line [$text]"
    Check ((Read-KitServerAccess $opt).Password -eq 'hunter2') 'server_password is read back'
    $said = Read-KitOptions $opt 6>&1 | Where-Object { $_ -is [System.Management.Automation.InformationRecord] }
    Check (-not $said -and -not (Read-KitOptions $opt 6>$null).Contains('server_password')) 'server_password is not an emulator switch and is not warned about'
    Set-KitServerPassword $opt ''
    $p = (Read-KitServerAccess $opt).Password
    Check ($null -eq $p -and ([regex]::Matches([System.IO.File]::ReadAllText($opt), 'server_password')).Count -eq 1) "an empty server_password line is not 'no password': Host.bat makes one (every session has one) [$p]"
    # color (puppet-colors): passed as LICHII_COOP_COLOR when it is a colour, with a comment after it too.
    . (Join-Path $kitSrc 'scripts\coop-ini.ps1')
    foreach ($good in 'blue', 'Purple', '#FF8020', 'ff8020') { Check (Test-CoopColor $good) "a colour: $good" }
    foreach ($bad in 'blurple', '#FF802', '#GG8020', '') { Check (-not (Test-CoopColor $bad)) "not a colour: '$bad'" }
    # A host's server_password: at least 6 characters (audit B4); a join keeps any (an older host's short one).
    Check (-not (Test-CoopHostPassword '12345') -and (Test-CoopHostPassword 'hunter2') -and (Test-CoopPassword '1')) 'host password: at least 6 characters, a join keeps any'
    # privacy-name (0.11.1 player report): a new player's offered name is random, a valid co-op name, never this PC's names.
    foreach ($i in 1..50) {
        $n = New-CoopName
        Check ((Test-CoopName $n) -and $n -match '^[A-Za-z]+-\d{4}$' -and $n -ne $env:USERNAME -and $n -ne $env:COMPUTERNAME) "a random name: $n"
    }
    Check ((Read-File (Join-Path $kitSrc 'scripts\play.ps1')) -match 'if \(\$newName\) \{ \$Name = New-CoopName \}') 'play.ps1 offers a new player a random name'
    # The forms players type (10.1 report: a hex colour did nothing): one text for every reader.
    foreach ($pair in @(@('#FF8020', '#FF8020'), @('ff8020', '#FF8020'), @('"#ff8020"', '#FF8020'), @("'0xFF8020'", '#FF8020'),
                         @('#F82', '#FF8822'), @(' Orange ', 'orange'), @('blurple', ''),
                         @('#FF8020FF', '#FF8020'), @('FF802080', '#FF8020'), @('rgb(255, 128, 32)', '#FF8020'), @('rgb(300,0,0)', ''))) {
        Check ((ConvertTo-CoopColor $pair[0]) -eq $pair[1]) "colour '$($pair[0])' reads as '$($pair[1])'"
    }
    foreach ($hex in '#FF8020', 'FF8020', '"#FF8020"', '0xFF8020', '#FF8020FF', 'rgb(255,128,32)') { Check ((Get-KitTunic $hex) -eq 'orange') "own tunic of $hex is orange" }
    $optFile = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-color-' + [Guid]::NewGuid().ToString('N').Substring(0, 8) + '.ini')
    [System.IO.File]::WriteAllText($optFile, "color = `"#ff8020`"  # mine`r`n")
    Check ((Read-KitOptions $optFile)['LICHII_COOP_COLOR'] -eq '#FF8020') 'coop-options.ini color = "#ff8020" passes #FF8020 on'
    Remove-Item -LiteralPath $optFile -ErrorAction SilentlyContinue
    [System.IO.File]::WriteAllText($opt, "# color = red`r`ncolor = #FF8020  # mine`r`nLICHII_COOP_PUPPET=1`r`n")
    $said = Read-KitOptions $opt 6>&1 | Where-Object { $_ -is [System.Management.Automation.InformationRecord] }
    $o = Read-KitOptions $opt 6>$null
    Check ($o['LICHII_COOP_COLOR'] -eq '#FF8020' -and $o['LICHII_COOP_PUPPET'] -eq '1' -and -not $said) "color is passed as LICHII_COOP_COLOR [$($o['LICHII_COOP_COLOR'])]"
    [System.IO.File]::WriteAllText($opt, "color = blurple`r`n")
    $said = Read-KitOptions $opt 6>&1 | Where-Object { $_ -is [System.Management.Automation.InformationRecord] }
    Check ($said -and -not (Read-KitOptions $opt 6>$null).Contains('LICHII_COOP_COLOR')) 'a bad color is said and not passed'
    [System.IO.File]::WriteAllText($opt, "color =`r`n# color = blue`r`n")
    Check (-not (Read-KitOptions $opt 6>$null).Contains('LICHII_COOP_COLOR')) 'an empty or commented color passes nothing'
    [System.IO.File]::WriteAllText($opt, "auto_update = ask`r`n")
    Set-KitServerPassword $opt 'x'
    Check ([System.IO.File]::ReadAllText($opt) -eq "auto_update = ask`r`nserver_password = x`r`n") 'no server_password line at all: added at the end'
} finally {
    Remove-Item -LiteralPath $opt -Force -ErrorAction SilentlyContinue
}

# --- The puppet pack hint (kit-paths.ps1, issue 131): sound, and the pack tool's hash.
$ph = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-pack-hint-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
try {
    # The same files and hash as test_tool_hash in tools\puppet_pack\tests: both sides agree.
    $tool = Join-Path $ph 'puppet_pack'
    New-Item -ItemType Directory -Force -Path $tool | Out-Null
    [System.IO.File]::WriteAllBytes((Join-Path $tool 'b_c.py'), [System.Text.Encoding]::ASCII.GetBytes("print(1)`n"))
    [System.IO.File]::WriteAllBytes((Join-Path $tool 'Zeta.py'), [System.Text.Encoding]::ASCII.GetBytes("x`r`n"))
    [System.IO.File]::WriteAllBytes((Join-Path $tool '__init__.py'), [byte[]]@())
    [System.IO.File]::WriteAllBytes((Join-Path $tool 'a.pyc'), [System.Text.Encoding]::ASCII.GetBytes('no'))
    [System.IO.File]::WriteAllBytes((Join-Path $tool 'v.json'), [System.Text.Encoding]::ASCII.GetBytes("{}`n"))   # (hashed too: row 489)
    [System.IO.File]::WriteAllBytes((Join-Path $tool 'n.txt'), [System.Text.Encoding]::ASCII.GetBytes('no'))
    $hash = '9c54e1f73bc80c39d222138a26ef6cb37eb8ec3a3a13d31b38456050d565c3bc'
    Check ((Get-PuppetToolHash $tool) -eq $hash) "the pack tool hash is build.py's [$(Get-PuppetToolHash $tool)]"
    $man = Join-Path $ph 'coop_puppet.json'
    Write-File (Join-Path $ph 'romfs\x') 'tunic'   # (the "x" the tunics below name: a complete pack)
    Write-File (Join-Path $ph 'coop_self\green.Angin_Tile_S_Alb.bntx.zs') 'GREENS'   # (your own green copy: fix-pack-stale-why-0144)
    Write-File $man '{"tool": "tools/puppet_pack", "actors": []}'
    Check ((Get-PuppetPackHint $man $tool) -match 'without the other players'' sounds.*make-puppet-pack\.cmd') 'a pack without "sound": run make-puppet-pack again'
    Write-File $man '{"actors": [], "sound": false}'
    Check ((Get-PuppetPackHint $man $tool) -match 'sounds') 'a --no-sound pack: the same line'
    Write-File $man "{`"actors`": [], `"sound`": true, `"hud_icons`": 0, `"tunics`": {`"Red`": [`"x`"]}, `"tool_sha256`": `"$hash`"}"
    (Get-Item (Join-Path $tool 'b_c.py')).LastWriteTimeUtc = [datetime]::UtcNow.AddHours(10)
    Check ($null -eq (Get-PuppetPackHint $man $tool)) 'the same tool, its files dated hours ahead (a zip from another time zone): nothing said'
    Check ($null -eq (Get-PuppetPackHint $man (Join-Path $ph 'no-tool'))) 'no tool folder: nothing said'
    # Row 489: a pack whose voice step made no voices says why at each start, but is never made again for it (the hint
    # is the remake reason: that would make it on every start).
    Check (-not (Get-PuppetPackVoiceNote $man)) 'no characters in the pack: no voice note'
    Write-File $man "{`"actors`": [], `"sound`": true, `"hud_icons`": 0, `"tunics`": {`"Red`": [`"x`"]}, `"tool_sha256`": `"$hash`", `"characters`": {`"mod`": `"m`", `"barslist`": {`"voices`": true, `"voices_made`": false, `"voices_why`": `"[Errno 2] No such file: voice_table.json`", `"voices_no_numpy`": false}}}"
    Check ((Get-PuppetPackVoiceNote $man) -match '^Character Select''s characters are silent: \[Errno 2\] No such file: voice_table\.json\. Run make-puppet-pack\.cmd again') "voices not made: the note names why [$(Get-PuppetPackVoiceNote $man)]"
    Check (-not (Get-PuppetPackHint $man $tool)) 'voices not made: no remake hint (no pack made on every start)'
    Write-File $man "{`"actors`": [], `"characters`": {`"mod`": `"m`", `"barslist`": {`"voices`": true, `"voices_made`": false, `"voices_why`": `"numpy is not installed`", `"voices_no_numpy`": true}}}"
    Check (-not (Get-PuppetPackVoiceNote $man)) 'no numpy (by design, C2-1): no voice note'
    Write-File $man "{`"actors`": [], `"characters`": {`"mod`": `"m`", `"barslist`": {`"voices`": true, `"voices_made`": true}}}"
    Check (-not (Get-PuppetPackVoiceNote $man)) 'voices made: no voice note'
    Write-File $man "{`"actors`": [], `"sound`": true, `"hud_icons`": 0, `"tunics`": {`"Red`": [`"x`"]}, `"tool_sha256`": `"$hash`"}"   # (as before, for the checks below)
    # puppets-missing-0121: 0.13.0 rc1's pack (made with --puppet-liftable) showed no young Link of the others: made again
    # while the kit's command does not ask for lifting; and the kit's command asks for neither body nor lifting.
    Check (@(Get-KitPackArgs '' '' '') -contains '--puppet-carry') 'the kit''s pack command: --puppet-carry (row 7, puppet-carry-0121: the pose on <copy>_Carry twins)'
    # Row 342 redo P0 (forms-342-next): the marker's own flag, only for a kit whose module carries hookshot\ENEMY-FORMS.txt
    # (make_kit_hookshot.ps1, from the build's CMakeCache); never from the player's PC's settings.
    Check (@(Get-KitPackArgs '' '' '') -contains '--enemy-forms') 'the kit''s pack command: --enemy-forms (enemy forms on from 0.13.2)'
    # Row 490: the voice cache folder only when the caller names one (hookshot-build.ps1 does; the lanes do not).
    $vcArgs = @(Get-KitPackArgs '' '' '' 'X:\kit\hookshot\voice-cache')
    $vcAt = [array]::IndexOf($vcArgs, '--voice-cache')
    Check ($vcAt -ge 0 -and $vcArgs[$vcAt + 1] -eq 'X:\kit\hookshot\voice-cache') "the kit's pack command: --voice-cache <folder> when given (row 490) [$vcArgs]"
    Check (-not (@(Get-KitPackArgs '' '' '') -contains '--voice-cache')) 'the pack command with three arguments: no --voice-cache (row 490)'
    $psArgs = @(Get-KitPackArgs '' '' '' 'X:\vc' 'X:\home\pack\parts')
    $psAt = [array]::IndexOf($psArgs, '--parts-store')
    Check ($psAt -ge 0 -and $psArgs[$psAt + 1] -eq 'X:\home\pack\parts') "the kit's pack command: --parts-store <folder> when given (speed-pack-install-0144) [$psArgs]"
    Check (-not (@(Get-KitPackArgs '' '' '' 'X:\vc') -contains '--parts-store')) 'the pack command without a parts store: no --parts-store'
    # Row 526: the pack tool's lines reach the window at once (-u: a piped stdout is block-buffered without it), and
    # the texts say the first make with Character Select takes about 20 minutes.
    # design-custom-models-0145 P1: models in <profile>\coop-models become --skin ID=FOLDER (+ --models-key) of the pack
    # command; another set of models makes the pack again; coop-model.txt picks the one you wear (LICHII_COOP_SKIN).
    $cmoProfile = Join-Path $ph 'cm\profile'
    $cmoPack = Join-Path $cmoProfile 'mods\coop-puppet'
    Write-File (Join-Path $cmoProfile 'coop-models\SS Link (v2)\romfs\Model\Player_Adult.Player_Adult.bfres.zs') 'a'
    Write-File (Join-Path $cmoProfile 'coop-models\A kid\coop-model.json') '{"id": "Kid2"}'
    Write-File (Join-Path $cmoProfile 'coop-models\B kid\coop-model.json') '{"id": "kid2"}'   # (the same id: left out)
    $cmoList = @(Get-KitCoopModels $cmoProfile)
    Check ((($cmoList | ForEach-Object Id) -join ',') -ceq 'Kid2,SSLinkv2') "coop-models: ids from coop-model.json or the folder name, one per id, by id [$(($cmoList | ForEach-Object Id) -join ',')]"
    $cmoArgs = @(Get-KitPackArgs 'T' 'G' $cmoPack)
    $cmoAt = [array]::IndexOf($cmoArgs, '--skin')
    Check ($cmoAt -ge 0 -and $cmoArgs[$cmoAt + 1] -eq "Kid2=$(Join-Path $cmoProfile 'coop-models\A kid')" -and $cmoArgs -contains '--models-key') "coop-models: --skin ID=FOLDER and --models-key in the pack command [$cmoArgs]"
    Check (-not (@(Get-KitPackArgs 'T' 'G' (Join-Path $ph 'no-profile\x')) -contains '--skin')) 'no coop-models: no --skin'
    Write-File (Join-Path $cmoPack 'romfs\x') 'tunic'
    Write-File (Join-Path $cmoPack 'coop_self\green.Angin_Tile_S_Alb.bntx.zs') 'GREENS'
    $cmoKey = Get-KitCoopModelsKey $cmoProfile
    Write-File (Join-Path $cmoPack 'coop_puppet.json') "{`"actors`": [], `"sound`": true, `"hud_icons`": 0, `"tunics`": {`"Red`": [`"x`"]}, `"tool_sha256`": `"$hash`", `"models_key`": `"$cmoKey`"}"
    Check ($null -eq (Get-PuppetPackHint (Join-Path $cmoPack 'coop_puppet.json') $tool)) 'coop-models: the same models: nothing said'
    Write-File (Join-Path $cmoProfile 'coop-models\SS Link (v2)\romfs\Model\Player_Adult.Player_Adult.bfres.zs') 'bb'
    Check ((Get-PuppetPackHint (Join-Path $cmoPack 'coop_puppet.json') $tool) -match 'other custom models') 'coop-models: a model changed since the pack: made again'
    Write-File (Join-Path $cmoProfile 'coop-model.txt') 'sslinkv2'
    Check ((Set-KitCoopModelEnv $cmoProfile) -eq 'SSLinkv2' -and $env:LICHII_COOP_SKIN -eq 'SSLinkv2') 'coop-model.txt: the worn model goes to the game as LICHII_COOP_SKIN'
    Write-File (Join-Path $cmoProfile 'coop-model.txt') 'gone'
    Check (-not (Set-KitCoopModelEnv $cmoProfile) -and -not $env:LICHII_COOP_SKIN) 'coop-model.txt naming no installed model: Link, no LICHII_COOP_SKIN'
    # design-custom-models-0145 P2: the model worn is your own Link too (its Player packs over the pack's, the pack's own
    # put back when you wear Link again); the menu gets the pack's models (LICHII_COOP_MODELS) and coop-model.txt's path.
    $cmoActor = Join-Path $cmoPack 'romfs\Pack\Actor'
    Write-File (Join-Path $cmoActor 'Player_Adult.pack.zs') 'pack own adult'
    Write-File (Join-Path $cmoPack 'coop_skin_self\SSLinkv2\Player_Adult.pack.zs') 'model adult'
    Write-File (Join-Path $cmoPack 'coop_skin_self\SSLinkv2\Player_Child.pack.zs') 'model child'
    Write-File (Join-Path $cmoPack 'coop_puppet.json') ('{"actors": [], "skins": [{"id": "SSLinkv2", "self_files": {' +
        '"Pack/Actor/Player_Adult.pack.zs": "coop_skin_self/SSLinkv2/Player_Adult.pack.zs", ' +
        '"Pack/Actor/Player_Child.pack.zs": "coop_skin_self/SSLinkv2/Player_Child.pack.zs"}}, {"id": "Kid2"}, {"id": "bad id"}]}')
    Write-File (Join-Path $cmoProfile 'coop-model.txt') 'SSLinkv2'
    [void](Set-KitCoopModelEnv $cmoProfile)
    [void](Set-KitCoopModelEnv $cmoProfile)   # (twice: the pack's own file is kept once, never the model's copy)
    Check ((Get-Content -Raw (Join-Path $cmoActor 'Player_Adult.pack.zs')) -eq 'model adult' -and (Get-Content -Raw (Join-Path $cmoActor 'Player_Child.pack.zs')) -eq 'model child') 'coop-models: your own Link wears the model (its Player packs in the pack)'
    Check ($env:LICHII_COOP_MODELS -ceq 'SSLinkv2,Kid2' -and $env:LICHII_COOP_MODEL_FILE -eq (Join-Path $cmoProfile 'coop-model.txt')) "coop-models: the menu's models and coop-model.txt's path [$env:LICHII_COOP_MODELS]"
    Write-File (Join-Path $cmoProfile 'coop-model.txt') ''
    [void](Set-KitCoopModelEnv $cmoProfile)
    Check ((Get-Content -Raw (Join-Path $cmoActor 'Player_Adult.pack.zs')) -eq 'pack own adult' -and -not (Test-Path (Join-Path $cmoActor 'Player_Child.pack.zs')) -and -not $env:LICHII_COOP_SKIN) 'coop-models: back to Link: the pack own Player packs again, none left over'
    # design-custom-models-0145 P3: the model's tunic is your own Link's too (put in, and gone again with Link); a
    # self file naming another file than its own name, or a path outside coop_skin_self, is never put in.
    Write-File (Join-Path $cmoPack 'coop_skin_self\SSLinkv2\Armor_Adult_Zora.pack.zs') 'model zora'
    Write-File (Join-Path $cmoPack 'coop_puppet.json') ('{"actors": [], "skins": [{"id": "SSLinkv2", "self_files": {' +
        '"Pack/Actor/Player_Adult.pack.zs": "coop_skin_self/SSLinkv2/Player_Adult.pack.zs", ' +
        '"Pack/Actor/Armor_Adult_Zora.pack.zs": "coop_skin_self/SSLinkv2/Armor_Adult_Zora.pack.zs", ' +
        '"Pack/Actor/Armor_Adult_Goron.pack.zs": "coop_skin_self/SSLinkv2/Armor_Adult_Zora.pack.zs", ' +
        '"Pack/Actor/Weapon_Sword_Master.pack.zs": "coop_skin_self/SSLinkv2/Weapon_Sword_Master.pack.zs"}}]}')
    Write-File (Join-Path $cmoProfile 'coop-model.txt') 'SSLinkv2'
    [void](Set-KitCoopModelEnv $cmoProfile)
    Check ((Get-Content -Raw (Join-Path $cmoActor 'Armor_Adult_Zora.pack.zs')) -eq 'model zora' -and -not (Test-Path (Join-Path $cmoActor 'Armor_Adult_Goron.pack.zs')) -and -not (Test-Path (Join-Path $cmoActor 'Weapon_Sword_Master.pack.zs'))) 'coop-models P3: your own Link wears the model''s tunic (only its own named tunic files)'
    Write-File (Join-Path $cmoProfile 'coop-model.txt') ''
    [void](Set-KitCoopModelEnv $cmoProfile)
    Check (-not (Test-Path (Join-Path $cmoActor 'Armor_Adult_Zora.pack.zs')) -and (Get-Content -Raw (Join-Path $cmoActor 'Player_Adult.pack.zs')) -eq 'pack own adult') 'coop-models P3: back to Link: the game''s own tunic again (the model''s file gone)'
    # fix-custom-model-pause-preview-0152: the pause menu's own Link (PouchPlayer_<Age>) wears the model too, and is the
    # game's again (no file) with Link; a model of one age brings that age's only.
    Write-File (Join-Path $cmoPack 'coop_skin_self\SSLinkv2\PouchPlayer_Adult.pack.zs') 'menu adult'
    Write-File (Join-Path $cmoPack 'coop_puppet.json') ('{"actors": [], "skins": [{"id": "SSLinkv2", "self_files": {' +
        '"Pack/Actor/Player_Adult.pack.zs": "coop_skin_self/SSLinkv2/Player_Adult.pack.zs", ' +
        '"Pack/Actor/PouchPlayer_Adult.pack.zs": "coop_skin_self/SSLinkv2/PouchPlayer_Adult.pack.zs"}}]}')
    Write-File (Join-Path $cmoProfile 'coop-model.txt') 'SSLinkv2'
    [void](Set-KitCoopModelEnv $cmoProfile)
    [void](Set-KitCoopModelEnv $cmoProfile)
    Check ((Get-Content -Raw (Join-Path $cmoActor 'PouchPlayer_Adult.pack.zs')) -eq 'menu adult' -and -not (Test-Path (Join-Path $cmoActor 'PouchPlayer_Child.pack.zs'))) 'coop-models: the pause menu Link wears the model too (its age only)'
    Write-File (Join-Path $cmoProfile 'coop-model.txt') ''
    [void](Set-KitCoopModelEnv $cmoProfile)
    Check (-not (Test-Path (Join-Path $cmoActor 'PouchPlayer_Adult.pack.zs')) -and (Get-Content -Raw (Join-Path $cmoActor 'Player_Adult.pack.zs')) -eq 'pack own adult') 'coop-models: back to Link: the pause menu Link is the game own again'
    # design-model-folder-weapons-0152: the model's sword is your own Link's too, the game's (or the pack's own) put back
    # with Link; a sheath is never a self file.
    foreach ($f in 'Weapon_Sword_Master', 'Weapon_Sword_Kokiri', 'Weapon_Shield_Hylian', 'Weapon_Sheath_070') { Write-File (Join-Path $cmoPack "coop_skin_self\SSLinkv2\$f.pack.zs") "model $f" }
    Write-File (Join-Path $cmoActor 'Weapon_Sword_Kokiri.pack.zs') 'pack own kokiri'
    Write-File (Join-Path $cmoPack 'coop_puppet.json') ('{"actors": [], "skins": [{"id": "SSLinkv2", "self_files": {' +
        '"Pack/Actor/Player_Adult.pack.zs": "coop_skin_self/SSLinkv2/Player_Adult.pack.zs", ' +
        '"Pack/Actor/Weapon_Sword_Master.pack.zs": "coop_skin_self/SSLinkv2/Weapon_Sword_Master.pack.zs", ' +
        '"Pack/Actor/Weapon_Sword_Kokiri.pack.zs": "coop_skin_self/SSLinkv2/Weapon_Sword_Kokiri.pack.zs", ' +
        '"Pack/Actor/Weapon_Shield_Hylian.pack.zs": "coop_skin_self/SSLinkv2/Weapon_Shield_Hylian.pack.zs", ' +
        '"Pack/Actor/Weapon_Sheath_070.pack.zs": "coop_skin_self/SSLinkv2/Weapon_Sheath_070.pack.zs"}}]}')
    Write-File (Join-Path $cmoProfile 'coop-model.txt') 'SSLinkv2'
    [void](Set-KitCoopModelEnv $cmoProfile)
    $cmoSaid = (Set-KitCoopModelEnv $cmoProfile 6>&1 | Out-String)
    Check ((Get-Content -Raw (Join-Path $cmoActor 'Weapon_Sword_Master.pack.zs')) -eq 'model Weapon_Sword_Master' -and (Get-Content -Raw (Join-Path $cmoActor 'Weapon_Sword_Kokiri.pack.zs')) -eq 'model Weapon_Sword_Kokiri' -and (Get-Content -Raw (Join-Path $cmoActor 'Weapon_Shield_Hylian.pack.zs')) -eq 'model Weapon_Shield_Hylian' -and -not (Test-Path (Join-Path $cmoActor 'Weapon_Sheath_070.pack.zs'))) 'coop-models weapons: your own Link holds the model''s swords and shield (never a sheath file)'
    Check ($cmoSaid -match 'Your model: SSLinkv2 \(adult; Kokiri Sword, Master Sword, Hylian Shield\)\.') "coop-models weapons: the start line names them [$cmoSaid]"
    Write-File (Join-Path $cmoProfile 'coop-model.txt') ''
    [void](Set-KitCoopModelEnv $cmoProfile)
    Check (-not (Test-Path (Join-Path $cmoActor 'Weapon_Sword_Master.pack.zs')) -and -not (Test-Path (Join-Path $cmoActor 'Weapon_Shield_Hylian.pack.zs')) -and (Get-Content -Raw (Join-Path $cmoActor 'Weapon_Sword_Kokiri.pack.zs')) -eq 'pack own kokiri') 'coop-models weapons: back to Link: the swords from before again'
    foreach ($v in 'LICHII_COOP_SKIN', 'LICHII_COOP_MODELS', 'LICHII_COOP_MODEL_FILE') { Remove-Item "env:$v" -ErrorAction SilentlyContinue }
    $pa526 = @(Get-KitPackArgs 'T' '' '')
    Check ($pa526.Count -ge 4 -and $pa526[0] -eq '-I' -and $pa526[1] -eq '-B' -and $pa526[2] -eq '-u' -and $pa526[3] -eq 'T') "row 526: the kit's pack command runs python -I -B -u <tool> [$pa526]"
    $bs526 = [System.IO.File]::ReadAllText((Join-Path $kitSrc 'linux-longshot\scripts\build.sh'))
    Check ($bs526 -match '"\$PY" -I -B -u "\$DATA/tools/puppet_pack/build\.py"' -and $bs526.Contains('about 20 minutes the FIRST time')) 'row 526: the Linux kit runs the pack tool with -u and says the same'
    # Row 526 phase 2: a make stopped by a closed window puts the pack from before back at the next start.
    $ps526 = Join-Path $env:TEMP "oot-526-$PID"
    try {
        $hs526 = Join-Path $ps526 'hs'; $mod526 = Join-Path $ps526 'game\coop-puppet'; $kept526 = Join-Path $ps526 'kept\abc'
        New-Item -ItemType Directory -Force -Path $hs526, "$kept526\coop-puppet", "$mod526\half" | Out-Null
        [System.IO.File]::WriteAllText("$kept526\coop-puppet\coop_puppet.json", '{"old":1}')
        [System.IO.File]::WriteAllText((Join-Path $hs526 'pack-making.txt'), "$kept526`n")
        New-Item -ItemType Directory -Force -Path "$kept526\coop-puppet" | Out-Null
        [System.IO.File]::WriteAllText("$kept526\coop-puppet\coop_puppet.json", '{"other":1}')
        [System.IO.File]::WriteAllText((Join-Path $hs526 'pack-making.txt'), "$kept526`n")
    } finally { Remove-Item -LiteralPath $ps526 -Recurse -Force -ErrorAction SilentlyContinue }
    $formsHs = Join-Path $ph 'forms-hookshot'
    New-Item -ItemType Directory -Force -Path $formsHs | Out-Null
    $env:COOP_ENEMY_FORMS_BUILT = '1'
    Check (@(Get-KitFormsPackArgs $formsHs).Count -eq 0) 'a kit without hookshot\ENEMY-FORMS.txt: no --enemy-forms, whatever the PC''s environment says'
    Remove-Item Env:COOP_ENEMY_FORMS_BUILT
    Write-File (Join-Path $formsHs 'ENEMY-FORMS.txt') 'test'
    Check ((@(Get-KitFormsPackArgs $formsHs) -join ' ') -eq '--enemy-forms') 'a kit with hookshot\ENEMY-FORMS.txt (a forms test module): --enemy-forms'
    Check (@(Get-KitFormsPackArgs '').Count -eq 0) 'no hookshot folder: no --enemy-forms'
    Write-File $man "{`"actors`": [], `"sound`": true, `"hud_icons`": 0, `"tunics`": {`"Red`": [`"x`"]}, `"tool_sha256`": `"$hash`", `"liftable`": true}"
    Check ($null -eq (Get-PuppetPackHint $man $tool)) 'a lifting pack while the kit asks for lifting: nothing said (lift-create-0121)'
    Write-File $man '{"actors": [], "sound": true, "hud_icons": 0, "tunics": {"Red": ["x"]}}'
    Check ((Get-PuppetPackHint $man $tool) -match 'older version of the pack tool') 'sound and no tool hash (a pack from before the hash): made again (pack-retry)'
    Check ($null -eq (Get-PuppetPackHint $man (Join-Path $ph 'no-tool'))) 'no tool hash and no tool folder: nothing said'
    Write-File $man '{"actors": [], "sound": true, "hud_icons": 0}'
    Check ((Get-PuppetPackHint $man $tool) -match 'without the tunic colours.*green.*make-puppet-pack\.cmd') 'a pack from before the tunics: run make-puppet-pack again (#202)'
    Write-File $man "{`"actors`": [], `"sound`": true, `"hud_icons`": 0, `"tunics`": {}, `"tunics_off`": true, `"tool_sha256`": `"$hash`"}"
    Check ($null -eq (Get-PuppetPackHint $man $tool)) 'a --tunics none pack: no tunic line'
    Write-File $man '{"actors": [], "sound": true, "hud_icons": 0, "tunics": {}, "tool_sha256": "0000"}'
    Check ((Get-PuppetPackHint $man $tool) -match 'without the tunic colours') 'a pack with no tunics made: the tunic line first'
    Write-File $man '{"actors": [], "sound": true, "hud_icons": 0, "tunics": {"Red": ["x"]}, "tool_sha256": "0000"}'
    Check ((Get-PuppetPackHint $man $tool) -match 'another version of the pack tool') 'another tool hash: run make-puppet-pack again'
    # An incomplete pack (pack-retry: a tool stopped half way, antivirus): a file the manifest names is gone.
    Write-File (Join-Path $ph 'coop_look\gear.bin') 'gear'
    Write-File $man "{`"actors`": [], `"sound`": true, `"hud_icons`": 0, `"tunics`": {`"Red`": [`"x`"]}, `"look_files`": {`"gear`": `"coop_look/gear.bin`", `"red`": `"coop_look/red.bin`"}, `"tool_sha256`": `"$hash`"}"
    $h = Get-PuppetPackHint $man $tool
    Check ($h -match 'incomplete \(coop_look/red\.bin is missing\)') "a look file gone: incomplete, named [$h]"
    Check ((Test-KitPuppetPackStale $man $tool) -and (Test-KitPuppetPackStale $man (Join-Path $ph 'no-tool'))) 'a look file gone: stale, with or without the tool (the start makes it again)'
    Write-File (Join-Path $ph 'coop_look\red.bin') 'red'
    Check ($null -eq (Get-PuppetPackHint $man $tool)) 'every look file there: nothing said'
    # fix-pack-stale-why-0144 (row 1591): a pack without your own green copy is one the module calls "older than this
    # module": stale, with or without the tool, so the start makes it again; a --tunics none pack needs none.
    Write-File $man "{`"actors`": [], `"sound`": true, `"hud_icons`": 0, `"tunics`": {`"Red`": [`"x`"], `"green`": [`"x`"]}, `"look_files`": {`"gear`": `"coop_look/gear.bin`", `"red`": `"coop_look/red.bin`"}, `"tool_sha256`": `"$hash`"}"
    Check ($null -eq (Get-PuppetPackHint $man $tool)) 'a pack with green and its own green copy: nothing said'
    Remove-Item -LiteralPath (Join-Path $ph 'coop_self\green.Angin_Tile_S_Alb.bntx.zs') -Force
    $h = Get-PuppetPackHint $man $tool
    Check ($h -match 'older than this module \(no own green tunic copies') "no own green copy: older than this module [$h]"
    Check ((Test-KitPuppetPackStale $man $tool) -and (Test-KitPuppetPackStale $man (Join-Path $ph 'no-tool'))) 'no own green copy: stale, with or without the tool'
    $manOff = Join-Path $ph 'off.json'
    Write-File $manOff "{`"actors`": [], `"sound`": true, `"hud_icons`": 0, `"tunics`": {}, `"tunics_off`": true, `"tool_sha256`": `"$hash`"}"
    Check ($null -eq (Get-PuppetPackHint $manOff $tool)) 'no own green copy in a --tunics none pack: nothing said'
    $manRed = Join-Path $ph 'red-only.json'
    Write-File $manRed "{`"actors`": [], `"sound`": true, `"hud_icons`": 0, `"tunics`": {`"Red`": [`"x`"]}, `"tool_sha256`": `"$hash`"}"
    Check ($null -eq (Get-PuppetPackHint $manRed $tool)) 'no own green copy in a pack made without green: nothing said (never made again for it)'
    # design-trial-hud-icons-0152 phase 2: a manifest without "hud_icons" is from an older pack tool (names-only Trial HUD):
    # stale, with or without the tool; "hud_icons": 0 (no icons made) is current, so no pack is made on every start.
    $manHud = Join-Path $ph 'no-hud.json'
    Write-File $manHud "{`"actors`": [], `"sound`": true, `"tunics`": {`"Red`": [`"x`"]}, `"tool_sha256`": `"$hash`"}"
    $h = Get-PuppetPackHint $manHud $tool
    Check ($h -match 'older than this module \(no Trial HUD icons\).*make-puppet-pack\.cmd') "no hud_icons key: older than this module [$h]"
    Check ((Test-KitPuppetPackStale $manHud $tool) -and (Test-KitPuppetPackStale $manHud (Join-Path $ph 'no-tool'))) 'no hud_icons key: stale, with or without the tool'
    Check ($null -eq (Get-PuppetPackHint $manRed $tool)) 'a pack with "hud_icons": 0: nothing said (never made again for it)'
    Write-File (Join-Path $ph 'coop_self\green.Angin_Tile_S_Alb.bntx.zs') 'GREENS'
    Write-File $man "{`"actors`": [], `"sound`": true, `"hud_icons`": 0, `"tunics`": {`"Red`": [`"x`", `"Tex/gone.bntx.zs`"], `"Blue`": [`"y`"]}, `"tool_sha256`": `"$hash`"}"
    $h = Get-PuppetPackHint $man $tool
    Check ($h -match 'incomplete \(romfs/Tex/gone\.bntx\.zs is missing and 1 more\)') "tunic files gone: incomplete, the first named and how many more [$h]"
    Check (@(Get-KitPuppetPackGaps $man ([System.IO.File]::ReadAllText($man) | ConvertFrom-Json)).Count -eq 2) 'pack gaps: two tunic files gone'
    Write-File $man '{ not json'
    Check ((Get-PuppetPackHint $man $tool) -match 'could not be read') 'a broken coop_puppet.json: a line, no throw'
    Check ((Get-PuppetPackHint (Join-Path $ph 'none.json') $tool) -match 'could not be read') 'a missing coop_puppet.json: a line, no throw'
    # A Hookshot-only kit has no make-puppet-pack.cmd: play.ps1 points the hints at the launcher.
    $packRemake = $script:KitPackRemake
    $script:KitPackRemake = 'Start "Start Squadala.bat" again: it makes the pack again.'
    Write-File $man '{"actors": [], "sound": true, "hud_icons": 0}'
    $h = Get-PuppetPackHint $man $tool
    Check ($h -match 'Start Squadala\.bat' -and $h -notmatch 'make-puppet-pack') "a Hookshot-only kit: the pack hint names the launcher [$h]"
    $script:KitPackRemake = $packRemake
    # Your own Link in your colour (#202): the nearest preset, as coop_colors.cpp TunicOf.
    Check ((Get-KitTunic 'red') -eq 'red') 'tunic: red'
    Check ((Get-KitTunic ' Blue ') -eq 'blue') 'tunic: a name, any case'
    Check ((Get-KitTunic '#FF3333') -eq 'red') 'tunic: #RRGGBB nearest'
    Check ((Get-KitTunic 'A0A0A0') -eq 'white') 'tunic: gray is white, as the emulator says'
    Check ((Get-KitTunic 'gray') -eq 'white') 'tunic: the name gray too'
    Check ((Get-KitTunic 'green') -eq 'green') 'tunic: green'
    Check ((Get-KitTunic 'blurple') -eq '') 'tunic: not a colour'
    Check ((Get-KitTunic '') -eq '') 'tunic: none chosen'
    $sp = Join-Path $ph 'self-pack'
    New-Item -ItemType Directory -Force -Path (Join-Path $sp 'coop_self') | Out-Null
    Write-File (Join-Path $sp 'coop_self\red.bntx.zs') 'RED'
    Write-File (Join-Path $sp 'coop_puppet.json') '{"tunics": {"red": ["x"], "green": ["y"]}, "self_tiles": {"red": "coop_self/red.bntx.zs"}}'
    $tile = Join-Path $sp 'romfs\Tex\Angin_Tile_A_Alb.bntx.zs'
    Check ((Set-KitSelfTunic $sp 'red') -eq 'red') 'self tunic: red put in'
    Check ((Test-Path -LiteralPath $tile) -and [System.IO.File]::ReadAllText($tile) -eq 'RED') 'self tunic: the red tile over the game''s'
    Check ((Set-KitSelfTunic $sp 'blue') -eq '') 'self tunic: no blue in the pack: none'
    Check (-not (Test-Path -LiteralPath $tile)) 'self tunic: and the old copy taken away'
    [void](Set-KitSelfTunic $sp 'red')
    Check ((Set-KitSelfTunic $sp 'green') -eq '' -and -not (Test-Path -LiteralPath $tile)) 'self tunic: green: the game''s own tile'
    [void](Set-KitSelfTunic $sp 'red')
    Check ((Set-KitSelfTunic $sp '') -eq '' -and -not (Test-Path -LiteralPath $tile)) 'self tunic: no colour: the game''s own tile'
    Write-File (Join-Path $sp 'coop_puppet.json') '{"tunics": {"red": ["x"]}, "self_tiles": {"red": "coop_self/red.bntx.zs"}}'
    Check ((Set-KitSelfTunic $sp 'red') -eq '' -and -not (Test-Path -LiteralPath $tile)) 'self tunic: no green puppet in the pack: none (green players would wear yours)'
    Write-File (Join-Path $sp 'coop_puppet.json') '{ not json'
    Check ((Set-KitSelfTunic $sp 'red') -eq '') 'self tunic: a broken coop_puppet.json: none, no throw'
    Check ((Set-KitSelfTunic (Join-Path $ph 'no-pack') 'red') -eq '') 'self tunic: no pack: none, no throw'
    # the dark tile (the child's tunic body, #202): copied with the main one, taken away with it
    Write-File (Join-Path $sp 'coop_self\red.dark.bntx.zs') 'REDDARK'
    Write-File (Join-Path $sp 'coop_puppet.json') '{"tunics": {"red": ["x"], "green": ["y"]}, "self_tiles": {"red": "coop_self/red.bntx.zs"}, "self_dark_tiles": {"red": "coop_self/red.dark.bntx.zs"}}'
    $dark = Join-Path $sp 'romfs\Tex\Angin_Tile_A_Dark_Alb.bntx.zs'
    Check ((Set-KitSelfTunic $sp 'red') -eq 'red' -and (Test-Path -LiteralPath $dark) -and [System.IO.File]::ReadAllText($dark) -eq 'REDDARK') 'self tunic: the red dark tile over the game''s'
    Check ((Set-KitSelfTunic $sp 'green') -eq '' -and -not (Test-Path -LiteralPath $dark) -and -not (Test-Path -LiteralPath $tile)) 'self tunic: green: the game''s own dark tile too'
    Write-File (Join-Path $sp 'coop_puppet.json') '{"tunics": {"red": ["x"], "green": ["y"]}, "self_tiles": {"red": "coop_self/red.bntx.zs"}}'
    Write-File $dark 'STALE'
    Check ((Set-KitSelfTunic $sp 'red') -eq 'red' -and -not (Test-Path -LiteralPath $dark)) 'self tunic: an older pack without dark tiles: no stale dark copy'
    # self_files (#202 adult): every tunic texture of your colour, all taken away on a change
    Write-File (Join-Path $sp 'coop_self\red.vest.bntx.zs') 'REDVEST'
    Write-File (Join-Path $sp 'coop_puppet.json') '{"tunics": {"red": ["x"], "green": ["y"]}, "self_files": {"red": {"Tex/Angin_Tile_A_Alb.bntx.zs": "coop_self/red.bntx.zs", "Tex/Angin_Tile_A_Dark_Alb.bntx.zs": "coop_self/red.dark.bntx.zs", "Tex/Mt_Vest_Player_Adult_Alb.bntx.zs": "coop_self/red.vest.bntx.zs", "../evil.bntx.zs": "coop_self/red.vest.bntx.zs"}}}'
    $vest = Join-Path $sp 'romfs\Tex\Mt_Vest_Player_Adult_Alb.bntx.zs'
    Check ((Set-KitSelfTunic $sp 'red') -eq 'red' -and [System.IO.File]::ReadAllText($vest) -eq 'REDVEST' -and [System.IO.File]::ReadAllText($dark) -eq 'REDDARK' -and [System.IO.File]::ReadAllText($tile) -eq 'RED') 'self tunic: self_files: tile, dark tile and vest put in'
    Check (-not (Test-Path -LiteralPath (Join-Path $sp 'evil.bntx.zs'))) 'self tunic: self_files: a path outside Tex/ is not written'
    Check ((Set-KitSelfTunic $sp 'green') -eq '' -and -not (Test-Path -LiteralPath $vest) -and -not (Test-Path -LiteralPath $dark) -and -not (Test-Path -LiteralPath $tile)) 'self tunic: self_files: green takes every copy away'
    # the adult's model copy (bigrun5): from the pack's romfs over Model/Player_Adult
    New-Item -ItemType Directory -Force -Path (Join-Path $sp 'romfs\Model') | Out-Null
    Write-File (Join-Path $sp 'romfs\Model\CoopTunic_Adult_Red.Player_Adult.bfres.zs') 'REDMODEL'
    Write-File (Join-Path $sp 'coop_puppet.json') '{"tunics": {"red": ["x"], "green": ["y"]}, "self_files": {"red": {"Tex/Angin_Tile_A_Alb.bntx.zs": "coop_self/red.bntx.zs", "Model/Player_Adult.Player_Adult.bfres.zs": "romfs/Model/CoopTunic_Adult_Red.Player_Adult.bfres.zs", "Model/Other.bfres.zs": "coop_self/red.bntx.zs"}}}'
    $model = Join-Path $sp 'romfs\Model\Player_Adult.Player_Adult.bfres.zs'
    Check ((Set-KitSelfTunic $sp 'red') -eq 'red' -and [System.IO.File]::ReadAllText($model) -eq 'REDMODEL') 'self tunic: self_files: the adult model copy put in'
    Check (-not (Test-Path -LiteralPath (Join-Path $sp 'romfs\Model\Other.bfres.zs'))) 'self tunic: self_files: no other model path written'
    Check ((Set-KitSelfTunic $sp '') -eq '' -and -not (Test-Path -LiteralPath $model) -and (Test-Path -LiteralPath (Join-Path $sp 'romfs\Model\CoopTunic_Adult_Red.Player_Adult.bfres.zs'))) 'self tunic: self_files: no colour takes the model copy away, the puppet''s stays'
    # the child's model copy too (colour-agree), and a copy of it left from a start in a colour
    Write-File (Join-Path $sp 'romfs\Model\CoopTunic_Child_Red.Player_Child.bfres.zs') 'REDCHILD'
    Write-File (Join-Path $sp 'coop_puppet.json') '{"tunics": {"red": ["x"], "green": ["y"]}, "self_files": {"red": {"Tex/Angin_Tile_A_Alb.bntx.zs": "coop_self/red.bntx.zs", "Model/Player_Child.Player_Child.bfres.zs": "romfs/Model/CoopTunic_Child_Red.Player_Child.bfres.zs"}}}'
    $childModel = Join-Path $sp 'romfs\Model\Player_Child.Player_Child.bfres.zs'
    Check ((Set-KitSelfTunic $sp 'red') -eq 'red' -and [System.IO.File]::ReadAllText($childModel) -eq 'REDCHILD') 'self tunic: self_files: the child model copy put in'
    Check ((Set-KitSelfTunic $sp 'green') -eq '' -and -not (Test-Path -LiteralPath $childModel)) 'self tunic: green takes the child model copy away'
    [void](Set-KitSelfTunic $sp 'red')
    Write-File (Join-Path $sp 'coop_puppet.json') '{"tunics": {"red": ["x"], "green": ["y"]}, "self_tiles": {"red": "coop_self/red.bntx.zs"}}'
    Check ((Set-KitSelfTunic $sp 'red') -eq 'red' -and -not (Test-Path -LiteralPath $childModel)) 'self tunic: an older pack: no stale child model copy'
    # colour-agree packs: your own S textures and model copies, no game-name tile in self_files
    Write-File (Join-Path $sp 'coop_self\red.Angin_Tile_S_Alb.bntx.zs') 'REDS'
    Write-File (Join-Path $sp 'coop_self\red.Player_Child.bfres.zs') 'REDCHILDS'
    Write-File (Join-Path $sp 'coop_self\black.Angin_Tile_S_Alb.bntx.zs') 'BLACKS'
    Write-File (Join-Path $sp 'coop_puppet.json') '{"tunics": {"red": ["x"], "green": ["y"]}, "self_files": {"red": {"Tex/Angin_Tile_S_Alb.bntx.zs": "coop_self/red.Angin_Tile_S_Alb.bntx.zs", "Model/Player_Child.Player_Child.bfres.zs": "coop_self/red.Player_Child.bfres.zs"}, "black": {"Tex/Angin_Tile_S_Alb.bntx.zs": "coop_self/black.Angin_Tile_S_Alb.bntx.zs"}}}'
    $sTile = Join-Path $sp 'romfs\Tex\Angin_Tile_S_Alb.bntx.zs'
    Check ((Set-KitSelfTunic $sp 'black') -eq 'black' -and [System.IO.File]::ReadAllText($sTile) -eq 'BLACKS' -and -not (Test-Path -LiteralPath $childModel) -and -not (Test-Path -LiteralPath $tile)) 'self tunic: S set: black put in, no game-name tile'
    Check ((Set-KitSelfTunic $sp 'pink') -eq '' -and -not (Test-Path -LiteralPath $sTile)) 'self tunic: S set: a colour the pack lacks takes the stale black away'
    Check ((Set-KitSelfTunic $sp 'red') -eq 'red' -and [System.IO.File]::ReadAllText($sTile) -eq 'REDS' -and [System.IO.File]::ReadAllText($childModel) -eq 'REDCHILDS') 'self tunic: S set: red tile and own child model'
    Check ((Set-KitSelfTunic $sp '') -eq '' -and -not (Test-Path -LiteralPath $sTile) -and -not (Test-Path -LiteralPath $childModel)) 'self tunic: S set: no colour takes them away'
    # npc-colour: a pack with green's own copies: green and no colour wear them (the game's tunic textures
    # are on Mido's and Saria's models, so your own Link never wears the game's own)
    Write-File (Join-Path $sp 'coop_self\green.Angin_Tile_S_Alb.bntx.zs') 'GREENS'
    Write-File (Join-Path $sp 'coop_puppet.json') '{"tunics": {"red": ["x"], "green": ["y"]}, "self_files": {"red": {"Tex/Angin_Tile_S_Alb.bntx.zs": "coop_self/red.Angin_Tile_S_Alb.bntx.zs", "Model/Player_Child.Player_Child.bfres.zs": "coop_self/red.Player_Child.bfres.zs"}, "green": {"Tex/Angin_Tile_S_Alb.bntx.zs": "coop_self/green.Angin_Tile_S_Alb.bntx.zs"}}}'
    foreach ($c in 'green', '', 'nope') {
        [void](Set-KitSelfTunic $sp 'red')
        Check ((Set-KitSelfTunic $sp $c) -eq 'green' -and [System.IO.File]::ReadAllText($sTile) -eq 'GREENS' -and -not (Test-Path -LiteralPath $childModel)) "self tunic: green's own copies for '$c'"
    }
    # -Painted (Longshot): the module paints your exact colour on green's files, so a pack with green's own
    # files and coop_look/green.bin gets green's whatever the colour; the emulator (no -Painted) your colour's
    Write-File (Join-Path $sp 'coop_puppet.json') '{"tunics": {"red": ["x"], "green": ["y"]}, "self_files": {"red": {"Tex/Angin_Tile_S_Alb.bntx.zs": "coop_self/red.Angin_Tile_S_Alb.bntx.zs", "Model/Player_Child.Player_Child.bfres.zs": "coop_self/red.Player_Child.bfres.zs"}, "green": {"Tex/Angin_Tile_S_Alb.bntx.zs": "coop_self/green.Angin_Tile_S_Alb.bntx.zs"}}, "look_files": {"green": "coop_look/green.bin"}}'
    Check ((Set-KitSelfTunic $sp 'red' -Painted) -eq 'red' -and [System.IO.File]::ReadAllText($sTile) -eq 'REDS') 'self tunic: -Painted, no coop_look/green.bin on disk: your colour''s files'
    New-Item -ItemType Directory -Force -Path (Join-Path $sp 'coop_look') | Out-Null
    Write-File (Join-Path $sp 'coop_look\green.bin') 'LOOK'
    foreach ($c in 'red', '#FF3333', '', 'green') {
        [void](Set-KitSelfTunic $sp 'red')
        Check ((Set-KitSelfTunic $sp $c -Painted) -eq 'green' -and [System.IO.File]::ReadAllText($sTile) -eq 'GREENS' -and -not (Test-Path -LiteralPath $childModel)) "self tunic: -Painted: green's files for '$c'"
    }
    Check ((Set-KitSelfTunic $sp 'red') -eq 'red' -and [System.IO.File]::ReadAllText($sTile) -eq 'REDS') 'self tunic: no -Painted (the emulator): your colour''s files'
    $oldColor = $env:LICHII_COOP_COLOR; $oldTunics = $env:LICHII_COOP_TUNICS; $oldSelf = $env:LICHII_COOP_SELF_TUNIC
    try {
        $env:LICHII_COOP_COLOR = 'red'; $env:LICHII_COOP_TUNICS = $null
        $said = @(Use-KitPuppetPack (Join-Path $sp 'coop_puppet.json') (Join-Path $ph 'no-tool') @('MISSING') -Painted 6>&1)
        Check ($said[-1] -eq $true -and $env:LICHII_COOP_SELF_TUNIC -eq 'green' -and [System.IO.File]::ReadAllText($sTile) -eq 'GREENS' -and (($said -join '|') -match 'painted on in the game')) "pack step -Painted: green's files, your colour painted [$($said -join '|')]"
    } finally { $env:LICHII_COOP_COLOR = $oldColor; $env:LICHII_COOP_TUNICS = $oldTunics; $env:LICHII_COOP_SELF_TUNIC = $oldSelf }
    Remove-Item -LiteralPath (Join-Path $sp 'coop_look') -Recurse -Force
    # a pack made again by an older tool (self_tiles only): the newer copies do not stay
    [void](Set-KitSelfTunic $sp 'red')
    Write-File $vest 'STALEVEST'
    Write-File (Join-Path $sp 'romfs\Tex\Mt_Angin_Acs_Player_Adult_Alb.bntx.zs') 'STALEACS'
    Write-File (Join-Path $sp 'coop_puppet.json') '{"tunics": {"red": ["x"], "green": ["y"]}, "self_tiles": {"red": "coop_self/red.bntx.zs"}}'
    Check ((Set-KitSelfTunic $sp 'red') -eq 'red' -and -not (Test-Path -LiteralPath $model) -and -not (Test-Path -LiteralPath $vest) -and -not (Test-Path -LiteralPath (Join-Path $sp 'romfs\Tex\Mt_Angin_Acs_Player_Adult_Alb.bntx.zs')) -and [System.IO.File]::ReadAllText($tile) -eq 'RED') 'self tunic: an older pack: no stale model, vest or acs copy'
    # Use-KitPuppetPack: one pack step for the emulator and Hookshot (play.ps1, G5)
    $oldEnv = @{}; foreach ($n in 'LICHII_COOP_COLOR', 'LICHII_COOP_TUNICS', 'LICHII_COOP_SELF_TUNIC', 'LICHII_COOP_PUPPET') { $oldEnv[$n] = [Environment]::GetEnvironmentVariable($n) }
    try {
        Write-File (Join-Path $sp 'coop_puppet.json') '{"sound": true, "hud_icons": 0, "tunics": {"red": ["x"], "green": ["y"]}, "self_tiles": {"red": "coop_self/red.bntx.zs"}}'
        $env:LICHII_COOP_COLOR = 'red'; $env:LICHII_COOP_TUNICS = $null; $env:LICHII_COOP_SELF_TUNIC = $null; $env:LICHII_COOP_PUPPET = '1'
        $said = @(Use-KitPuppetPack (Join-Path $sp 'coop_puppet.json') (Join-Path $ph 'no-tool') @('MISSING') 6>&1)
        Check ($said[-1] -eq $true -and $env:LICHII_COOP_SELF_TUNIC -eq 'red' -and [System.IO.File]::ReadAllText($tile) -eq 'RED') "pack step: found, red: LICHII_COOP_SELF_TUNIC=red and the tile in [$($said -join '|')]"
        Check ((($said -join '|') -match 'Puppet pack: found\.') -and (($said -join '|') -match 'Your Link: the red tunic') -and $env:LICHII_COOP_PUPPET -eq '1') 'pack step: found: the lines said, puppets stay on'
        $env:LICHII_COOP_TUNICS = '0'
        $said = @(Use-KitPuppetPack (Join-Path $sp 'coop_puppet.json') (Join-Path $ph 'no-tool') @('MISSING') 6>&1)
        Check (-not $env:LICHII_COOP_SELF_TUNIC -and -not (Test-Path -LiteralPath $tile)) 'pack step: LICHII_COOP_TUNICS=0: no own colour, the game''s tile'
        $env:LICHII_COOP_TUNICS = $null
        Write-File (Join-Path $sp 'coop_puppet.json') '{"sound": true, "hud_icons": 0, "tunics": {}}'
        $said = @(Use-KitPuppetPack (Join-Path $sp 'coop_puppet.json') (Join-Path $ph 'no-tool') @('MISSING') 6>&1)
        Check ((($said -join '|') -match 'without the tunic colours') -and (($said -join '|') -match 'Your Link stays green') -and -not $env:LICHII_COOP_SELF_TUNIC) "pack step: an old pack: the hint and 'stays green' [$($said -join '|')]"
        # Set-KitDefaultColor: no colour chosen = the colour of the likely player number, own Link included
        $env:LICHII_COOP_COLOR = $null
        $said = @(Set-KitDefaultColor 'host' '127.0.0.1' 6>&1)
        Check ($said[-1] -eq 'blue' -and $env:LICHII_COOP_COLOR -eq 'blue' -and (($said -join '|') -match 'player 1')) "default colour: the host is blue [$($said -join '|')]"
        Write-File (Join-Path $sp 'coop_puppet.json') '{"sound": true, "hud_icons": 0, "tunics": {"blue": ["x"], "green": ["y"]}, "self_tiles": {"blue": "coop_self/blue.bntx.zs"}}'
        Write-File (Join-Path $sp 'coop_self\blue.bntx.zs') 'BLUE'
        [void](Use-KitPuppetPack (Join-Path $sp 'coop_puppet.json') (Join-Path $ph 'no-tool') @('MISSING') 6>&1)
        Check ($env:LICHII_COOP_SELF_TUNIC -eq 'blue' -and [System.IO.File]::ReadAllText($tile) -eq 'BLUE') 'default colour: the host''s own Link wears the blue tile'
        $env:LICHII_COOP_COLOR = $null
        Check ((Set-KitDefaultColor 'join' '203.0.113.7:27510' 6>$null) -eq 'red' -and $env:LICHII_COOP_COLOR -eq 'red') 'default colour: a joiner is red'
        $env:LICHII_COOP_COLOR = $null
        Check ((Set-KitDefaultColor 'join' '127.0.0.1' 6>$null) -eq 'red') 'default colour: a relay join (127.0.0.1) is no host: red'
        Check ((Set-KitDefaultColor 'join' '10.0.0.2' 6>$null) -eq '' -and $env:LICHII_COOP_COLOR -eq 'red') 'default colour: one already set is kept'
        $env:LICHII_COOP_COLOR = 'purple'
        Check ((Set-KitDefaultColor 'host' '' 6>$null) -eq '' -and $env:LICHII_COOP_COLOR -eq 'purple') 'default colour: a chosen colour is kept'
        $env:LICHII_COOP_COLOR = $null; $env:LICHII_COOP_TUNICS = 'off'
        Check ((Set-KitDefaultColor 'host' '' 6>$null) -eq '' -and -not $env:LICHII_COOP_COLOR) 'default colour: LICHII_COOP_TUNICS=off: none'
        $env:LICHII_COOP_TUNICS = $null
        Check ((Set-KitDefaultColor '' '' 6>$null) -eq '' -and -not $env:LICHII_COOP_COLOR) 'default colour: alone (no server): none'
        $env:LICHII_COOP_SELF_TUNIC = 'red'
        $said = @(Use-KitPuppetPack (Join-Path $ph 'no-pack\coop_puppet.json') (Join-Path $ph 'no-tool') @('MISSING 1', 'MISSING 2') 6>&1)
        Check ($said[-1] -eq $false -and (($said -join '|') -match 'MISSING 1\|MISSING 2') -and -not $env:LICHII_COOP_PUPPET -and -not $env:LICHII_COOP_SELF_TUNIC) "pack step: no pack: the given lines, puppets and own colour off [$($said -join '|')]"
    } finally {
        foreach ($n in $oldEnv.Keys) { [Environment]::SetEnvironmentVariable($n, $oldEnv[$n]) }
    }
} finally {
    Remove-Item -LiteralPath $ph -Recurse -Force -ErrorAction SilentlyContinue
}
$tmp = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-launch-test-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$oldApi = $env:OOT_COOP_UPDATE_API
try {
    # The fake newer release: a kit zip, its checksum, and the release list.
    $src = Join-Path $tmp 'src'
    New-Kit (Join-Path $src 'oot-coop-v0.1.0-beta4') 'v0.1.0-beta4' 'new'
    $assets = Join-Path $tmp 'assets'
    New-Item -ItemType Directory -Force -Path $assets | Out-Null
    $zip = Join-Path $assets 'oot-coop-v0.1.0-beta4.zip'
    & "$env:SystemRoot\System32\tar.exe" -a -c -f $zip -C $src 'oot-coop-v0.1.0-beta4'
    if ($LASTEXITCODE -ne 0) { throw 'tar failed' }
    $hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
    [System.IO.File]::WriteAllText("$zip.sha256", "$hash  oot-coop-v0.1.0-beta4.zip`n")
    [System.IO.File]::WriteAllText("$assets\bad.sha256", ('0' * 64) + "`n")
    function Write-List([string]$Path, [string]$Sum) {
        $json = ConvertTo-Json -Depth 5 @(@{ tag_name = 'v0.1.0-beta4'; draft = $false; html_url = 'local'; assets = @(
            @{ name = 'oot-coop-v0.1.0-beta4.zip'; browser_download_url = $zip; size = (Get-Item $zip).Length },
            @{ name = 'oot-coop-v0.1.0-beta4.zip.sha256'; browser_download_url = $Sum; size = 80 }) })
        [System.IO.File]::WriteAllText($Path, $json)
    }
    $good = Join-Path $tmp 'releases.json'; Write-List $good "$zip.sha256"
    $damaged = Join-Path $tmp 'releases-bad.json'; Write-List $damaged "$assets\bad.sha256"

    # play.cmd -Server 127.0.0.1 -Name Saria: no questions, starts the stub. $Answer is what
    # the player types at the update question (nothing: the default).
    function Start-Play([string]$Kit, [string]$Answer, [string]$Api) {
        $env:OOT_COOP_UPDATE_API = $Api
        $in = Join-Path $tmp 'answer.txt'
        [System.IO.File]::WriteAllText($in, "$Answer`r`n")
        $sw = [Diagnostics.Stopwatch]::StartNew()
        $script:out = cmd /c "`"$Kit\play.cmd`" -Server 127.0.0.1 -Name Saria -Port 27510 < `"$in`"" 2>&1
        $script:code = $LASTEXITCODE
        $script:seconds = $sw.Elapsed.TotalSeconds
    }
    function Get-Played([string]$Kit) { @(Get-Content -LiteralPath (Join-Path $Kit 'played.txt') -ErrorAction SilentlyContinue | ForEach-Object { $_.Trim() }) }
    # The start's one line about its update step (play.ps1 Write-KitUpdateLine, logs\update-starts.txt): one, and what it says.
    function Test-UpdateLine([string]$Kit, [string]$Want, [string]$Run) {
        $rows = @(Get-Content -LiteralPath (Join-Path $Kit 'logs\update-starts.txt') -ErrorAction SilentlyContinue)
        Check ($rows.Count -eq 1 -and $rows[0] -match $Want) "${Run}: one update line says so [$($rows -join ' | ')]"
    }
    function Test-Started([string]$Kit, [string]$Run) {
        Check (($out -join ' ') -match 'Emulator started') "${Run}: the game starts"
        Check ((Read-File "$Kit\emulator\user\config\coop.ini") -match '(?m)^name = Saria') "${Run}: coop.ini is written"
    }

    # A newer release, the player says yes: the kit updates and the NEW play.ps1 starts the game.
    $kit = Join-Path $tmp 'kit yes (1)'; New-Kit $kit 'v0.1.0-beta3' 'old'
    Write-File "$kit\emulator\user\keys\prod.keys" 'my keys'
    Start-Play $kit 'y' $good
    Check ($code -eq 0) "asked, yes: play ran ($(($out | Select-Object -Last 1) -join ''))"
    Check (($out -join ' ') -match 'Co-op v0\.1\.0-beta4 is out\. Update now\?') 'the question names the new version'
    Check (((Get-Played $kit) -join '|') -eq 'new NoUpdate') 'the old play.ps1 hands over to the new one (and does not start the game itself)'
    # (a flake here once had no trace: what the update said, when it did not hand over)
    if (((Get-Played $kit) -join '|') -ne 'new NoUpdate') { Write-Host "     the update said: $(($out | Select-Object -Last 15) -join ' | ')" }
    Check ((Get-Content "$kit\VERSION.txt" -TotalCount 1) -match 'v0\.1\.0-beta4') 'the kit is the new version'
    Check ((Read-File "$kit\emulator\lichii.exe") -match 'coop: loaded v0\.1\.0-beta4') 'the emulator is the new one'
    Check ((Read-File "$kit\emulator\user\keys\prod.keys") -eq 'my keys') 'the keys are kept'
    Test-Started $kit 'asked, yes'
    Test-UpdateLine $kit 'update: checked: updated from v0\.1\.0-beta3 to v0\.1\.0-beta4$' 'asked, yes'

    # No key at all (an unattended start): yes.
    $kit = Join-Path $tmp 'kit default'; New-Kit $kit 'v0.1.0-beta3' 'old'
    Start-Play $kit '' $good
    Check (((Get-Played $kit) -join '|') -eq 'new NoUpdate') 'no answer: updated and the new kit started'

    # Declined: the old kit starts as it is.
    $kit = Join-Path $tmp 'kit no'; New-Kit $kit 'v0.1.0-beta3' 'old'
    Start-Play $kit 'n' $good
    Check (((Get-Played $kit) -join '|') -eq 'old') "declined: only the old play.ps1 ran [$((Get-Played $kit) -join '|')]"
    Check ((Get-Content "$kit\VERSION.txt" -TotalCount 1) -match 'v0\.1\.0-beta3') 'declined: the kit is unchanged'
    Test-Started $kit 'declined'
    Test-UpdateLine $kit 'update: skipped: v0\.1\.0-beta4 is out; the player said no$' 'declined'

    # auto_update = yes: no question.
    $kit = Join-Path $tmp 'kit auto yes'; New-Kit $kit 'v0.1.0-beta3' 'old'
    $o = "$kit\coop-options.ini"; [System.IO.File]::WriteAllText($o, ([System.IO.File]::ReadAllText($o) -replace 'auto_update = ask', 'auto_update = yes'))
    Start-Play $kit 'n' $good
    Check (($out -join ' ') -notmatch 'Update now\?' -and ($out -join ' ') -match 'auto_update = yes') 'auto_update = yes: no question'
    Check (((Get-Played $kit) -join '|') -eq 'new NoUpdate') 'auto_update = yes: updated and the new kit started'
    Check ([System.IO.File]::ReadAllText($o) -match '(?m)^auto_update = yes') 'auto_update = yes: the player''s choice is kept'

    # auto_update = no: only says so.
    $kit = Join-Path $tmp 'kit auto no'; New-Kit $kit 'v0.1.0-beta3' 'old'
    $o = "$kit\coop-options.ini"; [System.IO.File]::WriteAllText($o, ([System.IO.File]::ReadAllText($o) -replace 'auto_update = ask', 'auto_update = no'))
    Start-Play $kit 'y' $good
    Check (($out -join ' ') -match 'run Update\.bat' -and ($out -join ' ') -notmatch 'Update now\?') 'auto_update = no: says one is out, no question'
    Check (((Get-Played $kit) -join '|') -eq 'old' -and (Get-Content "$kit\VERSION.txt" -TotalCount 1) -match 'beta3') 'auto_update = no: the old kit starts unchanged'

    # Nothing newer.
    $kit = Join-Path $tmp 'kit newest'; New-Kit $kit 'v0.1.0-beta4' 'old'
    Start-Play $kit 'y' $good
    Check (($out -join ' ') -notmatch 'is out' -and ((Get-Played $kit) -join '|') -eq 'old') 'nothing newer: no question, the kit starts'
    Test-Started $kit 'nothing newer'
    Test-UpdateLine $kit 'update: checked: no newer release for this kit \(v0\.1\.0-beta4\)$' 'nothing newer'

    # No network (the list cannot be read): starts as now, quickly.
    $kit = Join-Path $tmp 'kit offline'; New-Kit $kit 'v0.1.0-beta3' 'old'
    Start-Play $kit 'y' (Join-Path $tmp 'no-such-list.json')
    Check (($out -join ' ') -notmatch 'is out' -and ((Get-Played $kit) -join '|') -eq 'old') 'no network: no question, the kit starts'
    Check ($seconds -lt 15) ("no network: started in {0:N1} s" -f $seconds)
    Test-Started $kit 'no network'
    Test-UpdateLine $kit 'update: failed: the check: \S' 'no network'

    # A damaged download: the update fails, nothing changes, the old kit starts.
    $kit = Join-Path $tmp 'kit damaged'; New-Kit $kit 'v0.1.0-beta3' 'old'
    Start-Play $kit 'y' $damaged
    Check (($out -join ' ') -match 'damaged' -and ($out -join ' ') -match 'this version starts as it is') 'a failed update says so'
    Check (((Get-Played $kit) -join '|') -eq 'old' -and (Get-Content "$kit\VERSION.txt" -TotalCount 1) -match 'beta3') 'a failed update: the old kit starts unchanged'
    Test-Started $kit 'failed update'
    Test-UpdateLine $kit 'update: failed: the update to v0\.1\.0-beta4 ended 1: .*damaged' 'failed update'

    # An update that did not finish (update-in-progress.txt): asked again, and done.
    $kit = Join-Path $tmp 'kit unfinished'; New-Kit $kit 'v0.1.0-beta4' 'old'
    Write-File "$kit\update-in-progress.txt" 'Update.bat was updating this kit'
    Start-Play $kit 'y' $good
    Check (($out -join ' ') -match 'did not finish') 'an unfinished update is named'
    Check (((Get-Played $kit) -join '|') -eq 'new NoUpdate' -and -not (Test-Path "$kit\update-in-progress.txt")) 'an unfinished update is done, then the new kit starts'

    # EDEN_NX2_GPL from coop-options.ini reaches the emulator and the AMD rule leaves it.
    $kit = Join-Path $tmp 'kit gpl'; New-Kit $kit 'v0.1.0-beta4' 'old'
    Add-Content -LiteralPath "$kit\coop-options.ini" -Value 'EDEN_NX2_GPL=1'
    Start-Play $kit '' (Join-Path $tmp 'no-such-releases.json')
    Check (($out -join ' ') -match 'Option: EDEN_NX2_GPL=1' -and ($out -join ' ') -notmatch 'AMD GPU found') 'EDEN_NX2_GPL in coop-options.ini is passed and wins over the AMD rule'
    Test-Started $kit 'EDEN_NX2_GPL option'

    # A puppet pack made before sound: one line asks for make-puppet-pack, and the game starts.
    $kit = Join-Path $tmp 'kit pack'; New-Kit $kit 'v0.1.0-beta4' 'old'
    Write-File "$kit\emulator\user\load\0400486024DEC000\coop-puppet\coop_puppet.json" '{"actors": []}'
    Start-Play $kit '' (Join-Path $tmp 'no-such-releases.json')
    Check (($out -join ' ') -match 'Puppet pack: found\. Puppet pack: made without the other players'' sounds\. Run make-puppet-pack\.cmd again') "an old puppet pack: the sound line [$(($out | Select-String 'Puppet pack') -join ' / ')]"
    Test-Started $kit 'old puppet pack'
    # A game mod installed (issue 136): play stops before the server or the game starts, and
    # names the folder; turned off in the game's Add-Ons, the game starts.
    $kit = Join-Path $tmp 'kit mod'; New-Kit $kit 'v0.1.0-beta4' 'old'
    Write-File "$kit\emulator\user\load\0400486024DEC000\coop-puppet\coop_puppet.json" '{"actors": [], "sound": true, "hud_icons": 0}'
    Write-File "$kit\emulator\user\load\0400486024DEC000\Hyrule-Cheat-Menu\exefs\subsdk8" 'x'
    Start-Play $kit '' (Join-Path $tmp 'no-such-releases.json')
    Check (($out -join ' ') -match 'Press any key') 'a mod: play stops with an error (play.cmd pauses so the player can read it)'
    Check (($out -join ' ') -match 'Code and cheat mods are not supported in co-op' -and ($out -join ' ') -match 'Hyrule-Cheat-Menu') "a mod: the message names it [$(($out | Select-String 'mods|Hyrule') -join ' / ')]"
    Check (($out -join ' ') -notmatch 'Emulator started') 'a mod: the game does not start'
    Write-File "$kit\emulator\user\config\qt-config.ini" "[DisabledAddOns]`r`nsize=1`r`n1\title_id=288309953924349952`r`n1\disabled\size=1`r`n1\disabled\1\d=Hyrule-Cheat-Menu`r`n"
    Start-Play $kit '' (Join-Path $tmp 'no-such-releases.json')
    Test-Started $kit 'a mod turned off in Add-Ons'
    # A copied kit whose qt-config.ini still names the first kit's folders: the check reads this
    # kit's own (after Repair-KitPaths), not the other's.
    $first = Join-Path $tmp 'kit first'; New-Kit $first 'v0.1.0-beta4' 'old'
    Write-File "$first\emulator\user\load\0400486024DEC000\Hyrule-Cheat-Menu\exefs\subsdk8" 'x'
    $firstUser = "$first\emulator\user".Replace('\', '/')
    $kit = Join-Path $tmp 'kit copy clean'; New-Kit $kit 'v0.1.0-beta4' 'old'
    Write-File "$kit\emulator\user\config\qt-config.ini" "[Data%20Storage]`r`nload_directory=$firstUser/load/`r`nsdmc_directory=$firstUser/sdmc/`r`n"
    Start-Play $kit '' (Join-Path $tmp 'no-such-releases.json')
    Check (($out -join ' ') -notmatch 'Code and cheat mods are not supported') 'a clean copy of a kit with a mod: not stopped by the other kit''s mod'
    Test-Started $kit 'a clean copied kit'
    $kit = Join-Path $tmp 'kit copy mod'; New-Kit $kit 'v0.1.0-beta4' 'old'
    Write-File "$kit\emulator\user\load\0400486024DEC000\Own-Mod\exefs\main.ips" 'PATCH'
    $cleanUser = "$tmp\kit copy clean\emulator\user".Replace('\', '/')
    Write-File "$kit\emulator\user\config\qt-config.ini" "[Data%20Storage]`r`nload_directory=$cleanUser/load/`r`n"
    Start-Play $kit '' (Join-Path $tmp 'no-such-releases.json')
    Check (($out -join ' ') -match 'Own-Mod' -and ($out -join ' ') -notmatch 'Emulator started') 'a copied kit with its own mod: stopped, naming it'
    # Join.bat: what the host pasted is made plain (spaces, :port, a trailing dot), a typo is
    # asked again, and the address is kept for next time.
    $kit = Join-Path $tmp 'kit join'; New-Kit $kit 'v0.1.0-beta4' 'join'
    $env:OOT_COOP_UPDATE_API = (Join-Path $tmp 'no-such-releases.json')
    $in = Join-Path $tmp 'join.txt'
    [System.IO.File]::WriteAllText($in, "26.1.2`r`n  26.1.2.3:27511. `r`nSaria`r`nhunter 2`r`n hunter2 `r`n")
    $out = cmd /c "`"$kit\Join.bat`" < `"$in`"" 2>&1
    $ini = Read-File "$kit\emulator\user\config\coop.ini"
    Check (($out -join ' ') -match "'26\.1\.2' is not an address") 'Join.bat: a typo is asked again'
    Check ($ini -match '(?m)^server = 26\.1\.2\.3\s*$' -and $ini -match '(?m)^port = 27511\s*$') "Join.bat: ' 26.1.2.3:27511. ' is saved as server 26.1.2.3, port 27511"
    Check (($out -join ' ') -match 'Type the join password the host sent you' -and $ini -match '(?m)^password = hunter2\s*$') "Join.bat: a password with a space is asked again, then saved in coop.ini [$(($ini -split "`n") -match 'password' -join '|')]"
    $summary = @($out | Where-Object { "$_" -match '^Co-op: server' }) -join ' '
    Check ($summary -match 'join password set' -and $summary -notmatch 'hunter2') "Join.bat: the summary says 'join password set', not the password [$summary]"
    [System.IO.File]::WriteAllText($in, "`r`n`r`n")
    $out = cmd /c "`"$kit\Join.bat`" < `"$in`"" 2>&1
    Check (($out -join ' ') -match 'server 26\.1\.2\.3, port 27511' -and ($out -join ' ') -match 'Emulator started') 'Join.bat: Enter keeps the last address'
    Check ((Read-File "$kit\emulator\user\config\coop.ini") -match '(?m)^password = hunter2\s*$') 'Join.bat: Enter keeps the saved password'
    Get-Process lichii -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith($kit, [StringComparison]::OrdinalIgnoreCase) } | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 300
    # Every session has a join password: '-' (once "none") is asked again.
    [System.IO.File]::WriteAllText($in, "`r`n-`r`nzelda42`r`n")
    $out = cmd /c "`"$kit\Join.bat`" < `"$in`"" 2>&1
    $ini = Read-File "$kit\emulator\user\config\coop.ini"
    Check ($ini -match '(?m)^password = zelda42\s*$' -and ($out -join ' ') -match 'Type the join password' -and ($out -join ' ') -notmatch 'join password none') "Join.bat: '-' is no password any more, asked again [$(($ini -split "`n") -match 'password' -join '|')]"
    # play.ps1 -Hookshot (Start Squadala.bat) is Longshot 4 only (design-longshot4-install I6): a kit without Squadala's
    # program (no scripts\squadala-builders.json, no longshot4\) stops in plain words; no 0.13 game build, no game start.
    $kit = Join-Path $tmp 'kit hookshot'; New-Kit $kit 'v0.1.0-beta4' 'hs'
    $env:OOT_COOP_UPDATE_API = Join-Path $tmp 'no-such-releases.json'
    $out = (cmd /c "powershell -NoProfile -ExecutionPolicy Bypass -File `"$kit\scripts\play.ps1`" choose -Hookshot -NoUpdate < nul" 2>&1) -join '|'
    Check ($LASTEXITCODE -eq 1 -and $out -match 'no Squadala Longshot 4 program' -and $out -notmatch 'Game started' -and -not (Test-Path (Join-Path $kit 'hookshot\tools'))) "play.ps1 -Hookshot without Squadala's program: the plain stop, nothing built or started [$out]"
    # A built kit's coop.ini.template and coop-ini.ps1 keep @PORT@ (make_kit_hookshot.ps1 copies with
    # kit_text.ps1), and play.ps1 writes the port each join needs: 27512 (the join helper) for an
    # invite code, the given port for host:port.
    $kit = Join-Path $tmp 'kit port'; New-Kit $kit 'v0.1.0-beta4' 'old'
    Check ((Read-File "$kit\scripts\coop.ini.template") -match '(?m)^port = @PORT@\r?$') 'kit: coop.ini.template keeps @PORT@'
    Check ((Read-File "$kit\scripts\coop-ini.ps1") -match "'@PORT@'") 'kit: coop-ini.ps1 looks for @PORT@'
    Check ((Read-File "$kit\scripts\play.ps1") -notmatch '@PORT@') 'kit: play.ps1 has the default port filled in'
    # start-join.cmd stub: notes what it was started with (no join helper, no network).
    Write-File "$kit\start-join.cmd" "@echo %*> `"%~dp0join-args.txt`"`r`n@exit /b 0`r`n"
    $env:OOT_COOP_UPDATE_API = Join-Path $tmp 'no-such-releases.json'
    $out = cmd /c "`"$kit\play.cmd`" -Server CHFSA-6JFPP-5AATB-UCVDW-EXFYG-ZH2J3-KSGWK-S2GA -Name Saria < nul" 2>&1
    $ini = Read-File "$kit\emulator\user\config\coop.ini"
    Check ($ini -match '(?m)^server = 127\.0\.0\.1\s*$' -and $ini -match '(?m)^port = 27512\s*$') "invite code: coop.ini is 127.0.0.1 port 27512, the join helper [$(($ini -split "`n") -match '^(server|port)' -join '|')]"
    Check ($ini -match '(?m)^password = ABCDEFGHJKLMNPQRSTUV\s*$') 'invite code: the password from the code is in coop.ini'
    $deadline = (Get-Date).AddSeconds(5)
    while (-not (Test-Path "$kit\join-args.txt") -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 100 }
    Check ((Read-File "$kit\join-args.txt") -match '203\.0\.113\.5:27510.*-GamePort 27512') "invite code: the join helper is started for the host, game port 27512 [$((Read-File "$kit\join-args.txt").Trim())]"
    Get-Process lichii -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith($kit, [StringComparison]::OrdinalIgnoreCase) } | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 300
    $out = cmd /c "`"$kit\play.cmd`" -Server 26.1.2.3:27600 -Name Saria < nul" 2>&1
    $ini = Read-File "$kit\emulator\user\config\coop.ini"
    Check ($ini -match '(?m)^server = 26\.1\.2\.3\s*$' -and $ini -match '(?m)^port = 27600\s*$') "host:port: coop.ini has the given port 27600 [$(($ini -split "`n") -match '^(server|port)' -join '|')]"
    Get-Process lichii -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith($kit, [StringComparison]::OrdinalIgnoreCase) } | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 300
    # The host closed the game while the server runs (a player: "the host hookshot batch doesnt work
    # since the server is already open"): Host.bat joins the running session
    # again with the password start-server.ps1 saved; no new password, the server is left alone.
    # The fake server: a program that only waits, as this kit's server\coop_server.exe.
    $kit = Join-Path $tmp 'kit rejoin'; New-Kit $kit 'v0.1.0-beta4' 'old'
    New-Item -ItemType Directory -Force -Path (Join-Path $kit 'server') | Out-Null
    $fakeServer = Join-Path $kit 'server\coop_server.exe'
    Add-Type -TypeDefinition 'public static class CoopFakeServer { public static void Main() { System.Threading.Thread.Sleep(600000); } }' -OutputAssembly $fakeServer -OutputType ConsoleApplication
    Write-File "$kit\start-server.cmd" "@echo %*> `"%~dp0server-args.txt`"`r`n@exit /b 0`r`n"
    Write-File "$kit\emulator\user\config\coop.ini" "server = 26.1.2.3`r`nport = 27600`r`nname = Saria`r`npassword = afriendspassword`r`n"
    $env:OOT_COOP_UPDATE_API = Join-Path $tmp 'no-such-releases.json'
    [void](Write-KitHostSession $kit 27633 'SessionPassword123')
    $server = Start-Process -FilePath $fakeServer -ArgumentList @('--port', '27633', '--password-env', 'OOT_COOP_SERVER_PASSWORD') -WindowStyle Hidden -PassThru
    Start-Sleep -Milliseconds 500
    try {
        foreach ($bat in @('Host.bat')) {
            $iniFile = "$kit\emulator\user\config\coop.ini"
            $out = (cmd /c "`"$kit\$bat`" -NoUpdate < nul" 2>&1) -join '|'
            $ini = Read-File $iniFile
            Check ($out -match 'joining that session again as the host' -and $out -match '(Emulator|Game) started') "${bat}, the kit's server running: says it joins the running session again, and the game starts [$out]"
            Check ($ini -match '(?m)^password = SessionPassword123\s*$' -and $ini -match '(?m)^server = 127\.0\.0\.1\s*$' -and $ini -match '(?m)^port = 27633\s*$') "${bat}, the kit's server running: coop.ini has the saved password and port [$(($ini -split "`n") -match '^(server|port|password)' -join '|')]"
            Check ($out -notmatch 'new random one' -and $out -notmatch 'Close' -and $out -notmatch 'SessionPassword123') "${bat}, the kit's server running: no new password, no refusal, the password is not printed"
            Start-Sleep -Milliseconds 500
            Check (-not $server.HasExited -and -not (Test-Path "$kit\server-args.txt")) "${bat}, the kit's server running: the server is left alone and not started again"
            Get-Process lichii, hookshot -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith($kit, [StringComparison]::OrdinalIgnoreCase) } | Stop-Process -Force -ErrorAction SilentlyContinue
            Start-Sleep -Milliseconds 300
        }
        # The saved session cannot be the running server's (written for another port; no file at
        # all): refused with what to do, coop.ini untouched, nothing started.
        [void](Write-KitHostSession $kit 27999 'OtherPassword456')
        $before = Read-File "$kit\emulator\user\config\coop.ini"
        $out = (cmd /c "`"$kit\Host.bat`" -NoUpdate < nul" 2>&1) -join '|'
        Check ($out -match 'Close that window, then start Host\.bat again' -and $out -notmatch 'Emulator started' -and (Read-File "$kit\emulator\user\config\coop.ini") -eq $before) "Host.bat, a saved session for another port: refused, coop.ini untouched [$out]"
        Remove-Item -LiteralPath (Get-KitHostSessionFile $kit) -Force
        # server_password set in coop-options.ini: as before, that password and the running server.
        Add-Content -LiteralPath "$kit\coop-options.ini" -Value "`r`nserver_password = hunter2"
        $out = (cmd /c "`"$kit\Host.bat`" -NoUpdate < nul" 2>&1) -join '|'
        Check ($out -match 'The server from this kit is already running' -and $out -match 'Emulator started' -and (Read-File "$kit\emulator\user\config\coop.ini") -match '(?m)^password = hunter2\s*$') "Host.bat, server_password set and the server running: as before [$out]"
    } finally {
        if (-not $server.HasExited) { $server | Stop-Process -Force -ErrorAction SilentlyContinue }
        Get-Process lichii, hookshot -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith($kit, [StringComparison]::OrdinalIgnoreCase) } | Stop-Process -Force -ErrorAction SilentlyContinue
        Start-Sleep -Milliseconds 300
    }
    # The saved session (kit-paths.ps1): which running server it can belong to.
    $sk = Join-Path $tmp 'kit session'; New-Item -ItemType Directory -Force -Path $sk | Out-Null
    $now = Get-Date
    Check ($null -eq (Read-KitHostSession $sk @([pscustomobject]@{ StartTime = $now; CommandLine = '' }))) 'host session: no file -> none'
    $text = Write-KitHostSession $sk 27510 'pw1'
    Check ($text -match '(?m)^port = 27510\r?$' -and (Test-Path (Join-Path $sk 'logs\host-session.txt'))) 'host session: written to logs\host-session.txt (not a .log: collect-logs leaves it)'
    $s = Read-KitHostSession $sk @([pscustomobject]@{ StartTime = $now.AddSeconds(3); CommandLine = '"C:\k\server\coop_server.exe" --port 27510 --password-env X' })
    Check ($s -and $s.Port -eq 27510 -and $s.Password -eq 'pw1') 'host session: a server on that port started after the file -> its port and password'
    Check ($null -ne (Read-KitHostSession $sk @([pscustomobject]@{ StartTime = $now.AddSeconds(3); CommandLine = '' }))) 'host session: command line not known -> the start time decides'
    Check ($null -eq (Read-KitHostSession $sk @([pscustomobject]@{ StartTime = $now.AddMinutes(-5); CommandLine = 'coop_server.exe --port 27510' }))) 'host session: a server older than the file -> none'
    Check ($null -eq (Read-KitHostSession $sk @([pscustomobject]@{ StartTime = $now.AddSeconds(3); CommandLine = 'coop_server.exe --port 27511' }))) 'host session: a server on another port -> none'
    Check ($null -eq (Read-KitHostSession $sk @([pscustomobject]@{ StartTime = $now.AddSeconds(3); CommandLine = 'coop_server.exe --join 1.2.3.4:27510 --game-port 27512' }))) 'host session: a join helper -> none'
    Check ($null -eq (Read-KitHostSession $sk @())) 'host session: no server running -> none'
    Write-File (Join-Path $sk 'logs\host-session.txt') "started = x`r`nport = 27510`r`npassword = `r`n"
    Check ($null -eq (Read-KitHostSession $sk @([pscustomobject]@{ StartTime = $now.AddSeconds(3); CommandLine = '' }))) 'host session: a damaged file -> none'
    # The launch files run all on one line (the update may replace them while they run).
    foreach ($f in 'Host.bat', 'Join.bat', 'play.cmd') {
        $last = @(Get-Content (Join-Path $kitSrc $f) | Where-Object { $_ -and $_ -notmatch '^(@echo off|rem )' })
        Check ($last.Count -eq 1 -and $last[0] -match '& exit /b$') "$f is one command line ending in exit /b"
    }
} finally {
    $env:OOT_COOP_UPDATE_API = $oldApi
    Get-Process lichii -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith($tmp, [StringComparison]::OrdinalIgnoreCase) } | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 300
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}

# --- Hookshot: what the kit's game needs before it starts, and the port check-hosting checks ---
$hk = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-hs-need-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
try {
    Write-File (Join-Path $hk 'hookshot\PIN') "runtime=Longshot`nrepo=https://git.magicbean.dev/MagicBeanDev/Longshot`ncommit=e7ed2f7a6526cd6b841b86678b3ac96eb6e5b1c8`n"
    Write-File (Join-Path $hk 'hookshot\TOOLS.txt') "release=v3.0.0-rc.2`nlock_sha256=b3`n"
    Write-File (Join-Path $hk 'hookshot\patches\0001-a.patch') "one`n"
    Write-File (Join-Path $hk 'hookshot\hookshot_coop.dll') 'MODULE 1'
    $g = Join-Path $hk 'hookshot\game'
    Write-File (Join-Path $g 'longshot.exe') 'exe'
    Write-File (Join-Path $g 'hookshot_coop.dll') 'MODULE 1'
    $pack = Join-Path $g 'mods\contents\0400486024DEC000\coop-puppet\coop_puppet.json'
    Write-File $pack '{"sound": true, "hud_icons": 0, "tunics": {"red": ["x"]}, "look_files": {"gear": "coop_look/gear.bin"}}'
    Write-File (Join-Path (Split-Path -Parent $pack) 'coop_look\gear.bin') 'gear'
    Write-File (Join-Path (Split-Path -Parent $pack) 'romfs\x') 'tunic'
    Write-File (Join-Path (Split-Path -Parent $pack) 'coop_self\green.Angin_Tile_S_Alb.bntx.zs') 'GREENS'
    Write-File (Join-Path $hk 'hookshot\hookshot_coop.dll') 'MODULE 2'
    Write-File (Join-Path $g 'hookshot_coop.dll') 'MODULE 2'
    Write-File (Join-Path $hk 'hookshot\patches\0002-b.patch') "two`n"
    # Patches 0034/0035: a mod's code patches are built in, so a new, changed or switched one builds the game again.
    Write-File (Join-Path $g 'mods\Romfs Only\romfs\a.txt') 'x'
    Write-File (Join-Path $g 'mods\_off\exefs\AA.ips') 'PATCHEOF'
    $ips = Join-Path $g 'mods\OoT Character Select\exefs\E0F3CCFAF50065AE.ips'
    Write-File $ips 'PATCH1EOF'
    Write-File $ips 'PATCH2EOF'
    # (the stamp hashes only the list's rows that name a mod with code patches, Get-KitCodeModsListHash)
    Write-File (Join-Path $g 'mods\coop-mods.list') "coop-mods 1`noff Romfs Only`n"
    # (player report 210: an "on" row for it changes nothing the game reads, as no row: no build)
    Write-File (Join-Path $g 'mods\coop-mods.list') "coop-mods 1`noff Romfs Only`noff oot character select`n"
    Write-File (Join-Path $g 'mods\coop-mods.list') "coop-mods 1`noff Romfs Only`non oot character select`n"
    Write-File (Join-Path $g 'mods\coop-mods.list') "coop-mods 1`non OoT Character Select`non Romfs Only`noff oot character select`n"
    Write-File (Join-Path $g 'mods\coop-mods.list') "coop-mods 1`noff OoT Character Select`n"
    # Original game's "default off" (report 266): a code mod the list does not name is off, as the game reads it: the
    # same stamp as its "off" row, so a code mod put in after the list was written is built out, not in.
    Write-File (Join-Path $g 'mods\coop-mods.list') "coop-mods 1`r`ndefault off`r`noff Romfs Only`r`n"
    Check (Test-KitModListOff (Join-Path $g 'mods') 'OoT Character Select') 'mod list off: a mod a default off list does not name is off'
    Write-File (Join-Path $g 'mods\coop-mods.list') "coop-mods 1`ndefault off`non OoT Character Select`n"
    Check (-not (Test-KitModListOff (Join-Path $g 'mods') 'OoT Character Select')) 'mod list off: its own "on" row wins over default off'
    Write-File (Join-Path $g 'mods\coop-mods.list') "coop-mods 1`ndefault  off`n"
    Check (-not (Test-KitModListOff (Join-Path $g 'mods') 'OoT Character Select')) 'mod list off: only the exact "default off" line counts'
    Write-File (Join-Path $g 'mods\coop-mods.list') "coop-mods 1`noff OoT Character Select`n"
    # (the code mod and the Mods tab's list only: the puppet pack beside them stays, or the need is 'module')
    Remove-Item -LiteralPath (Join-Path $g 'mods\OoT Character Select') -Recurse -Force
    Remove-Item -LiteralPath (Join-Path $g 'mods\coop-mods.list') -Force
    Write-File (Join-Path $hk 'hookshot\PIN') "repo=x`ncommit=0000000000000000000000000000000000000000`n"
    Write-File (Join-Path $hk 'hookshot\PIN') "repo=x`ncommit=e7ed2f7a6526cd6b841b86678b3ac96eb6e5b1c8`n"
    Write-File $pack '{"sound": false}'
    Write-File $pack '{"sound": true, "hud_icons": 0, "tunics": {"red": ["x"]}}'
    # the randomizer the kit brings (hookshot\OOTRR.txt): fetched into the game's tools\ootrr by the module step
    $osha = 'a' * 64
    $offlineWas = $env:OOT_COOP_OFFLINE
    $env:OOT_COOP_OFFLINE = '0'   # (online, with no probe)
    Write-File (Join-Path $hk 'hookshot\OOTRR.txt') "# pin`nrelease=v0.5.0`nurl=https://x`nwindows=OOTRR-0.5.0-windows-x64.zip`nwindows_sha256=$osha`n"
    # no internet (kit-offline): only the OOTRR download is left -> 'offline' (play.ps1 says one line, no module step on
    # every start); a zip already downloaded with the pinned SHA-256 still goes in; other stale work is still done
    $env:OOT_COOP_OFFLINE = '1'
    $ozipBytes = [System.Text.Encoding]::ASCII.GetBytes('zip')
    $ozip = Join-Path $hk 'hookshot\downloads\OOTRR-0.5.0-windows-x64.zip'
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $ozip) | Out-Null
    [System.IO.File]::WriteAllBytes($ozip, $ozipBytes)
    $zsha = (Get-FileHash -LiteralPath $ozip -Algorithm SHA256).Hash.ToLowerInvariant()
    Write-File (Join-Path $hk 'hookshot\OOTRR.txt') "# pin`nrelease=v0.5.0`nurl=https://x`nwindows=OOTRR-0.5.0-windows-x64.zip`nwindows_sha256=$zsha`n"
    Remove-Item -LiteralPath $ozip -Force
    Write-File (Join-Path $hk 'hookshot\OOTRR.txt') "# pin`nrelease=v0.5.0`nurl=https://x`nwindows=OOTRR-0.5.0-windows-x64.zip`nwindows_sha256=$osha`n"
    $gmod = Join-Path $g 'hookshot_coop.dll'
    $gmodWas = [System.IO.File]::ReadAllBytes($gmod)
    [System.IO.File]::WriteAllBytes($gmod, [byte[]](1, 2, 3))
    [System.IO.File]::WriteAllBytes($gmod, $gmodWas)
    # behind a proxy (review-kit-offline): never offline, no probe, so the download is tried as before
    $viaProxy = New-Object System.Net.WebProxy('http://proxy.example:8080')
    $direct = New-Object System.Net.WebProxy
    $bypassed = New-Object System.Net.WebProxy('http://proxy.example:8080', $false, [string[]]@('github\.com'))
    Check ((Test-KitProxied $viaProxy) -and -not (Test-KitProxied $direct) -and -not (Test-KitProxied $bypassed)) 'proxy: github.com through a proxy yes; no proxy or github.com bypassed no'
    $env:OOT_COOP_OFFLINE = ''
    Check (-not (& { function Test-KitProxied { $true }; Test-KitOffline })) 'offline: behind a proxy -> online, no probe'
    $env:OOT_COOP_OFFLINE = '0'
    Write-File (Join-Path $g 'tools\ootrr\ootrr.exe') 'MZ'
    Write-File (Join-Path $g 'tools\ootrr\coop-ootrr.txt') "v0.4.2 $osha`n"
    Write-File (Join-Path $g 'tools\ootrr\coop-ootrr.txt') "v0.5.0 $osha`n"
    # Another OOTRR release (0.5.0 -> 0.6.0): its seeds are other worlds and the old seed files do not build with it,
    # so the built seeds go (the game makes them again); another mod, a seed folder not built (no coop-seed.txt), a seed
    # put in by hand (no coop-rando.txt: built with another OOTRR, the player's) and the control folder stay.
    $ng = Join-Path $hk 'new-ootrr-game'
    Write-File (Join-Path $ng 'mods\randomizer-AB\coop-seed.txt') "AB`n"
    Write-File (Join-Path $ng 'mods\randomizer-AB\coop-rando.txt') "default`n"
    Write-File (Join-Path $ng 'mods\randomizer-AB-keysanity\coop-seed.txt') "AB`n"
    Write-File (Join-Path $ng 'mods\randomizer-AB-keysanity\coop-rando.txt') "keysanity`n"
    Write-File (Join-Path $ng 'mods\randomizer-hand\coop-seed.txt') "hand`n"
    Write-File (Join-Path $ng 'mods\randomizer-half\romfs\x.bin') 'x'
    Write-File (Join-Path $ng 'mods\oot-remake-randomizer\randomizer-AB.ootrr') '{}'
    Write-File (Join-Path $ng 'mods\oot-remake-randomizer\randomizer-AB.spoiler.txt') 'chests'
    Write-File (Join-Path $ng 'mods\oot-remake-randomizer\randomizer-AB-keysanity.ootrr') '{}'
    # (row 474: a tab-built seed copied from another PC, coop-rando.txt but no seed file here: kept, never removed)
    Write-File (Join-Path $ng 'mods\randomizer-CP-full_open-1234\coop-seed.txt') "CP`n"
    Write-File (Join-Path $ng 'mods\randomizer-CP-full_open-1234\coop-rando.txt') "full_open`n"
    Write-File (Join-Path $ng 'mods\randomizer-CP-full_open-1234\spoiler.txt') 'cp chests'
    Write-File (Join-Path $ng 'mods\oot-remake-randomizer\settings.txt') 'on=1'
    Write-File (Join-Path $ng 'mods\hd-textures\romfs\y.bin') 'y'
    $gone = @(Remove-KitRandoSeeds $ng 'v0.6.0' 'v0.5.0')
    Check ($gone.Count -eq 3 -and ($gone -join ' ') -match 'randomizer-AB removed for OOTRR v0\.6\.0' -and
           -not (Test-Path -LiteralPath (Join-Path $ng 'mods\randomizer-AB')) -and
           -not (Test-Path -LiteralPath (Join-Path $ng 'mods\randomizer-AB-keysanity')) -and
           -not (Test-Path -LiteralPath (Join-Path $ng 'mods\oot-remake-randomizer\randomizer-AB.ootrr')) -and
           -not (Test-Path -LiteralPath (Join-Path $ng 'mods\oot-remake-randomizer\randomizer-AB.spoiler.txt'))) 'new OOTRR: built seeds, their seed files and kept spoiler logs removed'
    Check ((Test-Path -LiteralPath (Join-Path $ng 'mods\randomizer-half\romfs\x.bin')) -and
           (Test-Path -LiteralPath (Join-Path $ng 'mods\oot-remake-randomizer\settings.txt')) -and
           (Test-Path -LiteralPath (Join-Path $ng 'mods\hd-textures\romfs\y.bin')) -and
           (Test-Path -LiteralPath (Join-Path $ng 'mods\randomizer-hand\coop-seed.txt'))) 'new OOTRR: other mods, the control folder, an unbuilt folder and a hand-put seed stay'
    $cp = Join-Path $ng 'mods\randomizer-CP-full_open-1234'
    $cpLine = @($gone | Where-Object { $_ -match 'randomizer-CP' })
    Check ($cpLine.Count -eq 1 -and $cpLine[0] -match 'kept \(made with OOTRR v0\.5\.0, and this PC has no seed file to make it again with v0\.6\.0\)' -and
           $cpLine[0] -match 'type its seed CP in Mods > Randomizer' -and $cpLine[0] -notmatch 'removed|makes it again at' -and
           (Read-File (Join-Path $cp 'spoiler.txt')) -eq 'cp chests' -and (Read-File (Join-Path $cp 'coop-rando.txt')) -eq "full_open`n" -and
           (Read-File (Join-Path $cp 'coop-seed-kept.txt')) -eq '') "new OOTRR (row 474): a copied seed without its seed file here is kept untouched, marked, said [$($cpLine -join ' | ')]"
    Check (@(Remove-KitRandoSeeds (Join-Path $hk 'no-such-game') 'v0.6.0').Count -eq 0) 'new OOTRR: no mods folder -> nothing'
    # Install-KitOotrr (player report 2026-11-19, Velvet: no tools\ootrr\ootrr.exe on every start after Update.bat, the
    # randomizer broken; the old step deleted tools\ootrr before unpacking, so any failure after that left none).
    # All or nothing: unpacked into tools\ootrr.new, tried (Test-KitOotrrRuns), then swapped; a failure keeps the OOTRR
    # that was there and writes why into tools\ootrr-setup.txt, which the game's chat shows (coop_rando OotrrMissingText).
    $ik = Join-Path $hk 'ootrr-install'
    $ig = Join-Path $ik 'game'
    $iDl = Join-Path $ik 'hookshot\downloads'
    $New_OotrrZip = {
        param([string]$Name, [string]$Release, [string]$ExeFrom, [string]$ExeText)
        $src = Join-Path $ik "src-$Release"
        $top = Join-Path $src "OOTRR-$Release-windows-x64"
        New-Item -ItemType Directory -Force -Path $top, $iDl | Out-Null
        if ($ExeFrom) { Copy-Item -LiteralPath $ExeFrom -Destination (Join-Path $top 'ootrr.exe') } else { Write-File (Join-Path $top 'ootrr.exe') $ExeText }
        Write-File (Join-Path $top 'LICENSE') 'GPL'
        $zip = Join-Path $iDl $Name
        & "$env:SystemRoot\System32\tar.exe" -a -c -f $zip -C $src "OOTRR-$Release-windows-x64"
        $sha = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
        Write-File (Join-Path $ik 'hookshot\OOTRR.txt') "# pin`nrelease=$Release`nurl=https://example.invalid/ootrr`nwindows=$Name`nwindows_sha256=$sha`n"
        return $sha
    }
    # (stand-ins for ootrr.exe, compiled here: 'shuffle 1 1' ends with 0 as OOTRR's does; the bad one starts and fails)
    $fakeGood = Join-Path $ik 'fake-good.exe'; $fakeBad = Join-Path $ik 'fake-bad.exe'
    New-Item -ItemType Directory -Force -Path $ik | Out-Null
    Add-Type -OutputType ConsoleApplication -OutputAssembly $fakeGood -TypeDefinition 'public static class P { public static int Main(string[] a) { return (a.Length == 3 && a[0] == "shuffle") ? 0 : 2; } }'
    Add-Type -OutputType ConsoleApplication -OutputAssembly $fakeBad -TypeDefinition 'public static class Q { public static int Main(string[] a) { return 3; } }'
    $goodSha = & $New_OotrrZip 'OOTRR-good.zip' 'v0.5.0' $fakeGood ''
    $r = Install-KitOotrr $ik $ig
    Check ($r.Ok -and -not $r.Why -and (Test-Path -LiteralPath (Join-Path $ig 'tools\ootrr\ootrr.exe')) -and
           (Get-Content -LiteralPath (Join-Path $ig 'tools\ootrr\coop-ootrr.txt') -TotalCount 1).Trim() -eq "v0.5.0 $goodSha" -and
           (Get-Content -LiteralPath (Join-Path $ig 'tools\ootrr-setup.txt') -TotalCount 1).Trim() -eq 'ok v0.5.0' -and
           -not (Test-Path -LiteralPath (Join-Path $ig 'tools\ootrr.new')) -and -not (Test-Path -LiteralPath (Join-Path $ig 'tools\ootrr.old'))) "OOTRR install: unpacked, tried, in place, stamped, ok in ootrr-setup.txt [$($r.Lines -join ' | ')]"
    $r = Install-KitOotrr $ik $ig
    Check ($r.Ok -and ($r.Lines -join ' ') -match 'there already') 'OOTRR install: the pinned one there already -> nothing done'
    # A release whose ootrr.exe Windows will not start (an antivirus's block looks the same): the old one stays.
    [void](& $New_OotrrZip 'OOTRR-bad.zip' 'v0.6.0' '' 'not a program')
    $r = Install-KitOotrr $ik $ig
    Check (-not $r.Ok -and $r.Why -match 'did not let ootrr.exe run' -and $r.Had -eq 'v0.5.0' -and
           (Get-Content -LiteralPath (Join-Path $ig 'tools\ootrr\coop-ootrr.txt') -TotalCount 1).Trim() -eq "v0.5.0 $goodSha" -and
           (Get-Content -LiteralPath (Join-Path $ig 'tools\ootrr-setup.txt') -TotalCount 1) -match '^failed v0\.6\.0: Windows did not let ootrr\.exe run' -and
           ($r.Lines -join ' ') -match 'is kept' -and ($r.Lines -join ' ') -match 'Protection history' -and
           -not (Test-Path -LiteralPath (Join-Path $ig 'tools\ootrr.new'))) "OOTRR install: a program that does not run keeps the old OOTRR and says why [$($r.Lines -join ' | ')]"
    Check ((Test-KitOotrrRuns (Join-Path $ik 'nothing.exe')) -match 'not there') 'OOTRR runs: a missing program says so'
    # The game (or its ootrr.exe) holds the folder: the swap fails and the old folder is put back.
    # review-0116-j N1: a program that starts but fails its test (exit 3) is not swapped in either.
    [void](& $New_OotrrZip 'OOTRR-fails.zip' 'v0.6.5' $fakeBad '')
    $r = Install-KitOotrr $ik $ig
    Check (-not $r.Ok -and $r.Why -match 'failed a 1-second test \(exit 3\)' -and
           (Get-Content -LiteralPath (Join-Path $ig 'tools\ootrr\coop-ootrr.txt') -TotalCount 1).Trim() -eq "v0.5.0 $goodSha" -and
           -not (Test-Path -LiteralPath (Join-Path $ig 'tools\ootrr.new'))) "OOTRR install: a program that exits with an error keeps the old OOTRR [$($r.Lines -join ' | ')]"
    $goodSha = & $New_OotrrZip 'OOTRR-good7.zip' 'v0.7.0' $fakeGood ''
    $hold = [System.IO.File]::Open((Join-Path $ig 'tools\ootrr\LICENSE'), 'Open', 'Read', 'None')
    try { $r = Install-KitOotrr $ik $ig } finally { $hold.Close() }
    Check (-not $r.Ok -and $r.Why -match 'could not be put in place' -and (Test-Path -LiteralPath (Join-Path $ig 'tools\ootrr\ootrr.exe')) -and
           (Get-Content -LiteralPath (Join-Path $ig 'tools\ootrr\coop-ootrr.txt') -TotalCount 1) -match '^v0\.5\.0 ') "OOTRR install: a held folder keeps the old OOTRR in place [$($r.Lines -join ' | ')]"
    # A swap stopped between its two moves (power cut): tools\ootrr.old and no tools\ootrr -> put back, then updated.
    Move-Item -LiteralPath (Join-Path $ig 'tools\ootrr') -Destination (Join-Path $ig 'tools\ootrr.old')
    $r = Install-KitOotrr $ik $ig
    Check ($r.Ok -and $r.Had -eq 'v0.5.0' -and (Get-Content -LiteralPath (Join-Path $ig 'tools\ootrr\coop-ootrr.txt') -TotalCount 1).Trim() -eq "v0.7.0 $goodSha" -and
           -not (Test-Path -LiteralPath (Join-Path $ig 'tools\ootrr.old'))) "OOTRR install: a stopped swap is put back first, then the new release goes in [$($r.Lines -join ' | ')]"
    # The extra enemy files (hookshot\enemies-extra -> tools\ootrr\extra-behaviors): in only with the pin's
    # extra_behaviors=1 and an enemy file; changed ones replace the folder and say so (ExtraHad / Extra); out without the line.
    $ex = Join-Path $ig 'tools\ootrr\extra-behaviors'; $exPin = Join-Path $ik 'hookshot\OOTRR.txt'; $exPinWas = [System.IO.File]::ReadAllText($exPin)
    $exExe = Join-Path $ig 'tools\ootrr\ootrr.exe'
    Write-File (Join-Path $ik 'hookshot\enemies-extra\multiplayer.schema.json') '{}'
    Write-File (Join-Path $ik 'hookshot\enemies-extra\cards\gate.json') '{}'
    Write-File $exPin "$($exPinWas)extra_behaviors=1`n"
    $r = Install-KitOotrr $ik $ig
    Check ($r.Ok -and $r.ExtraHad -ceq '' -and $r.Extra -ceq '' -and -not (Test-Path -LiteralPath $ex) -and (Get-KitExtraBehaviors $exExe) -eq '') 'extra enemy files: none in the kit -> no folder'
    Write-File (Join-Path $ik 'hookshot\enemies-extra\001-gohma.json') '{"a": 1}'
    Write-File $exPin $exPinWas
    $r = Install-KitOotrr $ik $ig
    Check ($r.Ok -and $r.Extra -ceq '' -and -not (Test-Path -LiteralPath $ex)) 'extra enemy files: a pin without extra_behaviors=1 -> not put in (as before)'
    Write-File $exPin "$($exPinWas)extra_behaviors=1`n"
    $r = Install-KitOotrr $ik $ig
    Check ($r.Ok -and $r.ExtraHad -ceq '' -and $r.Extra -match '^001-gohma\.json [0-9a-f]{64}\ncards/gate\.json ' -and (Test-Path -LiteralPath (Join-Path $ex 'cards\gate.json')) -and
           (Get-KitExtraBehaviors $exExe) -eq $ex) "extra enemy files: extra_behaviors=1 -> in, beside ootrr.exe [$($r.Lines -join ' | ')]"
    $r = Install-KitOotrr $ik $ig
    Check ($r.Ok -and $r.Extra -and $r.ExtraHad -ceq $r.Extra) 'extra enemy files: the same again -> unchanged'
    Write-File (Join-Path $ik 'hookshot\enemies-extra\001-gohma.json') '{"a": 2}'
    Remove-Item -LiteralPath (Join-Path $ik 'hookshot\enemies-extra\cards') -Recurse -Force
    $r = Install-KitOotrr $ik $ig
    Check ($r.Ok -and $r.Extra -and $r.ExtraHad -cne $r.Extra -and -not (Test-Path -LiteralPath (Join-Path $ex 'cards')) -and
           (Get-Content -Raw -LiteralPath (Join-Path $ex '001-gohma.json')).Trim() -eq '{"a": 2}') 'extra enemy files: a new kit''s ones replace the folder, told by ExtraHad / Extra'
    $hold = [System.IO.File]::Open((Join-Path $ex '001-gohma.json'), 'Open', 'Read', 'None')
    Write-File (Join-Path $ik 'hookshot\enemies-extra\001-gohma.json') '{"a": 3}'
    try { $bad = Set-KitExtraBehaviors (Join-Path $ik 'hookshot\enemies-extra') (Join-Path $ig 'tools\ootrr') $true } finally { $hold.Close() }
    Check ($bad -and (Get-Content -Raw -LiteralPath (Join-Path $ex '001-gohma.json')).Trim() -eq '{"a": 2}' -and -not (Test-Path -LiteralPath "$ex.new")) "extra enemy files: a held file keeps the folder, says why [$bad]"
    Write-File $exPin $exPinWas
    $r = Install-KitOotrr $ik $ig
    Check ($r.Ok -and $r.ExtraHad -and $r.Extra -ceq '' -and -not (Test-Path -LiteralPath $ex)) 'extra enemy files: the line gone -> the folder goes'
    # Offline with no zip here: no try, the old one kept, said.
    $offWas = $env:OOT_COOP_OFFLINE; $env:OOT_COOP_OFFLINE = '1'
    Write-File (Join-Path $ik 'hookshot\OOTRR.txt') "# pin`nrelease=v0.8.0`nurl=https://example.invalid/ootrr`nwindows=OOTRR-none.zip`nwindows_sha256=$('0' * 64)`n"
    $r = Install-KitOotrr $ik $ig
    $env:OOT_COOP_OFFLINE = $offWas
    Check (-not $r.Ok -and $r.Why -eq 'offline' -and (Test-Path -LiteralPath (Join-Path $ig 'tools\ootrr\ootrr.exe')) -and
           (Get-Content -LiteralPath (Join-Path $ig 'tools\ootrr-setup.txt') -TotalCount 1) -match '^failed v0\.8\.0: this PC had no internet') 'OOTRR install: offline -> no try, the old one kept, said'
    Check ((Install-KitOotrr (Join-Path $ik 'no-kit') $ig).Ok) 'OOTRR install: a kit without OOTRR.txt brings none (fine)'
    Remove-Item -LiteralPath $ik -Recurse -Force -ErrorAction SilentlyContinue

    # OoT Character Select by Snail (hookshot\CHARACTER-SELECT.txt): fetched from his release on the player's PC, never
    # carried. Stand-in zip and characters.json in the downloads folder (their SHA-256 match: no network), as his
    # release lays it out: <release>/mods/OoT Character Select/{romfs,exefs}.
    $ck = Join-Path $hk 'charsel'
    $cg = Join-Path $ck 'game'
    $cm = Join-Path $cg 'mods'
    $cDl = Join-Path $ck 'hookshot\downloads'
    $csDir = Join-Path $cm 'OoT Character Select'
    # The two parts (Test-KitCharacterSelectNpcFile): NPC files go only with a yes; the rest every kit gets.
    $csNpcFiles = @('romfs\Tex\Npc_A.bntx.zs', 'romfs\Phive\Cloth\Player_Adult_CAC.Nin_Ounce_NVN2.bphcl', 'romfs\Sound\Resource\PlayerVoice_Adult_X.bars.zs',
                    'romfs\Sound\Resource\Stream\VXxPlChild_Jump_S_01.bwav', 'romfs\Sound\Resource\Npc_X.bars.zs',
                    'romfs\Pack\Actor\Enemy_MiddleBoss_DarkLink.pack.zs', 'romfs\Model\Player_Adult_C115.Player_Adult.bfres.zs')
    $csUiFiles = @('romfs\UI\LayoutArchiveCategory.Product.100.byml.zs', 'romfs\Sequence\CharacterMenu.module.ainb', 'romfs\RSDB\UIScreen.Product.111.rstbl.byml.zs',
                   'romfs\Model\Player_Child.Player_Child.bfres.zs', 'romfs\Model\Player_Adult_Cba_Animation.Skeleton.bfres.zs', 'romfs\Pack\Actor\Player_Child.pack.zs',
                   # (row 242: Link's own textures, named by his Link models, stay in the default part)
                   'romfs\Tex\Mt_Vest_Player_Child_Ac1.bntx.zs', 'romfs\Tex\Mt_Hairs_Player_Adult_Ah9.bntx.zs', 'romfs\Tex\Angin_Tile_A_Dark_Ac7.bntx.zs',
                   # (row 280: the skeleton his adult Link packs name, his release's only Player_Dark_* file)
                   'romfs\Model\Player_Dark_Animation.Skeleton.bfres.zs')
    # His code patch as IPS32: a kept record, one record in each customizer region his source names, a kept run record,
    # then $Extra (@(offset, bytes) pairs).
    $New_CsIps = {
        param([string]$Tag, [object[]]$Extra = @())
        $ms = New-Object System.IO.MemoryStream
        $put = { param([long]$At, [byte[]]$B)
            $h = [byte[]]@((($At -shr 24) -band 255), (($At -shr 16) -band 255), (($At -shr 8) -band 255), ($At -band 255), (($B.Length -shr 8) -band 255), ($B.Length -band 255))
            $ms.Write($h, 0, 6); $ms.Write($B, 0, $B.Length) }
        $ms.Write([System.Text.Encoding]::ASCII.GetBytes('IPS32'), 0, 5)
        & $put 0x00014910 ([System.Text.Encoding]::ASCII.GetBytes("keep $Tag"))
        foreach ($g in $KitCharselCustomizer) { & $put ($g[1] - $KitCharselIpsShift) ([byte[]](1, 2, 3, 4)) }
        $ms.Write([byte[]](0x00, 0x9B, 0x77, 0xB0, 0, 0, 0, 16, 0xAA), 0, 9)
        foreach ($x in $Extra) { & $put $x[0] $x[1] }
        $ms.Write([System.Text.Encoding]::ASCII.GetBytes('EEOF'), 0, 4)
        , $ms.ToArray()
    }
    $New_CsPin = {
        param([string]$Tag, [string]$JsonText, [string]$IpsUrl = '', [string]$IpsSha = '')
        $src = Join-Path $ck "src-$Tag"
        $top = Join-Path $src "CS-$Tag\mods\OoT Character Select"
        Write-File (Join-Path $top 'romfs\Model\Player_Child_C000.Player_Child.bfres.zs') "model $Tag"
        [System.IO.Directory]::CreateDirectory((Join-Path $top 'exefs')) | Out-Null
        [System.IO.File]::WriteAllBytes((Join-Path $top 'exefs\E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips'), (& $New_CsIps $Tag))
        foreach ($rel in $csNpcFiles + $csUiFiles) { Write-File (Join-Path $top $rel) "$rel $Tag" }
        Write-File (Join-Path $src "CS-$Tag\INSTALL.txt") 'install'
        New-Item -ItemType Directory -Force -Path $cDl | Out-Null
        $zip = Join-Path $cDl "CS-$Tag.zip"
        & "$env:SystemRoot\System32\tar.exe" -a -c -f $zip -C $src "CS-$Tag"
        $zsha = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
        $json = Join-Path $cDl 'charsel-characters.json'
        Write-File $json $JsonText
        $osha = (Get-FileHash -LiteralPath $json -Algorithm SHA256).Hash.ToLowerInvariant()
        Write-File (Join-Path $ck 'hookshot\CHARACTER-SELECT.txt') ("# pin`nrelease=$Tag`nurl=https://example.invalid/cs`nzip=CS-$Tag.zip`nzip_sha256=$zsha`n" +
            "zip_folder=CS-$Tag/mods/OoT Character Select`nfolder=OoT Character Select`noverlay_url=https://example.invalid/characters.json`n" +
            "overlay_sha256=$osha`nips_url=$IpsUrl`nips_sha256=$IpsSha`n")
        return "$Tag $zsha $osha $(if ($IpsUrl) { $IpsSha } else { '-' }) full cz4a"
    }
    $csJson = '{"format": 1, "mod": "OoT Character Select", "puppet_colours": {"offset": 62574416, "head": "FD7BBFA9000100B40B2C40B96B1D0051"}, "characters": []}'
    $onlineWas = $env:OOT_COOP_OFFLINE; $env:OOT_COOP_OFFLINE = '0'
    try {
        Check ((Install-KitCharacterSelect $ck $cm).Ok -and -not (Test-Path -LiteralPath $csDir)) 'Character Select: a kit without CHARACTER-SELECT.txt fetches nothing'
        Check (-not (Invoke-KitCharacterSelectStep $ck $cg)) 'Character Select: the start step does nothing without the pin (kit made without it)'
        $want = & $New_CsPin 'v1' $csJson
        $r = Install-KitCharacterSelect $ck $cm
        Check ($r.Ok -and $r.Changed -and (Test-Path -LiteralPath (Join-Path $csDir 'romfs\Model\Player_Child_C000.Player_Child.bfres.zs')) -and
               (Test-Path -LiteralPath (Join-Path $csDir 'exefs\E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips')) -and
               [System.IO.File]::ReadAllText((Join-Path $csDir 'characters.json')) -eq $csJson -and
               (Read-KitFirstLine (Join-Path $csDir 'coop-charsel.txt')) -eq $want -and
               (Get-Content -LiteralPath (Join-Path $csDir 'CREDITS-coop.txt') -Raw) -match 'snaildev99' -and
               (Get-Content -LiteralPath (Join-Path $csDir 'CREDITS-coop.txt') -Raw) -match 'belong to Nintendo' -and
               -not (Test-Path -LiteralPath (Join-Path $csDir 'INSTALL.txt')) -and -not (Test-Path -LiteralPath (Join-Path $cDl 'CS-v1.zip')) -and
               -not (Test-Path -LiteralPath (Join-Path $cm 'coop-mods.list')) -and
               @(Get-ChildItem -LiteralPath $cm -Directory).Count -eq 1) "Character Select: the mod's folder alone, characters.json over it, stamped, credited, zip gone, the Mods list untouched (on) [$($r.Lines -join ' | ')]"
        # His customizer out of his code patch (Get-KitCharselStrippedIps): every kept record byte for byte, every
        # dropped one named, the original kept outside exefs.
        $orig = & $New_CsIps 'v1'
        $s = Get-KitCharselStrippedIps $orig
        $kept = @(Get-KitIpsRecords $s.Bytes)
        $all = @(Get-KitIpsRecords $orig)
        $same = $true
        foreach ($k in $kept) {
            $o = @($all | Where-Object { $_.At -eq $k.At })
            if ($o.Count -ne 1 -or [Convert]::ToBase64String($s.Bytes, $k.From, $k.To - $k.From) -ne [Convert]::ToBase64String($orig, $o[0].From, $o[0].To - $o[0].From)) { $same = $false }
        }
        $dropped = $s.Dropped -join ', '
        Check (-not $s.Why -and $s.Kept -eq 2 -and $kept.Count -eq 2 -and $same -and @($s.Dropped).Count -eq $KitCharselCustomizer.Count -and
               $dropped -match 'cz_head \(HEAD_CALL\) 004b766c 4' -and $dropped -match 'cz_frame \(FRAME_SITE\) 0287d700 4' -and
               $dropped -match 'COLOUR_CODE 032c1720' -and $dropped -match 'COLOUR_DATA 032c3ad0') "Character Select strip: kept records unchanged, each customizer region's record named [$dropped]"
        $installed = [System.IO.File]::ReadAllBytes((Join-Path $csDir 'exefs\E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips'))
        Check ([Convert]::ToBase64String($installed) -eq [Convert]::ToBase64String($s.Bytes) -and
               [Convert]::ToBase64String([System.IO.File]::ReadAllBytes((Join-Path $csDir 'coop-charsel-code.ips'))) -eq [Convert]::ToBase64String($orig)) 'Character Select strip: the folder''s exefs patch is the stripped one, his own beside it outside exefs'
        Check ((Get-KitCharselStrippedIps (& $New_CsIps 'v1' @(, @((0x804D7568L - $KitCharselIpsShift), [byte[]](1, 2, 3, 4, 5, 6, 7, 8))))).Why -match 'across the edge of cz_head') 'Character Select strip: a record across a region''s edge is refused'
        $noHead = New-Object System.Collections.Generic.List[byte]
        $noHead.AddRange([System.Text.Encoding]::ASCII.GetBytes('IPS32')); $noHead.AddRange([byte[]](0, 1, 0x49, 0x10, 0, 1, 7)); $noHead.AddRange([System.Text.Encoding]::ASCII.GetBytes('EEOF'))
        Check ((Get-KitCharselStrippedIps $noHead.ToArray()).Why -match 'nothing at cz_head') 'Character Select strip: a patch laid out otherwise (no customizer record) is refused'
        Check ((Get-KitCharselStrippedIps ([System.Text.Encoding]::ASCII.GetBytes('ips v1'))).Why -match 'cannot be read') 'Character Select strip: not IPS32 -> refused'
        $partsOk = $true
        foreach ($p in $csNpcFiles) { if (-not (Test-KitCharacterSelectNpcFile $p)) { $partsOk = $false } }
        foreach ($p in $csUiFiles + @('romfs\GameData\GameDataList.Product.110.byml.zs', 'exefs\E0F3.ips', 'romfs\Model\Player_Adult.Player_Adult.bfres.zs')) { if (Test-KitCharacterSelectNpcFile $p) { $partsOk = $false } }
        Check $partsOk 'Character Select parts: NPC files and default-part files told apart'
        # v0.2.2: player.py's --exclude for part 'ui' ($KitCharselToolExclude) says what Test-KitCharacterSelectNpcFile says.
        $exOk = $true
        foreach ($p in $csNpcFiles + $csUiFiles + @('romfs\Sound\Resource\Voice.bars.zs', 'romfs\Model\Player_Dark_Link.bfres.zs',
                'romfs\Pack\Actor\Enemy_MiddleBoss_DarkLink.pack.zs', 'romfs\Model\Player_Child_C005.Player_Child_C005.bfres.zs',
                'romfs\Tex\a.bntx.zs', 'romfs\Phive\a.bphsh.zs', 'romfs\GameData\GameDataList.Product.110.byml.zs',
                'romfs\Model\Player_Adult.Player_Adult.bfres.zs', 'romfs\Pack\Actor\Enemy_DarkLink.pack.zs', 'romfs\Tex\Mt_Vest_Player_Child_Ac1.bntx.zs',
                'romfs\Tex\Angin_Tile_A_Dark_Ac7.bntx.zs', 'romfs\Tex\Mt_Hairs_Player_Adult_Ah9.bntx.zs', 'romfs\Tex\Npc_Zelda_Alb.bntx.zs')) {
            $r = $p.Replace('\', '/')
            if ($r -notmatch '^romfs/') { continue }
            if (($r.Substring(6) -cmatch $KitCharselToolExclude) -ne (Test-KitCharacterSelectNpcFile $p)) { $exOk = $false; Write-Host "  exclude/NPC rule differ: $p" }
        }
        Check $exOk 'Character Select tool: the ui part''s --exclude and the NPC rule agree on every romfs file'
        $voiceOk = (Test-KitCharacterSelectVoiceFile 'romfs\Sound\Resource\PlayerVoice_Child_Saria.bars.zs') -and (Test-KitCharacterSelectVoiceFile 'romfs/Sound/Resource/Stream/VSaPlAdult_Damage_M_01.bwav') -and
                   -not (Test-KitCharacterSelectVoiceFile 'romfs\Sound\Resource\Npc_X.bars.zs') -and -not (Test-KitCharacterSelectVoiceFile 'romfs\Sound\Resource\Stream\Vo_PlChild_Jump_S_01.bwav') -and
                   -not (Test-KitCharacterSelectVoiceFile 'romfs\Sound\ResourceListPack\BarslistPack.Product.111.byml.zs')
        Check $voiceOk 'Character Select voices: his voice archives and stream files told apart from the rest'
        # review-geno-0118: what the game was built with is kept until its build: nothing there before -> _<folder>.none;
        # a failed or declined build puts it back (play.ps1 Restore-KitCharacterSelectStart), a built one confirms it.
        $csNone = Join-Path $cm '_OoT Character Select.none'; $csPrev = Join-Path $cm '_OoT Character Select.prev'
        Check ((Test-Path -LiteralPath $csNone) -and -not (Test-Path -LiteralPath $csPrev)) 'Character Select undo: the state before (no mod) is kept until the build'
        Check ((Undo-KitCharacterSelect $ck $cm) -and -not (Test-Path -LiteralPath $csDir) -and -not (Test-Path -LiteralPath $csNone)) 'Character Select undo: a failed build takes the new copy out (no mod, as the game was built)'
        Check (-not (Undo-KitCharacterSelect $ck $cm)) 'Character Select undo: nothing kept -> nothing to undo'
        $want = & $New_CsPin 'v1' $csJson
        $r = Install-KitCharacterSelect $ck $cm
        Confirm-KitCharacterSelect $ck $cm
        Check ($r.Changed -and (Test-Path -LiteralPath $csDir) -and -not (Test-Path -LiteralPath $csNone)) 'Character Select confirm: a built game drops the kept state'
        Check (-not (Test-Path -LiteralPath (Join-Path $csDir 'romfs\Sound\Resource\PlayerVoice_Adult_X.bars.zs')) -and -not (Test-Path -LiteralPath (Join-Path $csDir 'romfs\Sound\Resource\Stream\VXxPlChild_Jump_S_01.bwav')) -and
               (Test-Path -LiteralPath (Join-Path $csDir 'romfs\Sound\Resource\Npc_X.bars.zs'))) 'Character Select: his release''s voice files are deleted in the full part, his other sound files kept'
        # its code patch is in the game's stamp, so the start's check asks for the 'mods' build (patches 0034/0035)
        $r = Install-KitCharacterSelect $ck $cm
        Check ($r.Ok -and -not $r.Changed -and ($r.Lines -join ' ') -match 'there already') 'Character Select: the pinned one there already -> nothing done'
        # The player switched it off in the Mods tab: a new pin replaces the files and keeps the switch.
        Write-File (Join-Path $cm 'coop-mods.list') "coop-mods 1`noff OoT Character Select`n"
        $want = & $New_CsPin 'v2' $csJson
        $r = Install-KitCharacterSelect $ck $cm
        Check ($r.Ok -and $r.Changed -and (Read-KitFirstLine (Join-Path $csDir 'coop-charsel.txt')) -eq $want -and
               [System.IO.File]::ReadAllText((Join-Path $cm 'coop-mods.list')) -eq "coop-mods 1`noff OoT Character Select`n" -and
               (Get-Content -LiteralPath (Join-Path $csDir 'romfs\Model\Player_Child_C000.Player_Child.bfres.zs') -Raw) -match 'model v2' -and
               -not (Test-Path -LiteralPath (Join-Path $cm '_OoT Character Select.new'))) "Character Select: a new pin replaces it and keeps the player's Off [$($r.Lines -join ' | ')]"
        Check ((Read-KitFirstLine (Join-Path $csPrev 'coop-charsel.txt')) -match '^v1 ') 'Character Select undo: the copy the game was built with (v1) is kept'
        Check ((Undo-KitCharacterSelect $ck $cm) -and (Read-KitFirstLine (Join-Path $csDir 'coop-charsel.txt')) -match '^v1 ' -and
               -not (Test-Path -LiteralPath $csPrev)) 'Character Select undo: a failed build puts v1 back'
        $want = & $New_CsPin 'v2' $csJson
        $r = Install-KitCharacterSelect $ck $cm
        Confirm-KitCharacterSelect $ck $cm
        Check ($r.Changed -and -not (Test-Path -LiteralPath $csPrev)) 'Character Select confirm: v2 built, v1 dropped' 
        # black-cs-01112: a second copy (the player's own, beside the kit's) puts two code patches into one game. Copies:
        # his page's graph in romfs + an exefs folder, found as the game finds mods; the pack is never one.
        $csHand = Join-Path $cm 'contents\0400486024DEC000\OoT Character Select'; $csOther = Join-Path $cm 'My CS'; $csOffOne = Join-Path $cm 'Off CS'
        $csPackCopy = Join-Path $cm 'contents\0400486024DEC000\coop-puppet'
        foreach ($d in $csHand, $csOther, $csOffOne, $csPackCopy) {
            Write-File (Join-Path $d 'romfs\Sequence\CharacterMenu.module.ainb') 'graph'
            New-Item -ItemType Directory -Force -Path (Join-Path $d 'exefs') | Out-Null
        }
        Write-File (Join-Path $cm 'coop-mods.list') "coop-mods 1`noff OoT Character Select`noff Off CS`n"
        $cps = @(Get-KitCharacterSelectCopies $cm)
        Check (($cps | ForEach-Object { "$($_.Dir)=$($_.Off)" }) -join ',' -ceq 'contents/0400486024DEC000/OoT Character Select=False,My CS=False,Off CS=True,OoT Character Select=True') "Character Select copies: found as the game finds mods, the pack left out, Mods tab Off read [$(($cps | ForEach-Object { $_.Dir }) -join ',')]"
        # (Original game's "default off", report 266: the copies the list does not name are off too; the file put back after)
        Write-File (Join-Path $cm 'coop-mods.list') "coop-mods 1`ndefault off`non Off CS`n"
        $cps = @(Get-KitCharacterSelectCopies $cm)
        Check (($cps | ForEach-Object { "$($_.Dir)=$($_.Off)" }) -join ',' -ceq 'contents/0400486024DEC000/OoT Character Select=True,My CS=True,Off CS=False,OoT Character Select=True') 'Character Select copies: a default off list leaves the copies it does not name off'
        Write-File (Join-Path $cm 'coop-mods.list') "coop-mods 1`noff OoT Character Select`noff Off CS`n"
        $r = Resolve-KitCharacterSelectCopies $ck $cm
        Check (-not $r.Changed -and (Test-Path -LiteralPath $csHand) -and (Test-Path -LiteralPath $csOther) -and ($r.Lines -join ' ') -match '2 copies are on') 'Character Select copies: the kit copy switched off -> the player chose; two of his on: said, nothing moved'
        Write-File (Join-Path $cm 'coop-mods.list') "coop-mods 1`non OoT Character Select`noff Off CS`n"
        New-Item -ItemType Directory -Force -Path (Join-Path $cm '_My CS') | Out-Null   # (a name taken: .2)
        $r = Resolve-KitCharacterSelectCopies $ck $cm
        Check ($r.Changed -and -not (Test-Path -LiteralPath $csHand) -and (Test-Path -LiteralPath (Join-Path $cm 'contents\0400486024DEC000\_OoT Character Select\exefs')) -and
               -not (Test-Path -LiteralPath $csOther) -and (Test-Path -LiteralPath (Join-Path $cm '_My CS.2\romfs')) -and (Test-Path -LiteralPath $csOffOne) -and
               (Test-Path -LiteralPath $csPackCopy) -and (Test-Path -LiteralPath $csDir) -and @($r.Lines | Where-Object { $_ -match 'set aside' }).Count -eq 2) "Character Select copies: the kit copy on -> every other copy on is set aside with '_' (the Off one and the pack stay) [$($r.Lines -join ' | ')]"
        Check (@(Get-KitCharacterSelectCopies $cm | Where-Object { -not $_.Off }).Count -eq 1) 'Character Select copies: one copy left on for the game and its build'
        $r = Resolve-KitCharacterSelectCopies $ck $cm
        Check (-not $r.Changed -and -not $r.Lines.Count) 'Character Select copies: a second start does nothing'
        # The kit's own copy is one by its folder, whatever part of his romfs it has (a kit copy without his page's graph).
        $csGraph = Join-Path $csDir 'romfs\Sequence\CharacterMenu.module.ainb'
        $csHadGraph = Test-Path -LiteralPath $csGraph
        if ($csHadGraph) { Move-Item -LiteralPath $csGraph -Destination "$csGraph.away" }
        Check ((@(Get-KitCharacterSelectCopies $cm 'OoT Character Select' | Where-Object { $_.Dir -ceq 'OoT Character Select' }).Count -eq 1) -and
               (@(Get-KitCharacterSelectCopies $cm | Where-Object { $_.Dir -ceq 'OoT Character Select' }).Count -eq 0)) 'Character Select copies: the kit copy is found by its folder, also without the graph file'
        if ($csHadGraph) { Move-Item -LiteralPath "$csGraph.away" -Destination $csGraph }
        foreach ($d in (Join-Path $cm 'contents\0400486024DEC000\_OoT Character Select'), (Join-Path $cm '_My CS.2'), (Join-Path $cm '_My CS'), $csOffOne, $csPackCopy) { Remove-Item -LiteralPath $d -Recurse -Force }
        Write-File (Join-Path $cm 'coop-mods.list') "coop-mods 1`noff OoT Character Select`n"
        # A new pin whose download fails (his page unreachable here): the old copy stays, nothing half put in.
        Write-File (Join-Path $ck 'hookshot\CHARACTER-SELECT.txt') ((Get-Content -LiteralPath (Join-Path $ck 'hookshot\CHARACTER-SELECT.txt') -Raw) -replace 'release=v2', 'release=v3' -replace '(?m)^url=.*$', 'url=https://127.0.0.1:9/cs')
        $r = Install-KitCharacterSelect $ck $cm
        Check (-not $r.Ok -and $r.Why -match "Snail's release failed" -and ($r.Lines -join ' ') -match 'work without it' -and
               (Read-KitFirstLine (Join-Path $csDir 'coop-charsel.txt')) -eq $want -and
               -not (Test-Path -LiteralPath (Join-Path $cm '_OoT Character Select.new'))) "Character Select: a failed download keeps the old copy, says so [$($r.Lines -join ' | ')]"
        # A characters.json that is not the pinned one (changed on his page) is never used: the zip is right, the list not.
        $want3 = & $New_CsPin 'v3' $csJson
        Write-File (Join-Path $cDl 'charsel-characters.json') 'tampered'
        Write-File (Join-Path $ck 'hookshot\CHARACTER-SELECT.txt') ((Get-Content -LiteralPath (Join-Path $ck 'hookshot\CHARACTER-SELECT.txt') -Raw) -replace '(?m)^overlay_url=.*$', 'overlay_url=https://127.0.0.1:9/characters.json')
        $r = Install-KitCharacterSelect $ck $cm
        Check (-not $r.Ok -and $r.Why -match 'characters\.json failed' -and
               (Read-KitFirstLine (Join-Path $csDir 'coop-charsel.txt')) -eq $want) "Character Select: a characters.json with another SHA-256 is refused, the old copy kept [$($r.Lines -join ' | ')]"
        # Offline with no zip here: no try, said, the game starts as it is.
        Remove-Item -LiteralPath (Join-Path $cDl 'CS-v3.zip') -Force
        $env:OOT_COOP_OFFLINE = '1'
        $r = Install-KitCharacterSelect $ck $cm
        $env:OOT_COOP_OFFLINE = '0'
        Check (-not $r.Ok -and $r.Why -eq 'offline' -and ($r.Lines -join ' ') -match 'next start with internet' -and (Test-Path -LiteralPath $csDir)) 'Character Select: offline -> no try, the copy there kept, said'
        # A copy the player put in by hand (no stamp) is never touched, nor removed by character_select = no.
        Remove-Item -LiteralPath (Join-Path $csDir 'coop-charsel.txt') -Force
        $r = Install-KitCharacterSelect $ck $cm
        Check ($r.Ok -and -not $r.Changed -and ($r.Lines -join ' ') -match 'your own copy') 'Character Select: the player''s own copy is used as it is'
        Check (-not (Install-KitCharacterSelect $ck $cm '' 'ui').Changed -and (Test-Path -LiteralPath (Join-Path $csDir $csNpcFiles[0]))) 'Character Select: character_select = no leaves the player''s own copy as it is (NPC part too)'
        Write-File (Join-Path $csDir 'coop-charsel.txt') "$want`n"
        # The answer: coop-options.ini wins, else the kept answer, else asked (Enter, Y or 15 s: yes; N: no).
        Remove-Item -LiteralPath (Join-Path $ck 'hookshot\character-select-answer.txt') -Force -ErrorAction SilentlyContinue
        Check ((Get-KitCharacterSelectChoice $ck) -eq 'ask') 'Character Select choice: nothing kept -> ask'
        Set-KitCharacterSelectChoice $ck 'no'
        Check ((Get-KitCharacterSelectChoice $ck) -eq 'no') 'Character Select choice: the kept answer is used (no question again)'
        # (Windows names ignore case: the kept answer must never be the pin, hookshot\CHARACTER-SELECT.txt; CI bb5e5059)
        Check ([bool](Get-KitCharacterSelectPin $ck)) 'Character Select choice: keeping the answer leaves the pin as it is'
        Write-File (Join-Path $ck 'coop-options.ini') "# x`n character_select = yes  # mine`n"
        Check ((Get-KitCharacterSelectChoice $ck) -eq 'yes') 'Character Select choice: coop-options.ini wins over the kept answer'
        Write-File (Join-Path $ck 'coop-options.ini') "character_select = ask`n"
        Check ((Get-KitCharacterSelectChoice $ck) -eq 'ask' -and -not (Test-Path -LiteralPath (Join-Path $ck 'hookshot\character-select-answer.txt'))) 'Character Select choice: ask in coop-options.ini asks again'
        Check (-not (Read-KitCharacterSelectAnswer 5 { [pscustomobject]@{ Key = 'N' } })) 'Character Select question: N is no'
        Check (-not (Read-KitCharacterSelectAnswer 5 { [pscustomobject]@{ Key = 'Enter' } })) 'Character Select question: Enter is no (the NPC characters are opt-in)'
        Check (-not (Read-KitCharacterSelectAnswer 1 { $null })) 'Character Select question: no key in time is no'
        # fix-snail-mod-not-downloaded-0142: only a key pressed is an answer (kept); no key in time is not
        $csAns = $true; [void](Read-KitCharacterSelectAnswer 1 { $null } 0 ([ref]$csAns))
        Check (-not $csAns) 'Character Select question: no key in time is no answer (nothing kept, asked again next start)'
        $csAns = $false; [void](Read-KitCharacterSelectAnswer 5 { [pscustomobject]@{ Key = 'N' } } 0 ([ref]$csAns))
        Check $csAns 'Character Select question: N is an answer (kept)'
        $csAns = $false; [void](Read-KitCharacterSelectAnswer 5 { [pscustomobject]@{ Key = 'Y' } } 0 ([ref]$csAns))
        Check $csAns 'Character Select question: Y is an answer (kept)'
        Check (Read-KitCharacterSelectAnswer 5 { [pscustomobject]@{ Key = 'Y' } }) 'Character Select question: Y is yes'
        Check (Read-KitCharacterSelectToggle 'no' 2 { [pscustomobject]@{ Key = 'N' } }) 'Character Select toggle: N at the start changes it'
        # (launcher-clarity: off, N (the in-game page's "press N at the kit's start") or Y downloads them; on, only N takes them out)
        Check (Read-KitCharacterSelectToggle 'no' 2 { [pscustomobject]@{ Key = 'Y' } }) 'Character Select toggle: off, Y downloads them too'
        Check (Read-KitCharacterSelectToggle 'yes' 2 { [pscustomobject]@{ Key = 'N' } }) 'Character Select toggle: on, N takes them out'
        Check (-not (Read-KitCharacterSelectToggle 'yes' 2 { [pscustomobject]@{ Key = 'Y' } })) 'Character Select toggle: on, Y changes nothing (they stay)'
        $csSaid = @(& { [void](Read-KitCharacterSelectAnswer 1 { $null }) } 6>&1 | ForEach-Object { "$_" }) -join ' '
        Check ($csSaid -like '*press Y to download them, N to skip*' -and $csSaid -like '*no key in 1 s: skip this start, asked again next start*' -and $csSaid -like '*no key*') "Character Select question: says what Y, N and no key do [$csSaid]"
        $csSaid = @(& { [void](Read-KitCharacterSelectToggle 'no' 1 { $null }) } 6>&1 | ForEach-Object { "$_" }) -join ' '
        Check ($csSaid -like '*not downloaded*press N or Y within 1 s*no key: the game starts without them*') "Character Select toggle: off, says which key downloads them and what no key does [$csSaid]"
        Check (-not (Read-KitCharacterSelectToggle 'yes' 1 { $null })) 'Character Select toggle: no key, no change'
        # owner5b 1 (fix-owner5b-u3): the last game picked an NPC character and showed Link: no key downloads them
        Check (Read-KitCharacterSelectAnswer 1 { $null } 2) 'owner5b 1: the question, the last game wanted one: no key is yes'
        Check (-not (Read-KitCharacterSelectAnswer 5 { [pscustomobject]@{ Key = 'N' } } 2)) 'owner5b 1: the question, the last game wanted one: N is still no'
        Check (Read-KitCharacterSelectToggle 'no' 1 { $null } 2) 'owner5b 1: off, the last game wanted one: no key downloads them'
        Check (-not (Read-KitCharacterSelectToggle 'no' 2 { [pscustomobject]@{ Key = 'N' } } 2)) 'owner5b 1: off, the last game wanted one: N starts without them'
        Check (-not (Read-KitCharacterSelectToggle 'yes' 1 { $null } 2)) 'owner5b 1: on: a note changes nothing'
        $wantHome = Join-Path $env:TEMP "oot-owner5b-wanted-$PID"
        $wantA = Join-Path $wantHome 'profile\mods'; $wantB = Join-Path $wantHome 'profileB\mods'
        [void](New-Item -ItemType Directory -Force -Path $wantA, $wantB)
        Check ((Get-KitCharacterSelectWanted $wantA) -eq 0) 'owner5b 1: no note, nothing wanted'
        [System.IO.File]::WriteAllText((Join-Path $wantB 'coop-charsel-wanted.txt'), "coop-charsel-wanted 1`npick 2`n")
        Check ((Get-KitCharacterSelectWanted $wantA) -eq 2) 'owner5b 1: the note of a local co-op profile beside it is read (P2 picked 2)'
        [System.IO.File]::WriteAllText((Join-Path $wantB 'coop-charsel-wanted.txt'), "something else`npick 2`n")
        Check ((Get-KitCharacterSelectWanted $wantA) -eq 0) 'owner5b 1: a note with another head is not one'
        [System.IO.File]::WriteAllText((Join-Path $wantA 'coop-charsel-wanted.txt'), "coop-charsel-wanted 1`npick 7`n")
        Clear-KitCharacterSelectWanted $wantA
        Check (-not (Test-Path -LiteralPath (Join-Path $wantA 'coop-charsel-wanted.txt')) -and -not (Test-Path -LiteralPath (Join-Path $wantB 'coop-charsel-wanted.txt'))) 'owner5b 1: once asked, the notes go'
        Remove-Item -LiteralPath $wantHome -Recurse -Force -ErrorAction SilentlyContinue
        Check (-not (Read-KitCharacterSelectToggle 'yes' 2 { [pscustomobject]@{ Key = 'Enter' } })) 'Character Select toggle: another key goes on at once, no change'
        Check ((Read-KitOptions (Join-Path $ck 'coop-options.ini')).Count -eq 0) 'Character Select: coop-options.ini''s character_select is no game switch (not passed, not "skipped")'
        $csIps = Join-Path $csDir 'exefs\E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips'
        # (the pin back at v2, the folder's release, after the refused v3 above)
        $want = & $New_CsPin 'v2' $csJson; [void](Install-KitCharacterSelect $ck $cm); Confirm-KitCharacterSelect $ck $cm
        Write-File (Join-Path $ck 'coop-options.ini') "character_select = no`n"
        Check ((Invoke-KitCharacterSelectStep $ck $cg) -and (Read-KitFirstLine (Join-Path $csDir 'coop-charsel.txt')) -eq ($want -replace ' full ', ' ui ') -and
               @($csNpcFiles | Where-Object { Test-Path -LiteralPath (Join-Path $csDir $_) }).Count -eq 0 -and
               @($csUiFiles | Where-Object { -not (Test-Path -LiteralPath (Join-Path $csDir $_)) }).Count -eq 0 -and
               -not (Test-Path -LiteralPath (Join-Path $csDir 'romfs\Phive')) -and -not (Test-Path -LiteralPath (Join-Path $csDir 'romfs\Sound')) -and
               (Test-Path -LiteralPath $csIps)) 'Character Select: character_select = no keeps the Characters page and Link''s own textures, takes the NPC part out (from the copy there, no download)'
        # launcher-clarity: a kit with no answer whose game has the kit's copy with the NPC characters keeps them (a reinstall:
        # before, the question's timer stripped them, "installed but not downloaded"); a ui copy or the player's own: asked.
        Check (-not (Test-KitCharacterSelectHasNpc $cm 'OoT Character Select')) 'Character Select: a default-part copy has no NPC part'
        $cmNpc = Join-Path $cg 'mods-npc'
        Write-File (Join-Path $cmNpc 'CS\coop-charsel.txt') "v1 a b - full cz2v`n"; New-Item -ItemType Directory -Force -Path (Join-Path $cmNpc 'CS\romfs') | Out-Null
        Write-File (Join-Path $cmNpc 'CS08\coop-charsel.txt') "v1 a b -`n"; New-Item -ItemType Directory -Force -Path (Join-Path $cmNpc 'CS08\romfs') | Out-Null
        Write-File (Join-Path $cmNpc 'CSui\coop-charsel.txt') "v1 a b - ui cz2v`n"; New-Item -ItemType Directory -Force -Path (Join-Path $cmNpc 'CSui\romfs') | Out-Null
        Check ((Test-KitCharacterSelectHasNpc $cmNpc 'CS') -and (Test-KitCharacterSelectHasNpc $cmNpc 'CS08') -and -not (Test-KitCharacterSelectHasNpc $cmNpc 'CSui') -and
               -not (Test-KitCharacterSelectHasNpc $cmNpc 'none')) 'Character Select: the NPC part there is found (full stamp, a 0.11.8 four-field stamp), not in a ui copy or none'
        Remove-Item -LiteralPath $cmNpc -Recurse -Force
        # Row 242: a default part made by the old rule (0.11.9/0.11.10: its stamp has no ui-rule field, all of romfs/Tex
        # gone, Link's own textures too) is made again from his release, never copied from, so Link's textures come back.
        # (its own mods folder: the kept copies of $cm stay as the checks below expect them)
        $cm242 = Join-Path $cg 'mods-242'
        $cs242 = Join-Path $cm242 'OoT Character Select'
        # (a pin of its own with its zip in the downloads, a copy of that zip for the second install, which takes it
        # away again; the pin and characters.json of the checks below put back after)
        $csPinFile = Join-Path $ck 'hookshot\CHARACTER-SELECT.txt'
        $csJsonFile = Join-Path $cDl 'charsel-characters.json'
        $csPinKept = [System.IO.File]::ReadAllBytes($csPinFile)
        $csJsonKept = if (Test-Path -LiteralPath $csJsonFile) { [System.IO.File]::ReadAllBytes($csJsonFile) } else { $null }
        $want242 = (& $New_CsPin 'v242' $csJson) -replace ' full ', ' ui '
        $csZip242 = Join-Path $cDl 'CS-v242.zip'
        $csZipKept = Join-Path $cg 'CS-v242.zip.kept'
        Copy-Item -LiteralPath $csZip242 -Destination $csZipKept -Force
        $csLinkTex = Join-Path $cs242 'romfs\Tex\Mt_Vest_Player_Child_Ac1.bntx.zs'
        $csNew = Install-KitCharacterSelect $ck $cm242 '' 'ui'
        Check ($csNew.Ok -and (Test-Path -LiteralPath $csLinkTex) -and -not (Test-Path -LiteralPath (Join-Path $cs242 $csNpcFiles[0])) -and
               (Read-KitFirstLine (Join-Path $cs242 'coop-charsel.txt')) -eq $want242) "Character Select: a new default part keeps Link's own textures (row 242) [$($csNew.Why)]"
        Write-File (Join-Path $cs242 'coop-charsel.txt') (($want242 -replace ' cz4a$', ' cz1') + "`n")
        Remove-Item -LiteralPath (Join-Path $cs242 'romfs\Tex') -Recurse -Force -ErrorAction SilentlyContinue
        Copy-Item -LiteralPath $csZipKept -Destination $csZip242 -Force
        $csOld = Install-KitCharacterSelect $ck $cm242 '' 'ui'
        Check ($csOld.Ok -and $csOld.Changed -and (Test-Path -LiteralPath $csLinkTex) -and
               -not (Test-Path -LiteralPath (Join-Path $cs242 $csNpcFiles[0])) -and
               (Read-KitFirstLine (Join-Path $cs242 'coop-charsel.txt')) -eq $want242) "Character Select: an old-rule default part (no Link textures) is made again with them, not copied from (row 242) [$($csOld.Why)]"
        [System.IO.File]::WriteAllBytes($csPinFile, $csPinKept)
        if ($null -ne $csJsonKept) { [System.IO.File]::WriteAllBytes($csJsonFile, $csJsonKept) }
        Remove-Item -LiteralPath $cm242, $csZipKept, $csZip242, (Join-Path $ck 'src-v242') -Recurse -Force -ErrorAction SilentlyContinue
        Check ((Undo-KitCharacterSelect $ck $cm) -and (Test-Path -LiteralPath (Join-Path $csDir $csNpcFiles[0])) -and
               (Read-KitFirstLine (Join-Path $csDir 'coop-charsel.txt')) -eq $want) 'Character Select undo: a failed build after the change puts the full copy back, its files whole'
        Check ((Invoke-KitCharacterSelectStep $ck $cg) -and -not (Test-Path -LiteralPath (Join-Path $csDir $csNpcFiles[0]))) 'Character Select: the default part again'
        Confirm-KitCharacterSelect $ck $cm
        # "Uninstall Character Select.bat": off, and the start takes the kit's copy out (kept as .prev until the game is built).
        Check ((Set-KitCharacterSelectFiles $ck $cg 'uninstall') -eq '' -and (Get-KitCharacterSelectChoice $ck) -eq 'off' -and
               (Read-KitFirstLine (Join-Path $ck 'hookshot\character-select-answer.txt')) -eq 'off') 'Uninstall Character Select: the answer is off (coop-options.ini''s line too)'
        $csPrev = Join-Path $cm '_OoT Character Select.prev'
        Check ((Invoke-KitCharacterSelectStep $ck $cg) -and -not (Test-Path -LiteralPath $csDir) -and (Test-Path -LiteralPath $csPrev)) 'Uninstall Character Select: the start takes it out (kept until the game is built without it)'
        Check (-not (Invoke-KitCharacterSelectStep $ck $cg) -and -not (Test-Path -LiteralPath $csDir)) 'Uninstall Character Select: later starts do not put it back'
        Check ((Undo-KitCharacterSelect $ck $cm) -and (Test-Path -LiteralPath $csDir)) 'Uninstall Character Select: a failed build puts it back as it was'
        # "Reinstall Character Select.bat": the copy set aside, the zip fetched again, asked again.
        $csZipNow = Join-Path $cDl (Get-KitCharacterSelectPin $ck).zip
        $csZipHad = Test-Path -LiteralPath $csZipNow
        if ($csZipHad) { Copy-Item -LiteralPath $csZipNow -Destination "$csZipNow.kept" -Force }
        Check ((Set-KitCharacterSelectFiles $ck $cg 'reinstall') -eq '' -and (Get-KitCharacterSelectChoice $ck) -eq 'ask' -and -not (Test-Path -LiteralPath $csDir) -and
               (Test-Path -LiteralPath $csPrev) -and -not (Test-Path -LiteralPath $csZipNow)) 'Reinstall Character Select: the copy set aside, its zip gone (fetched again), asked again'
        # fix-snail-mod-not-downloaded-0142 (owner, rc-0141-3: a start minimized without focus never got its key, kept 'no'
        # for good, and the game said the NPC characters were not downloaded): no key keeps nothing, asked again next start
        $env:OOT_COOP_OFFLINE = '1'
        $csSaid = @(& { [void](Invoke-KitCharacterSelectStep $ck $cg 1 -ReadKey { $null }) } 6>&1 | ForEach-Object { "$_" }) -join ' '
        Check ((Get-KitCharacterSelectChoice $ck) -eq 'ask' -and -not (Test-Path -LiteralPath (Join-Path $ck 'hookshot\character-select-answer.txt')) -and
               @(Get-Content -LiteralPath (Join-Path $ck 'coop-options.ini')) -contains 'character_select = ask' -and
               $csSaid -like '*No answer: you play as Link this start, and the question comes back at the next start*') "Character Select question: no key keeps nothing (ask stays; asked again next start) [$csSaid]"
        # (no console: the same, nothing kept)
        [void](Invoke-KitCharacterSelectStep $ck $cg 1)
        Check ((Get-KitCharacterSelectChoice $ck) -eq 'ask' -and -not (Test-Path -LiteralPath (Join-Path $ck 'hookshot\character-select-answer.txt'))) 'Character Select question: no console keeps nothing (asked again next start)'
        # (review-pool-b2: the answer replaces the ask line, so the next start does not ask again)
        [void](Invoke-KitCharacterSelectStep $ck $cg 1 -ReadKey { [pscustomobject]@{ Key = 'N' } })
        $env:OOT_COOP_OFFLINE = '0'
        Check ((Get-KitCharacterSelectChoice $ck) -eq 'no' -and @(Get-Content -LiteralPath (Join-Path $ck 'coop-options.ini')) -contains 'character_select = no') 'Reinstall Character Select: the answer replaces ask in coop-options.ini (the next start does not ask again)'
        Check ((Undo-KitCharacterSelect $ck $cm) -and (Test-Path -LiteralPath $csDir)) 'Reinstall Character Select: a failed build puts the old copy back'
        if ($csZipHad) { Move-Item -LiteralPath "$csZipNow.kept" -Destination $csZipNow -Force }
        $csOwnStamp = Join-Path $csDir 'coop-charsel.txt'; $csOwnKept = [System.IO.File]::ReadAllBytes($csOwnStamp); Remove-Item -LiteralPath $csOwnStamp -Force
        Check ((Set-KitCharacterSelectFiles $ck $cg 'reinstall') -like '*your own copy*' -and (Test-Path -LiteralPath $csDir)) 'Reinstall Character Select: the player''s own copy is never set aside'
        [System.IO.File]::WriteAllBytes($csOwnStamp, $csOwnKept)
        $csMake = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot '..\make_kit_hookshot.ps1')
        foreach ($csBat in 'Uninstall Character Select.bat', 'Reinstall Character Select.bat') {
            $csCode = @(Get-Content -LiteralPath (Join-Path $PSScriptRoot "..\kit\Tools\$csBat") | Where-Object { $_.Trim() -and $_ -notmatch '^\s*rem\b' -and $_ -ne '@echo off' })
            Check ($csCode.Count -eq 1 -and $csCode[0] -like '*scripts\character-select.ps1*' -and $csCode[0] -like '*Start Squadala.bat*' -and $csMake.Contains("'$csBat'")) "$($csBat): one command line (an update may replace it while it runs), runs the start, in the kit"
        }
        # "Start Squadala Local Co-op.bat" (0.13.0; phase 2 of design-local-coop-layouts): one line too, its own zip check,
        # no argument: OOT_COOP_LOCAL_SETUP=1 (Read-KitLocalPlayers opens the setup window), or the count as its first
        # argument handed to Read-KitLocalPlayers by OOT_COOP_LOCAL_PLAYERS, then the same start.
        $lcCode = @(Get-Content -LiteralPath (Join-Path $PSScriptRoot '..\kit\Start Squadala Local Co-op.bat') | Where-Object { $_.Trim() -and $_ -notmatch '^\s*rem\b' -and $_ -ne '@echo off' })
        Check ($lcCode.Count -eq 1 -and $csMake.Contains("'Start Squadala Local Co-op.bat'") -and $lcCode[0] -like 'if not exist "%~dp0Squadala files\scripts\start.ps1" (*' -and
               $lcCode[0] -notmatch 'choice ' -and ([regex]::Matches($lcCode[0], 'call "%~dp0Start Squadala\.bat"')).Count -eq 4 -and
               ([regex]::Matches($lcCode[0], 'set "OOT_COOP_LOCAL_PLAYERS=[234]"')).Count -eq 3 -and ([regex]::Matches($lcCode[0], 'set "OOT_COOP_LOCAL_SETUP=1"')).Count -eq 1 -and
               $lcCode[0] -notmatch 'start\.ps1" %\*') 'Start Squadala Local Co-op.bat: one line, zip check, the setup window (or its argument 2/3/4), then Start Squadala.bat, in the kit'
        Write-File (Join-Path $ck 'coop-options.ini') "character_select = no`n"
        Set-KitCharacterSelectChoice $ck 'no'
        Check ((Get-Content -LiteralPath (Join-Path $csDir $csUiFiles[0]) -Raw) -match 'v2' -and -not (Test-Path -LiteralPath $csPrev)) 'Character Select: confirmed: the linked files stay whole when the kept copy goes'
        # Turned on again later: the default part cannot give the NPC part, so his release is downloaded again.
        Write-File (Join-Path $ck 'coop-options.ini') "character_select = yes`n"
        $wantY = & $New_CsPin 'v2' $csJson
        Check ((Invoke-KitCharacterSelectStep $ck $cg) -and (Read-KitFirstLine (Join-Path $csDir 'coop-charsel.txt')) -eq $wantY -and
               (Test-Path -LiteralPath (Join-Path $csDir $csNpcFiles[0]))) 'Character Select: character_select = yes later gets the NPC part'
        Confirm-KitCharacterSelect $ck $cm
        # The start's toggle writes the ini's line too, so the ini does not turn it back.
        Set-KitOptionsCharacterSelect $ck 'no'
        Check ((Get-KitCharacterSelectChoice $ck) -eq 'no') 'Character Select toggle: coop-options.ini''s line follows the change'
        # A 0.11.8 copy (four-field stamp, his patch as it came): kept full, stripped in place, no download.
        Write-File (Join-Path $ck 'coop-options.ini') "character_select = yes`n"
        Write-File (Join-Path $csDir 'coop-charsel.txt') "$(($wantY -split ' ')[0..3] -join ' ')`n"
        Remove-Item -LiteralPath $csIps -Force
        [System.IO.File]::WriteAllBytes($csIps, (& $New_CsIps 'v2'))
        Remove-Item -LiteralPath (Join-Path $csDir 'coop-charsel-code.ips') -Force
        Remove-Item -LiteralPath (Join-Path $cDl 'CS-v2.zip') -Force -ErrorAction SilentlyContinue
        $r = Install-KitCharacterSelect $ck $cm '' 'full'
        Check ($r.Ok -and $r.Changed -and (Read-KitFirstLine (Join-Path $csDir 'coop-charsel.txt')) -eq $wantY -and
               (Test-Path -LiteralPath (Join-Path $csDir $csNpcFiles[0])) -and
               @(Get-KitIpsRecords ([System.IO.File]::ReadAllBytes($csIps))).Count -eq 2 -and
               @(Get-KitIpsRecords ([System.IO.File]::ReadAllBytes((Join-Path $csDir 'coop-charsel-code.ips')))).Count -eq 2 + $KitCharselCustomizer.Count) "Character Select: a 0.11.8 full copy keeps its NPC part, his patch stripped, his own kept aside, no download [$($r.Lines -join ' | ')]"
        Confirm-KitCharacterSelect $ck $cm
        Remove-Item -LiteralPath $csDir -Recurse -Force
        # The puppet pack follows the mod: put in, colours changed, or taken out -> made again (Get-PuppetPackHint).
        $pm = Join-Path $cm 'contents\0400486024DEC000\coop-puppet\coop_puppet.json'
        Check ((Get-KitCharacterSelectSeen $pm) -eq '') 'Character Select seen: none in mods'
        Remove-Item -LiteralPath (Join-Path $cm 'coop-mods.list') -Force -ErrorAction SilentlyContinue   # (the Off above: on again)
        # (characters.json with two NPC rows, files 5 and 6; the models there decide what counts, as find_characters)
        $csJsonN = '{"format": 1, "mod": "OoT Character Select", "puppet_colours": {"offset": 62574416, "head": "FD7BBFA9000100B40B2C40B96B1D0051"}, "characters": [{"number": 0}, {"number": 7, "file": 5}, {"number": 8, "file": 6}]}'
        Write-File (Join-Path $csDir 'characters.json') $csJsonN
        Write-File (Join-Path $csDir 'romfs\Model\Player_Child.Player_Child.bfres.zs') 'link'
        Check ((Get-KitCharacterSelectSeen $pm) -eq '') 'Character Select seen: the default part alone (no NPC model) counts as no characters, as the pack tool (no remake loop on a UI-only kit)'
        # Co-op's own Characters tab (0.11.10): its code patch in the pack folder unless his mod (default part or full)
        # has code of his; out when the pack left the tab out (no build loop). As build.py charsel_native_wanted.
        $nk = Join-Path $cm '..\native-kit'
        $nSrc = Join-Path $nk 'tools\puppet_pack\charsel\data\charsel-native.ips'
        Write-File $nSrc 'IPS32EEOF'
        $nMod = Split-Path -Parent $pm
        $nDst = Join-Path $nMod 'exefs\E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips'
        $csExefs = Join-Path $csDir 'exefs\E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips'
        $hadCode = Test-Path -LiteralPath $csExefs
        if (-not $hadCode) { Write-File $csExefs 'his' }
        Remove-Item -LiteralPath $csExefs -Force
        $nJson = Join-Path $nMod 'coop_puppet.json'
        $nHad = Test-Path -LiteralPath $nJson
        if (-not $nHad) {
            Write-File $nJson '{"charsel_native": []}'
            Remove-Item -LiteralPath $nJson -Force
        }
        # Row 530: the tab the pack was made for against the one wanted now (Get-PuppetPackHint makes it again). His
        # default part alone keeps the characters key '' both ways, so only this tells a pack made before he came.
        Check ((Get-KitPackNativeTab ('{"charsel_native": ["RSDB/UIScreen.Product.111.rstbl.byml.zs"]}' | ConvertFrom-Json)) -eq 'own') 'row 530: a pack from before row 530 with the tab''s files: own'
        Check ((Get-KitPackNativeTab ('{"charsel_native": []}' | ConvertFrom-Json)) -eq '') 'row 530: a pack from before row 530 without them says nothing (a tab that could not be made)'
        Check ((Get-KitPackNativeTab ('{"charsel_native": [], "charsel_native_wanted": true}' | ConvertFrom-Json)) -eq 'own') 'row 530: wanted, could not be made: own (no remake loop)'
        Check ((Get-KitPackNativeTab ('{"charsel_native": [], "charsel_native_wanted": false}' | ConvertFrom-Json)) -eq 'his') 'row 530: made for his tab'
        Check ((Get-KitWantedNativeTab $pm) -eq 'own') 'row 530: his default part without code: ours wanted'
        Write-File $csExefs 'his'
        Check ((Get-KitWantedNativeTab $pm) -eq 'his') 'row 530: his default part with his code: his wanted'
        Check ((Get-KitWantedNativeTab (Join-Path $ck 'loose\coop_puppet.json')) -eq '') 'row 530: a pack outside mods: nothing to compare'
        $tabJson = Join-Path $nMod 'coop_puppet.json'
        if (-not (Test-Path -LiteralPath $tabJson)) {
            $noTool = Join-Path $ck 'no-tool'
            Write-File $tabJson '{"sound": true, "hud_icons": 0, "tunics_off": true, "charsel_native": ["RSDB/UIScreen.Product.111.rstbl.byml.zs"]}'
            Check ((Get-PuppetPackHint $tabJson $noTool) -match "with co-op's own Characters tab while Character Select's own is in mods now") "row 530: a pack made before he came: made again [$(Get-PuppetPackHint $tabJson $noTool)]"
            Write-File $tabJson '{"sound": true, "hud_icons": 0, "tunics_off": true, "charsel_native": [], "charsel_native_wanted": false}'
            Check ($null -eq (Get-PuppetPackHint $tabJson $noTool)) "row 530: a pack made for his tab: nothing said [$(Get-PuppetPackHint $tabJson $noTool)]"
            Remove-Item -LiteralPath $csExefs -Force
            Check ((Get-PuppetPackHint $tabJson $noTool) -match "for Character Select's Characters tab, which is not in mods any more") "row 530: his code gone: made again with ours [$(Get-PuppetPackHint $tabJson $noTool)]"
            Write-File $tabJson '{"sound": true, "hud_icons": 0, "tunics_off": true, "charsel_native": [], "charsel_native_wanted": true}'
            Check ($null -eq (Get-PuppetPackHint $tabJson $noTool)) 'row 530: ours wanted but not made (this game): nothing said, no loop'
            Remove-Item -LiteralPath $tabJson -Force
        } else { Remove-Item -LiteralPath $csExefs -Force }
        # Row 530 round 2: Longshot 4's profile layout, his mod with his code switched OFF in profile.json: the pack tool
        # wants ours there (build.py mod_switched_off, the off test find_characters uses), so a pack made there says
        # 'own' and the kit says 'own' too: nothing said, no remake at every start.
        $v4 = Join-Path $ck 'v4-530'
        $v4Cs = Join-Path $v4 'mods\OoT CS'
        Write-File (Join-Path $v4Cs 'characters.json') '{"format": 1, "mod": "OoT Character Select", "characters": [{"number": 0}]}'
        Write-File (Join-Path $v4Cs 'exefs\E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips') 'his'
        Write-File (Join-Path $v4 'profile.json') '{"v": 1, "mods": [{"id": "local/OoT CS", "path": "mods/OoT CS", "on": false}]}'
        $v4Json = Join-Path $v4 'mods\coop-puppet\coop_puppet.json'
        Write-File $v4Json '{"sound": true, "hud_icons": 0, "tunics_off": true, "charsel_native": [], "charsel_native_wanted": true}'
        Check ((Get-KitWantedNativeTab $v4Json) -eq 'own') "row 530: Longshot 4, his code switched off in profile.json: ours wanted [$(Get-KitWantedNativeTab $v4Json)]"
        Check ($null -eq (Get-PuppetPackHint $v4Json (Join-Path $ck 'no-tool'))) "row 530: Longshot 4, a pack made with him off: nothing said, no remake loop [$(Get-PuppetPackHint $v4Json (Join-Path $ck 'no-tool'))]"
        Write-File (Join-Path $v4 'profile.json') '{"v": 1, "mods": [{"id": "local/OoT CS", "path": "mods/OoT CS", "on": true}]}'
        Check ((Get-KitWantedNativeTab $v4Json) -eq 'his') 'row 530: Longshot 4, switched on again: his wanted'
        Remove-Item -LiteralPath $v4 -Recurse -Force
        Remove-Item -LiteralPath $nDst -Force -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath $nk -Recurse -Force
        if ($hadCode) { Write-File $csExefs 'his' }
        Write-File (Join-Path $csDir 'romfs\Model\Player_Child_C005.Player_Child.bfres.zs') 'm'
        Write-File (Join-Path $csDir 'romfs\Model\Player_Adult_C005.Player_Adult.bfres.zs') 'm'
        $seenFull = 'OoT Character Select|62574416|fd7bbfa9000100b40b2c40b96b1d0051|5=7:Child+Adult'
        Check ((Get-KitCharacterSelectSeen $pm) -eq $seenFull) "Character Select seen: the folder, its colour routine and the models there [$(Get-KitCharacterSelectSeen $pm)]"
        # The pack's own record, as build.py writes it, gives the same key: nothing to make again.
        $packFull = '{"characters": {"mod": "OoT Character Select", "numbers": {"5": 7}, "variants": {"5": ["Child", "Adult"]}, "colours": {"offset": 62574416, "head": "fd7bbfa9000100b40b2c40b96b1d0051"}}}' | ConvertFrom-Json
        Check ((Get-KitPackCharactersKey $packFull) -eq $seenFull) "Character Select pack key: a pack made with these models matches [$(Get-KitPackCharactersKey $packFull)]"
        Check ((Get-KitPackCharactersKey ('{"characters": null}' | ConvertFrom-Json)) -eq '') 'Character Select pack key: a pack without characters is empty'
        # C #58 switch paths: each one changes the key, so Get-PuppetPackHint makes the pack again.
        Remove-Item -LiteralPath (Join-Path $csDir 'romfs\Model\Player_Child_C005.Player_Child.bfres.zs'), (Join-Path $csDir 'romfs\Model\Player_Adult_C005.Player_Adult.bfres.zs') -Force
        Check ((Get-KitCharacterSelectSeen $pm) -ne (Get-KitPackCharactersKey $packFull)) 'Character Select pack key: full -> UI-only (NPC models taken out) makes the pack again'
        Write-File (Join-Path $csDir 'romfs\Model\Player_Child_C005.Player_Child.bfres.zs') 'm'
        Write-File (Join-Path $csDir 'romfs\Model\Player_Adult_C005.Player_Adult.bfres.zs') 'm'
        Write-File (Join-Path $csDir 'romfs\Model\Player_Adult_C006.Player_Adult.bfres.zs') 'm'
        Check ((Get-KitCharacterSelectSeen $pm) -ne (Get-KitPackCharactersKey $packFull)) 'Character Select pack key: more NPC models there than the pack has (UI-only -> full) makes the pack again'
        Remove-Item -LiteralPath (Join-Path $csDir 'romfs\Model\Player_Adult_C006.Player_Adult.bfres.zs') -Force
        Write-File (Join-Path $csDir 'characters.json') ($csJsonN -replace '"number": 7', '"number": 9')
        Check ((Get-KitCharacterSelectSeen $pm) -ne (Get-KitPackCharactersKey $packFull)) 'Character Select pack key: a release that numbers its characters otherwise makes the pack again'
        Write-File (Join-Path $csDir 'characters.json') $csJsonN
        Write-File (Join-Path $cm 'coop-mods.list') "coop-mods 1`r`noff oot character select`r`n"
        Check ((Get-KitCharacterSelectSeen $pm) -eq '') 'Character Select pack key: the mod switched off in the Mods tab counts as none (the pack is made again without its characters)'
        Write-File (Join-Path $cm 'coop-mods.list') "coop-mods 1`non OoT Character Select`n"
        Check ((Get-KitCharacterSelectSeen $pm) -eq $seenFull) 'Character Select pack key: switched on again: the same key as the pack made with it'
        # The pack's copy of the mod's sound lists (build.py character_voices) hides the mod's: a CS update that
        # changes only that file makes the pack again (C #11).
        $blRel = 'Sound/ResourceListPack/BarslistPack.Product.111.byml.zs'
        Write-File (Join-Path $csDir "romfs\$blRel") 'lists'
        $blSha = (Get-FileHash -LiteralPath (Join-Path $csDir "romfs\$blRel") -Algorithm SHA256).Hash.ToLowerInvariant()
        Check ((Get-KitCharacterSelectFileHash $pm 'OoT Character Select' $blRel) -eq $blSha) 'Character Select voices: the hash of the mod''s sound lists in mods'
        Check ((Get-KitCharacterSelectFileHash $pm 'OoT Character Select' '../characters.json') -eq '') 'Character Select voices: a path out of romfs is refused'
        Check ((Get-KitCharacterSelectFileHash $pm '..' $blRel) -eq '') 'Character Select voices: a mod name out of mods is refused'
        $pmJson = { param($sha) '{"actors": [], "sound": true, "hud_icons": 0, "tunics": {}, "tunics_off": true, "characters": {"mod": "OoT Character Select", "numbers": {"5": 7}, "variants": {"5": ["Child", "Adult"]}, "colours": {"offset": 62574416, "head": "fd7bbfa9000100b40b2c40b96b1d0051"}, "barslist": {"file": "' + $blRel + '", "sha256": "' + $sha + '", "voices": true}}}' }
        Write-File $pm (& $pmJson $blSha)
        Check ($null -eq (Get-PuppetPackHint $pm (Join-Path $ck 'no-tool'))) "Character Select voices: the same sound lists: nothing said [$(Get-PuppetPackHint $pm (Join-Path $ck 'no-tool'))]"
        # fix-puppet-voices-0144: the start merge wrote the pack's lists into his file and kept his own in
        # _coop-archives (merge_tables merge_barslist): his own counts, so the pack is not made again at every start.
        $blKept = Join-Path $csDir "_coop-archives\$blRel"
        Write-File $blKept 'lists'
        Write-File (Join-Path $csDir "romfs\$blRel") 'lists with the puppets'' lists'
        $blLen = (Get-Item -LiteralPath (Join-Path $csDir "romfs\$blRel")).Length
        Write-File "$blKept.txt" "coop-members 5`nout OoT Character Select/romfs/$blRel $blLen 0123456789abcdef`nin x 1 2`n"
        Check ((Get-KitCharacterSelectFileHash $pm 'OoT Character Select' $blRel) -eq $blSha) 'Character Select voices: the merged sound lists count as his own kept copy'
        Check ($null -eq (Get-PuppetPackHint $pm (Join-Path $ck 'no-tool'))) 'Character Select voices: the merged sound lists: nothing said'
        Write-File (Join-Path $csDir "romfs\$blRel") 'new lists'
        Check ((Get-PuppetPackHint $pm (Join-Path $ck 'no-tool')) -match 'other Character Select voices') 'Character Select voices: the mod''s sound lists changed: the pack is made again'
        Remove-Item -LiteralPath (Join-Path $csDir "romfs\$blRel") -Force
        Check ((Get-PuppetPackHint $pm (Join-Path $ck 'no-tool')) -match 'other Character Select voices') 'Character Select voices: the mod''s sound lists gone: the pack is made again'
        Remove-Item -LiteralPath $pm -Force
        Remove-Item -LiteralPath (Join-Path $cm 'coop-mods.list') -Force
        Check ($null -eq (Get-KitCharacterSelectSeen (Join-Path $ck 'elsewhere\coop_puppet.json'))) 'Character Select seen: a pack outside mods\contents has nothing to compare'
        Write-File (Join-Path $cm '_off\characters.json') $csJsonN
        Write-File (Join-Path $cm '_off\romfs\Model\Player_Adult_C006.Player_Adult.bfres.zs') 'm'
        Check ((Get-KitCharacterSelectSeen $pm) -eq $seenFull) 'Character Select seen: a folder starting with _ is skipped (the game skips it)'
        # Rows 2095-2097: his release zip extracted into mods (<zip folder>\mods\OoT Character Select): the game finds it
        # there, so the key, the tab decision and his file hashes do too (the pack tool's character_select_folders).
        $nm = Join-Path $ck 'nested-cs\mods'
        $npm = Join-Path $nm 'contents\0400486024DEC000\coop-puppet\coop_puppet.json'
        $nDir = Join-Path $nm 'CS-v9\mods\OoT Character Select'
        Write-File (Join-Path $nDir 'characters.json') $csJsonN
        Write-File (Join-Path $nDir 'romfs\Model\Player_Adult_C006.Player_Adult.bfres.zs') 'm'
        Write-File (Join-Path $nm '_old\mods\X\romfs\a') 'm'
        Write-File (Join-Path $nm 'contents\0400486024DEC000\coop-puppet\romfs\a') 'm'
        Check ((@(Get-KitCharacterSelectDirs $nm $false) -join '|') -ceq 'CS-v9|_old|contents|CS-v9/mods/OoT Character Select') "Character Select dirs: the top folders, then mod folders deeper down (none under _ or contents) [$(@(Get-KitCharacterSelectDirs $nm $false) -join '|')]"
        Check ((Get-KitCharacterSelectSeen $npm -Folder) -eq $nDir) 'Character Select seen: one folder deep in its zip folder'
        Check ("$(Get-KitCharacterSelectSeen $npm)".StartsWith('CS-v9/mods/OoT Character Select|')) "Character Select seen: the nested name as the pack tool records it [$(Get-KitCharacterSelectSeen $npm)]"
        Check (Test-KitCharselNative $npm) 'Character Select nested, no code patch of his: co-op tab'
        Write-File (Join-Path $nDir 'exefs\E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips') 'IPS32EEOF'
        Check (-not (Test-KitCharselNative $npm)) 'Character Select nested with his code patch: his tab'
        Write-File (Join-Path $nDir "romfs\$blRel") 'lists'
        Check ((Get-KitCharacterSelectFileHash $npm 'CS-v9/mods/OoT Character Select' $blRel) -eq $blSha) 'Character Select voices: the hash of a nested mod''s sound lists'
        Check ((Get-KitCharacterSelectFileHash $npm 'CS-v9/../..' $blRel) -eq '') 'Character Select voices: a nested mod name out of mods is refused'
        Remove-Item -LiteralPath (Join-Path $ck 'nested-cs') -Recurse -Force
        # v0.2.2: the pin's tool_folder (the zip's build-from-your-game) makes the game-derived files from the game's RomFS with the
        # kit's Python (a junction to a real Python here; skipped without one). A fake player.py writes Model\Made_By_Tool.bin
        # holding its arguments, warns on stderr, and exits 1 when FAIL_TOOL is in its folder.
        $tpy = if ($env:TEST_PYTHON) { $env:TEST_PYTHON } else { (Get-Command python -ErrorAction SilentlyContinue | Select-Object -First 1).Source }
        $tHome = ''
        if ($tpy -and $tpy -notmatch 'WindowsApps' -and (Test-Path -LiteralPath $tpy)) { try { $tHome = "$(& $tpy -I -c 'import sys; print(sys.base_prefix)' 2>$null)".Trim() } catch { $tHome = '' } }
        if ($tHome -and (Test-Path -LiteralPath (Join-Path $tHome 'python.exe'))) {
            Remove-Item -LiteralPath $csDir -Recurse -Force -ErrorAction SilentlyContinue
            New-Item -ItemType Directory -Force -Path (Join-Path $ck 'hookshot\tools') | Out-Null
            New-Item -ItemType Junction -Path (Join-Path $ck 'hookshot\tools\python') -Value $tHome | Out-Null
            $src2 = Join-Path $ck 'src-tool'
            $top2 = Join-Path $src2 'CS-t\mods\OoT Character Select'
            Write-File (Join-Path $top2 'romfs\UI\LayoutArchiveCategory.Product.100.byml.zs') 'ui'
            [System.IO.Directory]::CreateDirectory((Join-Path $top2 'exefs')) | Out-Null
            [System.IO.File]::WriteAllBytes((Join-Path $top2 'exefs\E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips'), (& $New_CsIps 't'))
            Write-File (Join-Path $src2 'CS-t\build-from-your-game\player.py') @'
import os, sys
a = sys.argv
mod = a[a.index("--mod") + 1]
rom = a[a.index("--romfs") + 1]
sys.stderr.write("player.py:11: SyntaxWarning: invalid escape sequence\n")
if not os.path.isfile(os.path.join(rom, "Pack", "ZsDic.pack.zs")):
    sys.exit("not the game's RomFS folder")
if os.path.exists(os.path.join(os.path.dirname(os.path.abspath(__file__)), "FAIL_TOOL")):
    print("2287 files could not be made; the mod is not complete.", flush=True)
    sys.stderr.write("lib/astc.py:40: DeprecationWarning: old call\n  x = y\n")   # (a warning AFTER the last stdout line: never the reason)
    sys.stderr.flush(); import time; time.sleep(0.5)
    sys.exit(1)
if os.path.exists(os.path.join(os.path.dirname(os.path.abspath(__file__)), "HANG_TOOL")):
    import subprocess, time
    c = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(600)"])   # (a worker: must go with it)
    open(os.environ["CS_HANG_PID_FILE"], "w").write(str(c.pid))
    print("Making 2287 files", flush=True)
    time.sleep(600)
os.makedirs(os.path.join(mod, "romfs", "Model"), exist_ok=True)
open(os.path.join(mod, "romfs", "Model", "Made_By_Tool.bin"), "w").write(" ".join(a[1:]))
print("Done: 1 file. The mod folder is ready.")
'@
            $zipT = Join-Path $cDl 'CS-t.zip'
            & "$env:SystemRoot\System32\tar.exe" -a -c -f $zipT -C $src2 'CS-t'
            $zshaT = (Get-FileHash -LiteralPath $zipT -Algorithm SHA256).Hash.ToLowerInvariant()
            $pinT = "# pin`nrelease=t`nurl=https://example.invalid/cs`nzip=CS-t.zip`nzip_sha256=$zshaT`nzip_folder=CS-t/mods/OoT Character Select`n" +
                    "tool_folder=CS-t/build-from-your-game`nfolder=OoT Character Select`noverlay_url=https://example.invalid/characters.json`noverlay_sha256=$(((Get-FileHash -LiteralPath (Join-Path $cDl 'charsel-characters.json') -Algorithm SHA256).Hash.ToLowerInvariant()))`n"
            Write-File (Join-Path $ck 'hookshot\CHARACTER-SELECT.txt') $pinT
            # Row 491: the tool zip made again from $Src, and the pin rewritten with ITS hash. Windows' tar.exe stores each
            # file's last ACCESS time, which reading the files moves (this PC: last-access updates on), so a zip made again
            # from the same folder is not the pinned one: the install then tried a download and failed for that reason.
            # Every re-tar goes through here; $zshaT/$pinT stay the template only. Returns the new hash.
            function New-ToolZip([string]$Src) {
                Remove-Item -LiteralPath $zipT -Force -ErrorAction SilentlyContinue
                & "$env:SystemRoot\System32\tar.exe" -a -c -f $zipT -C $Src 'CS-t'
                $h = (Get-FileHash -LiteralPath $zipT -Algorithm SHA256).Hash.ToLowerInvariant()
                Write-File (Join-Path $ck 'hookshot\CHARACTER-SELECT.txt') ($pinT -replace $zshaT, $h)
                return $h
            }
            $r = Install-KitCharacterSelect $ck $cm
            Check (-not $r.Ok -and ($r.Lines -join ' ') -match 'no game RomFS' -and -not (Test-Path -LiteralPath $csDir)) "Character Select tool: no game RomFS -> not installed, the reason says why [$($r.Lines -join ' | ')]"
            Write-File (Join-Path $cg 'romfs\Pack\ZsDic.pack.zs') 'z'
            $r = Install-KitCharacterSelect $ck $cm
            $made = Join-Path $csDir 'romfs\Model\Made_By_Tool.bin'
            Check ($r.Ok -and (Test-Path -LiteralPath $made) -and (Get-Content -LiteralPath $made -Raw) -notmatch '--exclude' -and (Get-Content -LiteralPath $made -Raw) -match '--romfs' -and
                   -not (Test-Path -LiteralPath (Join-Path $cDl 'charsel-tool'))) "Character Select tool: the RomFS there -> the tool makes its files in the mod folder (full part: no --exclude), its stderr warning is no failure, its folder is cleaned up [$($r.Lines -join ' | ')]"
            Remove-Item -LiteralPath $csDir -Recurse -Force
            $null = New-ToolZip $src2   # (the zip is deleted after an install)
            $r = Install-KitCharacterSelect $ck $cm '' 'ui'
            Check ($r.Ok -and (Get-Content -LiteralPath $made -Raw).EndsWith("--exclude $KitCharselToolExclude")) 'Character Select tool: part ui passes --exclude, the NPC rule byte for byte (its | ( ) ^ $ reach the tool as written)'
            # Row 280: a kept file that names a file of the release neither the part nor the game has (here the tool's
            # recipes.json lists Model\Gone_Skel.Skeleton, which it did not make) is left out, so the game's own is used,
            # coop-fallback.txt holds the module's line and the kit says it; the files the release has are listed.
            Remove-Item -LiteralPath $csDir -Recurse -Force -ErrorAction SilentlyContinue
            $pcDir = Join-Path $ck 'tools\puppet_pack'
            New-Item -ItemType Directory -Force -Path $pcDir | Out-Null
            Copy-Item -Path (Join-Path (Split-Path -Parent $release) 'puppet_pack\*.py') -Destination $pcDir
            $src5 = Join-Path $ck 'src-tool5'
            Copy-Item -LiteralPath (Join-Path $src2 'CS-t') -Destination (Join-Path $src5 'CS-t') -Recurse
            Write-File (Join-Path $src5 'CS-t\mods\OoT Character Select\romfs\Pack\Actor\Player_Adult.pack.zs') 'pack: Model/Gone_Skel.Skeleton.bfres'
            Write-File (Join-Path $src5 'CS-t\mods\OoT Character Select\romfs\Pack\Actor\Player_Child.pack.zs') 'pack: Model/Player_Child.Player_Child.bfres'
            Write-File (Join-Path $src5 'CS-t\build-from-your-game\recipes.json') '{"files": [{"path": "Model/Gone_Skel.Skeleton.bfres.zs"}, {"path": "Model/Made_By_Tool.bin"}]}'
            $null = New-ToolZip $src5
            $r = Install-KitCharacterSelect $ck $cm
            $note = Join-Path $csDir 'coop-fallback.txt'
            $listed = if (Test-Path -LiteralPath (Join-Path $csDir 'coop-release-files.txt')) { Get-Content -LiteralPath (Join-Path $csDir 'coop-release-files.txt') } else { @() }
            Check ($r.Ok -and -not (Test-Path -LiteralPath (Join-Path $csDir 'romfs\Pack\Actor\Player_Adult.pack.zs')) -and
                   (Test-Path -LiteralPath (Join-Path $csDir 'romfs\Pack\Actor\Player_Child.pack.zs')) -and (Test-Path -LiteralPath $note) -and
                   (Read-File $note) -match "^Character Select: the game's own Player_Adult used" -and ($r.Lines -join ' ') -match "the game's own Player_Adult used" -and
                   $listed -contains 'Model/Gone_Skel.Skeleton.bfres.zs' -and $listed -contains 'Pack/Actor/Player_Adult.pack.zs') "Character Select part check (row 280): a pack naming a released file neither the part nor the game has is left out, coop-fallback.txt + the kit line say so, the release's files listed [$($r.Lines -join ' | ')]"
            # The same part made again from that copy (derive: ui from full): the list comes along, the check runs again.
            $r = Install-KitCharacterSelect $ck $cm '' 'ui'
            Check ($r.Ok -and -not (Test-Path -LiteralPath (Join-Path $csDir 'romfs\Pack\Actor\Player_Adult.pack.zs')) -and (Test-Path -LiteralPath $note) -and
                   (Test-Path -LiteralPath (Join-Path $csDir 'coop-release-files.txt'))) "Character Select part check: a part derived from a checked copy keeps the list and is checked again [$($r.Lines -join ' | ')]"
            Remove-Item -LiteralPath $pcDir -Recurse -Force
            Remove-Item -LiteralPath $csDir -Recurse -Force -ErrorAction SilentlyContinue
            Remove-Item -Path (Join-Path $cm '_OoT Character Select.*') -Recurse -Force -ErrorAction SilentlyContinue
            # (the cases after this one use the plain tool release again, pinned to the zip made now)
            $null = New-ToolZip $src2
            # Arguments reach a program exactly as given (no shell between): '&', '|', '^', '%', spaces, quotes, a trailing backslash.
            $argsT = @('a b&c', 'x|y^z %PATH%', 'q"uote', 'tail\', 'two\\"', '', 'plain')
            $echoOut = Join-Path $ck 'argv-echo.txt'
            $echo = Invoke-KitToolLimited (Join-Path $ck 'hookshot\tools\python\python.exe') (@('-I', '-c', 'import sys; open(sys.argv[1], "w", encoding="utf-8", newline="").write("\n".join(sys.argv[2:]))', $echoOut) + $argsT) 30 60
            $gotT = if (Test-Path -LiteralPath $echoOut) { [System.IO.File]::ReadAllText($echoOut) } else { '' }
            Check ($echo.Code -eq 0 -and $gotT -ceq ($argsT -join "`n")) "Invoke-KitToolLimited: every argument reaches the program byte for byte [exit $($echo.Code): $gotT]"
            Remove-Item -LiteralPath $csDir -Recurse -Force -ErrorAction SilentlyContinue
            # An empty NPC rule would exclude nothing (NPC files in the ui part): refused, nothing installed.
            $zshaN = New-ToolZip $src2
            # (row 491: the zip is the pinned one, so the install reaches the NPC rule guard, not a download)
            Check ((Get-FileHash -LiteralPath $zipT -Algorithm SHA256).Hash.ToLowerInvariant() -eq $zshaN -and
                   (Read-File (Join-Path $ck 'hookshot\CHARACTER-SELECT.txt')) -match "zip_sha256=$zshaN") 'Character Select tool: the tool zip is the pinned one (empty NPC rule case)'
            $ruleKept = $KitCharselToolExclude; $KitCharselToolExclude = ''
            $r = Install-KitCharacterSelect $ck $cm '' 'ui'
            $KitCharselToolExclude = $ruleKept
            Check (-not $r.Ok -and "$($r.Why)" -match 'NPC rule' -and -not (Test-Path -LiteralPath $csDir)) "Character Select tool: an empty NPC rule -> part ui refused, nothing installed [$($r.Why)]"
            Remove-Item -LiteralPath $csDir -Recurse -Force -ErrorAction SilentlyContinue
            # (the tool folder is unpacked fresh at each install: the failing marker goes into the zip's tool folder via a second zip)
            $src3 = Join-Path $ck 'src-tool3'
            Copy-Item -LiteralPath (Join-Path $src2 'CS-t') -Destination (Join-Path $src3 'CS-t') -Recurse
            Write-File (Join-Path $src3 'CS-t\build-from-your-game\FAIL_TOOL') 'x'
            $zshaF = New-ToolZip $src3   # (also the hash of the last case below)
            $r = Install-KitCharacterSelect $ck $cm
            Check (-not $r.Ok -and ($r.Lines -join ' ') -match 'making its files from your game failed \(2287 files could not be made' -and ($r.Lines -join ' ') -match 'refused file by file' -and
                   -not (Test-Path -LiteralPath $csDir)) "Character Select tool: a failing tool (exit 1) -> not installed, its last line and the other-version sentence shown [$($r.Lines -join ' | ')]"
            # A tool that hangs (writes nothing, a worker of its own): stopped at the idle limit with its whole process tree,
            # not installed, the reason says it stopped answering.
            $src4 = Join-Path $ck 'src-tool4'
            Copy-Item -LiteralPath (Join-Path $src2 'CS-t') -Destination (Join-Path $src4 'CS-t') -Recurse
            Write-File (Join-Path $src4 'CS-t\build-from-your-game\HANG_TOOL') 'x'
            $null = New-ToolZip $src4
            $env:CS_HANG_PID_FILE = Join-Path $ck 'hang-child.pid'
            $idleKept = $KitCharselToolIdle; $KitCharselToolIdle = 4
            $t0 = Get-Date
            $r = Install-KitCharacterSelect $ck $cm
            $took = ((Get-Date) - $t0).TotalSeconds
            $KitCharselToolIdle = $idleKept
            $childPid = if (Test-Path -LiteralPath $env:CS_HANG_PID_FILE) { [int](Get-Content -LiteralPath $env:CS_HANG_PID_FILE -TotalCount 1) } else { 0 }
            $childGone = $childPid -gt 0 -and -not (Get-Process -Id $childPid -ErrorAction SilentlyContinue)
            if (-not $childGone -and $childPid -gt 0) { Stop-Process -Id $childPid -Force -ErrorAction SilentlyContinue }
            Remove-Item Env:\CS_HANG_PID_FILE -ErrorAction SilentlyContinue
            Check (-not $r.Ok -and ($r.Lines -join ' ') -match 'was stopped \(it wrote nothing for 4 s\): its tool stopped answering' -and $took -lt 120 -and $childGone -and
                   -not (Test-Path -LiteralPath $csDir)) "Character Select tool: a hanging tool -> stopped at the idle limit with its worker, not installed, the reason says so [$([int]$took) s, worker gone $childGone; $($r.Lines -join ' | ')]"
            Write-File (Join-Path $ck 'hookshot\CHARACTER-SELECT.txt') (($pinT -replace $zshaT, $zshaF) -replace 'tool_folder=CS-t/build', 'tool_folder=CS-t/../build')
            $r = Install-KitCharacterSelect $ck $cm
            Check (-not (Test-Path -LiteralPath $csDir)) 'Character Select tool: a tool_folder that leaves the zip makes the pin unusable (nothing installed)'
        } else { Write-Host 'skip Character Select tool cases (no real Python: TEST_PYTHON)' }
    } finally { $env:OOT_COOP_OFFLINE = $onlineWas }
    Remove-Item -LiteralPath $ck -Recurse -Force -ErrorAction SilentlyContinue
    # A randomizer seed built before the puppet pack was made again: its size table lacks the pack's entries and the
    # game aborts while it loads (lane1, 2026-11-14), so it is built again, or removed when it cannot be.
    $rg = Join-Path $hk 'rando-game'
    $rst = 'romfs\System\Resource\T.rsizetable.zs'
    Write-File (Join-Path $rg "mods\randomizer-AB\$rst") 'seed'
    Write-File (Join-Path $rg 'mods\randomizer-AB\coop-seed.txt') "AB`n"
    Write-File (Join-Path $rg 'mods\randomizer-AB\coop-rando.txt') "default`n"
    # (a seed put in by hand, older than the pack too: not the kit's to build again or remove; merge_tables.py merges it)
    Write-File (Join-Path $rg "mods\randomizer-hand\$rst") 'hand'
    Write-File (Join-Path $rg 'mods\randomizer-hand\coop-seed.txt') "hand`n"
    (Get-Item (Join-Path $rg "mods\randomizer-hand\$rst")).LastWriteTimeUtc = [datetime]::UtcNow.AddHours(-1)
    Write-File (Join-Path $rg "mods\_off\$rst") 'off'
    Write-File (Join-Path $rg "mods\contents\0400486024DEC000\coop-puppet\$rst") 'pack'
    (Get-Item (Join-Path $rg "mods\randomizer-AB\$rst")).LastWriteTimeUtc = [datetime]::UtcNow.AddHours(-1)
    Check ((@(Get-KitOtherSizeTables (Join-Path $rg 'mods')) | ForEach-Object { $_.Directory.Parent.Parent.Parent.Name }) -join ',' -eq 'coop-puppet') 'rando seeds: the other mods'' size tables are the pack''s (deep), not a seed''s or an off folder''s'
    Check ((@(Get-KitStaleRandoSeeds $rg) -join ',') -eq 'randomizer-AB') 'rando seeds: a seed older than the puppet pack is stale'
    $lines = @(Update-KitRandoSeeds $rg)
    # (row 474: never removed any more; kept as it is, marked, and the line says so and how to play it)
    Check ((Read-File (Join-Path $rg "mods\randomizer-AB\$rst")) -eq 'seed' -and $lines.Count -eq 1 -and
           $lines[0] -match 'seed randomizer-AB kept as it is \(it could not be built again here for the new puppet pack: no OOTRR here\)' -and
           $lines[0] -match 'type its seed AB with the same Settings' -and $lines[0] -notmatch 'removed|the game builds it' -and
           (Read-File (Join-Path $rg 'mods\randomizer-AB\coop-seed-kept.txt')) -eq '') "rando seeds: no OOTRR to build it again -> the seed is kept, marked, said once [$($lines -join ' | ')]"
    Check (@(Get-KitStaleRandoSeeds $rg).Count -eq 0) 'rando seeds: nothing stale after (an empty kept note: not stale this start)'
    Write-File (Join-Path $rg 'mods\randomizer-AB\coop-seed-tables.txt') 'tables of another PC'
    Check (@(Get-KitStaleRandoSeeds $rg).Count -eq 0) 'rando seeds: a kept note wins over a copied coop-seed-tables.txt'
    $kn = [System.IO.File]::ReadAllText((Join-Path $rg 'mods\randomizer-AB\coop-seed-kept.txt'))
    Check ((Read-File (Join-Path $rg 'mods\randomizer-AB\coop-seed-kept.txt')) -eq $kn) 'rando seeds: a filled kept note is not written again by a merge'
    Write-File (Join-Path $rg "mods\contents\0400486024DEC000\coop-puppet\$rst") 'pack made again'
    Check (Test-Path -LiteralPath (Join-Path $rg "mods\randomizer-hand\$rst")) 'rando seeds: a hand-put seed older than the pack stays'
    Remove-Item -LiteralPath (Join-Path $rg 'mods\randomizer-hand') -Recurse -Force
    Remove-Item -LiteralPath (Join-Path $rg 'mods\randomizer-AB') -Recurse -Force
    # Built again with OOTRR (a fake: writes the seed as `ootrr build` does): the game's own files OOTRR does not
    # write stay in the seed, so the players still find spoiler.txt and settings.txt (player report 0.11.3).
    Write-File (Join-Path $rg "mods\randomizer-AB\$rst") 'seed'
    Write-File (Join-Path $rg 'mods\randomizer-AB\coop-seed.txt') "AB`n"
    Write-File (Join-Path $rg 'mods\randomizer-AB\coop-rando.txt') "default`n"
    Write-File (Join-Path $rg 'mods\randomizer-AB\spoiler.txt') 'chests'
    Write-File (Join-Path $rg 'mods\randomizer-AB\settings.txt') "OOTRR1-XZLA`n"
    Write-File (Join-Path $rg 'mods\oot-remake-randomizer\randomizer-AB.ootrr') '{}'
    Write-File (Join-Path $rg 'romfs\System\x.bin') 'x'
    (Get-Item (Join-Path $rg "mods\randomizer-AB\$rst")).LastWriteTimeUtc = [datetime]::UtcNow.AddHours(-1)
    $fake = Join-Path $hk 'fake-ootrr.ps1'
    Write-File $fake @'
# generate <settings> <word> <seed file> --spoiler <spoiler>: a seed file whose "settings" is the one asked (or
# FAKE_GEN_SETTINGS), and the spoiler FAKE_GEN_SPOILER (else 'chests'); FAKE_GEN_FAIL=1: exit 1, nothing written
if ($args[0] -eq 'generate') {
    Add-Content -LiteralPath $env:FAKE_GEN_ARGS -Value ($args -join '|')
    if ($env:FAKE_GEN_FAIL -eq '1') { exit 1 }
    $set = if ($env:FAKE_GEN_SETTINGS) { $env:FAKE_GEN_SETTINGS } else { $args[1] }
    [System.IO.File]::WriteAllText($args[3], "{`"format`": `"ootrr-seed`", `"settings`": `"$set`", `"placements`": {}}")
    [System.IO.File]::WriteAllText($args[5], $(if ($env:FAKE_GEN_SPOILER) { $env:FAKE_GEN_SPOILER } else { 'chests' }))
    exit 0
}
# build <seed file> <romfs> <load dir> <name> --host hookshot (FAKE_BUILD_ARGS: written down there)
if ($env:FAKE_BUILD_ARGS) { Add-Content -LiteralPath $env:FAKE_BUILD_ARGS -Value ($args -join '|') }
$out = Join-Path $args[3] $args[4]
New-Item -ItemType Directory -Force -Path (Join-Path $out 'romfs\System\Resource') | Out-Null
Set-Content -LiteralPath (Join-Path $out 'romfs\System\Resource\T.rsizetable.zs') -Value 'new'
Set-Content -LiteralPath (Join-Path $out 'coop-seed.txt') -Value 'AB'
exit 0
'@
    $lines = @(Update-KitRandoSeeds $rg $fake)
    $ab = Join-Path $rg 'mods\randomizer-AB'
    Check ($lines.Count -eq 1 -and $lines[0] -match 'built again' -and
           (Get-Content -Raw -LiteralPath (Join-Path $ab $rst)).Trim() -eq 'new') "rando seeds: built again with OOTRR [$($lines -join ' | ')]"
    Check ((Get-Content -Raw -LiteralPath (Join-Path $ab 'spoiler.txt')) -eq 'chests' -and
           (Get-Content -Raw -LiteralPath (Join-Path $ab 'settings.txt')).Trim() -eq 'OOTRR1-XZLA' -and
           (Get-Content -Raw -LiteralPath (Join-Path $ab 'coop-rando.txt')).Trim() -eq 'default') 'rando seeds: built again, spoiler.txt, settings.txt and the preset kept'
    # Longshot 4 (design-v4-kit-mods P3): the seeds in the profile's mods beside the pack (mods\coop-puppet), built again in
    # their own folder with the given OOTRR, from the profile's game file (a v4 build leaves no romfs; OOTRR reads the .nup)
    $v4h = Join-Path $hk 'v4-home'; $v4m = Join-Path $v4h 'profile\mods'; $v4nup = Join-Path $hk 'v4 game.nup'
    Write-File $v4nup 'nup'
    Write-File (Join-Path $v4m "coop-puppet\$rst") 'pack'
    Write-File (Join-Path $v4m "randomizer-AB\$rst") 'seed'
    Write-File (Join-Path $v4m 'randomizer-AB\coop-seed.txt') "AB`n"
    Write-File (Join-Path $v4m 'randomizer-AB\coop-rando.txt') "default`n"
    Write-File (Join-Path $v4m 'oot-remake-randomizer\randomizer-AB.ootrr') '{}'
    (Get-Item (Join-Path $v4m "randomizer-AB\$rst")).LastWriteTimeUtc = [datetime]::UtcNow.AddHours(-1)
    Check ((@(Get-KitStaleRandoSeeds $v4h $v4m) -join ',') -eq 'randomizer-AB') 'rando seeds v4: a seed older than the pack in profile\mods is stale'
    $env:FAKE_BUILD_ARGS = Join-Path $hk 'v4-build-args.txt'
    try { $lines = @(Update-KitRandoSeeds $v4h $fake $v4m $v4nup) } finally { $env:FAKE_BUILD_ARGS = '' }
    $ba = @((Get-Content -LiteralPath (Join-Path $hk 'v4-build-args.txt') -TotalCount 1) -split '\|')
    Check ($lines.Count -eq 1 -and $lines[0] -match 'built again' -and (Get-Content -Raw -LiteralPath (Join-Path $v4m "randomizer-AB\$rst")).Trim() -eq 'new' -and
           $ba[2] -eq $v4nup -and $ba[3] -eq (Join-Path $v4m 'oot-remake-randomizer\_seed-build') -and $ba[4] -eq 'randomizer-AB') "rando seeds v4: built again in profile\mods from the .nup [$($ba -join ' ')] [$($lines -join ' | ')]"
    Check ($ba.Count -eq 7) 'rando seeds v4: no extra enemy files beside OOTRR -> the build arguments as before'
    # The extra enemy files beside the OOTRR that builds go into the build; other ones than before: the seeds go
    # (-Enemies: the same world made again), a kept one stays as it is, one with no seed file here is kept and said.
    Write-File (Join-Path $hk 'extra-behaviors\001-gohma.json') '{}'
    Write-File (Join-Path $v4m 'randomizer-AB\coop-seed-tables.txt') 'other tables'
    $env:FAKE_BUILD_ARGS = Join-Path $hk 'v4-build-args2.txt'
    try { $lines = @(Update-KitRandoSeeds $v4h $fake $v4m $v4nup) } finally { $env:FAKE_BUILD_ARGS = ''; Remove-Item -LiteralPath (Join-Path $hk 'extra-behaviors') -Recurse -Force }
    $ba = @((Get-Content -LiteralPath (Join-Path $hk 'v4-build-args2.txt') -TotalCount 1) -split '\|')
    Check ($lines.Count -eq 1 -and $ba.Count -eq 9 -and $ba[7] -eq '--extra-behaviors' -and $ba[8] -eq (Join-Path $hk 'extra-behaviors')) "rando seeds v4: the extra enemy files go into the build [$($ba -join ' ')]"
    $xm = Join-Path $hk 'extra-mods'
    foreach ($s in 'randomizer-GO', 'randomizer-KE', 'randomizer-NF') { Write-File (Join-Path $xm "$s\coop-seed.txt") 'W'; Write-File (Join-Path $xm "$s\coop-rando.txt") 'default' }
    foreach ($s in 'randomizer-GO', 'randomizer-KE') { Write-File (Join-Path $xm "oot-remake-randomizer\$s.ootrr") '{}' }
    Write-File (Join-Path $xm 'randomizer-KE\coop-seed-kept.txt') 'note'
    $lines = @(Remove-KitRandoSeeds 'unused' 'v1' 'v1' $xm $null -Enemies)
    Check ($lines.Count -eq 2 -and ($lines -join ' ') -match 'randomizer-GO removed for the new extra enemy files: .*the same world' -and ($lines -join ' ') -match 'randomizer-NF kept' -and
           -not (Test-Path -LiteralPath (Join-Path $xm 'randomizer-GO')) -and (Get-Content -Raw -LiteralPath (Join-Path $xm 'randomizer-KE\coop-seed-kept.txt')).Trim() -eq 'note' -and
           (Test-Path -LiteralPath (Join-Path $xm 'randomizer-NF\coop-seed-kept.txt'))) "rando seeds: new extra enemy files [$($lines -join ' | ')]"
    # Row 474: a host's tab seed copied by hand (coop-rando.txt, settings.txt, spoiler.txt; no seed file in this PC's
    # control folder), older than the pack. Made again from its settings string + word only when proven the same world.
    $cpName = 'randomizer-N8B-full_open-e0f7'
    $cp = Join-Path $rg "mods\$cpName"
    $cpCtl = Join-Path $rg 'mods\oot-remake-randomizer'
    $env:FAKE_GEN_ARGS = Join-Path $hk 'fake-gen-args.txt'
    $putCopy = {
        param([bool]$Settings = $true, [bool]$Spoiler = $true)
        if (Test-Path -LiteralPath $cp) { Remove-Item -LiteralPath $cp -Recurse -Force }
        Remove-Item -LiteralPath (Join-Path $cpCtl "$cpName.ootrr"), (Join-Path $cpCtl "$cpName.spoiler.txt"), $env:FAKE_GEN_ARGS -Force -ErrorAction SilentlyContinue
        Write-File (Join-Path $cp $rst) 'seed'
        Write-File (Join-Path $cp 'coop-seed.txt') "N8BDPA24`n"
        Write-File (Join-Path $cp 'coop-rando.txt') "full_open`n"
        Write-File (Join-Path $cp 'coop-seed-tables.txt') "tables of the host's PC`n"
        if ($Spoiler) { Write-File (Join-Path $cp 'spoiler.txt') 'chests' }
        if ($Settings) { Write-File (Join-Path $cp 'settings.txt') "OOTRR1-FULLOPEN`n" }
        (Get-Item (Join-Path $cp $rst)).LastWriteTimeUtc = [datetime]::UtcNow.AddHours(-1)
    }
    $copyState = { (@(Get-ChildItem -LiteralPath $cp -Recurse -File | Sort-Object FullName | ForEach-Object { "$($_.FullName.Substring($cp.Length))=$((Get-FileHash -LiteralPath $_.FullName).Hash)" }) -join ';') }
    $keptCase = {
        param([string]$What, [string]$Why, [hashtable]$Env, [bool]$Settings = $true, [bool]$Spoiler = $true)
        & $putCopy $Settings $Spoiler
        $before = & $copyState
        foreach ($k in $Env.Keys) { Set-Item "Env:\$k" $Env[$k] }
        try { $l = @(Update-KitRandoSeeds $rg $fake) } finally { foreach ($k in $Env.Keys) { Remove-Item "Env:\$k" -ErrorAction SilentlyContinue } }
        $after = (& $copyState) -replace ';\\coop-seed-kept\.txt=[0-9A-F]+', ''
        Check ($after -eq $before -and (Read-File (Join-Path $cp 'coop-seed-kept.txt')) -eq '' -and $l.Count -eq 1 -and
               $l[0] -match "seed $cpName kept as it is \(it could not be built again here for the new puppet pack: $Why\)" -and
               $l[0] -match 'type its seed N8BDPA24 with the same Settings' -and $l[0] -notmatch 'removed' -and
               -not (Test-Path -LiteralPath (Join-Path $cpCtl "$cpName.ootrr"))) "rando seeds (row 474): $What -> kept byte-identical, marked, no seed file left [$($l -join ' | ')]"
    }
    & $putCopy
    $lines = @(Update-KitRandoSeeds $rg $fake)
    Check ($lines.Count -eq 1 -and $lines[0] -match "seed $cpName built again" -and (Read-File (Join-Path $cp $rst)).Trim() -eq 'new' -and
           (Read-File $env:FAKE_GEN_ARGS).Trim() -eq "generate|OOTRR1-FULLOPEN|N8BDPA24|$(Join-Path $cpCtl "_seed-build\$cpName.ootrr")|--spoiler|$(Join-Path $cpCtl "_seed-build\$cpName.spoiler.txt")") "rando seeds (row 474): a copied seed without its seed file is made from settings.txt + word, proven, built [$($lines -join ' | ')]"
    Check ((Test-Path -LiteralPath (Join-Path $cpCtl "$cpName.ootrr")) -and (Read-File (Join-Path $cpCtl "$cpName.spoiler.txt")) -eq 'chests' -and
           (Read-File (Join-Path $cp 'spoiler.txt')) -eq 'chests' -and (Read-File (Join-Path $cp 'settings.txt')) -eq "OOTRR1-FULLOPEN`n" -and
           (Read-File (Join-Path $cp 'coop-rando.txt')).Trim() -eq 'full_open' -and -not (Test-Path -LiteralPath (Join-Path $cp 'coop-seed-kept.txt')) -and
           (Read-File (Join-Path $cp 'coop-seed-tables.txt')) -eq (Get-KitSeedTablesText (Join-Path $rg 'mods')) -and
           -not (Test-Path -LiteralPath (Join-Path $cpCtl '_seed-old')) -and @(Get-KitStaleRandoSeeds $rg).Count -eq 0) 'rando seeds (row 474): built: seed file + spoiler in the control folder, spoiler/settings from that generate, the preset kept, no kept note, not stale'
    & $keptCase 'the generate gives another spoiler log' 'not the same seed here' @{ FAKE_GEN_SPOILER = 'other chests' }
    & $keptCase 'the generate gives another settings string' 'not the same seed here' @{ FAKE_GEN_SETTINGS = 'OOTRR1-OTHER' }
    & $keptCase 'the generate fails' 'OOTRR could not make it' @{ FAKE_GEN_FAIL = '1' }
    & $keptCase 'no settings.txt' 'no settings string in it' @{} $false $true
    & $keptCase 'no spoiler.txt' 'no spoiler log in it' @{} $true $false
    Check (-not (Test-Path -LiteralPath $env:FAKE_GEN_ARGS)) 'rando seeds (row 474): no settings string / no spoiler -> no generate by name'
    # case C: the old folder held open (cannot be moved aside) -> the old folder stays as it was, kept
    & $putCopy
    $before = & $copyState
    $held = [System.IO.File]::Open((Join-Path $cp 'spoiler.txt'), 'Open', 'Read', 'Read')
    try { $lines = @(Update-KitRandoSeeds $rg $fake) } finally { $held.Close() }
    $after = (& $copyState) -replace ';\\coop-seed-kept\.txt=[0-9A-F]+', ''
    Check ($after -eq $before -and $lines.Count -eq 1 -and $lines[0] -match 'kept as it is \(it could not be built again here for the new puppet pack: it could not be put in place\)' -and
           -not (Test-Path -LiteralPath (Join-Path $cpCtl '_seed-old'))) "rando seeds (row 474): a move that fails keeps the old folder whole [$($lines -join ' | ')]"
    Remove-Item -LiteralPath $cp -Recurse -Force
    Remove-Item Env:\FAKE_GEN_ARGS -ErrorAction SilentlyContinue
    $env:OOT_COOP_OFFLINE = $offlineWas
    Check ((Test-KitPuppetPackStale (Join-Path $hk 'none\coop_puppet.json') (Join-Path $hk 'no-tool')) -and
        -not (Test-KitPuppetPackStale $pack (Join-Path $hk 'no-tool'))) 'pack stale: a missing pack yes, a current one no'
    # the game somewhere else (hs.py, -Out): game-folder.txt, and a builder's bin\ layout
    $other = Join-Path $hk 'elsewhere'
    Write-File (Join-Path $hk 'hookshot\game-folder.txt') "$other`n"
    Write-File (Join-Path $other 'bin\longshot.exe') 'exe'
    Check ((Get-KitHookshotExe $other) -eq (Join-Path $other 'bin\longshot.exe')) 'hookshot exe: bin\ first'
    # kit-copy (a 0.10.1 player: a Windows copy of a built kit said "the co-op game of another kit is running"):
    # a copied or moved kit uses its OWN hookshot\game, never the other kit's, whatever game-folder.txt says
    $cp = "$hk - Copy"
    try {
        Copy-Item -LiteralPath $hk -Destination $cp -Recurse
        Write-File (Join-Path $hk 'hookshot\game-folder.txt') "$g`n"            # 0.10.1: the full path to its own game
        Write-File (Join-Path $cp 'hookshot\game-folder.txt') "$g`n"            # ... and the copy keeps that path
        $cg = Join-Path $cp 'hookshot\game'
        Check ((Get-KitHookshotGame $hk) -eq $g) 'kit-copy: a 0.10.1 kit naming its own game by full path keeps it'
        Write-File (Join-Path $cp 'hookshot\game-folder.txt') "hookshot\game`n"
        Check ((Get-KitHookshotGame $cp) -eq $cg) 'kit-copy: a relative game-folder.txt is the kit''s own folder'
        Remove-Item -LiteralPath $cg -Recurse -Force
        Write-File (Join-Path $cp 'hookshot\game-folder.txt') "$g`n"
        Remove-Item -LiteralPath (Join-Path $cp 'hookshot\game-folder.txt')
        Write-File (Join-Path $cp 'hookshot\game-folder.txt') "$(Join-Path $hk 'gone\hookshot\game')`n"
        Write-File (Join-Path $cp 'hookshot\game-folder.txt') "$other`n"
        Check ((Get-KitHookshotGame $cp) -eq $other) 'kit-copy: -Out (a game elsewhere, not a kit''s hookshot\game) is still followed'
        # the copy of a built game: same stamp -> found, another stamp or no game -> not, never itself
        # Row 505: a remembered kit on a drive that is gone now (kits.txt "E:\..."; Join-Path threw "Cannot find drive" and
        # stopped the build) is skipped, and the other kits are still looked at.
        $noDrive = [char[]](68..90) | Where-Object { -not (Get-PSDrive -Name "$_" -PSProvider FileSystem -ErrorAction SilentlyContinue) } | Select-Object -First 1
        if ($noDrive) {
            $gone = "$($noDrive):\Squadala-old"
            $r = $null; $threw = ''
            $threw = ''
            # an -Out game on a gone drive: the kit's own folder is used, the start says 'moved' and names the drive's folder
            $keepNamed = Read-File (Join-Path $cp 'hookshot\game-folder.txt')
            Write-File (Join-Path $cp 'hookshot\game-folder.txt') "$gone\my game`n"
            $threw = ''
            try { $gg = Get-KitHookshotGame $cp; ;  } catch { $threw = $_.Exception.Message }
            $threw = ''
            try { $ex = @(Get-KitLogGameExes $cp @()) } catch { $threw = $_.Exception.Message }
            Check (-not $threw) "row 505: collect-logs' game list with an -Out game on a gone drive: no throw [$threw]"
            Write-File (Join-Path $cp 'hookshot\game-folder.txt') $keepNamed
        }
    } finally {
        Remove-Item -LiteralPath $cp -Recurse -Force -ErrorAction SilentlyContinue
        Write-File (Join-Path $hk 'hookshot\game-folder.txt') "$other`n"
    }
    # collect-logs: a kit-built game (bin\longshot.exe beside image.bin) writes its log in the folder above bin\
    Check (@(Get-KitHookshotLogDirs (Join-Path $other 'bin\longshot.exe')).Count -eq 1) 'hookshot log dirs: bin\ alone without image.bin beside it'
    Write-File (Join-Path $other 'image.bin') 'img'
    $dirs = @(Get-KitHookshotLogDirs (Join-Path $other 'bin\longshot.exe'))
    Check ($dirs.Count -eq 2 -and $dirs[0] -eq $other -and $dirs[1] -eq (Join-Path $other 'bin')) 'hookshot log dirs: the game folder first, then bin\'
    Remove-Item -LiteralPath (Join-Path $other 'image.bin')
    Check (@(Get-KitHookshotLogDirs '').Count -eq 0) 'hookshot log dirs: no exe, none'
    # Longshot rc.4 writes its log into logs\ of the game folder, rc.3 (0.11.1's games) beside the exe: both found
    $lf = Join-Path ([System.IO.Path]::GetTempPath()) "coop-logfiles-$PID"
    try {
        New-Item -ItemType Directory -Force (Join-Path $lf 'logs') | Out-Null
        Check (@(Get-KitHookshotLogFiles $lf).Count -eq 0) 'hookshot log files: none yet'
        Write-File (Join-Path $lf 'logs\longshot_log.txt') 'rc4'
        $got = @(Get-KitHookshotLogFiles $lf)
        Check ($got.Count -eq 1 -and $got[0].Sub -eq 'logs' -and $got[0].File.Name -eq 'longshot_log.txt') 'hookshot log files: rc.4 logs\longshot_log.txt'
        Write-File (Join-Path $lf 'longshot_log.txt') 'rc3'
        Write-File (Join-Path $lf 'hookshot_log.txt') 'old'
        Write-File (Join-Path $lf 'logs\other.txt') 'x'
        $got = @(Get-KitHookshotLogFiles $lf)
        Check ($got.Count -eq 3 -and @($got | Where-Object { $_.Sub -eq '' }).Count -eq 2) 'hookshot log files: rc.3 beside the exe too, other files left out'
        Check (@(Get-KitHookshotLogFiles '').Count -eq 0) 'hookshot log files: no folder, none'
        # A game's crash records for collect-logs (player report fabosteo 12-01: 'the game crashed last time
        # (crash-<UTC>.txt)', and that record was not in the zip)
        Check (@(Get-KitGameCrashFiles $lf).Count -eq 0) 'crash files: none yet'
        Write-File (Join-Path $lf 'bug-reports\pending\crash-20261201T154110Z.txt') 'crash'
        Write-File (Join-Path $lf 'bug-reports\pending\unclean-20261201T154110Z.txt') 'unclean'
        Write-File (Join-Path $lf 'bug-reports\pending\report-20261201T154110Z.txt') 'report'
        Write-File (Join-Path $lf 'bug-reports\pending\sending-x.json') 'not a record'
        Write-File (Join-Path $lf 'bug-reports\coop-stuck\stuck-20261201T154110Z.txt') 'stuck'
        Write-File (Join-Path $lf 'cache\longshot_driver_faults.txt') 'faults'
        Write-File (Join-Path $lf 'cache\longshot_programs.bin') 'cache'
        Write-File (Join-Path $lf 'bug-reports\local-only\1.dmp') 'dump1'
        Write-File (Join-Path $lf 'bug-reports\local-only\1.outcome.txt') 'outcome1'
        $got = @(Get-KitGameCrashFiles $lf)
        $names = @($got | ForEach-Object { "$($_.Sub)\$($_.File.Name)" } | Sort-Object)
        Check ($got.Count -eq 5 -and ($names -join ',') -eq 'bug-reports\coop-stuck\stuck-20261201T154110Z.txt,bug-reports\pending\crash-20261201T154110Z.txt,bug-reports\pending\report-20261201T154110Z.txt,bug-reports\pending\unclean-20261201T154110Z.txt,cache\longshot_driver_faults.txt' -and @($got | Where-Object Binary).Count -eq 0) "crash files: records, report, stuck record, driver faults; no dump without -WithDumps, other files left out [$($names -join ', ')]"
        Start-Sleep -Milliseconds 20
        Write-File (Join-Path $lf 'bug-reports\local-only\2.dmp') 'dump2'
        Start-Sleep -Milliseconds 20
        Write-File (Join-Path $lf 'bug-reports\local-only\3.dmp') 'dump3'
        $dumps = @(Get-KitGameCrashFiles $lf -WithDumps | Where-Object { $_.Sub -eq 'bug-reports\local-only' })
        $dn = @($dumps | ForEach-Object { $_.File.Name })
        Check ($dn.Count -eq 2 -and $dn -contains '3.dmp' -and $dn -contains '2.dmp' -and @($dumps | Where-Object Binary).Count -eq 2) "crash files -WithDumps: the newest 2 dumps, binary [$($dn -join ', ')]"
        (Get-Item -LiteralPath (Join-Path $lf 'bug-reports\local-only\1.dmp')).LastWriteTime = (Get-Date).AddMinutes(1)
        $dn = @(Get-KitGameCrashFiles $lf -WithDumps | Where-Object { $_.Sub -eq 'bug-reports\local-only' } | ForEach-Object { $_.File.Name })
        Check ($dn -contains '1.dmp' -and $dn -contains '1.outcome.txt' -and $dn.Count -eq 3) "crash files -WithDumps: a dump's .outcome.txt with it [$($dn -join ', ')]"
        Check (@(Get-KitGameCrashFiles '').Count -eq 0 -and @(Get-KitGameCrashFiles (Join-Path $lf 'gone')).Count -eq 0) 'crash files: no folder, none'
        $cl = [System.IO.File]::ReadAllText((Join-Path $kitSrc 'scripts\collect-logs.ps1'))
        Check (([regex]::Matches($cl, 'Get-GameCrashPicks \$')).Count -eq 4) 'collect-logs: crash files from the game, each Nucleus instance, each local-players\playerN and each v4 game folder'
    } finally {
        Remove-Item -LiteralPath $lf -Recurse -Force -ErrorAction SilentlyContinue
    }
    # The start window's lines (player report 266): start.ps1 begins a fresh start-log.txt (the one before kept as .1),
    # play.ps1 / update.ps1 append to the file OOT_COOP_START_LOG names; one writer at a time (Suspend/Resume).
    $sl = Join-Path ([System.IO.Path]::GetTempPath()) "coop-startlog-$PID"
    $envBefore = $env:OOT_COOP_START_LOG
    try {
        $env:OOT_COOP_START_LOG = ''
        Check (-not (Start-KitStartLog $sl)) 'start log: no start named one -> none (play.ps1 from another .bat)'
        Write-File (Join-Path $sl 'hookshot\logs\start-log.txt') "LAST START`n"
        Write-File (Join-Path $sl 'hookshot\logs\start-log.1.txt') "START BEFORE`n"
        Check (Start-KitStartLog $sl -Fresh) 'start log: start.ps1 begins one'
        Write-Host 'START-LOG LINE ONE'
        Check ((Get-KitStartLogPath $sl) -eq $env:OOT_COOP_START_LOG) 'start log: named for the scripts it starts'
        Check (Suspend-KitStartLog) 'start log: stopped for a child (it was on)'
        Check (-not (Suspend-KitStartLog)) 'start log: a second stop: it was off'
        Resume-KitStartLog $true
        Write-Host 'START-LOG LINE TWO'
        [void](Suspend-KitStartLog)
        $text = [System.IO.File]::ReadAllText((Get-KitStartLogPath $sl))
        Check ($text -match 'START-LOG LINE ONE' -and $text -match 'START-LOG LINE TWO' -and $text -notmatch 'LAST START') "start log: this start's lines, appended after a child [$($text.Length) chars]"
        Check ([System.IO.File]::ReadAllText((Join-Path $sl 'hookshot\logs\start-log.1.txt')) -eq "LAST START`n") 'start log: the start before kept as start-log.1.txt'
        Check ([bool](Select-String -LiteralPath (Join-Path $kitSrc 'scripts\collect-logs.ps1') -SimpleMatch "hookshot\logs\`$startLog")) 'collect-logs: zips the start logs'
        # Row 508: a local co-op start stays in the zip after two later plain starts (.1 kept as .2, collect-logs takes .2).
        Check ([System.IO.File]::ReadAllText((Join-Path $sl 'hookshot\logs\start-log.2.txt')) -eq "START BEFORE`n") 'row 508: start log: the one before that kept as start-log.2.txt'
        $cl508 = [System.IO.File]::ReadAllText((Join-Path $kitSrc 'scripts\collect-logs.ps1'))
        Check ($cl508.Contains("'start-log.2.txt'")) 'row 508: collect-logs zips start-log.2.txt'
        Check ($cl508.Contains("'start-result.txt', 'instances.txt'") -and $cl508.Contains("'hookshot\local-players.txt'")) 'row 508: collect-logs zips local-players\start-result.txt, instances.txt and hookshot\local-players.txt'
        Check ($cl508 -match 'Get-Process lichii, coop_server, longshot') 'row 508: collect-logs notes a running (maybe hidden) longshot'
        Check ($cl508.Contains("Id = 1123, 1124") -and $cl508.Contains("Id = 1000, 1001, 1002") -and $cl508 -match '-MaxEvents \$Max' -and $cl508 -match 'Protect-LogText \$text \$mask') 'row 508: collect-logs notes Defender blocks and the game''s Application crashes, bounded and masked'
        Check ($cl508.Contains("Join-Path `$root 'debug-log.txt'") -and $cl508.Contains("'nucleus\debug-log.txt'") -and $cl508.Contains("'C:\NucleusApp'")) 'row 508 F8: collect-logs zips Nucleus''s own debug-log.txt (from the instances'' root or its usual folders)'
        # (review of fix-508-nucleus: the handler's Context.Log lines are in Nucleus's app.log, not debug-log.txt: zipped bounded)
        Check ($cl508.Contains('Get-KitNucleusAppLog $nucDirs') -and $cl508.Contains("'nucleus\app.log'") -and $cl508 -match 'Protect-LogText \$nucApp\.Text \$mask' -and $cl508.Contains('Get-KitNucleusErrorFiles $nucDirs')) 'row 508: collect-logs zips Nucleus''s app.log (masked) and its error files'
        $na = Join-Path ([System.IO.Path]::GetTempPath()) "coop-nucleus-applog-$PID"
        try {
            $naRoot = Join-Path $na 'NucleusApp'; $naDir = Join-Path $naRoot 'content'
            New-Item -ItemType Directory -Force -Path $naDir | Out-Null
            $naLines = @('first line') + @(1..400 | ForEach-Object { "filler $_" }) + @('OoT Co-op: player 1: Game.Play reached (x): C:\i1') + @(1..400 | ForEach-Object { "more $_" }) + @('ERROR - Access is denied | Stacktrace: at StartGameUtil.SymlinkGame') + @(1..50 | ForEach-Object { "tail $_" })
            [System.IO.File]::WriteAllText((Join-Path $naDir 'app.log'), (($naLines -join "`r`n") + "`r`n"))
            Set-Content -LiteralPath (Join-Path $naDir '07122026_101112.log') -Value 'x'
            Set-Content -LiteralPath (Join-Path $naDir 'other.log') -Value 'x'
            $nd = @(Get-KitNucleusLogDirs @($naRoot, (Join-Path $na 'missing')))
            Check ($nd -contains $naDir -and -not ($nd -match 'missing')) "Nucleus logs: <root>\content found, a missing root left out ($($nd -join ', '))"
            $a = Get-KitNucleusAppLog @($naDir) 6KB 20
            $at = if ($a) { $a.Text } else { '' }
            Check ($at -match 'Game\.Play reached' -and $at -match 'ERROR - Access is denied' -and $at -match 'tail 50' -and $at -notmatch 'tail 30\b' -and $at -notmatch 'first line' -and $at -match '\.\.\.' -and $at -match 'of its last 6144 bytes') "Nucleus app.log: our lines + errors + the last lines, from its end only ($($at.Length) chars)"
            $a = Get-KitNucleusAppLog @($naDir) 2MB 1000
            Check ($a.Text -match 'first line' -and $a.Text -notmatch 'of its last') 'Nucleus app.log: a small log whole'
            Check ($null -eq (Get-KitNucleusAppLog @((Join-Path $na 'missing'))) -and $null -eq (Get-KitNucleusAppLog @())) 'Nucleus app.log: none: $null, no throw'
            $ef = @(Get-KitNucleusErrorFiles @($naDir))
            Check ($ef.Count -eq 1 -and $ef[0].Name -eq '07122026_101112.log') "Nucleus error files: only DDMMYYYY_HHMMSS.log ($(@($ef | ForEach-Object Name) -join ', '))"
        } finally { Remove-Item -LiteralPath $na -Recurse -Force -ErrorAction SilentlyContinue }
        Check ($cl508.Contains('AppCompatFlags\Layers') -and $cl508 -match 'compatibility \(\$hive\): \$\(Protect-LogText') 'row 508 F8: collect-logs notes a compatibility mark (run as administrator) on longshot or Nucleus, masked'
    } finally {
        [void](Suspend-KitStartLog)
        $env:OOT_COOP_START_LOG = $envBefore
        Remove-Item -LiteralPath $sl -Recurse -Force -ErrorAction SilentlyContinue
    }
    # collect-logs finds the game more ways than the start (player report: no longshot_log.txt in the zip)
    $lk = Join-Path ([System.IO.Path]::GetTempPath()) "coop-logexes-$PID"
    try {
        $otherGame = Join-Path $lk 'other-kit\hookshot\game'
        $runGame = Join-Path $lk 'elsewhere'
        Write-File (Join-Path $lk 'kit\hookshot\game\longshot.exe') 'exe'
        Write-File (Join-Path $otherGame 'longshot.exe') 'exe'
        Write-File (Join-Path $runGame 'longshot.exe') 'exe'
        Write-File (Join-Path $lk 'kit\hookshot\game-folder.txt') "$otherGame`n"
        $kitExe = Join-Path $lk 'kit\hookshot\game\longshot.exe'
        $e = @(Get-KitLogGameExes (Join-Path $lk 'kit') @((Join-Path $runGame 'longshot.exe'), $kitExe, (Join-Path $lk 'gone\longshot.exe')))
        Check ($e.Count -eq 3 -and $e[0] -eq $kitExe -and $e[1] -eq (Join-Path $otherGame 'longshot.exe') -and $e[2] -eq (Join-Path $runGame 'longshot.exe')) "log game exes: the kit's own game, then the one game-folder.txt names, then a running one; each once, none missing [$($e -join ', ')]"
        Remove-Item -LiteralPath (Join-Path $lk 'kit\hookshot\game-folder.txt')
        Check (@(Get-KitLogGameExes (Join-Path $lk 'kit') @()).Count -eq 1) 'log game exes: no game-folder.txt, nothing running -> the kit''s own game'
    } finally { Remove-Item -LiteralPath $lk -Recurse -Force -ErrorAction SilentlyContinue }
    # the puppet pack's game file gone (player report: names but no Links, the only hint in longshot_log.txt)
    # pack-retry: the .nup moved (Downloads, Desktop, beside the kit): the start finds it before it asks.
    $nf = Join-Path $hk 'nup-find'
    $isGame = { param($p) [System.IO.File]::ReadAllText($p) -like 'GAME*' }
    Write-File (Join-Path $nf 'Downloads\sub\OoT.nup') 'GAME'
    Write-File (Join-Path $nf 'Downloads\manual.nup') 'NOT'
    Write-File (Join-Path $nf 'Desktop\deep\er\far\Other.nup') 'GAME'
    $places = @((Join-Path $nf 'gone'), (Join-Path $nf 'Downloads'), (Join-Path $nf 'Desktop'))
    Check ((Find-KitGameNup (Join-Path $nf 'gone\OoT.nup') $hk $isGame $places) -eq (Join-Path $nf 'Downloads\sub\OoT.nup')) 'nup find: moved into a Downloads subfolder: found; not the game file and too deep left out'
    Write-File (Join-Path $nf 'Desktop\Renamed.nup') 'GAME-2'   # (another size: another file; the same size counts once, 0.14.1)
    Check ((Find-KitGameNup (Join-Path $nf 'gone\OoT.nup') $hk $isGame $places) -eq (Join-Path $nf 'Downloads\sub\OoT.nup')) 'nup find: two game files: the one with the remembered name'
    Check ((Find-KitGameNup '' $hk $isGame $places) -eq '') 'nup find: two game files and no name to go by: none (asked)'
    Remove-Item -LiteralPath (Join-Path $nf 'Downloads\sub\OoT.nup')
    Check ((Find-KitGameNup '' $hk $isGame $places) -eq (Join-Path $nf 'Desktop\Renamed.nup')) 'nup find: one game file, renamed: found'
    Check ((Find-KitGameNup '' $hk { param($p) throw 'tool error' } $places) -eq '') 'nup find: the check throws: none, no throw'
    Check ((Find-KitGameNup '' $hk $isGame @((Join-Path $nf 'nothing'))) -eq '') 'nup find: nothing anywhere: none'
    # The drag prompt is asked once, not at every start (review): a new game file or a new pack tool asks again.
    $askTool = Join-Path $nf 'tool'
    Write-File (Join-Path $askTool 'build.py') 'v1'
    $note = Join-Path $nf 'pack-asked.txt'
    Write-File (Join-Path $askTool 'build.py') 'v2'
    # hs-missing (a tester read "No co-op Hookshot game" as "couldn't find Hookshot"): antivirus took the module
    Remove-Item -LiteralPath (Join-Path $hk 'hookshot\hookshot_coop.dll')
    Rename-Item -LiteralPath (Join-Path $hk 'hookshot\PIN') 'PIN.off'
    Rename-Item -LiteralPath (Join-Path $hk 'hookshot\PIN.off') 'PIN'
    Write-File (Join-Path $other 'bin\hookshot_coop.dll') 'MODULE 2'
    Remove-Item -LiteralPath (Join-Path $other 'bin\hookshot_coop.dll')
    Write-File (Join-Path $hk 'hookshot\hookshot_coop.dll') 'MODULE 2'
    foreach ($n in 'game', 'moved', 'pin', 'patches', 'module', 'quarantine') {  }
    foreach ($n in 'game', 'moved', 'pin') {  }
    foreach ($n in 'patches', 'module', 'quarantine', '') {  }
    ; 

    # check-hosting's port (Revirie's bug: Host-Hookshot.bat writes the Hookshot game's coop.ini, not the emulator's)
    Remove-Item -LiteralPath (Join-Path $hk 'hookshot\game-folder.txt')
    $emuIni = Join-Path $hk 'emulator\user\config\coop.ini'
    $hsIni = Join-Path $g 'coop.ini'
    Check ((Get-KitHostPort $hk @() 27510) -eq 27510) 'host port: no coop.ini -> the default'
    Write-File $emuIni "server = 127.0.0.1`nport = 27510`n"
    (Get-Item $emuIni).LastWriteTimeUtc = [datetime]::UtcNow.AddHours(-1)
    Write-File $hsIni "server = 127.0.0.1`nport = 27600`n"
    Check ((Get-KitHostPort $hk @() 27510) -eq 27600) 'host port: the coop.ini written last (Hookshot) wins'
    Check ((Get-KitHostPort $hk @(27510) 27510) -eq 27510) 'host port: the port the running server listens on wins'
    Check ((Get-KitHostPort $hk @(27999) 27510) -eq 27999) 'host port: a running server on a port no coop.ini names: that port'
    Check ((Get-KitHostPort $hk @(27510, 27600) 27510) -in 27510, 27600) 'host port: two listening: one of the kit''s'
} finally {
    Remove-Item -LiteralPath $hk -Recurse -Force -ErrorAction SilentlyContinue
}
# --- "Start Squadala.bat" (start.ps1, start-checks.ps1): the one entry point of the Hookshot-only kit and each
# thing that could go wrong before the game starts. play.ps1 is a stub here: it writes what it was given.
. (Join-Path $kitSrc 'scripts\start-checks.ps1')
# (a short base on the system drive, never under TEMP: the kits made under it are checked against start-checks.ps1's
# 80-letter limit, and a TEMP is as long as the user's name (GitHub's runners: C:\Users\runneradmin\AppData\Local\Temp\,
# 40 letters), so a kit there passed on one PC and was 'long' on another. The limit cases below are made to the letter.
# A system drive that refuses a folder: TEMP, and the limit cases say so if it is too long for them.)
$sk = Join-Path "$env:SystemDrive\" ('ost-' + [Guid]::NewGuid().ToString('N').Substring(0, 6))
try { New-Item -ItemType Directory -Force -Path $sk -ErrorAction Stop | Out-Null }
catch { $sk = Join-Path ([System.IO.Path]::GetTempPath()) ('ost-' + [Guid]::NewGuid().ToString('N').Substring(0, 6)) }
try {
    # Free memory (RAM + page file) for the games about to start: one line when short, nothing when enough or unread.
    $auto = { @{ ByHand = $false; Drive = 'C:'; DriveFree = 500GB } }
    Check ((Get-KitMemoryProblem 1 12GB $auto) -eq '') 'memory: enough for 1 game (a 16 GB PC with 12 GB free): nothing said'
    Check ((Get-KitMemoryProblem 4 40GB $auto) -eq '') 'memory: exactly the need: nothing said'
    Check ((Get-KitMemoryProblem 1 7.6GB $auto) -eq 'Not enough free memory for 1 game (about 10 GB needed, 7 GB free: RAM + page file). The game may close: close other programs.') 'memory: short for 1'
    Check ((Get-KitMemoryProblem 4 25GB $auto) -eq 'Not enough free memory for 4 games (about 40 GB needed, 25 GB free: RAM + page file). The game may close: close other programs.') 'memory: short for 4'
    Check ((Get-KitMemoryProblem 2 8GB { @{ ByHand = $true; Drive = 'C:'; DriveFree = 500GB } }) -match 'or let Windows manage the page file \(it is set by hand\)\.$') 'memory: page file set by hand'
    Check ((Get-KitMemoryProblem 2 8GB { @{ ByHand = $false; Drive = 'D:'; DriveFree = 3GB; Room = 30GB } }) -match 'or free space on drive D: \(too full for the page file to grow\)\.$') 'memory: the page file''s drive is full'
    Check ((Get-KitMemoryProblem 4 20GB { @{ ByHand = $false; Drive = 'C:'; DriveFree = 500GB; Room = 40GB } }) -eq '') 'memory: 4 fit once Windows grows its page file: nothing said'
    Check ((Get-KitMemoryProblem 4 10GB { @{ ByHand = $false; Drive = 'C:'; DriveFree = 500GB; Room = 12GB } }) -match '22 GB free: RAM \+ page file\)\. The game may close: close other programs\.$') 'memory: short even after the page file grows'
    Check ((Get-KitPageFileLimit @() $false 16GB 1000GB) -eq 48GB) 'page file limit: managed, 3 x RAM'
    Check ((Get-KitPageFileLimit @() $false 16GB 64GB) -eq 8GB) 'page file limit: managed, an eighth of a small drive'
    Check ((Get-KitPageFileLimit @('d:\pagefile.sys 1024 4096') $true 16GB 1000GB) -eq 4GB) 'page file limit: by hand, its maximum'
    Check ((Get-KitPageFileLimit @('') $true 16GB 1000GB) -eq 0) 'page file limit: off'
    Check ((Get-KitMemoryProblem 2 8GB { throw 'no registry' }) -match 'close other programs\.$') 'memory: page file unread: the line without it'
    Check ((Get-KitMemoryProblem 2 $null $auto) -eq '') 'memory: a failed read says nothing'
    Check ((Get-KitMemoryProblem 0 1GB $auto) -eq '') 'memory: no game to start: nothing said'
    Check ((Get-KitPageFile @('?:\pagefile.sys') @('\??\C:\pagefile.sys')).ByHand -eq $false) 'page file: managed by Windows'
    Check ((Get-KitPageFile @('c:\pagefile.sys 0 0') @()).ByHand -eq $false) 'page file: system-managed size on one drive'
    $byHand = Get-KitPageFile @('d:\pagefile.sys 1024 4096') @()
    Check ($byHand.ByHand -and $byHand.Drive -eq 'D:') 'page file: fixed size, its drive'
    Check ((Get-KitPageFile @('') @()).ByHand) 'page file: turned off counts as set by hand'
    $real = Get-KitFreeMemory
    Check ($real -gt 0) "memory: this PC's own read ($([math]::Floor($real / 1GB)) GB free)"
    Check ($null -ne (Get-KitPageFile).Drive) 'page file: this PC''s own setting is read'
    # Still in the zip: Windows' temp copy of an open zip, a folder named like the zip, anywhere under TEMP.
    Check (Test-KitInZip 'C:\Users\x\AppData\Local\Temp\Temp1_oot-coop-v1.zip\oot-coop-v1' '') 'in zip: Temp1_<zip> folder'
    Check (Test-KitInZip 'C:\Downloads\oot-coop-v1.zip\oot-coop-v1' '') 'in zip: a folder named .zip'
    Check (Test-KitInZip 'C:\Users\x\AppData\Local\Temp\abc\oot-coop' 'C:\Users\x\AppData\Local\Temp') 'in zip: under TEMP'
    Check (-not (Test-KitInZip 'C:\OoT-Coop' 'C:\Users\x\AppData\Local\Temp')) 'not in zip: C:\OoT-Coop'
    # Places the game build cannot use; spaces are fine.
    Check ((Get-KitPathProblem 'C:\Users\x\OneDrive\Desktop\oot-coop' @('C:\Users\x\OneDrive')) -eq 'onedrive') 'path: inside OneDrive'
    Check ((Get-KitPathProblem 'C:\Users\x\OneDrive - Contoso\oot-coop' @()) -eq 'onedrive') 'path: a business OneDrive folder'
    Check ((Get-KitPathProblem "C:\Spiele\Zelda $([char]0x00DC)berall" @()) -eq 'unicode') 'path: a letter outside ASCII'
    Check ((Get-KitPathProblem "C:\Users\x\$([char]0x5C71)$([char]0x7530)\oot-coop" @()) -eq 'unicode') 'path: a user folder in Japanese'
    Check ((Get-KitPathProblem ('C:\' + ('a' * 90)) @()) -eq 'long') 'path: too long'
    Check ((Get-KitPathProblem ('C:\' + ('a' * 77)) @()) -eq '') 'path: 80 letters is the limit, still fine'
    Check ((Get-KitPathProblem ('C:\' + ('a' * 78)) @()) -eq 'long') 'path: 81 letters is too long'
    Check ((Get-KitPathProblem 'C:\My Games\OoT Co-op' @()) -eq '') 'path: spaces are fine'
    foreach ($p in 'onedrive', 'unicode', 'long', 'readonly') { Check ([bool](Get-KitPathProblemText $p)) "path: '$p' has a plain-words text" }
    # The folder a kit is copied to: free, else the next name.
    $mt = Join-Path $sk 'move'
    Check ((Get-KitMoveTarget @("$mt\OoT-Coop")) -eq "$mt\OoT-Coop") 'move target: a free folder'
    Write-File "$mt\OoT-Coop\x.txt" 'taken'
    Check ((Get-KitMoveTarget @("$mt\OoT-Coop")) -eq "$mt\OoT-Coop-2") 'move target: taken -> the next name'
    # No admin rights: a folder this user cannot write is found (an ACL deny of this user's write).
    $ro = Join-Path $sk 'readonly'
    New-Item -ItemType Directory -Force -Path $ro | Out-Null
    Check (Test-KitWritable $ro) 'writable: a normal folder'
    & icacls.exe $ro /deny "$($env:USERNAME):(OI)(CI)(W,AD)" | Out-Null
    try { Check (-not (Test-KitWritable $ro)) 'writable: a folder this user may not write is said' }
    finally { & icacls.exe $ro /remove:d "$env:USERNAME" | Out-Null }
    # Missing kit files (MANIFEST.txt): an antivirus (.exe/.dll) or a broken unzip.
    $mk = Join-Path $sk 'manifest'
    Write-File "$mk\MANIFEST.txt" "# Files`r`nMANIFEST.txt`r`nhookshot\hookshot_coop.dll`r`ndocs\SETUP.md`r`n"
    Write-File "$mk\docs\SETUP.md" 'x'
    $miss = @(Get-KitMissingFiles $mk)
    Check ($miss.Count -eq 1 -and $miss[0] -eq 'hookshot\hookshot_coop.dll') "missing: the module is found missing [$miss]"
    Check (((Get-KitMissingFilesText $miss) -join ' ') -match 'antivirus') 'missing: a .dll -> the antivirus text'
    Check (((Get-KitMissingFilesText @('docs\SETUP.md')) -join ' ') -match 'unzip') 'missing: another file -> unzip again'
    # design-launcher-exe-0144: a clean kit whose Squadala.exe an antivirus took starts anyway (one line, no stop).
    $lk = Join-Path $sk 'launcher-gone\Squadala files'
    Write-File "$lk\MANIFEST.txt" "# Files`r`nSquadala files\MANIFEST.txt`r`nSquadala.exe`r`nStart Squadala.bat`r`n"
    Write-File "$(Split-Path -Parent $lk)\Start Squadala.bat" 'x'
    Check (@(Get-KitMissingFiles $lk).Count -eq 0 -and (Get-KitLauncherGone $lk) -match 'Squadala\.exe is gone') 'missing: Squadala.exe gone -> no stop, one line'
    Write-File "$(Split-Path -Parent $lk)\Squadala.exe" 'x'
    Check ((Get-KitLauncherGone $lk) -eq '' -and (Get-KitLauncherGone $mk) -eq '') 'missing: Squadala.exe there, or not in MANIFEST.txt -> nothing said'
    # The Visual C++ runtime: in the kit's hookshot\ or in Windows.
    $rk = Join-Path $sk 'runtime'
    New-Item -ItemType Directory -Force -Path "$rk\sys", "$rk\kit\hookshot" | Out-Null
    Check (@(Get-KitMissingRuntime "$rk\kit" "$rk\sys").Count -eq 3) 'runtime: none -> all three named'
    foreach ($d in 'vcruntime140.dll', 'vcruntime140_1.dll') { Write-File "$rk\kit\hookshot\$d" 'x' }
    Write-File "$rk\sys\msvcp140.dll" 'x'
    Check (@(Get-KitMissingRuntime "$rk\kit" "$rk\sys").Count -eq 0) 'runtime: in the kit and in Windows -> fine'
    # A built game an antivirus took files from: said, not built again.
    $qg = Join-Path $sk 'qgame'
    Write-File "$qg\coop-built-from.txt" 'stamp'
    Check ((Get-KitGameQuarantined $qg) -eq 'longshot.exe') 'quarantine: the game exe gone'
    Write-File "$qg\bin\longshot.exe" 'x'
    Check ((Get-KitGameQuarantined $qg) -eq 'hookshot_coop.dll') 'quarantine: the module gone'
    Write-File "$qg\bin\hookshot_coop.dll" 'x'
    Check ((Get-KitGameQuarantined $qg) -eq '') 'quarantine: all there'
    Check ((Get-KitGameQuarantined (Join-Path $sk 'nogame')) -eq '') 'quarantine: no game built yet is not one'
    # Other kits on this PC: listed, and the game file of an older one reused.
    $list = Join-Path $sk 'appdata\kits.txt'
    $old = Join-Path $sk 'old kit'; $new = Join-Path $sk 'new kit'
    Write-File "$old\VERSION.txt" "kit: oot-coop-v1`r`n"; Write-File "$new\VERSION.txt" "kit: oot-coop-v2`r`n"
    $nup = Join-Path $sk 'game.nup'; Write-File $nup 'x'
    Write-File "$old\hookshot\game-files.txt" "$nup`n"
    Check (@(Register-KitFolder $list $old).Count -eq 0) 'kits: the first kit has no others'
    $others = @(Register-KitFolder $list $new)
    Check ($others.Count -eq 1 -and $others[0] -eq $old) 'kits: the second sees the first'
    Check ((Get-KitName $old) -eq 'oot-coop-v1') 'kits: the name from VERSION.txt'
    Check ((Copy-KitGameFilesFrom $new $others) -eq $nup -and (Get-Content "$new\hookshot\game-files.txt") -eq $nup) 'kits: the new kit takes the old one''s game file (no question)'
    Check ((Copy-KitGameFilesFrom $new $others) -eq '') 'kits: a kit with its own game file keeps it'
    # Row 505: a kits.txt line on a drive that is gone now (an unplugged USB drive) is dropped from the list, never a throw.
    $noDrive = [char[]](68..90) | Where-Object { -not (Get-PSDrive -Name "$_" -PSProvider FileSystem -ErrorAction SilentlyContinue) } | Select-Object -First 1
    if ($noDrive) {
        $gone = "$($noDrive):\Squadala-old"
        [System.IO.File]::WriteAllLines($list, [string[]]@($gone, $old, $new))
        $threw = ''; $others = @()
        try { $others = @(Register-KitFolder $list $new) } catch { $threw = $_.Exception.Message }
        Check (-not $threw -and $others.Count -eq 1 -and $others[0] -eq $old) "row 505: kits.txt line on a gone drive -> skipped, the other kit still seen [$threw]"
        Check (-not (@(Get-Content -LiteralPath $list) -contains $gone)) 'row 505: the gone drive''s line is dropped from kits.txt'
        $threw = ''
        try { $n = Get-KitName $gone; $c = Copy-KitGameFilesFrom (Join-Path $sk 'third kit') @($gone) } catch { $threw = $_.Exception.Message }
        Check (-not $threw -and $n -eq '' -and $c -eq '') "row 505: a kit on a gone drive has no name and no game file to take (no throw) [$threw]"
    }

    # Whole starts of a Hookshot-only kit, with a stub play.ps1. A clean kit (design-kit-cleanup K2): $Dir is its home,
    # "<top>\Squadala files"; the top holds Start Squadala.bat and Tools\ (TopOf).
    function TopOf([string]$Dir) { if ((Split-Path -Leaf $Dir) -eq 'Squadala files') { Split-Path -Parent $Dir } else { $Dir } }
    function New-StartKit([string]$Dir) {
        Copy-KitFile (Join-Path $kitSrc 'Start Squadala.bat') (Join-Path (TopOf $Dir) 'Start Squadala.bat')
        New-Item -ItemType Directory -Force -Path (Join-Path (TopOf $Dir) 'Tools') | Out-Null
        foreach ($f in 'start.ps1', 'start-checks.ps1', 'kit-paths.ps1', 'windows-checks.ps1', 'kit-layout.ps1') { Copy-KitFile (Join-Path $kitSrc "scripts\$f") (Join-Path $Dir "scripts\$f") }
        Write-File "$Dir\scripts\play.ps1" ("param([string]`$Mode, [switch]`$Hookshot, [switch]`$NoUpdate)`r`n" +
            "[System.IO.File]::WriteAllText((Join-Path (Split-Path -Parent `$PSScriptRoot) 'played.txt'), `"`$Mode `$Hookshot `$NoUpdate `$env:OOT_COOP_KIT`")`r`n" +
            # (OOT_TEST_PLAY_GATE: the game "runs" until the test makes that file, so a start holds the kit's start lock for as long as
            # the test needs it, never for a fixed time; the 120 s cap only ends a broken test)
            "if (`$env:OOT_TEST_PLAY_GATE) { `$until = (Get-Date).AddSeconds(120); while (-not (Test-Path -LiteralPath `$env:OOT_TEST_PLAY_GATE) -and (Get-Date) -lt `$until) { Start-Sleep -Milliseconds 50 } }`r`nexit 0`r`n")
        foreach ($d in 'vcruntime140.dll', 'vcruntime140_1.dll', 'msvcp140.dll') { Write-File "$Dir\hookshot\$d" 'x' }
        Write-File "$Dir\VERSION.txt" "kit: oot-coop-v2`r`n"
        Write-File "$Dir\MANIFEST.txt" "# Files`r`nMANIFEST.txt`r`nVERSION.txt`r`nscripts\start.ps1`r`nhookshot\vcruntime140.dll`r`n"
    }
    $tmpFor = Join-Path $sk 'tmp'
    New-Item -ItemType Directory -Force -Path $tmpFor, "$sk\desk", "$sk\appdata" | Out-Null
    function Set-StartEnv([bool]$On) {
        if ($On) {
            $script:keepEnv = @($env:TEMP, $env:TMP, $env:LOCALAPPDATA)
            $env:TEMP = $tmpFor; $env:TMP = $tmpFor; $env:LOCALAPPDATA = "$sk\appdata"; $env:OOT_COOP_DESKTOP = "$sk\desk"
        } else {
            $env:TEMP = $script:keepEnv[0]; $env:TMP = $script:keepEnv[1]; $env:LOCALAPPDATA = $script:keepEnv[2]
            Remove-Item env:OOT_COOP_DESKTOP -ErrorAction SilentlyContinue
        }
    }
    function Start-Kit([string]$Kit, [string]$Answer = '', [string]$Bat = 'Start Squadala.bat') {
        $in = Join-Path $sk 'answer.txt'
        [System.IO.File]::WriteAllText($in, "$Answer`r`n")
        Set-StartEnv $true
        try { $o = (cmd /c "call `"$(TopOf $Kit)\$Bat`" -NoUpdate < `"$in`"" 2>&1) -join '|'; $c = $LASTEXITCODE }
        finally { Set-StartEnv $false }
        return @($c, $o)
    }
    $k = Join-Path $sk 'kits\OoT Co-op\Squadala files'
    New-StartKit $k
    $r = Start-Kit $k
    Check ($r[0] -eq 0 -and (Read-File "$k\played.txt") -eq "choose True True $k") "start: a good kit hands over to play.ps1 choose -Hookshot with the kit named [$($r[1])] [$(Read-File "$k\played.txt")]"
    # design-launcher-exe-0144 P1: Squadala.exe at the top, built as make_kit_hookshot.ps1 builds it (launcher\build-launcher.ps1,
    # the in-box csc.exe). Each button runs the kit's start file with cmd.exe (--print: the command, nothing started); --play
    # starts "Start Squadala.bat" in its own console and the start reaches play.ps1; a copy outside its kit (a zip's temp
    # copy) starts nothing and says to unzip. The .bat starts above and below stay the same without it.
    $lt = TopOf $k
    $lexe = Join-Path $lt 'Squadala.exe'
    & $ps -NoProfile -ExecutionPolicy Bypass -File (Join-Path $release 'launcher\build-launcher.ps1') -Out $lexe -Release 'v0.15.0' | Out-Null
    Check ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath $lexe) -and ([Diagnostics.FileVersionInfo]::GetVersionInfo($lexe).FileVersion -eq '0.15.0.0')) 'launcher: build-launcher.ps1 builds Squadala.exe (version from the tag)'
    function Invoke-Launcher([string]$Exe, [string]$Arguments) {
        $si = New-Object System.Diagnostics.ProcessStartInfo $Exe, $Arguments
        $si.UseShellExecute = $false; $si.RedirectStandardOutput = $true; $si.CreateNoWindow = $true
        $p = [System.Diagnostics.Process]::Start($si)
        $o = $p.StandardOutput.ReadToEnd(); $p.WaitForExit()
        return @($p.ExitCode, $o.Trim())
    }
    $lcmd = if ($env:ComSpec -and (Test-Path -LiteralPath $env:ComSpec)) { $env:ComSpec } else { Join-Path ([Environment]::SystemDirectory) 'cmd.exe' }
    foreach ($b in @(@('play', 'Start Squadala.bat'), @('local', 'Start Squadala Local Co-op.bat'), @('update', 'Tools\Update.bat'), @('report', 'Squadala files\scripts\player-report.cmd'), @('logs', 'collect-logs.cmd'))) {
        $lr = Invoke-Launcher $lexe "--print $($b[0])"
        Check ($lr[0] -eq 0 -and $lr[1] -eq "$lcmd /d /c """"$lt\$($b[1])""""") "launcher: $($b[0]) runs ""$($b[1])"" with cmd.exe in the kit [$($lr[1])]"
    }
    $lr = Invoke-Launcher $lexe '--print play -Repair "a b"'
    Check ($lr[0] -eq 0 -and $lr[1] -eq "$lcmd /d /c """"$lt\Start Squadala.bat"" -Repair ""a b""""") "launcher: arguments go on to Start Squadala.bat [$($lr[1])]"
    $lr = Invoke-Launcher $lexe '--print tools'
    Check ($lr[0] -eq 0 -and $lr[1] -eq "$(Join-Path ([Environment]::GetFolderPath('Windows')) 'explorer.exe') ""$lt\Tools""") "launcher: Tools folder opens Explorer on Tools\ [$($lr[1])]"
    $lz = Join-Path $sk 'zip-temp'
    New-Item -ItemType Directory -Force -Path $lz | Out-Null
    Copy-Item -LiteralPath $lexe -Destination "$lz\Squadala.exe"
    $lr = Invoke-Launcher "$lz\Squadala.exe" '--print play'
    Check ($lr[0] -eq 1 -and $lr[1] -match 'still inside its zip file') "launcher: a copy outside its kit (zip temp) starts nothing and says to unzip [$($lr[1])]"
    # design-launcher-session-ui phase 1: the Player page's values are the game's OWN lines (the kit's coop-options.ini color and
    # LICHII_COOP_VOICE, the game's coop.ini name), read (--get) and saved (--set, the page's own code) by the game's rules: the
    # active line, else the first commented line of that key, else a new last line; every other line and the line ends kept;
    # nothing saved while a game runs or for a value the game would not take. --shot draws each page at 100 to 200%
    # without showing it and names every text that does not fit. None of them starts anything or writes launcher-ok.txt.
    $lopt = Join-Path $k 'coop-options.ini'
    $loptHad = if (Test-Path -LiteralPath $lopt) { [System.IO.File]::ReadAllBytes($lopt) } else { $null }
    $lhome = Join-Path $sk 'launcher-home'
    $lcoop = "$lhome\profile\squadala\coop.ini"
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $lcoop), "$lhome\longshot-9\squadala", "$sk\launcher-shots" | Out-Null
    $lenvHad = @{}; foreach ($n in 'SQUADALA_HOME', 'OOT_COOP_LAUNCHER_GAME', 'OOT_COOP_LAUNCHER_SCALE', 'OOT_COOP_LAUNCHER_UNSEEN', 'OOT_COOP_LAUNCHER_STAMP_MS', 'OOT_COOP_LAUNCHER_CLIP_FILE', 'OOT_COOP_LAUNCHER_GAME_AFTER', 'STUB_SECONDS', 'STUB_EXIT') { $lenvHad[$n] = [Environment]::GetEnvironmentVariable($n) }
    try {
        $env:SQUADALA_HOME = $lhome; $env:OOT_COOP_LAUNCHER_GAME = '0'
        [System.IO.File]::WriteAllText($lopt, "# top comment`r`n# color = blue`r`npvp = on`r`n# LICHII_COOP_VOICE=open`r`nlocal_players = 3`r`nlocal_layout = monitors`r`n")
        [System.IO.File]::WriteAllText($lcoop, "port = 27510`nname = Goron-4821`n")
        $lr = Invoke-Launcher $lexe '--get'
        $lg = @{}; foreach ($line in ($lr[1] -split "\r?\n")) { $i = $line.IndexOf('='); if ($i -gt 0) { $lg[$line.Substring(0, $i)] = $line.Substring($i + 1) } }
        Check ($lr[0] -eq 0 -and $lg['name'] -eq 'Goron-4821' -and $lg['color'] -eq '' -and $lg['voice'] -eq 'off' -and $lg['voice_key'] -eq 'V' -and $lg['options'] -ieq $lopt -and
            $lg['coop'] -ieq $lcoop -and $lg['game'] -eq '0' -and $lg['local'] -eq 'Last setup: 3 players, a monitor each.') "launcher page: --get reads the name from the game's coop.ini, colour, voice and the local setup from the kit's coop-options.ini [$($lr[1] -replace '\r?\n', ' | ')]"
        $lr = Invoke-Launcher $lexe '--set color Purple'
        $lr2 = Invoke-Launcher $lexe '--set voice ptt'
        Check ($lr[0] -eq 0 -and $lr[1] -eq 'saved' -and $lr2[0] -eq 0 -and (Read-File $lopt) -ceq "# top comment`r`ncolor = purple`r`npvp = on`r`nLICHII_COOP_VOICE=ptt`r`nlocal_players = 3`r`nlocal_layout = monitors`r`n") "launcher page: colour and voice go into their commented lines as the game writes them, every other line and CRLF kept [$((Read-File $lopt) -replace '\r?\n', ' | ')]"
        $lr = Invoke-Launcher $lexe '--get'
        Check ($lr[1] -match '(?m)^color=purple\r?$' -and $lr[1] -match '(?m)^voice=ptt\r?$') 'launcher page: what was saved is read back'
        $lr = Invoke-Launcher $lexe '--set color ""'
        $lr2 = Invoke-Launcher $lexe '--set voice off'
        Check ($lr[0] -eq 0 -and $lr2[0] -eq 0 -and (Read-File $lopt) -ceq "# top comment`r`n# color = purple`r`npvp = on`r`nLICHII_COOP_VOICE=off`r`nlocal_players = 3`r`nlocal_layout = monitors`r`n") "launcher page: By player number comments the colour line out, voice off is LICHII_COOP_VOICE=off (as the game's own rows) [$((Read-File $lopt) -replace '\r?\n', ' | ')]"
        $lr = Invoke-Launcher $lexe '--set name "Deku Scrub 7"'
        Check ($lr[0] -eq 0 -and (Read-File $lcoop) -ceq "port = 27510`nname = Deku Scrub 7`n") "launcher page: the name goes into the game's coop.ini name line, its LF line ends kept [$((Read-File $lcoop) -replace '\r?\n', ' | ')]"
        $lwas = (Read-File $lopt) + (Read-File $lcoop)
        $lbad = @()
        foreach ($a in '--set name ""', '--set name "seventeen letters"', '--set color mauve', '--set voice loud', '--set speed 9') { $lr = Invoke-Launcher $lexe $a; if ($lr[0] -eq 0 -or $lr[1] -eq 'saved') { $lbad += $a } }
        $env:OOT_COOP_LAUNCHER_GAME = '1'
        foreach ($a in '--set name Bo', '--set color red', '--set voice open') { $lr = Invoke-Launcher $lexe $a; if ($lr[0] -ne 1 -or $lr[1] -notmatch 'A game is running') { $lbad += "game runs: $a" } }
        $env:OOT_COOP_LAUNCHER_GAME = '0'
        Check ($lbad.Count -eq 0 -and ((Read-File $lopt) + (Read-File $lcoop)) -ceq $lwas) "launcher page: a value the game would not take, and any value while a game runs, is refused and nothing is written [$($lbad -join '; ')]"
        [System.IO.File]::WriteAllText($lopt, "color = #FF8020 # mine`nLICHII_COOP_VOICE_KEY=b`nLICHII_COOP_VOICE=1`n")
        $lr = Invoke-Launcher $lexe '--get'
        Check ($lr[1] -match '(?m)^color=#FF8020\r?$' -and $lr[1] -match '(?m)^voice=ptt\r?$' -and $lr[1] -match '(?m)^voice_key=B\r?$' -and $lr[1] -match '(?m)^local=No setup is saved yet') "launcher page: a hand-written colour is shown as written, an older voice 1 is push to talk, its key [$($lr[1] -replace '\r?\n', ' | ')]"
        # The game's coop.ini place: the profile's first, else the program folder's (install.json version_dir); none: no name.
        # Files other hands touched: a UTF-8 mark, a key set twice, a file another program has open for writing (read, never taken
        # for an empty one) or holds alone (refused, nothing lost), a read-only one, bytes that are no UTF-8; names the game reads back.
        $lutf = New-Object System.Text.UTF8Encoding $true
        [System.IO.File]::WriteAllText($lopt, "color = red`r`npvp = on`r`ncolor = blue`r`n", $lutf)
        $lr = Invoke-Launcher $lexe '--set color green'
        Check ($lr[0] -eq 0 -and [System.Text.Encoding]::UTF8.GetString([System.IO.File]::ReadAllBytes($lopt)) -ceq "color = green`r`npvp = on`r`n# color = blue`r`n") "launcher page: a UTF-8 mark and a key set twice are saved as the game saves them [$((Read-File $lopt) -replace '\r?\n', ' | ')]"
        $lh = New-Object System.IO.FileStream $lopt, 'Open', 'ReadWrite', 'ReadWrite, Delete'
        try { $lr = Invoke-Launcher $lexe '--set color pink' } finally { $lh.Dispose() }
        Check ($lr[0] -eq 0 -and (Read-File $lopt) -ceq "color = pink`r`npvp = on`r`n# color = blue`r`n") "launcher page: a file another program has open for writing keeps its other lines [$($lr[1])] [$((Read-File $lopt) -replace '\r?\n', ' | ')]"
        $lh = New-Object System.IO.FileStream $lopt, 'Open', 'ReadWrite', 'None'
        try { $lr = Invoke-Launcher $lexe '--set color cyan' } finally { $lh.Dispose() }
        Check ($lr[0] -eq 1 -and $lr[1] -match '^Could not save coop-options\.ini' -and (Read-File $lopt) -ceq "color = pink`r`npvp = on`r`n# color = blue`r`n") "launcher page: a file another program holds alone is not saved, and said [$($lr[1])]"
        Set-ItemProperty -LiteralPath $lopt -Name IsReadOnly -Value $true
        try { $lr = Invoke-Launcher $lexe '--set color cyan' } finally { Set-ItemProperty -LiteralPath $lopt -Name IsReadOnly -Value $false }
        Check ($lr[0] -eq 0 -and (Read-File $lopt) -ceq "color = cyan`r`npvp = on`r`n# color = blue`r`n") "launcher page: a read-only file is saved, as the game does [$($lr[1])]"
        $lmutex = New-Object System.Threading.Mutex $false, 'Local\Squadala-launcher-start'
        try { $lr = Invoke-Launcher $lexe '--set color red' } finally { $lmutex.Dispose() }
        Check ($lr[0] -eq 1 -and $lr[1] -match 'is starting' -and (Read-File $lopt) -match '(?m)^color = cyan') "launcher page: nothing is saved while another Squadala window's start runs [$($lr[1])]"
        $lheld = Enter-KitStartLock $k
        try { $lr = Invoke-Launcher $lexe '--set color red' } finally { if ($lheld) { $lheld.ReleaseMutex(); $lheld.Dispose() } }
        Check ($null -ne $lheld -and $lr[0] -eq 1 -and $lr[1] -match 'is starting' -and (Read-File $lopt) -match '(?m)^color = cyan') "launcher page: nothing is saved while Start Squadala.bat itself runs (its start lock) [$($lr[1])]"
        $lnames = @()
        $lkana = -join [char[]](0x30EA, 0x30F3, 0x30AF)
        foreach ($head in [byte[]]@(), [byte[]](0x23, 0x20, 0xE9, 0x0A)) {
            foreach ($n in $lkana, '#1 = "Zo;ra"') {
                [System.IO.File]::WriteAllBytes($lcoop, [byte[]]($head + [System.Text.Encoding]::ASCII.GetBytes("name = x`n")))
                $lr = Invoke-Launcher $lexe ('--set name "' + $n.Replace('"', '\"') + '"')
                $want = [byte[]]($head + [System.Text.Encoding]::UTF8.GetBytes("name = $n`n"))
                if ($lr[0] -ne 0 -or [BitConverter]::ToString([System.IO.File]::ReadAllBytes($lcoop)) -ne [BitConverter]::ToString($want)) { $lnames += "$n ($($head.Count)): $($lr[1])" }
            }
        }
        $lwas = Read-File $lcoop
        foreach ($n in 'Link #1', 'Link ;)') { $lr = Invoke-Launcher $lexe "--set name ""$n"""; if ($lr[0] -ne 1 -or (Read-File $lcoop) -cne $lwas) { $lnames += "$($n): $($lr[1])" } }
        Check ($lnames.Count -eq 0) "launcher page: a name with other letters, quotes, = or # is UTF-8 in the file, one the game would read back shorter is refused [$($lnames -join '; ')]"
        Remove-Item -LiteralPath $lcoop -Force
        $lr = Invoke-Launcher $lexe '--set name Bo'
        $lr2 = Invoke-Launcher $lexe '--get'
        Check ($lr[0] -eq 1 -and $lr[1] -match 'first start' -and $lr2[1] -match '(?m)^coop=\r?$' -and -not (Test-Path -LiteralPath $lcoop)) "launcher page: no coop.ini yet (the game never started): the name is not saved and no file is made [$($lr[1])]"
        [System.IO.File]::WriteAllText("$lhome\install.json", (@{ version_dir = "$lhome\longshot-9"; kit = $k } | ConvertTo-Json))
        [System.IO.File]::WriteAllText("$lhome\longshot-9\squadala\coop.ini", "name = Zora-1`r`n")
        $lr = Invoke-Launcher $lexe '--set name Bo'
        Check ($lr[0] -eq 0 -and (Read-File "$lhome\longshot-9\squadala\coop.ini") -ceq "name = Bo`r`n") "launcher page: without a profile coop.ini the name is the program folder's (install.json version_dir) [$($lr[1])]"
        Check (@(Get-ChildItem -LiteralPath $k, "$lhome\longshot-9\squadala" -Filter '*.launcher-new' -ErrorAction SilentlyContinue).Count -eq 0) 'launcher page: no half-written file is left beside the settings'
        $lr = Invoke-Launcher $lexe '--print local 3'
        Check ($lr[0] -eq 0 -and $lr[1] -eq "$lcmd /d /c """"$lt\Start Squadala Local Co-op.bat"" 3""") "launcher: Local co-op with 3 players chosen runs ""Start Squadala Local Co-op.bat"" 3 [$($lr[1])]"
        Add-Type -AssemblyName System.Drawing
        $lshots = @(); $lnodesk = ''
        foreach ($scale in 100, 125, 150, 175, 200) {
            $env:OOT_COOP_LAUNCHER_SCALE = "$scale"
            foreach ($pg in 'play', 'host', 'hostpublic', 'hosthv', 'hosttrial', 'hostcode', 'hoststarting', 'join', 'joinasking', 'joinnone', 'joinsilent', 'joinold', 'joinwild', 'joinstarting', 'local', 'player', 'kit', 'starting', 'focus', 'hover') {
                $png = "$sk\launcher-shots\$pg-$scale.png"
                $lr = Invoke-Launcher $lexe "--shot $pg ""$png"""
                if ($lr[0] -eq 4) { $lnodesk = $lr[1]; continue }
                $size = ''
                if (Test-Path -LiteralPath $png) { $img = [System.Drawing.Image]::FromFile($png); $size = "$($img.Width)x$($img.Height)"; $img.Dispose() }
                if ($lr[0] -ne 0 -or $lr[1] -match 'cut:' -or $size -ne "$(960 * $scale / 100)x$(600 * $scale / 100)") { $lshots += "$pg $scale%: exit $($lr[0]) $size $($lr[1] -replace '\r?\n', ' | ')" }
            }
        }
        if ($lnodesk) { Write-Host "SKIP launcher window pictures: $lnodesk" }
        Check ($lshots.Count -eq 0) "launcher window: every page is drawn at 100 to 200% with no text cut (960x600 at 100%: fits 1280x720) [$($lshots -join '; ')]"
        # design-launcher-look2: the Host page's rows are the game's own coop-options.ini lines (--set runs the page's own code):
        # one game mode at a time, who can join (a public game gets a room name), the players, the room, approve joins (its own
        # line for a public game), and Trial of Courage's arena, kit and shrines. Other lines and the line ends stay.
        [System.IO.File]::WriteAllText($lopt, "# top comment`r`n# race = on`r`npvp = on`r`n")
        $lset = @()
        function Get-LauncherValues { $r = Invoke-Launcher $lexe '--get'; $g = @{}; foreach ($line in ($r[1] -split "\r?\n")) { $i = $line.IndexOf('='); if ($i -gt 0) { $g[$line.Substring(0, $i)] = $line.Substring($i + 1) } }; return $g }
        function Set-LauncherValue([string]$What, [string]$Value) { $r = Invoke-Launcher $lexe "--set $What ""$Value"""; return ($r[0] -eq 0 -and $r[1] -eq 'saved') }
        $lg = Get-LauncherValues
        if ("$($lg['mode'])|$($lg['who'])|$($lg['players'])|$($lg['room'])|$($lg['approve'])|$($lg['arena'])|$($lg['kit'])|$($lg['shrines'])" -cne 'normal|friends|4||off|||on') { $lset += "defaults: $($lg['mode'])|$($lg['who'])|$($lg['players'])|$($lg['room'])|$($lg['approve'])|$($lg['arena'])|$($lg['kit'])|$($lg['shrines'])" }
        if (-not (Set-LauncherValue 'mode' 'race') -or (Read-File $lopt) -cne "# top comment`r`nrace = on`r`npvp = on`r`n") { $lset += "race: $((Read-File $lopt) -replace '\r?\n', '|')" }
        if (-not (Set-LauncherValue 'mode' 'hv') -or (Read-File $lopt) -cne "# top comment`r`n# race = on`r`npvp = on`r`nheroes_villains = on`r`n" -or (Get-LauncherValues)['mode'] -cne 'hv') { $lset += "hv: $((Read-File $lopt) -replace '\r?\n', '|')" }
        if (-not (Set-LauncherValue 'mode' 'trial') -or (Read-File $lopt) -cne "# top comment`r`n# race = on`r`npvp = on`r`n# heroes_villains = on`r`n") { $lset += "trial (no line of its own: the others off): $((Read-File $lopt) -replace '\r?\n', '|')" }
        [void](Set-LauncherValue 'who' 'public'); $lg = Get-LauncherValues
        if ($lg['who'] -cne 'public' -or $lg['room'] -notmatch '^[a-z]+-\d{4}$' -or $lg['approve'] -cne 'on' -or (Read-File $lopt) -notmatch '(?m)^public_game = on\r$') { $lset += "public: who $($lg['who']) room $($lg['room']) approve $($lg['approve'])" }
        if (-not (Set-LauncherValue 'approve' 'off') -or (Read-File $lopt) -notmatch '(?m)^public_approve_joins = off\r$' -or (Read-File $lopt) -match '(?m)^approve_joins') { $lset += 'approve off of a public game is public_approve_joins = off' }
        [void](Set-LauncherValue 'who' 'friends'); $lg = Get-LauncherValues
        if ($lg['who'] -cne 'friends' -or $lg['approve'] -cne 'off' -or (Read-File $lopt) -notmatch '(?m)^# public_game = on\r$') { $lset += "friends: who $($lg['who']) approve $($lg['approve'])" }
        if (-not (Set-LauncherValue 'approve' 'on') -or (Read-File $lopt) -notmatch '(?m)^approve_joins = on\r$') { $lset += 'approve on of a private game is approve_joins = on' }
        if (-not (Set-LauncherValue 'players' '16') -or (Read-File $lopt) -notmatch '(?m)^max_players = 16\r$') { $lset += 'players 16' }
        if (-not (Set-LauncherValue 'room' 'my_room-1') -or (Read-File $lopt) -notmatch '(?m)^relay_room = my_room-1\r$') { $lset += 'room my_room-1' }
        if (-not (Set-LauncherValue 'arena' 'HyruleField') -or -not (Set-LauncherValue 'kit' 'magic') -or -not (Set-LauncherValue 'shrines' 'off') -or (Read-File $lopt) -notmatch '(?m)^trial_arena = HyruleField\r\ntrial_kit = magic\r\ntrial_shrines = off\r$') { $lset += "trial rows: $((Read-File $lopt) -replace '\r?\n', '|')" }
        $lg = Get-LauncherValues
        if ("$($lg['players'])|$($lg['room'])|$($lg['approve'])|$($lg['arena'])|$($lg['kit'])|$($lg['shrines'])" -cne '16|my_room-1|on|HyruleField|magic|off') { $lset += "read back: $($lg['players'])|$($lg['room'])|$($lg['approve'])|$($lg['arena'])|$($lg['kit'])|$($lg['shrines'])" }
        foreach ($scale in 100, 150, 200) { $env:OOT_COOP_LAUNCHER_SCALE = "$scale"; $lr = Invoke-Launcher $lexe "--shot hosttrial ""$sk\launcher-shots\hyrule-$scale.png"""; if ($lr[0] -notin 0, 4) { $lset += "Hyrule Field's hint at ${scale}%: $($lr[1])" } }
        $lwas = Read-File $lopt
        foreach ($a in '--set mode chaos', '--set who nobody', '--set players 1', '--set players 17', '--set players x', '--set room ab', '--set room "bad room"', '--set room abcdefghijklmnopqrstuvwxy', '--set approve maybe', '--set arena Moon', '--set kit axe', '--set shrines maybe') { $lr = Invoke-Launcher $lexe $a; if ($lr[0] -ne 1 -or $lr[1] -notmatch 'not saved' -or (Read-File $lopt) -cne $lwas) { $lset += "taken: $a [$($lr[1])]" } }
        $env:OOT_COOP_LAUNCHER_GAME = '1'
        foreach ($a in '--set mode race', '--set who public', '--set players 8', '--set room abc', '--set approve off', '--set arena ""', '--set kit sword', '--set shrines on') { $lr = Invoke-Launcher $lexe $a; if ($lr[0] -ne 1 -or $lr[1] -notmatch 'A game is running' -or (Read-File $lopt) -cne $lwas) { $lset += "game runs: $a [$($lr[1])]" } }
        $env:OOT_COOP_LAUNCHER_GAME = '0'
        if (-not (Set-LauncherValue 'arena' '') -or -not (Set-LauncherValue 'kit' '') -or -not (Set-LauncherValue 'shrines' 'on') -or (Read-File $lopt) -notmatch '(?m)^# trial_arena = HyruleField\r\n# trial_kit = magic\r\n# trial_shrines = off\r$') { $lset += "trial rows back to the game's own: $((Read-File $lopt) -replace '\r?\n', '|')" }
        Check ($lset.Count -eq 0) "launcher Host page: mode, who can join, players, room, approve joins and Trial of Courage's arena, kit and shrines are the game's own lines; a value the game would not take, or a game that runs, saves nothing [$($lset -join '; ')]"
        # Keyboard only: each page's Tab order, from the header to its main button.
        $lr = Invoke-Launcher $lexe '--order'
        $lord = @{}; foreach ($line in ($lr[1] -split "\r?\n")) { $i = $line.IndexOf(': '); if ($i -gt 0) { $lord[$line.Substring(0, $i)] = $line.Substring($i + 2) } }
        if ($lr[0] -eq 4) { Write-Host "SKIP launcher Tab order: $($lr[1])" }
        else {
            Check ($lr[0] -eq 0 -and $lord['play'] -match '^\[Play\] \[Player\] \[Kit and help\] \[You: .*\] \[Play\] \[Host a game\..*\] \[Join a game\..*\] \[Local co-op\..*\]$' -and
                $lord['host'] -match '\[Back to Play\] \[Game mode: Normal\..*\] \[Who can join\] \[Players: .*\] \[Approve joins\] \[Host: start the game and host\]$' -and
                $lord['join'] -match '\[Back to Play\] \[Code, room or address\] \[Paste from the clipboard\] \[Password\] \[Join: start the game and join\] \[Refresh the public games\] \[Public games, 1 of 6: Squadala.*\. Enter joins\]$' -and
                $lord['local'] -match '\[Back to Play\] \[Number of players: .*\] \[Start local co-op\]$' -and $lord['player'] -match '\[Name\] \[Tunic colour\] \[Voice chat\]$' -and $lord['kit'] -match '\[Update now\..*\[Desktop shortcut\.') "launcher window: Tab goes through each page in reading order and ends on its main button [$($lr[1] -replace '\r?\n', ' | ')]"
        }
        # design-launcher-session-ui phase 3: the public games come from the kit's own server program ("coop_server --list-rooms
        # <relay>", asked hidden; --rooms runs the page's own code). A stub stands for it here (no relay is asked): it writes down its
        # arguments, prints STUB_ROOMS_FILE and ends with STUB_ROOMS_EXIT. Names are strangers' text: cleaned, never trusted.
        $lsrv = Join-Path $k 'server\coop_server.exe'; $lsrvHad = Test-Path -LiteralPath $lsrv
        $lrooms = @()
        try {
            [System.IO.File]::WriteAllText($lopt, "pvp = on`r`n")
            $lr = Invoke-Launcher $lexe '--rooms'
            if (-not $lsrvHad -and $lr[1] -notmatch '(?m)^state=This kit cannot list public games here\.') { $lrooms += "no server program: $($lr[1])" }
            if ($lr[1] -notmatch "(?m)^relay=$([regex]::Escape($script:KitDefaultRelay))\r?$") { $lrooms += "the launcher's own relay is not kit-paths.ps1's $($script:KitDefaultRelay): $($lr[1])" }
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $lsrv) | Out-Null
            $lstub = Join-Path $sk 'stub-server.cs'
            [System.IO.File]::WriteAllText($lstub, 'using System; using System.IO; static class P { static int Main(string[] a) { string f = Environment.GetEnvironmentVariable("STUB_ROOMS_FILE"); File.WriteAllText(Environment.GetEnvironmentVariable("STUB_ROOMS_ARGS"), String.Join("|", a)); if (!String.IsNullOrEmpty(f)) { using (Stream o = Console.OpenStandardOutput()) { byte[] b = File.ReadAllBytes(f); try { o.Write(b, 0, b.Length); } catch (IOException) { } } } Console.Error.WriteLine(new string((char)120, 20000)); return Int32.Parse(Environment.GetEnvironmentVariable("STUB_ROOMS_EXIT")); } }')
            $lcsc = Join-Path ([Runtime.InteropServices.RuntimeEnvironment]::GetRuntimeDirectory()) 'csc.exe'
            & $lcsc /nologo "/out:$lsrv" $lstub | Out-Null
            $env:STUB_ROOMS_ARGS = Join-Path $sk 'stub-args.txt'; $ljson = Join-Path $sk 'stub-rooms.json'
            function Get-LauncherRooms([string]$Json, [int]$Exit) {
                if ($Json) { [System.IO.File]::WriteAllText($ljson, $Json); $env:STUB_ROOMS_FILE = $ljson } else { $env:STUB_ROOMS_FILE = '' }
                $env:STUB_ROOMS_EXIT = "$Exit"
                return (Invoke-Launcher $lexe '--rooms')[1] -split "\r?\n"
            }
            function Get-RoomJson([string]$Room, [string]$HostName, [string]$More, [string]$Join) { '{"room":"' + $Room + '","host":"' + $HostName + '",' + $More + ',"join":"' + $Join + '"}' }
            $lgood = '"players":2,"max":4,"public":true,"official":false,"version":"same","joinable":true,"difficulty":"hard","scaled":false,"world":"Randomizer KOKIRI (keys)"'
            $lhead = '{"list":1,"relay":"r.example:27530","protocol":31,"rooms":['
            [System.IO.File]::WriteAllText($lopt, "relay = r.example:27531`r`n")
            $lo = Get-LauncherRooms ($lhead + (@(
                (Get-RoomJson 'forest-gang' 'Sa\u202eria\u0007\n\u00e9 \"x\" & |' $lgood 'forest-gang@r.example:27530 squadala-public-game:forest-gang'),
                (Get-RoomJson 'priv-1' 'priv-1' ($lgood -replace '"public":true', '"public":false') 'priv-1@r.example:27530'),
                (Get-RoomJson 'full-1' 'f' ($lgood -replace '"players":2', '"players":4') 'full-1@r.example:27530 p'),
                (Get-RoomJson 'new-1' 'n' ($lgood -replace '"same"', '"newer"') 'new-1@r.example:27530 p'),
                (Get-RoomJson 'old-1' 'o' ($lgood -replace '"same"', '"older"') 'old-1@r.example:27530 p'),
                (Get-RoomJson 'bad name' 'x' $lgood 'bad name@r.example p'), (Get-RoomJson 'other-1' 'x' $lgood 'evil@r.example p'),
                (Get-RoomJson 'line-1' 'x' $lgood 'line-1@r.example p\nq'), '7', 'null', '{"room":3}') -join ',') + ']}') 0
            $lwant = @('relay=r.example:27531', 'state=', "room=forest-gang|Saria $([char]0xE9) ""x"" & ||2/4|Hard (not scaled), Randomizer KOKIRI (keys)||open|forest-gang@r.example:27530 squadala-public-game:forest-gang",
                "room=priv-1|priv-1|2/4|Asks its host's password, Hard (not scaled), Randomizer KOKIRI (keys)||password|priv-1@r.example:27530", 'room=full-1|f|4/4|Hard (not scaled), Randomizer KOKIRI (keys)|Full|open|full-1@r.example:27530 p',
                'room=new-1|n|2/4|You need to update: Kit and help, Update now.|Newer version|open|new-1@r.example:27530 p', 'room=old-1|o|2/4|Its host needs to update.|Older version|open|old-1@r.example:27530 p')
            # (the letter with an accent: this PowerShell may read the output in another code page)
            for ($i = 0; $i -lt [Math]::Max($lo.Count, $lwant.Count); $i++) { if (("$($lo[$i])" -replace '[^\x20-\x7e]+', '?') -cne ($lwant[$i] -replace '[^\x20-\x7e]+', '?')) { $lrooms += "line $($i): [$($lo[$i])] not [$($lwant[$i])]" } }
            if ((Read-File $env:STUB_ROOMS_ARGS) -cne '--list-rooms|r.example:27531') { $lrooms += "arguments: $(Read-File $env:STUB_ROOMS_ARGS)" }
            $lmany = $lhead + ((1..300 | ForEach-Object { Get-RoomJson "room-$_" 'h' $lgood "room-$_@r.example p" }) -join ',') + ']}'
            if (@(@(Get-LauncherRooms $lmany 0) -like 'room=*').Count -ne 100) { $lrooms += '300 rooms are not cut to 100' }
            foreach ($c in @(@('none open', ($lhead + ']}'), 0, 'No public games right now'), @('no answer', '', 3, 'The game list does not answer'), @('an older server program', '', 2, 'This kit cannot list public games here'),
                @('a crash', '', -1073741515, 'This kit cannot list public games here'), @('no JSON', 'hello', 0, 'could not be read'), @('nothing', '', 0, 'could not be read'), @('cut JSON', $lhead, 0, 'could not be read'),
                @('another list', '{"list":2,"rooms":[]}', 0, 'could not be read'), @('deep JSON', ('[' * 5000), 0, 'could not be read'), @('huge', ('{"list":1,"rooms":["' + ('x' * 400000) + '"]}'), 0, 'could not be read'))) {
                $lo = @(Get-LauncherRooms $c[1] $c[2])
                if ("$($lo[1])" -notmatch "^state=.*$([regex]::Escape($c[3]))" -or $lo.Count -ne 2) { $lrooms += "$($c[0]): $($lo | Select-Object -First 3)" }
            }
            foreach ($bad in 'r.example & calc', 'r.example --relay', 'r.example:99999') {
                Remove-Item -LiteralPath $env:STUB_ROOMS_ARGS -Force -ErrorAction SilentlyContinue
                [System.IO.File]::WriteAllText($lopt, "relay = $bad`r`n")
                $lo = Get-LauncherRooms ($lhead + ']}') 0
                if ("$($lo[1])" -notmatch 'server \(Relay\) is not right' -or (Test-Path -LiteralPath $env:STUB_ROOMS_ARGS)) { $lrooms += "relay '$bad': $($lo -join ' | ')" }
            }
            # An ask from before a start (Rooms.Stop) that has not come to its program yet starts none; one made after it does.
            [System.IO.File]::WriteAllText($lopt, "relay = r.example:27531`r`n")
            $lask = [System.Reflection.Assembly]::Load([System.IO.File]::ReadAllBytes($lexe)).GetType('Squadala.Rooms')
            $lturn = $lask.GetProperty('Turn').GetValue($null, $null)
            [void]$lask.GetMethod('Stop').Invoke($null, @())
            [void]$lask.GetMethod('Ask').Invoke($null, [object[]]@([string]$lt, [int]$lturn))
            if (Test-Path -LiteralPath $env:STUB_ROOMS_ARGS) { $lrooms += 'an ask from before a start still ran the server program' }
            [void]$lask.GetMethod('Ask').Invoke($null, [object[]]@([string]$lt, [int]($lask.GetProperty('Turn').GetValue($null, $null))))
            if (-not (Test-Path -LiteralPath $env:STUB_ROOMS_ARGS)) { $lrooms += 'an ask made after a stop does not run the server program' }
        } finally {
            foreach ($n in 'STUB_ROOMS_FILE', 'STUB_ROOMS_EXIT', 'STUB_ROOMS_ARGS') { [Environment]::SetEnvironmentVariable($n, $null) }
            if (-not $lsrvHad) { Remove-Item -LiteralPath (Split-Path -Parent $lsrv) -Recurse -Force -ErrorAction SilentlyContinue }
        }
        Check ($lrooms.Count -eq 0) "launcher Join page: the public games are the kit's own server program's list, strangers' names cleaned; none open, no answer, an older program, a broken answer and a wrong relay each say so in one line [$($lrooms -join '; ')]"
        # The one-shot request (session-request.ini beside the game's coop.ini): written by Host / Join / Trial of Courage before
        # the start, stamped anew while the start runs, deleted when the start fails or a join's clipboard changed, left for
        # the game otherwise and never made again once the game took it. A code or a password is in no file and no command
        # line. A stub kit: its start waits STUB_SECONDS and ends with STUB_EXIT; a file stands for the clipboard; the window
        # is off screen and never takes the focus.
        $lf = Join-Path $sk 'launcher-flow'
        New-Item -ItemType Directory -Force -Path "$lf\Squadala files\scripts" | Out-Null
        Copy-Item -LiteralPath $lexe -Destination "$lf\Squadala.exe"
        [System.IO.File]::WriteAllText("$lf\Squadala files\scripts\start.ps1", "# a stub`r`n")
        [System.IO.File]::WriteAllText("$lf\Start Squadala.bat", "@echo off`r`necho started %*> ""%~dp0Squadala files\played.txt""`r`n""%SystemRoot%\System32\PING.EXE"" -n %STUB_SECONDS% 127.0.0.1 >nul`r`nexit /b %STUB_EXIT%`r`n")
        [System.IO.File]::WriteAllText($lcoop, "port = 27510`nname = Bo`n")      # (the game's own settings folder: the request goes beside it)
        $lreq = "$lhome\profile\squadala\session-request.ini"; $lclip = "$sk\launcher-clip.txt"; $lplayed = "$lf\Squadala files\played.txt"
        $env:OOT_COOP_LAUNCHER_UNSEEN = '1'; $env:OOT_COOP_LAUNCHER_STAMP_MS = '400'; $env:OOT_COOP_LAUNCHER_CLIP_FILE = $lclip
        $lsecret = 'KOKIRI-SECRET-77'
        function Invoke-LauncherFlow([string]$Arg, [string]$After, [int]$Seconds, [int]$Exit, [scriptblock]$Mid) {
            $env:OOT_COOP_LAUNCHER_GAME_AFTER = $After; $env:STUB_SECONDS = "$Seconds"; $env:STUB_EXIT = "$Exit"
            Remove-Item -LiteralPath $lreq, $lplayed -Force -ErrorAction SilentlyContinue
            $si = New-Object System.Diagnostics.ProcessStartInfo "$lf\Squadala.exe", $Arg
            $si.UseShellExecute = $false; $si.RedirectStandardOutput = $true; $si.CreateNoWindow = $true
            $p = [System.Diagnostics.Process]::Start($si)
            $made = @(); $texts = @(); $cmds = @(); $until = (Get-Date).AddSeconds($Seconds + 8); $t0 = Get-Date; $did = $false
            while (-not $p.HasExited -and (Get-Date) -lt $until) {
                $text = ''; try { if (Test-Path -LiteralPath $lreq) { $text = [System.IO.File]::ReadAllText($lreq) } } catch { }
                $m = ([regex]::Match($text, 'made = (\d+)')).Groups[1].Value
                if ($m -and $made -notcontains $m) { $made += $m; $texts += $text }
                if (-not $did -and ((Get-Date) - $t0).TotalSeconds -gt 1.5) {
                    $did = $true
                    $cmds = @(Get-CimInstance Win32_Process -ErrorAction SilentlyContinue | Where-Object { $_.CommandLine -and $_.CommandLine.Contains($lf) } | ForEach-Object { $_.CommandLine })
                    if ($Mid) { & $Mid }
                }
                Start-Sleep -Milliseconds 150
            }
            return @{ p = $p; alive = (-not $p.HasExited); made = $made; texts = $texts; cmds = $cmds; left = (Test-Path -LiteralPath $lreq); started = (Read-File $lplayed) }
        }
        function Stop-LauncherFlow($R) { if (-not $R.p.HasExited) { try { $R.p.Kill() } catch { } }; [void]$R.p.WaitForExit(5000); $R.p.Dispose() }
        try {
            # Host, and the start fails: the request is there while the start runs, stamped anew, and gone after.
            [System.IO.File]::WriteAllText($lclip, 'what the player had copied')
            $lr = Invoke-LauncherFlow '--host -NoUpdate' '0' 4 1 $null
            Check ($lr.made.Count -ge 3 -and (($lr.texts | Where-Object { $_ -cne "request = 1`r`nmade = $(([regex]::Match($_, 'made = (\d+)')).Groups[1].Value)`r`naction = host`r`n" }) -eq $null) -and -not $lr.left -and -not $lr.alive -and $lr.started -match 'started -NoUpdate') "launcher request: Host writes request = 1, made, action = host, stamps it anew while the start runs ($($lr.made.Count) stamps) and deletes it when the start fails [left $($lr.left), alive $($lr.alive), $($lr.started)] [$($lr.texts[0] -replace '\r?\n', '|')]"
            Stop-LauncherFlow $lr
            # Join: the line goes over the clipboard only. Changed on the way: the request is gone before the game could take it.
            [System.IO.File]::WriteAllText($lclip, "$lsecret hostpass-$lsecret")
            $script:lmid = $null
            $lr = Invoke-LauncherFlow '--join' '1' 5 0 { [System.IO.File]::WriteAllText($lclip, 'something else'); Start-Sleep -Milliseconds 1500; $script:lmid = Test-Path -LiteralPath $lreq }
            Check ($lr.made.Count -ge 1 -and $script:lmid -eq $false -and -not $lr.left -and -not $lr.alive) "launcher request: a join whose clipboard changed while the game starts is taken back at once (no join of something else) [gone mid-start $script:lmid, left $($lr.left)]"
            Stop-LauncherFlow $lr
            [System.IO.File]::WriteAllText($lclip, "$lsecret hostpass-$lsecret")
            $lr = Invoke-LauncherFlow '--join' '1' 4 0 $null
            $lsaid = $lr.p.StandardOutput.ReadToEnd()
            Check ($lr.left -and -not $lr.alive -and (Read-File $lreq) -match '(?m)^action = join\r$') "launcher request: a join that starts leaves the request for the game and the window closes [left $($lr.left), alive $($lr.alive)]"
            Check ($lr.cmds.Count -ge 2 -and -not (($lr.cmds + $lr.texts + @($lsaid, $lr.started, (Read-File $lreq))) -join "`n").Contains($lsecret)) "launcher request: the code and the password are in no command line ($($lr.cmds.Count) seen), not in the request file and not in what the launcher prints"
            Stop-LauncherFlow $lr
            # Host with a game after: the window waits; once the game took the file it is never made again; the code the game
            # copies shows with Copy.
            [System.IO.File]::WriteAllText($lclip, 'what the player had copied')
            $lr = Invoke-LauncherFlow '--host' '1' 3 0 $null
            $lwait = "$($lr.alive) $($lr.left)"
            Remove-Item -LiteralPath $lreq -Force -ErrorAction SilentlyContinue; Start-Sleep -Milliseconds 1500
            $lremade = Test-Path -LiteralPath $lreq
            [System.IO.File]::WriteAllText($lclip, "$lsecret hostpass")
            $lline = $lr.p.StandardOutput.ReadLineAsync(); $lgot = if ($lline.Wait(8000)) { $lline.Result } else { '' }
            Check ($lwait -eq 'True True' -and -not $lremade -and -not $lr.p.HasExited -and $lgot -match '^Your game is hosting\. The code is on the clipboard' -and -not $lgot.Contains($lsecret)) "launcher request: a host waits for the game, never makes the request again once the game took it, and shows the game's code when it comes [waits $lwait, made again $lremade, said: $lgot]"
            Stop-LauncherFlow $lr
            # Trial of Courage: alone (action = trial) and with friends (action = host, mode = trial).
            $lr = Invoke-LauncherFlow '--trial' '1' 3 0 $null
            Check ($lr.left -and -not $lr.alive -and (Read-File $lreq) -match '^request = 1\r\nmade = \d+\r\naction = trial\r\n$') "launcher request: Trial of Courage alone asks action = trial and the window closes [$((Read-File $lreq) -replace '\r?\n', '|')]"
            Stop-LauncherFlow $lr
            $lr = Invoke-LauncherFlow '--host-trial' '0' 3 1 $null
            Check ($lr.made.Count -ge 2 -and (($lr.texts | Where-Object { $_ -notmatch '^request = 1\r\nmade = \d+\r\naction = host\r\nmode = trial\r\n$' }) -eq $null) -and -not $lr.left) "launcher request: Trial of Courage with friends asks action = host with mode = trial, each stamp too, deleted when the start fails [$($lr.texts[0] -replace '\r?\n', '|')]"
            Stop-LauncherFlow $lr
            # No settings folder of the game yet (never started): nothing is started, and it says what to do.
            $env:SQUADALA_HOME = "$lhome\none"
            Remove-Item -LiteralPath $lplayed -Force -ErrorAction SilentlyContinue
            $lr = Invoke-Launcher "$lf\Squadala.exe" '--host'
            Check ($lr[0] -eq 1 -and $lr[1] -match 'Press Play once, then host from here' -and -not (Test-Path -LiteralPath $lplayed)) "launcher request: before the game's first start Host starts nothing and says to press Play once [$($lr[0]): $($lr[1])]"
            $env:SQUADALA_HOME = $lhome
        } finally {
            Remove-Item -LiteralPath $lf, $lclip -Recurse -Force -ErrorAction SilentlyContinue
        }
    } finally {
        foreach ($n in $lenvHad.Keys) { [Environment]::SetEnvironmentVariable($n, $lenvHad[$n]) }
        if ($null -ne $loptHad) { [System.IO.File]::WriteAllBytes($lopt, $loptHad) } else { Remove-Item -LiteralPath $lopt -Force -ErrorAction SilentlyContinue }
        Remove-Item -LiteralPath $lhome, "$sk\launcher-shots" -Recurse -Force -ErrorAction SilentlyContinue
    }
    # design-launcher-exe-0144 P2: --print writes no launcher-ok.txt; any other start does (with this PC's id, a hash of its name: then
    # update.ps1 moves the kit's shortcuts and Steam entries to Squadala.exe). "Desktop shortcut" (--desktop-shortcut, no
    # window): Squadala.lnk -> Squadala.exe --play with its icon; another kit's Squadala.lnk stays. A temp desktop only.
    $lok = Join-Path $k 'launcher-ok.txt'
    Check (-not (Test-Path -LiteralPath $lok)) 'launcher P2: --print writes no launcher-ok.txt'
    $ldesk = Join-Path $sk 'p2-desktop'
    $env:OOT_COOP_DESKTOP = $ldesk
    try {
        $lsh = New-Object -ComObject WScript.Shell
        $lr = Invoke-Launcher $lexe '--desktop-shortcut'
        $ll = $lsh.CreateShortcut("$ldesk\Squadala.lnk")
        Check ($lr[0] -eq 0 -and $lr[1] -ieq "$ldesk\Squadala.lnk" -and $ll.TargetPath -ieq $lexe -and $ll.Arguments -eq '--play' -and $ll.IconLocation -ieq "$lexe,0" -and
            $ll.WorkingDirectory -ieq $lt) "launcher P2: Desktop shortcut makes Squadala.lnk -> Squadala.exe --play, its icon [$($lr[1]) | $($ll.TargetPath) $($ll.Arguments) $($ll.IconLocation)]"
        $pcSha = [System.Security.Cryptography.SHA256]::Create()
        $pcId = (($pcSha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes([Environment]::MachineName.ToUpperInvariant()))[0..7] | ForEach-Object { $_.ToString('x2') }) -join ''); $pcSha.Dispose()
        Check ((Read-File $lok) -match "(?m)^pc: $pcId\r?$" -and (Read-File $lok) -notmatch [regex]::Escape([Environment]::MachineName)) "launcher P2: a start writes launcher-ok.txt with this PC's id, never its name [$(Read-File $lok)]"
        $lr = Invoke-Launcher $lexe '--desktop-shortcut'
        Check ($lr[0] -eq 0 -and $lr[1] -ieq "$ldesk\Squadala.lnk" -and @(Get-ChildItem -LiteralPath $ldesk -Filter '*.lnk').Count -eq 1) 'launcher P2: pressed again -> the same one shortcut'
        Remove-Item -LiteralPath "$ldesk\Squadala.lnk" -Force
        $lo = $lsh.CreateShortcut("$ldesk\Squadala.lnk"); $lo.TargetPath = "$sk\elsewhere\Squadala.exe"; $lo.Save()
        $lr = Invoke-Launcher $lexe '--desktop-shortcut'
        Check ($lr[0] -eq 0 -and $lr[1] -ieq "$ldesk\Squadala ($(Split-Path -Leaf $lt)).lnk" -and $lsh.CreateShortcut("$ldesk\Squadala.lnk").TargetPath -ieq "$sk\elsewhere\Squadala.exe" -and
            $lsh.CreateShortcut($lr[1]).TargetPath -ieq $lexe) "launcher P2: another kit's Squadala.lnk stays; this kit's is ""Squadala (<kit folder>)"" [$($lr[1])]"
    } finally {
        Remove-Item env:OOT_COOP_DESKTOP -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath $ldesk, $lok -Recurse -Force -ErrorAction SilentlyContinue
    }
    # Play runs hidden (owner 12-17): the start's console starts hidden (OOT_COOP_CONSOLE_HIDDEN=1), the launcher window
    # stays until the start ends. A question shows the console: Read-Host of a script with console-mode.ps1 at once, any
    # other one (here [Console]::ReadKey) by the launcher once the start sits still for 8 s; so nothing waits hidden.
    Copy-KitFile (Join-Path $kitSrc 'scripts\console-mode.ps1') (Join-Path $k 'scripts\console-mode.ps1')
    . (Join-Path $kitSrc 'scripts\console-mode.ps1')
    $lnative = Get-KitConsoleNative
    Check (-not (Show-KitConsole) -and (Get-Command Read-Host).CommandType -eq 'Function') 'hidden console: Show-KitConsole does nothing without OOT_COOP_CONSOLE_HIDDEN; Read-Host goes through it'
    $playStub = [System.IO.File]::ReadAllText("$k\scripts\play.ps1")
    function Stop-LauncherStart {
        Get-CimInstance Win32_Process -ErrorAction SilentlyContinue | Where-Object { $_.Name -in 'cmd.exe', 'powershell.exe' -and $_.CommandLine -and $_.CommandLine.Contains($lt) } |
            ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    }
    function Invoke-LauncherPlay([string]$Ask) {
        Remove-Item -LiteralPath "$k\played.txt", "$k\console.txt" -Force -ErrorAction SilentlyContinue
        if ($Ask) {
            Write-File "$k\scripts\play.ps1" ("param([string]`$Mode, [switch]`$Hookshot, [switch]`$NoUpdate)`r`n. (Join-Path `$PSScriptRoot 'console-mode.ps1')`r`n" +
                "[System.IO.File]::WriteAllText((Join-Path (Split-Path -Parent `$PSScriptRoot) 'console.txt'), `"`$((Get-KitConsoleWindow).ToInt64())`")`r`n$Ask`r`nexit 0`r`n")
        } else { Write-File "$k\scripts\play.ps1" $playStub }
        Set-StartEnv $true
        try { $p = Start-Process -FilePath $lexe -ArgumentList '--play', '-NoUpdate' -PassThru } finally { Set-StartEnv $false }
        return $p
    }
    function Wait-LauncherFile([string]$Path, [int]$Seconds) {
        $until = (Get-Date).AddSeconds($Seconds)
        while (-not (Test-Path -LiteralPath $Path) -and (Get-Date) -lt $until) { Start-Sleep -Milliseconds 200 }
        return (Test-Path -LiteralPath $Path)
    }
    function Wait-LauncherVisible([IntPtr]$H, [int]$Seconds) {
        $until = (Get-Date).AddSeconds($Seconds)
        while (-not $lnative::IsWindowVisible($H) -and (Get-Date) -lt $until) { Start-Sleep -Milliseconds 200 }
        return [bool]$lnative::IsWindowVisible($H)
    }
    try {
        $lp = Invoke-LauncherPlay ''
        $ok = Wait-LauncherFile "$k\played.txt" 90
        $ended = $lp.WaitForExit(30000)
        Check ($ok -and $ended -and $lp.ExitCode -eq 0 -and (Read-File "$k\played.txt") -eq "choose True True $k") "launcher: Squadala.exe --play -NoUpdate runs Start Squadala.bat to play.ps1, then closes [$(Read-File "$k\played.txt")]"
        # A question the scripts do not show themselves: hidden at first, shown by the launcher, never waiting hidden.
        $lp = Invoke-LauncherPlay '[void][Console]::ReadKey($true)'
        $h = if (Wait-LauncherFile "$k\console.txt" 90) { [IntPtr][long](Read-File "$k\console.txt") } else { [IntPtr]::Zero }
        $hidden0 = $h -ne [IntPtr]::Zero -and -not $lnative::IsWindowVisible($h)
        $up = $h -ne [IntPtr]::Zero -and (Wait-LauncherVisible $h 40)
        Check ($hidden0 -and $up) "hidden console: the start runs hidden; a question waiting unseen is shown by the launcher (hidden at first: $hidden0, shown: $up)"
        Stop-LauncherStart
        Check ($lp.WaitForExit(20000)) 'hidden console: the launcher closes when the start ends'
        # Read-Host (console-mode.ps1 loaded, as start.ps1, play.ps1 and hookshot-build.ps1 do): shown at once.
        $lp = Invoke-LauncherPlay '[void](Read-Host ''A question'')'
        $h = if (Wait-LauncherFile "$k\console.txt" 90) { [IntPtr][long](Read-File "$k\console.txt") } else { [IntPtr]::Zero }
        $up = $h -ne [IntPtr]::Zero -and (Wait-LauncherVisible $h 5)
        Check $up 'hidden console: Read-Host shows the console at once (before the launcher''s 8 s)'
        Stop-LauncherStart
        [void]$lp.WaitForExit(20000)
    } finally {
        Stop-LauncherStart
        if ($lp -and -not $lp.HasExited) { Stop-Process -Id $lp.Id -Force -ErrorAction SilentlyContinue }
        Write-File "$k\scripts\play.ps1" $playStub
        Remove-Item -LiteralPath "$k\console.txt", "$k\scripts\console-mode.ps1" -Force -ErrorAction SilentlyContinue
        Remove-Item function:Read-Host -ErrorAction SilentlyContinue
    }
    Remove-Item -LiteralPath $lexe, "$lz\Squadala.exe" -Force -ErrorAction SilentlyContinue
    # (kit-friction review) a ' in the kit's path: the Windows checks get the folder from a variable, never in their code
    $ka = Join-Path $sk "kits\O'Brien's kit\Squadala files"
    New-StartKit $ka
    $r = Start-Kit $ka
    Check ($r[0] -eq 0 -and (Read-File "$ka\played.txt") -eq "choose True True $ka" -and (Test-Path -LiteralPath "$ka\logs\windows-checks.txt") -and $r[1] -notmatch 'Unexpected token') "start: a kit path with an apostrophe starts, the Windows checks ran [$($r[1])]"
    Remove-Item -LiteralPath (TopOf $ka) -Recurse -Force -ErrorAction SilentlyContinue
    # The 80-letter limit on both sides, measured on the TOP the player picked (as up to 0.13.x; the home is 15 deeper):
    # a top of exactly 80 starts with no copy offer, 81 is 'long' (answer no: no copy, says where to move it).
    $lim = Join-Path $sk 'lim'
    $pad = 80 - $lim.Length - 1
    if ($pad -lt 1) { Check $false "start: the test base $sk is too long for the 80-letter limit cases" } else {
        $t80 = Join-Path $lim ('k' * $pad); $k80 = Join-Path $t80 'Squadala files'
        New-StartKit $k80
        $r = Start-Kit $k80
        Check ($t80.Length -eq 80 -and $r[0] -eq 0 -and (Read-File "$k80\played.txt") -eq "choose True True $k80" -and $r[1] -notmatch 'too long') "start: a top of exactly 80 letters (home $($k80.Length)) starts, no copy offer [$($r[1])]"
        Remove-Item -LiteralPath $t80 -Recurse -Force -ErrorAction SilentlyContinue
        $t81 = Join-Path $lim ('k' * ($pad + 1)); $k81 = Join-Path $t81 'Squadala files'
        New-StartKit $k81
        $r = Start-Kit $k81 'n'
        Check ($t81.Length -eq 81 -and $r[0] -ne 0 -and $r[1] -match 'too long for the game build' -and $r[1] -match 'Move this kit folder' -and -not (Test-Path -LiteralPath "$k81\played.txt")) "start: a top of 81 letters is too long, answer no: no copy, says where to move it [$($r[1])]"
        Remove-Item -LiteralPath $lim -Recurse -Force -ErrorAction SilentlyContinue
    }
    # A desktop shortcut to another kit is moved to the kit started last; its name up to v0.11.2 ("Play OoT Co-op",
    # to "Start OoT Co-op.bat") becomes "Play Squadala".
    $sh = New-Object -ComObject WScript.Shell
    $l = $sh.CreateShortcut("$sk\desk\Play OoT Co-op.lnk"); $l.TargetPath = "$old\Start OoT Co-op.bat"; $l.Save()
    [void](Start-Kit $k)
    Check (-not (Test-Path -LiteralPath "$sk\desk\Play OoT Co-op.lnk") -and (Test-Path -LiteralPath "$sk\desk\Play Squadala.lnk")) 'start: the old desktop shortcut "Play OoT Co-op" is now "Play Squadala"'
    Check ($sh.CreateShortcut("$sk\desk\Play Squadala.lnk").TargetPath -ieq "$(TopOf $k)\Start Squadala.bat") 'start: the desktop shortcut follows the kit started last (the top of a clean kit)'
    $l = $sh.CreateShortcut("$sk\desk\Play Squadala.lnk"); $l.TargetPath = "$old\Start Squadala.bat"; $l.Save()
    [void](Start-Kit $k)
    Check ($sh.CreateShortcut("$sk\desk\Play Squadala.lnk").TargetPath -ieq "$(TopOf $k)\Start Squadala.bat") 'start: "Play Squadala" follows the kit started last too'
    Remove-Item -LiteralPath "$sk\desk\Play Squadala.lnk" -Force
    # Started from inside the zip (only the .bat unpacked to a temp folder): the .bat itself says so.
    $z = Join-Path $sk 'Temp1_oot-coop.zip'
    Copy-KitFile (Join-Path $kitSrc 'Start Squadala.bat') (Join-Path $z 'Start Squadala.bat')
    $r = Start-Kit $z
    Check ($r[0] -ne 0 -and $r[1] -match 'still inside its zip' -and $r[1] -match 'Extract All') "start: only the .bat (from an open zip): says unzip first [$($r[1])]"
    # The whole kit run from Windows' temp copy of the zip.
    $zk = Join-Path $tmpFor 'Temp1_oot-coop.zip\oot-coop\Squadala files'
    New-StartKit $zk
    $r = Start-Kit $zk
    Check ($r[0] -ne 0 -and $r[1] -match 'still inside its zip' -and -not (Test-Path "$zk\played.txt")) "start: the kit in TEMP: says unzip first, no game [$($r[1])]"
    # An antivirus took a kit file.
    Remove-Item -LiteralPath "$k\hookshot\vcruntime140.dll", "$k\played.txt"
    $r = Start-Kit $k
    Check ($r[0] -ne 0 -and $r[1] -match 'antivirus' -and $r[1] -match 'vcruntime140\.dll' -and -not (Test-Path "$k\played.txt")) "start: a kit file quarantined: says so, no game [$($r[1])]"
    Write-File "$k\hookshot\vcruntime140.dll" 'x'
    # No Visual C++ runtime anywhere (not in the kit; a test cannot take Windows' own away, so only when Windows has none).
    # The game an antivirus emptied: said, not built again.
    Write-File "$k\hookshot\game\coop-built-from.txt" 'stamp'
    $r = Start-Kit $k
    Check ($r[0] -ne 0 -and $r[1] -match 'antivirus' -and $r[1] -match 'longshot\.exe' -and $r[1] -match 'not built again') "start: the game's exe quarantined: says so [$($r[1])]"
    Remove-Item -LiteralPath "$k\hookshot\game" -Recurse
    # A second double-click while the first start is busy. The first start holds the lock until the test opens the gate
    # (OOT_TEST_PLAY_GATE), not for a fixed time: a slow PC or CI runner once let the first start end before the second
    # reached its lock, and the second then started (a flaky FAIL, not a launcher bug).
    Remove-Item -LiteralPath "$k\played.txt" -ErrorAction SilentlyContinue
    $gate = Join-Path $sk 'play-gate.txt'
    Remove-Item -LiteralPath $gate -ErrorAction SilentlyContinue
    $env:OOT_TEST_PLAY_GATE = $gate
    Set-StartEnv $true
    try { $first = Start-Process -FilePath $ps -PassThru -WindowStyle Hidden -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$k\scripts\start.ps1`"", '-NoUpdate') }
    finally { Set-StartEnv $false; Remove-Item env:OOT_TEST_PLAY_GATE }
    [void]$first.Handle   # (kept now, so ExitCode is there after the process ends)
    try {
        # (played.txt: the first start is in play.ps1, so it holds the lock; it holds it until the gate opens)
        $until = (Get-Date).AddSeconds(60)
        while (-not (Test-Path -LiteralPath "$k\played.txt") -and -not $first.HasExited -and (Get-Date) -lt $until) { Start-Sleep -Milliseconds 50 }
        $firstIn = (Test-Path -LiteralPath "$k\played.txt") -and -not $first.HasExited
        Check $firstIn 'start: the first start reached the game and holds the start lock'
        if ($firstIn) {
            $r = Start-Kit $k
            Check ($r[0] -ne 0 -and $r[1] -match 'already starting in another window') "start: a double start is refused while the first runs [$($r[1])]"
        }
    } finally {
        Write-File $gate 'open'
        $ended = $first.WaitForExit(60000)
        if (-not $ended) { try { $first.Kill() } catch { } }
    }
    Check ($ended -and $first.ExitCode -eq 0) 'start: the first start ends normally once its game ends'
    $r = Start-Kit $k
    Check ($r[0] -eq 0) "start: after the first window ends, a start works again [$($r[1])]"
    # A folder the build cannot use (letters outside ASCII), no game yet: asked once; no -> what to do, no game.
    $uk = Join-Path $sk "kits\Zelda $([char]0x00DC)ber\Squadala files"
    New-StartKit $uk
    $r = Start-Kit $uk 'n'
    Check ($r[0] -ne 0 -and $r[1] -match 'letters the game build cannot handle' -and $r[1] -match 'yourself' -and -not (Test-Path "$uk\played.txt")) "start: a unicode path, answer no: says where to move it [$($r[1])]"
    # A game built there already: no question (it works there).
    Write-File "$uk\hookshot\game\bin\longshot.exe" 'x'; Write-File "$uk\hookshot\game\bin\hookshot_coop.dll" 'x'
    $r = Start-Kit $uk
    Check ($r[0] -eq 0 -and (Test-Path "$uk\played.txt")) "start: a unicode path with the game built: starts [$($r[1])]"
} finally {
    Remove-Item -LiteralPath $sk -Recurse -Force -ErrorAction SilentlyContinue
}
# The one entry point: one command line (an update may replace it while it runs); the kit README is ten lines at most.
$startLine = @(Get-Content (Join-Path $kitSrc 'Start Squadala.bat') | Where-Object { $_ -and $_ -notmatch '^(@echo off|rem )' })
Check ($startLine.Count -eq 1 -and $startLine[0] -match 'scripts\\start\.ps1" %\*' -and $startLine[0] -match '& exit /b 0$') 'Start Squadala.bat: start.ps1, one line'
Check (-not (Test-Path -LiteralPath (Join-Path $kitSrc 'Start OoT Co-op.bat'))) 'one start file: no Start OoT Co-op.bat (its old name, up to v0.11.3) in the kit'
Check (@(Get-Content (Join-Path $kitSrc 'Tools\README.txt')).Count -le 10) 'README.txt: ten lines at most'
# The new launcher is one command line too (the update may replace it while it runs).
$last = @(Get-Content (Join-Path $kitSrc 'Play-OoT-Coop.bat') | Where-Object { $_ -and $_ -notmatch '^(@echo off|rem )' })
Check ($last.Count -eq 1 -and $last[0] -match 'play\.ps1" choose -Hookshot' -and $last[0] -match '& exit /b$') 'Play-OoT-Coop.bat: play.ps1 choose -Hookshot, one line'

# tools-move (a 0.10.1 player: "Access to the path '...\hookshot\tools.new' is denied" on the first build): a file
# in the folder still held (antivirus, Explorer, a python.exe just ended) -> tried again, then robocopy /MOVE
$mv = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-move-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
try {
    Write-File "$mv\tools.new\python\python.exe" 'stub'
    Write-File "$mv\tools.new\nx2\make_game.py" 'x'
    $script:held = [System.IO.File]::Open("$mv\tools.new\python\python.exe", 'Open', 'Read', 'Read')
    $script:waits = 0
    $why = Move-KitFolderRetry "$mv\tools.new" "$mv\tools" 10 100 { $script:waits++; if ($script:waits -eq 2) { $script:held.Dispose() } }
    Check ($why -eq '' -and $script:waits -ge 2 -and $script:waits -lt 20 -and (Test-Path "$mv\tools\nx2\make_game.py") -and -not (Test-Path "$mv\tools.new")) "tools-move: a file held for a moment -> tried again, then moved [$why, waits $script:waits]"
    Remove-Item -LiteralPath "$mv\tools" -Recurse -Force
    Write-File "$mv\tools.new\python\python.exe" 'stub'
    Write-File "$mv\tools.new\nx2\make_game.py" 'x'
    $script:held = [System.IO.File]::Open("$mv\tools.new\python\python.exe", 'Open', 'Read', 'Read')
    try {
        $why = Move-KitFolderRetry "$mv\tools.new" "$mv\tools" 1 100
        Check ($why -eq '' -and (Test-Path "$mv\tools\nx2\make_game.py") -and (Read-File "$mv\tools\python\python.exe") -eq 'stub') "tools-move: held the whole time -> robocopy /MOVE copies it all [$why]"
        $why = Remove-KitFolderRetry "$mv\tools.new" 1 100
        Check ([bool]$why) "tools-move: a folder that stays held -> why, not a crash [$why]"
    } finally { $script:held.Dispose() }
    Check ((Remove-KitFolderRetry "$mv\tools.new" 5 100) -eq '' -and -not (Test-Path "$mv\tools.new")) 'tools-move: let go -> removed'
    Check ((Remove-KitFolderRetry "$mv\none" 1 100) -eq '') 'tools-move: nothing to remove -> fine'
} finally {
    Remove-Item -LiteralPath $mv -Recurse -Force -ErrorAction SilentlyContinue
}
# kit-friction: what Windows itself may block (windows-checks.ps1, run as "Start Squadala.bat" runs it: its text through
# powershell -Command), with stand-ins for Smart App Control, the language mode, the policy, the Code Integrity log and
# controlled folder access. And a Longshot of the player's own: its saves, its downloads, its version.
$wk = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-wc-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$wcVars = 'OOT_COOP_WC_SAC', 'OOT_COOP_WC_MODE', 'OOT_COOP_WC_POLICY', 'OOT_COOP_WC_CI', 'OOT_COOP_WC_MP', 'OOT_COOP_WC_CFA', 'OOT_COOP_WC_WRITE'
function Invoke-Wc([string]$Kit, [hashtable]$Vars = @{}, [switch]$Constrained) {
    foreach ($v in $wcVars) { Remove-Item "env:$v" -ErrorAction SilentlyContinue }
    foreach ($n in $Vars.Keys) { Set-Item "env:$n" $Vars[$n] }
    $pre = if ($Constrained) { "`$ExecutionContext.SessionState.LanguageMode = 'ConstrainedLanguage'; " } else { '' }
    $cmd = "$pre`$k='$Kit\'; iex (Get-Content -Raw -LiteralPath (Join-Path `$k 'scripts\windows-checks.ps1')); exit 0"
    $ErrorActionPreference = 'Continue'
    try { $o = (& powershell -NoProfile -ExecutionPolicy Bypass -Command $cmd 2>&1) -join '|'; $c = $LASTEXITCODE }
    finally { $ErrorActionPreference = 'Stop'; foreach ($v in $wcVars) { Remove-Item "env:$v" -ErrorAction SilentlyContinue } }
    return @($c, $o)
}
try {
    $wkit = Join-Path $wk 'OoT Co-op'
    Copy-KitFile (Join-Path $kitSrc 'scripts\windows-checks.ps1') "$wkit\scripts\windows-checks.ps1"
    Write-File "$wkit\Start Squadala.bat" '@echo off'
    Write-File "$wkit\scripts\start.ps1" '#'
    Write-File "$wkit\hookshot\game\bin\big.dll" 'built here'
    foreach ($f in "$wkit\Start Squadala.bat", "$wkit\scripts\start.ps1", "$wkit\hookshot\game\bin\big.dll") {
        Set-Content -LiteralPath $f -Stream 'Zone.Identifier' -Value "[ZoneTransfer]`r`nZoneId=3"
    }
    $marked = { param($f) [bool](Get-Item -LiteralPath $f -Stream 'Zone.Identifier' -ErrorAction SilentlyContinue) }
    $r = Invoke-Wc $wkit
    Check ($r[0] -eq 0 -and $r[1] -match "Took Windows' 'downloaded from the internet' mark off" -and -not (& $marked "$wkit\scripts\start.ps1") -and
        -not (& $marked "$wkit\Start Squadala.bat")) "windows checks: the kit's own files lose the internet mark, the start goes on [$($r[1])]"
    Check (& $marked "$wkit\hookshot\game\bin\big.dll") 'windows checks: the built game''s files are not walked'
    $log = Read-File "$wkit\logs\windows-checks.txt"
    Check ($log -match 'internet mark: 2 file' -and $log -match 'language mode: FullLanguage' -and $log -match 'smart app control: off') "windows checks: logs\windows-checks.txt says what was found [$log]"
    $r = Invoke-Wc $wkit
    Check ($r[0] -eq 0 -and $r[1] -notmatch 'mark') "windows checks: unmarked: nothing said [$($r[1])]"
    $r = Invoke-Wc $wkit -Constrained -Vars @{ OOT_COOP_WC_SAC = 'on' }
    Check ($r[0] -eq 1 -and $r[1] -match 'Smart App Control is blocking this kit''s PowerShell scripts' -and $r[1] -match 'Smart App Control settings > Off' -and
        $r[1] -match 'cannot turn Smart App Control back on' -and $r[1] -notmatch 'Exception|error') "windows checks: real Constrained Language mode with Smart App Control on: stops and says why [$($r[1])]"
    $r = Invoke-Wc $wkit -Vars @{ OOT_COOP_WC_MODE = 'ConstrainedLanguage' }
    Check ($r[0] -eq 1 -and $r[1] -match 'AppLocker or WDAC') "windows checks: locked without Smart App Control: a policy of the PC [$($r[1])]"
    $r = Invoke-Wc $wkit -Vars @{ OOT_COOP_WC_POLICY = 'AllSigned' }
    Check ($r[0] -eq 1 -and $r[1] -match 'Group Policy .* AllSigned') "windows checks: a Group Policy AllSigned stops the start [$($r[1])]"
    $r = Invoke-Wc $wkit -Vars @{ OOT_COOP_WC_POLICY = 'RemoteSigned' }
    Check ($r[0] -eq 0) "windows checks: RemoteSigned by policy goes on (the kit's files are unmarked) [$($r[1])]"
    $dev = $wkit.Substring(2)
    $r = Invoke-Wc $wkit -Vars @{ OOT_COOP_WC_SAC = 'on'; OOT_COOP_WC_CI = "Code Integrity determined that a process (\Device\HarddiskVolume3$dev\hookshot\game\bin\longshot.exe) attempted to load \Device\HarddiskVolume3$dev\hookshot\game\bin\hookshot_coop.dll that did not meet the requirements.|Another (\Device\HarddiskVolume3\Windows\x.dll)" }
    Check ($r[0] -eq 0 -and $r[1] -match 'Smart App Control blocked hookshot\\game\\bin\\hookshot_coop\.dll of this kit\.' -and (Read-File "$wkit\logs\windows-checks.txt") -match 'blocked by code integrity: hookshot\\game\\bin\\hookshot_coop\.dll') "windows checks: the file Smart App Control blocked is named, from the Code Integrity log [$($r[1])]"
    # Defender took a file of the kit's game (Velvet 2026-11-19: tools\ootrr\ootrr.exe gone on every start): named
    # kit-relative in the log and said, with how to allow it; another folder's detection is not this kit's.
    $r = Invoke-Wc $wkit -Vars @{ OOT_COOP_WC_MP = "file:_\\?\$wkit\hookshot\game\tools\ootrr\ootrr.exe|file:_C:\Elsewhere\x.exe" }   # (\\?\: review-0116-j N2)
    Check ($r[0] -eq 0 -and $r[1] -match 'Microsoft Defender took hookshot\\game\\tools\\ootrr\\ootrr\.exe of this kit' -and $r[1] -match 'Protection history' -and
           (Read-File "$wkit\logs\windows-checks.txt") -match 'defender detections in the kit: hookshot\\game\\tools\\ootrr\\ootrr\.exe' -and
           (Read-File "$wkit\logs\windows-checks.txt") -notmatch 'Elsewhere') "windows checks: a Defender detection in the kit is named and said [$($r[1])]"
    $r = Invoke-Wc $wkit -Vars @{ OOT_COOP_WC_SAC = 'on' }
    Check ($r[0] -eq 0 -and $r[1] -match 'Smart App Control is on\. It may block') "windows checks: Smart App Control on, nothing blocked yet: said, goes on [$($r[1])]"
    $r = Invoke-Wc $wkit -Vars @{ OOT_COOP_WC_WRITE = 'Access to the path is denied.'; OOT_COOP_WC_CFA = '1' }
    Check ($r[0] -eq 1 -and $r[1] -match 'refused to let PowerShell write in this kit''s folder \(access denied\)' -and $r[1] -match 'Allow an app through Controlled folder access' -and
        (Read-File "$wkit\logs\windows-checks.txt") -match 'write test in the kit folder: access denied' -and (Read-File "$wkit\logs\windows-checks.txt") -match 'controlled folder access: on') "windows checks: access denied with controlled folder access on: stops, says how to allow it [$($r[1])]"
    $r = Invoke-Wc $wkit -Vars @{ OOT_COOP_WC_WRITE = 'Access to the path is denied.'; OOT_COOP_WC_CFA = '0' }
    Check ($r[0] -eq 1 -and $r[1] -match 'Another antivirus') "windows checks: access denied without it: another antivirus or the folder [$($r[1])]"
    Check ((Read-File "$wkit\logs\windows-checks.txt") -match 'execution policies: .*MachinePolicy=') 'windows checks: every execution policy scope is logged'
    $keepProfile = $env:USERPROFILE
    $env:USERPROFILE = $wk
    Copy-KitFile (Join-Path $kitSrc 'scripts\windows-checks.ps1') "$wk\Documents\kit\scripts\windows-checks.ps1"
    try { $r = Invoke-Wc "$wk\Documents\kit" -Vars @{ OOT_COOP_WC_CFA = '1' } } finally { $env:USERPROFILE = $keepProfile }
    Check ($r[0] -eq 0 -and $r[1] -match 'Controlled folder access .* protects .*Documents') "windows checks: a kit under Documents with controlled folder access on is told to move [$($r[1])]"
    Check ((Read-File "$wk\Documents\kit\logs\windows-checks.txt") -match 'controlled folder access over the kit: Documents' -and (Read-File "$wk\Documents\kit\logs\windows-checks.txt") -notmatch [regex]::Escape($wk)) 'windows checks: the log names the folder, not the user''s path'

    # A Longshot of the player's own (Get-KitLongshot*, Copy-KitLongshot*)
    $ls = Join-Path $wk 'Longshot\v3.0.0-rc.3'
    $lsHome = Join-Path $wk 'LsHome'
    Write-File "$ls\longshot.exe" 'launcher'
    Write-File "$ls\bin\image.bin" 'image'
    Write-File "$ls\longshot_version.txt" "version=v3.0.0-rc.3`nbuilder=$lsHome\versions\v3.0.0-rc.3\LongshotBuilder\LongshotBuilder.exe`n"
    $acct = '5a3c9e1f0b7d24680000000000000001'
    Write-File "$ls\bin\user\save\$acct\slot_00\progress.sav" 'MINE0'
    Write-File "$ls\bin\user\save\$acct\slot_01\progress.sav" 'MINE1'
    Write-File "$ls\bin\user\save\$acct\account.sav" 'ACCT'
    Write-File "$ls\bin\user\save\$acct-coop\slot_00\progress.sav" 'GUEST'
    Write-File "$lsHome\versions\current.txt" "v3.0.0-rc.3`n"
    Write-File "$lsHome\downloads\$('ab' * 32).zip" 'ZIP'
    Check ((Get-KitLongshotImageDir $ls) -eq "$ls\bin") 'longshot: a builder''s game folder: its image is in bin\'
    Check ((Get-KitLongshotImageDir $wk) -eq '') 'longshot: no image.bin: no Longshot game'
    $noDrive = [char[]](68..90) | Where-Object { -not (Get-PSDrive -Name "$_" -PSProvider FileSystem -ErrorAction SilentlyContinue) } | Select-Object -First 1
    if ($noDrive) {
        $threw = ''; $r = 'x'; $i = 'x'
        try { $r = Get-KitLongshotImageDir "$($noDrive):\Longshot";  } catch { $threw = $_.Exception.Message }
    }
    $zipTo = "$wk\kitdl\llvm-mingw-abababababab.zip"
    $ours = "$wk\coop-game\bin"
    Write-File "$ours\user\save\$acct\slot_01\progress.sav" 'COOP1'
    Check (-not (Test-Path "$ours\user\save\$acct-coop") -and (Read-File "$ls\bin\user\save\$acct\slot_01\progress.sav") -eq 'MINE1') 'longshot saves: guest folders stay behind, the player''s own saves unchanged'
} finally {
    foreach ($v in $wcVars) { Remove-Item "env:$v" -ErrorAction SilentlyContinue }
    Remove-Item -LiteralPath $wk -Recurse -Force -ErrorAction SilentlyContinue
}

# kit-mirror (0.11.1): Get-KitDownload tries each URL several times, then curl.exe, then the co-op mirror, and never keeps a
# file whose SHA-256 differs. Invoke-KitFetch is replaced in a child scope by a fake that logs each try and fails as told.
$dl = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-dl-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Force -Path $dl | Out-Null
try {
    $good = Join-Path $dl 'good.bin'; Write-File $good 'the pinned file'
    $goodSha = (Get-FileHash -LiteralPath $good -Algorithm SHA256).Hash.ToLowerInvariant()
    $feed = 'file:///' + ($dl -replace '\\', '/')
    & {
        $script:tries = @()
        # fail: host -> 'all' (always), 'web' (Invoke-WebRequest only), 'bad' (a wrong file)
        $script:fail = @{}
        function Invoke-KitFetch([string]$Url, [string]$Out, [string]$Method) {
            $h = Get-KitUrlHost $Url
            $script:tries += "$h/$Method"
            $how = $script:fail[$h]
            if ($how -eq 'all' -or ($how -eq 'web' -and $Method -eq 'web')) { throw 'The underlying connection was closed: An unexpected error occurred on a send.' }
            if ($how -eq 'gone') { throw 'curl.exe: curl: (22) The requested URL returned error: 404 (exit 22)' }
            if ($how -eq 'bad') { Write-File $Out 'something else'; return }
            # (fix-kit-download-part-race-0151) 'vanish': a try that "works" but leaves no file (once); 'other': another
            # window puts the pinned file in place and removes this one's .part while this try runs
            if ($how -eq 'vanish') { $script:fail[$h] = ''; return }
            if ($how -eq 'other') { Copy-Item -LiteralPath $good -Destination ($Out -replace '\.\d+\.part$', ''); throw "Cannot find path '$Out' because it does not exist." }
            if ($how -eq 'half') {
                if (-not (Test-Path -LiteralPath $Out)) { [IO.File]::WriteAllText($Out, 'the pinned'); throw 'The operation has timed out.' }
                [IO.File]::AppendAllText($Out, ' file'); return
            }
            Copy-Item -LiteralPath $good -Destination $Out
        }
        function Reset-Dl { $script:tries = @(); $script:fail = @{}; $script:KitBadHosts = @{}; Remove-Item -LiteralPath "$dl\out.bin" -Force -ErrorAction SilentlyContinue }

        Reset-Dl
        $r = Get-KitDownload @('https://a.example/f') "$dl\out.bin" $goodSha @() 4 0
        Check ($r -eq '' -and ($script:tries -join ',') -eq 'a.example/web' -and (Test-Path "$dl\out.bin")) "download: a working host, one try [$r $($script:tries -join ',')]"
        $r = Get-KitDownload @('https://a.example/f') "$dl\out.bin" $goodSha.ToUpperInvariant() @() 4 0
        Check ($r -eq '' -and $script:tries.Count -eq 1) 'download: a file already there with the right SHA-256 is not fetched again'

        Reset-Dl; $script:fail['a.example'] = 'web'
        $r = Get-KitDownload @('https://a.example/f') "$dl\out.bin" $goodSha @() 4 0
        Check ($r -eq '' -and ($script:tries -join ',') -eq 'a.example/web,a.example/web,a.example/web,a.example/web,a.example/curl') "download: 4 tries, then curl.exe [$($script:tries -join ',')]"

        Reset-Dl; $script:fail['a.example'] = 'all'; $script:fail['b.example'] = 'all'
        $r = Get-KitDownload @('https://a.example/f', 'https://b.example/f') "$dl\out.bin" $goodSha @('https://mirror.example/f') 2 0
        Check ($r -eq '' -and ($script:tries -join ',') -eq 'a.example/web,a.example/web,a.example/curl,b.example/web,b.example/web,b.example/curl,mirror.example/web') "download: every URL, then the mirror [$($script:tries -join ',')]"
        $before = $script:tries.Count
        Remove-Item -LiteralPath "$dl\out.bin" -Force
        $r = Get-KitDownload @('https://a.example/g') "$dl\out.bin" $goodSha @('https://mirror.example/g') 2 0
        Check ($r -eq '' -and ($script:tries[$before..($script:tries.Count - 1)] -join ',') -eq 'a.example/web,mirror.example/web') "download: a host that failed every try gets one try next time [$($script:tries -join ',')]"

        Reset-Dl; $script:fail['a.example'] = 'bad'
        $r = Get-KitDownload @('https://a.example/f') "$dl\out.bin" $goodSha @('https://mirror.example/f') 4 0
        Check ($r -eq '' -and (Read-File "$dl\out.bin") -eq 'the pinned file' -and ($script:tries -join ',') -eq 'a.example/web,mirror.example/web') "download: a wrong file is thrown away and the mirror's taken [$($script:tries -join ',')]"
        Reset-Dl; $script:fail['a.example'] = 'bad'; $script:fail['mirror.example'] = 'bad'
        $r = Get-KitDownload @('https://a.example/f') "$dl\out.bin" $goodSha @('https://mirror.example/f') 4 0
        Check ($r -match 'a\.example: .*SHA-256 differs' -and $r -match 'mirror\.example: .*SHA-256 differs' -and -not (Test-Path "$dl\out.bin") -and -not (Test-Path "$dl\out.bin.part")) "download: wrong files everywhere: nothing kept, each host named [$r]"

        Reset-Dl; $script:fail['a.example'] = 'gone'
        $r = Get-KitDownload @('https://a.example/f') "$dl\out.bin" $goodSha @('https://mirror.example/f') 4 0
        Check ($r -eq '' -and ($script:tries -join ',') -eq 'a.example/web,mirror.example/web' -and -not $script:KitBadHosts['a.example']) "download: a 404 is not asked again, and its host is not marked bad [$($script:tries -join ',')]"
        Check (-not (Test-KitGoneError ([Exception]::new('curl.exe: curl: (35) schannel: failed to receive handshake (exit 35)')))) 'download: a TLS error is no 404'

        Reset-Dl; $script:fail['a.example'] = 'all'; $script:fail['mirror.example'] = 'all'
        $r = Get-KitDownload @('https://a.example/f') "$dl\out.bin" $goodSha @('https://mirror.example/f') 2 0
        Check ($r -match '^a\.example: The underlying connection' -and $r -match '; mirror\.example: ') "download: everything failed: each host and why [$r]"

        # (review-kit-mirror 4) the mirror shares github.com with upstream URLs: a "bad" github.com still gets the mirror's full round
        Reset-Dl; $script:fail['gh.example'] = 'all'
        $r = Get-KitDownload @('https://gh.example/upstream') "$dl\out.bin" $goodSha @('https://gh.example/mirror') 2 0
        Check (($script:tries -join ',') -eq 'gh.example/web,gh.example/web,gh.example/curl,gh.example/web,gh.example/web,gh.example/curl') "download: the mirror gets every try even on a host that failed [$($script:tries -join ',')]"

        Reset-Dl
        Check ((Get-KitDownload @('https://a.example/f') "$dl\out.bin" '' @() 4 0) -match 'no SHA-256' -and $script:tries.Count -eq 0) 'download: nothing is fetched without a SHA-256 to check it against'

        # stall mode (mirror_longshot.ps1): a try that broke off leaves its .part, and the next try goes on from it
        Reset-Dl; $script:fail['a.example'] = 'half'; Remove-Item -LiteralPath "$dl\out.bin.part" -Force -ErrorAction SilentlyContinue
        $script:KitFetchStallSec = 30
        try { $r = Get-KitDownload @('https://a.example/f') "$dl\out.bin" $goodSha @() 4 0 } finally { $script:KitFetchStallSec = 0 }
        Check ($r -eq '' -and (Read-File "$dl\out.bin") -eq 'the pinned file' -and ($script:tries -join ',') -eq 'a.example/web,a.example/web') "download: stall mode keeps the .part between tries [$r $($script:tries -join ',')]"
        Reset-Dl; Write-File "$dl\out.bin.part" 'the pinned file'
        $script:KitFetchStallSec = 30
        try { $r = Get-KitDownload @('https://a.example/f') "$dl\out.bin" $goodSha @() 4 0 } finally { $script:KitFetchStallSec = 0 }
        Check ($r -eq '' -and $script:tries.Count -eq 0 -and (Read-File "$dl\out.bin") -eq 'the pinned file') "download: stall mode takes a whole, right .part without a try [$($script:tries -join ',')]"
        Reset-Dl; Write-File "$dl\out.bin.part" 'a leftover'
        $r = Get-KitDownload @('https://a.example/f') "$dl\out.bin" $goodSha @() 4 0
        Check ($r -eq '' -and (Read-File "$dl\out.bin") -eq 'the pinned file') 'download: without stall mode a leftover .part is not used'

        # fix-kit-download-part-race-0151 (row 1942): each process fetches into its own <To>.<pid>.part, a .part that is gone
        # is a failed try, a $To another window put in place is taken, and the .part files of gone processes are removed
        Reset-Dl; Remove-Item -LiteralPath "$dl\out.bin.part" -Force -ErrorAction SilentlyContinue
        Write-File "$dl\out.bin.4194300.part" 'a dead window''s'
        $r = Get-KitDownload @('https://a.example/f') "$dl\out.bin" $goodSha @() 4 0
        Check ($r -eq '' -and -not (Test-Path "$dl\out.bin.4194300.part") -and -not (Test-Path "$dl\out.bin.$PID.part") -and -not (Test-Path "$dl\out.bin.part")) "download race: its own .part, a dead process's .part removed [$r $(@(Get-ChildItem $dl -Filter 'out.bin*' | ForEach-Object Name) -join ',')]"
        Reset-Dl; $script:fail['a.example'] = 'vanish'
        $r = Get-KitDownload @('https://a.example/f') "$dl\out.bin" $goodSha @() 4 0
        Check ($r -eq '' -and ($script:tries -join ',') -eq 'a.example/web,a.example/web' -and (Read-File "$dl\out.bin") -eq 'the pinned file') "download race: a try that left no file is tried again, never a throw [$r $($script:tries -join ',')]"
        Reset-Dl; $script:fail['a.example'] = 'other'
        $r = Get-KitDownload @('https://a.example/f') "$dl\out.bin" $goodSha @() 4 0
        Check ($r -eq '' -and $script:tries.Count -eq 1 -and (Read-File "$dl\out.bin") -eq 'the pinned file') "download race: the file another window put in place is taken [$r $($script:tries -join ',')]"
        # two processes, one target, at the same time (two Squadala windows): both end with the pinned file, none throws
        Reset-Dl
        $race = Join-Path $dl 'race-child.ps1'
        [IO.File]::WriteAllText($race, @'
param([string]$KitPaths, [string]$To, [string]$Sha, [string]$Good)
$ErrorActionPreference = 'Stop'
. $KitPaths
function Invoke-KitFetch([string]$Url, [string]$Out, [string]$Method) {
    $b = [IO.File]::ReadAllText($Good)
    [IO.File]::WriteAllText($Out, $b.Substring(0, 5)); Start-Sleep -Milliseconds 1500; [IO.File]::AppendAllText($Out, $b.Substring(5))
}
try { $r = Get-KitDownload @('https://a.example/f') $To $Sha @() 2 0; "RESULT[$r]" } catch { "THREW[$($_.Exception.Message)]" }
'@)
        $kids = foreach ($k in 1, 2) {
            Start-Process -FilePath $ps -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$race`"", '-KitPaths', "`"$(Join-Path $kitSrc 'scripts\kit-paths.ps1')`"", '-To', "`"$dl\race.bin`"", '-Sha', $goodSha, '-Good', "`"$good`"") -RedirectStandardOutput "$dl\race-$k.txt" -WindowStyle Hidden -PassThru
        }
        foreach ($kid in $kids) { [void]$kid.WaitForExit(120000) }
        $outs = @(1, 2 | ForEach-Object { "$(Get-Content -LiteralPath "$dl\race-$_.txt" -Raw -ErrorAction SilentlyContinue)".Trim() })
        $left = @(Get-ChildItem -LiteralPath $dl -Filter 'race.bin*.part' -ErrorAction SilentlyContinue)
        Check (($outs | Where-Object { $_ -match 'RESULT\[\]' }).Count -eq 2 -and (Read-File "$dl\race.bin") -eq 'the pinned file' -and $left.Count -eq 0) "download race: two processes fetch one target at once, both get the pinned file [$($outs -join ' | ') left=$($left.Count)]"
    }
    # the real fetchers on file:// (Invoke-WebRequest and curl.exe), and a test-blocked host falling back to the mirror
    $script:KitBadHosts = @{}
    Invoke-KitFetch "$feed/good.bin" "$dl\web.bin" 'web'; Invoke-KitFetch "$feed/good.bin" "$dl\curl.bin" 'curl'
    Check ((Read-File "$dl\web.bin") -eq 'the pinned file' -and (Read-File "$dl\curl.bin") -eq 'the pinned file') 'download: Invoke-WebRequest and curl.exe both fetch'
    # (review-kit-mirror 2) Invoke-WebRequest -OutFile reads [ ] as wildcards: a kit folder named so still gets its file
    $br = Join-Path $dl 'kit [copy] (1)'; New-Item -ItemType Directory -Force -Path $br | Out-Null
    Invoke-KitFetch "$feed/good.bin" (Join-Path $br 'web.bin') 'web'; Invoke-KitFetch "$feed/good.bin" (Join-Path $br 'curl.bin') 'curl'
    Check ((Read-File (Join-Path $br 'web.bin')) -eq 'the pinned file' -and (Read-File (Join-Path $br 'curl.bin')) -eq 'the pinned file') 'download: a folder with [ ] in its name: both fetchers'
    $threw = ''; try { Invoke-KitFetch "$feed/missing.bin" "$dl\m.bin" 'curl' } catch { $threw = $_.Exception.Message }
    Check ($threw -match '^curl\.exe: ') "download: a failed curl.exe throws its own reason [$threw]"
    # stall mode on a real HTTP server (localhost): /stall sends half of what is asked and then nothing for 15 s; a try
    # fails after StallSec (2 s; curl.exe's speed is an average over about 5 s, so up to ~7 s there: still well before
    # the server's own reset), keeps its bytes, and the next try (Range) gets only the rest. Both fetchers.
    $big = Join-Path $dl 'big.bin'
    $rnd = New-Object byte[] (3MB); (New-Object Random 7).NextBytes($rnd); [IO.File]::WriteAllBytes($big, $rnd)
    $bigSha = (Get-FileHash -LiteralPath $big -Algorithm SHA256).Hash.ToLowerInvariant()
    $tcp = New-Object Net.Sockets.TcpListener([Net.IPAddress]::Loopback, 0); $tcp.Start(); $port = $tcp.LocalEndpoint.Port; $tcp.Stop()
    $ranges = [Collections.ArrayList]::Synchronized((New-Object Collections.ArrayList))
    $lis = New-Object Net.HttpListener; $lis.Prefixes.Add("http://localhost:$port/"); $lis.Start()
    $srv = [PowerShell]::Create().AddScript({
        param($l, $File, $Ranges)
        $bytes = [IO.File]::ReadAllBytes($File)
        while ($l.IsListening) {
            try { $c = $l.GetContext() } catch { break }
            $q = $c.Request; $r = $c.Response; $from = 0
            $rg = $q.Headers['Range']; [void]$Ranges.Add("$($q.Url.AbsolutePath) $rg")
            if ($rg -match '^bytes=(\d+)-$') { $from = [int]$Matches[1] }
            try {
                if ($from -ge $bytes.Length) { $r.StatusCode = 416; $r.Close(); continue }
                if ($from -gt 0) { $r.StatusCode = 206; $r.AddHeader('Content-Range', "bytes $from-$($bytes.Length - 1)/$($bytes.Length)") }
                $len = $bytes.Length - $from; $r.ContentLength64 = $len
                if ($q.Url.AbsolutePath -eq '/stall') {
                    $r.OutputStream.Write($bytes, $from, [int]($len / 2)); $r.OutputStream.Flush()
                    Start-Sleep -Seconds 15; $r.Abort(); continue
                }
                $r.OutputStream.Write($bytes, $from, $len); $r.Close()
            } catch { try { $r.Abort() } catch { } }
        }
    }).AddArgument($lis).AddArgument($big).AddArgument($ranges)
    $srvRun = $srv.BeginInvoke()
    try {
        $script:KitFetchStallSec = 2
        foreach ($m in 'web', 'curl') {
            $out = "$dl\stall-$m.bin.part"; $ranges.Clear()
            $t = [Diagnostics.Stopwatch]::StartNew(); $threw = ''
            try { Invoke-KitFetch "http://localhost:$port/stall" $out $m } catch { $threw = $_.Exception.Message }
            $part = if (Test-Path -LiteralPath $out) { (Get-Item -LiteralPath $out).Length } else { 0 }
            Check ($threw -and $t.Elapsed.TotalSeconds -lt $(if ($m -eq 'curl') { 12 } else { 7 }) -and $part -gt 0 -and $part -lt $rnd.Length) "download: stall mode ($m): a stuck connection fails in time and keeps its bytes [$([int]$t.Elapsed.TotalSeconds) s, $part bytes, $threw]"
            while ($t.Elapsed.TotalSeconds -lt 16) { Start-Sleep -Milliseconds 200 }   # (the one-request-at-a-time server is done with /stall)
            Invoke-KitFetch "http://localhost:$port/good" $out $m
            $sha = (Get-FileHash -LiteralPath $out -Algorithm SHA256).Hash.ToLowerInvariant()
            Check ($sha -eq $bigSha -and ($ranges -join '|') -match "/good bytes=$part-") "download: stall mode ($m): the next try asks only for the rest and the file is whole [$($ranges -join '|')]"
        }
        # (review-0140-o) a .part as long as the file but wrong: the server answers 416. The web fetch throws the .part
        # away itself; curl.exe -C - takes the 416 for "whole already" (exit 0), so Get-KitDownload sees the SHA-256
        # differ after a resumed try and starts again from 0. Both through Get-KitDownload (curl.exe forced in a scope).
        $wrong = New-Object byte[] ($rnd.Length)
        $out = "$dl\wrong-web.bin.part"; [IO.File]::WriteAllBytes($out, $wrong); $threw = ''
        try { Invoke-KitFetch "http://localhost:$port/good" $out 'web' } catch { $threw = $_.Exception.Message }
        Check ((-not (Test-Path -LiteralPath $out)) -and $threw -match '416') "download: stall mode (web): a whole but wrong .part (416) is thrown away [$threw]"
        $realFetch = ${function:Invoke-KitFetch}
        foreach ($m in 'web', 'curl') {
            $script:KitBadHosts = @{}
            [IO.File]::WriteAllBytes("$dl\wrong-$m.bin.part", $wrong)
            $r = & {
                if ($m -eq 'curl') { function Invoke-KitFetch([string]$Url, [string]$Out, [string]$Method) { & $realFetch $Url $Out 'curl' } }
                Get-KitDownload @("http://localhost:$port/good") "$dl\wrong-$m.bin" $bigSha @() 4 0
            }
            $ok = (Test-Path -LiteralPath "$dl\wrong-$m.bin") -and (Get-FileHash -LiteralPath "$dl\wrong-$m.bin" -Algorithm SHA256).Hash.ToLowerInvariant() -eq $bigSha
            Check ($r -eq '' -and $ok) "download: stall mode ($m): Get-KitDownload gets past a whole but wrong .part [$r]"
        }
    } finally {
        $script:KitFetchStallSec = 0
        $lis.Stop(); $lis.Close()
        try { [void]$srv.EndInvoke($srvRun) } catch { }
        $srv.Dispose()
    }
    $env:OOT_COOP_TEST_BLOCK_HOST = 'magicbean\.dev$'
    try { $r = Get-KitDownload @('https://git.magicbean.dev/MagicBeanDev/Longshot/releases/download/x/good.bin') "$dl\blocked.bin" $goodSha @("$feed/good.bin") 2 0 }
    finally { Remove-Item env:OOT_COOP_TEST_BLOCK_HOST -ErrorAction SilentlyContinue }
    Check ($r -eq '' -and (Read-File "$dl\blocked.bin") -eq 'the pinned file') "download: git.magicbean.dev blocked: the file comes from the mirror [$r]"
    $keepTls = [Net.ServicePointManager]::SecurityProtocol
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls11
    Set-KitTls
    $now = [Net.ServicePointManager]::SecurityProtocol
    Check (($now -band [Net.SecurityProtocolType]::Tls12) -and ($now -band [Net.SecurityProtocolType]::Tls11)) "download: Set-KitTls adds Tls12 to what is enabled, takes nothing away [$now]"
    [Net.ServicePointManager]::SecurityProtocol = $keepTls
} finally {
    Remove-Item -LiteralPath $dl -Recurse -Force -ErrorAction SilentlyContinue
}

# Original game on Longshot v4 (design-longshot4-p4 2.9 P-B): Sync-KitOriginalProfile (the 0.13 mods-list
# twin went with design-longshot4-install I6). Every other byte of the file kept; ours never switched; the saved ids back on at OFF.
$op = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-original-profile-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
try {
    $opProfile = Join-Path $op 'profile'
    $opHome = Join-Path $op 'squadala'
    New-Item -ItemType Directory -Force -Path $opProfile | Out-Null
    $opFile = Join-Path $opProfile 'profile.json'
    $opSaved = Join-Path $opHome 'coop-original.txt'
    $opText = "{ ""v"": 1, ""name"": ""Main"",`n  ""mods"": [ { ""id"": ""local/coop-puppet"", ""path"": ""mods/coop-puppet"", ""on"": true },`n" +
        "    { ""id"": ""local/grass"", ""path"": ""mods/grass"" , ""granted"": { ""on"": true } },`n" +
        "    { ""id"": ""owner/code"", ""version"": ""1.0.0"", ""hash"": ""abcd"", ""on"": true },`n" +
        "    { ""id"": ""system/graphics"", ""on"": true },`n" +
        "    { ""id"": ""local/off"", ""path"": ""mods/off"", ""on"": false } ],`n  ""other"": [1, 2] }`n"
    Write-File $opFile $opText
    Check ((Sync-KitOriginalProfile $opProfile $opHome $false) -eq '') 'original profile: off with nothing saved -> nothing'
    $l = Sync-KitOriginalProfile $opProfile $opHome $true
    $after = Read-File $opFile
    $wantOn = $opText.Replace("""local/grass"", ""path""", """local/grass"", ""on"": false, ""path""").Replace("""abcd"", ""on"": true", """abcd"", ""on"": false")
    Check ($l -ne '' -and $after -ceq $wantOn) "original profile: on -> every mod but ours off, code and downloaded too, other bytes kept [$l]"
    Check ((Read-File $opSaved) -ceq "# Original game: the mods that were on when it was switched on (Squadala puts them back)`nlocal/grass`nowner/code`n") 'original profile: on -> the on ids saved (ours left out)'
    Check (-not (Test-Path ($opFile + '.bak'))) 'original profile: no .bak left after a write'
    Check ((Sync-KitOriginalProfile $opProfile $opHome $true) -eq '' -and (Read-File $opSaved).Contains('local/grass')) 'original profile: on again -> nothing, the saved list kept'
    $l = Sync-KitOriginalProfile $opProfile $opHome $false
    $wantOff = $opText.Replace("""local/grass"", ""path""", """local/grass"", ""on"": true, ""path""")
    Check ($l -ne '' -and (Read-File $opFile) -ceq $wantOff -and -not (Test-Path $opSaved)) "original profile: off -> the saved ids back on, the file removed [$l]"
    # a saved id no longer in the list: left out, the rest back
    Write-File $opFile $opText
    [void](Sync-KitOriginalProfile $opProfile $opHome $true)
    Add-Content -LiteralPath $opSaved -Value 'local/gone' -Encoding ASCII
    [void](Sync-KitOriginalProfile $opProfile $opHome $false)
    Check (-not (Test-Path $opSaved) -and (Read-File $opFile).Contains("""abcd"", ""on"": true")) 'original profile: a saved id no longer installed is left out'
    # the edit lock held (Longshot editing the list): nothing written, the next start tries again
    $held = [System.IO.File]::Open((Join-Path $opProfile '.longshot-edit.lock'), 'OpenOrCreate', 'ReadWrite', 'ReadWrite, Delete')
    try {
        $held.Lock(0, [long]::MaxValue)
        $script:KitProfileLockWaitMs = 200
        $before = Read-File $opFile
        $l = Sync-KitOriginalProfile $opProfile $opHome $true
        Check ($l -match 'being changed' -and (Read-File $opFile) -ceq $before -and -not (Test-Path $opSaved)) "original profile: lock held -> nothing written [$l]"
    } finally { $held.Dispose(); $script:KitProfileLockWaitMs = 2000 }
    # not a list: nothing written
    Write-File $opFile '{"mods": [{"id": 3}]}'
    $l = Sync-KitOriginalProfile $opProfile $opHome $true
    Check ($l -match 'cannot be read' -and (Read-File $opFile) -ceq '{"mods": [{"id": 3}]}') "original profile: not a list -> untouched [$l]"
} finally {
    Remove-Item -LiteralPath $op -Recurse -Force -ErrorAction SilentlyContinue
}

# --- Row 505, the whole class: kit-paths.ps1's Join-Path (a function over the cmdlet) never asks for the drive.
$free505 = [char[]](68..90) | Where-Object { -not (Get-PSDrive -Name "$_" -PSProvider FileSystem -ErrorAction SilentlyContinue) } | Select-Object -First 1
Check ((Get-Command Join-Path).CommandType -eq 'Function') 'row 505: Join-Path is kit-paths.ps1''s function after dot-sourcing it'
if ($free505) {
    $r = $null; $threw = ''
    try { $r = Join-Path "$($free505):\a" 'b' } catch { $threw = "$_" }
    Check (-not $threw -and $r -eq "$($free505):\a\b") "row 505: Join-Path on a gone drive joins, no throw [$threw|$r]"
    $threw = ''; $h = $null
}
Check ((Join-Path 'C:\a\' '\b/c') -eq 'C:\a\b\c') 'row 505: a rooted child joins under the base as Join-Path does (Combine dropped the base)'
Check ((Join-Path '\' 'x') -eq '\x' -and (Join-Path 'C:' 'x') -eq 'C:\x' -and (Join-Path '.' 'x') -eq '.\x' -and (Join-Path 'C:\a' '') -eq 'C:\a\') 'row 505: roots, drives, . and an empty child join as the cmdlet does'
Check ((Join-Path '\\srv\sh' 'x') -eq '\\srv\sh\x' -and (Join-Path 'HKCU:\Software' 'Valve') -eq 'HKCU:\Software\Valve') 'row 505: a share and a registry path join as the cmdlet does'
$two = @(Join-Path @('C:\a', 'D:\b') 'c')
Check ($two.Count -eq 2 -and $two[0] -eq 'C:\a\c' -and $two[1] -eq 'D:\b\c') 'row 505: several folders give one join each, as the cmdlet does'
foreach ($bad in @('', $null)) {
    $threw = $false; try { [void](Join-Path $bad 'b') } catch { $threw = $true }
    Check $threw 'row 505: an empty folder to join to throws, as the cmdlet does (callers inside try rely on it)'
}
# The function takes the positional form only (arrays included, tested above): no kit script may use -Resolve,
# -ChildPath, -Path or a pipeline into Join-Path.
$scan505 = @(Get-ChildItem -LiteralPath (Join-Path $kitSrc 'scripts') -Filter '*.ps1' | ForEach-Object {
    $f = $_.Name
    Select-String -LiteralPath $_.FullName -Pattern '(\|\s*Join-Path\b)|(\bJoin-Path\s+-)' | ForEach-Object { "$($f):$($_.LineNumber)" }
})
Check ($scan505.Count -eq 0) "row 505: no kit Join-Path with a named parameter or from a pipeline [$($scan505 -join ', ')]"
if ($failed) { Write-Host "$failed failed"; exit 1 }
Write-Host 'all passed'
