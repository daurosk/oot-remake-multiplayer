// SPDX-License-Identifier: GPL-3.0-or-later
// Trial of Courage: real level-ups in a run (coop_rogue_levels.h; design-rogue-levelup P1).
#include "coop_rogue_levels.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/logging.h"
#include "coop_difficulty.h"
#include "coop_enemy_forms_game.h"
#include "coop_hook.h"
#include "coop_i18n.h"
#include "coop_local_net.h"
#include "coop_map_page.h"   // HeartsBottom
#include "coop_mod_data.h"
#include "coop_pause_tab.h"
#include "coop_pause_world.h"
#include "coop_rogue_chest_game.h"
#include "coop_rogue_effects_game.h"
#include "coop_rogue_feats.h"
#include "coop_rogue_feats_game.h"
#include "coop_rogue_grants.h"
#include "coop_rogue_hud.h"
#include "coop_rogue_kits.h"
#include "coop_rogue_level.h"
#include "coop_rogue_module.h"
#include "coop_rogue_pick.h"
#include "coop_rogue_pick_ui.h"
#include "coop_rogue_result.h"
#include "coop_rogue_run.h"
#include "coop_rogue_screens.h"
#include "coop_rogue_shrine_game.h"
#include "coop_teleport_game.h"   // MapUnderway

namespace CoopRogueLevels {
namespace {

namespace lv = CoopRogueLevel;
namespace pk = CoopRoguePick;
namespace nui = CoopNativeUi;
using RS = CoopRogue::RunState;

static_assert(pk::kPadB == CoopPauseTab::kPadB && pk::kPadX == CoopPauseTab::kPadX, "coop_rogue_pick: the pad bits");

constexpr std::uint64_t kWatchEveryMs = 250;   // the others' values read this often (the channel's own send gap)

std::atomic<bool> g_live{false};     // a run's levels are on: OnPad / Busy do anything
std::atomic<bool> g_pad_held{false}; // the pick's or the result card's pad still holds a button down at its close (levels may be off)
std::atomic<bool> g_shield{false};   // my pick is open (or the party's pause is on): my Link takes 0 of an enemy's hit
std::atomic<bool> g_party{false};    // fix-trial-pick-nav-0144: the party's pause is on (a player of the run picks)
std::atomic<std::uint64_t> g_shield_hits{0};

struct Levels {
    std::mutex mutex;
    bool on = false;
    std::uint32_t run_id = 0;
    lv::Ledger ledger;
    std::deque<int> owed;              // levels owed, not rolled yet (rolled when the picker is free)
    int seen_level = 0;                // the party level last logged (a guest's line)
    lv::Picks picks;
    std::uint8_t kit = 0;              // my hero kit of this run (RunView::kit; until known: the Starter kit)
    std::optional<lv::Picks> set;      // what MOD_DATA holds of ours (none: nothing set this run)
    pk::Picker picker;
    CoopRogueScreens::Lifetime life{CoopRoguePickUi::kScreen, CoopRoguePickUi::kOwnPane};
    CoopRoguePickUi::Screen screen;
    std::map<std::uint8_t, lv::Picks> others;
    CoopRogueResult::InRun in_run;     // the other players seen in this run's arena (Watch), for the result card
    std::map<std::uint8_t, std::uint8_t> kits = {};   // ... and their hero kits (their trial_me), for the card
    std::uint64_t watched_ms = 0;
    bool armed = false;                // a pick armed a row this run (disarmed at its end)
    // design-trial-midrun-players-0152 phase 4: my picks of the run I left, back at its Rejoin (Begin); then, once in
    // the arena, their rows armed again (rearm) and their gifts given again, one a frame (gifts)
    lv::Kept kept;
    bool left = false;                 // we left this run (kept taken); the same run id again is a rejoin
    bool rearm = false;
    int rerolls = 0;                   // the rerolls I had left as last played (Stop's Clear at my result fills them up)
    int rerolls_most = 0;              // ... of this many
    bool boons_due = false;            // design-trial-feats-0153: this run has not given me my feats' boons yet
    std::deque<std::pair<std::uint8_t, int>> gifts;
    bool was_open = false;
    int open_level = 0;
    std::uint64_t hits_at_open = 0;
    // fix-trial-pick-nav-0144 (rc item 8): the party's pause (coop_rogue_pick.h PartyPause)
    bool others_choosing = false;      // another player's fresh picks value says it has a pick open (Watch)
    std::vector<std::string> choosing_names = {};   // ... and who (the HUD's line, design-trial-run-pages-0153)
    pk::PartyPause party;
    bool party_on = false;             // the party's pause is wanted (logged on each change)
    bool party_taken = false;          // our count is in the game's GamePause hold
    std::string party_line;            // the hold's last line (said once until it changes)
    // P2: the HUD (made with the pick screen) and the result card (made once both are gone)
    CoopRogueScreens::Lifetime hud_life{CoopRogueHud::kScreen, CoopRogueHud::kOwnPane};
    CoopRogueHud::TextScreen hud{"hud", CoopRogueHud::Panes(), nui::addr::kInfoOpenDirect};
    CoopRogueHud::Place hud_place;     // the HUD up under the hearts on a narrow picture
    CoopRogueHud::Bar bar;             // P5: the party level bar on the HUD
    CoopRogueHud::Icons icons;         // design-trial-hud-icons-0152: my picks as the HUD's item buttons
    CoopRogueScreens::Lifetime result_life{CoopRogueResult::kScreen, CoopRogueResult::kOwnPane};
    CoopRogueHud::TextScreen result{"result", CoopRogueResult::Panes(), nui::addr::kInfoOpenMode};
    CoopRogueResult::Pad result_pad;
    bool result_done = false;          // my card was shown and closed (or could not be made) this run
};

Levels& The() {
    static Levels l;   // (constructed at a run's first step: never with the mode off)
    return l;
}

void Log(const std::string& line) { LOG_INFO(Core, "coop: {}", line); }

std::string NameOf(const lv::Row& r) { return CoopI18n::Tr(r.name); }

// The offer's name on the strip: "<name>  Lv <n>" (the level it would become; a filler has no level).
std::string OfferName(const lv::Me& me, const lv::Row& r) {
    if (r.filler) return NameOf(r);
    return NameOf(r) + "  Lv " + std::to_string(std::min(me.Owned(r.id) + 1, r.max_level));
}

// P3: the level my inventory already has of a grant row (the present frame's held view; 0: none or not read yet).
int HeldOf(const CoopRogueGrants::Held& held, std::uint8_t id) {
    for (const auto& [i, l] : held.levels) {
        if (i == id) return l;
    }
    return 0;
}

void Begin(Levels& L, const CoopRogueModule::RunView& run) {
    L.on = true;
    L.run_id = run.info.run_id;
    L.ledger = lv::Ledger{};
    L.owed.clear();
    L.seen_level = 0;
    L.picks = lv::Picks{};
    L.kit = 0;
    L.picker.Clear();
    L.others.clear();
    L.in_run.clear();
    L.kits.clear();
    L.armed = false;
    L.result_done = false;
    L.result_pad.Close();
    L.left = false;
    L.rearm = false;
    L.gifts.clear();
    L.rerolls = L.picker.RerollsLeft();
    L.rerolls_most = L.picker.Most();
    L.boons_due = true;
    Log("rogue: levels on (run " + std::to_string(run.info.run_id) + ")");
    // (Rejoin run: a fresh kit, my own picks; only later levels are owed. The keep stays until I leave again or another
    // run begins: a rejoin given up on its way to the arena, a save refused or the trip stopped, loses nothing)
    if (L.kept.Began(run.info.run_id)) {
        L.picks = L.kept.picks;
        L.ledger = lv::Ledger{L.picks.answered};
        L.picker.SetMost(L.kept.rerolls_most);
        L.picker.KeepRerolls(L.kept.rerolls_left);
        L.rerolls = L.picker.RerollsLeft();
        L.rerolls_most = L.picker.Most();
        L.boons_due = L.kept.boons_due;   // (once a run: a fairy used is not back by a rejoin)
        L.rearm = !L.picks.rows.empty();
        Log("rogue: rejoin: " + std::to_string(L.picks.rows.size()) + " picks kept, answered to level " +
            std::to_string(L.picks.answered));
    }
}

// We left the run (a guest's own way out): my picks kept for its Rejoin. The rerolls as last played: a run whose owner
// was gone went through its result first, and Stop there has cleared the picker of an open card.
void Keep(Levels& L) {
    L.kept = lv::Kept{L.run_id, L.picks, L.rerolls, L.rerolls_most, L.boons_due};
    L.kept.picks.choosing = false;
    L.left = true;
    L.rearm = false;
    L.gifts.clear();
}

// Arsenal row `arsenal` in play at `level` (ArmPicked logs an armed row itself; a refusal is logged here).
void Arm(Levels& L, std::string_view arsenal, int level) {
    const std::string line = CoopRogueEffectsGame::ArmPicked(arsenal, level);
    if (line.find(" armed, level ") == std::string::npos && line.find(" owned, level ") == std::string::npos) Log(line);
    L.armed = true;
}

// A gift queued; growing up brings my kit's adult gear with it.
void Give(const Levels& L, std::uint8_t id, int level) {
    if (id == lv::kGrantAdult) {
        for (const std::uint8_t gear : CoopRogueGrants::AdultGear(L.kit)) CoopRogueGrants::Queue(gear, 1);
    }
    CoopRogueGrants::Queue(id, level);
}

// (Adult Link among my picks: adult, also before the area is loaded again for it: a rejoin owes its picks at once)
bool Adult(const Levels& L) {
    CoopHook::MapView v;
    return (CoopHook::CurrentMapView(v) && v.adult) || L.picks.Level(lv::kGrantAdult) > 0;
}

// design-trial-hero-kits-0153 phase 2: my kit's first pick and its bonus row, in the arena; the bonus follows the party's
// level, the adult rows come with Adult Link.
void StepKit(Levels& L, int party_level) {
    for (const auto& [id, level] : lv::KitRows(L.picks, L.kit, party_level, Adult(L))) {
        const std::string_view arsenal = lv::ArsenalId(id);
        Log("rogue: kit " + std::string(CoopRogueKits::Of(L.kit).name) + ": " + std::string(arsenal) + " lv " +
            std::to_string(level));
        Arm(L, arsenal, level);
    }
}

// Kept picks back in play (in the arena, no load up): every arsenal row armed at its level, in the order first taken (a
// combo after its partners, as it came), the looks a grant lights; then one gift a frame (each reads what the last wrote).
void Restore(Levels& L) {
    if (L.rearm) {
        L.rearm = false;
        for (const auto& [id, level] : L.picks.rows) {
            const lv::Row* row = lv::Find(id);
            if (row == nullptr) continue;
            if (row->kind == lv::Kind::grant) {
                CoopRogueEffectsGame::OwnPickedGrant(id, level);
                L.armed = true;   // (its look goes with DisarmPicked)
                continue;
            }
            const std::string_view arsenal = lv::ArsenalId(id);
            if (arsenal.empty()) continue;
            Arm(L, arsenal, level);
        }
        const auto gifts = lv::GiftsOf(L.picks);
        L.gifts.assign(gifts.begin(), gifts.end());
        Log("rogue: rejoin: picks back (" + std::to_string(L.picks.rows.size()) + " rows, " +
            std::to_string(L.gifts.size()) + " gifts)");
        return;
    }
    if (L.gifts.empty()) return;
    const auto [id, level] = L.gifts.front();
    L.gifts.pop_front();
    Give(L, id, level);
}

// A row of mine one level up and armed (a pick, or a chest's gift); 'why' for the log. Its level now.
int Raise(Levels& L, const lv::Row& row, const std::string& why, const std::string& how) {
    const int level = lv::Take(L.picks, row.id,
                               row.kind == lv::Kind::grant ? HeldOf(CoopRogueGrants::Snapshot(), row.id) : 0);
    const std::string_view arsenal = lv::ArsenalId(row.id);
    Log("rogue: " + why + " pick " + (arsenal.empty() ? std::string(row.name) : std::string(arsenal)) + " lv " +
        std::to_string(level) + how);
    if (row.kind == lv::Kind::grant) {   // (P3: given on the next present frame, coop_rogue_grants)
        Give(L, row.id, level);
        CoopRogueEffectsGame::OwnPickedGrant(row.id, level);   // (aura P3: Defence / Heart / Magic light a kind)
        return level;
    }
    if (arsenal.empty()) return level;
    if (arsenal == "ice_arrow" && level == 1) {
        CoopRogueGrants::Queue(lv::kGrantIceArrow, 1);   // P2c: the row is the Ice Arrow item (its levels: the frost)
    }
    Arm(L, arsenal, level);
    return level;
}

// A pick taken (by A or by the timer): the row one level up and armed.
void Chosen(Levels& L, const pk::Chosen& c) {
    L.picks.answered = std::max(L.picks.answered, c.level);
    if (c.skipped) {   // (P4: B takes nothing)
        Log("rogue: level " + std::to_string(c.level) + " skip");
        return;
    }
    const lv::Row* row = lv::Find(c.id);
    if (row == nullptr) {
        Log("rogue: level " + std::to_string(c.level) + " pick none");
        return;
    }
    Raise(L, *row, "level " + std::to_string(c.level), c.automatic ? " (auto)" : " (player)");
}

// design-trial-spoils-chests-0153: a run's chest we opened gives a level on a row I have (two: a big one), with no page
// and nothing owed (coop_rogue_chest.h Content; my game rolls it, as my offers).
void ChestGrant(Levels& L, const CoopRogue::RunInfo& info) {
    const auto grant = CoopRogueChestGame::TakeGrant();
    if (!grant) return;
    const auto held = CoopRogueGrants::Snapshot();
    CoopHook::MapView v;
    CoopRogueChest::Mine mine;
    mine.picks = L.picks;
    mine.age = (CoopHook::CurrentMapView(v) && v.adult) || L.picks.Level(lv::kGrantAdult) > 0 ? lv::kAgeAdult
                                                                                               : lv::kAgeChild;
    mine.hearts_low = held.hearts_low;
    mine.held.assign(held.levels.begin(), held.levels.end());
    mine.items = held.items;
    std::vector<std::pair<std::uint8_t, int>> got;
    std::string words;
    for (const std::uint8_t id : CoopRogueChest::Content(info.seed, grant->number, CoopModData::MyNumber(), mine,
                                                         grant->size, lv::Table())) {
        const lv::Row* row = lv::Find(id);
        if (row == nullptr) continue;
        const int level = Raise(L, *row, "chest " + std::to_string(grant->number), "");
        got.emplace_back(id, level);
        words += (words.empty() ? "" : ", ") + NameOf(*row) + (row->filler ? std::string() : " " + std::to_string(level));
    }
    CoopRogueChestGame::Granted(grant->number, got, words);
}

// My offers for `level` (`reroll`: the run's rerolls so far, P4), with their names, pictures and card lines.
// (`first`: the level's first roll, which a dev '/rogue offer <id>' puts its card in: CoopRoguePickUi::TakeForced.)
pk::Pick RollPick(const Levels& L, const CoopRogue::RunInfo& info, int level, std::uint32_t reroll, std::string& ids,
                 bool first) {
    const std::uint8_t age = Adult(L) ? lv::kAgeAdult : lv::kAgeChild;
    const auto held = CoopRogueGrants::Snapshot();   // (P3: my inventory's grant levels, my hearts)
    lv::Me me = lv::MeOf(L.picks, age, held.hearts_low, held.levels, held.items, L.kit);   // (items: item upgrades)
    me.opened = CoopRogueFeats::OpenedBits();
    auto offers = lv::Roll(info.seed, CoopModData::MyNumber(), level, reroll, me, lv::Table());
    if (const std::uint8_t id = first && CoopRoguePickUi::DevOn() ? CoopRoguePickUi::TakeForced() : 0; id != 0) {
        const lv::Row* r = lv::Find(id);   // (the roll's own rules for me now: lv::ForceFirst)
        const std::string why = lv::ForceFirst(offers, id, me, lv::Table());
        Log("rogue (dev): offer " + std::to_string(id) + " " + (r != nullptr ? std::string(r->name) : "?") +
            (why.empty() ? " in slot 1" : " not put in: " + why + "; the usual roll"));
    }
    pk::Pick p{level, offers, {}, {}, {}};
    const std::vector<std::string> pack = CoopRoguePickUi::Pack();   // (design-trial-pictures-0145: made pictures, local)
    for (const auto& o : offers) {
        const lv::Row* r = lv::Find(o.id);
        p.names.push_back(r != nullptr ? OfferName(me, *r) : std::string("?"));
        const int becomes = r != nullptr ? std::min(me.Owned(o.id) + 1, r->max_level) : 1;
        p.pictures.emplace_back(CoopRoguePickUi::PictureFor(o.id, becomes, pack));
        if (p.pictures.back().empty()) {   // (fault 12: never silent)
            if (const auto line = CoopRoguePickUi::NoPictureLine(o.id, p.names.back()); !line.empty()) Log(line);
        }
        p.abouts.push_back(r != nullptr ? lv::AboutOf(*r, becomes) : std::string());   // (abouts-0152: the level's numbers)
        ids += (ids.empty() ? "" : ",") + std::to_string(o.id);
    }
    return p;
}

// The levels the party reached that I owe, and the next owed pick rolled once the picker is free.
void Owe(Levels& L, const CoopRogue::RunInfo& info) {
    const int party_level = std::max<int>(info.party_level, 1);
    if (party_level != L.seen_level) {
        L.seen_level = party_level;
        if (party_level > 1) {
            Log("rogue: level " + std::to_string(party_level) + " xp " + std::to_string(info.xp) + "/" +
                std::to_string(info.xp_need) + " party " + std::to_string(info.party_size));
        }
    }
    const int dropped_before = L.ledger.Dropped();
    for (const int level : L.ledger.Due(party_level)) L.owed.push_back(level);
    if (L.ledger.Dropped() != dropped_before) {
        Log("rogue: join: " + std::to_string(L.ledger.Dropped()) + " old levels dropped (at most " +
            std::to_string(lv::kJoinMostPicks) + " picks owed)");
    }
    if (L.owed.empty() || L.picker.Open() || L.picker.Waiting() > 0) return;
    const int level = L.owed.front();
    L.owed.pop_front();
    std::string ids;
    pk::Pick p = RollPick(L, info, level, 0, ids, true);
    Log("rogue: offers " + std::to_string(level) + " " + ids);
    L.picker.Queue(std::move(p));
}

// The run is not in play for me (over, result, leaving, idle): nothing owed, nothing open, nothing armed.
void Stop(Levels& L, RS state) {
    if (L.picker.Open() || L.picker.Waiting() > 0 || !L.owed.empty()) {
        Log(std::string("rogue: picks dropped: the run is ") + CoopRogue::StateName(state));
        L.picker.Clear();
        L.owed.clear();
    }
    if (L.armed) {
        CoopRogueEffectsGame::DisarmPicked();
        L.armed = false;
    }
}

// My value (MOD_DATA coop/rogue) when it changed (none after my result card closed: it was cleared then).
void Publish(Levels& L) {
    if (L.result_done || (L.set && *L.set == L.picks)) return;
    const auto bytes = lv::PackPicks(L.picks);
    const auto r = CoopModData::Set(CoopModData::kCoopModId, lv::kModKey, bytes);
    if (r != CoopModData::SetResult::done) {
        Log(std::string("rogue: picks value not set: ") + CoopModData::Words(r));
    }
    L.set = L.picks;
}

// The others' values: a banner notice for each row that gained a level (design 4.2 watching player).
void Watch(Levels& L, RS state, std::uint64_t now_ms) {
    if (now_ms - L.watched_ms < kWatchEveryMs) return;
    L.watched_ms = now_ms;
    const std::uint8_t me = CoopModData::MyNumber();
    std::map<std::uint8_t, lv::Picks> now;
    bool choosing = false;   // (fresh values only: a kept last value never holds the party's pause)
    std::vector<std::string> names;
    std::vector<CoopRogueResult::Told> told;
    for (const auto& [number, name] : CoopModData::Players()) {
        if (number == me) continue;
        const auto mb = CoopModData::Get(number, CoopModData::kCoopModId, "trial_me");
        const auto sb = CoopModData::Get(number, CoopModData::kCoopModId, "trial_seats");
        told.push_back({number, mb ? CoopRogue::UnpackMe(*mb) : std::nullopt,
                        (sb ? CoopRogue::UnpackSeats(*sb) : std::nullopt).value_or(std::vector<std::uint8_t>{})});
        const auto value = CoopModData::Get(number, CoopModData::kCoopModId, lv::kModKey);
        const auto picks = value ? lv::UnpackPicks(*value) : std::nullopt;
        if (!picks) {   // (a value cleared at its owner's card close: the last one stays, my card still reads it)
            if (const auto was = L.others.find(number); was != L.others.end()) now[number] = was->second;
            continue;
        }
        if (const auto was = L.others.find(number); was != L.others.end()) {   // (a first sight: no old notices)
            for (const auto& [id, level] : lv::Taken(was->second, *picks)) {
                const lv::Row* r = lv::Find(id);
                if (r == nullptr) {
                    Log("rogue: " + name + " took row " + std::to_string(id) + ": not in this version's table");
                    continue;
                }
                if (CoopRogueChestGame::Gave(number, id)) continue;   // (the chest's own line says it)
                CoopHook::LocalNotice(name + " " + CoopI18n::Tr("took") + " " + NameOf(*r) +
                                      (r->filler ? std::string() : " " + std::to_string(level)));
            }
        }
        now[number] = *picks;
        choosing = choosing || picks->choosing;
        if (picks->choosing) names.push_back(name);
    }
    L.others = std::move(now);
    L.others_choosing = choosing;
    L.choosing_names = std::move(names);
    // (not in the gather or the result: a trial_me there can still be the last run's, or has moved on)
    if (state == RS::countdown || state == RS::waves || state == RS::over) {
        CoopRogueResult::See(L.in_run, told, L.run_id);
        for (const auto& t : told) {   // (as told in the arena: one who left has the kit he played with)
            if (t.me && t.me->phase == CoopRogue::Phase::in_arena) L.kits[t.number] = t.me->kit;
        }
    }
}

// owner-trial-pick-camera-zoom-0152: the view's mode (ViewHold) as the last Step left it, and when (a Step that stops
// coming never leaves the view held: kViewFreshMs).
std::atomic<std::uint8_t> g_view{0};
std::atomic<std::uint64_t> g_view_at{0};
constexpr std::uint64_t kViewFreshMs = 1000;
std::uint64_t ViewClockMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch()).count());
}
void SetView(CoopHoldView::Mode mode) {
    g_view_at.store(ViewClockMs(), std::memory_order_relaxed);
    g_view.store(static_cast<std::uint8_t>(mode), std::memory_order_release);
}

// fix-trial-pick-nav-0144 (rc item 8): the game's GamePause hold taken while the party's pause is wanted, let go after
// (CoopPauseWorld::PartyHoldStep: TakeBack's steps). Each game of the party holds its own world (every game reads the
// same 'choosing' flags), and an extra local player shares this game's world.
void PartyHold(Levels& L, nui::Game& game, bool want) {
    if (!want && !L.party_taken) return;
    namespace pw = CoopPauseWorld;
    const pw::ReadFn read = [&game](std::uint64_t a, void* out, std::size_t n) { return game.Read(a, out, n); };
    pw::TakeIo io;
    io.read = read;
    io.cas = [&game](std::uint64_t at, std::uint32_t expected, std::uint32_t desired, std::uint32_t* seen) {
        std::uint32_t now = 0;
        if (!game.Read(at, &now, sizeof now)) return false;
        *seen = now;
        return now != expected || game.Write(at, &desired, sizeof desired);
    };
    io.notify = [&game](std::uint64_t fn, std::uint64_t sub, std::uint32_t key, std::uint32_t value) {
        return game.Call(fn, {sub, key, value, 0, 0}).has_value();
    };
    const auto r = pw::PartyHoldStep(io, pw::Take(read, game.Main()), want, L.party_taken);
    L.party_taken = r.taken;
    if (!r.line.empty() && r.line != L.party_line) {
        L.party_line = r.line;
        LOG_INFO(Core, "{}", r.line);
    }
}

// One of the game's own pause holds is in (a menu that stops the world). Not readable: no.
bool MenuHolds(nui::Game& game) {
    namespace pw = CoopPauseWorld;
    const pw::ReadFn read = [&game](std::uint64_t a, void* out, std::size_t n) { return game.Read(a, out, n); };
    return pw::MenuHeld(pw::Take(read, game.Main())) != nullptr;
}

// A dev '/rogue offer <id>' not taken by this run's picks ends with the run (never into a later run).
void DropForced() {
    if (const std::uint8_t id = CoopRoguePickUi::TakeForced(); id != 0) {
        Log("rogue (dev): offer " + std::to_string(id) + " dropped: the run ended before a pick");
    }
}

// No run any more and the screen gone: the value cleared, everything forgotten.
void Finish(Levels& L) {
    DropForced();
    if (L.set) CoopModData::Set(CoopModData::kCoopModId, lv::kModKey, {});
    L.set.reset();
    L.result_pad.Close();
    L.on = false;
    L.picks = lv::Picks{};
    L.others.clear();
    L.in_run.clear();
    L.kits.clear();
    L.others_choosing = false;   // (fix-trial-pick-nav-0144: no last run's flag holds the next run's first steps)
    L.choosing_names.clear();
    L.party = pk::PartyPause{};
    L.party_on = false;
    L.party_line.clear();
    g_view.store(0, std::memory_order_release);
    Log("rogue: levels off");
}

// ---- P2: the run HUD and the result card ----

// My picks as the HUD lists them: "<name> <level>" in the order first taken.
std::vector<std::string> PickNames(const Levels& L) {
    std::vector<std::string> out;
    for (const auto& [id, level] : L.picks.rows) {
        if (const lv::Row* r = lv::Find(id)) out.push_back(NameOf(*r) + " " + std::to_string(level));
    }
    return out;
}

// My picks as the HUD's buttons (design-trial-hud-icons-0152): each row's picture the one its pick card shows.
CoopRogueHud::SlotList HudSlots(const Levels& L) {
    const std::vector<std::string> pack = CoopRoguePickUi::Pack();
    const auto find_row = [](std::uint8_t id) -> std::optional<CoopRogueHud::RowInfo> {
        const lv::Row* r = lv::Find(id);
        if (r == nullptr) return std::nullopt;
        return CoopRogueHud::RowInfo{r->max_level, r->kind == lv::Kind::combo, r->partner_a, r->partner_b, r->filler};
    };
    const auto picture_of = [&pack](std::uint8_t id, int level) {
        std::string p(CoopRoguePickUi::PictureFor(id, level, pack));
        if (p.empty()) {   // (fault 12: never silent)
            const lv::Row* r = lv::Find(id);
            if (const auto line = CoopRoguePickUi::NoPictureLine(id, r != nullptr ? NameOf(*r) : std::string("?"));
                !line.empty()) {
                Log(line);
            }
        }
        return p;
    };
    return CoopRogueHud::WithMomentum(CoopRogueHud::SlotsFor(L.picks.rows, find_row, picture_of, L.icons.Slots()),
                                      CoopRogueEffectsGame::MomentumLevel(), L.icons.Slots());
}

CoopRogueHud::Words HudWords() {
    return {CoopI18n::Tr("Wave"), CoopI18n::Tr("Level"), CoopI18n::Tr("Get ready!"),
            CoopI18n::Tr("You join at the next wave")};
}

// design-trial-run-pages-0153 P1: my world stands still for another player's pick: who. (My own pick counts as the
// party's pause has it: then I look at my card.) P3: who the gather waits for; that I join at the next wave (my world
// runs then, but the fight I see stands still while others choose: said too).
CoopRogueHud::Status HudStatus(const Levels& L, const CoopRogueModule::RunView& run) {
    CoopRogueHud::Status s;
    if (run.info.state == RS::gather) {
        s.kind = CoopRogueHud::Status::Kind::gather;
        s.names = run.gather_wait.names;
        s.count = run.gather_wait.count;
    } else if (!run.in_arena && run.waiting) {
        s.kind = CoopRogueHud::Status::Kind::joining;
        if (L.others_choosing) s.names = L.choosing_names;
    } else if (L.party_on && !L.picks.choosing) {
        s.kind = CoopRogueHud::Status::Kind::choosing;
        s.names = L.choosing_names;
    } else if (std::string line = CoopRogueShrineGame::HudLine(); !line.empty()) {
        s.kind = CoopRogueHud::Status::Kind::shrine;   // (the lowest: design-trial-six-merge-0153 section 2)
        s.line = std::move(line);
    }
    return s;
}

CoopRogueResult::Words ResultWords() {
    return {CoopI18n::Tr("Wave"),     CoopI18n::Tr("Time"),  CoopI18n::Tr("Defeated"),
            CoopI18n::Tr("Level"),    CoopI18n::Tr("picks"), CoopI18n::Tr("more"),
            CoopI18n::Tr("A: Again"), CoopI18n::Tr("B: Back"), CoopI18n::Tr("A: Close"),
            CoopI18n::Tr("The host chooses Again or Back."),
            CoopRogueResult::ShrineTail(CoopRogueShrineGame::Total(), CoopI18n::Tr("shrine"), CoopI18n::Tr("shrines"))};
}

// design-trial-run-pages-0153 P2: what this player's A and B do on the card.
CoopRogueResult::Action ResultAction(const CoopRogueModule::RunView& run) {
    using Role = CoopRogueResult::Role;
    CoopRogueResult::Action a;
    a.role = run.orphaned ? Role::orphan : run.owner ? Role::chooser : Role::guest;
    a.ready = run.info.state == RS::result;
    a.again = !run.host_guest;
    return a;
}

// Everyone's picks for the card: the answered levels (mine and the others' MOD_DATA values) of each player of the run
// (CoopRogueResult::OnCard; ours and this PC's split-screen seats always).
std::vector<CoopRogueResult::Player> ResultPlayers(const Levels& L) {
    const std::uint8_t me = CoopModData::MyNumber();
    const auto kit_name = [](std::uint8_t kit) {
        const std::string_view name = CoopRogueKits::Said(kit);
        return name.empty() ? std::string() : CoopI18n::Tr(name);
    };
    std::vector<CoopRogueResult::Player> out;
    bool saw_me = false;
    const std::vector<std::uint8_t> seats = CoopLocalNet::SeatNumbers();
    for (const auto& [number, name] : CoopModData::Players()) {
        if (number == me) {
            saw_me = true;
            out.push_back({name, L.picks.answered - 1, kit_name(L.kit)});
            continue;
        }
        const auto it = L.others.find(number);
        const int picks = it != L.others.end() ? it->second.answered - 1 : 0;
        if (std::find(seats.begin(), seats.end(), number) == seats.end() &&
            !CoopRogueResult::OnCard(L.in_run, number, picks)) {
            continue;
        }
        const auto kit = L.kits.find(number);
        out.push_back({name, picks, kit_name(kit != L.kits.end() ? kit->second : std::uint8_t{0})});
    }
    if (!saw_me) {
        out.insert(out.begin(), CoopRogueResult::Player{CoopI18n::Tr("You"), L.picks.answered - 1, kit_name(L.kit)});
    }
    return out;
}

// design-trial-feats-0153: what my done feats give in every run, once, as I am in its arena (before my first pick).
void GiveBoons(Levels& L) {
    if (!std::exchange(L.boons_due, false)) return;
    if (CoopRogueFeats::Has(CoopRogueFeats::Gives::reroll)) {
        L.picker.SetMost(L.picker.Most() + 1);
        Log("rogue: feats give: +1 reroll (" + std::to_string(L.picker.RerollsLeft()) + " this run)");
    }
    if (CoopRogueFeats::Has(CoopRogueFeats::Gives::fairy)) {
        CoopRogueGrants::Queue(lv::kGrantFairy, 1);
        Log("rogue: feats give: a bottled fairy");
    }
}

// design-trial-feats-0153: the card's line of the feats I did in this run ("" none).
std::string ResultFeats(const Levels& L) {
    return CoopRogueFeats::DoneLine(CoopRogueFeatsGame::DoneIn(L.run_id), CoopI18n::Tr("Feats"), CoopI18n::Tr("more"));
}

// My picks value cleared (design 3: at the result card's close; the card read everyone's values until then).
void ClearValue(Levels& L) {
    if (L.set) CoopModData::Set(CoopModData::kCoopModId, lv::kModKey, {});
    L.set.reset();
}

// The HUD: from my arrival in the arena (the gather, or a joiner's wait for the next wave: `want`, CoopRogueHud::Want) to
// my run's end, written each frame. My picks and the level bar only while I play.
void StepHud(Levels& L, nui::Game& game, const std::optional<CoopRogueModule::RunView>& run, bool want,
             bool playing, bool down, std::string_view build, std::uint64_t now_ms) {
    if (!down) {
        std::optional<std::vector<std::string>> texts;
        CoopRogueHud::SlotList slots;
        if (want && L.hud_life.Now() == CoopRogueScreens::State::made) {
            if (playing) slots = HudSlots(L);   // (the buttons the layout found last; none yet: the names line)
            texts = CoopRogueHud::TextsFor(run->info, PickNames(L), HudWords(),
                                           slots.text ? std::nullopt : std::optional<int>(slots.more), HudStatus(L, *run));
        }
        L.hud.Step(game, L.hud_life.Screen(), texts, now_ms);
        for (auto& l : L.hud.TakeLines()) Log(l);
        const bool bar_on = playing && texts && (*texts)[2].empty();   // (a joiner's "You join at" is on its line)
        CoopRogueHud::StepParts(game, L.hud_place, L.bar, L.icons, texts.has_value(), L.hud_life.Screen(),
                                L.hud.Layout(), CoopMapPage::HeartsBottom(), bar_on, texts ? run->info.xp : 0,
                                texts ? run->info.xp_need : 0, slots, now_ms);
        for (auto& l : L.hud_place.TakeLines()) Log(l);
        for (auto& l : L.bar.TakeLines()) Log(l);
        for (auto& l : L.icons.TakeLines()) Log(l);
    } else {
        L.hud_place.Step(game, 0, std::nullopt);
        L.bar.Step(game, 0, 0, 0);   // (a load: what it found is forgotten, no call made)
        L.icons.Drop();              // (a load: written again after it; the picture objects kept on the same layout)
    }
    L.hud_life.Step(game, want, build, now_ms);
    for (auto& l : L.hud_life.TakeLines()) Log(l);
}

// The result card: at my run's over/result, made only once the pick screen and the HUD are unloaded and while the
// game's own Game Over is not up; a guest's A or B closes it (OnPad), then it is unloaded and my value cleared; the
// owner's stays until his choice has the run leave the result.
void StepResult(Levels& L, nui::Game& game, const std::optional<CoopRogueModule::RunView>& run, RS state, bool down,
                std::string_view build, std::uint64_t now_ms) {
    using St = CoopRogueScreens::State;
    if (L.result_pad.TakeClosed()) {
        L.result_done = true;
        Log("rogue: result closed");
        ClearValue(L);
    }
    const bool over = run && L.on && (state == RS::over || state == RS::result) && !L.result_done;
    const bool game_over = !down && over && nui::ScreenShows(game, nui::kGameOverVtable);
    const bool want = CoopRogueResult::Want(over, L.result_life.Now(), L.life.Now(), L.hud_life.Now(), game_over);
    if (!down) {
        std::optional<std::vector<std::string>> texts;
        if (want && L.result_life.Now() == St::made) {
            texts = CoopRogueResult::TextsFor(run->info, ResultPlayers(L), ResultWords(), ResultAction(*run), ResultFeats(L));
        }
        L.result.Step(game, L.result_life.Screen(), texts, now_ms);
        for (auto& l : L.result.TakeLines()) Log(l);
    }
    if (L.result.IsOpen() && !L.result_pad.IsOpen() && !L.result_done) {
        L.result_pad.Open(now_ms);
        Log("rogue: result shown");
    }
    if (run) L.result_pad.SetAction(ResultAction(*run));
    if (!want || !L.result.IsOpen()) L.result_pad.Close();
    const auto life = L.result_life.Step(game, want, build, now_ms);
    for (auto& l : L.result_life.TakeLines()) Log(l);
    if (life == St::failed && want) {   // (design s2: no result screen = its lines in the banner, once)
        auto texts = CoopRogueResult::TextsFor(run->info, ResultPlayers(L), ResultWords(), ResultAction(*run), ResultFeats(L));
        texts.pop_back();   // (no card, no buttons: the module's own line says where Again and Back are)
        for (const auto& t : texts) {
            if (!t.empty()) CoopHook::LocalNotice(t);
        }
        L.result_done = true;
        ClearValue(L);
    }
}

// Step's work under the lock; `choice`: what the result card's A or B asked for, done by Step once the lock is free.
bool StepLocked(nui::Game& game, std::uint64_t now_ms, std::string_view build, bool solo,
                CoopRogueResult::Choice& choice) {
    const auto run = CoopRogueModule::RunNow();
    if (!run && !g_live.load(std::memory_order_acquire)) return false;   // mode off / no run: nothing
    Levels& L = The();
    std::lock_guard lock(L.mutex);
    // (L.left with the run no longer left: rejoined before the last screens were gone, so Finish never ran)
    if (run && (!L.on || run->info.run_id != L.run_id || (L.left && !run->left))) {
        if (L.on) {
            Stop(L, RS::idle);   // (another run: the last one's picks end)
            DropForced();
        }
        Begin(L, *run);
    }
    const RS state = run ? run->info.state : RS::idle;
    const bool playing = run && run->in_arena && (state == RS::countdown || state == RS::waves);
    if (state == RS::countdown || state == RS::waves) {
        L.rerolls = L.picker.RerollsLeft();
        L.rerolls_most = L.picker.Most();
    }
    if (run && run->left && !L.left) Keep(L);
    if (state != RS::countdown && state != RS::waves) Stop(L, state);
    // design-trial-guest-page-0145 P2: a guest whose run ended by its own way out (Leave run, a lost link): my picks
    // value cleared once (Stop keeps it; the card's close is what cleared it), no result card of mine
    if (run && run->left && state == RS::leaving && !L.result_done) {
        L.result_done = true;
        Log("rogue: picks value cleared: we left the run");
        ClearValue(L);
    }
    if (run && run->kit) L.kit = *run->kit;
    CoopRogueGrants::SetOn(playing);   // (P3: the present frame gives queued grants and reads my inventory)
    const bool down = nui::PlayUiDown();
    if (playing && !down) GiveBoons(L);
    const bool back = !L.rearm && L.gifts.empty();   // (before Restore: the last gift is in my inventory a step later)
    if (playing && !down) {
        Restore(L);
        if (run->kit) StepKit(L, std::max<int>(run->info.party_level, 1));   // (after the picks a rejoin brings back)
    }
    // (rolled with my own picks back and my inventory read: a joiner's first cards know what the kit and the gifts hold)
    if (playing && state == RS::waves && back && CoopRogueGrants::Snapshot().known) {
        if (!down) ChestGrant(L, run->info);
        Owe(L, run->info);
    }

    CoopHook::MapView v;
    const bool event = !down && CoopHook::CurrentMapView(v) && v.event;
    const bool load = CoopTeleport::MapUnderway();   // (an area load asked, running or arriving: its fade covers us)
    const bool held = down || load || event || CoopPauseTab::GameMenuUp() || CoopEnemyFormsGame::StripOpen() ||
                      nui::ScreenShows(game, nui::kGameTalkVtable);
    const bool made = L.life.Now() == CoopRogueScreens::State::made;
    if (made) {
        if (const auto c = L.picker.Step(now_ms, solo, held)) Chosen(L, *c);
    }
    if (const auto r = L.picker.TakeReroll(); r && run) {   // (P4: X; the run's reroll count goes into the seed)
        std::string ids;
        const int level = L.picker.OpenLevel();
        L.picker.Reroll(RollPick(L, run->info, level, *r, ids, false));
        Log("rogue: reroll " + std::to_string(*r) + " level " + std::to_string(level) + " offers " + ids + " (" +
            std::to_string(L.picker.RerollsLeft()) + " left)");
    }
    if (down) L.screen.DropPictures();   // (a load: the pictures' objects are made again after it)
    if (!down) {
        const auto view = made ? L.picker.ViewNow(now_ms) : std::nullopt;
        L.screen.Step(game, L.life.Screen(),
                      view ? std::optional<CoopRoguePickUi::Shown>(CoopRoguePickUi::ShownFor(*view)) : std::nullopt);
        for (auto& l : L.screen.TakeLines()) Log(l);
    }
    // (the screen lives from my arrival in the arena to my run's end; closed by Screen first, then unloaded)
    const bool want = playing;
    const auto life = L.life.Step(game, want, build, now_ms);
    for (auto& l : L.life.TakeLines()) Log(l);
    const bool hud = run && CoopRogueHud::Want(state, run->in_arena, run->waiting, run->left);
    StepHud(L, game, run, hud, playing, down, build, now_ms);
    choice = L.result_pad.TakeChoice();
    StepResult(L, game, run, state, down, build, now_ms);
    if (life == CoopRogueScreens::State::failed && want && (L.picker.Waiting() > 0 || L.picker.Open())) {
        while (const auto c = L.picker.AutoNow(now_ms)) {   // (design s2: no screen = the auto-pick, a banner line)
            Chosen(L, *c);
            if (const lv::Row* r = lv::Find(c->id)) {
                CoopHook::LocalNotice(CoopI18n::Tr("Trial of Courage: no pick screen in this game: took") + " " +
                                      NameOf(*r));
            }
        }
    }

    const bool open = L.picker.Open();
    if (open && !L.was_open) {
        const auto view = L.picker.ViewNow(now_ms);
        L.open_level = view ? view->level : 0;
        L.hits_at_open = g_shield_hits.load(std::memory_order_relaxed);
    }
    if (!open && L.was_open) {
        Log("rogue: shield: " + std::to_string(g_shield_hits.load(std::memory_order_relaxed) - L.hits_at_open) +
            " enemy hits held while choosing level " + std::to_string(L.open_level));
    }
    L.was_open = open;
    // rc item 8 (owner 12-19): while any player of the run has a pick open, the whole party's world waits
    // (my picks still to open count too, while this game can open them: lv::Choosing)
    const bool picking = lv::Choosing(open, L.picker.Waiting(), L.owed.size(),
                                      held || life == CoopRogueScreens::State::failed);
    const bool party = pk::HoldsWorld(L.party, playing, down, load, picking, L.others_choosing, now_ms);
    if (party != L.party_on) {
        L.party_on = party;
        L.party_line.clear();
        Log(party ? std::string("rogue: party pause: on (") + (open ? "my pick" : "another player's pick") +
                        "): enemies and the run's clock wait"
                  : std::string("rogue: party pause: off (") +
                        (down || load ? "an area load of ours" : "every player has picked") + ")");
    }
    CoopPauseWorld::g_party_hold.store(party, std::memory_order_release);
    CoopRogue::SetPartyHeld(party);   // (down but not out: no clock of a downed player runs meanwhile)
    g_party.store(party, std::memory_order_release);
    PartyHold(L, game, party);
    // fix-rogue-lost-kinds-0152: the world held by the party's pause or by a menu (the same holds): no enemy is asked
    const bool menu_holds = playing && MenuHolds(game);
    CoopPauseWorld::g_run_world_held.store(party || (!down && menu_holds), std::memory_order_release);
    // owner-trial-pick-camera-zoom-0152: our hold is in: the view stays the last one before it (no capture covers the
    // world under it); a hold that is not ours (a menu's, or ours wanted and not in): its view is never remembered
    SetView(L.party_taken ? CoopHoldView::Mode::ours
                          : party || menu_holds ? CoopHoldView::Mode::other : CoopHoldView::Mode::free);
    g_shield.store(open || party, std::memory_order_release);
    L.picks.choosing = picking;
    if (run) {
        Publish(L);
        Watch(L, state, now_ms);
    } else if (!L.party_taken && L.life.Now() == CoopRogueScreens::State::none && !L.screen.IsOpen() &&
               L.hud_life.Now() == CoopRogueScreens::State::none && !L.hud.IsOpen() &&
               L.result_life.Now() == CoopRogueScreens::State::none && !L.result.IsOpen()) {
        Finish(L);
    }
    g_live.store(L.on, std::memory_order_release);
    g_pad_held.store(L.picker.Holding() || L.result_pad.Holding(), std::memory_order_release);
    const bool pick_heap = L.life.TakeHeapAsk();
    if (pick_heap) L.screen.ForgetPictures();   // (made again or unloaded: its pictures' layout is gone)
    const bool hud_heap = L.hud_life.TakeHeapAsk();
    const bool result_heap = L.result_life.TakeHeapAsk();
    return pick_heap || hud_heap || result_heap;
}

}  // namespace

bool Step(nui::Game& game, std::uint64_t now_ms, std::string_view build, bool solo) {
    using Choice = CoopRogueResult::Choice;
    Choice choice = Choice::none;
    const bool heap = StepLocked(game, now_ms, build, solo, choice);
    // design-trial-run-pages-0153 P2: the menu page's own calls (they take the module's lock: never under ours)
    if (choice == Choice::again) {
        Log("rogue: result: again chosen on the card");
        CoopRogueModule::MenuAgain();
    } else if (choice == Choice::back) {
        Log("rogue: result: back chosen on the card");
        CoopRogueModule::MenuEnd();
    } else if (choice == Choice::leave) {
        Log("rogue: result: leave chosen on the card");
        CoopRogueModule::MenuLeave();
    }
    return heap;
}

CoopHoldView::Mode ViewHold() noexcept {
    const std::uint8_t mode = g_view.load(std::memory_order_acquire);
    if (mode == 0) return CoopHoldView::Mode::free;
    const std::uint64_t at = g_view_at.load(std::memory_order_relaxed), now = ViewClockMs();
    return now >= at && now - at <= kViewFreshMs ? static_cast<CoopHoldView::Mode>(mode) : CoopHoldView::Mode::free;
}

bool PageOpen() noexcept {
    if (!g_live.load(std::memory_order_acquire)) return false;
    try {
        Levels& L = The();
        std::lock_guard lock(L.mutex);
        return L.picker.Open() || L.result_pad.IsOpen();
    } catch (...) {
        return false;
    }
}

std::uint64_t OnPad(std::uint64_t buttons, std::int32_t stick[4], std::uint64_t now_ms, std::uint64_t raw,
                    std::int32_t raw_x) noexcept {
    // (levels off right after the card or a pick closed: what was held over the close stays held until let go)
    if ((!g_live.load(std::memory_order_acquire) && !g_pad_held.load(std::memory_order_acquire)) || stick == nullptr) {
        return buttons;
    }
    try {
        Levels& L = The();
        std::lock_guard lock(L.mutex);
        std::optional<pk::Chosen> chosen;
        const std::uint64_t mine = L.picker.OnPad(buttons, stick, now_ms, chosen, pk::Raw{raw, raw_x});
        const std::uint64_t out = L.result_pad.OnPad(mine, stick, now_ms, raw);
        if (chosen) Chosen(L, *chosen);
        g_pad_held.store(L.picker.Holding() || L.result_pad.Holding(), std::memory_order_release);
        g_shield.store(L.picker.Open() || g_party.load(std::memory_order_acquire), std::memory_order_release);
        return out;
    } catch (...) {
        return buttons;
    }
}

std::int32_t Shield(std::uint64_t life, std::int32_t sum, const std::function<std::uint64_t()>& attacker) noexcept {
    if (!g_shield.load(std::memory_order_acquire) || sum <= 0) return sum;
    try {
        using K = CoopDifficulty::Kind;
        auto& kinds = CoopDifficulty::TheKinds();
        const bool ours = kinds.Of(life) == K::our_link_life;
        if (!ours) return sum;
        const K by = kinds.Of(attacker());
        const bool enemy = CoopDifficulty::HitsAsEnemy(by);   // (a solo run's enemies are rogue_enemy too)
        const std::int32_t out = lv::ShieldTakes(sum, true, ours, enemy);
        if (out != sum) g_shield_hits.fetch_add(1, std::memory_order_relaxed);
        return out;
    } catch (...) {
        return sum;
    }
}

bool Busy() noexcept { return g_live.load(std::memory_order_acquire); }

}  // namespace CoopRogueLevels
