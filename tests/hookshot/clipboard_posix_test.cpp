// SPDX-License-Identifier: GPL-3.0-or-later
// CoopClipboard (hookshot/src/coop_clipboard_posix.h), the module's Linux clipboard, with stand-in
// wl-copy / wl-paste / xclip / xsel scripts on PATH that keep the text in a file. It is the one Linux reader:
// CoopFiles::ReadClipboard (the answer paste, the Join paste) is this.
#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <thread>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <optional>
#include <string>

#include <fcntl.h>
#include <unistd.h>

#include "coop_clipboard_posix.h"
#include "../test_temp.h"

namespace {

namespace fs = std::filesystem;

std::string Slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

void Script(const fs::path& p, const std::string& body) {
    {
        std::ofstream f(p, std::ios::binary);
        f << "#!/bin/sh\n" << body;
    }
    fs::permissions(p, fs::perms::owner_all);
}

std::string Get(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
}

void Put(const char* name, const std::string& value) {
    if (value.empty()) {
        unsetenv(name);
    } else {
        setenv(name, value.c_str(), 1);
    }
}

// A folder of stand-in tools, and PATH only that folder (plus the few programs the stand-ins use, linked in), so
// the runner's own wl-paste, xclip or xsel never answer; the desktop variables set as asked. Undone at the end.
struct Desktop {
    fs::path dir;
    std::string path, wayland, display;
    Desktop(const char* wayland_display, const char* x_display)
        : path(Get("PATH")), wayland(Get("WAYLAND_DISPLAY")), display(Get("DISPLAY")) {
        dir = ModTestDir("coop-clip-test");
        fs::create_directories(dir);
        const std::string clip = (dir / "clip.txt").string(), fds = (dir / "fds.txt").string();
        // (the copy tools also list their own open descriptors, to see that none of the game's came along)
        Script(dir / "wl-copy", "cat > '" + clip + "'\nls /proc/$$/fd > '" + fds + "'\n");
        Script(dir / "wl-paste", "[ \"$1\" = -n ] || exit 3\ncat '" + clip + "'\necho\n");
        Script(dir / "xclip",
               "[ \"$1 $2\" = '-selection clipboard' ] || exit 3\n"
               "if [ \"$3\" = -i ]; then cat > '" + clip + "'; ls /proc/$$/fd > '" + fds + "'; "
               "else cat '" + clip + "'; fi\n");
        for (const char* tool : {"cat", "ls", "timeout", "yes", "touch", "sleep"}) {
            for (const char* bin : {"/usr/bin/", "/bin/"}) {
                std::error_code ec;
                if (fs::exists(std::string(bin) + tool, ec)) {
                    fs::create_symlink(std::string(bin) + tool, dir / tool, ec);
                    break;
                }
            }
        }
        Put("PATH", dir.string());
        Put("WAYLAND_DISPLAY", wayland_display);
        Put("DISPLAY", x_display);
    }
    ~Desktop() {
        Put("PATH", path);
        Put("WAYLAND_DISPLAY", wayland);
        Put("DISPLAY", display);
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    std::string Clip() const { return Slurp(dir / "clip.txt"); }
    std::string Fds() const { return Slurp(dir / "fds.txt"); }
    void Remove(const char* tool) const { fs::remove(dir / tool); }
    void Tool(const char* tool, const std::string& body) const { Script(dir / tool, body); }
};

}  // namespace

TEST_CASE("Linux clipboard: Wayland's wl-copy and wl-paste") {
    Desktop d("wayland-0", "");
    CHECK(CoopClipboard::Copy("ABCD-EFGH-1234"));
    CHECK(d.Clip() == "ABCD-EFGH-1234");
    CHECK(CoopClipboard::Paste() == "ABCD-EFGH-1234");   // (wl-paste's line end dropped)
}

TEST_CASE("Linux clipboard: X11's xclip when there is no Wayland") {
    Desktop d("", ":7");
    CHECK(CoopClipboard::Copy("code with spaces and 'quotes'\n"));
    CHECK(d.Clip() == "code with spaces and 'quotes'\n");
    CHECK(CoopClipboard::Paste() == "code with spaces and 'quotes'");
}

TEST_CASE("Linux clipboard: no desktop, no tool: nothing, and the game goes on") {
    Desktop d("", "");
    CHECK_FALSE(CoopClipboard::Copy("x"));
    CHECK_FALSE(CoopClipboard::Paste().has_value());   // (nothing: "install wl-clipboard or xclip")
    CHECK(d.Clip().empty());
}

TEST_CASE("Linux clipboard: the tool gets none of the game's descriptors") {
    Desktop d("wayland-0", "");
    const int game_fd = open("/dev/null", O_RDONLY);   // (as a socket of the game: no O_CLOEXEC)
    REQUIRE(game_fd >= 0);
    REQUIRE(dup2(game_fd, 200) == 200);
    CHECK(CoopClipboard::Copy("x"));
    close(200);
    close(game_fd);
    std::istringstream fds(d.Fds());
    std::string fd;
    int count = 0;
    while (fds >> fd) {
        ++count;
        CHECK_MESSAGE(fd != "200", "the clipboard tool kept a descriptor of the game");
    }
    CHECK(count >= 3);   // (0, 1, 2 and the shell's own script)
}

TEST_CASE("Linux clipboard: a long paste is cut at kMaxPasteBytes, past the longest setting") {
    Desktop d("wayland-0", "");
    // Row 447: a ~700-character OOTRR settings string (and one of 30000, the cap) comes back whole (4096 before).
    REQUIRE(CoopClipboard::Copy(std::string(30000, 'a')));
    CHECK(CoopClipboard::Paste().value_or("").size() == 30000);
    REQUIRE(CoopClipboard::Copy(std::string(CoopClipboard::kMaxPasteBytes + 1000, 'a')));
    CHECK(CoopClipboard::Paste().value_or("").size() == CoopClipboard::kMaxPasteBytes);
}

TEST_CASE("Linux clipboard: an empty clipboard is empty, not 'no tool'") {
    Desktop d("wayland-0", "");
    d.Tool("wl-paste", "echo 'Nothing is copied' >&2\nexit 1\n");   // (as wl-paste and xclip do)
    const auto got = CoopClipboard::Paste();
    REQUIRE(got.has_value());
    CHECK(got->empty());
}

TEST_CASE("Linux clipboard: the tools in order: Wayland's first, then xclip, then xsel") {
    Desktop d("wayland-0", ":7");
    d.Tool("wl-paste", "printf wayland\n");
    d.Tool("xclip", "printf xclip\n");
    d.Tool("xsel", "[ \"$1 $2\" = '-b -o' ] || exit 3\nprintf xsel\n");
    CHECK(CoopClipboard::Paste() == "wayland");
    d.Remove("wl-paste");   // (a Wayland session without wl-clipboard: X11's tools through XWayland)
    CHECK(CoopClipboard::Paste() == "xclip");
    d.Remove("xclip");
    CHECK(CoopClipboard::Paste() == "xsel");
    d.Remove("xsel");
    CHECK_FALSE(CoopClipboard::Paste().has_value());
}

TEST_CASE("Linux clipboard: a tool that prints without end: 160 KiB read, kMaxPasteBytes kept") {
    Desktop d("wayland-0", "");
    d.Tool("wl-paste", "exec yes abcdefg\n");
    const auto got = CoopClipboard::Paste();
    REQUIRE(got.has_value());
    CHECK(got->size() == CoopClipboard::kMaxPasteBytes);
    CHECK(got->rfind("abcdefg\nabcdefg", 0) == 0);
}

TEST_CASE("Linux clipboard: the clipboard's text never reaches a shell") {
    Desktop d("", ":7");
    const fs::path marker = d.dir / "ran";
    const std::string evil = "$(touch '" + marker.string() + "')`touch '" + marker.string() + "'`; touch '" +
                             marker.string() + "' #\n";
    REQUIRE(CoopClipboard::Copy(evil));
    CHECK(d.Clip() == evil);
    CHECK(CoopClipboard::Paste() == evil.substr(0, evil.size() - 1));
    CHECK_FALSE(fs::exists(marker));
}

TEST_CASE("Linux clipboard: a paste on SDL's thread takes SDL's text first, then a tool's, then SDL's empty one") {
    int asked = 0;
    const auto tool = [&asked](std::optional<std::string> answer) {
        return [&asked, answer]() {
            ++asked;
            return answer;
        };
    };
    // SDL has text (Steam Deck Game Mode: no tool at all): that, and no tool is run
    CHECK(CoopClipboard::PickPaste(std::string("ABCD-EFGH"), tool(std::nullopt)) == "ABCD-EFGH");
    CHECK(asked == 0);
    // SDL's "" is empty or unreadable: a tool's answer wins, else the empty clipboard stands
    CHECK(CoopClipboard::PickPaste(std::string(), tool(std::string("from wl-paste"))) == "from wl-paste");
    CHECK(CoopClipboard::PickPaste(std::string(), tool(std::nullopt)) == "");
    // not on SDL's thread, or no SDL: the tools alone; nothing only when neither can read
    CHECK(CoopClipboard::PickPaste(std::nullopt, tool(std::string("from xclip"))) == "from xclip");
    CHECK_FALSE(CoopClipboard::PickPaste(std::nullopt, tool(std::nullopt)).has_value());
    CHECK(asked == 4);
}

TEST_CASE("Linux clipboard: without the game's SDL, SDL's thread pastes through the tools as before") {
    CHECK(CoopClipboard::GameSdl("SDL_GetClipboardText") == nullptr);   // (the tests load no SDL)
    Desktop d("wayland-7", "");
    CHECK(CoopClipboard::Copy("ABCD-EFGH-5678"));
    const CoopClipboard::OnSdlThread sdl_thread;
    CHECK(CoopClipboard::Paste() == "ABCD-EFGH-5678");
    {
        const CoopClipboard::OnSdlThread nested;
    }
    d.Remove("wl-paste");
    d.Remove("xclip");
    CHECK_FALSE(CoopClipboard::Paste().has_value());   // (said in the tab: "no clipboard tool ... press Ctrl+V")
}

namespace {

// Take(ticket), asked until the job is done (5 s at most).
std::optional<CoopClipboard::Done> Wait(std::uint64_t ticket) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < until) {
        if (auto d = CoopClipboard::Take(ticket)) {
            return d;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return std::nullopt;
}

}  // namespace

TEST_CASE("Linux clipboard: CopyLater and PasteLater do not wait for a slow tool (the game's frames go on)") {
    Desktop d("wayland-0", "");
    const std::string clip = (d.dir / "clip.txt").string();
    // (as a tool that waits under Steam Deck Game Mode: until the file `go` is there, made below once CopyLater is back.
    // A CopyLater that waited for the tool would find it stopped at the module's deadline, and nothing copied.)
    const std::string go = (d.dir / "go").string();
    d.Tool("wl-copy", "while [ ! -e '" + go + "' ]; do sleep 0.05; done\ncat > '" + clip + "'\n");
    const std::uint64_t copy = CoopClipboard::CopyLater("ABCD-EFGH-1234");
    CHECK_FALSE(CoopClipboard::Take(copy).has_value());   // (still running)
    std::ofstream(go) << "go";
    const auto copied = Wait(copy);
    REQUIRE(copied.has_value());
    CHECK(copied->ok);
    CHECK(d.Clip() == "ABCD-EFGH-1234");
    CHECK_FALSE(CoopClipboard::Take(copy).has_value());   // (taken once, then forgotten)

    const std::uint64_t paste = CoopClipboard::PasteLater();
    const auto pasted = Wait(paste);
    REQUIRE(pasted.has_value());
    CHECK(pasted->ok);
    CHECK(pasted->text == "ABCD-EFGH-1234");   // (trimmed as Paste)
}

TEST_CASE("Linux clipboard: later jobs run in order, a copy nobody asks about is not kept, no tool fails") {
    Desktop d("wayland-0", "");
    const std::uint64_t first = CoopClipboard::CopyLater("first", false);
    const std::uint64_t then = CoopClipboard::PasteLater();
    const auto pasted = Wait(then);
    REQUIRE(pasted.has_value());
    CHECK(pasted->text == "first");
    CHECK_FALSE(CoopClipboard::Take(first).has_value());

    Desktop none("", "");
    const auto failed = Wait(CoopClipboard::CopyLater("x"));
    REQUIRE(failed.has_value());
    CHECK_FALSE(failed->ok);
    const auto nothing = Wait(CoopClipboard::PasteLater());
    REQUIRE(nothing.has_value());
    CHECK_FALSE(nothing->text.has_value());
}

TEST_CASE("Linux clipboard: PasteNow reads only SDL's clipboard, and only on SDL's thread") {
    Desktop d("wayland-0", "");
    REQUIRE(CoopClipboard::Copy("TOOLTEXT"));
    CHECK_FALSE(CoopClipboard::PasteNow().has_value());   // (not SDL's thread: never a tool here)
}

TEST_CASE("Linux clipboard: a tool that hangs (no timeout program) is killed, and later jobs still run") {
    Desktop d("wayland-0", "");
    d.Remove("timeout");   // (as a system without coreutils' timeout: only the module's own deadline is left)
    const std::string clip = (d.dir / "clip.txt").string();
    d.Tool("wl-copy", "sleep 30\n");
    const auto start = std::chrono::steady_clock::now();
    CHECK_FALSE(CoopClipboard::Copy("never"));
    const auto took = std::chrono::steady_clock::now() - start;
    CHECK(took >= std::chrono::milliseconds(2500));
    CHECK(took < std::chrono::seconds(6));

    d.Tool("wl-paste", "sleep 30\n");
    const auto hung = Wait(CoopClipboard::PasteLater());   // (Wait: 5 s at most; the deadline is 3 s)
    REQUIRE(hung.has_value());
    CHECK(hung->text == "");   // (the tool ran and was stopped: believed, as a failed tool's output)

    d.Tool("wl-copy", "cat > '" + clip + "'\n");
    const auto copied = Wait(CoopClipboard::CopyLater("after"));
    REQUIRE(copied.has_value());
    CHECK(copied->ok);
    CHECK(d.Clip() == "after");
}

namespace {

// A stand-in for the game's SDL_SetClipboardText (SetSdlCopyForTest): what it got and on which thread.
std::string g_sdl_clip;
int g_sdl_calls = 0;
bool g_sdl_takes = true;
std::thread::id g_sdl_on;
std::uint64_t g_take_during = 0;          // (a ticket the fake SDL asks Take for while it copies: the page's Tick)
bool g_taken_during = false;
std::optional<bool> FakeSdlCopy(const std::string& text) {
    ++g_sdl_calls;
    g_sdl_on = std::this_thread::get_id();
    if (g_take_during != 0) {
        g_taken_during = CoopClipboard::Take(g_take_during).has_value();
    }
    if (g_sdl_takes) {
        g_sdl_clip = text;
    }
    return g_sdl_takes;
}
struct FakeSdl {
    FakeSdl() {
        g_sdl_clip.clear();
        g_sdl_calls = 0;
        g_sdl_takes = true;
        g_take_during = 0;
        g_taken_during = false;
        CoopClipboard::SetSdlCopyForTest(FakeSdlCopy);
    }
    ~FakeSdl() {
        CoopClipboard::SetSdlCopyForTest(nullptr);
        g_take_during = 0;
    }
};

// The jobs before it are done (they run in order): a paste asked after them, waited for.
void JobsDone() {
    REQUIRE(Wait(CoopClipboard::PasteLater()).has_value());
}

}  // namespace

TEST_CASE("Linux clipboard: a copy on SDL's thread takes SDL's clipboard at once, and no tool runs") {
    Desktop d("wayland-0", "");
    const FakeSdl sdl;
    const CoopClipboard::OnSdlThread sdl_thread;
    const auto done = CoopClipboard::Take(CoopClipboard::CopyLater("ABCD-EFGH@relay"));
    REQUIRE(done.has_value());   // (at once: no job)
    CHECK(done->ok);
    CHECK(std::string(done->way) == "SDL's clipboard");
    CHECK(g_sdl_clip == "ABCD-EFGH@relay");
    JobsDone();
    CHECK(d.Clip() == "");   // (wl-copy never ran)
    CHECK(CoopClipboard::Copy("SYNC"));
    CHECK(g_sdl_clip == "SYNC");
    CHECK(d.Clip() == "");
}

TEST_CASE("Linux clipboard: SDL refuses on its thread: the tools take it") {
    Desktop d("wayland-0", "");
    const FakeSdl sdl;
    g_sdl_takes = false;
    const CoopClipboard::OnSdlThread sdl_thread;
    const auto done = Wait(CoopClipboard::CopyLater("TOOL-COPY"));
    REQUIRE(done.has_value());
    CHECK(done->ok);
    CHECK(std::string(done->way) == "a clipboard tool");
    CHECK(d.Clip() == "TOOL-COPY");
    CHECK(g_sdl_calls == 1);   // (not asked again later)
}

TEST_CASE("Linux clipboard: a copy off SDL's thread that a tool takes never waits for SDL") {
    Desktop d("wayland-0", "");
    const FakeSdl sdl;
    const auto done = Wait(CoopClipboard::CopyLater("WL-COPY"));
    REQUIRE(done.has_value());
    CHECK(done->ok);
    CHECK(std::string(done->way) == "a clipboard tool");
    CHECK(d.Clip() == "WL-COPY");
    const CoopClipboard::OnSdlThread sdl_thread;
    CoopClipboard::SdlTurn();
    CHECK(g_sdl_calls == 0);
}

TEST_CASE("Linux clipboard: no tool: a copy off SDL's thread is kept and done on SDL's thread's next turn") {
    Desktop d("", "");   // (no desktop for the tools: as Steam Deck Game Mode or none installed)
    const FakeSdl sdl;
    const std::uint64_t ticket = CoopClipboard::CopyLater("KEPT-CODE");
    JobsDone();
    CHECK_FALSE(CoopClipboard::Take(ticket).has_value());   // (the tools failed: waits for SDL's thread)
    CoopClipboard::SdlTurn();                                // (not SDL's thread: nothing)
    CHECK(g_sdl_calls == 0);
    std::thread::id window;
    std::thread([&window] {   // (the window's thread, as hos_coop_key's)
        window = std::this_thread::get_id();
        const CoopClipboard::OnSdlThread sdl_thread;
        CoopClipboard::SdlTurn();
    }).join();
    CHECK(g_sdl_calls == 1);
    CHECK(g_sdl_on == window);
    CHECK(g_sdl_clip == "KEPT-CODE");
    const auto done = CoopClipboard::Take(ticket);
    REQUIRE(done.has_value());
    CHECK(done->ok);
    CHECK(std::string(done->way) == "SDL's clipboard");
    CHECK_FALSE(CoopClipboard::Take(ticket).has_value());   // (given once)
}

TEST_CASE("Linux clipboard: a newer copy drops an older kept one (an old code never goes over a new one)") {
    Desktop d("", "");
    const FakeSdl sdl;
    const std::uint64_t old_one = CoopClipboard::CopyLater("OLD");
    JobsDone();
    const std::uint64_t new_one = CoopClipboard::CopyLater("NEW");
    const auto dropped = CoopClipboard::Take(old_one);
    REQUIRE(dropped.has_value());
    CHECK_FALSE(dropped->ok);
    JobsDone();
    const CoopClipboard::OnSdlThread sdl_thread;
    CoopClipboard::SdlTurn();
    CHECK(g_sdl_calls == 1);
    CHECK(g_sdl_clip == "NEW");
    const auto done = CoopClipboard::Take(new_one);
    REQUIRE(done.has_value());
    CHECK(done->ok);
}

TEST_CASE("Linux clipboard: no tool and SDL refuses: the copy fails (the page says why)") {
    Desktop d("", "");
    const FakeSdl sdl;
    g_sdl_takes = false;
    const std::uint64_t ticket = CoopClipboard::CopyLater("NOWHERE");
    JobsDone();
    const CoopClipboard::OnSdlThread sdl_thread;
    CoopClipboard::SdlTurn();
    const auto done = CoopClipboard::Take(ticket);
    REQUIRE(done.has_value());
    CHECK_FALSE(done->ok);
    CHECK(std::string(done->way).empty());
}

TEST_CASE("Linux clipboard: a Take while SDL's thread copies a kept copy waits for SDL's result, never the tools' fail") {
    Desktop d("", "");
    const FakeSdl sdl;
    const std::uint64_t ticket = CoopClipboard::CopyLater("BUSY-CODE");
    JobsDone();
    g_take_during = ticket;
    std::thread([] {
        const CoopClipboard::OnSdlThread sdl_thread;
        CoopClipboard::SdlTurn();
    }).join();
    CHECK(g_sdl_calls == 1);
    CHECK_FALSE(g_taken_during);   // (asked mid-copy: nothing yet)
    const auto done = CoopClipboard::Take(ticket);
    REQUIRE(done.has_value());
    CHECK(done->ok);
    CHECK(std::string(done->way) == "SDL's clipboard");
}

TEST_CASE("Linux clipboard: no key: a kept copy gets SDL's turn from the window loop's main-thread call (auto-642ed57c)") {
    Desktop d("", "");   // (no tool: Steam Deck Game Mode; a pad player in Longshot's menu gives the module no key)
    const FakeSdl sdl;
    const std::uint64_t ticket = CoopClipboard::CopyLater("PAD-CODE");
    JobsDone();
    std::thread([] { CoopClipboard::MainThreadTurn(); }).join();   // (another thread: no turn)
    CHECK(g_sdl_calls == 0);
    CHECK_FALSE(CoopClipboard::Take(ticket).has_value());
    CoopClipboard::MainThreadTurn();   // (the test's main thread, as Longshot's window loop is the process's)
    CHECK(g_sdl_calls == 1);
    CHECK(g_sdl_clip == "PAD-CODE");
    const auto done = CoopClipboard::Take(ticket);
    REQUIRE(done.has_value());
    CHECK(done->ok);
    CHECK(std::string(done->way) == "SDL's clipboard");
    CHECK(done->why.empty());
    CoopClipboard::MainThreadTurn();   // (none kept now: SDL is not asked again)
    CHECK(g_sdl_calls == 1);
}

TEST_CASE("Linux clipboard: a failed copy says why: no tool and no SDL") {
    Desktop d("", "");
    const auto done = Wait(CoopClipboard::CopyLater("NO-WAY"));   // (no FakeSdl: the test has no SDL loaded)
    REQUIRE(done.has_value());
    CHECK_FALSE(done->ok);
    CHECK(done->why.find("no clipboard tool (wl-copy, xclip or xsel)") != std::string::npos);
    CHECK(done->why.find("no SDL found") != std::string::npos);
}

TEST_CASE("Linux clipboard: a failed copy says why: no tool and SDL refused on its turn") {
    Desktop d("", "");
    const FakeSdl sdl;
    g_sdl_takes = false;
    const std::uint64_t ticket = CoopClipboard::CopyLater("REFUSED");
    JobsDone();
    CoopClipboard::MainThreadTurn();
    const auto done = CoopClipboard::Take(ticket);
    REQUIRE(done.has_value());
    CHECK_FALSE(done->ok);
    CHECK(done->why == "no clipboard tool (wl-copy, xclip or xsel) for this desktop; SDL refused");
}

TEST_CASE("Linux clipboard: a failed copy says why: SDL refused on its thread, then no tool") {
    Desktop d("", "");
    const FakeSdl sdl;
    g_sdl_takes = false;
    const CoopClipboard::OnSdlThread sdl_thread;
    const auto done = Wait(CoopClipboard::CopyLater("REFUSED-HERE"));
    REQUIRE(done.has_value());
    CHECK_FALSE(done->ok);
    CHECK(done->why == "no clipboard tool (wl-copy, xclip or xsel) for this desktop; SDL refused");
}

TEST_CASE("Linux clipboard: a kept copy a newer one drops says so") {
    Desktop d("", "");
    const FakeSdl sdl;
    const std::uint64_t old_one = CoopClipboard::CopyLater("OLD-WHY");
    JobsDone();
    const std::uint64_t new_one = CoopClipboard::CopyLater("NEW-WHY");
    const auto dropped = CoopClipboard::Take(old_one);
    REQUIRE(dropped.has_value());
    CHECK_FALSE(dropped->ok);
    CHECK(dropped->why.find("a newer copy was asked first") != std::string::npos);
    JobsDone();
    CoopClipboard::MainThreadTurn();
    const auto done = CoopClipboard::Take(new_one);
    REQUIRE(done.has_value());
    CHECK(done->ok);
}
