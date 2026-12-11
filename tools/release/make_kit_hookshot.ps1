# Builds the Hookshot-only co-op kit (no emulator): one folder (and a zip of it) a player unzips and starts with
# "Start Squadala.bat". No emulator, Fritchii or Lichii file goes in: each player builds the Hookshot game on
# their own PC from their own game (scripts\hookshot-build.ps1), and Host and Join are in the game itself.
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
#   make-puppet-pack.cmd    the puppet pack made again on its own (Longshot 4: puppet-pack.ps1 -Squadala; else hookshot-build.ps1 -PackOnly; the start makes it too)
#   NVIDIA DLSS.bat         the game built again with NVIDIA DLSS, after NVIDIA's license (hookshot-build.ps1 -Dlss)
#   AMD FSR 4.bat           the game built again with AMD FSR 4 and its native AA, after AMD's license (hookshot-build.ps1 -Fsr4)
#   Intel XeSS.bat          Intel's XeSS library put beside the game, after Intel's license (hookshot-build.ps1 -Xess; no build)
#   Uninstall Character Select.bat, Reinstall Character Select.bat   Snail's mod out of the game, or made again (asks about
#                           the NPC characters): scripts\character-select.ps1 sets the answer, then Start Squadala.bat runs
#   Uninstall Squadala.bat  Squadala's Longshot 4 install off this PC (scripts\uninstall.ps1; asks to keep the saves)
#   Choose Game File.bat    another game file (.nup) for the game: Start Squadala.bat -ChooseGame (a list of the .nup files found, or one dragged in)
#   server\                 coop_server.exe and the Visual C++ runtime
#   hookshot\               hookshot_coop.dll (the co-op module), the runtime, PIN, TOOLS.txt, patches\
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
# -OutRoot      where the kit folder goes (default ..\coop-kit beside the main checkout)
# -Port         the default server port written into the kit (27510)
# -Release      the release tag: the kit is named Squadala-<Release>
# -NoZip        skip the zip
# -Longshot4Program  Squadala's Longshot 4 program (v4.1.0 + hookshot/patches-v4; design-longshot4-install I1): into
#               longshot4\Longshot.exe with longshot4\squadala-program.json (made_for = hookshot/PIN-v4's tag, bases = its
#               builder's SHA-256); Start Squadala.bat then installs onto the player's Longshot (scripts\longshot-install.ps1)
# -Builders     squadala-builders.json from CI's squadala-builder workflow for this release (design-longshot4-install I2):
#               put in scripts\ with longshot-delta.ps1 and the kit's zstd.exe (PIN-v4's zstd-windows-x64). None: no
#               builder list (a kit of the v3 build)
param(
    [string]$BuildDir = '',
    [string]$HookshotDll = '',
    [string]$ServerExe = '',
    [string]$OutRoot = '',
    [ValidateRange(1, 65535)][int]$Port = 27510,
    [ValidatePattern('^[A-Za-z0-9._-]*$')][string]$Release = '',
    [switch]$NoZip,
    [string]$Longshot4Program = '',
    [string]$Builders = ''
)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
. (Join-Path $here 'check_paths.ps1')
. (Join-Path $here 'kit_text.ps1')
. (Join-Path $here 'kit_pack.ps1')   # (the puppet pack tool's part: Copy-KitPack, Test-KitPackData)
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
$KitTools = @('README.txt', 'Revert.bat', 'NVIDIA DLSS.bat', 'AMD FSR 4.bat', 'Intel XeSS.bat', 'Uninstall Character Select.bat',
    'Reinstall Character Select.bat', 'Uninstall Squadala.bat', 'Choose Game File.bat', 'check-hosting.cmd')
$KitHomeTop = @('start-server.cmd', 'make-puppet-pack.cmd', 'coop-options.ini')
$KitHomeName = 'Squadala files'
$KitScripts = @('start.ps1', 'start-checks.ps1', 'play.ps1', 'coop-ini.ps1', 'kit-paths.ps1', 'hosting.ps1', 'relay-join.ps1',
    'invite.ps1', 'hookshot-build.ps1', 'apply_patch.py', 'discord_status.py', 'update.ps1', 'start-server.ps1', 'collect-logs.ps1', 'collect-logs.cmd', 'problem-report.ps1', 'problem-report.cmd', 'problem-send.ps1', 'problem-send-url.txt', 'game-core-files.txt',
    'log-mask.ps1', 'windows-checks.ps1', 'console-mode.ps1', 'local-coop.ps1', 'local-coop-start.ps1', 'local-setup.ps1', 'local-pads.ps1', 'character-select.ps1', 'kit-v4-home.ps1',
    'longshot-find.ps1', 'longshot-install.ps1', 'uninstall.ps1', 'puppet-pack.ps1', 'kit-layout.ps1', 'check-hosting.ps1', 'upscalers-v4.ps1')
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
$hsPin = Join-Path $repo 'hookshot\PIN'
if (-not (Test-Path $hsPin)) { throw 'No hookshot\PIN in the repo.' }
$hsPatches = @(Get-ChildItem (Join-Path $repo 'hookshot\patches') -Filter '*.patch' -File | Sort-Object Name)
if (-not $hsPatches) { throw 'hookshot\patches has no .patch.' }
$pin = @{}
Get-Content $hsPin | ForEach-Object { if ($_ -match '^(\w+)=(.*)$') { $pin[$Matches[1]] = $Matches[2].Trim() } }

# The Visual C++ runtime, beside the server and the module (hookshot-build.ps1 puts it beside hookshot.exe too):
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
$enetLicense = Find-KitDepLicense @($BuildDir) 'enet'
if (-not $enetLicense) { throw "ENet's LICENSE not found in the ENet source of $BuildDir ($(Get-KitDepSource $BuildDir 'enet'))." }

# Lay out the kit.
$name = if ($Release) { "Squadala-$Release" } else { 'Squadala-{0:yyyyMMdd-HHmm}' -f (Get-Date) }
$top = Join-Path $OutRoot $name
$kit = Join-Path $top $KitHomeName
if (Test-Path $top) { throw "$top already exists; wait a minute or remove it." }
New-Item -ItemType Directory -Force -Path $kit | Out-Null
Write-Host "Kit: $top"
$src = Join-Path $here 'kit'
foreach ($f in $KitTop) { Copy-Text (Join-Path $src $f) (Join-Path $top $f) }
foreach ($f in $KitTools) { Copy-Text (Join-Path $src "Tools\$f") (Join-Path $top "Tools\$f") }
foreach ($f in $KitHomeTop) { Copy-Text (Join-Path $src $f) (Join-Path $kit $f) }
foreach ($f in $KitScripts) { Copy-Text (Join-Path $src "scripts\$f") (Join-Path $kit "scripts\$f") }
Copy-Text (Join-Path $src 'coop.ini.template') (Join-Path $kit 'scripts\coop.ini.template')
# the game window's icon (hookshot-build.ps1 puts the png beside the exe; the module sets it with the title "Squadala!")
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
    $zzip = Join-Path $OutRoot ".cache\$($zl[2]).zip"
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $zzip) | Out-Null
    if (-not (Test-Path -LiteralPath $zzip) -or (Get-Sha $zzip) -ne $zl[2]) { Invoke-WebRequest -Uri $zl[0] -OutFile $zzip -UseBasicParsing }
    if ((Get-Sha $zzip) -ne $zl[2]) { throw "$($zl[0]): SHA-256 differs from hookshot\PIN-v4" }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $za = [System.IO.Compression.ZipFile]::OpenRead($zzip)
    try { [System.IO.Compression.ZipFileExtensions]::ExtractToFile($za.GetEntry($zl[3]), (Join-Path $kit 'scripts\zstd.exe'), $true) } finally { $za.Dispose() }
    New-Item -ItemType Directory -Force -Path (Join-Path $kit 'licenses') | Out-Null
    Copy-Text (Join-Path $src 'zstd-LICENSE.txt') (Join-Path $kit 'licenses\zstd-BSD.txt')
}
& (Join-Path $here 'make_update_bat.ps1') -Out (Join-Path $top 'Tools\Update.bat')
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
New-Item -ItemType Directory -Force -Path (Join-Path $hsKit 'patches') | Out-Null
Copy-Item -LiteralPath $HookshotDll -Destination $hsKit
foreach ($dir in $srv, $hsKit) { Get-ChildItem $crt.FullName -Filter '*.dll' | Copy-Item -Destination $dir }
Copy-Text $hsPin (Join-Path $hsKit 'PIN')
Copy-Text (Join-Path $src 'hookshot\TOOLS.txt') (Join-Path $hsKit 'TOOLS.txt')
Copy-Text (Join-Path $src 'hookshot\OOTRR.txt') (Join-Path $hsKit 'OOTRR.txt')   # (the randomizer the build fetches)
Copy-Text (Join-Path $src 'hookshot\CHARACTER-SELECT.txt') (Join-Path $hsKit 'CHARACTER-SELECT.txt')   # (Snail's mod the start fetches, asked first)
foreach ($p in $hsPatches) { Copy-Item -LiteralPath $p.FullName -Destination (Join-Path $hsKit "patches\$($p.Name)") }   # (byte for byte)
# Row 342 redo (forms-342-next, P0): a module built with enemy forms in (CMake COOP_ENEMY_FORMS_BUILT=ON, read from the
# CMakeCache of the build that made the DLL) gets hookshot\ENEMY-FORMS.txt, which kit-paths.ps1 Get-KitFormsPackArgs
# turns into the pack's --enemy-forms. A normal build: no file.
$formsCache = $null
for ($d = Split-Path -Parent $HookshotDll; $d -and -not $formsCache; $d = Split-Path -Parent $d) {
    if (Test-Path -LiteralPath (Join-Path $d 'CMakeCache.txt')) { $formsCache = Join-Path $d 'CMakeCache.txt' }
}
if ($formsCache -and (Select-String -LiteralPath $formsCache -Pattern '^COOP_ENEMY_FORMS_BUILT:BOOL=(ON|1|TRUE|YES)$' -Quiet)) {
    [System.IO.File]::WriteAllLines((Join-Path $hsKit 'ENEMY-FORMS.txt'), [string[]]@(
        'This kit''s hookshot_coop.dll has the enemy forms built in (COOP_ENEMY_FORMS_BUILT=ON), so its puppet pack is made with --enemy-forms.',
        'The forms are off at the start: turn them on in the pause menu, Mods > Enemy forms (in co-op the host''s choice counts).'))
    Write-Host "Enemy forms: ON in this module ($formsCache): hookshot\ENEMY-FORMS.txt written."
}

# The puppet pack tool (hookshot-build.ps1 runs it with Hookshot's own Python): its modules, strings and data folders
# (kit_pack.ps1, which tests\kit_pack_test.ps1 checks on its own in CI).
$null = Copy-KitPack $repo $kit $Port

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

$commit = Invoke-Git $repo rev-parse HEAD
[System.IO.File]::WriteAllLines((Join-Path $lic 'SOURCE.txt'), [string[]]@(
    "Source code for this build$(if ($Release) { " ($Release)" })",
    '',
    'The co-op code (the module, the server, the puppet pack tool, these scripts), GPL-3.0:',
    "  https://github.com/daurosk/oot-remake-multiplayer/tree/$commit",
    "  $(if ($Release) { "(tag $Release) " })commit $commit; hookshot\hookshot_coop.dll is its CMake target hookshot_coop.",
    '',
    'Longshot: Team MagicBean''s static recompilation, GPL-3.0. Not in this kit: "Start Squadala.bat" downloads it and builds',
    'it on your PC from your own game:',
    "  $($pin.repo)/src/commit/$($pin.commit)",
    '  with the patches in hookshot\patches (also hookshot/patches in the co-op repo), and the build tools of the',
    '  Longshot release named in hookshot\TOOLS.txt.',
    '',
    'If a link stops working, open an issue on the co-op repo and the source will be sent to you.'))
[System.IO.File]::WriteAllLines((Join-Path $kit 'VERSION.txt'), [string[]]@(
    "kit: $name$(if ($Release) { " (release $Release)" })",
    'kind: hookshot',
    "built: $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss zzz')",
    "co-op repo: $commit ($(Invoke-Git $repo rev-parse --abbrev-ref HEAD))$(if (Invoke-Git $repo status --porcelain --untracked-files=no) { ' with uncommitted changes' })",
    "hookshot pin: $($pin.commit)",
    "hookshot_coop.dll: $((Get-Sha $HookshotDll).Substring(0, 16)) (sha256, first 16)",
    "coop_server.exe: $((Get-Sha $server).Substring(0, 16)) (sha256, first 16)",
    "visual c++ runtime: $($crt.Name)",
    "default port: $Port"))

# Nothing of the game, of an emulator or of anyone's data, and no compiled Python.
$banned = Get-ChildItem $top -Recurse -File | Where-Object {
    $_.Extension -in '.keys', '.nsp', '.nup', '.xci', '.nca', '.nro', '.nso', '.zs', '.pack', '.bfres', '.sarc' }
if ($banned) { throw "The kit holds files that must not ship: $(($banned | Select-Object -First 5 | ForEach-Object FullName) -join ', ')" }
$kitRoot = [System.IO.Path]::GetFullPath($top).TrimEnd('\') + '\'
$emu = @(Get-ChildItem $top -Recurse -Force | ForEach-Object { $_.FullName.Substring($kitRoot.Length) } | Where-Object { $_ -match $EmulatorOnly })
if ($emu) { throw "Emulator files in the Hookshot kit: $($emu -join ', ')" }
Get-ChildItem $top -Recurse -Directory -Force -Filter '__pycache__' | Remove-Item -Recurse -Force
$hits = @(Find-UserPath $top (Get-UserPathNeedles ([Environment]::GetFolderPath('UserProfile'))))
if ($hits) { throw "The build PC's user folder appears in: $(($hits | Select-Object -First 8 | ForEach-Object { $_.File.Substring($kitRoot.Length) }) -join ', ')" }

# MANIFEST.txt (in home): the kit's own files, TOP-relative ("Start Squadala.bat", "Tools\Revert.bat", "Squadala files\scripts\
# start.ps1"), so one list covers the whole kit; a line starting "Squadala files\" tells an updater the layout. Not
# logs\ or coop-options.ini (the player's).
$own = @(Get-ChildItem $top -Recurse -File | ForEach-Object { $_.FullName.Substring($kitRoot.Length) } |
    Where-Object { $_ -notmatch ('^(?i)' + [regex]::Escape("$KitHomeName\") + '(logs\\|coop-options\.ini$)') } | Sort-Object)
[System.IO.File]::WriteAllLines((Join-Path $kit 'MANIFEST.txt'), [string[]](@("# Files of $name, for Update.bat. Do not edit.", "$KitHomeName\MANIFEST.txt") + $own))
# The top holds exactly the five entries of the design (a review of a kit sees it at once).
$topNames = @(Get-ChildItem -LiteralPath $top -Force | ForEach-Object Name | Sort-Object)
$topWant = @(@($KitTop) + 'Tools' + $KitHomeName | Sort-Object)
if (($topNames -join '|') -ne ($topWant -join '|')) { throw "The kit's top is not the clean five: $($topNames -join ', ')" }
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
}
