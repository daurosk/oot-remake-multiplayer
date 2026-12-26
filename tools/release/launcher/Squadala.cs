// Squadala.exe: the kit's launcher window (design-launcher-exe-0144). A plain Windows window with the kit's icon; every
// button starts an EXISTING start file of the kit ("Start Squadala.bat", "Start Squadala Local Co-op.bat",
// Tools\Update.bat, collect-logs.cmd, scripts\player-report.cmd) with cmd.exe in its own console window, exactly as a double-click does. The start's
// logic stays in the kit's scripts (start.ps1, play.ps1, update.ps1); this file only chooses which start file runs.
// C# 5 (the in-box .NET Framework 4.x csc.exe builds it: tools/release/launcher/build-launcher.ps1). No string
// interpolation, no ?. and no nameof here.
//
// Command line (shortcuts, Steam, scripts; no window opens):
//   Squadala.exe --play [args]          = "Start Squadala.bat" [args]
//   Squadala.exe --local [2|3|4] [args] = "Start Squadala Local Co-op.bat" [2|3|4] [args]
//   Squadala.exe --print <play|local|update|report|logs|tools> [args]
//                                       prints the command a button runs and exits (tests only; nothing is started)
//   Squadala.exe --desktop-shortcut     the "Desktop shortcut" button with no window: prints the .lnk it made
//                                       (tests: OOT_COOP_DESKTOP names the desktop folder)
//
// Every start but --print (Windows, SmartScreen and the antivirus let it run) writes "Squadala files\launcher-ok.txt"
// with this PC's id (a hash of its name): from then on update.ps1 Update-KitStartLinks points this kit's shortcuts and Steam entries at
// "Squadala.exe --play" instead of "Start Squadala.bat" (design-launcher-exe-0144 P2). Never written, they stay on the .bat.
//   Squadala.exe --host [args]          the Host page's Host at once, with the saved rows (design-launcher-look2)
//   Squadala.exe --join [args]          Join with what is on the clipboard (a code or a password is never an argument)
//   Squadala.exe --trial / --host-trial Trial of Courage alone / hosted with friends
//   Squadala.exe --get                  prints what the Player page shows: name, color, voice, voice_key, options (the file),
//                                       coop (the file), game (1: a game runs), local (the last local co-op setup); tests only
//   Squadala.exe --set <name|color|voice> <value>
//                                       saves one Player page value exactly as the page does; prints "saved" or why not; tests only
//   Squadala.exe --shot <play|player|kit|starting|focus> <file.png>
//                                       draws that page into a PNG without showing or focusing the window and prints "cut: ..." for
//                                       every text that does not fit (exit 3; 4: Windows makes no window here, a session with no desktop); tests and pictures only. OOT_COOP_LAUNCHER_SCALE=100|150|200
//                                       draws it at that scale; OOT_COOP_LAUNCHER_GAME=0|1 counts a game as not running / running;
//                                       OOT_COOP_LAUNCHER_PLAIN=1 draws the high contrast layout (system colours).
//   Squadala.exe --rooms                asks for the public games as the Join page does and prints them; tests only
//   OOT_COOP_LAUNCHER_UNSEEN=1 (tests): the window opens off screen and never takes the focus; everything else as always.
//
// The window from design-launcher-look2 (960x600 at 100%, everything drawn by this file: no system buttons or lists): a header
// with the pages (Play, Player, Kit and help) and who plays; Play has the owner's art, Play (the default, solo in one press)
// and three cards to its own pages Host a game, Join a game and Local co-op. Host and Join save the game's own lines and ask
// the game through the one-shot session-request.ini (class Request); a join's line goes over the clipboard only. --get also
// prints mode, who, players, room, approve, relay, arena, kit, shrines and the request file; --set takes them too; --order
// prints each page's Tab order; --shot has a name for every page and state. Tests: OOT_COOP_LAUNCHER_STAMP_MS (the request's
// re-stamp time), OOT_COOP_LAUNCHER_CLIP_FILE (a file that stands for the clipboard), OOT_COOP_LAUNCHER_GAME_AFTER=0|1 (a
// game counts as running once the start has ended).
// The first window (design-launcher-session-ui, phase 1): three pages. Play (Play, Local co-op with the number of players), Player (name,
// tunic colour, voice chat: the SAME lines the game's own Settings > You saves, in the kit's coop-options.ini and the game's
// coop.ini; this exe keeps no settings file of its own) and Kit and help (update, report, logs, tools, shortcut). Every in-game
// option stays: this is a second way to the same values. The Player page is read-only while a game runs (the game holds its
// options in memory and writes them back whole).
// Any other arguments go on to Play ("Squadala.exe -Repair" opens the window; Play runs "Start Squadala.bat -Repair").
//
// Play, Local co-op and Update now (and --play/--local) run their start file with its console window HIDDEN and
// OOT_COOP_CONSOLE_HIDDEN=1 (owner 12-17: players must not click or type into it by mistake); this window stays open,
// shows the start's last line and closes when the start ends (the game has started). A question or a stop shows the
// console: the kit's scripts do it as they ask (console-mode.ps1 Show-KitConsole), and this window does it itself when
// the start sits still (no new text, no CPU) for 8 s, so a question never waits hidden. "Show the start window" shows
// it at once; closing this window while the start runs shows it too.
// Report a problem (build-ingame-bug-report-2b-0152): the kit's own small form (player-report.ps1 -PlayerForm), its console
// hidden; nothing is sent before its Send. "Make a full log zip" is collect-logs.cmd in its own window, as Report was before.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows.Forms;

[assembly: AssemblyTitle("Squadala")]
[assembly: AssemblyProduct("Squadala")]
[assembly: AssemblyDescription("Squadala launcher: starts the kit's Start Squadala.bat")]

namespace Squadala
{
    internal static class Kit
    {
        public const string HomeName = "Squadala files";
        public const string StartBat = "Start Squadala.bat";
        public const string LocalBat = "Start Squadala Local Co-op.bat";
        public const string UpdateBat = "Tools\\Update.bat";
        public const string ReportCmd = HomeName + "\\scripts\\player-report.cmd";
        public const string LogsCmd = "collect-logs.cmd";
        public const string OkFile = "launcher-ok.txt";

        // The kit's top: the folder this exe is in.
        public static string Top()
        {
            return Path.GetDirectoryName(Path.GetFullPath(Application.ExecutablePath));
        }

        // A kit still inside its zip (Explorer runs a zipped exe from a temp copy) or a broken unzip: no start.ps1
        // beside the exe. The same text as "Start Squadala.bat"'s own check.
        public static string ZipProblem(string top)
        {
            if (File.Exists(Path.Combine(top, HomeName + "\\scripts\\start.ps1"))) return null;
            return "This kit is still inside its zip file, or its unzip did not finish. Right-click the zip, choose " +
                "\"Extract All...\", then start \"Squadala.exe\" (or \"Start Squadala.bat\") in the folder it made.";
        }

        // One argument for a .bat's command line: quoted when it has a space, a tab or nothing in it.
        public static string Quote(string a)
        {
            if (a.Length > 0 && a.IndexOfAny(new char[] { ' ', '\t', '"' }) < 0) return a;
            return "\"" + a.Replace("\"", "") + "\"";
        }

        public static string Join(IList<string> args, int from)
        {
            StringBuilder sb = new StringBuilder();
            for (int i = from; i < args.Count; i++) { sb.Append(' '); sb.Append(Quote(args[i])); }
            return sb.ToString();
        }

        public static string Cmd()
        {
            string c = Environment.GetEnvironmentVariable("ComSpec");
            if (String.IsNullOrEmpty(c) || !File.Exists(c)) c = Path.Combine(Environment.SystemDirectory, "cmd.exe");
            return c;
        }

        // What a button runs: [file, arguments]. "tools" opens Explorer; the others run a start file with cmd.exe
        // ("/d": no AutoRun of the player's cmd; the outer quotes are cmd's own rule for a quoted path with arguments).
        public static string[] Command(string top, string button, string extra)
        {
            string file;
            switch (button)
            {
                case "play": file = StartBat; break;
                case "local": file = LocalBat; break;
                case "update": file = UpdateBat; break;
                case "report": file = ReportCmd; break;
                case "logs": file = LogsCmd; break;
                case "tools":
                    return new string[] { Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Windows), "explorer.exe"),
                        "\"" + Path.Combine(top, "Tools") + "\"" };
                default: return null;
            }
            return new string[] { Cmd(), "/d /c \"\"" + Path.Combine(top, file) + "\"" + extra + "\"" };
        }

        // Hidden: its console window starts hidden (the scripts show it for a question: OOT_COOP_CONSOLE_HIDDEN).
        public static Process Run(string top, string[] cmd, bool hidden)
        {
            ProcessStartInfo si = new ProcessStartInfo(cmd[0], cmd[1]);
            si.UseShellExecute = true;          // its own console window, as at a double-click
            si.WorkingDirectory = top;
            if (hidden) si.WindowStyle = ProcessWindowStyle.Hidden;
            Environment.SetEnvironmentVariable("OOT_COOP_CONSOLE_HIDDEN", hidden ? "1" : null);
            try { return Process.Start(si); }
            finally { Environment.SetEnvironmentVariable("OOT_COOP_CONSOLE_HIDDEN", null); }
        }

        // The buttons whose start runs hidden and is watched by this window.
        public static bool Watched(string button)
        {
            return button == "play" || button == "local" || button == "update";
        }

        // "Windows let this exe run on this PC": Squadala files\launcher-ok.txt with a "pc: <id>" line (update.ps1
        // Test-KitLauncherOk reads it). Written once per PC; a kit folder copied to another PC gets its own line then.
        public static void MarkStarted(string top)
        {
            try
            {
                string f = Path.Combine(top, HomeName + "\\" + OkFile);
                string pc = "pc: " + PcId();
                if (File.Exists(f) && Array.IndexOf(File.ReadAllLines(f), pc) >= 0) return;
                File.WriteAllText(f, "Squadala.exe started on this PC, so this kit's shortcuts and Steam entries start it" +
                    " (update.ps1 Update-KitStartLinks). Delete this file to send them back to \"Start Squadala.bat\".\r\n" + pc + "\r\n");
            }
            catch (Exception) { }
        }

        // This PC as launcher-ok.txt names it: SHA-256 of the upper-case PC name, 16 hex digits (update.ps1 Get-KitPcId),
        // never the name itself (a PC name often holds its owner's name, and a kit folder may be zipped and shared).
        public static string PcId()
        {
            using (var sha = System.Security.Cryptography.SHA256.Create())
            {
                byte[] h = sha.ComputeHash(Encoding.UTF8.GetBytes(Environment.MachineName.ToUpperInvariant()));
                return BitConverter.ToString(h, 0, 8).Replace("-", "").ToLowerInvariant();
            }
        }

        // The desktop: OOT_COOP_DESKTOP (tests: never the player's own), else the player's.
        public static string Desktop()
        {
            string d = Environment.GetEnvironmentVariable("OOT_COOP_DESKTOP");
            return String.IsNullOrEmpty(d) ? Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory) : d;
        }

        private static object Com(object o, string name, BindingFlags how, params object[] args)
        {
            return o.GetType().InvokeMember(name, how, null, o, args);
        }

        // "Desktop shortcut": "Squadala.lnk" on the desktop -> this exe --play, its icon. One there already for another
        // kit stays; this kit's is then "Squadala (<kit folder>).lnk". Returns the .lnk's path; throws when it cannot.
        public static string DesktopShortcut(string top)
        {
            string exe = Path.GetFullPath(Application.ExecutablePath);
            string desk = Desktop();
            Directory.CreateDirectory(desk);
            object shell = Activator.CreateInstance(Type.GetTypeFromProgID("WScript.Shell", true));
            try
            {
                string path = Path.Combine(desk, "Squadala.lnk");
                if (File.Exists(path))
                {
                    object had = Com(shell, "CreateShortcut", BindingFlags.InvokeMethod, path);
                    string target = Convert.ToString(Com(had, "TargetPath", BindingFlags.GetProperty));
                    Marshal.FinalReleaseComObject(had);
                    if (!String.Equals(target, exe, StringComparison.OrdinalIgnoreCase))
                        path = Path.Combine(desk, "Squadala (" + Path.GetFileName(top) + ").lnk");
                }
                object lnk = Com(shell, "CreateShortcut", BindingFlags.InvokeMethod, path);
                try
                {
                    Com(lnk, "TargetPath", BindingFlags.SetProperty, exe);
                    Com(lnk, "Arguments", BindingFlags.SetProperty, "--play");
                    Com(lnk, "WorkingDirectory", BindingFlags.SetProperty, top);
                    Com(lnk, "IconLocation", BindingFlags.SetProperty, exe + ",0");
                    Com(lnk, "Description", BindingFlags.SetProperty, "Start Squadala");
                    Com(lnk, "Save", BindingFlags.InvokeMethod);
                }
                finally { Marshal.FinalReleaseComObject(lnk); }
                return path;
            }
            finally { Marshal.FinalReleaseComObject(shell); }
        }

        // A folder as the window shows it: the player's own folder without its name (it is often theirs; pictures get shared).
        public static string Shown(string folder)
        {
            string home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
            return home.Length > 3 && folder.StartsWith(home + "\\", StringComparison.OrdinalIgnoreCase) ? "%USERPROFILE%" + folder.Substring(home.Length) : folder;
        }

        // The kit's version: VERSION.txt's first line, "kit: Squadala-v0.15.0 (release v0.15.0)".
        public static string Version(string top)
        {
            try
            {
                string v = Path.Combine(top, HomeName + "\\VERSION.txt");
                if (!File.Exists(v)) return "";
                string line = File.ReadAllLines(v)[0];
                int r = line.IndexOf("(release ");
                if (r >= 0) return line.Substring(r + 9).TrimEnd(')', ' ');
                if (line.StartsWith("kit: ")) return line.Substring(5).Trim();
                return line.Trim();
            }
            catch (Exception) { return ""; }
        }
    }


    // The start's console, read from this window: AttachConsole to the start's cmd.exe for a moment (this process has no
    // console of its own), its window, its last lines and the processes in it.
    internal sealed class ConsoleView
    {
        public IntPtr Window;
        public string Text = "";
        public string LastLine = "";
        public uint[] Processes = new uint[0];

        [StructLayout(LayoutKind.Sequential)] private struct Coord { public short X; public short Y; }
        [StructLayout(LayoutKind.Sequential)] private struct SmallRect { public short Left; public short Top; public short Right; public short Bottom; }
        [StructLayout(LayoutKind.Sequential)]
        private struct BufferInfo { public Coord Size; public Coord Cursor; public short Attributes; public SmallRect Window; public Coord MaxSize; }

        [DllImport("kernel32.dll", SetLastError = true)] private static extern bool AttachConsole(uint pid);
        [DllImport("kernel32.dll")] private static extern bool FreeConsole();
        [DllImport("kernel32.dll")] private static extern IntPtr GetConsoleWindow();
        [DllImport("kernel32.dll")] private static extern uint GetConsoleProcessList([Out] uint[] list, uint count);
        [DllImport("kernel32.dll")] private static extern bool SetConsoleCtrlHandler(IntPtr handler, bool add);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr CreateFileW(string name, uint access, uint share, IntPtr sec, uint disposition, uint flags, IntPtr template);
        [DllImport("kernel32.dll")] private static extern bool CloseHandle(IntPtr h);
        [DllImport("kernel32.dll")] private static extern bool GetConsoleScreenBufferInfo(IntPtr h, out BufferInfo info);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
        private static extern bool ReadConsoleOutputCharacterW(IntPtr h, [Out] char[] text, uint length, Coord at, out uint read);
        [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
        [DllImport("user32.dll")] private static extern bool ShowWindow(IntPtr h, int cmd);
        [DllImport("user32.dll")] private static extern bool SetForegroundWindow(IntPtr h);

        public static void Show(IntPtr window)
        {
            if (window == IntPtr.Zero) return;
            ShowWindow(window, 1);
            SetForegroundWindow(window);
        }

        // null when the console cannot be read (gone, or not there yet).
        public static ConsoleView Read(int pid)
        {
            if (!AttachConsole((uint)pid)) return null;
            try
            {
                SetConsoleCtrlHandler(IntPtr.Zero, true);   // (a Ctrl+C in the start's window never ends this one)
                ConsoleView v = new ConsoleView();
                v.Window = GetConsoleWindow();
                uint[] list = new uint[64];
                uint n = GetConsoleProcessList(list, 64);
                List<uint> others = new List<uint>();
                uint self = (uint)Process.GetCurrentProcess().Id;
                for (int i = 0; i < n && i < list.Length; i++) if (list[i] != self) others.Add(list[i]);
                v.Processes = others.ToArray();
                IntPtr h = CreateFileW("CONOUT$", 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);
                if (h != IntPtr.Zero && h != new IntPtr(-1))
                {
                    try
                    {
                        BufferInfo info;
                        if (GetConsoleScreenBufferInfo(h, out info))
                        {
                            int width = Math.Max(1, (int)info.Size.X);
                            int last = info.Cursor.Y;
                            int first = Math.Max(0, last - 40);
                            StringBuilder all = new StringBuilder();
                            char[] buf = new char[width];
                            for (int y = first; y <= last; y++)
                            {
                                Coord at = new Coord(); at.X = 0; at.Y = (short)y;
                                uint read;
                                if (!ReadConsoleOutputCharacterW(h, buf, (uint)width, at, out read)) continue;
                                string line = new string(buf, 0, (int)read).TrimEnd();
                                all.Append(line).Append('\n');
                                if (line.Trim().Length > 0) v.LastLine = line.Trim();
                            }
                            all.Append(info.Cursor.X).Append(',').Append(info.Cursor.Y);
                            v.Text = all.ToString();
                        }
                    }
                    finally { CloseHandle(h); }
                }
                return v;
            }
            catch (Exception) { return null; }
            finally { FreeConsole(); }
        }

        public static TimeSpan Cpu(uint[] pids)
        {
            TimeSpan t = TimeSpan.Zero;
            foreach (uint p in pids)
            {
                try { using (Process pr = Process.GetProcessById((int)p)) { t += pr.TotalProcessorTime; } }
                catch (Exception) { }
            }
            return t;
        }
    }

    // A settings file's "key = value" lines, by the game's own rules (hookshot/src/coop_title_menu.cpp IniGet, IniSet,
    // IniUnset): comments, every other line and the line ends are kept.
    internal static class Ini
    {
        private static readonly char[] Blank = new char[] { ' ', '\t', '\r' };

        private static List<string> Lines(string text, out bool crlf)
        {
            crlf = text.IndexOf("\r\n", StringComparison.Ordinal) >= 0;
            List<string> list = new List<string>();
            int at = 0;
            while (at < text.Length)
            {
                int end = text.IndexOf('\n', at);
                if (end < 0) end = text.Length;
                string line = text.Substring(at, end - at);
                if (line.EndsWith("\r", StringComparison.Ordinal)) line = line.Substring(0, line.Length - 1);
                list.Add(line);
                at = end + 1;
            }
            return list;
        }

        private static string Join(List<string> lines, bool crlf)
        {
            StringBuilder sb = new StringBuilder();
            foreach (string l in lines) sb.Append(l).Append(crlf ? "\r\n" : "\n");
            return sb.ToString();
        }

        // "key = value" without a comment mark: the value, else null.
        private static string ActiveValue(string line, string key)
        {
            string t = line.Trim(Blank);
            if (t.Length <= key.Length || !t.StartsWith(key, StringComparison.Ordinal)) return null;
            string rest = t.Substring(key.Length).Trim(Blank);
            if (rest.Length == 0 || rest[0] != '=') return null;
            return rest.Substring(1).Trim(Blank);
        }

        private static bool CommentedKey(string line, string key)
        {
            string t = line.Trim(Blank);
            if (t.Length == 0 || (t[0] != '#' && t[0] != ';')) return false;
            t = t.TrimStart('#', ';');
            if (ActiveValue(t, key) != null) return true;
            t = t.Trim(Blank);
            return t.Length == key.Length + 1 && t.StartsWith(key, StringComparison.Ordinal) && t[t.Length - 1] == '=';
        }

        // The value of the last active line of key (a comment after it is not part of it), else null.
        public static string Get(string text, string key)
        {
            bool crlf;
            string found = null;
            foreach (string line in Lines(text, out crlf))
            {
                string v = ActiveValue(line, key);
                if (v == null) continue;
                for (int i = 1; i < v.Length; i++)
                {
                    if ((v[i] == '#' || v[i] == ';') && (v[i - 1] == ' ' || v[i - 1] == '\t')) { v = v.Substring(0, i).Trim(Blank); break; }
                }
                found = v;
            }
            return found;
        }

        // key set: its active line (later ones commented out), else its first commented-out line, else a new last line.
        public static string Set(string text, string key, string value, bool spaced)
        {
            bool crlf;
            List<string> lines = Lines(text, out crlf);
            string made = key + (spaced ? " = " : "=") + value;
            bool done = false;
            for (int i = 0; i < lines.Count; i++)
            {
                if (ActiveValue(lines[i], key) == null) continue;
                lines[i] = done ? "# " + lines[i] : made;
                done = true;
            }
            for (int i = 0; i < lines.Count && !done; i++)
            {
                if (CommentedKey(lines[i], key)) { lines[i] = made; done = true; }
            }
            if (!done) lines.Add(made);
            return Join(lines, crlf || text.Length == 0);
        }

        // Every active line of key commented out: the default comes back.
        public static string Unset(string text, string key)
        {
            bool crlf;
            List<string> lines = Lines(text, out crlf);
            bool changed = false;
            for (int i = 0; i < lines.Count; i++)
            {
                if (ActiveValue(lines[i], key) == null) continue;
                lines[i] = "# " + lines[i];
                changed = true;
            }
            return changed ? Join(lines, crlf) : text;
        }
    }

    // The Player page's values: where the game keeps them, read and saved by the game's rules (CoopTitleMenu::Options::Read /
    // Write). Each Set returns null when saved, else why not (a sentence for the status line).
    internal static class Settings
    {
        public static readonly string[] Tunics = new string[] { "red", "orange", "yellow", "green", "cyan", "blue", "purple", "pink", "white", "black" };
        public static readonly int[] TunicRgb = new int[] { 0xFF3030, 0xFF8020, 0xFFC020, 0x30D040, 0x20D0E0, 0x3070FF, 0xA040FF, 0xFF60C0, 0xFFFFFF, 0x202020 };
        public const string GameRuns = "A game is running: change this in the game (Settings, then You). It is saved there at once.";

        public const string StartRuns = "Squadala is starting: change this in the game (Settings, then You).";

        // The kit's coop-options.ini: the colour, the voice and the local co-op setup (the game saves its switches there).
        public static string OptionsFile(string top)
        {
            return Path.Combine(top, Kit.HomeName + "\\coop-options.ini");
        }

        // Squadala's home on this PC (scripts\longshot-find.ps1 Get-SquadalaHome): SQUADALA_HOME, else the folder
        // %LOCALAPPDATA%\Squadala-home.txt names, else %LOCALAPPDATA%\Squadala.
        public static string Home()
        {
            string h = Environment.GetEnvironmentVariable("SQUADALA_HOME");
            if (!String.IsNullOrEmpty(h)) return h;
            string local = Environment.GetEnvironmentVariable("LOCALAPPDATA");
            if (String.IsNullOrEmpty(local)) return null;
            try
            {
                string p = Path.Combine(local, "Squadala-home.txt");
                if (File.Exists(p))
                {
                    string named = File.ReadAllText(p).Trim();
                    if (named.Length > 0 && Path.IsPathRooted(named)) return named;
                }
            }
            catch (Exception) { }
            return Path.Combine(local, "Squadala");
        }

        // The game's coop.ini (its name line), as the game chooses it (CoopFiles::CoopIni, kit-paths.ps1 Get-KitV4Layout): the
        // profile's squadala\coop.ini when there, else the one in the game program's folder (install.json version_dir); null
        // when the game was never installed or started on this PC.
        public static string CoopIni()
        {
            try
            {
                string home = Home();
                if (String.IsNullOrEmpty(home)) return null;
                string own = Path.Combine(home, "profile\\squadala\\coop.ini");
                if (File.Exists(own)) return own;
                string json = Path.Combine(home, "install.json");
                if (!File.Exists(json)) return null;
                System.Text.RegularExpressions.Match m = System.Text.RegularExpressions.Regex.Match(
                    Decode(File.ReadAllBytes(json)), "\"version_dir\"\\s*:\\s*\"((?:[^\"\\\\]|\\\\.)*)\"");
                if (!m.Success) return null;
                string dir = System.Text.RegularExpressions.Regex.Unescape(m.Groups[1].Value);
                string module = Path.Combine(dir, "squadala\\coop.ini");
                return File.Exists(module) ? module : null;
            }
            catch (Exception) { return null; }
        }

        // A file's text: UTF-8 (a mark dropped), UTF-16 with its mark; bytes that are no UTF-8 are read one to one.
        private static Encoding lastEncoding = new UTF8Encoding(false);
        public static string Decode(byte[] b)
        {
            lastEncoding = new UTF8Encoding(false);
            if (b.Length >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) return lastEncoding.GetString(b, 3, b.Length - 3);
            if (b.Length >= 2 && b[0] == 0xFF && b[1] == 0xFE) return Encoding.Unicode.GetString(b, 2, b.Length - 2);
            if (b.Length >= 2 && b[0] == 0xFE && b[1] == 0xFF) return Encoding.BigEndianUnicode.GetString(b, 2, b.Length - 2);
            try { return new UTF8Encoding(false, true).GetString(b); }
            catch (Exception) { lastEncoding = Encoding.GetEncoding(28591); return lastEncoding.GetString(b); }
        }

        // (another program may have the file open for writing: that never stops the reading)
        private static byte[] Bytes(string file)
        {
            using (FileStream f = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
            using (MemoryStream m = new MemoryStream()) { f.CopyTo(m); return m.ToArray(); }
        }

        // To show it: "" when it is not there or cannot be read.
        public static string Read(string file)
        {
            try { return file != null && File.Exists(file) ? Decode(Bytes(file)) : ""; }
            catch (Exception) { return ""; }
        }

        // Before a write: a file that is there and cannot be read is never taken for an empty one (every other line of it
        // would be lost). Returns why it cannot be read, else null; tried again for about 200 ms.
        private static string ReadToWrite(string file, out string text)
        {
            text = "";
            Exception last = null;
            for (int i = 0; i < 8; i++)
            {
                try { if (File.Exists(file)) text = Decode(Bytes(file)); return null; }
                catch (Exception e) { last = e; System.Threading.Thread.Sleep(25); }
            }
            return "Could not save " + Path.GetFileName(file) + ": " + last.Message;
        }

        // A value as the text of the file last read holds it, and back: the game reads and writes UTF-8 bytes also in a file
        // that has other bytes in it (Decode reads such a file one to one).
        private static string ToFile(string v)
        {
            return lastEncoding is UTF8Encoding ? v : lastEncoding.GetString(new UTF8Encoding(false).GetBytes(v));
        }

        private static string FromFile(string v)
        {
            if (v == null || lastEncoding is UTF8Encoding) return v;
            try { return new UTF8Encoding(false, true).GetString(lastEncoding.GetBytes(v)); } catch (Exception) { return v; }
        }

        // The whole file through a new one moved over the old (as the game's CoopFileWrite::WriteWhole): never half a file.
        // A file another program holds for a moment is tried again for about 200 ms.
        private static string Write(string file, string was, string text)
        {
            if (text == was) return null;
            string name = Path.GetFileName(file);
            string fresh = file + ".launcher-new";
            Exception last = null;
            for (int i = 0; i < 8; i++)
            {
                try
                {
                    byte[] b = lastEncoding.GetBytes(text);
                    using (FileStream f = new FileStream(fresh, FileMode.Create, FileAccess.Write, FileShare.None))
                    {
                        f.Write(b, 0, b.Length);
                        f.Flush(true);      // (on the disk before it takes the old one's place: a power cut leaves one of the two whole)
                    }
                    if (File.Exists(file))
                    {
                        FileAttributes a = File.GetAttributes(file);
                        if ((a & FileAttributes.ReadOnly) != 0) File.SetAttributes(file, a & ~FileAttributes.ReadOnly);
                        File.Replace(fresh, file, null, true);
                    }
                    else File.Move(fresh, file);
                    return null;
                }
                catch (Exception e) { last = e; System.Threading.Thread.Sleep(25); }
            }
            try { if (File.Exists(file)) File.Delete(fresh); } catch (Exception) { }     // (never the only copy)
            return "Could not save " + name + ": " + (last != null ? last.Message : "unknown error");
        }

        // A game of Squadala runs on this PC (OOT_COOP_LAUNCHER_GAME=0|1: tests).
        public static bool GameRunning()
        {
            string forced = Environment.GetEnvironmentVariable("OOT_COOP_LAUNCHER_GAME");
            if (forced == "1") return true;
            if (forced == "0") return false;
            foreach (string n in new string[] { "longshot-game", "longshot", "hookshot" })
            {
                try
                {
                    Process[] ps = Process.GetProcessesByName(n);
                    foreach (Process p in ps) p.Dispose();
                    if (ps.Length > 0) return true;
                }
                catch (Exception) { }
            }
            return false;
        }

        // A start of any Squadala window on this PC runs (its scripts write coop-options.ini too): the window holds this name
        // while its start runs.
        public const string StartName = "Local\\Squadala-launcher-start";
        public static bool StartRunning()
        {
            return Held(StartName) || Held(KitLockName(Path.Combine(Kit.Top(), Kit.HomeName)));
        }

        // The start's own lock (start-checks.ps1 Enter-KitStartLock), held from "Start Squadala.bat" too, with no window of ours.
        public static string KitLockName(string kit)
        {
            using (var sha = System.Security.Cryptography.SHA256.Create())
            {
                byte[] h = sha.ComputeHash(Encoding.UTF8.GetBytes(Path.GetFullPath(kit).TrimEnd('\\').ToLowerInvariant()));
                return "Local\\OoT-Coop-Start-" + BitConverter.ToString(h, 0, 8).Replace("-", "").ToLowerInvariant();
            }
        }

        private static bool Held(string name)
        {
            try
            {
                System.Threading.Mutex m;
                if (!System.Threading.Mutex.TryOpenExisting(name, out m)) return false;
                m.Dispose();
                return true;
            }
            catch (Exception) { return false; }
        }

        // Why nothing may be saved now, else null.
        public static string Busy()
        {
            return GameRunning() ? GameRuns : StartRunning() ? StartRuns : null;
        }

        // ---- name (coop.ini "name = ") ----
        public static string Name()
        {
            string v = FromFile(Ini.Get(Read(CoopIni()), "name"));
            return v != null && NameOk(v) ? v.Trim(' ', '\t') : "";
        }

        // A name the server takes (CoopTitleMenu::NameOk): 1 to 16 characters, no control characters.
        public static bool NameOk(string name)
        {
            string t = name.Trim(' ', '\t');
            int points = 0;
            foreach (char c in t)
            {
                if (c < 0x20 || c == 0x7F) return false;
                if (!Char.IsLowSurrogate(c)) points++;
            }
            return points >= 1 && points <= 16;
        }

        public static string SetName(string name)
        {
            string busy = Busy();
            if (busy != null) return busy;
            if (!NameOk(name)) return "A name has 1 to 16 characters. It was not saved.";
            name = name.Trim(' ', '\t');
            // (in the file that is where a comment starts: the game would read back the part before it)
            if (Ini.Get("name = " + name, "name") != name) return "A name cannot have # or ; after a space. It was not saved.";
            string file = CoopIni();
            if (file == null) return "The game makes your name file at its first start. Press Play once, then name yourself here or in the game.";
            string was;
            string problem = ReadToWrite(file, out was);
            return problem != null ? problem : Write(file, was, Ini.Set(was, "name", ToFile(name), true));
        }

        // ---- tunic colour (coop-options.ini "color = "; no line: by player number) ----
        // A tunic's name in lower case, "" for none, else the text as the player wrote it in the file (#FF8020, gray).
        public static string Color(string top)
        {
            string v = Ini.Get(Read(OptionsFile(top)), "color");
            if (String.IsNullOrEmpty(v)) return "";
            string low = v.ToLowerInvariant();
            return Array.IndexOf(Tunics, low) >= 0 ? low : v;
        }

        public static string SetColor(string top, string color)
        {
            string busy = Busy();
            if (busy != null) return busy;
            string c = color.Trim().ToLowerInvariant();
            if (c.Length > 0 && Array.IndexOf(Tunics, c) < 0) return "Not a tunic colour: " + String.Join(", ", Tunics) + ". It was not saved.";
            string file = OptionsFile(top);
            string was;
            string problem = ReadToWrite(file, out was);
            return problem != null ? problem : Write(file, was, c.Length == 0 ? Ini.Unset(was, "color") : Ini.Set(was, "color", c, true));
        }

        // ---- voice chat (coop-options.ini LICHII_COOP_VOICE=off|open|ptt; no line: off) ----
        public static string Voice(string top)
        {
            string v = Ini.Get(Read(OptionsFile(top)), "LICHII_COOP_VOICE");
            string low = v == null ? "" : v.Trim().ToLowerInvariant();
            if (low.Length == 0 || low == "0" || low == "no" || low == "off" || low == "false") return "off";
            return low == "open" || low == "open-mic" ? "open" : "ptt";
        }

        // The push-to-talk key as the game's Voice mode row names it.
        public static string VoiceKey(string top)
        {
            string k = Ini.Get(Read(OptionsFile(top)), "LICHII_COOP_VOICE_KEY");
            k = k == null ? "" : k.Trim();
            if (k.Length == 1 && Char.IsLetterOrDigit(k[0]) && k[0] < 0x80) return k.ToUpperInvariant();
            return k.Length > 0 ? "your key" : "V";
        }

        public static string SetVoice(string top, string mode)
        {
            string busy = Busy();
            if (busy != null) return busy;
            string m = mode.Trim().ToLowerInvariant();
            if (m != "off" && m != "open" && m != "ptt") return "Voice chat is off, open or ptt. It was not saved.";
            string file = OptionsFile(top);
            string was;
            string problem = ReadToWrite(file, out was);
            return problem != null ? problem : Write(file, was, Ini.Set(was, "LICHII_COOP_VOICE", m, false));
        }

        // The last local co-op setup the kit's setup window saved (coop-options.ini local_players, local_layout), in words.
        public static string LocalSetup(string top)
        {
            string text = Read(OptionsFile(top));
            string n = Ini.Get(text, "local_players");
            if (n != "2" && n != "3" && n != "4") return "No setup is saved yet: the setup window asks.";
            string layout = Ini.Get(text, "local_layout");
            string where;
            switch (layout == null ? "" : layout.Trim().ToLowerInvariant())
            {
                case "monitors": where = "a monitor each"; break;
                case "auto": where = "a monitor each when there are enough"; break;
                case "side": where = "side by side on one monitor"; break;
                case "stacked": where = "top and bottom on one monitor"; break;
                case "quarters": where = "quarters of one monitor"; break;
                case "free": where = "the windows where the games open them"; break;
                default: where = "tiled on the main monitor"; break;
            }
            return "Last setup: " + n + " players, " + where + ".";
        }
        // ---- Host a game: the SAME coop-options.ini lines the game's own Host page saves (CoopTitleMenu::Options::Read / Write) ----
        // A game mode = one row: its key, the card's title, the card's words, the card's art, and the coop-options.ini line
        // that is "on" for it ("": none; every other row's line is taken out when a row is chosen). A new mode = one row.
        public static readonly string[][] Modes = new string[][] {
            new string[] { "normal", "Normal", "The adventure together, with the rules of your game.", "sprout", "" },
            new string[] { "race", "Race", "Each plays their own world and save, in sight of the others. The fastest wins.", "orange", "race" },
            new string[] { "hv", "Heroes vs Villains", "Made ready. You choose who is who and start it in the game.", "blue,red", "heroes_villains" },
            new string[] { "trial", "Trial of Courage", "Waves of enemies in a sealed arena, with a kit you pick. Your story save is not changed.", "green", "" } };
        // Trial of Courage's own lines (the game's Trial page rows): trial_arena (no line: the sealed room), trial_kit (no line:
        // the Starter kit), trial_shrines (no line: on). Value in the file, then the name the game shows.
        public static readonly string[][] Arenas = new string[][] {
            new string[] { "", "Sealed room" }, new string[] { "GanondorfStage", "Ganon's Tower" }, new string[] { "HyruleField", "Hyrule Field" } };
        public static readonly string[][] Kits = new string[][] {
            new string[] { "", "Starter kit" }, new string[] { "sword", "Sword" }, new string[] { "slingshot", "Slingshot / Bow" },
            new string[] { "bombs", "Bombs" }, new string[] { "sticks", "Sticks / Hammer" }, new string[] { "magic", "Magic" } };
        public const int MinPlayers = 2, MaxPlayers = 16;
        public const string HostGameRuns = "A game is running: host or join from its own menu (F1, the Multiplayer tab).";

        private static bool Off(string v)
        {
            if (v == null) return false;
            string s = v.ToLowerInvariant();
            return s == "0" || s == "no" || s == "off" || s == "false";
        }

        private static bool On(string v)
        {
            return !String.IsNullOrEmpty(v) && !Off(v);
        }

        // One change of coop-options.ini, by the rules of every write here (not while a game or a start runs).
        private static string Change(string top, Func<string, string> change)
        {
            string busy = Busy();
            if (busy != null) return busy;
            string file = OptionsFile(top);
            string was;
            string problem = ReadToWrite(file, out was);
            return problem != null ? problem : Write(file, was, change(was));
        }

        // The mode the game's Game modes row would name: race first, then Heroes vs Villains, else normal.
        public static string HostMode(string top)
        {
            string text = Read(OptionsFile(top));
            foreach (string[] m in Modes) { if (m[4].Length > 0 && On(Ini.Get(text, m[4]))) return m[0]; }
            return Modes[0][0];
        }

        public static string SetHostMode(string top, string mode)
        {
            string key = mode.Trim().ToLowerInvariant();
            bool known = false;
            foreach (string[] m in Modes) known |= m[0] == key;
            if (!known) return "Not a game mode. It was not saved.";
            return Change(top, delegate(string t)
            {
                foreach (string[] m in Modes)
                {
                    if (m[4].Length == 0) continue;
                    t = m[0] == key ? Ini.Set(t, m[4], "on", true) : Ini.Unset(t, m[4]);
                }
                return t;
            });
        }

        // Who can join: "friends" (with the code), "public" (the public list), "steam" (Steam friends only: wins, as in the game).
        public static string HostWho(string top)
        {
            string text = Read(OptionsFile(top));
            if (On(Ini.Get(text, "friends_only"))) return "steam";
            return On(Ini.Get(text, "public_game")) ? "public" : "friends";
        }

        // A room name the relay takes (CoopTitleMenu::RoomNameOk): 3 to 24 letters, digits, - or _.
        public static bool RoomOk(string room)
        {
            if (room.Length < 3 || room.Length > 24) return false;
            foreach (char c in room)
            {
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
            }
            return true;
        }

        // A ready room name, as the game's Host page offers one (Options::RandomRoomName): a plain word, a dash, four digits.
        public static string RandomRoom()
        {
            string[] words = new string[] { "forest", "lake", "field", "river", "valley", "meadow", "canyon", "grove", "cliff", "marsh", "harbor", "summit" };
            Random r = new Random();
            return words[r.Next(words.Length)] + "-" + r.Next(1000, 10000);
        }

        public static string SetHostWho(string top, string who)
        {
            string w = who.Trim().ToLowerInvariant();
            if (w != "friends" && w != "public" && w != "steam") return "Who can join is friends, public or steam. It was not saved.";
            return Change(top, delegate(string t)
            {
                t = w == "public" ? Ini.Set(t, "public_game", "on", true) : Ini.Unset(t, "public_game");
                t = w == "steam" ? Ini.Set(t, "friends_only", "on", true) : Ini.Unset(t, "friends_only");
                // (a public game needs its name on the list: the game's Host page makes one too, its HostNow does not)
                string room = Ini.Get(t, "relay_room");
                if (w == "public" && (room == null || !RoomOk(room.Trim()))) t = Ini.Set(t, "relay_room", RandomRoom(), true);
                return t;
            });
        }

        public static int HostPlayers(string top)
        {
            string v = Ini.Get(Read(OptionsFile(top)), "max_players");
            int n;
            if (v == null || v.Length == 0 || v.Length > 2 || !Int32.TryParse(v, System.Globalization.NumberStyles.None, System.Globalization.CultureInfo.InvariantCulture, out n)) return 4;
            return Math.Max(MinPlayers, Math.Min(MaxPlayers, n));
        }

        public static string SetHostPlayers(string top, string players)
        {
            int n;
            if (!Int32.TryParse(players.Trim(), System.Globalization.NumberStyles.None, System.Globalization.CultureInfo.InvariantCulture, out n) || n < MinPlayers || n > MaxPlayers)
                return "A game has " + MinPlayers + " to " + MaxPlayers + " players. It was not saved.";
            return Change(top, delegate(string t) { return Ini.Set(t, "max_players", n.ToString(System.Globalization.CultureInfo.InvariantCulture), true); });
        }

        public static string HostRoom(string top)
        {
            string v = Ini.Get(Read(OptionsFile(top)), "relay_room");
            return v == null ? "" : v.Trim();
        }

        public static string SetHostRoom(string top, string room)
        {
            string r = room.Trim();
            if (r.Length > 0 && !RoomOk(r)) return "A room name has 3 to 24 letters, digits, - or _. It was not saved.";
            if (r.Length == 0 && HostWho(top) == "public") return "A public game needs a room name: it is its name on the public list. It was not saved.";
            return Change(top, delegate(string t) { return r.Length == 0 ? Ini.Unset(t, "relay_room") : Ini.Set(t, "relay_room", r, true); });
        }

        // Approve joins: a public game's own line (public_approve_joins, on unless off), a private game's approve_joins.
        public static bool HostApprove(string top)
        {
            string text = Read(OptionsFile(top));
            return On(Ini.Get(text, "public_game")) ? !Off(Ini.Get(text, "public_approve_joins")) : On(Ini.Get(text, "approve_joins"));
        }

        public static string SetHostApprove(string top, string value)
        {
            string v = value.Trim().ToLowerInvariant();
            if (v != "on" && v != "off") return "Approve joins is on or off. It was not saved.";
            return Change(top, delegate(string t)
            {
                if (On(Ini.Get(t, "public_game"))) return v == "on" ? Ini.Unset(t, "public_approve_joins") : Ini.Set(t, "public_approve_joins", "off", true);
                return v == "on" ? Ini.Set(t, "approve_joins", "on", true) : Ini.Unset(t, "approve_joins");
            });
        }

        private static int RowOf(string[][] rows, string value)
        {
            for (int i = 0; i < rows.Length; i++) { if (String.Equals(rows[i][0], value, StringComparison.Ordinal)) return i; }
            return -1;
        }

        // The row of the file's value; a value the game would not know counts as its first (as the game reads it).
        public static int TrialArena(string top)
        {
            string v = Ini.Get(Read(OptionsFile(top)), "trial_arena");
            return Math.Max(0, RowOf(Arenas, v == null || v == "BarinadeStage" ? "" : v.Trim()));
        }

        public static int TrialKit(string top)
        {
            string v = Ini.Get(Read(OptionsFile(top)), "trial_kit");
            return Math.Max(0, RowOf(Kits, v == null ? "" : v.Trim()));
        }

        public static bool TrialShrines(string top)
        {
            string v = Ini.Get(Read(OptionsFile(top)), "trial_shrines");
            return String.IsNullOrEmpty(v) || On(v);
        }

        private static string SetRow(string top, string key, string[][] rows, string value, string what)
        {
            int at = RowOf(rows, value.Trim());
            if (at < 0) return "Not " + what + ". It was not saved.";
            return Change(top, delegate(string t) { return at == 0 ? Ini.Unset(t, key) : Ini.Set(t, key, rows[at][0], true); });
        }

        public static string SetTrialArena(string top, string value) { return SetRow(top, "trial_arena", Arenas, value, "an arena"); }
        public static string SetTrialKit(string top, string value) { return SetRow(top, "trial_kit", Kits, value, "a kit"); }

        public static string SetTrialShrines(string top, string value)
        {
            string v = value.Trim().ToLowerInvariant();
            if (v != "on" && v != "off") return "Shrines are on or off. It was not saved.";
            return Change(top, delegate(string t) { return v == "on" ? Ini.Unset(t, "trial_shrines") : Ini.Set(t, "trial_shrines", "off", true); });
        }

        // The relay the game hosts and joins rooms through, as its Relay row names it (never its key).
        public static string HostRelay(string top)
        {
            string v = Ini.Get(Read(OptionsFile(top)), "relay");
            v = v == null ? "" : v.Trim();
            return v.Length == 0 ? "Squadala relay" : v;
        }

        // The same as an address: the kit's own when the file names none (hookshot/src/coop_title_menu.h kDefaultRelay).
        public const string DefaultRelay = "159.54.182.85:27530";
        public static string Relay(string top)
        {
            string v = Ini.Get(Read(OptionsFile(top)), "relay");
            return String.IsNullOrEmpty(v) || v.Trim().Length == 0 ? DefaultRelay : v.Trim();
        }
    }

    // The one-shot session request (design-launcher-session-ui phase 2, hookshot/src/coop_session_request.h): the file the
    // game takes once at its title and then hosts, or joins what is on the clipboard, through its own Host / Join code.
    // Only "request = 1", "made = <UTC seconds>" and "action = host | join" are ever in it: no code, password, room or
    // address. The game does a request up to 300 s old, so while this window's start runs (a build may take 45 minutes)
    // the file is made anew about every 30 s, through a new file moved over the old one; a file that is gone was taken by
    // the game and is never made again.
    internal static class Request
    {
        public const string FileName = "session-request.ini";

        // Beside the game's coop.ini (CoopFiles::PlayerDir); null when the game was never started on this PC.
        public static string File()
        {
            string coop = Settings.CoopIni();
            return coop == null ? null : Path.Combine(Path.GetDirectoryName(coop), FileName);
        }

        private static byte[] Text(string asked)
        {
            // ("host trial": a host that opens the game's Trial of Courage page once it hosts)
            string action = asked == "host trial" ? "host\r\nmode = trial" : asked;
            long now = (long)(DateTime.UtcNow - new DateTime(1970, 1, 1, 0, 0, 0, DateTimeKind.Utc)).TotalSeconds;
            return new UTF8Encoding(false).GetBytes("request = 1\r\nmade = " + now.ToString(System.Globalization.CultureInfo.InvariantCulture) + "\r\naction = " + action + "\r\n");
        }

        private static void Fresh(string fresh, string action)
        {
            byte[] b = Text(action);
            using (FileStream f = new FileStream(fresh, FileMode.Create, FileAccess.Write, FileShare.None))
            {
                f.Write(b, 0, b.Length);
                f.Flush(true);
            }
        }

        // The request made (an older one replaced). Null, else why not.
        public static string Make(string action)
        {
            string file = File();
            if (file == null) return "The game makes its settings folder at its first start. Press Play once, then " + (action == "join" ? "join" : action == "trial" ? "start a Trial" : "host") + " from here.";
            string fresh = file + ".launcher-new";
            try
            {
                Fresh(fresh, action);
                if (System.IO.File.Exists(file)) System.IO.File.Replace(fresh, file, null, true);
                else System.IO.File.Move(fresh, file);
                return null;
            }
            catch (Exception e)
            {
                try { System.IO.File.Delete(fresh); } catch (Exception) { }
                return "Could not ask the game to " + (action == "trial" ? "start the Trial" : action == "join" ? "join" : "host") + ": " + e.Message;
            }
        }

        // "made" anew. False: the file is gone (the game took it): the caller stops and never makes it again.
        public static bool Stamp(string action)
        {
            string file = File();
            if (file == null || !System.IO.File.Exists(file)) return false;
            string fresh = file + ".launcher-new";
            try
            {
                Fresh(fresh, action);
                System.IO.File.Replace(fresh, file, null, true);   // (fails when the old one is gone: never a new request)
                return true;
            }
            catch (Exception)
            {
                try { System.IO.File.Delete(fresh); } catch (Exception) { }
                return System.IO.File.Exists(file);     // (in use for a moment: the next stamp tries again)
            }
        }

        public static bool There()
        {
            string file = File();
            return file != null && System.IO.File.Exists(file);
        }

        // The start failed, was cancelled, or the join's clipboard changed: nothing is left to act at a later start.
        public static void Drop()
        {
            string file = File();
            if (file == null) return;
            try { System.IO.File.Delete(file); } catch (Exception) { }
            try { System.IO.File.Delete(file + ".launcher-new"); } catch (Exception) { }
        }
    }

    // The clipboard's text (a join's line goes to the game through it, as the game's own "Paste code and join" reads it; the
    // game puts a host's code there). Never logged. OOT_COOP_LAUNCHER_CLIP_FILE (tests): that file's text stands for it.
    internal static class Clip
    {
        private static readonly string stand = Environment.GetEnvironmentVariable("OOT_COOP_LAUNCHER_CLIP_FILE");
        [DllImport("user32.dll")] private static extern uint GetClipboardSequenceNumber();

        // A number that changes when the clipboard does (0: not known).
        public static long Serial()
        {
            if (!String.IsNullOrEmpty(stand))
            {
                try { return System.IO.File.Exists(stand) ? System.IO.File.GetLastWriteTimeUtc(stand).Ticks ^ new FileInfo(stand).Length : 1; } catch (Exception) { return 0; }
            }
            try { return GetClipboardSequenceNumber(); } catch (Exception) { return 0; }
        }

        public static string Get()
        {
            try
            {
                if (!String.IsNullOrEmpty(stand)) return System.IO.File.Exists(stand) ? System.IO.File.ReadAllText(stand) : "";
                return Clipboard.ContainsText() ? Clipboard.GetText() : "";
            }
            catch (Exception) { return ""; }
        }

        // A join's line is on it no more. One that cannot be read now (another program has it open) is not a changed one.
        public static bool Lost(string line)
        {
            try
            {
                if (!String.IsNullOrEmpty(stand)) return Get() != line;
                return (Clipboard.ContainsText() ? Clipboard.GetText() : "") != line;
            }
            catch (Exception) { return false; }
        }

        public static bool Set(string text)
        {
            try
            {
                if (!String.IsNullOrEmpty(stand)) { System.IO.File.WriteAllText(stand, text); return true; }
                Clipboard.SetDataObject(text, true, 8, 50);
                return true;
            }
            catch (Exception) { return false; }
        }
    }

    // The public games of the Join page (design-launcher-session-ui phase 3): the kit's own server program asks the relay
    // ("coop_server --list-rooms <relay>", server/room_list_json.hpp: the same code as the game's list) and prints JSON. It
    // runs hidden, on a thread of its own, only when the player opens the Join page or presses Refresh, and is ended after
    // 12 s, when this window closes and before a start runs. Every name in it was typed by a stranger: read as data, cleaned
    // (Clean) and drawn, never a path, a command line or a text with access keys.
    internal static class Rooms
    {
        public const string ServerExe = Kit.HomeName + "\\server\\coop_server.exe";
        public const string Idle = "Press Refresh to look for public games.";
        public const string Asking = "Looking for public games...";
        public const string None = "No public games right now. Host one: Host a game, Anyone (public list).";
        public const string Silent = "The game list does not answer. Check your internet connection, then press Refresh. A friend's code still joins.";
        public const string Unread = "The game list's answer could not be read. Press Refresh to try again.";
        public const string BadRelay = "The game list's server (Relay) is not right. Clear it in the game: Settings, Relay.";
        public const string Off = "This kit cannot list public games here. They are listed in the game: Multiplayer tab (F1), Join a game.";
        private const int KillAfterMs = 12000, MaxText = 262144, MaxRooms = 100;

        public sealed class Room
        {
            public string Name = "";        // the room's name: letters, digits, - and _ only
            public string Title = "";       // the name it is listed under, cleaned; the room's name when that is the same
            public string Facts = "";       // the second line: what it plays, or why it cannot be joined
            public string Players = "";     // "2/4"
            public string Not = "";         // why there is no Join ("Full", "Newer version", "Older version"), else empty
            public string Why = "";         // the same as a sentence
            public string Join = "";        // the line the game's "Paste code and join" takes
            public bool Password;           // its host's password must be typed (the line has none)
        }

        public sealed class Answer
        {
            public readonly List<Room> List = new List<Room>();
            public string State = "";       // why there is no room to show, else empty
        }

        // A relay's address as it may go into a command line: a name or numbers, and a port.
        public static bool RelayOk(string relay)
        {
            int colon = relay.LastIndexOf(':');
            string host = colon < 0 ? relay : relay.Substring(0, colon);
            int port = 27530;
            if (colon >= 0 && (!Int32.TryParse(relay.Substring(colon + 1), System.Globalization.NumberStyles.None, System.Globalization.CultureInfo.InvariantCulture, out port) || port < 1 || port > 65535)) return false;
            if (host.Length == 0 || host.Length > 253) return false;
            foreach (char c in host) { if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-')) return false; }
            return true;
        }

        // A stranger's text as it may be shown: one line, no control, direction or joining characters, no halves of a pair,
        // at most two marks on a letter, at most "most" letters.
        public static string Clean(string text, int most)
        {
            StringBuilder sb = new StringBuilder();
            int shown = 0, marks = 0;
            bool space = false;
            for (int i = 0; i < text.Length && shown < most; i++)
            {
                int size = Char.IsSurrogatePair(text, i) ? 2 : 1;
                System.Globalization.UnicodeCategory cat = System.Globalization.CharUnicodeInfo.GetUnicodeCategory(text, i);
                string one = text.Substring(i, size);
                i += size - 1;
                if (one == "\n" || one == "\r" || one == "\t") { space = sb.Length > 0; continue; }
                switch (cat)
                {
                    case System.Globalization.UnicodeCategory.Control:
                    case System.Globalization.UnicodeCategory.Format:
                    case System.Globalization.UnicodeCategory.Surrogate:
                    case System.Globalization.UnicodeCategory.PrivateUse:
                    case System.Globalization.UnicodeCategory.OtherNotAssigned:
                        continue;
                    case System.Globalization.UnicodeCategory.SpaceSeparator:
                    case System.Globalization.UnicodeCategory.LineSeparator:
                    case System.Globalization.UnicodeCategory.ParagraphSeparator:
                        space = sb.Length > 0;
                        continue;
                    case System.Globalization.UnicodeCategory.NonSpacingMark:
                    case System.Globalization.UnicodeCategory.EnclosingMark:
                    case System.Globalization.UnicodeCategory.SpacingCombiningMark:
                        if (sb.Length == 0 || space || ++marks > 2) continue;
                        sb.Append(one);
                        continue;
                }
                if (space) { sb.Append(' '); shown++; space = false; }
                sb.Append(one);
                shown++;
                marks = 0;
            }
            return sb.ToString().Trim();
        }

        private static object Of(Dictionary<string, object> d, string key)
        {
            object v;
            return d.TryGetValue(key, out v) ? v : null;
        }
        private static string Str(Dictionary<string, object> d, string key) { return (Of(d, key) as string) ?? ""; }
        private static bool Yes(Dictionary<string, object> d, string key) { object v = Of(d, key); return v is bool && (bool)v; }
        private static int Num(Dictionary<string, object> d, string key) { object v = Of(d, key); return v is int && (int)v >= 0 && (int)v <= 255 ? (int)v : 0; }

        // The program's answer. Anything that is not the list it should be is Unread, a room that makes no sense is left out.
        public static Answer Read(string json)
        {
            Answer a = new Answer();
            try
            {
                System.Web.Script.Serialization.JavaScriptSerializer js = new System.Web.Script.Serialization.JavaScriptSerializer();
                js.MaxJsonLength = MaxText;
                js.RecursionLimit = 8;
                Dictionary<string, object> all = js.DeserializeObject(json) as Dictionary<string, object>;
                object[] rooms = all == null || !(Of(all, "list") is int) || (int)Of(all, "list") != 1 ? null : Of(all, "rooms") as object[];
                if (rooms == null) { a.State = Unread; return a; }
                foreach (object o in rooms)
                {
                    Dictionary<string, object> d = o as Dictionary<string, object>;
                    if (d == null || a.List.Count >= MaxRooms) continue;
                    Room r = One(d);
                    if (r != null) a.List.Add(r);
                }
                if (a.List.Count == 0) a.State = None;
            }
            catch (Exception)
            {
                a.List.Clear();
                a.State = Unread;
            }
            return a;
        }

        private static Room One(Dictionary<string, object> d)
        {
            Room r = new Room();
            r.Name = Str(d, "room");
            if (!Settings.RoomOk(r.Name)) return null;
            r.Title = Clean(Str(d, "host"), 32);
            if (r.Title.Length == 0) r.Title = r.Name;
            int players = Num(d, "players"), max = Num(d, "max");
            r.Players = max > 0 ? players + "/" + max : players.ToString();
            r.Password = !Yes(d, "public");
            r.Join = Str(d, "join");
            // (one line of plain characters for this very room, a password in it exactly when it is a public game)
            bool line = r.Join.Length <= 400 && r.Join.StartsWith(r.Name + "@", StringComparison.Ordinal) && (r.Join.IndexOf(' ') < 0) == r.Password;
            foreach (char c in r.Join) { if (c < 0x20 || c > 0x7E) line = false; }
            if (!line) return null;

            string version = Str(d, "version");
            if (version == "newer") { r.Not = "Newer version"; r.Facts = "You need to update: Kit and help, Update now."; }
            else if (version != "same") { r.Not = "Older version"; r.Facts = "Its host needs to update."; }
            else if (max > 0 && players >= max) r.Not = "Full";
            else if (!Yes(d, "joinable")) r.Not = "Closed";
            r.Why = r.Not.Length == 0 ? "" : r.Facts.Length > 0 ? r.Not + ". " + r.Facts : r.Not == "Full" ? "That game is full." : "That game cannot be joined now.";
            if (r.Facts.Length > 0) return r;
            List<string> facts = new List<string>();
            if (Yes(d, "official")) facts.Add("Official public game");
            if (r.Password) facts.Add("Asks its host's password");
            string level = Str(d, "difficulty");
            if (level == "automatic" || level == "normal" || level == "easy" || level == "hard" || level == "custom")
                facts.Add(Char.ToUpperInvariant(level[0]) + level.Substring(1) + (Yes(d, "scaled") || level == "automatic" || level == "normal" ? "" : " (not scaled)"));
            string world = Clean(Str(d, "world"), 48);
            if (world.Length > 0) facts.Add(world);
            r.Facts = facts.Count == 0 ? "Public game" : String.Join(", ", facts.ToArray());
            return r;
        }

        private static readonly object gate = new object();
        private static Process now;             // the program while it asks
        private static int stops;               // how often Stop was called: an ask from before the last one starts no program
        public static int Turn { get { lock (gate) return stops; } }

        [DllImport("kernel32.dll")] private static extern uint SetErrorMode(uint mode);

        // Blocks for up to 12 s (its own thread). Never throws. "turn": Turn as the ask was made, on the window's thread.
        public static Answer Ask(string top, int turn)
        {
            Answer a = new Answer();
            string relay = Settings.Relay(top);
            string exe = Path.Combine(top, ServerExe);
            if (!File.Exists(exe)) { a.State = Off; return a; }
            if (!RelayOk(relay)) { a.State = BadRelay; return a; }
            Process p = null;
            try
            {
                ProcessStartInfo si = new ProcessStartInfo(exe, "--list-rooms " + relay);
                si.UseShellExecute = false;
                si.CreateNoWindow = true;
                si.RedirectStandardOutput = true;
                si.RedirectStandardError = true;
                si.WorkingDirectory = Path.GetDirectoryName(exe);
                lock (gate)
                {
                    if (turn != stops) { a.State = Silent; return a; }      // (a start or the window's end came first)
                    uint had = SetErrorMode(0x8003);    // (a kit with a file missing: an exit code, never Windows' own message box)
                    try { p = Process.Start(si); } finally { SetErrorMode(had); }
                    now = p;
                }
                p.BeginErrorReadLine();                 // (read so it never waits for room; its text is not needed)
                StringBuilder sb = new StringBuilder();
                using (System.Threading.Timer limit = new System.Threading.Timer(delegate { Stop(); }, null, KillAfterMs, System.Threading.Timeout.Infinite))
                {
                    char[] buf = new char[4096];
                    int n;
                    while ((n = p.StandardOutput.Read(buf, 0, buf.Length)) > 0)
                    {
                        sb.Append(buf, 0, n);
                        if (sb.Length > MaxText) { Stop(); a.State = Unread; return a; }
                    }
                    p.WaitForExit();
                }
                // 0: the list. 3: no answer. -1: ended by Stop. 2: an older coop_server, which does not know --list-rooms.
                if (p.ExitCode == 0) return Read(sb.ToString());
                a.State = p.ExitCode == 3 || p.ExitCode == -1 ? Silent : Off;
            }
            catch (Exception) { a.State = Off; }        // (blocked, or not a program of this Windows)
            finally
            {
                lock (gate) { if (now == p) now = null; }
                if (p != null) p.Dispose();
            }
            return a;
        }

        // The program ended now: the kit's start and its update take a running coop_server.exe for a hosted game.
        public static void Stop()
        {
            lock (gate)
            {
                stops++;
                if (now == null) return;
                try { now.Kill(); now.WaitForExit(1000); } catch (Exception) { }
            }
        }
    }

    // The window's colours: the owner's art's own (sand, dark brown, cream wings, the fairies' colours). Windows high
    // contrast (or OOT_COOP_LAUNCHER_PLAIN=1, for its pictures): none of them, the system's colours, no shadows.
    internal static class Look
    {
        private static readonly bool asked = Environment.GetEnvironmentVariable("OOT_COOP_LAUNCHER_PLAIN") == "1";
        public static bool Plain { get { return asked || SystemInformation.HighContrast; } }
        private static Color C(int rgb, Color plain) { return Plain ? plain : Color.FromArgb(255, Color.FromArgb(rgb)); }
        public static Color Sand { get { return C(0xE4C295, SystemColors.Window); } }           // the window (the art's background)
        public static Color SandLow { get { return C(0xD8B27E, SystemColors.Window); } }        // its lower edge, the status band
        public static Color Ink { get { return C(0x4A2414, SystemColors.WindowText); } }        // text (8.0:1 on sand)
        public static Color Soft { get { return C(0x6E341E, SystemColors.WindowText); } }       // second text (5.7:1 on sand)
        public static Color Brown { get { return C(0x6E341E, SystemColors.Highlight); } }       // the chosen thing, a page's main button
        public static Color BrownOver { get { return C(0x86452B, SystemColors.Highlight); } }
        public static Color OnBrown { get { return C(0xFBF1DE, SystemColors.HighlightText); } }
        public static Color Card { get { return C(0xFBF1DE, SystemColors.Window); } }
        public static Color CardOver { get { return C(0xFFFAF0, SystemColors.Window); } }
        public static Color Paper { get { return C(0xFFFBF2, SystemColors.Window); } }          // a box to type in, a track
        public static Color Line { get { return C(0xCDA574, SystemColors.WindowText); } }
        public static Color Bar { get { return C(0x4A2414, SystemColors.Window); } }            // the header
        public static Color OnBar { get { return C(0xFBF1DE, SystemColors.WindowText); } }
        public static Color OnBarSoft { get { return C(0xE4C295, SystemColors.WindowText); } }
        public static Color Gold { get { return C(0xF0AE4E, SystemColors.Highlight); } }        // Play
        public static Color GoldOver { get { return C(0xFAC56C, SystemColors.Highlight); } }
        public static Color OnGold { get { return C(0x3A1A0D, SystemColors.HighlightText); } }
        public static Color Gone { get { return C(0x8E6F58, SystemColors.GrayText); } }         // a thing that is off now
        public static Color Good { get { return C(0x58751F, SystemColors.Highlight); } }        // on, chosen (the art's green, darker)
        public static readonly Color[] Fairies = new Color[] { Color.FromArgb(0x67, 0x80, 0x87), Color.FromArgb(0xBE, 0x51, 0x3C), Color.FromArgb(0xB1, 0xBF, 0x64), Color.FromArgb(0xD6, 0x8B, 0x40) };

        public static Color Mix(Color a, Color b, float t)
        {
            if (t <= 0F) return a;
            if (t >= 1F) return b;
            return Color.FromArgb((int)(a.A + (b.A - a.A) * t), (int)(a.R + (b.R - a.R) * t), (int)(a.G + (b.G - a.G) * t), (int)(a.B + (b.B - a.B) * t));
        }
    }

    internal static class Draw
    {
        public static GraphicsPath Round(RectangleF r, float rad)
        {
            GraphicsPath p = new GraphicsPath();
            float d = Math.Min(rad * 2F, Math.Min(r.Width, r.Height));
            if (d < 1F) { p.AddRectangle(r); return p; }
            p.AddArc(r.X, r.Y, d, d, 180, 90);
            p.AddArc(r.Right - d, r.Y, d, d, 270, 90);
            p.AddArc(r.Right - d, r.Bottom - d, d, d, 0, 90);
            p.AddArc(r.X, r.Bottom - d, d, d, 90, 90);
            p.CloseFigure();
            return p;
        }

        public static void Fill(Graphics g, RectangleF r, float rad, Color c)
        {
            using (GraphicsPath p = Round(r, rad)) using (SolidBrush b = new SolidBrush(c)) g.FillPath(b, p);
        }

        public static void Stroke(Graphics g, RectangleF r, float rad, Color c, float w)
        {
            using (GraphicsPath p = Round(r, rad)) using (Pen pen = new Pen(c, w)) g.DrawPath(pen, p);
        }

        // A soft shadow under a rounded box (nothing in high contrast).
        public static void Shadow(Graphics g, RectangleF r, float rad, float size, float down, int alpha)
        {
            if (Look.Plain || size < 1F) return;
            int n = Math.Max(3, Math.Min(10, (int)Math.Ceiling(size)));
            using (SolidBrush b = new SolidBrush(Color.FromArgb(Math.Max(1, alpha / n), 0x3A, 0x1A, 0x0D)))
            {
                for (int i = n; i >= 1; i--)
                {
                    float grow = size * i / n;
                    RectangleF s = RectangleF.Inflate(r, grow, grow);
                    s.Offset(0, down);
                    using (GraphicsPath p = Round(s, rad + grow)) g.FillPath(b, p);
                }
            }
        }

        public static void Text(Graphics g, string s, Font f, Rectangle r, Color c, TextFormatFlags how)
        {
            TextRenderer.DrawText(g, s, f, r, c, how | TextFormatFlags.NoPadding);
        }

        public static Size Measure(string s, Font f, int width, TextFormatFlags how)
        {
            return TextRenderer.MeasureText(s, f, new Size(width <= 0 ? Int32.MaxValue : width, Int32.MaxValue), how | TextFormatFlags.NoPadding);
        }

        // A tick, in a box.
        public static void Tick(Graphics g, RectangleF r, Color c, float w)
        {
            using (Pen p = new Pen(c, w))
            {
                p.StartCap = LineCap.Round; p.EndCap = LineCap.Round; p.LineJoin = LineJoin.Round;
                g.DrawLines(p, new PointF[] { new PointF(r.X + r.Width * 0.24F, r.Y + r.Height * 0.52F), new PointF(r.X + r.Width * 0.44F, r.Y + r.Height * 0.70F), new PointF(r.X + r.Width * 0.76F, r.Y + r.Height * 0.32F) });
            }
        }
    }

    // The owner's drawing, cut into its parts (the four fairies and the sprout; resources art-<name>.png of this exe), each
    // drawn at the height asked.
    internal static class Art
    {
        private static readonly Dictionary<string, Image> whole = new Dictionary<string, Image>();
        private static readonly Dictionary<string, Bitmap> sized = new Dictionary<string, Bitmap>();

        public static Bitmap Get(string name, int height)
        {
            string key = name + "@" + height;
            Bitmap b;
            if (sized.TryGetValue(key, out b)) return b;
            Image src;
            if (!whole.TryGetValue(name, out src))
            {
                Stream png = Assembly.GetExecutingAssembly().GetManifestResourceStream("art-" + name + ".png");
                src = png == null ? null : Image.FromStream(png);
                whole[name] = src;
            }
            if (src == null || height < 2) return null;
            int w = Math.Max(1, (int)Math.Round(src.Width * (double)height / src.Height));
            b = new Bitmap(w, height, PixelFormat.Format32bppPArgb);
            using (Graphics g = Graphics.FromImage(b))
            {
                g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                using (ImageAttributes a = new ImageAttributes())
                {
                    a.SetWrapMode(WrapMode.TileFlipXY);
                    g.DrawImage(src, new Rectangle(0, 0, w, height), 0, 0, src.Width, src.Height, GraphicsUnit.Pixel, a);
                }
            }
            sized[key] = b;
            return b;
        }

        // The height at which the part is no wider than maxW and no higher than maxH.
        public static int Fit(string name, int maxW, int maxH)
        {
            Get(name, 2);
            Image src;
            if (!whole.TryGetValue(name, out src) || src == null) return maxH;
            return Math.Max(2, Math.Min(maxH, (int)(maxW * (double)src.Height / src.Width)));
        }

        public static void Put(Graphics g, string name, int height, float x, float y)
        {
            Bitmap b = Get(name, height);
            if (b != null) g.DrawImage(b, new RectangleF(x, y, b.Width, b.Height), new RectangleF(0, 0, b.Width, b.Height), GraphicsUnit.Pixel);
        }
    }

    // One drawn thing of the window: it paints the window's own picture behind itself (so cards, shadows and the art show
    // through its corners), then itself. Pad: room around its body for its shadow and its focus ring. Hot: 0 to 1, how far
    // the pointer's highlight has come (the window moves it in a few steps; at once when Windows' animations are off).
    internal class Piece : Control
    {
        public readonly LauncherForm Win;
        public int Pad;
        public int Page = -1;           // the page it is on (-1: every page)
        public bool Shown = true;       // shown when its page is (a row that is not there now: false)
        public bool Dark;               // on the header or the hero: light text and ring
        public bool ShowRing;           // (--shot focus: the ring drawn without the focus)
        public float Hot;
        protected bool over, down;

        public Piece(LauncherForm win, bool takesFocus)
        {
            Win = win;
            SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            SetStyle(ControlStyles.Selectable, takesFocus);
            SetStyle(ControlStyles.StandardDoubleClick, false);
            TabStop = takesFocus;
        }

        public Rectangle Body { get { return new Rectangle(Pad, Pad, Width - 2 * Pad, Height - 2 * Pad); } }
        public virtual float Want { get { return over && Enabled ? 1F : 0F; } }
        protected int S(int at100) { return Win.S(at100); }
        protected TextFormatFlags Cues { get { return ShowKeyboardCues ? TextFormatFlags.Default : TextFormatFlags.HidePrefix; } }
        protected bool Ringed { get { return ShowRing || (Focused && Enabled); } }

        protected override void OnPaintBackground(PaintEventArgs e) { }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            Win.Backdrop(g, this);
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.PixelOffsetMode = PixelOffsetMode.HighQuality;
            Render(g);
        }

        protected virtual void Render(Graphics g) { }
        // (--shot: every text of it that does not fit)
        public virtual void Cut(List<string> cut) { }

        protected void Ring(Graphics g, RectangleF r, float rad)
        {
            if (!Ringed) return;
            float w = Math.Max(2F, S(2));
            RectangleF o = RectangleF.Inflate(r, w + 0.5F, w + 0.5F);
            Draw.Stroke(g, o, rad + w, Dark && !Look.Plain ? Look.OnBar : Look.Ink, w);
        }

        protected override void OnMouseEnter(EventArgs e) { base.OnMouseEnter(e); over = true; Win.Glide(this); }
        protected override void OnMouseLeave(EventArgs e) { base.OnMouseLeave(e); over = false; down = false; Win.Glide(this); }
        protected override void OnMouseDown(MouseEventArgs e)
        {
            base.OnMouseDown(e);
            if (e.Button != MouseButtons.Left) return;
            down = true;
            if (CanSelect) Focus();
            Invalidate();
        }
        protected override void OnMouseUp(MouseEventArgs e) { base.OnMouseUp(e); down = false; Invalidate(); }
        protected override void OnGotFocus(EventArgs e) { base.OnGotFocus(e); Invalidate(); }
        protected override void OnLostFocus(EventArgs e) { base.OnLostFocus(e); Invalidate(); }
        protected override void OnEnabledChanged(EventArgs e) { base.OnEnabledChanged(e); if (!Enabled) { over = false; down = false; Hot = Want; } Invalidate(); }
        protected override void OnTextChanged(EventArgs e) { base.OnTextChanged(e); Invalidate(); }

        protected override bool ProcessMnemonic(char c)
        {
            if (!Visible || !Enabled || !IsMnemonic(c, Text)) return false;
            Mnemonic();
            return true;
        }
        protected virtual void Mnemonic() { if (CanSelect) Focus(); }

        protected static string Bare(string text)
        {
            return text.Replace("&&", "\u0001").Replace("&", "").Replace("\u0001", "&");
        }
    }

    // A text. Wrap: its words wrap in its box. MayCut: a line that may be longer than its box (ends in "...").
    internal sealed class Txt : Piece
    {
        public Color Colour = Color.Empty;
        public bool Wrap, MayCut, Centre, NoKeys;
        public string Idle = "";        // what it says, quieter, while it has nothing to say

        public Txt(LauncherForm win) : base(win, false)
        {
            AccessibleRole = AccessibleRole.StaticText;
        }

        private TextFormatFlags How
        {
            get
            {
                TextFormatFlags f = (NoKeys ? TextFormatFlags.NoPrefix : Cues) | (Centre ? TextFormatFlags.HorizontalCenter : TextFormatFlags.Left);
                if (Wrap) f |= TextFormatFlags.WordBreak;
                else f |= TextFormatFlags.SingleLine;
                if (MayCut) f |= TextFormatFlags.EndEllipsis;
                return f;
            }
        }

        protected override void Render(Graphics g)
        {
            Color c = !Colour.IsEmpty && !Look.Plain ? Colour : Dark && !Look.Plain ? Look.OnBar : Look.Ink;
            if (Text.Length == 0 && Idle.Length > 0) { Draw.Text(g, Idle, Font, ClientRectangle, Look.Soft, How); return; }
            Draw.Text(g, Text, Font, ClientRectangle, c, How);
        }

        public override void Cut(List<string> cut)
        {
            if (MayCut || Text.Length == 0) return;
            Size need = Draw.Measure(Text, Font, Wrap ? Width : 0, How & ~TextFormatFlags.EndEllipsis);
            if (need.Width > Width || need.Height > Height || Right > Parent.ClientSize.Width || Bottom > Parent.ClientSize.Height) cut.Add(Text);
        }

        // (as a label: its access key goes to the thing after it)
        protected override bool ProcessMnemonic(char c)
        {
            if (NoKeys || !Visible || !IsMnemonic(c, Text)) return false;
            Win.SelectNextControl(this, true, true, true, false);     // (nested: a Field's text box)
            return true;
        }
    }

    // A button. Kind: 0 a button, 1 a page's main button, 2 a header tab, 3 Play, 4 Back, 5 the player card (its tunic's
    // colour, its name and a second line).
    internal sealed class Btn : Piece, IButtonControl
    {
        public readonly int Kind;
        private bool chosen;
        public Color Dot = Color.Empty, Dot2 = Color.Empty;
        public string Line2 = "";
        private DialogResult result = DialogResult.None;

        public Btn(LauncherForm win, int kind) : base(win, true)
        {
            Kind = kind;
            Dark = kind == 2 || kind == 3 || kind == 5;
            AccessibleRole = kind == 2 ? AccessibleRole.PageTab : AccessibleRole.PushButton;
        }

        public bool Chosen { get { return chosen; } set { if (chosen != value) { chosen = value; Invalidate(); } } }
        public DialogResult DialogResult { get { return result; } set { result = value; } }
        public void NotifyDefault(bool value) { }
        public void PerformClick() { if (Visible && Enabled) OnClick(EventArgs.Empty); }
        protected override void Mnemonic() { if (CanSelect) Focus(); PerformClick(); }
        protected override void OnKeyDown(KeyEventArgs e)
        {
            base.OnKeyDown(e);
            if (e.KeyCode == Keys.Space) { e.Handled = true; PerformClick(); }
        }

        private Font Bold { get { return Win.F(Kind == 3 ? 15F : Kind == 1 ? 11.5F : 9.75F, Kind == 0 || Kind == 4 ? FontStyle.Regular : FontStyle.Bold); } }

        protected override void Render(Graphics g)
        {
            RectangleF r = Body;
            bool plain = Look.Plain;
            float rad = Kind == 2 || Kind == 4 || Kind == 5 ? r.Height / 2F : Kind == 3 ? S(14) : S(9);
            Color fill, text, edge = Color.Empty;
            float press = down && Enabled ? 1F : 0F;
            switch (Kind)
            {
                case 1:
                    fill = Look.Mix(Look.Brown, Look.BrownOver, Hot); text = Look.OnBrown;
                    if (press > 0) fill = plain ? fill : Look.Ink;
                    break;
                case 2:
                    fill = chosen ? (plain ? Look.Brown : Look.OnBar) : plain ? Look.Bar : Color.FromArgb((int)(46 * Hot), Look.OnBar);
                    text = chosen ? (plain ? Look.OnBrown : Look.Bar) : Look.OnBar;
                    if (plain) edge = Look.Ink;
                    break;
                case 3:
                    fill = Look.Mix(Look.Gold, Look.GoldOver, Hot); text = Look.OnGold;
                    break;
                case 5:
                    fill = plain ? Look.Bar : Color.FromArgb(28 + (int)(30 * Hot), Look.OnBar); text = Look.OnBar;
                    edge = plain ? Look.Ink : Color.FromArgb(90, Look.OnBar);
                    break;
                default:
                    fill = Look.Mix(Look.Card, Look.CardOver, Hot); text = Look.Ink;
                    edge = Look.Mix(Look.Line, Look.Brown, plain ? 1F : Hot);
                    if (press > 0 && !plain) fill = Look.Sand;
                    break;
            }
            if (!Enabled)
            {
                fill = plain ? Look.Card : Kind == 3 ? Color.FromArgb(0x9A, 0x6A, 0x4C) : Look.Mix(Look.Sand, Look.Card, 0.35F);
                text = plain ? Look.Gone : Kind == 3 ? Color.FromArgb(0x4A, 0x24, 0x14) : Look.Gone;
                edge = Kind == 3 || Kind == 1 ? (plain ? Look.Gone : Color.Empty) : Look.Mix(Look.Line, Look.Sand, plain ? 0F : 0.4F);
            }
            if (Enabled && (Kind == 0 || Kind == 1 || Kind == 3 || Kind == 4))
            {
                float lift = Kind == 3 ? S(5) : S(3);
                Draw.Shadow(g, r, rad, lift * (1F - press * 0.6F) + Hot * S(2), S(2) * (1F - press), Kind == 3 ? 90 : 46);
            }
            if (press > 0) r.Offset(0, S(1));
            if (Kind == 3 && Enabled && !plain)
            {
                using (GraphicsPath p = Draw.Round(r, rad))
                using (LinearGradientBrush b = new LinearGradientBrush(new RectangleF(r.X, r.Y - 1, r.Width, r.Height + 2), Look.Mix(Look.GoldOver, Color.White, 0.25F * (1F - press)), Look.Mix(fill, Color.FromArgb(0xDE, 0x8E, 0x34), 0.55F), 90F))
                    g.FillPath(b, p);
            }
            else if (fill.A > 0) Draw.Fill(g, r, rad, fill);
            if (!edge.IsEmpty) Draw.Stroke(g, RectangleF.Inflate(r, -0.5F, -0.5F), rad, edge, Math.Max(1F, S(1)));
            Ring(g, r, rad);

            Rectangle box = Rectangle.Round(r);
            Font f = Bold;
            TextFormatFlags mid = TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | Cues;
            if (Kind == 5)
            {
                // the tunic's colour (two halves: by player number, the host blue, the others red), the name, the second line
                float d = r.Height - S(14);
                RectangleF dot = new RectangleF(r.X + S(8), r.Y + S(7), d, d);
                if (!Dot.IsEmpty)
                {
                    using (SolidBrush b = new SolidBrush(Dot)) g.FillPie(b, dot.X, dot.Y, dot.Width, dot.Height, 90, Dot2.IsEmpty ? 360 : 180);
                    if (!Dot2.IsEmpty) using (SolidBrush b = new SolidBrush(Dot2)) g.FillPie(b, dot.X, dot.Y, dot.Width, dot.Height, 270, 180);
                }
                using (Pen p = new Pen(plain ? Look.Ink : Color.FromArgb(210, Look.OnBar), Math.Max(1.5F, S(2)))) g.DrawEllipse(p, dot);
                int tx = (int)(dot.Right + S(9));
                int tw = (int)(r.Right - S(26)) - tx;
                Draw.Text(g, Text, Win.F(10F, FontStyle.Bold), new Rectangle(tx, box.Y + S(4), tw, S(20)), text, TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis | TextFormatFlags.NoPrefix);
                Draw.Text(g, Line2, Win.F(8.25F, FontStyle.Regular), new Rectangle(tx, box.Y + S(23), tw, S(16)), plain ? Look.Ink : Look.OnBarSoft, TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis | TextFormatFlags.NoPrefix);
                using (Pen p = new Pen(text, Math.Max(1.5F, S(2))))
                {
                    p.StartCap = LineCap.Round; p.EndCap = LineCap.Round; p.LineJoin = LineJoin.Round;
                    float cx = r.Right - S(17), cy = r.Y + r.Height / 2F, a = S(4);
                    g.DrawLines(p, new PointF[] { new PointF(cx - a / 2, cy - a), new PointF(cx + a / 2, cy), new PointF(cx - a / 2, cy + a) });
                }
                return;
            }
            if (Kind == 3 || Kind == 4)
            {
                // Play: a triangle before the word; Back: an arrow head
                Size ts = Draw.Measure(Text, f, 0, mid);
                float mark = Kind == 3 ? S(16) : S(6);
                float gap = Kind == 3 ? S(12) : S(8);
                float x0 = r.X + (r.Width - (mark + gap + ts.Width)) / 2F;
                float cy = r.Y + r.Height / 2F;
                if (Kind == 3)
                {
                    using (SolidBrush b = new SolidBrush(text)) using (GraphicsPath p = new GraphicsPath())
                    {
                        p.AddPolygon(new PointF[] { new PointF(x0, cy - mark * 0.62F), new PointF(x0 + mark, cy), new PointF(x0, cy + mark * 0.62F) });
                        g.FillPath(b, p);
                    }
                }
                else
                {
                    using (Pen p = new Pen(text, Math.Max(1.5F, S(2))))
                    {
                        p.StartCap = LineCap.Round; p.EndCap = LineCap.Round; p.LineJoin = LineJoin.Round;
                        g.DrawLines(p, new PointF[] { new PointF(x0 + mark, cy - mark), new PointF(x0, cy), new PointF(x0 + mark, cy + mark) });
                    }
                }
                Draw.Text(g, Text, f, new Rectangle((int)(x0 + mark + gap), box.Y, ts.Width + 2, box.Height), text, mid);
                return;
            }
            Draw.Text(g, Text, f, box, text, mid | TextFormatFlags.HorizontalCenter);
        }

        public override void Cut(List<string> cut)
        {
            if (Kind == 5) return;      // (a long name ends in "...")
            Size need = Draw.Measure(Bare(Text), Bold, 0, TextFormatFlags.SingleLine);
            int room = Body.Width - S(Kind == 3 ? 52 : Kind == 4 ? 30 : 16);
            if (need.Width > room || need.Height > Body.Height || Right > Parent.ClientSize.Width + Pad || Bottom > Parent.ClientSize.Height + Pad) cut.Add(Text);
        }
    }

    // A card to press. Shape: 0 a start choice (title, words, the art at its right), 1 a choice of a row with its art at the
    // left (a game mode), 2 a row with a drawn sign (Kit and help), 3 a number of players. Radio: one of its Group is chosen
    // (arrow keys go round the group, as radio buttons do).
    internal sealed class Card : Piece, IButtonControl
    {
        public readonly int Shape;
        public string Words = "";
        public string[] Sprites = new string[0];
        public int Sign = -1;
        public string Big = "";
        public int Dots;
        private bool radio;
        public string Group = "";
        public bool Radio { get { return radio; } set { radio = value; if (value) TabStop = chosen; } }
        private bool chosen;
        private DialogResult result = DialogResult.None;

        public Card(LauncherForm win, int shape) : base(win, true)
        {
            Shape = shape;
            AccessibleRole = AccessibleRole.PushButton;
        }

        public bool Chosen
        {
            get { return chosen; }
            set { chosen = value; if (radio) TabStop = value; Invalidate(); }
        }
        public DialogResult DialogResult { get { return result; } set { result = value; } }
        public void NotifyDefault(bool value) { }
        public void PerformClick() { if (Visible && Enabled) OnClick(EventArgs.Empty); }
        protected override void Mnemonic() { if (CanSelect) Focus(); PerformClick(); }
        protected override bool IsInputKey(Keys k)
        {
            Keys c = k & Keys.KeyCode;
            return (Radio && (c == Keys.Left || c == Keys.Right || c == Keys.Up || c == Keys.Down)) || base.IsInputKey(k);
        }
        protected override void OnKeyDown(KeyEventArgs e)
        {
            base.OnKeyDown(e);
            if (e.KeyCode == Keys.Space) { e.Handled = true; PerformClick(); return; }
            if (!Radio) return;
            int step = e.KeyCode == Keys.Left || e.KeyCode == Keys.Up ? -1 : e.KeyCode == Keys.Right || e.KeyCode == Keys.Down ? 1 : 0;
            if (step == 0) return;
            e.Handled = true;
            Card to = Win.Beside(this, step);
            if (to != null && to != this) { to.Focus(); to.PerformClick(); }
        }

        private Font TitleFont { get { return Win.F(Shape == 0 ? 14F : Shape == 3 ? 10F : Shape == 4 ? 10.5F : 11F, FontStyle.Bold); } }
        private Font WordsFont { get { return Win.F(Shape == 0 ? 9.75F : 9F, FontStyle.Regular); } }
        private const TextFormatFlags Wrapped = TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix;

        // Where the title and the words are, in the body.
        private void Places(RectangleF r, out Rectangle title, out Rectangle words)
        {
            int x = (int)r.X, y = (int)r.Y, w = (int)r.Width, h = (int)r.Height;
            if (Shape == 0)
            {
                title = new Rectangle(x + S(20), y + S(18), w - S(40), S(28));
                words = new Rectangle(x + S(20), y + S(50), w - S(40) - S(96), h - S(50) - S(14));
            }
            else if (Shape == 1)
            {
                int left = S(Sprites.Length > 1 ? 100 : 86);
                title = new Rectangle(x + left, y + S(14), w - left - S(34), S(22));
                words = new Rectangle(x + left, y + S(38), w - left - S(14), h - S(38) - S(8));
            }
            else if (Shape == 4)
            {
                title = new Rectangle(x + S(62), y + S(12), w - S(62) - S(30), S(48));
                words = new Rectangle(x + S(14), y + S(62), w - S(26), h - S(62) - S(8));
            }
            else if (Shape == 2)
            {
                title = new Rectangle(x + S(74), y + S(14), w - S(90), S(22));
                words = new Rectangle(x + S(74), y + S(38), w - S(90), h - S(38) - S(8));
            }
            else
            {
                title = new Rectangle(x + S(16), y + h - S(34), w - S(32), S(22));
                words = Rectangle.Empty;
            }
        }

        protected override void Render(Graphics g)
        {
            bool plain = Look.Plain;
            RectangleF r = Body;
            float rad = S(14);
            float lift = Enabled && !down ? Hot * S(2) : 0F;
            r.Offset(0, -lift);
            if (Enabled) Draw.Shadow(g, r, rad, S(5) + Hot * S(4), S(2) + lift, 44 + (int)(26 * Hot));
            Color fill = !Enabled ? Look.Mix(Look.Sand, Look.Card, plain ? 1F : 0.45F) : chosen ? Look.Paper : Look.Mix(Look.Card, Look.CardOver, Hot);
            Color ink = Enabled ? Look.Ink : Look.Gone;
            Color soft = Enabled ? Look.Soft : Look.Gone;
            using (GraphicsPath shape = Draw.Round(r, rad))
            {
                using (SolidBrush b = new SolidBrush(fill)) g.FillPath(b, shape);
                Region was = g.Clip;
                g.SetClip(shape, CombineMode.Intersect);
                if (Shape == 0 && Sprites.Length > 0)
                {
                    // the art at the right, a little out of the card's lower edge; it comes nearer under the pointer
                    int hi = Art.Fit(Sprites[0], S(104), S(122)) + (int)(Hot * S(8));
                    Bitmap b = Art.Get(Sprites[0], hi);
                    if (b != null) g.DrawImage(b, new RectangleF(r.Right - S(10) - b.Width, r.Bottom - hi + S(8), b.Width, b.Height), new RectangleF(0, 0, b.Width, b.Height), GraphicsUnit.Pixel);
                }
                else if (Shape == 4 && Sprites.Length > 0)
                {
                    for (int i = 0; i < Sprites.Length; i++)
                    {
                        int hi = Sprites.Length > 1 ? Art.Fit(Sprites[i], S(30), S(40)) : Art.Fit(Sprites[i], S(44), S(48));
                        Bitmap b = Art.Get(Sprites[i], hi);
                        if (b == null) continue;
                        float bx = r.X + S(10) + (Sprites.Length > 1 ? i * S(20) : (S(44) - b.Width) / 2F);
                        g.DrawImage(b, new RectangleF(bx, r.Y + S(10) + (S(48) - hi) / 2F + (Sprites.Length > 1 ? (i == 0 ? -S(4) : S(6)) : 0), b.Width, b.Height), new RectangleF(0, 0, b.Width, b.Height), GraphicsUnit.Pixel);
                    }
                }
                else if (Shape == 1 && Sprites.Length > 0)
                {
                    float x = r.X + S(12);
                    for (int i = 0; i < Sprites.Length; i++)
                    {
                        int hi = Sprites.Length > 1 ? Art.Fit(Sprites[i], S(46), S(60)) : Art.Fit(Sprites[i], S(62), S(72));
                        Bitmap b = Art.Get(Sprites[i], hi);
                        if (b == null) continue;
                        float bx = Sprites.Length > 1 ? x : r.X + S(12) + (S(62) - b.Width) / 2F;
                        g.DrawImage(b, new RectangleF(bx, r.Y + (r.Height - hi) / 2F + (i == 1 ? S(10) : Sprites.Length > 1 ? -S(10) : 0), b.Width, b.Height), new RectangleF(0, 0, b.Width, b.Height), GraphicsUnit.Pixel);
                        x += b.Width * 0.85F;
                    }
                }
                g.Clip = was;
                Color edge = chosen ? Look.Brown : Look.Mix(Look.Line, Look.Brown, plain ? 1F : Hot * 0.6F);
                float ew = chosen ? Math.Max(2F, S(2)) : Math.Max(1F, S(1));
                using (GraphicsPath inner = Draw.Round(RectangleF.Inflate(r, -ew / 2F, -ew / 2F), rad - ew / 2F)) using (Pen p = new Pen(edge, ew)) g.DrawPath(p, inner);
            }
            Ring(g, r, rad);

            Rectangle title, words;
            Places(r, out title, out words);
            if (Shape == 2)
            {
                RectangleF c = new RectangleF(r.X + S(16), r.Y + (r.Height - S(44)) / 2F, S(44), S(44));
                using (SolidBrush b = new SolidBrush(plain ? Look.Card : Look.Mix(Look.Sand, Look.Gold, 0.25F + 0.5F * Hot))) g.FillEllipse(b, c);
                if (plain) using (Pen p = new Pen(Look.Ink, 1F)) g.DrawEllipse(p, c);
                DrawSign(g, c, ink);
            }
            if (Shape == 3)
            {
                Draw.Text(g, Big, Win.F(26F, FontStyle.Bold), new Rectangle((int)r.X + S(16), (int)r.Y + S(8), S(60), S(50)), ink, TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix);
                // a fairy's colour for each player
                float d = S(16);
                for (int i = 0; i < Dots; i++)
                {
                    RectangleF dot = new RectangleF(r.X + S(64) + i * (d + S(5)), r.Y + S(28), d, d);
                    using (SolidBrush b = new SolidBrush(Enabled ? Look.Fairies[i % Look.Fairies.Length] : Look.Gone)) g.FillEllipse(b, dot);
                    using (Pen p = new Pen(ink, Math.Max(1F, S(1)))) g.DrawEllipse(p, dot);
                }
            }
            Draw.Text(g, Text, TitleFont, title, Shape == 0 && !plain && Enabled ? Look.Brown : ink, Shape == 4 ? TextFormatFlags.WordBreak | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPrefix : TextFormatFlags.SingleLine | Cues);
            if (!words.IsEmpty) Draw.Text(g, Words, WordsFont, words, soft, Wrapped);
            if (Shape == 0)
            {
                // "go": a round arrow at the lower left, gold under the pointer
                RectangleF c = new RectangleF(r.X + S(20), r.Bottom - S(46), S(30), S(30));
                using (SolidBrush b = new SolidBrush(!Enabled ? Look.Gone : plain ? Look.Brown : Look.Mix(Look.Brown, Look.Gold, Hot))) g.FillEllipse(b, c);
                using (Pen p = new Pen(!Enabled ? Look.Card : plain ? Look.OnBrown : Look.Mix(Look.OnBrown, Look.OnGold, Hot), Math.Max(1.5F, S(2))))
                {
                    p.StartCap = LineCap.Round; p.EndCap = LineCap.Round; p.LineJoin = LineJoin.Round;
                    float cx = c.X + c.Width / 2F, cy = c.Y + c.Height / 2F, a = S(5);
                    g.DrawLine(p, cx - a, cy, cx + a, cy);
                    g.DrawLines(p, new PointF[] { new PointF(cx + 1, cy - a), new PointF(cx + a, cy), new PointF(cx + 1, cy + a) });
                }
            }
            if (Radio && chosen)
            {
                RectangleF c = new RectangleF(r.Right - S(30), r.Y + S(10), S(20), S(20));
                using (SolidBrush b = new SolidBrush(Look.Good)) g.FillEllipse(b, c);
                Draw.Tick(g, c, plain ? Look.OnBrown : Color.White, Math.Max(2F, S(2)));
            }
        }

        // The Kit and help signs, plain lines: 0 update (an arrow down to a line), 1 report (a speech bubble), 2 logs (a page
        // with lines), 3 tools (a folder), 4 desktop (a screen with a star's spot).
        private void DrawSign(Graphics g, RectangleF c, Color ink)
        {
            float u = c.Width / 44F;
            float cx = c.X + c.Width / 2F, cy = c.Y + c.Height / 2F;
            using (Pen p = new Pen(ink, Math.Max(1.6F, 2F * u)))
            {
                p.StartCap = LineCap.Round; p.EndCap = LineCap.Round; p.LineJoin = LineJoin.Round;
                switch (Sign)
                {
                    case 0:
                        g.DrawLine(p, cx, cy - 10 * u, cx, cy + 4 * u);
                        g.DrawLines(p, new PointF[] { new PointF(cx - 6 * u, cy - 2 * u), new PointF(cx, cy + 4 * u), new PointF(cx + 6 * u, cy - 2 * u) });
                        g.DrawLine(p, cx - 9 * u, cy + 10 * u, cx + 9 * u, cy + 10 * u);
                        break;
                    case 1:
                        using (GraphicsPath b = Draw.Round(new RectangleF(cx - 11 * u, cy - 9 * u, 22 * u, 15 * u), 4 * u)) g.DrawPath(p, b);
                        g.DrawLines(p, new PointF[] { new PointF(cx - 5 * u, cy + 6 * u), new PointF(cx - 7 * u, cy + 11 * u), new PointF(cx, cy + 6 * u) });
                        break;
                    case 2:
                        using (GraphicsPath b = Draw.Round(new RectangleF(cx - 8 * u, cy - 11 * u, 16 * u, 22 * u), 2.5F * u)) g.DrawPath(p, b);
                        for (int i = 0; i < 3; i++) g.DrawLine(p, cx - 4 * u, cy - 5 * u + i * 5 * u, cx + 4 * u, cy - 5 * u + i * 5 * u);
                        break;
                    case 3:
                        g.DrawLines(p, new PointF[] { new PointF(cx - 11 * u, cy + 8 * u), new PointF(cx - 11 * u, cy - 8 * u), new PointF(cx - 3 * u, cy - 8 * u), new PointF(cx, cy - 4 * u),
                            new PointF(cx + 11 * u, cy - 4 * u), new PointF(cx + 11 * u, cy + 8 * u), new PointF(cx - 11 * u, cy + 8 * u) });
                        break;
                    default:
                        using (GraphicsPath b = Draw.Round(new RectangleF(cx - 11 * u, cy - 9 * u, 22 * u, 15 * u), 2.5F * u)) g.DrawPath(p, b);
                        g.DrawLine(p, cx, cy + 6 * u, cx, cy + 10 * u);
                        g.DrawLine(p, cx - 6 * u, cy + 10 * u, cx + 6 * u, cy + 10 * u);
                        break;
                }
            }
        }

        public override void Cut(List<string> cut)
        {
            Rectangle title, words;
            Places(Body, out title, out words);
            Size need = Shape == 4 ? Draw.Measure(Text, TitleFont, title.Width, TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix) : Draw.Measure(Bare(Text), TitleFont, 0, TextFormatFlags.SingleLine);
            if (need.Width > title.Width || need.Height > title.Height) cut.Add(Text);
            if (words.IsEmpty || Words.Length == 0) return;
            need = Draw.Measure(Words, WordsFont, words.Width, Wrapped);
            if (need.Width > words.Width || need.Height > words.Height) cut.Add(Words);
        }
    }

    // A row of choices in one rounded track, one chosen (in place of a drop-down). Arrow keys, Home and End move it.
    internal sealed class Seg : Piece
    {
        private string[] items = new string[0];
        private int index, hover = -1;
        public event EventHandler Changed;

        public Seg(LauncherForm win) : base(win, true)
        {
            AccessibleRole = AccessibleRole.Grouping;
        }

        public string[] Items { get { return items; } set { items = value; if (index >= items.Length) index = 0; Invalidate(); } }
        public int Index { get { return index; } set { if (value >= 0 && value < items.Length) { index = value; Invalidate(); } } }
        private Font ItemFont { get { return Win.F(9.25F, FontStyle.Regular); } }
        private Font ChosenFont { get { return Win.F(9.25F, FontStyle.Bold); } }

        private void Pick(int i)
        {
            if (!Enabled || i < 0 || i >= items.Length || i == index) return;
            index = i;
            Invalidate();
            if (Changed != null) Changed(this, EventArgs.Empty);
        }

        private int At(int x)
        {
            Rectangle r = Body;
            if (items.Length == 0 || x < r.X || x >= r.Right) return -1;
            return Math.Min(items.Length - 1, (x - r.X) * items.Length / r.Width);
        }

        protected override bool IsInputKey(Keys k)
        {
            Keys c = k & Keys.KeyCode;
            return c == Keys.Left || c == Keys.Right || c == Keys.Up || c == Keys.Down || base.IsInputKey(k);
        }
        protected override void OnKeyDown(KeyEventArgs e)
        {
            base.OnKeyDown(e);
            if (e.KeyCode == Keys.Left || e.KeyCode == Keys.Up) { e.Handled = true; Pick(index - 1); }
            else if (e.KeyCode == Keys.Right || e.KeyCode == Keys.Down) { e.Handled = true; Pick(index + 1); }
            else if (e.KeyCode == Keys.Home) { e.Handled = true; Pick(0); }
            else if (e.KeyCode == Keys.End) { e.Handled = true; Pick(items.Length - 1); }
        }
        protected override void OnMouseMove(MouseEventArgs e) { base.OnMouseMove(e); int h = At(e.X); if (h != hover) { hover = h; Invalidate(); } }
        protected override void OnMouseLeave(EventArgs e) { base.OnMouseLeave(e); hover = -1; }
        protected override void OnMouseDown(MouseEventArgs e) { base.OnMouseDown(e); if (e.Button == MouseButtons.Left) Pick(At(e.X)); }

        protected override void Render(Graphics g)
        {
            RectangleF r = Body;
            float rad = S(9);
            bool plain = Look.Plain;
            Draw.Fill(g, r, rad, Enabled ? Look.Paper : Look.Mix(Look.Sand, Look.Card, plain ? 1F : 0.45F));
            Draw.Stroke(g, RectangleF.Inflate(r, -0.5F, -0.5F), rad, Enabled ? Look.Line : Look.Mix(Look.Line, Look.Sand, plain ? 0F : 0.4F), Math.Max(1F, S(1)));
            Ring(g, r, rad);
            if (items.Length == 0) return;
            float w = r.Width / items.Length;
            for (int i = 0; i < items.Length; i++)
            {
                RectangleF cell = new RectangleF(r.X + w * i, r.Y, w, r.Height);
                RectangleF pill = RectangleF.Inflate(cell, -S(3), -S(3));
                if (i == index) Draw.Fill(g, pill, rad - S(2), Enabled ? Look.Brown : Look.Gone);
                else if (i == hover && Enabled && !plain) Draw.Fill(g, pill, rad - S(2), Look.Mix(Look.Paper, Look.Sand, 0.55F));
                Draw.Text(g, items[i], i == index ? ChosenFont : ItemFont, Rectangle.Round(cell), i == index ? (Enabled ? Look.OnBrown : Look.Card) : Enabled ? Look.Ink : Look.Gone,
                    TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix);
            }
        }

        public override void Cut(List<string> cut)
        {
            if (items.Length == 0) return;
            int room = Body.Width / items.Length - S(12);
            foreach (string s in items) { if (Draw.Measure(s, ChosenFont, 0, TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix).Width > room) cut.Add(s); }
        }
    }

    // On or off: a track with a knob that slides, and the word beside it. Space or a click turns it.
    internal sealed class Switch : Piece
    {
        private bool on;
        public event EventHandler Changed;

        public Switch(LauncherForm win) : base(win, true)
        {
            AccessibleRole = AccessibleRole.CheckButton;
        }

        public bool On { get { return on; } set { if (on != value) { on = value; Win.Glide(this); } } }
        public override float Want { get { return on ? 1F : 0F; } }

        private void Turn()
        {
            if (!Enabled) return;
            on = !on;
            Win.Glide(this);
            if (Changed != null) Changed(this, EventArgs.Empty);
        }
        protected override void OnKeyDown(KeyEventArgs e) { base.OnKeyDown(e); if (e.KeyCode == Keys.Space) { e.Handled = true; Turn(); } }
        protected override void OnMouseDown(MouseEventArgs e) { base.OnMouseDown(e); if (e.Button == MouseButtons.Left) Turn(); }
        protected override void Mnemonic() { Focus(); Turn(); }

        protected override void Render(Graphics g)
        {
            Rectangle b = Body;
            RectangleF track = new RectangleF(b.X, b.Y + (b.Height - S(24)) / 2F, S(44), S(24));
            bool plain = Look.Plain;
            Color off = plain ? Look.Card : Color.FromArgb(0xC9, 0xA9, 0x82);
            Color fill = !Enabled ? Look.Mix(Look.Sand, Look.Card, plain ? 1F : 0.45F) : Look.Mix(off, Look.Good, Hot);
            Draw.Fill(g, track, track.Height / 2F, fill);
            if (plain || !Enabled) Draw.Stroke(g, RectangleF.Inflate(track, -0.5F, -0.5F), track.Height / 2F, Enabled ? Look.Ink : Look.Gone, 1F);
            Ring(g, track, track.Height / 2F);
            float d = track.Height - S(6);
            RectangleF knob = new RectangleF(track.X + S(3) + (track.Width - d - S(6)) * Hot, track.Y + S(3), d, d);
            Draw.Shadow(g, knob, d / 2F, S(2), S(1), 60);
            using (SolidBrush k = new SolidBrush(!Enabled ? Look.Gone : plain ? (on ? Look.OnBrown : Look.Ink) : Color.White)) g.FillEllipse(k, knob);
            Draw.Text(g, on ? "On" : "Off", Win.F(9.75F, FontStyle.Bold), new Rectangle((int)track.Right + S(10), b.Y, b.Width - (int)track.Width - S(10), b.Height), Enabled ? Look.Ink : Look.Gone,
                TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix);
        }
    }

    // A number with a minus and a plus (in place of a spin box). Arrow keys change it.
    internal sealed class Stepper : Piece
    {
        private int value;
        public int Min, Max = 9;
        private int hover;       // -1 the minus, 1 the plus, 0 neither
        public event EventHandler Changed;

        public Stepper(LauncherForm win) : base(win, true)
        {
            AccessibleRole = AccessibleRole.SpinButton;
        }

        public int Value { get { return value; } set { this.value = Math.Max(Min, Math.Min(Max, value)); Invalidate(); } }

        private void Step(int by)
        {
            int to = Math.Max(Min, Math.Min(Max, value + by));
            if (!Enabled || to == value) return;
            value = to;
            Invalidate();
            if (Changed != null) Changed(this, EventArgs.Empty);
        }
        private int Side(int x) { Rectangle r = Body; return x < r.X + S(36) ? -1 : x >= r.Right - S(36) ? 1 : 0; }

        protected override bool IsInputKey(Keys k)
        {
            Keys c = k & Keys.KeyCode;
            return c == Keys.Left || c == Keys.Right || c == Keys.Up || c == Keys.Down || base.IsInputKey(k);
        }
        protected override void OnKeyDown(KeyEventArgs e)
        {
            base.OnKeyDown(e);
            if (e.KeyCode == Keys.Left || e.KeyCode == Keys.Down || e.KeyCode == Keys.Subtract || e.KeyCode == Keys.OemMinus) { e.Handled = true; Step(-1); }
            else if (e.KeyCode == Keys.Right || e.KeyCode == Keys.Up || e.KeyCode == Keys.Add || e.KeyCode == Keys.Oemplus) { e.Handled = true; Step(1); }
            else if (e.KeyCode == Keys.Home) { e.Handled = true; Step(Min - value); }
            else if (e.KeyCode == Keys.End) { e.Handled = true; Step(Max - value); }
        }
        protected override void OnMouseMove(MouseEventArgs e) { base.OnMouseMove(e); int h = Side(e.X); if (h != hover) { hover = h; Invalidate(); } }
        protected override void OnMouseLeave(EventArgs e) { base.OnMouseLeave(e); hover = 0; }
        protected override void OnMouseDown(MouseEventArgs e) { base.OnMouseDown(e); if (e.Button == MouseButtons.Left) Step(Side(e.X)); }

        protected override void Render(Graphics g)
        {
            RectangleF r = Body;
            float rad = S(9);
            bool plain = Look.Plain;
            Draw.Fill(g, r, rad, Enabled ? Look.Paper : Look.Mix(Look.Sand, Look.Card, plain ? 1F : 0.45F));
            Draw.Stroke(g, RectangleF.Inflate(r, -0.5F, -0.5F), rad, Enabled ? Look.Line : Look.Mix(Look.Line, Look.Sand, plain ? 0F : 0.4F), Math.Max(1F, S(1)));
            Ring(g, r, rad);
            for (int side = -1; side <= 1; side += 2)
            {
                bool can = Enabled && (side < 0 ? value > Min : value < Max);
                RectangleF cell = new RectangleF(side < 0 ? r.X + S(3) : r.Right - S(33), r.Y + S(3), S(30), r.Height - S(6));
                if (can && hover == side && !plain) Draw.Fill(g, cell, rad - S(2), Look.Mix(Look.Paper, Look.Sand, 0.6F));
                using (Pen p = new Pen(can ? Look.Ink : Look.Gone, Math.Max(1.6F, S(2))))
                {
                    p.StartCap = LineCap.Round; p.EndCap = LineCap.Round;
                    float cx = cell.X + cell.Width / 2F, cy = cell.Y + cell.Height / 2F, a = S(5);
                    g.DrawLine(p, cx - a, cy, cx + a, cy);
                    if (side > 0) g.DrawLine(p, cx, cy - a, cx, cy + a);
                }
            }
            Draw.Text(g, value.ToString(), Win.F(11F, FontStyle.Bold), Rectangle.Round(r), Enabled ? Look.Ink : Look.Gone,
                TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix);
        }
    }

    // One of a list, with an arrow at each side (in place of a drop-down for a longer list). Arrow keys turn it.
    internal sealed class Chooser : Piece
    {
        public string[] Items = new string[0];
        private int index, hover;
        public event EventHandler Changed;

        public Chooser(LauncherForm win) : base(win, true)
        {
            AccessibleRole = AccessibleRole.SpinButton;
        }

        public int Index { get { return index; } set { if (value >= 0 && value < Items.Length) { index = value; Invalidate(); } } }

        private void Turn(int by)
        {
            if (!Enabled || Items.Length == 0 || by == 0) return;
            index = (index + by + Items.Length) % Items.Length;
            Invalidate();
            if (Changed != null) Changed(this, EventArgs.Empty);
        }
        private int Side(int x) { Rectangle r = Body; return x < r.X + r.Width / 2 ? -1 : 1; }

        protected override bool IsInputKey(Keys k)
        {
            Keys c = k & Keys.KeyCode;
            return c == Keys.Left || c == Keys.Right || c == Keys.Up || c == Keys.Down || base.IsInputKey(k);
        }
        protected override void OnKeyDown(KeyEventArgs e)
        {
            base.OnKeyDown(e);
            if (e.KeyCode == Keys.Left || e.KeyCode == Keys.Up) { e.Handled = true; Turn(-1); }
            else if (e.KeyCode == Keys.Right || e.KeyCode == Keys.Down || e.KeyCode == Keys.Space) { e.Handled = true; Turn(1); }
        }
        protected override void OnMouseMove(MouseEventArgs e) { base.OnMouseMove(e); int h = Side(e.X); if (h != hover) { hover = h; Invalidate(); } }
        protected override void OnMouseLeave(EventArgs e) { base.OnMouseLeave(e); hover = 0; }
        protected override void OnMouseDown(MouseEventArgs e) { base.OnMouseDown(e); if (e.Button == MouseButtons.Left) Turn(Side(e.X)); }

        protected override void Render(Graphics g)
        {
            RectangleF r = Body;
            float rad = S(9);
            bool plain = Look.Plain;
            Draw.Fill(g, r, rad, Enabled ? Look.Paper : Look.Mix(Look.Sand, Look.Card, plain ? 1F : 0.45F));
            Draw.Stroke(g, RectangleF.Inflate(r, -0.5F, -0.5F), rad, Enabled ? Look.Line : Look.Mix(Look.Line, Look.Sand, plain ? 0F : 0.4F), Math.Max(1F, S(1)));
            Ring(g, r, rad);
            for (int side = -1; side <= 1; side += 2)
            {
                RectangleF cell = new RectangleF(side < 0 ? r.X + S(3) : r.Right - S(33), r.Y + S(3), S(30), r.Height - S(6));
                if (Enabled && hover == side && !plain) Draw.Fill(g, cell, rad - S(2), Look.Mix(Look.Paper, Look.Sand, 0.6F));
                using (Pen p = new Pen(Enabled ? Look.Ink : Look.Gone, Math.Max(1.6F, S(2))))
                {
                    p.StartCap = LineCap.Round; p.EndCap = LineCap.Round; p.LineJoin = LineJoin.Round;
                    float cx = cell.X + cell.Width / 2F, cy = cell.Y + cell.Height / 2F, a = S(4);
                    g.DrawLines(p, new PointF[] { new PointF(cx - side * a / 2, cy - a), new PointF(cx + side * a / 2, cy), new PointF(cx - side * a / 2, cy + a) });
                }
            }
            if (Items.Length > 0) Draw.Text(g, Items[index], Win.F(9.75F, FontStyle.Bold), Rectangle.Round(r), Enabled ? Look.Ink : Look.Gone,
                TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix);
        }

        public override void Cut(List<string> cut)
        {
            foreach (string s in Items) { if (Draw.Measure(s, Win.F(9.75F, FontStyle.Bold), 0, TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix).Width > Body.Width - S(72)) cut.Add(s); }
        }
    }

    // Colours to click, one chosen (in place of a list). A = B: one colour; else two halves (by player number). Arrow keys move it.
    internal sealed class Swatches : Piece
    {
        public sealed class Item { public Color A, B; public string Name, Value; public bool Unknown; }
        public readonly List<Item> Items = new List<Item>();
        private int index, hover = -1;
        public event EventHandler Changed;

        public Swatches(LauncherForm win) : base(win, true)
        {
            AccessibleRole = AccessibleRole.Grouping;
        }

        public int Index { get { return index; } set { index = value; Invalidate(); } }
        private int Step { get { return S(42); } }

        private void Pick(int i)
        {
            if (!Enabled || i < 0 || i >= Items.Count || i == index) return;
            index = i;
            Invalidate();
            if (Changed != null) Changed(this, EventArgs.Empty);
        }
        private int At(int x) { int i = (x - Body.X) / Step; return x < Body.X || i >= Items.Count ? -1 : i; }

        protected override bool IsInputKey(Keys k)
        {
            Keys c = k & Keys.KeyCode;
            return c == Keys.Left || c == Keys.Right || c == Keys.Up || c == Keys.Down || base.IsInputKey(k);
        }
        protected override void OnKeyDown(KeyEventArgs e)
        {
            base.OnKeyDown(e);
            if (e.KeyCode == Keys.Left || e.KeyCode == Keys.Up) { e.Handled = true; Pick(index - 1); }
            else if (e.KeyCode == Keys.Right || e.KeyCode == Keys.Down) { e.Handled = true; Pick(index + 1); }
            else if (e.KeyCode == Keys.Home) { e.Handled = true; Pick(0); }
            else if (e.KeyCode == Keys.End) { e.Handled = true; Pick(Items.Count - 1); }
        }
        protected override void OnMouseMove(MouseEventArgs e) { base.OnMouseMove(e); int h = At(e.X); if (h != hover) { hover = h; Invalidate(); } }
        protected override void OnMouseLeave(EventArgs e) { base.OnMouseLeave(e); hover = -1; }
        protected override void OnMouseDown(MouseEventArgs e) { base.OnMouseDown(e); if (e.Button == MouseButtons.Left) Pick(At(e.X)); }

        protected override void Render(Graphics g)
        {
            Rectangle b = Body;
            bool plain = Look.Plain;
            float d = S(30);
            for (int i = 0; i < Items.Count; i++)
            {
                Item it = Items[i];
                float grow = i == hover && Enabled ? S(2) : 0;
                RectangleF c = new RectangleF(b.X + i * Step + (Step - d) / 2F - grow, b.Y + (b.Height - d) / 2F - grow, d + 2 * grow, d + 2 * grow);
                if (Enabled) Draw.Shadow(g, c, c.Width / 2F, S(2), S(1), 50);
                Color a = Enabled ? it.A : Look.Mix(it.A, Look.Sand, 0.6F), b2 = Enabled ? it.B : Look.Mix(it.B, Look.Sand, 0.6F);
                using (SolidBrush br = new SolidBrush(a)) g.FillPie(br, c.X, c.Y, c.Width, c.Height, 90, a == b2 ? 360 : 180);
                if (a != b2) using (SolidBrush br = new SolidBrush(b2)) g.FillPie(br, c.X, c.Y, c.Width, c.Height, 270, 180);
                using (Pen p = new Pen(plain ? Look.Ink : Color.FromArgb(120, Look.Ink), Math.Max(1F, S(1)))) g.DrawEllipse(p, c);
                bool light = (a.R * 299 + a.G * 587 + a.B * 114) / 1000 > 150;
                if (it.Unknown) Draw.Text(g, "?", Win.F(11F, FontStyle.Bold), Rectangle.Round(c), light ? Color.Black : Color.White, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix);
                if (i != index) continue;
                using (Pen p = new Pen(Enabled ? Look.Ink : Look.Gone, Math.Max(2F, S(2)))) g.DrawEllipse(p, RectangleF.Inflate(c, S(4), S(4)));
                if (!it.Unknown) Draw.Tick(g, c, light ? Color.Black : Color.White, Math.Max(2F, S(2)));
            }
            if (Ringed) Draw.Stroke(g, RectangleF.Inflate(new RectangleF(b.X, b.Y, Math.Max(1, Items.Count) * Step, b.Height), S(2), S(2)), S(10), Look.Ink, Math.Max(2F, S(2)));
        }
    }

    // A box to type in: a rounded frame around a plain text box.
    internal sealed class Field : Piece
    {
        public readonly TextBox Box = new TextBox();
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern IntPtr SendMessage(IntPtr h, int msg, IntPtr w, string l);

        public Field(LauncherForm win) : base(win, false)
        {
            Box.BorderStyle = BorderStyle.None;
            Box.BackColor = Look.Paper;
            Box.ForeColor = Look.Ink;
            Box.GotFocus += delegate { Invalidate(); };
            Box.LostFocus += delegate { Invalidate(); };
            Controls.Add(Box);
        }

        // (shown while the box is empty)
        public void Hint(string text)
        {
            try { SendMessage(Box.Handle, 0x1501, (IntPtr)1, text); } catch (Exception) { }
        }

        protected override void OnLayout(LayoutEventArgs e)
        {
            base.OnLayout(e);
            Rectangle b = Body;
            int h = Box.PreferredHeight;
            Box.SetBounds(b.X + S(11), b.Y + (b.Height - h) / 2, b.Width - S(22), h);
        }
        protected override void OnFontChanged(EventArgs e) { base.OnFontChanged(e); Box.Font = Font; PerformLayout(); }
        protected override void OnEnabledChanged(EventArgs e)
        {
            base.OnEnabledChanged(e);
            Box.BackColor = Enabled ? Look.Paper : Look.Mix(Look.Sand, Look.Card, Look.Plain ? 1F : 0.45F);
        }
        protected override void OnMouseDown(MouseEventArgs e) { base.OnMouseDown(e); if (Enabled) Box.Focus(); }

        protected override void Render(Graphics g)
        {
            RectangleF r = Body;
            float rad = S(9);
            bool at = Box.Focused || ShowRing;
            Draw.Fill(g, r, rad, Box.BackColor);
            float w = at ? Math.Max(2F, S(2)) : Math.Max(1F, S(1));
            Draw.Stroke(g, RectangleF.Inflate(r, -w / 2F, -w / 2F), rad, at ? Look.Brown : Enabled ? Look.Line : Look.Mix(Look.Line, Look.Sand, Look.Plain ? 0F : 0.4F), w);
        }
    }

    // The public games: a row each (its name, its players, what it plays) with a Join button, or one line that says why
    // there is none. One stop for the Tab key: the arrow keys, Page Up / Down, Home and End choose a row, Enter joins it.
    internal sealed class GameList : Piece
    {
        private List<Rooms.Room> rooms = new List<Rooms.Room>();
        private string note = "";
        private int index, first, hoverRow = -1;
        private bool hoverJoin;
        public event Action<Rooms.Room> Join;
        public event Action Filled;

        public GameList(LauncherForm win) : base(win, true)
        {
            AccessibleRole = AccessibleRole.List;
            Say("");
        }

        public int Count { get { return rooms.Count; } }

        // The rooms (the chosen one stays chosen when it is still there), or none and the line that says why.
        public void Fill(List<Rooms.Room> list, string why)
        {
            string was = index < rooms.Count ? rooms[index].Name : null;
            rooms = list;
            note = why;
            index = 0;
            for (int i = 0; i < rooms.Count; i++) { if (rooms[i].Name == was) { index = i; break; } }
            hoverRow = -1;
            TabStop = rooms.Count > 0;
            Choose(index);
            if (Filled != null) Filled();
        }
        public void Say(string why) { Fill(new List<Rooms.Room>(), why); }

        private int RowHigh { get { return S(54); } }
        private int Fits { get { return Math.Max(1, Body.Height / RowHigh); } }
        private bool Scrolls { get { return rooms.Count > Fits; } }
        private Rectangle RowAt(int i) { Rectangle b = Body; return new Rectangle(b.X, b.Y + (i - first) * RowHigh, b.Width - (Scrolls ? S(12) : 0), RowHigh); }
        private Rectangle JoinAt(Rectangle row) { return new Rectangle(row.Right - S(82), row.Y + (row.Height - S(32)) / 2, S(74), S(32)); }

        private void Choose(int i)
        {
            index = Math.Max(0, Math.Min(rooms.Count - 1, i));
            if (index < first) first = index;
            if (index >= first + Fits) first = index - Fits + 1;
            Roll(0);
            if (rooms.Count == 0) AccessibleName = "Public games. " + note;
            else
            {
                Rooms.Room r = rooms[index];
                AccessibleName = "Public games, " + (index + 1) + " of " + rooms.Count + ": " + r.Title + (r.Title == r.Name ? "" : ", room " + r.Name) + ", players " + r.Players + ", " + r.Facts +
                    (r.Not.Length > 0 ? ". " + r.Not : ". Enter joins");
            }
            if (IsHandleCreated) AccessibilityNotifyClients(AccessibleEvents.NameChange, -1);
        }

        private void Roll(int by)
        {
            first = Math.Max(0, Math.Min(rooms.Count - Fits, first + by));
            Invalidate();
        }

        private void Press(int i)
        {
            if (Enabled && i >= 0 && i < rooms.Count && Join != null) Join(rooms[i]);
        }

        protected override bool IsInputKey(Keys k)
        {
            Keys c = k & Keys.KeyCode;
            return c == Keys.Up || c == Keys.Down || (c == Keys.Enter && rooms.Count > 0) || base.IsInputKey(k);
        }
        protected override void OnKeyDown(KeyEventArgs e)
        {
            base.OnKeyDown(e);
            e.Handled = true;
            if (e.KeyCode == Keys.Up) Choose(index - 1);
            else if (e.KeyCode == Keys.Down) Choose(index + 1);
            else if (e.KeyCode == Keys.PageUp) Choose(index - Fits);
            else if (e.KeyCode == Keys.PageDown) Choose(index + Fits);
            else if (e.KeyCode == Keys.Home) Choose(0);
            else if (e.KeyCode == Keys.End) Choose(rooms.Count - 1);
            else if (e.KeyCode == Keys.Enter || e.KeyCode == Keys.Space) Press(index);
            else e.Handled = false;
        }

        private int At(Point p)
        {
            if (rooms.Count == 0 || !Body.Contains(p)) return -1;
            int i = first + (p.Y - Body.Y) / RowHigh;
            return i < rooms.Count && i < first + Fits && p.X < RowAt(i).Right ? i : -1;
        }
        private bool OnJoin(Point p, int i) { return i >= 0 && rooms[i].Not.Length == 0 && JoinAt(RowAt(i)).Contains(p); }
        protected override void OnMouseMove(MouseEventArgs e)
        {
            base.OnMouseMove(e);
            int i = At(e.Location);
            bool j = OnJoin(e.Location, i);
            if (i != hoverRow || j != hoverJoin) { hoverRow = i; hoverJoin = j; Invalidate(); }
        }
        protected override void OnMouseLeave(EventArgs e) { base.OnMouseLeave(e); hoverRow = -1; hoverJoin = false; Invalidate(); }
        protected override void OnMouseDown(MouseEventArgs e)
        {
            base.OnMouseDown(e);
            if (e.Button != MouseButtons.Left) return;
            int i = At(e.Location);
            if (i >= 0) { Choose(i); return; }
            if (Scrolls && Body.Contains(e.Location)) Roll(e.Y < Body.Y + Body.Height * (first + Fits / 2F) / rooms.Count ? -Fits : Fits);   // (its bar)
        }
        // (joined as the button is let go on the row it was pressed on, as every button)
        protected override void OnMouseUp(MouseEventArgs e)
        {
            base.OnMouseUp(e);
            int i = At(e.Location);
            if (e.Button == MouseButtons.Left && i == index && OnJoin(e.Location, i)) Press(i);
        }
        protected override void OnMouseWheel(MouseEventArgs e) { base.OnMouseWheel(e); if (Scrolls) Roll(e.Delta > 0 ? -1 : 1); }

        private Font TitleFont { get { return Win.F(10.5F, FontStyle.Bold); } }
        private Font FactsFont { get { return Win.F(9F, FontStyle.Regular); } }
        private const TextFormatFlags OneLine = TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis | TextFormatFlags.NoPrefix;
        private const TextFormatFlags NoteHow = TextFormatFlags.HorizontalCenter | TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix;
        private Rectangle NoteBox { get { Rectangle b = Body; return new Rectangle(b.X + S(44), b.Y + S(176), b.Width - S(88), S(80)); } }

        protected override void Render(Graphics g)
        {
            bool plain = Look.Plain;
            Rectangle b = Body;
            if (rooms.Count == 0)
            {
                int high = S(120);
                Bitmap red = Art.Get("red", high);
                if (red != null) Art.Put(g, "red", high, b.X + (b.Width - red.Width) / 2, b.Y + S(36));
                Draw.Text(g, note, Win.F(9.75F, FontStyle.Regular), NoteBox, Look.Soft, NoteHow);
                return;
            }
            for (int i = first; i < rooms.Count && i < first + Fits; i++)
            {
                Rooms.Room r = rooms[i];
                Rectangle row = RowAt(i);
                RectangleF face = RectangleF.Inflate(row, -S(2), -S(2));
                bool chosen = i == index && Ringed;
                if (!plain && Enabled && (chosen || i == hoverRow)) Draw.Fill(g, face, S(8), Look.Mix(Look.Card, Look.Sand, chosen ? 0.45F : 0.25F));
                if (i > first) using (Pen p = new Pen(plain ? Look.Line : Look.Mix(Look.Line, Look.Card, 0.45F), 1F)) g.DrawLine(p, row.X + S(6), row.Y, row.Right - S(6), row.Y);
                if (chosen) Draw.Stroke(g, face, S(8), Look.Ink, Math.Max(2F, S(2)));

                Rectangle join = JoinAt(row);
                int x = row.X + S(12), right = join.X - S(72);
                Color ink = Enabled ? Look.Ink : Look.Gone, soft = Enabled ? Look.Soft : Look.Gone;
                // (the name, the room and the facts each in a box of its own: a right-to-left name moves nothing else)
                string room = String.Equals(r.Title, r.Name, StringComparison.OrdinalIgnoreCase) ? "" : "(" + r.Name + ")";
                int roomWide = room.Length == 0 ? 0 : Math.Min(S(130), Draw.Measure(room, FactsFont, 0, TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix).Width + 2);
                int titleWide = Math.Min(right - x - (roomWide > 0 ? roomWide + S(3) : 0), Draw.Measure(r.Title, TitleFont, 0, TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix).Width + 2);
                Draw.Text(g, r.Title, TitleFont, new Rectangle(x, row.Y + S(7), titleWide, S(20)), ink, OneLine);
                if (roomWide > 0) Draw.Text(g, room, FactsFont, new Rectangle(x + titleWide + S(3), row.Y + S(9), roomWide, S(18)), soft, OneLine);
                Draw.Text(g, r.Facts, FactsFont, new Rectangle(x, row.Y + S(28), join.X - S(8) - x, S(18)), soft, OneLine);
                Draw.Text(g, r.Players, Win.F(9.75F, FontStyle.Bold), new Rectangle(right, row.Y + S(8), S(64), S(20)), ink, TextFormatFlags.Right | TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix);

                if (r.Not.Length > 0)
                {
                    Draw.Text(g, r.Not, Win.F(8.25F, FontStyle.Regular), Rectangle.Inflate(join, S(4), 0), plain ? Look.Gone : soft, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix);
                    continue;
                }
                Color fill = !Enabled ? Look.Mix(Look.Sand, Look.Card, plain ? 1F : 0.35F) : i == hoverRow && hoverJoin ? Look.BrownOver : Look.Brown;
                Draw.Fill(g, join, S(8), fill);
                if (!Enabled && plain) Draw.Stroke(g, join, S(8), Look.Gone, 1F);
                Draw.Text(g, "Join", Win.F(9.75F, FontStyle.Bold), join, Enabled ? Look.OnBrown : Look.Gone, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix);
            }
            if (Scrolls)
            {
                float high = Fits * RowHigh, part = Math.Max(S(24), high * Fits / rooms.Count);
                RectangleF track = new RectangleF(b.Right - S(7), b.Y, S(6), high);
                Draw.Fill(g, track, S(3), Look.Mix(Look.Card, Look.Sand, plain ? 0F : 0.5F));
                if (plain) Draw.Stroke(g, track, S(3), Look.Line, 1F);
                Draw.Fill(g, new RectangleF(track.X, track.Y + (high - part) * first / (rooms.Count - Fits), track.Width, part), S(3), Look.Brown);
            }
        }

        public override void Cut(List<string> cut)
        {
            if (rooms.Count == 0) { if (Draw.Measure(note, Win.F(9.75F, FontStyle.Regular), NoteBox.Width, NoteHow).Height > NoteBox.Height) cut.Add(note); return; }
            foreach (Rooms.Room r in rooms)     // (names and facts end in "..."; the players and the reason never)
            {
                if (Draw.Measure(r.Players, Win.F(9.75F, FontStyle.Bold), 0, TextFormatFlags.SingleLine).Width > S(64)) cut.Add(r.Players);
                if (Draw.Measure(r.Not, Win.F(8.25F, FontStyle.Regular), S(82), TextFormatFlags.WordBreak).Height > S(32)) cut.Add(r.Not);
            }
        }
    }

    // "Something runs": a thin line across the window with a part that moves (still when Windows' animations are off).
    internal sealed class Meter : Piece
    {
        public float At;

        public Meter(LauncherForm win) : base(win, false) { }

        protected override void Render(Graphics g)
        {
            RectangleF r = ClientRectangle;
            using (SolidBrush b = new SolidBrush(Look.Plain ? Look.Card : Color.FromArgb(0xC9, 0xA4, 0x72))) g.FillRectangle(b, r);
            float w = r.Width * 0.28F;
            float x = Win.Motion ? -w + (r.Width + w) * At : 0;
            using (SolidBrush b = new SolidBrush(Look.Brown)) g.FillRectangle(b, x, r.Y, Win.Motion ? w : r.Width, r.Height);
        }
    }

    internal sealed class LauncherForm : Form
    {
        private const int WideAt100 = 960, HighAt100 = 600;
        private const int Home = 0, HostPage = 1, JoinPage = 2, LocalPage = 3, PlayerPage = 4, KitPage = 5, Pages = 6;
        private readonly string top;
        private readonly string extra;
        private readonly bool shot;
        private readonly bool unseen;           // (--shot, or OOT_COOP_LAUNCHER_UNSEEN=1 in tests: off screen, never the focus)
        private readonly float scale = 1F;      // what 96 units are drawn as (1.5 at 150%)
        private readonly float fontMul = 1F;    // (OOT_COOP_LAUNCHER_SCALE: the fonts at that scale on this screen)
        private readonly Dictionary<string, Font> fonts = new Dictionary<string, Font>();
        private readonly List<Piece> all = new List<Piece>();
        private readonly List<RectangleF>[] panels = new List<RectangleF>[Pages];
        private readonly Bitmap[] backdrops = new Bitmap[Pages];
        private int page;
        private bool loading;

        // the header and the line under every page
        private readonly Btn[] tabs = new Btn[3];
        private readonly Btn playerCard;
        private readonly Txt status;
        private readonly Txt runNote;
        private readonly Btn showButton;
        private readonly Meter meter;
        // Play
        private readonly Btn playButton;
        private readonly Card hostCard, joinCard, localCard;
        // Host a game
        private readonly List<Card> modeCards = new List<Card>();
        private readonly Seg whoSeg;
        private readonly Stepper playersStep;
        private readonly Txt codeLabel, codeNote, roomLabel, roomNote, approveNote, relayText, summary, hostNote, codeTitle, codeText;
        private readonly Field roomField;
        private readonly Switch approveSwitch;
        private readonly Btn hostButton, copyButton, soloButton;
        private readonly Txt whoLabel, playersLabel, playersNote, approveLabel, serverLabel, arenaLabel, kitLabel, shrinesLabel, shrinesNote, trialNote;
        private readonly Seg arenaSeg;
        private readonly Chooser kitChooser;
        private readonly Switch shrinesSwitch;
        private bool steamSeen;                 // the game's page had saved Steam friends only: offered until this window closes
        private bool trialChosen;               // Trial of Courage is the chosen card (no line of the file says it: until this window closes)
        // Join a game
        private readonly Field joinField, passField;
        private readonly Btn pasteButton, joinButton, refreshButton;
        private readonly GameList gameList;
        private bool asking;                    // the public games are being asked for
        private DateTime askedAt = DateTime.MinValue;
        // Local co-op
        private readonly List<Card> countCards = new List<Card>();
        private readonly Txt localSetup;
        private readonly Btn localButton;
        // Player
        private readonly Field nameField;
        private readonly Txt nameNote, colourName, lockNote;
        private readonly Swatches swatches;
        private readonly Seg voiceSeg;
        // Kit and help
        private readonly List<Card> kitCards = new List<Card>();
        private Card reportCard;
        private Process report;

        private string loadedName = "", loadedColor = "", loadedVoice = "off", loadedRoom = "", loadedWho = "friends";
        private int localCount;                 // 0: ask in the setup window, else 2 to 4

        private readonly Timer timer = new Timer();
        private readonly Timer glide = new Timer();
        private readonly List<Piece> gliding = new List<Piece>();
        public readonly bool Motion;            // Windows' animations are on (and this is no picture)
        private Process start;
        private System.Threading.Mutex starting;    // (Settings.StartRunning: another Squadala window saves nothing meanwhile)
        private IntPtr console = IntPtr.Zero;
        private string lastText = "";
        private DateTime stillSince = DateTime.UtcNow;
        private TimeSpan cpuSince = TimeSpan.Zero;
        private bool shown;
        private readonly bool commanded;        // opened by --host, --join, ...: the public games are not asked for

        // A Host or Join asked of the game through the one-shot request (class Request).
        private string request;                 // "host" or "join" while this window's request is out, else null
        private string joinLine = "";           // a join's clipboard text (never in a command line, a file or a log)
        private bool taken;                     // the game took the request (its file is gone)
        private bool waiting;                   // the start has ended, the game runs: until it hosts and its code is seen
        private DateTime stamped, endedAt, takenAt;
        private string clipWas = "";
        private long clipSerial;
        private string code = "";
        private static readonly TimeSpan StampEvery = StampTime();

        // The start sits still this long (no new text in its window, no CPU) before this window shows it.
        private static readonly TimeSpan StillLimit = TimeSpan.FromSeconds(8);

        private static TimeSpan StampTime()
        {
            int ms;     // (OOT_COOP_LAUNCHER_STAMP_MS: tests)
            if (Int32.TryParse(Environment.GetEnvironmentVariable("OOT_COOP_LAUNCHER_STAMP_MS"), out ms) && ms >= 100) return TimeSpan.FromMilliseconds(ms);
            return TimeSpan.FromSeconds(30);
        }

        // (--shot: the window is drawn into a picture and never takes the focus)
        protected override bool ShowWithoutActivation { get { return unseen; } }

        [DllImport("user32.dll")] private static extern bool SystemParametersInfo(uint action, uint param, out bool value, uint ini);

        public LauncherForm(string top, string extra, string runNow, string runArgs, bool shot)
        {
            this.top = top;
            this.extra = extra;
            this.shot = shot;
            commanded = runNow != null;
            unseen = shot || Environment.GetEnvironmentVariable("OOT_COOP_LAUNCHER_UNSEEN") == "1";
            float real = 1F;
            try { using (Graphics g = Graphics.FromHwnd(IntPtr.Zero)) { real = g.DpiX / 96F; } } catch (Exception) { }
            scale = real;
            // A small screen at a big scale (1366x768 at 150%, 1920x1080 at 200%): as big as fits above the taskbar, so the status
            // line and "Show the start window" are never off the screen.
            try
            {
                Size room = Screen.PrimaryScreen.WorkingArea.Size;
                float fits = Math.Min((room.Width - 16 * real) / WideAt100, (room.Height - SystemInformation.CaptionHeight - 16 * real) / HighAt100);
                if (fits < scale) scale = Math.Max(0.75F, (float)Math.Floor(fits * 4) / 4);     // (whole quarters: the scales the tests draw)
            }
            catch (Exception) { }
            int asked;
            if (Int32.TryParse(Environment.GetEnvironmentVariable("OOT_COOP_LAUNCHER_SCALE"), out asked) && asked >= 75 && asked <= 300) scale = asked / 100F;
            fontMul = scale / real;
            bool moves = true;
            try { if (!SystemParametersInfo(0x1042, 0, out moves, 0)) moves = true; } catch (Exception) { }     // SPI_GETCLIENTAREAANIMATION
            Motion = moves && !unseen && !Look.Plain && !SystemInformation.TerminalServerSession;

            // Every place and size below is written for 100% and scaled here (S), not by Windows Forms.
            SuspendLayout();
            AutoScaleMode = AutoScaleMode.None;
            DoubleBuffered = true;
            string ver = Kit.Version(top);
            Text = "Squadala!" + (ver.Length > 0 ? " " + ver : "");
            FormBorderStyle = FormBorderStyle.FixedSingle;
            MaximizeBox = false;
            MinimizeBox = true;
            StartPosition = FormStartPosition.CenterScreen;
            Font = F(9.75F, FontStyle.Regular);
            BackColor = Look.Sand;
            ForeColor = Look.Ink;
            ClientSize = new Size(S(WideAt100), S(HighAt100));
            try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch (Exception) { }
            for (int i = 0; i < Pages; i++) panels[i] = new List<RectangleF>();

            // ---- the header, on every page: the name, the pages, who plays ----
            Txt word = Say(-1, "Squadala!", 78, 9, 0, 0, 14F, FontStyle.Bold, Color.Empty);
            word.Dark = true; word.NoKeys = true;
            Txt verText = Say(-1, ver.Length > 0 ? ver : "test build", 79, 37, 140, 16, 8.25F, FontStyle.Regular, Look.OnBarSoft);
            verText.Dark = true; verText.NoKeys = true; verText.Wrap = false; verText.MayCut = true;
            string[] names = new string[] { "Pl&ay", "Pla&yer", "&Kit and help" };
            int[] goes = new int[] { Home, PlayerPage, KitPage };
            int[] wide = new int[] { 70, 82, 122 };
            int tx = 236;
            for (int i = 0; i < 3; i++)
            {
                Btn t = Put(new Btn(this, 2), -1, tx, 14, wide[i], 36, 5);
                t.Text = names[i];
                int to = goes[i];
                t.Click += delegate { SelectPage(to, to == Home); };     // (Play: Enter plays, as the status line says)
                tabs[i] = t;
                tx += wide[i] + 12;
            }
            playerCard = Put(new Btn(this, 5), -1, 716, 10, 220, 44, 5);
            playerCard.Click += delegate { SelectPage(PlayerPage, true); };

            // ---- Play: the art, Play (first, the default: Enter), and the three ways to play together ----
            Txt hero = Say(Home, "Squadala!", 56, 104, 0, 0, 28F, FontStyle.Bold, Color.Empty);
            hero.Dark = true; hero.NoKeys = true;
            Txt tag = Say(Home, "Ocarina of Time Remake: online co-op", 58, 160, 0, 0, 11F, FontStyle.Regular, Look.OnBarSoft);
            tag.Dark = true; tag.NoKeys = true;
            playButton = Put(new Btn(this, 3), Home, 56, 208, 224, 64, 9);
            playButton.Text = "&Play";
            playButton.AccessibleName = "Play";
            playButton.Click += delegate { Press("play"); };
            Txt solo = Say(Home, "Solo, or with friends from the game's menu. Enter starts it.", 300, 214, 170, 56, 9F, FontStyle.Regular, Look.OnBarSoft);
            solo.Dark = true; solo.NoKeys = true;
            hostCard = StartCard(24, "&Host a game", "Choose the mode and who can join, then get a code for your friends.", new string[] { "blue" }, HostPage);
            joinCard = StartCard(336, "&Join a game", "With a friend's code, a room name or an address.", new string[] { "red" }, JoinPage);
            localCard = StartCard(648, "&Local co-op", "2 to 4 players on this PC, a window and a controller each.", new string[] { "green" }, LocalPage);

            // ---- Host a game: the game's own Host page rows, saved into its own lines ----
            Title(HostPage, "Host a game");
            Say(HostPage, "Game mode", 24, 116, 0, 0, 10F, FontStyle.Bold, Look.Soft);
            int n = Settings.Modes.Length;
            int cw = (912 - 24 * (n - 1)) / n;
            for (int i = 0; i < n; i++)
            {
                Card c = Put(new Card(this, 4), HostPage, 24 + i * (cw + 24), 144, cw, 128, 12);
                string[] m = Settings.Modes[i];
                c.Text = m[1];
                c.Words = m[2];
                c.Sprites = m[3].Split(',');
                c.Radio = true;
                c.Group = "mode";
                c.AccessibleRole = AccessibleRole.RadioButton;
                c.AccessibleName = "Game mode: " + m[1] + ". " + m[2];
                string key = m[0];
                c.Click += delegate
                {
                    if (loading || start != null || waiting) return;
                    string problem = Settings.SetHostMode(this.top, key);
                    if (problem == null) trialChosen = key == "trial";
                    Commit(problem, "Saved: the game mode is " + Settings.Modes[ModeAt(key)][1] + ".");
                };
                modeCards.Add(c);
            }
            // the rows: five places (y for 100%); Trial of Courage shows its own three first, then who can join and the players
            panels[HostPage].Add(Box(24, 288, 600, 232));
            whoLabel = Say(HostPage, "&Who can join", 44, 0, 0, 0, 9.75F, FontStyle.Bold, Color.Empty);
            whoSeg = Put(new Seg(this), HostPage, 176, 0, 432, 34, 5);
            whoSeg.AccessibleName = "Who can join";
            whoSeg.Changed += delegate
            {
                string w = whoSeg.Index == 1 ? "public" : whoSeg.Index == 2 ? "steam" : "friends";
                Commit(Settings.SetHostWho(this.top, w), w == "public" ? "Saved: a public game. Anyone can join it from the public list, with no password."
                    : w == "steam" ? "Saved: only your Steam friends see and join your game." : "Saved: friends join with your code.");
            };
            playersLabel = Say(HostPage, "&Players", 44, 0, 0, 0, 9.75F, FontStyle.Bold, Color.Empty);
            playersStep = Put(new Stepper(this), HostPage, 176, 0, 132, 34, 5);
            playersStep.Min = Settings.MinPlayers;
            playersStep.Max = Settings.MaxPlayers;
            playersStep.AccessibleName = "Players: the most in your game, you included";
            playersStep.Changed += delegate { Commit(Settings.SetHostPlayers(this.top, playersStep.Value.ToString()), "Saved: up to " + playersStep.Value + " players."); };
            playersNote = Say(HostPage, "The most in your game, you included.", 322, 0, 290, 20, 9F, FontStyle.Regular, Look.Soft);
            approveLabel = Say(HostPage, "Appro&ve joins", 44, 0, 0, 0, 9.75F, FontStyle.Bold, Color.Empty);
            approveSwitch = Put(new Switch(this), HostPage, 176, 0, 100, 32, 5);
            approveSwitch.AccessibleName = "Approve joins";
            approveSwitch.Changed += delegate { Commit(Settings.SetHostApprove(this.top, approveSwitch.On ? "on" : "off"), approveSwitch.On ? "Saved: you let in each player who asks to join." : "Saved: players join without asking."); };
            approveNote = Say(HostPage, "You let in each player who asks to join.", 290, 0, 322, 20, 9F, FontStyle.Regular, Look.Soft);
            codeLabel = Say(HostPage, "Code", 44, 0, 0, 0, 9.75F, FontStyle.Bold, Color.Empty);
            codeNote = Say(HostPage, "Made by the game when it hosts. It shows at the right, ready to paste.", 176, 0, 436, 20, 9F, FontStyle.Regular, Look.Soft);
            roomLabel = Say(HostPage, "&Room name", 44, 0, 0, 0, 9.75F, FontStyle.Bold, Color.Empty);
            roomField = Put(new Field(this), HostPage, 176, 0, 200, 34, 5);
            roomField.Box.MaxLength = 24;
            roomField.Box.AccessibleName = "Room name";
            roomField.Box.Leave += delegate { CommitRoom(); };
            roomField.Box.KeyDown += delegate(object s, KeyEventArgs e) { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; CommitRoom(); } };
            roomNote = Say(HostPage, "Its name on the public list: 3 to 24 letters, digits, - or _.", 390, 0, 222, 36, 9F, FontStyle.Regular, Look.Soft);
            serverLabel = Say(HostPage, "Server", 44, 0, 0, 0, 9.75F, FontStyle.Bold, Color.Empty);
            relayText = Say(HostPage, "", 176, 0, 436, 20, 9.75F, FontStyle.Regular, Color.Empty);
            relayText.Wrap = false; relayText.MayCut = true; relayText.NoKeys = true;
            // Trial of Courage: the game's own Trial page rows
            arenaLabel = Say(HostPage, "A&rena", 44, 0, 0, 0, 9.75F, FontStyle.Bold, Color.Empty);
            arenaSeg = Put(new Seg(this), HostPage, 176, 0, 432, 34, 5);
            arenaSeg.AccessibleName = "Arena";
            string[] arenas = new string[Settings.Arenas.Length];
            for (int i = 0; i < arenas.Length; i++) arenas[i] = Settings.Arenas[i][1];
            arenaSeg.Items = arenas;
            arenaSeg.Changed += delegate { Commit(Settings.SetTrialArena(this.top, Settings.Arenas[arenaSeg.Index][0]), "Saved: the arena is " + Settings.Arenas[arenaSeg.Index][1] + "." + (arenaSeg.Index == 2 ? " The game takes it once your story has reached the field." : "")); };
            kitLabel = Say(HostPage, "K&it", 44, 0, 0, 0, 9.75F, FontStyle.Bold, Color.Empty);
            kitChooser = Put(new Chooser(this), HostPage, 176, 0, 240, 34, 5);
            kitChooser.AccessibleName = "Kit";
            string[] kits = new string[Settings.Kits.Length];
            for (int i = 0; i < kits.Length; i++) kits[i] = Settings.Kits[i][1];
            kitChooser.Items = kits;
            kitChooser.Changed += delegate { Commit(Settings.SetTrialKit(this.top, Settings.Kits[kitChooser.Index][0]), "Saved: your kit is " + Settings.Kits[kitChooser.Index][1] + "."); };
            shrinesLabel = Say(HostPage, "&Shrines", 44, 0, 0, 0, 9.75F, FontStyle.Bold, Color.Empty);
            shrinesSwitch = Put(new Switch(this), HostPage, 176, 0, 100, 32, 5);
            shrinesSwitch.AccessibleName = "Shrines";
            shrinesSwitch.Changed += delegate { Commit(Settings.SetTrialShrines(this.top, shrinesSwitch.On ? "on" : "off"), shrinesSwitch.On ? "Saved: the runs you start have arena shrines." : "Saved: the runs you start have no arena shrines."); };
            shrinesNote = Say(HostPage, "Arena shrines in the runs you start.", 290, 0, 322, 20, 9F, FontStyle.Regular, Look.Soft);
            panels[HostPage].Add(Box(648, 288, 288, 232));
            Say(HostPage, "Your game", 668, 304, 0, 0, 12F, FontStyle.Bold, Look.Brown);
            summary = Say(HostPage, "", 668, 330, 248, 72, 9F, FontStyle.Regular, Color.Empty);
            summary.NoKeys = true;
            soloButton = Put(new Btn(this, 1), HostPage, 668, 380, 248, 40, 6);
            soloButton.Text = "Start a&lone";
            soloButton.AccessibleName = "Start alone: start the game and the Trial of Courage run";
            soloButton.Click += delegate { PressHost("trial"); };
            hostButton = Put(new Btn(this, 1), HostPage, 668, 412, 248, 46, 6);
            hostButton.Text = "&Host";
            hostButton.AccessibleName = "Host: start the game and host";
            hostButton.Click += delegate { PressHost(trialChosen ? "host trial" : "host"); };
            hostNote = Say(HostPage, "", 668, 466, 248, 48, 9F, FontStyle.Regular, Look.Soft);
            hostNote.NoKeys = true;
            trialNote = Say(HostPage, "With friends, the game hosts and opens its Trial page: you press Start run.", 668, 475, 248, 34, 8.25F, FontStyle.Regular, Look.Soft);
            codeTitle = Say(HostPage, "Your code is on the clipboard. Paste it to your friends:", 668, 332, 248, 40, 9.75F, FontStyle.Regular, Color.Empty);
            codeText = Say(HostPage, "", 668, 376, 248, 30, 10.5F, FontStyle.Bold, Color.Empty);
            codeText.NoKeys = true; codeText.MayCut = true; codeText.Wrap = false;
            copyButton = Put(new Btn(this, 1), HostPage, 668, 412, 248, 46, 6);
            copyButton.Text = "&Copy the code";
            copyButton.Click += delegate { status.Text = Clip.Set(code) ? "Copied: the code is on the clipboard." : "The clipboard is in use by another program. Try Copy again."; };
            codeTitle.Shown = false; codeText.Shown = false; copyButton.Shown = false;

            // ---- Join a game: what the game's own "Paste code and join" reads, handed over on the clipboard ----
            Title(JoinPage, "Join a game");
            panels[JoinPage].Add(Box(24, 124, 400, 396));
            Say(JoinPage, "&Code, room or address", 44, 144, 0, 0, 10F, FontStyle.Bold, Color.Empty);
            joinField = Put(new Field(this), JoinPage, 44, 176, 360, 40, 5);
            joinField.Box.MaxLength = 400;
            joinField.Box.AccessibleName = "Code, room or address";
            joinField.Box.KeyDown += delegate(object s, KeyEventArgs e) { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; PressJoin(); } };
            pasteButton = Put(new Btn(this, 0), JoinPage, 308, 136, 96, 32, 5);
            pasteButton.Text = "Pas&te";
            pasteButton.AccessibleName = "Paste from the clipboard";
            pasteButton.Click += delegate { Paste(); };
            Say(JoinPage, "What your friend sent you: an invite code, a room name, or an address such as 192.168.1.20:27510. A pasted line may hold the password too.", 44, 224, 360, 56, 9F, FontStyle.Regular, Look.Soft);
            Say(JoinPage, "Pass&word", 44, 296, 0, 0, 10F, FontStyle.Bold, Color.Empty);
            passField = Put(new Field(this), JoinPage, 44, 322, 360, 40, 5);
            passField.Box.MaxLength = 128;
            passField.Box.UseSystemPasswordChar = true;
            passField.Box.AccessibleName = "Password";
            passField.Box.KeyDown += delegate(object s, KeyEventArgs e) { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; PressJoin(); } };
            Say(JoinPage, "Only when it is not in the line above. A public game needs none.", 44, 370, 360, 38, 9F, FontStyle.Regular, Look.Soft);
            joinButton = Put(new Btn(this, 1), JoinPage, 44, 440, 160, 48, 6);
            joinButton.Text = "&Join";
            joinButton.AccessibleName = "Join: start the game and join";
            joinButton.Click += delegate { PressJoin(); };
            Say(JoinPage, "The game opens and joins by itself. What goes wrong is said in the game.", 220, 438, 184, 56, 9F, FontStyle.Regular, Look.Soft);
            // the public games (class Rooms): a Join of their own each
            panels[JoinPage].Add(Box(440, 124, 496, 396));
            Txt games = Say(JoinPage, "Public games", 464, 142, 0, 0, 12F, FontStyle.Bold, Look.Brown);
            games.NoKeys = true;
            // (the list does not say which games ask their host; a public game does unless its host turned that off)
            Txt asks = Say(JoinPage, "The host may have to let you in.", 590, 146, 218, 18, 9F, FontStyle.Regular, Look.Soft);
            refreshButton = Put(new Btn(this, 0), JoinPage, 816, 136, 100, 32, 5);
            refreshButton.Text = "&Refresh";
            refreshButton.AccessibleName = "Refresh the public games";
            refreshButton.Click += delegate { AskRooms(true); };
            gameList = Put(new GameList(this), JoinPage, 452, 180, 472, 328, 3);
            gameList.Join += delegate(Rooms.Room r) { PressRoom(r); };
            gameList.Filled += delegate { Show(asks, gameList.Count > 0); };
            gameList.Say(Rooms.Idle);

            // ---- Local co-op: the number of players, then the kit's own setup window ----
            Title(LocalPage, "Local co-op");
            Say(LocalPage, "Number of players", 24, 118, 0, 0, 10F, FontStyle.Bold, Look.Soft);
            string[] counts = new string[] { "Ask me", "2 players", "3 players", "4 players" };
            for (int i = 0; i < 4; i++)
            {
                Card c = Put(new Card(this, 3), LocalPage, 24 + i * 234, 148, 210, 104, 12);
                c.Text = counts[i];
                c.Big = i == 0 ? "?" : (i + 1).ToString();
                c.Dots = i == 0 ? 0 : i + 1;
                c.Radio = true;
                c.Group = "count";
                c.AccessibleRole = AccessibleRole.RadioButton;
                c.AccessibleName = i == 0 ? "Number of players: ask in the setup window" : "Number of players: " + (i + 1);
                int count = i == 0 ? 0 : i + 1;
                c.Click += delegate { localCount = count; foreach (Card o in countCards) o.Chosen = o == c; };
                c.Chosen = i == 0;
                countCards.Add(c);
            }
            panels[LocalPage].Add(Box(24, 280, 912, 214));
            Say(LocalPage, "On this PC", 48, 300, 0, 0, 12F, FontStyle.Bold, Look.Brown);
            Say(LocalPage, "Each player gets a game window and a controller. The setup window that opens next chooses the screens and the names.", 48, 330, 520, 44, 9.75F, FontStyle.Regular, Color.Empty);
            localSetup = Say(LocalPage, "", 48, 380, 520, 40, 9.75F, FontStyle.Regular, Look.Soft);
            localSetup.NoKeys = true;
            localButton = Put(new Btn(this, 1), LocalPage, 48, 428, 240, 48, 6);
            localButton.Text = "&Start local co-op";
            localButton.Click += delegate { Press("local"); };

            // ---- Player: the game's own Settings > You values ----
            Txt pt = Say(PlayerPage, "Player", 24, 76, 0, 0, 17F, FontStyle.Bold, Look.Brown);
            pt.NoKeys = true;
            panels[PlayerPage].Add(Box(24, 124, 600, 330));
            Say(PlayerPage, "&Name", 48, 144, 0, 0, 10F, FontStyle.Bold, Color.Empty);
            nameField = Put(new Field(this), PlayerPage, 48, 170, 280, 40, 5);
            nameField.Box.MaxLength = 32;     // (16 characters; a character may be two units)
            nameField.Box.AccessibleName = "Name";
            nameField.Box.Leave += delegate { CommitName(); };
            nameField.Box.KeyDown += delegate(object s, KeyEventArgs e) { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; CommitName(); } };
            nameNote = Say(PlayerPage, "1 to 16 characters", 342, 181, 250, 20, 9F, FontStyle.Regular, Look.Soft);
            Say(PlayerPage, "&Tunic colour", 48, 230, 0, 0, 10F, FontStyle.Bold, Color.Empty);
            swatches = Put(new Swatches(this), PlayerPage, 44, 254, 548, 44, 5);
            swatches.AccessibleName = "Tunic colour";
            swatches.Changed += delegate { CommitColor(); };
            colourName = Say(PlayerPage, "", 48, 304, 552, 20, 9F, FontStyle.Regular, Look.Soft);
            colourName.Wrap = false; colourName.MayCut = true; colourName.NoKeys = true;
            Say(PlayerPage, "&Voice chat", 48, 342, 0, 0, 10F, FontStyle.Bold, Color.Empty);
            voiceSeg = Put(new Seg(this), PlayerPage, 48, 368, 500, 36, 5);
            voiceSeg.AccessibleName = "Voice chat";
            voiceSeg.Changed += delegate { CommitVoice(); };
            Say(PlayerPage, "The microphone opens only while you are in a co-op session, never solo.", 48, 414, 552, 20, 9F, FontStyle.Regular, Look.Soft);
            panels[PlayerPage].Add(Box(648, 124, 288, 330));
            Say(PlayerPage, "The same as in the game", 668, 296, 0, 0, 12F, FontStyle.Bold, Look.Brown);
            Say(PlayerPage, "These are the game's own settings (Settings, then You): a change here shows there at its next start, and the other way round.", 668, 326, 248, 62, 9F, FontStyle.Regular, Color.Empty);
            Say(PlayerPage, "The rest of Link's look and the microphone are picked in the game: Customize Link.", 668, 394, 248, 50, 9F, FontStyle.Regular, Look.Soft);
            lockNote = Say(PlayerPage, "", 24, 468, 912, 44, 9.75F, FontStyle.Bold, Color.Empty);
            lockNote.NoKeys = true;

            // ---- Kit and help ----
            Txt kt = Say(KitPage, "Kit and help", 24, 76, 0, 0, 17F, FontStyle.Bold, Look.Brown);
            kt.NoKeys = true;
            string[][] rows = new string[][] {
                new string[] { "update", "&Update now", "Looks for a newer Squadala and installs it. Your saves and settings are kept." },
                new string[] { "report", "&Report a problem", "A small form: say what happened. Nothing is sent before you press Send." },
                new string[] { "logs", "&Make a full log zip", "The logs of this kit in one zip, to attach to a bug report on Discord." },
                new string[] { "tools", "&Tools folder", "Opens the kit's Tools folder: choose the game file, upscaling, revert, uninstall." },
                new string[] { "desktop", "&Desktop shortcut", "Puts Squadala on your desktop. It starts the game at once (Play)." } };
            for (int i = 0; i < rows.Length; i++)
            {
                Card c = Put(new Card(this, 2), KitPage, 24 + (i % 2) * 468, 124 + (i / 2) * 108, 444, 84, 12);
                c.Text = rows[i][1];
                c.Words = rows[i][2];
                c.Sign = i;
                c.AccessibleName = Strip(rows[i][1]) + ". " + rows[i][2];
                string what = rows[i][0];
                if (what == "desktop") c.Click += delegate { MakeDesktopShortcut(); };
                else c.Click += delegate { Press(what); };
                if (what == "report") reportCard = c;
                kitCards.Add(c);
            }

            panels[KitPage].Add(Box(492, 340, 444, 84));
            Txt kitName = Say(KitPage, "Squadala " + (ver.Length > 0 ? ver : "test build"), 612, 356, 0, 0, 11F, FontStyle.Bold, Color.Empty);
            kitName.NoKeys = true;
            Txt kitWhere = Say(KitPage, "This kit: " + Kit.Shown(top), 612, 382, 310, 20, 9F, FontStyle.Regular, Look.Soft);
            kitWhere.Wrap = false; kitWhere.MayCut = true; kitWhere.NoKeys = true;

            // ---- under every page: what happens now ----
            meter = Put(new Meter(this), -1, 0, 544, WideAt100, 4, 0);
            meter.Shown = false;
            status = Say(-1, "", 24, 554, 690, 20, 9.75F, FontStyle.Regular, Color.Empty);
            status.Wrap = false; status.MayCut = true; status.NoKeys = true;
            status.AccessibleName = "Status";
            status.AccessibleRole = AccessibleRole.StatusBar;
            runNote = Say(-1, "", 24, 575, 690, 18, 9F, FontStyle.Regular, Look.Soft);
            runNote.Wrap = false; runNote.MayCut = true; runNote.NoKeys = true;
            runNote.Shown = false;
            showButton = Put(new Btn(this, 0), -1, 728, 555, 208, 34, 5);
            showButton.Text = "&Show the start window";
            showButton.Shown = false;
            showButton.Click += delegate { ShowStart(); };
            ResumeLayout(false);

            page = -1;
            LoadSettings();
            SelectPage(Home, false);
            ActiveControl = playButton;
            timer.Interval = 500;
            timer.Tick += delegate { Watch(); };
            glide.Interval = 16;
            glide.Tick += delegate { GlideStep(); };
            Activated += delegate { if (start == null && !waiting) LoadSettings(); };
            FormClosed += delegate { Rooms.Stop(); };
            FormClosing += delegate
            {
                if (start != null && !HasEnded()) { ShowStart(); if (request != null && !taken && !GameNow()) Request.Drop(); }
                else if (waiting) { if (!taken && !GameNow()) Request.Drop(); }
                else if (!this.shot) { CommitName(); CommitRoom(); }
            };
            if (unseen)
            {
                StartPosition = FormStartPosition.Manual;
                Location = new Point(-30000, -30000);
                ShowInTaskbar = false;
            }
            if (!shot && runNow != null)
            {
                Shown += delegate
                {
                    if (runNow == "host" || runNow == "trial" || runNow == "host-trial") { trialChosen = runNow != "host"; SelectPage(HostPage, false); PressHost(runNow == "host-trial" ? "host trial" : runNow); if (start == null) NothingStarted(); }
                    else if (runNow == "join") { SelectPage(JoinPage, false); JoinWith(Clip.Get()); if (start == null) NothingStarted(); }
                    else Begin(runNow, runArgs);
                };
            }
        }

        // (--host / --join with nothing to start: the page says why and the window stays; tests: printed, exit 1)
        public string Refused;
        private void NothingStarted()
        {
            Refused = status.Text;
            if (unseen) { Program.Say(status.Text); Close(); }
        }

        // (--shot: Windows keeps a window no bigger than the screen; a picture at 200% on a small screen is drawn whole)
        protected override void WndProc(ref Message m)
        {
            base.WndProc(ref m);
            if (m.Msg != 0x24 || !shot) return;         // WM_GETMINMAXINFO: ptMaxTrackSize
            Marshal.WriteInt32(m.LParam, 32, 16000);
            Marshal.WriteInt32(m.LParam, 36, 16000);
        }

        [DllImport("user32.dll")] private static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);

        public int S(int at100)
        {
            return (int)Math.Round(at100 * scale);
        }

        public Font F(float points, FontStyle style)
        {
            string key = points + "/" + (int)style;
            Font f;
            if (!fonts.TryGetValue(key, out f)) { f = new Font("Segoe UI", points * fontMul, style); fonts[key] = f; }
            return f;
        }

        private static string Strip(string text)
        {
            return text.Replace("&&", "\u0001").Replace("&", "").Replace("\u0001", "&");
        }

        // ---- putting things on a page (places for 100%) ----
        private T Put<T>(T p, int onPage, int x, int y, int w, int h, int pad) where T : Piece
        {
            p.Page = onPage;
            p.Pad = S(pad);
            p.Font = F(9.75F, FontStyle.Regular);
            p.SetBounds(S(x) - p.Pad, S(y) - p.Pad, S(w) + 2 * p.Pad, S(h) + 2 * p.Pad);
            p.Visible = false;
            Controls.Add(p);
            all.Add(p);
            return p;
        }

        // A text. w = 0: one line, as wide as its words; else that box (its words wrap in it).
        private Txt Say(int onPage, string text, int x, int y, int w, int h, float points, FontStyle style, Color colour)
        {
            Txt t = new Txt(this);
            t.Colour = colour;
            Put(t, onPage, x, y, Math.Max(1, w), Math.Max(1, h), 0);
            t.Font = F(points, style);
            t.Text = text;
            if (w == 0)
            {
                Size s = Draw.Measure(Strip(text), t.Font, 0, TextFormatFlags.SingleLine);
                t.Size = new Size(s.Width + 2, s.Height + 1);
            }
            else t.Wrap = true;
            return t;
        }

        private RectangleF Box(int x, int y, int w, int h)
        {
            return new RectangleF(S(x), S(y), S(w), S(h));
        }

        // A page reached from Play: Back, then its name.
        private void Title(int onPage, string name)
        {
            Btn back = Put(new Btn(this, 4), onPage, 24, 76, 86, 32, 5);
            back.Text = "&Back";
            back.AccessibleName = "Back to Play";
            back.Click += delegate { int from = page; SelectPage(Home, false); (from == HostPage ? hostCard : from == JoinPage ? joinCard : localCard).Focus(); };
            Txt t = Say(onPage, name, 124, 76, 0, 0, 17F, FontStyle.Bold, Look.Brown);
            t.NoKeys = true;
        }

        private Card StartCard(int x, string title, string words, string[] sprites, int to)
        {
            Card c = Put(new Card(this, 0), Home, x, 330, 288, 184, 12);
            c.Text = title;
            c.Words = words;
            c.Sprites = sprites;
            c.AccessibleName = Strip(title) + ". " + words;
            c.Click += delegate { SelectPage(to, true); };
            return c;
        }

        // A thing of the Host page moved to a row (y for 100%; its own place across stays).
        private void At(Piece p, int y)
        {
            p.Top = S(y) - p.Pad;
        }

        // The Host page's rows for the chosen mode: five places.
        private void HostRows(bool trial, bool pub, bool showCode)
        {
            int[] ys = new int[] { 300, 343, 386, 429, 472 };
            int next = 0;
            Show(arenaLabel, trial); Show(arenaSeg, trial); Show(kitLabel, trial); Show(kitChooser, trial);
            Show(shrinesLabel, trial); Show(shrinesSwitch, trial); Show(shrinesNote, trial);
            if (trial)
            {
                At(arenaLabel, ys[next] + 7); At(arenaSeg, ys[next]); next++;
                At(kitLabel, ys[next] + 7); At(kitChooser, ys[next]); next++;
                At(shrinesLabel, ys[next] + 7); At(shrinesSwitch, ys[next] + 1); At(shrinesNote, ys[next] + 8); next++;
            }
            At(whoLabel, ys[next] + 7); At(whoSeg, ys[next]); next++;
            At(playersLabel, ys[next] + 7); At(playersStep, ys[next]); At(playersNote, ys[next] + 8); next++;
            Show(approveLabel, !trial); Show(approveSwitch, !trial); Show(approveNote, !trial);
            Show(roomLabel, !trial && pub); Show(roomField, !trial && pub); Show(roomNote, !trial && pub);
            Show(codeLabel, !trial && !pub); Show(codeNote, !trial && !pub);
            Show(serverLabel, !trial); Show(relayText, !trial);
            if (!trial)
            {
                At(approveLabel, ys[next] + 7); At(approveSwitch, ys[next] + 1); At(approveNote, ys[next] + 8); next++;
                At(roomLabel, ys[next] + 7); At(roomField, ys[next]); At(roomNote, ys[next]); At(codeLabel, ys[next] + 7); At(codeNote, ys[next] + 8); next++;
                At(serverLabel, ys[next] + 7); At(relayText, ys[next] + 7);
            }
            // the right card: what is hosted, then Host (Trial of Courage: Start alone above it), or the code
            Show(summary, !showCode); Show(hostButton, !showCode); Show(hostNote, !showCode && !trial);
            Show(soloButton, !showCode && trial); Show(trialNote, !showCode && trial);
            Show(codeTitle, showCode); Show(codeText, showCode); Show(copyButton, showCode);
            hostButton.Text = trial ? "&Host with friends" : "&Host";
            hostButton.AccessibleName = trial ? "Host with friends: start the game, host, and open the Trial of Courage page" : "Host: start the game and host";
            At(hostButton, trial ? 428 : 412);
            hostButton.Height = S(trial ? 40 : 46) + 2 * hostButton.Pad;
        }

        private static int ModeAt(string key)
        {
            for (int i = 0; i < Settings.Modes.Length; i++) { if (Settings.Modes[i][0] == key) return i; }
            return 0;
        }

        // The card before or after this one in its group (round, as radio buttons).
        public Card Beside(Card c, int step)
        {
            List<Card> group = new List<Card>();
            foreach (Piece p in all) { Card o = p as Card; if (o != null && o.Group == c.Group && o.Page == c.Page && o.Enabled) group.Add(o); }
            int at = group.IndexOf(c);
            return at < 0 || group.Count == 0 ? null : group[(at + step + group.Count) % group.Count];
        }

        // ---- the window's own picture: behind everything, and behind each piece ----
        private Bitmap BackdropOf(int which)
        {
            if (which < 0) which = 0;
            Bitmap b = backdrops[which];
            if (b != null && b.Width == ClientSize.Width && b.Height == ClientSize.Height) return b;
            if (b != null) b.Dispose();
            b = new Bitmap(Math.Max(1, ClientSize.Width), Math.Max(1, ClientSize.Height), PixelFormat.Format32bppRgb);
            using (Graphics g = Graphics.FromImage(b)) PaintBackdrop(g, which, b.Width, b.Height);
            backdrops[which] = b;
            return b;
        }

        public void Backdrop(Graphics g, Control c)
        {
            Bitmap b = BackdropOf(page);
            Point at = c.Location;
            Rectangle src = Rectangle.Intersect(new Rectangle(at.X, at.Y, c.Width, c.Height), new Rectangle(0, 0, b.Width, b.Height));
            if (src.Width <= 0 || src.Height <= 0) return;
            g.DrawImage(b, new Rectangle(src.X - at.X, src.Y - at.Y, src.Width, src.Height), src, GraphicsUnit.Pixel);
        }

        protected override void OnPaintBackground(PaintEventArgs e)
        {
            Bitmap b = BackdropOf(page);
            e.Graphics.DrawImage(b, new Rectangle(0, 0, b.Width, b.Height), new Rectangle(0, 0, b.Width, b.Height), GraphicsUnit.Pixel);
        }

        private void PaintBackdrop(Graphics g, int which, int w, int h)
        {
            bool plain = Look.Plain;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.PixelOffsetMode = PixelOffsetMode.HighQuality;
            using (LinearGradientBrush b = new LinearGradientBrush(new Rectangle(0, 0, w, h), Look.Sand, Look.Mix(Look.Sand, Look.SandLow, 0.5F), 90F)) g.FillRectangle(b, 0, 0, w, h);
            int band = S(544);
            using (SolidBrush b = new SolidBrush(Look.SandLow)) g.FillRectangle(b, 0, band, w, h - band);
            using (Pen p = new Pen(plain ? Look.Ink : Color.FromArgb(60, Look.Ink), 1F)) g.DrawLine(p, 0, band, w, band);
            int head = S(64);
            using (SolidBrush b = new SolidBrush(Look.Bar)) g.FillRectangle(b, 0, 0, w, head);
            if (plain) using (Pen p = new Pen(Look.Ink, 1F)) g.DrawLine(p, 0, head, w, head);
            else using (LinearGradientBrush b = new LinearGradientBrush(new Rectangle(0, head - 1, w, S(10) + 1), Color.FromArgb(70, 0x3A, 0x1A, 0x0D), Color.FromArgb(0, 0x3A, 0x1A, 0x0D), 90F)) g.FillRectangle(b, 0, head, w, S(10));
            Art.Put(g, "sprout", S(54), S(18), S(5));
            if (which == Home) PaintHero(g);
            foreach (RectangleF r in panels[which])
            {
                Draw.Shadow(g, r, S(14), S(5), S(2), 40);
                Draw.Fill(g, r, S(14), Look.Card);
                Draw.Stroke(g, RectangleF.Inflate(r, -0.5F, -0.5F), S(14), Look.Line, Math.Max(1F, S(1)));
            }
            // each page's own fairy, in its side card
            // (the Join page's is drawn by its list while that has no game to show)
            if (which == PlayerPage) Art.Put(g, "blue", S(160), S(752), S(130));
            else if (which == LocalPage) { Art.Put(g, "orange", S(100), S(606), S(380)); Art.Put(g, "green", S(140), S(762), S(296)); }
            else if (which == KitPage) Art.Put(g, "orange", S(60), S(508), S(352));
        }

        // The hero: the owner's fairies and the sprout over a deep brown card, a little out of its upper edge.
        private void PaintHero(Graphics g)
        {
            RectangleF r = new RectangleF(S(24), S(84), S(912), S(220));
            float rad = S(20);
            Draw.Shadow(g, r, rad, S(8), S(4), 80);
            using (GraphicsPath shape = Draw.Round(r, rad))
            {
                if (Look.Plain)
                {
                    using (SolidBrush b = new SolidBrush(Look.Card)) g.FillPath(b, shape);
                    using (Pen p = new Pen(Look.Ink, 1F)) g.DrawPath(p, shape);
                }
                else
                {
                    using (LinearGradientBrush b = new LinearGradientBrush(r, Color.FromArgb(0x8C, 0x45, 0x26), Color.FromArgb(0x40, 0x1E, 0x0F), 28F)) g.FillPath(b, shape);
                    Region was = g.Clip;
                    g.SetClip(shape, CombineMode.Intersect);
                    using (GraphicsPath glow = new GraphicsPath())
                    {
                        glow.AddEllipse(r.X + r.Width * 0.44F, r.Y - r.Height * 0.55F, r.Width * 0.62F, r.Height * 2.1F);
                        using (PathGradientBrush b = new PathGradientBrush(glow))
                        {
                            b.CenterColor = Color.FromArgb(150, 0xF0, 0xAE, 0x4E);
                            b.SurroundColors = new Color[] { Color.FromArgb(0, 0xF0, 0xAE, 0x4E) };
                            g.FillPath(b, glow);
                        }
                    }
                    g.Clip = was;
                }
            }
            Art.Put(g, "blue", S(160), r.X + S(486), r.Y - S(18));
            Art.Put(g, "orange", S(84), r.X + S(470), r.Y + S(134));
            Art.Put(g, "green", S(112), r.X + S(772), r.Y + S(112));
            Art.Put(g, "red", S(150), r.X + S(756), r.Y - S(14));
            Art.Put(g, "sprout", S(196), r.X + S(604), r.Y + S(16));
        }

        // ---- the pointer's highlight and the "runs" line, moved in a few steps ----
        public void Glide(Piece p)
        {
            if (!Motion) { p.Hot = p.Want; p.Invalidate(); return; }
            if (!gliding.Contains(p)) gliding.Add(p);
            glide.Start();
        }

        private void GlideStep()
        {
            for (int i = gliding.Count - 1; i >= 0; i--)
            {
                Piece p = gliding[i];
                float want = p.Want;
                p.Hot = Math.Abs(want - p.Hot) < 0.2F ? want : p.Hot + (want > p.Hot ? 0.2F : -0.2F);
                p.Invalidate();
                if (p.Hot == want) gliding.RemoveAt(i);
            }
            if (meter.Visible) { meter.At += 0.012F; if (meter.At > 1F) meter.At = 0F; meter.Invalidate(); }
            else if (gliding.Count == 0) glide.Stop();
        }

        // ---- pages ----
        private void SelectPage(int which, bool focus)
        {
            if (page == PlayerPage && which != PlayerPage) CommitName();
            if (page == HostPage && which != HostPage) CommitRoom();
            page = which;
            if (start == null && !waiting) LoadSettings();
            SuspendLayout();
            foreach (Piece p in all) p.Visible = (p.Page == -1 || p.Page == which) && p.Shown;
            ResumeLayout(false);
            status.Idle = which == Home ? "Enter plays.  Ctrl+Tab goes to the next page.  Esc closes."
                : which <= LocalPage ? "Ctrl+Tab goes to the next page.  Esc goes back." : "Ctrl+Tab goes to the next page.  Esc closes.";
            tabs[0].Chosen = which <= LocalPage;
            tabs[1].Chosen = which == PlayerPage;
            tabs[2].Chosen = which == KitPage;
            // Enter is Play on the Play page only (and, as everywhere, the button that has the focus).
            AcceptButton = which == Home && start == null && !waiting ? playButton : null;
            Invalidate(true);
            if (which == JoinPage && !commanded) AskRooms(false);
            if (!focus) return;
            if (which == Home) playButton.Focus();
            else if (which == HostPage) { foreach (Card c in modeCards) if (c.Chosen) c.Focus(); }
            else if (which == JoinPage) joinField.Box.Focus();
            else if (which == LocalPage) { foreach (Card c in countCards) if (c.Chosen) c.Focus(); }
            else if (which == PlayerPage) { if (nameField.Enabled) nameField.Box.Focus(); else swatches.Focus(); }
        }

        private void Show(Piece p, bool on)
        {
            p.Shown = on;
            bool v = on && (p.Page == -1 || p.Page == page);
            if (p.Visible != v) p.Visible = v;
        }

        // Ctrl+Tab and Ctrl+Shift+Tab: the next and the last page. Esc: back to Play from one of its pages, else the window closes.
        protected override bool ProcessCmdKey(ref Message msg, Keys keys)
        {
            int[] order = new int[] { Home, HostPage, JoinPage, LocalPage, PlayerPage, KitPage };
            if (keys == (Keys.Control | Keys.Tab)) { SelectPage(order[(Array.IndexOf(order, page) + 1) % order.Length], true); return true; }
            if (keys == (Keys.Control | Keys.Shift | Keys.Tab)) { SelectPage(order[(Array.IndexOf(order, page) + order.Length - 1) % order.Length], true); return true; }
            if (keys == Keys.Escape)
            {
                if (page >= HostPage && page <= LocalPage) { int from = page; SelectPage(Home, false); (from == HostPage ? hostCard : from == JoinPage ? joinCard : localCard).Focus(); }
                else Close();
                return true;
            }
            return base.ProcessCmdKey(ref msg, keys);
        }

        private static string Cap(string s)
        {
            return s.Length == 0 ? s : Char.ToUpperInvariant(s[0]) + s.Substring(1);
        }

        private static Color Rgb(int rgb) { return Color.FromArgb(255, Color.FromArgb(rgb)); }

        // The files' values into the pages (when the window opens, comes to the front or changes its page).
        private void LoadSettings()
        {
            loading = true;
            try
            {
                string busy = Settings.Busy();
                bool running = start != null || waiting;
                bool locked = running || busy != null;
                bool hasName = Settings.CoopIni() != null;
                string name = Settings.Name();
                if (!(nameField.Box.Focused && nameField.Box.Text != loadedName)) nameField.Box.Text = name;
                loadedName = name;
                nameField.Enabled = hasName && !locked;
                nameNote.Text = hasName ? "1 to 16 characters" : "Made at the game's first start.";

                // the tunic: by player number, the ten tunics, and a hand-written value of the file as it is
                loadedColor = Settings.Color(top);
                swatches.Items.Clear();
                Swatches.Item by = new Swatches.Item();
                by.A = Rgb(Settings.TunicRgb[5]); by.B = Rgb(Settings.TunicRgb[0]); by.Name = "By player number: the host blue, the others red"; by.Value = "";
                swatches.Items.Add(by);
                for (int i = 0; i < Settings.Tunics.Length; i++)
                {
                    Swatches.Item it = new Swatches.Item();
                    it.A = it.B = Rgb(Settings.TunicRgb[i]); it.Name = Cap(Settings.Tunics[i]); it.Value = Settings.Tunics[i];
                    swatches.Items.Add(it);
                }
                int at = loadedColor.Length == 0 ? 0 : Array.IndexOf(Settings.Tunics, loadedColor) + 1;
                Color dot = at > 0 ? Rgb(Settings.TunicRgb[at - 1]) : by.A, dot2 = at == 0 && loadedColor.Length == 0 ? by.B : Color.Empty;
                if (at == 0 && loadedColor.Length > 0)
                {
                    Swatches.Item own = new Swatches.Item();
                    int rgb = -1;
                    if (loadedColor.Length == 7 && loadedColor[0] == '#') { try { rgb = Convert.ToInt32(loadedColor.Substring(1), 16); } catch (Exception) { rgb = -1; } }
                    own.A = own.B = rgb >= 0 ? Rgb(rgb) : Look.Card; own.Unknown = rgb < 0; own.Name = "As in the file (" + loadedColor + ")"; own.Value = loadedColor;
                    swatches.Items.Add(own);
                    at = swatches.Items.Count - 1;
                    dot = own.A;
                }
                swatches.Index = at;
                swatches.Enabled = !locked;
                colourName.Text = swatches.Items[at].Name;
                swatches.AccessibleDescription = swatches.Items[at].Name;

                loadedVoice = Settings.Voice(top);
                voiceSeg.Items = new string[] { "Off", "Open mic", "Push to talk (hold " + Settings.VoiceKey(top) + ")" };
                voiceSeg.Index = loadedVoice == "open" ? 1 : loadedVoice == "ptt" ? 2 : 0;
                voiceSeg.Enabled = !locked;
                voiceSeg.AccessibleDescription = voiceSeg.Items[voiceSeg.Index];
                lockNote.Text = start != null ? "The game is starting: these are saved again once it has closed."
                    : busy != null ? busy
                    : hasName ? "" : "Your name is made at the game's first start: press Play once, then it can be changed here.";

                // the header's card: who plays
                string tunic = loadedColor.Length == 0 ? "default tunic" : loadedColor + " tunic";
                string voice = loadedVoice == "open" ? "open mic" : loadedVoice == "ptt" ? "push to talk" : "voice off";
                playerCard.Text = name.Length > 0 ? name : "Player";
                playerCard.Line2 = Cap(tunic) + ", " + voice;
                playerCard.Dot = dot;
                playerCard.Dot2 = dot2;
                playerCard.AccessibleName = "You: " + playerCard.Text + ". " + playerCard.Line2 + ". Change";
                playerCard.Invalidate();

                // Host a game
                string mode = Settings.HostMode(top);
                if (mode != "normal") trialChosen = false;      // (the file names another mode: the game allows one at a time)
                if (trialChosen) mode = "trial";
                bool trial = mode == "trial";
                foreach (Card c in modeCards) { c.Chosen = Settings.Modes[modeCards.IndexOf(c)][0] == mode; c.Enabled = !locked; }
                loadedWho = Settings.HostWho(top);
                // (Steam friends only: offered when the game's own page saved it, so its Steam link is there)
                steamSeen |= loadedWho == "steam";
                whoSeg.Items = steamSeen ? new string[] { "With the code", "Public list", "Steam friends" } : new string[] { "Friends with the code", "Anyone (public list)" };
                whoSeg.Index = loadedWho == "public" ? 1 : loadedWho == "steam" ? 2 : 0;
                whoSeg.Enabled = !locked;
                whoSeg.AccessibleDescription = whoSeg.Items[whoSeg.Index];
                playersStep.Value = Settings.HostPlayers(top);
                playersStep.Enabled = !locked;
                bool approve = Settings.HostApprove(top);
                approveSwitch.On = approve;
                if (!Motion) approveSwitch.Hot = approveSwitch.Want;
                approveSwitch.Enabled = !locked;
                approveNote.Text = approve ? "You let in each player who asks to join." : "Players join without asking.";
                string room = Settings.HostRoom(top);
                if (!(roomField.Box.Focused && roomField.Box.Text != loadedRoom)) roomField.Box.Text = room;
                loadedRoom = room;
                roomField.Enabled = !locked;
                bool pub = loadedWho == "public";
                relayText.Text = Settings.HostRelay(top) + "  (changed in the game: Settings, Relay)";
                arenaSeg.Index = Settings.TrialArena(top);
                arenaSeg.Enabled = !locked;
                arenaSeg.AccessibleDescription = arenaSeg.Items[arenaSeg.Index];
                kitChooser.Index = Settings.TrialKit(top);
                kitChooser.Enabled = !locked;
                kitChooser.AccessibleDescription = kitChooser.Items[kitChooser.Index];
                shrinesSwitch.On = Settings.TrialShrines(top);
                if (!Motion) shrinesSwitch.Hot = shrinesSwitch.Want;
                shrinesSwitch.Enabled = !locked;
                string who = pub ? "Public: anyone joins from the public list, no password." : loadedWho == "steam" ? "Only your Steam friends see and join it." : "Friends join with your code.";
                summary.Text = trial
                    ? Settings.Arenas[arenaSeg.Index][1] + ", " + Settings.Kits[kitChooser.Index][1] + (shrinesSwitch.On ? ", shrines." : ", no shrines.") + "\nWith friends: " + (pub ? "public" : loadedWho == "steam" ? "Steam friends" : "your code") + ", up to " + playersStep.Value + " players."
                    : Settings.Modes[ModeAt(mode)][1] + (mode == "normal" ? " game" : "") + ".\n" + who + "\nUp to " + playersStep.Value + " players" + (approve ? ", each let in by you." : ".");
                if (!waiting && code.Length == 0) hostNote.Text = "The game opens and hosts by itself. Your code shows here.";
                if (code.Length > 0 && !running && !GameNow()) code = "";      // (that game has ended: Host is there again)
                trialNote.Text = arenaSeg.Index == 2 ? "Hyrule Field opens once your story has reached it. With friends, you press Start run." : "With friends, the game hosts and opens its Trial page: you press Start run.";
                HostRows(trial, pub, code.Length > 0);
                soloButton.Enabled = !running;
                hostButton.Enabled = !running;
                joinButton.Enabled = !running;
                joinField.Enabled = !running;
                passField.Enabled = !running;
                pasteButton.Enabled = !running;
                refreshButton.Enabled = !running;
                gameList.Enabled = !running;

                // Play, Local co-op, Kit and help
                playButton.Enabled = !running;
                localButton.Enabled = !running;
                foreach (Card c in countCards) c.Enabled = !running;
                foreach (Card c in kitCards) c.Enabled = !running && !(c == reportCard && report != null);
                localSetup.Text = Settings.LocalSetup(top);
            }
            finally { loading = false; }
        }

        private void Commit(string problem, string done)
        {
            if (loading || start != null) return;
            status.Text = problem != null ? problem : done;
            LoadSettings();
        }

        private void CommitName()
        {
            if (loading || start != null || waiting || !nameField.Enabled) return;
            string typed = nameField.Box.Text.Trim(' ', '\t');
            if (typed == loadedName) return;
            string problem = Settings.SetName(typed);
            if (problem != null) { status.Text = problem; return; }     // (the box keeps what was typed)
            loadedName = typed;
            Commit(null, "Saved: your name is " + typed + ".");
        }

        private void CommitRoom()
        {
            if (loading || start != null || waiting || !roomField.Enabled || !roomField.Shown) return;
            string typed = roomField.Box.Text.Trim();
            if (typed == loadedRoom) return;
            string problem = Settings.SetHostRoom(top, typed);
            if (problem != null) { status.Text = problem; return; }
            loadedRoom = typed;
            Commit(null, "Saved: your public game's name is " + typed + ".");
        }

        private void CommitColor()
        {
            if (loading || start != null) return;
            int i = swatches.Index;
            if (i < 0 || i > Settings.Tunics.Length) return;       // ("As in the file": nothing to save)
            string c = i == 0 ? "" : Settings.Tunics[i - 1];
            if (c == loadedColor) return;
            Commit(Settings.SetColor(top, c), c.Length == 0 ? "Saved: your tunic goes by your player number (the host blue, the others red)." : "Saved: your tunic is " + c + ".");
        }

        private void CommitVoice()
        {
            if (loading || start != null) return;
            string m = voiceSeg.Index == 1 ? "open" : voiceSeg.Index == 2 ? "ptt" : "off";
            if (m == loadedVoice) return;
            Commit(Settings.SetVoice(top, m), m == "off" ? "Saved: voice chat is off." : m == "open" ? "Saved: voice chat is on, open mic." : "Saved: voice chat is on, push to talk.");
        }

        private void MakeDesktopShortcut()
        {
            try
            {
                string lnk = Kit.DesktopShortcut(top);
                status.Text = "\"" + Path.GetFileNameWithoutExtension(lnk) + "\" is on your desktop: it starts the game (Play).";
            }
            catch (Exception e)
            {
                status.Text = "Could not make the desktop shortcut: " + e.Message;
            }
        }

        private void Press(string what)
        {
            if (what == "report") { Report(); return; }
            string args = "";
            if (what == "play") args = extra;
            if (what == "local" && localCount > 0) args = " " + localCount;
            Begin(what, args);
        }

        // ---- Host and Join: the settings are saved already (the game's own lines); the request asks the game to do it ----
        // asked: "host", "host trial" (a host that opens the Trial page) or "trial" (the run alone, started by the game).
        private void PressHost(string asked)
        {
            if (start != null || waiting) return;
            CommitRoom();
            if (Settings.GameRunning()) { status.Text = Settings.HostGameRuns; return; }
            if (Settings.StartRunning()) { status.Text = "Another Squadala window is starting the game."; return; }
            if (asked != "trial" && roomField.Shown && roomField.Box.Text.Trim() != loadedRoom) { roomField.Box.Focus(); return; }     // (not saved: CommitRoom said why)
            if (asked != "trial" && Settings.HostWho(top) == "public" && !Settings.RoomOk(Settings.HostRoom(top))) { status.Text = "A public game needs a room name: 3 to 24 letters, digits, - or _."; return; }
            if (Kit.ZipProblem(top) == null)
            {
                // (Trial of Courage is not started with Race or Heroes vs Villains on: one game mode at a time, as the game says)
                string problem = asked != "host" && Settings.HostMode(top) != "normal" ? Settings.SetHostMode(top, "trial") : null;
                if (problem == null) problem = Request.Make(asked);
                if (problem != null) { status.Text = problem; return; }
                request = asked;
                taken = false;
                code = "";
                clipWas = Clip.Get();
                clipSerial = Clip.Serial();
                stamped = DateTime.UtcNow;
            }
            if (!Begin("play", extra)) { if (request != null) Request.Drop(); request = null; }
        }

        private void Paste()
        {
            string t = Clip.Get().Trim();
            int line = t.IndexOfAny(new char[] { '\r', '\n' });
            if (line >= 0) t = t.Substring(0, line).Trim();
            if (t.Length == 0) { status.Text = "The clipboard has no text. Copy what your friend sent, then press Paste."; return; }
            joinField.Box.Text = t.Length > 400 ? t.Substring(0, 400) : t;
            status.Text = "Pasted. Press Join.";
            joinButton.Focus();
        }

        // (--shot, --order: made-up games, read as the program's answer is)
        private void SampleRooms(string which)
        {
            string j = "{\"list\":1,\"relay\":\"r.example:27530\",\"protocol\":31,\"rooms\":[";
            if (which == "joinwild")
            {
                string[] names = new string[] { "\\u202eevil\\u0007 \\\"&Play\\\" <b>", "\\u05e9\\u05dc\\u05d5\\u05dd \\u05e2\\u05d5\\u05dc\\u05dd", "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW", "Z\\u0301\\u0302\\u0303\\u0304\\u0305\\u0306\\u0307\\u0308\\u0309a", "\\ud83c\\udf44\\ud83c \\u30ea\\u30f3\\u30af", "\\u200b\\u2066\\n" };
                for (int i = 0; i < 60; i++) j += Sample(i > 0, i == 2 ? "WWWWWWWWWWWWWWWWWWWWWWWW" : "room-" + i, names[i % names.Length], i == 2 ? 200 : i % 5, i == 2 ? 255 : 4, i % 7 != 5, i % 6 == 3 ? "newer" : "same", "custom", i == 2 ? "Randomizer WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW" : "");
            }
            else j += Sample(false, "squadala", "Squadala", 5, 16, true, "same", "automatic", "").Replace("\"official\":false", "\"official\":true") +
                Sample(true, "forest-gang", "Saria's forest", 2, 4, true, "same", "hard", "") + Sample(true, "lake-4821", "lake-4821", 1, 8, true, "same", "normal", "Randomizer KOKIRI (keysanity)") +
                Sample(true, "goron-city", "Goron City", 4, 4, true, "same", "easy", "") + Sample(true, "valley-77", "Valley", 1, 4, true, "older", "normal", "") + Sample(true, "friends-only", "friends-only", 2, 4, false, "same", "normal", "");
            Rooms.Answer a = Rooms.Read(j + "]}");
            gameList.Fill(a.List, a.State);
        }
        private static string Sample(bool more, string room, string host, int players, int max, bool open, string version, string level, string world)
        {
            return (more ? "," : "") + "{\"room\":\"" + room + "\",\"host\":\"" + host + "\",\"players\":" + players + ",\"max\":" + max + ",\"public\":" + (open ? "true" : "false") +
                ",\"official\":false,\"version\":\"" + version + "\",\"joinable\":" + (version == "same" && players < max ? "true" : "false") + ",\"difficulty\":\"" + level +
                "\",\"scaled\":false,\"world\":\"" + world + "\",\"join\":\"" + room + "@r.example:27530" + (open ? " squadala-public-game:" + room : "") + "\"}";
        }

        // ---- the public games of the Join page ----
        // Asked when the player opens the page (again after 10 s at the earliest) or presses Refresh; never by a picture, a
        // command line's join or while a start runs. The window never waits for it.
        private void AskRooms(bool pressed)
        {
            if (shot || asking || start != null || waiting || (!pressed && DateTime.UtcNow - askedAt < TimeSpan.FromSeconds(10))) return;
            asking = true;
            askedAt = DateTime.UtcNow;
            refreshButton.Text = "Looking...";
            if (gameList.Count == 0) gameList.Say(Rooms.Asking);
            int turn = Rooms.Turn;
            System.Threading.Thread t = new System.Threading.Thread(delegate()
            {
                Rooms.Answer a = Rooms.Ask(top, turn);
                try { BeginInvoke((MethodInvoker)delegate { ShowRooms(a); }); } catch (InvalidOperationException) { }     // (the window has closed)
            });
            t.IsBackground = true;
            t.Start();
        }

        private void ShowRooms(Rooms.Answer a)
        {
            asking = false;
            refreshButton.Text = "&Refresh";
            // (a start ended the ask: what was listed stays, and the page asks anew when it is opened again)
            if (start != null || waiting) { askedAt = DateTime.MinValue; if (gameList.Count == 0) gameList.Say(Rooms.Idle); return; }
            bool off = a.State == Rooms.Off, had = refreshButton.Focused || gameList.Focused;
            gameList.Fill(a.List, a.State);
            Show(refreshButton, !off);
            if (had && page == JoinPage && a.List.Count == 0) { if (off) joinField.Box.Focus(); else refreshButton.Focus(); }
        }

        // Join on a row: a public game at once (its line has all the game needs); one with a password goes into the boxes.
        private void PressRoom(Rooms.Room r)
        {
            if (r.Not.Length > 0) { status.Text = r.Why; return; }
            if (!r.Password) { JoinWith(r.Join); return; }
            joinField.Box.Text = r.Join;
            passField.Box.Text = "";
            passField.Box.Focus();
            status.Text = "This game asks its host's password. Type it, then press Join.";
        }

        private void PressJoin()
        {
            string line = joinField.Box.Text.Trim();
            string pass = passField.Box.Text.Trim();
            if (line.Length == 0) { status.Text = "Type or paste your friend's code, room name or address first."; joinField.Box.Focus(); return; }
            if (pass.IndexOfAny(new char[] { ' ', '\t' }) >= 0) { status.Text = "A password has no spaces."; passField.Box.Focus(); return; }
            JoinWith(pass.Length > 0 ? line + " " + pass : line);
        }

        // The join's line goes to the clipboard: the game reads it there, exactly as its own "Paste code and join".
        private void JoinWith(string line)
        {
            if (start != null || waiting) return;
            line = line.Trim();
            foreach (char c in line) { if (c < 0x20 || c == 0x7F) { line = ""; break; } }
            if (line.Length == 0 || line.Length > 600) { status.Text = "There is no code, room name or address to join with (one line of text)."; return; }
            if (Settings.GameRunning()) { status.Text = Settings.HostGameRuns; return; }
            if (Settings.StartRunning()) { status.Text = "Another Squadala window is starting the game."; return; }
            if (Kit.ZipProblem(top) == null)
            {
                if (Clip.Get() != line && !Clip.Set(line)) { status.Text = "The clipboard is in use by another program, so the game could not be given the code. Try Join again."; return; }
                string problem = Request.Make("join");
                if (problem != null) { status.Text = problem; return; }
                request = "join";
                taken = false;
                joinLine = line;
                stamped = DateTime.UtcNow;
            }
            if (!Begin("play", extra)) { if (request != null) Request.Drop(); request = null; }
        }

        // A game runs now (OOT_COOP_LAUNCHER_GAME_AFTER=0|1, tests: what counts once this window's start has ended).
        private static bool GameNow()
        {
            string forced = Environment.GetEnvironmentVariable("OOT_COOP_LAUNCHER_GAME_AFTER");
            if (forced == "1") return true;
            if (forced == "0") return false;
            return Settings.GameRunning();
        }

        // "made" anew while the start runs; a join whose clipboard line is gone is dropped (the game would join what is there now).
        private void Restamp()
        {
            stamped = DateTime.UtcNow;
            if (request == "join" && Clip.Lost(joinLine))
            {
                Request.Drop();
                request = null;
                runNote.Text = "The clipboard changed, so nothing is joined by itself. In the game: Multiplayer tab (F1), Join a game.";
                return;
            }
            if (!Request.Stamp(request)) taken = true;
        }

        // The start has ended. With nothing asked the window closes, as always. A request: no game runs -> it failed or was
        // cancelled, the request goes; a join -> the game does it, the window closes; a host -> the window waits for the code.
        private void StartEnded()
        {
            start = null;
            if (starting != null) { try { starting.Dispose(); } catch (Exception) { } starting = null; }
            string asked = request;
            if (asked == null) { timer.Stop(); Close(); return; }
            if (!taken && !Request.There()) taken = true;
            bool game = GameNow();
            if (!game || asked == "join" || asked == "trial")
            {
                if (!taken && (!game || (asked == "join" && Clip.Lost(joinLine)))) Request.Drop();
                request = null;
                timer.Stop();
                Close();
                return;
            }
            waiting = true;
            endedAt = DateTime.UtcNow;
            takenAt = endedAt;
            Show(showButton, false);
            Show(runNote, false);
            status.Text = "The game is opening. It hosts by itself at its title screen.";
            hostNote.Text = "Waiting for the game to host: your code shows here.";
            SelectPage(HostPage, false);
        }

        // Every 500 ms after a host's start: the game takes the request, hosts, and puts its code on the clipboard.
        private void WaitForGame()
        {
            DateTime now = DateTime.UtcNow;
            if (!GameNow()) { if (!taken) Request.Drop(); timer.Stop(); waiting = false; Close(); return; }
            long serial = Clip.Serial();
            if (!taken)
            {
                if (!Request.There()) { taken = true; takenAt = now; status.Text = "The game is hosting. Its code comes in a moment."; }
                else if (now - endedAt > TimeSpan.FromMinutes(10)) { Request.Drop(); EndWait("The game did not take the request. Host from its menu: F1, Multiplayer tab, Host a game."); return; }
                else if (now - stamped >= StampEvery) { stamped = now; if (!Request.Stamp(request)) { taken = true; takenAt = now; } }
                if (serial != clipSerial) { clipSerial = serial; clipWas = Clip.Get(); }
                return;
            }
            if (serial != clipSerial)
            {
                clipSerial = serial;
                string t = Clip.Get().Trim();
                if (t.Length > 0 && t.Length <= 300 && t != clipWas.Trim() && t.IndexOfAny(new char[] { '\r', '\n' }) < 0) { ShowCode(t); return; }
            }
            if (now - takenAt > TimeSpan.FromMinutes(3)) EndWait("The game hosts. Its code is on its Host page: F1, Multiplayer tab.");
        }

        private void EndWait(string say)
        {
            waiting = false;
            request = null;
            timer.Stop();
            Show(meter, false);
            if (unseen) Program.Say(say);       // (tests: the line the player reads; never the code)
            LoadSettings();
            status.Text = say;
            hostNote.Text = say;
        }

        private void ShowCode(string text)
        {
            code = text;
            codeText.Text = text;
            EndWait("Your game is hosting. The code is on the clipboard: paste it to your friends.");
            copyButton.Focus();
        }

        // The report form, one at a time. Its console is hidden, so a form that cannot open (a policy, an antivirus) is said here.
        private void Report()
        {
            string zip = Kit.ZipProblem(top);
            if (zip != null) { MessageBox.Show(this, zip, "Squadala", MessageBoxButtons.OK, MessageBoxIcon.Warning); return; }
            const string instead = " Use \"Make a full log zip\" and /bugreport on Discord instead.";
            try
            {
                report = Kit.Run(top, Kit.Command(top, "report", ""), true);
                if (report == null) { status.Text = "The report window did not open." + instead; return; }
                report.SynchronizingObject = this;
                report.Exited += delegate
                {
                    int exit = 0;
                    try { exit = report.ExitCode; } catch (Exception) { }
                    report.Dispose();
                    report = null;
                    if (start != null) return;      // (a start runs: its own line stays, its buttons stay off)
                    reportCard.Enabled = true;
                    status.Text = exit == 0 ? "" : "The report window did not open." + instead;
                };
                reportCard.Enabled = false;
                status.Text = "The report window opens. Nothing is sent before you press Send in it.";
                report.EnableRaisingEvents = true;
            }
            catch (Exception e)
            {
                status.Text = "The report window did not open: " + e.Message + instead;
            }
        }

        // A start runs: every button off, the start's last line in the status line, and what ends it said under it, beside
        // "Show the start window".
        private void ShowRunning(string what)
        {
            AcceptButton = null;
            Show(showButton, true);
            runNote.Text = what == "update" ? "This window closes by itself when the update is done."
                : request == "trial" ? "When the game opens it starts the Trial of Courage run by itself, and this window closes."
                : request == "host" || request == "host trial" ? "When the game opens it hosts by itself, and your code shows here."
                : request == "join" ? "When the game opens it joins by itself, and this window closes."
                : "This window closes by itself when the game opens.";
            Show(runNote, true);
            Show(meter, true);
            if (Motion) glide.Start();
            status.Text = "Starting...";
            LoadSettings();
        }

        private bool Begin(string what, string args)
        {
            string zip = Kit.ZipProblem(top);
            if (zip != null) { MessageBox.Show(this, zip, "Squadala", MessageBoxButtons.OK, MessageBoxIcon.Warning); return false; }
            if (page == PlayerPage) CommitName();
            if (Kit.Watched(what)) Rooms.Stop();
            bool watched = Kit.Watched(what);
            Process p;
            try
            {
                p = Kit.Run(top, Kit.Command(top, what, args), watched);
            }
            catch (Exception e)
            {
                status.Text = "Could not start it: " + e.Message + " Double-click \"Start Squadala.bat\" in this folder instead.";
                return false;
            }
            if (!watched) { status.Text = what == "tools" ? "" : "Started (its window opens)."; return true; }
            start = p;
            try { starting = new System.Threading.Mutex(false, Settings.StartName); } catch (Exception) { }
            ShowRunning(what);
            stillSince = DateTime.UtcNow;
            timer.Start();
            return true;
        }

        private bool HasEnded()
        {
            try { return start == null || start.HasExited; } catch (Exception) { return true; }
        }

        private void ShowStart()
        {
            if (console == IntPtr.Zero && !HasEnded()) { ConsoleView v = ConsoleView.Read(start.Id); if (v != null) console = v.Window; }
            ConsoleView.Show(console);
            shown = true;
        }

        // Every 500 ms while a start runs: its last line here; it ended -> this window closes (the game has started, or the
        // player ended it); it sits still while hidden (a question of a script that does not show it) -> shown.
        private void Watch()
        {
            if (start == null) { if (waiting) WaitForGame(); else timer.Stop(); return; }
            if (HasEnded()) { StartEnded(); return; }
            if (request != null && !taken && DateTime.UtcNow - stamped >= StampEvery) Restamp();
            ConsoleView v = ConsoleView.Read(start.Id);
            if (v == null) return;
            if (v.Window != IntPtr.Zero) console = v.Window;
            if (v.LastLine.Length > 0) status.Text = v.LastLine;
            if (console != IntPtr.Zero && ConsoleView.IsWindowVisible(console)) { shown = true; return; }
            if (shown) return;
            TimeSpan cpu = ConsoleView.Cpu(v.Processes);
            DateTime now = DateTime.UtcNow;
            if (v.Text != lastText || (cpu - cpuSince).TotalMilliseconds > 250) { lastText = v.Text; cpuSince = cpu; stillSince = now; return; }
            if (now - stillSince >= StillLimit) ShowStart();
        }

        // (--order: each page's things in the order the Tab key reaches them)
        public List<string> TabOrder()
        {
            List<string> lines = new List<string>();
            string[] names = new string[] { "play", "host", "join", "local", "player", "kit" };
            SampleRooms("join");
            for (int p = 0; p < Pages; p++)
            {
                SelectPage(p, false);
                StringBuilder sb = new StringBuilder(names[p] + ":");
                Control c = null;
                for (int i = 0; i < 2000; i++)
                {
                    c = GetNextControl(c, true);
                    if (c == null) break;
                    Piece piece = (c as Piece) ?? (c.Parent as Piece);
                    if (piece == null || !c.TabStop || !c.Enabled || !piece.Enabled || !piece.Shown || (piece.Page != -1 && piece.Page != p)) continue;
                    sb.Append(" [" + (String.IsNullOrEmpty(c.AccessibleName) ? Strip(c.Text) : c.AccessibleName) + "]");
                }
                lines.Add(sb.ToString());
            }
            return lines;
        }

        // ---- --shot: a page drawn into a PNG (the client area), and every text that does not fit its box ----
        public List<string> Shoot(string which, string png)
        {
            switch (which)
            {
                case "host": case "hostpublic": case "hostcode": case "hoststarting": case "hosthv": SelectPage(HostPage, false); break;
                case "hosttrial": trialChosen = true; SelectPage(HostPage, false); break;
                case "join": case "joinasking": case "joinnone": case "joinsilent": case "joinold": case "joinwild": case "joinstarting": SelectPage(JoinPage, false); break;
                case "local": SelectPage(LocalPage, false); break;
                case "player": SelectPage(PlayerPage, false); break;
                case "kit": SelectPage(KitPage, false); break;
                default: SelectPage(Home, false); break;
            }
            if (which == "join" || which == "joinwild" || which == "joinstarting") SampleRooms(which);
            if (which == "joinwild") gameList.ShowRing = true;
            if (which == "joinasking") { gameList.Say(Rooms.Asking); refreshButton.Text = "Looking..."; }
            if (which == "joinnone") gameList.Say(Rooms.None);
            if (which == "joinsilent") gameList.Say(Rooms.Silent);
            if (which == "joinold") { gameList.Say(Rooms.Off); Show(refreshButton, false); }
            if (which == "starting" || which == "hoststarting" || which == "joinstarting")
            {
                if (which == "hoststarting") request = "host";
                if (which == "joinstarting") request = "join";
                start = Process.GetCurrentProcess();        // (drawn only: nothing is started or watched)
                ShowRunning("play");
                status.Text = "Checking for a newer co-op release...";
                meter.At = 0.45F;
                start = null;
                request = null;
            }
            if (which == "hostpublic")
            {
                whoSeg.Index = 1;
                HostRows(false, true, false);
                roomField.Box.Text = "forest-4821";
                approveSwitch.On = true; approveSwitch.Hot = 1F;
                approveNote.Text = "You let in each player who asks to join.";
                summary.Text = "Race.\nPublic: anyone joins from the public list as forest-4821, no password.\nUp to 8 players, each let in by you.";
                playersStep.Value = 8;
                foreach (Card c in modeCards) c.Chosen = modeCards.IndexOf(c) == 1;
            }
            if (which == "hosthv")
            {
                summary.Text = "Heroes vs Villains.\nFriends join with your code.\nUp to 4 players.";
                foreach (Card c in modeCards) c.Chosen = modeCards.IndexOf(c) == 2;
            }
            if (which == "hostcode")
            {
                code = "KOKIRI-4821 sample-password";
                codeText.Text = code;
                HostRows(false, false, true);
                status.Text = "Your game is hosting. The code is on the clipboard: paste it to your friends.";
            }
            if (which == "focus") { playButton.ShowRing = true; tabs[1].ShowRing = true; hostCard.ShowRing = true; playerCard.ShowRing = true; }
            if (which == "hover") { playButton.Hot = 1F; joinCard.Hot = 1F; tabs[2].Hot = 1F; }
            if (which == "join") { joinField.Box.Text = "KOKIRI-4821"; }
            // (Windows Forms has cut a window bigger than the screen; this sets its whole size: no move, no order, no focus)
            if (ClientSize.Width != S(WideAt100) || ClientSize.Height != S(HighAt100))
                SetWindowPos(Handle, IntPtr.Zero, 0, 0, Width + S(WideAt100) - ClientSize.Width, Height + S(HighAt100) - ClientSize.Height, 0x16);
            Application.DoEvents();
            List<string> cut = new List<string>();
            foreach (Piece p in all) { if (p.Visible) p.Cut(cut); }
            using (Bitmap whole = new Bitmap(Width, Height))
            {
                DrawToBitmap(whole, new Rectangle(0, 0, Width, Height));
                Rectangle client = RectangleToScreen(ClientRectangle);
                client.Offset(-Left, -Top);
                using (Bitmap inner = whole.Clone(client, whole.PixelFormat)) { inner.Save(png, System.Drawing.Imaging.ImageFormat.Png); }
            }
            return cut;
        }
    }

    internal static class Program
    {
        private static void Out(string line)
        {
            Console.Out.WriteLine(line);
            Console.Out.Flush();
        }

        public static void Say(string line) { Out(line); }

        [STAThread]
        private static int Main(string[] argv)
        {
            List<string> args = new List<string>(argv);
            string top = Kit.Top();
            string first = args.Count > 0 ? args[0].ToLowerInvariant() : "";
            string zip = Kit.ZipProblem(top);
            if (first == "--print")
            {
                string button = args.Count > 1 ? args[1].ToLowerInvariant() : "";
                if (zip != null) { Out(zip); return 1; }
                string[] cmd = Kit.Command(top, button, Kit.Join(args, 2));
                if (cmd == null) { Out("unknown button: " + button); return 2; }
                Out(cmd[0] + " " + cmd[1]);
                return 0;
            }
            // Tests and pictures (nothing is started, no launcher-ok.txt): the Player page's values read and saved, a page drawn.
            if (first == "--get" || first == "--set" || first == "--shot" || first == "--order" || first == "--rooms")
            {
                if (zip != null) { Out(zip); return 1; }
                try { Console.OutputEncoding = new UTF8Encoding(false); } catch (Exception) { }
                if (first == "--get")
                {
                    string coop = Settings.CoopIni();
                    Out("name=" + Settings.Name());
                    Out("color=" + Settings.Color(top));
                    Out("voice=" + Settings.Voice(top));
                    Out("voice_key=" + Settings.VoiceKey(top));
                    Out("options=" + Settings.OptionsFile(top));
                    Out("coop=" + (coop == null ? "" : coop));
                    Out("game=" + (Settings.GameRunning() ? "1" : "0"));
                    Out("local=" + Settings.LocalSetup(top));
                    string ask = Request.File();
                    Out("mode=" + Settings.HostMode(top));
                    Out("who=" + Settings.HostWho(top));
                    Out("players=" + Settings.HostPlayers(top));
                    Out("room=" + Settings.HostRoom(top));
                    Out("approve=" + (Settings.HostApprove(top) ? "on" : "off"));
                    Out("relay=" + Settings.HostRelay(top));
                    Out("arena=" + Settings.Arenas[Settings.TrialArena(top)][0]);
                    Out("kit=" + Settings.Kits[Settings.TrialKit(top)][0]);
                    Out("shrines=" + (Settings.TrialShrines(top) ? "on" : "off"));
                    Out("request=" + (ask == null ? "" : ask));
                    return 0;
                }
                if (first == "--rooms")     // (what the Join page would list, asked the same way)
                {
                    Rooms.Answer a = Rooms.Ask(top, Rooms.Turn);
                    Out("relay=" + Settings.Relay(top));
                    Out("state=" + a.State);
                    foreach (Rooms.Room r in a.List) Out("room=" + String.Join("|", new string[] { r.Name, r.Title, r.Players, r.Facts, r.Not, r.Password ? "password" : "open", r.Join }));
                    return 0;
                }
                if (first == "--order")
                {
                    Application.EnableVisualStyles();
                    Application.SetCompatibleTextRenderingDefault(false);
                    try
                    {
                        using (LauncherForm o = new LauncherForm(top, "", null, null, true))
                        {
                            IntPtr made = o.Handle;
                            foreach (string line in o.TabOrder()) Out(line);
                        }
                    }
                    catch (System.ComponentModel.Win32Exception e) { Out("no desktop: Windows makes no window here: " + e.Message); return 4; }
                    return 0;
                }
                string what = args.Count > 1 ? args[1].ToLowerInvariant() : "";
                string value = args.Count > 2 ? args[2] : "";
                if (first == "--set")
                {
                    string problem;
                    if (what == "name") problem = Settings.SetName(value);
                    else if (what == "color") problem = Settings.SetColor(top, value);
                    else if (what == "voice") problem = Settings.SetVoice(top, value);
                    else if (what == "mode") problem = Settings.SetHostMode(top, value);
                    else if (what == "who") problem = Settings.SetHostWho(top, value);
                    else if (what == "players") problem = Settings.SetHostPlayers(top, value);
                    else if (what == "room") problem = Settings.SetHostRoom(top, value);
                    else if (what == "approve") problem = Settings.SetHostApprove(top, value);
                    else if (what == "arena") problem = Settings.SetTrialArena(top, value);
                    else if (what == "kit") problem = Settings.SetTrialKit(top, value);
                    else if (what == "shrines") problem = Settings.SetTrialShrines(top, value);
                    else { Out("unknown setting: " + what); return 2; }
                    Out(problem == null ? "saved" : problem);
                    return problem == null ? 0 : 1;
                }
                if (value.Length == 0 || Array.IndexOf(new string[] { "play", "host", "hostpublic", "hosthv", "hosttrial", "hostcode", "hoststarting", "join", "joinasking", "joinnone", "joinsilent", "joinold", "joinwild", "joinstarting", "local", "player", "kit", "starting", "focus", "hover" }, what) < 0) { Out("usage: --shot <play|host|hostpublic|hosthv|hosttrial|hostcode|hoststarting|join|joinasking|joinnone|joinsilent|joinold|joinwild|joinstarting|local|player|kit|starting|focus|hover> <file.png>"); return 2; }
                Application.EnableVisualStyles();
                Application.SetCompatibleTextRenderingDefault(false);
                Application.SetUnhandledExceptionMode(UnhandledExceptionMode.ThrowException);   // (never a message box a test waits for)
                List<string> cut = null;
                string failed = null;
                LauncherForm f;
                try
                {
                    f = new LauncherForm(top, "", null, null, true);
                    IntPtr made = f.Handle;
                }
                catch (System.ComponentModel.Win32Exception e) { Out("no desktop: Windows makes no window here: " + e.Message); return 4; }
                f.Shown += delegate
                {
                    try { cut = f.Shoot(what, Path.GetFullPath(value)); } catch (Exception e) { failed = e.Message; }
                    f.Close();
                };
                Application.Run(f);
                if (failed != null || cut == null) { Out("failed: " + failed); return 1; }
                foreach (string c in cut) Out("cut: " + c);
                Out("drawn: " + what + " " + f.ClientSize.Width + "x" + f.ClientSize.Height);
                return cut.Count == 0 ? 0 : 3;
            }
            if (zip != null) { MessageBox.Show(zip, "Squadala", MessageBoxButtons.OK, MessageBoxIcon.Warning); return 1; }
            Kit.MarkStarted(top);
            if (first == "--desktop-shortcut")
            {
                try { Out(Kit.DesktopShortcut(top)); return 0; }
                catch (Exception e) { Out("failed: " + e.Message); return 1; }
            }
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            // --play / --local: as the button at once (the window shows the start and closes when it ends).
            // --host / --join: as the Host page's Host with the saved rows, and as Join with what is on the clipboard (a code
            // or a password is never an argument).
            if (first == "--host" || first == "--join" || first == "--trial" || first == "--host-trial")
            {
                LauncherForm asked = new LauncherForm(top, Kit.Join(args, 1), first.Substring(2), "", false);
                Application.Run(asked);
                return asked.Refused == null ? 0 : 1;
            }
            if (first == "--play" || first == "--local")
            {
                Application.Run(new LauncherForm(top, "", first.Substring(2), Kit.Join(args, 1), false));
                return 0;
            }
            Application.Run(new LauncherForm(top, Kit.Join(args, 0), null, null, false));
            return 0;
        }
    }
}
