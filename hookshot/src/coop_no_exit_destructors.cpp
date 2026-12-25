// SPDX-License-Identifier: GPL-3.0-or-later
// Linux only: the module's static objects are never destroyed (a __cxa_atexit of its own, which keeps no destructor).
//
// Why (report 2416): Longshot's own close ends in _exit, which runs no destructors. But a library in the process can call
// exit(): libX11 does when the window server goes (its I/O error handler; seen in Steam's Game Mode). exit() runs what
// was registered last first, on one thread, while every other thread of the game still runs. The module's function-local
// statics are made while the game plays, so after the bridge's atexit(at_exit): they were destroyed before hos_coop_stop
// ran and under the game's frames, which then used freed maps and strings (freed twice, or written into another block).
// Every compiler-made registration, and atexit() from a library linked into the module, comes here instead of glibc:
// the module is never unloaded (the bridge has no dlclose), so nothing needs them.
//
// Hidden (and local by exports.map): only the module's own calls; the game's and other libraries' go to glibc as before.
// thread_local objects are not touched (__cxa_thread_atexit).
extern "C" __attribute__((visibility("hidden"), used)) int __cxa_atexit(void (*destroy)(void*), void* object,
                                                                        void* library);

extern "C" int __cxa_atexit(void (*)(void*), void*, void*) {
    return 0;
}
