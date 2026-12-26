// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the arena shrines' side in the module (coop_rogue_shrine_game.h).
#include "coop_rogue_shrine_game.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <map>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include "common/logging.h"
#include "coop_dbno_game.h"
#include "coop_hook.h"
#include "coop_i18n.h"
#include "coop_mod_data.h"
#include "coop_puppet.h"
#include "coop_rogue_arena.h"
#include "coop_rogue_effects_link_game.h"
#include "coop_rogue_prop_game.h"
#include "coop_rogue_shrine.h"
#include "coop_rogue_spawn.h"
#include "coop_rogue_waves.h"
#include "coop_title.h"
#include "coop_title_menu.h"

namespace CoopRogueShrineGame {
namespace {

namespace sh = CoopRogueShrine;
using CoopRogueFeatures::Now;
using RS = CoopRogue::RunState;
using sh::Point;

constexpr std::uint64_t kOutMs = 2000;    // a torch gone out stands this long
constexpr std::uint64_t kAgainMs = 1000;  // a torch refused (no room yet) is asked again
constexpr std::uint64_t kLostMs = 5000;   // ... one the game did not make, or took
constexpr std::uint64_t kLookMs = 250;    // who is in the run

struct Torch {
    std::uint64_t key = 0;
    std::uint64_t next_ms = 0;
    std::optional<std::uint64_t> out_ms;  // its shrine is gone since
};

// The run module's lock is held for all of it but the two at the end.
struct ShrineSide {
    sh::Shrines shrines;
    bool begun = false;
    bool on = false;                   // this run has shrines
    std::optional<unsigned> due;       // a wave whose set waits for the arena to be read
    std::map<std::uint8_t, Torch> torches;  // by serial
    std::optional<CoopRogueEffectsLink::Bonus> bonus;  // what our Link has of us
    bool told = false;                 // what a shrine is, once a run
    std::vector<std::uint8_t> with_us;  // the other PCs' players in the arena
    std::uint64_t looked_ms = 0;
};
ShrineSide g;
std::mutex g_line_mutex;
std::string g_line;
std::atomic<unsigned> g_total{0};

void Log(const std::string& line) { LOG_INFO(Core, "coop: rogue: {}", line); }

std::uint64_t WallMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

std::string At(const Point& p) {
    char text[64];
    std::snprintf(text, sizeof text, "%.1f %.1f %.1f", p[0], p[1], p[2]);
    return text;
}

// Where a shrine was placed, for the log: the scene, and how far from the arena's own floor and from our Link.
std::string InArena(const Point& p) {
    const CoopRoguePropGame::Look look = CoopRoguePropGame::TheProps().LastLook();
    std::optional<float> floor;
    for (const CoopRogueSpawn::Marker& m : CoopRogueSpawn::ArenaSpots(look.scene)) {
        const float d = CoopRogueProp::Flat(m.at, p);
        if (!floor || d < *floor) floor = d;
    }
    const auto metres = [](const std::optional<float>& d) {
        char text[32];
        std::snprintf(text, sizeof text, "%.1f m", d.value_or(0.0f));
        return d ? std::string(text) : std::string("?");
    };
    return " in " + (look.scene.empty() ? std::string("?") : look.scene) + ", " + metres(floor) +
           " from the arena's floor table, " +
           metres(look.link ? std::optional<float>(CoopRogueProp::Flat(look.link->at, p)) : std::nullopt) + " from our Link";
}

const sh::BoonRow& RowOf(sh::Boon boon) { return sh::kRows[static_cast<std::size_t>(boon)]; }

bool Option() { return CoopTitleMenu::Options::Read("", CoopTitle::ReadKitOptions(), false).trial_shrines; }

// The other PCs' players in the arena: their trial_me says so, a seat by the game that lists it.
void LookWho(const Now& n, std::uint64_t wall) {
    if (!n.session) {
        g.with_us.clear();
        return;
    }
    if (g.looked_ms != 0 && wall - g.looked_ms < kLookMs) return;
    g.looked_ms = wall;
    g.with_us.clear();
    const std::uint8_t me = CoopModData::MyNumber();
    for (const auto& [number, name] : CoopModData::Players()) {
        if (number == me) continue;
        const auto b = CoopModData::Get(number, CoopModData::kCoopModId, "trial_me");
        const auto m = b ? CoopRogue::UnpackMe(*b) : std::nullopt;
        if (!m || m->phase != CoopRogue::Phase::in_arena) continue;
        g.with_us.push_back(number);
        const auto sb = CoopModData::Get(number, CoopModData::kCoopModId, "trial_seats");
        if (const auto seats = sb ? CoopRogue::UnpackSeats(*sb) : std::nullopt) {
            g.with_us.insert(g.with_us.end(), seats->begin(), seats->end());
        }
    }
}

// Everyone standing in the arena, as this game shows them (a downed one is not counted).
std::vector<Point> Standing(const std::optional<Point>& link) {
    std::vector<Point> out;
    if (link && CoopDbno::OurLinkState() == CoopDbno::State::up) out.push_back(*link);
    for (const auto& at : CoopDbno::SeatsUp()) out.push_back({at[0], at[1], at[2]});
    for (const std::uint8_t p : g.with_us) {
        if (CoopDbno::StateOfPlayer(p) != CoopDbno::State::up) continue;
        if (const auto at = CoopPuppet::ShownPlace(p)) out.push_back({(*at)[0], (*at)[1], (*at)[2]});
    }
    return out;
}

// The owner: the set of a wave comes up, once the arena was read and the torch was tried in it.
void ComeUp(const Now& n, const CoopRoguePropGame::Look& look) {
    if (!g.due) return;
    auto& props = CoopRoguePropGame::TheProps();
    const auto works = props.Works(CoopRogueProp::kTorch);
    const CoopRogueArena::Row& row = CoopRogueArena::RowOf(n.run.arena);
    if (!works || !look.link || !CoopRogueArena::InScene(row, look.scene)) return;
    const unsigned wave = *std::exchange(g.due, std::nullopt);
    if (!*works) {
        Log("shrine none: this arena refuses the torch");
        return;
    }
    const std::vector<Point> players = Standing(look.link->at);
    const CoopRogueProp::Places places = props.Places();
    sh::Ground at;
    at.floor = look.floor;
    at.players = players;
    at.centre_x = row.centre_x;
    at.centre_z = row.centre_z;
    at.r_m = row.r_m;
    at.free = [&places](const Point& p) { return places.Free(p); };
    if (g.shrines.Up(n.run.seed, wave, n.run.party_size, at) == 0) {
        const sh::Levels& have = g.shrines.Given();
        bool open = false;
        for (std::size_t i = 0; i < sh::kBoons; ++i) open = open || have[i] < sh::kRows[i].cap;
        Log("shrine none: " + (open ? "no place far enough from everyone (" + std::to_string(look.floor.size()) +
                                          " floor points, " + std::to_string(players.size()) + " players)"
                                    : std::string("every blessing is at its most")));
    }
}

void Gained(const Now& n, const std::vector<sh::Done>& done) {
    for (const sh::Done& d : done) {
        const sh::BoonRow& row = RowOf(d.shrine.boon);
        Log("shrine done by " + std::to_string(d.players) + " players -> " + row.name + " " + std::to_string(d.level));
        if (!n.in_arena) continue;
        CoopRogueEffectsLinkGame::Look(CoopRogueEffectsLink::kMagicFullKey);
        CoopRogueEffectsLinkGame::Sound(CoopRogueEffectsLink::kMagicFullSound);
        CoopHook::LocalNotice(CoopI18n::Tr(row.title) + ": " + CoopI18n::Tr(row.gain) + ", " +
                              CoopI18n::Tr("for everyone") + " (" + std::to_string(d.level) + " / " +
                              std::to_string(row.cap) + ")");
    }
}

// Each game's own torch at each standing shrine; one whose shrine is gone goes out, then goes.
void Torches(const Now& n, const std::optional<Point>& link, std::uint64_t wall) {
    auto& props = CoopRoguePropGame::TheProps();
    props.TakeEvents(CoopRogueProp::Kind::torch);   // (Find tells the same; nobody else takes them)
    const std::vector<sh::Shrine>& up = g.shrines.Standing();
    for (const sh::Shrine& s : up) {
        const auto [it, fresh] = g.torches.try_emplace(s.serial);
        Torch& t = it->second;
        if (fresh) Log("shrine up " + std::to_string(s.serial) + " " + RowOf(s.boon).name + " at " + At(s.at) + InArena(s.at));
        t.out_ms.reset();
        if (t.key != 0 && !props.Find(t.key)) {
            Log("shrine " + std::to_string(s.serial) + ": its torch is not there: made again");
            t.key = 0;
            t.next_ms = wall + kLostMs;
        }
        if (t.key == 0 && n.in_arena && wall >= t.next_ms && link &&
            props.Works(CoopRogueProp::kTorch).value_or(false)) {
            t.key = props.Make(CoopRogueProp::Kind::torch, CoopRogueProp::Mode::local, CoopRogueProp::kTorch, s.at);
            t.next_ms = wall + kAgainMs;
            if (t.key != 0) props.Light(t.key, true);
        }
    }
    for (auto it = g.torches.begin(); it != g.torches.end();) {
        Torch& t = it->second;
        const std::uint8_t serial = it->first;
        if (std::any_of(up.begin(), up.end(), [serial](const sh::Shrine& s) { return s.serial == serial; })) {
            ++it;
            continue;
        }
        if (!t.out_ms) {
            t.out_ms = wall;
            Log("shrine gone " + std::to_string(serial));
            if (t.key != 0) props.Light(t.key, false);
        }
        if (t.key != 0 && wall - *t.out_ms < kOutMs) {
            ++it;
            continue;
        }
        if (t.key != 0) props.Delete(t.key);
        it = g.torches.erase(it);
    }
}

// Our Link has the blessings in the arena only: never in our story file, on a trip or behind the result card.
void Bless(bool playing) {
    const CoopRogueEffectsLink::Bonus want =
        playing ? sh::BonusOf(g.shrines.Given()) : CoopRogueEffectsLink::Bonus{};
    const CoopRogueEffectsLink::Bonus had = g.bonus.value_or(CoopRogueEffectsLink::Bonus{});
    g.bonus = want;
    if (want.might_pct != had.might_pct || want.fortitude_pct != had.fortitude_pct ||
        want.haste_permille != had.haste_permille || want.vessel_quarters != had.vessel_quarters) {
        CoopRogueEffectsLinkGame::SetBonus(CoopRogueEffectsLink::Source::shrine, want);
    }
}

void Line(bool playing, const std::optional<Point>& link) {
    std::string line;
    if (playing) {
        if (const sh::Shrine* s = sh::ForLine(g.shrines.Standing(), link)) {
            line = CoopI18n::Tr(RowOf(s->boon).title) + " " + std::to_string(sh::PercentOf(*s)) + " %";
        }
    }
    std::lock_guard lock(g_line_mutex);
    g_line = std::move(line);
}

}  // namespace

CoopRogueFeatures::Bytes Pack(const Now&) {
    return g.on ? g.shrines.Pack() : CoopRogueFeatures::Bytes{};
}

void OnValue(const Now& n, std::uint8_t, std::span<const std::uint8_t> body) {
    if (body.empty()) {
        g.shrines.Clear();   // (the blessings stay: they are the run's)
        return;
    }
    g.on = true;
    Gained(n, g.shrines.Take(body));
}

void OnStep(const Now& n) {
    const std::uint64_t wall = WallMs();
    if (!std::exchange(g.begun, true) && n.owner) {
        g.on = Option();
        Log(std::string("shrines ") + (g.on ? "on" : "off") + " in this run");
    }
    if (!g.on) return;
    CoopRoguePropGame::TheProps().Use(CoopRogueProp::Kind::torch);
    const bool waves = n.run.state == RS::waves;
    const CoopRoguePropGame::Look look = CoopRoguePropGame::TheProps().LastLook();
    const std::optional<Point> link = look.link ? std::optional<Point>(look.link->at) : std::nullopt;
    if (!waves || (n.owner && !n.props)) {   // (an older game in the run would not know what stands there)
        g.shrines.Clear();
        g.due.reset();
    }
    if (n.owner && waves) {
        LookWho(n, wall);
        ComeUp(n, look);
        if (!g.shrines.Standing().empty()) g.shrines.Count(Standing(link));
    }
    Gained(n, g.shrines.Step(n.run.elapsed_ms, n.owner));
    g_total.store(g.shrines.Total(), std::memory_order_relaxed);
    if (n.in_arena && !g.told && !g.shrines.Standing().empty()) {
        g.told = true;
        CoopHook::LocalNotice(CoopI18n::Tr("A shrine burns in the arena: stand by its torch for a blessing."));
    }
    Torches(n, link, wall);
    Bless(n.in_arena && (waves || n.run.state == RS::countdown));
    Line(n.in_arena && waves, link);
}

void OnWaveStart(const Now& n) {
    g.due.reset();
    if (!g.on || !n.owner) return;
    if (CoopRogueWaves::BossWave(n.run.wave)) {
        g.shrines.Clear();
    } else if (sh::ShrineWave(n.run.wave) && n.props) {
        g.shrines.Clear();   // (one nobody filled leaves for the new one)
        g.due = n.run.wave;
    }
}

void OnRunEnd(const Now&) {
    for (const auto& [serial, t] : g.torches) {
        if (t.key != 0) CoopRoguePropGame::TheProps().Delete(t.key);
    }
    Bless(false);
    Line(false, std::nullopt);
    g = ShrineSide{};
    g_total.store(0, std::memory_order_relaxed);
}

void OnTakeOver(const Now& n) {
    // What we heard is ours to go on with. Nothing heard before the first shrine wave: our own choice; after it, the
    // run had none. (On already: a run that was ours before stays as it was.)
    g.on = g.on || g.shrines.Heard() || (n.run.wave < sh::kEveryWaves && Option());
    Log(std::string("shrines: the run is ours now: ") + (g.on ? "on, " : "off, ") +
        std::to_string(g.shrines.Standing().size()) + " standing, " + std::to_string(g.shrines.Total()) + " blessings");
}

std::string HudLine() {
    std::lock_guard lock(g_line_mutex);
    return g_line;
}

unsigned Total() { return g_total.load(std::memory_order_relaxed); }

}  // namespace CoopRogueShrineGame
