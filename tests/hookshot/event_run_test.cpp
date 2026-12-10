// design-pause-run-v2 phase 1: the event run's pure parts (hookshot/src/coop_event_run.h, lichii/hook/coop_event_shield.h).
#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "coop_event_run.h"
#include "coop_event_shield.h"

using namespace CoopEventRun;

TEST_CASE("event run: the plan refuses only the event kinds (0, and 4 from the hide-thoroughly site), for a non-member, in force, no load, no kept event") {
    constexpr std::uint64_t kThorough = addr::kHideThoroughlySite, kOther = 0x123456;
    CHECK(kThorough == 0xb8e068);  // 0x80bae068 - main at 0x80020000
    for (const bool in_force : {false, true})
        for (std::uint32_t kind = 0; kind < 8; ++kind)
            for (const std::uint64_t site : {kThorough, kOther, std::uint64_t{0}})
                for (const bool member : {false, true})
                    for (const bool load : {false, true})
                        for (const bool kept : {false, true}) {
                            const bool refuse = in_force && (kind == 0 || (kind == 4 && site == kThorough)) && !member &&
                                                !load && !kept;
                            CHECK((EventRunPlan(in_force, kind, site, member, load, kept) == Answer::refuse) == refuse);
                        }
    // Solo / co-op idle / option off: every call is the game's.
    CHECK(EventRunPlan(false, 0, kOther, false, false, false) == Answer::apply);
    CHECK(EventRunPlan(true, 0, kOther, false, false, false) == Answer::refuse);
    // The game's other kinds stay the game's: the actor manager's (1), 2, 3, 5, from any site.
    for (const std::uint32_t kind : {1u, 2u, 3u, 5u}) {
        CHECK(EventRunPlan(true, kind, kOther, false, false, false) == Answer::apply);
        CHECK(EventRunPlan(true, kind, kThorough, false, false, false) == Answer::apply);
    }
    // Review of 4e7701004: kind 4 from the seven variable-kind callers (data-driven kinds, e.g. the AI
    // OneShotRequestPauseOwn's return 0x8293e9ac - main) is the game's; only f_80badf90's call is refused.
    for (const std::uint64_t caller : {0x80b29c80ull, 0x82ebcae4ull, 0x8114983cull, 0x802e8a24ull, 0x82dda298ull,
                                       0x83af3d84ull, 0x8293e9acull}) {
        CAPTURE(caller);
        CHECK(EventRunPlan(true, 4, caller - 0x80020000, false, false, false) == Answer::apply);
    }
    CHECK(EventRunPlan(true, 4, kThorough, false, false, false) == Answer::refuse);
}

// design-pause-run-v2 phase 2: the cutscenes. Each NonEventMemberPauseType -> the kinds its event asks for -> the plan.
TEST_CASE("event run: the hide types (ObstacleHide / AllHide / AllHideThoroughly) run too: pause refused, hiding left to the game") {
    REQUIRE(std::size(kSettingKinds) == 4);
    for (std::size_t i = 0; i < std::size(kSettingKinds); ++i) CHECK(static_cast<std::size_t>(kSettingKinds[i].setting) == i);
    const auto row = [](Setting s) { return kSettingKinds[static_cast<std::size_t>(s)]; };
    // None: the game's own world-runs events ask for nothing; AllPause: the walk only (phase 1).
    CHECK(!row(Setting::none).walk);
    CHECK(!row(Setting::none).thoroughly);
    CHECK(row(Setting::all_pause).walk);
    CHECK(!row(Setting::all_pause).hides);
    // The three hide types (AllPauseAndObstacleHide, AllPauseAndAllHide = the same value 2, AllPauseAndAllHideThoroughly).
    CHECK(row(Setting::obstacle_hide).walk);
    CHECK(row(Setting::obstacle_hide).hides);
    CHECK(!row(Setting::obstacle_hide).thoroughly);
    CHECK(row(Setting::all_hide_thoroughly).walk);
    CHECK(row(Setting::all_hide_thoroughly).thoroughly);
    CHECK(row(Setting::all_hide_thoroughly).hides);
    CHECK(RefusedKind(kEventKind, 0));
    CHECK(RefusedKind(kHideThoroughlyKind, addr::kHideThoroughlySite));
    CHECK_FALSE(RefusedKind(kHideThoroughlyKind, 0));
    for (const auto& r : kSettingKinds) {
        std::vector<std::uint32_t> kinds;
        if (r.walk) kinds.push_back(kEventKind);
        if (r.thoroughly) kinds.push_back(kHideThoroughlyKind);
        for (const std::uint32_t kind : kinds) {
            // (the walk's kind 0 from 0x80f67188; kind 4 from f_80badf90's site)
            const std::uint64_t site = kind == kHideThoroughlyKind ? addr::kHideThoroughlySite : 0x80f67188 - 0x80020000;
            CAPTURE(static_cast<std::uint32_t>(r.setting));
            CAPTURE(kind);
            // A session with the option in force: every non-member asked for keeps running (hidden or not).
            CHECK(EventRunPlan(true, kind, site, false, false, false) == Answer::refuse);
            // The cast, a scene load, a kept event, solo: the game's pause, as in solo.
            CHECK(EventRunPlan(true, kind, site, true, false, false) == Answer::apply);
            CHECK(EventRunPlan(true, kind, site, false, true, false) == Answer::apply);
            CHECK(EventRunPlan(true, kind, site, false, false, true) == Answer::apply);
            CHECK(EventRunPlan(false, kind, site, false, false, false) == Answer::apply);
        }
    }
    // The kept table holds no story cutscene: Dm_Ending_0000 / Dm_Kokiri_0090 / Dm_SageRoom_0027 (the three
    // AllHideThoroughly rows) and the Dm_* hide-kind cutscenes run; only the title's and the credits' Dm_ are kept.
    for (const std::string_view name : {"Dm_Ending_0000", "Dm_Kokiri_0090", "Dm_SageRoom_0027", "Dm_SY_Get"})
        CHECK_FALSE(KeptName(name));
    CHECK(KeptName("Dm_StaffCredit_0000"));
}

namespace {
struct Memory {
    std::map<std::uint64_t, std::uint64_t> words;
    std::set<std::uint64_t> unreadable;
    ReadFn Fn() {
        return [this](std::uint64_t a, void* out, std::size_t n) {
            if (n != 8 || unreadable.count(a)) return false;
            const auto it = words.find(a);
            const std::uint64_t v = it == words.end() ? 0 : it->second;
            std::memcpy(out, &v, 8);
            return true;
        };
    }
};
}  // namespace

TEST_CASE("event run: the member test is the game's walk's (components +0x88 -> +0x18, four event slots)") {
    Memory m;
    const std::uint64_t actor = 0x1000, comps = 0x2000, ev = 0x3000, table = 0x4000;
    CHECK_FALSE(IsMember(m.Fn(), actor));  // no components: in no event
    m.words[actor + 0x270] = comps;
    CHECK_FALSE(IsMember(m.Fn(), actor));  // no event component
    m.words[comps + 0x88] = ev;
    CHECK_FALSE(IsMember(m.Fn(), actor));  // no table
    m.words[ev + 0x18] = table;
    CHECK_FALSE(IsMember(m.Fn(), actor));  // all four slots empty
    for (const std::uint64_t slot : {0x10ull, 0x48ull, 0x80ull, 0xb8ull}) {
        m.words[table + slot] = 0x5000;
        CHECK(IsMember(m.Fn(), actor));
        m.words[table + slot] = 0;
    }
    CHECK_FALSE(IsMember(m.Fn(), actor));
    // A read that fails is never a refusal (treated as a member).
    m.unreadable.insert(table + 0x48);
    CHECK(IsMember(m.Fn(), actor));
    CHECK(IsMember(m.Fn(), 0));
    CHECK(IsMember(ReadFn{}, actor));
}

TEST_CASE("event run: the kept table is the appendix's 24 event names + DefaultBootEvent, matched exactly") {
    const auto& names = KeptNames();
    CHECK(names.size() == 25);
    std::set<std::string_view> unique(names.begin(), names.end());
    CHECK(unique.size() == names.size());
    for (const std::string_view n : {"DmF_SY_GameOver", "DreamWorld_GameOver", "MiniGame_BombchuBowling_GameOver",
                                     "MiniGame_DampeRace_GameOver", "MiniGame_Diving_GameOver", "MiniGame_Fishing_GameOver",
                                     "MiniGame_Fishing_GameOver_Adult", "MiniGame_Fishing_GameOver_Child",
                                     "MiniGame_HitTarget_GameOver", "Minigame_FindOutCucco_GameOver",
                                     "MiniGame_ChoiceTreasure_GameOver", "FaroreWind", "FaroreWindArrive",
                                     "Opening_LoadingKokiriForest", "TitleEventBase", "Title_Background", "Dm_Title_0005",
                                     "Dm_Title_0045", "Dm_Title_0055", "Dm_Title_0065", "Dm_Title_0075", "Dm_Title_0095",
                                     "Dm_StaffCredit_0000", "Dm_StaffCredit_0005", "DefaultBootEvent"}) {
        CHECK_MESSAGE(KeptName(n), n);
    }
    // Exact, never a prefix: entry points and look-alikes are not kept.
    for (const std::string_view n : {"GameOver", "Start", "None", "FaroreWind_Arrive", "Dm_Title", "Dm_Title_00",
                                     "Dm_StaffCredit_0000x", "Delayed_GameOver", "WarpEvent", "Dm_SY_Get", "", "faroreWind",
                                     "DefaultBootEvent_", "defaultBootEvent", "DefaultBoot"}) {
        CHECK_FALSE_MESSAGE(KeptName(n), n);
    }
}

TEST_CASE("event run: a kept event keeps the game's pause for its own length, scene changes inside it too") {
    KeptLatch l;
    CHECK_FALSE(l.Kept(true, false, 0));                 // nothing taken yet
    l.Request("Dm_StaffCredit_0000", false, 0);          // not taken: nothing
    CHECK_FALSE(l.On());
    l.Request("Dm_StaffCredit_0000", true, 100);
    CHECK(l.Kept(false, false, 110));                    // taken, not run yet
    CHECK(l.Kept(true, false, 200));                     // runs
    CHECK(l.Kept(false, true, 60000));                   // its own scene change (a load): still kept, past 30 s too
    CHECK(l.Kept(true, false, 120000));                  // runs again after the load
    CHECK_FALSE(l.Kept(false, false, 120100));           // its end: the event word off outside a load
    CHECK_FALSE(l.FellBack());
    CHECK_FALSE(l.Kept(true, false, 120200));            // a later event is not kept
}

TEST_CASE("event run: another request taken ends the kept latch, a not-kept request never sets it") {
    KeptLatch l;
    l.Request("Dm_SY_Get", true, 0);
    CHECK_FALSE(l.Kept(true, false, 1));
    l.Request("FaroreWind", true, 10);
    CHECK(l.Kept(true, false, 20));
    l.Request("Dm_SY_Get", false, 30);                   // not taken: the kept one is still the taken one
    CHECK(l.Kept(true, false, 40));
    l.Request("Dm_SY_Get", true, 50);                    // taken: no longer the taken one
    CHECK_FALSE(l.Kept(true, false, 60));
}

TEST_CASE("event run: the fallback when no run is seen: the next load's end or 30 s, said once") {
    KeptLatch a;
    a.Request("DmF_SY_GameOver", true, 1000);
    CHECK(a.Kept(false, false, 1000 + kKeptNoRunMs - 1));
    CHECK_FALSE(a.Kept(false, false, 1000 + kKeptNoRunMs));
    CHECK(a.FellBack());
    CHECK(a.Name() == "DmF_SY_GameOver");
    CHECK_FALSE(a.FellBack());                           // once
    KeptLatch b;
    b.Request("FaroreWindArrive", true, 0);
    CHECK(b.Kept(false, true, 10));                      // a load, no run seen
    CHECK_FALSE(b.Kept(false, false, 20));               // the load's end
    CHECK(b.FellBack());
}

TEST_CASE("event shield: only in force, gate live and our Link held, 0.5 s tail after the event lets go") {
    using namespace CoopEventShield;
    for (const bool f : {false, true})
        for (const bool g : {false, true})
            for (const bool h : {false, true}) CHECK(LinkShielded(f, g, h) == (f && g && h));
    Tail t;
    CHECK_FALSE(t.Frame(false, 0));                      // never held: off (no tail from time 0)
    CHECK(t.Frame(true, 1000));
    CHECK(t.Frame(false, 1000 + kTailMs - 1));           // the tail
    CHECK_FALSE(t.Frame(false, 1000 + kTailMs));
    CHECK(t.Frame(true, 5000));
    CHECK(kTailMs == 500);
}

TEST_CASE("event run: the game's system actors keep the game's pause (owner8 minimap: UISystemActor's un-pause fades the HUD's minimap in)") {
    for (const char* n : {"UISystemActor", "GameSystemActor", "EventSystemActor", "SoundSystemActor", "PouchSystemActor",
                          "ChallengeSystemActor", "TerrainSystemActor", "SupplyItemResetSystemActor",
                          "DevelopEventSystemActor"}) {
        CAPTURE(n);
        CHECK(SystemActorName(n));
    }
    for (const char* n : {"", "SystemActor_", "Npc_Kokiri_005", "Enemy_Deku_Baba", "Player", "SystemTextNPC",
                          "MapIconEntranceAnchor", "CoopPuppet_Child_Blue_Carry_Pvp", "UISystem"}) {
        CAPTURE(n);
        CHECK_FALSE(SystemActorName(n));
    }
    // The name is a char* at actor +0x260; a failed read is no name (the actor is refused as before).
    std::map<std::uint64_t, std::string> mem;
    const std::uint64_t actor = 0x1000, text = 0x9000;
    const ReadFn read = [&](std::uint64_t a, void* out, std::size_t n) {
        if (a == actor + addr::kActorNameText && n == 8) {
            std::memcpy(out, &text, 8);
            return true;
        }
        if (a == text) {
            std::memset(out, 0, n);
            std::memcpy(out, "UISystemActor", 13);
            return true;
        }
        return false;
    };
    std::string name;
    CHECK(ReadActorName(read, actor, &name));
    CHECK(name == "UISystemActor");
    CHECK_FALSE(ReadActorName(read, 0x2000, &name));
    CHECK_FALSE(ReadActorName(read, 0, &name));
}
