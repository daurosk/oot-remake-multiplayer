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

    internal sealed class LauncherForm : Form
    {
        private readonly string top;
        private readonly string extra;
        private readonly Label status;
        private readonly Button showButton;
        private readonly Button reportButton;
        private Process report;
        private readonly List<Button> buttons = new List<Button>();
        private readonly Timer timer = new Timer();
        private Process start;
        private IntPtr console = IntPtr.Zero;
        private string lastText = "";
        private DateTime stillSince = DateTime.UtcNow;
        private TimeSpan cpuSince = TimeSpan.Zero;
        private bool shown;

        // The start sits still this long (no new text in its window, no CPU) before this window shows it.
        private static readonly TimeSpan StillLimit = TimeSpan.FromSeconds(8);

        public LauncherForm(string top, string extra, string runNow, string runArgs)
        {
            this.top = top;
            this.extra = extra;
            string ver = Kit.Version(top);
            Text = "Squadala" + (ver.Length > 0 ? " " + ver : "");
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = false;
            MinimizeBox = true;
            StartPosition = FormStartPosition.CenterScreen;
            AutoScaleMode = AutoScaleMode.Font;
            Font = new Font("Segoe UI", 9F);
            ClientSize = new Size(420, 402);
            try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch (Exception) { }

            PictureBox banner = new PictureBox();
            banner.SizeMode = PictureBoxSizeMode.Zoom;
            banner.SetBounds(20, 16, 96, 96);
            Stream png = Assembly.GetExecutingAssembly().GetManifestResourceStream("squadala-icon.png");
            if (png != null) banner.Image = Image.FromStream(png);
            Controls.Add(banner);

            Label title = new Label();
            title.Text = "Squadala";
            title.Font = new Font("Segoe UI", 20F, FontStyle.Bold);
            title.AutoSize = true;
            title.Location = new Point(130, 28);
            Controls.Add(title);
            Label version = new Label();
            version.Text = ver.Length > 0 ? ver : "test build";
            version.AutoSize = true;
            version.Location = new Point(134, 72);
            Controls.Add(version);

            Button play = AddButton("&Play", 20, 128, 380, 44, "play");
            play.Font = new Font("Segoe UI", 12F, FontStyle.Bold);
            AcceptButton = play;
            AddButton("&Local co-op", 20, 182, 185, 34, "local");
            AddButton("&Update now", 215, 182, 185, 34, "update");
            reportButton = AddButton("&Report a problem", 20, 224, 185, 34, "report");
            AddButton("&Make a full log zip", 215, 224, 185, 34, "logs");
            AddButton("&Tools folder", 20, 266, 185, 34, "tools");
            Button desk = new Button();
            desk.Text = "&Desktop shortcut";
            desk.SetBounds(215, 266, 185, 34);
            desk.Click += delegate { MakeDesktopShortcut(); };
            Controls.Add(desk);
            buttons.Add(desk);

            Button close = new Button();
            close.Text = "Close";
            close.TabStop = false;
            close.SetBounds(-200, -200, 10, 10);    // Esc closes (CancelButton); not shown
            close.Click += delegate { Close(); };
            Controls.Add(close);
            CancelButton = close;

            status = new Label();
            status.AutoSize = false;
            status.AutoEllipsis = true;
            status.SetBounds(20, 310, 380, 44);
            status.Text = "Play starts the game as \"Start Squadala.bat\" does. Host and Join are in the game's menu.";
            Controls.Add(status);

            showButton = new Button();
            showButton.Text = "&Show the start window";
            showButton.SetBounds(20, 358, 380, 30);
            showButton.Visible = false;
            showButton.Click += delegate { ShowStart(); };
            Controls.Add(showButton);

            timer.Interval = 500;
            timer.Tick += delegate { Watch(); };
            FormClosing += delegate { if (start != null && !HasEnded()) ShowStart(); };
            if (runNow != null) Shown += delegate { Begin(runNow, runArgs); };
        }

        private Button AddButton(string text, int x, int y, int w, int h, string what)
        {
            Button b = new Button();
            b.Text = text;
            b.SetBounds(x, y, w, h);
            b.Click += delegate { Press(what); };
            Controls.Add(b);
            buttons.Add(b);
            return b;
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
            Begin(what, what == "play" ? extra : "");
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

        private void Begin(string what, string args)
        {
            string zip = Kit.ZipProblem(top);
            if (zip != null) { MessageBox.Show(this, zip, "Squadala", MessageBoxButtons.OK, MessageBoxIcon.Warning); return; }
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
            foreach (Button b in buttons) b.Enabled = false;
            AcceptButton = null;
            showButton.Visible = true;
            status.Text = "Starting...";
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
    }

    internal static class Program
    {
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
                if (zip != null) { Console.Out.WriteLine(zip); Console.Out.Flush(); return 1; }
                string[] cmd = Kit.Command(top, button, Kit.Join(args, 2));
                if (cmd == null) { Console.Out.WriteLine("unknown button: " + button); Console.Out.Flush(); return 2; }
                Console.Out.WriteLine(cmd[0] + " " + cmd[1]);
                Console.Out.Flush();
                return 0;
            }
            if (zip != null) { MessageBox.Show(zip, "Squadala", MessageBoxButtons.OK, MessageBoxIcon.Warning); return 1; }
            Kit.MarkStarted(top);
            if (first == "--desktop-shortcut")
            {
                try { Console.Out.WriteLine(Kit.DesktopShortcut(top)); Console.Out.Flush(); return 0; }
                catch (Exception e) { Console.Out.WriteLine("failed: " + e.Message); Console.Out.Flush(); return 1; }
            }
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            // --play / --local: as the button at once (the window shows the start and closes when it ends).
            if (first == "--play" || first == "--local")
            {
                Application.Run(new LauncherForm(top, "", first.Substring(2), Kit.Join(args, 1)));
                return 0;
            }
            Application.Run(new LauncherForm(top, Kit.Join(args, 0), null, null));
            return 0;
        }
    }
}
