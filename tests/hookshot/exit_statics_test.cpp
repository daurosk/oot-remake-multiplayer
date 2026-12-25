// SPDX-License-Identifier: GPL-3.0-or-later
// Report 2416 (Linux): exit() called by a library while the game runs. As the bridge does: the module loaded, at_exit
// registered, then the module used; at_exit looks whether the module's static is still there.
//     exit_statics_test <module.so> <1 when it must be gone, else 0>
#include <cstdio>
#include <cstdlib>

#include <dlfcn.h>
#include <unistd.h>

namespace {
int (*g_gone)() = nullptr;
int g_want = 0;

void AtExit() {
    const int gone = g_gone();
    std::printf("the module's static at at_exit: %s\n", gone != 0 ? "destroyed" : "alive");
    std::fflush(stdout);
    ::_exit(gone == g_want ? 0 : 1);
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    void* const module = ::dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (module == nullptr) {
        std::fprintf(stderr, "%s\n", ::dlerror());
        return 2;
    }
    g_gone = reinterpret_cast<int (*)()>(::dlsym(module, "exit_statics_gone"));
    const auto use = reinterpret_cast<void (*)()>(::dlsym(module, "exit_statics_use"));
    if (g_gone == nullptr || use == nullptr) return 2;
    g_want = std::atoi(argv[2]);
    if (std::atexit(AtExit) != 0) return 2;
    use();
    std::exit(3);
}
