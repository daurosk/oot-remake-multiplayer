# Masks what identifies a player in text that collect-logs.ps1 puts into the zip, and writes that zip (Write-LogZip, at the end).
# Dot-source it. Each IPv4/IPv6 address becomes its kind with a number, so a reader can
# still see which lines mean the same machine: <lan-1>, <tailscale-1>, <hamachi-1>,
# <radmin-1>, <loopback-1>, <public-1>. Ports stay. MAC addresses become <mac>, the
# Windows user name (in C:\Users\<name> and on its own) becomes <user>, the PC name <pc>,
# and a set password (password = ..., server_password = ...) becomes (removed).
# Works on strings only; tools\release\tests\log_mask_test.ps1 checks it.

# A new state: one per zip, so the same address gets the same tag in every file.
function New-MaskState { @{ Tags = @{}; Counts = @{} } }

# The kind of an IPv4 address, or '' when it should stay (not an address, 0.0.0.0,
# 255.255.255.255).
function Get-MaskKind4([string]$Address) {
    if ($Address -notmatch '^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$') { return '' }
    $o = @([int]$Matches[1], [int]$Matches[2], [int]$Matches[3], [int]$Matches[4])
    foreach ($x in $o) { if ($x -gt 255) { return '' } }
    if ($Address -eq '0.0.0.0' -or $Address -eq '255.255.255.255') { return '' }
    if ($o[0] -eq 127) { return 'loopback' }
    if ($o[0] -eq 10 -or ($o[0] -eq 172 -and $o[1] -ge 16 -and $o[1] -le 31) -or
        ($o[0] -eq 192 -and $o[1] -eq 168) -or ($o[0] -eq 169 -and $o[1] -eq 254)) { return 'lan' }
    if ($o[0] -eq 100 -and $o[1] -ge 64 -and $o[1] -le 127) { return 'tailscale' }
    if ($o[0] -eq 25) { return 'hamachi' }
    if ($o[0] -eq 26) { return 'radmin' }
    return 'public'
}

# The kind of an IPv6 address, or '' when it is not one (or is :: alone).
function Get-MaskKind6([string]$Address) {
    $a = $Address -replace '%.*$', ''
    if ($a -notmatch ':' ) { return '' }
    $ip = $null
    if (-not [System.Net.IPAddress]::TryParse($a, [ref]$ip)) { return '' }
    if ($ip.AddressFamily -ne [System.Net.Sockets.AddressFamily]::InterNetworkV6) { return '' }
    $b = $ip.GetAddressBytes()
    if (($b | Measure-Object -Sum).Sum -eq 0) { return '' }
    if ([System.Net.IPAddress]::IsLoopback($ip)) { return 'loopback' }
    if ($b[0] -eq 0xfe -and ($b[1] -band 0xc0) -eq 0x80) { return 'lan' }
    if ($b[0] -eq 0xfd -and $b[1] -eq 0x7a -and $b[2] -eq 0x11 -and $b[3] -eq 0x5c -and $b[4] -eq 0xa1 -and $b[5] -eq 0xe0) { return 'tailscale' }
    if (($b[0] -band 0xfe) -eq 0xfc) { return 'lan' }
    if ($b[0] -eq 0x26 -and $b[1] -eq 0x20 -and $b[2] -eq 0x00 -and $b[3] -eq 0x9b -and
        (($b[4..11] | Measure-Object -Sum).Sum -eq 0)) { return 'hamachi' }
    return 'public'
}

function Get-MaskTag([hashtable]$State, [string]$Kind, [string]$Key) {
    $key = $Key.ToLowerInvariant()
    if (-not $State.Tags.ContainsKey($key)) {
        $n = 1 + [int]$State.Counts[$Kind]
        $State.Counts[$Kind] = $n
        $State.Tags[$key] = "<$Kind-$n>"
    }
    $State.Tags[$key]
}

# The masked text. $UserName and $PcName default to this PC's; tests pass their own.
function Protect-LogText([string]$Text, [hashtable]$State,
                         [string]$UserName = $env:USERNAME, [string]$PcName = $env:COMPUTERNAME) {
    if (-not $Text) { return $Text }
    $t = $Text
    # Passwords and other secrets (password = ..., server_password=..., Password : ...,
    # --password x): a set value becomes (removed); an empty one stays empty, so a reader
    # sees none was set.
    $t = [regex]::Replace($t, '(?im)^([ \t]*[\w.]*(?:password|secret|token)\w*[ \t]*[=:])[ \t]*[^\s][^\r\n]*', '$1 (removed)')
    $t = [regex]::Replace($t, '(?i)(?<![\w-])(--?[\w-]*(?:password|secret|token)[\w-]*)(?:[ \t]+|=)(?!-)\S+', '$1 (removed)')
    # An invite code holds the join password (docs/play-online.md): never in a shared log.
    $t = [regex]::Replace($t, '(?i)(invite code:?)[ \t]*[A-Z2-9][A-Z2-9-]{9,}', '$1 (removed)')
    # MAC addresses first (their colon form would otherwise look like IPv6 groups), also
    # the dotted form aabb.ccdd.eeff.
    $t = [regex]::Replace($t, '(?<![0-9A-Fa-f:-])(?:[0-9A-Fa-f]{2}([:-]))(?:[0-9A-Fa-f]{2}\1){4}[0-9A-Fa-f]{2}(?![0-9A-Fa-f:-])', '<mac>')
    $t = [regex]::Replace($t, '(?<![\w.])[0-9A-Fa-f]{4}\.[0-9A-Fa-f]{4}\.[0-9A-Fa-f]{4}(?![\w.])', '<mac>')
    # IPv6 (before IPv4, so ::ffff:1.2.3.4 is one address: the dotted ending is tried
    # first). A mapped IPv4 (::ffff:a.b.c.d) gets the tag of that IPv4.
    $t = [regex]::Replace($t, '(?<![\w:.])(?:[0-9A-Fa-f]{0,4}:){2,7}(?:\d{1,3}(?:\.\d{1,3}){3}|[0-9A-Fa-f]{0,4})(?:%[\w.-]+)?(?![\w:]|\.\d)', {
        param($m)
        $kind = Get-MaskKind6 $m.Value
        if (-not $kind) { return $m.Value }
        $ip = [System.Net.IPAddress]::Parse(($m.Value -replace '%.*$', ''))
        if ($ip.IsIPv4MappedToIPv6) {
            $v4 = $ip.MapToIPv4().ToString()
            $kind4 = Get-MaskKind4 $v4
            if ($kind4) { return Get-MaskTag $State $kind4 $v4 }
        }
        Get-MaskTag $State $kind $ip.ToString()
    })
    # IPv4: four numbers, not part of a longer dotted number and not a version (1.1.1,
    # 10.0.26200.0 and v1.2.3.4 stay).
    $t = [regex]::Replace($t, '(?<![\d.vV])\d{1,3}(?:\.\d{1,3}){3}(?![\d]|\.\d)', {
        param($m)
        $kind = Get-MaskKind4 $m.Value
        if (-not $kind) { return $m.Value }
        Get-MaskTag $State $kind $m.Value
    })
    # A host name typed as the server (server = myhost.example.org) becomes <host>;
    # localhost and masked addresses stay.
    $t = [regex]::Replace($t, '(?im)^([ \t]*server[ \t]*=[ \t]*)(?!localhost\b)([A-Za-z][\w.-]*)', '$1<host>')
    # The user name in paths (C:\Users\name, C:/Users/name, \\?\C:\Users\name).
    $t = [regex]::Replace($t, '(?i)([A-Z]:[\\/]+Users[\\/]+)[^\\/\r\n"''<>|:*?]+', '$1<user>')
    # A Steam account's number in a Steam path (Steam\userdata\<number>\config\shortcuts.vdf: Tools\Add to Steam.bat, the update).
    $t = [regex]::Replace($t, '(?i)(\buserdata[\\/]+)\d+(?=[\\/]|\b)', '$1<steam-id>')
    # The user name and the PC name on their own, whole words only. A short or common
    # user name (Link, User, Admin, Player) would mangle every log line, so the user name
    # needs 5 letters or more and must not be one of those.
    $common = @('admin', 'administrator', 'user', 'users', 'owner', 'player', 'guest', 'link', 'zelda', 'navi', 'default', 'public')
    foreach ($p in @(@($UserName, '<user>', 5), @($PcName, '<pc>', 3))) {
        if ($p[0] -and $p[0].Length -ge $p[2] -and $common -notcontains $p[0].ToLowerInvariant()) {
            $t = [regex]::Replace($t, '(?i)(?<![\w])' + [regex]::Escape($p[0]) + '(?![\w])', $p[1])
        }
    }
    $t
}

# Player report (Discord 2026-12-09, fix-discord-u16): one evening's five game logs were 230 MB, too big for /bugreport.
# Most of it is Longshot's own renderer statistics: gpu/vk/vk_replay.cpp log_frame_stats and its friends write a block
# of about 40 'vk:' lines every 600 presents (10 s) and every 120 presents, with no switch to turn them off (38 of a
# 67 MB log); 'vi:', 'nvn:' and 'vcores:' add their own every 5 s. The copy in the zip keeps the first $Keep lines of each
# such statistic (its numbers aside) and one in $Every after, and all of the last $TailLines lines (what led to a crash
# or a close); a line Longshot tagged [warn] or [error] is always kept. Then a copy still over $Cap characters keeps
# its start and its end (the most of it) with a line between saying how much was left out. The file on the PC keeps
# everything. Returns the copy's text.
$script:KitLogStatsLine = [regex]::new('^\[hos [^\]]+\] (?:vk|vi|nvn|vcores): ', [System.Text.RegularExpressions.RegexOptions]::Compiled)
$script:KitLogNumber = [regex]::new('0x[0-9a-fA-F]+|[0-9]+(?:\.[0-9]+)?', [System.Text.RegularExpressions.RegexOptions]::Compiled)
function Compress-KitGameLog([string]$Text, [long]$Cap = 0, [int]$Keep = 3, [int]$Every = 30, [int]$TailLines = 3000) {
    $lines = $Text.Split([char]10)
    $tailFrom = $lines.Length - $TailLines
    $seen = New-Object 'System.Collections.Generic.Dictionary[string,int]'
    $sb = New-Object System.Text.StringBuilder ($Text.Length)
    $left = 0
    for ($i = 0; $i -lt $lines.Length; $i++) {
        $l = $lines[$i]
        if ($i -lt $tailFrom -and $script:KitLogStatsLine.IsMatch($l)) {
            $shape = $script:KitLogNumber.Replace($l, '#')
            $n = 0
            [void]$seen.TryGetValue($shape, [ref]$n)
            $n++
            $seen[$shape] = $n
            if ($n -gt $Keep -and ($n % $Every) -ne 0) { $left++; continue }
        }
        [void]$sb.Append($l)
        if ($i -lt $lines.Length - 1) { [void]$sb.Append([char]10) }
    }
    $out = $sb.ToString()
    $nl = if ($Text.Contains([string][char]13)) { "`r`n" } else { "`n" }
    if ($left -gt 0) {
        $out = "collect-logs: $left lines of the emulator's repeated statistics (vk:, vi:, nvn:, vcores:) left out of this copy: " +
            "the first $Keep of each and one in $Every after, and all of the last $TailLines lines. The file on the PC has them all.$nl" + $out
    }
    if ($Cap -gt 0 -and $out.Length -gt $Cap) {
        $head = [int][Math]::Min([long]2MB, [long]($Cap / 8))
        $headEnd = $out.IndexOf([char]10, $head)
        if ($headEnd -lt 0) { $headEnd = $head } else { $headEnd++ }
        $tailStart = $out.IndexOf([char]10, $out.Length - ($Cap - $headEnd))
        if ($tailStart -lt $headEnd) { $tailStart = $headEnd } else { $tailStart++ }
        $cut = $tailStart - $headEnd
        $out = $out.Substring(0, $headEnd) +
            "collect-logs: ... $([Math]::Round($cut / 1MB, 1)) MB of the middle of this log left out of this copy (the zip has its start and its end; the file on the PC has it all) ...$nl" +
            $out.Substring($tailStart)
    }
    $out
}

# Writes the staged folder into a standard zip: '/' between folders (Compress-Archive in Windows
# PowerShell 5.1 writes '\', which unzip tools warn about), one entry per file, no './' and no
# folder entries. .NET's ZipArchive only, so a PC without System32\tar.exe gets the same zip.
# A zip left half-written by an error is removed before the error goes on.
function Write-LogZip([string]$Stage, [string]$Zip) {
    Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
    $root = [System.IO.Path]::GetFullPath($Stage).TrimEnd('\', '/') + '\'
    if (Test-Path -LiteralPath $Zip) { Remove-Item -LiteralPath $Zip -Force }
    $done = $false
    $archive = [System.IO.Compression.ZipFile]::Open($Zip, [System.IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($f in @(Get-ChildItem -LiteralPath $root -Recurse -File -Force | Sort-Object FullName)) {
            $name = $f.FullName.Substring($root.Length).Replace('\', '/')
            [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $f.FullName, $name,
                [System.IO.Compression.CompressionLevel]::Optimal)
        }
        $done = $true
    } finally {
        $archive.Dispose()
        if (-not $done) { Remove-Item -LiteralPath $Zip -Force -ErrorAction SilentlyContinue }
    }
}
