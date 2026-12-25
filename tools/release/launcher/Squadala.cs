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
//   Squadala.exe --get                  prints what the Player page shows: name, color, voice, voice_key, options (the file),
//                                       coop (the file), game (1: a game runs), local (the last local co-op setup); tests only
//   Squadala.exe --set <name|color|voice> <value>
//                                       saves one Player page value exactly as the page does; prints "saved" or why not; tests only
//   Squadala.exe --shot <play|player|kit|starting|focus> <file.png>
//                                       draws that page into a PNG without showing or focusing the window and prints "cut: ..." for
//                                       every text that does not fit (exit 3; 4: Windows makes no window here, a session with no desktop); tests and pictures only. OOT_COOP_LAUNCHER_SCALE=100|150|200
//                                       draws it at that scale; OOT_COOP_LAUNCHER_GAME=0|1 counts a game as not running / running;
//                                       OOT_COOP_LAUNCHER_PLAIN=1 draws the high contrast layout (system colours).
//   OOT_COOP_LAUNCHER_UNSEEN=1 (tests): the window opens off screen and never takes the focus; everything else as always.
//
// The window (design-launcher-session-ui, phase 1): three pages. Play (Play, Local co-op with the number of players), Player (name,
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
            try
            {
                System.Threading.Mutex m;
                if (!System.Threading.Mutex.TryOpenExisting(StartName, out m)) return false;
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
    }

    // The window's colours: the art's own (the window is the art's background, so the picture has no frame). Windows high
    // contrast: none of them, the system's colours and standard buttons.
    internal static class Look
    {
        public static readonly Color Sand = Color.FromArgb(0xE4, 0xC2, 0x95);
        public static readonly Color Brown = Color.FromArgb(0x6E, 0x34, 0x1E);
        public static readonly Color BrownOver = Color.FromArgb(0x86, 0x45, 0x2B);
        public static readonly Color Ink = Color.FromArgb(0x4A, 0x24, 0x14);
        public static readonly Color Cream = Color.FromArgb(0xFB, 0xF1, 0xDE);
        public static readonly Color CreamOver = Color.FromArgb(0xFF, 0xFB, 0xF2);
        public static readonly Color Faded = Color.FromArgb(0xD3, 0xB0, 0x86);
        // (OOT_COOP_LAUNCHER_PLAIN=1: pictures of the high contrast layout without switching Windows to it)
        private static readonly bool asked = Environment.GetEnvironmentVariable("OOT_COOP_LAUNCHER_PLAIN") == "1";
        public static bool Plain { get { return asked || SystemInformation.HighContrast; } }
    }

    // A button in the window's colours with a focus ring that always shows. Kind: 0 a button, 1 Play, 2 a page's tab.
    internal sealed class KitButton : Button
    {
        private readonly int kind;
        private bool chosen;
        public float Ring = 1F;
        public bool ShowRing;       // (--shot focus: the ring drawn without the focus)

        public KitButton(int kind)
        {
            this.kind = kind;
            Restyle();
        }

        public bool Chosen
        {
            get { return chosen; }
            set { chosen = value; Restyle(); }
        }

        private bool Dark { get { return Enabled && (kind == 1 || (kind == 2 && chosen)); } }

        private void Restyle()
        {
            if (Look.Plain) return;
            FlatStyle = FlatStyle.Flat;
            UseVisualStyleBackColor = false;
            FlatAppearance.BorderColor = Look.Brown;
            FlatAppearance.BorderSize = kind == 2 ? 0 : 1;
            if (Dark)
            {
                BackColor = Look.Brown; ForeColor = Look.Cream;
                FlatAppearance.MouseOverBackColor = Look.BrownOver; FlatAppearance.MouseDownBackColor = Look.Ink;
            }
            else if (kind == 2 || !Enabled)
            {
                BackColor = kind == 2 ? Look.Sand : Look.Faded; ForeColor = Look.Ink;
                FlatAppearance.MouseOverBackColor = Look.Cream; FlatAppearance.MouseDownBackColor = Look.CreamOver;
            }
            else
            {
                BackColor = Look.Cream; ForeColor = Look.Ink;
                FlatAppearance.MouseOverBackColor = Look.CreamOver; FlatAppearance.MouseDownBackColor = Color.White;
            }
            Invalidate();
        }

        protected override bool ShowFocusCues { get { return Look.Plain ? base.ShowFocusCues : false; } }
        protected override void OnEnabledChanged(EventArgs e) { base.OnEnabledChanged(e); Restyle(); }
        protected override void OnGotFocus(EventArgs e) { base.OnGotFocus(e); Invalidate(); }
        protected override void OnLostFocus(EventArgs e) { base.OnLostFocus(e); Invalidate(); }

        protected override void OnPaint(PaintEventArgs e)
        {
            base.OnPaint(e);
            if (Look.Plain || !(Focused || ShowRing)) return;
            int w = Math.Max(2, (int)Math.Round(2 * Ring));
            int inset = Math.Max(3, (int)Math.Round(3 * Ring));
            using (Pen p = new Pen(Dark ? Look.Cream : Look.Brown, w))
            {
                p.Alignment = System.Drawing.Drawing2D.PenAlignment.Inset;
                e.Graphics.DrawRectangle(p, inset, inset, Width - 2 * inset - 1, Height - 2 * inset - 1);
            }
        }
    }

    internal sealed class LauncherForm : Form
    {
        private readonly string top;
        private readonly string extra;
        private readonly bool shot;
        private readonly bool unseen;           // (--shot, or OOT_COOP_LAUNCHER_UNSEEN=1 in tests: off screen, never the focus)
        private readonly float scale = 1F;      // what 96 units are drawn as (1.5 at 150%)
        private readonly float fontMul = 1F;    // (OOT_COOP_LAUNCHER_SCALE: the fonts at that scale on this screen)
        private readonly Label status;
        private readonly Label runNote;
        private readonly KitButton showButton;
        private readonly KitButton playButton;
        private readonly KitButton reportButton;
        private Process report;
        private readonly List<Button> buttons = new List<Button>();
        private readonly List<KitButton> tabs = new List<KitButton>();
        private readonly List<Panel> pages = new List<Panel>();
        private int page;
        private readonly Label playingAs;
        private readonly ComboBox localPlayers;
        private readonly Label localSetup;
        private readonly TextBox nameBox;
        private readonly Label nameNote;
        private readonly ComboBox colorBox;
        private readonly Panel swatch;
        private readonly ComboBox voiceBox;
        private readonly Label lockNote;
        private string loadedName = "";
        private string loadedColor = "";
        private string loadedVoice = "off";
        private bool loading;
        private readonly Timer timer = new Timer();
        private Process start;
        private System.Threading.Mutex starting;    // (Settings.StartRunning: another Squadala window saves nothing meanwhile)
        private IntPtr console = IntPtr.Zero;
        private string lastText = "";
        private DateTime stillSince = DateTime.UtcNow;
        private TimeSpan cpuSince = TimeSpan.Zero;
        private bool shown;

        // The start sits still this long (no new text in its window, no CPU) before this window shows it.
        private static readonly TimeSpan StillLimit = TimeSpan.FromSeconds(8);

        // (--shot: the window is drawn into a picture and never takes the focus)
        protected override bool ShowWithoutActivation { get { return unseen; } }

        public LauncherForm(string top, string extra, string runNow, string runArgs, bool shot)
        {
            this.top = top;
            this.extra = extra;
            this.shot = shot;
            unseen = shot || Environment.GetEnvironmentVariable("OOT_COOP_LAUNCHER_UNSEEN") == "1";
            float real = 1F;
            try { using (Graphics g = Graphics.FromHwnd(IntPtr.Zero)) { real = g.DpiX / 96F; } } catch (Exception) { }
            scale = real;
            // A small screen at a big scale (1366x768 at 150%, 1920x1080 at 200%): as big as fits above the taskbar, so the status
            // line and "Show the start window" are never off the screen.
            try
            {
                Size room = Screen.PrimaryScreen.WorkingArea.Size;
                float fits = Math.Min((room.Width - 16 * real) / 720F, (room.Height - SystemInformation.CaptionHeight - 16 * real) / 484F);
                if (fits < scale) scale = Math.Max(0.75F, (float)Math.Floor(fits * 4) / 4);     // (whole quarters: the scales the tests draw)
            }
            catch (Exception) { }
            int asked;
            if (Int32.TryParse(Environment.GetEnvironmentVariable("OOT_COOP_LAUNCHER_SCALE"), out asked) && asked >= 100 && asked <= 300) scale = asked / 100F;
            fontMul = scale / real;

            // Every place and size below is written for 100% and scaled here (S), not by Windows Forms: its own scaling
            // made the wrapped texts twice as wide as their boxes at 150%.
            SuspendLayout();
            AutoScaleMode = AutoScaleMode.None;
            string ver = Kit.Version(top);
            Text = "Squadala!" + (ver.Length > 0 ? " " + ver : "");
            FormBorderStyle = FormBorderStyle.FixedSingle;
            MaximizeBox = false;
            MinimizeBox = true;
            StartPosition = FormStartPosition.CenterScreen;
            Font = F(9.75F, FontStyle.Regular);
            if (!Look.Plain) { BackColor = Look.Sand; ForeColor = Look.Ink; }
            ClientSize = new Size(S(720), S(484));
            try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch (Exception) { }

            // ---- the left side: the art, the title, the pages' tabs ----
            PictureBox art = new PictureBox();
            art.SizeMode = PictureBoxSizeMode.Zoom;
            art.SetBounds(S(14), S(14), S(212), S(187));
            art.AccessibleName = "Squadala art: four fairies around a leaf creature";
            art.AccessibleRole = AccessibleRole.Graphic;
            Stream png = Assembly.GetExecutingAssembly().GetManifestResourceStream("squadala-art.png");
            if (png != null) art.Image = Image.FromStream(png);
            Controls.Add(art);
            Label title = Say(this, "Squadala!", 14, 204, 0, 0, F(20F, FontStyle.Bold));
            title.UseMnemonic = false;
            if (!Look.Plain) title.ForeColor = Look.Brown;
            Say(this, ver.Length > 0 ? ver : "test build", 19, 244, 0, 0, null);
            string[] names = new string[] { "&1   Play", "&2   Player", "&3   Kit and help" };
            for (int i = 0; i < names.Length; i++)
            {
                KitButton t = new KitButton(2);
                t.Ring = scale;
                t.Text = names[i];
                t.TextAlign = ContentAlignment.MiddleLeft;
                t.Padding = new Padding(S(8), 0, 0, 0);
                t.SetBounds(S(12), S(282 + 40 * i), S(216), S(36));
                t.AccessibleRole = AccessibleRole.PageTab;
                int which = i;
                t.Click += delegate { SelectPage(which); };
                Controls.Add(t);
                tabs.Add(t);
            }

            // ---- page 1: Play ----
            Panel p = AddPage("Play");
            playButton = Do(p, "&Play", 0, 40, 456, 56, 1, "play");
            playButton.Font = F(14F, FontStyle.Bold);
            Say(p, "Solo or online. Host a game and Join a game are in the game's menu: the Multiplayer tab (F1).", 0, 104, 456, 38, null);
            playingAs = Say(p, "", 0, 150, 356, 40, null);
            KitButton change = Make(p, "&Change", 366, 152, 90, 32, 0);
            change.AccessibleName = "Change your name, tunic colour and voice chat";
            change.Click += delegate { SelectPage(1); };
            buttons.Add(change);
            Say(p, "Local co-op on this PC", 0, 206, 0, 0, F(12F, FontStyle.Bold));
            Say(p, "&Number of players:", 0, 244, 0, 0, null);
            localPlayers = Pick(p, 136, 240, 176, "Number of players");
            localPlayers.Items.AddRange(new object[] { "Ask in the setup window", "2 players", "3 players", "4 players" });
            localPlayers.SelectedIndex = 0;
            Do(p, "Start &local co-op", 322, 238, 134, 32, 0, "local");
            localSetup = Say(p, "", 0, 280, 456, 76, null);

            // ---- page 2: Player ----
            p = AddPage("Player");
            Say(p, "The same settings as the game's own (Settings, then You). A change here shows in the game at its next start, and a change in the game shows here.", 0, 38, 456, 56, null);
            Say(p, "&Name:", 0, 108, 0, 0, null);
            nameBox = new TextBox();
            nameBox.MaxLength = 32;     // (16 characters; a character may be two units)
            nameBox.SetBounds(S(120), S(104), S(200), S(26));
            nameBox.AccessibleName = "Name";
            if (!Look.Plain) { nameBox.BackColor = Look.CreamOver; nameBox.ForeColor = Look.Ink; nameBox.BorderStyle = BorderStyle.FixedSingle; }
            nameBox.Leave += delegate { CommitName(); };
            nameBox.KeyDown += delegate(object s, KeyEventArgs e) { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; CommitName(); } };
            p.Controls.Add(nameBox);
            nameNote = Say(p, "1 to 16 characters", 330, 108, 126, 22, null);
            Say(p, "&Tunic colour:", 0, 148, 0, 0, null);
            colorBox = Pick(p, 120, 144, 200, "Tunic colour");
            colorBox.SelectionChangeCommitted += delegate { CommitColor(); };
            swatch = new Panel();
            swatch.SetBounds(S(330), S(144), S(28), S(28));
            swatch.BorderStyle = BorderStyle.FixedSingle;
            swatch.AccessibleName = "The tunic colour";
            p.Controls.Add(swatch);
            Say(p, "&Voice chat:", 0, 188, 0, 0, null);
            voiceBox = Pick(p, 120, 184, 200, "Voice chat");
            voiceBox.SelectionChangeCommitted += delegate { CommitVoice(); };
            Say(p, "The microphone opens only while you are in a co-op session, never solo.", 120, 216, 336, 38, null);
            Say(p, "More of Link's look (each part of the tunics, shields, swords, boots) is in the game: Customize Link, with a live picture. The microphone is picked there too.", 0, 264, 456, 56, null);
            lockNote = Say(p, "", 0, 326, 456, 40, F(9.75F, FontStyle.Bold));

            // ---- page 3: Kit and help ----
            p = AddPage("Kit and help");
            string[][] rows = new string[][] {
                new string[] { "update", "&Update now", "Looks for a newer Squadala and installs it. Your saves and settings are kept." },
                new string[] { "report", "&Report a problem", "A small form: say what happened. Nothing is sent before you press Send." },
                new string[] { "logs", "&Make a full log zip", "The logs of this kit in one zip, to attach to a bug report on Discord." },
                new string[] { "tools", "&Tools folder", "Opens the kit's Tools folder: choose the game file, upscaling, revert, uninstall." },
                new string[] { "desktop", "&Desktop shortcut", "Puts Squadala on your desktop. It starts the game at once (Play)." } };
            for (int i = 0; i < rows.Length; i++)
            {
                int y = 44 + 62 * i;
                KitButton b;
                if (rows[i][0] == "desktop")
                {
                    b = Make(p, rows[i][1], 0, y, 176, 34, 0);
                    b.Click += delegate { MakeDesktopShortcut(); };
                    buttons.Add(b);
                }
                else b = Do(p, rows[i][1], 0, y, 176, 34, 0, rows[i][0]);
                if (rows[i][0] == "report") reportButton = b;
                Label about = Say(p, rows[i][2], 190, y - 3, 266, 40, null);
                about.UseMnemonic = false;
            }

            // ---- under every page: what happens now ----
            status = Say(this, "", 248, 392, 456, 38, null);
            status.AutoEllipsis = true;
            status.UseMnemonic = false;
            status.Tag = "may be cut";
            status.AccessibleName = "Status";
            status.AccessibleRole = AccessibleRole.StatusBar;
            showButton = Make(this, "&Show the start window", 248, 438, 190, 32, 0);
            showButton.Visible = false;
            showButton.Click += delegate { ShowStart(); };
            runNote = Say(this, "", 448, 432, 256, 44, null);
            runNote.Visible = false;

            Button close = new Button();
            close.Text = "Close";
            close.TabStop = false;
            close.SetBounds(-2000, -2000, 10, 10);    // Esc closes (CancelButton); not shown
            close.Click += delegate { Close(); };
            Controls.Add(close);
            CancelButton = close;
            ResumeLayout(false);
            PerformLayout();

            SelectPage(0);
            LoadSettings();
            ActiveControl = playButton;
            timer.Interval = 500;
            timer.Tick += delegate { Watch(); };
            Activated += delegate { if (start == null) LoadSettings(); };
            FormClosing += delegate
            {
                if (start != null && !HasEnded()) ShowStart();
                else if (!shot) CommitName();
            };
            if (unseen)
            {
                StartPosition = FormStartPosition.Manual;
                Location = new Point(-30000, -30000);
                ShowInTaskbar = false;
            }
            if (!shot && runNow != null) Shown += delegate { Begin(runNow, runArgs); };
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

        private int S(int at100)
        {
            return (int)Math.Round(at100 * scale);
        }

        private Font F(float points, FontStyle style)
        {
            return new Font("Segoe UI", points * fontMul, style);
        }

        // A text. w = 0: as wide as its words; else that box (words wrap in it).
        private Label Say(Control parent, string text, int x, int y, int w, int h, Font font)
        {
            Label l = new Label();
            l.Text = text;
            if (font != null) l.Font = font;
            if (w == 0) { l.AutoSize = true; l.Location = new Point(S(x), S(y)); }
            else { l.AutoSize = false; l.SetBounds(S(x), S(y), S(w), S(h)); }
            parent.Controls.Add(l);
            return l;
        }

        private KitButton Make(Control parent, string text, int x, int y, int w, int h, int kind)
        {
            KitButton b = new KitButton(kind);
            b.Ring = scale;
            b.Text = text;
            b.SetBounds(S(x), S(y), S(w), S(h));
            parent.Controls.Add(b);
            return b;
        }

        // A button that runs one of the kit's start files (Kit.Command).
        private KitButton Do(Control parent, string text, int x, int y, int w, int h, int kind, string what)
        {
            KitButton b = Make(parent, text, x, y, w, h, kind);
            b.Click += delegate { Press(what); };
            buttons.Add(b);
            return b;
        }

        private ComboBox Pick(Control parent, int x, int y, int w, string name)
        {
            ComboBox c = new ComboBox();
            c.DropDownStyle = ComboBoxStyle.DropDownList;
            c.SetBounds(S(x), S(y), S(w), S(26));
            c.AccessibleName = name;
            if (!Look.Plain) { c.FlatStyle = FlatStyle.Flat; c.BackColor = Look.CreamOver; c.ForeColor = Look.Ink; }
            parent.Controls.Add(c);
            return c;
        }

        private Panel AddPage(string name)
        {
            Panel p = new Panel();
            p.SetBounds(S(248), S(14), S(456), S(372));
            p.AccessibleName = name;
            p.AccessibleRole = AccessibleRole.Pane;
            p.Visible = false;
            Controls.Add(p);
            pages.Add(p);
            Label h = Say(p, name, -2, 0, 0, 0, F(15F, FontStyle.Bold));
            if (!Look.Plain) h.ForeColor = Look.Brown;
            return p;
        }

        private void SelectPage(int which)
        {
            if (page == 1 && which != 1) CommitName();
            page = which;
            for (int i = 0; i < pages.Count; i++)
            {
                pages[i].Visible = i == which;
                tabs[i].Chosen = i == which;
            }
            // Enter is Play on the Play page only: on the others it would start the game from a list or the name box.
            AcceptButton = which == 0 && start == null ? playButton : null;
            if (start == null) LoadSettings();
        }

        // Ctrl+Tab and Ctrl+Shift+Tab: the next and the last page.
        protected override bool ProcessCmdKey(ref Message msg, Keys keys)
        {
            if (keys == (Keys.Control | Keys.Tab)) { SelectPage((page + 1) % pages.Count); tabs[page].Select(); return true; }
            if (keys == (Keys.Control | Keys.Shift | Keys.Tab)) { SelectPage((page + pages.Count - 1) % pages.Count); tabs[page].Select(); return true; }
            return base.ProcessCmdKey(ref msg, keys);
        }

        private static string Cap(string s)
        {
            return s.Length == 0 ? s : Char.ToUpperInvariant(s[0]) + s.Substring(1);
        }

        // The files' values into the pages (when the window opens, comes to the front or changes its page).
        private void LoadSettings()
        {
            loading = true;
            try
            {
                string busy = Settings.Busy();
                bool running = start != null || busy != null;
                bool hasName = Settings.CoopIni() != null;
                string name = Settings.Name();
                if (!(nameBox.Focused && nameBox.Text != loadedName)) { nameBox.Text = name; }
                loadedName = name;
                nameBox.Enabled = hasName && !running;
                nameNote.Text = hasName ? "1 to 16 characters" : "";
                loadedColor = Settings.Color(top);
                colorBox.Items.Clear();
                colorBox.Items.Add("By player number");
                foreach (string t in Settings.Tunics) colorBox.Items.Add(Cap(t));
                int at = loadedColor.Length == 0 ? 0 : Array.IndexOf(Settings.Tunics, loadedColor) + 1;
                if (at == 0 && loadedColor.Length > 0) { colorBox.Items.Add("As in the file (" + loadedColor + ")"); at = colorBox.Items.Count - 1; }
                colorBox.SelectedIndex = at;
                colorBox.Enabled = !running;
                ShowSwatch();
                loadedVoice = Settings.Voice(top);
                voiceBox.Items.Clear();
                voiceBox.Items.AddRange(new object[] { "Off", "Open mic", "Push to talk (hold " + Settings.VoiceKey(top) + ")" });
                voiceBox.SelectedIndex = loadedVoice == "open" ? 1 : loadedVoice == "ptt" ? 2 : 0;
                voiceBox.Enabled = !running;
                lockNote.Text = start != null ? "The game is starting: these are saved again once it has closed."
                    : busy != null ? busy
                    : hasName ? "" : "Your name is made at the game's first start: press Play once, then it can be changed here.";
                string tunic = loadedColor.Length == 0 ? "by player number" : loadedColor;
                string voice = loadedVoice == "open" ? "open mic" : loadedVoice == "ptt" ? "push to talk" : "off";
                playingAs.Text = (name.Length > 0 ? "Playing as " + name.Replace("&", "&&") + ".\n" : "") + "Tunic: " + tunic.Replace("&", "&&") + ". Voice chat: " + voice + ".";
                localSetup.Text = "2 to 4 players: a game window and a controller each. The setup window chooses the screens and names. " + Settings.LocalSetup(top);
            }
            finally { loading = false; }
        }

        private void ShowSwatch()
        {
            int at = Array.IndexOf(Settings.Tunics, loadedColor);
            int rgb = at >= 0 ? Settings.TunicRgb[at] : -1;
            if (at < 0 && loadedColor.Length == 7 && loadedColor[0] == '#')
            {
                try { rgb = Convert.ToInt32(loadedColor.Substring(1), 16); } catch (Exception) { rgb = -1; }
            }
            swatch.Visible = rgb >= 0;
            if (rgb >= 0) swatch.BackColor = Color.FromArgb(255, Color.FromArgb(rgb));
        }

        private void Saved(string problem, string done)
        {
            if (start != null) return;
            status.Text = problem != null ? problem : done;
            LoadSettings();
        }

        private void CommitName()
        {
            if (loading || start != null || !nameBox.Enabled) return;
            string typed = nameBox.Text.Trim(' ', '\t');
            if (typed == loadedName) return;
            string problem = Settings.SetName(typed);
            if (problem != null) { status.Text = problem; return; }     // (the box keeps what was typed)
            loadedName = typed;
            Saved(null, "Saved: your name is " + typed + ".");
        }

        private void CommitColor()
        {
            if (loading || start != null) return;
            int i = colorBox.SelectedIndex;
            if (i < 0 || i > Settings.Tunics.Length) return;       // ("As in the file": nothing to save)
            string c = i == 0 ? "" : Settings.Tunics[i - 1];
            if (c == loadedColor) return;
            Saved(Settings.SetColor(top, c), c.Length == 0 ? "Saved: your tunic goes by your player number (the host blue, the others red)." : "Saved: your tunic is " + c + ".");
        }

        private void CommitVoice()
        {
            if (loading || start != null) return;
            string m = voiceBox.SelectedIndex == 1 ? "open" : voiceBox.SelectedIndex == 2 ? "ptt" : "off";
            if (m == loadedVoice) return;
            Saved(Settings.SetVoice(top, m), m == "off" ? "Saved: voice chat is off." : m == "open" ? "Saved: voice chat is on, open mic." : "Saved: voice chat is on, push to talk.");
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
            if (what == "local" && localPlayers.SelectedIndex > 0) args = " " + (localPlayers.SelectedIndex + 1);
            Begin(what, args);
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
                    int code = 0;
                    try { code = report.ExitCode; } catch (Exception) { }
                    report.Dispose();
                    report = null;
                    if (start != null) return;      // (a start runs: its own line stays, its buttons stay off)
                    reportButton.Enabled = true;
                    status.Text = code == 0 ? "" : "The report window did not open." + instead;
                };
                reportButton.Enabled = false;
                status.Text = "The report window opens. Nothing is sent before you press Send in it.";
                report.EnableRaisingEvents = true;
            }
            catch (Exception e)
            {
                status.Text = "The report window did not open: " + e.Message + instead;
            }
        }

        // A start runs: every button off, the start's last line in the status line, and what ends it said beside
        // "Show the start window".
        private void ShowRunning(string what)
        {
            foreach (Button b in buttons) b.Enabled = false;
            localPlayers.Enabled = false;
            AcceptButton = null;
            showButton.Visible = true;
            runNote.Text = what == "update" ? "This window closes by itself when the update is done." : "This window closes by itself when the game opens.";
            runNote.Visible = true;
            status.Text = "Starting...";
            LoadSettings();
        }

        private void Begin(string what, string args)
        {
            string zip = Kit.ZipProblem(top);
            if (zip != null) { MessageBox.Show(this, zip, "Squadala", MessageBoxButtons.OK, MessageBoxIcon.Warning); return; }
            if (page == 1) CommitName();
            bool watched = Kit.Watched(what);
            Process p;
            try
            {
                p = Kit.Run(top, Kit.Command(top, what, args), watched);
            }
            catch (Exception e)
            {
                status.Text = "Could not start it: " + e.Message + " Double-click \"Start Squadala.bat\" in this folder instead.";
                return;
            }
            if (!watched) { status.Text = what == "tools" ? "" : "Started (its window opens)."; return; }
            start = p;
            try { starting = new System.Threading.Mutex(false, Settings.StartName); } catch (Exception) { }
            ShowRunning(what);
            stillSince = DateTime.UtcNow;
            timer.Start();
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
            if (HasEnded()) { timer.Stop(); start = null; Close(); return; }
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

        // ---- --shot: a page drawn into a PNG (the client area), and every text that does not fit its box ----
        public List<string> Shoot(string which, string png)
        {
            if (which == "player") SelectPage(1);
            else if (which == "kit") SelectPage(2);
            else SelectPage(0);
            if (which == "starting")
            {
                start = Process.GetCurrentProcess();        // (drawn only: nothing is started or watched)
                ShowRunning("play");
                status.Text = "Checking for a newer co-op release...";
                start = null;
            }
            if (which == "focus") { playButton.ShowRing = true; tabs[1].ShowRing = true; ((KitButton)buttons[1]).ShowRing = true; }
            // (Windows Forms has cut a window bigger than the screen; this sets its whole size: no move, no order, no focus)
            if (ClientSize.Width != S(720) || ClientSize.Height != S(484))
                SetWindowPos(Handle, IntPtr.Zero, 0, 0, Width + S(720) - ClientSize.Width, Height + S(484) - ClientSize.Height, 0x16);
            Application.DoEvents();
            List<string> cut = new List<string>();
            FindCut(this, cut);
            using (Bitmap all = new Bitmap(Width, Height))
            {
                DrawToBitmap(all, new Rectangle(0, 0, Width, Height));
                Rectangle client = RectangleToScreen(ClientRectangle);
                client.Offset(-Left, -Top);
                using (Bitmap inner = all.Clone(client, all.PixelFormat)) { inner.Save(png, System.Drawing.Imaging.ImageFormat.Png); }
            }
            return cut;
        }

        private static void FindCut(Control parent, List<string> cut)
        {
            foreach (Control c in parent.Controls)
            {
                if (!c.Visible || c.Right <= 0) continue;        // (the hidden Close button: Esc)
                string text = c.Text;
                bool bad = false;
                if (c is Label && (c.Tag as string) != "may be cut")
                {
                    Label l = (Label)c;
                    if (l.AutoSize) bad = l.Right > parent.ClientSize.Width || l.Bottom > parent.ClientSize.Height;
                    else
                    {
                        Size need = TextRenderer.MeasureText(text, l.Font, new Size(l.Width, Int32.MaxValue), TextFormatFlags.WordBreak);
                        bad = need.Height > l.Height || need.Width > l.Width || l.Right > parent.ClientSize.Width || l.Bottom > parent.ClientSize.Height;
                    }
                }
                else if (c is Button)
                {
                    Size need = TextRenderer.MeasureText(text, c.Font);
                    bad = need.Width > c.Width - c.Padding.Horizontal || need.Height > c.Height;
                }
                else if (c is ComboBox)
                {
                    foreach (object item in ((ComboBox)c).Items)
                    {
                        if (TextRenderer.MeasureText(Convert.ToString(item), c.Font).Width > c.Width - SystemInformation.VerticalScrollBarWidth - 4) { bad = true; text = Convert.ToString(item); }
                    }
                }
                if (bad) cut.Add(text);
                if (c.HasChildren && !(c is ComboBox)) FindCut(c, cut);
            }
        }
    }

    internal static class Program
    {
        private static void Out(string line)
        {
            Console.Out.WriteLine(line);
            Console.Out.Flush();
        }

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
            if (first == "--get" || first == "--set" || first == "--shot")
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
                    else { Out("unknown setting: " + what); return 2; }
                    Out(problem == null ? "saved" : problem);
                    return problem == null ? 0 : 1;
                }
                if (value.Length == 0 || Array.IndexOf(new string[] { "play", "player", "kit", "starting", "focus" }, what) < 0) { Out("usage: --shot <play|player|kit|starting|focus> <file.png>"); return 2; }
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
