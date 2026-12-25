// SPDX-License-Identifier: GPL-3.0-or-later
// The Squadala window's link to the module (hookshot/src/coop_ui_ipc_codec.h, coop_ui_ipc.h; design-longshot4-ui
// section 1): frames, the session's messages against a fake menu, the window answered while the game's thread is
// stalled, and the real endpoint (pipe / unix socket) in process.
#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "coop_menu_handoff.h"
#include "coop_mod_json.h"
#include "coop_ui_ipc.h"
#include "coop_ui_ipc_codec.h"
#include "coop_ui_restart.h"
#include "hos_coop_restart.h"
#include "../test_temp.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cstdlib>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

using namespace CoopUiIpc;

namespace {

// Every frame waiting in the outbox, parsed.
std::vector<CoopModJson::Value> Drain(Outbox& out) {
    std::vector<CoopModJson::Value> got;
    while (!out.Empty()) {
        FrameReader r;
        const std::string f = out.Pop();
        REQUIRE(r.Feed(f.data(), f.size()));
        const auto text = r.Next();
        REQUIRE(text.has_value());
        auto v = CoopModJson::Parse(*text);
        REQUIRE(v.has_value());
        got.push_back(std::move(*v));
    }
    return got;
}

std::string T(const CoopModJson::Value& v) {
    return v.Text("t").value_or("");
}

// A menu of two tabs whose pages the test sets; every call recorded.
struct FakeMenu {
    std::vector<std::string> names{"Multiplayer", "Mods"};
    std::vector<HosCoopMenuRow> rows;
    std::string row_name = "Your name";
    std::string help = "A paragraph.";
    int selected = 0;
    int typing = 0;
    int back_taken = 1;
    std::vector<std::vector<int>> inputs;   // {tab, event, arg, arg2}
    std::vector<int> wants;
    std::vector<std::uint32_t> text;
    int text_row = -1;
    // The picture: none (0), flat shapes (1) or live (2); the window the module was given at each ask.
    int picture = 0;
    std::vector<HosCoopMenuShape> shapes;
    std::vector<std::vector<float>> windows;   // {x0, y0, x1, y1, aspect}
    int picture_asks = 0;
    CoopUiIpc::RestartAsk ask{true, "Restart the game now?"};
    std::vector<int> restarts;   // 1 yes, 0 no

    MenuCalls Bind() {
        MenuCalls m;
        m.tabs = [this] { return static_cast<int>(names.size()); };
        m.tab_name = [this](int tab) { return names[static_cast<std::size_t>(tab)].c_str(); };
        m.page = [this](int, HosCoopMenuPage* out) {
            rows.assign(2, HosCoopMenuRow{});
            rows[0].name = row_name.c_str();
            rows[0].value = "dauro";
            rows[0].kind = HOS_COOP_MENU_ACTION;
            rows[1].name = "Players";
            rows[1].value = "4";
            rows[1].kind = HOS_COOP_MENU_CHOICE;
            rows[1].left = 1;
            out->rows_n = 2;
            out->rows = rows.data();
            out->selected = selected;
            out->typing = typing;
            out->help_title = "Multiplayer";
            out->help = help.c_str();
            out->hint = nullptr;
            return 1;
        };
        m.input = [this](int tab, int event, int arg, int arg2) {
            inputs.push_back({tab, event, arg, arg2});
            return event == HOS_COOP_MENU_BACK ? back_taken : 1;
        };
        m.wanted = [this] {
            if (wants.empty()) return HOS_COOP_MENU_WANT_NOTHING;
            const int w = wants.front();
            wants.erase(wants.begin());
            return w;
        };
        m.set_text = [this](int, int row, const std::vector<std::uint32_t>& t) {
            text = t;
            text_row = row;
            return true;
        };
        m.picture = [this](int, HosCoopMenuPicture* out) {
            ++picture_asks;
            windows.push_back({out->window[0], out->window[1], out->window[2], out->window[3], out->aspect});
            if (picture == 0) return 0;
            out->live = picture == 2 ? 1 : 0;
            out->shapes_n = picture == 2 ? 0 : static_cast<std::int32_t>(shapes.size());
            out->shapes = picture == 2 ? nullptr : shapes.data();
            return 1;
        };
        m.restart_ask = [this] { return ask; };
        m.restart = [this](bool yes) { restarts.push_back(yes ? 1 : 0); };
        return m;
    }
};

}  // namespace

TEST_CASE("squadala ui: frames gather from pieces of any size, and several in one piece") {
    const std::string a = Frame("{\"t\":\"ping\",\"n\":1}");
    const std::string b = Frame("{\"t\":\"ping\",\"n\":2}");
    REQUIRE(a.size() == 4 + 18);
    CHECK(static_cast<unsigned char>(a[0]) == 18);
    FrameReader r;
    const std::string both = a + b;
    for (const char c : both) {   // one byte at a time
        REQUIRE(r.Feed(&c, 1));
    }
    CHECK(r.Next() == std::string("{\"t\":\"ping\",\"n\":1}"));
    CHECK(r.Next() == std::string("{\"t\":\"ping\",\"n\":2}"));
    CHECK_FALSE(r.Next().has_value());
    FrameReader merged;
    REQUIRE(merged.Feed(both.data(), both.size()));
    CHECK(merged.Next().has_value());
    CHECK(merged.Next().has_value());
}

TEST_CASE("squadala ui: a frame over 60000 bytes breaks the stream, and none is made") {
    CHECK(Frame(std::string(kMaxFrame + 1, 'x')).empty());
    CHECK(Frame(std::string(kMaxFrame, 'x')).size() == kMaxFrame + 4);
    FrameReader r;
    const char big[4] = {static_cast<char>(0x61), static_cast<char>(0xEA), 0, 0};   // 60001
    CHECK_FALSE(r.Feed(big, 4));
    CHECK(r.failed());
    CHECK_FALSE(r.Next().has_value());
    // (the length known only after a good frame: still refused)
    FrameReader r2;
    const std::string good = Frame("{}") + std::string(big, 4);
    r2.Feed(good.data(), good.size());
    CHECK(r2.Next() == std::string("{}"));
    CHECK(r2.failed());
}

TEST_CASE("squadala ui: bad JSON or a non-object closes, an unknown type is ignored") {
    FakeMenu fake;
    Session s(fake.Bind(), "test");
    CHECK_FALSE(s.Receive("{not json"));
    CHECK_FALSE(s.Receive("[1,2]"));
    CHECK(s.Receive("{\"t\":\"from-the-future\",\"x\":1}"));
    CHECK(s.out().Empty());
}

TEST_CASE("squadala ui: UTF-8 decoded for the text field, JSON strings escaped") {
    CHECK(DecodeUtf8("a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80") == std::vector<std::uint32_t>{'a', 0xE9, 0x20AC, 0x1F600});
    CHECK(DecodeUtf8("a\xFF" "b\xC0\x80" "c\xED\xA0\x80" "d") == std::vector<std::uint32_t>{'a', 'b', 'c', 'd'});
    CHECK(DecodeUtf8("x\xE2\x82") == std::vector<std::uint32_t>{'x'});
    // (only valid UTF-8 goes out: a lead past U+10FFFF, a surrogate, a lone continuation -> U+FFFD a byte)
    const std::string r = "\xEF\xBF\xBD";
    CHECK(JsonString("\xF7\xBF\xBF\xBF") == "\"" + r + r + r + r + "\"");
    CHECK(JsonString("a\xED\xA0\x80" "b") == "\"a" + r + r + r + "b\"");
    CHECK(JsonString("\x80" "\xC3\xA9") == "\"" + r + "\xC3\xA9\"");
    CHECK(JsonString("a\"b\\c\n\x01") == "\"a\\\"b\\\\c\\n\\u0001\"");
    const auto v = CoopModJson::Parse("{\"s\":" + JsonString("caf\xC3\xA9 \"x\"\t") + "}");
    REQUIRE(v.has_value());
    CHECK(v->Text("s") == std::string("caf\xC3\xA9 \"x\"\t"));
}

TEST_CASE("squadala ui: one endpoint per game process, its pid in two 16-bit parts") {
    CHECK(EndpointName(1234) == "squadala-ui-0-1234");
    CHECK(EndpointName(70000) == "squadala-ui-1-4464");
    CHECK(EndpointName(0xFFFFFFFFu) == "squadala-ui-65535-65535");
    CHECK(SocketDirs("/run/user/1000/", "/var/tmp") == std::vector<std::string>{"/run/user/1000", "/var/tmp", "/tmp"});
    CHECK(SocketDirs(nullptr, "relative") == std::vector<std::string>{"/tmp"});
}

TEST_CASE("squadala ui: the outbox drops the oldest page when full, never an answer") {
    Outbox o;
    o.Push(Outbox::Kind::kAnswer, "answer-0");
    for (int i = 0; i < 300; ++i) o.Push(Outbox::Kind::kPage, "page-" + std::to_string(i));
    CHECK(o.Size() == kMaxOutbox);
    CHECK(o.dropped() == 300 + 1 - kMaxOutbox);
    CHECK(o.Pop() == "answer-0");
    CHECK(o.Pop() == "page-" + std::to_string(300 - (kMaxOutbox - 1)));
    Outbox full;
    for (std::size_t i = 0; i < kMaxOutbox + 10; ++i) full.Push(Outbox::Kind::kAnswer, "a");
    CHECK(full.Size() == kMaxOutbox + 10);   // (answers are few and small: kept)
    full.Push(Outbox::Kind::kPage, "p");
    CHECK(full.Size() == kMaxOutbox + 10);
}

TEST_CASE("squadala ui: hello, show, a page only on change, input answered, Back with nowhere to go hides") {
    FakeMenu fake;
    Session s(fake.Bind(), "test 1");
    s.Tick();
    CHECK(s.out().Empty());                      // (nothing before hello)
    CHECK(s.Receive("{\"t\":\"show\",\"tab\":0}"));
    CHECK(fake.inputs.empty());

    REQUIRE(s.Receive("{\"t\":\"hello\",\"v\":1,\"mod\":\"0.1.0\",\"lang\":\"en\",\"pid\":7}"));
    auto got = Drain(s.out());
    REQUIRE(got.size() == 1);
    CHECK(T(got[0]) == "hello_r");
    CHECK(got[0].Number("v") == 1.0);
    CHECK(got[0].Text("title") == std::string("Squadala"));
    REQUIRE(got[0].Get("tabs") != nullptr);
    REQUIRE(got[0].Get("tabs")->array.size() == 2);
    CHECK(got[0].Get("tabs")->array[1].string == "Mods");

    REQUIRE(s.Receive("{\"t\":\"show\",\"tab\":0}"));
    REQUIRE(fake.inputs.size() == 1);
    CHECK(fake.inputs[0] == std::vector<int>{0, HOS_COOP_MENU_SHOW, 0, 0});
    got = Drain(s.out());
    REQUIRE(got.size() == 1);
    CHECK(T(got[0]) == "page");
    CHECK(got[0].Number("tab") == 0.0);
    const auto* rows = got[0].Get("rows");
    REQUIRE(rows != nullptr);
    REQUIRE(rows->array.size() == 2);
    CHECK(rows->array[0].Text("name") == std::string("Your name"));
    CHECK(rows->array[1].Number("kind") == static_cast<double>(HOS_COOP_MENU_CHOICE));
    CHECK(rows->array[1].Number("left") == 1.0);
    CHECK(rows->array[1].Number("right") == 0.0);
    CHECK(got[0].Text("hint") == std::string(""));   // (NULL: empty)
    const double rev = got[0].Number("rev").value_or(0);

    s.Tick();
    s.Tick();
    CHECK(s.out().Empty());   // unchanged: nothing sent
    fake.help = "Another paragraph.";
    s.Tick();
    got = Drain(s.out());
    REQUIRE(got.size() == 1);
    CHECK(got[0].Text("help") == std::string("Another paragraph."));
    CHECK(got[0].Number("rev").value_or(0) > rev);

    REQUIRE(s.Receive("{\"t\":\"input\",\"seq\":5,\"tab\":0,\"ev\":\"right\",\"arg\":0,\"arg2\":0}"));
    CHECK(fake.inputs.back() == std::vector<int>{0, HOS_COOP_MENU_RIGHT, 0, 0});
    REQUIRE(s.Receive("{\"t\":\"input\",\"seq\":6,\"tab\":0,\"ev\":\"click\",\"arg\":1,\"arg2\":-1}"));
    CHECK(fake.inputs.back() == std::vector<int>{0, HOS_COOP_MENU_CLICK, 1, -1});
    REQUIRE(s.Receive("{\"t\":\"input\",\"seq\":7,\"tab\":0,\"ev\":\"sideways\"}"));
    got = Drain(s.out());
    REQUIRE(got.size() == 3);
    CHECK(T(got[0]) == "input_r");
    CHECK(got[0].Number("seq") == 5.0);
    CHECK(got[0].Number("taken") == 1.0);
    CHECK(got[2].Number("seq") == 7.0);
    CHECK(got[2].Number("taken") == 0.0);   // an unknown word: not taken, not passed on
    CHECK(fake.inputs.size() == 3);

    fake.back_taken = 0;
    REQUIRE(s.Receive("{\"t\":\"input\",\"seq\":8,\"tab\":0,\"ev\":\"back\"}"));
    got = Drain(s.out());
    REQUIRE(got.size() == 1);
    CHECK(got[0].Number("taken") == 0.0);
    CHECK(fake.inputs.back() == std::vector<int>{0, HOS_COOP_MENU_HIDE, 0, 0});
    CHECK(s.shown() == -1);
    s.Tick();
    CHECK(s.out().Empty());   // hidden: no page asked
}

TEST_CASE("squadala ui: the window's text field sets the typed row, tabs change, wants, the connection going hides") {
    FakeMenu fake;
    Session s(fake.Bind(), "test");
    REQUIRE(s.Receive("{\"t\":\"hello\",\"v\":1}"));
    REQUIRE(s.Receive("{\"t\":\"show\",\"tab\":1}"));
    Drain(s.out());
    REQUIRE(s.Receive("{\"t\":\"text\",\"seq\":1,\"tab\":1,\"row\":0,\"value\":\"Zelda \xE2\x98\x85\"}"));
    CHECK(fake.text_row == 0);
    CHECK(fake.text == std::vector<std::uint32_t>{'Z', 'e', 'l', 'd', 'a', ' ', 0x2605});

    fake.names.push_back("Third");
    s.Tick();
    auto got = Drain(s.out());
    REQUIRE_FALSE(got.empty());
    CHECK(T(got[0]) == "tabs");
    CHECK(got[0].Get("tabs")->array.size() == 3);

    fake.wants = {2, HOS_COOP_MENU_WANT_CLOSE, -3, -4};
    for (int i = 0; i < 5; ++i) s.Tick();
    got = Drain(s.out());
    std::vector<std::string> what;
    for (const auto& v : got) {
        if (T(v) == "want") what.push_back(v.Text("what").value_or("") + (v.Get("tab") ? std::to_string(static_cast<int>(*v.Number("tab"))) : ""));
    }
    CHECK(what == std::vector<std::string>{"open2", "close", "longshot", "restart"});

    fake.names.pop_back();
    REQUIRE(s.Receive("{\"t\":\"show\",\"tab\":0}"));   // another tab: the first is hidden first
    CHECK(fake.inputs[fake.inputs.size() - 2] == std::vector<int>{1, HOS_COOP_MENU_HIDE, 0, 0});
    s.Close();
    CHECK(fake.inputs.back() == std::vector<int>{0, HOS_COOP_MENU_HIDE, 0, 0});
    CHECK_FALSE(s.greeted());
    CHECK(s.out().Empty());
}

TEST_CASE("squadala ui: the window is answered while the game's thread is stalled") {
    // The real hand-off between the menu's callers and the game's thread (coop_menu_handoff.h): the game's thread
    // published one page and then stalls holding a lock of its own; nothing in the session waits on it.
    CoopMenuHandoff::Handoff handoff;
    CoopMenuHandoff::Page page;
    CoopPauseMenu::Row r;
    r.name = "Host a game";
    r.kind = CoopPauseMenu::RowKind::kAction;
    page.view.rows.push_back(r);
    page.view.selected = 0;
    page.back_taken = true;
    handoff.Publish(page);
    CoopMenuHandoff::Held held;
    std::mutex game;
    std::promise<void> release;
    std::thread stalled([&] {
        std::lock_guard lock(game);
        release.get_future().wait();   // (the game's thread, stopped in a long load)
    });
    MenuCalls m;
    m.tabs = [] { return 1; };
    m.tab_name = [](int) { return "Multiplayer"; };
    m.page = [&](int, HosCoopMenuPage* out) { return CoopMenuHandoff::Fill(handoff, held, out) ? 1 : 0; };
    m.input = [&](int, int event, int arg, int arg2) { return handoff.Press(event, arg, arg2) ? 1 : 0; };
    m.wanted = [] { return HOS_COOP_MENU_WANT_NOTHING; };
    auto answered = std::async(std::launch::async, [&] {
        Session s(m, "test");
        s.Receive("{\"t\":\"hello\",\"v\":1}");
        s.Receive("{\"t\":\"show\",\"tab\":0}");
        s.Receive("{\"t\":\"input\",\"seq\":1,\"tab\":0,\"ev\":\"down\"}");
        s.Receive("{\"t\":\"input\",\"seq\":2,\"tab\":0,\"ev\":\"back\"}");
        s.Tick();
        return Drain(s.out());
    });
    REQUIRE(answered.wait_for(std::chrono::seconds(120)) == std::future_status::ready);   // (a stuck answer never comes)
    const auto got = answered.get();
    release.set_value();
    stalled.join();
    std::vector<std::string> types;
    for (const auto& v : got) types.push_back(T(v));
    CHECK(types == std::vector<std::string>{"hello_r", "page", "input_r", "input_r"});
    CHECK(got[1].Get("rows")->array[0].Text("name") == std::string("Host a game"));
    CHECK(got[3].Number("taken") == 1.0);   // Back answered from the page last published (somewhere to go)
    CHECK(handoff.Take().size() == 3);       // SHOW, DOWN, BACK wait for the game's thread
}

namespace {

#ifdef _WIN32
struct Client {
    HANDLE h = INVALID_HANDLE_VALUE;
    explicit Client(const std::string& path) {
        for (int i = 0; i < 6000 && h == INVALID_HANDLE_VALUE; ++i) {   // (until the server listens again)
            h = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h == INVALID_HANDLE_VALUE) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    ~Client() {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    bool ok() const { return h != INVALID_HANDLE_VALUE; }
    bool Send(const std::string& b) {
        DWORD n = 0;
        return WriteFile(h, b.data(), static_cast<DWORD>(b.size()), &n, nullptr) && n == b.size();
    }
    int Read(char* buf, int cap) {
        DWORD n = 0;
        return ReadFile(h, buf, static_cast<DWORD>(cap), &n, nullptr) ? static_cast<int>(n) : -1;
    }
};
#else
struct Client {
    int fd = -1;
    explicit Client(const std::string& path) {
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        std::memcpy(a.sun_path, path.c_str(), path.size() + 1);
        fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd >= 0 && connect(fd, reinterpret_cast<const sockaddr*>(&a), sizeof a) != 0) {
            close(fd);
            fd = -1;
        }
    }
    ~Client() {
        if (fd >= 0) close(fd);
    }
    bool ok() const { return fd >= 0; }
    bool Send(const std::string& b) { return send(fd, b.data(), b.size(), 0) == static_cast<ssize_t>(b.size()); }
    int Read(char* buf, int cap) { return static_cast<int>(recv(fd, buf, static_cast<std::size_t>(cap), 0)); }
};
#endif

}  // namespace

TEST_CASE("squadala ui: the real endpoint serves a client, then stops promptly") {
    FakeMenu fake;
    const std::string name = "squadala-ui-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count() % 1000000);
    REQUIRE(StartServerAt(fake.Bind(), name));
    const std::string path = ServingAt();
    REQUIRE_FALSE(path.empty());
    CHECK(path.find(name) != std::string::npos);
    {
        Client c(path);
        REQUIRE(c.ok());
        REQUIRE(c.Send(Frame("{\"t\":\"hello\",\"v\":1}") + Frame("{\"t\":\"ping\",\"n\":42}")));
        FrameReader r;
        std::vector<std::string> types;
        char buf[4096];
        while (types.size() < 2) {
            const int n = c.Read(buf, sizeof buf);
            if (n <= 0) break;
            r.Feed(buf, static_cast<std::size_t>(n));
            while (auto f = r.Next()) types.push_back(T(*CoopModJson::Parse(*f)));
        }
        CHECK(types == std::vector<std::string>{"hello_r", "pong"});
    }
    // Stopped with a client still connected and nothing coming from it: the stop does not wait for that client, who sees
    // the end. (A stop that waited for it would never come back: this thread has to go on for the client to leave.)
    Client still(path);
    REQUIRE(still.ok());
    REQUIRE(still.Send(Frame("{\"t\":\"hello\",\"v\":1}")));
    char buf[4096];
    REQUIRE(still.Read(buf, sizeof buf) > 0);   // (being served)
    StopServer();
    while (still.Read(buf, sizeof buf) > 0) {
    }
    CHECK(ServingAt().empty());
    StopServer();   // (twice: nothing)
}

// ---- the Mods page's edits on v4 (coop_mods_edits.h, design-longshot4-p4 2.9 P-A) ----

namespace {

struct ModsSession {
    FakeMenu fake;
    CoopModsEdits::Edits edits;
    std::uint64_t now = 1000;
    Session s;
    ModsSession() : s(Bind(), "test") {}
    MenuCalls Bind() {
        MenuCalls m = fake.Bind();
        m.mods = &edits;
        m.now_ms = [this] { return now; };
        return m;
    }
};

}  // namespace

TEST_CASE("squadala ui mods: a window whose hello has caps mods gets mods_set and mods_move with their seq") {
    ModsSession t;
    REQUIRE(t.s.Receive("{\"t\":\"hello\",\"v\":1,\"caps\":[\"mods\"]}"));
    CHECK(t.s.caps_mods());
    CHECK(t.edits.CapsMods());
    Drain(t.s.out());
    const auto a = t.edits.SetMods({{"local/grass", false}});
    const auto b = t.edits.Move("local/grass", "local/seed");
    CHECK(t.edits.Pending("local/grass"));
    t.s.Tick();
    std::vector<CoopModJson::Value> sent;
    for (auto& v : Drain(t.s.out()))
        if (T(v) == "mods_set" || T(v) == "mods_move") sent.push_back(std::move(v));
    REQUIRE(sent.size() == 2);
    CHECK(sent[0].Number("seq").value_or(0) == static_cast<double>(a));
    const auto* mods = sent[0].Get("mods");
    REQUIRE(mods != nullptr);
    REQUIRE(mods->array.size() == 1);
    CHECK(mods->array[0].Text("id").value_or("") == "local/grass");
    CHECK(mods->array[0].Bool("on") == std::optional<bool>(false));
    CHECK(T(sent[1]) == "mods_move");
    CHECK(sent[1].Number("seq").value_or(0) == static_cast<double>(b));
    CHECK(sent[1].Text("to").value_or("") == "local/seed");
    // the answer: ok, the page reads profile.json again
    REQUIRE(t.s.Receive("{\"t\":\"mods_r\",\"seq\":" + std::to_string(a) + ",\"ok\":true,\"why\":\"\",\"skipped\":[]}"));
    auto r = t.edits.TakeResults();
    REQUIRE(r.size() == 1);
    CHECK(r[0].ok);
    CHECK(t.edits.TakeChanged());
    CHECK(t.edits.Pending("local/grass"));   // (the move still waits)
    REQUIRE(t.s.Receive("{\"t\":\"mods_r\",\"seq\":" + std::to_string(b) +
                        ",\"ok\":false,\"why\":\"refused\",\"skipped\":[\"x/y\"]}"));
    r = t.edits.TakeResults();
    REQUIRE(r.size() == 1);
    CHECK_FALSE(r[0].ok);
    CHECK(r[0].why == "refused");
    CHECK(r[0].skipped == std::vector<std::string>{"x/y"});
    CHECK_FALSE(t.edits.Pending("local/grass"));
}

TEST_CASE("squadala ui mods: a window with no caps (older mod) edits nothing: old window at once") {
    ModsSession t;
    REQUIRE(t.s.Receive("{\"t\":\"hello\",\"v\":1}"));
    CHECK_FALSE(t.s.caps_mods());
    CHECK_FALSE(t.edits.CapsMods());
    Drain(t.s.out());
    t.edits.SetMods({{"local/grass", true}});
    t.s.Tick();
    for (const auto& v : Drain(t.s.out())) CHECK(T(v) != "mods_set");
    const auto r = t.edits.TakeResults();
    REQUIRE(r.size() == 1);
    CHECK_FALSE(r[0].ok);
    CHECK(r[0].why == CoopModsEdits::kOldWindow);
}

TEST_CASE("squadala ui mods: no mods_r within 5 s is no answer, a late answer still has the page read the file") {
    ModsSession t;
    REQUIRE(t.s.Receive("{\"t\":\"hello\",\"v\":1,\"caps\":[\"x\",\"mods\"]}"));
    const auto a = t.edits.SetMods({{"local/grass", true}});
    t.s.Tick();
    t.now += CoopModsEdits::kAnswerMs - 1;
    t.s.Tick();
    CHECK(t.edits.TakeResults().empty());
    t.now += 1;
    t.s.Tick();
    const auto r = t.edits.TakeResults();
    REQUIRE(r.size() == 1);
    CHECK(r[0].why == CoopModsEdits::kNoAnswer);
    CHECK(r[0].ids == std::vector<std::string>{"local/grass"});
    CHECK_FALSE(t.edits.TakeChanged());
    REQUIRE(t.s.Receive("{\"t\":\"mods_r\",\"seq\":" + std::to_string(a) + ",\"ok\":true}"));
    CHECK(t.edits.TakeResults().empty());
    CHECK(t.edits.TakeChanged());
}

TEST_CASE("squadala ui mods: a request with no window (closed pipe) is no answer after 5 s, mods_changed re-reads") {
    ModsSession t;
    REQUIRE(t.s.Receive("{\"t\":\"hello\",\"v\":1,\"caps\":[\"mods\"]}"));
    t.s.Close();
    CHECK_FALSE(t.edits.CapsMods());
    t.edits.Move("local/grass", "local/seed");
    t.s.Tick();
    t.now += CoopModsEdits::kAnswerMs;
    t.s.Tick();
    const auto r = t.edits.TakeResults();
    REQUIRE(r.size() == 1);
    CHECK(r[0].why == CoopModsEdits::kNoAnswer);
    REQUIRE(t.s.Receive("{\"t\":\"hello\",\"v\":1,\"caps\":[\"mods\"]}"));
    REQUIRE(t.s.Receive("{\"t\":\"mods_changed\"}"));
    CHECK(t.edits.TakeChanged());
}

TEST_CASE("squadala ui mods: Original game on names our own packs, the outbox under load drops pages, never mods_set") {
    ModsSession t;
    REQUIRE(t.s.Receive("{\"t\":\"hello\",\"v\":1,\"caps\":[\"mods\"]}"));
    REQUIRE(t.s.Receive("{\"t\":\"show\",\"tab\":0}"));
    for (std::size_t i = 0; i < kMaxOutbox + 10; ++i) t.s.out().Push(Outbox::Kind::kPage, Frame("{\"t\":\"page\"}"));
    const auto a = t.edits.OriginalOn({"local/coop-puppet"});
    t.s.Tick();
    bool found = false;
    for (const auto& v : Drain(t.s.out())) {
        if (T(v) != "mods_set") continue;
        found = true;
        CHECK(v.Number("seq").value_or(0) == static_cast<double>(a));
        CHECK(v.Text("original").value_or("") == "on");
        const auto* own = v.Get("own");
        REQUIRE(own != nullptr);
        REQUIRE(own->array.size() == 1);
        CHECK(own->array[0].string == "local/coop-puppet");
    }
    CHECK(found);
}

// ---- group G2 (design-longshot4-ui rows 0019, 0072) ----

namespace {

HosCoopMenuShape Shape(std::uint32_t rgba, int outline, std::initializer_list<float> xy) {
    HosCoopMenuShape sh{};
    sh.rgba = rgba;
    sh.outline = static_cast<std::uint8_t>(outline);
    sh.n = static_cast<std::uint8_t>(xy.size() / 2);
    int k = 0;
    for (const float f : xy) sh.xy[k++] = f;
    return sh;
}

std::vector<CoopModJson::Value> Of(std::vector<CoopModJson::Value> got, const char* t) {
    std::vector<CoopModJson::Value> out;
    for (auto& v : got) {
        if (T(v) == t) out.push_back(std::move(v));
    }
    return out;
}

}  // namespace

TEST_CASE("squadala ui: the shown tab's picture is asked every tick, sent on change at most 10 a second") {
    FakeMenu fake;
    Session s(fake.Bind(), "test");
    REQUIRE(s.Receive("{\"t\":\"hello\",\"v\":1}"));
    s.Tick(1000);
    CHECK(fake.picture_asks == 0);   // (no tab shown: nothing asked)
    REQUIRE(s.Receive("{\"t\":\"show\",\"tab\":0}"));
    Drain(s.out());
    s.Tick(1000);
    CHECK(fake.picture_asks == 1);
    CHECK(Of(Drain(s.out()), "picture").empty());   // (a tab with no picture sends none)

    fake.picture = 1;
    fake.shapes = {Shape(0x204080FFu, 0, {0, 0, 1, 0, 1, 1, 0, 1}), Shape(0xFFFFFF80u, 1, {0.25f, 0.25f, 0.75f, 0.25f, 0.5f, 0.75f}),
                   Shape(0x11223344u, 0, {0.5f, 0.5f, 0.6f, 0.6f})};   // (the last has 2 points: left out)
    s.Tick(1033);
    auto pics = Of(Drain(s.out()), "picture");
    REQUIRE(pics.size() == 1);
    CHECK(*pics[0].Number("tab") == 0);
    CHECK(*pics[0].Number("live") == 0);
    const auto* shapes = pics[0].Get("shapes");
    REQUIRE(shapes != nullptr);
    REQUIRE(shapes->array.size() == 2);
    CHECK(shapes->array[0].array.size() == 2 + 8);
    CHECK(shapes->array[0].array[0].number == static_cast<double>(0x204080FFu));
    CHECK(shapes->array[1].array[1].number == 1);   // (an outline)
    CHECK(shapes->array[1].array[2].number == doctest::Approx(0.25));

    s.Tick(1066);
    CHECK(Of(Drain(s.out()), "picture").empty());   // (unchanged: not sent again)
    CHECK(fake.picture_asks == 3);                  // (but asked: the live camera holds only while asked)

    fake.picture = 2;   // live
    s.Tick(1100);       // (67 ms after the last: held back)
    CHECK(Of(Drain(s.out()), "picture").empty());
    s.Tick(1133);       // (100 ms: sent)
    pics = Of(Drain(s.out()), "picture");
    REQUIRE(pics.size() == 1);
    CHECK(*pics[0].Number("live") == 1);
    CHECK(pics[0].Get("shapes")->array.empty());
    CHECK(*pics[0].Number("rev") == 2);

    fake.picture = 0;   // the picture went (another page): one empty picture, then none
    s.Tick(1300);
    pics = Of(Drain(s.out()), "picture");
    REQUIRE(pics.size() == 1);
    CHECK(*pics[0].Number("live") == 0);
    CHECK(pics[0].Get("shapes")->array.empty());
    s.Tick(1500);
    CHECK(Of(Drain(s.out()), "picture").empty());
}

TEST_CASE("squadala ui: the window's rect is the live picture's place, for its tab while it is open") {
    FakeMenu fake;
    Session s(fake.Bind(), "test");
    REQUIRE(s.Receive("{\"t\":\"hello\",\"v\":1}"));
    REQUIRE(s.Receive("{\"t\":\"show\",\"tab\":0}"));
    s.Tick(1000);
    REQUIRE(fake.windows.size() == 1);
    CHECK(fake.windows[0] == std::vector<float>{0, 0, 0, 0, 0});   // (none yet: the flat picture)

    REQUIRE(s.Receive("{\"t\":\"rect\",\"tab\":0,\"x0\":0.4,\"y0\":0,\"x1\":1,\"y1\":1,\"aspect\":1.7778,\"open\":true}"));
    CHECK(s.rect().open);
    s.Tick(1033);
    REQUIRE(fake.windows.size() == 2);
    CHECK(fake.windows[1][0] == doctest::Approx(0.4f));
    CHECK(fake.windows[1][2] == doctest::Approx(1.0f));
    CHECK(fake.windows[1][4] == doctest::Approx(1.7778f));

    REQUIRE(s.Receive("{\"t\":\"rect\",\"tab\":1,\"x0\":0.4,\"y0\":0,\"x1\":1,\"y1\":1,\"aspect\":1.7778,\"open\":true}"));
    s.Tick(1066);
    CHECK(fake.windows[2] == std::vector<float>{0, 0, 0, 0, 0});   // (another tab's place: not this one's)

    REQUIRE(s.Receive("{\"t\":\"rect\",\"tab\":0,\"x0\":\"x\",\"y0\":0,\"x1\":1e300,\"y1\":1,\"aspect\":1,\"open\":true}"));
    s.Tick(1100);
    CHECK(fake.windows[3][0] == 0.0f);   // (not numbers, or out of range: 0, which the module's Window::Valid refuses)
    CHECK(fake.windows[3][2] == 0.0f);

    REQUIRE(s.Receive("{\"t\":\"rect\",\"tab\":0,\"x0\":0.4,\"y0\":0,\"x1\":1,\"y1\":1,\"aspect\":1.7778,\"open\":false}"));
    s.Tick(1133);
    CHECK(fake.windows[4] == std::vector<float>{0, 0, 0, 0, 0});   // (closed)

    REQUIRE(s.Receive("{\"t\":\"rect\",\"tab\":0,\"x0\":0.4,\"y0\":0,\"x1\":1,\"y1\":1,\"aspect\":1.7778,\"open\":true}"));
    s.Close();   // (the connection went: the next window says its place again)
    CHECK_FALSE(s.rect().open);
}

TEST_CASE("squadala ui: want restart says how and asks in the player's words, only yes restarts") {
    FakeMenu fake;
    Session s(fake.Bind(), "test");
    REQUIRE(s.Receive("{\"t\":\"hello\",\"v\":1}"));
    Drain(s.out());
    fake.wants = {-4};
    s.Tick(1000);
    auto w = Of(Drain(s.out()), "want");
    REQUIRE(w.size() == 1);
    CHECK(w[0].Text("what") == "restart");
    CHECK(w[0].Text("how") == "kit");
    CHECK(w[0].Text("text") == "Restart the game now?");
    fake.ask = {false, "x"};
    fake.wants = {-4};
    s.Tick(1033);
    w = Of(Drain(s.out()), "want");
    REQUIRE(w.size() == 1);
    CHECK(w[0].Text("how") == "longshot");

    REQUIRE(s.Receive("{\"t\":\"restart\",\"answer\":\"no\"}"));
    REQUIRE(s.Receive("{\"t\":\"restart\",\"answer\":\"yes\"}"));
    REQUIRE(s.Receive("{\"t\":\"restart\"}"));
    CHECK(fake.restarts == std::vector<int>{0, 1, 0});
}

namespace {

void SetEnv(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value != nullptr ? value : "");
#else
    if (value != nullptr) {
        setenv(name, value, 1);
    } else {
        unsetenv(name);
    }
#endif
}

int g_quit_code = -1;
void FakeQuit(int code) {
    g_quit_code = code;
}

}  // namespace

TEST_CASE("squadala ui: the module's restart goes through the kit only in a kit game, with the host's close") {
    const char* names[] = {HOS_COOP_RESTART_KIT_START_ENV, HOS_COOP_RESTART_KIT_ENV, HOS_COOP_RESTART_LOCAL_HOST_ENV,
                           HOS_COOP_RESTART_LOOP_ENV};
    for (const char* n : names) SetEnv(n, nullptr);
    CoopUiRestart::SetQuit(&FakeQuit);
    g_quit_code = -1;

    // Not the kit's game: Longshot's own restart, nothing done here.
    CHECK(CoopUiRestart::How() == HOS_COOP_RESTART_DIRECT);
    CHECK_FALSE(CoopUiRestart::Kit());
    CHECK_FALSE(CoopUiRestart::Restart(nullptr));
    CHECK(g_quit_code == -1);

    const std::filesystem::path kit = ModTestDir("squadala-ui-restart-test");   // (its own per process: ctest -j)
    std::filesystem::create_directories(kit);
    SetEnv(HOS_COOP_RESTART_KIT_START_ENV, "1");
    SetEnv(HOS_COOP_RESTART_KIT_ENV, kit.string().c_str());
#ifdef _WIN32
    CHECK(CoopUiRestart::How() == HOS_COOP_RESTART_DIRECT);   // (no start file in the kit's folder)
    { std::ofstream(kit / HOS_COOP_RESTART_START_FILE) << "@echo off\r\n"; }
    CHECK(CoopUiRestart::How() == HOS_COOP_RESTART_KIT_SPAWN);
    CHECK(CoopUiRestart::Kit());
    // (Restart itself would start the file in a new console: proven by v3's same code, patch 0072, and the owner's play)
#else
    CHECK(CoopUiRestart::How() == HOS_COOP_RESTART_DIRECT);   // (start.sh does not wait to start itself again)
    SetEnv(HOS_COOP_RESTART_LOOP_ENV, "1");
    CHECK(CoopUiRestart::How() == HOS_COOP_RESTART_KIT_EXIT);
    CHECK(CoopUiRestart::Kit());
    CHECK(CoopUiRestart::Restart(nullptr));
    CHECK(g_quit_code == HOS_COOP_RESTART_EXIT_CODE);   // (the close with 75: start.sh starts itself again)
#endif
    SetEnv(HOS_COOP_RESTART_LOCAL_HOST_ENV, "1");   // a local co-op game on one PC: never the kit's start file
    CHECK(CoopUiRestart::How() == HOS_COOP_RESTART_DIRECT);
    CHECK_FALSE(CoopUiRestart::Kit());
    SetEnv(HOS_COOP_RESTART_LOCAL_HOST_ENV, nullptr);

    CoopUiRestart::SetQuit(nullptr);   // no close from the host (v3's Hookshot): never the module's restart
    CHECK_FALSE(CoopUiRestart::Kit());
    CHECK_FALSE(CoopUiRestart::Restart(nullptr));

    for (const char* n : names) SetEnv(n, nullptr);
    std::error_code ec;
    std::filesystem::remove_all(kit, ec);
}

// fix-exit-thirdparty-dll-crash-0144 (row 1563): the seed gate's close is the host's clean close when it gave one, in a
// kit game or not; without one the module ends the process itself (CoopUiRestart::EndNow).
TEST_CASE("squadala ui: the module's close asks the host's close with exit code 0, once each") {
    CoopUiRestart::SetQuit(nullptr);
    g_quit_code = -1;
    CHECK_FALSE(CoopUiRestart::Close());
    CHECK(g_quit_code == -1);
    CoopUiRestart::SetQuit(&FakeQuit);
    CHECK(CoopUiRestart::Close());
    CHECK(g_quit_code == 0);
    CoopUiRestart::SetQuit(nullptr);
}

// design-menu-ux G6: the v4 window's `page` carries each row's tint, the page's `end` and the players' colours; a page
// with no extra is the page it always was (no new field), so a v3 export and the old goldens are unchanged.
// owner-rando-settings-string-too-long-0152: the typing row's text field gets the whole text (PageExtra::field), not
// the row's drawn value ("..." + its end + "_"); a module with no field gives the value less its "_" cursor.
TEST_CASE("ui ipc codec: a typing page carries its field's whole text") {
    HosCoopMenuRow rows[2]{};
    rows[0].name = "Seed";
    rows[0].value = "";
    rows[0].kind = HOS_COOP_MENU_ACTION;
    rows[1].name = "Settings string";
    rows[1].value = "...QQQQ_";
    rows[1].kind = HOS_COOP_MENU_ACTION;
    HosCoopMenuPage p{};
    p.size = sizeof p;
    p.rows = rows;
    p.rows_n = 2;
    p.selected = 1;
    CHECK(PageJson(4, 1, p).find("\"field\"") == std::string::npos);   // (not typing: no field)
    p.typing = 1;
    PageExtra x;
    const std::string whole = "OOTRR1-" + std::string(700, 'Q');
    x.field = whole;
    auto v = CoopModJson::Parse(PageJson(4, 1, p, &x));
    REQUIRE(v);
    CHECK(v->Text("field") == whole);
    CHECK(v->Get("rows")->array[1].Text("value") == std::string("...QQQQ_"));   // (the drawn value as it was)
    // Over the window's own limit (Longshot refuses a longer value): "", the row's value is the hint.
    x.field = std::string(CoopUiIpc::kFieldMax, 'Q');
    CHECK(CoopModJson::Parse(PageJson(4, 1, p, &x))->Text("field") == *x.field);
    x.field = std::string(CoopUiIpc::kFieldMax + 1, 'Q');
    CHECK(CoopModJson::Parse(PageJson(4, 1, p, &x))->Text("field") == std::string());
    x.field.reset();
    v = CoopModJson::Parse(PageJson(4, 1, p, &x));
    REQUIRE(v);
    CHECK(v->Text("field") == std::string("...QQQQ"));
    rows[1].value = "dauro_";
    v = CoopModJson::Parse(PageJson(4, 1, p));
    REQUIRE(v);
    CHECK(v->Text("field") == std::string("dauro"));
}

TEST_CASE("squadala ui G6: rows carry tint, the page end and tint_rgb, no extra: no new field") {
    HosCoopMenuRow rows[3]{};
    rows[0].name = "Saria";
    rows[0].value = "12:03";
    rows[0].kind = HOS_COOP_MENU_HEADING;
    rows[1].name = "hi";
    rows[1].kind = HOS_COOP_MENU_NOTE;
    rows[2].name = "Say something";
    rows[2].kind = HOS_COOP_MENU_ACTION;
    HosCoopMenuPage p{};
    p.size = sizeof p;
    p.rows = rows;
    p.rows_n = 3;
    p.selected = 2;
    const std::string plain = PageJson(1, 5, p);
    CHECK(plain.find("tint") == std::string::npos);
    CHECK(plain.find("\"end\"") == std::string::npos);
    CHECK(plain.find("\"cut\"") == std::string::npos);

    PageExtra x;
    x.tint = {3, 0};   // (the third row past the list: 0)
    x.player_rgb[2] = 0x40C0FF;
    x.end = true;
    const auto v = CoopModJson::Parse(PageJson(1, 5, p, &x));
    REQUIRE(v);
    const auto* got = v->Get("rows");
    REQUIRE(got != nullptr);
    REQUIRE(got->array.size() == 3);
    CHECK(got->array[0].Number("tint") == 3.0);
    CHECK(got->array[0].Text("value") == std::string("12:03"));   // (a HEADING's value: the chat's time)
    CHECK(got->array[1].Get("tint") == nullptr);
    CHECK(got->array[2].Get("tint") == nullptr);
    CHECK(v->Number("end") == 1.0);
    CHECK(v->Number("selected") == 2.0);
    CHECK(v->Get("cut") == nullptr);
    const auto* rgb = v->Get("tint_rgb");
    REQUIRE(rgb != nullptr);
    REQUIRE(rgb->array.size() == 16);
    CHECK(rgb->array[2].string == "#40c0ff");
    CHECK(rgb->array[0].string == "#000000");

    x.tint = {17, 0, 0};   // (CoopMenuTint::kDim; dim and gold: no tint_rgb)
    x.end = false;
    const std::string dim = PageJson(1, 5, p, &x);
    CHECK(dim.find("tint_rgb") == std::string::npos);
    CHECK(dim.find("\"end\"") == std::string::npos);
}

// design-menu-ux 3.3: an `end` page over kPageBudget loses its oldest messages (a name row and its text), never the entry
// rows; the window's row numbers are shifted back by `cut` on select, click and text.
TEST_CASE("squadala ui G6: the chat page over 50000 bytes drops its oldest messages, the window's rows map back") {
    std::vector<std::string> words;
    std::vector<HosCoopMenuRow> rows;
    const std::string line(300, 'a');
    words.reserve(400);
    for (int m = 0; m < 100; ++m) {
        words.push_back("Player " + std::to_string(m));
        rows.push_back(HosCoopMenuRow{});
        rows.back().kind = HOS_COOP_MENU_HEADING;
        for (int k = 0; k < 2; ++k) {
            words.push_back(line);
            rows.push_back(HosCoopMenuRow{});
            rows.back().kind = HOS_COOP_MENU_NOTE;
        }
    }
    words.push_back("Say something");
    rows.push_back(HosCoopMenuRow{});
    words.push_back("Quick message");
    rows.push_back(HosCoopMenuRow{});
    rows.back().kind = HOS_COOP_MENU_CHOICE;
    for (std::size_t i = 0; i < rows.size(); ++i) rows[i].name = words[i].c_str(), rows[i].value = "";
    const int n = static_cast<int>(rows.size());
    std::vector<std::vector<int>> inputs;
    int text_row = -1;
    MenuCalls m;
    m.tabs = [] { return 2; };
    m.tab_name = [](int tab) { return tab == 0 ? "Multiplayer" : "Lobby"; };
    m.page = [&](int, HosCoopMenuPage* out) {
        out->rows = rows.data();
        out->rows_n = n;
        out->selected = n - 2;   // (Say something)
        out->help = "";
        return 1;
    };
    m.page_extra = [&](int, PageExtra* out) {
        out->tint.assign(rows.size(), 0);
        for (int i = 0; i < n - 2; i += 3) out->tint[static_cast<std::size_t>(i)] = 2;   // (the name rows)
        out->end = true;
        return true;
    };
    m.input = [&](int tab, int event, int arg, int arg2) {
        inputs.push_back({tab, event, arg, arg2});
        return 1;
    };
    m.wanted = [] { return HOS_COOP_MENU_WANT_NOTHING; };
    m.set_text = [&](int, int row, const std::vector<std::uint32_t>&) {
        text_row = row;
        return true;
    };
    Session s(std::move(m), "test 1");
    REQUIRE(s.Receive("{\"t\":\"hello\",\"v\":1,\"mod\":\"0.1.0\",\"lang\":\"en\",\"pid\":7}"));
    Drain(s.out());
    REQUIRE(s.Receive("{\"t\":\"show\",\"tab\":1}"));
    auto got = Drain(s.out());
    REQUIRE(got.size() == 1);
    REQUIRE(T(got[0]) == "page");
    const auto* shown = got[0].Get("rows");
    REQUIRE(shown != nullptr);
    const int cut = static_cast<int>(got[0].Number("cut").value_or(0));
    CHECK(cut > 0);
    CHECK(cut % 3 == 0);                                            // (whole messages: a name row and its 2 text rows)
    CHECK(static_cast<int>(shown->array.size()) == n - cut);
    CHECK(shown->array[0].Number("kind") == static_cast<double>(HOS_COOP_MENU_HEADING));
    CHECK(shown->array[0].Text("name") == "Player " + std::to_string(cut / 3));
    CHECK(shown->array.back().Text("name") == std::string("Quick message"));   // (the entry rows stay)
    CHECK(got[0].Number("selected") == static_cast<double>(n - 2 - cut));
    CHECK(got[0].Number("end") == 1.0);
    CHECK(got[0].Get("tint_rgb") != nullptr);

    // The window's row numbers are its own: the module hears them with the cut added back.
    REQUIRE(s.Receive("{\"t\":\"input\",\"seq\":1,\"tab\":1,\"ev\":\"select\",\"arg\":" +
                      std::to_string(n - 1 - cut) + "}"));
    REQUIRE(s.Receive("{\"t\":\"input\",\"seq\":2,\"tab\":1,\"ev\":\"down\",\"arg\":0}"));
    REQUIRE(s.Receive("{\"t\":\"text\",\"tab\":1,\"row\":" + std::to_string(n - 2 - cut) + ",\"value\":\"hi\"}"));
    REQUIRE(inputs.size() >= 3);
    const auto select = std::find_if(inputs.begin(), inputs.end(), [](const auto& i) { return i[1] == HOS_COOP_MENU_SELECT; });
    REQUIRE(select != inputs.end());
    CHECK((*select)[2] == n - 1);
    const auto down = std::find_if(inputs.begin(), inputs.end(), [](const auto& i) { return i[1] == HOS_COOP_MENU_DOWN; });
    REQUIRE(down != inputs.end());
    CHECK((*down)[2] == 0);   // (not a row number: unchanged)
    CHECK(text_row == n - 2);
}

// ---- design-ingame-bug-report-0153 ----

TEST_CASE("ui ipc: the window's report key hands the picture over, or that there is none") {
    FakeMenu fake;
    MenuCalls m = fake.Bind();
    std::vector<std::optional<std::string>> got;
    m.report = [&](std::optional<std::string> p) { got.push_back(std::move(p)); };
    Session s(std::move(m), "test");
    REQUIRE(s.Receive("{\"t\":\"report\",\"picture\":\"early.png\"}"));   // (before hello: nothing)
    CHECK(got.empty());
    REQUIRE(s.Receive("{\"t\":\"hello\",\"v\":1}"));
    REQUIRE(s.Receive("{\"t\":\"report\",\"picture\":\"C:\\\\shots\\\\report.png\"}"));
    REQUIRE(s.Receive("{\"t\":\"report\",\"picture\":null}"));
    REQUIRE(got.size() == 2);
    CHECK(got[0] == "C:\\shots\\report.png");
    CHECK_FALSE(got[1]);
    Session old(fake.Bind(), "test");   // (nobody to hear it)
    REQUIRE(old.Receive("{\"t\":\"hello\",\"v\":1}"));
    CHECK(old.Receive("{\"t\":\"report\",\"picture\":null}"));
}

TEST_CASE("ui ipc: the report's small picture goes once, again when it changes, and an empty one when it goes") {
    FakeMenu fake;
    MenuCalls m = fake.Bind();
    std::shared_ptr<const CoopPlayerReport::Preview> now;
    m.preview = [&](int tab) { return tab == 0 ? now : nullptr; };
    Session s(std::move(m), "test");
    REQUIRE(s.Receive("{\"t\":\"hello\",\"v\":1}"));
    REQUIRE(s.Receive("{\"t\":\"show\",\"tab\":0}"));
    s.Tick(1000);
    CHECK(Of(Drain(s.out()), "preview").empty());   // (none: nothing is said)
    now = std::make_shared<CoopPlayerReport::Preview>(CoopPlayerReport::Preview{4, 96, 54, std::string(96 * 54 * 4, 'A')});
    s.Tick(1033);
    s.Tick(1066);
    auto got = Of(Drain(s.out()), "preview");
    REQUIRE(got.size() == 1);   // (the biggest one fits a frame)
    CHECK(got[0].Number("w") == 96);
    CHECK(got[0].Number("h") == 54);
    CHECK(got[0].Number("tab") == 0);
    CHECK(got[0].Text("rgb")->size() == 96u * 54u * 4u);
    now.reset();
    s.Tick(1100);
    s.Tick(1133);
    got = Of(Drain(s.out()), "preview");
    REQUIRE(got.size() == 1);
    CHECK(got[0].Number("w") == 0);
}
