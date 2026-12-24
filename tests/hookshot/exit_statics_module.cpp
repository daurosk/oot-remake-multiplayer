// SPDX-License-Identifier: GPL-3.0-or-later
// A stand-in for the co-op module (exit_statics_test.cpp loads it): one function-local static, made at its first use.
namespace {
bool g_gone = false;
struct Kept {
    Kept() {}
    ~Kept() { g_gone = true; }
};
}  // namespace

extern "C" __attribute__((visibility("default"))) void exit_statics_use() {
    static Kept kept;
}
extern "C" __attribute__((visibility("default"))) int exit_statics_gone() {
    return g_gone ? 1 : 0;
}
