/* SPDX-License-Identifier: GPL-3.0-or-later
   Windows: the process's end once the close work is done, with no DLL's detach run (oot-remake-multiplayer rows 1530,
   1562 and 1563).

   ExitProcess (and exit, _Exit, a return from main, which all end in it) ends the other threads, then calls every loaded
   DLL's DLL_PROCESS_DETACH. Some of those DLLs are not the game's: overlays and drivers' helpers put into the process
   (NVIDIA's NvTelemetryAPI64 / NvTelemetryBridge64 faulted there in three closes of two installs). A fault in one is a
   crash of the game's: a crash record, and the next start asks for a report, with everything saved long before.
   TerminateProcess runs no DLL's detach. host/windows_stop.c (the system ending the game) and the renderer's fatal end
   already end this way; with this file every other way out does.

   What the detach did for us: the C runtime wrote out its open streams (done here first, on a thread of its own and at
   most HOS_COOP_END_FLUSH_MS, as another thread may sit in a read with its stream locked), and the static destructors
   ran (none has work left: hookshot/src/coop_exit_thread.h).

   Host: hos_coop_process_end stands in for ExitProcess in every file that includes this one (after windows.h). Linux:
   nothing here, ExitProcess is host/posix/win32_posix.c's _exit, which runs no library's destructors either.

   The same file is in Longshot's host/ through our patch-v4 0083 and in our repository (hookshot/src): keep them equal
   (tools/hookshot/tests/test_process_end_v4.py checks it). Plain C, header only. */
#ifndef HOS_COOP_END_H
#define HOS_COOP_END_H
#ifdef _WIN32
#include <stdio.h>
#include <windows.h>

#define HOS_COOP_END_FLUSH_MS 1000

static inline DWORD WINAPI hos_coop_end_flush(LPVOID unused) {
    (void)unused;
    fflush(NULL);
    return 0;
}

__declspec(noreturn) static inline void hos_coop_process_end(UINT code) {
    const HANDLE flush = CreateThread(NULL, 0, hos_coop_end_flush, NULL, 0, NULL);
    if (flush) WaitForSingleObject(flush, HOS_COOP_END_FLUSH_MS);
    TerminateProcess(GetCurrentProcess(), code);
    ExitProcess(code);   /* (not reached: TerminateProcess of this process does not return) */
}

#ifdef HOS_COOP_END_FOR_EXITPROCESS   /* (the host's files: their ExitProcess calls from here on) */
#define ExitProcess(code) hos_coop_process_end(code)
#endif
#endif
#endif
