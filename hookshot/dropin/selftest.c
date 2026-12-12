// SPDX-License-Identifier: GPL-3.0-or-later
/* Offline check of the drop-in's symbol reader and prologue decoder on a longshot.exe FILE (the game is not run).
   Usage: selftest.exe <longshot.exe> ; prints each wanted symbol's RVA and whether its prologue is a known shape.
   Exit 0 = every symbol found and every lifted target hookable.
   Usage: selftest.exe --symbols-only <longshot.exe> : the stock-exe check (no game, no hook): lists which of the symbols co-op
   wants (f_83b6e300, hos_guest_base, the 31 wrap targets of hookshot/patches-v4/0014 by their f_ names) the exe's COFF symbol
   table has, with the first bytes and prologue shape of each found one. Exit 0 = all found, 2 = some missing (listed),
   3 = no symbol table (stripped), 64 = usage / unreadable file. */
#include "dropin.c"

/* hookshot/patches-v4/0014-coop-v4-world-wraps.patch: every `builds.e0f3ccfa = { fn = "f_..." }` target */
static const char *const WRAP_TARGETS[] = {
    "f_80bb9980",
    "f_80f0e640",
    "f_80d9a820",
    "f_806933b0",
    "f_800e08f0",
    "f_80460630",
    "f_832f8690",
    "f_832e1db0",
    "f_832e2080",
    "f_832dbce0",
    "f_82743f80",
    "f_80459520",
    "f_8078a460",
    "f_8379a990",
    "f_82ed1ed0",
    "f_82ed2a40",
    "f_82ed26b0",
    "f_8303ac50",
    "f_80226d80",
    "f_80c7aa20",
    "f_80125f60",
    "f_827f3640",
    "f_809552f0",
    "f_82e16c80",
    "f_827df960",
    "f_830350a0",
    "f_800c6740",
    "f_800c66a0",
    "f_80e759b0",
    "f_8096ba80",
    "f_80487340"};

static int symbols_only(const wchar_t *exe) {
    HANDLE f = CreateFileW(exe, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    IMAGE_DOS_HEADER dos; IMAGE_NT_HEADERS64 nt;
    if (f == INVALID_HANDLE_VALUE || !read_at(f, 0, &dos, sizeof dos) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        !read_at(f, dos.e_lfanew, &nt, sizeof nt) || nt.Signature != IMAGE_NT_SIGNATURE) {
        printf("UNREADABLE not a PE file\n"); return 64;
    }
    if (nt.FileHeader.PointerToSymbolTable == 0 || nt.FileHeader.NumberOfSymbols == 0) {
        CloseHandle(f); printf("NO-SYMBOL-TABLE the exe is stripped\n"); return 3;
    }
    enum { NW = 2 + sizeof WRAP_TARGETS / sizeof WRAP_TARGETS[0] };
    Want want[NW] = {{"f_83b6e300"}, {"hos_guest_base"}};
    for (int i = 2; i < NW; i++) want[i].name = WRAP_TARGETS[i - 2];
    g_log = stdout;
    find_symbols(exe, want, NW);
    IMAGE_SECTION_HEADER sec[32];
    DWORD nsec = nt.FileHeader.NumberOfSections < 32 ? nt.FileHeader.NumberOfSections : 32;
    read_at(f, dos.e_lfanew + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) + nt.FileHeader.SizeOfOptionalHeader, sec,
            nsec * sizeof sec[0]);
    int missing = 0;
    for (int w = 0; w < NW; w++) {
        if (!want[w].found) { printf("MISSING %s\n", want[w].name); missing++; continue; }
        uint8_t b[16] = {0};
        for (DWORD s = 0; s < nsec; s++)
            if (want[w].rva >= sec[s].VirtualAddress && want[w].rva < sec[s].VirtualAddress + sec[s].Misc.VirtualSize)
                read_at(f, sec[s].PointerToRawData + (want[w].rva - sec[s].VirtualAddress), b, 16);
        printf("FOUND %-16s rva %#010x first %02x%02x%02x%02x%02x%02x%02x%02x  prologue %s\n", want[w].name, want[w].rva,
               b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], prologue_len(b) ? "known shape" : "unknown shape");
    }
    CloseHandle(f);
    printf("SYMBOLS %d of %d found: %s\n", NW - missing, NW, missing ? "MISSING" : "ALL");
    return missing ? 2 : 0;
}

int main(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "--symbols-only")) {
        if (argc < 3) return 64;
        wchar_t x[MAX_PATH];
        MultiByteToWideChar(CP_UTF8, 0, argv[2], -1, x, MAX_PATH);
        return symbols_only(x);
    }
    if (argc < 2) return 64;
    g_log = stdout;
    wchar_t exe[MAX_PATH];
    MultiByteToWideChar(CP_UTF8, 0, argv[1], -1, exe, MAX_PATH);
    /* the frame function and every guest function a 0005-layer wrap or an entry-converted hook would use */
    Want want[] = {{"f_83b6e300"}, {"hos_guest_base"}, {"hos_log"}, {"a64_lookup"}, {"hos_oot_menu_tick"},
                   {"hos_oot_free_view"}, {"hos_mouse_camera"}, {"f_80392a70"}, {"f_800c6490"}, {"f_804bd8c0"},
                   {"f_80606760"}, {"f_83426d70"}, {"f_834267d0"}, {"f_834267a0"}, {"f_82771790"}, {"f_82deee60"},
                   {"f_804d8240"}};
    int nwant = sizeof want / sizeof want[0];
    int all = find_symbols(exe, want, nwant);
    HANDLE f = CreateFileW(exe, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    IMAGE_DOS_HEADER dos; IMAGE_NT_HEADERS64 nt;
    read_at(f, 0, &dos, sizeof dos); read_at(f, dos.e_lfanew, &nt, sizeof nt);
    IMAGE_SECTION_HEADER sec[32];
    DWORD nsec = nt.FileHeader.NumberOfSections < 32 ? nt.FileHeader.NumberOfSections : 32;
    read_at(f, dos.e_lfanew + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) + nt.FileHeader.SizeOfOptionalHeader, sec,
            nsec * sizeof sec[0]);
    int bad = 0;
    for (int w = 0; w < nwant; w++) {
        if (!want[w].found) { printf("MISSING %s\n", want[w].name); bad++; continue; }
        uint8_t b[16] = {0};
        for (DWORD s = 0; s < nsec; s++)
            if (want[w].rva >= sec[s].VirtualAddress && want[w].rva < sec[s].VirtualAddress + sec[s].Misc.VirtualSize)
                read_at(f, sec[s].PointerToRawData + (want[w].rva - sec[s].VirtualAddress), b, 16);
        int len = prologue_len(b);
        int lifted = want[w].name[0] == 'f' && want[w].name[1] == '_';
        printf("%-20s rva %#010x first %02x%02x%02x%02x%02x%02x%02x%02x  hook %s\n", want[w].name, want[w].rva,
               b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], len ? "OK" : "NO (unknown shape)");
        if (lifted && !len) bad++;
    }
    CloseHandle(f);
    printf("%s\n", all && !bad ? "SELFTEST PASS" : "SELFTEST FAIL");
    return all && !bad ? 0 : 1;
}
