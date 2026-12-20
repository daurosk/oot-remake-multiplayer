# Upscalers (NVIDIA DLSS, AMD FSR 4, Intel XeSS) on a Longshot 4 kit (design-v4-dlss, phase P1; reports/design-v4-dlss.md).
# Dot-sourced (scripts\upscaler.ps1 for "NVIDIA DLSS.bat", "AMD FSR 4.bat", "Intel XeSS.bat"; tests): functions only.
# Needs kit-paths.ps1, longshot-find.ps1 and longshot-install.ps1 dot-sourced first.
#
# The ONE mechanism (design section 2): Squadala's upscaler choice lives in player 1's Squadala profile.json (upscalers +
# licenses) and is written ONLY by Longshot 4's builder, through the launcher's own arguments
# "--upscaler <the whole list> --accept-licenses <vendor>", after the player typed yes to that vendor's license. Later builds
# pass no upscaler arguments, so the profile's choice is kept. Players 2-4 of local co-op copy player 1's profile.json at
# every local start (local-coop.ps1 Initialize-KitV4LocalProfile): they are followers, never written here.
# No SDK in the kit: the builder downloads the vendor's files itself (its cache's runtimes\), SHA-256 checked.

# The builder's own words and places at PIN-v4 (hookshot/PIN-v4 commit below, Longshot v4.2.0; runtimes.rs's consts and lines as v4.1.0's and v4.0.0's):
#   Repo/Pin/LicensePath: builder/crates/build-driver/src/runtimes.rs:46-50 (DLSS_REPO, FSR_REPO, XESS_REPO) and
#   :101-109 Vendor::license_url; What: :112-125 Vendor::notice; Placed: :280-315 (DLSS in the game's ngx\, dlss_dest;
#   AMD's and Intel's DLLs beside the game). kit_v4_upscalers_test.ps1 checks the pin against hookshot/PIN-v4 (and the
#   consts against runtimes.rs when a Longshot source is given), so a PIN-v4 refresh cannot leave stale words here.
$script:SquadalaUpscalersPin = '2843429fdafdd77a169afefc09841704d680a788'
$script:SquadalaUpscalers = [ordered]@{
    dlss = [pscustomobject]@{
        Name = 'dlss'; Label = 'NVIDIA DLSS'; Vendor = 'nvidia'; Company = 'NVIDIA'; Bat = 'NVIDIA DLSS.bat'; Off = '-NoDlss'
        Repo = 'NVIDIA/DLSS'; Pin = '9981c6350dc58c0ce21f024fd65e31e851c31689'; LicensePath = 'LICENSE.txt'
        What = 'NVIDIA DLSS needs NVIDIA''s DLSS SDK (v310.9.16), under the NVIDIA RTX SDKs license'
        Placed = 'ngx\nvngx_dlss.dll'; Card = 'NVIDIA RTX graphics cards'
    }
    fsr4 = [pscustomobject]@{
        Name = 'fsr4'; Label = 'AMD FSR 4'; Vendor = 'amd'; Company = 'AMD'; Bat = 'AMD FSR 4.bat'; Off = '-NoFsr4'
        Repo = 'GPUOpen-LibrariesAndSDKs/FidelityFX-SDK'; Pin = '7539ae8b6568ad29ed78a753404351daf3b5cca7'; LicensePath = 'Kits/FidelityFX/docs/license.md'
        What = 'AMD FSR 4 needs AMD''s FSR runtime for Vulkan (FSR SDK v2.4.0), under AMD''s FSR SDK license'
        Placed = 'amd_fidelityfx_upscaler_vk.dll'; Card = 'AMD Radeon graphics cards, RX 6000 and newer'
    }
    xess = [pscustomobject]@{
        Name = 'xess'; Label = 'Intel XeSS'; Vendor = 'intel'; Company = 'Intel'; Bat = 'Intel XeSS.bat'; Off = '-NoXess'
        Repo = 'intel/xess'; Pin = 'de0fb9c1c510661c571164e1418ceca8101dab69'; LicensePath = 'LICENSE.txt'
        What = 'Intel XeSS needs Intel''s XeSS library (2.0.2.68), under the Intel Simplified Software License'
        Placed = 'libxess.dll'; Card = 'most graphics cards'
    }
}

# The license page at the pinned commit (runtimes.rs Vendor::license_url).
function Get-SquadalaLicenseUrl($U) { return "https://github.com/$($U.Repo)/blob/$($U.Pin)/$($U.LicensePath)" }

# What the player accepts, in the builder's words (runtimes.rs Vendor::notice: the text its license_not_accepted refusal says).
function Get-SquadalaLicenseNotice($U) {
    return "$($U.What): $(Get-SquadalaLicenseUrl $U). The files are the vendor's, not Longshot's; they stay on this PC, in the builder's cache and the game folder. Never share a game folder built with them."
}

# profile.json's upscalers (names as the builder writes them: dlss, fsr4, xess). Read only.
function Get-SquadalaUpscalers([string]$ProfileDir) {
    $pj = Read-LongshotJson (Join-Path $ProfileDir 'profile.json')
    if (-not $pj -or -not $pj.upscalers) { return @() }
    return @($pj.upscalers | ForEach-Object { ([string]$_).ToLowerInvariant() } | Where-Object { $_ } | Select-Object -Unique)
}

# True when profile.json holds the vendor's license for this builder's pin (play.rs Profile.licenses: {"nvidia": "<pin>"}).
function Test-SquadalaLicenseHeld([string]$ProfileDir, [string]$Name) {
    $u = $script:SquadalaUpscalers[$Name]
    $pj = Read-LongshotJson (Join-Path $ProfileDir 'profile.json')
    if (-not $u -or -not $pj -or -not $pj.licenses) { return $false }
    $p = $pj.licenses.PSObject.Properties[$u.Vendor]
    return [bool]($p -and [string]$p.Value -eq $u.Pin)
}

# The builder arguments that make the profile's list (profile minus $Remove, plus $Add) and accept each added vendor's
# license not held at its pin. --upscaler REPLACES the profile's list (play.rs:326-327), so the whole list is passed;
# licenses are ADDED (play.rs:277-286). Empty when nothing changes.
function Get-SquadalaUpscalerArgs([string]$ProfileDir, [string[]]$Add = @(), [string[]]$Remove = @()) {
    $cur = @(Get-SquadalaUpscalers $ProfileDir)
    $new = @($cur | Where-Object { $Remove -notcontains $_ })
    foreach ($a in $Add) { if ($new -notcontains $a) { $new += $a } }
    $licenses = @($Add | Where-Object { -not (Test-SquadalaLicenseHeld $ProfileDir $_) } | ForEach-Object { $script:SquadalaUpscalers[$_].Vendor })
    $same = ($new.Count -eq $cur.Count) -and -not @($new | Where-Object { $cur -notcontains $_ })
    if ($same -and -not $licenses) { return @() }
    $out = @('--upscaler', $(if ($new) { $new -join ',' } else { 'none' }))
    foreach ($v in $licenses) { $out += @('--accept-licenses', $v) }
    return $out
}

# The license question, once per run (design 4.2): the builder's notice, then "Type yes". A start nobody can type into
# never asks and never accepts. Tests: $script:SquadalaLicenseAnswer, a scriptblock returning the typed line.
# $script:SquadalaLicenseAsked: whether the last call got an answer typed (yes or no), so a start that could not ask
# does not count as asked (longshot-install.ps1 install.json upscalers_asked).
$script:SquadalaLicenseAnswer = $null
$script:SquadalaLicenseAsked = $false
function Read-SquadalaLicenseYes([string]$Name) {
    $script:SquadalaLicenseAsked = $false
    $u = $script:SquadalaUpscalers[$Name]
    Write-Host ''
    Write-Host "$($u.Label) ($($u.Card)): Squadala's builder downloads $($u.Company)'s files, under $($u.Company)'s own license:" -ForegroundColor Yellow
    Write-Host "  $(Get-SquadalaLicenseNotice $u)"
    $line = ''
    if ($script:SquadalaLicenseAnswer) { $line = [string](& $script:SquadalaLicenseAnswer $Name) }
    else {
        $can = [Environment]::UserInteractive
        try { if ([Console]::IsInputRedirected) { $can = $false } } catch { }
        if (-not $can) { Write-Host '  (no one can type an answer here: not accepted)'; return $false }
        if (Get-Command Clear-KitKeysAhead -ErrorAction SilentlyContinue) { [void](Clear-KitKeysAhead) }
        $line = [string](Read-Host "  Type yes to accept $($u.Company)'s license and build with $($u.Label) (Enter = no)")
    }
    $script:SquadalaLicenseAsked = $true
    return ($line.Trim() -match '^(?i)(y|yes|j|ja)$')
}

# install.json upscalers_asked (design-v4-dlss P2): the upscalers the start (or a .bat) asked the license of, yes or no.
# Only whether it was asked: the choice itself lives in the profile. A hashtable name -> $true.
function Get-SquadalaUpscalersAsked($Was) {
    $h = @{}
    if ($Was -and $Was.upscalers_asked) { foreach ($p in $Was.upscalers_asked.PSObject.Properties) { if ($p.Value -eq $true) { $h[$p.Name] = $true } } }
    return $h
}

# The upscalers the player's own Longshot builds with ($Base: longshot-find.ps1 Read-LongshotInstall, its Upscalers
# from Get-SquadalaBaseUpscalers), plus the answers of the 0.13 kit (hookshot\dlss.txt, fsr4.txt, xess.txt), plus the
# profile's own upscalers ($ProfileDir): the builder leaves one out of a build whose license is not held at its pin
# (build.rs:492-517 drops it from its clone only; profile.json keeps it), so it is asked again.
function Get-SquadalaWantedUpscalers([string]$Kit, $Base, [string]$ProfileDir = '') {
    $out = @()
    if ($ProfileDir) { $out += @(Get-SquadalaUpscalers $ProfileDir) }
    if ($Base) { $out += @($Base.Upscalers | ForEach-Object { ([string]$_).ToLowerInvariant() }) }
    foreach ($n in $script:SquadalaUpscalers.Keys) {
        if ($Kit -and (Test-Path -LiteralPath (Join-Path $Kit "hookshot\$n.txt") -PathType Leaf)) { $out += $n }
    }
    return @($out | Where-Object { $script:SquadalaUpscalers.Contains($_) } | Select-Object -Unique)
}

# The start's one question per upscaler (design-v4-dlss P2 step 2): for each upscaler the player's Longshot builds
# with that Squadala's profile does not have with its license held, and that was never asked, Read-SquadalaLicenseYes once. Returns the
# arguments for THIS build (Get-SquadalaUpscalerArgs: the whole list, the yes vendors' licenses; none when nothing changes).
# A no for one the profile lists (license not held: the builder only leaves it out of its own copy, build.rs, and says
# upscaler_dropped at every update) takes it off the list (--upscaler <the list minus it>), so the no sticks.
# $Asked (Get-SquadalaUpscalersAsked) gets every upscaler someone answered for; a start nobody can type into asks
# nothing, records nothing and changes nothing.
function Get-SquadalaStartUpscalerArgs([string]$Kit, $Base, [string]$ProfileDir, [hashtable]$Asked) {
    $mine = @(Get-SquadalaUpscalers $ProfileDir)
    $yes = @()
    $no = @()
    foreach ($n in @(Get-SquadalaWantedUpscalers $Kit $Base $ProfileDir)) {
        if (($mine -contains $n -and (Test-SquadalaLicenseHeld $ProfileDir $n)) -or $Asked[$n]) { continue }
        if (Read-SquadalaLicenseYes $n) { $yes += $n }
        elseif ($script:SquadalaLicenseAsked -and $mine -contains $n) { $no += $n }
        if ($script:SquadalaLicenseAsked) { $Asked[$n] = $true }
    }
    return @(Get-SquadalaUpscalerArgs $ProfileDir $yes $no)
}

# True when the game folder of $Layout holds the vendor's file the builder places (runtimes.rs place lists).
function Test-SquadalaUpscalerBuilt($Layout, [string]$Name) {
    $u = $script:SquadalaUpscalers[$Name]
    if (-not $u -or -not $Layout -or -not $Layout.GameDir) { return $false }
    return (Test-Path -LiteralPath (Join-Path $Layout.GameDir $u.Placed) -PathType Leaf)
}

# The newest build log in the cache (as Get-SquadalaShaderLines picks it) written at or after $Since. $null when none.
# $Since: the caller's time before its builder call (Get-SquadalaBuildBegan): a build that found the game current writes
# no log (build_cmd logs only inside run_build), and the newest one is then an older build's, ours or the player's own.
function Get-SquadalaNewestBuildLog([string]$Cache, [datetime]$Since = [datetime]::MinValue) {
    $work = Join-Path $Cache 'work'
    if (-not $Cache -or -not (Test-Path -LiteralPath $work)) { return $null }
    return (Get-ChildItem -LiteralPath $work -Filter 'build.log' -File -Recurse -Depth 1 -ErrorAction SilentlyContinue |
        Where-Object { $_.LastWriteTimeUtc -ge $Since } | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1)
}

# Now, for -Since: 2 s early, for a drive that keeps file times that coarsely (FAT).
function Get-SquadalaBuildBegan { return [DateTime]::UtcNow.AddSeconds(-2) }

# What the newest build.log (written since $Since) says about the upscalers $Names (all three when none given): one { Name; Code; Line } per
# upscaler it names, Line the kit's words (one place for them: the .bat path and the start, longshot-install.ps1).
# build.log is what the builder's reporter wrote (longshot-builder main.rs run_build: log.rs Tee of its output). Our
# builds use --output user, whose text has no codes (build-core report.rs: an Error is "error: <text>", a Warning
# "warning: <text>"), so the builder's own sentences are matched; a --output json log line
# ({"type":"error","code":"download_failed","text":...}) is read by its code. The vendor is told by its text:
#   download_failed (runtimes.rs:531-542): "<url of the vendor's repo> could not be downloaded"
#   license_not_accepted (runtimes.rs:447-457): "... Accept the license to build with it (--accept-licenses <vendor>)"
#   upscaler_dropped (build.rs:503-514): "<name> is left out of this update"
# Longshot v4.1 leaves an upscaler whose files could not be downloaded out of the build with a warning, exit 0
# (build.rs upscaler_left_out, runtimes.rs left_out_text: "<Label> is left out of this build: ... download <url> on any
# device, then add it: `<program> runtimes import <that zip>`"): the ask is kept, a later start online builds it in.
# $Exe: Squadala's Longshot.exe, named in the import hint ('' -> "Longshot.exe").
function Get-SquadalaUpscalerEvents([string]$Cache, [string[]]$Names = @(), [string]$Exe = '', [datetime]$Since = [datetime]::MinValue) {
    if (-not $Names) { $Names = @($script:SquadalaUpscalers.Keys) }
    $log = Get-SquadalaNewestBuildLog $Cache $Since
    if (-not $log) { return @() }
    $codes = @('download_failed', 'upscaler_left_out', 'license_not_accepted', 'upscaler_dropped')
    $seen = @()   # { Code; Text } per line that is one of $codes
    foreach ($l in @(Get-Content -LiteralPath $log.FullName -ErrorAction SilentlyContinue)) {
        $code = ''; $text = [string]$l
        $t = $text.Trim()
        if ($t.StartsWith('{')) {
            try { $j = $t | ConvertFrom-Json } catch { $j = $null }
            if ($j -and $j.code) { $code = [string]$j.code; $text = [string]$j.text }
        } elseif ($text.Contains('is left out of this build: its files could not be downloaded')) { $code = 'upscaler_left_out' }
        elseif ($text.Contains('could not be downloaded')) { $code = 'download_failed' }
        elseif ($text.Contains('Accept the license to build with it')) { $code = 'license_not_accepted' }
        elseif ($text.Contains('is left out of this update')) { $code = 'upscaler_dropped' }
        if ($code -in $codes) { $seen += [pscustomobject]@{ Code = $code; Text = $text } }
    }
    $out = @()
    foreach ($n in $Names) {
        $u = $script:SquadalaUpscalers[$n]
        if (-not $u) { continue }
        $hit = $seen | Where-Object {
            ($_.Code -eq 'download_failed' -and $_.Text.Contains("/$($u.Repo)/")) -or
            ($_.Code -eq 'upscaler_left_out' -and $_.Text.Contains("$($u.Label) is left out of this build")) -or
            ($_.Code -eq 'license_not_accepted' -and $_.Text.Contains("--accept-licenses $($u.Vendor))")) -or
            ($_.Code -eq 'upscaler_dropped' -and $_.Text.Contains("$n is left out of this update"))
        } | Sort-Object { $codes.IndexOf($_.Code) } | Select-Object -First 1
        if (-not $hit) { continue }
        $prog = $(if ($Exe) { '"' + $Exe + '"' } else { 'Longshot.exe' })
        $url = $(if ($hit.Text -match 'download (https://\S+) on any device') { $Matches[1] } else { "$($u.Company)'s zip (the builder's line in build.log names it)" })
        $import = "No internet on this PC: download $url on any device, then run: $prog runtimes import <that zip>"

        $line = switch ($hit.Code) {
            'download_failed' { "$($u.Label) needs the internet once to download $($u.Company)'s files. Try again online. $import" }
            'upscaler_left_out' { "$($u.Label) was left out of this build: $($u.Company)'s files could not be downloaded. The game starts without it; the next start online builds it in. $import" }
            'license_not_accepted' { "$($u.Label): its license is not accepted for this version. Run ""$($u.Bat)"" to accept it, or ""$($u.Bat)"" $($u.Off)." }
            default { "$($u.Label) was left out: $($u.Company)'s files changed. ""$($u.Bat)"" adds it back (asks for the license again)." }
        }
        $out += [pscustomobject]@{ Name = $n; Code = $hit.Code; Line = $line }
    }
    return $out
}

# The kit's lines (Get-SquadalaUpscalerEvents) as one text, '' when the log says nothing about $Names.
function Get-SquadalaUpscalerFailLine([string]$Cache, [string[]]$Names = @(), [datetime]$Since = [datetime]::MinValue) {
    return ((@(Get-SquadalaUpscalerEvents $Cache $Names '' $Since) | ForEach-Object { $_.Line }) -join [Environment]::NewLine)
}

# The .bat's v4 action (design section 3): $Name on (asks the license, one build) or -Off (one build without it), on player 1's
# profile only. Returns the exit code for the .bat.
function Set-SquadalaUpscaler([string]$Kit, [string]$Name, [switch]$Off) {
    $u = $script:SquadalaUpscalers[$Name]
    $inst = Get-KitV4Install
    $prof = if ($inst) { Get-KitV4ProfileDir $inst 1 } else { '' }
    if (-not $inst -or -not (Test-Path -LiteralPath (Join-Path $prof 'profile.json'))) {
        Write-Host "Squadala is not set up on this PC yet: run ""Start Squadala.bat"" once first, then ""$($u.Bat)"" again." -ForegroundColor Yellow
        return 1
    }
    $layouts = @(Get-KitV4Layouts $inst)
    foreach ($l in $layouts) {
        if ($l -and @(Get-KitV4RunningGames $l.GameDir).Count) {
            Write-Host "Squadala's game is running: close it first, then run ""$($u.Bat)"" again." -ForegroundColor Yellow
            return 1
        }
    }
    $p1 = $layouts | Where-Object { $_ -and $_.Profile -eq $prof } | Select-Object -First 1
    $has = (Get-SquadalaUpscalers $prof) -contains $Name
    if ($Off) {
        if (-not $has) { Write-Host "$($u.Label) is not in Squadala's game: nothing to change."; return 0 }
        $a = @(Get-SquadalaUpscalerArgs $prof @() @($Name))
        Write-Host "$($u.Label): building the game again without it (a few minutes)."
    } else {
        if ($has -and (Test-SquadalaLicenseHeld $prof $Name) -and (Test-SquadalaUpscalerBuilt $p1 $Name)) {
            Write-Host "$($u.Label) is in the game already: Graphics, Upscaler: $($u.Label)."
            return 0
        }
        if (-not (Read-SquadalaLicenseYes $Name)) {
            Write-Host "$($u.Company)'s license not accepted: nothing changed (the game stays as it is, without $($u.Label))."
            return 1
        }
        $a = @(Get-SquadalaUpscalerArgs $prof @($Name) @())
        if (-not $a) { $a = @('--accept-licenses', $u.Vendor) }   # (in the list, license held, file missing: the build puts it back)
        Write-Host "$($u.Label): building the game again with it (about 3 minutes; $($u.Company)'s files are downloaded once)."
    }
    $began = Get-SquadalaBuildBegan
    $code = Invoke-SquadalaBuilder $inst.Program (@('build', '--profile', $prof) + $a + @('--output', 'user')) $inst.Cache $u.Label
    if ($code -eq 123) { Write-Host 'Squadala is already running (or building in another window): close it, then run this again.' -ForegroundColor Yellow; return 1 }
    $why = Get-SquadalaUpscalerFailLine $inst.Cache @($Name) $began
    if ($code -ne 0) {
        Write-Host "The game build did not finish (code $code). Longshot's window said why; its log is build.log in $($inst.Cache)\work." -ForegroundColor Yellow
        if ($why) { Write-Host $why -ForegroundColor Yellow }
        return 1
    }
    $others = @($layouts | Where-Object { $_ -and $_.Profile -ne $prof }).Count
    $follow = if ($others) { ' Local co-op players 2-4 get the same game at their next start.' } else { '' }
    if ($Off) { Write-Host "$($u.Label) is out of the game.$follow"; return 0 }
    $now = Get-KitV4Layout $inst $prof -Fresh
    if (Test-SquadalaUpscalerBuilt $now $Name) {
        Write-Host "$($u.Label) is in the game: Graphics, Upscaler: $($u.Label).$follow" -ForegroundColor Green
        return 0
    }
    Write-Host "The game was built, but without $($u.Label) ($($u.Placed) is not in its folder)." -ForegroundColor Yellow
    if ($why) { Write-Host $why -ForegroundColor Yellow }
    return 1
}
