# Builds the Hookshot-only co-op kit (no emulator): one folder (and a zip of it) a player unzips and starts with
# "Start Squadala.bat". No emulator, Fritchii or Lichii file goes in: each player's start puts Squadala onto their own
# Longshot 4 (scripts\longshot-install.ps1: Squadala's builder from the list -Builders gives, built on their own game), and
# Host and Join are in the game itself. Longshot 4 only (design-longshot4-install I6): no Longshot 3 build is in the kit.
# This is the only Windows kit builder: the emulator kit builder (make_kit.ps1) was removed in 0.11.12 with the emulator.
#
#   powershell -ExecutionPolicy Bypass -File tools\release\make_kit_hookshot.ps1 -Release <tag>
#
# The kit (docs/setup.md says what the player does with it):
#   Start Squadala.bat      the one entry point: checks, update, first game build, start (scripts\start.ps1). The only
#                           start file from v0.11.4 on: its old name "Start OoT Co-op.bat" (up to v0.11.3) is gone, and
#                           the kit's updater points the player's shortcuts and Steam entries at this one
#                           (update.ps1 Update-KitStartLinks)
#   Start Squadala Local Co-op.bat   local co-op on this PC with no key at the start: sets OOT_COOP_LOCAL_SETUP=1 (the
#                           setup window opens before the games; an argument 2/3/4 sets OOT_COOP_LOCAL_PLAYERS
#                           instead, no window), then Start Squadala.bat runs (one line)
#   README.txt              ten lines: what to do
#   Update.bat              the updater in one file (also attached to the release for older kits)
#   Revert.bat              back to the version before the last update (Update.bat -Revert)
#   coop-options.ini        the player's switches (the co-op module reads and writes it)
#   start-server.cmd        a dedicated server, for those who want one; with server\ it also marks the kit
#                           folder for the module (hookshot/src/coop_title.cpp, FindKit)
#   make-puppet-pack.cmd    the puppet pack made again on its own (puppet-pack.ps1 -Squadala; the start makes it too)
#   NVIDIA DLSS.bat         the game built again with NVIDIA DLSS, after NVIDIA's license (upscaler.ps1 -Dlss)
#   AMD FSR 4.bat           the game built again with AMD FSR 4 and its native AA, after AMD's license (upscaler.ps1 -Fsr4)
#   Intel XeSS.bat          the game built again with Intel XeSS, after Intel's license (upscaler.ps1 -Xess)
#   Uninstall Character Select.bat, Reinstall Character Select.bat   Snail's mod out of the game, or made again (asks about
#                           the NPC characters): scripts\character-select.ps1 sets the answer, then Start Squadala.bat runs
#   Uninstall Squadala.bat  Squadala's Longshot 4 install off this PC (scripts\uninstall.ps1; asks to keep the saves)
#   Choose Game File.bat    another game file (.nup) for the game: Start Squadala.bat -ChooseGame (a list of the .nup files found, or one dragged in)
#   server\                 coop_server.exe and the Visual C++ runtime
#   hookshot\               hookshot_coop.dll (the co-op module), the runtime, TOOLS.txt (the pack tool's Python), OOTRR.txt, enemies-extra\, CHARACTER-SELECT.txt;
#                           squadala-steam-link.exe + steam_appid.txt (the Steam link, MIT); steam_api64.dll (Valve's, release kits: -SteamSdk)
#   scripts\                everything else the launcher runs; collect-logs.cmd for bug reports
#   tools\puppet_pack\      builds the other players' Link from the player's own game
#   nucleus\                OoTCoop.js, the Nucleus Co-op split-screen handler (tools\nucleus), and README.txt: how
#                           to install it (Nucleus's + / Add game) and play, also with friends on other PCs
#   docs\                   SETUP.md, KNOWN-ISSUES.md
#   licenses\               GPL-3.0, THIRD_PARTY_NOTICES.md, SOURCE.txt, ENet and fmt licences
#   logs\, VERSION.txt, MANIFEST.txt (the kit's own files, for the updater)
# No game files, keys, firmware, puppet pack or Hookshot build go in.
#
# -BuildDir     this repo's CMake build folder with coop_server and hookshot_coop (Release; default build\)
# -HookshotDll  hookshot_coop.dll (default: found under -BuildDir)
# -ServerExe    coop_server.exe (default: found under -BuildDir); tools/dev/kit.ps1 passes the staged, tag-stamped copies of both
# -SteamLink    squadala-steam-link.exe (design-steam-relay-0144 phase 3; default: found under -BuildDir). None found: the
#               kit has no Steam link and the game offers no Steam rows (it says so here)
# -SteamApi     steam_api64.dll from the Steamworks SDK's redistributable_bin (its agreement allows shipping it with the
#               program that uses it). None: the Steam link loads an installed Spacewar's (steam://install/480)
# -SteamSdk     the folder outside the repo with the maintainer's copy of the SDK's redistributable_bin (win64\steam_api64.dll;
#               default: the environment variable SQUADALA_STEAM_SDK). A release/rc kit (-Release v1.2.3...) needs it (or
#               -SteamApi) and the Steam link, and checks Valve's Authenticode signature: without them it stops.
# -TestKit      a kit no player gets: a missing or unsigned Steam library only warns, whatever -Release says
# -OutRoot      where the kit folder goes (default ..\coop-kit beside the main checkout)
# -Port         the default server port written into the kit (27510)
# -Release      the release tag: the kit is named Squadala-<Release>
# -NoZip        skip the zip
# -DeltaFrom    the previous release's Squadala-<prev>-windows.zip: also Squadala-<tag>-windows-from-<prev>.zip and its
#               .sha256, the changed-files update (make_update_delta.ps1; design-build-seconds-0144 3.11, row bs-13).
#               Not uploading them is the undo: every updater then takes the whole zip
# -Longshot4Program  Squadala's Longshot 4 program (v4.3.1 + hookshot/patches-v4; design-longshot4-install I1): into
#               longshot4\Longshot.exe with longshot4\squadala-program.json (made_for = hookshot/PIN-v4's tag, bases = its
#               builder's SHA-256); Start Squadala.bat then installs onto the player's Longshot (scripts\longshot-install.ps1)
# -Builders     squadala-builders.json from CI's squadala-builder workflow for this release (design-longshot4-install I2):
#               put in scripts\ with longshot-delta.ps1 and the kit's zstd.exe (PIN-v4's zstd-windows-x64). Required:
#               the kit is Longshot 4 only (design-longshot4-install I6)
param(
    [string]$BuildDir = '',
    [string]$HookshotDll = '',
    [string]$ServerExe = '',
    [string]$SteamLink = '',
    [string]$SteamApi = '',
    [string]$SteamSdk = '',
    [switch]$TestKit,
    [string]$OutRoot = '',
    [ValidateRange(1, 65535)][int]$Port = 27510,
    [ValidatePattern('^[A-Za-z0-9._-]*$')][string]$Release = '',
    [switch]$NoZip,
    [string]$DeltaFrom = '',
    [string]$Longshot4Program = '',
    [string]$Builders = '',
    [string]$CacheDir = ''
)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
# Step times (row bs-9): Mark-KitStep '<name>' closes the step that ran since the last mark; the last line before the zip
# message is "Kit step times: <name>=<s>s ...", which tools/dev/kit.ps1 copies into its log and kit.json.
$kitSw = [System.Diagnostics.Stopwatch]::StartNew(); $kitLast = 0.0
$kitTimes = New-Object System.Collections.Generic.List[string]
function Mark-KitStep([string]$Name) {
    $now = $kitSw.Elapsed.TotalSeconds
    $kitTimes.Add($Name + '=' + ($now - $script:kitLast).ToString('F1', [Globalization.CultureInfo]::InvariantCulture) + 's')
    $script:kitLast = $now
}
. (Join-Path $here 'check_paths.ps1')
. (Join-Path $here 'kit_text.ps1')
. (Join-Path $here 'kit_pack.ps1')   # (the puppet pack tool's part: Copy-KitPack, Test-KitPackData)
. (Join-Path $here 'steam_sdk.ps1')   # (Steam's library: the SDK folder, Valve's signature, the notice)
. (Join-Path $here 'version_slot.ps1')   # (the co-op version text in the module and the server)
. (Join-Path $here 'kit_deps.ps1')   # (the licences of fmt and ENet: where the build's CMakeCache says their sources are)
function Copy-Text([string]$From, [string]$To) { Copy-KitText $From $To $Port }
# The Squadala window mod's stamp, as tools/squadala_ui_mod.py stamp() makes it: SHA-256 of the lines
# "<file sha256>  <path>`n" of mods/squadala-ui's files (paths with '/', ordinal order, types/node_modules/__pycache__ left out).
function Get-KitSquadalaUiStamp([string]$Root) {
    $skip = @('types', 'node_modules', '__pycache__')
    $base = (Resolve-Path -LiteralPath $Root).Path.TrimEnd('\', '/')
    $rels = New-Object System.Collections.Generic.List[string]
    $walk = { param($d) foreach ($i in Get-ChildItem -LiteralPath $d -Force) {
        if ($i.PSIsContainer) { if ($skip -notcontains $i.Name) { & $walk $i.FullName } }
        else { $rels.Add($i.FullName.Substring($base.Length + 1).Replace('\', '/')) } } }
    & $walk $base
    $arr = $rels.ToArray(); [Array]::Sort($arr, [StringComparer]::Ordinal)
    $text = ($arr | ForEach-Object { "$((Get-FileHash -LiteralPath (Join-Path $base $_) -Algorithm SHA256).Hash.ToLowerInvariant())  $_`n" }) -join ''
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try { return (($sha.ComputeHash((New-Object System.Text.UTF8Encoding($false)).GetBytes($text)) | ForEach-Object { $_.ToString('x2') }) -join '') }
    finally { $sha.Dispose() }
}
function Invoke-Git([string]$Dir) {
    $out = & git.exe -C $Dir @args 2>$null
    if ($LASTEXITCODE -ne 0) { return '' }
    return ($out -join "`n").Trim()
}
function Test-BinaryHas([string]$Path, [string]$Text) {
    return [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($Path)).Contains($Text)
}
function Get-Sha([string]$Path) { (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }

# What goes in. Files listed here and nowhere else, so a review sees the whole kit in one place.
# The kit folder the player sees (design-kit-cleanup, table T): the three files used most at the top ($KitTop), the files a
# player runs on purpose in Tools\ ($KitTools, from kit\Tools\; Update.bat is made there below), everything else in
# "Squadala files\" (the kit's home: every script finds it as the parent of its scripts\ folder; $KitHomeTop from kit\).
$KitTop = @('Start Squadala.bat', 'Start Squadala Local Co-op.bat', 'collect-logs.cmd')
# Squadala.exe (design-launcher-exe-0144): the launcher window at the top, built here from launcher\Squadala.cs (not copied):
# its buttons run the files above. No kit without it (build-launcher.ps1 throws when csc.exe is missing).
$KitLauncher = 'Squadala.exe'
$KitTools = @('README.txt', 'Revert.bat', 'NVIDIA DLSS.bat', 'AMD FSR 4.bat', 'Intel XeSS.bat', 'Uninstall Character Select.bat',
    'Reinstall Character Select.bat', 'Uninstall Squadala.bat', 'Choose Game File.bat', 'check-hosting.cmd')
$KitHomeTop = @('start-server.cmd', 'make-puppet-pack.cmd', 'coop-options.ini')
$KitHomeName = 'Squadala files'
$KitScripts = @('start.ps1', 'start-checks.ps1', 'play.ps1', 'coop-ini.ps1', 'kit-paths.ps1', 'hosting.ps1', 'relay-join.ps1',
    'invite.ps1', 'discord_status.py', 'update.ps1', 'start-server.ps1', 'collect-logs.ps1', 'collect-logs.cmd', 'problem-report.ps1', 'problem-report.cmd', 'problem-send.ps1', 'player-report.ps1', 'player-report.cmd', 'problem-send-url.txt',
    'log-mask.ps1', 'windows-checks.ps1', 'console-mode.ps1', 'local-coop.ps1', 'local-coop-start.ps1', 'local-setup.ps1', 'local-pads.ps1', 'character-select.ps1', 'kit-v4-home.ps1',
    'longshot-find.ps1', 'longshot-install.ps1', 'uninstall.ps1', 'puppet-pack.ps1', 'kit-layout.ps1', 'check-hosting.ps1', 'upscalers-v4.ps1', 'upscaler.ps1')
$KitDocs = @(@('setup.md', 'SETUP.md'), @('known-issues.md', 'KNOWN-ISSUES.md'))
# Never in this kit (emulator kits only); make_kit_hookshot refuses a kit that has one.
$EmulatorOnly = '(?i)(^|\\)(emulator\\|lichii|fritchii|.*\.nx2recipe$|Host\.bat$|Join\.bat$|Host-Hookshot\.bat$|Join-Hookshot\.bat$|Play-OoT-Coop\.bat$|Build-Hookshot-Coop\.bat$|play\.cmd$|start-join\.cmd$|start-relay\.cmd$|qt6|Qt6|SDL2\.dll$)'

$repo = Invoke-Git $here rev-parse --show-toplevel
if (-not $repo) { throw 'tools\release is not inside a git checkout' }
$repo = [System.IO.Path]::GetFullPath($repo)
$mainCheckout = Split-Path -Parent ([System.IO.Path]::GetFullPath((Invoke-Git $repo rev-parse --path-format=absolute --git-common-dir)))
if (-not $BuildDir) { $BuildDir = Join-Path $repo 'build' }
if (-not $OutRoot) { $OutRoot = Join-Path (Split-Path -Parent $mainCheckout) 'coop-kit' }
$BuildDir = [System.IO.Path]::GetFullPath($BuildDir)
$OutRoot = [System.IO.Path]::GetFullPath($OutRoot)
if (($OutRoot + '\').StartsWith($repo + '\', [StringComparison]::OrdinalIgnoreCase)) { throw "The kit must go outside the repo: $OutRoot" }

# The server and the module, both Release.
$server = if ($ServerExe) { if (Test-Path -LiteralPath $ServerExe) { $ServerExe } } else {
    @('server\coop_server.exe', 'server\Release\coop_server.exe') | ForEach-Object { Join-Path $BuildDir $_ } |
        Where-Object { Test-Path $_ } | Select-Object -First 1 }
if (-not $server) { throw "No coop_server.exe in $BuildDir. Build it: cmake --build build --config Release --target coop_server" }
if (Test-BinaryHas $server 'VCRUNTIME140D.dll') { throw "$server is a Debug build; build Release." }
if (-not $HookshotDll) {
    $HookshotDll = Get-ChildItem -LiteralPath $BuildDir -Filter 'hookshot_coop.dll' -File -Recurse -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -notmatch '\\(Debug|_deps)\\' } | Sort-Object LastWriteTime -Descending | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $HookshotDll -or -not (Test-Path -LiteralPath $HookshotDll)) { throw 'No hookshot_coop.dll: build the hookshot_coop target (Release) or pass -HookshotDll.' }
if (Test-BinaryHas $HookshotDll 'VCRUNTIME140D.dll') { throw "$HookshotDll is a Debug build; build Release." }
# Longshot 4 only (design-longshot4-install I6): the kit is made with Squadala's builder list, never without.
if (-not $Builders) { throw 'No -Builders: the kit is Longshot 4 only. Give the squadala-builders.json of the squadala-builder workflow for this commit.' }
$pin = @{}
Get-Content (Join-Path $repo 'hookshot\PIN-v4') | ForEach-Object { if ($_ -match '^(\w+)=(.*)$') { $pin[$Matches[1]] = $Matches[2].Trim() } }
if (-not $pin.commit -or -not $pin.repo -or -not $pin.tag) { throw 'hookshot\PIN-v4 has no repo, commit or tag' }

# The Visual C++ runtime, beside the server and the module (longshot-install.ps1 puts it beside the game too):
# the kit refuses to be made without it, as a PC without it could not run co-op.
$crt = $null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (Test-Path $vswhere) {
    foreach ($vs in & $vswhere -all -products * -property installationPath) {
        $crt = Get-ChildItem (Join-Path $vs 'VC\Redist\MSVC\*\x64\Microsoft.VC14*.CRT') -Directory -ErrorAction SilentlyContinue |
            Sort-Object FullName -Descending | Select-Object -First 1
        if ($crt) { break }
    }
}
if (-not $crt) { throw 'The Visual C++ runtime folder (VC\Redist\MSVC\...\x64\Microsoft.VC14x.CRT) was not found: install the VS build tools.' }

# fmt's licence (the module links it), from the build the module came from, then -BuildDir.
$fmtRoots = @()
for ($d = Split-Path -Parent ([System.IO.Path]::GetFullPath($HookshotDll)); $d; $d = Split-Path -Parent $d) {
    if (Test-Path -LiteralPath (Join-Path $d 'CMakeCache.txt')) { $fmtRoots += $d; break }
}
$fmtRoots += $BuildDir
$fmtLicense = Find-KitDepLicense $fmtRoots 'fmt'
if (-not $fmtLicense) { throw "fmt's LICENSE not found in the fmt source of the build that made $HookshotDll ($(Get-KitDepSource $fmtRoots[0] 'fmt'))." }
$speexLicense = Find-KitDepLicense $fmtRoots 'speexdsp' 'COPYING*'   # (the echo cancel, built into the module as fmt is)
if (-not $speexLicense) { throw "SpeexDSP's COPYING not found in the SpeexDSP source of the build that made $HookshotDll ($(Get-KitDepSource $fmtRoots[0] 'speexdsp'))." }
$enetLicense = Find-KitDepLicense @($BuildDir) 'enet'
if (-not $enetLicense) { throw "ENet's LICENSE not found in the ENet source of $BuildDir ($(Get-KitDepSource $BuildDir 'enet'))." }
Mark-KitStep 'checks'

# Lay out the kit.
$name = if ($Release) { "Squadala-$Release" } else { 'Squadala-{0:yyyyMMdd-HHmm}' -f (Get-Date) }
$top = Join-Path $OutRoot $name
$kit = Join-Path $top $KitHomeName
if (Test-Path $top) { throw "$top already exists; wait a minute or remove it." }
New-Item -ItemType Directory -Force -Path $kit | Out-Null
Write-Host "Kit: $top"
$src = Join-Path $here 'kit'
foreach ($f in $KitTop) { Copy-Text (Join-Path $src $f) (Join-Path $top $f) }
& (Join-Path $here 'launcher\build-launcher.ps1') -Out (Join-Path $top $KitLauncher) -Release $Release
foreach ($f in $KitTools) { Copy-Text (Join-Path $src "Tools\$f") (Join-Path $top "Tools\$f") }
foreach ($f in $KitHomeTop) { Copy-Text (Join-Path $src $f) (Join-Path $kit $f) }
foreach ($f in $KitScripts) { Copy-Text (Join-Path $src "scripts\$f") (Join-Path $kit "scripts\$f") }
Mark-KitStep 'scripts'
Copy-Text (Join-Path $src 'coop.ini.template') (Join-Path $kit 'scripts\coop.ini.template')
# the game window's icon (the start puts the png beside the exe; the module sets it with the title "Squadala!")
foreach ($f in 'squadala-icon.png', 'squadala.ico') { Copy-Item -LiteralPath (Join-Path $src "assets\$f") -Destination (Join-Path $kit "scripts\$f") -Force }
Copy-Text (Join-Path $src 'coop-options.ini') (Join-Path $kit 'scripts\coop-options.default.ini')
Copy-Text (Join-Path $here 'verify_kit.ps1') (Join-Path $kit 'scripts\verify_kit.ps1')
# The Longshot 4 install's Squadala builder (design-longshot4-install I2): the list of its files (CI-made), the script that
# turns the player's stock Longshot program into it, and the zstd.exe that applies the delta, checked by PIN-v4's SHA-256.
if ($Builders) {
    # (the start reads it: a Windows program with its SHA-256 and the Longshot tag it is made for, longshot-install.ps1)
    $bl = Get-Content -LiteralPath $Builders -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($bl.v -ne 1 -or -not $bl.url -or "$($bl.platforms.'windows-x64'.full.sha256)" -notmatch '^[0-9a-f]{64}$' -or -not "$($bl.longshot.tag)") {
        throw "$Builders is not a squadala-builders.json with a windows-x64 program (the squadala-builder workflow's manifest)"
    }
    # (owner5b 5a: a builder made without game/mods/squadala starts no Squadala window; its list says which mod it has)
    $uiWant = Get-KitSquadalaUiStamp (Join-Path $repo 'mods\squadala-ui')
    if ("$($bl.squadala_ui)" -ne $uiWant) {
        $had = if ("$($bl.squadala_ui)") { "the Squadala window of another mods/squadala-ui ($($bl.squadala_ui))" } else { 'no Squadala window (no squadala_ui: system/squadala not in it)' }
        throw "$Builders's builder has $had; this repo's is $uiWant. Run the squadala-builder workflow on this commit and use its list."
    }
    Copy-Text $Builders (Join-Path $kit 'scripts\squadala-builders.json')
    Copy-Text (Join-Path $src 'scripts\longshot-delta.ps1') (Join-Path $kit 'scripts\longshot-delta.ps1')
    $zl = @(((Get-Content -LiteralPath (Join-Path $repo 'hookshot\PIN-v4') | Where-Object { $_ -like 'zstd-windows-x64=*' }) -replace '^zstd-windows-x64=', '') -split '\s+')
    if ($zl.Count -ne 4 -or $zl[1] -ne 'sha256') { throw 'hookshot\PIN-v4 has no zstd-windows-x64=<url> sha256 <hex> <path in zip>' }
    # (the download is kept under its SHA-256: -CacheDir, tools/dev/kit.ps1's kit-cache\downloads; else <OutRoot>\.cache)
    $zzip = Join-Path $(if ($CacheDir) { $CacheDir } else { Join-Path $OutRoot '.cache' }) "$($zl[2]).zip"
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $zzip) | Out-Null
    if (-not (Test-Path -LiteralPath $zzip) -or (Get-Sha $zzip) -ne $zl[2]) { Invoke-WebRequest -Uri $zl[0] -OutFile $zzip -UseBasicParsing }
    if ((Get-Sha $zzip) -ne $zl[2]) { throw "$($zl[0]): SHA-256 differs from hookshot\PIN-v4" }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $za = [System.IO.Compression.ZipFile]::OpenRead($zzip)
    try { [System.IO.Compression.ZipFileExtensions]::ExtractToFile($za.GetEntry($zl[3]), (Join-Path $kit 'scripts\zstd.exe'), $true) } finally { $za.Dispose() }
    New-Item -ItemType Directory -Force -Path (Join-Path $kit 'licenses') | Out-Null
    Copy-Text (Join-Path $src 'zstd-LICENSE.txt') (Join-Path $kit 'licenses\zstd-BSD.txt')
}
Mark-KitStep 'builders'
& (Join-Path $here 'make_update_bat.ps1') -Out (Join-Path $top 'Tools\Update.bat')
Mark-KitStep 'update_bat'
if ($Longshot4Program) {
    # (one source for the Longshot Squadala is made from: hookshot/PIN-v4's tag and its builder's SHA-256)
    $pin = @{}
    foreach ($l in Get-Content -LiteralPath (Join-Path $here '..\..\hookshot\PIN-v4')) { if ($l -match '^(\w+)=(.*)$') { $pin[$Matches[1]] = $Matches[2] } }
    if (-not $pin.tag -or $pin.builder -notmatch 'sha256 ([0-9a-f]{64})') { throw 'hookshot/PIN-v4 has no tag or builder sha256' }
    $l4 = Join-Path $kit 'longshot4'
    New-Item -ItemType Directory -Force -Path $l4 | Out-Null
    Copy-Item -LiteralPath $Longshot4Program -Destination (Join-Path $l4 'Longshot.exe') -Force
    $info = [ordered]@{ made_for = $pin.tag; bases = @($Matches[1]); program_sha256 = (Get-Sha (Join-Path $l4 'Longshot.exe')) }
    [System.IO.File]::WriteAllText((Join-Path $l4 'squadala-program.json'), (([pscustomobject]$info) | ConvertTo-Json) + "`n", (New-Object System.Text.UTF8Encoding($false)))
    Write-Host "  longshot4\Longshot.exe (made for Longshot $($pin.tag))"
}

$srv = Join-Path $kit 'server'
New-Item -ItemType Directory -Force -Path $srv | Out-Null
Copy-Item $server $srv
$hsKit = Join-Path $kit 'hookshot'
New-Item -ItemType Directory -Force -Path $hsKit | Out-Null
Copy-Item -LiteralPath $HookshotDll -Destination $hsKit
foreach ($dir in $srv, $hsKit) { Get-ChildItem $crt.FullName -Filter '*.dll' | Copy-Item -Destination $dir }
# The co-op version text (version_slot.ps1): a release kit's module and server say its name, stamped on the kit's copies,
# never in the build tree. tools/dev/kit.ps1 -Tag passes copies stamped the same way (then this changes nothing).
$kitDll = Join-Path $hsKit (Split-Path -Leaf $HookshotDll)
$kitSrv = Join-Path $srv (Split-Path -Leaf $server)
if (Test-KitVersionStamp $Release) {
    foreach ($f in $kitDll, $kitSrv) {
        $was = Get-KitVersionSlot $f
        $now = Set-KitVersionSlot $f $Release
        Write-Host "  $(Split-Path -Leaf (Split-Path -Parent $f))\$(Split-Path -Leaf $f): co-op version '$now'$(if ($was -cne $now) { " (built as '$was')" })"
    }
} else {
    Write-Host "  co-op version as built: '$(Get-KitVersionSlot $kitDll)' (not a release kit: not stamped)"
}
Copy-Text (Join-Path $src 'hookshot\TOOLS.txt') (Join-Path $hsKit 'TOOLS.txt')   # (the pack tool's Python: puppet-pack.ps1)
Copy-Text (Join-Path $src 'hookshot\OOTRR.txt') (Join-Path $hsKit 'OOTRR.txt')   # (the randomizer the build fetches)
# (the extra enemy files, enemies/extra: longshot-install.ps1 gives them to the randomizer when OOTRR.txt says extra_behaviors=1)
$extraSrc = (Resolve-Path -LiteralPath (Join-Path $repo 'enemies\extra')).Path.TrimEnd('\')
$extraKit = Join-Path $hsKit 'enemies-extra'
if (Test-Path -LiteralPath $extraKit) { Remove-Item -LiteralPath $extraKit -Recurse -Force }
foreach ($f in @(Get-ChildItem -LiteralPath $extraSrc -Recurse -File)) {
    $to = Join-Path $extraKit $f.FullName.Substring($extraSrc.Length + 1)
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
    Copy-Text $f.FullName $to
}
Copy-Text (Join-Path $src 'hookshot\CHARACTER-SELECT.txt') (Join-Path $hsKit 'CHARACTER-SELECT.txt')   # (Snail's mod the start fetches, asked first)
# (build-legacy-glitches-0144: the mods the kit carries whole, byte for byte: hookshot\mods\<folder>, Legacy Glitches by
# Layz; longshot-install.ps1 Install-SquadalaBundledMods puts each into the profile, off)
$bundledSrc = Join-Path $src 'hookshot\mods'
if (Test-Path -LiteralPath $bundledSrc -PathType Container) {
    if (Test-Path -LiteralPath (Join-Path $hsKit 'mods')) { Remove-Item -LiteralPath (Join-Path $hsKit 'mods') -Recurse -Force }
    Copy-Item -LiteralPath $bundledSrc -Destination (Join-Path $hsKit 'mods') -Recurse -Force
    # (the repo keeps each one's ExeFS files in code\: tools/check_content.py allows no exefs folder; the kit's is the mod's own)
    foreach ($d in @(Get-ChildItem -LiteralPath (Join-Path $hsKit 'mods') -Directory)) {
        $code = Join-Path $d.FullName 'code'
        if (Test-Path -LiteralPath $code -PathType Container) { Rename-Item -LiteralPath $code -NewName 'exefs' }
    }
}
# The Steam link (design-steam-relay-0144 phase 3): its own program (steam_link/, MIT) and steam_appid.txt beside the
# module (it looks for itself there: coop_steam_link.cpp HelperFile; longshot-install.ps1 puts both in the module's home;
# the runtime DLLs above serve it too). Steam's steam_api64.dll only from -SteamApi; else it loads an installed Spacewar's.
if (-not $SteamLink) {
    $SteamLink = @('steam_link\squadala-steam-link.exe', 'steam_link\Release\squadala-steam-link.exe') |
        ForEach-Object { Join-Path $BuildDir $_ } | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
}
if ($SteamLink) {
    if (-not (Test-Path -LiteralPath $SteamLink)) { throw "-SteamLink: no file at $SteamLink" }
    if (Test-BinaryHas $SteamLink 'VCRUNTIME140D.dll') { throw "$SteamLink is a Debug build; build Release." }
    Copy-Item -LiteralPath $SteamLink -Destination (Join-Path $hsKit 'squadala-steam-link.exe')
    Copy-Item -LiteralPath (Join-Path $repo 'steam_link\steam_appid.txt') -Destination (Join-Path $hsKit 'steam_appid.txt')
    Write-Host '  hookshot\squadala-steam-link.exe: the Steam link (Steam code, Steam friends)'
} else {
    Write-Host "  No squadala-steam-link.exe under $BuildDir (build the squadala-steam-link target): this kit has no Steam link." -ForegroundColor Yellow
}
# Steam's library (owner 12-17, design-direct-connection-0144 section 7 Q1; steam_sdk.ps1): steam_api64.dll unchanged from
# the maintainer's Steamworks SDK copy outside the repo (-SteamSdk, else SQUADALA_STEAM_SDK; -SteamApi names the file
# itself), Valve's Authenticode signature checked. A release/rc kit (-Release v1.2.3...) without the Steam link or the
# library, or with a library Valve did not sign, stops here; a test kit (any other -Release, or -TestKit) only warns.
$steamRelease = Test-SteamReleaseKit $Release $TestKit.IsPresent
$steamSdkDir = Get-SteamSdkDir $SteamSdk
$steamLib = $null
if ($steamRelease -and -not $SteamLink) {
    throw "Release kit ${Release}: no squadala-steam-link.exe under $BuildDir (build the squadala-steam-link target, or -SteamLink): a release kit carries the Steam link and Steam's library. -TestKit for a kit no player gets."
}
if ($SteamLink -and -not $SteamApi -and $steamSdkDir) {
    $SteamApi = Find-SteamSdkFile $steamSdkDir 'win64'
    if (-not $SteamApi) { Write-Host "  No win64\steam_api64.dll in the Steam SDK folder $steamSdkDir." -ForegroundColor Yellow }
}
if ($SteamApi) {
    if (-not $SteamLink) { throw '-SteamApi without the Steam link program: nothing would use it.' }
    if (-not (Test-Path -LiteralPath $SteamApi) -or (Split-Path -Leaf $SteamApi) -ne 'steam_api64.dll') { throw "-SteamApi: no steam_api64.dll at $SteamApi" }
    $sig = Get-SteamApiSignature $SteamApi
    if (-not $sig.Valve) {
        $why = "$SteamApi is not signed by Valve (Authenticode: $($sig.Status)$(if ($sig.Signer) { ", $($sig.Signer)" })): only the Steamworks SDK's own file ships."
        if ($steamRelease) { throw "Release kit ${Release}: $why" }
        Write-Host "  WARNING (test kit): $why" -ForegroundColor Yellow
    }
    $steamLinux = Find-SteamSdkFile $steamSdkDir 'linux64'
    $steamLib = [pscustomobject]@{ Sha = (Get-SteamFileSha $SteamApi); Signer = $(if ($sig.Valve) { $sig.Signer } else { '' })
        LinuxSha = $(if ($steamLinux) { Get-SteamFileSha $steamLinux } else { '' }) }
    Copy-Item -LiteralPath $SteamApi -Destination (Join-Path $hsKit 'steam_api64.dll')
    Write-Host "  hookshot\steam_api64.dll: Steam's library (Valve, Steamworks SDK), sha256 $($steamLib.Sha)"
} elseif ($steamRelease) {
    throw ("Release kit ${Release}: no steam_api64.dll. Give the folder with the Steamworks SDK's redistributable_bin copy " +
        "(win64\steam_api64.dll): -SteamSdk <folder> or the environment variable $SteamSdkEnvName (never a file in the repo). -TestKit for a kit no player gets.")
} elseif ($SteamLink) {
    Write-Host "  WARNING (test kit): no steam_api64.dll (-SteamSdk / $SteamSdkEnvName): this kit's Steam link loads an installed Spacewar's." -ForegroundColor Yellow
}
# Row 342 redo (forms-342-next, P0): a module built with enemy forms in (CMake COOP_ENEMY_FORMS_BUILT=ON, read from the
# CMakeCache of the build that made the DLL, else -BuildDir's: kit.ps1 passes a staged copy of it) gets hookshot\ENEMY-FORMS.txt, which kit-paths.ps1 Get-KitFormsPackArgs
# turns into the pack's --enemy-forms. A normal build: no file.
$formsCache = Find-KitBuildCache $HookshotDll $BuildDir
if ($formsCache -and (Select-String -LiteralPath $formsCache -Pattern '^COOP_ENEMY_FORMS_BUILT:BOOL=(ON|1|TRUE|YES)$' -Quiet)) {
    [System.IO.File]::WriteAllLines((Join-Path $hsKit 'ENEMY-FORMS.txt'), [string[]]@(
        'This kit''s hookshot_coop.dll has the enemy forms built in (COOP_ENEMY_FORMS_BUILT=ON), so its puppet pack is made with --enemy-forms.',
        'The forms are off at the start: turn them on in the pause menu, Mods > Enemy forms (in co-op the host''s choice counts).'))
    Write-Host "Enemy forms: ON in this module ($formsCache): hookshot\ENEMY-FORMS.txt written."
}

# The puppet pack tool (puppet-pack.ps1 runs it with the Python TOOLS.txt pins): its modules, strings and data folders
# (kit_pack.ps1, which tests\kit_pack_test.ps1 checks on its own in CI).
Mark-KitStep 'binaries'
$null = Copy-KitPack $repo $kit $Port
Mark-KitStep 'pack_tool'

# The Nucleus Co-op handler (split screen on one PC; docs/play-lan.md) and its few steps.
Copy-Text (Join-Path $repo 'tools\nucleus\OoTCoop.js') (Join-Path $kit 'nucleus\OoTCoop.js')
Copy-Text (Join-Path $src 'nucleus\README.txt') (Join-Path $kit 'nucleus\README.txt')

foreach ($doc in $KitDocs) { Copy-Text (Join-Path $repo "docs\$($doc[0])") (Join-Path $kit "docs\$($doc[1])") }
$lic = Join-Path $kit 'licenses'
New-Item -ItemType Directory -Force -Path $lic, (Join-Path $kit 'logs') | Out-Null
Copy-Item (Join-Path $repo 'LICENSE') (Join-Path $lic 'oot-remake-multiplayer-GPL-3.0.txt')
Copy-Text (Join-Path $repo 'THIRD_PARTY_NOTICES.md') (Join-Path $lic 'THIRD_PARTY_NOTICES.md')
Copy-Item $enetLicense (Join-Path $lic 'ENet-MIT.txt')
Copy-Item -LiteralPath $fmtLicense (Join-Path $lic 'fmt-MIT.txt')
Copy-Item -LiteralPath $speexLicense (Join-Path $lic 'speexdsp-BSD.txt')
if ($SteamLink) { Copy-Text (Join-Path $repo 'steam_link\LICENSE') (Join-Path $lic 'squadala-steam-link-MIT.txt') }
if ($steamLib) {
    [System.IO.File]::WriteAllLines((Join-Path $lic 'Steamworks-SDK-NOTICE.txt'), (Get-SteamNoticeLines 'hookshot\steam_api64.dll' $steamLib.Sha $steamLib.Signer 'linux64/libsteam_api.so' $steamLib.LinuxSha))
}

$commit = Invoke-Git $repo rev-parse HEAD
[System.IO.File]::WriteAllLines((Join-Path $lic 'SOURCE.txt'), [string[]]@(
    "Source code for this build$(if ($Release) { " ($Release)" })",
    '',
    'The co-op code (the module, the server, the puppet pack tool, these scripts), GPL-3.0:',
    "  https://github.com/daurosk/oot-remake-multiplayer/tree/$commit",
    "  $(if ($Release) { "(tag $Release) " })commit $commit; hookshot\hookshot_coop.dll is its CMake target hookshot_coop.",
    '',
    'Longshot: Team MagicBean''s static recompilation, GPL-3.0. Squadala''s Longshot program (scripts\squadala-builders.json),',
    "which ""Start Squadala.bat"" downloads and builds your game with, is Longshot $($pin.tag):",
    "  $($pin.repo)/src/commit/$($pin.commit)",
    '  with the patches in hookshot/patches-v4 of the co-op repo at the commit above.',
    '',
    'If a link stops working, open an issue on the co-op repo and the source will be sent to you.'))
[System.IO.File]::WriteAllLines((Join-Path $kit 'VERSION.txt'), [string[]]@(
    "kit: $name$(if ($Release) { " (release $Release)" })",
    'kind: hookshot',
    "built: $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss zzz')",
    "co-op repo: $commit ($(Invoke-Git $repo rev-parse --abbrev-ref HEAD))$(if (Invoke-Git $repo status --porcelain --untracked-files=no) { ' with uncommitted changes' })",
    "hookshot pin: $($pin.commit)",
    "hookshot_coop.dll: $((Get-Sha $kitDll).Substring(0, 16)) (sha256, first 16)",
    "coop_server.exe: $((Get-Sha $kitSrv).Substring(0, 16)) (sha256, first 16)",
    "$($KitLauncher): $((Get-Sha (Join-Path $top $KitLauncher)).Substring(0, 16)) (sha256, first 16)",
    "visual c++ runtime: $($crt.Name)",
    "default port: $Port") + @(if ($steamLib) { "steam_api64.dll: $($steamLib.Sha) (sha256; Valve's Steamworks SDK file, unchanged$(if ($steamLib.Signer) { ", signed $($steamLib.Signer)" }))" }))
Mark-KitStep 'docs_version'

# Nothing of the game, of an emulator or of anyone's data, and no compiled Python.
$banned = Get-ChildItem $top -Recurse -File | Where-Object {
    $_.Extension -in '.keys', '.nsp', '.nup', '.xci', '.nca', '.nro', '.nso', '.zs', '.pack', '.bfres', '.sarc' }
if ($banned) { throw "The kit holds files that must not ship: $(($banned | Select-Object -First 5 | ForEach-Object FullName) -join ', ')" }
$kitRoot = [System.IO.Path]::GetFullPath($top).TrimEnd('\') + '\'
$emu = @(Get-ChildItem $top -Recurse -Force | ForEach-Object { $_.FullName.Substring($kitRoot.Length) } | Where-Object { $_ -match $EmulatorOnly })
if ($emu) { throw "Emulator files in the Hookshot kit: $($emu -join ', ')" }
Get-ChildItem $top -Recurse -Directory -Force -Filter '__pycache__' | Remove-Item -Recurse -Force
$hits = @(Find-UserPath $top (Get-UserPathNeedles ([Environment]::GetFolderPath('UserProfile'))))
Mark-KitStep 'scan_names'
if ($hits) { throw "The build PC's user folder appears in: $(($hits | Select-Object -First 8 | ForEach-Object { $_.File.Substring($kitRoot.Length) }) -join ', ')" }

# MANIFEST.txt (in home): the kit's own files, TOP-relative ("Start Squadala.bat", "Tools\Revert.bat", "Squadala files\scripts\
# start.ps1"), so one list covers the whole kit; a line starting "Squadala files\" tells an updater the layout. Not
# logs\ or coop-options.ini (the player's).
$own = @(Get-ChildItem $top -Recurse -File | ForEach-Object { $_.FullName.Substring($kitRoot.Length) } |
    Where-Object { $_ -notmatch ('^(?i)' + [regex]::Escape("$KitHomeName\") + '(logs\\|coop-options\.ini$)') } | Sort-Object)
[System.IO.File]::WriteAllLines((Join-Path $kit 'MANIFEST.txt'), [string[]](@("# Files of $name, for Update.bat. Do not edit.", "$KitHomeName\MANIFEST.txt") + $own))
# The top holds exactly the entries of the design (a review of a kit sees it at once): the five of design-kit-cleanup and
# Squadala.exe.
$topNames = @(Get-ChildItem -LiteralPath $top -Force | ForEach-Object Name | Sort-Object)
$topWant = @(@($KitTop) + $KitLauncher + 'Tools' + $KitHomeName | Sort-Object)
if (($topNames -join '|') -ne ($topWant -join '|')) { throw "The kit's top is not the clean six: $($topNames -join ', ')" }
# N1 (design-kit-cleanup): the longest path in the kit. The start measures the TOP (start.ps1 step 4, start-checks.ps1
# Get-KitPathProblem, 'long' over 80 letters, as up to 0.13.x); a top of 80 letters plus the deepest top-relative kit path
# ("Squadala files\..." included) must stay under Windows' 260 (MAX_PATH with its NUL).
$deep = $own | Sort-Object Length -Descending | Select-Object -First 1
Write-Host "Deepest kit path: $deep ($($deep.Length) letters below the top)"
if (80 + 1 + $deep.Length -ge 260) { throw "N1: $deep is too deep for a top of 80 letters (Windows' 260): $($deep.Length) letters below the top" }

# Self-check (review-01111-a; CI builds only the Linux kit, which checks the same): every file of every pack data folder
# in the repo (tools\puppet_pack\<name>\data: charsel, coopmenu) is in the kit byte for byte, and strings\*.txt, or no kit is made.
$dataMiss = @(Test-KitPackData $repo $kit)
if ($dataMiss.Count -gt 0) { throw "make_kit_hookshot: the kit misses pack data (or it differs): $($dataMiss -join ', ')" }
Write-Host "Pack data self-check: OK (every tools\puppet_pack\*\data file in the kit, byte for byte)"
Mark-KitStep 'manifest_selfcheck'
$size = (Get-ChildItem $top -Recurse -File | Measure-Object Length -Sum).Sum
Write-Host ('Folder: {0:N1} MB, {1} files' -f ($size / 1MB), ($own.Count + 1))
if (-not $NoZip) {
    # Squadala-<tag>-windows.zip (beside the Linux kit's Squadala-<tag>-linux.zip), its .sha256 and Update.bat: the release
    # assets from v0.11.4 on. No oot-coop-<tag>.zip copy any more: the updaters up to v0.11.2 know only that name, so
    # they take v0.11.3 (the last release with it) and that kit's updater takes this one; or Update.bat does it at once.
    # The checksum is <name>-windows.sha256, never <zip>.sha256 again (design-kit-cleanup Q1, R2 item 4): the updaters of
    # 0.11.3-0.13.7 take a release only with <zip>.sha256 and cannot install this clean kit, so they skip it and take the
    # 0.13.8 bridge (old layout, still <zip>.sha256), whose updater takes this one. Updaters from 0.13.8 take both names.
    $zip = Join-Path $OutRoot "$name-windows.zip"
    & "$env:SystemRoot\System32\tar.exe" -a -c -f $zip -C $OutRoot $name   # (the top folder: the five entries)
    if ($LASTEXITCODE -ne 0) { throw "Zipping failed (tar $LASTEXITCODE)." }
    $hash = Get-Sha $zip
    $sum = Join-Path $OutRoot "$name-windows.sha256"
    [System.IO.File]::WriteAllText($sum, "$hash  $name-windows.zip`n", [System.Text.Encoding]::ASCII)
    if (Test-Path -LiteralPath "$zip.sha256") { Remove-Item -LiteralPath "$zip.sha256" -Force }   # (an earlier make's old name: never uploaded)
    Copy-Item -LiteralPath (Join-Path $top 'Tools\Update.bat') -Destination (Join-Path $OutRoot 'Update.bat') -Force
    Write-Host ('Zip: {0} ({1:N1} MB), SHA-256 {2}' -f $zip, ((Get-Item $zip).Length / 1MB), $hash)
    Write-Host "Release assets: $name-windows.zip, $name-windows.sha256 and Update.bat, all in $OutRoot"
    Mark-KitStep 'zip'
    if ($DeltaFrom) {
        if ((Split-Path -Leaf $DeltaFrom) -notmatch '^Squadala-(v\d[0-9A-Za-z.-]*)-windows\.zip$') { throw "-DeltaFrom: not a Squadala-<tag>-windows.zip: $DeltaFrom" }
        $dname = "$name-windows-from-$($Matches[1])"
        & (Join-Path $here 'make_update_delta.ps1') -Kit $top -BaseZip $DeltaFrom -Out (Join-Path $OutRoot "$dname.zip") -Sum (Join-Path $OutRoot "$dname.sha256")
        Write-Host "Changed-files update assets: $dname.zip and $dname.sha256 (only kits of $($Matches[1]) take them)"
    }
}
Write-Host "Kit step times: $($kitTimes -join ' ') total=$($kitSw.Elapsed.TotalSeconds.ToString('F1', [Globalization.CultureInfo]::InvariantCulture))s"
