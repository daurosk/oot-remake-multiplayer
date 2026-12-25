# Keeps a kit copy pointed at its own folders. Dot-source it.
#
# The emulator saves its NAND, SD, load (mods), dump and TAS folders in
# user\config\qt-config.ini as absolute paths. A kit folder copied after its first run
# (local-A copied to local-B, or a kit unzipped over an old one) keeps reading the
# first copy's saves and mods. Repair-KitPaths points every such line that names a
# kit's emulator\user folder at this copy's own; a folder the player chose elsewhere
# is left as it is.

# The kit folder the player sees (design-kit-cleanup K2): for a clean kit's home ("Squadala files", the parent of
# scripts\) the folder above it, which holds Start Squadala.bat and Tools\; an old-layout kit is its own top
# (kit-layout.ps1 Resolve-KitTop; without that file beside this one, $Kit itself).
function Get-KitTop([string]$Kit) {
    $layout = Join-Path $PSScriptRoot 'kit-layout.ps1'
    if (-not (Test-Path -LiteralPath $layout)) { return $Kit }
    . $layout
    return (Resolve-KitTop $Kit)
}

# A zip unpacked into $Dest with .NET's ZipFile only (fix-kit-no-tar-exe-0144: a PC without System32\tar.exe, removed or
# an edition without it, threw 'not recognized' at the start and made no puppet pack; .NET's zip is on every PC, so every
# PC gets the same result). -Member: only the entries under that folder ('a/b'); -Strip: the first n parts of each name
# dropped (tar's --strip-components). '/' and '\' names alike (Compress-Archive writes '\'). An entry that would land
# outside $Dest ('..', a drive, a rooted name) fails the whole unpack before anything is written. $Dest must be a fresh
# folder (absent or empty): files of the zip overwrite only each other there. Returns '' or why.
# (update.ps1 has a copy of these two functions, as it runs alone: kit_zip_test.ps1 keeps the two the same)
function Get-KitZipError($Err) {
    $x = $Err.Exception
    while ($x.InnerException) { $x = $x.InnerException }
    return "$($x.Message)".Trim()
}

function Expand-KitZip([string]$Zip, [string]$Dest, [string]$Member = '', [int]$Strip = 0) {
    try { Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem -ErrorAction Stop } catch { return "this PC has no .NET zip ($($_.Exception.Message))" }
    if ((Test-Path -LiteralPath $Dest) -and @(Get-ChildItem -LiteralPath $Dest -Force -ErrorAction SilentlyContinue).Count) { return "$Dest is not empty" }
    $root = [System.IO.Path]::GetFullPath($Dest).TrimEnd('\') + '\'
    $m = $Member.Replace('\', '/').Trim('/')
    try { $z = [System.IO.Compression.ZipFile]::OpenRead($Zip) } catch { return "$(Split-Path -Leaf $Zip) is not a readable zip ($(Get-KitZipError $_))" }
    try {
        $todo = New-Object System.Collections.Generic.List[object]
        foreach ($e in $z.Entries) {
            $name = $e.FullName.Replace('\', '/')
            if ($m -and $name -ne $m -and -not $name.StartsWith("$m/", [StringComparison]::OrdinalIgnoreCase)) { continue }
            if ($name.StartsWith('/') -or $name -match '(^|/)\.\.(/|$)|:') { return "$(Split-Path -Leaf $Zip) has an entry outside its folder ($($e.FullName))" }
            $parts = @($name.Split('/') | Where-Object { $_ -ne '' -and $_ -ne '.' })
            if ($parts.Count -le $Strip) { continue }
            $rel = ($parts[$Strip..($parts.Count - 1)]) -join '\'
            $full = [System.IO.Path]::GetFullPath((Join-Path $root $rel))
            if (-not $full.StartsWith($root, [StringComparison]::OrdinalIgnoreCase)) { return "$(Split-Path -Leaf $Zip) has an entry outside its folder ($($e.FullName))" }
            $todo.Add(@($e, $full, $name.EndsWith('/')))
        }
        if ($m -and -not $todo.Count) { return "$(Split-Path -Leaf $Zip) has no $m/" }
        New-Item -ItemType Directory -Force -Path $root | Out-Null
        foreach ($t in $todo) {
            if ($t[2]) { [void][System.IO.Directory]::CreateDirectory($t[1]); continue }
            [void][System.IO.Directory]::CreateDirectory([System.IO.Path]::GetDirectoryName($t[1]))
            [System.IO.Compression.ZipFileExtensions]::ExtractToFile($t[0], $t[1], $true)
        }
        return ''
    } catch {
        return "unpacking $(Split-Path -Leaf $Zip) failed ($(Get-KitZipError $_))"
    } finally { $z.Dispose() }
}

function Repair-KitPaths([string]$User) {
    $ini = Join-Path $User 'config\qt-config.ini'
    if (-not (Test-Path -LiteralPath $ini)) { return @() }
    $ours = ([System.IO.Path]::GetFullPath($User)).Replace('\', '/').TrimEnd('/')
    $fixed = @()
    $lines = [System.IO.File]::ReadAllLines($ini)
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -notmatch '^(\w+_directory)=(.+?)/emulator/user(/[^/]*)?/?$') { continue }
        $key = $Matches[1]; $sub = $Matches[3]
        $want = "$ours$sub"
        $now = $lines[$i].Substring($key.Length + 1)
        if ($now -ne $want) {
            $lines[$i] = "$key=$want"
            $fixed += $key
        }
    }
    if ($fixed.Count) {
        # The emulator writes this file without a byte order mark; keep it so.
        [System.IO.File]::WriteAllText($ini, (($lines -join "`r`n") + "`r`n"), [System.Text.UTF8Encoding]::new($false))
    }
    return $fixed
}

# The mods folder the emulator reads: qt-config.ini's load_directory, else user\load.
function Get-KitLoadDir([string]$User) {
    $ini = Join-Path $User 'config\qt-config.ini'
    if (Test-Path -LiteralPath $ini) {
        foreach ($line in [System.IO.File]::ReadAllLines($ini)) {
            if ($line -match '^load_directory=(.+)$') { return [System.IO.Path]::GetFullPath($Matches[1]) }
        }
    }
    return Join-Path $User 'load'
}

# Code and cheat mods the emulator would load for Ocarina of Time, which co-op does not allow
# (issue 136: a mod's code patches can sit where co-op's own go, and cheats change the game under
# the sync). Mods that only replace game files (romfs: textures, models) are allowed (Alex,
# 2026-11-10: texture fixes). Looked at the way Fritchii's Add-Ons list does: each folder in
# <load>\0400486024DEC000 with a non-empty exefs or cheats folder, loose cheat_* files there,
# and the SD card's atmosphere\contents\0400486024DEC000\exefs (called "SDMC" there). A mod turned off in the game's
# Add-Ons (qt-config.ini [DisabledAddOns]) does not count, and neither does co-op's own puppet
# pack (coop-puppet). Returns one line per mod: its folder.
$KitGameId = '0400486024DEC000'
function Get-KitSdmcDir([string]$User) {
    $ini = Join-Path $User 'config\qt-config.ini'
    if (Test-Path -LiteralPath $ini) {
        foreach ($line in [System.IO.File]::ReadAllLines($ini)) {
            if ($line -match '^sdmc_directory=(.+)$') { return [System.IO.Path]::GetFullPath($Matches[1]) }
        }
    }
    return Join-Path $User 'sdmc'
}
function Get-KitDisabledAddons([string]$User) {
    $ini = Join-Path $User 'config\qt-config.ini'
    $names = @()
    if (-not (Test-Path -LiteralPath $ini)) { return $names }
    $game = [Convert]::ToUInt64($KitGameId, 16).ToString()
    $inSection = $false
    $titles = @{}
    $disabled = @{}
    foreach ($line in [System.IO.File]::ReadAllLines($ini)) {
        if ($line -match '^\[(.+)\]\s*$') { $inSection = $Matches[1] -eq 'DisabledAddOns'; continue }
        if (-not $inSection) { continue }
        if ($line -match '^(\d+)\\title_id=(\d+)\s*$') { $titles[$Matches[1]] = $Matches[2] }
        elseif ($line -match '^(\d+)\\disabled\\\d+\\d=(.+?)\s*$') {
            if (-not $disabled.ContainsKey($Matches[1])) { $disabled[$Matches[1]] = @() }
            $disabled[$Matches[1]] += $Matches[2]
        }
    }
    # (Fritchii also takes the disabled list of an update's parent title; Ocarina has none.)
    foreach ($i in $titles.Keys) {
        if ($titles[$i] -eq $game -and $disabled.ContainsKey($i)) { $names += $disabled[$i] }
    }
    return $names
}
function Test-KitModPart([string]$Dir, [string[]]$Parts) {
    foreach ($part in $Parts) {
        $sub = Get-ChildItem -LiteralPath $Dir -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -ieq $part } | Select-Object -First 1
        if ($sub -and (Get-ChildItem -LiteralPath $sub.FullName -Force -ErrorAction SilentlyContinue | Select-Object -First 1)) { return $true }
    }
    return $false
}
# Dark's Dynamic FPS mod, which Fritchii v5.7 has built in: a mod folder with an exefs patch
# for this build that writes into Dark's two ranges (main+0x6e6cc4, 4 bytes, and
# main+0x3c46200, 120 bytes; patch offsets count the 0x100-byte NSO header) is neither loaded
# nor listed in Add-Ons, unless the built-in is turned off there (patch_manager.cpp,
# IsBuiltinDynamicFpsMod). Co-op's hook allows it too, so such a folder is no mod here.
$KitMainBuild = 'E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348'
$KitDynamicFpsName = 'Dynamic FPS by Dark (built-in)'
$KitDynamicFpsRanges = @(@(0x6e6dc4, 0x6e6dc8), @(0x3c46300, 0x3c46378))  # file offsets (+0x100)
# The byte ranges an IPS or IPS32 file writes, as @(begin, end) file offsets; none when it is
# not one or has no EOF mark (Fritchii then applies none of it either).
function Get-KitIpsRanges([string]$Path) {
    $b = [System.IO.File]::ReadAllBytes($Path)
    $magic = [System.Text.Encoding]::ASCII.GetString($b, 0, [Math]::Min(5, $b.Length))
    if ($magic -ne 'PATCH' -and $magic -ne 'IPS32') { return @() }
    $w = if ($magic -eq 'IPS32') { 4 } else { 3 }
    $ranges = @()
    $i = 5
    while ($i + $w -le $b.Length) {
        $tag = [System.Text.Encoding]::ASCII.GetString($b, $i, $w)
        if (($w -eq 3 -and $tag -eq 'EOF') -or ($w -eq 4 -and $tag -eq 'EEOF')) { return , $ranges }
        $off = 0L
        for ($k = 0; $k -lt $w; $k++) { $off = $off * 256 + $b[$i + $k] }
        $i += $w
        if ($i + 2 -gt $b.Length) { return @() }
        $size = $b[$i] * 256 + $b[$i + 1]
        $i += 2
        if ($size -eq 0) {
            if ($i + 3 -gt $b.Length) { return @() }
            $size = $b[$i] * 256 + $b[$i + 1]
            $i += 3
        } else { $i += $size }
        if ($size -gt 0) { $ranges += , @($off, ($off + $size)) }
    }
    return @()
}
# An IPSwitch (.pchtxt) file: its build id and the ranges its enabled patches write.
function Get-KitPchtxt([string]$Path) {
    $build = ''
    $shift = 0L
    $ranges = @()
    $on = $null
    foreach ($raw in [System.IO.File]::ReadAllLines($Path)) {
        $line = $raw.Trim()
        if (-not $line -or $line.StartsWith('//') -or $line.StartsWith('#')) { continue }
        if ($line.Length -gt 2 -and $line[0] -eq '@') {
            switch -regex ($line) {
                '^@[nN]' { $build = $line.Substring([Math]::Min(8, $line.Length)).Trim() }
                '^@[sS]' { return @{ Build = $build; Ranges = $ranges } }
                '^@[eE]' { $on = $true }
                '^@[dD]' { $on = $false }
                '^@flag offset_shift\s+(\S+)' { $shift = [Convert]::ToInt64($Matches[1], $(if ($Matches[1] -match '^0[xX]') { 16 } else { 10 })) }
            }
            continue
        }
        if ($null -eq $on -or -not $on) { continue }
        if ($line -notmatch '^([0-9A-Fa-f]+)') { continue }
        $off = [Convert]::ToInt64($Matches[1], 16) + $shift
        $q = $line.IndexOfAny([char[]]@('"', "'"))
        if ($q -ge 0) {
            $end = $line.IndexOf($line[$q], $q + 1)
            $len = if ($end -gt $q) { $end - $q - 1 } else { $line.Length - $q - 1 }
        } else {
            $hex = ($line -split '[\s/]+')[-1]
            $len = [int][Math]::Floor($hex.Length / 2)
        }
        if ($len -gt 0) { $ranges += , @($off, ($off + $len)) }
    }
    return @{ Build = $build; Ranges = $ranges }
}
function Test-KitDynamicFpsMod([string]$Dir, [string[]]$Off) {
    if ($Off -contains $KitDynamicFpsName) { return $false }  # the built-in is off: the mod loads
    $exefs = Get-ChildItem -LiteralPath $Dir -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -ieq 'exefs' } | Select-Object -First 1
    if (-not $exefs) { return $false }
    $want = $KitMainBuild.PadRight(64, '0')
    foreach ($f in Get-ChildItem -LiteralPath $exefs.FullName -File -ErrorAction SilentlyContinue) {
        $ranges = @()
        if ($f.Extension -eq '.ips') {
            $name = $f.Name.Substring(0, $f.Name.IndexOf('.'))
            if ($name.PadRight(64, '0') -cne $want) { continue }  # the emulator compares as written
            $ranges = Get-KitIpsRanges $f.FullName
        } elseif ($f.Extension -eq '.pchtxt') {
            $p = Get-KitPchtxt $f.FullName
            if ($p.Build.PadRight(64, '0') -ne $want) { continue }
            $ranges = $p.Ranges
        } else { continue }
        foreach ($r in $ranges) {
            foreach ($d in $KitDynamicFpsRanges) {
                if ($r[0] -lt $d[1] -and $d[0] -lt $r[1]) { return $true }
            }
        }
    }
    return $false
}

function Get-KitMods([string]$User) {
    $found = @()
    $off = @(Get-KitDisabledAddons $User)
    $load = Join-Path (Get-KitLoadDir $User) $KitGameId
    if (Test-Path -LiteralPath $load) {
        foreach ($mod in Get-ChildItem -LiteralPath $load -Directory -ErrorAction SilentlyContinue) {
            if ($mod.Name -eq 'coop-puppet' -or $off -contains $mod.Name) { continue }
            if (Test-KitDynamicFpsMod $mod.FullName $off) { continue }  # Fritchii uses its built-in instead
            if (Test-KitModPart $mod.FullName @('exefs', 'cheats')) { $found += $mod.FullName }  # romfs alone is fine
        }
        # Loose cheat files (cheat_*), which the emulator lists as "Cheats" by file name.
        foreach ($f in Get-ChildItem -LiteralPath $load -File -Filter 'cheat_*' -ErrorAction SilentlyContinue) {
            if ($off -notcontains $f.Name) { $found += $f.FullName }
        }
    }
    $sd = Join-Path (Get-KitSdmcDir $User) "atmosphere\contents\$KitGameId"
    if ((Test-Path -LiteralPath $sd) -and $off -notcontains 'SDMC' -and
        (Test-KitModPart $sd @('exefs'))) { $found += $sd }
    return $found
}

# 0.13.2 (row 438, as update.ps1's Merge-KitOptions and the Linux kit's native_on_once): the native player on again,
# once, at every start (play.ps1 Set-KitOptionVariables, before the options are read), for a coop-options.ini that
# never went through a 0.13.2 Update.bat (an old file copied into a fresh kit). When the file has no
# 'options_native_on = 0132' line, a 'LICHII_COOP_NATIVE_PLAYER=0' / '=off' line becomes '=1' and the marker is
# added, so a 0 written afterwards stays. A file without the line stays without it (the module's default is on).
# Returns what it changed ('' for nothing). Never throws.
function Update-KitNativeOnce([string]$Path) {
    try {
        if (-not (Test-Path -LiteralPath $Path)) { return '' }
        $text = [System.IO.File]::ReadAllText($Path)
        if ($text -match '(?m)^\s*options_native_on\s*=\s*0132\s*$') { return '' }
        $nl = if ($text.Contains("`r`n")) { "`r`n" } else { "`n" }
        $was = ([regex]::Matches($text, '(?m)^[ \t]*LICHII_COOP_NATIVE_PLAYER[ \t]*=[ \t]*(0|off)[ \t]*\r?$')).Count
        $text = [regex]::Replace($text, '(?m)^[ \t]*LICHII_COOP_NATIVE_PLAYER[ \t]*=[ \t]*(0|off)[ \t]*(?=\r?$)', 'LICHII_COOP_NATIVE_PLAYER=1')
        if ($text.Length -and -not $text.EndsWith("`n")) { $text += $nl }
        $text += $nl + '# Which one-time changes the kit made to this file (0132: the native player turned on again once for 0.13.2;' + $nl +
                 '# a 0 you write afterwards stays). Leave it as it is.' + $nl + 'options_native_on = 0132' + $nl
        [System.IO.File]::WriteAllText($Path, $text, (New-Object System.Text.UTF8Encoding($false)))
        if ($was) { return 'coop-options.ini: the other player as the game''s own Link is on again (0.13.2; LICHII_COOP_NATIVE_PLAYER=0 turns it off)' }
        return ''
    } catch { return '' }
}

# Restart from the game's menu (rows 472 + 473, reports/design-restart-472.md; the game's host/hos_relaunch.c, patch
# 0072): the game started "Start Squadala.bat" with the environment it was started with, so the variables the first
# start set are there again. OOT_COOP_KIT_OPTION_KEYS names the coop-options.ini keys that start set as variables
# (play.ps1 Set-KitOptionVariables): they are taken away before the options are read again, so a line taken out of
# coop-options.ini since is gone, as at a double-click. A double-click has no such variable: nothing changes.
function Clear-KitOptionVariables {
    foreach ($name in "$env:OOT_COOP_KIT_OPTION_KEYS".Split(';')) {
        $name = $name.Trim()
        if ($name -match '^[A-Za-z_][A-Za-z0-9_]*$') { Remove-Item -Path "env:$name" -ErrorAction SilentlyContinue }
    }
    Remove-Item -Path 'env:OOT_COOP_KIT_OPTION_KEYS' -ErrorAction SilentlyContinue
}
function Save-KitOptionKeys([string[]]$Keys) {
    $env:OOT_COOP_KIT_OPTION_KEYS = (@($Keys | Where-Object { $_ }) -join ';')
}
# The old game's process id the game's restart gave (OOT_COOP_RESTART_OF), taken out of the environment so the game
# this start makes does not get it: 0 when not set (a double-click) or not a number.
function Get-KitRestartOf {
    $v = "$env:OOT_COOP_RESTART_OF".Trim()
    Remove-Item -Path 'env:OOT_COOP_RESTART_OF' -ErrorAction SilentlyContinue
    if ($v -match '^[0-9]{1,9}$') { return [int]$v }
    return 0
}
# Waits until that process has ended (it saves and closes as this start begins): $true when gone, $false when it was
# still there after $Seconds. 0 or a process that is not there: $true at once.
function Wait-KitProcessGone([int]$Id, [int]$Seconds = 30) {
    if ($Id -le 0) { return $true }
    $p = $null
    try { $p = [System.Diagnostics.Process]::GetProcessById($Id) } catch { return $true }
    try { return [bool]$p.WaitForExit([Math]::Max(0, $Seconds) * 1000) } catch { return $true } finally { $p.Dispose() }
}

# Reads coop-options.ini: NAME=value lines for LICHII_COOP_* switches and the emulator's
# own EDEN_NX2_* switches, and HOS_LOG_ALL (Longshot patch 0084 / v4 0039: 1 writes every log line; the owner's test
# kits have 'HOS_LOG_ALL = 1', players' kits nothing: their game's log holds back repeated statistics).
# Blank lines and lines starting with # or ; are skipped, and so
# are auto_update and verify_signature (the updater reads them, the emulator does not). 'color = <colour>'
# is passed as LICHII_COOP_COLOR when Test-CoopColor (coop-ini.ps1) takes it. Returns an ordered table.
function Read-KitOptions([string]$Path) {
    $values = [ordered]@{}
    if (-not (Test-Path -LiteralPath $Path)) { return $values }
    foreach ($line in [System.IO.File]::ReadAllLines($Path)) {
        $t = $line.Trim()
        if (-not $t -or $t.StartsWith('#') -or $t.StartsWith(';') -or $t -match '^(auto_update|verify_signature|server_allow|server_bind|server_port|server_password|kept_password|kept_password_room|max_players|public_address_lookup|upnp|invite|stun_servers|relay|relay_key|relay_room|approve_joins|public_approve_joins|pvp|character_select|options_migrated|options_migrated_native|options_native_on|reconnect)\s*=') { continue }
        if ($t -match '^color\s*=\s*(.*?)\s*$') {
            $c = $Matches[1] -replace '\s+[#;].*$', ''  # a comment after it: 'color = blue  # mine'
            if (-not $c) { continue }  # none chosen: the player number's colour
            if ((Get-Command Test-CoopColor -ErrorAction SilentlyContinue) -and -not (Test-CoopColor $c)) {
                Write-Host "coop-options.ini: color '$c' is not a colour (red, blue, ... or #RRGGBB); the host's blue or the joiners' red is used"
                continue
            }
            # The same text for every reader (the self tunic, the emulator, the module): quotes, 0x, #RGB taken.
            if (Get-Command ConvertTo-CoopColor -ErrorAction SilentlyContinue) { $c = ConvertTo-CoopColor $c }
            $values['LICHII_COOP_COLOR'] = $c
            continue
        }
        if ($t -match '^((LICHII_COOP|EDEN_NX2)_[A-Z0-9_]+|HOS_LOG_ALL)\s*=\s*(.*)$') { $values[$Matches[1]] = $Matches[3] }
        else { Write-Host "coop-options.ini: skipped '$t' (only LICHII_COOP_NAME=value or EDEN_NX2_NAME=value lines)" }
    }
    return $values
}

# The running server's session, for a host who closed the game and starts Host.bat again
# (play.ps1 rejoins instead of making a new password). start-server.ps1 writes
# logs\host-session.txt just before the server starts and removes it when the server ends:
# when it was written, the port and the join password. The file holds the password, so it is
# not a .log (collect-logs.ps1 takes only those).
function Get-KitHostSessionFile([string]$Kit) { Join-Path $Kit 'logs\host-session.txt' }
function Write-KitHostSession([string]$Kit, [int]$Port, [string]$Password) {
    $text = "started = $([DateTime]::UtcNow.Ticks)`r`nport = $Port`r`npassword = $Password`r`n"
    $file = Get-KitHostSessionFile $Kit
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $file) | Out-Null
    [System.IO.File]::WriteAllText($file, $text, [System.Text.UTF8Encoding]::new($false))
    return $text
}
# The saved session when it can belong to one of $Servers (this kit's running coop_server.exe
# processes: objects with StartTime and, when known, CommandLine), else $null: the server
# started after the file was written and, when its command line is known, it is a server on the
# saved port (not a join helper, not a server started by hand on another port).
function Read-KitHostSession([string]$Kit, $Servers) {
    $file = Get-KitHostSessionFile $Kit
    if (-not (Test-Path -LiteralPath $file)) { return $null }
    $v = @{}
    foreach ($line in [System.IO.File]::ReadAllLines($file)) {
        if ($line -match '^\s*(started|port|password)\s*=\s*(.*?)\s*$') { $v[$Matches[1]] = $Matches[2] }
    }
    if ("$($v.started)" -notmatch '^\d{1,19}$' -or "$($v.port)" -notmatch '^\d{1,5}$' -or -not $v.password) { return $null }
    $port = [int]$v.port
    if ($port -lt 1 -or $port -gt 65535 -or $v.password -match '\s' -or $v.password.Length -gt 128) { return $null }
    $written = [DateTime]::new([long]$v.started, [DateTimeKind]::Utc).AddSeconds(-2)
    foreach ($s in @($Servers)) {
        if (-not $s -or -not $s.StartTime) { continue }
        if (([DateTime]$s.StartTime).ToUniversalTime() -lt $written) { continue }
        $cmd = "$($s.CommandLine)"
        if ($cmd -and ($cmd -match '--join\b' -or $cmd -notmatch "--port`"?\s+`"?$port\b")) { continue }
        return [pscustomobject]@{ Port = $port; Password = $v.password }
    }
    return $null
}

# coop-options.ini's server_allow and server_bind (the host's server only; start-server.ps1
# checks them): an ordered table with Allow and Bind, '' when not set. Password is the join
# password (server_password): $null when no line without a '#' sets it, or the line is empty
# (every session has a password: Host.bat then makes a new random one). Upnp (on unless upnp = no), Invite (on unless invite =
# no), Stun (stun_servers), Relay (relay = address[:port]), RelayKey (relay_key) and RelayRoom (relay_room, a
# room name on the relay) are the router forward, the invite code and the relay (docs/play-online.md). ApproveJoins:
# $true for 'approve_joins = on': each new player waits for the host's /allow or /deny (issue 261). Pvp: $true
# without a pvp line (row 309: PvP is on by default, as the game's own Host) or for 'pvp = on' (or yes, 1, true);
# any other value on a pvp line is off. PartyWait: $true (wait for the party, docs/party-wait.md, on as the game's own
# Host) unless 'party_wait = off' (or no, false, 0). BossOneOwner: $true (one owner per boss for the whole fight,
# coop_server --boss-one-owner) unless 'boss_one_owner = off' (or no, false, 0): the way back. BossPartsFollowRoot: the same for a boss's own parts
# (coop_server --boss-parts-follow-root, 'boss_parts_follow_root = off'). Relay: the project's own
# ($script:KitDefaultRelay, as the game's CoopTitleMenu::kDefaultRelay) without a relay line, or with an empty one: it is
# never removed. SameNetworkOpen: players on this network join without the password, unless 'same_network_password =
# on' (docs/protocol.md, "Same network"). PublicApproveJoins: a public game holds each new player for the host's /allow
# or /deny unless 'public_approve_joins = off' (its password is public: coop_server --open-joins turns the hold off).
$script:KitDefaultRelay = '159.54.182.85:27530'
# A public game (coop-options.ini public_game = on, the in-game Host page's Game row): anyone with the room name joins
# with no password (coop_server --public; the traffic is still encrypted). Its join password is made from the room,
# as the game's coop::protocol::public_join_password: the tag and the room in lower case.
function Get-KitPublicPassword([string]$Room) { return 'squadala-public-game:' + $Room.ToLowerInvariant() }
# The public game's room, in lower case as the relay keeps it (normalize_room): $Override (OOT_COOP_PUBLIC_ROOM, the
# host's own game is told the room Host.bat picked) when it is a room name, else relay_room when it is one, else a
# ready one ('forest-4821'), as the game's CoopTitleMenu::Options::RandomRoomName offers. A bad override is skipped.
function Get-KitPublicRoom($Access, [string]$Override = '') {
    foreach ($room in "$Override".Trim(), "$($Access.RelayRoom)".Trim()) {
        if ($room -match '^[A-Za-z0-9_-]{3,24}$') { return $room.ToLowerInvariant() }
    }
    $words = 'forest', 'lake', 'field', 'river', 'valley', 'meadow', 'canyon', 'grove', 'cliff', 'marsh', 'harbor', 'summit'
    return '{0}-{1}' -f ($words | Get-Random), (Get-Random -Minimum 1000 -Maximum 10000)
}
function Read-KitServerAccess([string]$Path) {
    $access = [ordered]@{ Allow = ''; Bind = ''; Password = $null; Upnp = $true; Invite = $true; Stun = ''; Relay = $script:KitDefaultRelay; RelayKey = ''; RelayRoom = ''; ApproveJoins = $false; PublicApproveJoins = $true; Pvp = $true; PartyWait = $true; BossOneOwner = $true; BossPartsFollowRoot = $true; SameNetworkOpen = $true; PublicGame = $false; FriendsOnly = $false; KeptPassword = ''; KeptPasswordRoom = '' }
    if (-not (Test-Path -LiteralPath $Path)) { return $access }
    foreach ($line in [System.IO.File]::ReadAllLines($Path)) {
        if ($line -match '^\s*server_allow\s*=\s*(.*?)\s*$') { $access.Allow = $Matches[1] }
        elseif ($line -match '^\s*server_bind\s*=\s*(.*?)\s*$') { $access.Bind = $Matches[1] }
        elseif ($line -match '^\s*server_password\s*=\s*(.*?)\s*$') { if ($Matches[1]) { $access.Password = $Matches[1] } }
        elseif ($line -match '^\s*kept_password\s*=\s*(.*?)\s*$') { $access.KeptPassword = $Matches[1] }
        elseif ($line -match '^\s*kept_password_room\s*=\s*(.*?)\s*$') { $access.KeptPasswordRoom = $Matches[1] }
        elseif ($line -match '^\s*upnp\s*=\s*(.*?)\s*$') { $access.Upnp = $Matches[1] -notmatch '^(no|off|false|0)$' }
        elseif ($line -match '^\s*invite\s*=\s*(.*?)\s*$') { $access.Invite = $Matches[1] -notmatch '^(no|off|false|0)$' }
        elseif ($line -match '^\s*stun_servers\s*=\s*(.*?)\s*$') { $access.Stun = $Matches[1] }
        elseif ($line -match '^\s*relay\s*=\s*(.*?)\s*$') { $access.Relay = $(if ($Matches[1]) { $Matches[1] } else { $script:KitDefaultRelay }) }
        elseif ($line -match '^\s*same_network_password\s*=\s*(.*?)\s*$') { $access.SameNetworkOpen = $Matches[1] -notmatch '^(on|yes|1|true)$' }
        elseif ($line -match '^\s*relay_key\s*=\s*(.*?)\s*$') { $access.RelayKey = $Matches[1] }
        elseif ($line -match '^\s*relay_room\s*=\s*(.*?)\s*$') { $access.RelayRoom = $Matches[1] }
        elseif ($line -match '^\s*approve_joins\s*=\s*(.*?)\s*$') { $access.ApproveJoins = $Matches[1] -match '^(on|yes|1|true)$' }
        elseif ($line -match '^\s*public_approve_joins\s*=\s*(.*?)\s*$') { $access.PublicApproveJoins = $Matches[1] -notmatch '^(off|no|false|0)$' }
        elseif ($line -match '^\s*pvp\s*=\s*(.*?)\s*$') { $access.Pvp = $Matches[1] -match '^(on|yes|1|true)$' }
        elseif ($line -match '^\s*party_wait\s*=\s*(.*?)\s*$') { $access.PartyWait = $Matches[1] -notmatch '^(off|no|false|0)$' }
        elseif ($line -match '^\s*boss_one_owner\s*=\s*(.*?)\s*$') { $access.BossOneOwner = $Matches[1] -notmatch '^(off|no|false|0)$' }
        elseif ($line -match '^\s*boss_parts_follow_root\s*=\s*(.*?)\s*$') { $access.BossPartsFollowRoot = $Matches[1] -notmatch '^(off|no|false|0)$' }
        elseif ($line -match '^\s*public_game\s*=\s*(.*?)\s*$') { $access.PublicGame = $Matches[1] -match '^(on|yes|1|true)$' }
        # Steam friends only (the game's Who can join, design-lobby-sections-0144): the kit's host has no Steam link
        elseif ($line -match '^\s*friends_only\s*=\s*(.*?)\s*$') { $access.FriendsOnly = $Matches[1] -match '^(on|yes|1|true)$' }
    }
    return $access
}

# The join password Host.bat makes is kept with the room name it was made for (kept_password, kept_password_room in
# coop-options.ini), as the game's own Host keeps it (CoopTitleMenu::PasswordRoom, KeptPassword): a friend who joins
# again after the host starts again still has the right one.
# The room name it is kept with, in lower case; '': none is kept (server_password set, a public game, Steam friends
# only, no room name).
function Get-KitPasswordRoom($Access) {
    if ($Access.Password -or $Access.PublicGame -or $Access.FriendsOnly -or -not $Access.Relay) { return '' }
    if ("$($Access.RelayRoom)" -notmatch '^[A-Za-z0-9_-]{3,24}$') { return '' }
    return "$($Access.RelayRoom)".ToLowerInvariant()
}
# The password kept for that room name; '' when there is none (or a line edited into one no host may use).
function Get-KitKeptPassword($Access) {
    $room = Get-KitPasswordRoom $Access
    $kept = "$($Access.KeptPassword)"
    if (-not $room -or "$($Access.KeptPasswordRoom)".ToLowerInvariant() -ne $room) { return '' }
    if ($kept -notmatch '^[^\s\x00-\x1f\x7f]{6,128}$' -or $kept.StartsWith('squadala-public-game:')) { return '' }
    return $kept
}
# Keeps $Password for $Access's room name in coop-options.ini (nothing without one). A file that cannot be written: the
# password counts for this session only, as before.
function Save-KitKeptPassword([string]$Path, $Access, [string]$Password) {
    $room = Get-KitPasswordRoom $Access
    if (-not $room) { return }
    try {
        $lines = @()
        if (Test-Path -LiteralPath $Path) { $lines = @([System.IO.File]::ReadAllLines($Path)) }
        $lines = @($lines | Where-Object { $_ -notmatch '^\s*kept_password(_room)?\s*=' })
        $lines += "kept_password = $Password", "kept_password_room = $room"
        [System.IO.File]::WriteAllText($Path, (($lines -join "`r`n") + "`r`n"), [System.Text.UTF8Encoding]::new($false))
    } catch {
        Write-Host 'coop-options.ini could not be written: the join password is for this session only.'
    }
}

# Saves the join password in coop-options.ini as 'server_password = ...' ('' to go back to a
# new random one each session): over
# the first server_password line (with or without a '#'), else at the end of the file.
function Set-KitServerPassword([string]$Path, [string]$Password) {
    $lines = @()
    if (Test-Path -LiteralPath $Path) { $lines = @([System.IO.File]::ReadAllLines($Path)) }
    $new = "server_password = $Password".TrimEnd()
    $done = $false
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -match '^\s*#?\s*server_password\s*=') { $lines[$i] = $new; $done = $true; break }
    }
    if (-not $done) { $lines += $new }
    [System.IO.File]::WriteAllText($Path, (($lines -join "`r`n") + "`r`n"), [System.Text.UTF8Encoding]::new($false))
}

# Fritchii v5's graphics pipeline libraries ("shader libraries") crash AMD's Windows driver
# (amdvlk64.dll, issue 118); Fritchii v5.4 and later switch them off on AMD by themselves.
# Which video cards this PC has: 'amd' (an AMD card and no NVIDIA one), 'amd+nvidia', or ''.
# With an NVIDIA card the emulator uses it (it lists NVIDIA first and takes the first card),
# so AMD's driver is not used. $Query returns the cards (Win32_VideoController by default);
# a query that fails counts as no AMD card.
function Get-AmdGpuKind([scriptblock]$Query = { Get-CimInstance Win32_VideoController -OperationTimeoutSec 5 -ErrorAction Stop }) {
    try { $cards = @(& $Query) } catch { return '' }
    $amd = $false; $nvidia = $false
    foreach ($card in $cards) {
        $text = "$($card.Name) | $($card.AdapterCompatibility)"
        if ($text -match '\bAMD\b|Radeon|Advanced Micro Devices') { $amd = $true }
        if ($text -match 'NVIDIA') { $nvidia = $true }
    }
    if (-not $amd) { return '' }
    if ($nvidia) { return 'amd+nvidia' }
    return 'amd'
}

# Sets EDEN_NX2_GPL=0 (shader libraries off) on a PC whose card is AMD, unless the player
# already set EDEN_NX2_GPL (in Windows or in coop-options.ini, which play.ps1 reads first).
# Returns the line to show, or nothing.
function Set-AmdGplDefault([scriptblock]$Query = { Get-CimInstance Win32_VideoController -OperationTimeoutSec 5 -ErrorAction Stop }) {
    if ($env:EDEN_NX2_GPL) { return }
    switch (Get-AmdGpuKind $Query) {
        'amd' {
            $env:EDEN_NX2_GPL = '0'
            return 'AMD GPU found: shader libraries off (EDEN_NX2_GPL=0)'
        }
        'amd+nvidia' {
            return 'AMD and NVIDIA GPUs found: the game uses NVIDIA, shader libraries stay on. Crashes in amdvlk64.dll: add EDEN_NX2_GPL=0 to coop-options.ini.'
        }
    }
}

# Low frame rates (docs/setup.md, "Low frame rate"): a PC with only built-in graphics (Intel
# UHD/Iris/Arc Graphics, AMD Radeon ... Graphics in a Ryzen) and no graphics card often runs the
# game under 30 fps at 60 FPS. Returns a line telling the player about the 30 FPS button, or
# nothing (a graphics card found, no cards, or a query that fails). Virtual and remote-desktop
# adapters do not count.
function Get-GpuSpeedHint([scriptblock]$Query = { Get-CimInstance Win32_VideoController -OperationTimeoutSec 5 -ErrorAction Stop }) {
    try { $cards = @(& $Query) } catch { return }
    $builtIn = @()
    foreach ($card in $cards) {
        $name = "$($card.Name)"
        $text = "$name | $($card.AdapterCompatibility)"
        if ($text -match 'Microsoft|Remote|Virtual|Parsec|Citrix|VMware|Hyper-V|DisplayLink|spacedesk|Idd') { continue }
        if ($text -match 'NVIDIA') { return }
        if ($name -match 'Radeon.*\b(RX\s*\d{3,4}|RX\s*Vega\s*(56|64)\b|Pro|VII|R[79]\s)') { return }
        if ($name -match 'Arc.*\b(Pro|[AB]\d{3})\b') { return }
        if ($text -match 'Intel|\bAMD\b|Radeon|Advanced Micro Devices') { $builtIn += $name }
    }
    if (-not $builtIn) { return }
    return "Only built-in graphics found ($($builtIn -join ', ')). If the game runs slowly, click the 60 FPS button at the bottom of the emulator window to switch to 30 FPS (SETUP.md, `"Low frame rate`")."
}

# Steam Input outside Steam (player report 202, docs/setup.md "If something goes wrong"): with Steam open and the game
# not started by Steam, Steam gives a Steam Controller (or any pad Steam Input runs) its Desktop layout, a mouse and
# keyboard, so the menus seem to work and play does not. Steam sets SteamGameId, SteamAppId, SteamClientLaunch or
# SteamOverlayGameId for what it starts, a non-Steam game too, and Start Squadala.bat's windows inherit them. Returns
# the warning lines, or nothing (started by Steam, Steam not running, or a check that fails). Never blocks.
# $Env: the environment's names (tests); $SteamRunning: $true while Steam runs (tests).
function Get-KitSteamInputHint([hashtable]$Env = $null, [scriptblock]$SteamRunning = {
        [bool](Get-Process -Name 'steam' -ErrorAction SilentlyContinue) }) {
    foreach ($n in 'SteamGameId', 'SteamAppId', 'SteamClientLaunch', 'SteamOverlayGameId') {
        $v = if ($null -ne $Env) { $Env[$n] } else { [Environment]::GetEnvironmentVariable($n) }
        if ("$v".Trim()) { return }
    }
    try { if (-not (& $SteamRunning)) { return } } catch { return }
    return @(
        'Steam is open, but this game was not started from Steam. A Steam Controller (or a pad Steam Input runs) then works as a mouse and keyboard, not as a controller.',
        '  To play with it: start Start Squadala.bat from Steam (add it as a non-Steam game) with a gamepad controller layout, or turn Steam Input off for that pad (SETUP.md, "If something goes wrong").')
}

# The pack tool's own hash, as tools\puppet_pack\build.py (tool_hash) writes it into
# coop_puppet.json: SHA-256 over "<name>:<sha256 of the file>`n" for each *.py and *.json in the
# folder (not tests\; the *.json is voice_table.json, row 489), names in ordinal order. Nothing when the folder is not there.
function Get-PuppetToolHash([string]$ToolDir) {
    if (-not $ToolDir -or -not (Test-Path -LiteralPath $ToolDir -PathType Container)) { return }
    $files = @(Get-ChildItem -LiteralPath $ToolDir -File -ErrorAction Stop | Where-Object { $_.Extension -eq '.py' -or $_.Extension -eq '.json' })
    $names = [string[]]@($files | ForEach-Object { $_.Name })
    [Array]::Sort($names, [StringComparer]::Ordinal)
    $text = New-Object System.Text.StringBuilder
    foreach ($n in $names) {
        $h = (Get-FileHash -LiteralPath (Join-Path $ToolDir $n) -Algorithm SHA256).Hash.ToLowerInvariant()
        [void]$text.Append("${n}:$h`n")
    }
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $bytes = $sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes($text.ToString()))
    } finally { $sha.Dispose() }
    return (-join ($bytes | ForEach-Object { $_.ToString('x2') }))
}

# The puppet pack (coop_puppet.json, written by make-puppet-pack.cmd) against the kit's pack
# tool (tools\puppet_pack): a line asking the player to make the pack again, or nothing. A pack
# made before issue 131 has no "sound": true, so the other players' Links make no sound; a pack
# whose tool_sha256 is not the kit's tool hash was made by another version of the tool (a hash,
# not file times: a kit zip's times are the builder's local time). Never throws: the start goes on.
# Your own Link in your colour (#202). The tunic preset nearest a colour (a name or #RRGGBB), as
# the emulator picks the other players' puppets (lichii/hook/coop_colors.cpp TunicOf; keep the
# colours the same): luma and chroma apart, chroma counted double. '' when it is not a colour.
$KitTunicColors = [ordered]@{ red = 0xFF3030; orange = 0xFF8020; yellow = 0xFFC020; green = 0x30D040; cyan = 0x20D0E0
    blue = 0x3070FF; purple = 0xA040FF; pink = 0xFF60C0; white = 0xFFFFFF; black = 0x202020 }
function Get-KitTunic([string]$Color) {
    if (-not $Color) { return '' }
    $c = $Color.Trim().Trim('"', "'").Trim().ToLowerInvariant()
    if ((Get-Command ConvertTo-CoopColor -ErrorAction SilentlyContinue) -and (ConvertTo-CoopColor $c)) {
        $c = (ConvertTo-CoopColor $c).ToLowerInvariant()   # (0x, #RGB, #RRGGBBAA, rgb(): coop-ini.ps1)
    }
    $named = @{ brown = 0x8B5A2B; gray = 0xA0A0A0; grey = 0xA0A0A0 }
    if ($KitTunicColors.Contains($c)) { $rgb = $KitTunicColors[$c] }
    elseif ($named.ContainsKey($c)) { $rgb = $named[$c] }
    elseif ($c -match '^#?([0-9a-f]{6})$') { $rgb = [Convert]::ToInt32($Matches[1], 16) }
    else { return '' }
    $ycc = {
        param($v)
        $r = ($v -shr 16) -band 0xFF; $g = ($v -shr 8) -band 0xFF; $b = $v -band 0xFF
        $y = 0.299 * $r + 0.587 * $g + 0.114 * $b
        , @($y, (0.564 * ($b - $y)), (0.713 * ($r - $y)))
    }
    $want = & $ycc $rgb
    $best = ''; $bestD = -1.0
    foreach ($name in $KitTunicColors.Keys) {
        $have = & $ycc $KitTunicColors[$name]
        $dy = $want[0] - $have[0]; $db = $want[1] - $have[1]; $dr = $want[2] - $have[2]
        $d = $dy * $dy + 2.0 * ($db * $db + $dr * $dr)
        if ($bestD -lt 0 -or $d -lt $bestD) { $bestD = $d; $best = $name }
    }
    return $best
}

# Puts your colour's tunic files in the pack's romfs, so your own Link wears your colour: the pack
# tool's coop_self/ files, listed in coop_puppet.json as self_files ({colour: {romfs path: file}}).
# Since colour-agree they are your own textures under their own names (Tex/Angin_Tile_S_Alb, ...)
# and a copy of each player model naming them over Model/Player_<Age>: your own Link never draws
# the puppets' copies. Older packs: the game-name tiles and the adult's puppet model copy (#202);
# a pack from before that: self_tiles / self_dark_tiles. The Linux kit and the autotest run
# tools/puppet_pack/self_tunic.py, the same steps. Green, no colour or a
# pack without them: takes every copy away, the game's own green. Only the Kokiri tunic: the
# Goron and Zora tunics have their own textures. Returns the colour put in, or ''.
# -Painted (Longshot): the co-op module paints your exact colour on green's files while the game
# runs (hookshot/src/coop_look_live.cpp, from the pack's coop_look/green.bin), so a pack that has
# green's own files and coop_look/green.bin gets green's whatever the colour: what the game's memory
# holds is then always the texels the module paints from. Without -Painted (the emulator, which has
# no such module) or with an older pack: your colour's files, the nearest preset.
function Set-KitSelfTunic([string]$PackDir, [string]$Color, [switch]$Painted) {
    $romfs = Join-Path $PackDir 'romfs'
    $tile = 'Tex/Angin_Tile_A_Alb.bntx.zs'
    $dark = 'Tex/Angin_Tile_A_Dark_Alb.bntx.zs'
    # No colour: green's own files (npc-colour). Your own Link never wears the game's tunic textures: Mido's and
    # Saria's models (every Kokiri) share them, and the module repaints your own Link's by their texels.
    $tunic = Get-KitTunic $Color
    if (-not $tunic) { $tunic = 'green' }
    $json = $null
    try {
        $json = [System.IO.File]::ReadAllText((Join-Path $PackDir 'coop_puppet.json')) | ConvertFrom-Json -ErrorAction Stop
    } catch { }
    try {
        if ($Painted -and $json -and $json.self_files -and $json.self_files.green -and $json.look_files -and
            $json.look_files.green -and (Test-Path -LiteralPath (Join-Path $PackDir $json.look_files.green) -PathType Leaf)) {
            $tunic = 'green'
        }
    } catch { }
    $ok = { param($rel) $rel -is [string] -and ($rel -match '^Tex/[A-Za-z0-9_]+\.bntx\.zs$' -or
            $rel -match '^Model/Player_(Adult|Child)\.Player_(Adult|Child)\.bfres\.zs$') }
    # Every file a colour may put in, taken away first: no copy stays after a change of colour.
    # The fixed list also covers a pack without self_files (made again older): no stale copy.
    $targets = @($tile, $dark, 'Tex/Mt_Vest_Player_Adult_Alb.bntx.zs', 'Tex/Mt_Angin_Acs_Player_Adult_Alb.bntx.zs',
        'Tex/Mt_Cloth_Parts_Player_Child_Alb.bntx.zs', 'Tex/Mt_Vest_Player_Child_Alb.bntx.zs',
        'Model/Player_Adult.Player_Adult.bfres.zs', 'Model/Player_Child.Player_Child.bfres.zs')
    $put = [ordered]@{}
    try {
        if ($json -and $json.self_files) {
            foreach ($c in $json.self_files.PSObject.Properties) {
                foreach ($f in $c.Value.PSObject.Properties) { if (& $ok $f.Name) { $targets += $f.Name } }
            }
        }
        if ($json -and $json.tunics -and $json.tunics.green) {
            if ($json.self_files -and $json.self_files.$tunic) {
                foreach ($f in $json.self_files.$tunic.PSObject.Properties) {
                    if ((& $ok $f.Name) -and $f.Value) { $put[$f.Name] = Join-Path $PackDir $f.Value }
                }
            } else {
                $rel = if ($json.self_tiles) { $json.self_tiles.$tunic } else { $null }
                $relDark = if ($json.self_dark_tiles) { $json.self_dark_tiles.$tunic } else { $null }
                if ($rel) { $put[$tile] = Join-Path $PackDir $rel }
                if ($rel -and $relDark) { $put[$dark] = Join-Path $PackDir $relDark }
            }
        }
    } catch { $put = [ordered]@{} }
    # A main tile must be there (your own S tile since colour-agree, or an older pack's game-name tile); a
    # missing other file is left to the game's.
    $main = @($put.Keys | Where-Object { $_ -match '^Tex/Angin_Tile_[A-Z]_Alb\.bntx\.zs$' -and (Test-Path -LiteralPath $put[$_] -PathType Leaf) })
    if (-not $main.Count) { $put = [ordered]@{} }
    try {
        foreach ($t in ($targets | Select-Object -Unique)) {
            $dst = Join-Path $romfs $t
            if (-not $put.Contains($t) -and (Test-Path -LiteralPath $dst)) { Remove-Item -LiteralPath $dst -Force }
        }
        foreach ($t in @($put.Keys)) {
            $dst = Join-Path $romfs $t
            if (Test-Path -LiteralPath $put[$t] -PathType Leaf) {
                New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
                Copy-Item -LiteralPath $put[$t] -Destination $dst -Force
            } elseif (Test-Path -LiteralPath $dst) { Remove-Item -LiteralPath $dst -Force }
        }
        if ($put.Count) { return $tunic }
    } catch { }
    return ''
}

# With no colour chosen (coop-options.ini's color behind its '#'), the others see you in your player
# number's colour (1 blue, 2 red), which is known only once the game has joined. Your own Link wears
# the tunic put in before the game starts, so it stayed green (the hand test of a768c36). The colour of
# the number you will most likely get is taken now, for both: the one who hosts (Host.bat,
# Host-Hookshot.bat) joins first, player 1, blue; the others red (a relay join also goes to 127.0.0.1:
# that is no host). It is passed as LICHII_COOP_COLOR, so the others see the same colour your Link wears
# even when the number turns out another. Nothing with a colour chosen, with LICHII_COOP_TUNICS=0, or
# with no server (alone). Returns the colour taken, or ''.
function Set-KitDefaultColor([string]$Mode, [string]$Server) {
    if ($env:LICHII_COOP_COLOR -or $env:LICHII_COOP_TUNICS -match '^(0|off)$') { return '' }
    if ($Mode -ne 'host' -and -not $Server) { return '' }
    $local = $Mode -eq 'host'
    $color = if ($local) { 'blue' } else { 'red' }
    $env:LICHII_COOP_COLOR = $color
    $who = if ($local) { 'you host, so you join first: player 1' } else { 'player 2, the first to join a host' }
    Write-Host "Your colour: $color (none chosen in coop-options.ini; $who). Pick one with color = ... there."
    return $color
}

# The puppet pack before the game starts, the same for the emulator and Hookshot (play.ps1): the pack
# hints, your own Link in your colour (#202: LICHII_COOP_SELF_TUNIC and the tile over the game's), and with
# no pack the puppets off. $Manifest: the pack's coop_puppet.json (the emulator's load\<title>\coop-puppet,
# Hookshot's mods\contents\<title>\coop-puppet). $Missing: the lines to say when there is no pack.
# Hookshot indexes its mod files once at start, so this runs before Start-Process there too.
# Returns $true when the pack is there. -Painted: Longshot's co-op module paints your colour on green's
# tunic files (Set-KitSelfTunic -Painted).
function Use-KitPuppetPack([string]$Manifest, [string]$ToolDir, [string[]]$Missing, [switch]$Painted) {
    if (Test-Path -LiteralPath $Manifest) {
        Write-Host 'Puppet pack: found.'
        # Made before sound or before the kit's pack tool changed: say so, start anyway.
        $hint = Get-PuppetPackHint $Manifest $ToolDir
        if ($hint) { Write-Host $hint }
        $voice = Get-PuppetPackVoiceNote $Manifest
        if ($voice) { Write-Host $voice }
        # Your own Link in your colour (#202); LICHII_COOP_TUNICS=0 keeps everyone green.
        $want = if ($env:LICHII_COOP_TUNICS -match '^(0|off)$') { '' } else { $env:LICHII_COOP_COLOR }
        $self = Set-KitSelfTunic (Split-Path -Parent $Manifest) $want -Painted:$Painted
        if ($self) {
            $env:LICHII_COOP_SELF_TUNIC = $self
            if ($self -eq 'green' -and $want -and (Get-KitTunic $want) -and (Get-KitTunic $want) -ne 'green') {
                Write-Host "Your Link: your tunic colour ($want) is painted on in the game (coop-options.ini color; the Goron and Zora tunics stay as they are)."
            } else {
                Write-Host "Your Link: the $self tunic (coop-options.ini color; the Goron and Zora tunics stay as they are)."
            }
        }
        elseif ($env:LICHII_COOP_SELF_TUNIC) { Remove-Item env:LICHII_COOP_SELF_TUNIC }
        [void](Set-KitCoopModelEnv (Get-KitPackProfileDir (Split-Path -Parent $Manifest)) (Split-Path -Parent $Manifest))   # (design-custom-models-0145)
        if ($want -and -not $self -and (Get-KitTunic $want) -ne 'green') {
            Write-Host "Your Link stays green: the puppet pack has no tunic of your colour. $script:KitPackRemake"
        }
        return $true
    }
    foreach ($line in $Missing) { Write-Host $line }
    if ($env:LICHII_COOP_PUPPET) { Remove-Item env:LICHII_COOP_PUPPET; Write-Host 'Option: LICHII_COOP_PUPPET off (no pack)' }
    if ($env:LICHII_COOP_SELF_TUNIC) { Remove-Item env:LICHII_COOP_SELF_TUNIC }
    if ($env:LICHII_COOP_SKIN) { Remove-Item env:LICHII_COOP_SKIN }
    return $false
}

# --- The game file (.nup) found on the PC before anyone is asked (owner 12-10, 0.14.1) ---
# Every kit question for the .nup (the 0.14 start Resolve-SquadalaGame, the pack retry and the build in
# hookshot-build.ps1, make-puppet-pack.cmd) first calls Find-KitGameNupAnswer: one good file is used and named, several
# are listed to pick from, none asks as before. One place list (Get-KitNupPlaces), one search (Find-KitGameNups).

# Folders the search never enters (system, programs, other programs' data, caches): names, any level.
$script:KitNupSkipDirs = @('windows', 'program files', 'program files (x86)', 'programdata', 'appdata', 'system volume information',
    'recovery', 'perflogs', 'node_modules', 'windowsapps', 'msocache', 'intel', 'amd', 'nvidia')

# The places the game file is looked for, in order: @{ Path; Depth } (Depth: levels of folders below it looked into).
# The remembered file's folder; this kit, its parent, every kit in kits.txt and their parents; Downloads, Desktop and
# Documents (where Windows says they are: a folder OneDrive moved is followed); the game-list folders of every emulator
# whose config the PC has (the kit's emulator\user, %APPDATA% / %LOCALAPPDATA% \<emulator>\config\qt-config.ini
# Paths\gamedirs, \<emulator>\Config.json game_dirs as Ryujinx writes); the Longshot installs and their profiles
# (longshot-find.ps1 Find-LongshotInstalls, when dot-sourced); then the root of every ready fixed or removable drive.
# $Drives: tests ($null = the PC's). No guessed folder names: each place is from an API or a file the PC has.
function Get-KitNupPlaces([string]$Remembered, [string]$Kit, $Drives = $null) {
    $out = New-Object System.Collections.ArrayList
    $add = { param($d, [int]$depth) if ("$d".Trim()) { [void]$out.Add([pscustomobject]@{ Path = "$d".Trim(); Depth = $depth }) } }
    if ($Remembered) { try { & $add (Split-Path -Parent $Remembered) 2 } catch { } }
    $kits = @()
    if ($Kit) { $kits += $Kit }
    try {
        $lad = if (Get-Command Get-LongshotLocalAppData -ErrorAction SilentlyContinue) { Get-LongshotLocalAppData } else { $env:LOCALAPPDATA }
        $list = if ($lad) { Join-KitPath $lad 'OoT-Coop\kits.txt' } else { '' }
        if ($list -and (Test-Path -LiteralPath $list -PathType Leaf)) { $kits += @(Get-Content -LiteralPath $list | ForEach-Object { "$_".Trim() } | Where-Object { $_ }) }
    } catch { }
    foreach ($k in $kits) {
        if (-not (Test-KitPathDrive $k)) { continue }
        & $add $k 2
        try { & $add (Split-Path -Parent $k) 2 } catch { }
    }
    # Downloads: the shell's own record of it (User Shell Folders, the Downloads known folder), else <profile>\Downloads.
    $dl = ''
    try { $dl = "$((Get-ItemProperty -LiteralPath 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\Shell Folders' -ErrorAction Stop).'{374DE290-123F-4565-9164-39C4925E467B}')" } catch { }
    if (-not $dl -and $env:USERPROFILE) { $dl = Join-KitPath $env:USERPROFILE 'Downloads' }
    & $add $dl 2
    foreach ($sf in 'Desktop', 'MyDocuments', 'UserProfile') { try { & $add ([Environment]::GetFolderPath($sf)) 2 } catch { } }
    foreach ($d in @(Get-KitEmulatorGameDirs $Kit)) { & $add $d 2 }
    if (Get-Command Find-LongshotInstalls -ErrorAction SilentlyContinue) {
        try {
            foreach ($i in @(Find-LongshotInstalls)) {
                if ($i.Version) { & $add ([string]$i.Version) 1 }
                if ($i.Profile) { & $add ([string]$i.Profile) 1 }
            }
        } catch { }
    }
    if ($null -eq $Drives) {
        $Drives = @()
        try {
            foreach ($dr in [System.IO.DriveInfo]::GetDrives()) {
                try { if (($dr.DriveType -eq 'Fixed' -or $dr.DriveType -eq 'Removable') -and $dr.IsReady) { $Drives += $dr.RootDirectory.FullName } } catch { }
            }
        } catch { }
    }
    foreach ($r in $Drives) { & $add $r 2 }
    return $out.ToArray()
}

# The game-list folders of the emulators this PC has: qt-config.ini (Paths\gamedirs\N\path, as dumpcheck.py game_dirs
# reads it) of the kit's emulator and of every %APPDATA% / %LOCALAPPDATA% folder that has <folder>\config\qt-config.ini,
# and game_dirs of every <folder>\Config.json there (Ryujinx). Only files that are there are read; nothing named by guess.
function Get-KitEmulatorGameDirs([string]$Kit) {
    $inis = @(); $jsons = @()
    if ($Kit) { $inis += Join-KitPath $Kit 'emulator\user\config\qt-config.ini' }
    foreach ($root in @($env:APPDATA, $env:LOCALAPPDATA)) {
        if (-not $root) { continue }
        try {
            foreach ($d in [System.IO.Directory]::GetDirectories($root)) {
                $inis += Join-KitPath $d 'config\qt-config.ini'
                $jsons += Join-KitPath $d 'Config.json'
            }
        } catch { }
    }
    $out = @()
    foreach ($ini in $inis) {
        try {
            if (-not [System.IO.File]::Exists($ini)) { continue }
            foreach ($l in [System.IO.File]::ReadAllLines($ini)) {
                if ($l.Trim() -match '^Paths\\gamedirs\\\d+\\path=(.+)$' -and $Matches[1] -notin 'SDMC', 'UserNAND', 'SysNAND') { $out += ($Matches[1].Trim() -replace '/', '\') }
            }
        } catch { }
    }
    foreach ($j in $jsons) {
        try {
            if (-not [System.IO.File]::Exists($j) -or (New-Object System.IO.FileInfo($j)).Length -gt 4MB) { continue }
            $t = [System.IO.File]::ReadAllText($j)
            if ($t -notmatch '"game_dirs"') { continue }
            foreach ($d in @(($t | ConvertFrom-Json).game_dirs)) { if ($d) { $out += ("$d" -replace '/', '\') } }
        } catch { }
    }
    return $out
}

# Every good game file in $Places (Get-KitNupPlaces when $null; a plain string is a place 2 levels deep), in place order:
# @( @{ Path; Size; Date } ). Names only (*.nup), each checked by $Check (dumpcheck.py: the right title and version, from
# the file's header): $true = the game; a string = why not (kept in $script:KitNupWhy when it is the only .nup found).
# Fast and safe: never a folder in KitNupSkipDirs, starting with '.' or '$', or a junction / link (no loops); no cloud
# placeholder (OneDrive files not on this PC: never downloaded by a look); every error skipped; the whole search stops at
# $BudgetMs ($Clock: tests; $script:KitNupBudgetHit says it stopped) and what was found by then is used. Read only.
# The same file twice (same size: the same game version, so the same file) counts once; one with the remembered file's
# name comes first.
function Find-KitGameNups([string]$Remembered, [string]$Kit, [scriptblock]$Check, $Places = $null, [int]$BudgetMs = 10000, [scriptblock]$Clock = $null) {
    $script:KitNupBudgetHit = $false
    $script:KitNupWhy = ''
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    if (-not $Clock) { $Clock = { $watch.ElapsedMilliseconds } }
    if ($null -eq $Places) { $Places = Get-KitNupPlaces $Remembered $Kit }
    $dirSeen = @{}; $fileSeen = @{}
    $good = New-Object System.Collections.ArrayList
    $whys = @(); $looked = 0
    $skip = $script:KitNupSkipDirs
    :places foreach ($pl in @($Places)) {
        if ($null -eq $pl) { continue }
        $root = if ($pl -is [string]) { $pl } else { [string]$pl.Path }
        $depth = if ($pl -is [string]) { 2 } else { [int]$pl.Depth }
        if (-not $root -or -not (Test-KitPathDrive $root)) { continue }
        $queue = New-Object System.Collections.Queue
        $queue.Enqueue(@($root, 0))
        while ($queue.Count -gt 0) {
            if ((& $Clock) -ge $BudgetMs) { $script:KitNupBudgetHit = $true; break places }
            $item = $queue.Dequeue()
            $dir = [string]$item[0]; $level = [int]$item[1]
            try {
                $di = New-Object System.IO.DirectoryInfo($dir)
                if (-not $di.Exists) { continue }
                if ($level -gt 0 -and ([int]$di.Attributes -band 0x400)) { continue }   # (a junction or link: never followed)
                $key = $di.FullName.TrimEnd('\').ToLowerInvariant()
                $left = $depth - $level
                if ($dirSeen.ContainsKey($key) -and $dirSeen[$key] -ge $left) { continue }
                $scanFiles = -not $dirSeen.ContainsKey($key)
                $dirSeen[$key] = $left
                if ($scanFiles) {
                    $files = @()
                    try { $files = @($di.GetFiles('*.nup')) } catch { }
                    foreach ($f in $files) {
                        if ($f.Extension -ine '.nup') { continue }   # (*.nup also matches *.nupkg in Windows' own search)
                        if ([int]$f.Attributes -band 0x441000) { continue }   # (offline / recall on open or access: cloud placeholder)
                        $fk = $f.FullName.ToLowerInvariant()
                        if ($fileSeen.ContainsKey($fk)) { continue }
                        $fileSeen[$fk] = $true
                        if ((& $Clock) -ge $BudgetMs) { $script:KitNupBudgetHit = $true; break places }
                        $looked++
                        $r = $false
                        try { $r = & $Check $f.FullName } catch { }
                        if ($r -is [array]) { $r = $r[-1] }
                        if ($r -eq $true) { [void]$good.Add([pscustomobject]@{ Path = $f.FullName; Size = $f.Length; Date = $f.LastWriteTime }) }
                        elseif ($r -is [string] -and $r) { $whys += $r }
                    }
                }
                if ($level -lt $depth) {
                    $subs = @()
                    try { $subs = @($di.GetDirectories()) } catch { }
                    foreach ($s in $subs) {
                        $n = $s.Name.ToLowerInvariant()
                        if ($n.StartsWith('.') -or $n.StartsWith('$') -or $skip -contains $n) { continue }
                        if ([int]$s.Attributes -band 0x400) { continue }
                        $queue.Enqueue(@($s.FullName, ($level + 1)))
                    }
                }
            } catch { }
        }
    }
    if ($looked -eq 1 -and $good.Count -eq 0 -and $whys.Count -eq 1) { $script:KitNupWhy = $whys[0] }
    $list = @($good.ToArray())
    if ($Remembered -and $list.Count -gt 1) {
        $leaf = ''
        try { $leaf = Split-Path -Leaf $Remembered } catch { }
        if ($leaf) { $list = @($list | Where-Object { [System.IO.Path]::GetFileName($_.Path) -ieq $leaf }) + @($list | Where-Object { [System.IO.Path]::GetFileName($_.Path) -ine $leaf }) }
    }
    $sizes = @{}
    $out = @()
    foreach ($g in $list) {
        if ($sizes.ContainsKey([string]$g.Size)) { continue }
        $sizes[[string]$g.Size] = $true
        $out += $g
    }
    return $out
}

# The one game file Find-KitGameNups found when it found exactly one (after the remembered name and same-file rules),
# else '' (none, or several the caller asks about). The pack retry's and the build's quiet look before 0.14.1.
function Find-KitGameNup([string]$Remembered, [string]$Kit, [scriptblock]$Check, $Places = $null) {
    $f = @(Find-KitGameNups $Remembered $Kit $Check $Places)
    if ($f.Count -eq 1) { return [string]$f[0].Path }
    if ($f.Count -gt 1 -and $Remembered) {
        $leaf = ''
        try { $leaf = Split-Path -Leaf $Remembered } catch { }
        $same = @($f | Where-Object { [System.IO.Path]::GetFileName($_.Path) -ieq $leaf })
        if ($same.Count -eq 1) { return [string]$same[0].Path }
    }
    return ''
}

# One game file from what the search found: one -> it, said ("Found your game file: <path>"); several -> a numbered list
# (path, size, date), Enter = 1, a number, or another .nup dragged in; a window nobody sits at (input redirected, or the
# question timed out after $Seconds) -> number 1, said. '' when $Found is empty. $ReadLine / $Redirected: tests.
# $List (Choose Game File, Request-KitNewerNup's menu way): one found is listed and asked about too.
function Select-KitGameNup($Found, [int]$Seconds = 0, $ReadLine = $null, $Redirected = $null, [switch]$List) {
    $f = @($Found | Where-Object { $_ })
    if ($f.Count -eq 0) { return '' }
    if ($f.Count -eq 1 -and -not $List) { Write-Host "Found your game file: $($f[0].Path)"; return [string]$f[0].Path }
    if ($List) { Write-Host 'Game files (.nup) found on this PC:' } else { Write-Host 'Found more than one copy of your game file (.nup):' }
    for ($i = 0; $i -lt $f.Count; $i++) {
        $when = ''
        try { $when = ([datetime]$f[$i].Date).ToString('yyyy-MM-dd') } catch { }
        Write-Host ('  {0}. {1}  ({2:N1} GB, {3})' -f ($i + 1), $f[$i].Path, ([double]$f[$i].Size / 1GB), $when)
    }
    if ($null -eq $Redirected) { $Redirected = $true; try { $Redirected = [Console]::IsInputRedirected } catch { } }
    if ($Redirected -and -not $ReadLine) { Write-Host "No one to ask in this window: number 1 is used ($($f[0].Path))."; return [string]$f[0].Path }
    for ($try = 0; $try -lt 20; $try++) {
        Write-Host "Type the number of the one to use and press Enter (Enter alone = 1), or drag another .nup into this window:"
        $script:KitLineTimedOut = $false
        $a = if ($ReadLine) { "$(& $ReadLine)" } elseif (Get-Command Read-KitPath -ErrorAction SilentlyContinue) { "$(Read-KitPath $Seconds { param($p) $p -like '*.nup' })" } else { "$(Read-Host)" }
        $a = $a.Trim().Trim('"').Trim()
        if (-not $a) {
            if ($script:KitLineTimedOut) { Write-Host "No answer: number 1 is used ($($f[0].Path))." }
            return [string]$f[0].Path
        }
        $n = 0
        if ([int]::TryParse($a, [ref]$n) -and $n -ge 1 -and $n -le $f.Count) { return [string]$f[$n - 1].Path }
        $isFile = $false
        try { $isFile = Test-Path -LiteralPath $a -PathType Leaf } catch { }
        if ($isFile -and $a -like '*.nup') { return $a }
        if ($isFile) { Write-Host "  $a is not a .nup game file." -ForegroundColor Yellow }
        else { Write-Host "  Not one of the numbers 1 to $($f.Count), and no file at $a." -ForegroundColor Yellow }
    }
    return [string]$f[0].Path
}

# The look every .nup question makes first: "Looking for your game file..." then Find-KitGameNups and Select-KitGameNup.
# '' when nothing good was found (said in one line; the only .nup found being another version: dumpcheck's words) and
# the caller asks as before. $Places / $ReadLine / $Redirected: tests.
function Find-KitGameNupAnswer([string]$Remembered, [string]$Kit, [scriptblock]$Check, [int]$Seconds = 0, $Places = $null, $ReadLine = $null, $Redirected = $null) {
    Write-Host 'Looking for your game file (.nup) on this PC...'
    $found = @()
    try { $found = @(Find-KitGameNups $Remembered $Kit $Check $Places) } catch { }
    if ($found.Count -eq 0) {
        if ($script:KitNupWhy) { Write-Host "  The only .nup found is not the one co-op needs: $(("$($script:KitNupWhy)" -replace '^\s*-\s*', ''))" -ForegroundColor Yellow }
        else { Write-Host '  No game file found on this PC.' }
        return ''
    }
    return (Select-KitGameNup $found $Seconds $ReadLine $Redirected)
}

# The .nup check every finder uses: dumpcheck.py --romfs <file> with $Python. $true = the game; else dumpcheck's lines.
function New-KitNupCheck([string]$Python, [string]$DumpCheck, [string]$UserDir) {
    return {
        param($p)
        $ErrorActionPreference = 'Continue'
        $o = @(& $Python -I -B $DumpCheck --user-dir $UserDir --romfs $p 2>&1 | ForEach-Object { "$_" })
        if ($LASTEXITCODE -eq 0) { return $true }
        return [string](($o | Where-Object { $_ -match '^\s*-\s' }) -join ' ')
    }.GetNewClosure()
}

# A new game file beside the stored one (0.14.1; player report 12-10: a fresh .nup put on the PC was ignored while the
# old one was still there, and only an edit of profile.json or deleting the old file changed it). At each start with a
# good stored .nup only three folders are looked at, names, size and date, no subfolders and no check program (a few
# ms): the stored file's own folder, the kit folder and its parent. A .nup there that is not the stored one, is newer
# than it and was not answered before is checked ($Check: New-KitNupCheck) and asked about once (Request-KitNewerNup).
# The answers ($Note, beside the stored answer, never in it: profile.json and game-files.txt keep their format): one
# line per file, "<path lower case><TAB><size><TAB><write time, UTC ticks>", so a file replaced later is new again.
function Get-KitNupAnswerKey($File) { return ('{0}' + [char]9 + '{1}' + [char]9 + '{2}') -f $File.FullName.ToLowerInvariant(), $File.Length, $File.LastWriteTimeUtc.Ticks }
function Get-KitNupNewTime($File) { if ($File.CreationTimeUtc -gt $File.LastWriteTimeUtc) { return $File.CreationTimeUtc }; return $File.LastWriteTimeUtc }
function Add-KitNupAnswer([string]$Note, $File) {
    try {
        $d = Split-Path -Parent $Note
        if ($d -and -not (Test-Path -LiteralPath $d)) { New-Item -ItemType Directory -Force -Path $d | Out-Null }
        [System.IO.File]::AppendAllText($Note, (Get-KitNupAnswerKey $File) + "`n")
    } catch { }
}
# The new .nup files beside $Stored (FileInfo, newest first): see above. Never a junction's target or a subfolder, never a
# cloud placeholder (not on this PC yet), never a drive that is gone; @() when $Stored is no file.
function Find-KitNewerNups([string]$Stored, [string]$Kit, [string]$Note = '') {
    $out = New-Object System.Collections.ArrayList
    try {
        if (-not $Stored -or -not (Test-KitPathDrive $Stored)) { return @() }
        $s = New-Object System.IO.FileInfo($Stored)
        if (-not $s.Exists) { return @() }
        $answered = @{}
        if ($Note -and (Test-Path -LiteralPath $Note -PathType Leaf)) {
            foreach ($l in [System.IO.File]::ReadAllLines($Note)) { if ($l.Trim()) { $answered[$l.Trim()] = $true } }
        }
        $dirs = @($s.DirectoryName)
        if ($Kit) { $dirs += $Kit; try { $dirs += (Split-Path -Parent $Kit) } catch { } }
        $seen = @{}; $fileSeen = @{}
        foreach ($d in $dirs) {
            if (-not $d -or -not (Test-KitPathDrive $d)) { continue }
            try {
                $di = New-Object System.IO.DirectoryInfo($d)
                if (-not $di.Exists) { continue }
                $k = $di.FullName.TrimEnd('\').ToLowerInvariant()
                if ($seen.ContainsKey($k)) { continue }
                $seen[$k] = $true
                foreach ($f in @($di.GetFiles('*.nup'))) {
                    if ($f.Extension -ine '.nup') { continue }   # (*.nup also matches *.nupkg in Windows' own search)
                    if ([int]$f.Attributes -band 0x441000) { continue }   # (cloud placeholder: never opened)
                    if ($f.FullName -ieq $s.FullName -or $fileSeen.ContainsKey($f.FullName.ToLowerInvariant())) { continue }
                    # (newer: written or put there after the stored file; a copy made in Explorer keeps the old file's
                    # write time but gets a new creation time, so a fresh copy beside the old one counts too)
                    if ((Get-KitNupNewTime $f) -le $s.LastWriteTimeUtc) { continue }
                    if ($answered.ContainsKey((Get-KitNupAnswerKey $f))) { continue }
                    $fileSeen[$f.FullName.ToLowerInvariant()] = $true
                    [void]$out.Add($f)
                }
            } catch { }
        }
    } catch { }
    return @($out.ToArray() | Sort-Object { Get-KitNupNewTime $_ } -Descending)
}
# The one question per new file: "Found another game file: <path> (<GB>, <date>). Use it?" Y -> its path (the caller
# stores it as every answer is stored and builds from it); Enter or anything else -> kept, remembered in $Note, never asked
# again; no answer in $Seconds -> kept, asked again next start. A file the check names as another game or version is said
# in the check's own words and remembered, never offered. A start nobody sits at (input redirected) is never asked
# and nothing is checked or remembered. '' when the stored file stays. $ReadLine / $Redirected: tests.
function Request-KitNewerNup([string]$Stored, [string]$Kit, [scriptblock]$Check, [string]$Note, [int]$Seconds = 60, $ReadLine = $null, $Redirected = $null) {
    if (-not $Stored -or -not $Check -or -not $Note) { return '' }
    if ($null -eq $Redirected) { $Redirected = $true; try { $Redirected = [Console]::IsInputRedirected } catch { } }
    if ($Redirected -and -not $ReadLine) { return '' }
    foreach ($f in @(Find-KitNewerNups $Stored $Kit $Note)) {
        $r = $false
        try { $r = & $Check $f.FullName } catch { }
        if ($r -is [array]) { $r = $r[-1] }
        if ($r -ne $true) {
            # (only the check's own reason is remembered: a check that could not run asks again next start)
            if ($r -is [string] -and $r.Trim()) {
                Write-Host "Another .nup beside your game file is not the one co-op needs: $(($r -replace '^\s*-\s*', ''))" -ForegroundColor Yellow
                Add-KitNupAnswer $Note $f
            }
            continue
        }
        Write-Host ('Found another game file: {0} ({1:N1} GB, {2}).' -f $f.FullName, ($f.Length / 1GB), (Get-KitNupNewTime $f).ToLocalTime().ToString('yyyy-MM-dd HH:mm'))
        Write-Host "  The one you use now: $Stored"
        Write-Host 'Use the new one? Type Y and press Enter to use it (Enter alone = keep the one you have):'
        $script:KitLineTimedOut = $false
        if (-not $ReadLine -and -not (Get-Command Read-TimedLine -ErrorAction SilentlyContinue)) {
            $cm = Join-Path $PSScriptRoot 'console-mode.ps1'
            if (Test-Path -LiteralPath $cm) { . $cm }
        }
        $a = if ($ReadLine) { "$(& $ReadLine)" } elseif (Get-Command Read-TimedLine -ErrorAction SilentlyContinue) { "$(Read-TimedLine $Seconds)" } else { "$(Read-Host)" }
        if ($a.Trim().Trim('"') -match '^(?i)y(es)?$') { Write-Host "  Using $($f.FullName) from now on."; return $f.FullName }
        if ($script:KitLineTimedOut) { Write-Host '  Kept the one you have (asked again at the next start).'; return '' }
        Add-KitNupAnswer $Note $f
        Write-Host '  Kept the one you have. Not asked about that file again (Tools\Choose Game File.bat picks another one any time).'
    }
    return ''
}

# --- Hookshot: what the kit's game needs before it starts (updates without player steps) ---

# The kit's Hookshot game folder: hookshot\game-folder.txt (hookshot-build.ps1 writes it), else hookshot\game.
# The file holds a path relative to the kit (hookshot\game) or, for -Out, a full one. Kits up to 0.10.1 wrote
# their own hookshot\game as a full path: a copy of such a kit (a player's "oot-coop-v0.10.1 - Copy" for two
# players on one PC) or a moved one then named the other kit's game, and both started one exe. A full path that
# is another kit's default game (<folder>\hookshot\game) is never followed: this kit uses its own.
function Get-KitHookshotGame([string]$Kit) {
    $own = Join-Path $Kit 'hookshot\game'
    $where = Join-Path $Kit 'hookshot\game-folder.txt'
    if (Test-Path -LiteralPath $where) {
        $g = "$(Get-Content -LiteralPath $where -TotalCount 1)".Trim()
        if ($g -and -not [System.IO.Path]::IsPathRooted($g)) { return (Join-Path $Kit $g) }
        # (row 505: a -Out game on a drive that is not there now, e.g. an unplugged USB drive E:, is not followed: every
        # Join-Path on it would stop the start; the 0.13 build said 'moved' and named it)
        if ($g -and -not (Test-KitOtherKitGame $Kit $g) -and (Test-KitPathDrive $g)) { return $g }
    }
    return $own
}

# Row 505 (a player's build stopped: "Cannot find drive. A drive with the name 'E' does not exist."): a path the kit
# remembered (kits.txt, game-folder.txt, game-files.txt, another kit's folder) can be on a drive that is gone now (an
# unplugged USB drive, a removed card reader, a disconnected network drive). Join-Path asks PowerShell for the drive and
# throws then; Test-Path -LiteralPath, Split-Path and [System.IO.Path] do not. Every remembered path goes through these.
# Is $Path's drive one PowerShell has now? ($true for a relative or \\server\share path: Join-Path takes those.)
function Test-KitPathDrive([string]$Path) {
    if (-not $Path) { return $false }
    if ($Path -notmatch '^([A-Za-z]):') { return $true }
    return [bool](Get-PSDrive -Name $Matches[1] -PSProvider FileSystem -ErrorAction SilentlyContinue)
}
# $Base\$Child exactly as Join-Path makes it, without asking for the drive: a gone drive never throws. A rooted $Child
# is joined under $Base as Join-Path does ([IO.Path]::Combine would drop $Base); / becomes \. An empty $Base throws as
# Join-Path does (callers inside try rely on that); '\' is not empty (Join-Path '\' 'x' = \x).
function Join-KitPath([string]$Base, [string]$Child) {
    if (-not $Base) { throw "Join-KitPath: the folder to join to is empty" }
    return ($Base.TrimEnd('\', '/') + '\' + "$Child".TrimStart('\', '/')) -replace '/', '\'
}
# Row 505 (whole class): in every script that dot-sources this file, Join-Path is this function (a function shadows the
# cmdlet of the same name), so no kit join asks for the drive of a remembered, given or found folder on an unplugged
# drive. Kit calls are the two-argument positional form only (launch_test.ps1 scans for -Resolve, -ChildPath,
# pipelines and arrays); -Path still takes several folders as the cmdlet does (one join each).
function Join-Path([string[]]$Path, [string]$ChildPath) {
    if ($null -eq $Path -or $Path.Count -eq 0) { throw "Join-Path: the folder to join to is empty" }
    foreach ($p in $Path) { Join-KitPath $p $ChildPath }
}

# A folder removed or moved while something may still hold a file in it for a moment: antivirus scanning a fresh
# unzip, Explorer or the search indexer, a python.exe that just ended (a 0.10.1 player: "Access to the path
# 'D:\coop\hookshot\tools.new' is denied", as admin too). Tried again for $Seconds; a move then falls back to
# robocopy /MOVE (it copies what is held and leaves only that behind). Returns '' when done, else why not.
# ($OnWait: tests; it runs before each wait.)
function Remove-KitFolderRetry([string]$Path, [int]$Seconds = 30, [int]$WaitMs = 500, [scriptblock]$OnWait = $null) {
    $until = [DateTime]::UtcNow.AddSeconds($Seconds)
    while ($true) {
        if (-not (Test-Path -LiteralPath $Path)) { return '' }
        try { Remove-Item -LiteralPath $Path -Recurse -Force -ErrorAction Stop; return '' } catch { $why = $_.Exception.Message }
        if ([DateTime]::UtcNow -ge $until) { return $why }
        if ($OnWait) { & $OnWait }
        Start-Sleep -Milliseconds $WaitMs
    }
}
function Move-KitFolderRetry([string]$From, [string]$To, [int]$Seconds = 30, [int]$WaitMs = 500, [scriptblock]$OnWait = $null) {
    $until = [DateTime]::UtcNow.AddSeconds($Seconds)
    $why = ''
    while ($true) {
        # (Directory.Move: one rename or nothing; a Move-Item that fails half way leaves a part of $To, and the next
        # try then moves $From INTO it)
        try { [System.IO.Directory]::Move($From, $To); return '' } catch { $why = $_.Exception.InnerException.Message; if (-not $why) { $why = $_.Exception.Message } }
        if ([DateTime]::UtcNow -ge $until) { break }
        if ($OnWait) { & $OnWait }
        Start-Sleep -Milliseconds $WaitMs
    }
    if (-not (Test-Path -LiteralPath $From)) { return $why }
    & robocopy $From $To /MOVE /E /R:3 /W:2 /NFL /NDL /NJH /NJS /NP | Out-Null
    $code = $LASTEXITCODE
    $global:LASTEXITCODE = 0
    if ($code -ge 8) { return "$why (robocopy $code)" }
    # (what robocopy copied but could not delete stays in $From: gone later, or with the next build)
    Remove-KitFolderRetry $From 2 $WaitMs | Out-Null
    return ''
}

# Is $Game the default game folder of a kit other than $Kit (<that kit>\hookshot\game)?
function Test-KitOtherKitGame([string]$Kit, [string]$Game) {
    try {
        $full = [System.IO.Path]::GetFullPath($Game).TrimEnd('\')
        $mine = [System.IO.Path]::GetFullPath((Join-Path $Kit 'hookshot\game')).TrimEnd('\')
    } catch { return $false }
    if ($full -ieq $mine) { return $false }
    return ((Split-Path -Leaf $full) -ieq 'game') -and ((Split-Path -Leaf (Split-Path -Parent $full)) -ieq 'hookshot')
}

# longshot.exe of a game folder (a builder's game folder has it in bin\), or $null. -Old: also an older game's
# hookshot.exe (start-checks.ps1 Get-KitGameQuarantined).
function Get-KitHookshotExe([string]$Game, [switch]$Old) {
    if (-not $Game) { return $null }
    $names = @('bin\longshot.exe', 'longshot.exe')
    if ($Old) { $names += @('bin\hookshot.exe', 'hookshot.exe') }
    foreach ($p in @($names | ForEach-Object { Join-KitPath $Game $_ })) {   # (Join-KitPath: row 505)
        if (Test-Path -LiteralPath $p) { return $p }
    }
    return $null
}

# The game folders collect-logs looks in for longshot_log.txt, as the kit's start finds its game, then wider (a player
# could not find the logs, and the zip had none: 0.11.0): the start's own game (Get-KitHookshotGame, which follows
# hookshot\game-folder.txt), the kit's default hookshot\game, the folder game-folder.txt names even when the start
# would not follow it (another kit's game), and the folder of each longshot.exe running now. $Running: tests.
# Returns each longshot.exe once, in that order.
function Get-KitLogGameExes([string]$Kit, [string[]]$Running = $null) {
    $games = @((Get-KitHookshotGame $Kit), (Join-Path $Kit 'hookshot\game'))
    $where = Join-Path $Kit 'hookshot\game-folder.txt'
    if (Test-Path -LiteralPath $where) {
        $g = "$(Get-Content -LiteralPath $where -TotalCount 1)".Trim()
        if ($g) { $games += $(if ([System.IO.Path]::IsPathRooted($g)) { $g } else { Join-Path $Kit $g }) }
    }
    $exes = @($games | ForEach-Object { Get-KitHookshotExe $_ })
    if ($null -eq $Running) {
        $Running = @(Get-Process longshot, hookshot -ErrorAction SilentlyContinue | ForEach-Object { Get-KitProcessExe $_ } | Where-Object { $_ })
    }
    $exes += $Running
    $seen = @{}
    foreach ($e in @($exes | Where-Object { $_ -and (Test-Path -LiteralPath $_) })) {
        $k = ([System.IO.Path]::GetFullPath($e)).ToLowerInvariant()
        if (-not $seen.ContainsKey($k)) { $seen[$k] = $true; $e }
    }
}

# Where a game's coop.ini and mods\ are (and its longshot_log*.txt up to Longshot rc.3): beside longshot.exe, and for
# a builder's bin\ layout (bin\longshot.exe beside image.bin) the game folder above it, where Longshot writes them
# (hos_paths.h: hos_game_path_a gives the folder's path then). Each folder once, the game folder first.
# Longshot rc.4 writes its log into logs\ in that folder: Get-KitHookshotLogFiles looks in both.
function Get-KitHookshotLogDirs([string]$Exe) {
    if (-not $Exe) { return @() }
    $dir = Split-Path -Parent $Exe
    $up = Split-Path -Parent $dir
    if ((Split-Path -Leaf $dir) -ieq 'bin' -and $up -and (Test-Path -LiteralPath (Join-Path $up 'image.bin'))) {
        return @($up, $dir)
    }
    return @($dir)
}

# The game's log files (longshot_log*.txt, hookshot_log*.txt) for one game folder of Get-KitHookshotLogDirs: in it
# (Longshot up to rc.3, 0.11.1's games) and in its logs\ (rc.4). Each as @{ File; Sub } with Sub '' or 'logs'.
# -LongshotOnly: longshot_log*.txt only.
function Get-KitHookshotLogFiles([string]$Dir, [switch]$LongshotOnly) {
    if (-not $Dir) { return @() }
    $names = if ($LongshotOnly) { @('longshot_log*.txt') } else { @('longshot_log*.txt', 'hookshot_log*.txt') }
    foreach ($sub in '', 'logs') {
        $d = if ($sub) { Join-Path $Dir $sub } else { $Dir }
        if (-not (Test-Path -LiteralPath $d -PathType Container)) { continue }
        Get-ChildItem (Join-Path $d '*') -Include $names -File -ErrorAction SilentlyContinue |
            ForEach-Object { [pscustomobject]@{ File = $_; Sub = $sub } }
    }
}

# What a game folder keeps about its crashes and hangs, for collect-logs (player report fabosteo 12-01: the crash
# record of an earlier crash, named by 'coop: title: the game crashed last time (crash-<UTC>.txt)', was not in the
# zip). Each as @{ File; Sub; Binary }, Sub the folder under $Dir:
# - bug-reports\pending: Longshot's crash records crash-<UTC>.txt and unclean-<UTC>.txt (host/hos_crash_record.c,
#   at most 15 kept) and the report its crash window saved, report-<UTC>.txt (host/hos_crash_dialog.c)
# - bug-reports\coop-stuck: ours, stuck-<UTC>.txt (a game that stopped, hookshot/src/coop_problem_ask.h)
# - cache: longshot_driver_faults.txt, the shaders the graphics driver crashed on (gpu/vk/vk_draw.cpp; row 154);
#   beside the game too, where a game from before cache\ (host/game_layout.c) left it
# - bug-reports\local-only: Longshot's minidumps *.dmp, only with -WithDumps (memory images: they cannot be masked),
#   the newest 2, and the .outcome.txt beside each
function Get-KitGameCrashFiles([string]$Dir, [switch]$WithDumps) {
    if (-not $Dir -or -not (Test-Path -LiteralPath $Dir -PathType Container)) { return @() }
    $take = {
        param([string]$Sub, [string[]]$Include, [bool]$Binary)
        $d = if ($Sub) { Join-Path $Dir $Sub } else { $Dir }
        if (Test-Path -LiteralPath $d -PathType Container) {
            Get-ChildItem (Join-Path $d '*') -Include $Include -File -ErrorAction SilentlyContinue |
                ForEach-Object { [pscustomobject]@{ File = $_; Sub = $Sub; Binary = $Binary } }
        }
    }
    # (v4 keeps bug-reports in diagnostics\, appendix A2: both looked in)
    foreach ($bugs in 'bug-reports', 'diagnostics\bug-reports') {
        & $take "$bugs\pending" @('crash-*.txt', 'unclean-*.txt', 'report-*.txt') $false
        & $take "$bugs\coop-stuck" @('stuck-*.txt') $false
    }
    & $take 'cache' @('longshot_driver_faults.txt') $false
    & $take '' @('longshot_driver_faults.txt') $false
    if ($WithDumps) {
        $dumps = @(@('bug-reports', 'diagnostics\bug-reports') | ForEach-Object { & $take "$_\local-only" @('*.dmp') $true } | Sort-Object { $_.File.LastWriteTime } -Descending | Select-Object -First 2)
        foreach ($dmp in $dumps) {
            $dmp
            $outcome = Join-Path $dmp.File.DirectoryName ($dmp.File.BaseName + '.outcome.txt')
            if (Test-Path -LiteralPath $outcome -PathType Leaf) {
                [pscustomobject]@{ File = (Get-Item -LiteralPath $outcome); Sub = $dmp.Sub; Binary = $false }
            }
        }
    }
}

# A mod's name as patch 0011's host/mods.c (hos_coop_mods.h) compares them: ASCII letters without case, '\' as '/'.
function ConvertTo-KitModFold([string]$Name) {
    $chars = $Name.Replace('\', '/').ToCharArray()
    for ($i = 0; $i -lt $chars.Length; $i++) {
        if ([int]$chars[$i] -ge 65 -and [int]$chars[$i] -le 90) { $chars[$i] = [char]([int]$chars[$i] + 32) }
    }
    return [string]::new($chars)
}

# Rows 239/240 (black-join-0119): a game whose build-made files were being written when the window closed (a build, a
# kept build put back, a copy from the game cache) still had the coop-built-from.txt of the build before it, so the next
# start took the mixed files for that build: it kept them as that build for later and started them, and the world never
# drew. Now coop-build-unfinished.txt goes into the game folder before anything writes those files and leaves only after
# the new coop-built-from.txt is written: while it is there the game is never ready, never kept, and the module says so
# on the title when the game is started some other way (coop_hookshot.cpp, kGameUnfinishedFile).
$KitGameUnfinishedFile = 'coop-build-unfinished.txt'

function Get-KitVariantKey([string]$Text) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try { $bytes = $sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes($Text)) } finally { $sha.Dispose() }
    return ((($bytes | ForEach-Object { $_.ToString('x2') }) -join '').Substring(0, 20))
}


# No internet on this PC: no network adapter up, or github.com (where the kit's downloads are) cannot be reached
# in a few seconds. OOT_COOP_OFFLINE=1 says offline and =0 online, with no probe (tests). Behind a proxy it is never
# offline: a direct connect is often blocked there while the kit's downloads (the system proxy) work.
function Test-KitOffline {
    if ($env:OOT_COOP_OFFLINE -eq '1') { return $true }
    if ($env:OOT_COOP_OFFLINE -eq '0') { return $false }
    if (Test-KitProxied) { return $false }
    try { if (-not [System.Net.NetworkInformation.NetworkInterface]::GetIsNetworkAvailable()) { return $true } } catch { }
    $client = New-Object System.Net.Sockets.TcpClient
    try {
        $try = $client.BeginConnect('github.com', 443, $null, $null)
        if (-not $try.AsyncWaitHandle.WaitOne(4000)) { return $true }
        $client.EndConnect($try)
        return $false
    } catch { return $true } finally { $client.Close() }
}

# github.com goes through a proxy here ($Proxy: the system's, as Invoke-WebRequest uses it; tests pass their own).
# Can't tell: yes (online is the safe answer, the download is then tried as before).
function Test-KitProxied($Proxy = $null) {
    try {
        if (-not $Proxy) { $Proxy = [System.Net.WebRequest]::GetSystemWebProxy() }
        if (-not $Proxy) { return $false }
        $u = [uri]'https://github.com'
        return (-not $Proxy.IsBypassed($u)) -and ($Proxy.GetProxy($u) -ne $u)
    } catch { return $true }
}

# Where the last OOTRR setup said how it went, beside the game's tools\ootrr: 'ok <release>' or 'failed <release>: <why>'
# (one line). The co-op module shows the failure in the game's chat when it finds no ootrr.exe (coop_rando.cpp
# OotrrMissingText), and collect-logs.cmd sends it, so a player who never saw the start window's line still learns why.
$KitOotrrStatusFile = 'tools\ootrr-setup.txt'

function Write-KitOotrrStatus([string]$ExeDir, [string]$Text) {
    try {
        New-Item -ItemType Directory -Force -Path (Join-Path $ExeDir 'tools') | Out-Null
        [System.IO.File]::WriteAllText((Join-Path $ExeDir $KitOotrrStatusFile), "$Text`r`n")
    } catch { }
}

# '' when ootrr.exe starts and ends by itself (its 'shuffle 1 1' prints one number in well under a second and touches
# no file); else why not. An antivirus that blocks or quarantines the program makes the start fail (or the file
# vanish a moment after it was written), which an existence check alone never sees: Velvet's 0.11.5 kit (2026-11-19)
# had a tools\ootrr without ootrr.exe on every start. -Wait: how long to look again for an antivirus's late removal.
function Test-KitOotrrRuns([string]$Exe, [int]$WaitMs = 1500) {
    if (-not (Test-Path -LiteralPath $Exe)) { return 'ootrr.exe is not there after unpacking' }
    try {
        $p = Start-Process -FilePath $Exe -ArgumentList 'shuffle', '1', '1' -WindowStyle Hidden -PassThru -ErrorAction Stop
        $null = $p.Handle   # (Windows PowerShell 5.1: without the handle taken now, ExitCode reads empty after the wait)
        if (-not $p.WaitForExit(30000)) { try { $p.Kill() } catch { }; return 'ootrr.exe did not finish a 1-second test in 30 s' }
        # (review-0116-j N1: a program that starts but fails, e.g. a damaged or half-written exe, is not swapped in either)
        if ($p.ExitCode -ne 0) { return "ootrr.exe failed a 1-second test (exit $($p.ExitCode))" }
    } catch {
        return "Windows did not let ootrr.exe run ($($_.Exception.Message.Trim()))"
    }
    if ($WaitMs -gt 0) { Start-Sleep -Milliseconds $WaitMs }
    if (-not (Test-Path -LiteralPath $Exe)) { return 'ootrr.exe was removed right after it was unpacked (an antivirus took it)' }
    return ''
}

# The folder of extra enemy files beside an OOTRR program (extra-behaviors: enemies/extra in the repository), '' when there
# is none or it holds no enemy file (a .json that is not one of the builder's two own names). There: every seed build with
# that program gets --extra-behaviors <it> (coop_rando.cpp ExtraBehaviors, lib.sh kit_extra_behaviors: one rule).
function Get-KitExtraBehaviors([string]$Ootrr) {
    $dir = Join-Path (Split-Path -Parent $Ootrr) 'extra-behaviors'
    foreach ($f in @(Get-ChildItem -LiteralPath $dir -File -Filter '*.json' -ErrorAction SilentlyContinue)) {
        if (@('fight_cards.json', 'multiplayer.schema.json') -notcontains $f.Name) { return $dir }
    }
    return ''
}

# A folder's files, one "<path, '/'> <sha256>" line each in ordinal order ('' for no folder or an empty one).
function Get-KitFolderText([string]$Dir) {
    if (-not (Test-Path -LiteralPath $Dir -PathType Container)) { return '' }
    $root = ([System.IO.Path]::GetFullPath($Dir)).TrimEnd('\') + '\'
    $rows = [string[]]@(Get-ChildItem -LiteralPath $root -Recurse -File | ForEach-Object {
        "$($_.FullName.Substring($root.Length) -replace '\\', '/') $((Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant())"
    })
    [Array]::Sort($rows, [StringComparer]::Ordinal)
    return ($rows -join "$([char]10)")
}

# The kit's extra enemy files (hookshot\enemies-extra) into <OotrrDir>\extra-behaviors, or that folder away: they go in
# only when the pin says extra_behaviors=1 (its release knows the option) and hold an enemy file. '' or why it failed
# (the folder is then as it was).
function Set-KitExtraBehaviors([string]$From, [string]$OotrrDir, [bool]$On) {
    $to = Join-Path $OotrrDir 'extra-behaviors'
    $new = Join-Path $OotrrDir 'extra-behaviors.new'
    $old = Join-Path $OotrrDir 'extra-behaviors.old'
    try {
        # (a swap stopped between its two moves: the old folder goes back first)
        if (-not (Test-Path -LiteralPath $to) -and (Test-Path -LiteralPath $old)) { [System.IO.Directory]::Move($old, $to) }
        foreach ($d in $new, $old) { if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction Stop } }
        $want = ''
        if ($On -and (Test-Path -LiteralPath $From -PathType Container)) {
            Copy-Item -LiteralPath $From -Destination $new -Recurse -Force -ErrorAction Stop
            # (the same rule as the builds', asked of the copy)
            $hasEnemy = @(Get-ChildItem -LiteralPath $new -File -Filter '*.json' | Where-Object { @('fight_cards.json', 'multiplayer.schema.json') -notcontains $_.Name }).Count -gt 0
            if ($hasEnemy) { $want = Get-KitFolderText $new }
        }
        if ($want -cne (Get-KitFolderText $to) -or (-not $want -and (Test-Path -LiteralPath $to))) {
            if (Test-Path -LiteralPath $to) { [System.IO.Directory]::Move($to, $old) }
            if ($want) {
                try { [System.IO.Directory]::Move($new, $to) }
                catch { if (Test-Path -LiteralPath $old) { [System.IO.Directory]::Move($old, $to) }; throw }
            }
        }
        foreach ($d in $new, $old) { if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue } }
    } catch {
        $msg = if ($_.Exception.InnerException) { $_.Exception.InnerException.Message } else { $_.Exception.Message }
        if (Test-Path -LiteralPath $new) { Remove-Item -LiteralPath $new -Recurse -Force -ErrorAction SilentlyContinue }
        return "$msg".Trim()
    }
    return ''
}

# The randomizer the kit pins (hookshot\OOTRR.txt) into <ExeDir>\tools\ootrr, all or nothing: the zip is downloaded
# (or taken from $Downloads when its SHA-256 is the pinned one), unpacked into tools\ootrr.new, tried
# (Test-KitOotrrRuns), and only then swapped for the old folder. A failure at any step leaves the OOTRR that was
# there as it was (the old way deleted tools\ootrr first, so any later failure left the game with none, every start)
# and writes why into tools\ootrr-setup.txt. A folder a stopped swap left (tools\ootrr.old, no tools\ootrr) is put
# back first. Never touches saves, seeds or other mods. Returns @{ Ok; Why; Release; Had; Lines }:
#   Ok  $true when the pinned OOTRR is in place (already, or now); Why '' or why not ('offline': no internet, no try)
#   Had the release that was there before ('' for none); Lines what to show.
#   ExtraHad, Extra: the extra enemy files that release had and has now (Get-KitFolderText of tools\ootrr\extra-behaviors).
# $ExeDir is the folder that gets tools\ootrr: the game folder on 0.13, the Squadala home on Longshot 4
# (design-v4-kit-mods P3; the module looks there: coop_rando.cpp FindOotrr, OotrrMissingText).
function Install-KitOotrr([string]$Kit, [string]$ExeDir, [string]$Downloads = '') {
    $r = @{ Ok = $false; Why = ''; Release = ''; Had = ''; ExtraHad = ''; Extra = ''; Lines = @() }
    $pin = Join-Path $Kit 'hookshot\OOTRR.txt'
    if (-not (Test-Path -LiteralPath $pin)) { $r.Ok = $true; return $r }   # (a kit without OOTRR brings none)
    $op = @{}
    foreach ($line in @(Get-Content -LiteralPath $pin -ErrorAction SilentlyContinue)) {
        if ($line -match '^\s*([A-Za-z0-9_]+)\s*=\s*(.+?)\s*$') { $op[$Matches[1]] = $Matches[2] }
    }
    $r.Release = "$($op.release)"
    if (-not ($op.release -and $op.url -and $op.windows -match '^[A-Za-z0-9._-]+$' -and $op.windows_sha256 -match '^[0-9a-fA-F]{64}$')) {
        $r.Why = 'hookshot\OOTRR.txt is incomplete'
        $r.Lines += 'hookshot\OOTRR.txt is incomplete: the randomizer is left out.'
        return $r
    }
    $sha = $op.windows_sha256.ToLowerInvariant()
    $want = "$($op.release) $sha"
    $tools = Join-Path $ExeDir 'tools'
    $dir = Join-Path $tools 'ootrr'
    $new = Join-Path $tools 'ootrr.new'
    $old = Join-Path $tools 'ootrr.old'
    $stamp = Join-Path $dir 'coop-ootrr.txt'
    # (a swap stopped between its two moves: the old folder goes back first)
    if (-not (Test-Path -LiteralPath $dir) -and (Test-Path -LiteralPath (Join-Path $old 'ootrr.exe'))) {
        try { [System.IO.Directory]::Move($old, $dir) } catch { }
    }
    $have = if (Test-Path -LiteralPath $stamp) { "$(Get-Content -LiteralPath $stamp -TotalCount 1)".Trim() } else { '' }
    $r.Had = if ($have) { ($have -split ' ')[0] } else { '' }
    $extraDir = Join-Path $dir 'extra-behaviors'
    $r.ExtraHad = Get-KitFolderText $extraDir
    $r.Extra = $r.ExtraHad
    # (once the pinned OOTRR is in place)
    $putExtra = {
        $bad = Set-KitExtraBehaviors (Join-Path $Kit 'hookshot\enemies-extra') $dir ("$($op.extra_behaviors)" -eq '1')
        if ($bad) { $r.Lines += "The extra enemy files could not be put in place ($bad): close the game and start again." }
        $r.Extra = Get-KitFolderText $extraDir
    }
    if ($have -eq $want -and (Test-Path -LiteralPath (Join-Path $dir 'ootrr.exe'))) {
        $r.Ok = $true
        $r.Lines += "randomizer: OOTRR $($op.release) -> $dir (there already)"
        . $putExtra
        Write-KitOotrrStatus $ExeDir "ok $($op.release)"
        return $r
    }
    if (-not $Downloads) { $Downloads = Join-Path $Kit 'hookshot\downloads' }
    $zip = Join-Path $Downloads $op.windows
    $why = ''
    try {
        New-Item -ItemType Directory -Force -Path $Downloads | Out-Null
        if (-not ((Test-Path -LiteralPath $zip) -and (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant() -eq $sha)) {
            if (($env:OOT_COOP_OFFLINE -eq '1' -or $op.url -match '^https?://') -and (Test-KitOffline)) {
                $why = 'offline'
            } else {
                # (kit-mirror: retries and curl.exe too; optional, so two tries, not four)
                $why = Get-KitDownload @("$($op.url)/$($op.windows)") $zip $sha @() 2
                if ($why) { $why = "the download failed ($why)" }
            }
        }
        if (-not $why) {
            if (Test-Path -LiteralPath $new) { Remove-Item -LiteralPath $new -Recurse -Force -ErrorAction Stop }
            New-Item -ItemType Directory -Force -Path $new | Out-Null
            # (the zip holds one folder, OOTRR-<version>-windows-x64\, since 0.8.1 ...-windows-x64-portable\: ootrr.exe, LICENSE, NOTICE, README.md)
            $why = Expand-KitZip $zip $new '' 1
            if ($why) { $why = "unpacking $($op.windows) failed ($why)" }
            else { $why = Test-KitOotrrRuns (Join-Path $new 'ootrr.exe') }
        }
        if (-not $why) {
            [System.IO.File]::WriteAllText((Join-Path $new 'coop-ootrr.txt'), "$want`n")
            if (Test-Path -LiteralPath $old) { Remove-Item -LiteralPath $old -Recurse -Force -ErrorAction Stop }
            # (Directory.Move: one rename or nothing. Move-Item falls back to moving file by file when one file is held,
            # and a failure half way splits the folder in two: seen in the kit test with the old LICENSE held open)
            if (Test-Path -LiteralPath $dir) { [System.IO.Directory]::Move($dir, $old) }
            try { [System.IO.Directory]::Move($new, $dir) }
            catch {
                if ((Test-Path -LiteralPath $old) -and -not (Test-Path -LiteralPath $dir)) { try { [System.IO.Directory]::Move($old, $dir) } catch { } }
                throw
            }
            Remove-Item -LiteralPath $old -Recurse -Force -ErrorAction SilentlyContinue
        }
    } catch {
        # (a file held open: the game or its ootrr.exe still running from this folder)
        $msg = if ($_.Exception.InnerException) { $_.Exception.InnerException.Message } else { $_.Exception.Message }
        $why = "it could not be put in place ($("$msg".Trim())): close the game and start again"
    }
    if (Test-Path -LiteralPath $new) { Remove-Item -LiteralPath $new -Recurse -Force -ErrorAction SilentlyContinue }
    $r.Why = $why
    $kept = if (Test-Path -LiteralPath (Join-Path $dir 'ootrr.exe')) { " The OOTRR that was there ($(if ($r.Had) { $r.Had } else { 'unknown release' })) is kept." } else { '' }
    if ($why -eq 'offline') {
        $r.Lines += "offline: the randomizer (OOTRR $($op.release)) is set up at the next start with internet.$kept"
        Write-KitOotrrStatus $ExeDir "failed $($op.release): this PC had no internet at the last start"
    } elseif ($why) {
        $r.Lines += "The randomizer (OOTRR $($op.release)) was not set up: $why.$kept Co-op and the game work without it; start again (or run Update.bat) to retry."
        if ($why -match 'antivirus|did not let') {
            $r.Lines += "  Windows Security: Virus & threat protection > Protection history: restore/allow ootrr.exe, or add $tools as an exclusion; then start again."
        }
        Write-KitOotrrStatus $ExeDir "failed $($op.release): $why"
    } else {
        $r.Ok = $true
        $r.Lines += "randomizer: OOTRR $($op.release) -> $dir"
        . $putExtra
        Write-KitOotrrStatus $ExeDir "ok $($op.release)"
    }
    return $r
}

# --- OoT Character Select (snaildev99), fetched on the player's PC (hookshot\CHARACTER-SELECT.txt) ----------------
# The kit carries none of the mod's files: Snail is its author and distributor, and its release holds the game's
# characters rebuilt from the game's own files (Nintendo's). At a start the kit asks once (Invoke-KitCharacterSelectStep);
# on yes it downloads his release zip and his characters.json from his GitHub pages, checks each SHA-256 the pin names,
# unpacks the mod's one folder into the game's mods folder and stamps it (coop-charsel.txt). It is on: a mod the Mods
# tab's list does not name is on, and the list is never written here, so a player's Off in the tab stays (also over
# Update.bat, which leaves the game folder alone). Its code patch (exefs) is built into the game by our patches
# 0034/0035: the folder's .ips changes the game's stamp (Get-KitExefsStampLine), so the start's next check asks for
# that build ('mods'), and the puppet pack is made again with the characters (Get-PuppetPackHint).

# The first line of a small file, trimmed ('' when it cannot be read). File.ReadAllLines closes the file at once:
# Get-Content -TotalCount can leave it open for a while, and Windows then refuses to move its folder (CI, f0509dfc).
function Read-KitFirstLine([string]$Path) {
    try { $l = @([System.IO.File]::ReadAllLines($Path)); if ($l.Count) { return "$($l[0])".Trim() } } catch { }
    return ''
}

# The pin's keys, or $null when the kit has no pin (a kit without Character Select) or it is incomplete.
function Get-KitCharacterSelectPin([string]$Kit) {
    $pin = Join-Path $Kit 'hookshot\CHARACTER-SELECT.txt'
    if (-not (Test-Path -LiteralPath $pin)) { return $null }
    $op = @{}
    foreach ($line in @(Get-Content -LiteralPath $pin -ErrorAction SilentlyContinue)) {
        if ($line -match '^\s*([A-Za-z0-9_]+)\s*=\s*(.*?)\s*$') { $op[$Matches[1]] = $Matches[2] }
    }
    if (-not ($op.release -match '^[A-Za-z0-9._-]+$' -and $op.url -match '^https://' -and $op.zip -match '^[A-Za-z0-9._-]+$' -and
              $op.zip_sha256 -match '^[0-9a-fA-F]{64}$' -and $op.zip_folder -and $op.zip_folder -notmatch '\.\.' -and
              $op.folder -match '^[A-Za-z0-9][^\\/:*?"<>|]*$' -and
              $op.overlay_url -match '^https://' -and $op.overlay_sha256 -match '^[0-9a-fA-F]{64}$')) { return $null }
    if ($op.ips_url -and ($op.ips_url -notmatch '^https://' -or $op.ips_sha256 -notmatch '^[0-9a-fA-F]{64}$')) { $op.ips_url = '' }
    if ($op.tool_folder -and ($op.tool_folder -match '\.\.' -or $op.tool_folder -match '^[\\/]')) { return $null }
    return $op
}

# The player's answer: coop-options.ini 'character_select = yes|no|off|ask' wins (ask: the question again; off: his mod
# uninstalled, "Uninstall Character Select.bat"); else the answer
# kept in hookshot\character-select-answer.txt (written at the question; no kit file has that name, so Update.bat keeps it;
# not character-select.txt: Windows names ignore case, and that is the pin CHARACTER-SELECT.txt);
# else 'ask'.
function Get-KitCharacterSelectChoice([string]$Kit) {
    foreach ($line in @(Get-Content -LiteralPath (Join-Path $Kit 'coop-options.ini') -ErrorAction SilentlyContinue)) {
        if ($line -match '^\s*character_select\s*=\s*(yes|no|off|ask)\s*([#;].*)?$') {
            $v = $Matches[1].ToLowerInvariant()
            if ($v -eq 'ask') { Remove-Item -LiteralPath (Join-Path $Kit 'hookshot\character-select-answer.txt') -Force -ErrorAction SilentlyContinue }
            return $v
        }
    }
    $kept = Join-Path $Kit 'hookshot\character-select-answer.txt'
    if (Test-Path -LiteralPath $kept) {
        $v = (Read-KitFirstLine $kept).ToLowerInvariant()
        if ($v -eq 'yes' -or $v -eq 'no' -or $v -eq 'off') { return $v }
    }
    return 'ask'
}

function Set-KitCharacterSelectChoice([string]$Kit, [string]$Value) {
    try { [System.IO.File]::WriteAllText((Join-Path $Kit 'hookshot\character-select-answer.txt'), "$Value`n") } catch { }
}

# Every key the kit reads or throws away while it starts (row 302): a 2, 3 or 4 is kept for local co-op's question in
# the file Show-KitLocalPlayersHint named ($env:OOT_COOP_LOCAL_PRESSED; local-coop.ps1 Receive-KitLocalDigit takes it).
# Also L (last setup) and S (the setup window), kept upper case (design-local-coop-layouts phase 2). No hint said (a
# solo-only start, no console, OOT_COOP_LOCAL_PLAYERS or OOT_COOP_LOCAL_SETUP set, or past the question): nothing kept.
# $true when it was such a key. It never answers a question by itself (C2-2). Never fails.
function Save-KitLocalDigit($Key) {
    if (-not $Key -or "$($Key.KeyChar)" -notmatch '^[2-4LlSs]$') { return $false }
    $file = "$env:OOT_COOP_LOCAL_PRESSED"
    if ($file) { try { [System.IO.File]::WriteAllText($file, "$("$($Key.KeyChar)".ToUpperInvariant())`r`n") } catch { } }
    return $true
}

# Keys typed ahead of a question taken out (they are not its answer), each handed to Save-KitLocalDigit first. The
# kit's one way to empty the window's keys. $ReadKey: tests (a scriptblock giving a key object or $null). Never fails.
function Clear-KitKeysAhead([scriptblock]$ReadKey = $null) {
    $n = 0
    try {
        if ($ReadKey) { while ($n -lt 64 -and ($k = & $ReadKey)) { [void](Save-KitLocalDigit $k); $n++ }; return $n }
        if ([Console]::IsInputRedirected) { return 0 }
        while ([Console]::KeyAvailable) { [void](Save-KitLocalDigit ([Console]::ReadKey($true))); $n++ }
    } catch { }
    return $n
}

# The question at a start (owner, 0.11.9: the NPC characters are an opt-in download): Y is yes; Enter or N is no; no key
# in $Seconds is no for this start only. No console (input redirected: a scripted or unattended start) is no for this
# start only. $ReadKey: tests (a scriptblock giving a key object or $null). The Characters page itself comes with every
# kit either way.
# fix-snail-mod-not-downloaded-0142 (owner, rc-0141-3): $Answered (a [ref]) is set to $true only for a key the player
# pressed (Y, N, Enter); no key and no console leave it $false, so the caller keeps no answer and asks again at the next
# start. Before, a start whose console never had the keys (minimized without focus, or nobody at the PC for 15 s) kept
# 'no' for good: that game and every later one said the NPC characters were not downloaded and never asked again.
# The kit's one rule for a timed question (launcher-clarity, 0.12.0): its line says what Y does, what N does and what
# no key does, with the seconds left; after the answer one line says what happened and how to change it later.
# owner5b 1 (fix-owner5b-u3): $Wanted > 0 (Get-KitCharacterSelectWanted: the last game picked that character and showed
# Link, as it was not downloaded) makes no key a yes: the player already chose one of them in the game.
function Read-KitCharacterSelectAnswer([int]$Seconds = 15, [scriptblock]$ReadKey = $null, [int]$Wanted = 0, $Answered = $null) {
    $q = 'NPC characters: press Y to download them, N to skip'
    $noKey = if ($Wanted -gt 0) { 'download' } else { 'skip this start, asked again next start' }
    if ($Answered -is [ref]) { $Answered.Value = $false }
    Write-Host ''
    Write-Host 'The Characters page (in the - menu) comes with the kit: Character Select by Snail (snaildev99).'
    Write-Host '  Its NPC characters (Saria, Sheik, Darunia and over a hundred more) are an extra download from Snail''s own'
    Write-Host '  GitHub page (a 145 MB download, about 1.1 GB on disk, made from your own game in a few minutes, once). Without them you play as Link, and the page tells you when a character is not'
    Write-Host '  downloaded. The Legend of Zelda: Ocarina of Time and its characters belong to Nintendo.'
    $redirected = $true
    try { $redirected = [Console]::IsInputRedirected } catch { }
    if ($Wanted -gt 0) { Write-Host "  Your last game picked character $Wanted on the Characters page and showed Link: it needs them, so no key downloads them." -ForegroundColor Yellow }
    if ($redirected -and -not $ReadKey) { Write-Host "$($q): skipped for this start (no console); asked again next start"; return $false }
    if (-not $ReadKey) { [void](Clear-KitKeysAhead) }
    $end = (Get-Date).AddSeconds($Seconds)
    $left = -1
    while ((Get-Date) -lt $end) {
        $now = [int][Math]::Ceiling(($end - (Get-Date)).TotalSeconds)
        if ($now -ne $left) { $left = $now; Write-Host -NoNewline "`r$q (no key in $left s: $noKey)  " }
        $key = if ($ReadKey) { & $ReadKey } elseif ([Console]::KeyAvailable) { [Console]::ReadKey($true) } else { $null }
        if ($key) {
            if ("$($key.Key)" -eq 'Y') { Write-Host 'Y'; if ($Answered -is [ref]) { $Answered.Value = $true }; return $true }
            if ("$($key.Key)" -eq 'N' -or "$($key.Key)" -eq 'Enter') { Write-Host 'N'; if ($Answered -is [ref]) { $Answered.Value = $true }; return $false }
            [void](Save-KitLocalDigit $key)   # (not this question's key: a local co-op digit is kept)
        }
        Start-Sleep -Milliseconds 100
    }
    Write-Host 'no key'
    return ($Wanted -gt 0)
}

# owner5b 1 (fix-owner5b-u3): the character the last game wanted (the module's note coop-charsel-wanted.txt, lichii
# coop_puppet_config NoteWantedPick: "coop-charsel-wanted 1", then "pick <n>", written when it put a pick whose model is
# not here back to Link), 0 when none. $ModsDir: the folder holding his mod; on Longshot 4 (<home>\profile\mods) every
# profile beside it too (local co-op: each game has its own, profileB...).
function Get-KitCharacterSelectWantedFiles([string]$ModsDir) {
    if (-not $ModsDir) { return @() }
    $dirs = @($ModsDir)
    $prof = Split-Path -Parent $ModsDir
    if ((Split-Path -Leaf $ModsDir) -eq 'mods' -and (Split-Path -Leaf $prof) -like 'profile*') {
        $dirs += @(Get-ChildItem -LiteralPath (Split-Path -Parent $prof) -Directory -Filter 'profile*' -ErrorAction SilentlyContinue |
                   ForEach-Object { Join-Path $_.FullName 'mods' })
    }
    return @($dirs | Select-Object -Unique | ForEach-Object { Join-Path $_ 'coop-charsel-wanted.txt' })
}
function Get-KitCharacterSelectWanted([string]$ModsDir) {
    foreach ($f in (Get-KitCharacterSelectWantedFiles $ModsDir)) {
        $lines = @(Get-Content -LiteralPath $f -ErrorAction SilentlyContinue)
        if ($lines.Count -ge 2 -and "$($lines[0])".Trim() -eq 'coop-charsel-wanted 1' -and "$($lines[1])" -match '^pick (\d{1,5})\s*$' -and [int]$Matches[1] -gt 0) {
            return [int]$Matches[1]
        }
    }
    return 0
}
function Clear-KitCharacterSelectWanted([string]$ModsDir) {
    foreach ($f in (Get-KitCharacterSelectWantedFiles $ModsDir)) { Remove-Item -LiteralPath $f -Force -ErrorAction SilentlyContinue }
}

# How to change the NPC characters later, said after the answer or a change (build.sh says the same lines).
$script:KitCharselGetLater = '  To get them later: double-click "Reinstall Character Select.bat" in this folder, or press N (for NPC) at a start while the kit shows the NPC characters line.'
$script:KitCharselTakeOut = '  To take them out later: press N at a start while the kit shows the NPC characters line.'

# The two parts of Snail's mod folder (owner, 0.11.9). A file of the NPC part (the opt-in download): the characters'
# models (Model/Player_<age>_C<nnn>.*), their textures, cloth and voices (Tex, Phive, Sound), and his Dark Link
# (Pack/Actor/Enemy_MiddleBoss_DarkLink names his cloth file Phive/Cloth/Player_Adult_Dark, so it goes with Phive;
# row 280: NOT Model/Player_Dark_Animation.Skeleton, the one Player_Dark_* file of his release: his adult Link packs
# Pack/Actor/Player_Adult and PouchPlayer_Adult name it, the game has only the .anim of that name, and without it every
# adult load waited for it for good, the world black). Everything else is the default part every kit gets: the Characters page and
# Customize screen (UI, Sequence, Mals, RSDB, GameData, SLink2, the size table), Link's own models and packs, and
# the code patch (exefs) without his customizer. No file of the default part names a file of the NPC part except
# through the stored character, which the module keeps on an installed one (coop_char_slots.h). $Rel: '/' or '\'.
# Link's own textures stay (row 242): his Link models Model/Player_<Age>.Player_<Age>, kept in the default part, name
# 51 textures of his romfs/Tex (Mt_*_Player_<Age>_Ac1..7, Mt_Hairs_Player_Adult_Ah1..9, Angin_Tile_A[_Dark]_Ac1..7);
# without them the game waits for them for good after a save load and the world stays black (LANE1 sul-D1..D7). Only
# his NPC characters' textures (no _Player_ in the name, not Angin_Tile_) are NPC files.
# His release's voices (PlayerVoice_<Age>_<voice>.bars and their Stream/V<xx>Pl<Age>_*.bwav) are Link's own clips
# changed by a voice model: made from the game's files, so never downloaded into a game (owner, C #11). Deleted in
# every part; the puppet pack builds each character's voice from the player's own game (tools/puppet_pack/voices.py).
function Test-KitCharacterSelectVoiceFile([string]$Rel) {
    $r = $Rel.Replace('\', '/')
    return [bool]($r -match '^romfs/Sound/Resource/PlayerVoice_' -or $r -match '^romfs/Sound/Resource/Stream/V[A-Za-z]{2}Pl(Child|Adult)_')
}

function Test-KitCharacterSelectNpcFile([string]$Rel) {
    $r = $Rel.Replace('\', '/')
    if ($r -match '^romfs/Tex/([^/]*_Player_|Angin_Tile_)') { return $false }
    return [bool]($r -match '^romfs/(Tex|Phive|Sound)/' -or $r -match '^romfs/Model/Player_(Adult|Child)_C\d{3}\.' -or
                   $r -eq 'romfs/Pack/Actor/Enemy_MiddleBoss_DarkLink.pack.zs')
}

# Snail's customizer in his code patch, left out (owner, 0.11.9: co-op's customization is the one; his customizer code is
# not used at all). From his MIT source, mods/customize.py of the pinned release: the two places that call it (cz_head
# in place of the head gear update's call, every player-like actor each frame; cz_frame at the 3D UI camera update's
# way out, which puts a model's own colours back while CharacterMenu_Customize is set) and the routine and table
# bodies it fills (CZ_PLACES and COLOUR_DATA). Everything else of the patch (the picker, the model / cloth / voice
# hooks, the page's view slide, the texture count patches the characters' models are built for) is kept as it is.
# Addresses as his source gives them; the patch's records are at address - 0x8001FF00 (main's text at 0x80020000,
# behind the 0x100 bytes of the NSO header), checked on his v0.2.1 patch (each region below has its records there).
$script:KitCharselCustomizer = @(
    @('cz_head (HEAD_CALL)', 0x804D756CL, 0x804D7570L), @('cz_frame (FRAME_SITE)', 0x8289D600L, 0x8289D604L),
    @('COLOUR_CODE', 0x832E1620L, 0x832E19F0L), @('COLOUR_DATA', 0x832E39D0L, 0x832E3C00L),
    @('COLOUR_MORE', 0x8103AE80L, 0x8103B160L), @('COLOUR_KEEP', 0x83BCDC10L, 0x83BCDDE0L),
    @('COLOUR_TEX', 0x83BCCE70L, 0x83BCD000L))
$script:KitCharselIpsShift = 0x8001FF00L
# (in the stamp: another list of regions, or another default-part file rule, makes the kit make his folder again.
# cz2, row 242: the default part keeps Link's own textures; a default part stamped with an older one lost them, so it
# is never copied from: his release is unpacked again. cz2v: his release's voice files are deleted, so a copy that
# has them is made again. cz3, row 280: the default part keeps Model/Player_Dark_Animation.Skeleton, which his adult Link
# packs name; a default part stamped with an older one has no adult Link, so it is made again. cz3g, row 280: each part
# is checked (tools\puppet_pack\part_check.py: a kept file naming a file neither the part nor the game has is left out,
# the game's own used); a part stamped with an older one was never checked, so it is made again. cz4a, row 314: every
# character's arm stubs are folded for the hand IK (charsel_arms.py); a copy stamped with an older one was not.)
$script:KitCharselStrip = 'cz4a'

# An IPS32 file's records: @{ At (offset); Size (bytes it changes); From; To (the record's bytes in the file) }, or a
# throw when it is not one. IPS32: 'IPS32', records (u32 BE offset, u16 BE size, the bytes; size 0: u16 BE run length
# and one byte), 'EEOF'.
function Get-KitIpsRecords([byte[]]$Data) {
    if ($Data.Length -lt 9 -or [System.Text.Encoding]::ASCII.GetString($Data, 0, 5) -ne 'IPS32') { throw 'not an IPS32 file' }
    $o = 5
    $out = New-Object System.Collections.Generic.List[object]
    while ($true) {
        if ($o + 4 -gt $Data.Length) { throw 'no EEOF at its end' }
        if ([System.Text.Encoding]::ASCII.GetString($Data, $o, 4) -eq 'EEOF') { break }
        if ($o + 6 -gt $Data.Length) { throw 'a record is cut short' }
        $at = ([long]$Data[$o] -shl 24) -bor ([long]$Data[$o + 1] -shl 16) -bor ([long]$Data[$o + 2] -shl 8) -bor [long]$Data[$o + 3]
        $n = ([int]$Data[$o + 4] -shl 8) -bor [int]$Data[$o + 5]
        $from = $o
        if ($n -eq 0) {
            if ($o + 9 -gt $Data.Length) { throw 'a run record is cut short' }
            $size = ([int]$Data[$o + 6] -shl 8) -bor [int]$Data[$o + 7]
            $o += 9
        } else {
            if ($o + 6 + $n -gt $Data.Length) { throw 'a record is cut short' }
            $size = $n
            $o += 6 + $n
        }
        $out.Add(@{ At = $at; Size = $size; From = $from; To = $o })
    }
    if ($o + 4 -ne $Data.Length) { throw 'bytes after EEOF' }
    return $out.ToArray()
}

# His code patch without his customizer: @{ Bytes; Dropped (one line per record left out: region, offset, size);
# Kept (records kept); Why ('' or what is wrong) }. Each record wholly inside a region is left out; one across a
# region's edge, a region with no record (another release laid out otherwise) or a file that is not IPS32 is a Why:
# the kit then puts nothing in (the old copy stays) rather than a patch it cannot vouch for.
function Get-KitCharselStrippedIps([byte[]]$Data) {
    $r = @{ Bytes = $null; Dropped = @(); Kept = 0; Why = '' }
    try { $recs = @(Get-KitIpsRecords $Data) } catch { $r.Why = "his code patch cannot be read ($($_.Exception.Message))"; return $r }
    $hit = @{}
    $ms = New-Object System.IO.MemoryStream
    $ms.Write($Data, 0, 5)
    foreach ($rec in $recs) {
        $lo = $rec.At; $hi = $rec.At + $rec.Size; $name = $null
        foreach ($g in $script:KitCharselCustomizer) {
            $glo = $g[1] - $script:KitCharselIpsShift; $ghi = $g[2] - $script:KitCharselIpsShift
            if ($lo -ge $glo -and $hi -le $ghi) { $name = $g[0]; break }
            if ($lo -lt $ghi -and $glo -lt $hi) { $r.Why = ('his code patch changes {0:x8}-{1:x8} across the edge of {2}: not the layout his source names' -f $lo, $hi, $g[0]); return $r }
        }
        if ($name) { $hit[$name] = $true; $r.Dropped += ('{0} {1:x8} {2}' -f $name, $lo, $rec.Size) }
        else { $ms.Write($Data, $rec.From, $rec.To - $rec.From); $r.Kept++ }
    }
    foreach ($g in $script:KitCharselCustomizer) {
        if (-not $hit[$g[0]]) { $r.Why = "his code patch has nothing at $($g[0]): not the layout his source names"; return $r }
    }
    $ms.Write([System.Text.Encoding]::ASCII.GetBytes('EEOF'), 0, 4)
    $r.Bytes = $ms.ToArray()
    return $r
}

# A file written fresh: what was at $Path goes first, so a hard link to the kept copy (_<folder>.prev) is never
# written through.
function Write-KitFreshFile([string]$Path, [byte[]]$Bytes) {
    if (Test-Path -LiteralPath $Path) { Remove-Item -LiteralPath $Path -Force -ErrorAction Stop }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    [System.IO.File]::WriteAllBytes($Path, $Bytes)
}

# The files of $Src under $Dst, as hard links (the same disk: no second gigabyte; a copy where a link cannot be made),
# but those $Skip ({ param($rel) }) names.
function Copy-KitTreeLinked([string]$Src, [string]$Dst, [scriptblock]$Skip) {
    $root = ([System.IO.Path]::GetFullPath($Src)).TrimEnd('\') + '\'
    foreach ($f in @(Get-ChildItem -LiteralPath $Src -Recurse -File -Force -ErrorAction Stop)) {
        $rel = $f.FullName.Substring($root.Length)
        if (& $Skip $rel) { continue }
        $to = Join-Path $Dst $rel
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
        $linked = $false
        try { New-Item -ItemType HardLink -Path $to -Value $f.FullName -ErrorAction Stop | Out-Null; $linked = $true } catch { }
        if (-not $linked) { Copy-Item -LiteralPath $f.FullName -Destination $to -Force -ErrorAction Stop }
    }
}

# What an install stamps (coop-charsel.txt): release, the three SHA-256 (no newer .ips: '-'), the part (full: with
# the NPC characters; ui: the default part alone) and the customizer strip. A 0.11.8 stamp has the first four alone
# (a full copy, his patch as it came).
function Get-KitCharacterSelectWant($Op, [string]$Part = 'full') {
    $ips = if ($Op.ips_url) { $Op.ips_sha256.ToLowerInvariant() } else { '-' }
    return "$($Op.release) $($Op.zip_sha256.ToLowerInvariant()) $($Op.overlay_sha256.ToLowerInvariant()) $ips $Part $script:KitCharselStrip"
}

# The folder $New made ready (unpacked or linked from the copy there): the NPC part out for 'ui', his code patch
# without his customizer (his own kept beside the folder's files as coop-charsel-code.ips, outside exefs, so the
# build never takes it in and a later change strips it again), characters.json, the stamp and the credits. '' or why not.
function Complete-KitCharacterSelectFolder([string]$New, $Op, [string]$Part, [string]$Json, [string]$Ips, [string]$Want) {
    $root = ([System.IO.Path]::GetFullPath($New)).TrimEnd('\') + '\'
    $sound = Join-Path $New 'romfs\Sound\Resource'
    if (Test-Path -LiteralPath $sound) {
        foreach ($f in @(Get-ChildItem -LiteralPath $sound -Recurse -File -Force -ErrorAction Stop)) {
            if (Test-KitCharacterSelectVoiceFile $f.FullName.Substring($root.Length)) { Remove-Item -LiteralPath $f.FullName -Force -ErrorAction Stop }
        }
    }
    if ($Part -eq 'ui') {
        foreach ($f in @(Get-ChildItem -LiteralPath (Join-Path $New 'romfs') -Recurse -File -Force -ErrorAction Stop)) {
            if (Test-KitCharacterSelectNpcFile $f.FullName.Substring($root.Length)) { Remove-Item -LiteralPath $f.FullName -Force -ErrorAction Stop }
        }
        # (romfs/Tex goes file by file above: Link's own textures stay)
        foreach ($d in 'Phive', 'Sound') { Remove-Item -LiteralPath (Join-Path $New "romfs\$d") -Recurse -Force -ErrorAction SilentlyContinue }
    }
    $code = @(Get-ChildItem -LiteralPath (Join-Path $New 'exefs') -Filter '*.ips' -File -ErrorAction SilentlyContinue)
    if ($code.Count -ne 1) { return "the release has $($code.Count) code patches, not one" }
    $mine = Join-Path $New 'coop-charsel-code.ips'
    if ($Ips) { $his = [System.IO.File]::ReadAllBytes($Ips) }                       # (the pin's newer patch of his)
    elseif (Test-Path -LiteralPath $mine) { $his = [System.IO.File]::ReadAllBytes($mine) }   # (a copy stripped before)
    else { $his = [System.IO.File]::ReadAllBytes($code[0].FullName) }                # (as his release has it)
    $s = Get-KitCharselStrippedIps $his
    if ($s.Why) { return $s.Why }
    Write-KitFreshFile $mine $his
    Write-KitFreshFile $code[0].FullName $s.Bytes
    Write-KitFreshFile (Join-Path $New 'characters.json') ([System.IO.File]::ReadAllBytes($Json))
    Write-KitFreshFile (Join-Path $New 'coop-charsel.txt') ([System.Text.Encoding]::ASCII.GetBytes("$Want`n"))
    $npc = if ($Part -eq 'full') { 'with its NPC characters' } else { 'without its NPC characters ("Reinstall Character Select.bat" in the kit folder gets them)' }
    Write-KitFreshFile (Join-Path $New 'CREDITS-coop.txt') ([System.Text.Encoding]::UTF8.GetBytes(((@(
        "OoT Character Select $($Op.release) by snaildev99 (Snail): https://github.com/snaildev99/OoT-Character-Select",
        "Downloaded by the Squadala co-op kit from his own release page onto this PC, $npc; the kit carries none of its files.",
        'His Customize code is left out of its code patch (co-op''s own Customize fills his Customize screen); the patch as he made it is coop-charsel-code.ips.',
        'Its code is under the MIT licence (Copyright (c) 2026 snaildev99; LICENSE.txt here when it could be fetched).',
        'The Legend of Zelda: Ocarina of Time and its characters belong to Nintendo.',
        'Switch it off in the game''s Mods tab.') -join "`r`n") + "`r`n")))
    return ''
}

# Since Character Select v0.2.2 (snaildev99) the release makes the game-derived part of the mod on the player's PC:
# the zip's mod folder holds his own files (the code patch, the voices, his page's graph), and its tool folder
# (the pin's tool_folder, build-from-your-game) makes the rest from the game's own RomFS: models, textures, menu
# archives and tables, as byte patches and colour recipes against the player's files. It runs with the kit's
# Python (numpy, zstandard, astc-encoder-py and texture2ddecoder, which the kit's Python has) into the unpacked
# folder, checks every source file and every result by SHA-1 and refuses another game version. For part 'ui' it
# skips the NPC part's files (--exclude: the rule of Test-KitCharacterSelectNpcFile). '' or why not.
# The NPC part as player.py's --exclude (paths below romfs/, '/'): must say exactly what Test-KitCharacterSelectNpcFile
# says for romfs files (launch_test.ps1 checks the two agree); change both together. Link's own textures in Tex/ (named
# *_Player_* or Angin_Tile_*) stay in the ui part (row 242).
$KitCharselToolExclude = '^(Phive|Sound)/|^Tex/(?![^/]*_Player_|Angin_Tile_)|^Model/Player_(Adult|Child)_C\d{3}\.|^Pack/Actor/Enemy_MiddleBoss_DarkLink\.pack\.zs$'
# One argument line for CreateProcess (no shell: '|', '&', '^' and '%' are plain characters in it): each argument
# quoted when it is empty or has a space, a tab or a quote; backslashes right before a quote, and at the end of a quoted
# argument, doubled; a quote escaped. The program gets each argument back byte for byte (the C runtime's rules).
function ConvertTo-KitArgLine([string[]]$ArgList) {
    @(foreach ($x in $ArgList) {
        if ($x -ne '' -and $x -notmatch '[\s"]') { $x; continue }
        $q = [regex]::Replace($x, '(\\*)"', { param($m) $m.Groups[1].Value + $m.Groups[1].Value + '\"' })
        $q = [regex]::Replace($q, '(\\+)$', { param($m) $m.Groups[1].Value + $m.Groups[1].Value })
        '"' + $q + '"'
    }) -join ' '
}

# Runs a program (no shell between) with a time limit: @{ Code; Out (its stdout and stderr lines, in the order they
# came); Stopped ('' or why it was stopped) }. A program that writes nothing for $IdleSeconds, or runs longer than
# $MaxSeconds, is stopped with its whole process tree (taskkill /T: Python's worker processes too), Code -1. A tool that
# hangs (Character Select's tool on a damaged game dump: its workers die at start and are started again for good) can
# no longer hold the start.
function Invoke-KitToolLimited([string]$Exe, [string[]]$ArgList, [int]$IdleSeconds, [int]$MaxSeconds, [string]$WorkDir = '') {
    # (Out: both streams, in the order they were read; Std / Err: stdout / stderr alone. Two pipes have no common order, so
    # a caller that needs 'the last line' takes it from Std or Err, never from Out's tail)
    $r = @{ Code = -1; Out = @(); Std = @(); Err = @(); Stopped = '' }
    $lines = New-Object System.Collections.Generic.List[string]
    $byStream = @((New-Object System.Collections.Generic.List[string]), (New-Object System.Collections.Generic.List[string]))
    try {
        $si = New-Object System.Diagnostics.ProcessStartInfo
        $si.FileName = $Exe
        $si.Arguments = ConvertTo-KitArgLine $ArgList
        $si.UseShellExecute = $false
        $si.CreateNoWindow = $true
        $si.RedirectStandardOutput = $true
        $si.RedirectStandardError = $true
        if ($WorkDir) { $si.WorkingDirectory = $WorkDir }
        $p = [System.Diagnostics.Process]::Start($si)
        # (both pipes read line by line without a thread: one pending ReadLineAsync each, taken when it completes)
        $readers = @($p.StandardOutput, $p.StandardError)
        $tasks = @($readers[0].ReadLineAsync(), $readers[1].ReadLineAsync())
        $start = Get-Date; $quietSince = $start; $exitedAt = $null
        while ($tasks[0] -or $tasks[1]) {
            $live = [System.Threading.Tasks.Task[]]@($tasks | Where-Object { $_ })
            [void][System.Threading.Tasks.Task]::WaitAny($live, 1000)
            for ($i = 0; $i -lt 2; $i++) {
                while ($tasks[$i] -and $tasks[$i].IsCompleted) {
                    $line = $tasks[$i].Result
                    if ($null -eq $line) { $tasks[$i] = $null; break }
                    $lines.Add($line); $byStream[$i].Add($line); $quietSince = Get-Date
                    $tasks[$i] = $readers[$i].ReadLineAsync()
                }
            }
            if (-not ($tasks[0] -or $tasks[1])) { break }
            $now = Get-Date
            # (it ended but a process it left holds the pipes open: what came is enough)
            if ($p.HasExited) { if (-not $exitedAt) { $exitedAt = $now } elseif (($now - $exitedAt).TotalSeconds -ge 5) { break } }
            if (($now - $quietSince).TotalSeconds -ge $IdleSeconds) { $r.Stopped = "it wrote nothing for $IdleSeconds s" }
            elseif (($now - $start).TotalSeconds -ge $MaxSeconds) { $r.Stopped = "it ran longer than $MaxSeconds s" }
            if ($r.Stopped) {
                & "$env:SystemRoot\System32\taskkill.exe" /T /F /PID $p.Id 2>&1 | Out-Null
                [void]$p.WaitForExit(10000)
                break
            }
        }
        if (-not $r.Stopped) { $p.WaitForExit(); $r.Code = $p.ExitCode }
    } catch {
        $lines.Add("$($_.Exception.Message)"); $byStream[1].Add("$($_.Exception.Message)"); $r.Code = -1
    }
    $r.Out = $lines.ToArray()
    $r.Std = $byStream[0].ToArray()
    $r.Err = $byStream[1].ToArray()
    return $r
}

# Time limits of the Character Select tool step: stopped when it writes nothing for 15 minutes (it prints a line every
# 100 files, the slowest first) or runs longer than 2 hours (the whole set took about 140 s on a 24-thread PC).
$KitCharselToolIdle = 900
$KitCharselToolMax = 7200
# The game's RomFS for a mods folder: beside longshot.exe or a folder up, as Get-KitHookshotNeed looks; '' when none.
function Get-KitGameRomfs([string]$ModsDir) {
    $exeDir = Split-Path -Parent $ModsDir
    $r = @((Join-Path $exeDir 'romfs'), (Join-Path (Split-Path -Parent $exeDir) 'romfs')) |
         Where-Object { Test-Path -LiteralPath (Join-Path $_ 'Pack\ZsDic.pack.zs') } | Select-Object -First 1
    if ($r) { return "$r" } else { return '' }
}

# Character Select on Longshot 4 (design-v4-kit-mods P4): the Python his tool, charsel_arms.py and part_check.py run with,
# and the game RomFS they read. $Tools: $null on a 0.13 kit (<kit>\hookshot\tools\python; the RomFS beside longshot.exe,
# Get-KitGameRomfs), else @{ Python (puppet-pack.ps1 Get-SquadalaPackPython: <Squadala home>\python); Nup (the game the
# v4 build reads: a .nup, or a RomFS dump folder); RomfsDir (where the .nup's RomFS is taken out, once, only when one of
# the tools runs: <Squadala home>\downloads\charsel-romfs; the start removes it after the step); Why (set here: why the
# RomFS could not be taken out) }. A v4 game folder has no RomFS (data\image.bin): the .nup is read with the pack tool's
# own reader (tools/puppet_pack/nup.py, the same base + newest update the game reads), the whole RomFS (about 1 GB), so
# his tool finds every file a dump has (design N5's fallback).
function Get-KitCharselPython([string]$Kit, [hashtable]$Tools = $null) {
    if ($Tools -and $Tools.Python) { return [string]$Tools.Python }
    return (Join-Path $Kit 'hookshot\tools\python\python.exe')
}

$script:KitNupRomfsCode = @'
import os, shutil, sys
sys.path.insert(0, sys.argv[1])
import nup
src, out = sys.argv[2], sys.argv[3]
tmp = out + '.part'
shutil.rmtree(tmp, ignore_errors=True)
count = [0]
with nup.Nup(src) as n:
    def walk(d):
        for name, (kind, _i) in sorted(n.listdir(d).items()):
            rel = d + '/' + name if d else name
            if kind == 'd':
                walk(rel)
                continue
            nup.write_under(tmp, rel, n.read(rel))
            count[0] += 1
            if count[0] % 1000 == 0:
                print(count[0], 'files', flush=True)
    walk('')
os.replace(tmp, out)
print(count[0], 'files')
'@

function Get-KitCharselRomfs([string]$Kit, [string]$ModsDir, [hashtable]$Tools = $null) {
    if (-not $Tools -or -not $Tools.Nup) { return (Get-KitGameRomfs $ModsDir) }
    $src = [string]$Tools.Nup
    if (Test-Path -LiteralPath $src -PathType Container) {
        foreach ($d in $src, (Join-Path $src 'romfs')) { if (Test-Path -LiteralPath (Join-Path $d 'Pack\ZsDic.pack.zs')) { return $d } }
        $Tools.Why = "no game RomFS in $src to make its files from"
        return ''
    }
    $out = [string]$Tools.RomfsDir
    if ($out -and (Test-Path -LiteralPath (Join-Path $out 'Pack\ZsDic.pack.zs'))) { return $out }
    if ($Tools.Why) { return '' }   # (tried once this start)
    $python = Get-KitCharselPython $Kit $Tools
    $reader = Join-Path $Kit 'tools\puppet_pack\nup.py'
    if (-not $out -or -not (Test-Path -LiteralPath $src -PathType Leaf) -or -not (Test-Path -LiteralPath $reader) -or -not (Test-Path -LiteralPath $python)) {
        $Tools.Why = "the game's files could not be read from $src (no $(if (-not (Test-Path -LiteralPath $reader)) { $reader } else { $python }))"
        return ''
    }
    foreach ($d in $out, "$out.part") { if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue } }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $out) | Out-Null
    Write-Host "  taking the game's files out of your game file for Character Select's tool (about 1 GB for a few minutes, removed after) ..."
    $run = Invoke-KitToolLimited $python @('-I', '-B', '-u', '-c', $script:KitNupRomfsCode, (Split-Path -Parent $reader), $src, $out) $KitCharselToolIdle $KitCharselToolMax
    if ($run.Code -eq 0 -and -not $run.Stopped -and (Test-Path -LiteralPath (Join-Path $out 'Pack\ZsDic.pack.zs'))) { return $out }
    $last = if ($run.Stopped) { "stopped: $($run.Stopped)" } else { @(@($run.Err) + @($run.Std) | Where-Object { "$_".Trim() }) | Select-Object -Last 1 }
    foreach ($d in $out, "$out.part") { if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue } }
    $Tools.Why = "the game's files could not be taken out of $src ($last); nothing of it was put in"
    return ''
}

# Row 280: tools\puppet_pack\part_check.py on a part the kit makes. 'list' (before any file is left out: the files of
# its release, <mod>\coop-release-files.txt) or 'check' (after: a kept file naming a released file neither the part nor
# the game has is left out, the game's own used, and <mod>\coop-fallback.txt holds one line the module shows).
# @{ Code (0 done, 2 could not, -1 no tool or Python); Lines }.
# Row 314: tools\puppet_pack\charsel_arms.py on a Character Select folder the kit makes: each character's arm stubs
# (Fx_Arm_2 / Fx_Wrist, Snail's rig) folded into their joints, so the game's hand IK (Wrist's parent and grandparent:
# the bow, hookshot, hammer, Epona, lifts, climbing) bends the elbow and the shoulder as on Link. Nothing moves at rest.
# @{ Code (0 done, 2 could not, -1 no tool or Python); Lines }.
function Invoke-KitCharselArms([string]$Kit, [string]$Mod, [string]$Romfs, [hashtable]$Tools = $null) {
    $python = Get-KitCharselPython $Kit $Tools
    $tool = Join-Path $Kit 'tools\puppet_pack\charsel_arms.py'
    if (-not (Test-Path -LiteralPath $tool) -or -not (Test-Path -LiteralPath $python)) { return @{ Code = -1; Lines = @() } }
    $out = @(& $python -I -B $tool --mod $Mod --romfs $Romfs 2>&1 | ForEach-Object { "$_" })
    return @{ Code = $LASTEXITCODE; Lines = $out }
}

function Invoke-KitPartCheck([string]$Kit, [string]$What, [string]$Mod, [string[]]$More = @(), [hashtable]$Tools = $null) {
    $python = Get-KitCharselPython $Kit $Tools
    $tool = Join-Path $Kit 'tools\puppet_pack\part_check.py'
    if (-not (Test-Path -LiteralPath $tool) -or -not (Test-Path -LiteralPath $python)) { return @{ Code = -1; Lines = @() } }
    $out = @(& $python -I -B $tool $What --mod $Mod @More 2>&1 | ForEach-Object { "$_" })
    return @{ Code = $LASTEXITCODE; Lines = $out }
}

function Invoke-KitCharacterSelectTool([string]$Kit, [string]$Zip, $Op, [string]$New, [string]$ModsDir, [string]$Downloads, [string]$Part, [hashtable]$Tools = $null) {
    $python = Get-KitCharselPython $Kit $Tools
    $exeDir = Split-Path -Parent $ModsDir
    if (-not (Test-Path -LiteralPath $python)) { return "no $python to make its files with" }
    $romfs = Get-KitCharselRomfs $Kit $ModsDir $Tools
    if (-not $romfs -and $Tools -and $Tools.Why) { return "$($Tools.Why)" }
    if (-not $romfs) { return "no game RomFS beside $exeDir to make its files from" }
    $tool = Join-Path $Downloads 'charsel-tool'
    if (Test-Path -LiteralPath $tool) { Remove-Item -LiteralPath $tool -Recurse -Force -ErrorAction Stop }
    New-Item -ItemType Directory -Force -Path $tool | Out-Null
    $depth = @($Op.tool_folder -split '/').Count
    $uz = Expand-KitZip $Zip $tool $Op.tool_folder $depth
    if ($uz -or -not (Test-Path -LiteralPath (Join-Path $tool 'player.py'))) { return "$($Op.zip) has no $($Op.tool_folder)/player.py$(if ($uz) { " ($uz)" })" }
    # (-I drops PYTHON* variables and the current folder; player.py puts its own folder and lib\ on sys.path itself (checked: it runs under -I
    # from another folder), so nothing else is needed)
    # (-u: each line reaches the output file at once, so the idle limit sees the tool's progress)
    $a = @('-I', '-B', '-u', (Join-Path $tool 'player.py'), '--romfs', $romfs, '--mod', $New)
    if ($Part -eq 'ui') {
        # (an empty rule would exclude nothing: the ui part would get the NPC part's files, so no rule = no install)
        if (-not $KitCharselToolExclude) { return 'the kit could not read its own NPC rule ($KitCharselToolExclude)' }
        $a += @('--exclude', $KitCharselToolExclude)
    }
    Write-Host "  making Character Select's files from your game (a minute or two, once) ..."
    # (stdout and stderr are read as text, not error records: a warning on its stderr is only text. The exit code decides.)
    $run = Invoke-KitToolLimited $python $a $KitCharselToolIdle $KitCharselToolMax
    $out = $run.Out; $code = $run.Code
    # (row 280: the files of the release, the ones its tool made and the ones it was told to leave out, before any is
    # left out; the check after Complete-KitCharacterSelectFolder reads them)
    if ($code -eq 0 -and -not $run.Stopped) { [void](Invoke-KitPartCheck $Kit 'list' $New @('--recipes', (Join-Path $tool 'recipes.json')) $Tools) }
    Remove-Item -LiteralPath $tool -Recurse -Force -ErrorAction SilentlyContinue
    if ($run.Stopped) {
        return "making its files from your game was stopped ($($run.Stopped)): its tool stopped answering. The game files it reads may be damaged (dump the game again); nothing of it was put in"
    }
    if ($code -ne 0) {
        # (the reason: stderr's last line that is not a Python warning (an exception's or sys.exit's message comes last there),
        # else stdout's last line. Not the tail of both streams together: stdout and stderr are two pipes with no common
        # order, so a warning printed first on stderr could be read after stdout's last line and shown as the reason)
        $errReal = New-Object System.Collections.Generic.List[string]; $inWarn = $false
        foreach ($l in $run.Err) {
            if ("$l" -match ':\d+: \w*Warning: ') { $inWarn = $true; continue }
            if ($inWarn -and "$l" -match '^\s') { continue }      # (the warning's source line, indented)
            $inWarn = $false
            if ("$l".Trim()) { $errReal.Add("$l") }
        }
        $stdLast = @($run.Std | Where-Object { "$_".Trim() }) | Select-Object -Last 1
        $last = if ($errReal.Count) { $errReal[$errReal.Count - 1] } elseif ($stdLast) { $stdLast } else { @($out | Where-Object { "$_".Trim() }) | Select-Object -Last 1 }
        return "making its files from your game failed ($last). Its tool needs the same game the kit builds (a RomFS of another version or dump is refused file by file); nothing of it was put in"
    }
    return ''
}

# Puts the mod in, or changes its part: @{ Ok; Changed (the folder was put in or replaced); Why; Lines }. $ModsDir: the
# game's mods folder (<game>\mods, beside longshot.exe). $Part: 'full' (the player said yes to the NPC characters) or
# 'ui' (every other kit). A Character Select folder the player put in by hand (no stamp) is never touched. The kit's
# copy of the same release is changed in place (hard links, no download): a full one to its default part, or (a
# 0.11.8 copy, or another strip) to the same part with his patch stripped. Else his release zip is downloaded. A
# failure (offline, a download or SHA-256 mismatch, too little disk) is said in one line and leaves what was there.
# $Tools (Longshot 4, design-v4-kit-mods P4): Get-KitCharselRomfs's @{ Python; Nup; RomfsDir }; $null on a 0.13 kit.
function Install-KitCharacterSelect([string]$Kit, [string]$ModsDir, [string]$Downloads = '', [string]$Part = 'full', [hashtable]$Tools = $null) {
    $r = @{ Ok = $false; Changed = $false; Why = ''; Lines = @() }
    $op = Get-KitCharacterSelectPin $Kit
    if (-not $op) { $r.Ok = $true; return $r }
    $dir = Join-Path $ModsDir $op.folder
    $stamp = Join-Path $dir 'coop-charsel.txt'
    $want = Get-KitCharacterSelectWant $op $Part
    $what = if ($Part -eq 'full') { 'with its NPC characters' } else { 'the Characters page (NPC characters not downloaded: "Reinstall Character Select.bat" or N at a start gets them)' }
    if ((Test-Path -LiteralPath $dir) -and -not (Test-Path -LiteralPath $stamp)) {
        $r.Ok = $true
        $r.Lines += "Character Select: your own copy in $dir is used as it is."
        return $r
    }
    $have = if (Test-Path -LiteralPath $stamp) { (Read-KitFirstLine $stamp) } else { '' }
    if ($have -eq $want -and (Test-Path -LiteralPath (Join-Path $dir 'romfs'))) {
        $r.Ok = $true
        $r.Lines += "Character Select $($op.release) -> $dir, $what (there already)"
        return $r
    }
    # The copy there, of this release: its part (a 0.11.8 stamp: full) decides whether it can give the one wanted.
    $haveF = @($have -split ' ')
    $wantF = @($want -split ' ')
    $havePart = if ($haveF.Count -ge 5) { $haveF[4] } else { 'full' }
    $derive = $have -and (Test-Path -LiteralPath (Join-Path $dir 'romfs')) -and ($haveF[0..3] -join ' ') -eq ($wantF[0..3] -join ' ') -and
              ($havePart -eq 'full' -or ($Part -eq 'ui' -and $haveF.Count -ge 6 -and $haveF[5] -eq $script:KitCharselStrip))
    if (-not $Downloads) { $Downloads = Join-Path $Kit 'hookshot\downloads' }
    $zip = Join-Path $Downloads $op.zip
    $json = Join-Path $Downloads 'charsel-characters.json'
    $ips = Join-Path $Downloads 'charsel-code.ips'
    $new = Join-Path $ModsDir "_$($op.folder).new"   # ('_' first: the game and the build skip such a folder)
    $why = ''
    try {
        New-Item -ItemType Directory -Force -Path $Downloads, $ModsDir | Out-Null
        if (Test-Path -LiteralPath $new) { Remove-Item -LiteralPath $new -Recurse -Force -ErrorAction Stop }
        if ($derive) {
            # (its characters.json and, with a newer patch pinned, that patch come from the folder there)
            New-Item -ItemType Directory -Force -Path $new | Out-Null
            $skip = if ($Part -eq 'ui') { { param($rel) Test-KitCharacterSelectNpcFile $rel } } else { { param($rel) Test-KitCharacterSelectVoiceFile $rel } }
            # (row 280: a copy made before the release list was kept lists what it has; the copy below takes the list along)
            if (-not (Test-Path -LiteralPath (Join-Path $dir 'coop-release-files.txt'))) { [void](Invoke-KitPartCheck $Kit 'list' $dir @() $Tools) }
            Copy-KitTreeLinked $dir $new $skip
            $json = Join-Path $dir 'characters.json'
            $ips = ''
        } else {
            $zipOk = (Test-Path -LiteralPath $zip) -and (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash -eq $op.zip_sha256.ToUpperInvariant()
            # (v0.2.2: a 145 MB zip, then 230 MB (default part) or 1.1 GB (with the NPC part) once the tool has made the game's files; the swap keeps the old folder until the new one is in place, so an update holds two copies: about 3 GB with the zip)
            $root = [System.IO.Path]::GetPathRoot([System.IO.Path]::GetFullPath($ModsDir))
            $free = try { (New-Object System.IO.DriveInfo $root).AvailableFreeSpace } catch { [long]::MaxValue }
            # (Longshot 4: and about 1 GB more while the game's files taken out of the .nup for his tool are there)
            $extra = if ($Tools -and $Tools.Nup -and (Test-Path -LiteralPath $Tools.Nup -PathType Leaf)) { 1GB } else { 0 }
            if ($free -lt $(if ($zipOk) { 2GB } else { 3GB }) + $extra) { $why = "too little disk space (about $(3 + $extra / 1GB) GB free needed on $root)" }
            elseif (-not $zipOk -and (Test-KitOffline)) { $why = 'offline' }
            if (-not $why) { $why = Get-KitDownload @("$($op.url)/$($op.zip)") $zip $op.zip_sha256 @() 2; if ($why) { $why = "the download of Snail's release failed ($why)" } }
            if (-not $why) { $why = Get-KitDownload @($op.overlay_url) $json $op.overlay_sha256 @() 2; if ($why) { $why = "the download of characters.json failed ($why)" } }
            if (-not $why -and $op.ips_url) { $why = Get-KitDownload @($op.ips_url) $ips $op.ips_sha256 @() 2; if ($why) { $why = "the download of the newer code patch failed ($why)" } }
            if (-not $op.ips_url) { $ips = '' }
            if (-not $why) {
                New-Item -ItemType Directory -Force -Path $new | Out-Null
                # (the zip: <release>/mods/OoT Character Select/{romfs,exefs}, INSTALL.txt, SHA256SUMS.txt, patch-listings)
                $depth = @($op.zip_folder -split '/').Count
                $why = Expand-KitZip $zip $new $op.zip_folder $depth
                if ($why) { $why = "unpacking $($op.zip) failed ($why)" }
                elseif (-not (Test-Path -LiteralPath (Join-Path $new 'romfs'))) { $why = "$($op.zip) has no $($op.zip_folder)/romfs" }
                elseif ($op.tool_folder) { $why = Invoke-KitCharacterSelectTool $Kit $zip $op $new $ModsDir $Downloads $Part $Tools }
                else { [void](Invoke-KitPartCheck $Kit 'list' $new @() $Tools) }
            }
        }
        if (-not $why) { $why = Complete-KitCharacterSelectFolder $new $op $Part $json $ips $want }
        if (-not $why) {
            # (row 280: a kept file that names a file neither this part nor the game has makes every load of it wait for
            # good (a black world); such files are left out, so the game's own are used, and the module says so. Character
            # models are guarded by the module itself (coop_char_slots). Never stops the install.)
            $gr = Get-KitCharselRomfs $Kit $ModsDir $Tools
            if ($gr) {
                $ar = Invoke-KitCharselArms $Kit $new $gr $Tools
                if ($ar.Code -eq 2) { $r.Lines += "Character Select: $(@($ar.Lines | Where-Object { "$_".Trim() }) | Select-Object -Last 1); the characters' arms stay as his release has them." }
                $pc = Invoke-KitPartCheck $Kit 'check' $new @('--romfs', $gr, '--name', 'Character Select', '--guarded', '^Model/Player_(Adult|Child)_C\d{3}\.') $Tools
                if ($pc.Code -eq 2) { $r.Lines += "Character Select: its files could not be checked ($(@($pc.Lines | Where-Object { "$_".Trim() }) | Select-Object -Last 1)); it is put in as it is." }
                elseif ($pc.Code -eq 0) {
                    $note = Join-Path $new 'coop-fallback.txt'
                    if (Test-Path -LiteralPath $note) { $r.Lines += (Read-KitFirstLine $note) }
                }
            }
        }
        if (-not $why) {
            if (-not $derive) {
                $lic = Join-Path $Downloads 'charsel-LICENSE.txt'
                try { Invoke-KitFetch "https://raw.githubusercontent.com/snaildev99/OoT-Character-Select/$($op.release)/LICENSE" $lic 'web'; Copy-Item -LiteralPath $lic -Destination (Join-Path $new 'LICENSE.txt') -Force } catch { }
            }
            # (what was there is kept until the game is built with the new one: Undo-/Confirm-KitCharacterSelect)
            Save-KitCharacterSelectPrevious $ModsDir $op.folder
            try { [System.IO.Directory]::Move($new, $dir) }
            catch { [void](Undo-KitCharacterSelect $Kit $ModsDir); throw }
            if (-not $derive) { Remove-Item -LiteralPath $zip -Force -ErrorAction SilentlyContinue }   # (145 MB on disk; a new pin downloads its own)
            $r.Changed = $true
        }
    } catch {
        $msg = if ($_.Exception.InnerException) { $_.Exception.InnerException.Message } else { $_.Exception.Message }
        $why = "it could not be put in place ($("$msg".Trim())): close the game and start again"
    }
    if (Test-Path -LiteralPath $new) { Remove-Item -LiteralPath $new -Recurse -Force -ErrorAction SilentlyContinue }
    $r.Why = $why
    if ($why -eq 'offline') { $r.Lines += 'offline: Character Select is downloaded at the next start with internet; the game starts without it.' }
    elseif ($why) { $r.Lines += "Character Select was not installed: $why. The game and co-op work without it; start again to retry." }
    else { $r.Ok = $true; $r.Lines += "Character Select $($op.release) by Snail -> $dir, $what (on; the Mods tab switches it off)" }
    return $r
}

# Before the kit changes mods\<folder>: what the game was last built with is kept as mods\_<folder>.prev (the folder)
# or mods\_<folder>.none (nothing was there), both skipped by the game and the build ('_'). Kept once: a change before
# the last one was confirmed (a start that stopped in its build) keeps the older state, the one the game has. The
# current folder is moved there or, when an older state is kept already, removed.
function Save-KitCharacterSelectPrevious([string]$ModsDir, [string]$Folder) {
    $dir = Join-Path $ModsDir $Folder
    $prev = Join-Path $ModsDir "_$Folder.prev"
    $none = Join-Path $ModsDir "_$Folder.none"
    if (-not (Test-Path -LiteralPath $prev) -and -not (Test-Path -LiteralPath $none)) {
        if (Test-Path -LiteralPath $dir) { [System.IO.Directory]::Move($dir, $prev) }
        else { [System.IO.File]::WriteAllText($none, "no $Folder before the kit's change`n") }
    } elseif (Test-Path -LiteralPath $dir) {
        Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction Stop
    }
}

# The game could not be built with the change (the build failed or was declined: review-geno-0118): the mods folder
# goes back to what the game was built with, so the game starts as it was. $true when something was put back. The
# player's answer stays: the next start tries again.
function Undo-KitCharacterSelect([string]$Kit, [string]$ModsDir) {
    $op = Get-KitCharacterSelectPin $Kit
    if (-not $op) { return $false }
    $dir = Join-Path $ModsDir $op.folder
    $prev = Join-Path $ModsDir "_$($op.folder).prev"
    $none = Join-Path $ModsDir "_$($op.folder).none"
    if (-not (Test-Path -LiteralPath $prev) -and -not (Test-Path -LiteralPath $none)) { return $false }
    if (Test-Path -LiteralPath $dir) { Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction Stop }
    if (Test-Path -LiteralPath $prev) { [System.IO.Directory]::Move($prev, $dir) }
    Remove-Item -LiteralPath $none -Force -ErrorAction SilentlyContinue
    return $true
}

# The game was built (or needed no build) with the change: the kept state goes.
function Confirm-KitCharacterSelect([string]$Kit, [string]$ModsDir) {
    $op = Get-KitCharacterSelectPin $Kit
    if (-not $op) { return }
    Remove-Item -LiteralPath (Join-Path $ModsDir "_$($op.folder).prev") -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath (Join-Path $ModsDir "_$($op.folder).none") -Force -ErrorAction SilentlyContinue
}

# ---- Original game on Longshot v4 (design-longshot4-p4 2.9 P-B "Kit Original game on v4") ----
# On v4 the mods list is <profile>\profile.json ("mods": [{"id", "path", "on"}], loader/list.rs). The kit's start runs
# BEFORE Longshot.exe's builder reads it, so it switches every kind of mod (code and downloaded ones too) and the build
# follows: ON saves the ids that are on to <home>\coop-original.txt (a first time only: a second ON keeps the player's
# list) and switches off every entry that is on and not ours; OFF switches the saved ids back on (those still in the
# list) and removes the file. The module's boot edit (hookshot/src/coop_start_merge.h, the same file and rules) covers a
# start the kit did not make. Written as v4's own editors do (launcher-profile edit.rs, file.rs write_in_place): under
# <profile>\.longshot-edit.lock (waited for up to 2 s), the new text to profile.json.bak first, then profile.json
# rewritten in place (never a file moved over it), the .bak removed; only "on" values change, every other byte is kept.
# The line said, or ''.

# Ours (hookshot/src/hos_coop_mods.h hos_coop_mods_own on the entry's name: the folder of its "path", else its id).
function Test-KitOwnModName([string]$Name) {
    $leaf = ($Name -split '[\\/]')[-1]
    foreach ($o in @('coop-puppet', 'coop_hud', 'coop-hud')) { if ($leaf.StartsWith($o, [StringComparison]::OrdinalIgnoreCase)) { return $true } }
    return $false
}

# profile.json's "mods" entries: each {Id, Path, On, IdAt, IdEnd, OnAt, OnEnd} with the character spans of its top-level
# "id" value and "on" value (OnAt -1: none) in $Text; $null when the text is not a list (loader/list.rs's rules, loosely:
# an object whose "mods" is an array of objects with a string "id" and an optional true/false "on"). An id twice: its first
# entry only. [ref]$Recorded (optional): set to whether the list is recorded ("mods_recorded", loader/mod.rs:1840).
function Get-KitProfileEntries([string]$Text, [ref]$Recorded) {
    $i = 0
    $n = $Text.Length
    if ($n -and $Text[0] -eq [char]0xFEFF) { $i = 1 }
    $skipWs = { param($k) while ($k -lt $n -and " `t`r`n".Contains($Text[$k])) { $k++ }; $k }
    # (the end of the JSON value at $k: past a string, or the matching bracket, or a bare word/number)
    $valueEnd = {
        param($k)
        $c = $Text[$k]
        if ($c -eq '"') {
            $k++
            while ($k -lt $n -and $Text[$k] -ne '"') { if ($Text[$k] -eq '\') { $k++ }; $k++ }
            return $k + 1
        }
        if ($c -eq '{' -or $c -eq '[') {
            $depth = 0
            while ($k -lt $n) {
                $d = $Text[$k]
                if ($d -eq '"') { $k = & $valueEnd $k; continue }
                if ($d -eq '{' -or $d -eq '[') { $depth++ } elseif ($d -eq '}' -or $d -eq ']') { $depth--; if ($depth -eq 0) { return $k + 1 } }
                $k++
            }
            return -1
        }
        while ($k -lt $n -and -not ",}] `t`r`n".Contains($Text[$k])) { $k++ }
        return $k
    }
    # (an object's members at $k ('{'): @{key = @(valueStart, valueEnd)}, or $null)
    $members = {
        param($k)
        $m = @{}
        $k = & $skipWs ($k + 1)
        while ($k -lt $n -and $Text[$k] -ne '}') {
            if ($Text[$k] -ne '"') { return $null }
            $ke = & $valueEnd $k
            try { $key = ConvertFrom-Json ($Text.Substring($k, $ke - $k)) } catch { return $null }
            $k = & $skipWs $ke
            if ($k -ge $n -or $Text[$k] -ne ':') { return $null }
            $vs = & $skipWs ($k + 1)
            $ve = & $valueEnd $vs
            if ($ve -lt 0) { return $null }
            if (-not $m.ContainsKey($key)) { $m[$key] = @($vs, $ve) }
            $k = & $skipWs $ve
            if ($k -lt $n -and $Text[$k] -eq ',') { $k = & $skipWs ($k + 1) }
        }
        return $m
    }
    $i = & $skipWs $i
    if ($i -ge $n -or $Text[$i] -ne '{') { return $null }
    try { [void](ConvertFrom-Json $Text.Substring($i)) } catch { return $null }
    $top = & $members $i
    if ($null -eq $top) { return $null }
    # (-Recorded: whether the list has "mods_recorded", list.rs RECORDED: present = recorded, whatever its value)
    if ($Recorded) { $Recorded.Value = [bool](@($top.Keys) -ccontains 'mods_recorded') }
    if (-not $top.ContainsKey('mods')) { return ,@() }
    $k = $top['mods'][0]
    if ($Text[$k] -ne '[') { return $null }
    $out = New-Object System.Collections.Generic.List[object]
    $seen = @{}
    $k = & $skipWs ($k + 1)
    while ($k -lt $n -and $Text[$k] -ne ']') {
        if ($Text[$k] -ne '{') { return $null }
        $e = & $members $k
        if ($null -eq $e -or -not $e.ContainsKey('id')) { return $null }
        $idSpan = $e['id']
        $idText = $Text.Substring($idSpan[0], $idSpan[1] - $idSpan[0])
        if ($idText[0] -ne '"') { return $null }
        $id = ConvertFrom-Json $idText
        $on = $true
        $onAt = -1; $onEnd = -1
        if ($e.ContainsKey('on')) {
            $onAt = $e['on'][0]; $onEnd = $e['on'][1]
            $w = $Text.Substring($onAt, $onEnd - $onAt)
            if ($w -ceq 'false') { $on = $false } elseif ($w -cne 'true') { return $null }
        }
        $path = $null
        if ($e.ContainsKey('path')) {
            $pt = $Text.Substring($e['path'][0], $e['path'][1] - $e['path'][0])
            if ($pt[0] -eq '"') { $path = ConvertFrom-Json $pt }
        }
        if (-not $seen.ContainsKey($id)) {
            $seen[$id] = $true
            $out.Add([pscustomobject]@{ Id = $id; Path = $path; On = $on; IdAt = $idSpan[0]; IdEnd = $idSpan[1]; OnAt = $onAt; OnEnd = $onEnd })
        }
        $k = & $skipWs (& $valueEnd $k)
        if ($k -lt $n -and $Text[$k] -eq ',') { $k = & $skipWs ($k + 1) }
    }
    return ,$out.ToArray()
}

# $Text with entry $E's "on" set to $On (its value replaced, or ', "on": <v>' put after its id), every other byte kept.
function Set-KitProfileOnText([string]$Text, $E, [bool]$On) {
    $w = if ($On) { 'true' } else { 'false' }
    if ($E.OnAt -ge 0) { return $Text.Substring(0, $E.OnAt) + $w + $Text.Substring($E.OnEnd) }
    return $Text.Substring(0, $E.IdEnd) + ', "on": ' + $w + $Text.Substring($E.IdEnd)
}

function Get-KitProfileEntryName($E) {
    if ($E.Path -and $E.Path -match '^mods[\\/](.+)$') { return $Matches[1] }
    return $E.Id
}

# The entries Original game leaves as they are: ours, and Longshot's system mods (v4 loader/mod.rs: an id starting with
# "system/" is a system mod; required mods are system mods), as the window's originalOn skips system and required rows.
function Test-KitOriginalKeeps($E) {
    return ($E.Id -eq 'local/coop-puppet' -or $E.Id.StartsWith('system/') -or (Test-KitOwnModName (Get-KitProfileEntryName $E)))
}

# coop-options.ini's Original game switch (play.ps1's rule, the module's CoopOriginal::OnIn).
function Get-KitOriginalGameOn([string]$OptionsFile) {
    if (-not $OptionsFile) { return $false }
    return @(Get-Content -LiteralPath $OptionsFile -ErrorAction SilentlyContinue |
        Where-Object { $_ -match '^\s*original_game\s*=\s*(on|1|yes|true)\s*$' }).Count -gt 0
}

# The coop-options.ini the game saves its switches in (hookshot coop_title.cpp KitOptionsFile, the module's
# hos_coop_before_mods): the kit's (OOT_COOP_KIT, else the kit <module home>\coop-kit.txt names), else the home's own.
function Get-KitV4OptionsFile([string]$ModuleHome) {
    $kits = @()
    if ($env:OOT_COOP_KIT) { $kits += $env:OOT_COOP_KIT }
    $named = Join-Path $ModuleHome 'coop-kit.txt'
    if (Test-Path -LiteralPath $named) {
        $k = @(Get-Content -LiteralPath $named -ErrorAction SilentlyContinue | Where-Object { $_.Trim() })[0]
        if ($k) { $kits += $k.Trim() }
    }
    foreach ($k in $kits) {
        $f = Join-Path $k 'coop-options.ini'
        if (Test-Path -LiteralPath $f) { return $f }
    }
    return (Join-Path $ModuleHome 'coop-options.ini')
}

# A v4 layout's profile.json in step with Original game before its builder reads it (Start-KitV4Play; longshot-install's
# build step calls it too). The switch: Get-KitV4OptionsFile. The saved list: <profile>\squadala\coop-original.txt for
# every profile, the main one and a local co-op player's profileB-D alike (the module's CoopStartMerge::SavedHome).
# The line said, or ''.
function Sync-KitV4OriginalGame([string]$ProfileDir, [string]$ModuleHome) {
    if (-not $ProfileDir -or -not $ModuleHome) { return '' }
    $on = Get-KitOriginalGameOn (Get-KitV4OptionsFile $ModuleHome)
    return (Sync-KitOriginalProfile $ProfileDir (Join-Path $ProfileDir 'squadala') $on)
}

# $script:KitProfileLockWaitMs (tests): how long the edit lock is waited for.
$script:KitProfileLockWaitMs = 2000
function Sync-KitOriginalProfile([string]$ProfileDir, [string]$HomeDir, [bool]$On) {
    if (-not $ProfileDir -or -not $HomeDir) { return '' }
    $file = Join-Path $ProfileDir 'profile.json'
    $saved = Join-Path $HomeDir 'coop-original.txt'
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { return '' }
    if (-not $On -and -not (Test-Path -LiteralPath $saved -PathType Leaf)) { return '' }
    $enc = New-Object System.Text.UTF8Encoding($false)
    $lock = $null
    try {
        $lockPath = Join-Path $ProfileDir '.longshot-edit.lock'
        $lock = [System.IO.File]::Open($lockPath, 'OpenOrCreate', 'ReadWrite', 'ReadWrite, Delete')
        $until = (Get-Date).AddMilliseconds($script:KitProfileLockWaitMs)
        $locked = $false
        while (-not $locked) {
            try { $lock.Lock(0, [long]::MaxValue); $locked = $true }
            catch [System.IO.IOException] {
                if ((Get-Date) -ge $until) { return 'Original game: the mods list is being changed by Longshot; nothing switched this start.' }
                Start-Sleep -Milliseconds 50
            }
        }
        $bytes = [System.IO.File]::ReadAllBytes($file)
        $text = $enc.GetString($bytes)
        if ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF) { $text = [char]0xFEFF + $text.Substring(1) }
        $entries = Get-KitProfileEntries $text
        if ($null -eq $entries) { return 'Original game: the mods list (profile.json) cannot be read; nothing switched.' }
        $next = $text
        $changed = 0
        $line = ''
        # (edits from the end, so earlier spans stay right)
        $todo = New-Object System.Collections.Generic.List[object]
        if ($On) {
            if (-not (Test-Path -LiteralPath $saved -PathType Leaf)) {
                $ids = @($entries | Where-Object { $_.On -and -not (Test-KitOriginalKeeps $_) } | ForEach-Object { $_.Id })
                [void](New-Item -ItemType Directory -Force -Path $HomeDir)
                $body = "# Original game: the mods that were on when it was switched on (Squadala puts them back)`n"
                foreach ($id in $ids) { $body += "$id`n" }
                [System.IO.File]::WriteAllText($saved, $body, $enc)
            }
            foreach ($e in $entries) {
                if ($e.On -and -not (Test-KitOriginalKeeps $e)) { $todo.Add(@($e, $false)) }
            }
            $line = 'Original game is on: every mod but co-op''s own is switched off in the mods list.'
        } else {
            $want = @{}
            foreach ($l in [System.IO.File]::ReadAllLines($saved, $enc)) { $t = $l.Trim(); if ($t -and -not $t.StartsWith('#')) { $want[$t] = $true } }
            foreach ($e in $entries) { if ($want.ContainsKey($e.Id) -and -not $e.On) { $todo.Add(@($e, $true)) } }
            $line = 'Original game is off: the mods you had on are on again.'
        }
        $sorted = @($todo | Sort-Object { $_[0].IdAt } -Descending)
        foreach ($t in $sorted) { $next = Set-KitProfileOnText $next $t[0] $t[1]; $changed++ }
        if ($changed) {
            $out = $enc.GetBytes($(if ($next.Length -and $next[0] -eq [char]0xFEFF) { $next.Substring(1) } else { $next }))
            if ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF) { $out = [byte[]](0xEF, 0xBB, 0xBF) + $out }
            $bak = "$file.bak"
            [System.IO.File]::WriteAllBytes($bak, $out)
            $fs = [System.IO.File]::Open($file, 'Open', 'ReadWrite', 'ReadWrite, Delete')
            try { $fs.Write($out, 0, $out.Length); $fs.SetLength($out.Length); $fs.Flush($true) } finally { $fs.Dispose() }
            Remove-Item -LiteralPath $bak -Force
        }
        if (-not $On) { Remove-Item -LiteralPath $saved -Force }
        if (-not $changed) { return '' }
        return $line
    } catch {
        return "Original game: the mods list could not be put in step ($($_.Exception.Message)); its copy, if any, is $file.bak."
    } finally {
        if ($lock) { $lock.Dispose() }
    }
}

# Longshot 4's id for the manual mod <ModsDir>\$Name (loader/mod.rs find_mods): the top-level "id" of its mod.toml when it
# has one Longshot takes (lower-case letters, digits, . _ -, one '/' inside, at most 128 characters; OOTRR 0.9.1 seeds:
# local/randomizer-<seed in lower case>), else local/<folder>. The same rule as the module's IdOf (coop_mods.cpp,
# coop_mod_library.cpp ReadTomlManifest + TomlIdOk): every kit-side mod remove / enable / list lookup asks with this id.
function Get-KitModId([string]$ModsDir, [string]$Name) {
    $id = Get-KitModTomlId $ModsDir $Name
    if ($null -ne $id) { return $id }
    return "local/$Name"
}

# The mod.toml id Longshot takes for <ModsDir>\$Name (Get-KitModId), or $null when the folder has none it takes. A folder
# with one is a manifest row (loader/mod.rs:1568): it starts OFF, unlike a plain folder's local/<folder> row.
function Get-KitModTomlId([string]$ModsDir, [string]$Name) {
    $toml = Join-Path (Join-Path $ModsDir $Name) 'mod.toml'
    if (Test-Path -LiteralPath $toml -PathType Leaf) {
        $text = ''
        try { $text = [System.IO.File]::ReadAllText($toml) } catch { }
        foreach ($raw in @($text -split "`n")) {
            $line = $raw.Trim(" `t`r".ToCharArray())
            if ($line.StartsWith('[')) { break }   # (a table: the top-level keys are over)
            $eq = $line.IndexOf('=')
            if ($eq -lt 0 -or $line.Substring(0, $eq).Trim(" `t".ToCharArray()) -cne 'id') { continue }
            $v = $line.Substring($eq + 1).Trim(" `t".ToCharArray())
            $m = [regex]::Match($v, '^(?:"((?:[^"\\]|\\["\\])*)"|''([^'']*)'')')
            if (-not $m.Success) { continue }   # (no string: the next id line may give it; the first one read stands)
            $id = if ($m.Groups[1].Success) { $m.Groups[1].Value -replace '\\(["\\])', '$1' } else { $m.Groups[2].Value }
            if ($id.Length -le 128 -and $id -cmatch '^[a-z0-9._-]+/[a-z0-9._-]+$') { return $id }
            break
        }
    }
    return $null
}

# The Mods tab's list (<mods>\coop-mods.list, "coop-mods 1") names $Name (the path under mods with '/') off: the first
# row for it, as the game reads it. No list, another version, or no row: on; no row in a list with the "default off"
# line (Original game, hos_coop_mods.h): off.
function Test-KitModListOff([string]$ModsDir, [string]$Name) {
    # Longshot 4 (design-longshot4-install I6): a profile's mods (its profile.json beside it) is switched by that
    # file's "mods" list (v4 profiles.md "mods"), Longshot's rule (loader/mod.rs read_state, as the module's FromList +
    # TomlRows, coop_mods.cpp): the row of mods/<name> has the id Get-KitModId (its mod.toml's, else local/<name>), and only
    # the first entry whose "id" is exactly that id switches it (:1849; "on": false -> off). An entry for the folder under
    # another id (a stale local/<folder> or a "path" of mods/<name>) is not its switch. No such entry: a folder with a
    # mod.toml id is off (:1568), a plain folder is off once the list is recorded ("mods_recorded", :1840), else on; a list
    # that cannot be read switches nothing (the same defaults, not recorded). As tools/puppet_pack build.py profile_mod_off.
    $pj = Join-Path (Split-Path -Parent $ModsDir) 'profile.json'
    if (Test-Path -LiteralPath $pj -PathType Leaf) {
        $entries = $null
        $recorded = $false
        try { $entries = Get-KitProfileEntries ([System.IO.File]::ReadAllText($pj)) ([ref]$recorded) } catch { }
        if ($null -eq $entries) { $recorded = $false }
        $toml = Get-KitModTomlId $ModsDir $Name
        $id = if ($null -ne $toml) { $toml } else { "local/$Name" }
        foreach ($e in @($entries)) {
            if ($e -and "$($e.Id)" -ceq $id) { return (-not $e.On) }
        }
        return ($null -ne $toml -or $recorded)
    }
    $list = Join-Path $ModsDir 'coop-mods.list'
    if (-not (Test-Path -LiteralPath $list -PathType Leaf)) { return $false }
    $defaultOff = $false
    try {
        $lines = @(([System.IO.File]::ReadAllText($list, [System.Text.UTF8Encoding]::new($false))) -split "`n")
        if ($lines[0].TrimEnd("`r") -cne 'coop-mods 1') { return $false }
        $want = ConvertTo-KitModFold $Name
        foreach ($line in @($lines | Select-Object -Skip 1)) {
            if ($line.TrimEnd("`r") -ceq 'default off') { $defaultOff = $true; continue }
            if ($line.TrimEnd("`r") -cmatch '^(on|off) (.+)$' -and (ConvertTo-KitModFold $Matches[2]) -ceq $want) { return $Matches[1] -ceq 'off' }
        }
    } catch { }
    return $defaultOff
}

# The model files a Character Select folder has, as find_characters counts them: "<file>=<stored number>:<variants>"
# for each characters.json row whose Player_<variant>_C<file> model is in romfs\Model, sorted; '' when none.
function Get-KitCharacterSelectModels([string]$Dir, $Doc) {
    $out = @()
    foreach ($row in @($Doc.characters)) {
        if ($null -eq $row -or $null -eq $row.file) { continue }
        $n = [int]$row.file
        $have = @(foreach ($v in 'Child', 'Adult') {   # (build.py's VARIANTS order)
            if (Test-Path -LiteralPath (Join-Path $Dir ('romfs\Model\Player_{0}_C{1:D3}.Player_{0}.bfres.zs' -f $v, $n)) -PathType Leaf) { $v }
        })
        if ($have.Count) { $out += ('{0}={1}:{2}' -f $n, [int]$row.number, ($have -join '+')) }
    }
    return (@($out | Sort-Object { [int]($_ -split '=')[0] }) -join ',')
}

# The folders under $Root (names with '/') a Character Select characters.json is looked for in, as the pack tool's
# character_select_folders: each folder in $Root, then each mod folder deeper down as the game and the merge tool find
# them (merge_tables.py find_mods: romfs or exefs in it, up to four deep, not under a mod folder or a mod.toml folder, none
# of its folders starting with '-', '_' or '.'). Row 2095: his release zip extracted into mods puts the mod at
# <zip folder>/mods/OoT Character Select; the pack and this key missed it. -not $Contents: no contents/<title> folders
# (the mods root of the contents layout: the pack's own title folder is looked in as a root of its own).
function Get-KitCharacterSelectDirs([string]$Root, [bool]$Contents = $true) {
    $top = @(Get-ChildItem -LiteralPath $Root -Directory -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
    [string[]]$top = $top; [Array]::Sort($top, [System.StringComparer]::Ordinal)
    $deeper = [System.Collections.Generic.List[string]]::new()
    $walk = {
        param([string]$dir, [string]$rel, [int]$depth)
        foreach ($d in @(Get-ChildItem -LiteralPath $dir -Directory -ErrorAction SilentlyContinue)) {
            if ($d.Name -match '^[-_.]') { continue }
            $name = if ($rel) { "$rel/$($d.Name)" } else { $d.Name }
            if ((Test-Path -LiteralPath (Join-Path $d.FullName 'romfs') -PathType Container) -or
                (Test-Path -LiteralPath (Join-Path $d.FullName 'exefs') -PathType Container)) {
                if ($rel) { $deeper.Add($name) }
            } elseif (Test-Path -LiteralPath (Join-Path $d.FullName 'mod.toml') -PathType Leaf) {
                continue
            } elseif ($depth -lt 4 -and ($Contents -or $rel -or $d.Name -ine 'contents')) {
                & $walk $d.FullName $name ($depth + 1)
            }
        }
    }
    & $walk $Root '' 1
    [string[]]$deep = $deeper.ToArray(); [Array]::Sort($deep, [System.StringComparer]::Ordinal)
    return @($top) + @($deep)
}

# The Character Select mod the pack tool would find for the pack at $Manifest, as the pack records it
# ("<mod folder>|<colours offset>|<colours head>|<models>", or "<mod folder>||<models>" without colours; models:
# Get-KitCharacterSelectModels): '' when there is none, $null when the pack is not in a mods\contents\<title>\<pack>
# folder (nothing to compare). Mirrors find_characters: the folders beside the pack's title folder and the mods folder,
# a characters.json of format 1 for "OoT Character Select" with at least one model in romfs\Model, not switched off in
# the Mods tab. The models are in the key (C #58, lane 051234): the NPC part taken out (a UI-only kit) or put in, or a
# release that renumbers its characters, makes the pack again, so its puppets and the pick guard never name a model
# that is not there; the mod switched off in the Mods tab makes it again without the characters.
function Get-KitCharacterSelectSeen([string]$Manifest, [switch]$Folder) {
    $pack = Split-Path -Parent $Manifest
    $title = Split-Path -Parent $pack
    $contents = Split-Path -Parent $title
    # (the emulator layout, mods\contents\<title>\coop-puppet: beside the pack and in mods; Longshot 4, design-longshot4-install
    # I6: the pack is the profile's manual mod <profile>\mods\coop-puppet (or its make folder there), mods its one root)
    if ($contents -and (Split-Path -Leaf $contents) -ieq 'contents') { $mods = Split-Path -Parent $contents; $roots = @($title, $mods) }
    elseif ($title -and (Split-Path -Leaf $title) -ieq 'mods' -and (Test-Path -LiteralPath (Join-Path (Split-Path -Parent $title) 'profile.json') -PathType Leaf)) {
        $mods = $title; $roots = @($title)
    } else { return $null }
    $seen = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
    foreach ($root in $roots) {
        foreach ($name in @(Get-KitCharacterSelectDirs $root ($root -eq $roots[0]))) {
            if ($name -match '^[-_.]') { continue }
            $d = Get-Item -LiteralPath (Join-Path $root ($name -replace '/', '\')) -ErrorAction SilentlyContinue
            if (-not $d -or -not $seen.Add($d.FullName.TrimEnd('\'))) { continue }
            $file = Join-Path $d.FullName 'characters.json'
            if (-not (Test-Path -LiteralPath $file -PathType Leaf) -or (-not $Folder -and -not (Test-Path -LiteralPath (Join-Path $d.FullName 'romfs\Model')))) { continue }
            try { $doc = [System.IO.File]::ReadAllText($file) | ConvertFrom-Json -ErrorAction Stop } catch { continue }
            if ($doc.mod -ne 'OoT Character Select' -or $doc.format -ne 1) { continue }
            $listName = if ($root -eq $title -and $roots.Count -gt 1) { "contents/$(Split-Path -Leaf $title)/$name" } else { $name }
            if (Test-KitModListOff $mods $listName) { continue }
            if ($Folder) { return $d.FullName }   # (-Folder: the mod's folder, on, models or not: Test-KitCharselNative)
            $models = Get-KitCharacterSelectModels $d.FullName $doc
            if (-not $models) { continue }
            $c = $doc.puppet_colours
            return "$name|$(if ($c) { "$($c.offset)|$("$($c.head)".ToLowerInvariant())" } else { '|' })|$models"
        }
    }
    return ''
}

# Co-op's own Characters tab (tools/puppet_pack/charsel_ui.py, 0.11.10; the owner: "our mod itself should natively
# include the character tab even without downloading any of Snails mod"): its code patch, Snail's header and page
# hooks for Link (charsel/data/charsel-native.ips), goes into the pack's exefs, where the game's build takes the
# mods' code patches from (patches 0034/0035). Not when the Character Select mod is in the mods (on; with its NPC
# models or only its default part: Get-KitCharacterSelectSeen -Folder) with a code patch of his: his files and code are the tab's then. The same rule as the
# pack tool's (build.py charsel_native_wanted), so the game and the pack agree. $Manifest: the pack's
# coop_puppet.json (it need not be there yet).
function Test-KitCharselNative([string]$Manifest) {
    $cs = Get-KitCharacterSelectSeen $Manifest -Folder
    if (-not $cs) { return $true }
    return -not @(Get-ChildItem -LiteralPath (Join-Path $cs 'exefs') -File -ErrorAction SilentlyContinue |
        Where-Object { $_.Extension -in '.ips', '.pchtxt' }).Count
}

# The SHA-256 (lower case) of $Rel (a romfs path) in the Character Select folder $Mod, looked for where
# Get-KitCharacterSelectSeen looks (beside the pack, and in mods for the contents layout); '' when it is not there.
function Get-KitCharacterSelectFileHash([string]$Manifest, [string]$Mod, [string]$Rel) {
    if (-not $Mod -or $Mod -match '\\' -or $Mod -match '^/|/$' -or @($Mod -split '/' | Where-Object { $_ -in '', '.', '..' }).Count -or -not $Rel -or $Rel -match '(^|[\\/])\.\.([\\/]|$)') { return '' }
    $title = Split-Path -Parent (Split-Path -Parent $Manifest)
    $roots = @($title)
    $contents = Split-Path -Parent $title
    if ($contents -and (Split-Path -Leaf $contents) -ieq 'contents') { $roots += Split-Path -Parent $contents }
    foreach ($root in $roots) {
        $file = Join-Path (Join-Path (Join-Path $root $Mod) 'romfs') $Rel
        if (Test-Path -LiteralPath $file -PathType Leaf) {
            return (Get-FileHash -LiteralPath (Get-KitModOwnFile $root $Mod $Rel $file) -Algorithm SHA256).Hash.ToLowerInvariant()
        }
    }
    return ''
}

# fix-puppet-voices-0144: the mod's file as it shipped it. merge_tables.py merges the puppet pack's sound lists into
# Character Select's BarslistPack (merge_barslist) and keeps his own in <mod>\_coop-archives\<rel>, with a stamp
# (<rel>.txt) whose out/prev line ends with the written file's length and hash (merge_tables mod_original). Hashing the
# merged file would make the pack again at every start; the kept copy counts while the stamp's length is the file's.
function Get-KitModOwnFile([string]$Root, [string]$Mod, [string]$Rel, [string]$File) {
    try {
        $kept = Join-Path (Join-Path (Join-Path $Root $Mod) '_coop-archives') $Rel
        $stamp = "$kept.txt"
        if ((Test-Path -LiteralPath $kept -PathType Leaf) -and (Test-Path -LiteralPath $stamp -PathType Leaf)) {
            $len = (Get-Item -LiteralPath $File).Length
            foreach ($line in [System.IO.File]::ReadAllLines($stamp)) {
                if (($line.StartsWith('out ') -or $line.StartsWith('prev ')) -and $line -match " $len [0-9a-f]+$") { return $kept }
            }
        }
    } catch { }
    return $File
}

# What a pack's coop_puppet.json records of its characters, in Get-KitCharacterSelectSeen's form ('' for none).
function Get-KitPackCharactersKey($Json) {
    $p = $Json.characters
    if (-not $p) { return '' }
    $rows = @()
    if ($p.numbers) {
        foreach ($q in $p.numbers.PSObject.Properties) {
            $vs = @(if ($p.variants -and $p.variants.PSObject.Properties[$q.Name]) { @($p.variants.PSObject.Properties[$q.Name].Value) })
            $rows += ('{0}={1}:{2}' -f [int]$q.Name, [int]$q.Value, ($vs -join '+'))
        }
    }
    $models = @($rows | Sort-Object { [int]($_ -split '=')[0] }) -join ','
    return "$($p.mod)|$(if ($p.colours) { "$($p.colours.offset)|$("$($p.colours.head)".ToLowerInvariant())" } else { '|' })|$models"
}

# Every start after the question (row 206: the NPC characters on or off without editing a file): one line, and a key
# within $Seconds changes it. Off: N (the in-game page says "press N at the kit's start") or Y downloads them; on: N
# takes them out. Any other key goes on at once (a local co-op digit is kept: Save-KitLocalDigit). $true when changed. No console (a scripted start): no wait, no change.
# $ReadKey: tests.
# owner5b 1 (fix-owner5b-u3): off with $Wanted > 0 (the last game picked that character and showed Link): no key or Y
# downloads them, N starts without them.
function Read-KitCharacterSelectToggle([string]$Choice, [int]$Seconds = 3, [scriptblock]$ReadKey = $null, [int]$Wanted = 0) {
    $wants = $Choice -ne 'yes' -and $Wanted -gt 0
    $now = if ($Choice -eq 'yes') { "on. To take them out press N within $Seconds s (no key: they stay)." }
           elseif ($wants) { "not downloaded, and your last game picked character $Wanted (shown as Link). They download now (145 MB, about 1.1 GB on disk); press N within $Seconds s to start without them." }
           else { "not downloaded. To download them now (145 MB, about 1.1 GB on disk) press N or Y within $Seconds s (no key: the game starts without them)." }
    $redirected = $true
    try { $redirected = [Console]::IsInputRedirected } catch { }
    if ($redirected -and -not $ReadKey) { return $false }
    Write-Host "NPC characters (Characters page): $now"
    if (-not $ReadKey) { [void](Clear-KitKeysAhead) }
    $end = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $end) {
        $key = if ($ReadKey) { & $ReadKey } elseif ([Console]::KeyAvailable) { [Console]::ReadKey($true) } else { $null }
        if ($key) {
            $k = "$($key.Key)"
            if ($wants -and $k -eq 'N') { Write-Host '  N: the game starts without them.'; return $false }
            if ($k -eq 'N' -or ($k -eq 'Y' -and $Choice -ne 'yes')) {
                Write-Host $(if ($Choice -eq 'yes') { '  N: taking them out now.' } else { "  $($k): downloading them now." })
                return $true
            }
            [void](Save-KitLocalDigit $key)   # (row 302: a 2 pressed for local co-op goes on too, and is kept for its question)
            if ($wants) { Write-Host '  downloading them now.' }
            return $wants
        }
        Start-Sleep -Milliseconds 100
    }
    if ($wants) { Write-Host '  no key: downloading them now.' }
    return $wants
}

# The NPC part already in the game's mods folder: the kit's own copy (stamped) of any release, made with its NPC
# characters (a 0.11.8 stamp has four fields: full). A new or reinstalled kit with no kept answer then keeps them
# instead of asking: before, a missed question there stripped the 1.1 GB the player had made (launcher-clarity: "it
# says I have the character mod installed but also says it doesn't have the characters downloaded" after a reinstall).
function Test-KitCharacterSelectHasNpc([string]$ModsDir, [string]$Folder) {
    $dir = Join-Path $ModsDir $Folder
    $stamp = Join-Path $dir 'coop-charsel.txt'
    if (-not (Test-Path -LiteralPath $stamp) -or -not (Test-Path -LiteralPath (Join-Path $dir 'romfs'))) { return $false }
    $f = @((Read-KitFirstLine $stamp) -split ' ' | Where-Object { $_ })
    if ($f.Count -lt 4) { return $false }
    return ($f.Count -lt 5 -or $f[4] -eq 'full')
}

# "Uninstall Character Select.bat" / "Reinstall Character Select.bat" (owner, 0.12.0): the answer they set, kept and
# in coop-options.ini's line when it has one. The start that follows does the work with the step below (the same
# install, the same keep-until-built and undo): Uninstall = 'off' (his mod taken out of the game, the game built
# without it, nothing put back until Reinstall); Reinstall = his copy set aside (the download zip too, so it is fetched
# again) and the question asked again. Saves, settings and the character picks (coop-player.ini) are not touched.
# '' or why not.
# Longshot 4 (design-v4-kit-mods P4): $GameDir = Squadala home (a game running from it is found the same way) and
# -ModsDir its profile's mods.
function Set-KitCharacterSelectFiles([string]$Kit, [string]$GameDir, [ValidateSet('uninstall', 'reinstall')][string]$Do, [string]$ModsDir = '') {
    $op = Get-KitCharacterSelectPin $Kit
    if (-not $op) { return 'this kit has no Character Select (no CHARACTER-SELECT.txt)' }
    if ($GameDir) {
        $run = @(Get-Process longshot, hookshot -ErrorAction SilentlyContinue | Where-Object {
            $_.Path -and $_.Path.StartsWith(([System.IO.Path]::GetFullPath($GameDir)).TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase) })
        if ($run.Count) { return 'the game is running: close it first, then double-click this file again' }
    }
    if ($Do -eq 'uninstall') {
        Set-KitCharacterSelectChoice $Kit 'off'
        Set-KitOptionsCharacterSelect $Kit 'off'
        return ''
    }
    if ($GameDir) {
        $mods = if ($ModsDir) { $ModsDir } else { Join-Path $GameDir 'mods' }
        $dir = Join-Path $mods $op.folder
        if ((Test-Path -LiteralPath $dir) -and -not (Test-Path -LiteralPath (Join-Path $dir 'coop-charsel.txt'))) {
            return "mods\$($op.folder) is your own copy (the kit did not put it in): remove it yourself first, then double-click this file again"
        }
        try { if (Test-Path -LiteralPath $dir) { Save-KitCharacterSelectPrevious $mods $op.folder } }
        catch { return "mods\$($op.folder) could not be set aside ($("$($_.Exception.Message)".Trim())): close the game and try again" }
    }
    Remove-Item -LiteralPath (Join-Path $Kit "hookshot\downloads\$($op.zip)") -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath (Join-Path $Kit 'hookshot\character-select-answer.txt') -Force -ErrorAction SilentlyContinue
    Set-KitOptionsCharacterSelect $Kit 'ask'
    return ''
}

# A character_select line in coop-options.ini set to $Value (when there is one: it wins over the kept answer).
function Set-KitOptionsCharacterSelect([string]$Kit, [string]$Value) {
    $ini = Join-Path $Kit 'coop-options.ini'
    if (-not (Test-Path -LiteralPath $ini)) { return }
    try {
        $lines = @([System.IO.File]::ReadAllLines($ini))
        $hit = $false
        for ($i = 0; $i -lt $lines.Count; $i++) {
            if ($lines[$i] -match '^\s*character_select\s*=') { $lines[$i] = "character_select = $Value"; $hit = $true }
        }
        if ($hit) { [System.IO.File]::WriteAllLines($ini, $lines) }
    } catch { }
}

# black-cs-01112: a second Character Select copy. The game and its build take every mod folder (host/mods.c and
# nx2/exefs_patches.py find_mods: a folder holding romfs, exefs or cheats, up to four deep, none of its folders named
# with '-', '_' or '.' first). So a copy the player put in by hand beside the kit's (another folder name, or under
# contents\0400486024DEC000\, the emulators' place) puts TWO of his code patches into one game: where both write a
# byte the later one wins, so two releases' code are mixed, and the hand copy keeps his customizer. Both romfs load
# too, each file from one of them. A copy is a folder whose romfs has his page's graph (Sequence\CharacterMenu.module.ainb)
# and that has an exefs folder. The pack (contents\...\coop-puppet: our own Characters page when his is not there) is
# never one. $Own: the kit's own copy (the pin's folder), a copy by its folder alone (a mod with exefs there), whatever
# part of his romfs it has. @{ Dir (relative, '/'); Path; Off (its Mods tab row says off: the game loads none of it and
# its code is not built in) } for each, in the game's find order.
function Get-KitCharacterSelectCopies([string]$ModsDir, [string]$Own = '') {
    if (-not (Test-Path -LiteralPath $ModsDir -PathType Container)) { return @() }
    $root = ([System.IO.Path]::GetFullPath($ModsDir)).TrimEnd('\') + '\'
    $off = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::Ordinal)
    $seen = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::Ordinal)
    $defaultOff = $false   # (the list's "default off" line, Original game: a copy it does not name is off too)
    $list = Join-Path $ModsDir 'coop-mods.list'
    if (Test-Path -LiteralPath $list -PathType Leaf) {
        $lines = @(([System.IO.File]::ReadAllText($list, [System.Text.UTF8Encoding]::new($false))) -split "`n")
        if ($lines[0].TrimEnd("`r") -ceq 'coop-mods 1') {
            foreach ($line in @($lines | Select-Object -Skip 1)) {
                if ($line.TrimEnd("`r") -ceq 'default off') { $defaultOff = $true; continue }
                if (-not ($line.TrimEnd("`r") -cmatch '^(on|off) (.+)$')) { continue }
                $fold = ConvertTo-KitModFold $Matches[2]
                if ($seen.Add($fold) -and $Matches[1] -ceq 'off') { [void]$off.Add($fold) }   # (each name's first row, as the game reads it)
            }
        }
    }
    # (Longshot 4, design-v4-kit-mods P4: a profile's mods are switched by its profile.json, not coop-mods.list:
    # Test-KitModListOff reads that list by Longshot's rule; the start's step switches the kit's copy on before this)
    $v4List = Test-Path -LiteralPath (Join-Path (Split-Path -Parent $ModsDir) 'profile.json') -PathType Leaf
    $walk = {
        param([string]$dir, [int]$depth)
        foreach ($d in @(Get-ChildItem -LiteralPath $dir -Directory -Force -ErrorAction SilentlyContinue | Sort-Object Name)) {
            if ($d.Name -match '^[-_.]') { continue }
            $isMod = $false
            foreach ($p in 'romfs', 'exefs', 'cheats') { if (Test-Path -LiteralPath (Join-Path $d.FullName $p) -PathType Container) { $isMod = $true } }
            if ($isMod) {
                $rel = $d.FullName.Substring($root.Length) -replace '\\', '/'
                $isOwn = $Own -and (ConvertTo-KitModFold $rel) -ceq (ConvertTo-KitModFold $Own)
                if ($d.Name -ine 'coop-puppet' -and
                    ($isOwn -or (Test-Path -LiteralPath (Join-Path $d.FullName 'romfs\Sequence\CharacterMenu.module.ainb') -PathType Leaf)) -and
                    (Test-Path -LiteralPath (Join-Path $d.FullName 'exefs') -PathType Container)) {
                    $relFold = ConvertTo-KitModFold $rel
                    $isOff = if ($v4List) { Test-KitModListOff $ModsDir $rel } else { $off.Contains($relFold) -or ($defaultOff -and -not $seen.Contains($relFold)) }
                    $found.Add(@{ Dir = $rel; Path = $d.FullName; Off = $isOff })
                }
                continue
            }
            if ($depth -lt 4) { & $walk $d.FullName ($depth + 1) }
        }
    }
    $found = New-Object System.Collections.Generic.List[object]
    & $walk $ModsDir 1
    return @($found.ToArray())
}

# Every Character Select copy but the kit's own (mods\<pin folder>) that the game would load is set aside: renamed
# with '_' first in its own folder (the game and its build skip such a folder; the player renames it back to use it),
# so one code patch and one romfs go into the game. Nothing is set aside when the kit's copy is switched off in the
# Mods tab (the player chose his own copy) or not there; two copies there and none of them the kit's: said, left as
# they are (which one the player wants is theirs to say). Run while the game is closed (the start, before the build's
# stamp: a copy set aside changes it, so the game is built again with one code patch). @{ Changed; Lines }.
function Resolve-KitCharacterSelectCopies([string]$Kit, [string]$ModsDir) {
    $r = @{ Changed = $false; Lines = @() }
    $op = Get-KitCharacterSelectPin $Kit
    if (-not $op) { return $r }
    $copies = @(Get-KitCharacterSelectCopies $ModsDir $op.folder)
    $mineFold = ConvertTo-KitModFold $op.folder
    $mine = @($copies | Where-Object { (ConvertTo-KitModFold $_.Dir) -ceq $mineFold })
    $others = @($copies | Where-Object { (ConvertTo-KitModFold $_.Dir) -cne $mineFold -and -not $_.Off })
    if (-not $others.Count) { return $r }
    if (-not $mine.Count -or $mine[0].Off) {
        if ($others.Count -gt 1) {
            $r.Lines += "Character Select: $($others.Count) copies are on ($((@($others | ForEach-Object { "mods\$($_.Dir -replace '/', '\')" })) -join ', ')): " +
                        'their code patches go into one game and can give a black screen or a crash. Switch all but one off in the Mods tab.'
        }
        return $r
    }
    foreach ($c in $others) {
        $parent = Split-Path -Parent $c.Path
        $leaf = Split-Path -Leaf $c.Path
        $to = Join-Path $parent "_$leaf"
        for ($i = 2; Test-Path -LiteralPath $to; $i++) { $to = Join-Path $parent "_$leaf.$i" }
        try {
            [System.IO.Directory]::Move($c.Path, $to)
            $r.Changed = $true
            $r.Lines += "Character Select: a second copy, mods\$($c.Dir -replace '/', '\'), was set aside as $($to.Substring($ModsDir.TrimEnd('\').Length + 1)): " +
                        "two copies put two code patches into one game (a black screen or a crash). The kit's copy, mods\$($op.folder), stays. " +
                        "To play with yours: switch the kit's off in the Mods tab, close the game, rename yours back."
        } catch {
            $r.Lines += "Character Select: a second copy, mods\$($c.Dir -replace '/', '\'), could not be set aside ($("$($_.Exception.Message)".Trim())): " +
                        'two code patches go into one game and can give a black screen or a crash. Close the game, then remove one of them.'
        }
    }
    return $r
}

# The start's step (play.ps1, before Get-KitHookshotNeed): every kit with the pin gets the Characters page (Snail's
# default part); the NPC characters only on the player's yes (asked once; N at a start, character_select = yes|no in
# coop-options.ini, or "Reinstall Character Select.bat" changes it). 'off' ("Uninstall Character Select.bat"): the
# kit's copy is taken out (kept as _<folder>.prev until the game is built without it) and nothing is asked. $true when the mods folder changed (the game build and the pack
# then follow from their stamps). $GameDir: longshot.exe's folder.
# Longshot 4 (design-v4-kit-mods P4: one step, two callers): -ModsDir <Squadala profile>\mods and -Tools (Install-
# KitCharacterSelect's) from longshot-install.ps1 Invoke-SquadalaCharacterSelect; $GameDir is then not read.
# -Enable (Longshot 4): called with the pin's folder once the kit's copy is in place, before the one-copy check: it
# switches the kit's copy on in profile.json as the start leaves it (Enable-SquadalaMods). Under Longshot's rule
# (Test-KitModListOff) a copy the list does not name yet is off once the list is recorded, so read before that, the
# kit's fresh copy looked switched off by the player and a hand copy stayed on beside it (two code patches).
# -ReadKey: tests (Read-KitCharacterSelectAnswer's), for the question only.
function Invoke-KitCharacterSelectStep([string]$Kit, [string]$GameDir, [int]$Seconds = 15, [string]$ModsDir = '', [hashtable]$Tools = $null, [scriptblock]$Enable = $null, [scriptblock]$ReadKey = $null) {
    $op = Get-KitCharacterSelectPin $Kit
    if (-not $op) { return $false }
    $mods = if ($ModsDir) { $ModsDir } else { Join-Path $GameDir 'mods' }
    $choice = Get-KitCharacterSelectChoice $Kit
    if ($choice -eq 'off') {
        $dir = Join-Path $mods $op.folder
        if (-not (Test-Path -LiteralPath (Join-Path $dir 'coop-charsel.txt'))) {
            $own = if (Test-Path -LiteralPath $dir) { " (mods\$($op.folder) is your own copy, used as it is)" } else { '' }
            Write-Host "Character Select: uninstalled$own. To put it back: double-click ""Reinstall Character Select.bat""."
            return $false
        }
        Save-KitCharacterSelectPrevious $mods $op.folder
        Write-Host 'Character Select: uninstalled now (the game is built again without it). To put it back: double-click "Reinstall Character Select.bat".'
        return $true
    }
    # (owner5b 1: the last game put a pick of his NPC characters back to Link, as they were not downloaded: asked
    # again with yes as the default; the note goes once asked)
    $wanted = if ($choice -ne 'yes') { Get-KitCharacterSelectWanted $mods } else { 0 }
    if ($wanted -gt 0) { Write-Host "Character Select: your last game picked character $wanted, which needs the NPC characters (not downloaded)." }
    if ($choice -eq 'yes') { Clear-KitCharacterSelectWanted $mods }
    if ($choice -eq 'ask') {
        # (asked by hand, coop-options.ini 'character_select = ask', or by "Reinstall Character Select.bat": asked)
        $keep = $true
        $askedInIni = @(Get-Content -LiteralPath (Join-Path $Kit 'coop-options.ini') -ErrorAction SilentlyContinue |
                        Where-Object { $_ -match '^\s*character_select\s*=\s*ask\s*([#;].*)?$' }).Count -gt 0
        if (-not $askedInIni -and (Test-KitCharacterSelectHasNpc $mods $op.folder)) {
            # (a reinstalled kit, or one pointed at a game made before: the characters there stay, no question)
            $choice = 'yes'
            Write-Host 'NPC characters (Characters page): found in your game from before, kept.'
            Write-Host $script:KitCharselTakeOut
        } else {
            $answered = $false
            $choice = if (Read-KitCharacterSelectAnswer $Seconds $ReadKey $wanted ([ref]$answered)) { 'yes' } else { 'no' }
            if ($choice -eq 'yes') { Write-Host '  Downloading them now (once).'; Write-Host $script:KitCharselTakeOut }
            elseif ($answered) { Write-Host '  Skipped: you play as Link.'; Write-Host $script:KitCharselGetLater }
            else { Write-Host '  No answer: you play as Link this start, and the question comes back at the next start.' }
            # (fix-snail-mod-not-downloaded-0142: kept only when answered: a yes, an N, or the no-key yes of a character the
            # last game wanted. No key or no console keeps nothing, so a start the player never saw does not turn the NPC
            # characters off for good.)
            $keep = $answered -or $choice -eq 'yes'
        }
        if ($keep) {
            Set-KitCharacterSelectChoice $Kit $choice
            # (review-pool-b2: an 'ask' line in coop-options.ini takes the answer too, else it wins over the kept answer and
            # the question comes back at every start, with no N line)
            Set-KitOptionsCharacterSelect $Kit $choice
        }
    } elseif (Read-KitCharacterSelectToggle $choice $(if ($wanted -gt 0) { $Seconds } else { 3 }) $null $wanted) {
        # (row 206: on or off from the kit itself, no file to edit; coop-options.ini's line, if any, takes it too)
        $choice = if ($choice -eq 'yes') { 'no' } else { 'yes' }
        Set-KitCharacterSelectChoice $Kit $choice
        Set-KitOptionsCharacterSelect $Kit $choice
    }
    if ($wanted -gt 0) { Clear-KitCharacterSelectWanted $mods }
    $r = Install-KitCharacterSelect $Kit $mods '' $(if ($choice -eq 'yes') { 'full' } else { 'ui' }) $Tools
    foreach ($l in $r.Lines) { Write-Host $l -ForegroundColor $(if ($r.Ok -or $r.Why -eq 'offline') { 'Gray' } else { 'Yellow' }) }
    # (Longshot 4: the kit's copy switched on first, unless the player switched it off; see -Enable above)
    if ($Enable) { & $Enable ([string]$op.folder) }
    # (black-cs-01112: one copy of his mod in the game, after the kit's own is in place)
    $two = Resolve-KitCharacterSelectCopies $Kit $mods
    foreach ($l in $two.Lines) { Write-Host $l -ForegroundColor Yellow }
    return ($r.Changed -or $two.Changed)
}

# The resource size tables (romfs\System\Resource\*.rsizetable.zs) of the mods the game loads besides the randomizer's
# seeds: every folder under mods\ (any depth: the puppet pack is in mods\contents\<title>\coop-puppet) but seeds
# (randomizer-*), the randomizer's control folder and folders whose name starts with '-' or '_' (Longshot skips them).
# A mod switched off in the Mods tab is still read: its larger entries do no harm.
# The game uses one table, the seed's (it sorts last), so a seed must be built with all of these (coop_rando's
# StageSizeTables does the same in the game).
function Get-KitOtherSizeTables([string]$ModsDir) {
    if (-not (Test-Path -LiteralPath $ModsDir)) { return @() }
    $out = New-Object System.Collections.Generic.List[System.IO.FileInfo]
    $walk = {
        param($dir, $depth)
        foreach ($d in @(Get-ChildItem -LiteralPath $dir -Directory -ErrorAction SilentlyContinue)) {
            if ($d.Name -match '^[-_]') { continue }
            if ($depth -eq 0 -and ($d.Name -like 'randomizer-*' -or $d.Name -eq 'oot-remake-randomizer')) { continue }
            if ($d.Name -eq 'romfs') {
                foreach ($f in @(Get-ChildItem -LiteralPath (Join-Path $d.FullName 'System\Resource') -File -Filter '*.rsizetable.zs' -ErrorAction SilentlyContinue)) { $out.Add($f) }
                continue
            }
            if ($depth -lt 3) { & $walk $d.FullName ($depth + 1) }
        }
    }
    & $walk $ModsDir 0
    return $out.ToArray()
}

# Another OOTRR release replaced the game's (an update of hookshot\OOTRR.txt): its seeds are other worlds than the
# old one's for the same seed word, and the old release's seed files do not build with the new one (OOTRR 0.6.0:
# "Seeds made with older versions will not build"). So every built seed (mods\randomizer-*\coop-seed.txt) and its
# seed file go: the game makes each one again with the new OOTRR at its next start (about a minute), so every player
# of the same kit plays the same world. Only seeds the game built (coop-rando.txt): a seed folder put in by hand (built
# with another OOTRR, or made on OOTRR's page, and copied to every player) is the player's, kept as it is. Row 474: and
# only seeds this PC can make again, its seed file in the control folder (<control>\<seed folder>.ootrr, which every
# build of the game writes): a tab-built seed copied from another PC has none, so it is kept untouched, marked
# (coop-seed-kept.txt, Get-KitStaleRandoSeeds) and said, never removed with a "makes it again" line that is false here.
# Run while the game is closed (the module step). The lines to show.
# Longshot 4 (design-v4-kit-mods P3, round 2 R2): the seeds are in the profile's mods ($ModsDir) and each one is an entry
# of Longshot's list, so $RemoveSeed (a scriptblock taking the seed folder's name, '' when gone, else why not) removes
# it with Longshot's own `mod remove` (entry and folder together); deleting the folder by hand would leave a stale entry.
# $Enemies: the same OOTRR, but its extra enemy files are others than before (Install-KitOotrr ExtraHad / Extra): the seeds
# are made again the same way, as the same worlds; a seed kept before (coop-seed-kept.txt) stays as it is.
function Remove-KitRandoSeeds([string]$ExeDir, [string]$Release, [string]$Was = '', [string]$ModsDir = '', [scriptblock]$RemoveSeed = $null, [switch]$Enemies) {
    $lines = @()
    $mods = if ($ModsDir) { $ModsDir } else { Join-Path $ExeDir 'mods' }
    $control = Join-Path $mods 'oot-remake-randomizer'
    foreach ($d in @(Get-ChildItem -LiteralPath $mods -Directory -Filter 'randomizer-*' -ErrorAction SilentlyContinue)) {
        if (-not (Test-Path -LiteralPath (Join-Path $d.FullName 'coop-seed.txt'))) { continue }
        if (-not (Test-Path -LiteralPath (Join-Path $d.FullName 'coop-rando.txt'))) { continue }   # (put in by hand)
        if ($Enemies -and (Test-Path -LiteralPath (Join-Path $d.FullName $script:KitSeedKeptFile))) { continue }
        if (-not (Test-Path -LiteralPath (Join-Path $control "$($d.Name).ootrr"))) {
            Set-KitSeedKeptMark $d.FullName
            if ($Enemies) {
                $lines += "randomizer: seed $($d.Name) kept (made with other extra enemy files, and this PC has no seed file to make it again): it may not match the other players' any more; type its seed $(Get-KitSeedWord $d.FullName) in Mods > Randomizer."
                continue
            }
            $lines += "randomizer: seed $($d.Name) kept (made with OOTRR $(if ($Was) { $Was } else { 'of before' }), and this PC has no seed file to make it again with $Release): it may not match the other players' any more; ask the host for the seed made with the new OOTRR, or type its seed $(Get-KitSeedWord $d.FullName) in Mods > Randomizer."
            continue
        }
        $notGone = ''
        if ($RemoveSeed) { $notGone = "$(& $RemoveSeed $d.Name)" }
        else { Remove-Item -LiteralPath $d.FullName -Recurse -Force -ErrorAction SilentlyContinue }
        Remove-Item -LiteralPath (Join-Path $control "$($d.Name).ootrr") -Force -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath (Join-Path $control "$($d.Name).spoiler.txt") -Force -ErrorAction SilentlyContinue
        $for = if ($Enemies) { 'the new extra enemy files' } else { "OOTRR $Release" }
        if ($notGone -or (Test-Path -LiteralPath $d.FullName)) { $lines += "randomizer: seed $($d.Name) could not be removed for $for$(if ($notGone) { " ($notGone)" })" }
        elseif ($Enemies) { $lines += "randomizer: seed $($d.Name) removed for $for`: the game makes it again at its next start (the same world)" }
        else { $lines += "randomizer: seed $($d.Name) removed for OOTRR $Release`: the game makes it again at its next start (another world: start a new save)" }
    }
    return $lines
}

# Built randomizer seeds (mods\randomizer-*\coop-seed.txt) whose size table is older than another mod's (a puppet
# pack made again): the game aborts while it loads with such a seed on, so they are built again (Update-KitRandoSeeds).
# Only seeds the game built (coop-rando.txt, its seed file kept): one put in by hand cannot be built again here, and
# the size-table merge (Invoke-KitSizeTableMerge) gives it the pack's entries instead.
# A seed the kit built again (Update-KitRandoSeeds) keeps what it was built beside, by content, in coop-seed-tables.txt
# (Get-KitSeedTablesText): it is stale only when one of those tables changed (player report 210: a size table merged
# again with the same entries, or a pack put back with an older date, made every start after a mod change a module
# step). A seed without that file (the game built it) keeps the date rule.
# Row 474: a seed the kit KEPT (coop-seed-kept.txt, Update-KitRandoSeeds / Remove-KitRandoSeeds: it could not be built
# again here, e.g. a host's tab seed copied by hand) is tried again only when the tables it was kept beside change: an
# empty note (kept this start, filled after the size-table merge by Complete-KitSeedKeptNotes) is not stale, a filled
# one is stale only when it differs from Get-KitSeedTablesText. That note wins over coop-seed-tables.txt (a copy may
# carry the other PC's).
# $ModsDir: another mods folder than <ExeDir>\mods (Longshot 4: the profile's, design-v4-kit-mods P3).
function Get-KitStaleRandoSeeds([string]$ExeDir, [string]$ModsDir = '') {
    $mods = if ($ModsDir) { $ModsDir } else { Join-Path $ExeDir 'mods' }
    $others = @(Get-KitOtherSizeTables $mods)
    if (-not $others) { return @() }
    $newest = ($others | Measure-Object -Property LastWriteTimeUtc -Maximum).Maximum
    $tables = $null
    $stale = @()
    foreach ($d in @(Get-ChildItem -LiteralPath $mods -Directory -Filter 'randomizer-*' -ErrorAction SilentlyContinue)) {
        if (-not (Test-Path -LiteralPath (Join-Path $d.FullName 'coop-seed.txt'))) { continue }
        if (-not (Test-Path -LiteralPath (Join-Path $d.FullName 'coop-rando.txt'))) { continue }   # (put in by hand)
        $kept = Join-Path $d.FullName $script:KitSeedKeptFile
        if (Test-Path -LiteralPath $kept) {
            $note = [System.IO.File]::ReadAllText($kept)
            if ($note.Length -eq 0) { continue }   # (kept this start: not stale until the merge fills the note)
            if ($null -eq $tables) { $tables = Get-KitSeedTablesText $mods }
            if ($note -cne $tables) { $stale += $d.Name }
            continue
        }
        $was = Join-Path $d.FullName 'coop-seed-tables.txt'
        if (Test-Path -LiteralPath $was) {
            if ($null -eq $tables) { $tables = Get-KitSeedTablesText $mods }
            if ([System.IO.File]::ReadAllText($was) -cne $tables) { $stale += $d.Name }
            continue
        }
        $own = @(Get-ChildItem -LiteralPath (Join-Path $d.FullName 'romfs\System\Resource') -File -Filter '*.rsizetable.zs' -ErrorAction SilentlyContinue)
        # (no table of its own: the seed's build time, coop-seed.txt, so it is not built again at every start)
        $built = if ($own) { ($own | Measure-Object -Property LastWriteTimeUtc -Minimum).Minimum } else { (Get-Item -LiteralPath (Join-Path $d.FullName 'coop-seed.txt')).LastWriteTimeUtc }
        if ($built -lt $newest) { $stale += $d.Name }
    }
    return $stale
}

# The size tables a seed is built beside (Get-KitOtherSizeTables), one "<path under mods, '/'> <sha256>" line each, in
# ordinal order. Row 522 (0.13.3/0.13.4: Start Squadala.bat built the seeds again at every pass, without end): each
# hash is of the table AS ITS MOD SHIPPED IT. merge_tables.py raises other mods' actor entries in the puppet pack's own
# table (row 506, fit_in_place) and keeps the shipped one in <mod>\_coop-size-table\; hashing the raised file made the
# seeds stale, the seeds built again held the room, the raise went, the table changed back, the seeds were stale again.
# The kept copy (merge_tables original_table) is what counts for staleness.
function Get-KitSeedTableHashFile([System.IO.FileInfo]$Table) {
    $modDir = $Table.Directory.Parent.Parent.Parent   # (<mod>\romfs\System\Resource\<table>)
    if ($modDir) {
        $keep = Join-Path $modDir.FullName '_coop-size-table'
        $kept = Join-Path $keep $Table.Name
        if ((Test-Path -LiteralPath $kept -PathType Leaf) -and (Test-Path -LiteralPath (Join-Path $keep 'merged.txt') -PathType Leaf)) { return $kept }
    }
    return $Table.FullName
}

function Get-KitSeedTablesText([string]$ModsDir) {
    $root = ([System.IO.Path]::GetFullPath($ModsDir)).TrimEnd('\') + '\'
    $rows = [string[]]@(Get-KitOtherSizeTables $ModsDir | ForEach-Object {
        "$($_.FullName.Substring($root.Length) -replace '\\', '/') $((Get-FileHash -LiteralPath (Get-KitSeedTableHashFile $_) -Algorithm SHA256).Hash.ToLowerInvariant())"
    })
    [Array]::Sort($rows, [StringComparer]::Ordinal)
    return (($rows -join "`n") + "`n")
}

# Row 474: the note in a seed folder the kit kept as it is (it could not build it again here). merge_tables.py reads it
# too (is_ours false: a kept seed is merged like a mod put in by hand). Written EMPTY where it is kept; filled with
# Get-KitSeedTablesText after the size-table merge (Complete-KitSeedKeptNotes), so it holds the tables as merged.
$script:KitSeedKeptFile = 'coop-seed-kept.txt'

function Set-KitSeedKeptMark([string]$SeedDir) {
    try { [System.IO.File]::WriteAllText((Join-Path $SeedDir $script:KitSeedKeptFile), '') } catch { }
}

# The seed's word (its coop-seed.txt line), for the lines the player reads.
function Get-KitSeedWord([string]$SeedDir) {
    $w = @(Get-Content -LiteralPath (Join-Path $SeedDir 'coop-seed.txt') -TotalCount 1 -ErrorAction SilentlyContinue)
    if ($w -and $w[0].Trim()) { return $w[0].Trim() }
    return (Split-Path -Leaf $SeedDir)
}

# The top-level "settings" value of an OOTRR seed file (coop_rando.cpp SeedSettings), or ''.
function Get-KitSeedFileSettings([string]$SeedFile) {
    try { $text = [System.IO.File]::ReadAllText($SeedFile) } catch { return '' }
    $m = [regex]::Match($text, '"settings"\s*:\s*"([^"]*)"')
    if ($m.Success) { return $m.Groups[1].Value }
    return ''
}

# The seed's OOTRR1- string, the first line of its settings.txt when that is one (coop_rando.cpp IsSettingsString), or ''.
function Get-KitSeedSettingsString([string]$SeedDir) {
    $l = @(Get-Content -LiteralPath (Join-Path $SeedDir 'settings.txt') -TotalCount 1 -ErrorAction SilentlyContinue)
    if (-not $l) { return '' }
    $s = $l[0].Trim()
    if ($s.Length -gt 5 -and $s.Length -le 30000 -and $s -cmatch '^OOTRR[A-Za-z0-9_-]+$') { return $s }
    return ''
}

# Builds the stale seeds again with the kit's OOTRR (a few seconds each), beside every other mod's size table, from
# the seed file the game kept (mods\oot-remake-randomizer\<seed folder>.ootrr): host and guest seeds alike.
# Row 474 (a host's tab seed copied by hand onto another PC was removed at every start with a false "the game builds it"
# line): coop-rando.txt alone does not mean this PC can build it again. Without the seed file here, it is made first
# from the seed's own settings.txt OOTRR1- string and seed word (coop_rando GenerateArgs) into the stage, and used only
# when it is PROVEN the same world: its "settings" value equals settings.txt's line AND its spoiler log is
# byte-identical to the folder's spoiler.txt. The old folder is swapped out safely (renamed aside, put back on any
# failure). A seed that cannot be built again here is KEPT untouched, never removed: marked (Set-KitSeedKeptMark;
# merge_tables.py then merges it like a hand-put mod, so it cannot abort the game) and said. The lines to show.
# Longshot 4 (design-v4-kit-mods P3): $ModsDir the profile's mods (the seeds and the control folder are there, each seed
# rebuilt in its own folder: its entry and switch in Longshot's list stay), $Ootrr <Squadala home>\tools\ootrr\ootrr.exe,
# and $Game the profile's game file (.nup): a v4 build leaves no romfs beside the game, and OOTRR (0.9.0+) reads the
# .nup itself (`ootrr build <seed> <game> ...`).
function Update-KitRandoSeeds([string]$ExeDir, [string]$Ootrr = '', [string]$ModsDir = '', [string]$Game = '') {
    $lines = @()
    $mods = if ($ModsDir) { $ModsDir } else { Join-Path $ExeDir 'mods' }
    $control = Join-Path $mods 'oot-remake-randomizer'
    # (-Ootrr: another OOTRR program, for the kit tests; the game's own by default)
    $ootrr = if ($Ootrr) { $Ootrr } else { Join-Path $ExeDir 'tools\ootrr\ootrr.exe' }
    $romfs = if ($Game -and (Test-Path -LiteralPath $Game -PathType Leaf)) { $Game } else {
        @((Join-Path $ExeDir 'romfs'), (Join-Path (Split-Path -Parent $ExeDir) 'romfs')) | Where-Object { Test-Path -LiteralPath (Join-Path $_ 'System') } | Select-Object -First 1
    }
    foreach ($name in @(Get-KitStaleRandoSeeds $ExeDir $mods)) {
        $seedDir = Join-Path $mods $name
        $seedFile = Join-Path $control "$name.ootrr"
        $stage = Join-Path $control '_seed-build'
        $old = Join-Path $control '_seed-old'
        $hadFile = Test-Path -LiteralPath $seedFile
        $ok = $false
        $why = ''
        if (-not (Test-Path -LiteralPath $ootrr)) { $why = 'no OOTRR here' }
        elseif (-not $romfs) { $why = 'no game files here' }
        else {
          try {
            if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
            New-Item -ItemType Directory -Force -Path $stage | Out-Null
            $ErrorActionPreference = 'Continue'
            if (-not $hadFile) {
                # (the same world first: generated into the stage, never into the control folder)
                $settings = Get-KitSeedSettingsString $seedDir
                $spoiler = Join-Path $seedDir 'spoiler.txt'
                if (-not $settings) { $why = 'no settings string in it' }
                elseif (-not (Test-Path -LiteralPath $spoiler)) { $why = 'no spoiler log in it' }
                else {
                    $genFile = Join-Path $stage "$name.ootrr"
                    $genSpoiler = Join-Path $stage "$name.spoiler.txt"
                    & $ootrr generate $settings (Get-KitSeedWord $seedDir) $genFile --spoiler $genSpoiler *> (Join-Path $control 'last-build.txt')
                    $code = $LASTEXITCODE
                    if ($code -ne 0 -or -not (Test-Path -LiteralPath $genFile) -or -not (Test-Path -LiteralPath $genSpoiler)) { $why = 'OOTRR could not make it' }
                    elseif ((Get-KitSeedFileSettings $genFile) -cne $settings -or
                            (Get-FileHash -LiteralPath $genSpoiler -Algorithm SHA256).Hash -ne (Get-FileHash -LiteralPath $spoiler -Algorithm SHA256).Hash) {
                        $why = 'not the same seed here'
                    } else {
                        New-Item -ItemType Directory -Force -Path $control | Out-Null
                        Move-Item -LiteralPath $genFile -Destination $seedFile -Force
                        Move-Item -LiteralPath $genSpoiler -Destination (Join-Path $control "$name.spoiler.txt") -Force
                    }
                }
            }
            if (-not $why) {
                $n = 0
                foreach ($t in @(Get-KitOtherSizeTables $mods)) {
                    $to = Join-Path $stage "$n\romfs\System\Resource"
                    New-Item -ItemType Directory -Force -Path $to | Out-Null
                    Copy-Item -LiteralPath $t.FullName -Destination (Join-Path $to $t.Name)
                    $n++
                }
                $extra = Get-KitExtraBehaviors $ootrr
                $extraArgs = @(if ($extra) { '--extra-behaviors', $extra })
                & $ootrr build $seedFile $romfs $stage $name --host hookshot @extraArgs *> (Join-Path $control 'last-build.txt')
                $code = $LASTEXITCODE
                $built = Join-Path $stage $name
                if ($code -eq 0 -and (Test-Path -LiteralPath (Join-Path $built 'coop-seed.txt'))) {
                    $ErrorActionPreference = 'Stop'
                    # The game's own files in the seed, which OOTRR's build does not write: the preset, and the spoiler
                    # log and settings string the players share. A seed made here just now takes them from that
                    # generate (proven the same as the folder's); one with its seed file already here keeps its own.
                    $keeps = if ($hadFile) { @('coop-rando.txt', 'spoiler.txt', 'settings.txt') } else { @('coop-rando.txt') }
                    foreach ($keep in $keeps) {
                        $from = Join-Path $seedDir $keep
                        if (Test-Path -LiteralPath $from) { Copy-Item -LiteralPath $from -Destination (Join-Path $built $keep) }
                    }
                    if (-not $hadFile) {
                        Copy-Item -LiteralPath (Join-Path $control "$name.spoiler.txt") -Destination (Join-Path $built 'spoiler.txt')
                        [System.IO.File]::WriteAllText((Join-Path $built 'settings.txt'), (Get-KitSeedFileSettings $seedFile) + "`n")
                    }
                    # (what it was built beside, by content: Get-KitStaleRandoSeeds compares it at the next start)
                    [System.IO.File]::WriteAllText((Join-Path $built 'coop-seed-tables.txt'), (Get-KitSeedTablesText $mods))
                    # Swapped safely (row 474 case C: the old folder was removed before the move, a failed move lost
                    # both): the old one aside, the new one in, the old one gone; any failure puts the old one back.
                    # Directory.Move is one rename (all or nothing): Windows PowerShell's Move-Item moves a folder
                    # file by file and leaves it split when one file is held.
                    if (Test-Path -LiteralPath $old) { Remove-Item -LiteralPath $old -Recurse -Force }
                    [System.IO.Directory]::Move($seedDir, $old)
                    $in = $false
                    try { [System.IO.Directory]::Move($built, $seedDir); $in = $true } catch { $in = Move-KitFolder $built $seedDir }
                    if ($in) {
                        Remove-Item -LiteralPath $old -Recurse -Force -ErrorAction SilentlyContinue
                        $ok = $true
                    } else {
                        if (Test-Path -LiteralPath $seedDir) { Remove-Item -LiteralPath $seedDir -Recurse -Force -ErrorAction SilentlyContinue }
                        [System.IO.Directory]::Move($old, $seedDir)
                        $why = 'it could not be put in place'
                    }
                } else { $why = 'OOTRR could not build it' }
            }
          } catch {
            $why = 'it could not be put in place'
            # (the old folder back if it was moved aside and nothing took its place)
            if (-not (Test-Path -LiteralPath $seedDir) -and (Test-Path -LiteralPath $old)) { try { [System.IO.Directory]::Move($old, $seedDir) } catch { } }
          } finally {
            $ErrorActionPreference = 'Stop'
            if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue }
          }
        }
        if ($ok) { $lines += "randomizer: seed $name built again for the new puppet pack" }
        else {
            if (-not $why) { $why = 'it could not be built' }
            Set-KitSeedKeptMark $seedDir
            $w = Get-KitSeedWord $seedDir
            $lines += "randomizer: seed $name kept as it is (it could not be built again here for the new puppet pack: $why). To play it alone: Mods > Randomizer on, type its seed $w with the same Settings. With others: the host turns Mods > Randomizer on with this seed and everyone joins."
        }
    }
    return $lines
}

# --- Puppet packs kept per what they were made for (player report 210) ---
# The pack (about 450 MB, 1 to 4 minutes to make) follows the Character Select mod's characters and the pack tool
# (Get-PuppetPackHint), so switching Character Select off on the Mods tab made it again, and switching it back on made it
# once more. Before a pack is made again, the one there is moved (same drive: no copy) into hookshot\pack-variants\<key>
# with what it was made for: the pack tool's hash and its characters (Get-KitPackCharactersKey); a start that wants a pack
# kept there moves it back. The newest $Keep stay.
function Get-KitPackKeepRoot([string]$Kit) { return (Join-Path $Kit 'hookshot\pack-variants') }

# Row 530: and whether it was made with co-op's own Characters tab (Get-KitPackNativeTab; '' for a pack that does not say).
function Get-KitPackKeepText([string]$Tool, [string]$Characters, [string]$Tab = '') {
    $t = "tool=$Tool`ncharacters=$Characters"
    if ($Tab) { $t += "`ntab=$Tab" }
    return $t
}

# Row 530: whether the pack was made for co-op's own Characters tab (build.py charsel_native_wanted, its manifest's
# "charsel_native_wanted"): 'own' (made for it), 'his' (made for Character Select's own tab), '' when the pack does not
# say (made before row 530: then only a pack that HAS the tab's files says 'own'; an empty list is also a tab that could
# not be made, so it says nothing). $Json: coop_puppet.json read.
function Get-KitPackNativeTab($Json) {
    if ($null -eq $Json) { return '' }
    if ($Json.PSObject.Properties['charsel_native_wanted']) { return $(if ($Json.charsel_native_wanted -eq $true) { 'own' } else { 'his' }) }
    if ($Json.PSObject.Properties['charsel_native'] -and @($Json.charsel_native | Where-Object { $_ }).Count) { return 'own' }
    return ''
}

# Row 530: the tab the pack at $Manifest would be made for now ('own' / 'his', Test-KitCharselNative), '' when the pack
# is not in a mods folder (nothing to compare).
function Get-KitWantedNativeTab([string]$Manifest) {
    if ($null -eq (Get-KitCharacterSelectSeen $Manifest -Folder)) { return '' }
    return $(if (Test-KitCharselNative $Manifest) { 'own' } else { 'his' })
}

# A folder moved, or copied and then removed where a move cannot (another drive). $true when done. $false, nothing
# touched, when $To is there already: Move-Item / Copy-Item -Recurse would put $From INSIDE it (and the copy's clean-up
# would remove the folder that was there); every caller removes $To first and takes $false as "not moved".
function Move-KitFolder([string]$From, [string]$To) {
    if (Test-Path -LiteralPath $To) { return $false }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $To) | Out-Null
    try { Move-Item -LiteralPath $From -Destination $To -ErrorAction Stop; return $true } catch { }
    try { Copy-Item -LiteralPath $From -Destination $To -Recurse -Force -ErrorAction Stop }
    catch { Remove-Item -LiteralPath $To -Recurse -Force -ErrorAction SilentlyContinue; return $false }
    # (the copy is whole: a source file held open must not cost the copy too, as when the catch above removed $To after
    # a half-done source removal; what is left of $From the caller removes or finds again)
    Remove-Item -LiteralPath $From -Recurse -Force -ErrorAction SilentlyContinue
    return $true
}

# fix-merge-pack-gone-0143 (row 1098, v0.14.2 with a seed on: "could not be merged with the puppet pack's rows ([Errno 2]
# ...mods\coop-puppet\romfs\RSDB\...)", then "no puppet pack at <profile>/mods/coop-puppet"): the game's own start merge
# (coop_start_merge_module.cpp -> merge_tables.py, every table read from the pack in place) and the kit's pack swaps
# (Install-SquadalaPackNew, Restore-KitPuppetPack, make-puppet-pack) were kept apart only by Test-SquadalaGameRunning,
# which sees a longshot-game process and nothing else: a merge has no file of the pack open between its reads, so a
# rename from another window went through mid-merge. Now the swap takes the SAME lock the merge holds from its first
# read to its last (merge_tables.py merge_lock: byte 0 of <temp>\coop-merge-<FNV-1a 64 of the mods folder's real path,
# lower case>.lock, held by the operating system for the process): no swap during a merge, no merge during a swap.
# The mods folder a pack folder sits in (<profile>\mods for Longshot 4; mods\contents\<title>\coop-puppet for v3).
function Get-KitModsRootOf([string]$Mod) {
    $d = $Mod.TrimEnd('\')
    while ($d) {
        if ((Split-Path -Leaf $d) -ieq 'mods') { return $d }
        $up = Split-Path -Parent $d
        if (-not $up -or $up -eq $d) { break }
        $d = $up
    }
    return (Split-Path -Parent $Mod)
}

# A path with its junctions and links followed, as Python's os.path.realpath gives it (merge_lock's key).
function Resolve-KitRealPath([string]$Path) {
    $full = [System.IO.Path]::GetFullPath($Path).TrimEnd('\')
    $parts = $full -split '\\'
    $cur = $parts[0]
    for ($i = 1; $i -lt $parts.Count; $i++) {
        if (-not $parts[$i]) { continue }
        $cur = "$cur\$($parts[$i])"
        try {
            $it = Get-Item -LiteralPath $cur -Force -ErrorAction Stop
            if ($it.LinkType -and $it.Target) {
                $t = "$(@($it.Target)[0])" -replace '^\\\\\?\\', ''
                if (-not [System.IO.Path]::IsPathRooted($t)) { $t = Join-Path (Split-Path -Parent $cur) $t }
                $cur = [System.IO.Path]::GetFullPath($t).TrimEnd('\')
            }
        } catch { }
    }
    return $cur
}

# merge_tables.py merge_lock's file for the mods folder $ModsRoot (tempfile.gettempdir: TMPDIR, TEMP, TMP).
function Get-KitMergeLockPath([string]$ModsRoot) {
    $key = (Resolve-KitRealPath $ModsRoot).Replace('/', '\').ToLowerInvariant()
    $h = [System.Numerics.BigInteger]::Parse('14695981039346656037')
    $prime = [System.Numerics.BigInteger]::Parse('1099511628211')
    $wrap = [System.Numerics.BigInteger]::Pow(2, 64)
    foreach ($b in [System.Text.Encoding]::UTF8.GetBytes($key)) {
        $low = [int]($h % 256)
        $h = (($h - $low + ($low -bxor $b)) * $prime) % $wrap
    }
    $tmp = ''
    foreach ($v in @($env:TMPDIR, $env:TEMP, $env:TMP)) { if ($v) { $tmp = $v; break } }
    if (-not $tmp) { $tmp = [System.IO.Path]::GetTempPath() }
    return (Join-Path $tmp ('coop-merge-{0:x16}.lock' -f [uint64]::Parse($h.ToString())))
}

# Takes merge_lock's lock for $ModsRoot, waiting up to $WaitMs for a merge that holds it. The held lock (give it to
# Exit-KitModsMergeLock), 'none' when no lock file can be made here (the caller goes on, as merge_lock's False), or $null
# when a merge still held it.
function Enter-KitModsMergeLock([string]$ModsRoot, [int]$WaitMs = 0) {
    try { $fs = [System.IO.File]::Open((Get-KitMergeLockPath $ModsRoot), 'OpenOrCreate', 'ReadWrite', 'ReadWrite') } catch { return 'none' }
    $until = [DateTime]::UtcNow.AddMilliseconds($WaitMs)
    while ($true) {
        try { $fs.Lock(0, 1); return $fs } catch { }
        if ([DateTime]::UtcNow -ge $until) { $fs.Dispose(); return $null }
        Start-Sleep -Milliseconds 200
    }
}
function Exit-KitModsMergeLock($Lock) {
    if ($Lock -isnot [System.IO.FileStream]) { return }
    try { $Lock.Unlock(0, 1) } catch { }
    $Lock.Dispose()
}

# $From (a whole pack) takes the place of the pack in $Mod by renames only: the one there is renamed aside first
# (_<leaf>.old beside it; a file in it held open, a game reading it -> that rename fails whole and nothing changed), $From
# goes in, and only then the one aside is kept (Save-KitPuppetPack, for its Character Select set) or removed. $From not
# going in -> the one aside is renamed back. (Was: Save-KitPuppetPack + Remove-KitFolderRetry on the pack in place, which a
# held file left half-deleted: review longshot4-install-i6 re-review 0da3a2dfe.) $true when $From is in place.
# fix-merge-pack-gone-0143: only while holding the start merge's lock (a game merging now: $false,
# $script:KitPackSwitchMerging); the put-back is tried again for 30 s, so a swap that cannot finish never leaves neither
# pack. $Accept: asked once $From is in place (it reads it where the game would); $false -> $From goes back where it came
# from and the pack before back in (no pack lost; $script:KitPackSwitchRejected).
$script:KitPackSwitchMerging = $false
$script:KitPackSwitchRejected = $false
# -NoKeep (Longshot 4, design-pack-parts-0144 phase 5): the one aside is removed, never kept (its parts are in the store).
function Switch-KitPuppetPack([string]$Kit, [string]$Mod, [string]$From, [string]$KeepRoot = '', [scriptblock]$Accept = $null, [switch]$NoKeep) {
    $script:KitPackSwitchMerging = $false
    $script:KitPackSwitchRejected = $false
    $lock = Enter-KitModsMergeLock (Get-KitModsRootOf $Mod)
    if (-not $lock) { $script:KitPackSwitchMerging = $true; return $false }
    try {
        $aside = Join-Path (Split-Path -Parent $Mod) ('_{0}.old' -f (Split-Path -Leaf $Mod))
        if (Test-Path -LiteralPath $aside) {
            Remove-Item -LiteralPath $aside -Recurse -Force -ErrorAction SilentlyContinue
            if (Test-Path -LiteralPath $aside) { return $false }
        }
        $had = Test-Path -LiteralPath $Mod
        if ($had) { try { [System.IO.Directory]::Move($Mod, $aside) } catch { return $false } }
        $in = Move-KitFolder $From $Mod
        if ($in -and $Accept -and -not (& $Accept)) {
            $script:KitPackSwitchRejected = $true
            if (Move-KitFolderRetry $Mod $From 30) { Remove-Item -LiteralPath $Mod -Recurse -Force -ErrorAction SilentlyContinue }
            $in = $false
        }
        if (-not $in) {
            if ($had) { [void](Move-KitFolderRetry $aside $Mod 30) }
            return $false
        }
        if ($had) {
            if (-not $NoKeep) { [void](Save-KitPuppetPack $Kit $aside 2 $KeepRoot -NoLock) }
            if (Test-Path -LiteralPath $aside) { Remove-Item -LiteralPath $aside -Recurse -Force -ErrorAction SilentlyContinue }
        }
        return $true
    } finally { Exit-KitModsMergeLock $lock }
}

# Keeps the pack in $Mod (its coop_puppet.json says what it was made for) before it is made again: moved out, so $Mod is
# gone afterwards. Only a whole pack (Get-KitPuppetPackGaps finds nothing missing). Returns its keep folder, or ''.
# $KeepRoot: where the kept packs go ('' = the kit's, Get-KitPackKeepRoot; Longshot 4: <Squadala home>\pack\variants).
# fix-merge-pack-gone-0143: the pack in place moves out only under the start merge's lock (Switch-KitPuppetPack; -NoLock:
# its own folder set aside, already under it): a game merging now keeps it, '' (not kept).
function Save-KitPuppetPack([string]$Kit, [string]$Mod, [int]$Keep = 2, [string]$KeepRoot = '', [switch]$NoLock) {
    $manifest = Join-Path $Mod 'coop_puppet.json'
    if (-not (Test-Path -LiteralPath $manifest)) { return '' }
    if (-not $NoLock) {
        $lock = Enter-KitModsMergeLock (Get-KitModsRootOf $Mod)
        if (-not $lock) { return '' }
        try { return (Save-KitPuppetPack $Kit $Mod $Keep $KeepRoot -NoLock) } finally { Exit-KitModsMergeLock $lock }
    }
    try { $json = [System.IO.File]::ReadAllText($manifest) | ConvertFrom-Json -ErrorAction Stop } catch { return '' }
    if (-not $json.tool_sha256 -or $json.sound -ne $true -or @(Get-KitPuppetPackGaps $manifest $json).Count) { return '' }
    $text = Get-KitPackKeepText $json.tool_sha256 (Get-KitPackCharactersKey $json) (Get-KitPackNativeTab $json)
    $root = if ($KeepRoot) { $KeepRoot } else { Get-KitPackKeepRoot $Kit }
    $dir = Join-Path $root (Get-KitVariantKey $text)
    if (Test-Path -LiteralPath $dir) { Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction SilentlyContinue }
    if (-not (Move-KitFolder $Mod (Join-Path $dir 'coop-puppet'))) { return '' }
    [System.IO.File]::WriteAllText((Join-Path $dir 'key.txt'), $text)
    $all = @(Get-ChildItem -LiteralPath $root -Directory -ErrorAction SilentlyContinue | Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'key.txt') } |
        Sort-Object { (Get-Item -LiteralPath (Join-Path $_.FullName 'key.txt')).LastWriteTimeUtc } -Descending)
    $all | Select-Object -Skip ([Math]::Max(1, $Keep)) | Remove-Item -Recurse -Force -ErrorAction SilentlyContinue
    return $dir
}

# A puppet pack to make (again) before the game starts: none there, or one Get-PuppetPackHint calls old (no sound,
# no tunics, another pack tool). Without it the other players cannot be shown (a player report: "in game but we
# can't see each other"), so the launchers make it themselves, for the emulator and Hookshot alike.
function Test-KitPuppetPackStale([string]$Manifest, [string]$ToolDir) {
    if (-not (Test-Path -LiteralPath $Manifest)) { return $true }
    return [bool](Get-PuppetPackHint $Manifest $ToolDir)
}

# The UDP port check-hosting.cmd checks: the one this kit's server listens on when it is running (Host.bat or
# Host-Hookshot.bat), else the port of the coop.ini written last (the emulator's or the Hookshot game's: Host-Hookshot.bat
# writes only the latter), else $Default.
function Get-KitHostPort([string]$Kit, [int[]]$Listening, [int]$Default) {
    $inis = @((Join-Path $Kit 'emulator\user\config\coop.ini'))
    $exe = Get-KitHookshotExe (Get-KitHookshotGame $Kit)
    if ($exe) { $inis += (Join-Path (Split-Path -Parent $exe) 'coop.ini') }
    $known = @()
    foreach ($i in $inis) {
        if (-not (Test-Path -LiteralPath $i)) { continue }
        $p = (Read-CoopIni $i).port
        if ($p -match '^\d{1,5}$') { $known += [pscustomobject]@{ Port = [int]$p; Time = (Get-Item -LiteralPath $i).LastWriteTimeUtc } }
    }
    foreach ($k in $known) { if ($Listening -contains $k.Port) { return $k.Port } }
    if (@($Listening).Count -eq 1) { return [int]@($Listening)[0] }
    $newest = $known | Sort-Object Time -Descending | Select-Object -First 1
    if ($newest) { return $newest.Port }
    return $Default
}

# How to make the puppet pack again. A Hookshot-only kit has no make-puppet-pack.cmd: its launcher's build step
# makes the pack (play.ps1 sets this there).
$script:KitPackRemake = 'Run make-puppet-pack.cmd again.'
# Your own Link's green tile copy every tunic pack has (tools/puppet_pack build.py write_tunics); the module looks for it
# (hookshot/src/coop_look_live.cpp, "older than this module"). Linux: longshot-install.sh squadala_pack_gap.
$script:KitPackOwnGreen = 'coop_self\green.Angin_Tile_S_Alb.bntx.zs'

# The files a puppet pack's manifest ($Json, coop_puppet.json read) names that are not there: look_files (beside the
# manifest: coop_look\<colour>.bin, coop_look\gear.bin) and each tunic's files (in its romfs\). Relative paths, the
# manifest's own spelling; @() when all are there. Never throws.
function Get-KitPuppetPackGaps([string]$Manifest, $Json) {
    $out = @()
    try {
        $dir = Split-Path -Parent $Manifest
        $romfs = Join-Path $dir 'romfs'
        if ($Json.look_files) {
            foreach ($p in $Json.look_files.PSObject.Properties) {
                $rel = "$($p.Value)"
                if ($rel -and -not (Test-Path -LiteralPath (Join-Path $dir $rel) -PathType Leaf)) { $out += $rel }
            }
        }
        if ($Json.tunics) {
            foreach ($p in $Json.tunics.PSObject.Properties) {
                foreach ($rel in @($p.Value)) {
                    if ($rel -and -not (Test-Path -LiteralPath (Join-Path $romfs "$rel") -PathType Leaf)) { $out += "romfs/$rel" }
                }
            }
        }
    } catch { }
    return $out
}

# Row 489: the pack was made but its voice step made no voices (coop_puppet.json characters.barslist.voices_made false),
# so Character Select's characters are silent. One line saying why, or nothing; no numpy is by design and says nothing.
# Never a reason to make the pack again by itself (Get-PuppetPackHint is: this would make it on every start).
function Get-PuppetPackVoiceNote([string]$Manifest) {
    try {
        $json = [System.IO.File]::ReadAllText($Manifest) | ConvertFrom-Json -ErrorAction Stop
        $bl = if ($json.characters) { $json.characters.barslist } else { $null }
        if (-not $bl -or $bl.voices_made -ne $false -or $bl.voices_no_numpy -eq $true) { return '' }
        $why = if ("$($bl.voices_why)") { "$($bl.voices_why)" } else { 'no reason given' }
        return "Character Select's characters are silent: $why. Run make-puppet-pack.cmd again; if it stays, send a problem report."
    } catch { return '' }
}

function Get-PuppetPackHint([string]$Manifest, [string]$ToolDir) {
    try {
        $json = [System.IO.File]::ReadAllText($Manifest) | ConvertFrom-Json -ErrorAction Stop
        if ($json.sound -ne $true) {
            return "Puppet pack: made without the other players' sounds. $script:KitPackRemake to hear their footsteps, sword and voice."
        }
        # No tunic models (a pack from before the colours, or a game without the
        # tunic textures): every other player shows in the green tunic (#202).
        $tunics = $json.tunics
        if ($json.tunics_off -ne $true -and (-not $tunics -or @($tunics.PSObject.Properties).Count -eq 0)) {
            return "Puppet pack: made without the tunic colours, so the other players show in green. $script:KitPackRemake"
        }
        # Files the manifest names but are gone (a pack tool stopped half way, antivirus, a hand-copied pack): the
        # look files (coop_look\gear.bin, a colour's .bin) or a tunic's textures. The puppets need them (pack-retry).
        $gaps = @(Get-KitPuppetPackGaps $Manifest $json)
        if ($gaps) {
            return "Puppet pack: incomplete ($($gaps[0]) is missing$(if ($gaps.Count -gt 1) { " and $($gaps.Count - 1) more" })). $script:KitPackRemake"
        }
        # The Character Select mod's sound lists changed since the pack was made (an update or a reinstall with the
        # same characters): the pack's copy (the mod's lists plus each puppet's own, tools/puppet_pack
        # character_voices) replaces the mod's, so it would hide the new one.
        $bl = if ($json.characters) { $json.characters.barslist } else { $null }
        if ($bl -and $bl.file -and $bl.sha256 -and
            (Get-KitCharacterSelectFileHash $Manifest "$($json.characters.mod)" "$($bl.file)") -ne "$($bl.sha256)".ToLowerInvariant()) {
            return "Puppet pack: made with other Character Select voices than the ones now in mods. $script:KitPackRemake"
        }
        # The Character Select mod put in, replaced or taken out since the pack was made (Install-KitCharacterSelect):
        # the pack's character puppets follow the mod's characters.json (tools/puppet_pack find_characters).
        $cs = Get-KitCharacterSelectSeen $Manifest
        if ($null -ne $cs) {
            $packedKey = Get-KitPackCharactersKey $json
            if ($packedKey -ne $cs) {
                return "Puppet pack: made $(if ($cs) { 'without the Character Select characters now in mods' } else { 'with a Character Select mod that is not in mods any more' }). $script:KitPackRemake"
            }
        }
        # Row 530: the Characters tab the pack was made for is not the one wanted now. Character Select put in with only
        # his default part (no NPC models: the characters key above stays '' both ways) brings his own tab and code, so
        # the pack must leave co-op's own out (build.py charsel_native_wanted); a pack made before he came kept its tab's
        # files (its saved values list adds his values too: merge_tables.py refused both lists, "room twice"). And the
        # other way: he is gone or switched off, so co-op's own tab is wanted and the pack has none.
        $packTab = Get-KitPackNativeTab $json
        $wantTab = Get-KitWantedNativeTab $Manifest
        if ($packTab -and $wantTab -and $packTab -ne $wantTab) {
            return "Puppet pack: made $(if ($packTab -eq 'own') { "with co-op's own Characters tab while Character Select's own is in mods now" } else { "for Character Select's Characters tab, which is not in mods any more" }). $script:KitPackRemake"
        }
        # A pack made with lifting (0.13.0 rc1's kit, --puppet-liftable) while the kit's command no longer asks for it: in
        # it the game never makes another player's young Link (puppets-missing-0121), so it is made again.
        if ($json.liftable -eq $true -and -not (@(Get-KitPackArgs '' '' '') -like '--puppet-liftable*')) {
            return "Puppet pack: made with lifting on, so other players' young Link did not show. $script:KitPackRemake"
        }
        # design-custom-models-0145: a model put into, changed in or taken out of <profile>\coop-models since.
        $models = Get-KitCoopModelsKey (Get-KitPackProfileDir (Split-Path -Parent $Manifest))
        if ("$($json.models_key)" -ne $models) {
            return "Puppet pack: made with other custom models than the ones in coop-models now. $script:KitPackRemake"
        }
        $tool = Get-PuppetToolHash $ToolDir
        if ($tool -and $json.tool_sha256 -and $json.tool_sha256 -ne $tool) {
            return "Puppet pack: made by another version of the pack tool. $script:KitPackRemake (for the latest puppet fixes)"
        }
        # (a pack from before the tool hash: made by an older tool, so without the newer fixes, e.g. 0.11.1's colours)
        if ($tool -and -not $json.tool_sha256) {
            return "Puppet pack: made by an older version of the pack tool. $script:KitPackRemake (for the latest puppet fixes)"
        }
        # fix-pack-stale-why-0144: a tunic pack without your own Link's green copies (packs before npc-colour) is one the
        # module calls "older than this module": your tunic colour never changes in the game. Made again, with or without the tool.
        # Only when the pack has a green tunic: the tool writes the own green copy with it, so a pack made without green never loops.
        if ($json.tunics -and $json.tunics.PSObject.Properties['green'] -and -not (Test-Path -LiteralPath (Join-Path (Split-Path -Parent $Manifest) $script:KitPackOwnGreen) -PathType Leaf)) {
            return "Puppet pack: older than this module (no own green tunic copies, $script:KitPackOwnGreen). $script:KitPackRemake"
        }
        # design-trial-hud-icons-0152 phase 2: the pack tool writes "hud_icons" (the Trial HUD's pick icons it made, 0 when
        # it made none) into every pack; a manifest without the key is from an older tool, so the Trial HUD shows names
        # only. Made again, with or without the tool. Only the key counts, never the icon files (0 made never loops).
        if ($null -eq $json.PSObject.Properties['hud_icons']) {
            return "Puppet pack: older than this module (no Trial HUD icons). $script:KitPackRemake"
        }
    } catch {
        return "Puppet pack: coop_puppet.json could not be read. $script:KitPackRemake"
    }
}

# --- A Longshot the player built themselves (kit-friction) ---------------------------------------
# The kit never plays a Longshot the player built: co-op needs its own build of the Longshot release in hookshot\PIN with
# co-op's patches in its source. But such a game folder gives two things: its saves (copied into the co-op game), and,
# through its builder's home, Longshot's own downloads (the same tool zips, by SHA-256) and, when it is the same release,
# its compiled objects (Longshot keys each by its source, flags and headers, never by folder: a copy can only hit or miss).
# Nothing is ever written into the player's folders: everything is copied out.

# The folder the game's image.bin is in (its saves are in user\ beside it): <game>\bin (a builder's game folder, its
# launcher longshot.exe on top) or <game>. '' when $Folder is no Longshot game.
function Get-KitLongshotImageDir([string]$Folder) {
    # (row 505: hookshot\longshot-folder.txt remembers it; on a drive that is gone now it is no game, never a throw)
    if (-not $Folder -or -not (Test-KitPathDrive $Folder)) { return '' }
    foreach ($d in (Join-KitPath $Folder 'bin'), $Folder) {
        if (Test-Path -LiteralPath (Join-KitPath $d 'image.bin')) { return $d }
    }
    return ''
}

# --- Downloads with retries, curl.exe and the co-op mirror (kit-mirror, 0.11.1) ------------------------------------
# Players saw "The underlying connection was closed: An unexpected error occurred on a send." from git.magicbean.dev
# (intermittent, some regions; most often an antivirus that scans HTTPS, a VPN or a proxy). Each download now gets
# several tries, then Windows' own curl.exe, then the co-op mirror (a GitHub release with the same pinned files), and
# every file is checked against the SHA-256 the kit pins: a file that differs is deleted, never used.

# The TLS versions this .NET knows besides what Windows enables (Tls13 only where the enum has it: .NET 4.8 on new Windows).
function Set-KitTls {
    $p = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    if ([Enum]::GetNames([Net.SecurityProtocolType]) -contains 'Tls13') { $p = $p -bor [Net.SecurityProtocolType]'Tls13' }
    [Net.ServicePointManager]::SecurityProtocol = $p
}

# One try of one URL into $Out: 'web' = Invoke-WebRequest, 'curl' = Windows' curl.exe (Windows 10 1803 and newer; its
# own connection code, and --ssl-no-revoke gets past the revocation check an HTTPS-scanning antivirus breaks; the
# SHA-256 check still decides). Throws with the reason. OOT_COOP_TEST_BLOCK_HOST (tests only): hosts matching that
# regex fail as if blocked. (curl -g: a URL's [ ] { } are never globbed. Invoke-WebRequest -OutFile reads [ ] in a
# path as wildcards in PowerShell 5.1, so a kit folder with them gets the file under a plain name in TEMP first.)
function Invoke-KitFetch([string]$Url, [string]$Out, [string]$Method) {
    $h = Get-KitUrlHost $Url
    if ($env:OOT_COOP_TEST_BLOCK_HOST -and $h -match $env:OOT_COOP_TEST_BLOCK_HOST) { throw "$h is blocked (test)" }
    if ($Method -eq 'curl') {
        $curl = Join-Path $env:SystemRoot 'System32\curl.exe'
        if (-not (Test-Path -LiteralPath $curl)) { throw 'this Windows has no curl.exe' }
        $ErrorActionPreference = 'Continue'   # (curl's error line on stderr is the reason, not a stop)
        # (stall mode: give up after StallSec without data and go on from what $Out has; Get-KitDownload does the retries)
        $more = if ($script:KitFetchStallSec -gt 0) { @('--speed-limit', '1', '--speed-time', "$($script:KitFetchStallSec)", '-C', '-') } else { @('--retry', '2') }
        $err = & $curl -fsSLg --ssl-no-revoke --connect-timeout 30 @more -o $Out $Url 2>&1
        if ($LASTEXITCODE -ne 0) {
            $why = "curl.exe: $(("$err" -replace '\s+', ' ').Trim()) (exit $LASTEXITCODE)"
            # (stall mode: 416 = the .part is as long as the file already, but it was not the right file (Get-KitDownload
            # takes a right one without a try): start it again, or every try asks for the same range past the end)
            if ($script:KitFetchStallSec -gt 0 -and $why -match '\b416\b') { Remove-Item -LiteralPath $Out -Force -ErrorAction SilentlyContinue; $why += ' (the .part was whole but wrong: the next try starts again)' }
            throw $why
        }
    } elseif ($script:KitFetchStallSec -gt 0 -and $Url -match '^https?://') {
        Invoke-KitStreamFetch $Url $Out $script:KitFetchStallSec
    } else {
        if ($Out -notmatch '[\[\]]') { Invoke-WebRequest -Uri $Url -OutFile $Out -UseBasicParsing; return }
        $plain = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-dl-' + [Guid]::NewGuid().ToString('N') + '.part')
        try {
            Invoke-WebRequest -Uri $Url -OutFile $plain -UseBasicParsing
            Move-Item -LiteralPath $plain -Destination $Out -Force
        } finally { Remove-Item -LiteralPath $plain -Force -ErrorAction SilentlyContinue }
    }
}

# Stall mode (0 = off, the kits' default; mirror_longshot.ps1 turns it on): a try that gets no data for this many
# seconds fails (Invoke-WebRequest and curl.exe can otherwise wait forever on a stuck connection), the .part file
# grows as the bytes come and is kept between tries, so the next try asks only for the rest (HTTP Range; curl -C -),
# and a big download prints how far it is every 15 s. The SHA-256 check at the end still decides.
$script:KitFetchStallSec = 0

# Invoke-KitStreamFetch URL OUT STALLSEC: stall mode's Invoke-WebRequest. Appends to OUT when the server answers a
# Range request with 206, starts OUT again on a 200. Throws on StallSec without data or a short body.
function Invoke-KitStreamFetch([string]$Url, [string]$Out, [int]$StallSec) {
    $have = [long]0
    if (Test-Path -LiteralPath $Out) { $have = (Get-Item -LiteralPath $Out).Length }
    $req = [Net.HttpWebRequest][Net.WebRequest]::Create($Url)
    $req.Timeout = $StallSec * 1000; $req.ReadWriteTimeout = $StallSec * 1000
    $req.UserAgent = 'oot-coop-kit'
    if ($have -gt 0) { $req.AddRange($have) }
    try { $resp = $req.GetResponse() }
    catch [Net.WebException] {
        # (416: the .part is as long as the file already, but it was not the right file (Get-KitDownload takes a right
        # one without a try): start it again, or every try asks for the same range past the end)
        $r = $_.Exception.Response
        if ($have -gt 0 -and $r -and [int]$r.StatusCode -eq 416) {
            Remove-Item -LiteralPath $Out -Force -ErrorAction SilentlyContinue
            throw "HTTP 416: the .part was whole but wrong: the next try starts again"
        }
        throw
    }
    try {
        $append = $have -gt 0 -and [int]$resp.StatusCode -eq 206
        if (-not $append) { $have = 0 }
        $total = if ($resp.ContentLength -ge 0) { $have + $resp.ContentLength } else { -1 }
        $in = $resp.GetResponseStream()
        $fs = [IO.File]::Open($Out, $(if ($append) { [IO.FileMode]::Append } else { [IO.FileMode]::Create }), [IO.FileAccess]::Write, [IO.FileShare]::Read)
        $got = $have
        try {
            $buf = New-Object byte[] 65536
            $clock = [Diagnostics.Stopwatch]::StartNew(); $shown = 0.0
            $name = (Split-Path -Leaf $Out) -replace '\.part$', ''
            if ($append) { Write-Host "  $name`: going on from $([math]::Round($have / 1MB, 1)) MB" }
            while (($n = $in.Read($buf, 0, $buf.Length)) -gt 0) {
                $fs.Write($buf, 0, $n); $got += $n
                $s = $clock.Elapsed.TotalSeconds
                if ($s - $shown -ge 15) {
                    $shown = $s; $fs.Flush()
                    $of = if ($total -ge 0) { " of $([math]::Round($total / 1MB, 1))" } else { '' }
                    Write-Host "  $name`: $([math]::Round($got / 1MB, 1))$of MB ($([int](($got - $have) / 1KB / $s)) KB/s)"
                }
            }
        } finally { $fs.Dispose(); $in.Dispose() }
        if ($total -ge 0 -and $got -lt $total) { throw "the connection ended at $got of $total bytes" }
    } finally { $resp.Close() }
}

function Get-KitUrlHost([string]$Url) { if ($Url -match '^[a-z]+://([^/:]*)') { if ($Matches[1]) { $Matches[1] } else { 'this PC' } } else { $Url } }

# An answer that will not change on a retry: HTTP 404 or 410 (Invoke-WebRequest), or curl.exe's "error: 404"/"410".
function Test-KitGoneError([Exception]$E) {
    $r = $E.Response
    if ($r -and $r.PSObject.Properties['StatusCode']) { return [int]$r.StatusCode -in 404, 410 }
    return $E.Message -match '^curl\.exe: .*error: (404|410)\b'
}

# Hosts that failed every try once in this run: later downloads give them one try (no wait), not the whole round.
# (Not for the mirror: it is the last place to try, and shares github.com with tools.lock's upstream URLs.)
$script:KitBadHosts = @{}

# Get-KitDownload URLS TO SHA256 [MIRRORS]: $To, checked against $Sha256 (required: nothing unverified is kept). Each
# URL, then each mirror URL, gets $Tries tries with Invoke-WebRequest ($Wait, then twice as long, between them) and
# then one with curl.exe. A file with another SHA-256 is deleted and the next URL tried. Returns '' when $To is there
# and right, else what failed, host by host ("git.magicbean.dev: <reason>; github.com: <reason>").
# (fix-kit-download-part-race-0151, row 1942 "Cannot find path ...\downloads\tools-v3.2.0.lock.part"): two windows that
# fetch the same file (two Squadala kits started at once, an old and a new one, or make-puppet-pack beside a start) shared
# ONE <To>.part, and one deleted or moved it while the other hashed or moved it. Each process now fetches into its own
# <To>.<pid>.part (stall mode keeps <To>.part: mirror_longshot.ps1 is one process that goes on from it across runs), a
# .part that is gone after a try is a failed try, and a $To that another window has put in place with the pinned
# SHA-256 is taken (''). The .part files of processes that are gone are removed.
function Test-KitFileSha([string]$Path, [string]$Sha256) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $false }
    try { return (Get-FileHash -LiteralPath $Path -Algorithm SHA256 -ErrorAction Stop).Hash.ToLowerInvariant() -eq $Sha256 } catch { return $false }
}
function Remove-KitDeadParts([string]$To) {
    $dir = Split-Path -Parent $To
    $leaf = Split-Path -Leaf $To
    $own = '^' + [regex]::Escape($leaf) + '\.(\d+)\.part$'
    foreach ($f in @(Get-ChildItem -LiteralPath $dir -File -ErrorAction SilentlyContinue | Where-Object { $_.Name.StartsWith("$leaf.", [StringComparison]::OrdinalIgnoreCase) -and $_.Name.EndsWith('.part', [StringComparison]::OrdinalIgnoreCase) })) {
        if ($f.Name -match $own) {
            $id = [int]$Matches[1]
            if ($id -eq $PID -or (Get-Process -Id $id -ErrorAction SilentlyContinue)) { continue }
        } elseif ($f.Name -ieq "$leaf.part") {
            # (the shared name of kits before 0.15.1: a window of such a kit may still be filling it)
            if ($f.LastWriteTimeUtc -gt [DateTime]::UtcNow.AddHours(-1)) { continue }
        } else { continue }
        Remove-Item -LiteralPath $f.FullName -Force -ErrorAction SilentlyContinue
    }
}

function Get-KitDownload([string[]]$Urls, [string]$To, [string]$Sha256, [string[]]$Mirrors = @(), [int]$Tries = 4, [double]$Wait = 2) {
    if ($Sha256 -notmatch '^[0-9a-fA-F]{64}$') { return "no SHA-256 to check $(Split-Path -Leaf $To) against" }
    $Sha256 = $Sha256.ToLowerInvariant()
    if (Test-KitFileSha $To $Sha256) { return '' }
    Write-Host "  downloading $(Split-Path -Leaf $To) ..."
    $stall = $script:KitFetchStallSec -gt 0
    $part = if ($stall) { "$To.part" } else { "$To.$PID.part" }
    if (-not $stall) { Remove-KitDeadParts $To }
    $failed = @()
    $mirrorSet = @($Mirrors | Where-Object { $_ })
    foreach ($url in @(@($Urls) + $mirrorSet | Where-Object { $_ })) {
        $h = Get-KitUrlHost $url
        if ($mirrorSet -contains $url) { Write-Host "  trying the co-op mirror ($h) ..." }
        $bad = $script:KitBadHosts[$h] -and $mirrorSet -notcontains $url
        $n = if ($bad) { 1 } else { [Math]::Max(1, $Tries) }
        $methods = @(@('web') * $n)
        if (-not $bad) { $methods += 'curl' }
        $got = $false; $gone = $false; $why = ''; $delay = $Wait
        for ($i = 0; $i -lt $methods.Count -and -not $got; $i++) {
            # (another window got the same file meanwhile: it is taken, no more tries)
            if ($i -gt 0 -and (Test-KitFileSha $To $Sha256)) { Remove-Item -LiteralPath $part -Force -ErrorAction SilentlyContinue; return '' }
            if ($stall) {
                # (stall mode: the next try goes on from the .part; one that is whole already needs no try: a server
                # answers a Range past the end with 416)
                if (Test-KitFileSha $part $Sha256) { $got = $true; break }
            } else { Remove-Item -LiteralPath $part -Force -ErrorAction SilentlyContinue }
            $resumed = $stall -and (Test-Path -LiteralPath $part)
            try {
                Invoke-KitFetch $url $part $methods[$i]; $got = $true
                # (a try that "worked" but left no file: an antivirus took it, or an empty answer: a failed try)
                if (-not (Test-Path -LiteralPath $part -PathType Leaf)) { $got = $false; throw 'the downloaded file was gone before it could be checked' }
                # (stall mode: a try that went on from a .part and ends with another SHA-256 had a wrong start (curl.exe
                # -C - even takes a 416 for "whole already"): throw the .part away and try again from 0)
                if ($resumed -and -not (Test-KitFileSha $part $Sha256)) {
                    $got = $false; Remove-Item -LiteralPath $part -Force -ErrorAction SilentlyContinue
                    throw 'the file it went on from was not the pinned one: starting it again'
                }
            }
            catch {
                $why = $_.Exception.Message
                # (the server answered "not there": no use asking it again, and the host itself works)
                if (Test-KitGoneError $_.Exception) { $gone = $true; break }
                if ($i + 1 -lt $methods.Count) {
                    $next = if ($methods[$i + 1] -eq 'curl') { "trying with curl.exe" } else { "try $($i + 2) of $n in $delay s" }
                    Write-Host "  $h failed: $why ($next)" -ForegroundColor Yellow
                    if ($methods[$i + 1] -eq 'web' -and $delay -gt 0) { Start-Sleep -Milliseconds ([int]($delay * 1000)); $delay *= 2 }
                }
            }
        }
        if (-not $got) {
            if (-not $stall) { Remove-Item -LiteralPath $part -Force -ErrorAction SilentlyContinue }
            if (Test-KitFileSha $To $Sha256) { return '' }
            if (-not $gone) { $script:KitBadHosts[$h] = $true }
            $failed += "${h}: $why"; continue
        }
        if (-not (Test-KitFileSha $part $Sha256)) {
            $there = Test-Path -LiteralPath $part -PathType Leaf
            Remove-Item -LiteralPath $part -Force -ErrorAction SilentlyContinue
            if (Test-KitFileSha $To $Sha256) { return '' }
            $failed += if ($there) { "${h}: the file it gave is not the one this kit pins (SHA-256 differs)" } else { "${h}: the downloaded file was gone before it could be checked" }
            continue
        }
        try { Move-Item -LiteralPath $part -Destination $To -Force -ErrorAction Stop }
        catch {
            $moveWhy = $_.Exception.Message
            Remove-Item -LiteralPath $part -Force -ErrorAction SilentlyContinue
            # (another window put the same file in place first, or holds it open while reading it: that one is right)
            if (Test-KitFileSha $To $Sha256) { return '' }
            $failed += "${h}: it could not be put in place ($moveWhy)"; continue
        }
        if ($failed) { Write-Host "  got it from $h" -ForegroundColor Green }
        return ''
    }
    if (Test-KitFileSha $To $Sha256) { return '' }
    return ($failed -join '; ')
}

# design-custom-models-0145 phase 1: installed custom models. One folder = one model in <profile>\coop-models (never in
# mods: there it would replace Link for everyone). Each becomes a skin of the pack, made on this PC (build.py --skin
# ID=FOLDER; the checks K1-K10 are the pack tool's, tools\puppet_pack\coop_models.py, and a refused model is left out
# alone with its line). The id: coop-model.json's "id" when it is 1-20 letters/digits, else the folder's name cut to
# them. At most $script:KitCoopModelsMax, by id; a second folder with an id already taken is left out. Nothing is ever
# downloaded: another player's model shows only when this PC has the same files (the same hash).
$script:KitCoopModelsMax = 8
function Get-KitCoopModelsDir([string]$ProfileDir) {
    if (-not $ProfileDir) { return '' }
    return (Join-Path $ProfileDir 'coop-models')
}

function Get-KitCoopModelId([string]$Folder) {
    $meta = Join-Path $Folder 'coop-model.json'
    if (Test-Path -LiteralPath $meta -PathType Leaf) {
        try {
            $id = "$(([System.IO.File]::ReadAllText($meta) | ConvertFrom-Json -ErrorAction Stop).id)"
            if ($id -cmatch '^[A-Za-z0-9]{1,20}$') { return $id }
        } catch { }
    }
    $id = ((Split-Path -Leaf $Folder) -replace '[^A-Za-z0-9]', '')
    if ($id.Length -gt 20) { $id = $id.Substring(0, 20) }
    return $id
}

# [{ Id; Folder }] of the installed models, sorted by id (case-blind), at most $script:KitCoopModelsMax.
function Get-KitCoopModels([string]$ProfileDir) {
    $dir = Get-KitCoopModelsDir $ProfileDir
    if (-not $dir -or -not (Test-Path -LiteralPath $dir -PathType Container)) { return @() }
    $seen = @{}
    $out = @()
    $folders = @(Get-ChildItem -LiteralPath $dir -Directory -ErrorAction SilentlyContinue |
        Where-Object { -not ($_.Attributes -band [System.IO.FileAttributes]::ReparsePoint) -and $_.Name -notlike '_*' })
    $rows = @(foreach ($f in $folders) { [pscustomobject]@{ Id = (Get-KitCoopModelId $f.FullName); Folder = $f.FullName } })
    foreach ($r in @($rows | Where-Object { $_.Id } | Sort-Object { $_.Id.ToLowerInvariant() }, Folder)) {
        $k = $r.Id.ToLowerInvariant()
        if ($seen.ContainsKey($k)) { continue }
        $seen[$k] = $true
        $out += $r
        if ($out.Count -ge $script:KitCoopModelsMax) { break }
    }
    return $out
}

# The installed models' key (each id, file path, size and write time): another key makes the pack again
# (Get-PuppetPackHint, coop_puppet.json "models_key"). '' with none.
function Get-KitCoopModelsKey([string]$ProfileDir) {
    $models = @(Get-KitCoopModels $ProfileDir)
    if (-not $models) { return '' }
    $lines = foreach ($m in $models) {
        "model|$($m.Id)"
        foreach ($f in @(Get-ChildItem -LiteralPath $m.Folder -Recurse -File -ErrorAction SilentlyContinue | Sort-Object FullName)) {
            "$($f.FullName.Substring($m.Folder.Length).ToLowerInvariant())|$($f.Length)|$($f.LastWriteTimeUtc.Ticks)"
        }
    }
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $bytes = $sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes(($lines -join "`n")))
        return (($bytes | ForEach-Object { $_.ToString('x2') }) -join '')
    } finally { $sha.Dispose() }
}

# The profile folder of a pack folder (<profile>\mods\coop-puppet or _coop-puppet.new): '' when that is no folder.
function Get-KitPackProfileDir([string]$PackDir) {
    if (-not $PackDir) { return '' }
    $mods = Split-Path -Parent $PackDir
    if (-not $mods -or (Split-Path -Leaf $mods) -ne 'mods') { return '' }
    return (Split-Path -Parent $mods)
}

# The pack command's model arguments: --skin ID=FOLDER per installed model and --models-key; none without models.
function Get-KitCoopModelArgs([string]$ProfileDir) {
    $models = @(Get-KitCoopModels $ProfileDir)
    if (-not $models) { return @() }
    $a = @()
    foreach ($m in $models) { $a += @('--skin', "$($m.Id)=$($m.Folder)") }
    return ($a + @('--models-key', (Get-KitCoopModelsKey $ProfileDir)))
}

# design-custom-models-0145 phase 2: your own Link in the model you wear. The pack made each model's own Player pack
# per age (coop_puppet.json skins[].self_files: {romfs path: file beside the pack}); the one you wear is put over
# romfs\Pack\Actor\Player_<Age>.pack.zs for you only, as your own tunic is (Set-KitSelfTunic). What was there before
# (the pack's own liftable Player_Child, or nothing) is kept in coop_skin_self\_base and put back when you wear Link
# again. Phase 3: a model's tunics too (self_files Pack/Actor/Armor_<Age>_<name>.pack.zs, the game's tunic naming the
# model's), kept and put back the same way; and its swords and shields (design-model-folder-weapons-0152:
# Pack/Actor/Weapon_Sword_*, Weapon_Shield_*).
# PouchPlayer_<Age>: the pause menu's own Link, an actor beside Player_<Age> (without it the menu showed Link while the
# world showed the model). Returns the files put in.
function Set-KitSelfModel([string]$PackDir, [string]$Id) {
    $romfs = Join-Path $PackDir 'romfs'
    $base = Join-Path $PackDir 'coop_skin_self\_base'
    $put = [ordered]@{}
    if ($Id) {
        try {
            $json = [System.IO.File]::ReadAllText((Join-Path $PackDir 'coop_puppet.json')) | ConvertFrom-Json -ErrorAction Stop
            foreach ($s in @($json.skins)) {
                if ("$($s.id)" -ine $Id -or -not $s.self_files) { continue }
                foreach ($f in $s.self_files.PSObject.Properties) {
                    if ($f.Name -match '^Pack/Actor/((Pouch)?Player_(Adult|Child)|Armor_(Adult|Child)_[A-Za-z0-9_]+|Weapon_(Sword|Shield)_[A-Za-z0-9_]+)\.pack\.zs$' -and "$($f.Value)" -match '^coop_skin_self/[A-Za-z0-9]{1,20}/((Pouch)?Player_(Adult|Child)|Armor_(Adult|Child)_[A-Za-z0-9_]+|Weapon_(Sword|Shield)_[A-Za-z0-9_]+)\.pack\.zs$' -and (Split-Path -Leaf $f.Name) -eq (Split-Path -Leaf "$($f.Value)")) {
                        $src = Join-Path $PackDir $f.Value
                        if (Test-Path -LiteralPath $src -PathType Leaf) { $put[$f.Name] = $src }
                    }
                }
            }
        } catch { $put = [ordered]@{} }
    }
    # Every name worn now or kept from before (a tunic of the model worn last time is put back too).
    $names = [ordered]@{ 'Player_Adult' = $true; 'Player_Child' = $true; 'PouchPlayer_Adult' = $true; 'PouchPlayer_Child' = $true }
    foreach ($k in $put.Keys) { $names[[System.IO.Path]::GetFileNameWithoutExtension([System.IO.Path]::GetFileNameWithoutExtension($k))] = $true }
    if (Test-Path -LiteralPath $base -PathType Container) {
        foreach ($f in @(Get-ChildItem -LiteralPath $base -File -ErrorAction SilentlyContinue)) {
            if ($f.Name -match '^(Armor_(Adult|Child)_[A-Za-z0-9_]+|Weapon_(Sword|Shield)_[A-Za-z0-9_]+)\.(pack\.zs|none)$') { $names[$Matches[1]] = $true }
        }
    }
    foreach ($n in @($names.Keys)) {
        $rel = "Pack/Actor/$n.pack.zs"
        $dst = Join-Path $romfs $rel
        $keep = Join-Path $base "$n.pack.zs"
        $none = Join-Path $base "$n.none"
        if ($put.Contains($rel)) {
            # (the pack's own file kept once: a second start in a model never keeps the model's copy as the base)
            if (-not (Test-Path -LiteralPath $keep) -and -not (Test-Path -LiteralPath $none)) {
                New-Item -ItemType Directory -Force -Path $base | Out-Null
                if (Test-Path -LiteralPath $dst -PathType Leaf) { Copy-Item -LiteralPath $dst -Destination $keep -Force }
                else { [System.IO.File]::WriteAllText($none, '') }
            }
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
            Copy-Item -LiteralPath $put[$rel] -Destination $dst -Force
        } elseif (Test-Path -LiteralPath $keep) {
            Copy-Item -LiteralPath $keep -Destination $dst -Force
            Remove-Item -LiteralPath $keep -Force
        } elseif (Test-Path -LiteralPath $none) {
            if (Test-Path -LiteralPath $dst) { Remove-Item -LiteralPath $dst -Force }
            Remove-Item -LiteralPath $none -Force
        }
    }
    return @($put.Keys)
}

# What of you a worn model shows, for the start's line: 'child, adult; 2 tunics; Kokiri Sword' ($Files: the romfs paths
# Set-KitSelfModel put in).
function Get-KitModelPieces([string[]]$Files) {
    $n = @($Files | ForEach-Object { ("$_" -replace '^Pack/Actor/', '') -replace '\.pack\.zs$', '' })
    $out = @()
    $ages = @(@('Child', 'Adult') | Where-Object { $n -contains "Player_$_" } | ForEach-Object { $_.ToLowerInvariant() })
    if ($ages.Count) { $out += ($ages -join ', ') }
    $tunics = @($n | Where-Object { $_ -like 'Armor_*' }).Count
    if ($tunics) { $out += $(if ($tunics -eq 1) { '1 tunic' } else { "$tunics tunics" }) }
    $names = [ordered]@{ Weapon_Sword_Kokiri = 'Kokiri Sword'; Weapon_Sword_Master = 'Master Sword'; Weapon_Sword_Biggoron = "Biggoron's Sword"
        Weapon_Sword_Giant = "Giant's Knife"; Weapon_Sword_BrokenGiant = "broken Giant's Knife"
        Weapon_Shield_Deku = 'Deku Shield'; Weapon_Shield_Hylian = 'Hylian Shield'; Weapon_Shield_Mirror = 'Mirror Shield' }
    $w = @($names.Keys | Where-Object { $n -contains $_ } | ForEach-Object { $names[$_] })
    if ($w.Count) { $out += ($w -join ', ') }
    return ($out -join '; ')
}

# The model you wear: <profile>\coop-model.txt (its first line, an installed model's id; empty or no file: Link). The
# game gets it as LICHII_COOP_SKIN (CoopPuppetConfig: it sends that model's hash as MOD_DATA coop/skin). Returns the id
# or ''. LICHII_COOP_SKINS=0: off (nothing worn, nothing sent, nobody shown in a model).
function Set-KitCoopModelEnv([string]$ProfileDir, [string]$PackDir = '') {
    $id = ''
    $file = if ($ProfileDir) { Join-Path $ProfileDir 'coop-model.txt' } else { '' }
    if ($env:LICHII_COOP_SKINS -notmatch '^(0|off)$' -and $file -and (Test-Path -LiteralPath $file -PathType Leaf)) {
        $first = "$(@(Get-Content -LiteralPath $file -TotalCount 1 -ErrorAction SilentlyContinue))".Trim()
        $known = @(Get-KitCoopModels $ProfileDir | Where-Object { $_.Id -ieq $first })
        if ($first -and $known) { $id = $known[0].Id }
        elseif ($first) { Write-Host "Your Link: coop-model.txt names '$first', which is no model in coop-models: you stay Link." }
    }
    if (-not $PackDir -and $ProfileDir) { $PackDir = Join-Path $ProfileDir 'mods\coop-puppet' }
    # Phase 2: your own Link in it (its Player packs over the pack's), or back to the pack's own.
    $own = if ($PackDir -and (Test-Path -LiteralPath (Join-Path $PackDir 'coop_puppet.json'))) { @(Set-KitSelfModel $PackDir $id) } else { @() }
    if ($id -and -not $own.Count) { Write-Host "Your model: $id is not in the puppet pack yet (it is made at the next pack make): you stay Link for now." }
    if ($id) { $env:LICHII_COOP_SKIN = $id; $pieces = Get-KitModelPieces $own; Write-Host "Your model: $id$(if ($pieces) { " ($pieces)" }). The others see it when they have the same model installed." }
    elseif ($env:LICHII_COOP_SKIN) { Remove-Item env:LICHII_COOP_SKIN }
    # Phase 2: the menu's Model row: the models the pack has (LICHII_COOP_MODELS, "A,B") and the file its choice goes to.
    $ids = @()
    if ($env:LICHII_COOP_SKINS -notmatch '^(0|off)$' -and $PackDir) {
        try {
            $json = [System.IO.File]::ReadAllText((Join-Path $PackDir 'coop_puppet.json')) | ConvertFrom-Json -ErrorAction Stop
            $ids = @(@($json.skins) | ForEach-Object { "$($_.id)" } | Where-Object { $_ -cmatch '^[A-Za-z0-9]{1,20}$' })
        } catch { $ids = @() }
    }
    if ($ids.Count) { $env:LICHII_COOP_MODELS = $ids -join ',' } elseif ($env:LICHII_COOP_MODELS) { Remove-Item env:LICHII_COOP_MODELS }
    if ($file) { $env:LICHII_COOP_MODEL_FILE = $file } elseif ($env:LICHII_COOP_MODEL_FILE) { Remove-Item env:LICHII_COOP_MODEL_FILE }
    return $id
}

# The kit's puppet pack command, one place for every caller (puppet-pack.ps1, make-puppet-pack.cmd, the
# test kits' jobs): python's arguments for tools\puppet_pack\build.py from the game file $From into the pack folder $Mod.
# --title-rows / --pause-tab: the title's Host, Join and Co-op Settings rows and the pause menu's Multiplayer tab. They
# make the pack replace three files the game reads at boot (each language's Mals archive, the Title and Common layout
# archives), larger than the game's, with their sizes in the pack's size table; merge_tables.py (every start) takes
# them out of play when the size table the game reads cannot hold them (another mod's table wins), as that crashed the
# game at boot in 0.11.5's test (the old pack left in mods\contents as coop-puppet.old-b26; its table won).
# --puppet-body=auto --puppet-liftable=auto (row 317): lifting a young player, on by default; the lift needs the copy's
# body (docs/native-puppets.md phase 3); each 'auto' makes the pack without that piece (a note), never a failed pack.
# History (lift-create-0121, before puppet-carry-0121 brought the flag back on twins): without --puppet-carry, in 0.13.0 rc1 the carried pose (an AS root of the copy's own, Ruto's
# animations retargeted onto Link) came with every young copy and the game dropped each one's create (state 4): nobody
# saw the other player. A carried copy now plays Link's own Eaten. Linux: build.sh's pack line has the same flags.
# No --enemy-forms (forms-off-0131, owner 2026-12-01: enemy forms are out of 0.13.0; the module's CoopEnemyForms::kBuilt
# is false): the pack makes no CoopForm_*/CoopFormCopy_* actors. The row 342 redo puts the flag back here, in
# build.sh's pack line and in tools/autotest/lanes.py PACK_TOOL_ARGS.
# --puppet-carry (row 7, puppet-carry-0121): a carried young player plays Ruto's carried pose. In 0.13.0 rc1 it came
# with every young copy and the game dropped each one's create (state 4): the retargeted clips had no skeleton
# (Model/<project>.Skeleton.bfres, now made from Ruto's model). It is now on a twin of its own (<copy>_Carry); the hook
# goes back to the plain copy (Link's own Eaten) for the session if the game drops a twin. Linux: build.sh's pack line
# has the same flags.
# Row 342 redo (forms-342-next, P0): the pack flag for a kit whose hookshot_coop.dll was built with enemy forms in
# (-DCOOP_ENEMY_FORMS_BUILT=ON). make_kit_hookshot.ps1 writes <kit>\hookshot\ENEMY-FORMS.txt from the build's CMakeCache,
# so the choice travels with the kit's own module, never with a setting on the player's PC. No file: no flag.
$script:KitFormsMarker = 'ENEMY-FORMS.txt'
function Get-KitFormsPackArgs([string]$HookshotDir) {
    if ($HookshotDir -and (Test-Path -LiteralPath (Join-Path $HookshotDir $script:KitFormsMarker))) { return @('--enemy-forms') }
    return @()
}

# $VoiceCache (row 490): the kit's voice cache folder (hookshot\voice-cache, outside every MANIFEST so an update keeps it);
# the Character Select voices made once are put back from it instead of made again (~20 min). Empty: no cache (lanes).
# $PartsStore (speed-pack-install-0144, design-pack-parts-0144): the pack's parts store (<Squadala home>\pack\parts, outside
# every MANIFEST): each part whose key still holds after an update (its code, the game, its flags) is linked back from it
# instead of made again (parts.py). Empty: every part is made (lanes, hand builds).
function Get-KitPackArgs([string]$Tool, [string]$From, [string]$Mod, [string]$VoiceCache = '', [string]$PartsStore = '') {
    $a = @('-I', '-B', '-u', $Tool, '--romfs', $From, '--mod-dir', $Mod, '--title-rows', '--pause-tab', '--puppet-body=auto', '--puppet-liftable=auto', '--puppet-pvp=auto', '--enemy-forms', '--puppet-carry')
    if ($VoiceCache) { $a += @('--voice-cache', $VoiceCache) }
    if ($PartsStore) { $a += @('--parts-store', $PartsStore) }
    # design-custom-models-0145: the models installed in <profile>\coop-models (the pack folder's profile)
    $a += @(Get-KitCoopModelArgs (Get-KitPackProfileDir $Mod))
    return $a
}

# ---- v4 kit paths: ONE layout source (design-longshot4-install section 3, appendix A2/A3; phase I1b) ----
# Every kit script takes a Longshot 4 place from here; no other script joins a v4 path itself (the guard test,
# tools/release/tests/kit_v4_paths_test.ps1). The game folder is not a fixed name on v4 (builds\default, or
# builds\<stamp> with accepted code mods): it is asked of the builder, Longshot.exe info --profile <p> --output json ->
# build.folder / present / up_to_date (v4: docs/dev/reference/build.md:476-490). Asked once per start and profile,
# again after a build (-Fresh). The v3 functions above stay only for the kit's v3 start until phase I6 removes it
# (DESIGN ANSWER Coordinator #276, 01:42 UTC 12-07).

# Squadala home (longshot-find.ps1 Get-SquadalaHome: SQUADALA_HOME, else the folder %LOCALAPPDATA%\Squadala-home.txt
# names, else %LOCALAPPDATA%\Squadala).
function Get-KitV4Home {
    if (Get-Command Get-SquadalaHome -ErrorAction SilentlyContinue) { return (Get-SquadalaHome) }
    if ($env:SQUADALA_HOME) { return $env:SQUADALA_HOME }
    $p = Join-Path $env:LOCALAPPDATA 'Squadala-home.txt'
    if (Test-Path -LiteralPath $p -PathType Leaf) {
        $h = ''
        try { $h = ([System.IO.File]::ReadAllText($p)).Trim() } catch { }
        if ($h -and [System.IO.Path]::IsPathRooted($h)) { return $h }
    }
    return (Join-Path $env:LOCALAPPDATA 'Squadala')
}

# The record files of the default build in the player's own Longshot version folder $VersionDir, in the builder's
# order (game-files code_mods.rs BUILDS + DEFAULT_BUILD, folder.rs RECORD_FILES): read by longshot-find.ps1
# Get-SquadalaBaseUpscalers (play.rs installed_upscalers).
function Get-KitV4BaseBuildRecords([string]$VersionDir) {
    return @('longshot_build.json', 'longshot_builder.json', 'longshot.json' | ForEach-Object { Join-Path $VersionDir "builds\default\$_" })
}

# Every v4 module home on this PC (fix-519 3.3 item 2: Write-KitCoopKitFile writes coop-kit.txt in each): the
# install's own (<version>\squadala, Get-KitV4Install) and each <Squadala home>\longshot-<version>\squadala that exists
# (one per Longshot version the player had). $SqHome: default Get-KitV4Home.
function Get-KitV4ModuleHomes([string]$SqHome = '') {
    if (-not $SqHome) { $SqHome = Get-KitV4Home }
    if (-not $SqHome -or -not (Test-Path -LiteralPath $SqHome -PathType Container)) { return @() }
    $out = @()
    $inst = Get-KitV4Install $SqHome
    if ($inst) { $out += (Join-Path $inst.Version 'squadala') }
    $out += @(Get-ChildItem -LiteralPath $SqHome -Directory -Filter 'longshot-*' -ErrorAction SilentlyContinue |
        Sort-Object Name | ForEach-Object { Join-Path $_.FullName 'squadala' })
    @($out | Where-Object { Test-Path -LiteralPath $_ -PathType Container } | Select-Object -Unique)
}

# What longshot-install.ps1 made (install.json): @{ Home; Version; Program; Cache; Kit } or $null (no v4 install:
# the v3 start's places then).
function Get-KitV4Install([string]$SqHome = '') {
    if (-not $SqHome) { $SqHome = Get-KitV4Home }
    $j = $null
    try { $j = Get-Content -LiteralPath (Join-Path $SqHome 'install.json') -Raw -ErrorAction Stop | ConvertFrom-Json } catch { return $null }
    if (-not $j -or -not $j.version_dir) { return $null }
    $exe = Join-Path ([string]$j.version_dir) 'Longshot.exe'
    if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { return $null }
    return [pscustomobject]@{ Home = $SqHome; Version = [string]$j.version_dir; Program = $exe; Cache = [string]$j.cache; Kit = [string]$j.kit }
}

# Player N's profile (local co-op, design section 3: game 2 is a second PROFILE played by the same program and game
# folder): 1 <home>\profile, 2 profileB, 3 profileC, 4 profileD.
function Get-KitV4ProfileDir($Install, [int]$Player = 1) {
    if ($Player -le 1) { return (Join-Path $Install.Home 'profile') }
    return (Join-Path $Install.Home ('profile' + [char](64 + $Player)))
}

# The builder's answer for one profile (tests: $script:KitV4InfoRun, a scriptblock (exe, profile, cache) -> JSON text).
$script:KitV4InfoRun = $null
function Invoke-KitV4Info([string]$Exe, [string]$Profile, [string]$Cache) {
    $text = ''
    if ($script:KitV4InfoRun) { $text = [string](& $script:KitV4InfoRun $Exe $Profile $Cache) }
    else {
        $had = $env:LONGSHOT_CACHE
        try {
            if ($Cache) { $env:LONGSHOT_CACHE = $Cache }
            $text = (& $Exe info --profile $Profile --output json 2>$null | Out-String)
        } catch { $text = '' } finally { $env:LONGSHOT_CACHE = $had }
    }
    try { return ($text | ConvertFrom-Json) } catch { return $null }
}

# The v4 places of one profile (appendix A2): Program, Version, Profile, Cache, ModuleHome (<version>\squadala, patch-v4
# 0027), CoopIni (the profile's squadala\coop.ini when it has one, else the module home's: appendix A3 (5)),
# ProfileCoopDir (<profile>\squadala), GameDir/Present/UpToDate (info's build), GameExe (<game>\longshot-game.exe),
# LogDir (<game>\diagnostics\logs when <game>\data\image.bin, else <game>\logs), Log, BugReports, BugPending,
# Settings (<profile>\settings\settings.toml: read only, the kit never writes it), Saves, RunLog (<profile>\squadala-run.log,
# this profile's game's stderr: the folder log is rotated at every start of any game in it, game_log.rs:184-200).
$script:KitV4Layouts = @{}
function Get-KitV4Layout($Install, [string]$Profile = '', [switch]$Fresh) {
    if (-not $Install) { return $null }
    if (-not $Profile) { $Profile = Get-KitV4ProfileDir $Install 1 }
    $key = "$($Install.Program)|$Profile"
    if (-not $Fresh -and $script:KitV4Layouts.ContainsKey($key)) { return $script:KitV4Layouts[$key] }
    $info = Invoke-KitV4Info $Install.Program $Profile $Install.Cache
    $game = ''
    if ($info -and $info.build -and $info.build.folder) { $game = [string]$info.build.folder }
    $logDir = ''; $bug = ''
    if ($game) {
        $diag = Join-Path $game 'diagnostics'
        $logDir = if (Test-Path -LiteralPath (Join-Path $game 'data\image.bin')) { Join-Path $diag 'logs' } else { Join-Path $game 'logs' }
        $bug = Join-Path $diag 'bug-reports'
    }
    $profCoop = Join-Path $Profile 'squadala'
    $module = Join-Path $Install.Version 'squadala'
    $ini = if (Test-Path -LiteralPath (Join-Path $profCoop 'coop.ini')) { Join-Path $profCoop 'coop.ini' } else { Join-Path $module 'coop.ini' }
    $l = [pscustomobject]@{
        Program = $Install.Program; Version = $Install.Version; Profile = $Profile; Cache = $Install.Cache
        ModuleHome = $module; ProfileCoopDir = $profCoop; CoopIni = $ini; CoopPlayerIni = (Join-Path $profCoop 'coop-player.ini')
        GameDir = $game; Present = [bool]($info -and $info.build -and $info.build.present); UpToDate = [bool]($info -and $info.build -and $info.build.up_to_date)
        GameExe = $(if ($game) { Join-Path $game 'longshot-game.exe' } else { '' })
        LogDir = $logDir; Log = $(if ($logDir) { Join-Path $logDir 'longshot_log.txt' } else { '' })
        BugReports = $bug; BugPending = $(if ($bug) { Join-Path $bug 'pending' } else { '' })
        Settings = (Join-Path $Profile 'settings\settings.toml'); Saves = (Join-Path $Profile 'saves\save')
        RunLog = (Join-Path $Profile 'squadala-run.log')
    }
    $script:KitV4Layouts[$key] = $l
    return $l
}

# Every Squadala profile that exists (profile.json), player 1 first, as layouts.
function Get-KitV4Layouts($Install, [switch]$Fresh) {
    if (-not $Install) { return @() }
    foreach ($p in 1..4) {
        $dir = Get-KitV4ProfileDir $Install $p
        if (Test-Path -LiteralPath (Join-Path $dir 'profile.json')) { Get-KitV4Layout $Install $dir -Fresh:$Fresh }
    }
}

# One profile's logs: its run logs (squadala-run*.log) and the game folder's rotated set (longshot_log*.txt), each as
# @{ File; Sub } like Get-KitHookshotLogFiles (Sub 'run' or 'game').
function Get-KitV4LogFiles($Layout) {
    if (-not $Layout) { return }
    Get-ChildItem -LiteralPath $Layout.Profile -Filter 'squadala-run*.log' -File -ErrorAction SilentlyContinue | ForEach-Object { [pscustomobject]@{ File = $_; Sub = 'run' } }
    if ($Layout.LogDir) {
        Get-ChildItem -LiteralPath $Layout.LogDir -Filter 'longshot_log*.txt' -File -ErrorAction SilentlyContinue | ForEach-Object { [pscustomobject]@{ File = $_; Sub = 'game' } }
    }
}

# The game's log files under a folder the kit's own logs\ holds (a player copied them there; collect-logs).
function Get-KitCopiedGameLogs([string]$Dir) { Get-ChildItem -LiteralPath $Dir -Filter 'longshot_log*.txt' -File -ErrorAction SilentlyContinue }

# The game log's file name, for the words the kit shows a player (v3 and v4 alike).
function Get-KitGameLogName { return 'longshot_log.txt' }

# A Nucleus instance's logs (Get-KitHookshotLogFiles) without those of a logs\ an older handler linked to the game's own
# (that log is the kit's game's, zipped already).
function Get-KitNucleusLogFiles([string]$Inst) {
    $logs = @(Get-KitHookshotLogFiles $Inst)
    $logsDir = Join-Path $Inst 'logs'
    if ((Test-Path -LiteralPath $logsDir) -and ((Get-Item -LiteralPath $logsDir -Force).Attributes -band [System.IO.FileAttributes]::ReparsePoint)) {
        $logs = @($logs | Where-Object { $_.Sub -ne 'logs' })
    }
    $logs
}

# Where a game folder keeps the crash records the crash window and coop_problem_ask read: v4 <game>\diagnostics\
# bug-reports\pending, v3 <game>\bug-reports\pending.
function Get-KitCrashPendingDir([string]$GameDir) {
    $v4 = Join-Path $GameDir 'diagnostics\bug-reports\pending'
    if (Test-Path -LiteralPath (Join-Path $GameDir 'diagnostics')) { return $v4 }
    return (Join-Path $GameDir 'bug-reports\pending')
}
# Where the module puts the reports the player sends from the game's Report page, one folder each (coop_problem_ask.h
# ReportsFolder; player-report.ps1 takes them): v4 and v3, whether they are there or not.
function Get-KitPlayerReportDirs([string]$GameDir) {
    foreach ($sub in 'diagnostics\bug-reports\coop-player', 'bug-reports\coop-player') { [System.IO.Path]::Combine($GameDir, $sub) }
}

# (fix-devlost-w5700-over-share-r2-0152, row 2147) Whether a crash record says the GPU device was lost: its first 'reason:' line is
# 'device lost', or an unclean record's 'log_tail_device_lost:' says yes. $Name: the record's file name; only those lines are
# read (the record is data). longshot-install.ps1 Test-SquadalaDevLostRecent and problem-send.ps1 Add-ProblemSentCrashes.
function Test-KitDevLostRecordText([string]$Name, [string[]]$Lines) {
    foreach ($line in @($Lines)) {
        if ($Name -like 'unclean-*') {
            if ($line -match '^\s*log_tail_device_lost:\s*(\S+)') { return ($Matches[1] -ieq 'yes') }
        } elseif ($line -match '^\s*reason:\s*(.*?)\s*$') { return ($Matches[1] -match '^(?i)device[ _]lost$') }
    }
    $false
}

# The durable mark of a lost GPU device: devlost_seen = <UTC yyyy-MM-dd> in install.json (the records it came from are pushed
# out by newer ones or go with the game's folder). '' when there is none. The Linux kit: problem_report.py mark_devlost_seen.
$script:KitV4DevLostSeenDays = 60
function Get-KitV4DevLostSeen([string]$SqHome) {
    try { $text = [System.IO.File]::ReadAllText((Join-Path $SqHome 'install.json')) } catch { return '' }
    if ($text -match '"devlost_seen"\s*:\s*"(\d{4}-\d{2}-\d{2})"') { return $Matches[1] }
    ''
}
# Writes it (only that value: the rest of the file stays as it is; beside, then moved over). $false with no install.json.
function Set-KitV4DevLostSeen([string]$SqHome, [datetime]$When = [DateTime]::UtcNow) {
    $path = Join-Path $SqHome 'install.json'
    try { $text = [System.IO.File]::ReadAllText($path) } catch { return $false }
    if ($text -notmatch '^\s*\{\s*"') { return $false }
    $day = $When.ToString('yyyy-MM-dd', [System.Globalization.CultureInfo]::InvariantCulture)
    $had = Get-KitV4DevLostSeen $SqHome
    if ($had -and [string]::CompareOrdinal($had, $day) -ge 0) { return $true }
    $new = if ($text -match '"devlost_seen"\s*:') { ([regex]'"devlost_seen"\s*:\s*(?:"[^"]*"|null)').Replace($text, "`"devlost_seen`": `"$day`"", 1) }
           else { ([regex]'^\s*\{').Replace($text, "{`n    `"devlost_seen`": `"$day`",", 1) }
    $tmp = "$path.seen"
    [System.IO.File]::WriteAllText($tmp, $new, (New-Object System.Text.UTF8Encoding($false)))
    Move-Item -LiteralPath $tmp -Destination $path -Force
    $true
}
# Whether that mark is under $KitV4DevLostSeenDays days old
function Test-KitV4DevLostSeen([string]$SqHome, [datetime]$Now = [DateTime]::UtcNow) {
    $day = [datetime]::MinValue
    if (-not [datetime]::TryParseExact((Get-KitV4DevLostSeen $SqHome), 'yyyy-MM-dd', [System.Globalization.CultureInfo]::InvariantCulture,
            [System.Globalization.DateTimeStyles]'AdjustToUniversal, AssumeUniversal', [ref]$day)) { return $false }
    ($Now.ToUniversalTime().Date - $day).TotalDays -lt $script:KitV4DevLostSeenDays
}

# A comma list with $Entry added (once; a LONGSHOT_SET entry for the same mod:key is replaced).
function Add-KitEnvEntry([string]$List, [string]$Entry) {
    $kept = @()
    $key = ($Entry -split '=', 2)[0].Trim()
    foreach ($e in @("$List" -split ',')) {
        $t = $e.Trim()
        if (-not $t -or $t -eq $Entry -or ($Entry -match '=' -and ($t -split '=', 2)[0].Trim() -eq $key)) { continue }
        $kept += $t
    }
    return (@($kept) + $Entry) -join ','
}

# (co-op, patch-v4 0032) Mod $Id's setting $Key's value in a v4 settings.toml text, as the file writes it (TOML:
# "1920x1080", true, 2, a choice's "name"), '' when the file has no such line. Its table: ["<id>"] (or a bare [<id>]).
function Get-KitV4SettingsValue([string]$Text, [string]$Id, [string]$Key) {
    $in = $false
    $table = '^\s*\[\s*("' + [regex]::Escape($Id) + '"|' + [regex]::Escape($Id) + ')\s*\]\s*(#.*)?$'
    $line = '^\s*("?)' + [regex]::Escape($Key) + '\1\s*=\s*(.*)$'
    foreach ($l in ("$Text" -split "`r?`n")) {
        if ($l -match '^\s*\[') { $in = $l -match $table; continue }
        if (-not $in -or $l -notmatch $line) { continue }
        $v = $Matches[2].Trim()
        if ($v.StartsWith('"')) { $m = [regex]::Match($v, '^"(?:[^"\\]|\\.)*"'); if ($m.Success) { return $m.Value } }
        return ($v -replace '\s*#.*$', '').Trim()
    }
    return ''
}

# (co-op, patch-v4 0032) LONGSHOT_KEEP_BASE for these run entries: each one's <mod id>:<key> with its value in the
# profile's settings.toml at $SettingsPath (read only; Get-KitV4SettingsValue; a comma as \,), an empty value for no line.
# The game holds a kept entry while the file still has that value: a change the player saves in the game wins at
# Longshot's own restart (run_set.rs kept).
# A device setting with no line of its own (the game's settings_file::Schema::device): the line its value is saved in,
# its id's, which the game's kept entry is held by.
$script:KitV4DeviceLines = @{ 'system/graphics:fullscreen_monitor' = 'fullscreen_monitor_id'; 'system/audio:output_device' = 'audio_output_device_id' }
function Get-KitV4KeepBase([string[]]$Entries, [string]$SettingsPath) {
    $text = ''
    if ($SettingsPath) { try { $text = [System.IO.File]::ReadAllText($SettingsPath) } catch { $text = '' } }
    $out = @()
    foreach ($e in @($Entries | Where-Object { $_ })) {
        $target = ($e -split '=', 2)[0].Trim()
        if ($target -notmatch '^(.+):([^:]+)$') { continue }
        $line = if ($script:KitV4DeviceLines.ContainsKey($target)) { $script:KitV4DeviceLines[$target] } else { $Matches[2] }
        $v = Get-KitV4SettingsValue $text $Matches[1] $line
        $out += "$target=$($v -replace ',', '\,')"
    }
    return ($out -join ',')
}

# Starts one profile's game: Longshot.exe play --profile <p> [--set <mod id>:<key>=<value> ...] --output user, with
# LONGSHOT_CACHE = the player's cache and its stderr (every game line: the builder's StderrTee, game_log.rs:1-9, :126)
# in the profile's run log; the run before's is kept as squadala-run.1.log. Returns the builder's process.
# $script:KitV4PlayRun (tests): a scriptblock (program, arguments, run log) -> a process-like object.
$script:KitV4PlayRun = $null
# fix-local-games-vram-over-allowance-0144 (row 1542: two games on an 8 GB card, each over the driver's allowance, both
# 'device lost'): the share a local game starts with (local-coop.ps1 Set-KitLocalEnvironment) is read once, at its start, so a game that runs already when the session grows
# (game 1 started alone, then Start the games / Start missing games) kept the whole card. Every game the kit starts on
# Longshot 4 therefore reads its share of the card from its profile's squadala\vram-share.txt too: Longshot's own
# RX_VK_TEST_ALLOWED_FILE (gpu/vk/vk_vma.cpp vram_usage: the file's MB bound the driver's allowance, read again once a
# second; 0 or no file = the driver's), which every rule that gives memory back reads (texture budget, compaction, shadows,
# mirrors). One game: 0. A local session writes its share there for every game it starts and every game that runs
# (local-coop.ps1 Add-KitLocalCoopV4), so a running game shrinks in play. The player's own RX_VK_TEST_ALLOWED_FILE (the
# environment, unless it is a kit file inherited from a game, or the first longshot_env.txt the game reads) is kept.
$script:KitV4VramFileName = 'vram-share.txt'
$script:KitV4VramFileAtLoad = $env:RX_VK_TEST_ALLOWED_FILE
if ($script:KitV4VramFileAtLoad -and ([System.IO.Path]::GetFileName($script:KitV4VramFileAtLoad) -eq $script:KitV4VramFileName)) { $script:KitV4VramFileAtLoad = $null }
# (the share in MB of the next Start-KitV4Play, set by local-coop.ps1 Set-KitLocalEnvironment; taken and put back to 0)
$script:KitV4VramShareMB = 0
function Get-KitV4VramFile([string]$ProfileDir) { return (Join-Path (Join-Path $ProfileDir 'squadala') $script:KitV4VramFileName) }
# True when the first of $Files that is there sets $Name (a line <name>=<value>, not a note).
function Test-KitEnvFileSets([string[]]$Files, [string]$Name) {
    foreach ($f in @($Files | Where-Object { $_ })) {
        if (-not (Test-Path -LiteralPath $f -PathType Leaf)) { continue }
        $t = ''
        try { $t = [System.IO.File]::ReadAllText($f) } catch { }
        return ($t -match ('(?m)^[\uFEFF\s]*' + [regex]::Escape($Name) + '[ \t]*=[ \t]*[^\s#]'))
    }
    return $false
}
# The switch files a Longshot 4 game of $ProfileDir reads, the first there is taken (build-core game_env.rs file_of).
function Get-KitV4EnvFiles([string]$ProfileDir, [string]$GameDir) {
    if ($env:HOS_ENV_FILE) { return @($env:HOS_ENV_FILE) }
    $f = @()
    if ($ProfileDir) { $f += (Join-Path $ProfileDir 'longshot_env.txt') }
    if ($GameDir) { $f += @((Join-Path $GameDir 'config\longshot_env.txt'), (Join-Path $GameDir 'longshot_env.txt')) }
    return $f
}
# Whether the games of $ProfileDir read the kit's share file (false: the player's own RX_VK_TEST_ALLOWED_FILE).
function Test-KitV4VramFileOurs([string]$ProfileDir, [string]$GameDir) {
    if ($script:KitV4VramFileAtLoad) { return $false }
    return (-not (Test-KitEnvFileSets (Get-KitV4EnvFiles $ProfileDir $GameDir) 'RX_VK_TEST_ALLOWED_FILE'))
}
# Writes $MB (0: the driver's allowance) to the profile's share file; true when written.
function Set-KitV4VramShare([string]$ProfileDir, [int]$MB) {
    if (-not $ProfileDir) { return $false }
    $f = Get-KitV4VramFile $ProfileDir
    try {
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $f) | Out-Null
        [System.IO.File]::WriteAllText($f, "$([math]::Max(0, $MB))`r`n")
        return $true
    } catch { return $false }
}

# The hidden window beside every game that sends what the player reports from the game's Report page (problem-send.ps1
# -PlayerWatch, player-report.ps1): it ends with $Process, the game's builder, which stays through a restart from the game's
# menu. Never holds the start up or stops it. Its folder is the temp folder, so no kit folder is held open by it.
# $script:KitPlayerWatchRun (tests): a scriptblock taking the arguments, in place of the window.
$script:KitPlayerWatchRun = $null
function Start-KitPlayerReportWatch($Process) {
    try {
        $script = Join-Path $PSScriptRoot 'problem-send.ps1'
        if (-not $Process -or -not (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'player-report.ps1') -PathType Leaf)) { return }
        $ticks = 0
        try { $ticks = $Process.StartTime.ToUniversalTime().Ticks } catch { }
        $a = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-WindowStyle', 'Hidden', '-File', "`"$script`"", '-PlayerWatch', '-GamePid', "$($Process.Id)", '-GameStart', "$ticks")
        if ($script:KitPlayerWatchRun) { [void](& $script:KitPlayerWatchRun $a); return }
        Start-Process -FilePath "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" -ArgumentList $a -WindowStyle Hidden -WorkingDirectory ([System.IO.Path]::GetTempPath()) | Out-Null
    } catch { }
}

# Run values outlive Longshot's own restart (fix-v4-restart-runset, patch-v4 0032): the builder starts the game again
# without LONGSHOT_SET (build-driver play.rs ONE_OFF_VARS), so the whole run list (LONGSHOT_SET's and $Set's, $Set winning)
# also goes in LONGSHOT_KEEP, with LONGSHOT_KEEP_BASE from the profile's settings.toml (Get-KitV4KeepBase), for this start's
# environment alone. A "keep:<mod id>:<key>=<value>" entry of $Set goes in LONGSHOT_KEEP alone (over the list's): the
# restart's value, not the first start's (Get-KitV4LocalSet -Full). A game without 0032 has its --set/LONGSHOT_SET as before.
# $script:KitV4LastKeepBase: the LONGSHOT_KEEP_BASE this start set ('' for none), for its seat's run-shape.txt
# (local-coop.ps1 Save-KitLocalSeatShape: the builder's own value, never worked out a second time).
$script:KitV4LastKeepBase = ''
function Start-KitV4Play($Layout, [string[]]$Set = @()) {
    $script:KitV4LastKeepBase = ''
    # (Original game: the profile's list in step before the builder reads it for its build and stamp)
    $orig = if ($Layout) { Sync-KitV4OriginalGame $Layout.Profile $Layout.ModuleHome } else { '' }
    if ($orig) { Write-Host $orig }
    $run = $Layout.RunLog
    $old = [System.IO.Path]::ChangeExtension($run, '.1.log')
    if (Test-Path -LiteralPath $run) { try { Move-Item -LiteralPath $run -Destination $old -Force -ErrorAction Stop } catch { } }
    # (play --set REPLACES LONGSHOT_SET, builder play.rs:810-816: the run values already in it (the kit's Skip title off and
    # Field of view, the player's own) go into the --set list too, an entry of $Set winning per mod:key)
    $keepOnly = @($Set | Where-Object { $_ -like 'keep:*' } | ForEach-Object { $_.Substring(5).Trim() } | Where-Object { $_ })
    $Set = @($Set | Where-Object { $_ -and $_ -notlike 'keep:*' })
    if ($Set.Count -and $env:LONGSHOT_SET) {
        $list = $env:LONGSHOT_SET
        foreach ($s in $Set) { $list = Add-KitEnvEntry $list $s }
        $Set = @($list -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
    }
    $keep = if ($Set.Count) { ($Set -join ',') } else { "$env:LONGSHOT_SET" }
    foreach ($k in $keepOnly) { $keep = Add-KitEnvEntry $keep $k }
    $keepList = @($keep -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
    $a = @('play', '--profile', $Layout.Profile)
    foreach ($s in $Set) { $a += @('--set', $s) }
    $a += @('--output', 'user')
    $had = @{ LONGSHOT_CACHE = $env:LONGSHOT_CACHE; LONGSHOT_KEEP = $env:LONGSHOT_KEEP; LONGSHOT_KEEP_BASE = $env:LONGSHOT_KEEP_BASE
        RX_VK_TEST_ALLOWED_FILE = $env:RX_VK_TEST_ALLOWED_FILE }
    # (fix-local-games-vram-over-allowance-0144: the game's share of the card, read again in play; one game: 0)
    $share = $script:KitV4VramShareMB
    $script:KitV4VramShareMB = 0
    if ($Layout -and $Layout.Profile -and (Test-KitV4VramFileOurs $Layout.Profile $Layout.GameDir) -and (Set-KitV4VramShare $Layout.Profile $share)) {
        $env:RX_VK_TEST_ALLOWED_FILE = Get-KitV4VramFile $Layout.Profile
    }
    try {
        if ($keepList.Count) {
            $env:LONGSHOT_KEEP = $keepList -join ','
            $env:LONGSHOT_KEEP_BASE = Get-KitV4KeepBase $keepList $Layout.Settings
            $script:KitV4LastKeepBase = "$env:LONGSHOT_KEEP_BASE"
        }
        if ($script:KitV4PlayRun) { return (& $script:KitV4PlayRun $Layout.Program $a $run) }
        if ($Layout.Cache) { $env:LONGSHOT_CACHE = $Layout.Cache }
        $played = Start-Process -FilePath $Layout.Program -ArgumentList (ConvertTo-KitArgLine $a) -WorkingDirectory $Layout.Version -RedirectStandardError $run -PassThru
        Start-KitPlayerReportWatch $played
        return $played
    } finally {
        foreach ($k in $had.Keys) {
            if ($null -eq $had[$k]) { Remove-Item -LiteralPath "Env:$k" -ErrorAction SilentlyContinue } else { Set-Item -LiteralPath "Env:$k" -Value $had[$k] }
        }
    }
}

# Whether a longshot-game.exe process (its program's path, its command line; '' when not known) is the game itself and
# not its builder's shader preparation, a short child of the builder too that fills the shader cache and ends (exit 0)
# at a profile's first start: Longshot starts it as "<exe> --prepare-shaders ...", and from v4.2.0 that exe is its own
# link in a folder named prepare (<builder cache>\work\<build>\build\prepare\longshot-game.exe). A process that has
# ended while its builder still holds it is listed with neither: not the game either. (Taken for game 1, its end read
# as "game 1 closed at its start": no other seat started. The test tools have the same rule: hookshot.py v4_is_game.)
function Test-KitV4GameProgram([string]$Path, [string]$CommandLine) {
    if (-not $Path -and -not $CommandLine) { return $false }
    $parts = @(($Path -replace '/', '\').TrimEnd('\').Split('\'))
    if ($parts.Count -ge 2 -and $parts[$parts.Count - 2] -ieq 'prepare') { return $false }
    return -not (@(-split $CommandLine) -contains '--prepare-shaders')
}

# The game program a builder process started (longshot-game.exe, its child, never its shader preparation:
# Test-KitV4GameProgram), waited for up to $Seconds after its preparation (if any) ended; $null if none.
function Get-KitV4GameProcess($Builder, [int]$Seconds = 120) {
    $until = (Get-Date).AddSeconds($Seconds)
    while ($true) {
        $all = @(Get-CimInstance Win32_Process -Filter "ParentProcessId = $($Builder.Id) AND Name = 'longshot-game.exe'" -ErrorAction SilentlyContinue)
        $c = @($all | Where-Object { Test-KitV4GameProgram "$($_.ExecutablePath)" "$($_.CommandLine)" })
        if ($c) { try { return (Get-Process -Id $c[0].ProcessId -ErrorAction Stop) } catch { } }
        # (its shader preparation still running (path or command line known): minutes on some cards, 126 s on a test PC,
        # before the game starts; that time is not the game's, so the wait counts again from its end)
        if (@($all | Where-Object { ($_.ExecutablePath -or $_.CommandLine) -and -not (Test-KitV4GameProgram "$($_.ExecutablePath)" "$($_.CommandLine)") }).Count) {
            $until = (Get-Date).AddSeconds($Seconds)
        }
        if ($Builder.HasExited -or (Get-Date) -ge $until) { return $null }
        Start-Sleep -Milliseconds 500
    }
}

# The program (.exe) process $Process (Get-Process's) runs; '' when it is not known (no access, or not yet). Windows
# PowerShell's Path is the first module the process has loaded: for a moment after its start that is none, or ntdll.dll
# (3 of 300 starts measured), before its own .exe is listed. So a Path that is no .exe says nothing about the program.
function Get-KitProcessExe($Process) {
    $path = "$($Process.Path)"
    if ($path -notlike '*.exe') { return '' }
    return $path
}

# Whether process $Process runs program $Exe: its .exe's path; when that is not known (Get-KitProcessExe), its name, which
# Windows gives from the process's creation on and for every process (right in 300 of 300 starts, path known or not).
function Test-KitProcessIs($Process, [string]$Exe) {
    $path = Get-KitProcessExe $Process
    if (-not $path) { return "$($Process.ProcessName)" -ieq [System.IO.Path]::GetFileNameWithoutExtension($Exe) }
    try { return [string]::Equals([System.IO.Path]::GetFullPath($path), [System.IO.Path]::GetFullPath($Exe), [StringComparison]::OrdinalIgnoreCase) } catch { return $false }
}

# Games (longshot-game.exe) running from $GameDir.
function Get-KitV4RunningGames([string]$GameDir) {
    if (-not $GameDir) { return @() }
    @(Get-Process longshot-game -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith(($GameDir.TrimEnd('\') + '\'), [StringComparison]::OrdinalIgnoreCase) -and (Test-KitV4GameProgram $_.Path '') })
}

# ---- v3 places local-coop.ps1 still needs for the v3 start (until I6) ----
$script:KitLocalDirsNotLinked = @('user', 'logs', 'local-players', 'nucleus-players', 'bug-reports', 'playtest')
# The small files a game writes in place (not through a .tmp moved over them): each game its own copy, made once.
# (as tools/nucleus/OoTCoop.js Game.FileSymlinkCopyInstead)
$script:KitLocalCopied = @('longshot_options.ini', 'language.txt', 'longshot_pipeline_states.bin', 'longshot_compute_variants.bin',
    'longshot_computes.bin', 'longshot_module_ids.bin', 'mkw_vk_pipelines.stamp', 'longshot_prepared.bin', 'longshot_pipelines.bin.built')
# The player's own files in a 0.13 game folder (longshot-install.ps1 Test-SquadalaV3Keep: never removed by the 0.14 disk clean-up).
$script:KitV3PlayerFiles = @('coop.ini', 'coop-options.ini', 'coop-player.ini', 'player-key.txt', 'longshot_options.ini',
    'language.txt', 'control.json', 'game-files.txt', 'player-id.txt', 'coop-host-key.txt', 'coop-banlist.txt', 'coop-known.txt')
function Get-KitV3OptionsFile([string]$Folder) { return (Join-Path $Folder 'longshot_options.ini') }
function Get-KitV3GameLog([string]$Folder) { return (Join-Path $Folder 'logs\longshot_log.txt') }

# Row 508 (review of fix-508-nucleus): Nucleus Co-op's own log. Our handler's Context.Log lines (OoTCoop.js: "OoT Co-op:
# player N: Game.Play reached", "OoT Co-op: preflight failed: <step>") and Nucleus's "ERROR - <message> | Stacktrace" line
# go to LogManager's app.log (Nucleus.Gaming IO/Logging/LogManager.cs GetLogPath: %APPDATA%\Nucleus Coop\app.log; ALPHA
# builds <Nucleus>\content\app.log), not debug-log.txt (GenericGameHandler's "HANDLER:" lines, only with its debug log on).
# Nucleus empties app.log at each of its starts (FileMode.Create) and lets it grow to 1 GB; LogExceptionFile writes the
# error dialog's message and stack trace (which step threw) beside it as DDMMYYYY_HHMMSS.log.
# $Roots: Nucleus's folders. The log folders of those that exist.
function Get-KitNucleusLogDirs([string[]]$Roots) {
    $dirs = @()
    if ($env:APPDATA) { $dirs += Join-Path $env:APPDATA 'Nucleus Coop' }
    $dirs += @($Roots | Where-Object { $_ } | ForEach-Object { Join-Path $_ 'content' })
    return @($dirs | Where-Object { Test-Path -LiteralPath $_ -PathType Container } | Select-Object -Unique)
}

# The newest app.log of $Dirs, bounded: only its last $Bytes are read (with sharing: Nucleus may still write it), and of
# those our handler's lines and Nucleus's errors (the last 200) plus its last $Tail lines, in file order ('...' between
# parts). @{ File; Text } (Text not masked yet), $null when there is none; never throws.
function Get-KitNucleusAppLog([string[]]$Dirs, [long]$Bytes = 2MB, [int]$Tail = 300) {
    $f = @($Dirs | Where-Object { $_ } | ForEach-Object { Get-Item -LiteralPath (Join-Path $_ 'app.log') -Force -ErrorAction SilentlyContinue } |
        Where-Object { $_ } | Sort-Object LastWriteTime -Descending) | Select-Object -First 1
    if (-not $f) { return $null }
    $cut = $false
    try {
        $in = [System.IO.File]::Open($f.FullName, 'Open', 'Read', 'ReadWrite, Delete')
        try {
            if ($in.Length -gt $Bytes) { $cut = $true; [void]$in.Seek(-$Bytes, [System.IO.SeekOrigin]::End) }
            $text = (New-Object System.IO.StreamReader($in, (New-Object System.Text.UTF8Encoding($false)), $true)).ReadToEnd()
        } finally { $in.Dispose() }
    } catch { return [pscustomobject]@{ File = $f; Text = "(Nucleus app.log not readable: $($_.Exception.Message))" } }
    $lines = @($text -split "`r?`n")
    if ($cut -and $lines.Count) { $lines = @($lines | Select-Object -Skip 1) }   # (the first line read is cut)
    $keep = New-Object bool[] ($lines.Count)
    $hits = @(for ($i = 0; $i -lt $lines.Count; $i++) { if ($lines[$i] -match '(?i)OoT Co-op|ERROR|Exception|denied') { $i } })
    foreach ($i in @($hits | Select-Object -Last 200)) { $keep[$i] = $true }
    for ($i = [Math]::Max(0, $lines.Count - $Tail); $i -lt $lines.Count; $i++) { $keep[$i] = $true }
    $out = @("(Nucleus app.log, $($f.Length) bytes, last written $($f.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss')) local time: our handler's lines, Nucleus's errors and its last $Tail lines$(if ($cut) { ", of its last $Bytes bytes" }))")
    $prev = -1
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if (-not $keep[$i]) { continue }
        if ($i -gt $prev + 1) { $out += '...' }
        $out += $lines[$i]; $prev = $i
    }
    return [pscustomobject]@{ File = $f; Text = ($out -join "`r`n") }
}

# Nucleus's error files in $Dirs (LogExceptionFile: DDMMYYYY_HHMMSS.log, the dialog's message and stack trace), newest $Max.
function Get-KitNucleusErrorFiles([string[]]$Dirs, [int]$Max = 3) {
    return @($Dirs | Where-Object { $_ } | ForEach-Object { Get-ChildItem -LiteralPath $_ -Filter '*_*.log' -File -Force -ErrorAction SilentlyContinue } |
        Where-Object { $_.Name -match '^\d{8}_\d{6}\.log$' } | Sort-Object LastWriteTime -Descending | Select-Object -First $Max)
}

# Row 508 (cause B2): each graphics adapter's name and dedicated memory (VRAM) in GB, from the display class's
# HardwareInformation.qwMemorySize (Win32_VideoController.AdapterRAM stops at 4 GB). @() when unreadable; never
# throws. $script:KitGpuMemoryOf: tests (a scriptblock returning @{ Name; GB } items).
$script:KitGpuMemoryOf = $null
# Whether a display class entry (its MatchingDeviceId, e.g. pci\ven_1002&dev_7312) is an adapter of $Present (the PNP
# device ids Windows lists now). Nothing listed, or an entry with no id: true (as before: never a card less).
function Test-KitGpuPresent([string]$MatchingId, [string[]]$Present) {
    $Present = @($Present | Where-Object { $_ })
    if (-not $MatchingId -or -not $Present.Count) { return $true }
    foreach ($d in $Present) { if ($d.StartsWith($MatchingId, [System.StringComparison]::OrdinalIgnoreCase)) { return $true } }
    return $false
}
function Get-KitGpuMemory {
    if ($script:KitGpuMemoryOf) { return @(& $script:KitGpuMemoryOf) }
    $out = @()
    # (fix-local-games-vram-over-allowance-0144: the class key keeps the entries of cards no longer in the PC; one of them, larger
    # than the card there is, would give each local game a share over its half. Only the adapters Windows has now, when it
    # says which: Test-KitGpuPresent)
    $present = @()
    try { $present = @(Get-CimInstance Win32_VideoController -ErrorAction Stop | ForEach-Object { "$($_.PNPDeviceID)" } | Where-Object { $_ }) } catch { }
    try {
        $class = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}'
        # (SilentlyContinue: the class's Properties key refuses a plain user; Stop would end the whole list there)
        foreach ($key in @(Get-ChildItem -LiteralPath $class -ErrorAction SilentlyContinue | Where-Object { $_.PSChildName -match '^\d{4}$' })) {
            $p = Get-ItemProperty -LiteralPath $key.PSPath -ErrorAction SilentlyContinue
            if (-not $p -or -not $p.DriverDesc) { continue }
            if (-not (Test-KitGpuPresent "$($p.MatchingDeviceId)" $present)) { continue }
            $m = $p.'HardwareInformation.qwMemorySize'
            if ($null -eq $m) { $m = $p.'HardwareInformation.MemorySize' }
            if ($m -is [byte[]]) { $m = if ($m.Length -ge 8) { [BitConverter]::ToUInt64($m, 0) } elseif ($m.Length -ge 4) { [BitConverter]::ToUInt32($m, 0) } else { 0 } }
            $gb = 0
            try { $gb = [math]::Round([double]$m / 1GB, 1) } catch { }
            if ($gb -gt 0) { $out += [pscustomobject]@{ Name = [string]$p.DriverDesc; GB = $gb } }
        }
    } catch { }
    return @($out)
}

# ---- The start window's lines in a file (player report 266: what the start and the update said was not in the logs) ----
# Start Squadala's window is copied into <kit>\hookshot\logs\start-log.txt (collect-logs.ps1 zips it, and the one
# before as start-log.1.txt): a transcript of this PowerShell, started fresh by start.ps1 and appended to by the
# play.ps1 and update.ps1 it starts (OOT_COOP_START_LOG names the file for them). One process writes it at a time: a
# script stops its own transcript before it starts one of them and goes on after (Suspend/Resume below). The lines of
# the other programs it starts (the game build, the puppet pack) are in their own logs. Never stops a start: a file
# that cannot be written leaves the start without it.
function Get-KitStartLogPath([string]$Kit) { return (Join-Path $Kit 'hookshot\logs\start-log.txt') }

# Starts this process's copy: -Fresh (start.ps1) keeps the last start's file as start-log.1.txt and begins a new one;
# else appends to OOT_COOP_START_LOG's file, or does nothing when no start named one. True when it runs.
function Start-KitStartLog([string]$Kit, [switch]$Fresh) {
    if ($global:KitStartLogOn) { return $true }
    try {
        if ($Fresh) {
            $log = Get-KitStartLogPath $Kit
            $dir = Split-Path -Parent $log
            New-Item -ItemType Directory -Force -Path $dir | Out-Null
            # (row 508: .1 kept as .2, so a local co-op start is still in the zip after two later plain starts)
            $one = Join-Path $dir 'start-log.1.txt'
            if (Test-Path -LiteralPath $one) { try { Move-Item -LiteralPath $one -Destination (Join-Path $dir 'start-log.2.txt') -Force -ErrorAction Stop } catch { } }
            if (Test-Path -LiteralPath $log) { Move-Item -LiteralPath $log -Destination $one -Force -ErrorAction Stop }
        } elseif ($env:OOT_COOP_START_LOG) {
            $log = $env:OOT_COOP_START_LOG
        } else {
            return $false
        }
        Start-Transcript -LiteralPath $log -Append -Force -ErrorAction Stop | Out-Null
        $env:OOT_COOP_START_LOG = $log
        $global:KitStartLogOn = $true
        return $true
    } catch {
        return $false
    }
}

# Stops this process's copy for a child that writes the file itself (play.ps1, update.ps1): whether it was on, for
# Resume-KitStartLog after the child.
function Suspend-KitStartLog {
    if (-not $global:KitStartLogOn) { return $false }
    $global:KitStartLogOn = $false
    try { Stop-Transcript -ErrorAction Stop | Out-Null } catch { }
    return $true
}
function Resume-KitStartLog([bool]$Was) {
    if ($Was) { [void](Start-KitStartLog '') }
}

# The Nucleus Co-op handler (nucleus\OoTCoop.js in the kit) is copied into Nucleus's handlers folder by hand once, and
# an update of the kit did not replace it there: the instances kept an old handler's ways (only DLLs brought over).
# So every build and every Update.bat puts the kit's handler over each copy found. Found: the Nucleus folder of each
# instance the handler noted (<game>\nucleus-players\instances.txt, "<player>=<Nucleus>\content\<game>\Instance<n>"),
# and "<drive>:\Nucleus Coop" and "<drive>:\Nucleus" (where the handler's README puts it) on each fixed drive. Only a handlers folder that already has OoTCoop.js is changed (a
# Nucleus the player never set up for co-op is left alone). Returns the handlers files replaced; never throws.
function Update-KitNucleusHandler([string]$Kit, [string]$Game = '', [string[]]$Roots = $null) {
    $done = @()
    try {
        $src = Join-Path $Kit 'nucleus\OoTCoop.js'
        if (-not (Test-Path -LiteralPath $src)) { return $done }
        if (-not $Game) { $Game = Get-KitHookshotGame $Kit }
        $dirs = @()
        $noted = Join-Path $Game 'nucleus-players\instances.txt'
        if (Test-Path -LiteralPath $noted) {
            foreach ($l in Get-Content -LiteralPath $noted) {
                $i = $l.IndexOf('=')
                if ($i -lt 1) { continue }
                $inst = $l.Substring($i + 1).Trim()
                $up = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $inst))
                if ($up) { $dirs += Join-Path $up 'handlers' }
            }
        }
        if ($null -eq $Roots) {
            $Roots = @([System.IO.DriveInfo]::GetDrives() | Where-Object { $_.DriveType -eq 'Fixed' -and $_.IsReady } |
                       ForEach-Object { $r = $_.RootDirectory.FullName; (Join-Path $r 'Nucleus Coop'), (Join-Path $r 'Nucleus') })
        }
        foreach ($r in $Roots) { $dirs += Join-Path $r 'handlers' }
        $want = [System.IO.File]::ReadAllBytes($src)
        $seen = @{}
        foreach ($d in $dirs) {
            $to = Join-Path $d 'OoTCoop.js'
            $key = $to.ToLowerInvariant()
            if ($seen[$key]) { continue }
            $seen[$key] = $true
            if (-not (Test-Path -LiteralPath $to)) { continue }
            $have = [System.IO.File]::ReadAllBytes($to)
            if ([System.Linq.Enumerable]::SequenceEqual($have, $want)) { continue }
            try {
                [System.IO.File]::WriteAllBytes($to, $want)
                Write-Host "Nucleus Co-op: its OoT Co-op handler is now this kit's ($to)."
                $done += $to
            } catch {
                Write-Host "Nucleus Co-op: could not replace $to ($($_.Exception.Message)); copy the kit's nucleus\OoTCoop.js there."
            }
        }
    } catch {
        Write-Host "Nucleus Co-op: its handler was not checked: $($_.Exception.Message)"
    }
    return $done
}

# Is this relative path a game's own log (the game's text log, the hookshot log, or the run log of a profile)? Used by
# collect-logs.ps1 to cap the logs' copies (fix-discord-u16); one place names the files, the guard in
# tests\kit_v4_paths_test.ps1 keeps the other scripts free of them.
function Test-KitGameLogPath([string]$Path) {
    return ($Path -match '(?i)(^|\\)(longshot_log[^\\]*\.txt|hookshot_log[^\\]*\.txt|squadala-run[^\\]*\.log)$')
}
