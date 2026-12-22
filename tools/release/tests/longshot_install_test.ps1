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
$fakeNup = "NUP$([char]1)fake"   # (a .nup starts with NUP 01: Test-SquadalaNupFile)
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}
$utf8 = New-Object System.Text.UTF8Encoding($false)
function Write-File([string]$Path, [string]$Text) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    [System.IO.File]::WriteAllText($Path, $Text, $utf8)
}
# (opened shared: a fake Longshot.exe may be writing the file that moment, and a read that shuts it out makes it fail)
function Read-Text([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return '<none>' }
    $fs = [System.IO.File]::Open($Path, 'Open', 'Read', [System.IO.FileShare]'ReadWrite, Delete')
    try { return (New-Object System.IO.StreamReader($fs)).ReadToEnd() } finally { $fs.Dispose() }
}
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
# (the free space the start checks comes from this table, not this PC's drives: fix-disk-path-follows-longshot-0142)
$script:SquadalaTestFree = @{ (Get-SquadalaDriveOf $root) = 1TB }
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
    // (never an unhandled exception: Windows shows a crash dialog for it and the process waits there, holding the
    // test's pipe and the program file; rc-kit-0141-2)
    public static int Main(string[] args) {
        try { return Run(args); }
        catch (Exception e) { Console.Error.WriteLine("fake Longshot: " + e.GetType().Name + ": " + e.Message); return 97; }
    }
    // (a write the test or another fake may be reading or writing that moment: shared, tried again for up to 10 s)
    static void Put(string path, string text, bool append) {
        for (int i = 0; ; i++) {
            try {
                using (FileStream fs = new FileStream(path, append ? FileMode.Append : FileMode.Create, FileAccess.Write, FileShare.ReadWrite | FileShare.Delete))
                using (StreamWriter w = new StreamWriter(fs)) w.Write(text);
                return;
            } catch (IOException) { if (i >= 100) throw; System.Threading.Thread.Sleep(100); }
        }
    }
    static int Run(string[] args) {
        string dir = AppDomain.CurrentDomain.BaseDirectory;
        string what = args.Length > 0 ? args[0] : "none";
        Put(Path.Combine(dir, what + ".txt"),
            string.Join("\n", args) + "\nCACHE=" + Environment.GetEnvironmentVariable("LONGSHOT_CACHE") + "\nKIT=" + Environment.GetEnvironmentVariable("OOT_COOP_KIT") + "\n", false);
        // (every command in order, with its argument count: design-v4-kit-mods P1 checks one argv entry per id)
        Put(Path.Combine(dir, "calls.log"), args.Length + ":" + string.Join("|", args) + "\n", true);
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
            Put(rpj, entry.Replace(rt, "", 1), false);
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
            Put(pj, t, false);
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
    # (fix-kit-test-standin-hang-0144: a stand-in whose program is renamed or written over while Windows and the .NET
    # runtime still load it (Build 50059031366) must fail and end, not wait at a box nobody closes on a CI machine: the
    # critical-error box (a bad or missing image while loading) and the open-file box are off for every process this test
    # starts, which inherit them (checked: a child reads 0x8001). The fault box (2) is not inherited; the stand-in catches
    # its own exceptions (Main above).)
    Add-Type -Namespace SquadalaTest -Name ErrorMode -MemberDefinition '[System.Runtime.InteropServices.DllImport("kernel32.dll")] public static extern uint SetErrorMode(uint mode);'
    [void][SquadalaTest.ErrorMode]::SetErrorMode(0x8003)
    New-Item -ItemType Directory -Force -Path (Join-Path $kit 'longshot4'), (Join-Path $kit 'hookshot'), (Join-Path $kit 'scripts') | Out-Null
    Copy-Item -LiteralPath $fakeExe -Destination (Join-Path $kit 'longshot4\Longshot.exe')
    Write-File (Join-Path $kit 'longshot4\squadala-program.json') "{`"made_for`":`"v4.0.0`",`"bases`":[`"$($baseSha.ToUpperInvariant())`"]}"
    Write-File (Join-Path $kit 'hookshot\hookshot_coop.dll') 'module'
    Write-File (Join-Path $kit 'hookshot\msvcp140.dll') 'runtime'
    Write-File (Join-Path $kit 'hookshot\steam_api64.dll') 'valve'   # (Steam's library, release kits: beside the Steam link in the module home)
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
    # (the search of the whole PC for the .nup is never this PC's own here: section 14g and 16 test it on fake trees)
    function Find-SquadalaGameOnPc([string]$Kit, [string]$SqHome, [string]$Remembered = '') { $script:searchedGame++; return $script:foundGame }
    $script:searchedGame = 0; $script:foundGame = ''
    $script:askedLongshot = 0; $script:askedGame = 0
    Write-File (Join-Path $profs 'p-0a1b2c3d\game.nup') $fakeNup   # (the player's game file, where their profile names it)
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
    Check ((Read-Text (Join-Path $sqd 'steam_api64.dll')) -eq 'valve') 'start: the kit''s steam_api64.dll in <version>\squadala\ (the Steam link''s find_dll looks there first)'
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
    Write-File $script:gameAnswer $fakeNup
    Check ((Invoke-SquadalaV4Start $kit $source) -eq 0) 'no Longshot: start exit 0'
    $vdir2 = Join-Path $env:SQUADALA_HOME 'longshot-4.0.0'
    $b = (Read-Text (Join-Path $vdir2 'build.txt')) -split "`n"
    Check ($b[4] -eq $script:gameAnswer -and ($b -contains "CACHE=$(Join-Path $env:SQUADALA_LOCALAPPDATA 'Longshot\cache\longshot-builder')")) 'no Longshot: the game file asked, the per-user default cache (a later Longshot starts warm)'
    Check ($script:askedLongshot -eq 1 -and $script:askedGame -eq 1) 'no Longshot: "Where is your Longshot?" asked once'
    Check ((Invoke-SquadalaV4Start $kit $source) -eq 0 -and $script:askedLongshot -eq 1 -and $script:askedGame -eq 1) 'no Longshot: the next start asks nothing (install.json, the profile''s game)'

    # --- 14b. The profile's game file gone (moved, or a reinstall after "Uninstall Squadala.bat" kept the profile): said,
    # asked again, the new place stored in the profile, the next start asks nothing ---
    $moved = Join-Path $root 'moved games\my game.nup'
    Write-File $moved $fakeNup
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

    # --- 14d. fix-update-unknown-longshot (report #535): an earlier kit's game, 0.13.7 -> 0.14.0 unzipped beside it ---
    # The old kit (Squadala files\hookshot\game: Longshot 3's longshot.exe, the build stamp, the unpacked romfs and
    # .longshot_exefs, a save slot) and its .nup deleted long ago: found through kits.txt, no question, saves copied,
    # the build given <home>\game-files with romfs/exefs naming the old game's files.
    function New-OldKit([string]$Top) {
        $k = Join-Path $Top 'Squadala files'
        Write-File (Join-Path $k 'VERSION.txt') 'kit: Squadala-v0.13.7 (release v0.13.7)'
        $g = Join-Path $k 'hookshot\game'
        Write-File (Join-Path $g 'longshot.exe') 'v3'
        Write-File (Join-Path $g 'image.bin') 'img'
        Write-File (Join-Path $g 'coop-built-from.txt') 'release=v3.2.0'
        Write-File (Join-Path $g 'romfs\Pack\a.pack') 'romfs'
        Write-File (Join-Path $g '.longshot_exefs\main') 'nso'
        Write-File (Join-Path $g 'user\save\0123456789abcdef\slot_00') 'old save'
        Write-File (Join-Path $k 'hookshot\game-files.txt') ((Join-Path $Top 'deleted long ago.nup') + "`n")
        return $k
    }
    $oldTop = Join-Path $root 'old kit\Squadala-v0.11.5'
    $oldKit = New-OldKit $oldTop
    $oldGame = Join-Path $oldKit 'hookshot\game'
    $env:SQUADALA_LOCALAPPDATA = Join-Path $root 'lad-v3'
    $env:SQUADALA_HOME = Join-Path $root 'home-v3\Squadala'
    Write-File (Join-Path $env:SQUADALA_LOCALAPPDATA 'OoT-Coop\kits.txt') ("$oldKit`n$kit`n")
    Check (Test-LongshotV3Game $oldGame) 'v3: an earlier kit''s game folder is a Longshot 3 game'
    Check (@(Find-LongshotIn $oldGame 'asked' $env:SQUADALA_LOCALAPPDATA).Count -eq 0) 'v3: an earlier kit''s game is never taken for a Longshot 4 "of an unknown version"'
    Check ((Get-SquadalaV3GameIn $oldGame).Files -eq $oldGame -and (Get-SquadalaV3GameIn $oldTop).Files -eq $oldGame -and
        (Get-SquadalaV3GameIn $oldKit).Files -eq $oldGame -and (Get-SquadalaV3GameIn (Join-Path $oldKit 'hookshot')).Files -eq $oldGame) 'v3: found from the game folder, its hookshot folder, the kit and the kit''s top folder'
    Check ($null -eq (Get-SquadalaV3GameIn (Join-Path $root 'old kit')) -and $null -eq (Get-SquadalaV3GameIn (Join-Path $root 'nowhere'))) 'v3: nothing two folders up or in a folder that is not there'
    $found = @(Find-SquadalaV3Games $kit)
    Check ($found.Count -eq 1 -and $found[0].Game -eq $oldGame) "v3: kits.txt's earlier kit found [$($found.Count)]"
    $script:askedLongshot = 0; $script:askedGame = 0
    $all = @(Invoke-SquadalaV4Start $kit $source 6>&1)
    $said = ($all | ForEach-Object { "$_" }) -join "`n"
    $vdir3 = Join-Path $env:SQUADALA_HOME 'longshot-4.0.0'
    $b = (Read-Text (Join-Path $vdir3 'build.txt')) -split "`n"
    $dump = Join-Path $env:SQUADALA_HOME 'game-files'
    Check ("$($all[-1])" -eq '0' -and $script:askedLongshot -eq 0 -and $script:askedGame -eq 0) "v3 start: nothing asked (no Longshot question, no .nup) [$($all[-1]) $($script:askedLongshot) $($script:askedGame)]"
    Check ($b[4] -eq $dump -and (Read-Text (Join-Path $dump 'romfs\Pack\a.pack')) -eq 'romfs' -and (Read-Text (Join-Path $dump 'exefs\main')) -eq 'nso') "v3 start: built from <home>\game-files naming the old game's romfs and .longshot_exefs [$($b[4])]"
    Check ((Get-Item -LiteralPath (Join-Path $dump 'romfs') -Force).LinkType -eq 'Junction' -and (Test-Path (Join-Path $oldGame 'romfs\Pack\a.pack'))) 'v3 start: junctions only, the old game left as it is'
    Check ((Read-Text (Join-Path $env:SQUADALA_HOME 'profile\saves\save\0123456789abcdef\slot_00')) -eq 'old save' -and $said -match 'saves from this kit') 'v3 start: the earlier kit''s saves copied into Squadala'
    Check ($said -notmatch 'unknown version' -and $said -match 'no \.nup needed') 'v3 start: no "unknown version", says the game is built from the earlier kit''s files'
    $j = Get-Content -Raw -LiteralPath (Join-Path $env:SQUADALA_HOME 'profile\profile.json') | ConvertFrom-Json
    Check ($j.game -eq $dump -and (Invoke-SquadalaV4Start $kit $source) -eq 0 -and $script:askedGame -eq 0 -and $script:askedLongshot -eq 0) 'v3 start: the profile names the dump; the next start asks nothing'
    Check ((Get-SquadalaDumpCopyBytes $env:SQUADALA_HOME $dump) -eq 0 -and (Get-SquadalaDumpCopyBytes $env:SQUADALA_HOME $script:gameAnswer) -eq 0) 'v3: same drive (or a .nup): nothing copied, no extra space asked'
    # (the dump made again for another game; a real folder there never touched)
    $old2 = New-OldKit (Join-Path $root 'second kit')
    Check ((New-SquadalaV3GameDump $env:SQUADALA_HOME (Join-Path $old2 'hookshot\game')) -eq $dump -and (Get-SquadalaPathKey "$(@((Get-Item -LiteralPath (Join-Path $dump 'romfs') -Force).Target)[0])") -eq (Get-SquadalaPathKey (Join-Path $old2 'hookshot\game\romfs'))) 'v3 dump: made again for another earlier game'
    $real = Join-Path $root 'home-real'
    Write-File (Join-Path $real 'game-files\romfs\mine.txt') 'mine'
    Check ((New-SquadalaV3GameDump $real $oldGame 6>$null) -eq '' -and (Read-Text (Join-Path $real 'game-files\romfs\mine.txt')) -eq 'mine') 'v3 dump: a real folder there is left as it is (said, not used)'
    # (the earlier kit deleted after: the dump names nothing, said, the next source)
    Remove-Item -LiteralPath (Join-Path $root 'second kit') -Recurse -Force
    Check (-not (Test-SquadalaGameSource $dump)) 'v3: a dump whose earlier kit is gone is no game'
    Check (-not (Test-SquadalaGameSource (Join-Path $root 'nowhere')) -and (Test-SquadalaGameSource $oldGame) -eq $false) 'v3: a folder without exefs\main is no game'

    # --- 14e. Not in kits.txt (a moved kit): the old kit's game pasted as "your Longshot" (the player's answer, report #535) ---
    $env:SQUADALA_HOME = Join-Path $root 'home-v3b\Squadala'
    Remove-Item -LiteralPath (Join-Path $env:SQUADALA_LOCALAPPDATA 'OoT-Coop\kits.txt') -Force
    function Read-SquadalaLongshotFolder { $script:askedLongshot++; return $script:longshotAnswer }
    $script:longshotAnswer = $oldGame
    $script:askedLongshot = 0; $script:askedGame = 0
    $all = @(Invoke-SquadalaV4Start $kit $source 6>&1)
    $said = ($all | ForEach-Object { "$_" }) -join "`n"
    $b = (Read-Text (Join-Path (Join-Path $env:SQUADALA_HOME 'longshot-4.0.0') 'build.txt')) -split "`n"
    $ij = Get-Content -Raw -LiteralPath (Join-Path $env:SQUADALA_HOME 'install.json') | ConvertFrom-Json
    Check ("$($all[-1])" -eq '0' -and $script:askedLongshot -eq 1 -and $script:askedGame -eq 0 -and $b[4] -eq (Join-Path $env:SQUADALA_HOME 'game-files')) "pasted old game: asked once, no .nup asked, built from its files [$($all[-1]) $($script:askedGame) $($b[4])]"
    Check ($said -match 'not a Longshot 4' -and $said -notmatch 'unknown version' -and -not $ij.longshot_from) 'pasted old game: said plainly, not remembered as a Longshot'
    # (nothing anywhere: the one line why, then the question)
    $env:SQUADALA_HOME = Join-Path $root 'home-v3c\Squadala'
    $script:longshotAnswer = ''
    $script:gameAnswer = $moved
    $all = @(Invoke-SquadalaV4Start $kit $source 6>&1)
    $said = ($all | ForEach-Object { "$_" }) -join "`n"
    Check ($script:askedGame -eq 1 -and $said -match 'needs your game file \(\.nup\) once to build the game: no Longshot 4 with your game') "nothing found: one line says why the .nup is asked [$($script:askedGame)]"
    function Read-SquadalaLongshotFolder { $script:askedLongshot++; return '' }
    # --- 14f. The .nup question waits (report #535: it ended at once, empty, and the start quit): an empty line or a path
    # that is no file is said and asked again; a scripted (redirected) start is asked once ---
    $script:answers = @('', ('"' + (Join-Path $root 'no such.nup') + '"'), ('"' + $moved + '"'))
    $script:answerAt = 0
    $o = @(Read-SquadalaGameAnswer { $script:answers[$script:answerAt]; $script:answerAt++ } $false 6>&1)
    $said = ($o | ForEach-Object { "$_" }) -join "|"
    Check ("$($o[-1])" -eq $moved -and $said -match 'Nothing arrived' -and $said -match 'There is no file at' -and $script:answerAt -eq 3) "nup question: empty and wrong answers asked again, the dragged file taken [$($o[-1])] [$said] [$($script:answerAt)]"
    Check ((Read-SquadalaGameAnswer { '' } $true 6>$null) -eq '') 'nup question: a scripted start (input redirected) is asked once'
    # --- 14g. Owner 12-10 (0.14.1): the PC is looked through before the .nup question; the question only when none is found
    $rgKit = Join-Path $root 'resolve-kit'
    New-Item -ItemType Directory -Force -Path $rgKit | Out-Null
    $rgNup = Join-Path $root 'resolve-found\OoT.nup'
    Write-File $rgNup $fakeNup
    $script:searchedGame = 0; $script:askedGame = 0; $script:foundGame = $rgNup
    $g = Resolve-SquadalaGame $rgKit '' $null 6>$null
    Check ($g -eq $rgNup -and $script:searchedGame -eq 1 -and $script:askedGame -eq 0) "nup search: one found -> used, the question not reached [$g $($script:searchedGame) $($script:askedGame)]"
    $script:searchedGame = 0; $script:askedGame = 0; $script:foundGame = ''
    $keepAnswer = $script:gameAnswer
    $script:gameAnswer = $rgNup
    $g = Resolve-SquadalaGame $rgKit '' $null 6>$null
    Check ($g -eq $rgNup -and $script:searchedGame -eq 1 -and $script:askedGame -eq 1) "nup search: none found -> asked as before [$g $($script:searchedGame) $($script:askedGame)]"
    $script:searchedGame = 0; $script:askedGame = 0
    $g = Resolve-SquadalaGame $rgKit $rgNup $null 6>$null
    Check ($g -eq $rgNup -and $script:searchedGame -eq 0 -and $script:askedGame -eq 0) 'nup search: a stored file that is there is used with no search'
    $script:gameAnswer = $keepAnswer
    # (report Sammy-Sama 12-10, 0.14.0: longshot.exe given at the question was taken, stored in profile.json, and given to
    # the builder and the pack: a file that is no .nup is said in plain words and asked again; a stored one is dropped)
    $lsExe = Join-Path $root 'LongshotLauncher-data\builds\v3.0.0-rc.3\longshot.exe'
    Write-File $lsExe 'MZ program'
    $script:answers = @(('"' + $lsExe + '"'), (Split-Path -Parent $lsExe), ('"' + $moved + '"'))
    $script:answerAt = 0
    $o = @(Read-SquadalaGameAnswer { $script:answers[$script:answerAt]; $script:answerAt++ } $false 6>&1)
    $said = ($o | ForEach-Object { "$_" }) -join "|"
    Check ("$($o[-1])" -eq $moved -and $said -match "Longshot's own program, not your game" -and $said -match '\.nup your dumper wrote' -and $said -match 'is a folder' -and $script:answerAt -eq 3) "nup question: longshot.exe and a folder refused, asked again [$said]"
    Check ((Read-SquadalaGameAnswer { $lsExe } $true 6>$null) -eq '') 'nup question: a scripted start given an exe gets nothing'
    Check (-not (Test-SquadalaGameSource $lsExe) -and (Test-SquadalaGameSource $moved) -and -not (Test-SquadalaNupFile (Join-Path $root 'no such.nup'))) 'game source: an exe is no game, a .nup is'
    $script:gameAnswer = $moved
    $script:askedGame = 0
    $g = Resolve-SquadalaGame $kit $lsExe $null 6>$null
    Check ($g -eq [System.IO.Path]::GetFullPath($moved) -and $script:askedGame -eq 1) "stored longshot.exe: dropped, the .nup asked [$g]"
    $said = (@(Resolve-SquadalaGame $kit $lsExe $null 6>&1) | ForEach-Object { "$_" }) -join '|'
    Check ($said -match "stored game file is wrong" -and $said -notmatch 'not at .* any more') "stored longshot.exe: said as wrong, not as moved [$said]"

    # --- 15. Phase I4: update, keep the old program until built, fast check, repair, 0.13 saves, hs-cache, uninstall ---
    # (kit-test-intermittent-0144: every start plays a stand-in game it does not wait for; one still running holds the
    # program it runs from. Waited out by its process, not a sleep; one that never ends fails here, by name)
    function Wait-SquadalaStandIns([string]$What, [int]$Seconds = 60) {
        $full = [System.IO.Path]::GetFullPath($env:SQUADALA_HOME).TrimEnd('\') + '\'
        $until = [DateTime]::UtcNow.AddSeconds($Seconds)
        while ($true) {
            $ps = @(Get-Process -ErrorAction SilentlyContinue | Where-Object { $p = $null; try { $p = $_.Path } catch { }; $p -and $p.StartsWith($full, [StringComparison]::OrdinalIgnoreCase) })
            if (-not $ps.Count) { return }
            if ([DateTime]::UtcNow -gt $until) {
                # (what holds it: its start time, its threads' waits, a fault-report process beside it)
                $why = ($ps | ForEach-Object { $q = $_; $t = @($q.Threads | ForEach-Object { "$($_.ThreadState)/$($_.WaitReason)" } | Group-Object | ForEach-Object { "$($_.Count)x $($_.Name)" }) -join ' '; "$($q.Id) $($q.Path) started $($q.StartTime.ToUniversalTime().ToString('HH:mm:ss.fff')) threads [$t]" }) -join ', '
                $wer = @(Get-Process -Name WerFault, WerFaultSecure -ErrorAction SilentlyContinue).Count
                Check $false "${What}: the stand-in game ended ($why still runs; fault-report processes: $wer)"; return
            }
            Start-Sleep -Milliseconds 100
        }
    }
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
    # (the program is swapped under no stand-in still starting: the module-only start's game ends first. A game still
    # ending while .previous is removed is the race below, forced on its own)
    Wait-SquadalaStandIns 'I4: before the program update'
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
    Wait-SquadalaStandIns 'I4: before the good build'   # (the module-only start's game ran from what is now .previous)
    Check ((Invoke-SquadalaV4Start $kit3 $src3) -eq 0 -and -not (Test-Path (Join-Path $v3 'Longshot.exe.previous'))) 'I4: program update: built, the old program removed'
    # (the race itself, kit-test-intermittent-0144: a game of the old program still ending holds .previous when the build
    # is done; the kit waits for it, with a limit, never one try and silence)
    $race = Join-Path $root 'race-previous'
    New-Item -ItemType Directory -Force -Path $race | Out-Null
    $rp = Join-Path $race 'Longshot.exe.previous'; $held = Join-Path $race 'held.txt'
    $hold = { param([int]$Ms)
        Remove-Item -LiteralPath $held -ErrorAction SilentlyContinue
        Write-File $rp 'old program'
        $cmd = "`$f = [System.IO.File]::Open('$rp', 'Open', 'Read', 'None'); Set-Content -LiteralPath '$held' 'held'; Start-Sleep -Milliseconds $Ms; `$f.Close()"
        $hp = Start-Process -FilePath 'powershell.exe' -ArgumentList @('-NoProfile', '-Command', $cmd) -WindowStyle Hidden -PassThru
        $u = [DateTime]::UtcNow.AddSeconds(30)
        while (-not (Test-Path -LiteralPath $held) -and [DateTime]::UtcNow -lt $u) { Start-Sleep -Milliseconds 50 }
        return $hp }
    $hp = & $hold 1500
    $t0 = [DateTime]::UtcNow
    $gone = Complete-SquadalaProgram $race
    Check ((Test-Path -LiteralPath $held) -and $gone -and -not (Test-Path -LiteralPath $rp) -and ([DateTime]::UtcNow - $t0).TotalMilliseconds -ge 500) 'I4 race: .previous held a moment after the build (a game still ending): waited for, then removed'
    $hp.WaitForExit()
    $hp = & $hold 6000
    $said = @(Complete-SquadalaProgram $race 1 6>&1)
    Check (("$($said[-1])" -eq 'False') -and (Test-Path -LiteralPath $rp) -and ($said | Where-Object { "$_" -match 'still in use.*removed at the next start' })) 'I4 race: still held after the limit: kept and said, not a silent leftover'
    $hp.WaitForExit()
    Check ((Complete-SquadalaProgram $race) -and -not (Test-Path -LiteralPath $rp)) 'I4 race: removed at the next good build'
    Wait-SquadalaStandIns 'I4: after the good build'
    # (repair: the program written again, then verify --profile --repair)
    Remove-Item -LiteralPath (Join-Path $v3 'verify.txt') -ErrorAction SilentlyContinue
    Check ((Invoke-SquadalaV4Start $kit3 $src3 -Repair) -eq 0) 'I4: -Repair: exit 0'
    $vf = (Read-Text (Join-Path $v3 'verify.txt')) -split "`n"
    Check (($vf[0..5] -join '|') -eq "verify|--profile|$p3|--repair|--output|user") 'I4: -Repair runs verify --profile <ours> --repair'
    Wait-SquadalaStandIns 'I4: before the damaged program'
    $until = [DateTime]::UtcNow.AddSeconds(60)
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
    Wait-SquadalaStandIns 'I4: before uninstall keep'
    $say = @(Invoke-SquadalaUninstall $env:SQUADALA_HOME 'keep' $env:OOT_COOP_DESKTOP)
    $left = @(Get-ChildItem -LiteralPath $env:SQUADALA_HOME -Recurse -Directory | ForEach-Object { $_.FullName.Substring($env:SQUADALA_HOME.Length + 1) } | Where-Object { $_ -notlike 'profile*\saves\*' })
    Check ((($left | Sort-Object) -join ',') -eq 'profile,profile\saves,profileB,profileB\saves') "I4: uninstall keep: only the profiles' saves left ($($left -join ','))"
    Check ((Read-Text (Join-Path $p3 "saves\save\$acct\slot_00")) -eq 'v3 slot 0' -and -not (Test-Path (Join-Path $env:SQUADALA_HOME 'install.json'))) 'I4: uninstall keep: the saves are whole, install.json gone'
    Check (-not (Test-Path (Join-Path $env:OOT_COOP_DESKTOP 'Squadala.lnk')) -and (Get-TreeState (Join-Path $lad 'Longshot')) -eq $lbefore) 'I4: uninstall: the shortcut gone, the Longshot folder untouched'
    Check (($say -join ' ') -match 'saves are kept') 'I4: uninstall keep: said where the saves are'
    $script:askedLongshot = 0
    Check ((Invoke-SquadalaV4Start $kit3 $src3) -eq 0 -and (Read-Text (Join-Path $p3 "saves\save\$acct\slot_00")) -eq 'v3 slot 0' -and $script:SquadalaSavesFrom -eq 'kept') 'I4: a reinstall uses the kept saves'
    Wait-SquadalaStandIns 'I4: before uninstall delete'
    [void](Invoke-SquadalaUninstall $env:SQUADALA_HOME 'delete' $env:OOT_COOP_DESKTOP)
    Check (-not (Test-Path $env:SQUADALA_HOME)) 'I4: uninstall delete: the Squadala folder is gone'
    Check ((@(Invoke-SquadalaUninstall $env:SQUADALA_HOME 'keep' '') -join ' ') -match 'not installed') 'I4: uninstall with nothing installed says so'

    # --- A Longshot version update: the player's own co-op files go to the new version's module home ------------
    $env:SQUADALA_HOME = Join-Path $root 'home-newver\Squadala'
    Check ((Invoke-SquadalaV4Start $kit $source 6>$null) -eq 0) 'new version: the start before it: exit 0'
    $oldHome = Join-Path $env:SQUADALA_HOME 'longshot-4.0.0\squadala'
    $newHome = Join-Path $env:SQUADALA_HOME 'longshot-4.1.0\squadala'
    $mine = @('coop.ini', 'coop-options.ini', 'player-key.txt', 'coop-name-checked.txt', 'coop-player.ini', 'coop-saves.ini',
        'coop-difficulty.ini', 'coop-ngplus.ini', 'coop-character-ages.txt', 'gold-race\playthroughs.txt')
    foreach ($n in $mine) { Write-File (Join-Path $oldHome $n) "mine: $n" }
    Write-File (Join-Path $oldHome 'coop-bans.txt') 'old bans'
    Write-File (Join-Path $oldHome 'coop-start-merge.txt') 'an old run''s output'
    Write-File (Join-Path $newHome 'coop-bans.txt') 'already there'
    $src41 = $source.PSObject.Copy(); $src41.MadeFor = 'v4.1.0'
    Check ((Invoke-SquadalaV4Start $kit $src41 6>$null) -eq 0) 'new version: its first start: exit 0'
    $lost = @($mine | Where-Object { (Read-Text (Join-Path $newHome $_)) -ne "mine: $_" })
    Check (-not $lost) "new version: the player's files are in the new folder (not: $($lost -join ', '))"
    Check ((Read-Text (Join-Path $newHome 'coop-bans.txt')) -eq 'already there') 'new version: a file already there is not written over'
    Check (-not (Test-Path (Join-Path $newHome 'coop-start-merge.txt'))) 'new version: a run''s output is not carried'
    # (fix-update-disk-size-0141: once the new version's game is built, the folder before goes; its files were carried above)
    Check (-not (Test-Path (Split-Path -Parent $oldHome)) -and (Test-Path (Join-Path (Split-Path -Parent $newHome) 'Longshot.exe'))) 'new version: after the good build the folder before is removed, the new one stays'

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
    # (fix-owner5b-u3, review CHANGES 1: the kit accepts only its own code, pinned: Character Select's code_sha256=)
    $gKit = Join-Path $root 'g-kit'
    $gIps = (Get-FileHash -LiteralPath (Join-Path $csKit 'exefs\E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips') -Algorithm SHA256).Hash.ToLowerInvariant()
    Write-File (Join-Path $gKit 'hookshot\CHARACTER-SELECT.txt') ("release=v1`nurl=https://example.invalid/cs`nzip=CS.zip`nzip_sha256=$('0' * 64)`nzip_folder=CS/mods/OoT Character Select`nfolder=OoT Character Select`noverlay_url=https://example.invalid/c.json`noverlay_sha256=$('1' * 64)`ncode_sha256=$gIps`n")
    $asks = '[{"id": "local/coop-puppet", "kind": "manual", "trust": {"accepted": true, "asks": false}, "sha256": null}, {"id": "local/OoT Character Select", "kind": "files", "trust": {"accepted": false, "asks": true}, "sha256": "ab12"}]'
    $env:FAKE_INSTALLED = $asks
    $said = @(Approve-SquadalaKitModCode $exeP $p4 'c' $kitF 6>&1)
    Check ("$($said[-1])" -eq '0' -and -not ((Read-Text $calls) -match '\|allow\|') -and ((($said | ForEach-Object { "$_" }) -join "`n") -match 'code the kit did not put there')) 'code (g): no kit pin (no code_sha256): not accepted by the kit, said'
    Remove-Item -LiteralPath $calls -Force
    Write-File (Join-Path $csKit 'exefs\other.ips') 'foreign'
    $said = @(Approve-SquadalaKitModCode $exeP $p4 'c' $kitF $gKit 6>&1)
    Check ("$($said[-1])" -eq '0' -and -not ((Read-Text $calls) -match '\|allow\|') -and ((($said | ForEach-Object { "$_" }) -join "`n") -match 'did not put there \(other\.ips\)')) 'code (g): a foreign .ips beside the kit''s code: no allow call, the file named'
    Remove-Item -LiteralPath (Join-Path $csKit 'exefs\other.ips') -Force
    Remove-Item -LiteralPath $calls -Force
    $packIps = Join-Path $PSScriptRoot '..\..\puppet_pack\charsel\data\charsel-native.ips'
    Check ((Get-FileHash -LiteralPath $packIps -Algorithm SHA256).Hash.ToLowerInvariant() -eq $script:SquadalaPackCodeSha256) 'code (g): the pack''s pinned code is charsel-native.ips as the repo has it'
    $said = @(Approve-SquadalaKitModCode $exeP $p4 'c' $kitF $gKit 6>&1)
    $cl = @((Read-Text $calls) -split "`n" | Where-Object { $_ })
    Check ("$($said[-1])" -eq '1' -and $cl.Count -eq 2 -and $cl[0] -eq "6:mod|--profile|$p4|--output|json|installed" -and $cl[1] -eq "10:mod|--profile|$p4|--output|json|allow|local/OoT Character Select|--yes|--sha256|ab12") "code (g): installed, then allow with Longshot's hash [$($cl -join ' / ')]"
    Check ((($said | ForEach-Object { "$_" }) -join "`n") -match 'OoT Character Select: its code patch accepted') 'code (g): said'
    Remove-Item -LiteralPath $calls -Force
    $env:FAKE_INSTALLED = $asks.Replace('"accepted": false, "asks": true', '"accepted": true, "asks": false')
    $n = Approve-SquadalaKitModCode $exeP $p4 'c' $kitF $gKit 6>$null
    Check ($n -eq 0 -and @((Read-Text $calls) -split "`n" | Where-Object { $_ }).Count -eq 1) 'code (g): accepted already: no allow'
    Remove-Item -LiteralPath $calls -Force
    $env:FAKE_INSTALLED = $asks
    $env:FAKE_ALLOW_FAIL = 'local/OoT Character Select'
    $said = @(Approve-SquadalaKitModCode $exeP $p4 'c' $kitF $gKit 6>&1)
    $env:FAKE_ALLOW_FAIL = ''
    Check ("$($said[-1])" -eq '0' -and ((($said | ForEach-Object { "$_" }) -join "`n") -match 'OoT Character Select: its code patch was not accepted \(content_changed: local/OoT Character Select: its files are not the ones shown\)\. Accept it in the Mods tab\.')) 'code (g): refused: one line, the start goes on'
    # (the start: the kit's mods' code accepted after their switch, before the one build; here the pack's own exefs)
    Set-P1Profile '{"id": "local/coop-puppet", "path": "mods/coop-puppet", "on": true}' -Folder
    New-Item -ItemType Directory -Force -Path (Join-Path $p4 'mods\coop-puppet\exefs') | Out-Null
    Copy-Item -LiteralPath $packIps -Destination (Join-Path $p4 'mods\coop-puppet\exefs\x.ips') -Force   # (the kit's own pack code)
    $env:FAKE_INSTALLED = '[{"id": "local/coop-puppet", "kind": "files", "trust": {"accepted": false, "asks": true}, "sha256": "cd34"}]'
    $r = Invoke-P1Start
    $env:FAKE_INSTALLED = ''
    Remove-Item -LiteralPath (Join-Path $p4 'mods\coop-puppet\exefs') -Recurse -Force
    $cl = @((Read-Text $calls) -split "`n" | Where-Object { $_ } | ForEach-Object { ((($_ -replace '^\d+:', '') -split '\|') | Where-Object { $_ -in 'installed', 'allow', 'build', 'play' }) -join '' })
    Check ($r.Code -eq '0' -and (($cl | Where-Object { $_ }) -join ',') -eq 'installed,allow,build,play') "code (g): the start accepts before its build [$($cl -join ',')]"
    Remove-Item -LiteralPath $csKit -Recurse -Force -ErrorAction SilentlyContinue
    # (h) build-legacy-glitches-0144 (owner 0.15.0): the mods the kit carries whole (hookshot\mods\<folder>; Legacy Glitches
    # by Layz, one ExeFS patch). Put into the profile stamped, never switched on (a manifest row: Longshot enters it off),
    # its code accepted only while it is the kit's, so Longshot builds it in behind its switch (on/off: a restart).
    $repoMods = Join-Path $PSScriptRoot '..\kit\hookshot\mods'
    $lg = Join-Path $repoMods 'legacy-glitches'
    $toml = Read-Text (Join-Path $lg 'mod.toml')
    Check ($toml -match '(?m)^id = "layz/legacy-glitches"\r?$' -and $toml -match '(?m)^name = "Legacy Glitches"\r?$' -and $toml -match '(?m)^author = "Layz"\r?$' -and $toml -match '(?m)^version = "1\.0\.0"\r?$' -and $toml -match '(?m)^permissions = \["exefs"\]\r?$' -and $toml -match '(?m)^multiplayer = "local"\r?$') 'legacy (h): mod.toml: Legacy Glitches by Layz 1.0.0, exefs, each player''s choice'
    $lgJson = Read-Text (Join-Path $lg 'mod.json') | ConvertFrom-Json
    Check ($lgJson.id -eq 'legacy-glitches' -and $lgJson.name -eq 'Legacy Glitches' -and $lgJson.author -eq 'Layz' -and $lgJson.version -eq '1.0.0' -and $lgJson.coop -eq 'own' -and $null -eq $lgJson.code) 'legacy (h): mod.json: co-op compares it as each player''s own (coop: own), no co-op code'
    $lgPch = Join-Path $lg 'code\legacy_native_hss.pchtxt'   # (the repo's place for it: no exefs folder in the repo; make_kit_hookshot.ps1 puts it in exefs)
    Check ((Get-FileHash -LiteralPath $lgPch -Algorithm SHA256).Hash.ToLowerInvariant() -eq '33fded835f4ff0f442dfa2005914950abab65ae95bd0614a1154c07b72973a06') 'legacy (h): its patch is Layz''s file byte for byte'
    $pch = Get-KitPchtxt $lgPch
    Check ($pch.Build -eq $KitMainBuild -and @($pch.Ranges).Count -eq 1 -and $pch.Ranges[0][0] -eq 0x9d6c88 -and $pch.Ranges[0][1] -eq 0x9d6c8c) 'legacy (h): for the kit''s main, writes main+0x9d6b88 only (4 bytes; file +0x100)'
    $hKit = Join-Path $root 'h-kit'
    New-Item -ItemType Directory -Force -Path (Join-Path $hKit 'hookshot') | Out-Null
    Copy-Item -LiteralPath $repoMods -Destination (Join-Path $hKit 'hookshot\mods') -Recurse -Force
    Rename-Item -LiteralPath (Join-Path $hKit 'hookshot\mods\legacy-glitches\code') -NewName 'exefs'   # (as make_kit_hookshot.ps1 does)
    $mkText = Read-Text (Join-Path $PSScriptRoot '..\make_kit_hookshot.ps1')
    Check ($mkText -match 'Rename-Item -LiteralPath \$code -NewName ''exefs''') 'legacy (h): the kit maker puts the repo''s code folder in as exefs'
    Check ((@(Get-SquadalaBundledMods $hKit) -join ',') -eq 'legacy-glitches' -and @(Get-SquadalaBundledMods (Join-Path $root 'no-such-kit')).Count -eq 0) 'legacy (h): the kit''s bundled mods listed (none without)'
    Set-P1Profile ''
    $pjBefore = Read-Text (Join-Path $p4 'profile.json')
    $lgP = Join-Path $p4 'mods\legacy-glitches'
    Remove-Item -LiteralPath $lgP -Recurse -Force -ErrorAction SilentlyContinue
    $said = @(Install-SquadalaBundledMods $hKit $p4 6>&1)
    $saidT = ($said | ForEach-Object { "$_" }) -join "`n"
    Check ("$($said[-1])" -eq 'legacy-glitches' -and (Test-Path -LiteralPath (Join-Path $lgP 'exefs\legacy_native_hss.pchtxt')) -and (Read-KitFirstLine (Join-Path $lgP 'coop-bundled.txt')) -eq (Get-SquadalaBundledStamp (Join-Path $hKit 'hookshot\mods\legacy-glitches')) -and $saidT -match 'Legacy Glitches: added in the Mods tab \(off until you switch it on there\)') "legacy (h): put into the profile, stamped, said [$saidT]"
    Check ((Read-Text (Join-Path $p4 'profile.json')) -ceq $pjBefore -and (Get-KitModTomlId (Join-Path $p4 'mods') 'legacy-glitches') -eq 'layz/legacy-glitches' -and $null -eq (Get-SquadalaModEntry $p4 'legacy-glitches') -and -not (Test-Path -LiteralPath (Join-Path $p4 'mods\_legacy-glitches.new'))) 'legacy (h): left OFF: profile.json untouched, a manifest row (Longshot enters it off), no work folder left'
    $liText = Read-Text (Join-Path $scripts 'longshot-install.ps1')
    Check (-not ($liText -match '(?m)^\s*\[void\]\(Enable-SquadalaMods [^\r\n]*bundled') -and @([regex]::Matches($liText, 'Approve-SquadalaKitModCode \$exe \$profileDir \$cache \(@\(\$kitMods\) \+ \$bundledMods\)')).Count -eq 2) 'legacy (h): the start never switches a bundled mod on, and accepts its code at both builds'
    $stampT = (Get-Item -LiteralPath (Join-Path $lgP 'coop-bundled.txt')).LastWriteTimeUtc
    $said = @(Install-SquadalaBundledMods $hKit $p4 6>&1)
    Check ($said.Count -eq 1 -and "$($said[0])" -eq 'legacy-glitches' -and (Get-Item -LiteralPath (Join-Path $lgP 'coop-bundled.txt')).LastWriteTimeUtc -eq $stampT) 'legacy (h): the same kit again: nothing written, nothing said'
    $kh = @(Get-SquadalaKitCodeHashes $hKit 'legacy-glitches')
    Check ($kh.Count -eq 1 -and $kh[0] -eq '33fded835f4ff0f442dfa2005914950abab65ae95bd0614a1154c07b72973a06' -and @(Get-SquadalaForeignCode $lgP $kh).Count -eq 0 -and $null -eq (Get-SquadalaBundledCodeHashes $hKit 'coop-puppet')) 'legacy (h): the installed copy''s code is the kit''s own'
    $lgRows = '[{"id": "layz/legacy-glitches", "kind": "manifest", "enabled": false, "trust": {"accepted": false, "asks": true}, "sha256": "ef56"}]'
    $env:FAKE_INSTALLED = $lgRows
    Remove-Item -LiteralPath $calls -Force -ErrorAction SilentlyContinue
    $said = @(Approve-SquadalaKitModCode $exeP $p4 'c' @('legacy-glitches') $hKit 6>&1)
    $cl = @((Read-Text $calls) -split "`n" | Where-Object { $_ })
    Check ("$($said[-1])" -eq '1' -and $cl.Count -eq 2 -and $cl[1] -eq "10:mod|--profile|$p4|--output|json|allow|layz/legacy-glitches|--yes|--sha256|ef56" -and $null -eq (Get-SquadalaModEntry $p4 'legacy-glitches')) "legacy (h): its code accepted while it stays off (built in behind its switch) [$($cl -join ' / ')]"
    # (the player changes the installed patch: kept, and the kit no longer accepts that code)
    Add-Content -LiteralPath (Join-Path $lgP 'exefs\legacy_native_hss.pchtxt') -Value '// mine'
    $said = @(Install-SquadalaBundledMods $hKit $p4 6>&1)
    Remove-Item -LiteralPath $calls -Force -ErrorAction SilentlyContinue
    $saidA = @(Approve-SquadalaKitModCode $exeP $p4 'c' @('legacy-glitches') $hKit 6>&1)
    Check ($said.Count -eq 1 -and (Read-Text (Join-Path $lgP 'exefs\legacy_native_hss.pchtxt')) -match '// mine' -and "$($saidA[-1])" -eq '0' -and -not ((Read-Text $calls) -match '\|allow\|') -and ((($saidA | ForEach-Object { "$_" }) -join "`n") -match 'did not put there \(legacy_native_hss\.pchtxt\)')) 'legacy (h): a patch the player changed: kept, not accepted by the kit, said'
    # (a newer kit's copy: put in again over the old stamped one)
    Add-Content -LiteralPath (Join-Path $hKit 'hookshot\mods\legacy-glitches\README.txt') -Value 'v2'
    $said = @(Install-SquadalaBundledMods $hKit $p4 6>&1)
    Check ("$($said[-1])" -eq 'legacy-glitches' -and ((($said | ForEach-Object { "$_" }) -join "`n") -match 'Legacy Glitches: updated') -and @(Get-SquadalaForeignCode $lgP $kh).Count -eq 0 -and (Read-Text (Join-Path $lgP 'README.txt')) -match 'v2') 'legacy (h): a newer kit''s copy replaces the old one'
    # (a copy put in by hand, no stamp: the player's own, left alone and not accepted by the kit)
    Remove-Item -LiteralPath $lgP -Recurse -Force
    Write-File (Join-Path $lgP 'mod.toml') 'id = "me/mine"'
    $said = @(Install-SquadalaBundledMods $hKit $p4 6>&1)
    Check ($said.Count -eq 0 -and (Read-Text (Join-Path $lgP 'mod.toml')) -eq 'id = "me/mine"') 'legacy (h): a copy of the player''s own (no stamp): left alone'
    $env:FAKE_INSTALLED = ''
    Remove-Item -LiteralPath $lgP -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $calls -Force -ErrorAction SilentlyContinue
    # --- 17. design-v4-kit-mods P3: the randomizer on Longshot 4 (OOTRR into <home>\tools\ootrr, seeds in profile\mods) ---
    # (a stand-in ootrr.exe, compiled here: 'shuffle 1 1' ends with 0 as OOTRR's does; zipped as a release with its SHA-256)
    $oSrc = Join-Path $root 'fake-ootrr'
    $fakeOotrr = Join-Path $oSrc 'OOTRR-0.9.0-windows-x64-portable\ootrr.exe'
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $fakeOotrr), (Join-Path $kit 'hookshot\downloads') | Out-Null
    Add-Type -OutputType ConsoleApplication -OutputAssembly $fakeOotrr -TypeDefinition 'public static class FakeOotrr { public static int Main(string[] a) { try { return Run(a); } catch (System.Exception e) { System.Console.Error.WriteLine("fake ootrr: " + e.GetType().Name + ": " + e.Message); return 97; } } static int Run(string[] a) { if (a.Length == 3 && a[0] == "shuffle") { return 0; } if (a.Length >= 5 && a[0] == "build") { string d = System.IO.Path.Combine(a[3], a[4]); System.IO.Directory.CreateDirectory(d); System.IO.File.WriteAllText(System.IO.Path.Combine(d, "coop-seed.txt"), "built"); return 0; } return 2; } }'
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
 "deltas": {"$baseSha": {"base": "v4.0.0", "name": "squadala-builder-from-v4.0.0.zst", "size": 10, "sha256": "$('e' * 64)"},
   "$('f' * 64)": {"base": "squadala-0.13.9", "name": "squadala-builder-from-squadala-0.13.9.zst", "size": 10, "sha256": "$('e' * 64)"}}}}}
"@)
    $bsrc = Get-SquadalaProgramSource $bkit
    Check ($bsrc -and $bsrc.Manifest -and -not $bsrc.Exe -and $bsrc.MadeFor -eq 'v4.0.0' -and $bsrc.Bases -contains $baseSha) 'list only: a Longshot 4 kit (made_for = the list''s tag, bases = its deltas''), not the 0.13 start'
    Check (-not ($bsrc.Bases -contains ('f' * 64))) 'bs-14: a delta from an earlier Squadala program names no Longshot release (not a base)'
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

    # fix-v4-pack-missing-0141: a start that ends with no whole pack hands the game why (SQUADALA_PACK_WHY); a pack in
    # place removes it. No pack tool -> its why.
    $wasWhy = $env:SQUADALA_PACK_WHY
    try {
        $nkit = Join-Path $packRoot 'no-tool-kit'
        New-Item -ItemType Directory -Force -Path $nkit | Out-Null
        $null = @(& { Start-SquadalaPackMake $nkit (Join-Path $packRoot 'sqw') $prof '' } 6>&1)
        Set-SquadalaPackWhyEnv $prof
        Check ($env:SQUADALA_PACK_WHY -match 'no pack tool') "pack why: no pack tool -> said to the game [$env:SQUADALA_PACK_WHY]"
        $script:SquadalaPackWhy = ''
        Set-SquadalaPackWhyEnv $prof
        Check ($env:SQUADALA_PACK_WHY -match 'none made this start') "pack why: no pack and nothing said -> the plain why [$env:SQUADALA_PACK_WHY]"
        Write-File (Join-Path $prof 'mods\coop-puppet\coop_puppet.json') '{}'
        Set-SquadalaPackWhyEnv $prof
        Check ($null -eq $env:SQUADALA_PACK_WHY -and $null -eq $env:SQUADALA_PACK_KEPT_WHY) 'pack why: a pack in place, nothing said -> none'
        # fix-pack-stale-why-0144: a pack kept in place by a failed make (row 1586/1591) -> the kept why, said by the old-pack lines
        $script:SquadalaPackWhy = 'the make failed: it crashed (an access violation, 0xC0000005)'
        Set-SquadalaPackWhyEnv $prof
        Check ($null -eq $env:SQUADALA_PACK_WHY -and $env:SQUADALA_PACK_KEPT_WHY -match '0xC0000005') "pack why: a failed make over a pack in place -> kept why [$env:SQUADALA_PACK_KEPT_WHY]"
        Remove-Item -LiteralPath (Join-Path $prof 'mods\coop-puppet\coop_puppet.json') -Force
        Set-SquadalaPackWhyEnv $prof
        Check ($null -eq $env:SQUADALA_PACK_KEPT_WHY -and $env:SQUADALA_PACK_WHY -match '0xC0000005') 'pack why: the same with no pack -> the no-pack why, no kept why'
        Write-File (Join-Path $prof 'mods\coop-puppet\coop_puppet.json') '{}'
        Remove-Item -LiteralPath (Join-Path $prof 'mods\coop-puppet') -Recurse -Force
        Write-File (Join-Path $packRoot 'make.err') ("Traceback (most recent call last):{0}FileNotFoundError: no romfs{0}{0}" -f [char]10)
        Check ((Get-SquadalaPackLastError (Join-Path $packRoot 'make.err')) -eq '; it said: FileNotFoundError: no romfs') 'pack why: a failed make names the tool''s last line'
        Check ((Get-SquadalaPackLastError (Join-Path $packRoot 'none.err')) -eq '') 'pack why: no make.err -> nothing added'
    } finally { if ($null -eq $wasWhy) { Remove-Item -LiteralPath 'Env:SQUADALA_PACK_WHY' -ErrorAction SilentlyContinue } else { $env:SQUADALA_PACK_WHY = $wasWhy }; Remove-Item -LiteralPath 'Env:SQUADALA_PACK_KEPT_WHY' -ErrorAction SilentlyContinue; $script:SquadalaPackWhy = '' }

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
mod = a[a.index("--mod-dir") + 1]
if "--plan" in a:   # (design-pack-parts-0144 phase 4: the tool's plan for the pack in place)
    print(os.environ.get("FAKE_PACK_PLAN", '{"answer": "wait", "why": "none"}'))
    sys.exit(0)
for flag, fd in (("--out", 1), ("--err", 2)):
    if flag in a:
        f = os.open(a[a.index(flag) + 1], os.O_WRONLY | os.O_CREAT | os.O_TRUNC)
        os.dup2(f, fd)
        sys.stdout = open(1, "w", buffering=1, closefd=False); sys.stderr = open(2, "w", buffering=1, closefd=False)
lock = None
if "--lock" in a:   # (as parts.MakeLock: a byte at 1 MiB held while it runs, then ready / failed)
    import msvcrt
    lock = os.fdopen(os.open(a[a.index("--lock") + 1], os.O_RDWR | os.O_CREAT | os.O_BINARY), "r+b", buffering=0)
    lock.seek(1 << 20); msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
    lock.seek(0); lock.truncate(0); lock.write(f"{os.getpid()}\n{mod}\n".encode())
vc = a[a.index("--voice-cache") + 1]
part = os.path.join(vc, ".partial-test", "done.txt")
os.makedirs(os.path.dirname(part), exist_ok=True)
done = int(open(part).read()) if os.path.isfile(part) else 0
if done:
    print(f"voices: {done} of 3 kept from the start that was stopped")
print(f"voices: {done} of 3 done (0 min, about 9 min left)")
open(part, "w").write(str(done + 1))
if os.environ.get("FAKE_PACK_FATAL"):
    sys.stderr.write('Fatal Python error: Aborted\n\nCurrent thread 0x00001234 (most recent call first):\n  File "C:\\k\\tools\\puppet_pack\\bfres.py", line 120 in read\n  File "C:\\k\\build.py", line 9 in <module>\n')
    sys.stderr.flush()
time.sleep(int(os.environ.get("FAKE_PACK_SLEEP", "0")))
os.makedirs(mod, exist_ok=True)
code = int(os.environ.get("FAKE_PACK_EXIT", "0"))
if code == 0:
    json.dump({"made": done + 1}, open(os.path.join(mod, "coop_puppet.json"), "w"))
if lock:
    lock.seek(0); lock.truncate(0); lock.write(f"{'ready' if code == 0 else 'failed'}\n{mod}\n".encode())
sys.exit(code)
'@
        $game = Join-Path $packRoot 'game.nup'
        Write-File $game $fakeNup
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
        # 2b. fix-pack-make-crash-0144: a make that crashed (0xC0000409, row 1289): named as a crash in the window and the why
        # line, with the Python's fatal line and newest frame (-X faulthandler); its own last lines kept for the problem
        # report. (the fake's voice count put back: the cases below count its runs)
        $partFile = Join-Path $pp.VoiceCache '.partial-test\done.txt'
        $partWas = Read-Text $partFile
        $env:FAKE_PACK_EXIT = '-1073740791'; $env:FAKE_PACK_FATAL = '1'
        $failFile = Get-SquadalaPackFailFile $pkit
        Remove-Item -LiteralPath $failFile -Force -ErrorAction SilentlyContinue
        $out = @(& { $mm = Start-SquadalaPackMake $pkit $sqh $prof $game -Force; $script:i6ok = Wait-SquadalaPackMake $mm } 6>&1 | ForEach-Object { "$_" })
        $why = $script:SquadalaPackWhy
        Remove-Item -LiteralPath 'Env:FAKE_PACK_FATAL' -ErrorAction SilentlyContinue
        [System.IO.File]::WriteAllText($partFile, $partWas)
        Check (-not $script:i6ok -and ($out -match 'could not be made \(it crashed: 0xC0000409, fail-fast') -and $why -like 'the make failed: it crashed (0xC0000409, fail-fast*; it said: Fatal Python error: Aborted @ bfres.py:120 in read') "i6 crashed make: named a crash, with the fatal line and its newest frame [$why]"
        Check ((Read-Text $failFile) -match '(?s)^why: the make failed: it crashed \(0xC0000409.*make\.err \(last \d+ lines\):.*Fatal Python error: Aborted.*bfres\.py", line 120.*make\.out \(last \d+ lines\):.*voices:') 'i6 crashed make: its own last lines kept in logs\pack-make-failed.txt (why, make.err, make.out)'
        Check ((Get-SquadalaPackCrashWords 3) -eq '' -and (Get-SquadalaPackCrashWords 1) -eq '' -and (Get-SquadalaPackCrashWords -1073741819) -like '0xC0000005, access violation*' -and (Get-SquadalaPackCrashWords 3221225725) -like '0xC00000FD, stack overflow*') 'crash words: a tool''s own exit is no crash; NTSTATUS codes named (Int32 or UInt32)'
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
        # (c) design-pack-parts-0144 phase 5: no whole pack is kept or put back any more (pack-variants removed); the old
        # kept packs are removed at the next start, and a pack switched in leaves nothing in variants.
        New-Item -ItemType Directory -Force -Path (Join-Path $pp.Variants 'abc\coop-puppet') | Out-Null
        Write-File (Join-Path $pp.Variants 'abc\key.txt') 'tool=x'
        Write-File (Join-Path $pp.Mod 'coop_puppet.json') '{"old": 2}'   # (stale: Test-KitPuppetPackStale)
        $realGame = ${function:Test-SquadalaGameRunning}
        function Test-SquadalaGameRunning { return $true }
        try { $out = @(& { $script:i6m4 = Start-SquadalaPackMake $pkit $sqh $prof '' } 6>&1 | ForEach-Object { "$_" }) }
        finally { ${function:Test-SquadalaGameRunning} = $realGame }
        Check (-not (Test-Path -LiteralPath $pp.Variants) -and ($out -match 'kept from before \(pack\\variants\) are removed') -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -eq '{"old": 2}') "p5 variants: the kept whole packs removed, the pack in place untouched [$($out -join ' / ')]"
        # (d) A make that ends with no game but a held file in the pack in place: the new pack is kept "ready", not lost.
        $hold = [System.IO.File]::Open((Join-Path $pp.Mod 'coop_puppet.json'), 'Open', 'Read', 'Read')
        try { $out = @(& { $mm = Start-SquadalaPackMake $pkit $sqh $prof $game -Force; $script:i6ok = Wait-SquadalaPackMake $mm } 6>&1 | ForEach-Object { "$_" }) } finally { $hold.Dispose() }
        Check (-not $script:i6ok -and ($out -match 'could not be put in place yet.*pack from before') -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -eq '{"old": 2}' -and (Test-Path -LiteralPath (Join-Path $pp.New 'coop_puppet.json')) -and (Read-Text $pp.Note) -match '^ready') "i6 round 2: made, held file -> kept ready for the next start [$($out -join ' / ')]"
        $line = Stop-SquadalaPackLeftover $pp $pkit
        Check ($line -match 'in place now' -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -match '^\{"made"' -and -not (Test-Path -LiteralPath $pp.New)) "i6 round 2: the next start puts it in [$line]"
        Check (-not (Test-Path -LiteralPath $pp.Variants)) 'p5 variants: a pack switched in keeps no whole pack aside'
        # design-pack-parts-0144 phase 4: REFRESH. The tool's plan says the pack in place can be played: the make runs in a
        # process of its own (it holds make.txt), the start goes on with the pack in place, a start while it runs makes none
        # over it, and the next start after it puts the new one in. WAIT (another format): made beside the build as before.
        $pFor = { param($s) $u = [DateTime]::UtcNow.AddSeconds(40); while (-not (& $s) -and [DateTime]::UtcNow -lt $u) { Start-Sleep -Milliseconds 200 } }
        Write-File (Join-Path $pp.Mod 'coop_puppet.json') '{"old": 3}'   # (stale: made without sounds)
        $env:FAKE_PACK_PLAN = '{"answer": "refresh", "make": 2, "of": 9, "seconds": 150}'; $env:FAKE_PACK_SLEEP = '6'; $env:FAKE_PACK_EXIT = '0'
        $out = @(& { $script:p4m = Start-SquadalaPackMake $pkit $sqh $prof $game } 6>&1 | ForEach-Object { "$_" })
        Check ($null -eq $script:p4m -and ($out -match '2 of 9 parts are being made again beside the game \(about 3 min\)') -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -eq '{"old": 3}') "p4 refresh: no wait, the pack in place untouched [$($out -join ' / ')]"
        & $pFor { Test-SquadalaPackMakeHeld $pp }
        Check (Test-SquadalaPackMakeHeld $pp) 'p4 refresh: the make holds make.txt while it runs'
        $out = @(& { $script:p4m = Start-SquadalaPackMake $pkit $sqh $prof $game } 6>&1 | ForEach-Object { "$_" })
        Check ($null -eq $script:p4m -and ($out -match 'still being made beside the game') -and (Test-SquadalaPackMakeHeld $pp)) "p4 refresh: a start while it runs makes none over it, never stops it [$($out -join ' / ')]"
        & $pFor { (Test-SquadalaPackReady $pp) -and -not (Test-SquadalaPackMakeHeld $pp) }
        Check ((Test-SquadalaPackReady $pp) -and -not (Test-SquadalaPackMakeHeld $pp) -and (Read-Text $pp.Out) -match 'voices:') 'p4 refresh: the make ends "ready", its lines in make.out'
        $line = Stop-SquadalaPackLeftover $pp $pkit
        Check ($line -match 'in place now' -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -match '^\{"made"' -and -not (Test-Path -LiteralPath $pp.New)) "p4 refresh: the next start puts it in before the build [$line]"
        Write-File (Join-Path $pp.Mod 'coop_puppet.json') '{"old": 4}'
        $env:FAKE_PACK_EXIT = '3'; $env:FAKE_PACK_SLEEP = '0'
        [void](& { Start-SquadalaPackMake $pkit $sqh $prof $game } 6>&1)
        & $pFor { "$(Get-Content -LiteralPath $pp.Note -TotalCount 1 -ErrorAction SilentlyContinue)".Trim() -eq 'failed' -and -not (Test-SquadalaPackMakeHeld $pp) }
        $line = Stop-SquadalaPackLeftover $pp $pkit
        Check ($line -match 'could not be made' -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -eq '{"old": 4}' -and -not (Test-Path -LiteralPath $pp.Note)) "p4 refresh failed: the pack in place stays, the next start says so [$line]"
        $env:FAKE_PACK_EXIT = '0'; $env:FAKE_PACK_PLAN = '{"answer": "wait", "why": "format"}'
        $out = @(& { $mm = Start-SquadalaPackMake $pkit $sqh $prof $game; $script:i6ok = Wait-SquadalaPackMake $mm } 6>&1 | ForEach-Object { "$_" })
        Check ($script:i6ok -and ($out -match 'Making the puppet pack beside the game build') -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -match '^\{"made"') "p4 wait (another format): made beside the build and waited for [$($out -join ' / ')]"
        Remove-Item -LiteralPath 'Env:FAKE_PACK_PLAN' -ErrorAction SilentlyContinue
        # fix-merge-pack-gone-0143 (row 1098): a game's start merge holds merge_tables.py merge_lock from its first read of
        # the pack to its last; the kit's swaps take the same lock. (a) The same lock file as the Python's (FNV-1a 64 of the
        # lower-case path; merge_tables.fnv64_bytes(os.path.normcase(r'C:\X\Mods')) = 1279afeda87c5535).
        Check ((Split-Path -Leaf (Get-KitMergeLockPath 'C:\X\Mods')) -eq 'coop-merge-1279afeda87c5535.lock') "0143 merge lock: merge_tables.py's lock file [$(Get-KitMergeLockPath 'C:\X\Mods')]"
        Check ((Get-KitModsRootOf (Join-Path $prof 'mods\coop-puppet')) -eq (Join-Path $prof 'mods') -and (Get-KitModsRootOf 'C:\g\mods\contents\0400486024DEC000\coop-puppet') -eq 'C:\g\mods') '0143 merge lock: the mods folder of a v4 and a v3 pack'
        # (b) A whole pack waits ready while a game merges this profile's mods: nothing moves, it says it waits; the next
        # start after the merge puts it in.
        Write-File (Join-Path $pp.New 'coop_puppet.json') '{"made": 9}'
        [System.IO.File]::WriteAllText($pp.Note, ('ready{1}{0}{1}' -f $pp.New, [char]10))
        $before = Read-Text (Join-Path $pp.Mod 'coop_puppet.json')
        $held = Enter-KitModsMergeLock (Join-Path $prof 'mods')
        try { $line = Stop-SquadalaPackLeftover $pp $pkit } finally { Exit-KitModsMergeLock $held }
        Check ($held -is [System.IO.FileStream] -and $line -match 'waits; it goes in at the next start' -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -eq $before -and (Read-Text (Join-Path $pp.New 'coop_puppet.json')) -eq '{"made": 9}' -and (Read-Text $pp.Note) -match '^ready') "0143: a game merging -> the pack in place and the ready one untouched [$line]"
        $line = Stop-SquadalaPackLeftover $pp $pkit
        Check ($line -match 'in place now' -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -eq '{"made": 9}' -and -not (Test-Path -LiteralPath $pp.New)) "0143: the merge over -> the next start puts it in [$line]"
        # (c) A pack refused once in place ($Accept, Restore-KitPuppetPack's check) goes back where it came from and the
        # pack before back in: never a start with no pack when one was in place (was: the pack in mods deleted).
        $sw = Join-Path $prof 'sw-0143'
        Write-File (Join-Path $sw 'coop-puppet\coop_puppet.json') '{"kept": 1}'
        $ok = Switch-KitPuppetPack $pkit $pp.Mod (Join-Path $sw 'coop-puppet') $pp.Variants { $false }
        Check (-not $ok -and $script:KitPackSwitchRejected -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -eq '{"made": 9}' -and (Read-Text (Join-Path $sw 'coop-puppet\coop_puppet.json')) -eq '{"kept": 1}' -and -not (Test-Path -LiteralPath (Join-Path $prof 'mods\_coop-puppet.old'))) '0143: a swap refused once in place -> both packs back where they were'
        $held = Enter-KitModsMergeLock (Join-Path $prof 'mods')
        try { $ok = Switch-KitPuppetPack $pkit $pp.Mod (Join-Path $sw 'coop-puppet') $pp.Variants; $merging = $script:KitPackSwitchMerging } finally { Exit-KitModsMergeLock $held }
        Check (-not $ok -and $merging -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -eq '{"made": 9}') '0143: a swap while a game merges -> refused whole, nothing moved'
        Remove-Item -LiteralPath $sw -Recurse -Force
        # 5. fix-pack-waits-game-running-0142 (rows 818/820): only a game of THIS Squadala home holds the pack. (a) A plain
        # Longshot game of another install runs, no pack in place: the pack is made and in place at this start, no wait.
        $ours = Join-Path $sqh 'longshot-4.1.0\builds\abc\longshot-game.exe'
        $script:SquadalaGamePaths = @('C:\Games\Longshot\builds\def\longshot-game.exe')
        Remove-Item -LiteralPath $pp.Mod -Recurse -Force
        try { $out = @(& { $mm = Start-SquadalaPackMake $pkit $sqh $prof $game -Force; $script:i6ok = Wait-SquadalaPackMake $mm } 6>&1 | ForEach-Object { "$_" }) }
        finally { $script:SquadalaGamePaths = $null }
        Check ($script:i6ok -and (Read-Text (Join-Path $pp.Mod 'coop_puppet.json')) -match '^\{"made"' -and -not (Test-Path -LiteralPath $pp.New) -and -not (Test-Path -LiteralPath $pp.Note) -and -not ($out -match 'goes in at the next start')) "0142: a foreign game + no pack in place -> the pack in place this start [$($out -join ' / ')]"
        # (b) The same foreign game with a pack in place: not ours, it holds nothing of it.
        $script:SquadalaGamePaths = @('C:\Games\Longshot\builds\def\longshot-game.exe')
        $foreign = Test-SquadalaGameRunning $pp
        # (c) This home's game running, no pack in place: nothing to hold, the new pack goes in at once.
        $script:SquadalaGamePaths = @($ours)
        $oursHeld = Test-SquadalaGameRunning $pp
        $moved = Join-Path $prof 'mods\_moved-for-test'
        Rename-Item -LiteralPath $pp.Mod -NewName '_moved-for-test'
        $oursNone = Test-SquadalaGameRunning $pp
        Rename-Item -LiteralPath $moved -NewName 'coop-puppet'
        $script:SquadalaGamePaths = $null
        Check (-not $foreign -and $oursHeld -and -not $oursNone) "0142: the wait rule asks only this home's games, only with a pack in place (foreign $foreign, ours $oursHeld, ours+none $oursNone)"
        # (d) This home's game running + a pack in place: the new one waits, the next start with no game puts it in.
        $script:SquadalaGamePaths = @($ours)
        try { $out = @(& { $mm = Start-SquadalaPackMake $pkit $sqh $prof $game -Force; $script:i6ok = Wait-SquadalaPackMake $mm } 6>&1 | ForEach-Object { "$_" }) }
        finally { $script:SquadalaGamePaths = $null }
        $waits = (Read-Text $pp.Note) -match '^ready' -and (Test-Path -LiteralPath (Join-Path $pp.New 'coop_puppet.json'))
        $line = Stop-SquadalaPackLeftover $pp $pkit
        Check ($waits -and $line -match 'in place now' -and -not (Test-Path -LiteralPath $pp.New) -and -not (Test-Path -LiteralPath $pp.Note)) "0142: this home's game + a pack in place -> waits, the next start puts it in [$line]"
        # 4. The lock is let go at every end: a maker in another window gets it now.
        $l2 = Start-Process powershell.exe -ArgumentList (Join-SquadalaArgs @('-NoProfile', '-Command', ". '$($scripts.Replace("'", "''"))\kit-paths.ps1'; . '$($scripts.Replace("'", "''"))\puppet-pack.ps1'; if (Enter-SquadalaPackLock '$($sqh.Replace("'", "''"))') { exit 0 } else { exit 5 }")) -WindowStyle Hidden -PassThru -Wait
        Check ($l2.ExitCode -eq 0) "i6 lock: let go after the make, another window gets it (exit $($l2.ExitCode))"
        $script:SquadalaPackPython = ''
    }

    # CHANGES 2: the pack's Python downloaded into a python\ that is there without python.exe (a half delete, an
    # antivirus quarantine) replaces that folder, not lands inside it; a failed unpack leaves no python.new.
    # The kit's hookshot\ text files as make_kit_hookshot.ps1 stages them (its own Copy-Text lines, from the repo's
    # kit\hookshot): no stand-in PIN (fix-kit-pin-missing-no-pack-0144: the 0.15.0 kit has none, and the Python's download
    # took Longshot's repo from PIN alone, so every player without a Python got no pack).
    $dkit = Join-Path $packRoot 'dkit'
    $dsq = Join-Path $packRoot 'dhome'
    $mkHs = @([regex]::Matches((Read-Text (Join-Path $PSScriptRoot '..\make_kit_hookshot.ps1')), 'Copy-Text \(Join-Path \$src ''hookshot\\([^'']+)''\) \(Join-Path \$hsKit ''([^'']+)''\)'))
    foreach ($m in $mkHs) { Write-File (Join-Path $dkit "hookshot\$($m.Groups[2].Value)") (Read-Text (Join-Path $release "kit\hookshot\$($m.Groups[1].Value)")) }
    $kitHs = @(Get-ChildItem -LiteralPath (Join-Path $dkit 'hookshot') -File | ForEach-Object Name)
    Check (($kitHs -contains 'TOOLS.txt') -and ($kitHs -notcontains 'PIN')) "pin-missing: the made kit's hookshot\ has TOOLS.txt and no PIN [$($kitHs -join ', ')]"
    $lsRepo = (Read-SquadalaPackKeys (Join-Path $release '..\..\hookshot\PIN')).repo
    $lsRel = (Read-SquadalaPackKeys (Join-Path $dkit 'hookshot\TOOLS.txt')).release
    $script:i6urls = @()
    $zsrc = Join-Path $packRoot 'zsrc'
    Write-File (Join-Path $zsrc 'python.exe') 'fake python'
    $goodZip = Join-Path $packRoot 'good.zip'
    Compress-Archive -Path (Join-Path $zsrc 'python.exe') -DestinationPath $goodZip -Force
    $badZip = Join-Path $packRoot 'bad.zip'
    Write-File $badZip 'not a zip'
    $script:i6zip = $goodZip
    $realDl = ${function:Get-KitDownload}
    function Get-KitDownload($Urls, [string]$Out, [string]$Sha, $Mirrors) {
        $script:i6urls += @($Urls)
        if ($Out -like '*.lock') { Write-File $Out "tool python 3.12 windows-x64 $('b' * 64) x x - https://example.invalid/python.zip`n" }
        else { Copy-Item -LiteralPath $script:i6zip -Destination $Out -Force }
        return ''
    }
    try {
        $script:SquadalaPackPython = ''
        Write-File (Join-Path $dsq 'python\Lib\left.txt') 'left from a half delete'
        $got = Get-SquadalaPackPython $dkit $dsq 6>$null
        Check ($got -eq (Join-Path $dsq 'python\python.exe') -and (Test-Path -LiteralPath $got) -and -not (Test-Path -LiteralPath (Join-Path $dsq 'python\python.new')) -and -not (Test-Path -LiteralPath (Join-Path $dsq 'python.new')) -and -not (Test-Path -LiteralPath (Join-Path $dsq 'python.old')) -and -not (Test-Path -LiteralPath (Join-Path $dsq 'python\Lib\left.txt'))) "i6 python: a python\ without python.exe is replaced, not entered [$got]"
        Check ($lsRepo -match '^https://' -and @($script:i6urls)[0] -eq "$lsRepo/releases/download/$lsRel/tools.lock") "pin-missing: the made kit (no PIN) downloads tools.lock from hookshot/PIN's repo [$(@($script:i6urls)[0])]"
        Remove-Item -LiteralPath (Join-Path $dsq 'python\python.exe') -Force
        $script:i6zip = $badZip
        $ErrorActionPreference = 'Continue'
        $got = Get-SquadalaPackPython $dkit $dsq 6>$null 2>$null
        $ErrorActionPreference = 'Stop'
        Check ($got -eq '' -and -not (Test-Path -LiteralPath (Join-Path $dsq 'python.new')) -and (Test-Path -LiteralPath (Join-Path $dsq 'python'))) "i6 python: a failed unpack leaves no python.new and the folder there as it was [$got]"
        # A kit updated in place from before TOOLS.txt had repo= (its PIN still there): PIN's repo. Neither: '' and SAID.
        $script:i6zip = $goodZip
        $okit = Join-Path $packRoot 'okit'
        Write-File (Join-Path $okit 'hookshot\TOOLS.txt') "release=tools-test`nlock_sha256=$('a' * 64)`n"
        Write-File (Join-Path $okit 'hookshot\PIN') "repo=https://example.invalid/longshot`n"
        $script:i6urls = @()
        $got = Get-SquadalaPackPython $okit (Join-Path $packRoot 'ohome') 6>$null
        Check ($got -and @($script:i6urls)[0] -eq 'https://example.invalid/longshot/releases/download/tools-test/tools.lock') "pin-missing: TOOLS.txt without repo= falls back on the kit's PIN [$(@($script:i6urls)[0])]"
        Remove-Item -LiteralPath (Join-Path $okit 'hookshot\PIN') -Force
        $script:i6urls = @()
        $said = @(& { Get-SquadalaPackPython $okit (Join-Path $packRoot 'nhome') } 6>&1 | ForEach-Object { "$_" })
        Check (@($script:i6urls).Count -eq 0 -and $said[-1] -eq '' -and ($said -join '|') -match 'TOOLS\.txt has no repo=') "pin-missing: no repo= and no PIN -> '' and the line says why [$($said -join '|')]"
        # fix-pack-python-why-0152: every '' keeps its reason for the why line.
        $why = Get-SquadalaPackPythonWhy (Join-Path $packRoot 'nhome') $okit
        Check ($why -match "TOOLS\.txt has no repo=" -and -not $why.Contains($okit)) "python-why: a kit without repo= [$why]"
        $wkit = Join-Path $packRoot 'wkit'
        $wh = Join-Path $packRoot 'whome'
        Write-File (Join-Path $wkit 'hookshot\TOOLS.txt') "repo=https://example.invalid/longshot`nrelease=tools-test`nlock_sha256=$('a' * 64)`n"
        function Get-KitDownload($Urls, [string]$Out, [string]$Sha, $Mirrors) { return "one.invalid: $('x' * 300); two.invalid: the connection was closed" }
        $got = Get-SquadalaPackPython $wkit $wh 6>$null
        $why = Get-SquadalaPackPythonWhy $wh $wkit
        Check ($got -eq '' -and $why.Length -le 200 -and $why -match '^its tools\.lock download failed: one\.invalid: x+\.\.\.; two\.invalid: the connection') "python-why: a failed download, both hosts in one short line [$why]"
        function Get-KitDownload($Urls, [string]$Out, [string]$Sha, $Mirrors) { Write-File $Out "tool python 3.12 linux-x86_64 $('b' * 64) x x - https://example.invalid/python.zip`n"; return '' }
        $got = Get-SquadalaPackPython $wkit $wh 6>$null
        $why = Get-SquadalaPackPythonWhy $wh $wkit
        Check ($got -eq '' -and $why -match 'names no Python for windows-x64') "python-why: no line for this PC [$why]"
        function Get-KitDownload($Urls, [string]$Out, [string]$Sha, $Mirrors) {
            if ($Out -like '*.lock') { Write-File $Out "tool python 3.12 windows-x64 $('b' * 64) x x - https://example.invalid/python.zip`n" }
            else { Copy-Item -LiteralPath $badZip -Destination $Out -Force }
            return ''
        }
        $got = Get-SquadalaPackPython $wkit $wh 6>$null
        $why = Get-SquadalaPackPythonWhy $wh $wkit
        Check ($got -eq '' -and $why -match '^it could not be unpacked: .*not a readable zip' -and -not $why.Contains($wh)) "python-why: a failed unpack [$why]"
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
public static class FakePy {
    // (never an unhandled exception: it would raise a Windows crash dialog that keeps the process alive; rc-kit-0141-2)
    public static int Main(string[] a) {
        try { return Run(a); }
        catch (Exception e) { Console.Error.WriteLine("fake python: " + e.GetType().Name + ": " + e.Message); return 97; }
    }
    static int Run(string[] a) {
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
# owner5c symptom 2: the v4 start puts your own tunic files into the profile's co-op pack (Set-SquadalaSelfTunic), as
# the 0.13 start's Use-KitPuppetPack: without the own tile the game's start merge leaves Character Select's Link models
# on the game's shared tunic and your colour never shows on your own Link.
$stRoot = Join-Path ([System.IO.Path]::GetTempPath()) ('sq-selftunic-' + [guid]::NewGuid().ToString('N'))
try {
    $stProfile = Join-Path $stRoot 'profile'
    $stPack = Join-Path $stProfile 'mods\coop-puppet'
    $stTile = Join-Path $stPack 'romfs\Tex\Angin_Tile_S_Alb.bntx.zs'
    $savedColor = $env:LICHII_COOP_COLOR; $savedSelf = $env:LICHII_COOP_SELF_TUNIC; $savedTunics = $env:LICHII_COOP_TUNICS
    Remove-Item env:LICHII_COOP_TUNICS -ErrorAction SilentlyContinue
    $env:LICHII_COOP_SELF_TUNIC = 'stale'
    Check ((Set-SquadalaSelfTunic $stProfile -Quiet) -eq '' -and -not $env:LICHII_COOP_SELF_TUNIC) 'self tunic v4: no pack in the profile: nothing, the switch cleared'
    Write-File (Join-Path $stPack 'coop_self\green.Angin_Tile_S_Alb.bntx.zs') 'GREENS'
    Write-File (Join-Path $stPack 'coop_self\red.Angin_Tile_S_Alb.bntx.zs') 'REDS'
    Write-File (Join-Path $stPack 'coop_look\green.bin') 'LOOK'
    Write-File (Join-Path $stPack 'coop_puppet.json') ('{"tunics":{"green":"x","red":"y"},"look_files":{"green":"coop_look/green.bin"},' +
        '"self_files":{"green":{"Tex/Angin_Tile_S_Alb.bntx.zs":"coop_self/green.Angin_Tile_S_Alb.bntx.zs"},' +
        '"red":{"Tex/Angin_Tile_S_Alb.bntx.zs":"coop_self/red.Angin_Tile_S_Alb.bntx.zs"}}}')
    $env:LICHII_COOP_COLOR = 'red'
    Check ((Set-SquadalaSelfTunic $stProfile -Quiet) -eq 'green' -and (Read-Text $stTile) -eq 'GREENS' -and $env:LICHII_COOP_SELF_TUNIC -eq 'green') 'self tunic v4: the pack paints: green''s own tile put in whatever the colour, LICHII_COOP_SELF_TUNIC green'
    Remove-Item -LiteralPath (Join-Path $stPack 'coop_look\green.bin')
    Check ((Set-SquadalaSelfTunic $stProfile -Quiet) -eq 'red' -and (Read-Text $stTile) -eq 'REDS') 'self tunic v4: an older pack (no green.bin): your colour''s tile'
    $env:LICHII_COOP_COLOR = $savedColor; $env:LICHII_COOP_SELF_TUNIC = $savedSelf; $env:LICHII_COOP_TUNICS = $savedTunics
} finally { Remove-Item -LiteralPath $stRoot -Recurse -Force -ErrorAction SilentlyContinue }
# review-owner5c-u5 (1): a make that ends DURING the build is switched in by Invoke-SquadalaBuilder's
# Update-SquadalaPackMake (Done set there); the own tunic files go in after the build whenever a make ran, not only
# when it still ran after the build. Checked on the start's code: after the build, a Set-SquadalaSelfTunic call guarded
# by $pack alone, not inside the "$pack -and -not $pack.Done" wait block.
$stAst = [System.Management.Automation.Language.Parser]::ParseFile((Join-Path $scripts 'longshot-install.ps1'), [ref]$null, [ref]$null)
$stFn = $stAst.Find({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'Invoke-SquadalaV4Start' }, $true)
$stBuild = $stFn.Body.Find({ param($n) $n -is [System.Management.Automation.Language.CommandAst] -and $n.GetCommandName() -eq 'Invoke-SquadalaBuilder' }, $true)
$stAfter = @($stFn.Body.FindAll({ param($n) $n -is [System.Management.Automation.Language.CommandAst] -and $n.GetCommandName() -eq 'Set-SquadalaSelfTunic' -and $n.Extent.StartOffset -gt $stBuild.Extent.StartOffset }, $true))
$stGuards = @($stAfter | ForEach-Object {
    $p = $_.Parent; while ($p -and -not ($p -is [System.Management.Automation.Language.IfStatementAst])) { $p = $p.Parent }
    if ($p) { $p.Clauses[0].Item1.Extent.Text.Trim() } else { '' } })
Check ($stAfter.Count -ge 1 -and ($stGuards -contains '$pack') -and -not ($stGuards | Where-Object { $_ -match 'Done' })) 'self tunic v4: after the build whenever a make ran (also a make that ended during the build, Done already)'
# --- fix-shader-prepare-retry: a shader preparation that stopped is tried once more, never in a loop ----------------
$srRoot = Join-Path ([System.IO.Path]::GetTempPath()) ("squadala-sr-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
try {
    $g = Join-Path $srRoot 'game'
    $fk = Join-Path $g 'cache\longshot_prepare_failed_key.txt'
    $sk = Join-Path $g 'cache\longshot_prepare_skipped'
    New-Item -ItemType Directory -Force -Path (Join-Path $g 'cache') | Out-Null
    $r = Get-SquadalaShaderRetry $g ''
    Check ($r.Action -eq 'none' -and -not $r.Lines) 'shader retry: a prepared game: nothing said, nothing done'
    $r = Get-SquadalaShaderRetry '' ''
    Check ($r.Action -eq 'none') 'shader retry: no game folder yet: nothing'
    Write-File $fk "key-1`n"; Write-File $sk ''
    $r = Get-SquadalaShaderRetry $g '' -Restart
    Check ($r.Action -eq 'later' -and (Test-Path $fk) -and ($r.Lines -join ' ') -match 'next start') 'shader retry: a restart from the game: not tried, the note kept'
    $r = Get-SquadalaShaderRetry $g ''
    Check ($r.Action -eq 'retry' -and $r.Key -eq 'key-1' -and -not (Test-Path $fk) -and (Test-Path $sk)) 'shader retry: a stopped preparation: the failed note removed once (the skipped mark left to Longshot)'
    Check (($r.Lines -join ' ') -match 'stopped' -and ($r.Lines -join ' ') -match 'once more') 'shader retry: one plain line says it'
    Check ((Get-SquadalaShaderRetryResult $g 'retry' 0) -match 'stopped again') 'shader retry: still skipped after the build: said'
    Write-File $fk 'key-1'
    $r = Get-SquadalaShaderRetry $g 'key-1'
    Check ($r.Action -eq 'tried' -and (Test-Path $fk) -and ($r.Lines -join ' ') -match 'not again') 'shader retry: the same key stopped again: not tried again (no loop)'
    Write-File $fk 'key-2'
    $r = Get-SquadalaShaderRetry $g 'key-1'
    Check ($r.Action -eq 'retry' -and -not (Test-Path $fk)) 'shader retry: a new driver key that stopped: tried once for it'
    Remove-Item -LiteralPath $sk -Force
    Check ((Get-SquadalaShaderRetryResult $g 'retry' 0) -match 'prepared again') 'shader retry: prepared after the retry: said'
    Check ((Get-SquadalaShaderRetryResult $g 'retry' 1) -match 'did not finish') 'shader retry: a build that failed: said'
    Check ((Get-SquadalaShaderRetryResult $g 'tried' 0) -eq '') 'shader retry: no retry: no end line'
    Write-File $sk ''
    $r = Get-SquadalaShaderRetry $g 'key-1'
    Check ($r.Action -eq 'builder') 'shader retry: skipped with no failed note: Longshot prepares again itself'
    Write-File $fk '   '
    Check ((Get-SquadalaShaderRetry $g '').Action -eq 'builder') 'shader retry: an empty note counts as none (shaders.rs failed_before)'
} finally {
    Remove-Item -LiteralPath $srRoot -Recurse -Force -ErrorAction SilentlyContinue
}

# --- 16. Owner 12-10 (0.14.1): the .nup found on the PC (kit-paths.ps1 Get-KitNupPlaces / Find-KitGameNups /
# Select-KitGameNup / Find-KitGameNupAnswer) on a fake tree; $chk stands in for dumpcheck.py (header: title + version).
$nfRoot = Join-Path ([System.IO.Path]::GetTempPath()) ('squadala-nupfind-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
try {
    $chk = {
        param($p)
        $t = [System.IO.File]::ReadAllText($p)
        if ($t -like 'GAME*') { return $true }
        if ($t -like 'V100*') { return "- $p holds game data version 100; co-op needs 111 (the updated game)." }
        return "- $p is another game (title 0100000000010000), not 0400486024DEC000."
    }
    $dl = Join-Path $nfRoot 'Downloads'; $desk = Join-Path $nfRoot 'Desktop'; $usb = Join-Path $nfRoot 'usb'
    $never = { $script:readCalls++; return '9' }
    $script:readCalls = 0
    # 0 found: nothing anywhere, a gone place, a drive that is not there
    $free = @([char[]]'QRSTUVWXYZ' | Where-Object { -not (Get-PSDrive -Name "$_" -ErrorAction SilentlyContinue) })[0]
    $o = @(Find-KitGameNupAnswer '' '' $chk 0 @((Join-Path $nfRoot 'none'), "$($free):\nowhere") $never $false 6>&1)
    Check ("$($o[-1])" -eq '' -and (($o -join ' ') -match 'No game file found') -and $script:readCalls -eq 0) "nup find: none (a gone place, a missing drive $($free):) -> '' and said [$($o -join ' | ')]"
    # 1 found, one level down in Downloads; another game, too deep, .nupkg, excluded and dot folders left out
    Write-File (Join-Path $dl 'switch\OoT.nup') 'GAME-1'
    Write-File (Join-Path $dl 'other.nup') 'OTHER'
    Write-File (Join-Path $dl 'a\b\c\deep.nup') 'GAME-deep'
    Write-File (Join-Path $dl 'a\x.nupkg') 'GAME-pkg'
    foreach ($ex in 'Windows', 'Program Files', 'ProgramData', 'AppData', 'node_modules', '.git', '$Recycle.Bin', 'System Volume Information') { Write-File (Join-Path $usb "$ex\Ex.nup") 'GAME-excluded' }
    $places = @($dl, $desk, $usb)
    $o = @(Find-KitGameNupAnswer '' '' $chk 0 $places $never $false 6>&1)
    Check ("$($o[-1])" -eq (Join-Path $dl 'switch\OoT.nup') -and (($o -join ' ') -match 'Found your game file: ') -and $script:readCalls -eq 0) "nup find: one good file -> used and named, nothing asked [$($o -join ' | ')]"
    # several: the same file twice (same size) counts once
    Write-File (Join-Path $desk 'copy of OoT.nup') 'GAME-1'
    Check (@(Find-KitGameNups '' '' $chk $places).Count -eq 1) 'nup find: the same game file in two places counts once'
    Write-File (Join-Path $usb 'games\OoT-new.nup') 'GAME-22'
    $f = @(Find-KitGameNups '' '' $chk $places)
    Check ($f.Count -eq 2 -and $f[0].Path -eq (Join-Path $dl 'switch\OoT.nup') -and $f[1].Path -eq (Join-Path $usb 'games\OoT-new.nup')) "nup find: two different game files, in place order [$(@($f | ForEach-Object { $_.Path }) -join ', ')]"
    Check ((Select-KitGameNup $f 0 { '' } $false 6>$null) -eq $f[0].Path) 'nup pick: Enter alone = number 1'
    Check ((Select-KitGameNup $f 0 { '2' } $false 6>$null) -eq $f[1].Path) 'nup pick: a number takes that one'
    $script:pickAt = 0; $script:picks = @('7', (Join-Path $desk 'copy of OoT.nup'))
    Check ((Select-KitGameNup $f 0 { $script:picks[$script:pickAt]; $script:pickAt++ } $false 6>$null) -eq (Join-Path $desk 'copy of OoT.nup') -and $script:pickAt -eq 2) 'nup pick: a wrong number asked again, a dragged file taken'
    $exeAt = Join-Path $nfRoot 'longshot.exe'; Write-File $exeAt 'MZ'
    $script:picks = @($exeAt, '1'); $script:pickAt = 0
    Check ((Select-KitGameNup $f 0 { $script:picks[$script:pickAt]; $script:pickAt++ } $false 6>$null) -eq $f[0].Path -and $script:pickAt -eq 2) 'nup pick: a dragged file that is no .nup (longshot.exe) asked again'
    $o = @(Select-KitGameNup $f 0 $null $true 6>&1)
    Check ("$($o[-1])" -eq $f[0].Path -and (($o -join ' ') -match 'number 1 is used')) 'nup pick: a window nobody sits at (input redirected) takes number 1 and says so'
    # the remembered file's name wins among several
    $f = @(Find-KitGameNups (Join-Path $nfRoot 'gone\OoT-new.nup') '' $chk $places)
    Check ($f[0].Path -eq (Join-Path $usb 'games\OoT-new.nup')) 'nup find: the remembered name comes first'
    Check ((Find-KitGameNup (Join-Path $nfRoot 'gone\OoT-new.nup') '' $chk $places) -eq (Join-Path $usb 'games\OoT-new.nup') -and (Find-KitGameNup '' '' $chk $places) -eq '') 'nup find (one only): the remembered name, else none of several'
    # wrong version only: dropped, said once in dumpcheck's words
    $vOnly = Join-Path $nfRoot 'vonly'
    Write-File (Join-Path $vOnly 'OoT-v100.nup') 'V100'
    $o = @(Find-KitGameNupAnswer '' '' $chk 0 @($vOnly) $never $false 6>&1)
    Check ("$($o[-1])" -eq '' -and (($o -join ' ') -match 'version 100; co-op needs 111')) "nup find: the only .nup is another version -> not taken, one line why [$($o -join ' | ')]"
    # a cloud placeholder (OneDrive file not on this PC) is never read
    $cloud = Join-Path $nfRoot 'cloud'
    Write-File (Join-Path $cloud 'OoT.nup') 'GAME-cloud'
    [System.IO.File]::SetAttributes((Join-Path $cloud 'OoT.nup'), [System.IO.FileAttributes]::Offline)
    $script:checked = 0
    Check (@(Find-KitGameNups '' '' { param($p) $script:checked++; $true } @($cloud)).Count -eq 0 -and $script:checked -eq 0) 'nup find: a cloud placeholder is skipped unread'
    # a junction loop is never followed
    $loop = Join-Path $nfRoot 'loop'
    Write-File (Join-Path $loop 'in\OoT.nup') 'GAME-loop'
    New-Item -ItemType Junction -Path (Join-Path $loop 'in\back') -Value $loop | Out-Null
    $f = @(Find-KitGameNups '' '' $chk @([pscustomobject]@{ Path = $loop; Depth = 50 }))
    Check ($f.Count -eq 1) "nup find: a junction loop: not followed, the file found once [$($f.Count)]"
    # the time budget: the search stops and keeps what it found
    $script:tick = 0
    $f = @(Find-KitGameNups '' '' $chk $places 3000 { $script:tick += 1000; $script:tick })
    Check ($script:KitNupBudgetHit -and $f.Count -le 1) "nup find: the time budget stops the search (found so far kept) [$($f.Count)]"
    # the places: remembered folder first, the kit, its parent, kits.txt's kits, ..., the game list, the drives last
    $pk = Join-Path $nfRoot 'kits\this-kit'
    $other = Join-Path $nfRoot 'kits2\old-kit'
    Write-File (Join-Path $pk 'emulator\user\config\qt-config.ini') ("[UI]`nPaths\gamedirs\1\path=SDMC`nPaths\gamedirs\4\path=" + ($nfRoot -replace '\\', '/') + "/games`n")
    $savedLad = $env:SQUADALA_LOCALAPPDATA
    $env:SQUADALA_LOCALAPPDATA = Join-Path $nfRoot 'lad'
    Write-File (Join-Path $env:SQUADALA_LOCALAPPDATA 'OoT-Coop\kits.txt') "$other`n"
    try { $pl = @(Get-KitNupPlaces (Join-Path $nfRoot 'gone\OoT.nup') $pk @('Y:\')) } finally { $env:SQUADALA_LOCALAPPDATA = $savedLad }
    $paths = @($pl | ForEach-Object { $_.Path })
    Check ($paths[0] -eq (Join-Path $nfRoot 'gone') -and $paths[1] -eq $pk -and $paths[2] -eq (Join-Path $nfRoot 'kits') -and $paths[3] -eq $other -and $paths[-1] -eq 'Y:\') "nup places: remembered, kit, parent, kits.txt, ..., drives last [$($paths -join ' | ')]"
    Check ([array]::IndexOf($paths, (Join-Path $nfRoot 'games')) -gt 4 -and -not ($paths -contains 'SDMC') -and ($paths -contains [Environment]::GetFolderPath('Desktop'))) 'nup places: the emulator game list (not SDMC), the Desktop'
} finally {
    Get-ChildItem -LiteralPath $nfRoot -Recurse -Force -Attributes ReparsePoint -ErrorAction SilentlyContinue | ForEach-Object { [System.IO.Directory]::Delete($_.FullName) }
    Remove-Item -LiteralPath $nfRoot -Recurse -Force -ErrorAction SilentlyContinue
}

# --- 16b. 0.14.1 (player report 12-10: a fresh .nup ignored while the old one was there): a new .nup beside the stored
# one (kit-paths.ps1 Find-KitNewerNups / Request-KitNewerNup) and Choose Game File (longshot-install.ps1
# Select-SquadalaAnotherGame, Select-KitGameNup -List); $nchk stands in for dumpcheck.py ---
$nnRoot = Join-Path ([System.IO.Path]::GetTempPath()) ('squadala-newer-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
try {
    $script:nchecks = 0
    $nchk = { param($p) $script:nchecks++; if ([System.IO.File]::ReadAllText($p) -match 'GAME') { return $true }; return "- $p is another game (title 0100000000010000), not 0400486024DEC000." }
    $gdir = Join-Path $nnRoot 'games'; $top = Join-Path $nnRoot 'top'; $nkit = Join-Path $top 'Squadala files'
    $nstored = Join-Path $gdir 'OoT.nup'; $note = Join-Path $nnRoot 'home\game-file-answers.txt'
    $at = { param($p, $t, [datetime]$d) Write-File $p "$fakeNup $t"; [System.IO.File]::SetCreationTime($p, $d); [System.IO.File]::SetLastWriteTime($p, $d) }
    & $at $nstored 'GAME-old' ([datetime]'2026-12-01 10:00')
    & $at (Join-Path $gdir 'older.nup') 'GAME-older' ([datetime]'2026-11-01')
    New-Item -ItemType Directory -Force -Path $nkit | Out-Null
    Check (@(Find-KitNewerNups $nstored $nkit $note).Count -eq 0) 'newer nup: nothing new beside the stored file -> none (an older one is not offered)'
    & $at (Join-Path $gdir 'OoT-fresh.nup') 'GAME-new' ([datetime]'2026-12-10 10:00')
    & $at (Join-Path $top 'other.nup') 'OTHER' ([datetime]'2026-12-09')
    & $at (Join-Path $gdir 'sub\deep.nup') 'GAME-deep' ([datetime]'2026-12-11')
    & $at (Join-Path $gdir 'x.nupkg') 'GAME-pkg' ([datetime]'2026-12-11')
    $nf = @(Find-KitNewerNups $nstored $nkit $note | ForEach-Object { $_.FullName })
    Check (($nf -join '|') -eq ((Join-Path $gdir 'OoT-fresh.nup') + '|' + (Join-Path $top 'other.nup'))) "newer nup: beside the stored file and the kit's parent, newest first; no subfolder, no .nupkg [$($nf -join ' | ')]"
    $script:nchecks = 0; $script:reads = 0
    $o = @(Request-KitNewerNup $nstored $nkit $nchk $note 60 $null $true 6>&1)
    Check ("$($o[-1])" -eq '' -and $script:nchecks -eq 0 -and -not (Test-Path -LiteralPath $note)) 'newer nup: a start nobody sits at -> not checked, not asked, nothing remembered'
    $g = Request-KitNewerNup $nstored $nkit $nchk $note 60 { 'y' } $false 6>$null
    Check ($g -eq (Join-Path $gdir 'OoT-fresh.nup') -and -not (Test-Path -LiteralPath $note)) 'newer nup: Y -> the new one, nothing remembered'
    $o = @(Request-KitNewerNup $nstored $nkit $nchk $note 60 { $script:reads++; '' } $false 6>&1)
    $said = ($o | ForEach-Object { "$_" }) -join ' | '
    Check ("$($o[-1])" -eq '' -and $script:reads -eq 1 -and $said -match 'Found another game file: .*OoT-fresh\.nup \(0\.0 GB, 2026-12-10' -and $said -match 'Not asked about that file again') "newer nup: Enter -> kept, said [$said]"
    Check ($said -match 'not the one co-op needs: .*another game' -and $said -notmatch 'other\.nup \(') 'newer nup: another game beside it is named by the check, never offered'
    Check (@(Get-Content -LiteralPath $note).Count -eq 2) 'newer nup: both answers remembered (path, size, date)'
    $script:reads = 0; $script:nchecks = 0
    $g = Request-KitNewerNup $nstored $nkit $nchk $note 60 { $script:reads++; 'y' } $false 6>$null
    Check ($g -eq '' -and $script:reads -eq 0 -and $script:nchecks -eq 0) 'newer nup: the next start asks nothing and checks nothing'
    & $at (Join-Path $gdir 'OoT-fresh.nup') 'GAME-newer' ([datetime]'2026-12-11 09:00')
    Check (@(Find-KitNewerNups $nstored $nkit $note).Count -eq 1) 'newer nup: a file replaced since its answer is new again'
    $cp = Join-Path $gdir 'OoT - Copy.nup'
    Copy-Item -LiteralPath $nstored -Destination $cp
    Check (@(Find-KitNewerNups $nstored $nkit $note | Where-Object { $_.FullName -eq $cp }).Count -eq 1) 'newer nup: a fresh Explorer copy (old write time, new creation time) counts as new'
    Remove-Item -LiteralPath $cp -Force
    $g = Request-KitNewerNup $nstored $nkit $nchk $note 60 { $script:KitLineTimedOut = $true; '' } $false 6>$null
    Check ($g -eq '' -and @(Get-Content -LiteralPath $note).Count -eq 2) 'newer nup: no answer in time -> kept, asked again next start (not remembered)'
    $g = Request-KitNewerNup $nstored $nkit { param($p) '' } $note 60 { 'y' } $false 6>$null
    Check ($g -eq '' -and @(Get-Content -LiteralPath $note).Count -eq 2) 'newer nup: a check that could not run -> not offered, not remembered'
    # Choose Game File: one found is listed too; a dragged file taken; the newer ones beside it noted as answered
    $script:reads = 0
    Check ((Select-KitGameNup @([pscustomobject]@{ Path = $nstored; Size = 1; Date = (Get-Date) }) 0 { $script:reads++; '' } $false -List 6>$null) -eq $nstored -and $script:reads -eq 1) 'nup pick -List: one found is asked about too (Enter = 1)'
    $nhome = Join-Path $nnRoot 'home'
    $older = Join-Path $gdir 'older.nup'
    $o = @(Select-SquadalaAnotherGame $nkit $nhome $nstored { $older } $false $nchk @($gdir) 6>&1)
    $said = ($o | ForEach-Object { "$_" }) -join ' | '
    Check ("$($o[-1])" -eq $older -and $said -match 'Game files \(\.nup\) found on this PC' -and $said -match 'The one you use now') "choose: the PC's list, a file dragged in taken [$said]"
    Check (@(Find-KitNewerNups $older $nkit (Get-SquadalaNupAnswersFile $nhome)).Count -eq 0) 'choose: an older file chosen on purpose -> the newer ones beside it are not asked about next start'
    Check ((Select-SquadalaAnotherGame $nkit $nhome $nstored { '1' } $false $nchk @($gdir) 6>$null) -eq '') 'choose: the one used now picked -> nothing changes'
    $o = @(Select-SquadalaAnotherGame $nkit $nhome $nstored $null $true $nchk @($gdir) 6>&1)
    Check ("$($o[-1])" -eq '' -and (($o -join ' ') -match 'needs a window')) 'choose: a window nobody sits at -> nothing changed, said'
    # the start: no Squadala home or no Python on this PC -> the stored file, nothing asked (as before 0.14.1)
    $script:SquadalaPackPython = ''
    Check ((Resolve-SquadalaGame $nkit $nstored $null 6>$null) -eq $nstored) 'start: no Squadala home -> the stored file as before'
    Check ((Resolve-SquadalaGame $nkit $nstored $null '' $nhome 6>$null) -eq $nstored) 'start: no Python yet -> the stored file, no question'
} finally {
    Remove-Item -LiteralPath $nnRoot -Recurse -Force -ErrorAction SilentlyContinue
}

# fix-update-disk-size-0141: what 0.13 built in the kit and older Squadala versions go after a good build; the player's stay.
$dsRoot = Join-Path ([System.IO.Path]::GetTempPath()) ('sq-disk-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
try {
    $dk = Join-Path $dsRoot 'kit'
    $g = Join-Path $dk 'hookshot\game'
    Write-File (Join-Path $g 'bin\longshot.exe') ('e' * 1000)
    Write-File (Join-Path $g 'bin\image.bin') ('i' * 3000)
    Write-File (Join-Path $g 'bin\user\save\acct\slot_00') 'my save'
    Write-File (Join-Path $g 'shaders\a.bin') ('s' * 500)
    Write-File (Join-Path $g 'romfs\Model\x.bfres') ('r' * 500)
    Write-File (Join-Path $g 'coop.ini') 'name = me'
    Write-File (Join-Path $g 'longshot_options.ini') 'opt'
    Write-File (Join-Path $g 'SDL3.dll.yours') 'mine'
    Write-File (Join-Path $g 'mods\mine\a.txt') 'my mod'
    Write-File (Join-Path $dk 'hookshot\work\gen\a.c') ('w' * 200)
    Write-File (Join-Path $dk 'hookshot\game-variants\k1\image.bin') ('v' * 300)
    Write-File (Join-Path $dk 'hookshot\tools\python\python.exe') 'py'
    Write-File (Join-Path $dk 'hookshot\downloads\ootrr.zip') 'zip'
    Write-File (Join-Path $dsRoot 'game.nup') 'nup'
    # (review: a .nup kept in the game folder and game files hookshot\game-files.txt names there are never removed)
    Write-File (Join-Path $g 'my game.nup') 'nup in game'
    Write-File (Join-Path $g 'bin\other.nup') 'nup in bin'
    Write-File (Join-Path $g 'given\romfs\a.bin') 'given romfs'
    Write-File (Join-Path $g 'given\drop.bin') ('d' * 50)
    Write-File (Join-Path $dk 'hookshot\game-files.txt') ("$(Join-Path $g 'given\romfs')")
    # (a local co-op link into the game: removed as a link, what it points at stays)
    $outside = Join-Path $dsRoot 'outside'
    Write-File (Join-Path $outside 'keep.txt') 'not the kit''s'
    $lp = Join-Path $g 'linkdir'
    cmd /c mklink /J "$lp" "$outside" | Out-Null
    $freed = Remove-SquadalaV3Build $dk
    Check ($freed -eq 5550) "disk: the 0.13 build-made files, work and kept builds counted ($freed bytes)"
    Check ((Read-Text (Join-Path $g 'my game.nup')) -eq 'nup in game' -and (Read-Text (Join-Path $g 'bin\other.nup')) -eq 'nup in bin' -and (Read-Text (Join-Path $g 'given\romfs\a.bin')) -eq 'given romfs' -and -not (Test-Path (Join-Path $g 'given\drop.bin'))) 'disk: a .nup in the game folder and the game files game-files.txt names stay'
    Check (-not (Test-Path (Join-Path $g 'bin\image.bin')) -and -not (Test-Path (Join-Path $g 'bin\longshot.exe')) -and -not (Test-Path (Join-Path $g 'shaders')) -and -not (Test-Path (Join-Path $g 'romfs'))) 'disk: the 0.13 game''s build-made files removed'
    Check ((Read-Text (Join-Path $g 'bin\user\save\acct\slot_00')) -eq 'my save' -and (Read-Text (Join-Path $g 'coop.ini')) -eq 'name = me' -and (Test-Path (Join-Path $g 'longshot_options.ini')) -and (Test-Path (Join-Path $g 'SDL3.dll.yours')) -and (Test-Path (Join-Path $g 'mods\mine\a.txt'))) 'disk: saves, coop.ini, options, own files and mods stay'
    Check (-not (Test-Path (Join-Path $dk 'hookshot\work')) -and -not (Test-Path (Join-Path $dk 'hookshot\game-variants'))) 'disk: hookshot\work and game-variants removed'
    Check ((Test-Path (Join-Path $dk 'hookshot\tools\python\python.exe')) -and (Test-Path (Join-Path $dk 'hookshot\downloads\ootrr.zip')) -and (Test-Path (Join-Path $dsRoot 'game.nup'))) 'disk: tools\, downloads\ and the .nup never touched'
    Check (-not (Test-Path $lp) -and (Read-Text (Join-Path $outside 'keep.txt')) -eq 'not the kit''s') 'disk: a junction is removed as a link only'
    Check ((Remove-SquadalaV3Build $dk) -eq 0) 'disk: a second start removes nothing more'
    # (a game folder game-folder.txt puts elsewhere is not touched)
    $dk2 = Join-Path $dsRoot 'kit2'
    $og = Join-Path $dsRoot 'elsewhere\game'
    Write-File (Join-Path $og 'bin\image.bin') 'i'
    Write-File (Join-Path $dk2 'hookshot\game-folder.txt') $og
    Write-File (Join-Path $dk2 'hookshot\game\bin\image.bin') 'stale'
    [void](Remove-SquadalaV3Build $dk2)
    Check ((Test-Path (Join-Path $og 'bin\image.bin'))) 'disk: a game folder outside the kit (-Out) is not touched'
    # (older Squadala versions)
    $sqh = Join-Path $dsRoot 'sq'
    Write-File (Join-Path $sqh 'longshot-4.1.0\Longshot.exe') ('a' * 100)
    Write-File (Join-Path $sqh 'longshot-4.1.0\builds\b\data\image.bin') ('b' * 400)
    Write-File (Join-Path $sqh 'longshot-4.2.0\Longshot.exe') 'new'
    Write-File (Join-Path $sqh 'profile\saves\save\acct\slot_00') 'v4 save'
    Write-File (Join-Path $sqh 'python\python.exe') 'py'
    Check ((Remove-SquadalaOldVersions $sqh (Join-Path $sqh 'longshot-4.1.0-missing')) -eq 0 -and (Test-Path (Join-Path $sqh 'longshot-4.1.0'))) 'disk: no program in the version folder: nothing removed'
    $freed = Remove-SquadalaOldVersions $sqh (Join-Path $sqh 'longshot-4.2.0')
    Check ($freed -eq 500 -and -not (Test-Path (Join-Path $sqh 'longshot-4.1.0')) -and (Test-Path (Join-Path $sqh 'longshot-4.2.0\Longshot.exe'))) 'disk: the older version folder removed, the current stays'
    Check ((Test-Path (Join-Path $sqh 'profile\saves\save\acct\slot_00')) -and (Test-Path (Join-Path $sqh 'python\python.exe'))) 'disk: profile and Python in Squadala home stay'
    Check ((Get-SquadalaFreedWords 0 0) -eq '' -and (Get-SquadalaFreedWords (35GB) 0) -match '35\.0 GB' -and (Get-SquadalaFreedWords 0 (2GB)) -match 'older Longshot') 'disk: the start''s line'
} finally {
    Remove-Item -LiteralPath $dsRoot -Recurse -Force -ErrorAction SilentlyContinue
}

# --- 17. Squadala's home follows the Longshot / kit drive (fix-disk-path-follows-longshot-0142) ---
# (two fake drives: paths under $hp\E\ are drive E:, the rest C:, %LOCALAPPDATA% on C:)
$hp = Join-Path ([System.IO.Path]::GetTempPath()) ("sq-place-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$realDrive = (Get-Item function:Get-SquadalaDriveOf).ScriptBlock; $realTop = $null
$hadLad = $env:LOCALAPPDATA; $hadHome = $env:SQUADALA_HOME; $hadSqLad = $env:SQUADALA_LOCALAPPDATA
try {
    $eRoot = Join-Path $hp 'E'
    function Get-SquadalaDriveOf([string]$Path) {
        if (-not $Path) { return '' }
        $f = [System.IO.Path]::GetFullPath($Path)
        if ($f.StartsWith($eRoot, [StringComparison]::OrdinalIgnoreCase)) { return 'E:' }
        return 'C:'
    }
    $realTop = (Get-Item function:Get-SquadalaDriveTop).ScriptBlock
    function Get-SquadalaDriveTop([string]$Path) { if ((Get-SquadalaDriveOf $Path) -eq 'E:') { return $eRoot } return (Join-Path $hp 'C') }
    $env:LOCALAPPDATA = Join-Path $hp 'C\lad'
    $env:SQUADALA_LOCALAPPDATA = $env:LOCALAPPDATA
    New-Item -ItemType Directory -Force -Path $env:LOCALAPPDATA | Out-Null
    Remove-Item Env:\SQUADALA_HOME -ErrorAction SilentlyContinue
    $script:SquadalaTestFree = @{ 'C:' = 1GB; 'E:' = 900GB }
    $def = Join-Path $env:LOCALAPPDATA 'Squadala'
    Check ((Get-SquadalaHome) -eq $def) 'place: no pointer: %LOCALAPPDATA%\Squadala'
    $kitC = Join-Path $hp 'C\Downloads\Squadala\Squadala files'
    $kitE = Join-Path $eRoot 'Games\Squadala\Squadala files'
    $lsE = Join-Path $eRoot 'Games\Longshot\data\versions\4.1.0'
    $cacheE = Join-Path $eRoot 'Games\Longshot\cache\longshot-builder'
    Write-File (Join-Path $cacheE 'work\x') 'warm'
    $baseE = [pscustomobject]@{ Version = $lsE; Cache = $cacheE }
    $p = Select-SquadalaHomePlace $kitC $baseE $def
    Check ($p -and $p.Home -eq (Join-Path $eRoot 'Games\Squadala-data') -and $p.Drive -eq 'E:' -and $p.Why -match 'cache') 'place: Longshot (cache) on E:, kit on C: -> E:\..\Squadala-data beside the Longshot folder'
    $p = Select-SquadalaHomePlace $kitE $null $def
    Check ($p -and $p.Home -eq (Join-Path $eRoot 'Games\Squadala-data') -and $p.Why -match 'Squadala folder') 'place: no Longshot, kit on E: -> beside the kit'
    Check ($null -eq (Select-SquadalaHomePlace $kitC $null $def)) 'place: no Longshot, kit on C: -> stays in %LOCALAPPDATA%'
    $env:SQUADALA_HOME = Join-Path $hp 'C\mine'
    Check ($null -eq (Select-SquadalaHomePlace $kitE $baseE $env:SQUADALA_HOME)) 'place: SQUADALA_HOME set -> the player''s choice stays'
    Remove-Item Env:\SQUADALA_HOME
    $script:SquadalaTestFree = @{ 'C:' = 1GB; 'E:' = 1GB }
    Check ($null -eq (Select-SquadalaHomePlace $kitE $baseE $def)) 'place: no room on E: either -> not moved (the room check says so)'
    $script:SquadalaTestFree = @{ 'C:' = 1GB; 'E:' = 900GB }
    # (a busy folder of the player's own there is never taken: the next place)
    Write-File (Join-Path $eRoot 'Games\Squadala-data\theirs.txt') 'theirs'
    $p = Select-SquadalaHomePlace $kitC $baseE $def
    Check ($p -and $p.Home -eq (Join-Path $eRoot 'Squadala-data')) 'place: a folder of the player''s own named Squadala-data -> the drive''s top'
    Remove-Item -LiteralPath (Join-Path $eRoot 'Games\Squadala-data') -Recurse -Force
    Remove-Item -LiteralPath (Join-Path $eRoot 'Squadala-data') -Recurse -Force -ErrorAction SilentlyContinue
    # (the cache and the room)
    Check ((Get-SquadalaCacheFor $null (Join-Path $eRoot 'sq')) -eq (Join-Path $eRoot 'sq\longshot-cache')) 'cache: no Longshot, home on E: -> <home>\longshot-cache (not C:)'
    Check ((Get-SquadalaCacheFor $null $def) -eq (Join-Path $env:LOCALAPPDATA 'Longshot\cache\longshot-builder')) 'cache: no Longshot, home on C: -> the per-user default (as 0.14.0)'
    Check ((Get-SquadalaCacheFor $baseE $def) -eq $cacheE) 'cache: their Longshot''s cache'
    $w = Test-SquadalaRoom $def $cacheE
    Check ($w -match 'about 30 GB free on C:' -and $w -match 'SQUADALA_HOME') 'room: home on C:, cache on E: -> 30 GB on C: (the copy), said with the way out'
    Check ((Test-SquadalaRoom (Join-Path $eRoot 'sq') $cacheE) -eq '') 'room: home and warm cache on E: -> room'
    Check ((Test-SquadalaRoom $def $cacheE $true) -match 'about 4 GB free on C:') 'room: built already -> only 4 GB'
    $script:SquadalaTestFree = @{ 'C:' = 900GB; 'E:' = 10GB }
    Check ((Test-SquadalaRoom (Join-Path $eRoot 'sq') (Join-Path $eRoot 'cold')) -match 'about 30 GB free on E:') 'room: a cold cache beside the home -> 30 GB there'
    $script:SquadalaTestFree = @{ 'C:' = 1GB; 'E:' = 900GB }

    # (an existing 0.14.0 install on C: moved to E:)
    $outside = Join-Path $hp 'C\old-kit\game-files-real'
    Write-File (Join-Path $outside 'romfs\a.bin') 'romfs'
    Write-File (Join-Path $def 'install.json') ('{"v":1,"version_dir":"' + ((Join-Path $def 'longshot-4.1.0') -replace '\\', '\\') + '","cache":"x"}')
    Write-File (Join-Path $def 'longshot-4.1.0\Longshot.exe') 'prog'
    Write-File (Join-Path $def 'longshot-4.1.0\squadala\coop.ini') 'ini'
    Write-File (Join-Path $def 'longshot-4.1.0\builds\default\data\image.bin') ('g' * 1000)
    Write-File (Join-Path $def 'profile\profile.json') ('{"v":1,"game":"' + ((Join-Path $def 'game-files') -replace '\\', '\\') + '"}')
    Write-File (Join-Path $def 'profile\saves\save\slot_01.bin') 'my save'
    Write-File (Join-Path $def 'profile\settings\settings.toml') 'res=4k'
    Write-File (Join-Path $def 'profile\mods\_coop-puppet\p.bin') 'pack'
    Write-File (Join-Path $def 'downloads\game.nup') $fakeNup
    Write-File (Join-Path $def 'downloads\cs.zip') 'cs'
    New-Item -ItemType Directory -Force -Path (Join-Path $def 'game-files') | Out-Null
    New-Item -ItemType Junction -Path (Join-Path $def 'game-files\romfs') -Value (Join-Path $outside 'romfs') | Out-Null
    New-Item -ItemType Directory -Force -Path (Join-Path $def 'profileB') | Out-Null
    New-Item -ItemType Junction -Path (Join-Path $def 'profileB\mods') -Value (Join-Path $def 'profile\mods') | Out-Null
    $to = Join-Path $eRoot 'Games\Squadala-data'
    New-Item -ItemType Directory -Force -Path $to | Out-Null
    # (a copy that fails: nothing on C: removed, no pointer, E: emptied)
    $lock = [System.IO.File]::Open((Join-Path $def 'profile\saves\save\slot_01.bin'), 'Open', 'Read', 'None')
    $threw = ''
    try { [void](Move-SquadalaHome $def $to) } catch { $threw = $_.Exception.Message } finally { $lock.Dispose() }
    Check ($threw -match 'Nothing was removed' -and -not (Test-Path (Get-SquadalaHomePointer)) -and (Test-Path (Join-Path $def 'longshot-4.1.0\builds\default\data\image.bin')) -and -not @(Get-ChildItem -LiteralPath $to -Force).Count) 'move: a failed copy removes nothing, writes no pointer, empties the new place'
    $said = @(Move-SquadalaHome $def $to)
    Check ((Get-SquadalaHome) -eq $to -and (Get-KitV4Home) -eq $to) 'move: the pointer names the new home (both readers)'
    Check ((Read-Text (Join-Path $to 'profile\saves\save\slot_01.bin')) -eq 'my save' -and (Read-Text (Join-Path $to 'profile\settings\settings.toml')) -eq 'res=4k' -and (Test-Path (Join-Path $to 'profile\mods\_coop-puppet\p.bin')) -and (Test-Path (Join-Path $to 'longshot-4.1.0\Longshot.exe'))) 'move: saves, settings, mods and the program copied'
    Check (-not (Test-Path (Join-Path $to 'longshot-4.1.0\builds')) -and -not (Test-Path (Join-Path $to 'game-files'))) 'move: the game folder and the dump links are not copied (built again on E:)'
    Check ((Read-SquadalaInstallJson $to).version_dir -eq (Join-Path $to 'longshot-4.1.0') -and (Read-LongshotJson (Join-Path $to 'profile\profile.json')).game -eq (Join-Path $to 'game-files')) 'move: install.json and profile.json name the new home'
    $jt = "$(@((Get-Item -LiteralPath (Join-Path $to 'profileB\mods') -Force).Target)[0])" -replace '^\\\\\?\\', ''
    Check ($jt -eq (Join-Path $to 'profile\mods')) 'move: a junction into the home names the new home'
    Check ((Read-Text (Join-Path $def 'profile\saves\save\slot_01.bin')) -eq 'my save' -and (Test-Path (Join-Path $def 'profile\mods\_coop-puppet\p.bin')) -and (Test-Path (Join-Path $def 'install.json')) -and (Test-Path (Join-Path $def 'downloads\game.nup'))) 'move: on C: saves, settings, mods, install.json and the .nup stay'
    Check (-not (Test-Path (Join-Path $def 'longshot-4.1.0')) -and -not (Test-Path (Join-Path $def 'downloads\cs.zip')) -and -not (Test-Path (Join-Path $def 'game-files')) -and (Read-Text (Join-Path $outside 'romfs\a.bin')) -eq 'romfs') 'move: on C: the game, program and downloads go; a dump link goes as a link only'
    Check ((Test-Path (Join-Path $def 'MOVED.txt')) -and $said.Count -eq 2 -and $said[0] -match [regex]::Escape($to)) 'move: MOVED.txt and the two lines'
    Check ($null -eq (Select-SquadalaHomePlace $kitC $baseE (Get-SquadalaHome))) 'move: the next start keeps the moved home'
    # (review: the pointer gone after a move -> the home on E: is named again, never copied over by the spare copy)
    Write-File (Join-Path $to 'profile\saves\save\slot_01.bin') 'newer save'
    Remove-Item -LiteralPath (Get-SquadalaHomePointer) -Force
    $p = Select-SquadalaHomePlace $kitC $baseE (Get-SquadalaHome)
    Check ($p -and $p.Home -eq $to -and $p.Adopt) 'pointer gone: the moved home is found again and adopted (not copied over)'
    Check ((Read-Text (Join-Path $to 'profile\saves\save\slot_01.bin')) -eq 'newer save') 'pointer gone: the newer save on E: is untouched'
    # (a real home in %LOCALAPPDATA%, no MOVED.txt, and a home on E:: neither is copied over the other)
    Rename-Item -LiteralPath (Join-Path $def 'MOVED.txt') 'MOVED.bak'
    $p = Select-SquadalaHomePlace $kitC $baseE (Get-SquadalaHome)
    Check ($p -and $p.Home -eq (Join-Path $eRoot 'Squadala-data') -and -not $p.Adopt) 'two homes: the busy E: place is skipped (the drive top instead)'
    Rename-Item -LiteralPath (Join-Path $def 'MOVED.bak') 'MOVED.txt'
    Remove-Item -LiteralPath (Join-Path $eRoot 'Squadala-data') -Recurse -Force -ErrorAction SilentlyContinue
    Set-SquadalaHomePointer $to
    . (Join-Path $scripts 'uninstall.ps1') -NoRun
    Remove-Item -LiteralPath $to -Recurse -Force
    $u = @(Complete-SquadalaUninstallPlace $to)
    Check (-not (Test-Path (Get-SquadalaHomePointer)) -and ($u -join ' ') -match 'spare copy') 'uninstall: the pointer goes with the home; the spare copy on C: is named, kept'
} finally {
    Set-Item -Path function:Get-SquadalaDriveOf -Value $realDrive
    if ($realTop) { Set-Item -Path function:Get-SquadalaDriveTop -Value $realTop }
    $env:LOCALAPPDATA = $hadLad
    if ($hadHome) { $env:SQUADALA_HOME = $hadHome } else { Remove-Item Env:\SQUADALA_HOME -ErrorAction SilentlyContinue }
    if ($hadSqLad) { $env:SQUADALA_LOCALAPPDATA = $hadSqLad } else { Remove-Item Env:\SQUADALA_LOCALAPPDATA -ErrorAction SilentlyContinue }
    $script:SquadalaTestFree = $null
    Remove-Item -LiteralPath $hp -Recurse -Force -ErrorAction SilentlyContinue
}

# build-devlost-fault-map-0144 (patches-v4 0086): a v4 start sets RX_VK_FAULT_MAP=1 only when one of the newest 5 crash records of
# the game folder (pending or sent) says the GPU device was lost; a value of the player's own is kept; nothing set otherwise
$fm = Join-Path ([System.IO.Path]::GetTempPath()) ("sq-faultmap-" + [guid]::NewGuid().ToString('N'))
$hadFm = [Environment]::GetEnvironmentVariable('RX_VK_FAULT_MAP')
try {
    $fmGame = Join-Path $fm 'game'
    $fmPend = Join-Path $fmGame 'diagnostics\bug-reports\pending'
    New-Item -ItemType Directory -Force -Path $fmPend | Out-Null
    function New-FmRecord([string]$Name, [string]$Reason, [string]$Extra = '', [string]$Dir = $fmPend) {
        Write-File (Join-Path $Dir $Name) "when: 2026-12-18T10:00:00Z`r`nreason: $Reason`r`nrun_id: aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa`r`n$Extra"
    }
    Remove-Item Env:\RX_VK_FAULT_MAP -ErrorAction SilentlyContinue
    Check (-not (Set-SquadalaFaultMap @($fmGame)) -and $null -eq $env:RX_VK_FAULT_MAP) 'fault map: no record: nothing set'
    New-FmRecord 'crash-20261218T100000Z.txt' 'exception'
    New-FmRecord 'unclean-20261218T110000Z.txt' 'ended without a clean exit' "log_tail_device_lost: no`r`n"
    New-FmRecord 'crash-20261218T120000Z.txt' 'exception' "note: device lost`r`n"
    Check (-not (Set-SquadalaFaultMap @($fmGame)) -and $null -eq $env:RX_VK_FAULT_MAP) 'fault map: other reasons: nothing set'
    New-FmRecord 'crash-20261218T130000Z.txt' 'device lost'
    Check ((Set-SquadalaFaultMap @($fmGame)) -and $env:RX_VK_FAULT_MAP -eq '1') 'fault map: a device-lost record: RX_VK_FAULT_MAP=1'
    $env:RX_VK_FAULT_MAP = '0'
    Check (-not (Set-SquadalaFaultMap @($fmGame)) -and $env:RX_VK_FAULT_MAP -eq '0') 'fault map: the player''s own value is kept'
    Remove-Item Env:\RX_VK_FAULT_MAP -ErrorAction SilentlyContinue
    foreach ($h in 14..18) { New-FmRecord "crash-20261218T$($h)0000Z.txt" 'exception' }
    Check (-not (Set-SquadalaFaultMap @($fmGame)) -and $null -eq $env:RX_VK_FAULT_MAP) 'fault map: only the newest 5 records count'
    New-FmRecord 'unclean-20261218T190000Z.txt' 'ended without a clean exit' "log_tail_device_lost: yes`r`n"
    Check ((Test-SquadalaDevLostRecent @($fmGame)) -eq $true) 'fault map: an unclean record whose log ended in a lost device counts'
    Remove-Item -LiteralPath (Join-Path $fmPend 'unclean-20261218T190000Z.txt') -Force
    New-FmRecord 'crash-20261218T200000Z.txt' 'device lost' '' (Join-Path $fmGame 'diagnostics\bug-reports\sent')
    Check ((Test-SquadalaDevLostRecent @($fmGame)) -eq $true) 'fault map: a sent record counts too'
    Check ((Test-SquadalaDevLostRecent @('', (Join-Path $fm 'none'))) -eq $false) 'fault map: no game folder: no'
    # fix-devlost-w5700-over-share-r2-0152 (row 2147): the loss leaves a mark in install.json that outlives its record
    $fmHome = Join-Path $fm 'home'
    Write-File (Join-Path $fmHome 'install.json') "{`r`n    `"v`":  1,`r`n    `"kit`":  `"C:\\k`"`r`n}`r`n"
    $fmToday = [DateTime]::UtcNow.ToString('yyyy-MM-dd')
    Check ((Set-SquadalaFaultMap @($fmGame) $fmHome) -and (Get-KitV4DevLostSeen $fmHome) -eq $fmToday) 'fault map: a device-lost record leaves its mark in install.json'
    $fmJ = Read-SquadalaInstallJson $fmHome
    Check ($fmJ.v -eq 1 -and $fmJ.kit -eq 'C:\k' -and $fmJ.devlost_seen -eq $fmToday) 'fault map: the rest of install.json is as before'
    Remove-Item -LiteralPath $fmGame -Recurse -Force
    $fmMark = { param($Days)
        $m = if ($null -ne $Days) { ', "devlost_seen": "' + [DateTime]::UtcNow.AddDays(-$Days).ToString('yyyy-MM-dd') + '"' } else { '' }
        Write-File (Join-Path $fmHome 'install.json') ('{"v": 1' + $m + '}')
    }
    Remove-Item Env:\RX_VK_FAULT_MAP -ErrorAction SilentlyContinue
    & $fmMark 10
    Check ((Set-SquadalaFaultMap @($fmGame) $fmHome) -and $env:RX_VK_FAULT_MAP -eq '1') 'fault map: the records gone, a mark 10 days old: on'
    $env:RX_VK_FAULT_MAP = '0'
    Check (-not (Set-SquadalaFaultMap @($fmGame) $fmHome) -and $env:RX_VK_FAULT_MAP -eq '0') 'fault map: the player''s own value is kept with a mark too'
    Remove-Item Env:\RX_VK_FAULT_MAP -ErrorAction SilentlyContinue
    & $fmMark 61
    Check (-not (Set-SquadalaFaultMap @($fmGame) $fmHome) -and $null -eq $env:RX_VK_FAULT_MAP) 'fault map: a mark 61 days old: off'
    & $fmMark $null
    Check (-not (Set-SquadalaFaultMap @($fmGame) $fmHome) -and $null -eq $env:RX_VK_FAULT_MAP -and -not (Get-KitV4DevLostSeen $fmHome)) 'fault map: no loss: nothing set, no mark'
    Check (-not (Set-KitV4DevLostSeen (Join-Path $fm 'nowhere')) -and -not (Test-Path (Join-Path $fm 'nowhere'))) 'fault map: no install.json: no mark made'
    # (a start writes its whole record again: a mark a hidden send wrote meanwhile stays, a newer one of the record's own too)
    & $fmMark 3
    $fmSeen = Get-KitV4DevLostSeen $fmHome
    Write-SquadalaInstallJson $fmHome @{ v = 1; kit = 'x' }
    Check ((Get-KitV4DevLostSeen $fmHome) -eq $fmSeen -and (Read-SquadalaInstallJson $fmHome).kit -eq 'x') 'fault map: the mark stays when install.json is written again'
    [void](Set-KitV4DevLostSeen $fmHome)
    Check ((Get-KitV4DevLostSeen $fmHome) -eq $fmToday -and @([regex]::Matches((Get-Content (Join-Path $fmHome 'install.json') -Raw), 'devlost_seen')).Count -eq 1) 'fault map: a newer loss moves the mark'
    # (games 2-4 of a local session have game folders of their own: a loss there arms the next session)
    $fmA = Join-Path $fm 'ver\builds\a'; $fmB = Join-Path $fm 'ver\builds\b'
    New-Item -ItemType Directory -Force -Path $fmA, $fmB | Out-Null
    $hadInfoRun = $script:KitV4InfoRun
    $script:fmAsked = 0
    $script:KitV4InfoRun = { param($Exe, $Prof, $Cache) $script:fmAsked++; '{}' }
    try {
        $fmInst = [pscustomobject]@{ Home = $fmHome; Version = (Join-Path $fm 'ver'); Program = (Join-Path $fm 'ver\Longshot.exe'); Cache = ''; Kit = '' }
        $fmDirs = @(Get-SquadalaSeatGameDirs $fmInst ([pscustomobject]@{ GameDir = $fmB }))
        Check (($fmDirs -join '|') -eq "$fmB|$fmA" -and $script:fmAsked -eq 0) 'fault map: every seat''s game folder, player 1''s first, the builder not asked (seconds a profile)'
        Check (@(Get-SquadalaSeatGameDirs $null $null).Count -eq 0) 'fault map: nothing built yet: no folders'
        & $fmMark $null
        New-FmRecord 'crash-20261220T100000Z.txt' 'device lost' '' (Join-Path $fmB 'diagnostics\bug-reports\pending')
        Check ((Set-SquadalaFaultMap $fmDirs $fmHome) -and $env:RX_VK_FAULT_MAP -eq '1' -and (Get-KitV4DevLostSeen $fmHome) -eq $fmToday) 'fault map: game 2''s loss arms the session'
    } finally { $script:KitV4InfoRun = $hadInfoRun }
    $inst = Get-Content -LiteralPath (Join-Path $scripts 'longshot-install.ps1') -Raw
    Check ($inst.Contains('Set-SquadalaFaultMap @(Get-SquadalaSeatGameDirs $v4 $l) $sq')) 'fault map: the start asks with every seat''s folder and the home'
    $at = $inst.IndexOf('Set-SquadalaFaultMap @(')
    Check ($at -gt 0 -and $at -gt $inst.IndexOf('$env:OOT_COOP_KIT = $Kit') -and $at -lt $inst.IndexOf('Invoke-SquadalaCharacterSelect $Kit')) 'fault map: set in the v4 start, before the game is built and started'
} finally {
    if ($null -ne $hadFm) { $env:RX_VK_FAULT_MAP = $hadFm } else { Remove-Item Env:\RX_VK_FAULT_MAP -ErrorAction SilentlyContinue }
    Remove-Item -LiteralPath $fm -Recurse -Force -ErrorAction SilentlyContinue
}

if ($failed) { Write-Host "$failed failed"; exit 1 }
Write-Host 'all passed'

