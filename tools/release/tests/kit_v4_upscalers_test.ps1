# Tests for NVIDIA DLSS.bat / AMD FSR 4.bat / Intel XeSS.bat on a Longshot 4 kit (design-v4-dlss phase P1;
# tools/release/kit/scripts/upscalers-v4.ps1 and upscaler.ps1, the Tools .bat files' entry), on a fake Squadala home and a fake builder
# that records its arguments and writes profile.json as Longshot 4's builder does (play.rs: --upscaler replaces the list,
# --accept-licenses adds a vendor at its pin).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\kit_v4_upscalers_test.ps1
#   (SQUADALA_LONGSHOT_SRC=<Longshot source at PIN-v4>: the table is also checked against its runtimes.rs)
# Exits 1 when a check fails.
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
$scripts = Join-Path (Split-Path -Parent $PSScriptRoot) 'kit\scripts'
foreach ($f in 'coop-ini.ps1', 'kit-paths.ps1', 'longshot-find.ps1', 'longshot-install.ps1', 'upscalers-v4.ps1') { . (Join-Path $scripts $f) }

$failed = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}
function Write-Text([string]$Path, [string]$Text) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    [System.IO.File]::WriteAllText($Path, $Text, (New-Object System.Text.UTF8Encoding($false)))
}

# --- The table is the builder's (runtimes.rs at PIN-v4)
$pinCommit = ((Get-Content -LiteralPath (Join-Path $repo 'hookshot\PIN-v4')) | Where-Object { $_ -like 'commit=*' } | Select-Object -First 1).Substring(7).Trim()
Check ($script:SquadalaUpscalersPin -eq $pinCommit) "table: made for hookshot/PIN-v4's commit ($pinCommit); a PIN-v4 refresh copies runtimes.rs:46-50, :101-125 again"
$d = $script:SquadalaUpscalers
Check ((Get-SquadalaLicenseUrl $d.dlss) -eq 'https://github.com/NVIDIA/DLSS/blob/9981c6350dc58c0ce21f024fd65e31e851c31689/LICENSE.txt') 'table: NVIDIA license URL (license_url)'
Check ((Get-SquadalaLicenseUrl $d.fsr4) -eq 'https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/blob/7539ae8b6568ad29ed78a753404351daf3b5cca7/Kits/FidelityFX/docs/license.md') 'table: AMD license URL'
Check ((Get-SquadalaLicenseUrl $d.xess) -eq 'https://github.com/intel/xess/blob/de0fb9c1c510661c571164e1418ceca8101dab69/LICENSE.txt') 'table: Intel license URL'
$src = $env:SQUADALA_LONGSHOT_SRC
if ($src -and (Test-Path -LiteralPath (Join-Path $src 'builder\crates\build-driver\src\runtimes.rs'))) {
    $rs = [System.IO.File]::ReadAllText((Join-Path $src 'builder\crates\build-driver\src\runtimes.rs'))
    foreach ($p in @(@('DLSS_REPO', $d.dlss), @('FSR_REPO', $d.fsr4), @('XESS_REPO', $d.xess))) {
        $m = [regex]::Match($rs, "const $($p[0]): \(&str, &str\) = \(""([^""]+)"", ""([0-9a-f]+)""\)")
        Check ($m.Success -and $m.Groups[1].Value -eq $p[1].Repo -and $m.Groups[2].Value -eq $p[1].Pin) "runtimes.rs: $($p[0]) = table's repo + pin"
        Check ($rs.Contains('"' + $p[1].What + '"') -or $rs.Contains($p[1].What.Replace("''", "'"))) "runtimes.rs: $($p[1].Label) notice words"
        Check ($rs.Contains('"' + $p[1].LicensePath + '"')) "runtimes.rs: $($p[1].Label) license path"
        $placed = if ($p[1].Placed -like 'ngx\*') { 'runtime/' + ($p[1].Placed -replace '^ngx\\', '') } else { $p[1].Placed }   # (dlss_dest: runtime/ -> ngx\)
        Check ($rs.Contains('"' + $placed + '"')) "runtimes.rs: $($p[1].Label) placed file ($placed)"
    }
} else { Write-Host 'skip runtimes.rs comparison (no SQUADALA_LONGSHOT_SRC)' }

$tmp = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-v4up-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$hadHome = $env:SQUADALA_HOME
try {
    $sq = Join-Path $tmp 'Squadala'
    $env:SQUADALA_HOME = $sq
    $ver = Join-Path $sq 'longshot-4.0.0'
    $cache = Join-Path $tmp 'cache'
    $game = Join-Path $tmp 'game'
    $prof = Join-Path $sq 'profile'
    New-Item -ItemType Directory -Force -Path $game | Out-Null

    # Fakes: the builder's info (game folder), the running games, the builder itself, the typed answer.
    $script:KitV4InfoRun = { param($e, $p, $c) return (@{ build = @{ folder = $game; present = $true; up_to_date = $true } } | ConvertTo-Json -Depth 4) }
    $script:running = @()
    function Get-KitV4RunningGames([string]$GameDir) { return @($script:running) }
    $script:calls = @()
    $script:builderCode = 0
    $script:builderLog = ''
    function Invoke-SquadalaBuilder([string]$Exe, [string[]]$Arguments, [string]$Cache, [string]$What, $Beside = $null) {
        $script:calls += , @{ Exe = $Exe; Args = ($Arguments -join ' '); Cache = $Cache }
        $pi = [array]::IndexOf($Arguments, '--profile')
        $pdir = $Arguments[$pi + 1]
        $pjPath = Join-Path $pdir 'profile.json'
        $pj = [System.IO.File]::ReadAllText($pjPath) | ConvertFrom-Json
        $ups = @($pj.upscalers)
        $lic = @{}
        if ($pj.licenses) { foreach ($p in $pj.licenses.PSObject.Properties) { $lic[$p.Name] = $p.Value } }
        for ($i = 0; $i -lt $Arguments.Count; $i++) {
            if ($Arguments[$i] -eq '--upscaler') { $v = $Arguments[$i + 1]; $ups = @(if ($v -ne 'none') { $v -split ',' }) }
            if ($Arguments[$i] -eq '--accept-licenses') { $n = $Arguments[$i + 1]; $lic[$n] = @($script:SquadalaUpscalers.Values | Where-Object { $_.Vendor -eq $n })[0].Pin }
        }
        # (profile_for writes the settings before the build runs: main.rs:543-563)
        Write-Text $pjPath (@{ v = 1; game = $pj.game; upscalers = $ups; licenses = $lic } | ConvertTo-Json -Depth 4)
        $w = Join-Path $Cache 'work\w1\build.log'
        Write-Text $w $script:builderLog
        if ($script:builderCode -eq 0) {
            foreach ($u in $script:SquadalaUpscalers.Values) {
                $f = Join-Path $game $u.Placed
                if ($ups -contains $u.Name -and $lic[$u.Vendor] -eq $u.Pin) { Write-Text $f 'dll' }
                elseif (Test-Path -LiteralPath $f) { Remove-Item -LiteralPath $f -Force }
            }
        }
        return $script:builderCode
    }
    $script:answer = 'yes'
    $script:SquadalaLicenseAnswer = { param($n) $script:asked += , $n; return $script:answer }
    function Set-Profile($Ups, $Lic) { Write-Text (Join-Path $prof 'profile.json') (@{ v = 1; game = 'C:\g.nup'; upscalers = @($Ups); licenses = $Lic } | ConvertTo-Json -Depth 4) }
    function Clear-Game { Get-ChildItem -LiteralPath $game -Recurse -File | Remove-Item -Force }
    function Invoke-Bat([string]$Name, [switch]$Off) {
        $script:calls = @(); $script:asked = @()
        $o = @(Set-SquadalaUpscaler 'C:\kit' $Name -Off:$Off 6>&1)
        $script:said = ($o | Where-Object { $_ -isnot [int] } | ForEach-Object { "$_" }) -join "\n"
        return @($o | Where-Object { $_ -is [int] })[-1]
    }

    # --- not set up: no install.json
    $c = Invoke-Bat 'dlss'
    Check ($c -eq 1 -and $script:said -match 'Start Squadala\.bat" once first' -and -not $script:calls) 'not set up: Start Squadala.bat once first, exit 1, no build'

    Write-Text (Join-Path $ver 'Longshot.exe') ''
    Write-Text (Join-Path $sq 'install.json') (@{ version_dir = $ver; cache = $cache; kit = 'C:\kit' } | ConvertTo-Json)
    $c = Invoke-Bat 'dlss'
    Check ($c -eq 1 -and $script:said -match 'once first' -and -not $script:calls) 'install.json but no profile.json: once first'

    # --- yes on an empty profile -> --upscaler dlss --accept-licenses nvidia, player 1's profile, the install's cache
    Set-Profile @() @{}
    $c = Invoke-Bat 'dlss'
    Check ($script:asked -contains 'dlss' -and $script:said -match [regex]::Escape($(Get-SquadalaLicenseUrl $d.dlss))) 'yes: the license words + URL shown, asked'
    Check ($script:calls.Count -eq 1 -and $script:calls[0].Args -eq "build --profile $prof --upscaler dlss --accept-licenses nvidia --output user") "yes: one build, '--upscaler dlss --accept-licenses nvidia' ($($script:calls[0].Args))"
    Check ($script:calls[0].Exe -eq (Join-Path $ver 'Longshot.exe') -and $script:calls[0].Cache -eq $cache) 'yes: Squadala''s program on the install''s cache'
    Check ($c -eq 0 -and $script:said -match 'NVIDIA DLSS is in the game: Graphics, Upscaler') 'yes: built, says Graphics, Upscaler'
    Check ((Get-SquadalaUpscalers $prof) -contains 'dlss' -and (Test-SquadalaLicenseHeld $prof 'dlss')) 'yes: profile.json keeps dlss + nvidia at its pin'

    # --- again: nothing to do
    $c = Invoke-Bat 'dlss'
    Check ($c -eq 0 -and -not $script:calls -and -not $script:asked -and $script:said -match 'in the game already') 'again: in the game already, no question, no build'

    # --- FSR 4 already chosen -> the union
    Clear-Game
    Set-Profile @('fsr4') @{ amd = $d.fsr4.Pin }
    $c = Invoke-Bat 'dlss'
    Check ($script:calls.Count -eq 1 -and $script:calls[0].Args -match '--upscaler fsr4,dlss --accept-licenses nvidia --output') "FSR 4 kept: '--upscaler fsr4,dlss --accept-licenses nvidia' ($($script:calls[0].Args))"
    Check ($script:calls[0].Args -notmatch 'accept-licenses amd') 'FSR 4 kept: AMD''s license not asked again'

    # --- Enter -> no build
    Set-Profile @() @{}
    $script:answer = ''
    $c = Invoke-Bat 'dlss'
    Check ($c -eq 1 -and -not $script:calls -and $script:said -match 'nothing changed') 'Enter: not accepted, nothing changed, no build'
    $script:answer = 'yes'

    # --- -NoDlss
    Set-Profile @('fsr4', 'dlss') @{ amd = $d.fsr4.Pin; nvidia = $d.dlss.Pin }
    $c = Invoke-Bat 'dlss' -Off
    Check ($c -eq 0 -and $script:calls.Count -eq 1 -and $script:calls[0].Args -match '--upscaler fsr4 --output' -and $script:calls[0].Args -notmatch 'accept') "-NoDlss: '--upscaler fsr4', no license arg ($($script:calls[0].Args))"
    Check (-not $script:asked -and $script:said -match 'out of the game') '-NoDlss: no question, says out of the game'
    Set-Profile @('dlss') @{ nvidia = $d.dlss.Pin }
    $c = Invoke-Bat 'dlss' -Off
    Check ($script:calls[0].Args -match '--upscaler none --output') "-NoDlss, the only one: '--upscaler none' ($($script:calls[0].Args))"
    $c = Invoke-Bat 'dlss' -Off
    Check ($c -eq 0 -and -not $script:calls -and $script:said -match 'not in Squadala''s game') '-NoDlss when not in: nothing to change, no build'

    # --- in the list, license held, file missing (a game folder repaired away): rebuilt with the license only
    Clear-Game
    Set-Profile @('dlss') @{ nvidia = $d.dlss.Pin }
    $c = Invoke-Bat 'dlss'
    Check ($c -eq 0 -and $script:calls[0].Args -match '--profile .* --accept-licenses nvidia --output' -and $script:calls[0].Args -notmatch '--upscaler') "file missing: rebuilt ($($script:calls[0].Args))"
    # (an old pin's license: the list stays, the license is accepted at the new pin: N3, a dropped upscaler needs only the license)
    Clear-Game
    Set-Profile @('dlss') @{ nvidia = 'old' }
    $c = Invoke-Bat 'dlss'
    Check ($c -eq 0 -and $script:calls[0].Args -match '--accept-licenses nvidia' -and (Test-SquadalaLicenseHeld $prof 'dlss')) 'old pin: license accepted again at the new pin'

    # --- AMD FSR 4.bat / Intel XeSS.bat: own vendor
    Clear-Game
    Set-Profile @() @{}
    $c = Invoke-Bat 'fsr4'
    Check ($c -eq 0 -and $script:calls[0].Args -match '--upscaler fsr4 --accept-licenses amd' -and $script:said -match [regex]::Escape($(Get-SquadalaLicenseUrl $d.fsr4))) 'AMD FSR 4.bat: amd license words, --upscaler fsr4 --accept-licenses amd'
    $c = Invoke-Bat 'xess'
    Check ($c -eq 0 -and $script:calls[0].Args -match '--upscaler fsr4,xess --accept-licenses intel' -and (Test-Path -LiteralPath (Join-Path $game 'libxess.dll'))) 'Intel XeSS.bat: --upscaler fsr4,xess --accept-licenses intel, libxess.dll'

    # --- a game running: close it first
    $script:running = @('longshot-game')
    $c = Invoke-Bat 'dlss'
    Check ($c -eq 1 -and -not $script:calls -and -not $script:asked -and $script:said -match 'close it first') 'game running: close it first, no question, no build'
    $script:running = @()

    # --- local co-op: player 1's profile only; players 2-4 follow
    Write-Text (Join-Path $sq 'profileB\profile.json') '{"v":1,"name":"B"}'
    Set-Profile @() @{}
    $c = Invoke-Bat 'dlss'
    Check ($script:calls.Count -eq 1 -and $script:calls[0].Args -match ([regex]::Escape("--profile $prof "))) 'local co-op: one build, player 1''s profile'
    Check ($script:said -match 'players 2-4 get the same game at their next start') 'local co-op: says players 2-4 follow at their next start'
    Check (-not ((Get-Content -Raw (Join-Path $sq 'profileB\profile.json')) -match 'upscalers')) 'local co-op: profileB not written'
    Remove-Item -LiteralPath (Join-Path $sq 'profileB') -Recurse -Force

    # --- the builder's words in build.log (text form: no codes)
    Clear-Game
    Set-Profile @() @{}
    $script:builderCode = 1
    $script:builderLog = "error: https://raw.githubusercontent.com/NVIDIA/DLSS/9981c6350dc58c0ce21f024fd65e31e851c31689/LICENSE.txt could not be downloaded (timed out). Check the connection and build again, or build without that upscaler."
    $c = Invoke-Bat 'dlss'
    Check ($c -eq 1 -and $script:said -match 'NVIDIA DLSS needs the internet once' -and $script:said -match 'runtimes import <that zip>' -and $script:said -notmatch 'NoDlss') 'offline: needs the internet once, or runtimes import (no -NoDlss)'
    $buildLog = Join-Path $cache 'work\w1\build.log'
    Write-Text $buildLog "error: https://raw.githubusercontent.com/NVIDIA-RTX/Streamline/x/y could not be downloaded (timed out)."
    Check (-not (Get-SquadalaUpscalerFailLine $cache @('dlss'))) 'Streamline''s download line is not DLSS''s'
    $script:builderLog = "error: $(Get-SquadalaLicenseNotice $d.fsr4) Accept the license to build with it (--accept-licenses amd), or build without it."
    $c = Invoke-Bat 'fsr4'
    Check ($c -eq 1 -and $script:said -match 'AMD FSR 4: its license is not accepted for this version') 'license_not_accepted: the .bat says accept again or -NoFsr4'
    $script:builderCode = 0
    Write-Text $buildLog "warning: dlss is left out of this update: its license is not accepted for these files (the profile has not accepted it, or its files changed since)."
    Check ((Get-SquadalaUpscalerFailLine $cache @('dlss')) -match 'NVIDIA DLSS was left out') 'upscaler_dropped: the kit line'
    Write-Text $buildLog 'info: built'
    Check ((Get-SquadalaUpscalerFailLine $cache @('dlss', 'fsr4', 'xess')) -eq '') 'no such words: nothing said'
    $script:builderLog = ''

    # --- Get-SquadalaUpscalerArgs alone
    Set-Profile @('fsr4', 'dlss') @{ amd = $d.fsr4.Pin; nvidia = $d.dlss.Pin }
    Check (@(Get-SquadalaUpscalerArgs $prof @('dlss') @()).Count -eq 0) 'args: nothing changes -> none'
    Check ((@(Get-SquadalaUpscalerArgs $prof @() @('fsr4', 'dlss')) -join ' ') -eq '--upscaler none') 'args: all removed -> --upscaler none'

    # --- P2: Get-SquadalaBaseUpscalers, a port of play.rs installed_upscalers
    $vd = Join-Path $tmp 'their-version'
    Check ($null -eq (Get-SquadalaBaseUpscalers $vd)) 'base: no version.json -> no answer'
    Write-Text (Join-Path $vd 'version.json') 'not json'
    Check ($null -eq (Get-SquadalaBaseUpscalers $vd)) 'base: not JSON -> no answer'
    Write-Text (Join-Path $vd 'version.json') '{"format":2,"id":"a","version":"4.0.0","dlss":true}'
    Check ($null -eq (Get-SquadalaBaseUpscalers $vd)) 'base: format not 1 -> no answer'
    Write-Text (Join-Path $vd 'version.json') '{"format":1,"id":"","version":"4.0.0","dlss":true}'
    Check ($null -eq (Get-SquadalaBaseUpscalers $vd)) 'base: empty id -> no answer'
    Write-Text (Join-Path $vd 'version.json') '{"format":1,"id":"a","version":"4.0.0","dlss":true,"fsr":false,"xess":true}'
    Check (((Get-SquadalaBaseUpscalers $vd) -join ',') -eq 'dlss,xess') 'base: the flags (dlss, xess)'
    Write-Text (Join-Path $vd 'version.json') '{"format":1,"id":"a","version":"4.0.0","dlss":false,"fsr":false,"xess":false}'
    Write-Text (Join-Path $vd 'builds\default\longshot_build.json') '{"format":1,"builder":"4.0.0","game":{},"upscalers":["fsr4"]}'
    $none = Get-SquadalaBaseUpscalers $vd
    Check ($null -ne $none -and @($none).Count -eq 0) 'base: all false -> an empty answer, not the record'
    Write-Text (Join-Path $vd 'version.json') '{"format":1,"id":"a","version":"4.0.0"}'
    Check (((Get-SquadalaBaseUpscalers $vd) -join ',') -eq 'fsr4') 'base: no flags -> the default build''s record'
    Write-Text (Join-Path $vd 'builds\default\longshot_build.json') '{"format":9,"builder":"4.0.0","game":{},"upscalers":["fsr4"]}'
    $bad = Get-SquadalaBaseUpscalers $vd
    Check ($null -ne $bad -and @($bad).Count -eq 0) 'base: a record of another format -> none'
    # (Read-LongshotInstall: no version.json answer -> the managed instance's upscalers)
    Remove-Item -LiteralPath (Join-Path $vd 'version.json')
    Write-Text (Join-Path $vd 'Longshot.exe') 'x'
    Write-Text (Join-Path $vd 'launcher-instance.json') (@{ format = 1; profiles = (Join-Path $tmp 'their-profiles'); cache = (Join-Path $tmp 'their-cache'); upscalers = @('xess') } | ConvertTo-Json)
    $ri = Read-LongshotInstall $vd 'test'
    Check ((@($ri.Upscalers) -join ',') -eq 'xess') 'find: no version.json answer -> the managed instance''s upscalers'
    Write-Text (Join-Path $vd 'version.json') '{"format":1,"id":"a","version":"4.0.0","dlss":true}'
    $ri = Read-LongshotInstall $vd 'test'
    Check ((@($ri.Upscalers) -join ',') -eq 'dlss') 'find: version.json''s answer wins over the instance'

    # --- P2: the start's question (Get-SquadalaStartUpscalerArgs): asked once, a yes on this build's arguments
    Set-Profile @() @{}
    $script:asks = @()
    $script:SquadalaLicenseAnswer = { param($n) $script:asks += $n; if ($n -eq 'dlss') { 'yes' } else { '' } }
    $askedH = @{}
    $a = @(Get-SquadalaStartUpscalerArgs $tmp ([pscustomobject]@{ Upscalers = @('dlss') }) $prof $askedH)
    Check (($a -join ' ') -eq '--upscaler dlss --accept-licenses nvidia' -and ($script:asks -join ',') -eq 'dlss' -and $askedH.dlss) 'start: dlss asked once, yes -> --upscaler dlss --accept-licenses nvidia, recorded'
    $a = @(Get-SquadalaStartUpscalerArgs $tmp ([pscustomobject]@{ Upscalers = @('dlss') }) $prof $askedH)
    Check ($a.Count -eq 0 -and $script:asks.Count -eq 1) 'start: asked before -> no question, no arguments'
    Write-Text (Join-Path $tmp 'kit13\hookshot\fsr4.txt') 'yes'
    $askedH = @{}
    Set-Profile @('dlss') @{ nvidia = $d.dlss.Pin }
    $a = @(Get-SquadalaStartUpscalerArgs (Join-Path $tmp 'kit13') ([pscustomobject]@{ Upscalers = @('dlss') }) $prof $askedH)
    Check ($a.Count -eq 0 -and ($script:asks -join ',') -eq 'dlss,fsr4' -and $askedH.fsr4 -and -not $askedH.dlss) 'start: in the profile -> not asked; the 0.13 kit''s fsr4.txt asked, no -> no arguments'
    # (dropped by the builder: profile.json keeps dlss with the old pin's license -> asked again, yes -> the same list + license)
    Set-Profile @('dlss') @{ nvidia = 'oldpin' }
    $askedH = @{}
    $a = @(Get-SquadalaStartUpscalerArgs $tmp $null $prof $askedH)
    Check (($a -join ' ') -eq '--upscaler dlss --accept-licenses nvidia' -and ($script:asks -join ',') -eq 'dlss,fsr4,dlss' -and $askedH.dlss) 'start: in the profile with an old license -> asked again; yes -> --upscaler dlss --accept-licenses nvidia'
    # (dropped -> no: off the profile's list, so two more starts ask nothing and the builder drops nothing)
    Set-Profile @('dlss', 'fsr4') @{ nvidia = 'oldpin'; amd = $d.fsr4.Pin }
    $askedH = @{}
    $script:asks = @()
    $script:SquadalaLicenseAnswer = { param($n) $script:asks += $n; '' }
    $theirs = [pscustomobject]@{ Upscalers = @('dlss') }
    $a = @(Get-SquadalaStartUpscalerArgs $tmp $theirs $prof $askedH)
    Check (($a -join ' ') -eq '--upscaler fsr4' -and ($script:asks -join ',') -eq 'dlss' -and $askedH.dlss) "start: dropped, no -> '--upscaler fsr4' ($($a -join ' '))"
    [void](Invoke-SquadalaBuilder 'x' (@('build', '--profile', $prof) + $a) $cache 'Building')
    $more = @(Get-SquadalaStartUpscalerArgs $tmp $theirs $prof $askedH) + @(Get-SquadalaStartUpscalerArgs $tmp $theirs $prof $askedH)
    Check ($more.Count -eq 0 -and $script:asks.Count -eq 1 -and ((Get-SquadalaUpscalers $prof) -join ',') -eq 'fsr4') 'start: after the no, two more starts: no question, no arguments, dlss off the list'
    $script:SquadalaLicenseAnswer = $null

    # --- P2: a build.log from before this start's builder call is not read (the game was current: no new log)
    $oldLog = Join-Path $cache 'work\w1\build.log'
    Write-Text $oldLog 'warning: dlss is left out of this update: its license is not accepted.'
    (Get-Item -LiteralPath $oldLog).LastWriteTimeUtc = [DateTime]::UtcNow.AddHours(-1)
    $began = Get-SquadalaBuildBegan
    Check (@(Get-SquadalaUpscalerEvents $cache @() '' $began).Count -eq 0) 'since: an older build.log -> no events'
    Write-Text $oldLog 'warning: dlss is left out of this update: its license is not accepted.'
    Check (@(Get-SquadalaUpscalerEvents $cache @() '' $began).Count -eq 1) 'since: a build.log written by this build -> read'

    # --- P2: the fail lines from a --output json log (codes) as well as the text one
    $buildLog = Join-Path $cache 'work\w1\build.log'
    Write-Text $buildLog ('{"v":1,"type":"warning","code":"upscaler_dropped","text":"dlss is left out of this update: its license is not accepted."}' + "`n" +
        '{"v":1,"type":"error","code":"download_failed","text":"https://raw.githubusercontent.com/intel/xess/x/LICENSE.txt could not be downloaded (offline)."}')
    $ev = @(Get-SquadalaUpscalerEvents $cache)
    Check ((($ev | ForEach-Object { "$($_.Name)=$($_.Code)" }) -join ',') -eq 'dlss=upscaler_dropped,xess=download_failed' -and $ev[0].Line -match 'NVIDIA DLSS was left out' -and $ev[1].Line -match 'Intel XeSS needs the internet once') 'json log: dropped dlss, xess offline'
    # (Longshot v4.1: download failed -> upscaler_left_out warning, exit 0; the line names the zip and runtimes import)
    Write-Text $buildLog ('warning: NVIDIA DLSS is left out of this build: its files could not be downloaded (offline). The game is built without it. It is built in at the next play once its files are on this PC: connected, choose Rebuild. With no connection to GitHub here, download https://github.com/NVIDIA/DLSS/archive/abc.zip on any device, then add it: `Longshot.exe runtimes import <that zip>`.')
    $ev = @(Get-SquadalaUpscalerEvents $cache @() 'C:\sq\Longshot.exe')
    Check ($ev.Count -eq 1 -and $ev[0].Name -eq 'dlss' -and $ev[0].Code -eq 'upscaler_left_out' -and $ev[0].Line.Contains('download https://github.com/NVIDIA/DLSS/archive/abc.zip on any device') -and $ev[0].Line.Contains('"C:\sq\Longshot.exe" runtimes import <that zip>') -and $ev[0].Line -notmatch 'NoDlss') "v4.1 left out: the zip and runtimes import named, no -NoDlss [$($ev[0].Line)]"
    Write-Text $buildLog 'info: built'

    # --- upscaler.ps1 (the Tools .bat files' entry): a fake v4 kit; -DlssSdk refused; a kit without the program stops
    $kit = Join-Path $tmp 'kit'
    Copy-Item -LiteralPath $scripts -Destination (Join-Path $kit 'scripts') -Recurse
    Write-Text (Join-Path $kit 'longshot4\Longshot.exe') ''
    Write-Text (Join-Path $kit 'longshot4\squadala-program.json') '{"made_for":"v4.0.0","bases":[]}'
    $env:SQUADALA_HOME = Join-Path $tmp 'NoSquadala'
    $hb = Join-Path $kit 'scripts\upscaler.ps1'
    $o = (& powershell -NoProfile -ExecutionPolicy Bypass -File $hb -Dlss 2>&1 | Out-String); $code = $LASTEXITCODE
    Check ($code -eq 1 -and $o -match 'Start Squadala\.bat" once first') "upscaler.ps1 -Dlss on a v4 kit: the v4 path ($code)"
    $o = (& powershell -NoProfile -ExecutionPolicy Bypass -File $hb -Dlss -DlssSdk C:\sdk 2>&1 | Out-String); $code = $LASTEXITCODE
    Check ($code -eq 1 -and $o -match 'not used on Longshot 4') '-DlssSdk on a v4 kit: refused'
    Remove-Item -LiteralPath (Join-Path $kit 'longshot4') -Recurse -Force
    $o = (& powershell -NoProfile -ExecutionPolicy Bypass -File $hb -Dlss 2>&1 | Out-String); $code = $LASTEXITCODE
    Check ($code -eq 1 -and $o -match 'no Squadala Longshot 4 program') "upscaler.ps1 on a kit without the program: the plain stop ($code)"
    Check (-not (Test-Path -LiteralPath (Join-Path $scripts 'hookshot-build.ps1'))) 'no hookshot-build.ps1 (the 0.13 build, design-longshot4-install I6)'
    $mk = [System.IO.File]::ReadAllText((Join-Path $repo 'tools\release\make_kit_hookshot.ps1'))
    Check ($mk -match "'upscalers-v4\.ps1'" -and $mk -match "'upscaler\.ps1'") 'make_kit_hookshot lists upscalers-v4.ps1 and upscaler.ps1'
    foreach ($b in 'NVIDIA DLSS.bat', 'AMD FSR 4.bat', 'Intel XeSS.bat') {
        $t = [System.IO.File]::ReadAllText((Join-Path $repo "tools\release\kit\Tools\$b"))
        Check ($t -match 'Longshot 4 kits' -and $t -match 'scripts\\upscaler\.ps1' -and $t -notmatch 'hookshot-build') "$b says the v4 way and runs upscaler.ps1"
    }
} finally {
    $env:SQUADALA_HOME = $hadHome
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
if ($failed) { Write-Host "$failed check(s) failed"; exit 1 }
Write-Host 'all checks passed'
