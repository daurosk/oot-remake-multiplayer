# Tests for the hosting helpers (tools/release/kit/scripts/hosting.ps1): address kinds, the
# "give your friends" block, what Join.bat accepts, the join watch and the host self-check.
# No network and no firewall: every input is given as data.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\hosting_test.ps1
# Exits 1 when a check fails.
$ErrorActionPreference = 'Stop'
. (Join-Path (Split-Path -Parent $PSScriptRoot) 'kit\scripts\hosting.ps1')

$failed = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}
function Addr([string]$A, [string]$Alias) { [pscustomobject]@{ Address = $A; Alias = $Alias } }

# Address kinds.
$kinds = @{ '25.1.2.3' = 'hamachi'; '26.12.34.56' = 'radmin'; '100.64.0.1' = 'tailscale'; '100.127.255.1' = 'tailscale'
    '100.128.0.1' = 'public'; '192.168.1.20' = 'lan'; '10.0.0.5' = 'lan'; '172.16.0.1' = 'lan'; '172.32.0.1' = 'public'
    '127.0.0.1' = 'loopback'; '169.254.3.4' = 'link-local'; '8.8.8.8' = 'public'; '256.1.1.1' = ''; '26.1.2' = ''; 'abc' = '' }
foreach ($k in $kinds.Keys) { Check ((Get-AddressKind $k) -eq $kinds[$k]) "kind of $k is '$($kinds[$k])'" }

# The addresses to give: VPN first, then internet, then LAN; nothing else.
$local = @((Addr '192.168.1.20' 'Wi-Fi'), (Addr '127.0.0.1' 'Loopback'), (Addr '169.254.9.9' 'Ethernet 2'), (Addr '26.12.34.56' 'Radmin VPN'))
$list = Get-JoinAddresses $local '81.2.3.4'
Check (($list | ForEach-Object { $_.Kind }) -join ',' -eq 'radmin,public,lan') 'order: VPN, internet, home network'
Check ((Get-BestJoinAddress $list 27510) -eq '26.12.34.56') 'the VPN address is copied'
Check ((Get-BestJoinAddress $list 27600) -eq '26.12.34.56:27600') 'another port is added to the copied address'
$list = Get-JoinAddresses @((Addr '192.168.1.20' 'Wi-Fi')) '81.2.3.4'
Check ((Get-BestJoinAddress $list 27510) -eq '81.2.3.4') 'no VPN: the internet address is copied'
$list = Get-JoinAddresses @((Addr '192.168.1.20' 'Wi-Fi')) ''
Check ((Get-BestJoinAddress $list 27510) -eq '192.168.1.20') 'no VPN, no internet address: the LAN address'
$list = @(Get-JoinAddresses $local '81.2.3.4' '26.12.34.56')
Check ($list.Count -eq 1 -and $list[0].Address -eq '26.12.34.56') 'server_bind: only that address is shown'
Check ((Get-BestJoinAddress @() 27510) -eq '') 'no address: nothing copied'

# The block.
$block = (Format-JoinBlock (Get-JoinAddresses $local '81.2.3.4') 27510 $false '' '26.12.34.56') -join "`n"
Check ($block -match 'Give your friends ONE of these') 'block: the heading'
Check ($block -match '26\.12\.34\.56\s+Over Radmin VPN' -and $block -match '81\.2\.3\.4\s+Over the internet, ONLY if you forwarded' -and $block -match '192\.168\.1\.20\s+Same house') 'block: each line says when to use it'
Check ($block -match 'Copied to the clipboard: 26\.12\.34\.56') 'block: says what was copied'
Check ($block -match 'server_allow') 'block: internet address shown, no server_allow: says to set it'
Check ($block -match 'check-hosting\.cmd') 'block: names the self-check'
$block = (Format-JoinBlock (Get-JoinAddresses @((Addr '192.168.1.20' 'Wi-Fi')) '') 27510 $true '' '') -join "`n"
Check ($block -match 'internet address: not found' -and $block -match 'api\.ipify\.org') 'block: a failed lookup says how to find the address'
Check ($block -match 'Radmin VPN or Hamachi') 'block: no VPN: suggests one'
$block = (Format-JoinBlock (Get-JoinAddresses $local '') 27510 $false '26.1.1.1' '') -join "`n"
Check ($block -match 'Only these addresses may join \(server_allow\): 26\.1\.1\.1') 'block: names server_allow'

# What Join.bat accepts.
$cases = @(
    @(' 26.12.34.56 ', '26.12.34.56', ''), @('26.12.34.56.', '26.12.34.56', ''), @('26.12.34.56:27511', '26.12.34.56', '27511'),
    @('"25.1.2.3 : 27510"', '25.1.2.3', '27510'), @('udp://81.2.3.4/', '81.2.3.4', ''), @('localhost', '127.0.0.1', ''),
    @('my-pc.example.org', 'my-pc.example.org', ''), @("26.12.34.56`t", '26.12.34.56', ''))
foreach ($c in $cases) {
    $r = ConvertTo-JoinAddress $c[0]
    Check ($r -and $r.Server -eq $c[1] -and $r.Port -eq $c[2]) "join: '$($c[0])' -> $($c[1]) port '$($c[2])'"
}
foreach ($bad in @('', '26.1.2', '26.1.2.300', '1.2.3.4:0', '1.2.3.4:70000', 'a b;c', '1.2.3.4:x')) {
    Check ($null -eq (ConvertTo-JoinAddress $bad)) "join: '$bad' is refused"
}
$help = (Get-JoinFailureHelp '26.1.2.3') -join "`n"
Check ($help -match '1\. Wrong address' -and $help -match '2\. The host''s firewall' -and $help -match '3\. The VPN.*Radmin VPN') 'help: three causes, VPN for a 26.x address'
Check ((Get-JoinFailureHelp '81.2.3.4') -join "`n" -match 'forward UDP port') 'help: router forwarding for an internet address'
Check ((Get-JoinFailureHelp '192.168.1.20') -join "`n" -match 'inside the host''s house') 'help: same house for a LAN address'

# The join watch.
Check ((Get-JoinState '') -eq '') 'watch: no log yet'
Check ((Get-JoinState "x`ncoop: on, server 26.1.2.3:27510, name 'Saria'`n") -eq 'trying') 'watch: co-op started'
Check ((Get-JoinState "coop: on, server a:1, name 'S'`nI coop: welcomed as player 2 on a:1`n") -eq 'welcomed') 'watch: welcomed'
Check ((Get-JoinState "coop: on, server a:1, name 'S'`nW coop: server refused: name taken`r`n") -eq 'refused: name taken') 'watch: refused, with the reason'

# The self-check.
$exe = 'C:\Games\oot-coop\server\coop_server.exe'
function Rule([string]$Name, [bool]$Allow = $true, [string]$Program = $exe, [string]$Profile = 'Private', [string]$Remote = 'LocalSubnet', [string]$Proto = 'UDP', [string]$Port = '27510') {
    [pscustomobject]@{ Name = $Name; Enabled = $true; Inbound = $true; Allow = $Allow; Program = $Program; Protocol = $Proto; LocalPort = $Port; RemoteAddress = $Remote; Profile = $Profile }
}
function Findings($Rules, $Listen = @([pscustomobject]@{ LocalAddress = '0.0.0.0' }), $Local = @((Addr '192.168.1.20' 'Wi-Fi')), $Profiles = @(), $Access = @{ Allow = ''; Bind = '' }) {
    Get-HostingFindings $exe 27510 $Rules $Listen $Local $Profiles $Access
}
function Text($F, [string]$Level) { ($F | Where-Object { $_.Level -eq $Level } | ForEach-Object { $_.Lines }) -join "`n" }

$f = Findings @((Rule 'OoT co-op server UDP 27510'))
Check (-not (Text $f 'problem')) 'check: a LAN rule for the program, server running: no problem'
Check ((Text $f 'ok') -match 'every network' -and (Text $f 'ok') -match '192\.168\.1\.20') 'check: lists the networks it listens on'
Check ((Text $f 'note') -match 'server_allow is not set') 'check: says server_allow is not set'
Check ((Text $f 'ok') -match 'makes a new random one' -and (Text $f 'note') -notmatch 'join password') 'check: no server_password: Host.bat makes one (every session has one)'
$f = Findings @((Rule 'OoT co-op server UDP 27510')) -Access @{ Allow = ''; Bind = ''; Password = 'hunter2' }
Check ((Text $f 'ok') -match 'A join password is set' -and ((Text $f 'ok') + (Text $f 'note')) -notmatch 'hunter2') 'check: a join password is named as set, never printed'
$f = Findings @()
Check ((Text $f 'problem') -match 'No firewall rule' -and (Text $f 'problem') -match [regex]::Escape("program=`"$exe`" protocol=UDP localport=27510 profile=private remoteip=localsubnet")) 'check: no rule: prints the program-scoped LAN rule'
$f = Findings @() -Local @((Addr '192.168.1.20' 'Wi-Fi'), (Addr '25.4.5.6' 'Hamachi'))
Check ((Text $f 'problem') -match 'Over Hamachi:' -and (Text $f 'problem') -match 'profile=any remoteip=25\.0\.0\.0/8') 'check: on Hamachi: prints the Hamachi rule'
$f = Findings @() -Access @{ Allow = '81.9.9.9, 82.1.1.1'; Bind = '' }
Check ((Text $f 'problem') -match 'profile=private remoteip=81\.9\.9\.9,82\.1\.1\.1') 'check: port forwarding rule takes server_allow as remoteip'
Check ((Text $f 'ok') -match 'server_allow\): 81\.9\.9\.9') 'check: names server_allow'
$f = Findings @((Rule 'coop_server.exe' $false), (Rule 'OoT co-op server UDP 27510'))
Check ((Text $f 'problem') -match 'BLOCKS' -and (Text $f 'problem') -match 'delete rule name=all dir=in program=') 'check: a block rule is found, with the command to remove it'
$f = Findings @((Rule 'OoT co-op server UDP 27510' $true ''))
Check ((Text $f 'problem') -match 'any program' -and (Text $f 'problem') -match 'delete rule name="OoT co-op server UDP 27510"') 'check: a rule without program= is called too wide'
$f = Findings @((Rule 'r' $true $exe 'Private' 'LocalSubnet' 'TCP'))
Check ((Text $f 'problem') -match 'No firewall rule') 'check: a TCP-only rule does not count'
$f = Findings @((Rule 'r' $true $exe 'Private' 'Any' 'UDP' '27000-28000'))
Check (-not (Text $f 'problem')) 'check: a port range covering the port counts'
$f = Findings @((Rule 'r')) -Local @((Addr '26.1.2.3' 'Radmin VPN')) -Profiles @([pscustomobject]@{ Alias = 'Radmin VPN'; Category = 'Public' })
Check ((Text $f 'problem') -match 'Radmin VPN adapter a Public network' -and (Text $f 'problem') -match 'remoteip=26\.0\.0\.0/8') 'check: VPN on a Public network, rule only Private: says so'
$f = Findings @((Rule 'r')) -Profiles @([pscustomobject]@{ Alias = 'Wi-Fi'; Category = 'Public' })
Check ((Text $f 'problem') -match "home network 'Wi-Fi' Public" -and (Text $f 'problem') -match 'Private network') 'check: home network called Public: says to make it Private'
$f = Findings @((Rule 'r')) -Profiles @([pscustomobject]@{ Alias = 'Wi-Fi'; Category = 'Private' })
Check (-not (Text $f 'problem')) 'check: home network Private: no problem'
$f = Findings @((Rule 'r' $true $exe 'Any' 'Any'))
Check ((Text $f 'note') -match 'any Public network') 'check: an open rule on Public networks is noted'
$f = Findings @((Rule 'r')) -Listen @()
Check ((Text $f 'problem') -match 'not running') 'check: server not running'
$f = Findings @((Rule 'r')) -Listen @([pscustomobject]@{ LocalAddress = '25.4.5.6' })
Check ((Text $f 'ok') -match 'only on 25\.4\.5\.6') 'check: server_bind: names the one address'
$f = Findings $null
Check ((Text $f 'note') -match 'Could not read the Windows Firewall') 'check: unreadable rules are a note, not a crash'
$block = (Format-JoinBlock (Get-JoinAddresses $local '') 27510 $false '' '' '26.12.34.56') -join "`n"
Check ($block -match '26\.12\.34\.56\s+A second game on this same PC' -and $block -notmatch '127\.0\.0\.1') 'block: server_bind: the same-PC line gives the bound address'
$f = Findings @()
Check ((Text $f 'problem') -match 'Set server_allow' -and (Text $f 'problem') -notmatch 'profile=private remoteip=\s*$' -and (Text $f 'problem') -notmatch 'profile=private(?! remoteip)') 'check: no server_allow: no port forwarding rule open to everyone'
$f = Findings @() -Access @{ Allow = '81.9.9.9; rm'; Bind = '' }
Check ((Text $f 'problem') -match 'is not a list of addresses' -and (Text $f 'problem') -notmatch 'remoteip=81\.9\.9\.9;') 'check: a bad server_allow is named, not printed into a command'

# --- Joining through a relay (relay-join.ps1) ---
. (Join-Path (Split-Path -Parent $PSScriptRoot) 'kit\scripts\relay-join.ps1')
. (Join-Path (Split-Path -Parent $PSScriptRoot) 'kit\scripts\invite.ps1')
. (Join-Path (Split-Path -Parent $PSScriptRoot) 'kit\scripts\kit-paths.ps1')
$j = ConvertTo-RelayJoin ' abcd-efgh@relay.example.net:27600. '
Check ($j -and $j.Code -eq 'ABCDEFGH' -and $j.Relay -eq 'relay.example.net' -and $j.Port -eq 27600) 'relay: a pasted join code with its relay and port'
$j = ConvertTo-RelayJoin 'ABCDEFGH@1.2.3.4'
Check ($j -and $j.Port -eq 27530 -and $j.Relay -eq '1.2.3.4') 'relay: no port is the relay port 27530'
Check ((Format-RelayJoin $j) -eq 'ABCD-EFGH@1.2.3.4:27530') 'relay: shown as the host''s window shows it'
foreach ($bad in @('ABCD-EFGH', 'ABCD-EFGH@', 'ABCD-EFGH@1.2.3.4:0', '26.1.2.3', 'ABCD-EFGH@bad;host',
        'ab@1.2.3.4', 'forest.gang@1.2.3.4', ('x' * 25) + '@1.2.3.4')) {
    Check (-not (ConvertTo-RelayJoin $bad)) "relay: '$bad' is not a join code or room name with a relay"
}
$r = ConvertTo-RelayJoin 'lake-gang@1.2.3.4'
Check ($r -and $r.Code -eq 'LAKEGANG' -and $r.Room -eq 'lake-gang') 'relay: laid out as a code and a room name too: both, the code first'
$r = ConvertTo-RelayJoin 'bird-song@1.2.3.4'
Check ($r -and -not $r.Code -and $r.Room -eq 'bird-song') 'relay: laid out as a code, but I and O are no code letters: a room'
Check ((Get-RelayLookupHelp 'unknown' (ConvertTo-RelayJoin 'lake-gang@1.2.3.4')) -join ' ' -match "no join code or room 'lake-gang'") 'relay: unknown as both is said once'

# The game's host copies its relay line with the join password after it (private-lobby-fix): Join.bat takes both.
$r = ConvertTo-RelayJoin ' Drumstick@159.54.182.85:27530 KQ7MZ3XAHN4PWR8TBC2D '
Check ($r -and $r.Room -eq 'Drumstick' -and $r.Relay -eq '159.54.182.85' -and $r.Port -eq 27530 -and $r.Password -eq 'KQ7MZ3XAHN4PWR8TBC2D') 'relay: a room line with its password after it'
$r = ConvertTo-RelayJoin 'abcd-efgh @ relay.example.net pw@x!'
Check ($r -and $r.Code -eq 'ABCDEFGH' -and $r.Relay -eq 'relay.example.net' -and $r.Password -eq 'pw@x!') 'relay: a code line with a password (an @ in it too)'
$r = ConvertTo-RelayJoin 'forest-gang@1.2.3.4'
Check ($r -and $null -eq $r.Password) 'relay: a line without a password has none'
Check (-not (ConvertTo-RelayJoin 'forest-gang@1.2.3.4 two words')) 'relay: a password with a space is no line'
$r = ConvertTo-RelayJoin 'forest-gang@relay.example.net :27600'
Check ($r -and $r.Port -eq 27600 -and $null -eq $r.Password) 'relay: a port apart from its relay is the port, not a password'
$r = ConvertTo-RelayJoin 'forest-gang@relay.example.net : 27600 pw:1'
Check ($r -and $r.Port -eq 27600 -and $r.Password -eq 'pw:1') 'relay: a port apart from its relay, then the password'

# Room names (issue 261): name@relay, kept as typed; a name shaped like a code gets both.
$r = ConvertTo-RelayJoin ' Forest-Gang@relay.example.net:27600 '
Check ($r -and -not $r.Code -and $r.Room -eq 'Forest-Gang' -and $r.Relay -eq 'relay.example.net' -and $r.Port -eq 27600) 'relay: a room name with its relay and port'
Check ((Format-RelayJoin $r) -eq 'Forest-Gang@relay.example.net:27600') 'relay: a room is shown as typed'
$r = ConvertTo-RelayJoin 'ABCD-EFG@1.2.3.4'
Check ($r -and -not $r.Code -and $r.Room -eq 'ABCD-EFG' -and $r.Port -eq 27530) 'relay: seven letters and a dash is a room name, not a code'
$r = ConvertTo-RelayJoin 'zeldafan@1.2.3.4'
Check ($r -and $r.Code -eq 'ZELDAFAN' -and $r.Room -eq 'zeldafan') 'relay: a room name shaped like a code is tried as both'
$r = ConvertTo-RelayJoin 'lake_gang_01@1.2.3.4'
Check ($r -and -not $r.Code -and $r.Room -eq 'lake_gang_01') 'relay: underscores and digits are room letters'
$rb = Get-RelayRoomLookupBytes 'forest-gang'
Check ($rb.Length -eq 17 -and $rb[4] -eq 0x11 -and $rb[5] -eq 11 -and $rb[6] -eq [byte][char]'f') 'relay: the room lookup datagram (server/relay_wire.hpp)'
$roomJoin = ConvertTo-RelayJoin 'forest-gang@1.2.3.4'
Check ((Get-RelayLookupHelp 'ok' $roomJoin) -join ' ' -match "Room 'forest-gang' found") 'relay: a found room is said'
Check ((Get-RelayLookupHelp 'unknown' $roomJoin) -join ' ' -match "no room 'forest-gang'") 'relay: an unknown room is explained'
Check ((Get-RelayLookupHelp 'no-answer' $roomJoin) -join ' ' -match 'before room names') 'relay: an old relay is named for a room'
Check ((Invoke-RelayRoomLookup '127.0.0.1' 9 'forest-gang') -eq 'no-answer') 'relay: nobody on the port is no answer for a room too'
Check (-not (ConvertTo-JoinAddress 'ABCD-EFGH@1.2.3.4')) 'relay: a join code is not taken as a plain address'
$bytes = Get-RelayLookupBytes 'ABCDEFGH'
Check ($bytes.Length -eq 13 -and $bytes[0] -eq 0x4F -and $bytes[4] -eq 0x10 -and $bytes[5] -eq [byte][char]'A') 'relay: the lookup datagram (server/relay_wire.hpp)'
Check ((ConvertFrom-RelayFound ([byte[]](0x4F, 0x43, 0x52, 1, 0x90, 0))) -eq 'ok') 'relay: answer ok'
Check ((ConvertFrom-RelayFound ([byte[]](0x4F, 0x43, 0x52, 1, 0x90, 1))) -eq 'unknown') 'relay: answer unknown code'
Check ((ConvertFrom-RelayFound ([byte[]](0x4F, 0x43, 0x52, 1, 0x90, 2))) -eq 'slow-down') 'relay: answer slow down'
Check ($null -eq (ConvertFrom-RelayFound ([byte[]](0x4F, 0x43, 0x52, 1, 0x81, 0)))) 'relay: another message is no answer'
Check ((Get-RelayLookupHelp 'unknown' $j) -join ' ' -match 'code changes every time') 'relay: an unknown code is explained'
Check ((Get-RelayLookupHelp 'no-answer' $j) -join ' ' -match 'No answer from the relay 1\.2\.3\.4') 'relay: no answer is explained'
Check ((Invoke-RelayLookup '127.0.0.1' 9 'ABCDEFGH') -eq 'no-answer') 'relay: nobody on the port is no answer'
$kitDir = Join-Path ([System.IO.Path]::GetTempPath()) ('relay-join-test-' + [guid]::NewGuid())
New-Item -ItemType Directory -Path $kitDir | Out-Null
Save-RelayJoin $kitDir $j '1.2.3.4'
$saved = Read-RelayJoin $kitDir
Check ($saved -and $saved.Text -eq 'ABCD-EFGH@1.2.3.4:27530' -and $saved.Address -eq '1.2.3.4') 'relay: the last join is kept for Enter'
Save-RelayJoin $kitDir $roomJoin '1.2.3.4'
$saved = Read-RelayJoin $kitDir
Check ($saved -and $saved.Text -eq 'forest-gang@1.2.3.4:27530') 'relay: the last room join is kept for Enter too'
Remove-Item -Recurse -Force $kitDir

# The host's coop_server arguments from coop-options.ini.
$h = Get-ServerHostingArgs @{ Upnp = $true; Relay = ''; RelayKey = '' } '' ''
Check ($h.Args.Count -eq 0 -and ($h.Notes -join ' ') -match 'NOT used') 'upnp: refused without a join password or server_allow'
$h = Get-ServerHostingArgs @{ Upnp = $true; Relay = ''; RelayKey = '' } 'secret' ''
Check (($h.Args -join ' ') -eq '--upnp') 'upnp: on with a join password'
$h = Get-ServerHostingArgs @{ Upnp = $false; Relay = ''; RelayKey = '' } '' '25.1.2.3'
Check ($h.Args.Count -eq 0) 'upnp: off by default'
$h = Get-ServerHostingArgs @{ Upnp = $false; Relay = 'relay.example.net:27530'; RelayKey = 'k' } 'secret' ''
Check (($h.Args -join ' ') -eq '--relay-via relay.example.net:27530 --relay-key-env OOT_COOP_RELAY_KEY') 'relay: via the relay, key in the environment'
$h = Get-ServerHostingArgs @{ Upnp = $false; Relay = 'relay.example.net:27530'; RelayKey = '' } '' '25.1.2.3'
Check ($h.Args.Count -eq 0 -and ($h.Notes -join ' ') -match 'NOT used') 'relay: refused without a join password, even with server_allow'
$h = Get-ServerHostingArgs @{ Upnp = $false; Relay = 'bad relay;x'; RelayKey = '' } 'secret' ''
Check ($h.Args.Count -eq 0 -and ($h.Notes -join ' ') -match 'not a relay address') 'relay: a bad address is named, not used'
$h = Get-ServerHostingArgs @{ Upnp = $false; Relay = 'relay.example.net:27530'; RelayKey = ''; RelayRoom = 'forest-gang' } 'secret' ''
Check (($h.Args -join ' ') -eq '--relay-via relay.example.net:27530 --relay-room forest-gang' -and ($h.Notes -join ' ') -match 'forest-gang@relay\.example\.net') 'relay: a room name goes to the server and is explained'
$h = Get-ServerHostingArgs @{ Upnp = $false; Relay = 'relay.example.net:27530'; RelayKey = ''; RelayRoom = 'no spaces here' } 'secret' ''
Check (($h.Args -join ' ') -eq '--relay-via relay.example.net:27530' -and ($h.Notes -join ' ') -match 'not a room name') 'relay: a bad room name is named, not used; the code still works'

# UPnP and the invite code need the join password; server_allow is not enough.
$h = Get-ServerHostingArgs @{ Upnp = $true; Invite = $true; Stun = ''; Relay = ''; RelayKey = '' } '' '25.1.2.3'
Check ($h.Args.Count -eq 0 -and ($h.Notes -join ' ') -match 'NOT used' -and ($h.Notes -join ' ') -match 'No invite code') 'upnp and invite: refused without a join password, even with server_allow'
$h = Get-ServerHostingArgs @{ Upnp = $true; Invite = $true; Stun = 'stun.example.net:3478, bad host;x'; Relay = ''; RelayKey = '' } 'secret' ''
Check (($h.Args -join ' ') -eq '--upnp --invite --stun stun.example.net:3478' -and ($h.Notes -join ' ') -match "'bad host;x' is not") 'upnp and invite: on with a join password, stun servers checked'

# The defaults when coop-options.ini says nothing: UPnP and the invite code on.
$optDir = Join-Path ([System.IO.Path]::GetTempPath()) ('hosting-test-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $optDir | Out-Null
$opt = Join-Path $optDir 'coop-options.ini'
[System.IO.File]::WriteAllText($opt, "# upnp = no`r`n# invite = no`r`n")
$a = Read-KitServerAccess $opt
Check ($a.Upnp -and $a.Invite -and $null -eq $a.Password) 'defaults: upnp and invite on, no password line'
Check ($a.Relay -eq '159.54.182.85:27530' -and $a.SameNetworkOpen) 'defaults: the project''s relay built in, the same network without the password'
[System.IO.File]::WriteAllText($opt, "upnp = no`r`ninvite = no`r`nstun_servers = a.example:1`r`n")
$a = Read-KitServerAccess $opt
Check (-not $a.Upnp -and -not $a.Invite -and $a.Stun -eq 'a.example:1') 'upnp = no and invite = no turn them off'
[System.IO.File]::WriteAllText($opt, "relay = relay.example.net`r`n# relay_room = not-this`r`nrelay_room = forest-gang `r`n")
$a = Read-KitServerAccess $opt
Check ($a.Relay -eq 'relay.example.net' -and $a.RelayRoom -eq 'forest-gang') 'relay_room is read (a commented one is not)'
Check (-not $a.ApproveJoins) 'approve_joins: off by default'
[System.IO.File]::WriteAllText($opt, "relay =`r`nsame_network_password = on`r`n")
$a = Read-KitServerAccess $opt
Check ($a.Relay -eq '159.54.182.85:27530' -and -not $a.SameNetworkOpen) 'an empty relay line is the built-in relay; same_network_password = on'
$h = Get-ServerHostingArgs @{ Upnp = $false; Relay = ''; RelayKey = ''; SameNetworkOpen = $true } 'secret' ''
Check (($h.Args -join ' ') -eq '--same-network-open') 'the same network: the server lets it in without the password'
[System.IO.File]::WriteAllText($opt, "approve_joins = on`r`n")
$a = Read-KitServerAccess $opt
Check ($a.ApproveJoins) 'approve_joins = on is read (issue 261)'
$h = Get-ServerHostingArgs @{ Upnp = $false; Relay = ''; RelayKey = ''; ApproveJoins = $true } 'secret' ''
Check (($h.Args -join ' ') -eq '--approve-joins' -and ($h.Notes -join ' ') -match '/allow or /deny') 'approve_joins: the server asks the host, and the window says how to answer'
# A public game holds each joiner for the host's answer unless public_approve_joins = off (fix-public-join-guard-0144).
[System.IO.File]::WriteAllText($opt, "public_game = on`r`n")
$a = Read-KitServerAccess $opt
Check ($a.PublicGame -and $a.PublicApproveJoins) 'public game: approve joins on without a line'
$h = Get-ServerHostingArgs $a 'secret' ''
Check (($h.Args -notcontains '--open-joins') -and ($h.Notes -join ' ') -match '/allow or /deny') 'public game: the server holds joiners and the window says how to answer'
[System.IO.File]::WriteAllText($opt, "public_game = on`r`npublic_approve_joins = off`r`n")
$a = Read-KitServerAccess $opt
Check (-not $a.PublicApproveJoins) 'public_approve_joins = off is read'
$h = Get-ServerHostingArgs $a 'secret' ''
Check ($h.Args -contains '--open-joins') 'public_approve_joins = off: --open-joins'
Remove-Item -Recurse -Force $optDir

# Invite codes: the server's vectors (tests/server/nat_test.cpp) read back here.
$r = ConvertFrom-InviteCode 'CHFSA-6JFPP-5AATB-UCVDW-EXFYG-ZH2J3-KSGWK-S2GA'
Check ($r.Ok -and $r.Address -eq '203.0.113.5' -and $r.Port -eq 27510 -and $r.Password -ceq 'ABCDEFGHJKLMNPQRSTUV') 'invite: a made password'
$r = ConvertFrom-InviteCode ' cmddg 3acpp 5be7d jqkuy lmmun fzgj5 5pfx5 y86ve qrwxf efr. '
Check ($r.Ok -and $r.Address -eq '198.51.100.2' -and $r.Password -ceq 'three-random-words') 'invite: the host''s own password, pasted loosely'
$good = 'CHFSA-6JFPP-5AATB-UCVDW-EXFYG-ZH2J3-KSGWK-S2GA'
$allCaught = $true
for ($i = 0; $i -lt $good.Length; $i++) {
    if ($good[$i] -eq '-') { continue }
    $c = $good.ToCharArray(); $c[$i] = if ($c[$i] -eq 'A') { 'B' } else { 'A' }
    if ((ConvertFrom-InviteCode (-join $c)).Ok) { $allCaught = $false }
}
Check $allCaught 'invite: every mistyped letter is caught'
Check (-not (ConvertFrom-InviteCode $good.Substring(0, $good.Length - 1)).Ok) 'invite: a missing letter is caught'
Check ((ConvertFrom-InviteCode 'EHDDG-3ACVT-ASCAS-DASCS-NB2JP-PE7EA-GJEUQ-WC2NA-MLPZ3-JS').Error -match 'ANSWER') 'invite: an answer code is named as one'
Check (-not (Test-InviteCodeText 'ABCD-EFGH') -and -not (Test-InviteCodeText '203.0.113.5') -and (Test-InviteCodeText $good)) 'invite: told apart from relay codes and addresses'
$p1 = New-JoinPassword; $p2 = New-JoinPassword
Check ($p1.Length -eq 20 -and $p1 -match '^[A-HJ-NP-Z2-9]{20}$' -and $p1 -ne $p2) 'invite: a made password is 20 letters (100 bits) and new each time'

# The public game's room (Get-KitPublicRoom): lower case as the relay keeps it; a bad override is skipped.
$acc = @{ RelayRoom = 'Forest-Gang' }
Check ((Get-KitPublicRoom $acc) -eq 'forest-gang') 'public room: relay_room in lower case'
Check ((Get-KitPublicRoom $acc ' Lake-12 ') -eq 'lake-12') 'public room: the override, trimmed, in lower case'
Check ((Get-KitPublicRoom $acc 'no spaces allowed') -eq 'forest-gang') 'public room: a bad override is skipped'
Check ((Get-KitPublicRoom @{ RelayRoom = '' } 'x') -match '^[a-z]+-\d{4}$') 'public room: nothing usable gives a ready one'
Check ((Get-KitPublicPassword (Get-KitPublicRoom $acc ' Lake-12 ')) -eq 'squadala-public-game:lake-12') 'public room: the password from the room as the game makes it'

if ($failed) { Write-Host "$failed failed"; exit 1 }
Write-Host 'all passed'
