# Local co-op controller claim (design-local-coop-layouts phase 3): in the setup window each player presses A on their
# controller, and at the start each game is told that controller's number (LICHII_COOP_PAD, the ONLY pad switch: game N
# reads only controller n, also behind). The numbers are the games' own: the shared pad table every game on this PC uses
# (hookshot patch 0050 / patches-v4 0029, host/pad_numbers.h; pad_sdl.c keeps it in Local\SquadalaPadNumbers.1 under the
# mutex Local\SquadalaPadNumbers.lock). The launcher joins that table as one more participant (its own pid slot), takes
# the claimed pads' keys in player order, so each key has its number, and holds them until every game's window is placed
# (the games open the same keys and get the same numbers), then leaves. A pad's key is the games' own: FNV-1a of "path" +
# its SDL device path (+ how many same-key pads it follows), read through the game folder's own SDL dll (hos_sdl.c
# load_one), so the launcher and the games agree on which pad is which. Saved as local_pads = <key1>,<key2>,... in the
# kit's coop-options.ini (hex keys, never paths; "keyboard" = player 1 plays with keyboard + mouse). No local_pads =
# today's numbering (player N = controller N), nothing loaded. No SDL dll, or the games' keys found different at the
# last start (local_pads_by = order): claim by order, "controller n as plugged in". Dot-sourced by local-coop.ps1.

# The C# part: the key hash and the table (pure, over a byte[] copy of the shared table: tests use a fake one), the
# shared table itself, and the SDL reader. C# 5 (Windows PowerShell 5.1's Add-Type).
function Initialize-KitLocalPadTypes {
    if ('KitLocalPadTable' -as [type]) { return }
    Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

// host/pad_numbers.h over a byte[] (the table's own layout: magic u32, pid[32] u32, then 32 entries of key u64,
// number i32, open u32 at offset 136; 648 bytes, sizeof(HosPadNumbers) on x64).
public static class KitLocalPadTable {
    public const uint Magic = 0x50414431u;
    public const int Games = 32, Entries = 32, Top = 8, EntryAt = 136, Size = 648;
    public static ulong KeyStart() { return 1469598103934665603UL; }
    public static ulong KeyAdd(ulong h, byte[] d) { unchecked { foreach (byte b in d) h = (h ^ b) * 1099511628211UL; } return h; }
    public static ulong KeyEnd(ulong h) { return h != 0 ? h : 1UL; }
    // pad_sdl.c pad_number_key: "path" + the device path, else "pad" + name + vendor + product + SDL player index; then twins (int)
    public static ulong KeyBase(byte[] path, byte[] name, ushort vendor, ushort product, int index) {
        ulong h = KeyStart();
        if (path != null && path.Length > 0) { h = KeyAdd(h, Encoding.ASCII.GetBytes("path")); return KeyAdd(h, path); }
        h = KeyAdd(h, Encoding.ASCII.GetBytes("pad"));
        h = KeyAdd(h, name ?? new byte[0]);
        h = KeyAdd(h, BitConverter.GetBytes(vendor));
        h = KeyAdd(h, BitConverter.GetBytes(product));
        return KeyAdd(h, BitConverter.GetBytes(index));
    }
    public static ulong KeyTwin(ulong h, int twins) { return KeyEnd(KeyAdd(h, BitConverter.GetBytes(twins))); }
    // keys for pads in list order: a second pad with the same base adds how many it follows (pad_number_key's twins)
    public static ulong[] Keys(ulong[] bases) {
        ulong[] keys = new ulong[bases.Length];
        HashSet<ulong> had = new HashSet<ulong>();
        for (int i = 0; i < bases.Length; i++) {
            int twins = 0;
            while (had.Contains(KeyTwin(bases[i], twins))) twins++;
            keys[i] = KeyTwin(bases[i], twins);
            had.Add(keys[i]);
        }
        return keys;
    }
    public static ulong Key(string path) { return KeyTwin(KeyBase(Encoding.UTF8.GetBytes(path), null, 0, 0, -1), 0); }

    static uint U32(byte[] t, int o) { return BitConverter.ToUInt32(t, o); }
    static void W32(byte[] t, int o, uint v) { Buffer.BlockCopy(BitConverter.GetBytes(v), 0, t, o, 4); }
    public static ulong EKey(byte[] t, int i) { return BitConverter.ToUInt64(t, EntryAt + 16 * i); }
    public static int ENumber(byte[] t, int i) { return BitConverter.ToInt32(t, EntryAt + 16 * i + 8); }
    public static uint EOpen(byte[] t, int i) { return U32(t, EntryAt + 16 * i + 12); }
    static void ESet(byte[] t, int i, ulong key, int number, uint open) {
        Buffer.BlockCopy(BitConverter.GetBytes(key), 0, t, EntryAt + 16 * i, 8);
        Buffer.BlockCopy(BitConverter.GetBytes(number), 0, t, EntryAt + 16 * i + 8, 4);
        W32(t, EntryAt + 16 * i + 12, open);
    }
    public static uint Pid(byte[] t, int g) { return U32(t, 4 + 4 * g); }
    public static int Ready(byte[] t) {
        if (U32(t, 0) == 0) { Array.Clear(t, 0, Size); W32(t, 0, Magic); }
        return U32(t, 0) == Magic ? 0 : -1;
    }
    public static void Leave(byte[] t, int g) {
        if (g < 0 || g >= Games) return;
        W32(t, 4 + 4 * g, 0);
        for (int i = 0; i < Entries; i++) W32(t, EntryAt + 16 * i + 12, EOpen(t, i) & ~(1u << g));
    }
    public static int Join(byte[] t, uint pid, Func<uint, bool> alive) {
        int mine = -1, free = -1;
        for (int g = 0; g < Games; g++) {
            if (Pid(t, g) == pid && pid != 0) mine = g;
            else if (Pid(t, g) != 0 && alive != null && !alive(Pid(t, g))) Leave(t, g);
            if (Pid(t, g) == 0 && free < 0) free = g;
        }
        if (mine >= 0) return mine;
        if (free >= 0) W32(t, 4 + 4 * free, pid);
        return free;
    }
    static bool OpenElsewhere(byte[] t, int number, int skip) {
        for (int i = 0; i < Entries; i++)
            if (i != skip && EKey(t, i) != 0 && EOpen(t, i) != 0 && ENumber(t, i) == number) return true;
        return false;
    }
    // hos_pad_numbers_take with no in_use (the launcher opens no pad of its own)
    public static int Take(byte[] t, int g, ulong key) {
        if (g < 0 || g >= Games || key == 0) return 0;
        int at = -1;
        for (int i = 0; i < Entries && at < 0; i++) if (EKey(t, i) == key) at = i;
        if (at >= 0) {
            int n = ENumber(t, at);
            if (n >= 1 && n <= Top && !OpenElsewhere(t, n, at)) { ESet(t, at, key, n, EOpen(t, at) | (1u << g)); return n; }
            ESet(t, at, 0, n, 0);
        }
        int num = 0;
        for (int k = 1; k <= Top && num == 0; k++) if (!OpenElsewhere(t, k, -1)) num = k;
        if (num == 0) return 0;
        int slot = -1;
        for (int i = 0; i < Entries && slot < 0; i++) if (EKey(t, i) != 0 && EOpen(t, i) == 0 && ENumber(t, i) == num) slot = i;
        for (int i = 0; i < Entries && slot < 0; i++) if (EKey(t, i) == 0) slot = i;
        for (int i = 0; i < Entries && slot < 0; i++) if (EOpen(t, i) == 0) slot = i;
        if (slot < 0) return 0;
        ESet(t, slot, key, num, 1u << g);
        return num;
    }
    public static void Drop(byte[] t, int g, ulong key) {
        if (g < 0 || g >= Games || key == 0) return;
        for (int i = 0; i < Entries; i++) if (EKey(t, i) == key) W32(t, EntryAt + 16 * i + 12, EOpen(t, i) & ~(1u << g));
    }
    // whether a participant other than g has the pad of key open (a game took the launcher's key: the keys agree, N2)
    public static bool OpenByOther(byte[] t, int g, ulong key) {
        for (int i = 0; i < Entries; i++) if (EKey(t, i) == key && (EOpen(t, i) & ~(1u << g)) != 0) return true;
        return false;
    }
    // whether a participant other than g has any pad open (a game has numbered its pads)
    public static bool AnyOpenByOther(byte[] t, int g) {
        for (int i = 0; i < Entries; i++) if (EKey(t, i) != 0 && (EOpen(t, i) & ~(1u << g)) != 0) return true;
        return false;
    }
}

// The shared table (pad_sdl.c pad_numbers_lock): mapping + mutex, a byte[] copy changed under the lock.
public sealed class KitLocalPadShared : IDisposable {
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] static extern IntPtr CreateMutexW(IntPtr a, bool own, string name);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] static extern IntPtr CreateFileMappingW(IntPtr file, IntPtr a, uint protect, uint hi, uint lo, string name);
    [DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr MapViewOfFile(IntPtr map, uint access, uint hi, uint lo, UIntPtr n);
    [DllImport("kernel32.dll")] static extern bool UnmapViewOfFile(IntPtr view);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll")] static extern uint WaitForSingleObject(IntPtr h, uint ms);
    [DllImport("kernel32.dll")] static extern bool ReleaseMutex(IntPtr h);
    [DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
    [DllImport("kernel32.dll")] static extern uint GetCurrentProcessId();
    IntPtr mutex, map, view;
    public int Game = -1;
    public static string Error = "";
    public static bool Alive(uint pid) {
        if (pid == GetCurrentProcessId()) return true;
        IntPtr h = OpenProcess(0x00100000u, false, pid);
        if (h == IntPtr.Zero) return Marshal.GetLastWin32Error() == 5;
        bool alive = WaitForSingleObject(h, 0) == 0x102u;
        CloseHandle(h);
        return alive;
    }
    public static KitLocalPadShared Open() {
        KitLocalPadShared s = new KitLocalPadShared();
        s.mutex = CreateMutexW(IntPtr.Zero, false, "Local\\SquadalaPadNumbers.lock");
        s.map = CreateFileMappingW(new IntPtr(-1), IntPtr.Zero, 0x04u, 0, (uint)KitLocalPadTable.Size, "Local\\SquadalaPadNumbers.1");
        if (s.map != IntPtr.Zero) s.view = MapViewOfFile(s.map, 0xF001Fu, 0, 0, new UIntPtr((uint)KitLocalPadTable.Size));
        if (s.mutex == IntPtr.Zero || s.view == IntPtr.Zero) { Error = "error " + Marshal.GetLastWin32Error(); s.Dispose(); return null; }
        return s;
    }
    // f(table copy, this launcher's slot) under the lock; written back. False: busy, another layout, or full.
    public bool Do(Action<byte[], int> f) {
        uint w = WaitForSingleObject(mutex, 2000);
        if (w != 0 && w != 0x80u) { Error = "busy"; return false; }
        try {
            byte[] t = new byte[KitLocalPadTable.Size];
            Marshal.Copy(view, t, 0, t.Length);
            if (KitLocalPadTable.Ready(t) < 0) { Error = "another layout"; return false; }
            Game = KitLocalPadTable.Join(t, GetCurrentProcessId(), Alive);
            if (Game < 0) { Error = "full"; return false; }
            f(t, Game);
            Marshal.Copy(t, 0, view, t.Length);
            return true;
        } finally { ReleaseMutex(mutex); }
    }
    public void Dispose() {
        if (view != IntPtr.Zero) { UnmapViewOfFile(view); view = IntPtr.Zero; }
        if (map != IntPtr.Zero) { CloseHandle(map); map = IntPtr.Zero; }
        if (mutex != IntPtr.Zero) { CloseHandle(mutex); mutex = IntPtr.Zero; }
    }
}

// The game folder's own SDL3.dll (else SDL2.dll) by full path, as hos_sdl.c load_one; the controllers listed read-only
// (no rumble, no light), their keys as pad_sdl.c makes them, A (the bottom button) read.
public sealed class KitLocalPadSdl : IDisposable {
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] static extern IntPtr LoadLibraryExW(string path, IntPtr f, uint flags);
    [DllImport("kernel32.dll", CharSet = CharSet.Ansi, ExactSpelling = true)] static extern IntPtr GetProcAddress(IntPtr m, string name);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate byte FnHint([MarshalAs(UnmanagedType.LPStr)] string n, [MarshalAs(UnmanagedType.LPStr)] string v);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int FnInit(uint flags);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate void FnVoid();
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate IntPtr FnGetPads(out int count);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate void FnFree(IntPtr p);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate IntPtr FnOpenId(uint id);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int FnInt();
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int FnIntOfInt(int i);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate IntPtr FnOpenIndex(int i);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate IntPtr FnPtrOfPad(IntPtr pad);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate ushort FnU16OfPad(IntPtr pad);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int FnIntOfPad(IntPtr pad);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate byte FnByteOfPad(IntPtr pad);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate byte FnButton(IntPtr pad, int button);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate void FnClose(IntPtr pad);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate void FnQuitSub(uint flags);

    public class Pad { public ulong Key; public string Name = ""; public bool A; public int Order; internal IntPtr H; internal long Id; internal ulong Base; }
    public int Version;
    public static string Error = "";
    IntPtr dll;
    FnPtrOfPad path, name; FnU16OfPad vendor, product; FnIntOfPad playerIndex; FnByteOfPad attached; FnButton button; FnClose close;
    FnVoid pump, update; FnQuitSub quitSub; FnGetPads getPads; FnFree free; FnOpenId openId; FnInt numJoysticks;
    FnIntOfInt isController, instanceOf; FnOpenIndex openIndex;
    readonly List<Pad> pads = new List<Pad>();

    T Fn<T>(string n) where T : class {
        IntPtr p = GetProcAddress(dll, n);
        if (p == IntPtr.Zero) throw new EntryPointNotFoundException(n);
        return Marshal.GetDelegateForFunctionPointer(p, typeof(T)) as T;
    }
    public static KitLocalPadSdl Load(string dir) {
        Error = "";
        if (string.IsNullOrEmpty(dir)) { Error = "no game folder"; return null; }
        foreach (string file in new string[] { "SDL3.dll", "SDL2.dll" }) {
            string full = System.IO.Path.Combine(dir, file);
            if (!System.IO.File.Exists(full)) continue;
            IntPtr m = LoadLibraryExW(full, IntPtr.Zero, 0x8u);   // (LOAD_WITH_ALTERED_SEARCH_PATH: its own folder's dlls)
            if (m == IntPtr.Zero) { Error = file + " did not load (error " + Marshal.GetLastWin32Error() + ")"; continue; }
            KitLocalPadSdl s = new KitLocalPadSdl();
            s.dll = m; s.Version = file == "SDL3.dll" ? 3 : 2;
            try { s.Bind(); } catch (Exception e) { Error = file + " has no " + e.Message; continue; }
            if (s.Start()) return s;
            Error = file + " could not start its controllers";
        }
        if (Error == "") Error = "no SDL3.dll or SDL2.dll in the game folder";
        return null;
    }
    void Bind() {
        bool three = Version == 3;
        // (path and player index optional, as in hos_sdl.c: without them the game keys the pad by name, ids and -1)
        try { path = Fn<FnPtrOfPad>(three ? "SDL_GetGamepadPath" : "SDL_GameControllerPath"); } catch (EntryPointNotFoundException) { path = null; }
        name = Fn<FnPtrOfPad>(three ? "SDL_GetGamepadName" : "SDL_GameControllerName");
        vendor = Fn<FnU16OfPad>(three ? "SDL_GetGamepadVendor" : "SDL_GameControllerGetVendor");
        product = Fn<FnU16OfPad>(three ? "SDL_GetGamepadProduct" : "SDL_GameControllerGetProduct");
        try { playerIndex = Fn<FnIntOfPad>(three ? "SDL_GetGamepadPlayerIndex" : "SDL_GameControllerGetPlayerIndex"); } catch (EntryPointNotFoundException) { playerIndex = null; }
        attached = Fn<FnByteOfPad>(three ? "SDL_GamepadConnected" : "SDL_GameControllerGetAttached");
        button = Fn<FnButton>(three ? "SDL_GetGamepadButton" : "SDL_GameControllerGetButton");
        close = Fn<FnClose>(three ? "SDL_CloseGamepad" : "SDL_GameControllerClose");
        update = Fn<FnVoid>(three ? "SDL_UpdateGamepads" : "SDL_GameControllerUpdate");
        pump = Fn<FnVoid>("SDL_PumpEvents");
        quitSub = Fn<FnQuitSub>("SDL_QuitSubSystem");
        if (three) { getPads = Fn<FnGetPads>("SDL_GetGamepads"); free = Fn<FnFree>("SDL_free"); openId = Fn<FnOpenId>("SDL_OpenGamepad"); }
        else {
            numJoysticks = Fn<FnInt>("SDL_NumJoysticks"); isController = Fn<FnIntOfInt>("SDL_IsGameController");
            instanceOf = Fn<FnIntOfInt>("SDL_JoystickGetDeviceInstanceID"); openIndex = Fn<FnOpenIndex>("SDL_GameControllerOpen");
        }
    }
    bool Start() {
        FnHint hint = Fn<FnHint>("SDL_SetHint");
        // (as pad_sdl.c before its start: read whatever window is in front; positions, not labels. No rumble hints: read-only)
        hint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");
        hint("SDL_GAMECONTROLLER_USE_BUTTON_LABELS", "0");
        FnInit init = Fn<FnInit>("SDL_InitSubSystem");
        int r = init(0x2000u) & (Version == 3 ? 0xFF : -1);   // (SDL3: bool true; SDL2: 0 = ok)
        return Version == 3 ? r != 0 : r == 0;
    }
    static byte[] Bytes(IntPtr p) {
        if (p == IntPtr.Zero) return new byte[0];
        int n = 0;
        while (Marshal.ReadByte(p, n) != 0) n++;
        byte[] b = new byte[n];
        Marshal.Copy(p, b, 0, n);
        return b;
    }
    void Add(IntPtr h, long id) {
        if (h == IntPtr.Zero) return;
        Pad pad = new Pad();
        pad.H = h; pad.Id = id;
        byte[] nm = Bytes(name(h));
        pad.Name = Encoding.UTF8.GetString(nm);
        pad.Base = KitLocalPadTable.KeyBase(path != null ? Bytes(path(h)) : new byte[0], nm, vendor(h), product(h), playerIndex != null ? playerIndex(h) : -1);
        pads.Add(pad);
    }
    // The controllers now, in SDL's list order (new ones opened, gone ones closed), each with its key and A.
    public Pad[] Poll() {
        pump(); update();
        for (int i = pads.Count - 1; i >= 0; i--) if (attached(pads[i].H) == 0) { close(pads[i].H); pads.RemoveAt(i); }
        if (Version == 3) {
            int count;
            IntPtr ids = getPads(out count);
            for (int i = 0; i < count && ids != IntPtr.Zero; i++) {
                uint id = (uint)Marshal.ReadInt32(ids, 4 * i);
                if (!pads.Exists(delegate(Pad p) { return p.Id == id; })) Add(openId(id), id);
            }
            if (ids != IntPtr.Zero) free(ids);
        } else {
            int count = numJoysticks();
            for (int i = 0; i < count; i++) {
                if (isController(i) == 0) continue;
                long id = instanceOf(i);
                if (!pads.Exists(delegate(Pad p) { return p.Id == id; })) Add(openIndex(i), id);
            }
        }
        ulong[] bases = new ulong[pads.Count];
        for (int i = 0; i < pads.Count; i++) bases[i] = pads[i].Base;
        ulong[] keys = KitLocalPadTable.Keys(bases);
        for (int i = 0; i < pads.Count; i++) { pads[i].Key = keys[i]; pads[i].Order = i + 1; pads[i].A = button(pads[i].H, 0) != 0; }
        return pads.ToArray();
    }
    public void Dispose() {
        foreach (Pad p in pads) close(p.H);
        pads.Clear();
        if (quitSub != null) quitSub(0x2000u);   // (the dll stays loaded: freeing it under SDL's own threads is not safe)
        quitSub = null;
    }
}
'@
}

# A key as the ini keeps it (16 hex digits), and back ($null: not a key).
function ConvertTo-KitLocalPadText([uint64]$Key) { return $Key.ToString('x16') }
function ConvertFrom-KitLocalPadText([string]$Text) {
    $t = "$Text".Trim()
    if ($t -notmatch '^[0-9a-fA-F]{1,16}$') { return $null }
    return [Convert]::ToUInt64($t, 16)
}

# The saved claims: local_pads = one token per player (a hex key, keyboard (player 1 only), or empty = none claimed).
function Get-KitLocalPadsSaved([string]$Kit) {
    $text = ''
    if ($Kit) { try { $text = [System.IO.File]::ReadAllText((Join-Path $Kit 'coop-options.ini')) } catch { } }
    $v = "$(Get-KitLocalIniValue $text 'local_pads')"
    if (-not $v.Trim()) { return @() }
    return @(($v -split ',') | ForEach-Object { $t = $_.Trim().ToLowerInvariant(); if ($t -eq 'keyboard' -or (ConvertFrom-KitLocalPadText $t) -ne $null) { $t } else { '' } })
}

# Claim by order (the fallback): local_pads_by = order, written when the games' keys were found different (N2).
function Test-KitLocalPadsByOrder([string]$Kit) {
    $text = ''
    if ($Kit) { try { $text = [System.IO.File]::ReadAllText((Join-Path $Kit 'coop-options.ini')) } catch { } }
    return ("$(Get-KitLocalIniValue $text 'local_pads_by')".Trim() -eq 'order')
}

# Who plays with what. Pure. $Claims: per player a token (Get-KitLocalPadsSaved / the window's). $Plugged: the plugged
# pads' keys in SDL's list order ($null: not known, no SDL). Returns per player @{ Player; Kind = claimed | given |
# keyboard | none | order; Key; Order (1-based place in $Plugged) } and Problems. No claim at all = today's numbering
# (Kind order: player N = controller N); then only the count is checked. With claims: claimed pads that are plugged in
# are theirs; the other plugged pads go, in list order, to players 2..N without a claim first (they have no keyboard),
# then to player 1; player 1 left without one plays with the keyboard (no Problem).
function Get-KitLocalPadAssign([string[]]$Claims, $Plugged, [int]$Players) {
    $Claims = @($Claims); $out = @(); $problems = @()
    $known = $null -ne $Plugged
    $plug = @(if ($known) { @($Plugged) | ForEach-Object { [uint64]$_ } })
    $active = @($Claims | Where-Object { "$_" }).Count -gt 0
    if (-not $active) {
        for ($p = 1; $p -le $Players; $p++) {
            $has = -not $known -or $plug.Count -ge $p
            if (-not $has -and $p -gt 1) { $problems += "Player $p has no controller (plug one in, or press A on one for player $p)." }
            $out += , @{ Player = $p; Kind = $(if ($has) { 'order' } elseif ($p -eq 1) { 'keyboard' } else { 'none' }); Key = $null; Order = $p }
        }
        return @{ Players = $out; Problems = $problems; Active = $false }
    }
    $used = @{}
    $rows = New-Object object[] $Players
    for ($p = 1; $p -le $Players; $p++) {
        $t = if ($Claims.Count -ge $p) { "$($Claims[$p - 1])" } else { '' }
        if ($t -eq 'keyboard' -and $p -eq 1) { $rows[0] = @{ Player = 1; Kind = 'keyboard'; Key = $null; Order = 0 }; continue }
        $k = ConvertFrom-KitLocalPadText $t
        if ($null -eq $k) { continue }
        $at = if ($known) { [array]::IndexOf($plug, [uint64]$k) } else { -1 }
        if ($known -and $at -lt 0) { $problems += "Player $p's controller is not plugged in (plug it in, or press A on another one for player $p)."; continue }
        $used["$k"] = $true
        $rows[$p - 1] = @{ Player = $p; Kind = 'claimed'; Key = [uint64]$k; Order = $at + 1 }
    }
    $left = @(for ($i = 0; $i -lt $plug.Count; $i++) { if (-not $used["$($plug[$i])"]) { $i } })
    $li = 0
    foreach ($p in @(@(2..([Math]::Max(2, $Players))) | Where-Object { $_ -le $Players }) + @(1)) {
        if ($rows[$p - 1]) { continue }
        if ($li -lt $left.Count) { $rows[$p - 1] = @{ Player = $p; Kind = 'given'; Key = $plug[$left[$li]]; Order = $left[$li] + 1 }; $li++ }
        elseif (-not $known) { $rows[$p - 1] = @{ Player = $p; Kind = 'order'; Key = $null; Order = $p } }
        elseif ($p -eq 1) { $rows[0] = @{ Player = 1; Kind = 'keyboard'; Key = $null; Order = 0 } }
        else { $rows[$p - 1] = @{ Player = $p; Kind = 'none'; Key = $null; Order = 0 }; $problems += "Player $p has no controller (plug one in, or press A on one for player $p)." }
    }
    return @{ Players = @($rows); Problems = $problems; Active = $true }
}

# The game folder whose SDL dll lists the pads (set by the start: play.ps1 the 0.13 game's folder, longshot-install.ps1
# Longshot 4's build folder). '' = not known: no claim, today's numbering.
if (-not (Test-Path variable:script:KitLocalPadGame)) { $script:KitLocalPadGame = '' }
$script:KitLocalPadSdl = $null
$script:KitLocalPadTable = $null
$script:KitLocalPadOf = $null
$script:KitLocalPadHeld = @()

# The pads' reader on (idempotent); $false with $script:KitLocalPadWhy when there is none (no dll, not Windows, ...).
function Open-KitLocalPadReader([string]$Game = $script:KitLocalPadGame) {
    if ($script:KitLocalPadSdl) { return $true }
    $script:KitLocalPadWhy = ''
    try {
        Initialize-KitLocalPadTypes
        $script:KitLocalPadSdl = [KitLocalPadSdl]::Load($Game)
        if (-not $script:KitLocalPadSdl) { $script:KitLocalPadWhy = [KitLocalPadSdl]::Error }
    } catch { $script:KitLocalPadWhy = $_.Exception.Message; $script:KitLocalPadSdl = $null }
    return [bool]$script:KitLocalPadSdl
}
function Close-KitLocalPadReader {
    if ($script:KitLocalPadSdl) { try { $script:KitLocalPadSdl.Dispose() } catch { } }
    $script:KitLocalPadSdl = $null
}
# The plugged pads now (@() none; $null: no reader). $Settle ms: SDL lists a pad a moment after its start.
function Get-KitLocalPadList([int]$Settle = 0) {
    if (-not $script:KitLocalPadSdl) { return $null }
    $list = @($script:KitLocalPadSdl.Poll())
    $until = (Get-Date).AddMilliseconds($Settle)
    while ((Get-Date) -lt $until) { Start-Sleep -Milliseconds 100; $list = @($script:KitLocalPadSdl.Poll()) }
    return , $list
}

# The pad Problems of $Players with the saved claims (Get-KitLocalProblems: L and a scripted 2|3|4 check them first).
# None when the pads cannot be listed (no reader: nothing known).
function Get-KitLocalPadProblems([string]$Kit, [int]$Players) {
    if ($Players -lt 2 -or -not $script:KitLocalPadGame) { return @() }
    if (-not (Open-KitLocalPadReader)) { return @() }
    try { $list = Get-KitLocalPadList 600 } finally { Close-KitLocalPadReader }
    $keys = @($list | ForEach-Object { $_.Key })
    return @((Get-KitLocalPadAssign (Get-KitLocalPadsSaved $Kit) $keys $Players).Problems)
}

# Each player's LICHII_COOP_PAD this start (Write-KitLocalPlayer, Set-KitLocalEnvironment); $null = as before (no claim).
function Get-KitLocalPadNumber([int]$Player) {
    if (-not $script:KitLocalPadOf) { return $null }
    return $script:KitLocalPadOf[$Player]
}

# The start's claim (Start-KitLocalCoop / Start-KitLocalCoopV4, before any game file is written): with saved claims,
# the claimed keys are taken in the shared table in player order (then the other plugged pads), so each has the number
# the games will give it, and each player's LICHII_COOP_PAD is that number (player 1 keyboard: none; a player with no
# pad: a number no pad has, the one a pad plugged in later gets). Held until Exit-KitLocalPads. $Shared: tests (a
# scriptblock run as the table's Do, given a byte[] and a slot), $Plugged: tests (keys instead of the reader's).
# Returns the lines said (also in the kit's log).
function Enter-KitLocalPads([string]$Kit, [int]$Players, [string]$Game = '', [scriptblock]$Shared = $null, $Plugged = $null) {
    $script:KitLocalPadOf = $null; $script:KitLocalPadHeld = @()
    if ($Game) { $script:KitLocalPadGame = $Game }
    $claims = @(Get-KitLocalPadsSaved $Kit)
    if (-not @($claims | Where-Object { $_ }).Count) { return @() }   # (no claim: today's numbering, nothing loaded)
    $lines = @()
    if ($null -eq $Plugged) {
        if (Open-KitLocalPadReader) {
            try { $list = Get-KitLocalPadList 600 } finally { Close-KitLocalPadReader }
            $Plugged = @($list | ForEach-Object { $_.Key })
        } else { $lines += "Local co-op: the controllers cannot be listed ($($script:KitLocalPadWhy)): controller N plays player N (as plugged in)." }
    }
    $a = Get-KitLocalPadAssign $claims $Plugged $Players
    $of = @{}
    $byOrder = (Test-KitLocalPadsByOrder $Kit) -or $null -eq $Plugged
    $take = @()
    foreach ($r in $a.Players) {
        if ($r.Kind -eq 'keyboard') { $of[$r.Player] = 'none' }
        elseif ($r.Key -ne $null) { $take += , @($r.Player, [uint64]$r.Key, $r.Order) }
    }
    if ($byOrder) {
        foreach ($t in $take) { $of[$t[0]] = "$($t[2])" }
        if ($null -ne $Plugged) { $lines += 'Local co-op: controllers by order (local_pads_by = order): each player gets the controller as plugged in.' }
    } else {
        # (then every other plugged pad: its number after the claimed ones, as a game opening it would give)
        foreach ($k in @($Plugged)) { if (-not @($take | Where-Object { $_[1] -eq [uint64]$k }).Count) { $take += , @(0, [uint64]$k, 0) } }
        $got = @{}
        $ok = $false
        try {
            $do = if ($Shared) { $Shared } else {
                Initialize-KitLocalPadTypes
                $script:KitLocalPadTable = [KitLocalPadShared]::Open()
                if ($script:KitLocalPadTable) { { param($f) $script:KitLocalPadTable.Do([Action[byte[], int]]$f) } } else { $null }
            }
            if ($do) {
                $ok = & $do { param([byte[]]$t, [int]$g) foreach ($x in $take) { $got["$($x[1])"] = [KitLocalPadTable]::Take($t, $g, [uint64]$x[1]) } }
            }
        } catch { $ok = $false; $lines += "Local co-op: the controllers' numbers could not be shared ($($_.Exception.Message))." }
        if (-not $ok) {
            $lines += 'Local co-op: the games'' shared controller numbers could not be used: controller N plays player N (as plugged in).'
            foreach ($t in $take) { if ($t[0]) { $of[$t[0]] = "$($t[2])" } }
            Exit-KitLocalPads $Kit -Quiet
        } else {
            $script:KitLocalPadHeld = @($take | ForEach-Object { [uint64]$_[1] })
            foreach ($t in $take) { if ($t[0] -and $got["$($t[1])"]) { $of[$t[0]] = "$($got["$($t[1])"])" } }
        }
    }
    # (a player with no pad: the lowest number no player has, which a pad plugged in later gets)
    $taken = @($of.Values | Where-Object { $_ -match '^\d+$' } | ForEach-Object { [int]$_ })
    $n = 1
    for ($p = 1; $p -le $Players; $p++) {
        if ($of.ContainsKey($p)) { continue }
        while ($taken -contains $n) { $n++ }
        $of[$p] = "$n"; $taken += $n
    }
    $script:KitLocalPadOf = $of
    $said = @(for ($p = 1; $p -le $Players; $p++) {
        $r = @($a.Players)[$p - 1]
        $what = if ($of[$p] -eq 'none') { 'keyboard + mouse' } else { "controller $($of[$p])" }
        $how = switch ($r.Kind) { 'claimed' { ' (claimed)' } 'given' { ' (not claimed: the next one plugged in)' } 'none' { ' (no controller plugged in for this player)' } default { '' } }
        $key = if ($r.Key -ne $null) { ", key $(ConvertTo-KitLocalPadText $r.Key)" } else { '' }
        "player $p = $what$how$key"
    })
    $lines += "Local co-op controllers: $($said -join '; ')."
    foreach ($p in $a.Problems) { $lines += "Local co-op: $p" }
    Write-KitLocalLog $Kit $lines
    return $lines
}

# Every game's window is placed: the launcher leaves the shared table (the games hold the numbers now). Checks first
# that the games took the launcher's keys (open point N2: the launcher's SDL path = the game's): a held key that no game
# has open while a game has others open means the keys differ; the next start then claims by order (local_pads_by =
# order) and the log says so. $Shared: tests (as Enter-KitLocalPads').
function Exit-KitLocalPads([string]$Kit, [scriptblock]$Shared = $null, [switch]$Quiet) {
    $held = @($script:KitLocalPadHeld)
    $script:KitLocalPadHeld = @()
    $lines = @()
    $do = if ($Shared) { $Shared } elseif ($script:KitLocalPadTable) { { param($f) $script:KitLocalPadTable.Do([Action[byte[], int]]$f) } } else { $null }
    if ($do) {
        $seen = @{}; $any = @{ v = $false }
        try {
            [void](& $do { param([byte[]]$t, [int]$g)
                $any.v = [KitLocalPadTable]::AnyOpenByOther($t, $g)
                foreach ($k in $held) { $seen["$k"] = [KitLocalPadTable]::OpenByOther($t, $g, [uint64]$k) }
                [KitLocalPadTable]::Leave($t, $g) })
        } catch { }
        if (-not $Quiet -and $held.Count) {
            $open = @($held | Where-Object { $seen["$_"] })
            if (-not $any.v) { $lines += 'Local co-op: controller check: no game had opened a controller yet (not checked).' }
            elseif ($open.Count) { $lines += "Local co-op: controller check: the games use the launcher's controller keys ($($open.Count) of $($held.Count) plugged-in controllers open in a game)." }
            else {
                $lines += 'Local co-op: controller check: the games opened their controllers under other keys than the launcher''s, so the claimed numbers may not match. The next start numbers the controllers by order (local_pads_by = order in coop-options.ini). Restart local co-op if a controller drives the wrong game.'
                try {
                    $file = Join-Path $Kit 'coop-options.ini'; $tx = ''; try { $tx = [System.IO.File]::ReadAllText($file) } catch { }
                    [System.IO.File]::WriteAllText($file, (Set-KitLocalIniValue $tx 'local_pads_by' 'order' -Spaced))
                } catch { }
            }
        }
    }
    if ($script:KitLocalPadTable) { try { $script:KitLocalPadTable.Dispose() } catch { } }
    $script:KitLocalPadTable = $null
    if ($lines) { foreach ($l in $lines) { Write-Host $l }; Write-KitLocalLog $Kit $lines }
    return $lines
}
