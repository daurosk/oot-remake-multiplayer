# Local co-op controller claim (design-local-coop-layouts phase 3). Each player of the setup window presses A on their
# controller; the launcher holds that controller for that player in this PC's shared pad numbers table (the one every
# game reads, hookshot patch 0050 host/pad_numbers.h: Local\SquadalaPadNumbers.1, its lock Local\SquadalaPadNumbers.lock),
# so the controller has the same number in every game, and that number is the player's LICHII_COOP_PAD. The launcher
# leaves the table once every game's window is placed (the games hold their numbers by then).
# A controller's key is the game's own (pad_sdl.c pad_number_key): FNV-1a 64 of "path" + SDL's device path (else "pad" +
# name + USB ids + SDL player index), then the twin count (int32 0), never 0. Saved as local_pads = <key>,<key>,... in the
# kit's coop-options.ini: hex keys (never a path), 'keyboard' for player 1 on keyboard and mouse, or a controller's
# number 1-8 when the launcher could not list the controllers (no SDL dll in the game folder: claim by order).
# Dot-sourced by local-coop.ps1. Tests: tools/release/tests/local_pads_test.ps1 ($script:KitLocalPadsFake: a pad list).

function Initialize-KitLocalPads {
    if ('KitPads' -as [type]) { return }
    Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

// pad_numbers.h on a byte[] copy of the table (the same layout: magic, pid[32], then 32 entries of key u64, number i32,
// open u32 at offset 136, 8-byte aligned).
public static class KitPads {
    public const uint Magic = 0x50414431;
    public const int Top = 8, Games = 32, Entries = 32, EntryAt = 136, EntrySize = 16;
    public const int Size = EntryAt + Entries * EntrySize;
    public const ulong Start = 1469598103934665603UL;
    public static ulong Add(ulong h, byte[] b) { if (b != null) foreach (byte x in b) h = unchecked((h ^ x) * 1099511628211UL); return h; }
    public static ulong End(ulong h) { return h != 0 ? h : 1; }
    public static ulong Hash(byte[] b) { return End(Add(Start, b)); }
    // The key before its twin count (pad_number_key).
    public static ulong Base(byte[] path, byte[] name, ushort vendor, ushort product, int index) {
        ulong h = Start;
        if (path != null && path.Length > 0) { h = Add(h, Encoding.ASCII.GetBytes("path")); return Add(h, path); }
        h = Add(h, Encoding.ASCII.GetBytes("pad"));
        h = Add(h, name);
        h = Add(h, BitConverter.GetBytes(vendor));
        h = Add(h, BitConverter.GetBytes(product));
        return Add(h, BitConverter.GetBytes(index));
    }
    public static ulong Twin(ulong b, int twins) { return End(Add(b, BitConverter.GetBytes(twins))); }
    // Every pad's key in list order (a pad with the same base as one before it counts up, as the game does).
    public static ulong[] Keys(ulong[] bases) {
        var keys = new ulong[bases.Length];
        for (int s = 0; s < bases.Length; s++) {
            int twins = 0;
            for (int i = 0; i < bases.Length; i++)
                if (i != s && keys[i] != 0 && keys[i] == Twin(bases[s], twins)) { twins++; i = -1; }
            keys[s] = Twin(bases[s], twins);
        }
        return keys;
    }
    public static ulong PathKey(string path) { return Twin(Base(Encoding.UTF8.GetBytes(path), null, 0, 0, 0), 0); }
    // Longshot 4: the builder holds SDL and hands each game its pads with no path, SDL player index -1 and the name cut
    // to 127 bytes on a character's edge (build_core pads.rs State, cut(name, 127); hos_sdl.c PAD_REMOTE), so the game's
    // key is always the no-path one: "pad" + that name + USB ids + index -1.
    public static byte[] BuilderName(byte[] name) {
        if (name == null || name.Length <= 127) return name;
        int n = 127;
        while (n > 0 && (name[n] & 0xC0) == 0x80) n--;
        var b = new byte[n];
        Array.Copy(name, b, n);
        return b;
    }
    public static ulong BuilderBase(byte[] name, ushort vendor, ushort product) { return Base(null, BuilderName(name), vendor, product, -1); }

    static uint U32(byte[] t, int o) { return BitConverter.ToUInt32(t, o); }
    static void Put(byte[] t, int o, byte[] v) { Array.Copy(v, 0, t, o, v.Length); }
    public static uint Pid(byte[] t, int g) { return U32(t, 4 + 4 * g); }
    public static ulong Key(byte[] t, int i) { return BitConverter.ToUInt64(t, EntryAt + i * EntrySize); }
    public static int Number(byte[] t, int i) { return BitConverter.ToInt32(t, EntryAt + i * EntrySize + 8); }
    public static uint Open(byte[] t, int i) { return U32(t, EntryAt + i * EntrySize + 12); }
    static void SetEntry(byte[] t, int i, ulong key, int number, uint open) {
        Put(t, EntryAt + i * EntrySize, BitConverter.GetBytes(key));
        Put(t, EntryAt + i * EntrySize + 8, BitConverter.GetBytes(number));
        Put(t, EntryAt + i * EntrySize + 12, BitConverter.GetBytes(open));
    }
    public static int Ready(byte[] t) {
        if (U32(t, 0) == 0) { Array.Clear(t, 0, Size); Put(t, 0, BitConverter.GetBytes(Magic)); }
        return U32(t, 0) == Magic ? 0 : -1;
    }
    public static void Leave(byte[] t, int g) {
        if (g < 0 || g >= Games) return;
        Put(t, 4 + 4 * g, BitConverter.GetBytes(0u));
        for (int i = 0; i < Entries; i++) SetEntry(t, i, Key(t, i), Number(t, i), Open(t, i) & ~(1u << g));
    }
    public static int Join(byte[] t, uint pid, Func<uint, bool> alive) {
        int mine = -1, free = -1;
        for (int g = 0; g < Games; g++) {
            if (Pid(t, g) == pid && pid != 0) mine = g;
            else if (Pid(t, g) != 0 && alive != null && !alive(Pid(t, g))) Leave(t, g);
            if (Pid(t, g) == 0 && free < 0) free = g;
        }
        if (mine >= 0) return mine;
        if (free >= 0) Put(t, 4 + 4 * free, BitConverter.GetBytes(pid));
        return free;
    }
    public static bool OpenElsewhere(byte[] t, int number, int skip) {
        for (int i = 0; i < Entries; i++)
            if (i != skip && Key(t, i) != 0 && Open(t, i) != 0 && Number(t, i) == number) return true;
        return false;
    }
    public static int Take(byte[] t, int g, ulong key) {
        if (g < 0 || g >= Games || key == 0) return 0;
        int at = -1;
        for (int i = 0; i < Entries && at < 0; i++) if (Key(t, i) == key) at = i;
        if (at >= 0) {
            int k = Number(t, at);
            if (k >= 1 && k <= Top && !OpenElsewhere(t, k, at)) { SetEntry(t, at, key, k, Open(t, at) | (1u << g)); return k; }
            SetEntry(t, at, 0, Number(t, at), 0);
        }
        int n = 0;
        for (int k = 1; k <= Top && n == 0; k++) if (!OpenElsewhere(t, k, -1)) n = k;
        if (n == 0) return 0;
        int slot = -1;
        for (int i = 0; i < Entries && slot < 0; i++) if (Key(t, i) != 0 && Open(t, i) == 0 && Number(t, i) == n) slot = i;
        for (int i = 0; i < Entries && slot < 0; i++) if (Key(t, i) == 0) slot = i;
        for (int i = 0; i < Entries && slot < 0; i++) if (Open(t, i) == 0) slot = i;
        if (slot < 0) return 0;
        SetEntry(t, slot, key, n, 1u << g);
        return n;
    }
    public static void Drop(byte[] t, int g, ulong key) {
        if (g < 0 || g >= Games || key == 0) return;
        for (int i = 0; i < Entries; i++) if (Key(t, i) == key) SetEntry(t, i, key, Number(t, i), Open(t, i) & ~(1u << g));
    }
    // The games (other process ids than `self`) that have the key's pad open now.
    public static int HeldByOthers(byte[] t, ulong key, uint self) {
        int n = 0;
        for (int i = 0; i < Entries; i++) {
            if (Key(t, i) != key) continue;
            uint open = Open(t, i);
            for (int g = 0; g < Games; g++) if ((open & (1u << g)) != 0 && Pid(t, g) != 0 && Pid(t, g) != self) n++;
        }
        return n;
    }
}

// The shared table of this PC (the games' own names); a copy in, the copy back at Unlock.
public static class KitPadShared {
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] static extern IntPtr CreateMutexW(IntPtr a, bool own, string name);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] static extern IntPtr CreateFileMappingW(IntPtr f, IntPtr a, uint prot, uint hi, uint lo, string name);
    [DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr MapViewOfFile(IntPtr m, uint access, uint hi, uint lo, UIntPtr n);
    [DllImport("kernel32.dll")] static extern bool UnmapViewOfFile(IntPtr p);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll")] static extern uint WaitForSingleObject(IntPtr h, uint ms);
    [DllImport("kernel32.dll")] static extern bool ReleaseMutex(IntPtr h);
    [DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
    static IntPtr mutex = IntPtr.Zero, map = IntPtr.Zero, view = IntPtr.Zero;
    public static bool Alive(uint pid) {
        if (pid == (uint)System.Diagnostics.Process.GetCurrentProcess().Id) return true;
        IntPtr h = OpenProcess(0x00100000, false, pid);
        if (h == IntPtr.Zero) return Marshal.GetLastWin32Error() == 5;
        bool alive = WaitForSingleObject(h, 0) == 0x102;
        CloseHandle(h);
        return alive;
    }
    public static byte[] Lock() {
        if (view == IntPtr.Zero) {
            if (mutex == IntPtr.Zero) mutex = CreateMutexW(IntPtr.Zero, false, "Local\\SquadalaPadNumbers.lock");
            if (map == IntPtr.Zero) map = CreateFileMappingW(new IntPtr(-1), IntPtr.Zero, 0x04, 0, (uint)KitPads.Size, "Local\\SquadalaPadNumbers.1");
            if (map != IntPtr.Zero) view = MapViewOfFile(map, 0xF001F, 0, 0, new UIntPtr((uint)KitPads.Size));
        }
        if (mutex == IntPtr.Zero || view == IntPtr.Zero) return null;
        uint w = WaitForSingleObject(mutex, 2000);
        if (w != 0 && w != 0x80) return null;
        var t = new byte[KitPads.Size];
        Marshal.Copy(view, t, 0, t.Length);
        return t;
    }
    public static void Unlock(byte[] t) {
        if (t != null && view != IntPtr.Zero) Marshal.Copy(t, 0, view, t.Length);
        ReleaseMutex(mutex);
    }
    public static void Close() {
        if (view != IntPtr.Zero) UnmapViewOfFile(view);
        if (map != IntPtr.Zero) CloseHandle(map);
        if (mutex != IntPtr.Zero) CloseHandle(mutex);
        view = map = mutex = IntPtr.Zero;
    }
}

public class KitPad { public uint Id; public ulong Key; public string Name; public bool HasPath; public bool A; }

// The game folder's own SDL (SDL3.dll, else SDL2.dll; HOS_SDL_VERSION=2: SDL2 only, as the game), loaded by full path.
public class KitPadSdl {
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] static extern IntPtr LoadLibraryExW(string f, IntPtr h, uint flags);
    [DllImport("kernel32.dll", CharSet = CharSet.Ansi, BestFitMapping = false)] static extern IntPtr GetProcAddress(IntPtr m, string name);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate void DV();
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int DI();
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate byte DBU(uint a);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int DIU(uint a);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate void DVU(uint a);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate IntPtr DPU(uint a);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate IntPtr DPI(int a);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int DII(int a);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate IntPtr DPP(IntPtr a);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate ushort DHP(IntPtr a);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int DIP(IntPtr a);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate uint DUP(IntPtr a);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate byte DBPI(IntPtr a, int b);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate void DVP(IntPtr a);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate IntPtr DPO(out int n);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate byte DBSS([MarshalAs(UnmanagedType.LPStr)] string a, [MarshalAs(UnmanagedType.LPStr)] string b);

    IntPtr lib;
    public int Version;
    public bool Builder;   // (Longshot 4: the keys as the builder's pads give them, KitPads.BuilderBase)
    DPP path, name; DHP vendor, product; DIP index; DBPI button; DV update, pump; DVP close;
    DPO list3; DVP free3; DBU isPad3; DPU open3; DUP id3;
    DI count2; DII isPad2; DPI open2; DII id2;
    readonly Dictionary<uint, IntPtr> pads = new Dictionary<uint, IntPtr>();

    T F<T>(string n) where T : class {
        IntPtr p = GetProcAddress(lib, n);
        return p == IntPtr.Zero ? null : Marshal.GetDelegateForFunctionPointer(p, typeof(T)) as T;
    }
    // only: 2 SDL2 only (HOS_SDL_VERSION=2), 3 SDL3 only (Longshot 4's builder), else SDL3 then SDL2.
    public static KitPadSdl Open(string dir, int only) {
        foreach (int v in only == 2 ? new[] { 2 } : only == 3 ? new[] { 3 } : new[] { 3, 2 }) {
            string f = System.IO.Path.Combine(dir, v == 3 ? "SDL3.dll" : "SDL2.dll");
            if (!System.IO.File.Exists(f)) continue;
            IntPtr h = LoadLibraryExW(f, IntPtr.Zero, 0x8);
            if (h == IntPtr.Zero) continue;
            var s = new KitPadSdl { lib = h, Version = v };
            if (s.Init()) return s;
        }
        return null;
    }
    bool Init() {
        var hint = F<DBSS>("SDL_SetHint");
        if (hint != null) {
            hint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");
            hint("SDL_GAMECONTROLLER_USE_BUTTON_LABELS", "0");
        }
        pump = F<DV>("SDL_PumpEvents");
        if (Version == 3) {
            var init = F<DBU>("SDL_InitSubSystem");
            path = F<DPP>("SDL_GetGamepadPath"); name = F<DPP>("SDL_GetGamepadName");
            vendor = F<DHP>("SDL_GetGamepadVendor"); product = F<DHP>("SDL_GetGamepadProduct");
            index = F<DIP>("SDL_GetGamepadPlayerIndex"); button = F<DBPI>("SDL_GetGamepadButton");
            update = F<DV>("SDL_UpdateGamepads"); close = F<DVP>("SDL_CloseGamepad");
            list3 = F<DPO>("SDL_GetGamepads"); free3 = F<DVP>("SDL_free"); isPad3 = F<DBU>("SDL_IsGamepad");
            open3 = F<DPU>("SDL_OpenGamepad"); id3 = F<DUP>("SDL_GetGamepadID");
            if (init == null || list3 == null || open3 == null || button == null) return false;
            return init(0x2000) != 0;
        }
        var init2 = F<DIU>("SDL_InitSubSystem");
        path = F<DPP>("SDL_GameControllerPath"); name = F<DPP>("SDL_GameControllerName");
        vendor = F<DHP>("SDL_GameControllerGetVendor"); product = F<DHP>("SDL_GameControllerGetProduct");
        index = F<DIP>("SDL_GameControllerGetPlayerIndex"); button = F<DBPI>("SDL_GameControllerGetButton");
        update = F<DV>("SDL_GameControllerUpdate"); close = F<DVP>("SDL_GameControllerClose");
        count2 = F<DI>("SDL_NumJoysticks"); isPad2 = F<DII>("SDL_IsGameController");
        open2 = F<DPI>("SDL_GameControllerOpen"); id2 = F<DII>("SDL_JoystickGetDeviceInstanceID");
        if (init2 == null || count2 == null || open2 == null || button == null) return false;
        return init2(0x2000) == 0;
    }
    static byte[] Bytes(IntPtr p) {
        if (p == IntPtr.Zero) return new byte[0];
        int n = 0;
        while (Marshal.ReadByte(p, n) != 0) n++;
        var b = new byte[n];
        Marshal.Copy(p, b, 0, n);
        return b;
    }
    // The controllers plugged in now (opened; the ones gone closed), in SDL's order, with their keys and A held.
    public KitPad[] List() {
        if (pump != null) pump();
        var now = new List<uint>();
        if (Version == 3) {
            int n; IntPtr ids = list3(out n);
            for (int i = 0; i < n; i++) {
                uint id = (uint)Marshal.ReadInt32(ids, 4 * i);
                if (isPad3 == null || isPad3(id) != 0) now.Add(id);
            }
            if (ids != IntPtr.Zero && free3 != null) free3(ids);
            foreach (uint id in now) if (!pads.ContainsKey(id)) pads[id] = open3(id);
        } else {
            int n = count2();
            for (int i = 0; i < n; i++) {
                if (isPad2 != null && isPad2(i) == 0) continue;
                uint id = (uint)(id2 != null ? id2(i) : i);
                now.Add(id);
                if (!pads.ContainsKey(id)) pads[id] = open2(i);
            }
        }
        foreach (uint id in new List<uint>(pads.Keys))
            if (!now.Contains(id)) { if (pads[id] != IntPtr.Zero && close != null) close(pads[id]); pads.Remove(id); }
        if (update != null) update();
        var outp = new List<KitPad>(); var bases = new List<ulong>();
        foreach (uint id in now) {
            IntPtr gc = pads[id];
            if (gc == IntPtr.Zero) continue;
            byte[] pb = path != null ? Bytes(path(gc)) : new byte[0];
            byte[] nb = name != null ? Bytes(name(gc)) : new byte[0];
            ushort ve = vendor != null ? vendor(gc) : (ushort)0, pr = product != null ? product(gc) : (ushort)0;
            bases.Add(Builder ? KitPads.BuilderBase(nb, ve, pr) : KitPads.Base(pb, nb, ve, pr, index != null ? index(gc) : -1));
            outp.Add(new KitPad { Id = id, Name = Encoding.UTF8.GetString(nb), HasPath = pb.Length > 0, A = button(gc, 0) != 0 || button(gc, 1) != 0 });
        }
        ulong[] keys = KitPads.Keys(bases.ToArray());
        for (int i = 0; i < keys.Length; i++) outp[i].Key = keys[i];
        return outp.ToArray();
    }
    public void Close() {
        foreach (IntPtr gc in pads.Values) if (gc != IntPtr.Zero && close != null) close(gc);
        pads.Clear();
        var quit = F<DVU>("SDL_QuitSubSystem");
        if (quit != null) quit(0x2000);
    }
}
'@
}

function Get-KitLocalPadText([uint64]$Key) { return ('{0:x16}' -f $Key) }

# The game folder whose SDL the launcher reads (the one the games load): v4 profile 1's game folder, else the 0.13 game's.
# Longshot 4: the folder of the SDL3.dll its builder loads (build_core pads.rs Sdl::load): beside the builder
# (Longshot.exe, the install's version folder) first, else the game's program folder.
function Get-KitLocalV4PadDir($Layout) {
    foreach ($d in @($Layout.Version, $Layout.GameDir)) {
        if ($d -and (Test-Path -LiteralPath (Join-Path $d 'SDL3.dll') -PathType Leaf)) { return $d }
    }
    return $Layout.GameDir
}

function Get-KitLocalPadDir([string]$Kit) {
    if ($script:KitLocalPadDir) { return $script:KitLocalPadDir }
    try {
        if (Test-KitLocalV4 $Kit) {
            $v4 = Get-KitV4Install
            if ($v4) { $l = Get-KitV4Layout $v4; if ($l -and $l.GameDir) { return (Get-KitLocalV4PadDir $l) } }
        }
    } catch { }
    return (Join-Path $Kit 'hookshot\game')
}

# This process's SDL (opened once; $null: no SDL dll there or it did not start: claim by order).
function Get-KitLocalPadSdl([string]$Kit) {
    if ($script:KitLocalPadSdlTried) { return $script:KitLocalPadSdl }
    $script:KitLocalPadSdlTried = $true
    $script:KitLocalPadSdl = $null
    try {
        Initialize-KitLocalPads
        # (Longshot 4: its builder's SDL3 (beside the builder, else in the game folder), the keys as the builder's pads give them to the game)
        $v4 = $false; try { $v4 = [bool](Test-KitLocalV4 $Kit) } catch { }
        $only = if ($v4) { 3 } elseif ("$env:HOS_SDL_VERSION" -eq '2') { 2 } else { 0 }
        $script:KitLocalPadSdl = [KitPadSdl]::Open((Get-KitLocalPadDir $Kit), $only)
        if ($script:KitLocalPadSdl) { $script:KitLocalPadSdl.Builder = $v4 }
    } catch { }
    return $script:KitLocalPadSdl
}

function Close-KitLocalPadSdl {
    if ($script:KitLocalPadSdl) { try { $script:KitLocalPadSdl.Close() } catch { } }
    $script:KitLocalPadSdl = $null; $script:KitLocalPadSdlTried = $false
}

# The controllers plugged in now: per pad @{ Key (hex); Name; A (held) }, in SDL's order; $null when they cannot be
# listed (claim by order). Tests: $script:KitLocalPadsFake ('none' = cannot list).
function Get-KitLocalPads([string]$Kit) {
    if ($null -ne $script:KitLocalPadsFake) { if ("$($script:KitLocalPadsFake)" -eq 'none') { return $null }; return , @($script:KitLocalPadsFake) }
    $sdl = Get-KitLocalPadSdl $Kit
    if (-not $sdl) { return $null }
    try { return , @($sdl.List() | ForEach-Object { @{ Key = (Get-KitLocalPadText $_.Key); Name = "$($_.Name)"; A = [bool]$_.A } }) } catch { return $null }
}

# The setup window's controller list for player $Player: @{ Items; Values; Index } from $Pads (Get-KitLocalPads's; $null:
# cannot list, controller 1-4 by number) and the saved value $Want (local_pads' entry). A saved controller the list does
# not show (a key not plugged in, a number past the controllers listed, an empty list) stays in the list as its own row,
# chosen: Start saves it as it was. (rc-0144-4, 12-20: the row fell back to "Press A or B" and Start saved local_pads
# 'keyboard,' over 'keyboard,1': player 2's controller lost.) Pure.
function Get-KitLocalPadItems([int]$Player, $Pads, [string]$Want) {
    $items = @('Press A or B on your controller'); $vals = @('')
    if ($Player -eq 1) { $items += 'Keyboard + mouse'; $vals += 'keyboard' }
    if ($null -ne $Pads) {
        $k = 0
        foreach ($pd in @($Pads)) { $k++; $items += "Controller ${k}: $(if ($pd.Name) { $pd.Name } else { 'controller' })"; $vals += "$($pd.Key)".ToLowerInvariant() }
    } else {
        foreach ($k in 1..4) { $items += "Controller $k (as plugged in)"; $vals += "$k" }
    }
    $w = "$Want".Trim().ToLowerInvariant()
    $at = [Array]::IndexOf([string[]]$vals, $w)
    if ($at -lt 0 -and $w -match '^[1-8]$' -and $null -ne $Pads -and [int]$w -le @($Pads).Count) { $at = [Array]::IndexOf([string[]]$vals, "$(@($Pads)[[int]$w - 1].Key)".ToLowerInvariant()) }
    if ($at -lt 0 -and ($w -match '^[1-8]$' -or $w -match '^[0-9a-f]{16}$')) {
        $items += $(if ($w -match '^[1-8]$') { "Controller $w (not plugged in now)" } else { 'Saved controller (not plugged in now)' }); $vals += $w
        $at = $vals.Count - 1
    }
    return @{ Items = $items; Values = $vals; Index = [Math]::Max(0, $at) }
}

# Each player's controller for this start (per player 1..$Players): 'keyboard' (player 1 only), a hex key, a number
# ('2': claim by order), or '' (none left). $Saved: local_pads; $Pads: Get-KitLocalPads's ($null: cannot list). A saved
# key that is plugged in and not another player's stays; the other players take the next plugged pad nobody has, in
# list order. With no list: a saved number stays; the others take the lowest number nobody has.
function Resolve-KitLocalPads([int]$Players, [string[]]$Saved, $Pads) {
    $out = @(); $taken = @{}
    $listed = $null
    if ($null -ne $Pads) { $listed = @(@($Pads) | ForEach-Object { "$($_.Key)".ToLowerInvariant() }) }
    for ($p = 1; $p -le $Players; $p++) {
        $s = if (@($Saved).Count -ge $p) { "$(@($Saved)[$p - 1])".Trim().ToLowerInvariant() } else { '' }
        $v = ''
        if ($s -eq 'keyboard' -and $p -eq 1) { $v = 'keyboard' }
        elseif ($s -match '^[1-8]$') {
            if ($null -eq $listed) { $v = $s } elseif ([int]$s -le $listed.Count) { $v = $listed[[int]$s - 1] }
        } elseif ($s -match '^[0-9a-f]{16}$' -and $null -ne $listed -and $listed -contains $s) { $v = $s }
        if ($v -and $v -ne 'keyboard' -and $taken[$v]) { $v = '' }
        if ($v -and $v -ne 'keyboard') { $taken[$v] = $true }
        $out += $v
    }
    for ($p = 1; $p -le $Players; $p++) {
        if ($out[$p - 1]) { continue }
        if ($null -eq $listed) {
            for ($k = 1; $k -le 8; $k++) { if (-not $taken["$k"]) { $out[$p - 1] = "$k"; $taken["$k"] = $true; break } }
        } else {
            foreach ($k in $listed) { if (-not $taken[$k]) { $out[$p - 1] = $k; $taken[$k] = $true; break } }
        }
    }
    return , $out
}

# The Problems of the players' controllers (none when they cannot be listed): a saved controller that is not plugged
# in, two players on one controller, a player with no controller left.
function Get-KitLocalPadProblems([int]$Players, [string[]]$Saved, $Pads) {
    if ($null -eq $Pads) { return @() }
    $listed = @(@($Pads) | ForEach-Object { "$($_.Key)".ToLowerInvariant() })
    $lines = @(); $seen = @{}
    for ($p = 1; $p -le $Players; $p++) {
        $s = if (@($Saved).Count -ge $p) { "$(@($Saved)[$p - 1])".Trim().ToLowerInvariant() } else { '' }
        if ($s -match '^[0-9a-f]{16}$') {
            if ($listed -notcontains $s) { $lines += "Player $p's controller is not plugged in." }
            elseif ($seen[$s]) { $lines += "Player $($seen[$s]) and player $p have the same controller." }
            else { $seen[$s] = $p }
        }
    }
    $r = Resolve-KitLocalPads $Players $Saved $Pads
    for ($p = 1; $p -le $Players; $p++) { if (-not $r[$p - 1]) { $lines += "Player $p has no controller." } }
    return $lines
}

# At a start: every player's LICHII_COOP_PAD (per player 1..$Players: a number, 0 = none (keyboard), -1 = as before).
# Nothing saved: -1 for all (the games number their controllers as before). A saved claim: every player's controller is
# held in the shared table (Resolve-KitLocalPads's keys) and its number given; the launcher stays in the table until
# Unlock-KitLocalPads (after the windows are placed). Claim by order (no list): the saved or next number.
# -Skip1: player 1 is not claimed (-1): game 1 already runs with its controllers open (v3 Add-KitLocalCoop).
# The table is assigned inside each branch: "$t = if ... { byte[] }" would unroll it into a new object[], and every
# Join/Take would then write a throwaway copy (each player got number 1: one controller drove every game).
function Lock-KitLocalPads([string]$Kit, [int]$Players, [switch]$Skip1) {
    $script:KitLocalPadHeld = $null
    $nums = @(1..$Players | ForEach-Object { -1 })
    $saved = @((Get-KitLocalChoice $Kit).Pads)
    if (-not @($saved | Where-Object { "$_".Trim() }).Count) { return $nums }
    $pads = Get-KitLocalPads $Kit
    $r = Resolve-KitLocalPads $Players $saved $pads
    $keys = @{}
    for ($p = $(if ($Skip1) { 2 } else { 1 }); $p -le $Players; $p++) {
        $v = "$($r[$p - 1])"
        if ($v -eq 'keyboard') { $nums[$p - 1] = 0 }
        elseif ($v -match '^[1-8]$') { $nums[$p - 1] = [int]$v }
        elseif ($v -match '^[0-9a-f]{16}$') { $keys[$p] = $v }
    }
    if ($keys.Count) {
        $t = $null
        try { Initialize-KitLocalPads; if ($script:KitLocalPadTable) { $t = & $script:KitLocalPadTable } else { $t = [KitPadShared]::Lock() } } catch { }
        $g = -1
        if ($t -and [KitPads]::Ready($t) -eq 0) { $g = [KitPads]::Join($t, [uint32]$PID, [Func[uint32, bool]] { param($x) [KitPadShared]::Alive($x) }) }
        if ($g -ge 0) {
            foreach ($p in @($keys.Keys | Sort-Object)) {
                $n = [KitPads]::Take($t, $g, [Convert]::ToUInt64($keys[$p], 16))
                if ($n -gt 0) { $nums[$p - 1] = $n }
            }
            $script:KitLocalPadHeld = @{ Slot = $g; Claims = $keys; Numbers = @($nums) }
        } else {
            Write-KitLocalLog $Kit @('Local co-op: the pad numbers table was busy or full: the controllers are numbered as before.')
        }
        if ($t -and -not $script:KitLocalPadTable) { [KitPadShared]::Unlock($t) }
    }
    Close-KitLocalPadSdl   # (the launcher's own SDL lets go of the controllers before the games open them)
    $said = for ($p = 1; $p -le $Players; $p++) { "player $p = $(switch ($nums[$p - 1]) { -1 { 'as before' } 0 { 'keyboard' } default { "pad $_" } })" }
    Write-KitLocalLog $Kit @("Local co-op: controllers: $($said -join ', ')")
    return $nums
}

# After the windows are placed: one line per held controller (a game holds it: yes / no; no = the game's key for that
# controller is not the launcher's, design N2), then the launcher leaves the table. $Seconds: how long it waits for the
# games to open their controllers.
function Unlock-KitLocalPads([string]$Kit, [int]$Seconds = 10) {
    $h = $script:KitLocalPadHeld
    $script:KitLocalPadHeld = $null
    if (-not $h) { return }
    $until = (Get-Date).AddSeconds($Seconds)
    $lines = @()
    while ($true) {
        $t = $null
        try { if ($script:KitLocalPadTable) { $t = & $script:KitLocalPadTable } else { $t = [KitPadShared]::Lock() } } catch { }
        if (-not $t) { break }
        $all = $true; $lines = @()
        foreach ($p in @($h.Claims.Keys | Sort-Object)) {
            $held = [KitPads]::HeldByOthers($t, [Convert]::ToUInt64($h.Claims[$p], 16), [uint32]$PID) -gt 0
            if (-not $held) { $all = $false }
            $lines += "Local co-op: player $p's controller (pad key $($h.Claims[$p]), number $($h.Numbers[$p - 1])): a game holds it: $(if ($held) { 'yes' } else { 'no' })"
        }
        if ($all -or (Get-Date) -ge $until) { [KitPads]::Leave($t, $h.Slot); if (-not $script:KitLocalPadTable) { [KitPadShared]::Unlock($t) }; break }
        if (-not $script:KitLocalPadTable) { [KitPadShared]::Unlock($t) }
        Start-Sleep -Milliseconds 500
    }
    try { [KitPadShared]::Close() } catch { }
    foreach ($l in $lines) { Write-Host $l }
    Write-KitLocalLog $Kit $lines
}
