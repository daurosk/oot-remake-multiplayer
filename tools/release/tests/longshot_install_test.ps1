# Tests for Squadala on the player's Longshot 4 (design-longshot4-install phase I1): the finder
# (tools/release/kit/scripts/longshot-find.ps1) and the install (longshot-install.ps1), on fake Longshot trees:
# a launcher install with and without launcher-instance.json (a moved cache), a portable launcher, a standalone folder
# with its own cache, none, two versions, an unknown version; the profile picked by last_played; nothing written under
# any Longshot folder; and a whole start with a fake Longshot.exe that writes down its arguments and LONGSHOT_CACHE.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\longshot_install_test.ps1
# Exits 1 when a check fails.
$ErrorActionPreference = 'Stop'
$release = Split-Path -Parent $PSScriptRoot
$scripts = Join-Path $release 'kit\scripts'
. (Join-Path $scripts 'coop-ini.ps1')
. (Join-Path $scripts 'kit-paths.ps1')   # (the v4 layout set, as start.ps1 has it)
. (Join-Path $scripts 'longshot-find.ps1')
. (Join-Path $scripts 'longshot-install.ps1')

$failed = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}
$utf8 = New-Object System.Text.UTF8Encoding($false)
function Write-File([string]$Path, [string]$Text) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    [System.IO.File]::WriteAllText($Path, $Text, $utf8)
}
function Read-Text([string]$Path) { if (Test-Path -LiteralPath $Path) { [System.IO.File]::ReadAllText($Path) } else { '<none>' } }
$baseSha = '24645e9f4042b2c970f933a55752fd1adc5db5710a0fe7b1a602d991777f23ac'   # (hookshot/PIN-v4's v4.0.0 base)
# A version folder: Longshot.exe (any bytes), longshot_release.json, optional launcher-instance.json.
function New-Version([string]$Dir, [string]$Tag, [string]$Sha, $Instance = $null) {
    Write-File (Join-Path $Dir 'Longshot.exe') "stock $Tag"
    if ($Tag) {
        Write-File (Join-Path $Dir 'longshot_release.json') ("{`"v`":1,`"version`":`"$Tag`",`"channel`":`"stable`",`"platform`":`"windows-x64`"," +
            "`"full`":{`"name`":`"longshot-builder-$Tag-windows-x64.exe`",`"size`":159682863,`"sha256`":`"$Sha`"},`"program`":`"Longshot.exe`",`"stamps`":{}}")
    }
    if ($Instance) { Write-File (Join-Path $Dir 'launcher-instance.json') ($Instance | ConvertTo-Json) }
}
function New-Profile([string]$Dir, [string]$Game, [string]$LastPlayed, [string[]]$Upscalers = @()) {
    $p = [ordered]@{ v = 1; name = (Split-Path -Leaf $Dir) }
    if ($LastPlayed) { $p.last_played = $LastPlayed }
    if ($Game) { $p.game = $Game }
    if ($Upscalers) { $p.upscalers = $Upscalers }
    $p.language = 'en'
    $p.licenses = @{ nvidia = 'x' }
    Write-File (Join-Path $Dir 'profile.json') (([pscustomobject]$p) | ConvertTo-Json)
    Write-File (Join-Path $Dir 'saves\save\slot_01.bin') "save of $Dir"
    Write-File (Join-Path $Dir 'settings\settings.ini') "res=4k"
    Write-File (Join-Path $Dir 'mods\their-mod\mod.json') '{}'
    Write-File (Join-Path $Dir 'trust.json') '{}'
    Write-File (Join-Path $Dir 'longshot_env.txt') 'HOS_X=1'
}
# Every file under $Dir with its size and write time, and every folder (not its time: NTFS updates a folder's time
# lazily, after writes made long before): the read-only proof.
function Get-TreeState([string]$Dir) {
    if (-not (Test-Path -LiteralPath $Dir)) { return '' }
    return ((Get-ChildItem -LiteralPath $Dir -Recurse -Force | Sort-Object FullName | ForEach-Object {
        if ($_.PSIsContainer) { "$($_.FullName)|d" } else { "$($_.FullName)|$($_.Length)|$($_.LastWriteTimeUtc.Ticks)" } }) -join "`n")
}

$root = Join-Path ([System.IO.Path]::GetTempPath()) ("squadala-l4-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
$had = @{ L = $env:SQUADALA_LOCALAPPDATA; H = $env:SQUADALA_HOME; D = $env:OOT_COOP_DESKTOP; C = $env:LONGSHOT_CACHE; V = $env:OOT_COOP_HS_CACHE }
try {
    # --- 1. Launcher install, no launcher-instance.json: default cache, data\profiles, newest last_played ---
    $lad = Join-Path $root 'lad1'
    $env:SQUADALA_LOCALAPPDATA = $lad
    $v400 = Join-Path $lad 'Longshot\data\versions\4.0.0'
    New-Version $v400 'v4.0.0' $baseSha
    $profs = Join-Path $lad 'Longshot\data\profiles'
    New-Profile (Join-Path $profs 'default') 'D:\games\oot.nup' '2026-11-01T10:00:00.0000000Z' @('dlss')
    New-Profile (Join-Path $profs 'p-0a1b2c3d') 'game.nup' '2026-11-24T21:04:00.0000000Z' @('fsr4')
    New-Profile (Join-Path $profs 'p-never') 'E:\never.nup' ''
    $all = @(Find-LongshotInstalls)
    Check ($all.Count -eq 1 -and $all[0].Tag -eq 'v4.0.0' -and $all[0].Sha256 -eq $baseSha) 'launcher: the one version found, its tag and released SHA-256'
    Check ($all[0].Cache -eq (Join-Path $lad 'Longshot\cache\longshot-builder')) 'launcher, no instance file: %LOCALAPPDATA%\Longshot\cache\longshot-builder'
    Check ($all[0].Profile -eq (Join-Path $profs 'p-0a1b2c3d')) 'several profiles: the newest last_played'
    Check ($all[0].Game -eq (Join-Path (Join-Path $profs 'p-0a1b2c3d') 'game.nup')) 'a relative game path is the profile folder''s'
    Check (Test-LongshotKnown $all[0] @($baseSha)) 'v4.0.0 with PIN-v4''s SHA-256 is a known base'

    # --- 2. Moved cache and data folder (Settings > Game): launcher-instance.json is the truth ---
    $moved = Join-Path $root 'moved'
    New-Profile (Join-Path $moved 'profiles\default') 'F:\oot.nup' '2026-12-01T00:00:00Z'
    New-Version $v400 'v4.0.0' $baseSha ([ordered]@{ format = 1; profiles = (Join-Path $moved 'profiles'); cache = (Join-Path $moved 'cache\longshot-builder'); upscalers = @('xess') })
    $one = @(Find-LongshotInstalls)[0]
    Check ($one.Cache -eq (Join-Path $moved 'cache\longshot-builder')) 'moved cache: launcher-instance.json''s cache as written'
    Check ($one.Profile -eq (Join-Path $moved 'profiles\default') -and $one.Game -eq 'F:\oot.nup') 'moved data: the profiles folder launcher-instance.json names'
    Check (($one.Upscalers -join ',') -eq 'xess') 'the installation''s upscalers read'
    Remove-Item -LiteralPath (Join-Path $v400 'launcher-instance.json')

    # --- 3. Two versions: the known base wins over a newer unknown one; with no known base, the newest ---
    New-Version (Join-Path $lad 'Longshot\data\versions\4.1.0') 'v4.1.0' ('ab' * 32)
    $two = @(Find-LongshotInstalls)
    Check ($two.Count -eq 2) 'two versions found'
    Check ((Select-LongshotBase $two @($baseSha)).Tag -eq 'v4.0.0') 'two versions: the one Squadala is made from (base SHA-256)'
    Check ((Select-LongshotBase $two @('cd' * 32)).Tag -eq 'v4.1.0') 'no known base: the newest (its cache, profile, game still used)'
    Check (-not (Test-LongshotKnown (Select-LongshotBase $two @('cd' * 32)) @('cd' * 32))) 'unknown version: not a base'
    Remove-Item -LiteralPath (Join-Path $lad 'Longshot\data\versions\4.1.0') -Recurse

    # --- 4. Unknown tag / no record (a hand-copied program) ---
    $plain = Join-Path $root 'plain\Longshot'
    New-Version $plain '' ''
    $p = Read-LongshotInstall $plain 'asked' $lad
    Check ($p -and $p.Tag -eq '' -and $p.Sha256 -eq '' -and -not (Test-LongshotKnown $p @($baseSha))) 'no longshot_release.json: found, unknown version'

    # --- 5. Standalone / RecompLauncher folder with its own populated cache\ ---
    $sa = Join-Path $root 'Standalone Longshot'
    New-Version $sa 'v4.0.0' $baseSha
    Write-File (Join-Path $sa 'cache\stores\x.bin') 'x'
    New-Profile (Join-Path $sa 'profile') 'C:\g\oot.nup' ''
    $s = @(Find-LongshotIn $sa 'asked' $lad)
    Check ($s.Count -eq 1 -and $s[0].Cache -eq (Join-Path $sa 'cache')) 'standalone with a populated cache\: that cache'
    Check ($s[0].Profile -eq (Join-Path $sa 'profile')) 'standalone: its portable profile\'
    Remove-Item -LiteralPath (Join-Path $sa 'cache') -Recurse
    Check ((Read-LongshotInstall $sa 'asked' $lad).Cache -eq (Join-Path $lad 'Longshot\cache\longshot-builder')) 'standalone, no cache\: the per-user default'

    # --- 6. Portable launcher (Longshot\data beside the launcher, not at the default place): found from its folder ---
    $port = Join-Path $root 'USB\MyLauncher'
    New-Version (Join-Path $port 'Longshot\data\versions\4.0.0') 'v4.0.0' $baseSha
    New-Profile (Join-Path $port 'Longshot\data\profiles\default') 'G:\oot.nup' ''
    $pp = @(Find-LongshotIn $port 'asked' $lad)
    Check ($pp.Count -eq 1 -and $pp[0].Cache -eq (Join-Path $port 'Longshot\cache\longshot-builder')) 'portable launcher: the sibling Longshot\cache\longshot-builder'
    Check ($pp[0].Profile -eq (Join-Path $port 'Longshot\data\profiles\default')) 'portable launcher: its data\profiles'

    # --- 7. None: nothing found ---
    $env:SQUADALA_LOCALAPPDATA = Join-Path $root 'empty'
    Check (@(Find-LongshotInstalls).Count -eq 0 -and $null -eq (Select-LongshotBase @() @($baseSha))) 'no Longshot: none found, no base'
    Check (@(Find-LongshotInstalls $sa).Count -eq 1) 'install.json''s remembered folder is looked at first'
    $env:SQUADALA_LOCALAPPDATA = $lad

    # --- 8. The profile: made once, no upscalers or licenses copied (design-v4-dlss P2), saves/settings/env copied, not mods/trust ---
    $sqp = Join-Path $root 'sq-profile-test\profile'
    $from = Join-Path $profs 'p-0a1b2c3d'
    Check (New-SquadalaProfile $sqp $from 'D:\oot.nup') 'profile made'
    $j = Get-Content -Raw -LiteralPath (Join-Path $sqp 'profile.json') | ConvertFrom-Json
    Check ($j.v -eq 1 -and $j.name -eq 'Squadala' -and $j.game -eq 'D:\oot.nup' -and -not $j.upscalers -and -not $j.licenses -and $j.language -eq 'en' -and $j.copy_of -eq 'p-0a1b2c3d') 'profile.json {v, name, game, language, copy_of}: not their upscalers or licenses'
    Check ((Read-Text (Join-Path $sqp 'saves\save\slot_01.bin')) -eq "save of $from" -and (Test-Path (Join-Path $sqp 'settings\settings.ini')) -and (Test-Path (Join-Path $sqp 'longshot_env.txt'))) 'saves, settings, longshot_env.txt copied'
    Check (-not (Test-Path (Join-Path $sqp 'mods')) -and -not (Test-Path (Join-Path $sqp 'trust.json'))) 'their mods and trust.json are not copied (Q2)'
    Write-File (Join-Path $sqp 'saves\save\slot_01.bin') 'played in Squadala'
    Check (-not (New-SquadalaProfile $sqp $from 'D:\other.nup') -and (Read-Text (Join-Path $sqp 'saves\save\slot_01.bin')) -eq 'played in Squadala') 'an existing Squadala profile is never copied over again'
    $fresh = Join-Path $root 'sq-profile-test\fresh'
    [void](New-SquadalaProfile $fresh '' 'D:\oot.nup')
    $j = Get-Content -Raw -LiteralPath (Join-Path $fresh 'profile.json') | ConvertFrom-Json
    Check (-not $j.upscalers -and -not $j.copy_of) 'no Longshot profile: no upscalers, no copy_of'

    # --- 9. Program: written beside then moved; the same bytes are not written again ---
    $src = Join-Path $root 'kit-src\Longshot.exe'
    Write-File $src 'our program v1'
    $vd = Join-Path $root 'prog\longshot-4.0.0'
    $sha1 = Install-SquadalaProgram $src $vd
    Check ($sha1 -eq (Get-SquadalaSha256 $src) -and -not (Test-Path (Join-Path $vd 'Longshot.exe.new'))) 'program copied, checked, no .new left'
    $t1 = (Get-Item (Join-Path $vd 'Longshot.exe')).LastWriteTimeUtc
    Start-Sleep -Milliseconds 50
    [void](Install-SquadalaProgram $src $vd)
    Check ((Get-Item (Join-Path $vd 'Longshot.exe')).LastWriteTimeUtc -eq $t1) 'the same program is not written again'
    Write-File $src 'our program v2'
    [void](Install-SquadalaProgram $src $vd)
    Check ((Read-Text (Join-Path $vd 'Longshot.exe')) -eq 'our program v2') 'a new program replaces the old one'

    # --- 10. Arguments quoted as Windows reads them ---
    Check ((Join-SquadalaArgs @('build', '--profile', 'C:\A B\profile', '--game', 'C:\x\a.nup')) -eq 'build --profile "C:\A B\profile" --game C:\x\a.nup') 'a path with a space is one argument'
    Check ((Join-SquadalaArgs @('C:\A B\')) -eq '"C:\A B\\"') 'a trailing backslash before the closing quote is doubled'
    Check ((Join-SquadalaArgs @('')) -eq '""') 'an empty argument stays'

    # --- 11. The kit's program source (I1) ---
    $kit = Join-Path $root 'Squadala Kit'
    Check ($null -eq (Get-SquadalaProgramSource $kit)) 'a kit without longshot4\ starts as before (0.13)'
    # A fake Longshot.exe: writes its arguments and LONGSHOT_CACHE beside itself, one file per command.
    $fakeExe = Join-Path $root 'fake\Longshot.exe'
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $fakeExe) | Out-Null
    Add-Type -OutputType ConsoleApplication -OutputAssembly $fakeExe -TypeDefinition @'
using System;
using System.IO;
using System.Text.RegularExpressions;
public static class FakeLongshot {
    public static int Main(string[] args) {
        string dir = AppDomain.CurrentDomain.BaseDirectory;
        string what = args.Length > 0 ? args[0] : "none";
        File.WriteAllText(Path.Combine(dir, what + ".txt"),
            string.Join("\n", args) + "\nCACHE=" + Environment.GetEnvironmentVariable("LONGSHOT_CACHE") + "\nKIT=" + Environment.GetEnvironmentVariable("OOT_COOP_KIT") + "\n");
        // (every command in order, with its argument count: design-v4-kit-mods P1 checks one argv entry per id)
        File.AppendAllText(Path.Combine(dir, "calls.log"), args.Length + ":" + string.Join("|", args) + "\n");
        string prof = null;
        for (int i = 0; i + 1 < args.Length; i++) if (args[i] == "--profile") prof = args[i + 1];
        if (what == "mod" && Array.IndexOf(args, "remove") >= 0) {
            // (mod --profile P --output json remove ID, design-v4-kit-mods P3: the entry and its folder go, as Longshot's
            // remove; an id with no entry answers not_found as remove_unlisted does for a local/ id)
            string rid = args[args.Length - 1];
            string rpj = Path.Combine(prof, "profile.json");
            string rt = File.ReadAllText(rpj);
            Regex entry = new Regex("\\{\"id\": \"" + Regex.Escape(rid) + "\"[^}]*\\}(, )?");
            if (!entry.IsMatch(rt)) {
                Console.WriteLine("{\"error\": {\"code\": \"not_found\", \"text\": \"" + rid + ": not installed\"}}");
                return 1;
            }
            // (the folder is the entry's "path" when it has one: a mod.toml id is not the folder's name)
            Match rpath = Regex.Match(entry.Match(rt).Value, "\"path\": \"mods/([^\"]*)\"");
            File.WriteAllText(rpj, entry.Replace(rt, "", 1));
            string rdir = Path.Combine(prof, "mods", rpath.Success ? rpath.Groups[1].Value : rid.Substring(rid.IndexOf('/') + 1));
            if (Directory.Exists(rdir)) Directory.Delete(rdir, true);
            Console.WriteLine("{\"ok\": true}");
            return 0;
        }
        if (what == "mod" && Array.IndexOf(args, "installed") >= 0) {
            // (fix-native-tabs-cs: mod --profile P --output json installed: FAKE_INSTALLED is the rows Longshot gives)
            string rows = Environment.GetEnvironmentVariable("FAKE_INSTALLED");
            Console.WriteLine("{\"ok\": true, \"command\": \"installed\", \"result\": {\"mods\": " + (string.IsNullOrEmpty(rows) ? "[]" : rows) + "}, \"notes\": []}");
            return 0;
        }
        if (what == "mod" && Array.IndexOf(args, "allow") >= 0) {
            // (mod --profile P --output json allow ID --yes --sha256 H: FAKE_ALLOW_FAIL's id answers content_changed)
            string aid = args[Array.IndexOf(args, "allow") + 1];
            if (aid == Environment.GetEnvironmentVariable("FAKE_ALLOW_FAIL")) {
                Console.WriteLine("{\"ok\": false, \"error\": {\"code\": \"content_changed\", \"text\": \"" + aid + ": its files are not the ones shown\"}}");
                return 1;
            }
            Console.WriteLine("{\"ok\": true, \"command\": \"allow\", \"result\": {\"accepted\": true}}");
            return 0;
        }
        if (what == "mod") {
            // (mod --profile P --output json enable ID: FAKE_ENABLE_FAIL's id answers needs_trust; any other is switched
            // on in profile.json as Longshot does: an off "copied" entry turns on, a missing one is added on)
            string id = args[args.Length - 1];
            if (id == Environment.GetEnvironmentVariable("FAKE_ENABLE_FAIL")) {
                Console.WriteLine("{\"error\": {\"code\": \"needs_trust\", \"text\": \"" + id + " asks for trust\"}}");
                return 1;
            }
            string pj = Path.Combine(prof, "profile.json");
            string t = File.ReadAllText(pj);
            // (the entry's other keys, such as "path", may stand between its id and its "on")
            Regex off = new Regex("(\"id\": \"" + Regex.Escape(id) + "\"[^}]*?)\"on\": false, \"copied\": true");
            if (off.IsMatch(t)) t = off.Replace(t, "$1\"on\": true", 1);
            else if (!t.Contains("\"id\": \"" + id + "\"")) t = t.Replace("\"mods\": [", "\"mods\": [{\"id\": \"" + id + "\", \"on\": true}" + (t.Contains("\"mods\": []") ? "" : ", "));
            File.WriteAllText(pj, t);
            Console.WriteLine("{\"ok\": true}");
            return 0;
        }
        if (what == "build") {
            // (FAKE_BUILD_MAKES: the pack's folder appears during the build and the build's record enters it off+copied)
            string makes = Environment.GetEnvironmentVariable("FAKE_BUILD_MAKES");
            if (!string.IsNullOrEmpty(makes) && !Directory.Exists(makes)) {
                Directory.CreateDirectory(makes);
                string pj = Path.Combine(prof, "profile.json");
                File.WriteAllText(pj, File.ReadAllText(pj).Replace("\"mods\": []", "\"mods\": [{\"id\": \"local/coop-puppet\", \"on\": false, \"copied\": true}]"));
            }
            // (FAKE_BUILD_TABLE: a size table that appears during the build, as the pack's when its make switches it in then)
            string table = Environment.GetEnvironmentVariable("FAKE_BUILD_TABLE");
            if (!string.IsNullOrEmpty(table)) { Directory.CreateDirectory(Path.GetDirectoryName(table)); File.WriteAllText(table, "t"); }
            string exit = Environment.GetEnvironmentVariable("FAKE_BUILD_EXIT");
            return string.IsNullOrEmpty(exit) ? 0 : int.Parse(exit);
        }
        return 0;
    }
}
'@
    New-Item -ItemType Directory -Force -Path (Join-Path $kit 'longshot4'), (Join-Path $kit 'hookshot'), (Join-Path $kit 'scripts') | Out-Null
    Copy-Item -LiteralPath $fakeExe -Destination (Join-Path $kit 'longshot4\Longshot.exe')
    Write-File (Join-Path $kit 'longshot4\squadala-program.json') "{`"made_for`":`"v4.0.0`",`"bases`":[`"$($baseSha.ToUpperInvariant())`"]}"
    Write-File (Join-Path $kit 'hookshot\hookshot_coop.dll') 'module'
    Write-File (Join-Path $kit 'hookshot\msvcp140.dll') 'runtime'
    Copy-Item -LiteralPath (Join-Path $release 'kit\coop.ini.template') -Destination (Join-Path $kit 'scripts\coop.ini.template')
    Write-File (Join-Path $kit 'coop-options.ini') '# options'
    $source = Get-SquadalaProgramSource $kit
    Check ($source -and $source.MadeFor -eq 'v4.0.0' -and $source.Bases -contains $baseSha) 'kit source: made_for and bases (lower case) read'

    # --- 12. A whole start on the launcher install (section 1 tree): read-only, own folder, built on their cache ---
    $env:OOT_COOP_HS_CACHE = Join-Path $root 'hs-cache'   # (never this PC's own: checked untouched in 15)
    $env:SQUADALA_HOME = Join-Path $root 'home\Squadala'
    $env:OOT_COOP_DESKTOP = Join-Path $root 'desk'
    New-Item -ItemType Directory -Force -Path $env:OOT_COOP_DESKTOP | Out-Null
    $env:LONGSHOT_CACHE = 'before'
    function Read-SquadalaLongshotFolder { $script:askedLongshot++; return '' }
    function Get-SquadalaGameFile([string]$Kit) { $script:askedGame++; return $script:gameAnswer }
    $script:askedLongshot = 0; $script:askedGame = 0
    Write-File (Join-Path $profs 'p-0a1b2c3d\game.nup') 'nup'   # (the player's game file, where their profile names it)
    $before = Get-TreeState (Join-Path $lad 'Longshot')
    $code = Invoke-SquadalaV4Start $kit $source
    $vdir = Join-Path $env:SQUADALA_HOME 'longshot-4.0.0'
    Check ($code -eq 0) 'start: exit 0'
    $after = Get-TreeState (Join-Path $lad 'Longshot')
    Check ($after -eq $before) 'start: nothing under the Longshot folder written'
    if ($after -ne $before) { Compare-Object ($before -split "`n") ($after -split "`n") | ForEach-Object { Write-Host "  $($_.SideIndicator) $($_.InputObject)" } }
    Check ((Get-SquadalaSha256 (Join-Path $vdir 'Longshot.exe')) -eq (Get-SquadalaSha256 $fakeExe)) 'start: our program in <home>\longshot-4.0.0\'
    $sqd = Join-Path $vdir 'squadala'
    Check ((Test-Path (Join-Path $sqd 'hookshot_coop.dll')) -and (Test-Path (Join-Path $sqd 'msvcp140.dll')) -and (Test-Path (Join-Path $sqd 'coop.ini')) -and (Test-Path (Join-Path $sqd 'coop-options.ini'))) 'start: module, its DLLs, coop.ini, coop-options.ini in <version>\squadala\'
    Check ((Read-Text (Join-Path $sqd 'coop-kit.txt')).Trim() -eq $kit) 'start: coop-kit.txt names the kit'
    $b = (Read-Text (Join-Path $vdir 'build.txt')) -split "`n"
    $prof = Join-Path $env:SQUADALA_HOME 'profile'
    $theirGame = Join-Path (Join-Path $profs 'p-0a1b2c3d') 'game.nup'
    Check (($b[0..6] -join '|') -eq "build|--profile|$prof|--game|$theirGame|--output|user") 'start: build --profile <ours> --game <their game file> --output user'
    Check ($b -contains "CACHE=$(Join-Path $lad 'Longshot\cache\longshot-builder')") 'start: LONGSHOT_CACHE = their builder cache'
    Check ($b -contains "KIT=$kit") 'start: OOT_COOP_KIT = the kit'
    $deadline = [DateTime]::UtcNow.AddSeconds(20)
    while (-not (Test-Path (Join-Path $vdir 'play.txt')) -and [DateTime]::UtcNow -lt $deadline) { Start-Sleep -Milliseconds 200 }
    $pl = (Read-Text (Join-Path $vdir 'play.txt')) -split "`n"
    Check (($pl[0..4] -join '|') -eq "play|--profile|$prof|--output|user" -and ($pl -contains "CACHE=$(Join-Path $lad 'Longshot\cache\longshot-builder')")) 'start: play --profile <ours> on their cache'
    Check ($env:LONGSHOT_CACHE -eq 'before') 'start: LONGSHOT_CACHE of this window put back'
    $ij = Get-Content -Raw -LiteralPath (Join-Path $env:SQUADALA_HOME 'install.json') | ConvertFrom-Json
    Check ($ij.longshot_from -eq $v400 -and $ij.longshot_sha256 -eq $baseSha -and $ij.cache -eq (Join-Path $lad 'Longshot\cache\longshot-builder') -and $ij.program_sha256 -eq (Get-SquadalaSha256 $fakeExe) -and $ij.profile_from -eq (Join-Path $profs 'p-0a1b2c3d')) 'start: install.json keeps what was found and made'
    Check ($script:askedLongshot -eq 0 -and $script:askedGame -eq 0) 'start: nothing asked when Longshot is found'
    $lnk = (New-Object -ComObject WScript.Shell).CreateShortcut((Join-Path $env:OOT_COOP_DESKTOP 'Squadala.lnk'))
    Check ($lnk.TargetPath -eq (Join-Path $kit 'Start Squadala.bat')) 'start: the desktop shortcut runs Start Squadala.bat, not Longshot.exe'

    # --- 12b. design-v4-dlss P2: their Longshot builds with DLSS (version.json) -> asked once, a yes on this build ---
    Write-File (Join-Path $v400 'version.json') '{"format":1,"id":"stable","version":"4.0.0","dlss":true}'
    $script:upAsks = 0
    $script:SquadalaLicenseAnswer = { param($n) $script:upAsks++; 'yes' }
    # (each start's fake game is waited out, as in 15: a running one holds the program)
    function Wait-P2Game {
        $exeP2 = Join-Path $vdir 'Longshot.exe'; $until = [DateTime]::UtcNow.AddSeconds(20)
        while (-not (Test-Path (Join-Path $vdir 'play.txt')) -and [DateTime]::UtcNow -lt $until) { Start-Sleep -Milliseconds 200 }
        while (@(Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exeP2 }).Count -and [DateTime]::UtcNow -lt $until) { Start-Sleep -Milliseconds 200 }
        Remove-Item -LiteralPath (Join-Path $vdir 'play.txt') -Force -ErrorAction SilentlyContinue
    }
    Wait-P2Game
    [void](Invoke-SquadalaV4Start $kit $source 6>$null); Wait-P2Game
    $b = (Read-Text (Join-Path $vdir 'build.txt')) -split "`n"
    $ij = Get-Content -Raw -LiteralPath (Join-Path $env:SQUADALA_HOME 'install.json') | ConvertFrom-Json
    Check ($script:upAsks -eq 1 -and ($b[7..10] -join '|') -eq '--upscaler|dlss|--accept-licenses|nvidia' -and $ij.upscalers_asked.dlss) 'p2 start: DLSS asked once; yes -> --upscaler dlss --accept-licenses nvidia on the build; install.json records the ask'
    [void](Invoke-SquadalaV4Start $kit $source 6>$null); Wait-P2Game
    $b = (Read-Text (Join-Path $vdir 'build.txt')) -split "`n"
    Check ($script:upAsks -eq 1 -and $b.Count -gt 7 -and $b[7] -notlike '--upscaler*') 'p2 start: the next start asks nothing, builds with no upscaler arguments'
    $upLog = Join-Path $lad 'Longshot\cache\longshot-builder\work\w9\build.log'
    Write-File $upLog 'warning: dlss is left out of this update: its license is not accepted for these files.'
    $o = (Invoke-SquadalaV4Start $kit $source 6>&1 | Out-String)
    Wait-P2Game
    $ij = Get-Content -Raw -LiteralPath (Join-Path $env:SQUADALA_HOME 'install.json') | ConvertFrom-Json
    Check ($o -match 'NVIDIA DLSS was left out' -and -not $ij.upscalers_asked.dlss -and $o -match 'upscalers: built in') 'p2 start: upscaler_dropped -> the line, the ask cleared (asked again next start), the start-log line'
    Remove-Item -LiteralPath $upLog -Force
    $asksBefore = $script:upAsks
    [void](Invoke-SquadalaV4Start $kit $source -Restart 6>$null); Wait-P2Game
    $b = (Read-Text (Join-Path $vdir 'build.txt')) -split "`n"
    $ij = Get-Content -Raw -LiteralPath (Join-Path $env:SQUADALA_HOME 'install.json') | ConvertFrom-Json
    Check ($script:upAsks -eq $asksBefore -and $b.Count -gt 7 -and $b[7] -notlike '--upscaler*' -and -not $ij.upscalers_asked.dlss) 'p2 start: -Restart (the game menu''s restart) asks no upscaler and records nothing (the next plain start asks)'
    Remove-Item -LiteralPath (Join-Path $lad 'Longshot\cache\longshot-builder\work') -Recurse -Force
    Remove-Item -LiteralPath (Join-Path $v400 'version.json')
    $script:SquadalaLicenseAnswer = $null

    # --- 13. A failed build, a running game (123), too little space ---
    $env:FAKE_BUILD_EXIT = '121'
    Check ((Invoke-SquadalaV4Start $kit $source) -eq 1) 'start: a failed build is said, exit 1'
    $env:FAKE_BUILD_EXIT = '123'
    Check ((Invoke-SquadalaV4Start $kit $source) -eq 1) 'start: the profile held (123): "already running", exit 1'
    $env:FAKE_BUILD_EXIT = ''
    $script:SquadalaFreeBytes = [long]::MaxValue
    $t = (Get-Item (Join-Path $vdir 'Longshot.exe')).LastWriteTimeUtc
    Check ((Invoke-SquadalaV4Start $kit $source) -eq 1) 'start: not enough space: said, exit 1'
    $script:SquadalaFreeBytes = 4GB

    # --- 14. No Longshot at all: asked once, the game file asked, the per-user default cache, not asked again ---
    $env:SQUADALA_LOCALAPPDATA = Join-Path $root 'nolongshot'
    $env:SQUADALA_HOME = Join-Path $root 'home2\Squadala'
    $script:askedLongshot = 0; $script:askedGame = 0
    $script:gameAnswer = Join-Path $root 'my game.nup'
    Write-File $script:gameAnswer 'nup'
    Check ((Invoke-SquadalaV4Start $kit $source) -eq 0) 'no Longshot: start exit 0'
    $vdir2 = Join-Path $env:SQUADALA_HOME 'longshot-4.0.0'
    $b = (Read-Text (Join-Path $vdir2 'build.txt')) -split "`n"
    Check ($b[4] -eq $script:gameAnswer -and ($b -contains "CACHE=$(Join-Path $env:SQUADALA_LOCALAPPDATA 'Longshot\cache\longshot-builder')")) 'no Longshot: the game file asked, the per-user default cache (a later Longshot starts warm)'
    Check ($script:askedLongshot -eq 1 -and $script:askedGame -eq 1) 'no Longshot: "Where is your Longshot?" asked once'
    Check ((Invoke-SquadalaV4Start $kit $source) -eq 0 -and $script:askedLongshot -eq 1 -and $script:askedGame -eq 1) 'no Longshot: the next start asks nothing (install.json, the profile''s game)'

    # --- 14b. The profile's game file gone (moved, or a reinstall after "Uninstall Squadala.bat" kept the profile): said,
    # asked again, the new place stored in the profile, the next start asks nothing ---
    $moved = Join-Path $root 'moved games\my game.nup'
    Write-File $moved 'nup'
    Remove-Item -LiteralPath $script:gameAnswer -Force
    $script:gameAnswer = $moved
    $all = @(Invoke-SquadalaV4Start $kit $source 6>&1)
    $said = ($all | ForEach-Object { "$_" }) -join "`n"
    $b = (Read-Text (Join-Path $vdir2 'build.txt')) -split "`n"
    $pjDead = Join-Path $env:SQUADALA_HOME 'profile\profile.json'
    $j = Get-Content -Raw -LiteralPath $pjDead | ConvertFrom-Json
    Check ("$($all[-1])" -eq '0' -and $script:askedGame -eq 2 -and $said -match 'is not at .* any more' -and $b[4] -eq $moved) "dead game path: said, asked again, built from the new file [$($all[-1]) asked $($script:askedGame) $($b[4])]"
    Check ($j.game -eq $moved -and $j.name -eq 'Squadala' -and $j.v -eq 1 -and -not (Test-Path (Join-Path $env:SQUADALA_HOME 'profile\profile.json.bak'))) 'dead game path: the new place stored in the profile, the rest kept'
    Check ((Invoke-SquadalaV4Start $kit $source) -eq 0 -and $script:askedGame -eq 2) 'dead game path: the next start asks nothing'

    # --- 14c. Set-SquadalaProfileGame: only the top-level "game" value changes ---
    $pg = Join-Path $root 'pg'
    $pgFile = Join-Path $pg 'profile.json'
    Write-File $pgFile ("{`n  `"v`": 1,`n  `"mods`": [ { `"id`": `"local/x`", `"game`": `"keep`" } ],`n  `"game`": `"C:\\old.nup`",`n  `"name`": `"S`"`n}`n")
    Check ((Set-SquadalaProfileGame $pg 'D:\new games\it''s.nup') -eq '') 'set game: written'
    $txt = Read-Text $pgFile
    $j = $txt | ConvertFrom-Json
    Check ($j.game -eq "D:\new games\it's.nup" -and $j.mods[0].game -eq 'keep' -and $txt.StartsWith("{`n  `"v`": 1,`n  `"mods`": [ { `"id`": `"local/x`", `"game`": `"keep`" } ],`n  `"game`": ") -and $txt.EndsWith(",`n  `"name`": `"S`"`n}`n")) 'set game: the top-level value only, every other byte kept'
    Write-File $pgFile '{ "v": 1 }'
    [void](Set-SquadalaProfileGame $pg 'E:\g.nup')
    Check ((Read-Text $pgFile) -eq '{"game": "E:\\g.nup",  "v": 1 }') "set game: put first when the profile had none [$(Read-Text $pgFile)]"
    Write-File $pgFile '{}'
    [void](Set-SquadalaProfileGame $pg 'E:\g.nup')
    Check ((Read-Text $pgFile) -eq '{"game": "E:\\g.nup"}') 'set game: an empty object'
    Write-File $pgFile 'not json'
    Check ((Set-SquadalaProfileGame $pg 'E:\g.nup') -ne '' -and (Read-Text $pgFile) -eq 'not json') 'set game: an unreadable profile is said and left as it is'

    # --- 15. Phase I4: update, keep the old program until built, fast check, repair, 0.13 saves, hs-cache, uninstall ---
    $env:SQUADALA_LOCALAPPDATA = $lad
    $env:SQUADALA_HOME = Join-Path $root 'home3\Squadala'
    $script:shaCalls = 0
    function Get-SquadalaSha256([string]$Path) { if ($Path -like '*Longshot.exe*') { $script:shaCalls++ }; return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }
    Write-File (Join-Path $kit 'VERSION.txt') 'Squadala! v0.14.0'
    # (0.13 kit game with save slots: copied first, once)
    $acct = '5a3c9e1f0b7d24680000000000000001'
    Write-File (Join-Path $kit 'hookshot\game\image.bin') 'image'
    Write-File (Join-Path $kit "hookshot\game\user\save\$acct\slot_00") 'v3 slot 0'
    Write-File (Join-Path $kit "hookshot\game\user\save\$acct\account.sav") 'v3 account'
    Write-File (Join-Path $kit "hookshot\game\user\save\$acct-coop\slot_00") 'guest'
    Write-File (Join-Path $env:OOT_COOP_HS_CACHE 'aaaaaaaaaaaaaaaaaaaa\game\x.bin') ('x' * 2048)
    Check ((Invoke-SquadalaV4Start $kit $source) -eq 0) 'I4: first start from a 0.13 kit: exit 0'
    $p3 = Join-Path $env:SQUADALA_HOME 'profile'
    $v3 = Join-Path $env:SQUADALA_HOME 'longshot-4.0.0'
    Check ((Read-Text (Join-Path $p3 "saves\save\$acct\slot_00")) -eq 'v3 slot 0' -and (Read-Text (Join-Path $p3 "saves\save\$acct\account.sav")) -eq 'v3 account') 'I4: the 0.13 kit game''s slots copied into saves\save\<account>'
    Check (-not (Test-Path (Join-Path $p3 'saves\save\slot_01.bin')) -and -not (Test-Path (Join-Path $p3 "saves\save\$acct-coop"))) 'I4: the 0.13 saves come first: no Longshot profile saves, no guest folder'
    Check ((Test-Path (Join-Path $p3 'settings\settings.ini'))) 'I4: the Longshot settings still copied'
    $ij = Get-Content -Raw (Join-Path $env:SQUADALA_HOME 'install.json') | ConvertFrom-Json
    Check ($ij.kit_version -eq '0.14.0' -and $ij.module_sha256 -and $ij.program_size -gt 0 -and $ij.source_time -gt 0) 'I4: install.json keeps kit version, module, program size/time'
    Write-File (Join-Path $kit "hookshot\game\user\save\$acct\slot_00") 'v3 slot 0 played again'
    $script:shaCalls = 0
    $t0 = (Get-Item (Join-Path $v3 'Longshot.exe')).LastWriteTimeUtc
    Check ((Invoke-SquadalaV4Start $kit $source) -eq 0) 'I4: a start with nothing changed: exit 0'
    Check ($script:shaCalls -eq 0) "I4: fast check: no program hashed when size + time match install.json ($script:shaCalls)"
    Check ((Read-Text (Join-Path $p3 "saves\save\$acct\slot_00")) -eq 'v3 slot 0') 'I4: 0.13 saves copied once only'
    Check ((Read-Text (Join-Path $env:OOT_COOP_HS_CACHE 'aaaaaaaaaaaaaaaaaaaa\game\x.bin')) -eq ('x' * 2048) -and -not ((Get-Content -Raw (Join-Path $env:SQUADALA_HOME 'install.json') | ConvertFrom-Json).PSObject.Properties.Name -contains 'v3_cache_removed')) 'I4: hs-cache (hs.py''s, test lanes) untouched after a good v4 start'
    # (a newer kit, module only: seconds, the program not written)
    $kit2 = Join-Path $root 'Squadala Kit 2'
    Copy-Item -LiteralPath $kit -Destination $kit2 -Recurse
    Write-File (Join-Path $kit2 'VERSION.txt') 'Squadala! v0.14.1'
    Write-File (Join-Path $kit2 'hookshot\hookshot_coop.dll') 'module 2'
    $src2 = Get-SquadalaProgramSource $kit2
    $w = Get-SquadalaUpdateWords $ij (Get-SquadalaKitStamp $kit2) $false
    Check ($w -match 'Updating Squadala \(0\.14\.0 -> 0\.14\.1\): co-op files only, seconds') "I4: module-only update words ($w)"
    Check ((Invoke-SquadalaV4Start $kit2 $src2) -eq 0) 'I4: module-only update: exit 0'
    Check ((Get-Item (Join-Path $v3 'Longshot.exe')).LastWriteTimeUtc -eq $t0 -and -not (Test-Path (Join-Path $v3 'Longshot.exe.previous'))) 'I4: module-only update: the program is not written again'
    Check ((Read-Text (Join-Path $v3 'squadala\hookshot_coop.dll')) -eq 'module 2' -and (Get-Content -Raw (Join-Path $env:SQUADALA_HOME 'install.json') | ConvertFrom-Json).kit_version -eq '0.14.1') 'I4: module-only update: the new module in the module home, install.json says 0.14.1'
    # (a new program: the old one kept until the new game is built)
    $kit3 = Join-Path $root 'Squadala Kit 3'
    Copy-Item -LiteralPath $kit2 -Destination $kit3 -Recurse
    $bytes = [System.IO.File]::ReadAllBytes((Join-Path $kit3 'longshot4\Longshot.exe')) + [byte[]](1, 2, 3)
    [System.IO.File]::WriteAllBytes((Join-Path $kit3 'longshot4\Longshot.exe'), $bytes)
    $src3 = Get-SquadalaProgramSource $kit3
    $oldSha = Get-SquadalaSha256 (Join-Path $v3 'Longshot.exe')
    $env:FAKE_BUILD_EXIT = '121'
    Check ((Invoke-SquadalaV4Start $kit3 $src3) -eq 1) 'I4: program update, build fails: exit 1'
    Check ((Get-SquadalaSha256 (Join-Path $v3 'Longshot.exe.previous')) -eq $oldSha -and (Get-SquadalaSha256 (Join-Path $v3 'Longshot.exe')) -eq (Get-SquadalaSha256 $src3.Exe)) 'I4: program update: the old program kept as Longshot.exe.previous until built'
    # (a second program update before a good build: the .previous, the last program built with, is kept; hashed once each)
    $kit4 = Join-Path $root 'Squadala Kit 4'
    Copy-Item -LiteralPath $kit3 -Destination $kit4 -Recurse
    $b4 = [System.IO.File]::ReadAllBytes((Join-Path $kit4 'longshot4\Longshot.exe')); $b4[$b4.Length - 1] = [byte](($b4[$b4.Length - 1] + 1) % 256)
    [System.IO.File]::WriteAllBytes((Join-Path $kit4 'longshot4\Longshot.exe'), $b4)
    $src4 = Get-SquadalaProgramSource $kit4
    $script:shaCalls = 0
    Check ((Invoke-SquadalaV4Start $kit4 $src4) -eq 1) 'I4: second program update, build fails again: exit 1'
    Check ($script:shaCalls -eq 3) "I4: changed program of the same size: kit, installed and copy hashed once each ($script:shaCalls)"
    Check ((Get-SquadalaSha256 (Join-Path $v3 'Longshot.exe.previous')) -eq $oldSha -and (Get-SquadalaSha256 (Join-Path $v3 'Longshot.exe')) -eq (Get-SquadalaSha256 $src4.Exe)) 'I4: second update before a good build: the first .previous (last built with) kept'
    $env:FAKE_BUILD_EXIT = ''
    Check ((Invoke-SquadalaV4Start $kit3 $src3) -eq 0 -and -not (Test-Path (Join-Path $v3 'Longshot.exe.previous'))) 'I4: program update: built, the old program removed'
    # (repair: the program written again, then verify --profile --repair)
    Remove-Item -LiteralPath (Join-Path $v3 'verify.txt') -ErrorAction SilentlyContinue
    Check ((Invoke-SquadalaV4Start $kit3 $src3 -Repair) -eq 0) 'I4: -Repair: exit 0'
    $vf = (Read-Text (Join-Path $v3 'verify.txt')) -split "`n"
    Check (($vf[0..5] -join '|') -eq "verify|--profile|$p3|--repair|--output|user") 'I4: -Repair runs verify --profile <ours> --repair'
    $until = [DateTime]::UtcNow.AddSeconds(15)
    while ($true) {   # (the fake game the last start played may still hold the program for a moment)
        try { [System.IO.File]::WriteAllText((Join-Path $v3 'Longshot.exe'), 'damaged'); break } catch { if ([DateTime]::UtcNow -gt $until) { throw }; Start-Sleep -Milliseconds 200 }
    }
    $said = @(Invoke-SquadalaV4Start $kit3 $src3 -Repair 6>&1)
    Check (("$($said[-1])" -eq '0') -and (Get-SquadalaSha256 (Join-Path $v3 'Longshot.exe')) -eq (Get-SquadalaSha256 $src3.Exe)) 'I4: -Repair: a damaged program is written again from the kit'
    Check (-not ($said | Where-Object { "$_" -match 'Updating Squadala' }) -and ($said | Where-Object { "$_" -match '^Repair: ' })) 'I4: -Repair of a damaged program (same kit): says Repair, not "Updating Squadala"'
    # (uninstall: keeps the saves when asked, never the Longshot folder)
    . (Join-Path $scripts 'uninstall.ps1') -NoRun
    Write-File (Join-Path $env:SQUADALA_HOME 'profileB\saves\save\b.bin') 'b'
    Write-File (Join-Path $env:SQUADALA_HOME 'profileB\settings\settings.toml') 's'
    $lbefore = Get-TreeState (Join-Path $lad 'Longshot')
    $until = [DateTime]::UtcNow.AddSeconds(15)
    while ((Get-SquadalaRunning $env:SQUADALA_HOME) -and [DateTime]::UtcNow -lt $until) { Start-Sleep -Milliseconds 200 }   # (the fake game ends)
    $say = @(Invoke-SquadalaUninstall $env:SQUADALA_HOME 'keep' $env:OOT_COOP_DESKTOP)
    $left = @(Get-ChildItem -LiteralPath $env:SQUADALA_HOME -Recurse -Directory | ForEach-Object { $_.FullName.Substring($env:SQUADALA_HOME.Length + 1) } | Where-Object { $_ -notlike 'profile*\saves\*' })
    Check ((($left | Sort-Object) -join ',') -eq 'profile,profile\saves,profileB,profileB\saves') "I4: uninstall keep: only the profiles' saves left ($($left -join ','))"
    Check ((Read-Text (Join-Path $p3 "saves\save\$acct\slot_00")) -eq 'v3 slot 0' -and -not (Test-Path (Join-Path $env:SQUADALA_HOME 'install.json'))) 'I4: uninstall keep: the saves are whole, install.json gone'
    Check (-not (Test-Path (Join-Path $env:OOT_COOP_DESKTOP 'Squadala.lnk')) -and (Get-TreeState (Join-Path $lad 'Longshot')) -eq $lbefore) 'I4: uninstall: the shortcut gone, the Longshot folder untouched'
    Check (($say -join ' ') -match 'saves are kept') 'I4: uninstall keep: said where the saves are'
    $script:askedLongshot = 0
    Check ((Invoke-SquadalaV4Start $kit3 $src3) -eq 0 -and (Read-Text (Join-Path $p3 "saves\save\$acct\slot_00")) -eq 'v3 slot 0' -and $script:SquadalaSavesFrom -eq 'kept') 'I4: a reinstall uses the kept saves'
    $until = [DateTime]::UtcNow.AddSeconds(15)
    while ((Get-SquadalaRunning $env:SQUADALA_HOME) -and [DateTime]::UtcNow -lt $until) { Start-Sleep -Milliseconds 200 }
    [void](Invoke-SquadalaUninstall $env:SQUADALA_HOME 'delete' $env:OOT_COOP_DESKTOP)
    Check (-not (Test-Path $env:SQUADALA_HOME)) 'I4: uninstall delete: the Squadala folder is gone'
    Check ((@(Invoke-SquadalaUninstall $env:SQUADALA_HOME 'keep' '') -join ' ') -match 'not installed') 'I4: uninstall with nothing installed says so'

    # --- 16. design-v4-kit-mods P1: the kit's own mods switched on with Longshot's own `mod enable` ---
    $env:SQUADALA_LOCALAPPDATA = $lad
    $env:SQUADALA_HOME = Join-Path $root 'home4\Squadala'
    $p4 = Join-Path $env:SQUADALA_HOME 'profile'
    $v4dir = Join-Path $env:SQUADALA_HOME 'longshot-4.0.0'
    $calls = Join-Path $v4dir 'calls.log'
    $nupJ = $script:gameAnswer -replace '\\', '\\'
    function Set-P1Profile([string]$Mods, [switch]$Folder) {
        Write-File (Join-Path $p4 'profile.json') "{`"v`": 1, `"name`": `"Squadala`", `"game`": `"$nupJ`", `"mods_recorded`": 1, `"mods`": [$Mods]}"
        $d = Join-Path $p4 'mods\coop-puppet'
        Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue
        if ($Folder) { Write-File (Join-Path $d 'coop_puppet.json') '{}' }
        Remove-Item -LiteralPath $calls -Force -ErrorAction SilentlyContinue
    }
    # (the start with its window lines: { Code; Text; Calls (commands in order, play waited for) })
    function Invoke-P1Start {
        $all = @(Invoke-SquadalaV4Start $kit $source 6>&1)
        $deadline = [DateTime]::UtcNow.AddSeconds(20)
        while (-not ((Read-Text $calls) -match '(?m)^\d+:play\|') -and [DateTime]::UtcNow -lt $deadline) { Start-Sleep -Milliseconds 200 }
        return [pscustomobject]@{ Code = "$($all[-1])"; Text = (($all | ForEach-Object { "$_" }) -join "`n"); Calls = @((Read-Text $calls) -split "`n" | Where-Object { $_ } | ForEach-Object { ($_ -split '\|')[0] -replace '^\d+:', '' } | Where-Object { $_ -in 'mod', 'build', 'play' }) }
    }
    $enableLine = "7:mod|--profile|$p4|--output|json|enable|local/coop-puppet"
    # (a) owner3's profile: the pack in place, Longshot's record left it off + copied -> switched on before the build, one build
    Set-P1Profile '{"id": "local/coop-puppet", "path": "mods/coop-puppet", "on": false, "copied": true}' -Folder
    $r = Invoke-P1Start
    Check ($r.Code -eq '0' -and (($r.Calls -join ',') -eq 'mod,build,play')) "p1 copied+off: enable, then one build, then play [$($r.Calls -join ',')]"
    $firstMod = @((Read-Text $calls) -split "`n" | Where-Object { $_ -match '^\d+:mod\|' })[0]
    Check ($firstMod -eq $enableLine) "p1 enable: mod --profile <ours> --output json enable local/coop-puppet [$firstMod]"
    Check ($r.Text -match "co-op pack: switched on \(it was off in Longshot's list\)" -and (Get-SquadalaModEntry $p4 'coop-puppet').On) 'p1 copied+off: said, and on in profile.json'
    # (b) the next start: on already -> no enable, one build
    Remove-Item -LiteralPath $calls -Force
    $r = Invoke-P1Start
    Check ((($r.Calls -join ',') -eq 'build,play') -and -not ($r.Text -match 'switched on')) "p1 on: no enable, one build [$($r.Calls -join ',')]"
    # (c) the player switched it off (no "copied"): left off, said, never enabled
    Set-P1Profile '{"id": "local/coop-puppet", "path": "mods/coop-puppet", "on": false}' -Folder
    $r = Invoke-P1Start
    Check ((($r.Calls -join ',') -eq 'build,play') -and $r.Text -match 'co-op pack: left off' -and -not (Get-SquadalaModEntry $p4 'coop-puppet').On) "p1 player off: left off, said, one build [$($r.Calls -join ',')]"
    # (d) a first start: no pack before the build; it is switched in during it and recorded off -> enable + a second build
    Set-P1Profile ''
    $env:FAKE_BUILD_MAKES = Join-Path $p4 'mods\coop-puppet'
    $r = Invoke-P1Start
    $env:FAKE_BUILD_MAKES = ''
    Check ($r.Code -eq '0' -and (($r.Calls -join ',') -eq 'build,mod,build,play') -and $r.Text -match 'Putting the co-op pack into the game') "p1 switched in: enable after the build, a second build, play [$($r.Calls -join ',')]"
    # (e) needs_trust: one line with the hint, no second try this start, no second build, play still once
    Set-P1Profile '{"id": "local/coop-puppet", "path": "mods/coop-puppet", "on": false, "copied": true}' -Folder
    $env:FAKE_ENABLE_FAIL = 'local/coop-puppet'
    $r = Invoke-P1Start
    $env:FAKE_ENABLE_FAIL = ''
    Check ($r.Code -eq '0' -and (($r.Calls -join ',') -eq 'mod,build,play')) "p1 needs_trust: one try, one build, play [$($r.Calls -join ',')]"
    Check (@([regex]::Matches($r.Text, 'coop-puppet: not switched on \(needs_trust: local/coop-puppet asks for trust\)\. accept it in the Mods tab')).Count -eq 1) 'p1 needs_trust: one line with the hint'
    # (f) a folder name with a space is ONE argument; a failure of one id does not stop the other
    Set-P1Profile ''
    Write-File (Join-Path $p4 'mods\OoT Character Select\romfs\x.txt') 'x'
    Write-File (Join-Path $p4 'mods\coop-puppet\coop_puppet.json') '{}'
    $env:FAKE_ENABLE_FAIL = 'local/coop-puppet'
    $n = Enable-SquadalaMods (Join-Path $v4dir 'Longshot.exe') $p4 'c' @('coop-puppet', 'OoT Character Select', 'not-there') 6>$null
    $env:FAKE_ENABLE_FAIL = ''
    $cl = @((Read-Text $calls) -split "`n" | Where-Object { $_ })
    Check ($n -eq 1 -and $cl.Count -eq 2 -and $cl[1] -eq "7:mod|--profile|$p4|--output|json|enable|local/OoT Character Select") "p1 space id: one argument, the other id still on, an absent folder skipped [$($cl -join ' / ')]"
    Check ((Get-SquadalaModEntry $p4 'OoT Character Select').On -and $null -eq (Get-SquadalaModEntry $p4 'coop-puppet')) 'p1: the failed id is left as it was'
    # (g) fix-native-tabs-cs: the kit's Character Select copy brings an ExeFS patch that waits for the player's yes
    # (Longshot 4.1, a mod without mod.toml too): accepted with Longshot's own hash before the build. A folder without
    # exefs asks nothing (no call); one accepted already is left; a refusal is one line and the start goes on.
    Set-P1Profile ''
    $csKit = Join-Path $p4 'mods\OoT Character Select'
    Remove-Item -LiteralPath $csKit -Recurse -Force -ErrorAction SilentlyContinue
    Write-File (Join-Path $csKit 'romfs\x.txt') 'x'
    $exeP = Join-Path $v4dir 'Longshot.exe'
    $kitF = @('OoT Character Select', 'coop-puppet')
    Check ((Approve-SquadalaKitModCode $exeP $p4 'c' $kitF 6>$null) -eq 0 -and -not (Test-Path -LiteralPath $calls)) 'code (g): no exefs, no call'
    Write-File (Join-Path $csKit 'exefs\E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips') 'ips'
    $asks = '[{"id": "local/coop-puppet", "kind": "manual", "trust": {"accepted": true, "asks": false}, "sha256": null}, {"id": "local/OoT Character Select", "kind": "files", "trust": {"accepted": false, "asks": true}, "sha256": "ab12"}]'
    $env:FAKE_INSTALLED = $asks
    $said = @(Approve-SquadalaKitModCode $exeP $p4 'c' $kitF 6>&1)
    $cl = @((Read-Text $calls) -split "`n" | Where-Object { $_ })
    Check ("$($said[-1])" -eq '1' -and $cl.Count -eq 2 -and $cl[0] -eq "6:mod|--profile|$p4|--output|json|installed" -and $cl[1] -eq "10:mod|--profile|$p4|--output|json|allow|local/OoT Character Select|--yes|--sha256|ab12") "code (g): installed, then allow with Longshot's hash [$($cl -join ' / ')]"
    Check ((($said | ForEach-Object { "$_" }) -join "`n") -match 'OoT Character Select: its code patch accepted') 'code (g): said'
    Remove-Item -LiteralPath $calls -Force
    $env:FAKE_INSTALLED = $asks.Replace('"accepted": false, "asks": true', '"accepted": true, "asks": false')
    $n = Approve-SquadalaKitModCode $exeP $p4 'c' $kitF 6>$null
    Check ($n -eq 0 -and @((Read-Text $calls) -split "`n" | Where-Object { $_ }).Count -eq 1) 'code (g): accepted already: no allow'
    Remove-Item -LiteralPath $calls -Force
    $env:FAKE_INSTALLED = $asks
    $env:FAKE_ALLOW_FAIL = 'local/OoT Character Select'
    $said = @(Approve-SquadalaKitModCode $exeP $p4 'c' $kitF 6>&1)
    $env:FAKE_ALLOW_FAIL = ''
    Check ("$($said[-1])" -eq '0' -and ((($said | ForEach-Object { "$_" }) -join "`n") -match 'OoT Character Select: its code patch was not accepted \(content_changed: local/OoT Character Select: its files are not the ones shown\)\. Accept it in the Mods tab\.')) 'code (g): refused: one line, the start goes on'
    # (the start: the kit's mods' code accepted after their switch, before the one build; here the pack's own exefs)
    Set-P1Profile '{"id": "local/coop-puppet", "path": "mods/coop-puppet", "on": true}' -Folder
    Write-File (Join-Path $p4 'mods\coop-puppet\exefs\x.ips') 'ips'
    $env:FAKE_INSTALLED = '[{"id": "local/coop-puppet", "kind": "files", "trust": {"accepted": false, "asks": true}, "sha256": "cd34"}]'
    $r = Invoke-P1Start
    $env:FAKE_INSTALLED = ''
    Remove-Item -LiteralPath (Join-Path $p4 'mods\coop-puppet\exefs') -Recurse -Force
    $cl = @((Read-Text $calls) -split "`n" | Where-Object { $_ } | ForEach-Object { ((($_ -replace '^\d+:', '') -split '\|') | Where-Object { $_ -in 'installed', 'allow', 'build', 'play' }) -join '' })
    Check ($r.Code -eq '0' -and (($cl | Where-Object { $_ }) -join ',') -eq 'installed,allow,build,play') "code (g): the start accepts before its build [$($cl -join ',')]"
    Remove-Item -LiteralPath $csKit -Recurse -Force -ErrorAction SilentlyContinue
    # --- 17. design-v4-kit-mods P3: the randomizer on Longshot 4 (OOTRR into <home>\tools\ootrr, seeds in profile\mods) ---
    # (a stand-in ootrr.exe, compiled here: 'shuffle 1 1' ends with 0 as OOTRR's does; zipped as a release with its SHA-256)
    $oSrc = Join-Path $root 'fake-ootrr'
    $fakeOotrr = Join-Path $oSrc 'OOTRR-0.9.0-windows-x64-portable\ootrr.exe'
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $fakeOotrr), (Join-Path $kit 'hookshot\downloads') | Out-Null
    Add-Type -OutputType ConsoleApplication -OutputAssembly $fakeOotrr -TypeDefinition 'public static class FakeOotrr { public static int Main(string[] a) { if (a.Length == 3 && a[0] == "shuffle") { return 0; } if (a.Length >= 5 && a[0] == "build") { string d = System.IO.Path.Combine(a[3], a[4]); System.IO.Directory.CreateDirectory(d); System.IO.File.WriteAllText(System.IO.Path.Combine(d, "coop-seed.txt"), "built"); return 0; } return 2; } }'
    $oZip = Join-Path $kit 'hookshot\downloads\OOTRR-test.zip'
    & "$env:SystemRoot\System32\tar.exe" -a -c -f $oZip -C $oSrc 'OOTRR-0.9.0-windows-x64-portable'
    $oSha = (Get-FileHash -LiteralPath $oZip -Algorithm SHA256).Hash.ToLowerInvariant()
    Write-File (Join-Path $kit 'hookshot\OOTRR.txt') "release=v0.9.0`nurl=https://example.invalid/ootrr`nwindows=OOTRR-test.zip`nwindows_sha256=$oSha`n"
    $sqTools = Join-Path $env:SQUADALA_HOME 'tools'
    # (g) a whole start: OOTRR lands in <home>\tools\ootrr (the module's v4 place), says ok; the start's commands are unchanged
    Set-P1Profile '{"id": "local/coop-puppet", "path": "mods/coop-puppet", "on": true}' -Folder
    $r = Invoke-P1Start
    Check ($r.Code -eq '0' -and (($r.Calls -join ',') -eq 'build,play') -and (Test-Path -LiteralPath (Join-Path $sqTools 'ootrr\ootrr.exe')) -and
           (Read-Text (Join-Path $sqTools 'ootrr-setup.txt')).Trim() -eq 'ok v0.9.0' -and $r.Text -match 'randomizer: OOTRR v0\.9\.0 -> ') "p3 start: OOTRR in <home>\tools\ootrr, ok, one build [$($r.Calls -join ',')]"
    # (h) another OOTRR release than the one there: each seed this PC can make again goes with Longshot's mod remove (entry and
    # folder); one with no entry (not_found) is deleted by hand; a seed put in by hand and the pack stay
    $pm = Join-Path $p4 'mods'
    # (AB is an OOTRR 0.9.1 seed: its mod.toml names it local/randomizer-ab, and so does its entry; NE has no mod.toml)
    Set-P1Profile '{"id": "local/randomizer-ab", "path": "mods/randomizer-AB", "on": true}, {"id": "local/coop-puppet", "path": "mods/coop-puppet", "on": true}' -Folder
    foreach ($s in 'randomizer-AB', 'randomizer-NE') {
        Write-File (Join-Path $pm "$s\coop-seed.txt") 'x'
        Write-File (Join-Path $pm "$s\coop-rando.txt") 'default'
        Write-File (Join-Path $pm "oot-remake-randomizer\$s.ootrr") '{}'
    }
    Write-File (Join-Path $pm 'randomizer-AB\mod.toml') "id = `"local/randomizer-ab`"`nname = `"Randomizer AB`"`n"
    Write-File (Join-Path $pm 'randomizer-hand\coop-seed.txt') 'hand'
    Write-File (Join-Path $sqTools 'ootrr\coop-ootrr.txt') "v0.8.2 $oSha"
    $r = Invoke-P1Start
    $cl = @((Read-Text $calls) -split "`n" | Where-Object { $_ -match '^\d+:mod\|' })
    Check ($r.Code -eq '0' -and (($r.Calls -join ',') -eq 'mod,mod,build,play') -and $cl[0] -ceq "7:mod|--profile|$p4|--output|json|remove|local/randomizer-ab" -and
           $cl[1] -eq "7:mod|--profile|$p4|--output|json|remove|local/randomizer-NE") "p3 new OOTRR: mod remove per seed, then one build [$($cl -join ' / ')]"
    Check (-not (Test-Path -LiteralPath (Join-Path $pm 'randomizer-AB')) -and $null -eq (Get-SquadalaModEntry $p4 'randomizer-AB') -and
           -not (Test-Path -LiteralPath (Join-Path $pm 'randomizer-NE')) -and -not (Test-Path -LiteralPath (Join-Path $pm 'oot-remake-randomizer\randomizer-AB.ootrr')) -and
           (Test-Path -LiteralPath (Join-Path $pm 'randomizer-hand\coop-seed.txt')) -and (Get-SquadalaModEntry $p4 'coop-puppet').On) 'p3 new OOTRR: seeds and their entries gone, the seed files gone, a hand-put seed and the pack stay'
    Check (@([regex]::Matches($r.Text, 'seed randomizer-(AB|NE) removed for OOTRR v0\.9\.0')).Count -eq 2 -and (Read-Text (Join-Path $sqTools 'ootrr\coop-ootrr.txt')).Trim() -eq "v0.9.0 $oSha") 'p3 new OOTRR: said per seed, the new release in place'
    # (i) a remove Longshot refuses: one line with its words (the start goes on)
    Write-File (Join-Path $pm 'randomizer-ZZ\coop-seed.txt') 'x'; Write-File (Join-Path $pm 'randomizer-ZZ\coop-rando.txt') 'default'
    Write-File (Join-Path $pm 'oot-remake-randomizer\randomizer-ZZ.ootrr') '{}'
    $zl = @(Remove-KitRandoSeeds 'unused' 'v1' 'v0' $pm { param([string]$Name) "refused: $Name is busy" })
    Check ($zl.Count -eq 1 -and $zl[0] -match 'randomizer-ZZ could not be removed for OOTRR v1 \(refused: randomizer-ZZ is busy\)') "p3 remove refused: said with Longshot's words [$($zl -join ' | ')]"
    # (i2) the id every kit-side mod call asks with (Get-KitModId, as the module's IdOf): a mod.toml's top-level id when it
    # is one Longshot takes, else local/<folder>; an OOTRR 0.9.1 seed is enabled and found by its mod.toml id
    $idm = Join-Path $root 'modid'
    Write-File (Join-Path $idm 'plain\x.txt') 'x'
    Write-File (Join-Path $idm 'toml-a\mod.toml') "# a seed`r`nname = `"A`"`r`n  id = `"local/randomizer-ab`"  # its id`r`n"
    Write-File (Join-Path $idm 'toml-b\mod.toml') "id = 'local/lit.mod_1'`n"
    Write-File (Join-Path $idm 'toml-c\mod.toml') "id = `"local/Randomizer-AB`"`n"
    Write-File (Join-Path $idm 'toml-d\mod.toml') "name = `"D`"`n[mod]`nid = `"local/inner`"`n"
    Write-File (Join-Path $idm 'toml-e\mod.toml') "id = `"randomizer-ab`"`n"
    Write-File (Join-Path $idm 'toml-f\mod.toml') "id = `"local/a/b`"`n"
    Write-File (Join-Path $idm 'toml-g\mod.toml') "id = `"local/first`"`nid = `"local/second`"`n"
    $ids = @('plain', 'toml-a', 'toml-b', 'toml-c', 'toml-d', 'toml-e', 'toml-f', 'toml-g', 'none') | ForEach-Object { Get-KitModId $idm $_ }
    Check (($ids -join ',') -ceq 'local/plain,local/randomizer-ab,local/lit.mod_1,local/toml-c,local/toml-d,local/toml-e,local/toml-f,local/first,local/none') "mod id: mod.toml's id (basic/literal string, first stands), else local/<folder> (upper case, no '/', two '/', in a table) [$($ids -join ',')]"
    Set-P1Profile '{"id": "local/randomizer-ab", "path": "mods/randomizer-QQ", "on": false, "copied": true}'
    Write-File (Join-Path $pm 'randomizer-QQ\mod.toml') "id = `"local/randomizer-ab`"`n"
    Remove-Item -LiteralPath $calls -Force -ErrorAction SilentlyContinue
    $n = Enable-SquadalaMods (Join-Path $v4dir 'Longshot.exe') $p4 'c' @('randomizer-QQ') 6>$null
    $cl = @((Read-Text $calls) -split "`n" | Where-Object { $_ -match '^\d+:mod\|' })
    Check ($n -eq 1 -and $cl.Count -eq 1 -and $cl[0] -ceq "7:mod|--profile|$p4|--output|json|enable|local/randomizer-ab" -and (Get-SquadalaModEntry $p4 'randomizer-QQ').On) "mod id: enable asks with the seed's mod.toml id and finds its entry on [$($cl -join ' / ')]"
    Set-P1Profile '{"id": "local/randomizer-ab", "on": false}'
    Check ((Test-KitModListOff $pm 'randomizer-QQ') -and $null -ne (Get-SquadalaModEntry $p4 'randomizer-QQ')) 'mod id: an entry with only the mod.toml id (no path) is the seed''s, off'
    # (review CHANGES round 4: Longshot's rule, loader/mod.rs read_state, as the module's TomlRows: only the first entry with
    # the folder's exact id switches it; no such entry: a mod.toml folder is off (:1568), a plain one off once recorded (:1840))
    Set-P1Profile '{"id": "local/randomizer-QQ", "on": false}'
    Check ((Test-KitModListOff $pm 'randomizer-QQ') -and $null -eq (Get-SquadalaModEntry $p4 'randomizer-QQ')) 'mod id: a local/<folder> entry is not a mod.toml seed''s: no entry of its own -> off'
    Set-P1Profile '{"id": "local/randomizer-QQ", "path": "mods/randomizer-QQ", "on": true}'
    Check ((Test-KitModListOff $pm 'randomizer-QQ') -and $null -eq (Get-SquadalaModEntry $p4 'randomizer-QQ')) 'mod id: a stale local/<folder> entry with its path, on, is not the seed''s switch: off, no entry'
    Set-P1Profile '{"id": "local/randomizer-QQ", "path": "mods/randomizer-QQ", "on": false}, {"id": "local/randomizer-ab", "on": true}'
    Check (-not (Test-KitModListOff $pm 'randomizer-QQ') -and (Get-SquadalaModEntry $p4 'randomizer-QQ').On) 'mod id: the seed''s own id switches it on, not a stale entry before it'
    Set-P1Profile '{"id": "local/randomizer-ab", "on": true}, {"id": "local/randomizer-ab", "on": false}'
    Check (-not (Test-KitModListOff $pm 'randomizer-QQ')) 'mod id: an id twice: its first entry stands (mod.rs:1849)'
    Set-P1Profile '{"id": "local/Randomizer-ab", "on": true}'
    Check ((Test-KitModListOff $pm 'randomizer-QQ') -and $null -eq (Get-SquadalaModEntry $p4 'randomizer-QQ')) 'mod id: an id in another case is not the seed''s'
    $pj4 = Join-Path $p4 'profile.json'
    Write-File $pj4 '{"v": 1, "mods": []}'
    Check (Test-KitModListOff $pm 'randomizer-QQ') 'mod id: a mod.toml seed with no entry is off in a list not recorded too (mod.rs:1568)'
    Write-File $pj4 '{"v": 1, "mods": [{"id": 3}]}'
    Check (Test-KitModListOff $pm 'randomizer-QQ') 'mod id: a list that cannot be read leaves a mod.toml seed off'
    Remove-Item -LiteralPath (Join-Path $pm 'randomizer-QQ') -Recurse -Force
    # (a plain folder: its row is local/<folder>, on when the list does not name it until the list is recorded)
    Write-File (Join-Path $pm 'plain-PP\x.txt') 'x'
    Write-File $pj4 '{"v": 1, "mods": []}'
    Check (-not (Test-KitModListOff $pm 'plain-PP')) 'plain folder: no entry in a list not recorded -> on'
    Write-File $pj4 '{"v": 1, "mods": [{"id": 3}]}'
    Check (-not (Test-KitModListOff $pm 'plain-PP')) 'plain folder: a list that cannot be read -> on'
    Set-P1Profile ''
    Check (Test-KitModListOff $pm 'plain-PP') 'plain folder: no entry in a recorded list -> off (mod.rs:1840)'
    Write-File $pj4 '{"v": 1, "mods_recorded": false, "mods": []}'
    Check (Test-KitModListOff $pm 'plain-PP') 'plain folder: "mods_recorded" present (any value) is recorded'
    Write-File $pj4 '{"v": 1, "mods": [{"id": "local/plain-pp", "path": "mods/plain-PP", "on": false}, {"id": "local/other", "path": "mods/plain-PP", "on": false}]}'
    Check (-not (Test-KitModListOff $pm 'plain-PP') -and $null -eq (Get-SquadalaModEntry $p4 'plain-PP')) 'plain folder: entries under another id (another case, or only its path) are not its switch'
    Write-File $pj4 '{"v": 1, "mods_recorded": true, "mods": [{"id": "local/plain-PP", "on": true}]}'
    Check (-not (Test-KitModListOff $pm 'plain-PP') -and (Get-SquadalaModEntry $p4 'plain-PP').On) 'plain folder: its own local/<folder> entry switches it (no path needed)'
    Remove-Item -LiteralPath (Join-Path $pm 'plain-PP') -Recurse -Force
    # (j) review CHANGES 1: the seeds are compared with the size tables once the pack is in (its make switches it in after the
    # build began: FAKE_BUILD_TABLE puts its table in during the build) -> built again in this same start, before play
    Set-P1Profile '{"id": "local/randomizer-OR", "path": "mods/randomizer-OR", "on": true}, {"id": "local/coop-puppet", "path": "mods/coop-puppet", "on": true}' -Folder
    Remove-Item -LiteralPath (Join-Path $pm 'randomizer-ZZ') -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath (Join-Path $pm 'oot-remake-randomizer\randomizer-ZZ.ootrr') -Force -ErrorAction SilentlyContinue
    Write-File (Join-Path $pm 'randomizer-OR\coop-seed.txt') 'x'; Write-File (Join-Path $pm 'randomizer-OR\coop-rando.txt') 'default'
    Write-File (Join-Path $pm 'oot-remake-randomizer\randomizer-OR.ootrr') '{}'
    (Get-Item -LiteralPath (Join-Path $pm 'randomizer-OR\coop-seed.txt')).LastWriteTimeUtc = [DateTime]::UtcNow.AddDays(-1)
    Check (@(Get-KitStaleRandoSeeds 'unused' $pm).Count -eq 0) 'p3 seed order: the seed is not stale before the build (no other size table yet)'
    $env:FAKE_BUILD_TABLE = Join-Path $pm 'coop-puppet\romfs\System\Resource\ResourceSizeTable.Product.rsizetable.zs'
    $r = Invoke-P1Start
    $env:FAKE_BUILD_TABLE = ''
    Check ($r.Code -eq '0' -and (($r.Calls -join ',') -eq 'build,play') -and $r.Text -match 'randomizer: seed randomizer-OR built again for the new puppet pack' -and
           (Test-Path -LiteralPath (Join-Path $pm 'randomizer-OR\coop-seed-tables.txt')) -and @(Get-KitStaleRandoSeeds 'unused' $pm).Count -eq 0) "p3 seed order: a pack table that came in during the build -> the seed built again this start, not stale after [$($r.Calls -join ',')] [$(($r.Text -split "`n" | Where-Object { $_ -match 'randomizer-OR' }) -join ' | ')]"
    Remove-Item -LiteralPath (Join-Path $kit 'hookshot\OOTRR.txt') -Force
    # --- 17. fix-win-delta-wire: a kit with the release's list only (make_kit_hookshot -Builders): the delta wired in ---
    $bkit = Join-Path $root 'Builders Kit'
    New-Item -ItemType Directory -Force -Path (Join-Path $bkit 'hookshot'), (Join-Path $bkit 'scripts') | Out-Null
    Write-File (Join-Path $bkit 'hookshot\hookshot_coop.dll') 'module'
    Copy-Item -LiteralPath (Join-Path $release 'kit\coop.ini.template') -Destination (Join-Path $bkit 'scripts\coop.ini.template')
    Write-File (Join-Path $bkit 'scripts\zstd.exe') 'not run: Install-SquadalaBuilder is wrapped below'
    $served = Join-Path $root 'served'
    New-Item -ItemType Directory -Force -Path $served | Out-Null
    Copy-Item -LiteralPath $fakeExe -Destination (Join-Path $served 'squadala-builder-windows-x64.exe')
    $fullSha = (Get-FileHash -LiteralPath $fakeExe -Algorithm SHA256).Hash.ToLowerInvariant()
    $fullSize = (Get-Item -LiteralPath $fakeExe).Length
    Write-File (Join-Path $bkit 'scripts\squadala-builders.json') (@"
{"v": 1, "version": "0.14.0-test", "url": "https://example.invalid/release/", "longshot": {"tag": "v4.0.0", "commit": "b518d140c"},
 "decode": ["-d", "--long=31"], "platforms": {"windows-x64": {"program": "Longshot.exe",
 "full": {"name": "squadala-builder-windows-x64.exe", "size": $fullSize, "sha256": "$fullSha"},
 "deltas": {"$baseSha": {"base": "v4.0.0", "name": "squadala-builder-from-v4.0.0.zst", "size": 10, "sha256": "$('e' * 64)"}}}}}
"@)
    $bsrc = Get-SquadalaProgramSource $bkit
    Check ($bsrc -and $bsrc.Manifest -and -not $bsrc.Exe -and $bsrc.MadeFor -eq 'v4.0.0' -and $bsrc.Bases -contains $baseSha) 'list only: a Longshot 4 kit (made_for = the list''s tag, bases = its deltas''), not the 0.13 start'
    # (the downloader: the served folder, or offline; Install-SquadalaBuilder wrapped to see what it is given, then run
    # without the base: the delta itself is longshot_delta_test.ps1's, with a real zstd)
    $realDownload = ${function:Get-KitDownload}
    $script:downloads = 0; $script:offline = $false; $script:builderArgs = $null
    function Get-KitDownload([string[]]$Urls, [string]$To, [string]$Sha256) {
        $script:downloads++
        if ($script:offline) { return 'no network (test)' }
        $from = Join-Path $served ($Urls[0].Substring($Urls[0].LastIndexOf('/') + 1))
        if (-not (Test-Path -LiteralPath $from)) { return "404 $($Urls[0])" }
        Copy-Item -LiteralPath $from -Destination $To -Force
        return ''
    }
    $realBuilder = ${function:Install-SquadalaBuilder}
    function Install-SquadalaBuilder {
        param($Manifest, [string]$OutDir, [string]$Zstd, [string]$Base = '', [string]$BaseSha256 = '', [string]$Platform = 'windows-x64', [scriptblock]$Download = $null, [scriptblock]$Say = $null)
        $script:builderArgs = @{ Base = $Base; BaseSha256 = $BaseSha256; Zstd = $Zstd; OutDir = $OutDir }
        & $realBuilder -Manifest $Manifest -OutDir $OutDir -Zstd $Zstd -Platform $Platform -Say $Say
    }
    $env:SQUADALA_LOCALAPPDATA = $lad
    $env:SQUADALA_HOME = Join-Path $root 'home5\Squadala'
    $v5 = Join-Path $env:SQUADALA_HOME 'longshot-4.0.0'
    $all = @(Invoke-SquadalaV4Start $bkit $bsrc 6>&1)
    $text = ($all | ForEach-Object { "$_" }) -join "`n"
    Check ("$($all[-1])" -eq '0') "list only: start exit 0 [$($all[-1])]"
    Check ($script:builderArgs -and $script:builderArgs.Base -eq (Join-Path $v400 'Longshot.exe') -and $script:builderArgs.BaseSha256 -eq $baseSha -and $script:builderArgs.Zstd -eq (Join-Path $bkit 'scripts\zstd.exe') -and $script:builderArgs.OutDir -eq $v5) 'list only: the delta is asked from the player''s own Longshot.exe and its released SHA-256, with the kit''s zstd'
    $inst5 = Join-Path $v5 'Longshot.exe'
    Check ((Test-Path $inst5) -and (Get-FileHash -LiteralPath $inst5 -Algorithm SHA256).Hash.ToLowerInvariant() -ne $fullSha -and $null -ne (Get-SquadalaReleasedBytes $inst5 $fullSha)) 'list only: the downloaded program installed windowed, the released file once turned back'
    $ij5 = Read-SquadalaInstallJson $env:SQUADALA_HOME
    Check ($ij5.program_sha256 -eq $fullSha -and $ij5.base -eq 'release' -and $ij5.program_via -eq 'full' -and $ij5.windowed -and $ij5.made_for -eq 'v4.0.0' -and $ij5.source_size -eq (Get-Item (Join-Path $bkit 'scripts\squadala-builders.json')).Length) 'list only: install.json keeps the released SHA-256, base release, windowed, the list as the fast check''s source'
    Check ((Read-Text (Join-Path $v5 'build.txt')) -match '(?m)^build$' -and $text -match 'Downloading the Squadala builder') 'list only: the downloaded program builds the game; the download is said'
    $n = $script:downloads; $script:builderArgs = $null
    Check ((Invoke-SquadalaV4Start $bkit $bsrc) -eq 0 -and $script:downloads -eq $n -and -not $script:builderArgs) 'list only: the next start downloads and reads nothing (fast check)'
    # (-Repair: a damaged program is fetched again; the one a game was built with is kept beside until the build)
    $until = [DateTime]::UtcNow.AddSeconds(20)
    while ((Get-SquadalaRunning $env:SQUADALA_HOME) -and [DateTime]::UtcNow -lt $until) { Start-Sleep -Milliseconds 200 }
    Write-File $inst5 'damaged'
    Check ((Invoke-SquadalaV4Start $bkit $bsrc -Repair) -eq 0 -and $script:downloads -gt $n -and $null -ne (Get-SquadalaReleasedBytes $inst5 $fullSha)) 'list only: -Repair fetches a damaged program again'
    Check (-not (Test-Path (Join-Path $v5 'Longshot.exe.previous'))) 'list only: after a good build no .previous is left'
    # (offline, nothing carried: one plain line, exit 1, no program written)
    $env:SQUADALA_HOME = Join-Path $root 'home6\Squadala'
    $script:offline = $true
    $all = @(Invoke-SquadalaV4Start $bkit $bsrc 6>&1)
    $text = ($all | ForEach-Object { "$_" }) -join "`n"
    Check ("$($all[-1])" -eq '1' -and $text -match 'needs the internet once' -and $text -match 'Your Longshot is not changed' -and -not (Test-Path (Join-Path $env:SQUADALA_HOME 'longshot-4.0.0\Longshot.exe'))) 'offline, nothing carried: said plainly, exit 1, nothing installed'
    # (offline, the kit also carries a program: that one is used)
    New-Item -ItemType Directory -Force -Path (Join-Path $bkit 'longshot4') | Out-Null
    Copy-Item -LiteralPath $fakeExe -Destination (Join-Path $bkit 'longshot4\Longshot.exe')
    Write-File (Join-Path $bkit 'longshot4\squadala-program.json') "{`"made_for`":`"v4.0.0`",`"bases`":[`"$baseSha`"]}"
    $csrc = Get-SquadalaProgramSource $bkit
    Check ($csrc.Manifest -and $csrc.Exe -eq (Join-Path $bkit 'longshot4\Longshot.exe')) 'list + carried: the list first, the carried program as fallback'
    $env:SQUADALA_HOME = Join-Path $root 'home7\Squadala'
    $all = @(Invoke-SquadalaV4Start $bkit $csrc 6>&1)
    $text = ($all | ForEach-Object { "$_" }) -join "`n"
    $ij7 = Read-SquadalaInstallJson $env:SQUADALA_HOME
    Check ("$($all[-1])" -eq '0' -and (Get-FileHash -LiteralPath (Join-Path $env:SQUADALA_HOME 'longshot-4.0.0\Longshot.exe') -Algorithm SHA256).Hash.ToLowerInvariant() -eq $fullSha -and $ij7.program_sha256 -eq $fullSha -and $ij7.base -eq 'kit' -and $text -match 'uses the program this kit brings') 'offline + carried: the kit''s program, said, base kit'
    $script:offline = $false
    Remove-Item function:Install-SquadalaBuilder, function:Get-KitDownload
    Set-Item function:Install-SquadalaBuilder $realBuilder; Set-Item function:Get-KitDownload $realDownload
} finally {
    $env:OOT_COOP_HS_CACHE = $had.V
    $env:SQUADALA_LOCALAPPDATA = $had.L; $env:SQUADALA_HOME = $had.H; $env:OOT_COOP_DESKTOP = $had.D; $env:LONGSHOT_CACHE = $had.C
    $env:FAKE_BUILD_EXIT = ''; $env:FAKE_BUILD_MAKES = ''; $env:FAKE_ENABLE_FAIL = ''; $env:FAKE_BUILD_TABLE = ''; $env:FAKE_INSTALLED = ''; $env:FAKE_ALLOW_FAIL = ''
    Start-Sleep -Milliseconds 300
    # (the fake Longshot.exe kept for P4's one-copy step below, in its folder, removed with it)
    $fakeP4Dir = Join-Path ([System.IO.Path]::GetFullPath($env:TEMP)) "oot-p4-cs-$PID\fake"
    New-Item -ItemType Directory -Force -Path $fakeP4Dir | Out-Null
    Copy-Item -LiteralPath $fakeExe -Destination (Join-Path $fakeP4Dir 'Longshot.exe') -Force
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}
# --- I6: the puppet pack beside the build (puppet-pack.ps1, design-longshot4-install phase I6; design-fix-526) ---------
# (TEMP's long form: on a GitHub runner TEMP is 8.3 (C:\Users\RUNNER~1\...) while Get-ChildItem names folders long, so a
# folder the kit finds would not equal one joined here; GetFullPath expands the 8.3 parts of a folder that exists)
$packRoot = Join-Path ([System.IO.Path]::GetFullPath($env:TEMP)) "oot-i6-pack-$PID"
try {
    # The pack's line every 10 s says about how long is left.
    Check ((Get-SquadalaPackLine 65 0 0 22) -eq '  Puppet pack... 1:05 so far, about 21 min left') "i6 line: before any tool line, the estimate less the time so far [$(Get-SquadalaPackLine 65 0 0 22)]"
    Check ((Get-SquadalaPackLine 300 14 70 22) -match '5:00 so far, about 13 min left$') 'i6 line: the tool''s last "about 14 min left" less the minute since'
    Check ((Get-SquadalaPackLine 1500 0 0 22) -match 'longer than expected, still working$') 'i6 line: past the estimate it never says a negative time'
    Check ((Get-SquadalaPackEstimate $true $false) -eq 22 -and (Get-SquadalaPackEstimate $true $true) -eq 4 -and (Get-SquadalaPackEstimate $false $false) -eq 4) 'i6 estimate: 20+ min only for Character Select voices not yet kept'
    # Only whole lines are read while the tool writes; the rest at its end.
    New-Item -ItemType Directory -Force -Path $packRoot | Out-Null
    $lf = Join-Path $packRoot 'lines.txt'
    [System.IO.File]::WriteAllText($lf, ('one{0}{1}two{1}thr' -f [char]13, [char]10))
    $r1 = Read-SquadalaNewLines $lf 0
    $r2 = Read-SquadalaNewLines $lf $r1.Pos -All
    Check ((@($r1.Lines) -join '|') -eq 'one|two' -and (@($r2.Lines) -join '|') -eq 'thr') "i6 lines: whole lines while running, the last part at the end [$(@($r1.Lines) -join '|') / $(@($r2.Lines) -join '|')]"
    # The v4 profile's mods list switches the Character Select mod the pack looks at (kit-paths.ps1, as build.py).
    $prof = Join-Path $packRoot 'home\profile'
    $cs = Join-Path $prof 'mods\OoT CS'
    Write-File (Join-Path $cs 'characters.json') '{"format": 1, "mod": "OoT Character Select", "characters": []}'
    Write-File (Join-Path $prof 'profile.json') '{"v": 1, "name": "Squadala", "mods": [{"id": "local/OoT CS", "path": "mods/OoT CS", "on": false}]}'
    $man = Join-Path $prof 'mods\_coop-puppet.new\coop_puppet.json'
    Check ((Test-KitModListOff (Join-Path $prof 'mods') 'OoT CS') -and -not (Get-KitCharacterSelectSeen $man -Folder)) 'i6 v4 profile: Character Select switched off in profile.json -> not seen'
    Write-File (Join-Path $prof 'profile.json') '{"v": 1, "name": "Squadala", "mods": [{"id": "local/OoT CS", "path": "mods/OoT CS", "on": true}]}'
    Check (-not (Test-KitModListOff (Join-Path $prof 'mods') 'OoT CS') -and (Get-KitCharacterSelectSeen $man -Folder) -eq $cs) 'i6 v4 profile: switched on -> seen beside the pack''s make folder'
    Remove-Item -LiteralPath $cs -Recurse -Force

    # A make with a fake pack tool (needs a Python on this PC; the kit's own is Longshot's, puppet-pack.ps1 Get-SquadalaPackPython).
    $py = Get-Command python.exe -ErrorAction SilentlyContinue
    if ($py) { $ErrorActionPreference = 'Continue'; $one = "$(& $py.Source -c 'print(1)' 2>$null)"; $ErrorActionPreference = 'Stop'; if ($one.Trim() -ne '1') { $py = $null } }   # (not the Store's python.exe stub)
    if (-not $py) { Write-Host 'skip i6 make: no python.exe on this PC' } else {
        $script:SquadalaPackPython = $py.Source
        $pkit = Join-Path $packRoot 'kit'
        $sqh = Join-Path $packRoot 'home'
        # (the fake tool: one line, then FAKE_PACK_SLEEP s of silence; it keeps a partial count in the voice cache and
        # carries on from it, as voices.py with voice_cache.Partial does; writes the pack only at the end)
        Write-File (Join-Path $pkit 'tools\puppet_pack\build.py') @'
import json, os, sys, time
a = sys.argv
mod = a[a.index("--mod-dir") + 1]; vc = a[a.index("--voice-cache") + 1]
part = os.path.join(vc, ".partial-test", "done.txt")
os.makedirs(os.path.dirname(part), exist_ok=True)
done = int(open(part).read()) if os.path.isfile(part) else 0
if done:
    print(f"voices: {done} of 3 kept from the start that was stopped")
print(f"voices: {done} of 3 done (0 min, about 9 min left)")
open(part, "w").write(str(done + 1))
time.sleep(int(os.environ.get("FAKE_PACK_SLEEP", "0")))
os.makedirs(mod, exist_ok=True)
json.dump({"made": done + 1}, open(os.path.join(mod, "coop_puppet.json"), "w"))
sys.exit(int(os.environ.get("FAKE_PACK_EXIT", "0")))
'@
        $game = Join-Path $packRoot 'game.nup'
        Write-File $game 'nup'
        $pp = Get-SquadalaPackPaths $sqh $prof
        Write-File (Join-Path $pp.Mod 'coop_puppet.json') '{"old": 1}'
        # 1. Two makers, one Squadala home (CHANGES 1: another kit's start, make-puppet-pack): the first window's make runs
        # in its own PowerShell (the pack lock is a mutex: one per window, as in play); the second maker says so and goes on
        # without it, never stopping the first. Then the first window is closed mid-way: the old pack stays in play; the
        # next start gets the lock (abandoned), stops the leftover Python and carries on (not restarts).
        $env:FAKE_PACK_SLEEP = '60'
        $first = Join-Path $packRoot 'first-window.ps1'
        Write-File $first @'
param([string]$Scripts, [string]$Kit, [string]$Sq, [string]$Prof, [string]$Game, [string]$Py)
$ErrorActionPreference = 'Stop'
foreach ($f in 'coop-ini.ps1', 'kit-paths.ps1', 'longshot-find.ps1', 'longshot-install.ps1') { . (Join-Path $Scripts $f) }
$script:SquadalaPackPython = $Py
$m = Start-SquadalaPackMake $Kit $Sq $Prof $Game -Force
[void](Wait-SquadalaPackMake $m)
'@
        $win = Start-Process powershell.exe -ArgumentList (Join-SquadalaArgs @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $first, $scripts, $pkit, $sqh, $prof, $game, $py.Source)) -WindowStyle Hidden -PassThru
        $until = [DateTime]::UtcNow.AddSeconds(30)
        while (-not (Test-Path -LiteralPath $pp.Note) -and [DateTime]::UtcNow -lt $until) { Start-Sleep -Milliseconds 200 }
        Start-Sleep -Seconds 2
        $firstPy = 0; [void][int]::TryParse("$(Get-Content -LiteralPath $pp.Note -TotalCount 1 -ErrorAction SilentlyContinue)".Trim(), [ref]$firstPy)
        $out = @(& { $script:i6m2 = Start-SquadalaPackMake $pkit $sqh $prof $game -Force } 6>&1 | ForEach-Object { "$_" })
        Check ($firstPy -gt 0 -and $null -eq $script:i6m2 -and ($out -match 'being made in another window') -and -not ($out -match 'stopped last time')) "i6 lock: a second maker on the same Squadala home says the other window and goes on [$($out -join ' / ')]"
        Check ([bool](Get-Process -Id $firstPy -ErrorAction SilentlyContinue) -and (Read-Text $pp.Note) -match "^$firstPy") 'i6 lock: the first window''s make still runs (its Python not stopped), its note untouched'
        $win.Kill(); [void]$win.WaitForExit(5000)
        Check ((Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -eq '{"old": 1}' -and (Test-Path -LiteralPath $pp.Note)) 'i6 stop: the window closed mid-way -> the pack from before still in place, the make''s note left'
        $env:FAKE_PACK_SLEEP = '12'
        $out = @(& { $mm = Start-SquadalaPackMake $pkit $sqh $prof $game -Force; $script:i6ok = Wait-SquadalaPackMake $mm } 6>&1 | ForEach-Object { "$_" })
        Check (($out -match 'stopped last time') -and ($out -match 'voices: 1 of 3 kept from the start that was stopped')) "i6 resume: the next start says the stop and carries on from the kept voices [$($out -join ' / ')]"
        Check ([bool]($out -match '^  Puppet pack\.\.\. 0:1\d so far, about \d+ min left$')) 'i6 progress: 10 s without a tool line -> the pack''s line with the time left'
        Check ($script:i6ok -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -eq '{"made": 2}' -and -not (Test-Path -LiteralPath $pp.New) -and -not (Test-Path -LiteralPath $pp.Note)) 'i6 done: the new pack in place, the make folder and note gone'
        # 2. A failed make: the pack before stays, the half one goes.
        $env:FAKE_PACK_SLEEP = '0'; $env:FAKE_PACK_EXIT = '3'
        $out = @(& { $mm = Start-SquadalaPackMake $pkit $sqh $prof $game -Force; $script:i6ok = Wait-SquadalaPackMake $mm } 6>&1 | ForEach-Object { "$_" })
        Check (-not $script:i6ok -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -eq '{"made": 2}' -and -not (Test-Path -LiteralPath $pp.New) -and ($out -match 'could not be made \(code 3')) "i6 failed make: the pack before stays, the half one gone [$($out -join ' / ')]"
        # 3. Made while a game runs (another window's, it holds the pack's files): the new pack waits whole, the next start
        # puts it in.
        $env:FAKE_PACK_EXIT = '0'
        $realGame = ${function:Test-SquadalaGameRunning}
        function Test-SquadalaGameRunning { return $true }
        $out = @(& { $mm = Start-SquadalaPackMake $pkit $sqh $prof $game -Force; $script:i6ok = Wait-SquadalaPackMake $mm } 6>&1 | ForEach-Object { "$_" })
        ${function:Test-SquadalaGameRunning} = $realGame
        Check ($script:i6ok -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -eq '{"made": 2}' -and (Read-Text (Join-Path $pp.New 'coop_puppet.json')) -eq '{"made": 4}' -and (Read-Text $pp.Note) -match '^ready') "i6 game running: the pack in place untouched, the new one waits whole [$($out -join ' / ')]"
        # Round 2 (re-review 0da3a2dfe CHANGES 1): nothing touches the pack in place while a Squadala game runs, and a ready
        # pack is never discarded. (a) The next start while that game still runs: the ready pack waits, no make over it.
        function Test-SquadalaGameRunning { return $true }
        $out = @(& { $script:i6m3 = Start-SquadalaPackMake $pkit $sqh $prof $game } 6>&1 | ForEach-Object { "$_" })
        ${function:Test-SquadalaGameRunning} = $realGame
        Check ($null -eq $script:i6m3 -and ($out -match 'waits; it goes in at the next start') -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -eq '{"made": 2}' -and (Read-Text (Join-Path $pp.New 'coop_puppet.json')) -eq '{"made": 4}' -and (Read-Text $pp.Note) -match '^ready') "i6 round 2: a start while a game runs -> pack in place and the ready one untouched, note kept, no make [$($out -join ' / ')]"
        # (b) No game, but a file in the pack in place held open: the swap fails whole (renames only), nothing half-deleted,
        # the ready pack kept for the next start.
        $hold = [System.IO.File]::Open((Join-Path $pp.Mod 'coop_puppet.json'), 'Open', 'Read', 'Read')
        try { $line = Stop-SquadalaPackLeftover $pp $pkit } finally { $hold.Dispose() }
        Check ($line -match 'could not be put in place yet' -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -eq '{"made": 2}' -and (Read-Text (Join-Path $pp.New 'coop_puppet.json')) -eq '{"made": 4}' -and (Read-Text $pp.Note) -match '^ready' -and -not (Test-Path -LiteralPath (Join-Path $prof 'mods\_coop-puppet.old'))) "i6 round 2: a held file -> the pack in place whole, the ready one kept [$line]"
        $line = Stop-SquadalaPackLeftover $pp $pkit
        Check ($line -match 'in place now' -and -not (Test-Path -LiteralPath (Join-Path $prof 'mods\_coop-puppet.old')) -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -eq '{"made": 4}' -and -not (Test-Path -LiteralPath $pp.New) -and -not (Test-Path -LiteralPath $pp.Note)) "i6 game running: the next start puts the waiting pack in [$line]"
        # (c) A game running and a pack kept for these characters: no restore (it moves the pack in place), no make for it.
        $realKept = ${function:Get-KitPuppetPackKept}; $realRestore = ${function:Restore-KitPuppetPack}
        $script:i6restored = $false
        function Get-KitPuppetPackKept { return 'kept-for-these' }
        function Restore-KitPuppetPack { $script:i6restored = $true; return 'x' }
        function Test-SquadalaGameRunning { return $true }
        Write-File (Join-Path $pp.Mod 'coop_puppet.json') '{"old": 2}'   # (stale: Test-KitPuppetPackStale)
        try { $out = @(& { $script:i6m4 = Start-SquadalaPackMake $pkit $sqh $prof $game } 6>&1 | ForEach-Object { "$_" }) }
        finally { ${function:Test-SquadalaGameRunning} = $realGame; ${function:Get-KitPuppetPackKept} = $realKept; ${function:Restore-KitPuppetPack} = $realRestore }
        Check ($null -eq $script:i6m4 -and -not $script:i6restored -and ($out -match 'goes back in at the next start') -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -eq '{"old": 2}' -and -not (Test-Path -LiteralPath $pp.New) -and -not (Test-Path -LiteralPath $pp.Note)) "i6 round 2: a game running -> no restore of the kept pack, no make [$($out -join ' / ')]"
        # (d) A make that ends with no game but a held file in the pack in place: the new pack is kept "ready", not lost.
        $hold = [System.IO.File]::Open((Join-Path $pp.Mod 'coop_puppet.json'), 'Open', 'Read', 'Read')
        try { $out = @(& { $mm = Start-SquadalaPackMake $pkit $sqh $prof $game -Force; $script:i6ok = Wait-SquadalaPackMake $mm } 6>&1 | ForEach-Object { "$_" }) } finally { $hold.Dispose() }
        Check (-not $script:i6ok -and ($out -match 'could not be put in place yet.*pack from before') -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -eq '{"old": 2}' -and (Test-Path -LiteralPath (Join-Path $pp.New 'coop_puppet.json')) -and (Read-Text $pp.Note) -match '^ready') "i6 round 2: made, held file -> kept ready for the next start [$($out -join ' / ')]"
        $line = Stop-SquadalaPackLeftover $pp $pkit
        Check ($line -match 'in place now' -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -match '^\{"made"' -and -not (Test-Path -LiteralPath $pp.New)) "i6 round 2: the next start puts it in [$line]"
        # 4. The lock is let go at every end: a maker in another window gets it now.
        $l2 = Start-Process powershell.exe -ArgumentList (Join-SquadalaArgs @('-NoProfile', '-Command', ". '$($scripts.Replace("'", "''"))\kit-paths.ps1'; . '$($scripts.Replace("'", "''"))\puppet-pack.ps1'; if (Enter-SquadalaPackLock '$($sqh.Replace("'", "''"))') { exit 0 } else { exit 5 }")) -WindowStyle Hidden -PassThru -Wait
        Check ($l2.ExitCode -eq 0) "i6 lock: let go after the make, another window gets it (exit $($l2.ExitCode))"
        $script:SquadalaPackPython = ''
    }

    # CHANGES 2: the pack's Python downloaded into a python\ that is there without python.exe (a half delete, an
    # antivirus quarantine) replaces that folder, not lands inside it; a failed unpack leaves no python.new.
    $dkit = Join-Path $packRoot 'dkit'
    $dsq = Join-Path $packRoot 'dhome'
    Write-File (Join-Path $dkit 'hookshot\TOOLS.txt') "release=tools-test`nlock_sha256=$('a' * 64)`n"
    Write-File (Join-Path $dkit 'hookshot\PIN') "repo=https://example.invalid/longshot`n"
    $zsrc = Join-Path $packRoot 'zsrc'
    Write-File (Join-Path $zsrc 'python.exe') 'fake python'
    $goodZip = Join-Path $packRoot 'good.zip'
    Compress-Archive -Path (Join-Path $zsrc 'python.exe') -DestinationPath $goodZip -Force
    $badZip = Join-Path $packRoot 'bad.zip'
    Write-File $badZip 'not a zip'
    $script:i6zip = $goodZip
    $realDl = ${function:Get-KitDownload}
    function Get-KitDownload($Urls, [string]$Out, [string]$Sha, $Mirrors) {
        if ($Out -like '*.lock') { Write-File $Out "tool python 3.12 windows-x64 $('b' * 64) x x - https://example.invalid/python.zip`n" }
        else { Copy-Item -LiteralPath $script:i6zip -Destination $Out -Force }
        return ''
    }
    try {
        $script:SquadalaPackPython = ''
        Write-File (Join-Path $dsq 'python\Lib\left.txt') 'left from a half delete'
        $got = Get-SquadalaPackPython $dkit $dsq 6>$null
        Check ($got -eq (Join-Path $dsq 'python\python.exe') -and (Test-Path -LiteralPath $got) -and -not (Test-Path -LiteralPath (Join-Path $dsq 'python\python.new')) -and -not (Test-Path -LiteralPath (Join-Path $dsq 'python.new')) -and -not (Test-Path -LiteralPath (Join-Path $dsq 'python.old')) -and -not (Test-Path -LiteralPath (Join-Path $dsq 'python\Lib\left.txt'))) "i6 python: a python\ without python.exe is replaced, not entered [$got]"
        Remove-Item -LiteralPath (Join-Path $dsq 'python\python.exe') -Force
        $script:i6zip = $badZip
        $ErrorActionPreference = 'Continue'
        $got = Get-SquadalaPackPython $dkit $dsq 6>$null 2>$null
        $ErrorActionPreference = 'Stop'
        Check ($got -eq '' -and -not (Test-Path -LiteralPath (Join-Path $dsq 'python.new')) -and (Test-Path -LiteralPath (Join-Path $dsq 'python'))) "i6 python: a failed unpack leaves no python.new and the folder there as it was [$got]"
    } finally { ${function:Get-KitDownload} = $realDl }

    # Move-KitFolder never moves into a folder that is there (Move-Item would nest it; the copy fallback's clean-up
    # would remove it).
    $mf = Join-Path $packRoot 'mf'
    Write-File (Join-Path $mf 'from\a.txt') 'from'
    Write-File (Join-Path $mf 'to\b.txt') 'to'
    Check (-not (Move-KitFolder (Join-Path $mf 'from') (Join-Path $mf 'to')) -and -not (Test-Path -LiteralPath (Join-Path $mf 'to\from')) -and (Read-Text (Join-Path $mf 'to\b.txt')) -eq 'to' -and (Test-Path -LiteralPath (Join-Path $mf 'from\a.txt'))) 'i6 Move-KitFolder: a folder there already -> $false, both untouched'
} finally {
    $env:FAKE_PACK_SLEEP = ''; $env:FAKE_PACK_EXIT = ''
    Remove-Item -LiteralPath $packRoot -Recurse -Force -ErrorAction SilentlyContinue
}
# --- 17. design-v4-kit-mods P4: Character Select on Longshot 4 (the 0.13 step on the profile's mods) ---------------------
# A fake kit with Snail's pin (a release zip with his build-from-your-game tool), a fake Python (a small exe: writes its
# arguments down; -c (the .nup reader) makes a RomFS, player.py --mod makes a file) and a fake .nup. Checks: placed in
# <profile>\mods with the kit's stamp, its tool given the pack's Python and the RomFS taken out of the .nup (removed
# after), the kit's folder listed for Enable-SquadalaMods (a hand copy never), the NPC answer kept, the build's undo and
# confirm, Uninstall / Reinstall Character Select on the profile (character-select.ps1 on a v4 kit), the one-copy rule
# reading profile.json, and the .nup reader on a real small .nup (with a Python that has zstandard).
$nl = [string][char]10
$csRoot = Join-Path ([System.IO.Path]::GetFullPath($env:TEMP)) "oot-p4-cs-$PID"
$hadP4 = @{ H = $env:SQUADALA_HOME; O = $env:OOT_COOP_OFFLINE; L = $env:FAKE_PY_LOG; F = $env:FAKE_PY_FAIL }
$realFetch = (Get-Item function:Invoke-KitFetch).ScriptBlock
try {
    Set-Item function:Invoke-KitFetch -Value { throw 'no network in this test' }   # (his LICENSE: optional)
    $env:OOT_COOP_OFFLINE = '0'
    $ck = Join-Path $csRoot 'kit'
    $sqP4 = Join-Path $csRoot 'Squadala'
    $env:SQUADALA_HOME = $sqP4
    $profP4 = Join-Path $sqP4 'profile'
    $modsP4 = Join-Path $profP4 'mods'
    $csDirP4 = Join-Path $modsP4 'OoT Character Select'
    $nupP4 = Join-Path $csRoot 'game\OoT.nup'
    Write-File $nupP4 'NUP fake'
    Write-File (Join-Path $profP4 'profile.json') '{"v": 1, "name": "Squadala", "mods_recorded": 1, "mods": []}'
    Write-File (Join-Path $ck 'tools\puppet_pack\nup.py') '# reader (the fake Python does not run it)'
    $fakePyP4 = Join-Path $csRoot 'py\python.exe'
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $fakePyP4) | Out-Null
    Add-Type -OutputAssembly $fakePyP4 -OutputType ConsoleApplication -Language CSharp -TypeDefinition @'
using System; using System.IO;
public static class FakePy { public static int Main(string[] a) {
    string log = Environment.GetEnvironmentVariable("FAKE_PY_LOG");
    string[] shown = new string[a.Length];
    for (int i = 0; i < a.Length; i++) shown[i] = a[i].Contains("\n") ? "<code>" : a[i];
    if (!string.IsNullOrEmpty(log)) File.AppendAllText(log, string.Join("|", shown) + "\n");
    if (Array.IndexOf(a, "-c") >= 0) {
        if (Environment.GetEnvironmentVariable("FAKE_PY_FAIL") == "1") { Console.Error.WriteLine("nup.NupError: OoT.nup is damaged"); return 1; }
        string o = a[a.Length - 1];
        Directory.CreateDirectory(Path.Combine(o, "Pack"));
        File.WriteAllText(Path.Combine(o, "Pack", "ZsDic.pack.zs"), "dict");
        Console.WriteLine("1 files");
        return 0;
    }
    int m = Array.IndexOf(a, "--mod");
    if (m >= 0) { string d = Path.Combine(a[m + 1], "romfs", "Model"); Directory.CreateDirectory(d); File.WriteAllText(Path.Combine(d, "Made_By_Tool.bin"), "tool"); }
    return 0;
} }
'@
    $script:SquadalaPackPython = $fakePyP4
    $pyLog = Join-Path $csRoot 'py.log'
    $env:FAKE_PY_LOG = $pyLog
    # His release zip: <release>/mods/OoT Character Select/{romfs,exefs} + build-from-your-game/player.py; his code
    # patch as launch_test.ps1 makes it (one record in each customizer region, so the kit's strip accepts it).
    $src = Join-Path $csRoot 'src'
    $top = Join-Path $src 'CS-p4\mods\OoT Character Select'
    Write-File (Join-Path $top 'romfs\Model\Player_Child_C000.Player_Child.bfres.zs') 'model'
    Write-File (Join-Path $top 'romfs\UI\LayoutArchiveCategory.Product.100.byml.zs') 'ui'
    Write-File (Join-Path $src 'CS-p4\build-from-your-game\player.py') '# his tool'
    $ms = New-Object System.IO.MemoryStream
    $put = { param([long]$At, [byte[]]$B)
        $h = [byte[]]@((($At -shr 24) -band 255), (($At -shr 16) -band 255), (($At -shr 8) -band 255), ($At -band 255), (($B.Length -shr 8) -band 255), ($B.Length -band 255))
        $ms.Write($h, 0, 6); $ms.Write($B, 0, $B.Length) }
    $ms.Write([System.Text.Encoding]::ASCII.GetBytes('IPS32'), 0, 5)
    & $put 0x00014910 ([System.Text.Encoding]::ASCII.GetBytes('keep p4'))
    foreach ($g in $KitCharselCustomizer) { & $put ($g[1] - $KitCharselIpsShift) ([byte[]](1, 2, 3, 4)) }
    $ms.Write([System.Text.Encoding]::ASCII.GetBytes('EEOF'), 0, 4)
    New-Item -ItemType Directory -Force -Path (Join-Path $top 'exefs') | Out-Null
    [System.IO.File]::WriteAllBytes((Join-Path $top 'exefs\E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips'), $ms.ToArray())
    $zipP4 = Join-Path $csRoot 'CS-p4.zip'
    & "$env:SystemRoot\System32\tar.exe" -a -c -f $zipP4 -C $src 'CS-p4'
    $zshaP4 = (Get-FileHash -LiteralPath $zipP4 -Algorithm SHA256).Hash.ToLowerInvariant()
    $dlP4 = Join-Path $ck 'hookshot\downloads'
    Write-File (Join-Path $dlP4 'charsel-characters.json') '{"format": 1, "mod": "OoT Character Select", "characters": []}'
    $oshaP4 = (Get-FileHash -LiteralPath (Join-Path $dlP4 'charsel-characters.json') -Algorithm SHA256).Hash.ToLowerInvariant()
    Write-File (Join-Path $ck 'hookshot\CHARACTER-SELECT.txt') ((@('release=p4', 'url=https://example.invalid/cs', 'zip=CS-p4.zip', "zip_sha256=$zshaP4",
        'zip_folder=CS-p4/mods/OoT Character Select', 'tool_folder=CS-p4/build-from-your-game', 'folder=OoT Character Select',
        'overlay_url=https://example.invalid/characters.json', "overlay_sha256=$oshaP4") -join $nl) + $nl)
    $putZip = { Copy-Item -LiteralPath $zipP4 -Destination (Join-Path $dlP4 'CS-p4.zip') -Force }
    $stampP4 = { Read-KitFirstLine (Join-Path $csDirP4 'coop-charsel.txt') }
    $romfsP4 = Join-Path $sqP4 'downloads\charsel-romfs'

    # (a) before: only the pack is the kit's; no kit given lists the pack alone
    Check ((@(Get-SquadalaKitModFolders $sqP4 $profP4 $ck) -join '|') -eq 'coop-puppet' -and (@(Get-SquadalaKitModFolders $sqP4 $profP4) -join '|') -eq 'coop-puppet') 'p4 kit mods: no Character Select folder yet -> the pack alone'
    # (b) the start's step with the answer 'no' kept: the Characters page (ui part) placed in the profile's mods
    Set-KitCharacterSelectChoice $ck 'no'
    & $putZip
    $csOut = @(Invoke-SquadalaCharacterSelect $ck $sqP4 $profP4 $nupP4 6>&1)
    $csRet = "$($csOut[-1])"
    $csText = ($csOut | ForEach-Object { "$_" }) -join ' '
    $pyCalls = @((Read-Text $pyLog) -split $nl | Where-Object { $_.Trim() })
    Check ($csRet -eq $modsP4 -and (& $stampP4) -match '^p4 .* ui ' -and (Test-Path -LiteralPath (Join-Path $csDirP4 'romfs\Model\Made_By_Tool.bin'))) "p4 step: his mod in <profile>\mods with the kit's stamp (ui part), his tool's files in it [$csRet | $(& $stampP4)]"
    Check ($pyCalls.Count -eq 2 -and $pyCalls[0] -eq "-I|-B|-u|-c|<code>|$(Join-Path $ck 'tools\puppet_pack')|$nupP4|$romfsP4" -and
           $pyCalls[1] -match ('^-I\|-B\|-u\|.*player\.py\|--romfs\|' + [regex]::Escape($romfsP4) + '\|--mod\|.*\|--exclude\|')) "p4 tool: the pack's Python, the RomFS taken out of the .nup once, player.py --romfs on it [$($pyCalls -join ' / ')]"
    Check (-not (Test-Path -LiteralPath $romfsP4) -and -not (Test-Path -LiteralPath "$romfsP4.part")) 'p4 tool: the RomFS taken out is removed after the step'
    Check ((Get-KitCharacterSelectChoice $ck) -eq 'no' -and $csText -match 'Character Select p4 by Snail') "p4 answer: 'no' kept, the install said [$csText]"
    Check ((@(Get-SquadalaKitModFolders $sqP4 $profP4 $ck) -join '|') -eq 'coop-puppet|OoT Character Select') 'p4 kit mods: the kit''s copy is listed for Enable-SquadalaMods (switched on before the build)'
    # (c) the build failed: the folder goes back to what the game was built with (none); the answer stays
    Complete-SquadalaCharacterSelect $ck $csRet 1 6>$null
    Check (-not (Test-Path -LiteralPath $csDirP4) -and -not (Test-Path -LiteralPath (Join-Path $modsP4 '_OoT Character Select.none')) -and (Get-KitCharacterSelectChoice $ck) -eq 'no') 'p4 build failed: undone, the answer kept'
    # (d) the next start, built: confirmed (the kept state goes); another start's build (123) touches nothing
    & $putZip
    Remove-Item -LiteralPath $pyLog -Force -ErrorAction SilentlyContinue
    $csRet = "$(@(Invoke-SquadalaCharacterSelect $ck $sqP4 $profP4 $nupP4 6>$null)[-1])"
    Complete-SquadalaCharacterSelect $ck $csRet 123 6>$null
    $kept123 = Test-Path -LiteralPath (Join-Path $modsP4 '_OoT Character Select.none')
    Complete-SquadalaCharacterSelect $ck $csRet 0 6>$null
    Check ($kept123 -and (Test-Path -LiteralPath $csDirP4) -and -not (Test-Path -LiteralPath (Join-Path $modsP4 '_OoT Character Select.none'))) 'p4 built: confirmed; code 123 left the undo state alone'
    # (e) the start after: there already, no tool run, no RomFS taken out
    Remove-Item -LiteralPath $pyLog -Force -ErrorAction SilentlyContinue
    $csText = (@(Invoke-SquadalaCharacterSelect $ck $sqP4 $profP4 $nupP4 6>&1) | ForEach-Object { "$_" }) -join ' '
    Check (-not (Test-Path -LiteralPath $pyLog) -and $csText -match '\(there already\)') "p4 next start: there already, nothing run [$csText]"
    # (f) one copy (P3 x P4, round 6): under Longshot's rule (Test-KitModListOff) the kit's fresh copy, with no entry in a
    # recorded list, reads off; the start's step switches it on (Enable-SquadalaMods, -Exe) before its one-copy check, so
    # that check reads the state the game is built with. A hand copy off is left; on is set aside; the kit's copy switched
    # off by the player (an entry off, not "copied") or not switched on (enable refused) leaves the hand copy as the one.
    $hand = Join-Path $modsP4 'My CS'
    Write-File (Join-Path $hand 'romfs\Sequence\CharacterMenu.module.ainb') 'his page'
    New-Item -ItemType Directory -Force -Path (Join-Path $hand 'exefs') | Out-Null
    $pjP4 = Join-Path $profP4 'profile.json'
    $kitOn = { -not (Test-KitModListOff $modsP4 'OoT Character Select') }
    $stepP4 = { (@(Invoke-SquadalaCharacterSelect $ck $sqP4 $profP4 $nupP4 (Join-Path $csRoot 'fake\Longshot.exe') 'c' @{} 6>&1) | ForEach-Object { "$_" }) -join ' ' }
    $handP4 = { param([string]$On, [string]$Kit = '') Write-File $pjP4 ('{"v": 1, "name": "Squadala", "mods_recorded": 1, "mods": [' + $Kit + '{"id": "local/My CS", "path": "mods/My CS", "on": ' + $On + '}]}') }
    & $handP4 'false'
    Check (-not (& $kitOn)) 'p4 one copy: the kit''s copy with no entry in a recorded list reads off before the step (Longshot''s rule)'
    $offSeen = @(Get-KitCharacterSelectCopies $modsP4 'OoT Character Select' | Where-Object { $_.Dir -eq 'My CS' -and $_.Off }).Count
    $csText = & $stepP4
    Check ($offSeen -eq 1 -and (Test-Path -LiteralPath $hand) -and (& $kitOn) -and $csText -match 'OoT Character Select: switched on' -and $csText -notmatch 'set aside') "p4 one copy: a hand copy off -> left; the kit's copy switched on by the step [$csText]"
    & $handP4 'true' '{"id": "local/OoT Character Select", "path": "mods/OoT Character Select", "on": false}, '
    $csText = & $stepP4
    Check ((Test-Path -LiteralPath $hand) -and -not (& $kitOn) -and $csText -match 'left off' -and $csText -notmatch 'set aside') "p4 one copy: the kit's copy switched off by the player stays off, his hand copy on is left [$csText]"
    & $handP4 'true'
    $env:FAKE_ENABLE_FAIL = 'local/OoT Character Select'
    $csText = & $stepP4
    $env:FAKE_ENABLE_FAIL = ''
    Check ((Test-Path -LiteralPath $hand) -and -not (& $kitOn) -and $csText -match 'needs_trust' -and $csText -notmatch 'set aside') "p4 one copy: the kit's copy not switched on (enable refused) -> the hand copy on is the one, left [$csText]"
    & $handP4 'true'
    $csText = & $stepP4
    Check (-not (Test-Path -LiteralPath $hand) -and (Test-Path -LiteralPath (Join-Path $modsP4 '_My CS')) -and (& $kitOn) -and $csText -match 'set aside as _My CS') "p4 one copy: no entry for the kit's copy in a recorded list -> switched on, the hand copy on -> set aside as _My CS [$csText]"
    Check ((@(Get-SquadalaKitModFolders $sqP4 $profP4 $ck) -join '|') -eq 'coop-puppet|OoT Character Select') 'p4 kit mods: a hand copy is never listed'
    # (g) Uninstall / Reinstall Character Select.bat on a v4 kit: character-select.ps1 acts on Squadala's profile mods
    $vk = Join-Path $csRoot 'kitv4'
    foreach ($f in 'kit-paths.ps1', 'character-select.ps1', 'longshot-find.ps1', 'longshot-install.ps1', 'puppet-pack.ps1', 'coop-ini.ps1') {
        if (Test-Path -LiteralPath (Join-Path $scripts $f)) { Write-File (Join-Path $vk "scripts\$f") ([System.IO.File]::ReadAllText((Join-Path $scripts $f))) }
    }
    Write-File (Join-Path $vk 'hookshot\CHARACTER-SELECT.txt') ([System.IO.File]::ReadAllText((Join-Path $ck 'hookshot\CHARACTER-SELECT.txt')))
    Write-File (Join-Path $vk 'longshot4\Longshot.exe') 'program'
    Write-File (Join-Path $vk 'longshot4\squadala-program.json') '{"made_for": "v4.0.0"}'
    $psx = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe"
    $ErrorActionPreference = 'Continue'
    $un = (& $psx -NoProfile -ExecutionPolicy Bypass -File (Join-Path $vk 'scripts\character-select.ps1') -Do uninstall 2>&1 | ForEach-Object { "$_" }) -join ' '
    $unCode = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    Check ($unCode -eq 0 -and (Get-KitCharacterSelectChoice $vk) -eq 'off') "p4 Uninstall on v4: the answer 'off' (the start takes it out of the profile) [$unCode $un]"
    Write-File (Join-Path $vk 'hookshot\character-select-answer.txt') 'yes'
    $ErrorActionPreference = 'Continue'
    $re = (& $psx -NoProfile -ExecutionPolicy Bypass -File (Join-Path $vk 'scripts\character-select.ps1') -Do reinstall 2>&1 | ForEach-Object { "$_" }) -join ' '
    $reCode = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    Check ($reCode -eq 0 -and -not (Test-Path -LiteralPath $csDirP4) -and (Test-Path -LiteralPath (Join-Path $modsP4 '_OoT Character Select.prev\coop-charsel.txt')) -and (Get-KitCharacterSelectChoice $vk) -eq 'ask') "p4 Reinstall on v4: the profile's copy set aside (kept until built), asked again [$reCode $re]"
    # (h) the step's 'off' on the profile: taken out (kept for the undo), gone once built
    Remove-Item -LiteralPath (Join-Path $modsP4 '_OoT Character Select.prev') -Recurse -Force
    & $putZip
    $csRet = "$(@(Invoke-SquadalaCharacterSelect $ck $sqP4 $profP4 $nupP4 6>$null)[-1])"
    Complete-SquadalaCharacterSelect $ck $csRet 0 6>$null
    Set-KitCharacterSelectChoice $ck 'off'
    $csText = (@(Invoke-SquadalaCharacterSelect $ck $sqP4 $profP4 $nupP4 6>&1) | ForEach-Object { "$_" }) -join ' '
    $offKept = Test-Path -LiteralPath (Join-Path $modsP4 '_OoT Character Select.prev')
    Complete-SquadalaCharacterSelect $ck $csRet 0 6>$null
    Check ($offKept -and -not (Test-Path -LiteralPath $csDirP4) -and -not (Test-Path -LiteralPath (Join-Path $modsP4 '_OoT Character Select.prev')) -and $csText -match 'uninstalled now') "p4 off: taken out of the profile's mods, gone once built [$csText]"
    # (i) the .nup cannot be read: one line naming why, nothing put in, nothing left of the RomFS
    Set-KitCharacterSelectChoice $ck 'no'
    & $putZip
    $env:FAKE_PY_FAIL = '1'
    $csText = (@(Invoke-SquadalaCharacterSelect $ck $sqP4 $profP4 $nupP4 6>&1) | ForEach-Object { "$_" }) -join ' '
    $env:FAKE_PY_FAIL = ''
    Check ($csText -match "Character Select was not installed: the game's files could not be taken out of .*OoT\.nup \(nup\.NupError: OoT\.nup is damaged\)" -and -not (Test-Path -LiteralPath $csDirP4) -and -not (Test-Path -LiteralPath $romfsP4)) "p4 .nup unreadable: said, nothing put in [$csText]"
    # (j) a kit without the pin: no step, nothing returned (Complete then does nothing)
    $noPin = Join-Path $csRoot 'kit-nopin'
    New-Item -ItemType Directory -Force -Path $noPin | Out-Null
    Check ("$(Invoke-SquadalaCharacterSelect $noPin $sqP4 $profP4 $nupP4 6>$null)" -eq '') 'p4: a kit without Character Select -> no step'

    # (k) the .nup reader itself (kit-paths.ps1 KitNupRomfsCode) on a real small .nup: base + update laid over, every
    # folder. Needs a Python with zstandard (TEST_PYTHON, else python on PATH); skipped without one.
    $realPy = if ($env:TEST_PYTHON) { $env:TEST_PYTHON } else { (Get-Command python.exe -ErrorAction SilentlyContinue | Select-Object -First 1).Source }
    $ErrorActionPreference = 'Continue'
    if ($realPy -and "$(& $realPy -c 'import zstandard; print(1)' 2>$null)".Trim() -ne '1') { $realPy = '' }
    $ErrorActionPreference = 'Stop'
    if (-not $realPy) { Write-Host 'skip p4 .nup reader: no python with zstandard on this PC' } else {
        $rk = Join-Path $csRoot 'kit-real'
        Write-File (Join-Path $rk 'tools\puppet_pack\nup.py') ([System.IO.File]::ReadAllText((Join-Path (Split-Path -Parent $release) 'puppet_pack\nup.py')))
        $realNup = Join-Path $csRoot 'real.nup'
        $mk = Join-Path $csRoot 'mk.py'
        Write-File $mk @'
import sys
sys.path.insert(0, sys.argv[1])
import nup
base = {'Pack/ZsDic.pack.zs': (b'base dict', 0), 'Model/A.bfres.zs': (b'model a', 1), 'Model/Deep/B.txt': (b'deep b', 0)}
upd = {'Pack/ZsDic.pack.zs': (b'update dict', 1), 'System/Resource/R.rsizetable.zs': (b'table', 0)}
nup.write_nup(sys.argv[2], [(0x0100F2C0115B6000, 0, nup.KIND_BASE, base), (0x0100F2C0115B6800, 0x110000, nup.KIND_UPDATE, upd)])
'@
        & $realPy -I -B $mk (Join-Path $rk 'tools\puppet_pack') $realNup
        $rt = @{ Python = $realPy; Nup = $realNup; RomfsDir = (Join-Path $csRoot 'real-romfs'); Why = '' }
        $got = Get-KitCharselRomfs $rk '' $rt 6>$null
        $files = @(Get-ChildItem -LiteralPath $rt.RomfsDir -Recurse -File -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName.Substring($rt.RomfsDir.Length + 1) } | Sort-Object)
        Check ($got -eq $rt.RomfsDir -and ($files -join '|') -eq 'Model\A.bfres.zs|Model\Deep\B.txt|Pack\ZsDic.pack.zs|System\Resource\R.rsizetable.zs' -and
               (Read-Text (Join-Path $got 'Pack\ZsDic.pack.zs')) -eq 'update dict' -and (Read-Text (Join-Path $got 'Model\A.bfres.zs')) -eq 'model a') "p4 .nup reader: every file, the update over the base [$got | $($files -join '|') | $($rt.Why)]"
    }
} finally {
    Set-Item function:Invoke-KitFetch -Value $realFetch
    $script:SquadalaPackPython = ''
    $env:SQUADALA_HOME = $hadP4.H; $env:OOT_COOP_OFFLINE = $hadP4.O; $env:FAKE_PY_LOG = $hadP4.L; $env:FAKE_PY_FAIL = $hadP4.F
    Start-Sleep -Milliseconds 300
    Remove-Item -LiteralPath $csRoot -Recurse -Force -ErrorAction SilentlyContinue
}
if ($failed) { Write-Host "$failed failed"; exit 1 }
Write-Host 'all passed'

