// SPDX-License-Identifier: GPL-3.0-or-later
// A player's own problem report, the game's side (hookshot/src/coop_player_report.h; design-ingame-bug-report-0153). The
// request's format is the golden files of tests/fixtures/player-report, which the kit's tests read too.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "../test_temp.h"
#include "coop_mod_json.h"
#include "coop_i18n.h"
#include "coop_native_ui.h"
#include "coop_player_report.h"
#include "coop_png.h"
#include "coop_report_picture.h"
#include "coop_test_paths.hpp"

using namespace CoopPlayerReport;
namespace fs = std::filesystem;

namespace {
constexpr std::int64_t kNow = 1798072263;   // 2026-12-24 00:31:03 UTC
constexpr const char* kId = "5f0c2a7be19d4c3f8a61d2e4b7093c15";

std::string Read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void Write(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

Report Golden() {
    Report r;
    r.id = kId;
    r.made_s = kNow;
    r.kind = 1;
    r.text = "I was in the boss hall with Saria. The door shut and did not open again! It should have opened after the "
             "fight. My address is 192.168.1.20 by the way.";
    r.picture = true;
    r.module = "0.15.3";
    r.protocol = 47;
    r.role = "guest";
    r.players = 2;
    r.scene = "Deku Tree";
    r.room = 3;
    r.pos = {120.2f, -39.8f, 2210.0f};
    return r;
}

// Waits (at most 10 s) until `done` says so.
template <typename F>
bool Until(F done) {
    for (int i = 0; i < 1000; ++i) {
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

struct Shot {   // Longshot's picture of a frame, where it saves the window's
    fs::path path;
    explicit Shot(const fs::path& root) : path(root / "screenshots" / "system" / "squadala" / "report.png") {
        CoopReportPicture::Rgb big;
        big.width = 1280, big.height = 720;
        big.rgb.assign(1280u * 720u * 3u, 90);
        Write(path, CoopReportPicture::Png(big));
    }
};
}  // namespace

TEST_CASE("player report: report.json is the golden file's") {
    std::string want = Read(fs::path(COOP_TEST_SOURCE_DIR) / "fixtures" / "player-report" / "request-v1" / "report.json");
    std::string have = Json(Golden());
    while (!want.empty() && (want.back() == '\n' || want.back() == '\r')) want.pop_back();
    REQUIRE(have.back() == '\n');
    have.pop_back();
    CHECK(have == want);
}

TEST_CASE("player report: report.json with nothing known is still whole, its words safe") {
    Report r;
    r.id = kId;
    r.text = "  a \"quote\"\nand a \\ and\ta tab \x01 caf\xC3\xA9 \xFF ";
    r.pos = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 0.0f};
    const auto v = CoopModJson::Parse(Json(r));
    REQUIRE(v);
    CHECK(v->Text("kind") == "other");
    CHECK(v->Text("scene") == "title");
    CHECK(v->Number("room") == -1);
    CHECK(v->Text("role") == "solo");
    CHECK(v->Text("text") == "a \"quote\" and a \\ and a tab  caf\xC3\xA9");
    CHECK(v->Text("made") == "1970-01-01T00:00:00Z");
}

TEST_CASE("player report: the words are one line of at most 500 characters") {
    std::string many;
    for (int i = 0; i < 600; ++i) many += "\xC3\xA9";
    CHECK(Words(many).size() == kMaxChars * 2);
    CHECK(Words(" \n ").empty());
}

TEST_CASE("player report: something picked or ten letters, else no Send") {
    CHECK_FALSE(CanSend(-1, ""));
    CHECK_FALSE(CanSend(-1, "   too few   "));
    CHECK(CanSend(-1, "ten letters"));
    CHECK(CanSend(0, ""));
    CHECK_FALSE(CanSend(static_cast<int>(kKinds.size()), ""));
}

TEST_CASE("player report: an id is 32 hex digits, each its own") {
    const std::string a = NewId(), b = NewId();
    CHECK(IdOk(a));
    CHECK(a != b);
    CHECK_FALSE(IdOk("5F0C2A7BE19D4C3F8A61D2E4B7093C15"));
    CHECK_FALSE(IdOk("../../etc"));
}

TEST_CASE("player report: an id to the wire's bytes and back, and in report.json as what ours goes beside") {
    const auto bytes = ToBytes(kId);
    REQUIRE(bytes);
    CHECK((*bytes)[0] == 0x5f);
    CHECK((*bytes)[15] == 0x15);
    CHECK(ToId(*bytes) == kId);
    CHECK_FALSE(ToBytes(""));
    CHECK_FALSE(ToBytes("5F0C2A7BE19D4C3F8A61D2E4B7093C15"));
    Report r;
    r.id = NewId();
    r.about = kId;
    CHECK(CoopModJson::Parse(Json(r))->Text("about") == kId);
    r.about = "x\"";
    CHECK(CoopModJson::Parse(Json(r))->Text("about") == "");
}

TEST_CASE("player report: another player's report: the newest, not swapped while the page shows, half an hour") {
    const std::string a(32, 'a'), b(32, 'b');
    Offers o;
    o.Step(false, 0);
    CHECK_FALSE(o.Open());
    o.Take({a, "Saria", 1000});
    o.Step(false, 1000);
    REQUIRE(o.Open());
    CHECK(o.Open()->name == "Saria");
    o.Take({b, "Zelda", 2000});
    o.Step(true, 2000);
    CHECK(o.Open()->id == a);   // (the page shows it)
    o.Step(true, 1000 + 2 * Offers::kKeepMs);
    CHECK(o.Open()->id == a);
    o.Step(false, 3000);
    CHECK(o.Open()->id == b);
    o.Done("");
    o.Done(a);
    CHECK(o.Open());
    o.Step(false, 2000 + Offers::kKeepMs);
    CHECK(o.Open());
    o.Step(false, 2001 + Offers::kKeepMs);
    CHECK_FALSE(o.Open());
    o.Take({a, "Saria", 5000});
    o.Step(false, 5000);
    o.Done(a);
    CHECK_FALSE(o.Open());
}

TEST_CASE("player report: one every 2 minutes, 3 an hour") {
    CHECK(WaitFor("", kNow).minutes == 0);
    std::string sent = SentAfter("", kNow);
    CHECK(WaitFor(sent, kNow + 1).minutes == 2);
    CHECK_FALSE(WaitFor(sent, kNow + 1).hour);
    CHECK(WaitFor(sent, kNow + 119).minutes == 1);
    CHECK(WaitFor(sent, kNow + 120).minutes == 0);
    sent = SentAfter(sent, kNow + 200);
    sent = SentAfter(sent, kNow + 400);
    CHECK(WaitFor(sent, kNow + 1000).hour);
    CHECK(WaitFor(sent, kNow + 1000).minutes == 44);   // (the first leaves the hour at +3600)
    CHECK(WaitFor(sent, kNow + 3600).minutes == 0);
    // times past the hour are dropped; a clock set back, a broken line and a Windows line end never block
    CHECK(SentAfter(sent, kNow + 3700) == std::to_string(kNow + 200) + "\n" + std::to_string(kNow + 400) + "\n" +
                                              std::to_string(kNow + 3700) + "\n");
    CHECK(WaitFor(std::to_string(kNow + 9999) + "\nabc\n\n", kNow).minutes == 0);
    CHECK(WaitFor(std::to_string(kNow - 60) + "\r\n", kNow).minutes == 1);
}

TEST_CASE("player report: the kit's answers") {
    CHECK(ReadResult("sent 123\r\n") == Status{State::kSent, 123});
    CHECK(ReadResult("sent") == Status{State::kSent, 0});
    CHECK(ReadResult("sent #x") == Status{State::kSent, 0});
    CHECK(ReadResult("kept offline") == Status{State::kOffline, 0});
    CHECK(ReadResult("kept dev") == Status{State::kDev, 0});
    CHECK(ReadResult("limit") == Status{State::kLimit, 0});
    CHECK(ReadResult("held bot too old\n") == Status{State::kHeld, 0});
    CHECK_FALSE(ReadResult(""));
    CHECK_FALSE(ReadResult("something else"));
    CHECK(Said({State::kSent, 123}) == "Sent (report #123). Thank you!");
    CHECK(Said({State::kHourFull, 7}) == "3 reports this hour: try again in 7 min.");
    CHECK(Said({}).empty());
}

TEST_CASE("player report: the lines in play fit one page of the game's banner, in every language") {
    const std::vector<Status> all{{State::kSent, 0}, {State::kSent, 99999}, {State::kOffline, 0}, {State::kKept, 0},
                                  {State::kDev, 0}, {State::kLimit, 0}, {State::kHeld, 0}, {State::kFailed, 0}};
    std::vector<const char*> codes{"en"};
    for (int i = 0; i < CoopI18n::kLangCount; ++i) codes.push_back(CoopI18n::kLangs[i].code);
    for (const char* code : codes) {
        CoopI18n::ForceLanguage(code);
        std::vector<std::string> lines{CoopI18n::Tr(CoopPlayerReport::kOfferWhere),
                                       CoopI18n::TrAround("", "Wolfgang Kokiri", CoopPlayerReport::kOfferSent)};
        for (const Status& s : all) lines.push_back(CoopI18n::Tr(CoopPlayerReport::Told(s)));
        for (const std::string& line : lines) {
            CHECK_FALSE(line.empty());
            CHECK_MESSAGE(CoopNativeUi::BannerPages(line, CoopNativeUi::kBannerWidth).size() == 1, code << ": " << line);
        }
    }
    CoopI18n::ForceLanguage(nullptr);
    for (const State quiet : {State::kNone, State::kSending, State::kTooSoon, State::kHourFull}) {
        CHECK(CoopPlayerReport::Told({quiet, 1}).empty());   // (the page says it)
    }
    for (const State kept : {State::kOffline, State::kKept, State::kDev}) {
        CHECK(CoopPlayerReport::Told({kept, 0}).find("kept on this PC") != std::string::npos);
        CHECK(CoopPlayerReport::Brief({kept, 0}) == "Kept");
    }
    CHECK(CoopPlayerReport::Refused({State::kTooSoon, 2}));
    CHECK_FALSE(CoopPlayerReport::Refused({State::kSent, 2}));
}

TEST_CASE("player report: the version is always named") {
    using CoopPlayerReport::ModuleVersion;
    CHECK(ModuleVersion("v0.15.2", "v0.15.2") == "0.15.2");
    CHECK(ModuleVersion("v0.14.2-3613-gb0bae8967", "") == "0.14.2-3613-gb0bae8967");   // (no kit's VERSION.txt: "?" before)
    CHECK(ModuleVersion("b0bae8967", "v0.15.2") == "0.15.2");   // (a build that saw no tag)
    CHECK(ModuleVersion("b0bae8967", "") == "b0bae8967");
    CHECK(ModuleVersion("unknown", "v0.15.2") == "0.15.2");
    CHECK(ModuleVersion("unknown", "").empty());
}

TEST_CASE("player report: the request: the marker before report.json, nothing left of a failed one") {
    const fs::path root = ModTestDir("player-report");
    const fs::path dir = root / "coop-player" / kId;
    int markers = 0;
    std::string why;
    REQUIRE(WriteRequest(root, Golden(), "PNG", [&] {
        ++markers;
        CHECK_FALSE(fs::exists(dir / "report.json"));   // (the kit looks only once it is there)
        CHECK(fs::exists(dir / "picture.png"));
    }, &why));
    CHECK(markers == 1);
    CHECK(Read(dir / "report.json") == Json(Golden()));
    CHECK(Read(dir / "picture.png") == "PNG");
    CHECK_FALSE(fs::exists(dir / "report.tmp"));
    CHECK(Marker(kId) == std::string("coop: player report ") + kId + " sent to the kit");
    // no picture made: the report says so
    Report bare = Golden();
    bare.id = NewId();
    REQUIRE(WriteRequest(root, bare, "", {}, &why));
    CHECK(CoopModJson::Parse(Read(root / "coop-player" / bare.id / "report.json"))->Bool("picture") == false);
    CHECK_FALSE(fs::exists(root / "coop-player" / bare.id / "picture.png"));
    // an id that is none, no folder, a file in the folder's place
    Report bad = Golden();
    bad.id = "../x";
    CHECK_FALSE(WriteRequest(root, bad, "", {}, &why));
    CHECK_FALSE(WriteRequest({}, Golden(), "", {}, &why));
    Write(root / "file", "x");
    CHECK_FALSE(WriteRequest(root / "file", Golden(), "", {}, &why));
    CHECK_FALSE(why.empty());
}

TEST_CASE("player report: only the window's own screenshot is read and deleted") {
    CHECK(OurShot("/home/x/screenshots/system/squadala/report.png"));
    CHECK_FALSE(OurShot("/home/x/screenshots/system/squadala/other.png"));
    CHECK_FALSE(OurShot("/home/x/screenshots/some/photo/report.png"));
    CHECK_FALSE(OurShot("report.png"));
    CHECK_FALSE(OurShot(""));
}

TEST_CASE("player report: the desk: a picture, Send, the kit's answer") {
    const fs::path root = ModTestDir("player-report");
    const Shot shot(root);
    std::atomic<std::int64_t> now{kNow};
    std::mutex log_mutex;
    std::vector<std::string> log;
    Desk::Hooks h;
    h.log = [&](const std::string& s) { std::lock_guard lock(log_mutex); log.push_back(s); };
    h.room = [](const std::string& scene, const std::array<float, 3>&) { return std::optional<int>(scene == "Deku Tree" ? 5 : 9); };
    h.now_s = [&] { return now.load(); };
    h.step_ms = 10, h.kept_ms = 50;
    Desk desk(h);
    CHECK(desk.Look().picture == Desk::Picture::kNone);
    desk.Take(shot.path);
    REQUIRE(Until([&] { return desk.Look().picture == Desk::Picture::kReady; }));
    CHECK_FALSE(fs::exists(shot.path));   // (Longshot's whole picture does not stay)
    const auto preview = desk.Look().preview;
    REQUIRE(preview);
    CHECK(preview->width == 96);
    CHECK(preview->height == 54);
    CHECK(preview->rgb.size() == 96u * 54u * 4u);

    Report r = Golden();
    r.room = -1;
    desk.Send(root, r);
    REQUIRE(Until([&] { return desk.Look().written == kId; }));
    const fs::path dir = root / "coop-player" / kId;
    const auto v = CoopModJson::Parse(Read(dir / "report.json"));
    REQUIRE(v);
    CHECK(v->Number("room") == 5);
    CHECK(v->Bool("picture") == true);
    const auto small = CoopPng::Load(dir / "picture.png");
    REQUIRE(small);
    CHECK(small->width == 640);
    CHECK(small->height == 360);
    {
        std::lock_guard lock(log_mutex);
        CHECK(std::count(log.begin(), log.end(), Marker(kId)) == 1);
    }
    // no kit beside the game: said as kept; its answer later is said all the same
    REQUIRE(Until([&] { return desk.Look().status.state == State::kKept; }));
    Write(dir / "result.txt", "kept offline\n");
    REQUIRE(Until([&] { return desk.Look().status.state == State::kOffline; }));
    // the page opened again: the same answer is not said twice, nor over a new Send's refusal
    desk.Clear();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(desk.Look().status.state == State::kNone);
    Report soon = Golden();
    soon.id = NewId();
    desk.Send(root, soon);
    REQUIRE(Until([&] { return desk.Look().status.state == State::kTooSoon; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(desk.Look().status.state == State::kTooSoon);
    Write(dir / "result.txt", "sent 77\n");
    REQUIRE(Until([&] { return desk.Look().status == Status{State::kSent, 77}; }));
    // the next one at once: refused, nothing written
    Report again = Golden();
    again.id = NewId();
    desk.Send(root, again);
    REQUIRE(Until([&] { return desk.Look().status.state != State::kSending; }));
    CHECK(desk.Look().status == Status{State::kTooSoon, 2});
    CHECK_FALSE(fs::exists(root / "coop-player" / again.id));
    // later, the picture dropped: a report with none
    now = kNow + 500;
    desk.Drop();
    CHECK(desk.Look().preview == nullptr);
    desk.Send(root, again);
    REQUIRE(Until([&] { return desk.Look().written == again.id; }));
    CHECK_FALSE(fs::exists(root / "coop-player" / again.id / "picture.png"));
    desk.Stop();
    desk.Stop();
    desk.Send(root, r);   // (after the end: nothing, no thread)
}

TEST_CASE("player report: the desk: a picture that is none, another program's file kept, a disk that refuses") {
    const fs::path root = ModTestDir("player-report");
    Desk::Hooks h;
    h.step_ms = 10;
    Desk desk(h);
    const fs::path ours = root / "screenshots" / "system" / "squadala" / "report.png", other = root / "holiday.png";
    Write(ours, "not a picture");
    Write(other, "someone's");
    desk.Take(ours);
    REQUIRE(Until([&] { return desk.Look().picture == Desk::Picture::kNone; }));
    CHECK_FALSE(fs::exists(ours));
    desk.Take(other);
    REQUIRE(Until([&] { return desk.Look().picture == Desk::Picture::kNone; }));
    CHECK(fs::exists(other));
    Write(ours, "unwanted");
    desk.Discard(ours);
    desk.Discard(other);
    REQUIRE(Until([&] { return !fs::exists(ours); }));
    CHECK(fs::exists(other));
    Report r = Golden();
    desk.Send(other, r);   // (a file where the folder should be)
    REQUIRE(Until([&] { return desk.Look().status.state == State::kFailed; }));
    CHECK(desk.Look().written.empty());
}
