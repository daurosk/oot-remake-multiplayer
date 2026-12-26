// SPDX-License-Identifier: GPL-3.0-or-later
//
// /teleport <player> (coop_teleport.h). No emulator code.

#include "coop_teleport.h"

#include "coop/protocol/scene_place.hpp"
#include "coop/protocol/scene_world.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

#include "coop_boss.h"
#include "coop_dungeon.h"
#include "coop_kill_gate.h"
#include "coop_quests.h"
#include "coop_rooms.h"

namespace CoopTeleport {
namespace {

using coop::protocol::Age;
using coop::protocol::JoinRefuseReason;

struct StartPoint {
    std::string_view scene;
    std::string_view name;
    float x;
    float y;
    float z;
    bool entrance_actor;  // the scene has a FieldAndDungeonEntranceEventRequestActor of this name
};

constexpr StartPoint kStartPoints[] = {
#include "coop_start_points.inc"
};

std::string Lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.remove_suffix(1);
    }
    return s;
}

std::string Shown(const Player& p) {
    return p.name.empty() ? "P" + std::to_string(p.number) : p.name;
}

const char* AgeName(Age age) {
    return age == Age::child ? "child" : "adult";
}

} // namespace

std::optional<Command> Parse(std::string_view text) {
    text = Trim(text);
    if (text.empty() || text.front() != '/') {
        return std::nullopt;
    }
    text.remove_prefix(1);
    const auto space = text.find_first_of(" \t");
    const std::string word = Lower(text.substr(0, space));
    if (word == "unstuck") {
        // design-unstuck-row-0143: the Unstuck row's command; anything after it is ignored
        Command c;
        c.kind = Command::Kind::unstuck;
        return c;
    }
    if (word != "teleport" && word != "tp") {
        return std::nullopt;
    }
    Command c;
    const std::string_view rest = space == std::string_view::npos ? std::string_view{} : Trim(text.substr(space));
    if (rest.empty()) {
        c.kind = Command::Kind::list;
    } else {
        c.kind = Command::Kind::go;
        c.name = std::string(rest);
    }
    return c;
}

std::string ListLine(std::span<const Player> players, std::uint8_t self) {
    std::string line;
    for (const auto& p : players) {
        if (p.number == self) {
            continue;
        }
        line += line.empty() ? "" : ", ";
        line += Shown(p) + " (" + std::to_string(p.number) + ")";
    }
    if (line.empty()) {
        return "teleport: nobody else is here";
    }
    return "teleport to: " + line + ". Type /teleport <name>";
}

Found FindPlayer(std::string_view wanted, std::span<const Player> players, std::uint8_t self) {
    Found f;
    const std::string want = Lower(Trim(wanted));
    if (want.empty()) {
        f.error = ListLine(players, self);
        return f;
    }
    const auto found = [&](const Player& p) {
        if (p.number == self) {
            f.error = "teleport: that is you";
            return f;
        }
        f.number = p.number;
        f.name = Shown(p);
        return f;
    };
    // The whole name.
    for (const auto& p : players) {
        if (!p.name.empty() && Lower(p.name) == want) {
            return found(p);
        }
    }
    // A unique start of a name (not ours).
    const Player* only = nullptr;
    std::string several;
    int count = 0;
    for (const auto& p : players) {
        if (p.number == self || p.name.empty()) {
            continue;
        }
        if (Lower(p.name).rfind(want, 0) == 0) {
            ++count;
            only = &p;
            several += several.empty() ? "" : ", ";
            several += Shown(p);
        }
    }
    if (count == 1) {
        return found(*only);
    }
    if (count > 1) {
        f.error = "teleport: \"" + std::string(Trim(wanted)) + "\" could be " + several + ": type more of the name";
        return f;
    }
    // The number: "2" or "p2".
    std::string_view digits = want;
    if (!digits.empty() && digits.front() == 'p') {
        digits.remove_prefix(1);
    }
    if (digits.size() == 1 && digits[0] >= '1' && digits[0] <= '4') {
        const auto n = static_cast<std::uint8_t>(digits[0] - '0');
        for (const auto& p : players) {
            if (p.number == n) {
                return found(p);
            }
        }
    }
    f.error = "teleport: nobody called \"" + std::string(Trim(wanted)) + "\" is here. " + ListLine(players, self);
    return f;
}

std::optional<Age> AgeOfScene(std::string_view scene) {
    const auto ends = [&](std::string_view tail) {
        return scene.size() > tail.size() && scene.substr(scene.size() - tail.size()) == tail;
    };
    if (ends("_Child")) {
        return Age::child;
    }
    if (ends("_Adult")) {
        return Age::adult;
    }
    return std::nullopt;
}

void LinkHome::Look(std::uint64_t now_us) {
    const std::uint64_t since = now_us > asked_us_ ? now_us - asked_us_ : 0;
    ++look_;
    asked_us_ = now_us;
    unasked_ = since >= kUnaskedUs;
    now_us_ += std::min(since, kLookMostUs);
}

bool LinkHome::Here(std::string_view scene, std::uint64_t address, std::uint32_t id) {
    if (address == 0 || id == 0) {
        return false;  // (the known ones are kept: not read for a moment, he is no new Link when he is back)
    }
    auto it = std::find_if(seen_.begin(), seen_.end(), [&](const Seen& s) { return s.address == address && s.id == id; });
    if (it == seen_.end()) {
        constexpr std::size_t kMost = 8;  // (split screen has 4 at most, and a load's old ones beside the new)
        if (seen_.size() >= kMost) {
            seen_.erase(seen_.begin());
        }
        Seen s;
        s.address = address;
        s.id = id;
        seen_.push_back(std::move(s));
        it = std::prev(seen_.end());
    } else {
        const bool gone = look_ - it->look > kGoneLooks && now_us_ - it->at_us >= kGoneUs;
        const bool unasked = it->look != look_ && unasked_;
        if (gone || unasked) {
            it->scene.clear();  // he came back: the scene named next is his
            it->other.clear();
        }
    }
    it->look = look_;
    it->at_us = now_us_;
    if (scene.empty()) {
        it->other.clear();
        return false;
    }
    if (it->scene.empty()) {
        it->scene = std::string(scene);
    }
    if (it->scene == scene) {
        it->other.clear();
        return true;
    }
    if (it->other != scene) {
        it->other = std::string(scene);
        it->other_us = now_us_;
    }
    if (now_us_ - it->other_us < kStandsUs) {
        return false;
    }
    it->scene = std::move(it->other);
    it->other.clear();
    return true;
}

void Grounded::Add(const Local& local, std::uint64_t now_us) {
    if (!local.scene || !local.position || local.event || local.not_here) {
        prev_.reset();
        return;
    }
    if (*local.scene != scene_) {
        scene_ = *local.scene;
        prev_.reset();
    }
    const Vec p = *local.position;
    if (!prev_) {
        prev_ = p;
        prev_us_ = now_us;
        since_us_ = now_us;
        return;
    }
    const double dt = static_cast<double>(now_us - prev_us_) / 1e6;
    if (dt <= 0.0) {
        return;
    }
    const double climb = std::fabs(static_cast<double>(p.y - prev_->y)) / dt;
    prev_ = p;
    prev_us_ = now_us;
    if (climb > kMaxClimbMps) {
        since_us_ = now_us;  // a jump, a fall, a climb, a lift
        return;
    }
    if (now_us - since_us_ >= kSteadyUs) {
        last_ = p;
        last_scene_ = scene_;
    }
}

Answer AnswerFor(const Local& local, const Grounded& grounded) {
    Answer a;
    if (!local.scene || !local.position || local.event) {
        a.reason = JoinRefuseReason::busy;
        a.why = !local.scene ? "no scene read" : !local.position ? "no place read" : "an event runs";
        return a;
    }
    if (local.fighting) {
        a.why = "a boss fight";
        a.reason = JoinRefuseReason::cannot_warp;
        return a;
    }
    const auto at = grounded.Last();
    if (!at || grounded.Scene() != *local.scene) {
        a.reason = JoinRefuseReason::busy;  // not stood still in this scene yet (just loaded, falling)
        a.why = local.not_here ? "our Link is not this scene's (a load, or no Link)"
                               : "our Link has not stood still in this scene yet";
        return a;
    }
    a.accept = true;
    a.target.scene = *local.scene;
    a.target.position = {at->x, at->y, at->z};
    a.target.rotation = local.rotation.value_or(coop::protocol::Quat{0.0f, 0.0f, 0.0f, 1.0f});
    return a;
}

std::string RefusedLine(std::string_view name, JoinRefuseReason reason) {
    const std::string n(name);
    switch (reason) {
    case JoinRefuseReason::busy:
        return "teleport: " + n + " is busy (loading, a cutscene, a talk or in the air); try again soon";
    case JoinRefuseReason::declined:
        return "teleport: " + n + " said no";
    case JoinRefuseReason::cannot_warp:
        return "teleport: " + n + " is in a boss fight; no teleport there";
    case JoinRefuseReason::not_there:
        return "teleport: " + n + " is not in the game";
    }
    return "teleport: " + n + " refused (reason " + std::to_string(static_cast<int>(reason)) + ")";
}

std::string ArrivalEvent(std::string_view scene, std::string_view start) {
    // fix-arrival-no-event-0144: the arrival event the game's own doors ask at that start (their entrance actor's
    // NextEventName), written from the game's scene files (coop_arrival_events.inc, tools/puppet_pack/start_points.py).
    // The hand table of 33 pairs before it left the plain arrival at the rest: at a start whose doors ask their own
    // (ZoraFountain_FromInsideJabuJabuBelly, GoronCity_LostWoodSide_after) it never began and the picture stayed black
    // until the arrival watch asked again with no starter. A start no door arrives at keeps the plain one.
    struct Arrival {
        std::string_view scene, start, event;
    };
    static constexpr Arrival kArrivals[] = {
#include "coop_arrival_events.inc"
    };
    for (const auto& a : kArrivals) {
        if (a.scene == scene && a.start == start) {
            return std::string(a.event);
        }
    }
    return "Dm_SY_BancChangeArrive";
}

bool ArrivalHasStarter(std::string_view scene, std::string_view start) {
    for (const auto& p : kStartPoints) {
        if (p.scene == scene && p.name == start) {
            return p.entrance_actor;
        }
    }
    return true;
}

void ArrivalStarter::Begin(std::string_view scene, std::string_view start, std::uint64_t now_us, bool always) {
    *this = ArrivalStarter{};
    if (scene.empty() || start.empty() || (!always && ArrivalHasStarter(scene, start))) {
        return;
    }
    active_ = true;
    since_us_ = now_us;
    scene_ = scene;
    start_ = start;
}

bool ArrivalStarter::Tick(const std::optional<std::string>& reserved_banc,
                          const std::optional<std::string>& reserved_starter, bool loading, std::uint64_t now_us) {
    if (!active_) {
        return false;
    }
    if (!seen_ && reserved_banc && *reserved_banc == scene_) {
        seen_ = true;  // the game's event reserved our scene: from here the reservation is watched
        since_us_ = now_us;
    }
    if (!seen_) {
        if (now_us - since_us_ >= kUnseenUs) {
            active_ = false;  // the event was never taken: nothing of the game's was touched
        }
        return false;
    }
    if (loading) {
        loaded_ = true;
    }
    // The starter is read by the game once, after its load, and the game clears its reservation after the arrival:
    // then (or after a time no load takes) this map change is over.
    const bool cleared = loaded_ && !loading && reserved_banc && *reserved_banc != scene_;
    if (cleared || now_us - since_us_ >= kSeenUs) {
        active_ = false;
        return false;
    }
    if (reserved_starter && *reserved_starter == start_) {
        ++writes_;
        return true;
    }
    return false;
}

bool LentGearScene(std::string_view scene) {
    return CoopKillGate::IsHall(scene) && scene != "EnemyMuseum";
}

bool IsKnownScene(std::string_view scene) {
    if (scene.empty()) {
        return false;
    }
    if (scene == "BossRushIntervalRoom") {  // a Banc scene with no entrance of ours (coop_difficulty_spots.inc)
        return true;
    }
    for (const auto& p : kStartPoints) {
        if (p.scene == scene) {
            return true;
        }
    }
    return false;
}

std::optional<std::string> DefaultStart(std::string_view scene) {
    for (const auto& p : kStartPoints) {
        if (p.scene == scene) {
            return std::string(p.name);
        }
    }
    return std::nullopt;
}

std::vector<std::string> ScenesLike(std::string_view name, std::size_t most) {
    std::vector<std::string> out;
    if (name.empty()) {
        return out;
    }
    std::string_view last;
    for (const auto& p : kStartPoints) {
        if (out.size() >= most) {
            break;
        }
        if (p.scene != last && p.scene.substr(0, name.size()) == name) {  // (the list keeps a scene's rows together)
            out.emplace_back(p.scene);
        }
        last = p.scene;
    }
    return out;
}

std::optional<std::string> NearestStart(std::string_view scene, const Vec& to) {
    return NearestStart(scene, to, nullptr);
}

std::optional<Vec> StartPlace(std::string_view scene, std::string_view start) {
    for (const auto& p : kStartPoints) {
        if (p.scene == scene && p.name == start) {
            return Vec{p.x, p.y, p.z};
        }
    }
    return std::nullopt;
}

std::optional<std::string> NearestStart(std::string_view scene, const Vec& to, const CoopBoss::Room* not_inside) {
    const StartPoint* best = nullptr;
    float best_d = 0.0f;
    for (const auto& p : kStartPoints) {
        if (p.scene != scene) {
            continue;
        }
        if (not_inside != nullptr && CoopBoss::Inside(*not_inside, CoopBoss::Vec{p.x, p.y, p.z})) {
            continue;
        }
        const float dx = p.x - to.x;
        const float dy = p.y - to.y;
        const float dz = p.z - to.z;
        const float d = dx * dx + dy * dy + dz * dz;
        if (best == nullptr || d < best_d) {
            best = &p;
            best_d = d;
        }
    }
    if (best == nullptr) {
        return std::nullopt;
    }
    return std::string(best->name);
}

void ArrivalWatch::Begin(std::string_view scene, std::string_view start, std::uint64_t now_us, bool retry) {
    const int retries = retry ? retries_ : 0;
    *this = ArrivalWatch{};
    retries_ = retries;
    again_ = retry;
    if (scene.empty() || start.empty()) {
        return;
    }
    active_ = true;
    since_us_ = now_us;
    scene_ = scene;
    start_ = start;
}

ArrivalWatch::Act ArrivalWatch::Again(std::uint64_t now_us) {
    if (retries_ >= kMaxRetries) {
        active_ = false;
        pending_ = false;
        return Act::gave_up;
    }
    ++retries_;
    pending_ = true;  // still active: waits for the glue's ask (Begin with retry)
    since_us_ = now_us;
    return Act::retry;
}

ArrivalWatch::Act ArrivalWatch::Tick(const std::optional<std::string>& reserved_banc, bool loading, bool event,
                                     std::uint64_t now_us) {
    if (!active_) {
        return Act::none;
    }
    const auto over = [&](Act act) {
        active_ = false;
        pending_ = false;
        return act;
    };
    if (pending_) {
        if (event && !loading) {
            return over(Act::arrived);  // our ask never went: the first arrival, late
        }
        // Our retry was handed out and not asked yet (Begin ends this): given up after kRetryWaitUs, never silence.
        return now_us - since_us_ >= kRetryWaitUs ? over(Act::gave_up) : Act::none;
    }
    if (!seen_ && reserved_banc && *reserved_banc == scene_) {
        seen_ = true;  // the game's event reserved our scene
        since_us_ = now_us;
    }
    if (!seen_ && loading && !loaded_) {
        loaded_ = true;  // (a load seen first: the reservation was missed between two reads)
        seen_ = true;
        load_us_ = now_us;
    }
    if (!seen_ && again_) {
        // Our Go event reserves our scene while it runs: an event that came and went without that is the first arrival.
        if (event) {
            event_ = true;
        } else if (event_) {
            return over(Act::arrived);
        }
        return !event && now_us - since_us_ >= kUnseenUs ? Again(now_us) : Act::none;
    }
    if (!seen_) {
        return now_us - since_us_ >= kUnseenUs ? over(Act::untaken) : Act::none;
    }
    if (loading) {
        if (!loaded_) {
            loaded_ = true;
            load_us_ = now_us;
        }
        since_us_ = now_us;  // the wait for the arrival counts from the load's end
        return now_us - load_us_ >= kLoadCapUs ? over(Act::gave_up) : Act::none;
    }
    if (!loaded_) {
        // Reserved, the load not begun yet (the Go event still runs its fade). A reservation that never loads is
        // the game's to clear (the Trip gives up on it).
        return now_us - since_us_ >= kLoadCapUs ? over(Act::gave_up) : Act::none;
    }
    // After the load: our Go event reserved its arrival event, so an event beginning is the arrival. Only that: in
    // the black of row 289 the scene ran with our Link in it and no event (boss-respawn-289 point 5), which a Link
    // reading alone cannot tell from free play; when the game clears its reservation is not proven either.
    if (event) {
        return over(Act::arrived);
    }
    if (now_us - since_us_ < kStuckUs) {
        return Act::none;
    }
    return Again(now_us);
}

namespace {

// Our spot in the room, or the room's own when the no-escape box that holds us ends before ours; nothing: neither.
std::optional<Vec> FightSpot(const Local& local, const CoopBoss::Room& room, std::uint8_t self) {
    for (const CoopBoss::Vec& to : {CoopBoss::ArrivalFor(room, self), room.arrive}) {
        if (local.fight_box == nullptr || local.fight_box->Inside(to.x, to.y, to.z)) return Vec{to.x, to.y, to.z};
    }
    return std::nullopt;
}

} // namespace

std::optional<EntranceRespawn> PlanEntranceRespawn(const Local& local, const CoopBoss::Room* fight_room,
                                                   std::uint8_t self,
                                                   std::optional<bool> boss_made) {
    if (!local.scene || !local.position) {
        return std::nullopt;
    }
    const CoopBoss::Room* const room = fight_room != nullptr && fight_room->scene == *local.scene ? fight_room
                                       : local.fighting ? CoopBoss::RoomOfScene(*local.scene)
                                                        : nullptr;
    // In the fight: ours runs, or we lie in the room of one. Down outside the door is not in it: the entrance.
    // Our game has not made the boss (`fighting` can be a guess by time): the arrival spot stands at the asker of its
    // appear event and would start it (NEXT2-301), so where we lay in an armed no-escape
    // box, else the entrance; Link walks in through the door, as MayMoveIn has it.
    if (room != nullptr && CoopBoss::MayMoveIn(*room, boss_made) &&
        (local.fighting ||
         CoopBoss::StillInside(*room, CoopBoss::Vec{local.position->x, local.position->y, local.position->z}))) {
        if (const auto to = FightSpot(local, *room, self)) {
            return EntranceRespawn{EntranceRespawn::Kind::fight_arrival, *local.scene, {}, *to};
        }
    }
    if (local.fight_box != nullptr) {
        return EntranceRespawn{EntranceRespawn::Kind::in_place, *local.scene, {}, *local.position};
    }
    const auto start = NearestStart(*local.scene, *local.position, room);
    if (!start) {
        return std::nullopt;
    }
    EntranceRespawn r;
    r.scene = *local.scene;
    r.start = *start;
    for (const auto& p : kStartPoints) {
        if (p.scene == r.scene && p.name == r.start) {
            r.place = Vec{p.x, p.y, p.z};
            break;
        }
    }
    return r;
}

bool Trip::ArrivalDue(const Local& local) const {
    return map_event_ && requested_ && local.scene && *local.scene == scene_ && local.reserved_banc &&
           *local.reserved_banc == scene_ && (!arrival_ || local.event);
}

bool Trip::LoadDue(const Local& local) const {
    return map_event_ && requested_ && !local.loading_banc && LoadReserved(local) && *local.reserved_banc == scene_;
}

Trip::Actions Trip::Start(std::uint8_t number, std::string name, const Local& local, std::uint64_t now_us,
                          bool same_scene_only) {
    Actions a;
    same_only_ = same_scene_only;
    if (ArrivalDue(local) || LoadDue(local)) {
        phase_ = Phase::idle;  // (the reservation stays the game's: Tick)
        a.lines.push_back("teleport: wait until your game is loaded");
        return a;
    }
    if (requested_) {
        a.cancel_scene = true;  // the old one's scene change is no longer wanted
        a.restore_start = !loaded_;
        requested_ = false;
    }
    phase_ = Phase::idle;
    if (!local.scene || !local.position) {
        a.lines.push_back("teleport: wait until your game is loaded");
        return a;
    }
    if (local.event) {
        a.lines.push_back("teleport: not during a cutscene or a talk");
        return a;
    }
    if (local.fighting) {
        a.lines.push_back("teleport: not during your boss fight");
        return a;
    }
    phase_ = Phase::asking;
    player_ = number;
    name_ = std::move(name);
    since_us_ = now_us;
    a.ask = number;
    a.lines.push_back("teleport: asking " + name_ + " where they are");
    return a;
}

Trip::Actions Trip::Accepted(std::uint8_t number, const coop::protocol::JoinTarget& target, const Local& local,
                             std::uint64_t now_us, std::optional<coop::protocol::Age> their_age) {
    Actions a;
    if (number != player_ || (phase_ != Phase::asking && phase_ != Phase::asking_again)) {
        return a;
    }
    const Vec to{target.position[0], target.position[1], target.position[2]};
    const bool same = local.scene && *local.scene == target.scene;
    if (phase_ == Phase::asking_again) {
        phase_ = Phase::idle;
        if (same) {
            a.move = to;
            a.lines.push_back("teleport: next to " + name_);
        } else {
            a.move = at_;  // they left that scene meanwhile: where they were
            a.lines.push_back("teleport: " + name_ + " has gone on to " + target.scene +
                              "; you are where they were. Type /teleport again to follow");
        }
        return a;
    }
    phase_ = Phase::idle;
    if (!local.scene || !local.position || local.event || local.fighting) {
        a.lines.push_back("teleport: stopped: your game got busy (a load, a cutscene or a fight)");
        return a;
    }
    // rca-trial-bystander-0144 fix 5.1: a Link in the other world ("~" + scene: a Trial of Courage run seen from the
    // story, or the story seen from a run) is in no place this game can load.
    if (coop::protocol::other_world(target.scene)) {
        a.lines.push_back("teleport: " + name_ + " is in another world (a Trial of Courage run, or ours is): not moved there");
        return a;
    }
    if (same_only_ && !same) {
        // design-unstuck-row-0143 phase 2: the fall loop's Beside never loads; the asker falls back to its own target
        a.lines.push_back("teleport: " + name_ + " is in " + target.scene + " now: not moved there");
        return a;
    }
    // design-darklink-black-after-win-0144: never between a rematch stage and another scene (the gear swap is the
    // statue's; same stage to same stage stays a place move, no load). Covers /teleport and the respawn beside a partner.
    if (!same && LentGearScene(*local.scene)) {
        a.lines.push_back("teleport: not out of a boss rematch: win or leave it first");
        return a;
    }
    if (!same && LentGearScene(target.scene)) {
        a.lines.push_back("teleport: " + name_ + " is in a boss rematch: start it yourself from the Dream World");
        return a;
    }
    const auto theirs = AgeOfScene(target.scene);
    if (theirs && local.age && *theirs != *local.age) {
        a.lines.push_back("teleport: " + name_ + " is in " + target.scene + ", a place for " + AgeName(*theirs) +
                          " Link; yours is " + AgeName(*local.age));
        return a;
    }
    if (!theirs && their_age && local.age && *their_age != *local.age) {
        // A place of both ages (a dungeon): its rooms are for one age's story
        // (the Spirit Temple's crawl space, an adult temple for a child).
        a.lines.push_back("teleport: " + name_ + " is " + AgeName(*their_age) + " Link and you are " +
                          AgeName(*local.age) + ": no teleport to another age's Link");
        return a;
    }
    if (same) {
        a.move = to;
        a.lines.push_back("teleport: next to " + name_);
        return a;
    }
    const auto start = NearestStart(target.scene, to);
    if (!start) {
        a.lines.push_back("teleport: " + name_ + " is in " + target.scene +
                          ", a place /teleport cannot load (no start point known there)");
        return a;
    }
    phase_ = Phase::travelling;
    scene_ = target.scene;
    start_ = *start;
    at_ = to;
    since_us_ = now_us;
    asked_us_ = now_us;
    event_us_ = now_us;
    // teleport-load-0130: never under a game menu (Local::menu): its load would wait for the menu, and the trip be given
    // up meanwhile. Tick asks it at the first frame with no menu.
    // warp-held-softlock: nor in another player's hands (Local::in_hands): Tick asks it once our Link is let go.
    const bool event_now = map_event_ && !local.menu && !local.in_hands;
    event_asks_ = event_now ? 1 : 0;
    if (map_event_ && !event_now) {
        event_us_ = now_us >= kEventAgainUs ? now_us - kEventAgainUs : 0;
    }
    settle_us_ = 0;
    menu_up_ = false;
    taken_ = false;
    seen_request_ = false;
    loaded_ = false;
    arrival_ = false;
    requested_ = true;
    a.scene = scene_;
    a.start = start_;
    a.start_event = event_now;  // no event runs here (Accepted refuses during one)
    a.lines.push_back("teleport: going to " + name_ + " in " + scene_);
    if (!map_event_) {
        a.lines.push_back("teleport: talk to someone or read a sign within a minute to go there");
    }
    if (CoopDungeon::IsDungeonScene(scene_)) {
        a.lines.push_back("teleport: " + name_ + " is in a dungeon: you may need its items to get on from there");
    }
    return a;
}

Trip::Actions Trip::Refused(std::uint8_t number, JoinRefuseReason reason) {
    Actions a;
    if (number != player_ || (phase_ != Phase::asking && phase_ != Phase::asking_again)) {
        return a;
    }
    if (phase_ == Phase::asking_again && reason == JoinRefuseReason::busy) {
        a.move = at_;
        a.lines.push_back("teleport: " + name_ + " is busy now; you are where they were");
    } else {
        a.lines.push_back(RefusedLine(name_, reason));
    }
    phase_ = Phase::idle;
    return a;
}

Trip::Actions Trip::TimedOut(std::uint8_t number) {
    Actions a;
    if (number != player_ || (phase_ != Phase::asking && phase_ != Phase::asking_again)) {
        return a;
    }
    if (phase_ == Phase::asking_again) {
        a.move = at_;
        a.lines.push_back("teleport: no answer from " + name_ + "; you are where they were");
    } else {
        a.lines.push_back("teleport: no answer from " + name_ + " (an older build, or their game is busy)");
    }
    phase_ = Phase::idle;
    return a;
}

Trip::Actions Trip::Left(std::uint8_t number) {
    Actions a;
    if (phase_ == Phase::idle || (number != 0 && number != player_)) {
        return a;
    }
    if (!map_event_) {
        a.cancel_scene = requested_;
        a.restore_start = a.cancel_scene && !loaded_;
        requested_ = false;
    }  // else: the load, or its arrival, may still be to come. Tick empties what the game leaves, and when.
    a.lines.push_back(number == 0 ? "teleport: stopped: the connection was lost"
                                  : "teleport: stopped: " + name_ + " left");
    phase_ = Phase::idle;
    return a;
}

Trip::Actions Trip::Tick(const Local& local, std::uint64_t now_us) {
    Actions a;
    // A trip that ended (settle given up, left) in the middle of a load with
    // our request still there: emptied on the first tick outside a load, or a
    // request the game keeps taking would load the scene again and again.
    if (local.loading_banc || !local.scene) {
        arrival_ = false;
    } else if (*local.scene == scene_ && local.event) {
        arrival_ = true;
    }
    if (phase_ == Phase::idle && requested_ && !local.loading_banc && local.scene) {
        // fix-arrival-giveup-residual-0152 (row 2104): the connection lost, or the partner gone, between the load and
        // its arrival event emptied the reservation here: no arrival, black for good. The game empties it itself after
        // the arrival; only one still there once that is over and Link has settled is emptied.
        if (ArrivalDue(local)) {
            settle_us_ = 0;
            return a;
        }
        // The same between the map change event's reservation and its load (a frame or two after that event: row 329).
        if (map_event_ && local.reserved_banc && *local.reserved_banc == scene_) {
            if (settle_us_ == 0 || local.event || local.load_pending || local.menu) {
                settle_us_ = now_us;
            }
            if (now_us - settle_us_ < kSettleUs) {
                return a;
            }
        }
        a.cancel_scene = true;
        requested_ = false;
        return a;
    }
    if (phase_ == Phase::travelling) {
        const bool reserved_ours = local.reserved_banc && *local.reserved_banc == scene_;
        // teleport-load-0130: the clock waits while a game menu is in front (nothing of ours can start, nor the game's
        // load: Local::menu), and never gives up a load the game's own event has asked of our scene (Local::load_pending):
        // that load is coming, and the game's event waits for it; emptied, the picture stays black for ever.
        // gamebreak-sweep-0130: the menu holds the clock for kMenuWaitUs at most in one stretch (Trip::kMenuWaitUs).
        if (local.menu && !menu_up_) {
            menu_up_ = true;
            menu_over_ = false;
            menu_us_ = now_us;
        } else if (!local.menu) {
            menu_up_ = false;
        }
        const bool menu_holds = menu_up_ && now_us - menu_us_ < kMenuWaitUs;
        if (menu_up_ && !menu_holds && !menu_over_) {
            menu_over_ = true;
            a.menu_wait_over = true;   // (once a stretch)
        }
        if (menu_holds || (local.load_pending && reserved_ours)) {
            since_us_ = now_us;
        }
        if (local.scene && *local.scene == scene_) {
            phase_ = Phase::settling;
            settle_us_ = 0;
            // Arrived (by the request, or on foot). The request is NOT emptied
            // now (#197): the game's arrival step reads it after the load, plays
            // the arrival event and then empties it itself (autotest warp:
            // banc and start emptied by the game when that event ended). Emptied
            // on this first frame, the picture stayed black and Link held. If
            // the game leaves it, it is emptied once Link has settled, so a
            // later talk or sign here does not load the scene again.
        } else if (now_us - since_us_ > kGiveUpUs && !local.loading_banc && local.scene) {
            // Never in the middle of a load: that load reads the request.
            phase_ = Phase::idle;
            a.cancel_scene = true;
            a.restore_start = !loaded_;
            requested_ = false;
            a.lines.push_back("teleport: the game did not change scene in time; stopped");
            return a;
        } else {
            // Taken: the load started (or the scene is gone), or the game
            // emptied the request. "Emptied" counts only once the game has
            // shown our request: in the frame that asks, the flag still holds
            // what was there before (often "", left by the last load).
            if (local.reserved_banc && *local.reserved_banc == scene_) {
                seen_request_ = true;
            }
            const bool took = local.loading_banc || !local.scene ||
                              (seen_request_ && local.reserved_banc && local.reserved_banc->empty());
            if (!taken_ && took) {
                taken_ = true;
                loaded_ = true;
                taken_us_ = now_us;
                a.release = true;
                return a;
            }
            if (taken_) {
                if (local.loading_banc || !local.scene || now_us - taken_us_ < kRearmUs) {
                    return a;
                }
                taken_ = false;  // it ended somewhere else: ask again
                seen_request_ = false;
            }
            if (now_us - asked_us_ >= kAskAgainUs) {
                asked_us_ = now_us;
                a.scene = scene_;
                a.start = start_;
            }
            // map_event: the map change event again if none runs and the last
            // one was not taken (refused: Link in the air, swimming, held).
            // Row 329: counted from the last frame an event ran, not from the
            // ask. The game loads the scene its event reserved a frame or two
            // AFTER that event ends; a first event that started late and ended
            // past kEventAgainUs after the ask had a second one asked in that
            // gap, the load began inside it and the arrival never came (black
            // picture, no Link). And never while the game's own reservation
            // already names our scene: that load is coming.
            if (local.event) {
                event_us_ = now_us;
            }
            if (map_event_ && !local.menu && !local.in_hands && !local.event && !local.loading_banc && !reserved_ours &&
                !LoadReserved(local) &&
                now_us - event_us_ >= kEventAgainUs) {
                if (event_asks_ >= kMaxEventAsks) {
                    phase_ = Phase::idle;
                    a.cancel_scene = requested_;
                    a.restore_start = a.cancel_scene && !loaded_;
                    requested_ = false;
                    a.lines.push_back("teleport: the game did not start the map change; stand on firm ground "
                                      "(not in the air or the water) and type /teleport again");
                    return a;
                }
                event_us_ = now_us;
                ++event_asks_;
                a.start_event = true;
                if (!a.scene) {
                    a.scene = scene_;  // the event's arguments
                    a.start = start_;
                }
            }
            return a;
        }
    }
    if (phase_ == Phase::settling) {
        // The game emptied our request itself (after its arrival event).
        if (requested_ && local.reserved_banc && local.reserved_banc->empty()) {
            requested_ = false;
            a.game_cleared = true;  // nothing to write: logged so a run shows the request is gone
        }
        if (!local.scene || !local.position || local.event || local.loading_banc || ArrivalDue(local)) {
            settle_us_ = 0;  // still loading, or the arrival's own event (running, or still to come)
        } else if (*local.scene != scene_) {
            phase_ = Phase::idle;
            a.lines.push_back("teleport: stopped: you left " + scene_);
        } else if (settle_us_ == 0) {
            settle_us_ = now_us;
        } else if (now_us - settle_us_ >= kSettleUs) {
            phase_ = Phase::asking_again;
            a.ask = player_;
        }
        if (phase_ == Phase::settling && now_us - since_us_ > 2 * kGiveUpUs) {
            phase_ = Phase::idle;
            a.lines.push_back("teleport: stopped: the new scene did not settle");
        }
        // Settled, left, or given up with our request still there: emptied
        // now (the start name is that scene's own after the load: kept).
        if (phase_ != Phase::settling && requested_ && !local.loading_banc && !ArrivalDue(local)) {
            a.cancel_scene = true;
            requested_ = false;
        }
    }
    return a;
}

bool LoadReserved(const Local& local) {
    return !local.loading_banc && local.reserved_banc && !local.reserved_banc->empty() &&
           (!local.scene || *local.reserved_banc != *local.scene);
}

bool LetGoWanted(const Local& local, bool map_held, bool travelling) {
    return local.in_hands && (map_held || travelling) && !local.event && !local.menu && !local.loading_banc &&
           !local.world_held;
}

// carried-warp-269 (coop_teleport.h).
bool HeldRefuses(HeldNow held, std::string_view name) {
    return held == HeldNow::hands || (held == HeldNow::landing && name == kMapChangeEvent);
}

bool AskerRepeats(std::string_view name) {
    return name == "DmF_SY_FallDown" || name == "OutOfNoEscapeArea";
}

const HeldAsk::Arg* HeldAsk::Find(std::string_view arg) const {
    const auto it = std::find_if(args.begin(), args.end(), [&](const Arg& a) { return a.name == arg; });
    return it == args.end() ? nullptr : &*it;
}

bool HeldAsks::Keep(HeldAsk ask, std::string scene, std::uint64_t now_us) {
    if (kept_.size() >= kMost ||
        std::any_of(kept_.begin(), kept_.end(), [&](const Kept& k) { return k.ask.name == ask.name; })) {
        return false;
    }
    kept_.push_back({std::move(ask), std::move(scene), now_us, 0});
    return true;
}

bool HeldAsks::Taken(std::string_view name) {
    return std::erase_if(kept_, [&](const Kept& k) { return k.ask.name == name; }) != 0;
}

HeldAsks::Act HeldAsks::Tick(const Local& local, bool map_change, std::uint64_t now_us) {
    Act act;
    if (!local.in_hands) let_go_ = false;
    std::erase_if(kept_, [&](Kept& k) {
        if (now_us > k.last_us) {
            if (!local.world_held && !local.menu) k.waited_us += now_us - k.last_us;
            k.last_us = now_us;
        }
        const char* why = local.loading_banc || (local.scene && *local.scene != k.scene) ? "the map changed"
                          : k.waited_us >= kMostUs                                      ? "no free frame in 20 s"
                                                                                        : nullptr;
        if (why != nullptr) act.dropped.emplace_back(k.ask.name, why);
        return why != nullptr;
    });
    if (kept_.empty() || map_change || !local.scene || !local.link || local.in_hands || local.event || local.menu ||
        local.world_held || LoadReserved(local)) {
        return act;
    }
    act.ask = std::move(kept_.front().ask);
    kept_.erase(kept_.begin());
    return act;
}

bool LoadUnderway::Tick(bool ours, const Local& local, std::uint64_t now_us) {
    const bool arriving = local.event && local.reserved_banc && local.scene && *local.reserved_banc == *local.scene;
    const bool game = local.loading_banc || local.load_pending || LoadReserved(local) || arriving;
    if (game && !game_) game_us_ = now_us;
    game_ = game;
    return ours || (game && now_us - game_us_ < kGameMostUs);
}

// rca-trial-start-warp-0144 (coop_teleport.h).
void MapAsk::Want(std::string scene, std::string start, bool retry, std::uint64_t now_us) {
    phase_ = Phase::held;
    scene_ = std::move(scene);
    start_ = std::move(start);
    why_.clear();
    retry_ = retry;
    asks_ = 0;
    busy_left_ = kBusyFrames;
    since_us_ = now_us;
    last_us_ = now_us;
    menu_us_ = 0;
    form_ = AskForm::map_change;
    pending_.clear();
    pending_asked_ = false;
    event_since_ = false;
    relayed_from_.reset();
}

void MapAsk::WantRelayed(std::string scene, std::string start, std::string from, std::uint64_t now_us) {
    Want(std::move(scene), std::move(start), false, now_us);
    relayed_from_ = std::move(from);
}

void MapAsk::Refused(AskForm next, std::string pending) {
    form_ = event_since_ || (next == AskForm::pending_event && pending.empty()) ? AskForm::map_change : next;
    pending_ = form_ == AskForm::pending_event ? std::move(pending) : std::string{};
}

AskForm NextAskForm(const Refusal& refusal, const std::vector<std::string>& our_arrivals) {
    if (!refusal.read || refusal.AllRefused()) return AskForm::map_change;
    if (!refusal.pending.empty()) {
        const bool ours = std::find(our_arrivals.begin(), our_arrivals.end(), refusal.pending) != our_arrivals.end();
        return ours && !refusal.running ? AskForm::pending_event : AskForm::map_change;
    }
    return refusal.starter_gate ? AskForm::no_link : AskForm::map_change;
}

std::string RefusalText(const Refusal& refusal) {
    if (!refusal.read) return {};
    char flags[16];
    std::snprintf(flags, sizeof flags, "%#x", refusal.flags);
    std::string text;
    const auto add = [&](const std::string& part) { text += (text.empty() ? "" : ", ") + part; };
    if (refusal.AllRefused()) add("its event manager takes no event now");
    if ((refusal.flags & (1u << 3)) != 0) add("its main events are switched off");
    if (refusal.running) add("an event runs");
    if (!refusal.pending.empty()) add("its event manager waits for the event " + refusal.pending + ", which has not begun");
    if (refusal.starter_gate) add("our Link's actor starts no event now");
    if (text.empty()) text = "no gate of its event manager seen";
    return text + " (manager flags " + flags + ")";
}

const char* AskFormText(AskForm form) {
    switch (form) {
    case AskForm::map_change: return "the same ask";
    case AskForm::no_link: return "the map change with no starter";
    case AskForm::pending_event: return "the event the game waits for";
    }
    return "?";
}

void MapAsk::Drop() {
    if (active()) phase_ = Phase::none;
}

void MapAsk::Fail(std::string why) {
    phase_ = Phase::failed;
    why_ = std::move(why);
}

void MapAsk::Asked(std::uint64_t now_us) {
    if (phase_ != Phase::held) return;
    phase_ = Phase::asked;
    if (form_ == AskForm::pending_event && !pending_asked_) {
        pending_asked_ = true;  // (the arrival the game waits for, not the map change: one a Want, not counted)
    } else {
        ++asks_;
    }
    form_ = AskForm::map_change;  // (the next form is the next refusal's)
    pending_.clear();
    event_since_ = false;
    last_us_ = now_us;
}

MapAsk::Act MapAsk::Tick(const Local& local, bool game, std::uint64_t now_us) {
    if (relayed_from_ && phase_ == Phase::held && asks_ == 0 &&
        (local.loading_banc || local.load_pending || LoadReserved(local) ||
         (local.scene && *local.scene != *relayed_from_))) {
        Fail("the game changes the map itself");
        return Act::overtaken;
    }
    if (active() && asks_ > 0 && (!game || !local.link || local.loading_banc)) {
        // Link stood when we asked: gone or loading since, the game left that scene (our load, its reservation missed
        // between two reads, or the player's own way out). Never asked again into what comes after it.
        phase_ = Phase::taken;
        return Act::none;
    }
    if (local.world_held && active()) {
        since_us_ = now_us;   // (the party's pause: nothing asked into it, and a game that stands still takes nothing)
        last_us_ = now_us;
        return Act::none;
    }
    if (!local.menu) {
        menu_us_ = 0;
    } else if (active() && game && local.link && !local.loading_banc) {
        // A357: the event is refused, or waits, until the menu shuts: a player who reads a page does not lose the ask.
        if (menu_us_ == 0) menu_us_ = now_us;
        if (now_us - menu_us_ < Trip::kMenuWaitUs) {
            since_us_ = now_us;
            last_us_ = now_us;
            return Act::none;
        }
    }
    if (phase_ == Phase::held) {
        // No game, no Link or a load: held, nothing used up but the time (a run file's load, a scene's arrival).
        // warp-held-softlock: the same in another player's hands, thrown, or holding one (LetGoWanted ends the lift).
        if (!game || !local.link || local.loading_banc || local.in_hands) {
            if (now_us - since_us_ >= kHoldUs) {
                Fail(std::string("no free frame in ") + std::to_string(kHoldUs / 1'000'000) + " s (" +
                     (!game                ? "no game"
                      : !local.link        ? "our Link's actor is missing"
                      : local.loading_banc ? "a load runs"
                                           : "our Link is in another player's hands or holds one") + ")");
                return Act::failed;
            }
            return Act::none;
        }
        if (local.event || local.menu || LoadReserved(local)) {
            if (--busy_left_ <= 0) {
                Fail(std::string("no free frame for 5 s (") +
                     (local.event ? "an event runs" : local.menu ? "a game menu is in front" : "a scene load is reserved") +
                     ")");
                return Act::failed;
            }
            return Act::none;
        }
        return Act::ask;
    }
    if (phase_ != Phase::asked) return Act::none;
    if (local.loading_banc || (local.reserved_banc && *local.reserved_banc == scene_)) {
        phase_ = Phase::taken;
        return Act::none;
    }
    if (local.event) {
        last_us_ = now_us;   // (our event runs, or the game's: its end starts the wait)
        event_since_ = true;
        return Act::none;
    }
    if (now_us - last_us_ < kAgainUs) return Act::none;
    if (asks_ >= kMaxAsks) {
        Fail("not taken after " + std::to_string(asks_) + " asks");
        return Act::failed;
    }
    phase_ = Phase::held;
    busy_left_ = kBusyFrames;
    since_us_ = now_us;
    return Act::again;
}

MoveCheck CheckMove(const CoopRooms::Table& rooms, std::string_view scene, const Vec& from, const Vec& to) {
    if (!CoopDungeon::IsDungeonScene(scene)) {
        return MoveCheck::ok;
    }
    const auto a = rooms.Nearest(scene, CoopRooms::Vec3{from.x, from.y, from.z});
    const auto b = rooms.Nearest(scene, CoopRooms::Vec3{to.x, to.y, to.z});
    if (a && b) {
        return a->room == b->room ? MoveCheck::ok : MoveCheck::other_room;
    }
    const float dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz) <= kNearMove ? MoveCheck::ok : MoveCheck::too_far;
}

namespace {

// review fix 2 (design-unstuck-row-0143 8d): scenes whose other start points are inner exits (Spirit Temple's hands,
// Ice Cavern's back door): a nearest pick there could move a player forward, so Unstuck uses only the front door.
struct FrontDoor {
    std::string_view scene;
    std::string_view start;
};
constexpr FrontDoor kFrontDoorOnly[] = {
    {"SpiritTemple", "SpiritTemple_Entrance"},
    {"IceCavern", "IceCavern_FromZoraFountain"},
};

std::optional<std::string_view> FrontDoorOf(std::string_view scene) {
    for (const auto& f : kFrontDoorOnly) {
        if (f.scene == scene) {
            return f.start;
        }
    }
    return std::nullopt;
}

bool DownVerb(std::optional<std::int32_t> verb) {
    // Crawl (downed) 234, PreDie 141, LDamageStandUp 85 (getting up from lying): coop_boss.cpp MovableVerb's list
    return verb && (*verb == 234 || *verb == 141 || *verb == 85);
}

} // namespace

bool UnstuckVerbFree(const UnstuckIn& in) {
    if (CoopBoss::MovableVerb(in.main_verb)) {
        return true;
    }
    if (!in.swim_fall) {
        return false;
    }
    const std::int32_t verb = *in.main_verb;  // (MovableVerb is true for an unread verb)
    if (verb == 84 || verb == 18) {
        return true;  // Swim, WaterDive
    }
    return verb == 33 && in.verb_since_us != 0 && in.now_us >= in.verb_since_us &&
           in.now_us - in.verb_since_us >= kUnstuckLongFallUs;  // a Fall held 3 s
}

std::variant<UnstuckPlan, UnstuckNo> PlanUnstuck(const UnstuckIn& in) {
    const Local& l = in.local;
    if (!l.scene || !l.position || l.loading_banc || LoadReserved(l)) {
        return UnstuckNo::loading;
    }
    if (l.event) {
        return UnstuckNo::event;
    }
    if (in.hv_round || in.hv_spirit) {
        return UnstuckNo::round;
    }
    // review fix 4: LastHurt is the server's time; compared with the server's clock (not known: not refused)
    if (in.pvp_on && in.pvp_hurt_server_us != 0 && in.server_now_us != 0 && in.server_now_us >= in.pvp_hurt_server_us &&
        in.server_now_us - in.pvp_hurt_server_us < kUnstuckPvpUs) {
        return UnstuckNo::pvp_hit;
    }
    if (DownVerb(in.main_verb) || in.down_view) {
        return UnstuckNo::down;
    }
    if (in.carried) {
        return UnstuckNo::carried;
    }
    if (in.carrying) {
        return UnstuckNo::carrying;
    }
    if (in.last_move_us != 0 && in.now_us >= in.last_move_us && in.now_us - in.last_move_us < kUnstuckCooldownUs) {
        return UnstuckNo::cooldown;
    }
    if (!UnstuckVerbFree(in)) {
        return UnstuckNo::not_ground;
    }
    UnstuckPlan plan;
    plan.scene = *l.scene;
    const CoopBoss::Room* room =
        in.fight_room != nullptr && in.fight_room->scene == *l.scene ? in.fight_room : nullptr;
    if (room != nullptr && CoopBoss::MayMoveIn(*room, in.boss_made)) {
        // 8a: the fight's arrival spot for our number (the boss pull's own spot)
        const CoopBoss::Vec to = CoopBoss::ArrivalFor(*room, in.self);
        plan.kind = UnstuckPlan::Kind::fight_arrival;
        plan.place = Vec{to.x, to.y, to.z};
        return plan;
    }
    if (room == nullptr && l.fighting) {
        return UnstuckNo::boss_fight;  // 8c
    }
    // 8b (a fight here, its boss not made by our game: never past the door) and 8d: an entrance start point
    std::optional<std::string> start;
    if (const auto front = FrontDoorOf(*l.scene)) {
        const auto place = StartPlace(*l.scene, *front);
        if (place && (room == nullptr || !CoopBoss::Inside(*room, CoopBoss::Vec{place->x, place->y, place->z}))) {
            start = std::string(*front);
        }
    } else {
        start = NearestStart(*l.scene, *l.position, room);
    }
    const auto place = start ? StartPlace(*l.scene, *start) : std::nullopt;
    if (!place) {
        return UnstuckNo::no_entrance;
    }
    plan.kind = UnstuckPlan::Kind::entrance;
    plan.start = *start;
    plan.place = *place;
    plan.walk_in = room != nullptr;
    return plan;
}

std::string UnstuckLine(UnstuckNo no, const UnstuckIn& in) {
    switch (no) {
    case UnstuckNo::loading: return "unstuck: wait until your game is loaded";
    case UnstuckNo::event: return "unstuck: not during a cutscene or a talk";
    case UnstuckNo::round: return "unstuck: not during a round";
    case UnstuckNo::pvp_hit: return "unstuck: not while you are being fought";
    case UnstuckNo::down: return "unstuck: not while you are down";
    case UnstuckNo::carried: return "unstuck: not while carried";
    case UnstuckNo::carrying: return "unstuck: put the player down first";
    case UnstuckNo::cooldown: {
        const std::uint64_t gone = in.now_us >= in.last_move_us ? in.now_us - in.last_move_us : 0;
        const std::uint64_t left = gone < kUnstuckCooldownUs ? kUnstuckCooldownUs - gone : 0;
        return "unstuck: wait " + std::to_string((left + 999'999) / 1'000'000) + " s";
    }
    case UnstuckNo::not_ground: return "unstuck: stand on the ground first";
    case UnstuckNo::boss_fight: return "unstuck: not during your boss fight";
    case UnstuckNo::no_entrance: return "unstuck: no entrance known for this place";
    }
    return "unstuck: not now";
}

std::string UnstuckDoneLine(const UnstuckPlan& plan) {
    if (plan.kind == UnstuckPlan::Kind::fight_arrival) {
        return "unstuck: at your spot in the boss room";
    }
    if (plan.walk_in) {
        return "unstuck: at the entrance of this place: walk in through the boss door";
    }
    return "unstuck: at the entrance of this place";
}

void UnstuckWant::Press(std::uint64_t now_us, const std::optional<std::string>& scene) {
    pending_ = true;
    form_ended_ = false;
    pressed_us_ = now_us;
    scene_ = scene;
}

UnstuckWant::Step UnstuckWant::Tick(bool menu, bool formed, bool loading, const std::optional<std::string>& scene,
                                    std::uint64_t now_us) {
    if (!pending_) {
        return Step::none;
    }
    if (loading || (scene && scene_ && *scene != *scene_)) {
        pending_ = false;
        return Step::dropped_scene;
    }
    if (now_us - pressed_us_ >= kWaitUs) {
        pending_ = false;
        return menu ? Step::dropped_menu : formed ? Step::dropped_form : Step::dropped_menu;
    }
    if (menu) {
        return Step::wait;
    }
    if (formed) {
        // Only Link's actor has a proven place move: our enemy form is left first (the native leave), once
        return std::exchange(form_ended_, true) ? Step::wait : Step::end_form;
    }
    pending_ = false;
    return Step::go;
}

std::optional<int> FallLoop::Add(std::optional<std::int32_t> main_verb, const std::optional<std::string>& scene,
                                 std::uint64_t now_us, bool event) {
    const std::uint64_t since_last = last_us_ != 0 && now_us > last_us_ ? now_us - last_us_ : 0;
    last_us_ = now_us;
    if (scene && *scene != scene_) {
        scene_ = *scene;
        times_.clear();
        in_fall_ = false;
        due_us_ = 0;
    }
    if (due_us_ != 0 && event) {
        // a cutscene longer than the window must not use the loop up; a gap with no frames (out of the session, where
        // nothing calls this) is no event time
        due_us_ += std::min(since_last, kMaxStepUs);
    }
    if (due_us_ != 0 && now_us - due_us_ >= kWindowUs) {
        due_us_ = 0;  // held off for a whole window: given up (the edges in the window still count)
    }
    const bool falling = main_verb && *main_verb == kPreAbyss;
    const bool edge = falling && !in_fall_;
    // (a verb not read keeps the last state: no second edge from a frame the director did not read)
    if (main_verb) {
        in_fall_ = falling;
    }
    while (!times_.empty() && now_us - times_.front() >= kWindowUs) {
        times_.erase(times_.begin());
    }
    if (!edge) {
        return std::nullopt;
    }
    times_.push_back(now_us);
    if (static_cast<int>(times_.size()) >= kFalls && due_us_ == 0) {
        due_us_ = now_us;
    }
    return static_cast<int>(times_.size());
}

std::optional<FallOther> NearestPartner(const Local& local, std::span<const FallOther> others, std::uint8_t self) {
    if (!local.scene || !local.position) {
        return std::nullopt;
    }
    std::optional<FallOther> best;
    float best_d = 0.0f;
    for (const auto& o : others) {
        if (o.number == 0 || o.number == self || !o.scene || !o.place ||
            !coop::protocol::same_place(*o.scene, *local.scene)) {
            continue;
        }
        const float dx = o.place->x - local.position->x;
        const float dy = o.place->y - local.position->y;
        const float dz = o.place->z - local.position->z;
        const float d = dx * dx + dy * dy + dz * dz;
        if (!best || d < best_d) {
            best = o;
            best_d = d;
        }
    }
    return best;
}

bool FallHeld(const UnstuckIn& in) {
    if (!CoopBoss::MovableVerb(in.main_verb)) {
        return true;  // the fall loop waits for a ground verb (the game's own respawn ended); phase 3 is the row's only
    }
    UnstuckIn free = in;
    free.last_move_us = 0;  // the fall loop ignores the cooldown
    const auto plan = PlanUnstuck(free);
    const auto* no = std::get_if<UnstuckNo>(&plan);
    if (no == nullptr) {
        return false;
    }
    switch (*no) {
    case UnstuckNo::loading:
    case UnstuckNo::event:
    case UnstuckNo::round:
    case UnstuckNo::pvp_hit:
    case UnstuckNo::down:
    case UnstuckNo::carried:
    case UnstuckNo::carrying:
    case UnstuckNo::not_ground:
        return true;
    case UnstuckNo::cooldown:
    case UnstuckNo::boss_fight:
    case UnstuckNo::no_entrance:
        return false;  // a target refusal: the partner may still be asked, the target says it
    }
    return true;
}

std::string FallDoneLine(const UnstuckPlan& plan) {
    if (plan.kind == UnstuckPlan::Kind::fight_arrival) {
        return "unstuck: you kept falling: at your spot in the boss room";
    }
    return "unstuck: you kept falling: at the entrance";
}

FallRescue::Step FallRescue::Tick(bool due, bool held, const std::optional<FallOther>& partner,
                                  std::optional<bool> moved, std::uint64_t now_us) {
    Step s;
    if (asking_) {
        if (moved && *moved) {
            Drop();
            s.kind = Kind::beside;  // (also an answer later than kAnswerUs, while the target was held off)
            s.partner = asked_;
            return s;
        }
        if (moved) {
            failed_ = Why::refused;
        } else if (!failed_ && now_us - asked_us_ >= kAnswerUs) {
            failed_ = Why::no_answer;  // (or another asker took the result slot)
        }
        // fix-unstuck-fall-event-0152: held here too. An event that began after the ask makes the trip refuse the
        // answer (Trip::Accepted), and the target would refuse for the same event and use the fall loop up.
        if (failed_ && !held) {
            s.kind = Kind::to_target;
            s.why = *failed_;
            Drop();
        }
        return s;
    }
    if (!due || held) {
        return s;
    }
    if (partner) {
        asking_ = true;
        failed_.reset();
        asked_us_ = now_us;
        asked_ = *partner;
        s.kind = Kind::ask;
        s.partner = partner;
        return s;
    }
    s.kind = Kind::to_target;
    return s;
}

const char* FallWhyText(FallRescue::Why why) {
    switch (why) {
    case FallRescue::Why::no_partner: return "nobody in this scene to ask";
    case FallRescue::Why::refused: return "the ask was refused";
    case FallRescue::Why::no_answer: return "no answer in time";
    case FallRescue::Why::not_asked: return "teleport is off";
    }
    return "?";
}

std::optional<std::string> DungeonEntranceStart(std::string_view scene) {
    for (const auto& p : kStartPoints) {
        if (p.scene == scene && !p.name.ends_with("_Backdoor")) {
            return std::string(p.name);
        }
    }
    return std::nullopt;
}

std::variant<ComeBackPlan, ComeBackNo> PlanComeBack(const ComeBackIn& in) {
    if (!in.on) {
        return ComeBackNo::off;
    }
    if (in.written_ms <= 0 || in.written_ms > in.now_ms + kComeBackClockSlackMs ||
        in.now_ms - in.written_ms > kComeBackMaxAgeMs) {
        return ComeBackNo::old;
    }
    if (in.host_scene && *in.host_scene != in.scene) {
        return ComeBackNo::host_elsewhere;
    }
    const auto scene_age = AgeOfScene(in.scene);
    if (in.local.age && ((in.age && *in.age != *in.local.age) || (scene_age && *scene_age != *in.local.age))) {
        return ComeBackNo::other_age;
    }
    if (LentGearScene(in.scene)) {
        return ComeBackNo::boss_stage;  // design-darklink-black-after-win-0144: only the statue enters a rematch stage
    }
    if (!IsKnownScene(in.scene)) {
        return ComeBackNo::no_start;
    }
    ComeBackPlan p;
    p.scene = in.scene;
    p.dungeon = CoopDungeon::IsDungeonScene(in.scene);
    std::optional<std::string> start;
    if (p.dungeon) {
        start = DungeonEntranceStart(in.scene);  // the dungeon's entrance (guess: its first start, never a back door)
    } else if (StartPlace(in.scene, in.start)) {
        start = in.start;
    } else {
        start = NearestStart(in.scene, in.at);
    }
    if (!start) {
        return ComeBackNo::no_start;
    }
    if (!ArrivalHasStarter(in.scene, *start)) {
        return ComeBackNo::boss_stage;
    }
    p.start = *start;
    if (!p.dungeon && in.place_move) {
        p.place = in.at;
    }
    if (in.local.scene && *in.local.scene == in.scene) {
        if (!p.place) {
            return ComeBackNo::here;
        }
        if (in.local.position) {
            const float dx = in.local.position->x - p.place->x, dy = in.local.position->y - p.place->y,
                        dz = in.local.position->z - p.place->z;
            if (std::sqrt(dx * dx + dy * dy + dz * dz) < kComeBackNear) {
                return ComeBackNo::here;
            }
        }
        return p;
    }
    p.map_change = true;
    return p;
}

std::string_view ComeBackReason(ComeBackNo no) {
    switch (no) {
    case ComeBackNo::off: return "Come back where I left is off";
    case ComeBackNo::old: return "the place kept is over a day old";
    case ComeBackNo::other_age: return "the place kept is for the other age";
    case ComeBackNo::no_start: return "no start point known in that scene";
    case ComeBackNo::boss_stage: return "a boss stage";
    case ComeBackNo::here: return "already there";
    case ComeBackNo::host_elsewhere: return "the host is in another scene now";
    }
    return "?";
}

} // namespace CoopTeleport
