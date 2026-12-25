// SPDX-License-Identifier: GPL-3.0-or-later
// The wait for our own game's save before a trip (hookshot/src/coop_save_first.h): Trial of Courage's Start run, and a
// player's own Join with their file loaded.
#include <doctest/doctest.h>

#include "../test_temp.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

#include "coop_save_first.h"

using namespace CoopSaveFirst;

namespace {

using What = Wait::What;
using Line = Wait::Line;
using Ask = Wait::Ask;
using Gate = Wait::Gate;

const std::filesystem::file_time_type kThen{std::chrono::seconds(1000)};

// A wait stepped every 20 ms, with what the game and the folder say now.
struct Run {
    Wait wait;
    std::uint64_t now = 50000;
    bool menu = false;
    bool title = false;
    Gate gate = Gate::waiting;
    std::optional<std::uint64_t> left_us;
    std::optional<Slot> slot;
    int close_menu = 0, cooling = 0, asked = 0, looks = 0;
    std::optional<std::uint64_t> secs;

    explicit Run(bool menu_up = false) : menu(menu_up) { wait.Start(now, menu_up); }
    Wait::Result Step(std::uint64_t dt = 20) {
        now += dt;
        const Wait::Result r = wait.Step({now, menu, title, gate, left_us}, [this] { return ++looks, slot; });
        close_menu += r.line == Line::close_menu;
        if (r.line == Line::cooling) ++cooling, secs = r.secs;
        asked += r.ask != Ask::none;
        return r;
    }
    // Until the wait ends or `ms` went by.
    Wait::Result For(std::uint64_t ms) {
        Wait::Result r;
        for (const std::uint64_t end = now + ms; now < end && r.what == What::wait;) r = Step();
        return r;
    }
};

}  // namespace

TEST_CASE("save first: a new slot is the save once its last write is kSaveSettleMs old") {
    Run w;
    CHECK(w.For(1000).what == What::wait);
    w.slot = Slot{"own/slot_02", kThen};
    CHECK(w.For(400).what == What::wait);
    CHECK(w.wait.Seen());
    w.slot->second += std::chrono::seconds(1);   // (written once more: settles anew)
    CHECK(w.For(kSaveSettleMs - 40).what == What::wait);
    const auto r = w.For(200);
    CHECK(r.what == What::saved);
    CHECK(r.slot == "own/slot_02");
    CHECK(w.close_menu + w.cooling + w.asked == 0);
}

TEST_CASE("save first: the folder is looked at every kSaveLookMs, not every frame") {
    Run w;
    w.For(2000);
    CHECK(w.looks <= 21);
    CHECK(w.looks >= 19);
}

TEST_CASE("save first: the game's autosave off: refused at once, but not once the new save is there") {
    Run w;
    w.gate = Gate::off;
    CHECK(w.Step().what == What::refused_off);
    Run v;
    v.slot = Slot{"own/slot_00", kThen};
    CHECK(v.For(200).what == What::wait);
    v.gate = Gate::off;
    CHECK(v.For(1000).what == What::saved);
}

TEST_CASE("save first: on the title by hand: nothing to save") {
    Run w;
    w.title = true;
    CHECK(w.Step().what == What::on_title);
}

TEST_CASE("save first: the menu shut and no save: given up after kSaveWaitMs, held when the gate took the ask") {
    for (const bool taken : {false, true}) {
        Run w;
        if (taken) w.gate = Gate::taken;
        CHECK(w.For(kSaveWaitMs).what == What::wait);
        CHECK(w.For(500).what == (taken ? What::refused_held : What::refused_none));
    }
}

TEST_CASE("save first: the cooldown is not part of the wait, told once with its seconds") {
    Run w;
    w.gate = Gate::cooldown;
    CHECK(w.For(500).what == What::wait);
    CHECK(w.cooling == 0);   // (not measured yet)
    w.left_us = 11'200'000;
    CHECK(w.For(20000).what == What::wait);
    CHECK(w.cooling == 1);
    CHECK(w.secs == 12);
    w.gate = Gate::taken;
    w.slot = Slot{"own/slot_01", kThen};
    CHECK(w.For(1000).what == What::saved);

    Run v;   // (never measured: told after kCoolLineMs, without a number; capped at kSaveCoolCapMs)
    v.gate = Gate::cooldown;
    CHECK(v.For(kSaveCoolCapMs).what == What::wait);
    CHECK(v.cooling == 1);
    CHECK_FALSE(v.secs.has_value());
    CHECK(v.For(500).what == What::refused_none);
}

TEST_CASE("save first: the menu up: its line once, its time apart, asked again when it shuts") {
    Run w(true);
    CHECK(w.For(kMenuLineMs).what == What::wait);
    CHECK(w.close_menu == 0);
    CHECK(w.For(70000).what == What::wait);   // (past kSaveCapMs: not counted)
    CHECK(w.close_menu == 1);
    CHECK(w.asked == 0);
    w.menu = false;
    CHECK(w.Step().ask == Ask::menu_shut);
    CHECK(w.Step().ask == Ask::none);
    CHECK(w.For(5000).what == What::wait);

    Run v(true);
    CHECK(v.For(kSaveMenuCapMs).what == What::wait);
    CHECK(v.For(500).what == What::refused_menu);
    CHECK(v.wait.MenuMs() > kSaveMenuCapMs);
}

TEST_CASE("save first: the ask's window ended refused: asked again, but not under the menu, not with the save there") {
    Run w;
    w.gate = Gate::ended;
    CHECK(w.Step().ask == Ask::ended);
    w.gate = Gate::waiting;
    CHECK(w.Step().ask == Ask::none);
    w.menu = true;
    w.gate = Gate::ended;
    CHECK(w.Step().ask == Ask::none);
    Run v;
    v.slot = Slot{"own/slot_00", kThen};
    v.For(200);
    v.gate = Gate::ended;
    CHECK(v.Step().ask == Ask::none);
}

TEST_CASE("save first: a caller that holds its ask back: the menu's time and line only, then the wait from the ask") {
    Run w(true);
    int lines = 0;
    for (int i = 0; i < 1000; ++i) {
        bool line = false;
        CHECK(w.wait.Hold(w.now += 20, true, line) == 20);
        lines += line;
    }
    CHECK(lines == 1);
    CHECK(w.wait.MenuMs() == 20000);
    w.menu = false;
    bool line = false;
    w.wait.Hold(w.now += 20, false, line);
    CHECK_FALSE(line);
    CHECK(w.wait.MenuMs() == 20000);
    w.wait.Asked(w.now);
    CHECK(w.For(kSaveWaitMs).what == What::wait);
    CHECK(w.asked == 0);
    CHECK(w.For(500).what == What::refused_none);
}

TEST_CASE("save first: the new slot of a folder: by its own time, also a new one, never one unchanged or half made") {
    namespace fs = std::filesystem;
    const fs::path dir = ModTestDir("save_first_slots");
    const auto put = [&](const std::string& slot, std::filesystem::file_time_type t) {
        fs::create_directories(dir / slot);
        const fs::path f = dir / slot / std::string(coop::host::save::kSlotFiles[0]);
        std::ofstream(f) << "x";
        fs::last_write_time(f, t);
    };
    const auto base = fs::file_time_type::clock::now();
    put("slot_00", base);
    put("slot_01", base + std::chrono::hours(48));   // (dated ahead: the PC's clock was set back)
    fs::create_directories(dir / "slot_02");         // (no progress.sav yet)
    put("other", base);
    const SlotTimes before = SlotsOf(dir.string());
    CHECK(before.size() == 2);
    CHECK_FALSE(NewSlot(dir.string(), before).has_value());
    put("slot_02", base + std::chrono::seconds(5));
    auto got = NewSlot(dir.string(), before);
    REQUIRE(got.has_value());
    CHECK(fs::path(got->first).filename() == "slot_02");
    put("slot_00", base + std::chrono::seconds(9));
    got = NewSlot(dir.string(), before);
    REQUIRE(got.has_value());
    CHECK(fs::path(got->first).filename() == "slot_00");
    CHECK_FALSE(NewSlot((dir / "none").string(), {}).has_value());
}

// fix-rejoin-from-boss-room-0152: in a boss room every Join asked the save again and was refused again, so a player who
// left there never got back to their friends.
TEST_CASE("a join after a refused save: asked where the game does not save, never the same refusal again") {
    // The boss room: the gate refuses with a player state until the wait gives up; the player's next Join asks.
    Run boss;
    boss.gate = Gate::other;
    const What what = boss.For(120000).what;
    CHECK(what == What::refused_none);
    CHECK(RefusedBy(what, false) == Refused::place);
    CHECK(AfterRefusal(Refused::place, false, std::nullopt, 5000) == NextJoin::ask);
    CHECK(RefusedBy(What::refused_held, false) == Refused::place);
    // The game saved since (a door out of that room): it saves where Link is now, so that is asked again.
    CHECK(AfterRefusal(Refused::place, false, 1000, 5000) == NextJoin::save);
    // A while later in the same room (the fight won, nothing saved since): the save is tried again, never "go without".
    CHECK(AfterRefusal(Refused::place, false, std::nullopt, kRefusalKeptMs) == NextJoin::ask);
    CHECK(AfterRefusal(Refused::place, false, std::nullopt, kRefusalKeptMs + 1) == NextJoin::save);
    CHECK(AfterRefusal(Refused::off, false, std::nullopt, kRefusalKeptMs + 1) == NextJoin::ask);
    // Autosave off: "Save in System, then Join again" does what it says; an old save asks.
    CHECK(RefusedBy(What::refused_off, false) == Refused::off);
    CHECK(RefusedBy(What::refused_off, true) == Refused::off);
    CHECK(AfterRefusal(Refused::off, false, std::nullopt, 5000) == NextJoin::ask);
    CHECK(AfterRefusal(Refused::off, false, 5000, 5000) == NextJoin::saved);
    CHECK(AfterRefusal(Refused::off, false, kHandSaveMs + 1, 5000) == NextJoin::ask);
    // What the player can end: the open menu, an enemy form.
    CHECK(RefusedBy(What::refused_menu, false) == Refused::passing);
    CHECK(RefusedBy(What::refused_none, true) == Refused::passing);
    CHECK(AfterRefusal(Refused::passing, false, std::nullopt, 5000) == NextJoin::save);
    // A drop's try never asks and never goes without the save.
    for (const Refused why : {Refused::passing, Refused::place, Refused::off}) {
        CHECK(AfterRefusal(why, true, std::nullopt, 5000) == NextJoin::save);
        CHECK(AfterRefusal(why, true, 1000, 5000) == NextJoin::save);
    }
}

TEST_CASE("the question's last save: the folder's newest slot, its age in words") {
    using std::chrono::seconds;
    const auto now = kThen + seconds(100000);
    CHECK_FALSE(LastSaveOf({}, now).any);
    const LastSave s = LastSaveOf({{"slot_00", now - seconds(90)}, {"slot_01", now - seconds(4000)}}, now);
    REQUIRE(s.age_ms.has_value());
    CHECK(*s.age_ms == 90000);
    CHECK(LastSaveWords(s) == "Your last save is 1 minute old.");
    CHECK(LastSaveWords({}) == "You have no save to go back to.");
    CHECK(LastSaveWords({true, 59999}) == "Your last save is under a minute old.");
    CHECK(LastSaveWords({true, 119 * 60000}) == "Your last save is 119 minutes old.");
    CHECK(LastSaveWords({true, 120 * 60000}) == "Your last save is 2 hours old.");
    CHECK(LastSaveWords({true, 48ULL * 3600000}) == "Your last save is 2 days old.");
    // (dated ahead of the PC's clock: nothing is said of its age)
    CHECK(LastSaveWords(LastSaveOf({{"slot_00", now + seconds(60)}}, now)).empty());
}
