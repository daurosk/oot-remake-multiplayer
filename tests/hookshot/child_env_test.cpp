// SPDX-License-Identifier: GPL-3.0-or-later
// The module's helper environment on Linux (hookshot/src/coop_child_env.h, fix-linux-child-env-steam-0152, row 2098):
// Steam's LD_PRELOAD, its runtime folders in LD_LIBRARY_PATH and PYTHON* never reach a helper; the rest is kept; the
// loader's LD_PRELOAD notice is said as a note, not as an ERROR.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

#include "coop_child_env.h"

namespace {

bool Has(const std::vector<std::string>& v, const std::string& e) {
    return std::find(v.begin(), v.end(), e) != v.end();
}

bool HasName(const std::vector<std::string>& v, const std::string& name) {
    return std::any_of(v.begin(), v.end(), [&](const std::string& e) { return e.rfind(name + "=", 0) == 0; });
}

}  // namespace

TEST_CASE("child env: Steam's LD_PRELOAD, runtime folders and PYTHON* are dropped, the rest kept in order") {
    const std::vector<std::string> base{
        "PATH=/usr/bin:/bin",
        "LD_PRELOAD=/home/u/.local/share/Steam/ubuntu12_32/gameoverlayrenderer.so:/home/u/.local/share/Steam/ubuntu12_64/gameoverlayrenderer.so",
        "HOME=/home/u",
        "LD_LIBRARY_PATH=/home/u/.local/share/Steam/ubuntu12_32/steam-runtime/usr/lib/x86_64-linux-gnu::/opt/mine/lib:/var/home/u/.local/share/Steam/steamrt64/lib",
        "PYTHONHOME=/x",
        "PYTHONPATH=/y",
        "XDG_RUNTIME_DIR=/run/user/1000",
        "WAYLAND_DISPLAY=wayland-0",
        "DISPLAY=:0",
        "DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus",
        "SteamAppId=0",
        "NOTPYTHON=1"};
    const std::vector<std::string> out = CoopChildEnv::Clean(base);
    CHECK_FALSE(HasName(out, "LD_PRELOAD"));
    CHECK_FALSE(HasName(out, "PYTHONHOME"));
    CHECK_FALSE(HasName(out, "PYTHONPATH"));
    CHECK(Has(out, "LD_LIBRARY_PATH=/opt/mine/lib"));
    const std::vector<std::string> kept{"PATH=/usr/bin:/bin", "HOME=/home/u", "LD_LIBRARY_PATH=/opt/mine/lib",
                                        "XDG_RUNTIME_DIR=/run/user/1000", "WAYLAND_DISPLAY=wayland-0", "DISPLAY=:0",
                                        "DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus", "SteamAppId=0",
                                        "NOTPYTHON=1"};
    CHECK(out == kept);
}

TEST_CASE("child env: an LD_LIBRARY_PATH of Steam's folders alone is gone, a start outside Steam is unchanged") {
    CHECK(CoopChildEnv::Clean({"LD_LIBRARY_PATH=/usr/lib/pressure-vessel/overrides/lib:/home/u/.steam/root/lib"}).empty());
    const std::vector<std::string> plain{"PATH=/usr/bin", "HOME=/home/u", "LD_LIBRARY_PATH=/opt/a:/opt/b", "LANG=C.UTF-8"};
    CHECK(CoopChildEnv::Clean(plain) == plain);
    CHECK(CoopChildEnv::SteamRuntimeDir("/var/home/u/.local/share/Steam/steamrt32"));
    CHECK_FALSE(CoopChildEnv::SteamRuntimeDir("/usr/lib/x86_64-linux-gnu"));
}

TEST_CASE("child env: the loader's LD_PRELOAD notice is a note, the tool's own lines stay as they are") {
    const std::string notice =
        "ERROR: ld.so: object '/var/home/u/.local/share/Steam/steamrt32/gameoverlayrenderer.so' from LD_PRELOAD cannot "
        "be preloaded (wrong ELF class: ELFCLASS32): ignored.";
    const std::string note = CoopChildEnv::LoaderNote(notice);
    CHECK(note.rfind("ld.so note (not an error): object '/var/home/u/", 0) == 0);
    CHECK(note.find("ERROR") == std::string::npos);
    CHECK(CoopChildEnv::LoaderNote("ERROR: merge_tables: Pack/Actor missing") == "ERROR: merge_tables: Pack/Actor missing");
    CHECK(CoopChildEnv::LoaderNote("ERROR: ld.so: something else") == "ERROR: ld.so: something else");
}

#ifndef _WIN32
TEST_CASE("child env: FromEnviron reads this process's environment, cleaned") {
    setenv("LD_PRELOAD", "/nonexistent/x.so", 1);
    setenv("PYTHONHOME", "/nonexistent", 1);
    setenv("COOP_CHILD_ENV_TEST", "kept", 1);
    const std::vector<std::string> out = CoopChildEnv::FromEnviron();
    unsetenv("LD_PRELOAD");
    unsetenv("PYTHONHOME");
    unsetenv("COOP_CHILD_ENV_TEST");
    CHECK_FALSE(HasName(out, "LD_PRELOAD"));
    CHECK_FALSE(HasName(out, "PYTHONHOME"));
    CHECK(Has(out, "COOP_CHILD_ENV_TEST=kept"));
}
#endif
