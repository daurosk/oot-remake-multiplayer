// SPDX-License-Identifier: GPL-3.0-or-later
//
// Down but not out: the rules (coop_dbno.h).

#include "coop_dbno.h"
#include "coop/protocol/scene_place.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <iterator>

#include "coop_pvp.h"  // Hearts

namespace CoopDbno {

namespace {

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string_view Trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
    }
    return s;
}

bool Finite(const Vec3& v) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

float Level(const Vec3& a, const Vec3& b) {
    const float dx = a[0] - b[0];
    const float dz = a[2] - b[2];
    return std::sqrt(dx * dx + dz * dz);
}

bool ValidPlayer(std::uint8_t n) {
    return n >= 1 && n <= kMostNumber;   // (design-trial-seats-0145 S1: a seat's own number too)
}

// A teammate who counts as up: a player, up, and not a Villain (heroes-villains.md: a spirit revives nobody,
// is nobody to watch or come up beside, and keeps no Hero from the Game Over).
bool Up(const Teammate& t) {
    return ValidPlayer(t.number) && t.state == State::up && !t.villain && !t.out_of_run;
}

// "3", "2.5", "0.5" as a count of `per_one` (tenths: 10, quarter hearts: 4,
// seconds: 1), when it is a whole count of them; nothing for anything else.
std::optional<int> Count(std::string_view text, int per_one) {
    std::string_view whole = text;
    std::string_view part;
    if (const auto dot = text.find('.'); dot != std::string_view::npos) {
        whole = text.substr(0, dot);
        part = text.substr(dot + 1);
        if (part.empty() || part.size() > 2) {
            return std::nullopt;
        }
    }
    if (whole.empty() || whole.size() > 4) {
        return std::nullopt;
    }
    int w = 0;
    if (const auto r = std::from_chars(whole.data(), whole.data() + whole.size(), w);
        r.ec != std::errc{} || r.ptr != whole.data() + whole.size() || w < 0) {
        return std::nullopt;
    }
    int hundredths = 0;
    if (!part.empty()) {
        int p = 0;
        if (const auto r = std::from_chars(part.data(), part.data() + part.size(), p);
            r.ec != std::errc{} || r.ptr != part.data() + part.size() || p < 0) {
            return std::nullopt;
        }
        hundredths = part.size() == 1 ? p * 10 : p;
    }
    const int scaled = hundredths * per_one;
    if (scaled % 100 != 0) {
        return std::nullopt;  // not a whole count: "/dbno time 2.5"
    }
    return w * per_one + scaled / 100;
}

}  // namespace

// --- The rules ---

Rules RulesOf(const proto::DbnoMode& mode) {
    return Rules{mode.on, mode.set_by, mode.bleed_s, mode.revive_tenths, mode.revive_life, mode.boss_grow};
}

std::uint8_t Rules::HoldTenths(std::uint8_t earlier) const {
    const std::uint32_t base = revive_tenths;
    const std::uint32_t grown = (base * (100u + std::uint32_t{boss_grow} * earlier) + 50u) / 100u;
    const std::uint32_t cap = std::min<std::uint32_t>(3u * base, proto::kDbnoMaxReviveTenths);
    return static_cast<std::uint8_t>(std::clamp<std::uint32_t>(std::min(grown, cap), proto::kDbnoMinReviveTenths,
                                                                proto::kDbnoMaxReviveTenths));
}

proto::DbnoMode Ask(bool on, int bleed_s, int revive_tenths, int revive_life, int boss_grow) {
    proto::DbnoMode m;
    m.set_by = 0;
    m.on = on;
    m.bleed_s = static_cast<std::uint8_t>(
        std::clamp<int>(bleed_s, proto::kDbnoMinBleedS, proto::kDbnoMaxBleedS));
    m.revive_tenths = static_cast<std::uint8_t>(
        std::clamp<int>(revive_tenths, proto::kDbnoMinReviveTenths, proto::kDbnoMaxReviveTenths));
    m.revive_life = static_cast<std::uint8_t>(
        std::clamp<int>(revive_life, proto::kDbnoMinReviveLife, proto::kDbnoMaxReviveLife));
    m.boss_grow = static_cast<std::uint8_t>(std::clamp<int>(boss_grow, 0, proto::kDbnoMaxBossGrow));
    return m;
}

std::optional<Command> Parse(std::string_view text) {
    const std::string_view t = Trim(text);
    if (t.size() < 5 || Lower(t.substr(0, 5)) != "/dbno") {
        return std::nullopt;
    }
    if (t.size() > 5 && !std::isspace(static_cast<unsigned char>(t[5]))) {
        return std::nullopt;  // "/dbnox": not ours, sent as chat
    }
    const std::string arg = Lower(Trim(t.substr(5)));
    Command c;
    if (arg.empty()) {
        return c;  // show
    }
    c.kind = Command::Kind::change;
    if (arg == "on" || arg == "1" || arg == "yes") {
        c.on = true;
        return c;
    }
    if (arg == "off" || arg == "0" || arg == "no") {
        c.on = false;
        return c;
    }
    const auto space = arg.find_first_of(" \t");
    if (space != std::string::npos) {
        const std::string_view word = std::string_view(arg).substr(0, space);
        const std::string_view value = Trim(std::string_view(arg).substr(space));
        if (word == "time") {
            c.bleed_s = Count(value, 1);
        } else if (word == "hold") {
            c.revive_tenths = Count(value, 10);
        } else if (word == "hearts") {
            c.revive_life = Count(value, 4);
        } else if (word == "boss") {
            if (value == "on" || value == "1" || value == "yes") c.boss = true;
            if (value == "off" || value == "0" || value == "no") c.boss = false;
        }
    }
    if (!c.bleed_s && !c.revive_tenths && !c.revive_life && !c.boss) {
        c.kind = Command::Kind::bad;
    }
    return c;
}

proto::DbnoMode Applied(const Rules& now, const Command& change) {
    return Ask(change.on.value_or(now.on), change.bleed_s.value_or(now.bleed_s),
               change.revive_tenths.value_or(now.revive_tenths),
               change.revive_life.value_or(now.revive_life),
               change.boss ? (*change.boss ? proto::kDbnoBossGrowDefault : 0) : now.boss_grow);
}

// --- The life guard ---

std::int32_t LifeGuard::Step(std::int32_t life, std::int32_t sum) noexcept {
    const Taken taken = Guarded(guard_.load(std::memory_order_acquire), life, sum);
    if (taken.lethal) {
        guard_.store(Guard::shielded, std::memory_order_release);
        lethal_.store(true, std::memory_order_release);
    }
    return taken.sum;
}

// --- The downed player's side ---

bool InReach(const Vec3& self, const Vec3& at, float slack) {
    if (!Finite(self) || !Finite(at)) {
        return false;
    }
    return std::fabs(self[1] - at[1]) <= kReviveHighM * slack &&
           Level(self, at) <= kReviveReachM * slack;
}

void Machine::Hold(std::uint8_t from, bool holding, std::uint64_t now_us) {
    if (ValidPlayer(from)) {
        hold_us_[from] = holding ? std::max<std::uint64_t>(now_us, 1) : 0;
    }
}

void Machine::Enter(State state, std::uint64_t now_us) {
    state_ = state;
    held_us_ = 0;
    reviver_ = 0;
    alone_us_ = 0;
    left_us_ = 0;
    out_seen_dead_ = false;
    out_written_us_ = now_us;
    hold_us_.fill(0);
    watch_ = 0;
    spectate_since_us_ = now_us;
    quiet_us_ = 0;
    boss_told_ = false;
    move_ = Move::none;
    move_to_ = 0;
    move_since_us_ = 0;
    dying_since_us_ = 0;
    alone_retry_us_ = 0;
    give_up_us_ = 0;
    give_up_armed_ = false;
    out_alone_ = false;
}

bool Standing(const Teammate& t) {  // (the public name of Up: PR 424 and issue 423 made the same rule)
    return Up(t);
}

void Machine::Notice(const Input& in) {
    // No Link of ours to read (our own load, a hitch): nobody is judged
    // gone; who was nearby stays so until we can see again.
    const bool blind = !in.life;
    for (const Teammate& t : in.team) {
        if (!Up(t)) {
            continue;
        }
        std::uint64_t& at = near_us_[t.number];
        // Here now; or loading (a door, a loading zone) after being here: a
        // load counts as still here, however long it takes.
        if (t.here || ((t.loading || blind) && at != 0 && in.now_us <= at + kNearbyGraceUs)) {
            at = std::max<std::uint64_t>(in.now_us, 1);
        }
    }
}

bool Machine::Nearby(const Teammate& t, std::uint64_t now_us) const {
    if (!Up(t)) {
        return false;
    }
    const std::uint64_t at = near_us_[t.number];
    return at != 0 && now_us <= at + kNearbyGraceUs;
}

bool Machine::AnyNearby(const Input& in) const {
    return std::any_of(in.team.begin(), in.team.end(),
                       [&](const Teammate& t) { return Nearby(t, in.now_us); });
}

void Machine::ToEntranceAlone(Output& out, std::uint64_t now_us) {
    watch_ = 0;
    move_ = Move::entrance;
    move_to_ = 0;
    move_since_us_ = now_us;
    out.move_entrance = true;
    out.events.push_back(Event::alone);
}

std::uint8_t Machine::PickWatch(const Input& in) const {
    // Who may be watched: up and nearby (rows 318 + 334: the camera can show
    // them; one taking a door stays watched through its load), by number.
    std::vector<const Teammate*> up;
    for (const Teammate& t : in.team) {
        if (Up(t) && (t.in_game || t.loading) && Nearby(t, in.now_us)) {
            up.push_back(&t);
        }
    }
    if (up.empty()) {
        return 0;
    }
    std::sort(up.begin(), up.end(), [](const Teammate* a, const Teammate* b) { return a->number < b->number; });
    const auto at = std::find_if(up.begin(), up.end(), [&](const Teammate* t) { return t->number == watch_; });
    if (at != up.end()) {
        // The one watched stays, until the switch button: then the next.
        if (!in.next) {
            return watch_;
        }
        return std::next(at) == up.end() ? up.front()->number : (*std::next(at))->number;
    }
    // A first pick (or the one watched is no longer up or nearby): the
    // nearest in our scene, else the lowest number (a nearby one loading).
    const Teammate* best = nullptr;
    float best_m = 0.0f;
    for (const Teammate* t : up) {
        if (!t->scene || !in.scene || !coop::protocol::same_place(*t->scene, *in.scene) || !t->position ||
            !Finite(*t->position)) {
            continue;
        }
        const float m = Level(in.position, *t->position);
        if (best == nullptr || m < best_m) {
            best = t;
            best_m = m;
        }
    }
    return (best != nullptr ? best : up.front())->number;
}

std::uint8_t Machine::PickBeside(const Input& in) const {
    const Teammate* best = nullptr;
    float best_m = 0.0f;
    const Teammate* lowest = nullptr;
    for (const Teammate& t : in.team) {
        if (!Up(t) || !t.in_game) {
            continue;
        }
        if (lowest == nullptr || t.number < lowest->number) {
            lowest = &t;
        }
        if (!t.scene || !in.scene || !coop::protocol::same_place(*t.scene, *in.scene) || !t.position ||
            !Finite(*t.position)) {
            continue;
        }
        const float m = Level(in.position, *t.position);
        if (best == nullptr || m < best_m) {
            best = &t;
            best_m = m;
        }
    }
    return best != nullptr ? best->number : lowest != nullptr ? lowest->number : 0;
}

void Machine::NoticeRespawns(const Input& in) {
    if (!in.hv_free_play || !in.connected) {
        paid_.fill({});
        own_paid_ = false;
        hold_wait_us_ = 0;
        return;
    }
    for (const Teammate& t : in.team) {
        if (!ValidPlayer(t.number)) {
            continue;
        }
        Paid& p = paid_[t.number];
        if (p.left != proto::kRoundUnlimited && p.left > 0 && t.respawns_left == p.left - 1) {
            p.since_us = std::max<std::uint64_t>(in.now_us, 1);
            p.spectating = false;
        }
        p.left = t.respawns_left;
        if (p.since_us == 0) {
            continue;
        }
        if (t.state == State::spectating) {
            p.spectating = true;
        } else if (p.spectating || in.now_us >= p.since_us + kRespawnToldUs) {
            p.since_us = 0;  // back up (or down once more): that respawn is used
        }
    }
}

bool Machine::OwnRespawn(const Input& in) const {
    return in.hv_free_play && in.connected && !in.villain && !in.run.on && (own_paid_ || in.respawns_left > 0);
}

bool Machine::TeamRespawn(const Input& in) const {
    return in.hv_free_play && in.connected && !in.villain && !in.run.on &&
           std::any_of(in.team.begin(), in.team.end(), [&](const Teammate& t) {
               return ValidPlayer(t.number) && !t.villain && (t.in_game || t.loading) &&
                      (t.respawns_left > 0 || paid_[t.number].since_us != 0);
           });
}

bool Machine::Quiet(const Input& in) const {
    // The one watched, and everyone up in its scene: no enemy near any of them.
    const Teammate* watched = nullptr;
    for (const Teammate& t : in.team) {
        if (t.number == watch_) {
            watched = &t;
        }
    }
    if (watched == nullptr || !Up(*watched) || !watched->in_game) {
        return false;
    }
    for (const Teammate& t : in.team) {
        if (!Up(t) || !t.in_game) {
            continue;
        }
        const bool with_them =
            &t == watched || (t.scene && watched->scene && coop::protocol::same_place(*t.scene, *watched->scene));
        if (with_them && t.threat == Threat::enemy) {
            return false;
        }
    }
    return true;
}

std::uint8_t Machine::PickReviver(const Input& in) const {
    std::uint8_t best = 0;
    for (const Teammate& t : in.team) {
        if (!Up(t) || !t.in_game || !t.scene || !in.scene ||
            !coop::protocol::same_place(*t.scene, *in.scene) || !t.position ||
            !InReach(in.position, *t.position, t.number == reviver_ ? kReviveKeepSlack : kReviveSlack)) {
            continue;
        }
        const std::uint64_t at = hold_us_[t.number];
        if (at == 0 || in.now_us > at + kHoldLiveUs) {
            continue;
        }
        if (t.number == reviver_) {
            return reviver_;  // whoever began goes on
        }
        if (best == 0 || t.number < best) {
            best = t.number;
        }
    }
    return best;
}

Output Machine::Frame(const Input& in) {
    Output out;
    // A frame with no Link (a load) takes no time off anything, nor does one with the party's world held (a Trial of
    // Courage pick): nobody can move to help, so no down clock runs (bleed-out, wipe, revive, give up, quiet).
    const std::uint64_t passed = last_us_ == 0 || in.now_us <= last_us_ ? 0 : in.now_us - last_us_;
    const std::uint64_t step = !in.life || in.world_held ? 0 : std::min(passed, kMaxStepUs);
    last_us_ = in.now_us;
    if (in.world_held) {
        // What ends at a time of the clock moves on with it: the shield after a revive, a bottled fairy's time to
        // bring us back (its game is held too), the least time spectating.
        if (mercy_until_us_ > in.now_us - passed) mercy_until_us_ += passed;
        if (dying_since_us_ != 0) dying_since_us_ += passed;
        if (spectate_since_us_ != 0) spectate_since_us_ += passed;
        // The one reviving us has their pad on the pick: they go on where they were, with kHoldLiveUs to press again.
        if (reviver_ != 0) hold_us_[reviver_] = std::max<std::uint64_t>(in.now_us, 1);
    }
    // (design-rogue-core 4.4: a run's rules stand also with no session: solo is one life, its end the run's)
    const bool active = in.rules.on && (in.connected || in.run.on) && in.guard_live;
    const bool run = in.run.on;
    // Up counts while in the game or loading (a door, a loading zone, a
    // teleport, however long it takes): a teammate in `team` is connected; a
    // stuck or gone one leaves the session (player_left) and the team. The
    // title screen (no scene, not loading) is not up.
    const bool someone_up =
        in.connected && std::any_of(in.team.begin(), in.team.end(), [](const Teammate& t) {
            return Up(t) && (t.in_game || t.loading);
        });
    const std::int32_t revive_life =
        std::max<std::int32_t>(kDownedLife, in.max_life && *in.max_life > 0
                                                ? std::min<std::int32_t>(in.rules.revive_life, *in.max_life)
                                                : in.rules.revive_life);

    Notice(in);
    NoticeRespawns(in);
    // Heroes vs Villains in free play: nobody up is no Game Over yet while a Hero has a respawn left.
    const State before = state_;
    const bool own_respawn = OwnRespawn(in);
    if (someone_up || own_respawn || state_ == State::up || state_ == State::out) {
        hold_wait_us_ = 0;
    } else {
        hold_wait_us_ += step;
    }
    const bool hold_wipe = own_respawn || (TeamRespawn(in) && hold_wait_us_ < kRespawnHoldUs);

    // design-dbno-boss-revive-grow-0142: our downs in this boss fight, forgotten kBossDownsKeepUs after it.
    if (in.boss_fight) {
        boss_fight_us_ = std::max<std::uint64_t>(in.now_us, 1);
    } else if (boss_downs_ != 0 && (boss_fight_us_ == 0 || in.now_us >= boss_fight_us_ + kBossDownsKeepUs)) {
        boss_downs_ = 0;
    }

    if (in.life) {
        gone_since_us_ = 0;
    } else if (gone_since_us_ == 0) {
        gone_since_us_ = std::max<std::uint64_t>(in.now_us, 1);
    }

    if (in.villain && (state_ == State::downed || state_ == State::spectating)) {
        Enter(State::up, in.now_us);
        out.write_life = revive_life;
    }
    // A run's result: every Link up again with the rules' hearts (the trip home needs a Link that can be moved).
    if (run && in.run.revive_all && state_ != State::up) {
        Enter(State::up, in.now_us);
        mercy_until_us_ = in.now_us + kMercyUs;
        out.write_life = revive_life;
        out.events.push_back(Event::got_up);
    }

    switch (state_) {
    case State::up:
        if (active && in.lethal && someone_up && !AnyNearby(in) && !run) {
            // Row 334: nobody nearby could revive us: no downed wait, the
            // row 318 respawn at once (our entrance, then up). Nobody up
            // anywhere is the downed path below, so the wipe check stands.
            Enter(State::spectating, in.now_us);
            ToEntranceAlone(out, in.now_us);
        } else if (active && in.lethal) {
            Enter(State::downed, in.now_us);
            left_us_ = in.rules.BleedUs();
            // The hold grows with the downs before this one in a boss fight (frozen for this down).
            earlier_downs_ = in.boss_fight ? boss_downs_ : 0;
            if (in.boss_fight && boss_downs_ < 255) ++boss_downs_;
            out.events.push_back(Event::went_down);
        } else if (active && dying_since_us_ != 0 &&
                   (in.game_over || (in.life && *in.life <= 0 && in.now_us >= dying_since_us_ + kDyingUs) ||
                    (!in.life && gone_since_us_ != 0 && in.now_us >= gone_since_us_ + kGoneDeadUs))) {
            // The last one standing (the guard was off) or a pit: the game's
            // own death ran and no fairy saved him (its Game Over, or the life
            // stayed 0). Out, so the others know nobody is up. Row 350: a
            // moment with no life (the fairy's revive is an event) is not it.
            Enter(State::out, in.now_us);
            out_seen_dead_ = true;
            out_alone_ = someone_up;  // row 330: the others play on; back beside one of them
            out.events.push_back(Event::died);
        } else if (active && in.life && *in.life <= 0) {
            if (dying_since_us_ == 0) {
                dying_since_us_ = std::max<std::uint64_t>(in.now_us, 1);  // still up: a fairy may save him
            }
        } else if (!active || (in.life && *in.life > 0)) {
            dying_since_us_ = 0;
        }
        break;
    case State::downed:
        if (in.life && *in.life <= 0) {
            // The game took the life anyway: its death runs.
            Enter(State::out, in.now_us);
            out_seen_dead_ = true;
            out_alone_ = someone_up;  // row 330
            out.events.push_back(Event::died);
            break;
        }
        if (in.connected && !in.rules.on) {
            Enter(State::up, in.now_us);
            out.write_life = revive_life;
            out.events.push_back(Event::got_up);
            break;
        }
        if (gone_since_us_ != 0 && in.now_us >= gone_since_us_ + kGoneUs) {
            Enter(State::up, in.now_us);  // left the game: the next save's life stands
            break;
        }
        // Offline (a blip, or the rules not yet heard) nobody is counted:
        // the wipe waits, the bleed-out runs on.
        // (a run counts the wipe also solo: nobody else is ever up there)
        alone_us_ = someone_up || (!in.connected && !run) ? 0 : alone_us_ + step;
        // A frame with no Link read (no life, no place: a hitch, a load) takes no time and keeps the reviver as it
        // is: judged with no position, it dropped the reviver and emptied the ring (row 389). The party's world held:
        // the same.
        if (in.life && !in.world_held) {
            reviver_ = PickReviver(in);
        }
        if (reviver_ == 0 && someone_up && !AnyNearby(in) && !run) {
            // Rows 318 + 334: downed only with someone nearby. The last one
            // nearby left (past kNearbyGraceUs; a door's load from beside us
            // still counts): the entrance at once, as when the one watched leaves.
            Enter(State::spectating, in.now_us);
            ToEntranceAlone(out, in.now_us);
            break;
        }
        // Row 330: give up (hold A kGiveUpUs, a fresh press; not while a
        // teammate revives us, and only with one up: alone, the wipe stands).
        // A pressed while the party's world is held is the pick's: it never counts, nor held on after it.
        if (in.world_held) {
            give_up_armed_ = false;
        } else if (!in.give_up) {
            give_up_armed_ = true;
        }
        give_up_us_ = give_up_armed_ && in.give_up && reviver_ == 0 && someone_up ? give_up_us_ + step : 0;
        if (give_up_us_ >= kGiveUpUs) {
            // The bleed-out's co-op death, now: watch the one nearby, back
            // beside them once no enemy is near (never the Game Over's last save).
            Enter(State::spectating, in.now_us);
            watch_ = PickWatch(in);
            if (watch_ == 0 && !run) {   // (a run: the next wave brings us up beside one standing)
                // Nobody nearby to watch (a moment's gap): beside whoever is up.
                move_to_ = PickBeside(in);
                if (move_to_ != 0) {
                    move_ = Move::beside;
                    move_since_us_ = in.now_us;
                    out.move_beside = move_to_;
                } else {
                    ToEntranceAlone(out, in.now_us);
                }
            }
            out.by = watch_ != 0 ? watch_ : move_to_;
            out.events.push_back(Event::gave_up);
            if (in.life && *in.life != kDownedLife) {
                out.write_life = kDownedLife;
            }
            break;
        }
        if (reviver_ != 0) {
            held_us_ += step;  // the bleed-out stands still meanwhile
        } else {
            held_us_ = 0;
            left_us_ -= std::min(left_us_, step);
        }
        if (reviver_ != 0 && held_us_ >= HoldUs(in.rules)) {
            out.by = reviver_;
            Enter(State::up, in.now_us);
            mercy_until_us_ = in.now_us + kMercyUs;
            out.write_life = revive_life;
            out.events.push_back(Event::revived);
        } else if (alone_us_ >= kWipeGraceUs && run) {
            out.all_down = true;   // (the run ends: no Game Over; we lie shielded until the result)
            if (in.life && *in.life != kDownedLife) {
                out.write_life = kDownedLife;
            }
        } else if (alone_us_ >= kWipeGraceUs && own_respawn) {
            // Heroes vs Villains, free play: nobody is up to revive us and we have a respawn: back at the entrance.
            Enter(State::spectating, in.now_us);
            ToEntranceAlone(out, in.now_us);
            if (in.life && *in.life != kDownedLife) {
                out.write_life = kDownedLife;
            }
        } else if (alone_us_ >= kWipeGraceUs && !hold_wipe) {
            out.events.push_back(Event::wiped);
            Enter(State::out, in.now_us);
            out.write_life = 0;
        } else if (left_us_ == 0) {
            // Not revived in time: watch the others until the fight is over.
            Enter(State::spectating, in.now_us);
            watch_ = PickWatch(in);
            if (watch_ == 0 && someone_up && !run) {
                ToEntranceAlone(out, in.now_us);  // row 318: nobody nearby to watch
            } else {
                out.by = watch_;
                out.events.push_back(Event::bled_out);
            }
            if (in.life && *in.life != kDownedLife) {
                out.write_life = kDownedLife;
            }
        } else if (in.life && *in.life != kDownedLife) {
            out.write_life = kDownedLife;
        }
        break;
    case State::spectating:
        if (in.life && *in.life <= 0) {
            Enter(State::out, in.now_us);
            out_seen_dead_ = true;
            out_alone_ = someone_up;  // row 330
            out.events.push_back(Event::died);
            break;
        }
        if (in.connected && !in.rules.on) {
            Enter(State::up, in.now_us);
            out.write_life = revive_life;
            out.events.push_back(Event::got_up);
            break;
        }
        if (gone_since_us_ != 0 && in.now_us >= gone_since_us_ + kGoneUs) {
            Enter(State::up, in.now_us);
            break;
        }
        alone_us_ = someone_up || (!in.connected && !run) ? 0 : alone_us_ + step;
        if (alone_us_ >= kWipeGraceUs && run) {
            out.all_down = true;
            if (in.life && *in.life != kDownedLife) {
                out.write_life = kDownedLife;
            }
            break;
        }
        if (alone_us_ >= kWipeGraceUs && !hold_wipe) {
            out.events.push_back(Event::wiped);
            Enter(State::out, in.now_us);
            out.write_life = 0;
            break;
        }
        watch_ = PickWatch(in);
        {
            // design-boss-owner-model-0144 P5 (rule 7): in a boss fight a spectator watches until the boss falls
            // (CoopBoss::Fighting over: its death's outro ran, or its defeat was heard). The quiet rule waits: a
            // boss away from the one watched (under the floor, across the room) is no end of the fight. A move
            // already asked, the row 318 entrance (nobody here to watch) and the wipe stand as they are.
            const bool boss_hold = in.boss_spectate && !run;
            if (boss_hold && !boss_told_ && move_ == Move::none && watch_ != 0) {
                boss_told_ = true;
                out.by = watch_;
                out.events.push_back(Event::boss_watch);
            }
            quiet_us_ = in.connected && !boss_hold && Quiet(in) ? quiet_us_ + step : 0;
        }
        {
            // Coming back: first our Link is moved (beside the one watched,
            // else to the entrance), then up. Never up where we lay with an
            // enemy near us.
            bool respawn = false;
            if (move_ != Move::none) {
                const bool late = in.now_us >= move_since_us_ + kRespawnWaitUs;
                if (in.moved == Moved::done) {
                    respawn = true;
                } else if (in.moved == Moved::failed || late) {
                    if (move_ == Move::beside) {
                        move_ = Move::entrance;
                        move_to_ = 0;  // (beside nobody now: the respawned line names no one)
                        move_since_us_ = in.now_us;
                        out.move_entrance = true;
                    } else if (!in.enemy_near_us) {
                        respawn = true;  // up where we lay: nothing near
                    } else {
                        move_ = Move::none;  // try again once it is quiet again
                        quiet_us_ = 0;
                        alone_retry_us_ = in.now_us + kQuietUs;
                    }
                }
            } else if (run) {
                // design-rogue-core 4.4: back up at the next wave's start, beside a player standing (the respawn's
                // own move, then up with the rules' hearts); never by the quiet rule in the arena.
                if (in.run.wave_start && someone_up) {
                    move_to_ = watch_ != 0 ? watch_ : PickBeside(in);
                    if (move_to_ != 0) {
                        move_ = Move::beside;
                        move_since_us_ = in.now_us;
                        out.move_beside = move_to_;
                    }
                }
            } else if (watch_ == 0 && (someone_up || (own_respawn && alone_us_ >= kWipeGraceUs)) && in.connected &&
                       in.now_us >= alone_retry_us_) {
                // Row 318: nobody nearby to watch (the one watched left by a
                // door or a warp, kNearbyGraceUs past): the entrance at once.
                // Heroes vs Villains, free play: also with nobody up, on our own respawn.
                ToEntranceAlone(out, in.now_us);
            } else if (quiet_us_ >= kQuietUs && in.now_us >= spectate_since_us_ + kSpectateMinUs) {
                move_ = Move::beside;
                move_to_ = watch_;
                move_since_us_ = in.now_us;
                out.move_beside = watch_;
            }
            if (respawn) {
                const std::uint8_t beside = move_to_;
                Enter(State::up, in.now_us);
                mercy_until_us_ = in.now_us + kMercyUs;
                out.write_life = run ? revive_life   // (a run: the rules' hearts, design 4.4)
                                     : std::max<std::int32_t>(kDownedLife, in.max_life && *in.max_life > 0
                                                                               ? std::min(kRespawnLife, *in.max_life)
                                                                               : kRespawnLife);
                out.by = beside;
                out.events.push_back(Event::respawned);
                break;
            }
        }
        if (in.life && *in.life != kDownedLife) {
            out.write_life = kDownedLife;
        }
        break;
    case State::out:
        if (!in.life || *in.life <= 0) {
            out_seen_dead_ = true;  // dead, or no Link (the game over screen, a reload)
        } else if (out_seen_dead_) {
            // Row 330: died while the others played on (not the wipe): the
            // Game Over's Try Again put us at our last save, maybe far away.
            const bool rejoin = out_alone_ && in.connected && in.rules.on && someone_up;
            Enter(State::up, in.now_us);
            if (rejoin) {
                out.move_beside = PickBeside(in);
                out.by = out.move_beside;
            }
            out.events.push_back(Event::back);
        } else if (in.now_us >= out_written_us_ + kOutAgainUs) {
            out.write_life = 0;  // the first write did not hold
            out_written_us_ = in.now_us;
        }
        break;
    }

    if (state_ != State::spectating) {
        own_paid_ = false;
    } else if (before != State::spectating) {
        own_paid_ = in.hv_free_play && in.respawns_left > 0;  // (the server takes it off the count once told)
    }

    out.state = state_;
    switch (state_) {
    case State::up:
        // A bottled fairy: the guard stays off, so the game's own death runs and
        // its fairy revives us (row 162); the dying watch above sees him back up.
        out.guard = in.now_us < mercy_until_us_                   ? Guard::shielded
                    // (a run: one life also alone; design-rogue-core P2: a bottled fairy saves us there too, by the
                    // game's own rule before LifeGuard, as outside a run; its failure is out, the run's Game Over rule)
                    // (Heroes vs Villains, free play: the last Hero up is downed too while a Hero has a respawn left)
                    : active && (someone_up || run || hold_wipe) && !in.bottled_fairy ? Guard::last_stand
                                                                                   : Guard::off;
        break;
    case State::downed:
        out.guard = Guard::shielded;
        out.left_us = left_us_;
        out.reviver = reviver_;
        out.can_give_up = reviver_ == 0 && someone_up;
        out.give_up = std::min(1.0f, static_cast<float>(give_up_us_) / static_cast<float>(kGiveUpUs));
        out.progress = std::min(1.0f, static_cast<float>(held_us_) / static_cast<float>(HoldUs(in.rules)));
        break;
    case State::spectating:
        out.guard = Guard::shielded;
        out.watching = watch_;
        break;
    case State::out:
        out.guard = Guard::off;
        break;
    }

    // What the others are told.
    if (!in.connected) {
        sent_.reset();  // a new connection knows nothing of us
        tell_again_ = false;
        return out;
    }
    proto::DbnoStatus status;
    status.state = state_;
    if (state_ == State::downed) {
        status.left_tenths = static_cast<std::uint16_t>(
            std::min<std::uint64_t>((left_us_ + 99'999) / 100'000, proto::kDbnoMaxLeftTenths));
        status.reviver = reviver_;
        status.progress = reviver_ == 0 ? 0 : static_cast<std::uint8_t>(out.progress * 255.0f);
        status.hold_tenths = in.rules.HoldTenths(earlier_downs_);
    }
    bool due = false;
    if (!sent_) {
        due = state_ != State::up;
    } else if (sent_->state != status.state || sent_->reviver != status.reviver) {
        due = true;
    } else if (*sent_ != status) {
        due = in.now_us >= sent_us_ + (reviver_ != 0 ? kStateSendRevivingUs : kStateSendUs);
    }
    if (tell_again_ && state_ != State::up) {
        due = true;
    }
    tell_again_ = false;
    if (due) {
        sent_ = status;
        sent_us_ = in.now_us;
        out.send = status;
    }
    return out;
}

Rules RunRules(const Rules& session, bool connected) {
    Rules r = connected ? session : Rules{};
    r.on = true;
    if (!connected) r.bleed_s = 0;   // (solo: one life, design-rogue-core 4.4; a bottled fairy is the game's own, P2)
    return r;
}

// --- The other players' states ---

void Roster::Set(const proto::DbnoStatus& status, std::uint64_t now_us) {
    if (ValidPlayer(status.player_number)) {
        entries_[status.player_number] = Entry{status, now_us};
    }
}

void Roster::Left(std::uint8_t number) {
    if (ValidPlayer(number)) {
        entries_[number].reset();
    }
}

void Roster::Clear() {
    entries_.fill(std::nullopt);
}

State Roster::StateOf(std::uint8_t number) const {
    if (!ValidPlayer(number) || !entries_[number]) {
        return State::up;
    }
    return entries_[number]->status.state;
}

std::optional<Roster::Entry> Roster::Downed(std::uint8_t number) const {
    if (StateOf(number) != State::downed) {
        return std::nullopt;
    }
    return entries_[number];
}

std::uint64_t Roster::LeftUs(const Entry& entry, std::uint64_t now_us) {
    const std::uint64_t said = std::uint64_t{entry.status.left_tenths} * 100'000;
    if (entry.status.reviver != 0 || now_us <= entry.at_us) {
        return said;
    }
    return said - std::min(said, now_us - entry.at_us);
}

void Roster::Held(std::uint64_t now_us) {
    for (auto& e : entries_) {
        if (e) e->at_us = std::max(e->at_us, now_us);
    }
}

std::uint64_t Roster::HoldUs(const std::optional<Entry>& entry, const Rules& rules) {
    if (entry && entry->status.hold_tenths != 0) {
        return std::uint64_t{entry->status.hold_tenths} * 100'000;
    }
    return rules.ReviveUs();
}

// --- Enemies near our Link ---

bool AnyNear(const Vec3& self, std::span<const Vec3> foes) {
    if (!Finite(self)) {
        return false;
    }
    return std::any_of(foes.begin(), foes.end(), [&](const Vec3& f) {
        return Finite(f) && std::fabs(f[1] - self[1]) <= kReviveHighM * 4.0f && Level(self, f) <= kThreatReachM;
    });
}

std::optional<proto::DbnoThreat> ThreatTeller::Frame(std::uint64_t now_us, bool able, bool enemy_near) {
    if (!able) {
        sent_.reset();
        return std::nullopt;
    }
    if (sent_ && *sent_ == enemy_near && now_us < sent_us_ + kThreatSendUs) {
        return std::nullopt;
    }
    sent_ = enemy_near;
    sent_us_ = now_us;
    return proto::DbnoThreat{0, enemy_near};
}

// --- The reviver's side ---

void Reviver::Reset() {
    target_ = 0;
    holding_ = false;
    sent_us_ = 0;
}

Reviver::Out Reviver::Frame(std::uint64_t now_us, bool able, bool button, const Vec3& self,
                            const std::optional<std::string>& scene, std::span<const Fallen> fallen) {
    // The one we are at stays ours a little past the reach, so standing on
    // its edge does not flicker; else the nearest (the lower number on a tie).
    std::uint8_t pick = 0;
    float pick_m = 0.0f;
    if (able && scene) {
        for (const Fallen& f : fallen) {
            if (!ValidPlayer(f.number) || !f.scene || !coop::protocol::same_place(*f.scene, *scene)) {
                continue;
            }
            if (f.number == target_ && InReach(self, f.position, 1.2f)) {
                pick = f.number;
                break;
            }
            if (!InReach(self, f.position)) {
                continue;
            }
            const float m = Level(self, f.position);
            if (pick == 0 || m < pick_m || (m == pick_m && f.number < pick)) {
                pick = f.number;
                pick_m = m;
            }
        }
    }

    Out out;
    if (holding_ && (pick != target_ || !button)) {
        // Let go of the one we held, before anything else.
        out.send = proto::DbnoRevive{0, target_, false};
        holding_ = false;
        target_ = pick;
        out.target = target_;
        return out;
    }
    target_ = pick;
    out.target = target_;
    if (target_ != 0 && button) {
        if (!holding_ || now_us >= sent_us_ + kHoldSendUs) {
            out.send = proto::DbnoRevive{0, target_, true};
            sent_us_ = now_us;
        }
        holding_ = true;
    }
    out.holding = holding_;
    return out;
}

// --- The ring on the reviver's screen (design-interactions-smooth P4) ---

void ReviveRing::Reset() {
    *this = ReviveRing{};
}

float ReviveRing::Frame(std::uint64_t now_us, std::uint8_t target, bool holding, std::uint64_t revive_us, float told,
                        std::uint64_t told_at_us) {
    told = std::clamp(told, 0.0f, 1.0f);
    if (!holding || target == 0 || revive_us == 0) {
        Reset();
        return told;  // let go: the downed value
    }
    if (!holding_ || target != target_) {
        // The first held frame (our first DBNO_REVIVE): count on from what the downed game last told.
        Reset();
        holding_ = true;
        target_ = target;
        shown_ = told;
        last_us_ = now_us;
        told_at_us_ = told_at_us;
        return shown_;
    }
    const std::uint64_t step = std::min(now_us > last_us_ ? now_us - last_us_ : 0, kMaxStepUs);
    last_us_ = now_us;
    const bool pulled = told_at_us != told_at_us_;
    if (pulled) {
        // A new DBNO_STATE: pull to it (no own step this frame: its value is the fresher one).
        told_at_us_ = told_at_us;
        if (told > shown_) {
            shown_ = told;  // also: the downed game counts us again after a stall
            easing_ = false;
            stalled_ = false;
        } else if (shown_ - told > kRingLeadMax) {
            // It does not count our hold (another reviver, out of its reach): ease down to its value and count no
            // further on our own until it rises again (the fallback: the downed value only).
            easing_ = true;
            stalled_ = true;
            ease_from_ = shown_;
            ease_to_ = told;
            ease_start_us_ = now_us;
        }
    }
    if (easing_) {
        const float t = std::min(1.0f, static_cast<float>(now_us - ease_start_us_) / static_cast<float>(kRingEaseUs));
        shown_ = ease_from_ + (ease_to_ - ease_from_) * t;
        easing_ = t < 1.0f;
    } else if (!stalled_ && !pulled) {
        shown_ += static_cast<float>(step) / static_cast<float>(revive_us);  // the downed game's pace
        // Never past the downed value by more than kRingLeadMax: a hold it does not count (no DBNO_STATE comes when
        // its status stays the same) stalls the ring there instead of filling it to the end for nothing.
        shown_ = std::min(shown_, told + kRingLeadMax);
    }
    shown_ = std::clamp(shown_, 0.0f, 1.0f);
    return shown_;
}

// --- The pad ---

Pad DownedPad(const Pad& in, bool game_crawl) {
    Pad out = in;
    out.buttons &= pad::plus | pad::minus | pad::stick_l_dirs | pad::stick_r_dirs;
    if (game_crawl) {
        return out;
    }
    out.stick[0] = in.stick[0] * kCrawlStickPercent / 100;
    out.stick[1] = in.stick[1] * kCrawlStickPercent / 100;
    return out;
}

Pad DownedOcarinaPad(const Pad& in, std::uint32_t read) {
    Pad out = DownedPad(in);
    out.buttons &= ~pad::b;
    if (read % kOcarinaPutAwayPeriod < kOcarinaPutAwayHeld) {
        out.buttons |= pad::b;
    }
    return out;
}

Pad SpectatorPad(const Pad& in) {
    Pad out;
    out.buttons = in.buttons & (pad::plus | pad::minus | pad::stick_r_dirs);
    out.stick[2] = in.stick[2];
    out.stick[3] = in.stick[3];
    return out;
}

Pad DownOrWatchPad(State state, bool own_event, const Pad& in, bool game_crawl, bool menu) {
    if (own_event || menu) {
        return in;
    }
    switch (state) {
    case State::downed:
        return DownedPad(in, game_crawl);
    case State::spectating:
        return SpectatorPad(in);
    default:
        return in;
    }
}

Pad ReviverPad(const Pad& in) {
    Pad out = in;
    out.buttons &= ~pad::revive;
    return out;
}

// --- What the screen shows ---

std::string Clock(std::uint64_t left_us) {
    const std::uint64_t s = (left_us + 999'999) / 1'000'000;
    const std::uint64_t rest = s % 60;
    return std::to_string(s / 60) + (rest < 10 ? ":0" : ":") + std::to_string(rest);
}

std::string RulesLine(const Rules& rules, std::uint8_t self, std::string_view by_name) {
    std::string line;
    if (!rules.on) {
        line = "Down but not out is off: at no hearts you die";
    } else {
        const int tenths = rules.revive_tenths;
        line = "Down but not out is on: " + Clock(rules.BleedUs()) + " to be revived, hold " + std::string(pad::kReviveButtonName) + " " +
               std::to_string(tenths / 10) + (tenths % 10 != 0 ? "." + std::to_string(tenths % 10) : "") +
               " s, back with " + CoopPvp::Hearts(rules.revive_life) +
               (rules.boss_grow != 0 ? ", longer in boss fights" : "");
    }
    if (rules.set_by != 0) {
        line += rules.set_by == self ? " (you changed it)"
                                     : " (" + std::string(by_name.empty() ? "the host" : by_name) + " changed it)";
    }
    return line;
}

std::optional<std::string> OwnLine(Event event, std::string_view by_name) {
    switch (event) {
    case Event::went_down:
        return "You are down. A teammate can revive you";
    case Event::revived:
        return std::string(by_name.empty() ? "A teammate" : by_name) + " revived you";
    case Event::bled_out:
        return "Nobody reached you in time: you watch " + std::string(by_name.empty() ? "a teammate" : by_name) +
               " and come back once no enemy is near (A: watch the next player)";
    case Event::respawned:
        if (by_name.empty()) {
            return std::string("No teammate is near: you are back at the entrance");
        }
        return "No enemy is near: you are back beside " + std::string(by_name);
    case Event::wiped:
        return "Nobody is left standing";
    case Event::got_up:
        return "Down but not out was turned off: you are up again";
    case Event::gave_up:
        if (by_name.empty()) {
            return std::string("You gave up");
        }
        return "You gave up: you watch " + std::string(by_name) + " and come back beside them once no enemy is near";
    case Event::back:
        if (!by_name.empty()) {
            return "You are back: you go to " + std::string(by_name);  // row 330: not left at the last save
        }
        break;
    case Event::boss_watch:
        return "The boss fight goes on: you watch " + std::string(by_name.empty() ? "a teammate" : by_name) +
               " until the boss falls";
    case Event::died:
    case Event::alone:  // the respawned line that follows says it
        break;
    }
    return std::nullopt;
}

BannerUse BannerUseOf(std::string_view own_line) {
    for (const std::string_view down :
         {"You are down.", "Nobody reached you in time:", "You gave up", "The boss fight goes on:"}) {
        if (own_line.starts_with(down)) {
            return BannerUse::while_down;
        }
    }
    return BannerUse::page;
}

std::optional<std::string> TheirLine(const std::optional<proto::DbnoStatus>& before,
                                     const proto::DbnoStatus& now, std::string_view name,
                                     std::string_view reviver_name) {
    const State was = before ? before->state : State::up;
    if (was == now.state) {
        return std::nullopt;
    }
    const std::string who(name.empty() ? "P" + std::to_string(now.player_number) : std::string(name));
    switch (now.state) {
    case State::downed:
        return who + " is down: hold " + std::string(pad::kReviveButtonName) + " beside them to revive";
    case State::out:
        return who + " is out";
    case State::spectating:
        return who + " is watching: back once no enemy is near";
    case State::up:
        if (was == State::downed && before->reviver != 0) {
            return std::string(reviver_name.empty() ? "P" + std::to_string(before->reviver)
                                                    : std::string(reviver_name)) +
                   " revived " + who;
        }
        if (was == State::downed || was == State::spectating) {
            return who + " is up again";
        }
        break;  // back after out: the game's own business
    }
    return std::nullopt;
}

}  // namespace CoopDbno
