// SPDX-License-Identifier: GPL-3.0-or-later
// The installed OOTRR asked about its settings (hookshot/src/coop_rando_tool.*, design-rando-settings-menu-0143
// phase 1): the exact request serve --stdio reads, its answers read (200, 422, 403, no hello, stderr mixed in), the
// worker with a fake OOTRR (cache, timeout, stop, stale answers), RunProgram's stdin file and child-only environment
// with a real child, and (when COOP_REAL_OOTRR names the pinned OOTRR, as CI does: tools/rando/real_ootrr_test.*)
// the real round trip through RunProgram.
#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "coop_rando.h"
#include "coop_rando_schema.h"
#include "coop_rando_tool.h"
#include "coop_test_paths.hpp"
#include "mod_temp.h"

namespace fs = std::filesystem;
using namespace CoopRandoTool;
using CoopRandoSchema::Json;

namespace {

std::string Get(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

void Put(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << text;
}

std::string Data(const char* name) {
    return Get(fs::path(COOP_TEST_SOURCE_DIR) / "data" / name);
}

constexpr const char* kFixtureToken = "CoopFixtureToken0123456789abcdef";
constexpr const char* kFixtureString = "OOTRR1-AMAQAJQBAETQCAJTAEAU4AICNEAQA3QC7IAYOAIBABQKQ";

std::string Http(int status, const std::string& reason, const std::string& body) {
    return "HTTP/1.1 " + std::to_string(status) + " " + reason +
           "\r\nContent-Type: application/json; charset=utf-8\r\nContent-Length: " + std::to_string(body.size()) +
           "\r\nConnection: close\r\n\r\n" + body;
}

// A fake OOTRR: settings-dump prints the real dump (or decodes from a table), serve --stdio answers what `answer`
// gives for the request it read.
struct FakeOotrr {
    fs::path base = ModTestDir("coop-rando-tool-test");
    fs::path ootrr = base / "tools" / "ootrr" / "ootrr.exe";
    fs::path control = base / "mods" / "oot-remake-randomizer";
    std::mutex mutex;
    int dumps = 0, decodes = 0, encodes = 0;
    std::vector<std::string> last_env;
    std::string last_request;
    std::vector<std::string> last_args;
    std::function<std::string(const std::string& request, const std::string& token)> answer;
    std::function<int(const std::atomic<bool>* stop)> hold;  // a run that takes long (timeout, stop)

    FakeOotrr() { Put(ootrr, "fake"); }

    Tool::Hooks Hooks() {
        Tool::Hooks h;
        h.log = [](const std::string&) {};
        h.ootrr = [this]() -> std::optional<fs::path> { return ootrr; };
        h.control = control;
        h.entropy = [] { return 0x1234ull; };
        h.run = [this](const fs::path&, const std::vector<std::string>& args, const fs::path& out, const fs::path& in,
                       const std::vector<std::string>& env, std::chrono::milliseconds, const std::atomic<bool>* stop) {
            {
                const std::lock_guard lock(mutex);
                last_args = args;
                last_env = env;
            }
            if (hold) return hold(stop);
            if (args.size() == 2 && args[0] == "settings-dump" && args[1] == "--compact") {
                const std::lock_guard lock(mutex);
                ++dumps;
                Put(out, Data("ootrr-schema-0.9.1.json"));
                return 0;
            }
            if (args.size() == 3 && args[0] == "settings-dump" && args[1] == "--decode") {
                const std::lock_guard lock(mutex);
                ++decodes;
                if (args[2] == kFixtureString) {
                    Put(out, R"({"settings":{"open_forest":"open","enemy_health":125},"warnings":[]})");
                    return 0;
                }
                if (args[2] == "OOTRR1-WARN") {
                    Put(out, R"({"settings":{},"warnings":["unknown setting nope ignored"]})");
                    return 0;
                }
                Put(out, "error: format: settings string checksum mismatch, it was mistyped or damaged\n");
                return 1;
            }
            if (!args.empty() && args[0] == "serve") {
                std::string token;
                for (const std::string& e : env) {
                    if (e.rfind(std::string(kTokenEnv) + "=", 0) == 0) token = e.substr(std::string(kTokenEnv).size() + 1);
                }
                const std::string request = Get(in);
                std::string said;
                {
                    const std::lock_guard lock(mutex);
                    ++encodes;
                    last_request = request;
                    said = answer ? answer(request, token) : std::string(kHello) + token + "\r\n" + Http(200, "OK", "{}");
                }
                Put(out, said);
                return 0;
            }
            return 2;
        };
        return h;
    }
};

}  // namespace

TEST_CASE("rando tool: the encode request is the shared fixture's bytes (Host, Origin, token, type, length, CRLF)") {
    Values v;
    v["open_forest"] = Json::Of(std::string("open"));
    v["enemy_health"] = Json::Of(125.0);
    const std::string body = EncodeBody(v);
    CHECK(body == R"({"settings":{"enemy_health":125,"open_forest":"open"}})");
    const std::string fixture = Data("ootrr-encode-request.txt");
    REQUIRE(!fixture.empty());
    CHECK(Request("/api/settings/encode", body, kFixtureToken) == fixture);
    CHECK(fixture.find("\r\n\r\n{") != std::string::npos);  // (CRLF kept: .gitattributes -text)
}

TEST_CASE("rando tool: a token is 32 letters and digits, new with the entropy") {
    std::uint64_t n = 1;
    const auto entropy = [&] { return n++; };
    const std::string a = Token(entropy);
    const std::string b = Token(entropy);
    CHECK(a.size() == kTokenLength);
    CHECK(a != b);
    for (const char c : a) CHECK(((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')));
}

TEST_CASE("rando tool: serve --stdio's answers are read after the hello line, stderr and all") {
    const std::string tok = "abcdefghijklmnop1234567890ABCDEF";
    const std::string hello = std::string(kHello) + tok + "\r\n";
    SUBCASE("200: the string, the values and the warnings, stderr after the body left out") {
        const std::string body = R"({"settings_string":"OOTRR1-AAA","settings":{"open_forest":"open"},"warnings":["unknown setting nope ignored"]})";
        const Answer a = ReadAnswer("a stderr line first\n" + hello + Http(200, "OK", body) + "\nwarning: late stderr", tok);
        CHECK(a.status == 200);
        CHECK(a.body == body);
        const Settings s = ReadEncoded(a);
        CHECK(s.ok);
        CHECK(s.string == "OOTRR1-AAA");
        CHECK(s.settings.at("open_forest").string == "open");
        REQUIRE(s.warnings.size() == 1);
        CHECK(s.warnings[0] == "unknown setting nope ignored");
    }
    SUBCASE("422: OOTRR's own words") {
        const Settings s = ReadEncoded(ReadAnswer(hello + Http(422, "Unprocessable Content",
            R"({"error":"setting enemy_health: 9999 is outside 50..=500"})"), tok));
        CHECK_FALSE(s.ok);
        CHECK(s.error == "setting enemy_health: 9999 is outside 50..=500");
    }
    SUBCASE("403: the guard's words") {
        const Settings s = ReadEncoded(ReadAnswer(hello + Http(403, "Forbidden", R"({"error":"POST needs an Origin header"})"), tok));
        CHECK_FALSE(s.ok);
        CHECK(s.error == "POST needs an Origin header");
    }
    SUBCASE("no hello: what OOTRR said instead") {
        const Answer a = ReadAnswer("error: unknown option --stdio\n", tok);
        CHECK(a.status == 0);
        CHECK(a.error == "OOTRR gave no answer: error: unknown option --stdio");
        CHECK(ReadEncoded(a).error == a.error);
        CHECK(ReadAnswer("", tok).error == "OOTRR gave no answer");
    }
    SUBCASE("another token, no status line") {
        CHECK(ReadAnswer(std::string(kHello) + "other\r\n" + Http(200, "OK", "{}"), tok).error ==
              "OOTRR answered with another token");
        CHECK(ReadAnswer(hello + "garbage", tok).error == "OOTRR's answer has no HTTP status line");
    }
    SUBCASE("200 without a string") {
        CHECK(ReadEncoded(ReadAnswer(hello + Http(200, "OK", "{}"), tok)).error == "OOTRR's answer has no settings string");
    }
}

TEST_CASE("rando tool: settings-dump --decode's output and failure") {
    const Settings ok = ReadDecoded("{\n  \"settings\": {\"open_forest\": \"open\"},\n  \"warnings\": [\"retired 53\"]\n}\n", 0);
    CHECK(ok.ok);
    CHECK(ok.settings.at("open_forest").string == "open");
    REQUIRE(ok.warnings.size() == 1);
    const Settings bad = ReadDecoded("error: format: settings string checksum mismatch, it was mistyped or damaged\n", 1);
    CHECK_FALSE(bad.ok);
    CHECK(bad.error == "format: settings string checksum mismatch, it was mistyped or damaged");
    CHECK(ReadDecoded("", CoopRando::kTimedOut).error == "ran longer than 10 s");
}

TEST_CASE("rando tool: the schema is read once per OOTRR, kept beside the presets, older ones removed") {
    FakeOotrr f;
    Put(f.control / "schema-old-key.json", "{}");
    {
        Tool t(f.Hooks());
        CHECK(t.Schema() == nullptr);
        t.LoadSchema();
        t.Wait();
        REQUIRE(t.Schema() != nullptr);
        CHECK(t.Schema()->settings.size() == 144);
        CHECK(t.Problem().empty());
        CHECK(f.dumps == 1);
        t.LoadSchema();  // the same OOTRR: nothing run again
        t.Wait();
        CHECK(f.dumps == 1);
    }
    const fs::path cache = f.control / ("schema-" + CoopRando::OotrrKey(f.ootrr) + ".json");
    CHECK(fs::exists(cache));
    CHECK_FALSE(fs::exists(f.control / "schema-old-key.json"));
    CHECK(fs::is_empty(f.control / kStage));  // (the run's output file is gone)
    {
        Tool t(f.Hooks());  // the next start: from the cache, no run
        t.LoadSchema();
        t.Wait();
        REQUIRE(t.Schema() != nullptr);
        CHECK(f.dumps == 1);
    }
}

TEST_CASE("rando tool: no OOTRR or a failing dump: no schema, and why") {
    FakeOotrr f;
    Tool::Hooks h = f.Hooks();
    h.ootrr = [] { return std::optional<fs::path>(); };
    Tool none(h);
    none.LoadSchema();
    none.Wait();
    CHECK(none.Schema() == nullptr);
    CHECK(none.Problem() == "no OOTRR program");
    CHECK(none.SummaryOf(kFixtureString).empty());
    none.Wait();
    CHECK(none.SummaryOf(kFixtureString).empty());  // (known: nothing to say)
    f.hold = [](const std::atomic<bool>*) { return 3; };
    Tool bad(f.Hooks());
    bad.LoadSchema();
    bad.Wait();
    CHECK(bad.Schema() == nullptr);
    CHECK(bad.Problem() == "settings-dump exit 3");
}

TEST_CASE("rando tool: encode sends the request file as stdin with the token in the child's environment only") {
    FakeOotrr f;
    f.answer = [](const std::string& request, const std::string& token) {
        const std::string want = Request("/api/settings/encode", R"({"settings":{"enemy_health":125,"open_forest":"open"}})", token);
        if (request != want) return std::string(kHello) + token + "\r\n" + Http(400, "Bad Request", R"({"error":"not the request"})");
        return std::string(kHello) + token + "\r\n" +
               Http(200, "OK", std::string(R"({"settings_string":")") + kFixtureString + R"(","settings":{"enemy_health":125},"warnings":[]})");
    };
    Tool t(f.Hooks());
    Values v;
    v["open_forest"] = Json::Of(std::string("open"));
    v["enemy_health"] = Json::Of(125.0);
    t.Encode(v, 7);
    t.Wait();
    const auto r = t.Take(7);
    REQUIRE(r.has_value());
    CHECK(r->kind == Tool::Kind::kEncode);
    CHECK_MESSAGE(r->settings.ok, r->settings.error);
    CHECK(r->settings.string == kFixtureString);
    CHECK_FALSE(t.Take(7).has_value());  // once
    REQUIRE(f.last_env.size() == 1);
    CHECK(f.last_env[0].rfind("OOTRR_STDIO_TOKEN=", 0) == 0);
    CHECK(f.last_env[0].size() == std::string("OOTRR_STDIO_TOKEN=").size() + kTokenLength);
    CHECK(f.last_args == std::vector<std::string>{"serve", "--stdio", "--no-update-check"});
    CHECK(std::getenv("OOTRR_STDIO_TOKEN") == nullptr);  // the game's own environment is never written
    CHECK(fs::is_empty(f.control / kStage));  // request and output files gone
}

TEST_CASE("rando tool: a 422 says OOTRR's words, a stale generation's answer is dropped") {
    FakeOotrr f;
    f.answer = [](const std::string&, const std::string& token) {
        return std::string(kHello) + token + "\r\n" + Http(422, "Unprocessable Content", R"({"error":"setting enemy_health: 9999 is outside 50..=500"})");
    };
    Tool t(f.Hooks());
    t.Encode({}, 1);
    t.Wait();
    CHECK_FALSE(t.Take(2).has_value());  // the draft moved on: dropped
    CHECK_FALSE(t.Take(1).has_value());
    t.Encode({}, 3);
    t.Wait();
    const auto r = t.Take(3);
    REQUIRE(r.has_value());
    CHECK_FALSE(r->settings.ok);
    CHECK(r->settings.error == "setting enemy_health: 9999 is outside 50..=500");
}

TEST_CASE("rando tool: a run past its limit fails with the limit, the game's close stops a run and joins") {
    FakeOotrr f;
    SUBCASE("timeout") {
        f.hold = [](const std::atomic<bool>*) { return CoopRando::kTimedOut; };
        Tool t(f.Hooks());
        t.Encode({}, 1);
        t.Wait();
        const auto r = t.Take(1);
        REQUIRE(r.has_value());
        CHECK(r->settings.error == "OOTRR gave no answer (ran longer than 10 s)");
    }
    SUBCASE("stop") {
        std::atomic<bool> started{false}, ended{false};
        f.hold = [&](const std::atomic<bool>* stop) {
            started = true;
            while (!stop->load()) std::this_thread::yield();
            ended = true;
            return CoopRando::kStopped;
        };
        Tool t(f.Hooks());
        t.Encode({}, 1);
        while (!started) std::this_thread::yield();
        t.Stop();       // (the run ends on the stop alone; Stop joins, so it has ended when Stop is back)
        CHECK(ended);
        CHECK_FALSE(t.Take(1).has_value());
        t.Encode({}, 2);  // after the close: nothing starts
        CHECK_FALSE(t.Busy());
    }
}

TEST_CASE("rando tool: a settings string's words come from OOTRR's decode and the schema, asked once") {
    FakeOotrr f;
    std::vector<std::string> said;
    auto hooks = f.Hooks();
    hooks.log = [&](const std::string& l) { said.push_back(l); };  // (the worker alone writes; read after Wait)
    Tool t(std::move(hooks));
    CHECK(t.SummaryOf(kFixtureString).empty());  // asked now
    t.Wait();
    // The log line has the logic setting too, the row's words do not (rando-log-full-settings-0153).
    REQUIRE_FALSE(said.empty());
    CHECK(said.back().find("Enemy health: 1.25x [Logic: Glitchless]") != std::string::npos);
    CHECK(t.SummaryOf(kFixtureString) == "Custom: 2 changed: Kokiri Forest: Open; Enemy health: 1.25x");
    CHECK(f.decodes == 1);
    CHECK(t.SummaryOf(kFixtureString) == "Custom: 2 changed: Kokiri Forest: Open; Enemy health: 1.25x");
    CHECK(f.decodes == 1);
    CHECK(t.SummaryOf("OOTRR1-BROKEN").empty());
    t.Wait();
    CHECK(t.SummaryOf("OOTRR1-BROKEN") ==
          "OOTRR cannot read this string: format: settings string checksum mismatch, it was mistyped or damaged");
    // OOTRR's warnings follow on the same line (a line end would end the help's first page before them)
    CHECK(t.SummaryOf("OOTRR1-WARN").empty());
    t.Wait();
    CHECK(t.SummaryOf("OOTRR1-WARN") == "Default. OOTRR: unknown setting nope ignored");
}

TEST_CASE("rando tool: the child's environment replaces the names it sets and keeps the rest") {
    const std::vector<std::string> base = {"PATH=/bin", "ootrr_stdio_token=old", "=C:=C:\\x", "HOME=/h"};
    const auto win = CoopRando::MergeEnvironment(base, {"OOTRR_STDIO_TOKEN=new"}, true);
    CHECK(win == std::vector<std::string>{"PATH=/bin", "=C:=C:\\x", "HOME=/h", "OOTRR_STDIO_TOKEN=new"});
    const auto posix = CoopRando::MergeEnvironment(base, {"OOTRR_STDIO_TOKEN=new"}, false);
    CHECK(posix.size() == 5);  // (another case is another name on Linux)
    CHECK(CoopRando::MergeEnvironment(base, {}, true) == base);
}

// fix-flaky-ctest-trio-0152: what a real child's run ends on here is the child's own end (RunProgram waits on its
// process), never the limit: PowerShell alone took over the 30 s it had on a loaded PC (code -3, kTimedOut). A child
// that never ends is the test runner's limit to say.
constexpr std::chrono::milliseconds kUntilItEnds = std::chrono::hours(24);

TEST_CASE("rando tool: RunProgram gives a real child the stdin file and the environment line, the game's unchanged") {
    const fs::path dir = ModTestDir("coop-rando-runprogram-test");
    const fs::path in = dir / "in.txt";
    const fs::path out = dir / "out.txt";
    Put(in, "hello-from-the-request-file\n");
    fs::remove(out);
#ifdef _WIN32
    // (PowerShell: cmd.exe reads a quoted "/c" as no switch, CommandLine quotes every argument)
    const char* root = std::getenv("SystemRoot");
    const fs::path program = fs::path(root != nullptr ? root : "C:\\Windows") / "System32" / "WindowsPowerShell" / "v1.0" / "powershell.exe";
    const std::vector<std::string> args = {"-NoProfile", "-NonInteractive", "-Command",
                                           "[Console]::In.ReadToEnd(); 'OOTRR_STDIO_TOKEN=' + $env:OOTRR_STDIO_TOKEN"};
#else
    const fs::path program = "/bin/sh";
    const std::vector<std::string> args = {"-c", "cat; echo \"OOTRR_STDIO_TOKEN=$OOTRR_STDIO_TOKEN\""};
#endif
    REQUIRE(std::getenv("OOTRR_STDIO_TOKEN") == nullptr);
    const int code = CoopRando::RunProgram(program, args, out, kUntilItEnds, nullptr, in,
                                           {"OOTRR_STDIO_TOKEN=tok123"});
    CHECK(code == 0);
    const std::string said = Get(out);
    CHECK_MESSAGE(said.find("hello-from-the-request-file") != std::string::npos, said);
    CHECK_MESSAGE(said.find("OOTRR_STDIO_TOKEN=tok123") != std::string::npos, said);
    CHECK(std::getenv("OOTRR_STDIO_TOKEN") == nullptr);
    // a stdin file that is not there: the run does not start
    CHECK(CoopRando::RunProgram(program, args, out, kUntilItEnds, nullptr, dir / "missing.txt", {}) == -1);
}

// The real proof (design F8): the pinned OOTRR (COOP_REAL_OOTRR, set by CI's tools/rando/real_ootrr_test.*) through
// RunProgram and the Tool: the dump reads, the fixture's request answers the fixture's string, and each kit preset
// string decodes and encodes back to itself. Without COOP_REAL_OOTRR nothing is run here (CI's step fails then).
TEST_CASE("rando tool: the real OOTRR through RunProgram - schema, fixture request, kit strings round trip") {
    const char* real = std::getenv("COOP_REAL_OOTRR");
    if (real == nullptr || *real == '\0') {
        MESSAGE("COOP_REAL_OOTRR not set: the real OOTRR round trip is CI's (tools/rando/real_ootrr_test.*)");
        return;
    }
    const fs::path ootrr = fs::path(std::u8string(reinterpret_cast<const char8_t*>(real)));  // UTF-8 (u8path: deprecated in C++20)
    REQUIRE(fs::exists(ootrr));
    const fs::path dir = ModTestDir("coop-rando-real-ootrr-test");
    // the fixture's bytes as stdin, the fixture's token in the child's environment
    const fs::path in = dir / "fixture.txt";
    Put(in, Data("ootrr-encode-request.txt"));
    const fs::path out = dir / "fixture-out.txt";
    fs::remove(out);
    const int code = CoopRando::RunProgram(ootrr, {"serve", "--stdio", "--no-update-check"}, out, kUntilItEnds,
                                           nullptr, in, {std::string(kTokenEnv) + "=" + kFixtureToken});
    CHECK(code == 0);
    const Settings fixture = ReadEncoded(ReadAnswer(Get(out), kFixtureToken));
    CHECK_MESSAGE(fixture.ok, fixture.error);
    CHECK(fixture.string == kFixtureString);
    // the Tool, as the game runs it
    Tool::Hooks h;
    h.log = [](const std::string& l) { MESSAGE(l); };
    h.run = [](const fs::path& program, const std::vector<std::string>& args, const fs::path& o, const fs::path& i,
               const std::vector<std::string>& env, std::chrono::milliseconds limit, const std::atomic<bool>* stop) {
        return CoopRando::RunProgram(program, args, o, limit, stop, i, env);
    };
    h.ootrr = [ootrr]() -> std::optional<fs::path> { return ootrr; };
    h.control = dir / "control";
    std::uint64_t n = 99;
    h.entropy = [&n] { return n++; };
    Tool t(h);
    t.LoadSchema();
    t.Wait();
    REQUIRE_MESSAGE(t.Schema() != nullptr, t.Problem());
    CHECK(t.Schema()->settings.size() == 144);
    std::uint64_t gen = 0;
    for (const char* preset : {"open", "open_fast", "full_open", "dungeons_hard"}) {
        const std::string kit = CoopRando::OwnPresetString(preset);
        REQUIRE(!kit.empty());
        t.Decode(kit, ++gen);
        t.Wait();
        const auto d = t.Take(gen);
        REQUIRE(d.has_value());
        REQUIRE_MESSAGE(d->settings.ok, (std::string(preset) + ": " + d->settings.error));
        CHECK(d->settings.warnings.empty());
        t.Encode(d->settings.settings, ++gen);
        t.Wait();
        const auto e = t.Take(gen);
        REQUIRE(e.has_value());
        CHECK_MESSAGE(e->settings.ok, (std::string(preset) + ": " + e->settings.error));
        // The same settings back (values, not bytes: OOTRR's encoder may write an equal string another way, as it
        // does for open and open_fast, which is why the editor never re-encodes a string it did not change, 4.4).
        CHECK_MESSAGE(CoopRandoSchema::Same(CoopRandoSchema::ObjectOf(e->settings.settings),
                                            CoopRandoSchema::ObjectOf(d->settings.settings)), preset);
        t.Decode(e->settings.string, ++gen);
        t.Wait();
        const auto back = t.Take(gen);
        REQUIRE(back.has_value());
        CHECK_MESSAGE(CoopRandoSchema::Same(CoopRandoSchema::ObjectOf(back->settings.settings),
                                            CoopRandoSchema::ObjectOf(d->settings.settings)), preset);
    }
    CHECK(t.SummaryOf(kFixtureString).empty());
    t.Wait();
    CHECK(t.SummaryOf(kFixtureString) == "Custom: 2 changed: Kokiri Forest: Open; Enemy health: 1.25x");
}
