// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_door_seen.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <utility>

namespace CoopDoorSeen {
namespace {

// Read from the romfs (reports/design-door-open-seen-0142-appendix.md): each actor's ActorParam ASRef, and the
// commands of AS/Door.root.asb and AS/DoorKokiri.root.asb (the same 13 names in both), and of AS/DoorDungeon and
// AS/DoorDungeonBig (Push_L/_R, Close_L/_R: a subset). Only names the appendix gives whole.
struct Kind {
    std::string_view actor;
    std::string_view as;
};
constexpr std::array<Kind, 29> kKinds{{
    {"Obj_Kokiri_Door_A_01", "Door"},        // both ages, 1 each; its own event root plays Push_R_ByPlayer
    {"Obj_Kokiri_Door_A_03", "DoorKokiri"},  // the adult village's houses (5), Door.root AI
    {"Obj_Kakariko_Door_A_01", "Door"},      // Door.root (4)
    {"Obj_Kakariko_Door_A_02", "Door"},      // (6)
    {"Obj_Kakariko_Door_A_03", "Door"},      // RestrictedDoor_Single_InOutSeparateCondition.root (2)
    {"Obj_Kakariko_Door_A_04", "Door"},
    {"Obj_Kakariko_Door_A_05", "Door"},
    {"Obj_Kakariko_Door_A_06", "Door"},
    {"Obj_Kakariko_Door_A_07", "Door"},      // Door.root (3)
    {"Obj_Kakariko_Door_A_08", "Door"},      // (2)
    {"Obj_Door_A_02", "Door"},               // Market, Door.root
    {"Obj_Door_NPCHouseA", "Door"},          // Market, Door.root (appendix row "NPCHouseA/B, PodsRoom"; names from
    {"Obj_Door_NPCHouseB", "Door"},          // the game's own actor list in owner-logs-20261121-143725)
    {"Obj_Door_PodsRoom", "Door"},
    {"Obj_Door_ShopAnything", "Door"},       // Obj_Door_Shop* (7): RestrictedDoor_Single_InOutSeparateCondition.root;
    {"Obj_Door_ShopBombChu", "Door"},        // six names known (same log + the romfs string pool); the 7th is not
    {"Obj_Door_ShopBombBoring", "Door"},     // listed until its whole name is read
    {"Obj_Door_ShopHitTarget", "Door"},
    {"Obj_Door_ShopMask", "Door"},
    {"Obj_Door_ShopMedicine", "Door"},
    {"Obj_LakeHrl_Door_A_01", "Door"},       // Door.root (2)
    {"Obj_LakeHrl_Door_B_01", "Door"},       // restricted (2)
    {"Obj_LonLon_Door_A_01", "Door"},        // restricted (2)
    {"Obj_LonLon_Door_A_03", "Door"},        // Door.root (2)
    {"Obj_Graveyard_Door_A_01", "Door"},     // RestrictedDoor_Single.root (2)
    {"Obj_ForestTemple_Door_A_01", "DoorDungeon"},     // Obj_DungeonDoor.root (13)
    {"Obj_ShadowTemple_Door_A_01", "DoorDungeon"},     // (10)
    {"Obj_FireTemple_Door_A_01", "DoorDungeonBig"},    // (15)
    {"Obj_HrlCity_Shop_Door_A_01", "DoorDungeon"},     // the Market shops (6)
}};
constexpr std::array<std::string_view, 13> kCommands{
    "Close_L", "Close_L_ByNpc", "Close_L_ByPlayer", "Close_R", "Close_R_ByNpc", "Close_R_ByPlayer", "Push_L",
    "Push_L_ByNpc", "Push_L_ByPlayer", "Push_R", "Push_R_ByNpc", "Push_R_ByPlayer", "Wait",
};

float Distance(const coop::protocol::Vec3& a, const coop::protocol::Vec3& b) {
    const float dx = a[0] - b[0];
    const float dy = a[1] - b[1];
    const float dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

std::string Hex(std::uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(v));
    return buf;
}

std::string Seconds(std::uint64_t us) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "%.2f s", static_cast<double>(us) / 1e6);
    return buf;
}

}  // namespace

std::string_view AsOf(std::string_view actor) {
    for (const Kind& k : kKinds) {
        if (k.actor == actor) return k.as;
    }
    return {};
}

std::uint32_t CommandHash(std::string_view name) {
    std::uint32_t h = 0x811c9dc5u;
    for (const char c : name) {
        h ^= static_cast<std::uint8_t>(c);
        h *= 0x01000193u;
    }
    return h;
}

std::string_view CommandOf(std::uint32_t hash) {
    if (hash == 0) return {};
    for (const std::string_view c : kCommands) {
        if (CommandHash(c) == hash) return c;
    }
    return {};
}

bool IsOpening(std::string_view command) { return command.starts_with("Push_"); }
bool IsShutting(std::string_view command) { return command.starts_with("Close_"); }
bool AtRest(std::string_view command) { return command.empty() || command == kRest || IsShutting(command); }

std::string ShuttingOf(std::string_view opening) {
    if (!IsOpening(opening)) return {};
    return "Close_" + std::string(opening.substr(5));
}

void DoorSeen::Receive(const coop::protocol::DoorPlay& message, std::uint64_t now_us) {
    // The latest for a door only: an older one for it is dropped.
    std::erase_if(pending_, [&](const Pending& p) { return p.message.placement == message.placement; });
    if (pending_.size() >= kMaxPending) pending_.pop_front();
    pending_.push_back({message, now_us});
}

void DoorSeen::Reset() {
    pending_.clear();
    last_.clear();
    sent_open_.clear();
    left_.clear();
    echo_.clear();
    watch_.clear();
    plays_.clear();
    sends_.clear();  // server times: a new session's clock starts low, a kept one would hold our sends back
}

void DoorSeen::Take(const Pending& p, const Door& door, std::uint64_t now_us, Out& out) {
    const std::string_view command = CommandOf(p.message.command);
    const std::string who = "P" + std::to_string(p.message.player_number) + "'s " + door.name + " " +
                            Hex(door.placement);
    if (command.empty() || command == kRest) {
        Note(out, who + ": command " + std::to_string(p.message.command) + " is no opening or shutting: dropped");
        return;
    }
    const auto here = std::find_if(plays_.begin(), plays_.end(),
                                   [&](const Play& q) { return q.placement == door.placement; });
    Play play;
    play.address = door.address;
    play.placement = door.placement;
    play.command = std::string(command);
    play.since_us = now_us;
    play.heard_us = now_us;
    if (IsOpening(command)) {
        if (here != plays_.end() && IsOpening(here->command)) {
            here->heard_us = now_us;  // the opener's door is still open: its state, sent again (kResendUs)
            return;
        }
        if (const auto left = left_.find(door.placement); left != left_.end()) {
            left->second = now_us;  // left to the door here until the opener's door rests: quiet
            return;
        }
        if (!AtRest(door.command)) {
            // Our own Link's opening (or the door's own AI): never fought.
            Note(out, who + ": '" + std::string(command) + "' not played, this door plays '" + door.command +
                          "' here (not at rest)");
            left_[door.placement] = now_us;
            return;
        }
        play.only_over = std::string(kRest) + "|Close_";
    } else {
        const bool was_left = left_.erase(door.placement) != 0;
        if (here == plays_.end() || !IsOpening(here->command)) {
            if (was_left) return;  // a door left to itself here: the opener's rest ends that, nothing to play
            Note(out, who + ": '" + std::string(command) + "' dropped, no opening of theirs is shown here");
            return;
        }
        play.only_over = here->command;  // only over the opening we played
    }
    const std::string over = door.command.empty() ? "nothing" : "'" + door.command + "'";
    if (here != plays_.end()) {
        *here = play;
    } else {
        plays_.push_back(play);
    }
    echo_[door.placement] = {play.command, now_us};
    watch_[door.placement] = {play.command, door.command, now_us + kWatchUs, now_us};
    ++played_;
    Note(out, who + ": '" + play.command + "' played here over " + over);
}

void DoorSeen::Tick(std::uint64_t now_us, const std::vector<Door>& doors,
                    const std::optional<coop::protocol::Vec3>& link, const std::vector<coop::protocol::Vec3>& others,
                    std::string_view link_command, Out& out) {
    std::map<std::uint64_t, const Door*> by_place;
    for (const Door& d : doors) {
        if (d.placement != 0 && d.placement != ~std::uint64_t{0}) by_place.emplace(d.placement, &d);
    }
    const auto loaded = [&](std::uint64_t placement) -> const Door* {
        const auto it = by_place.find(placement);
        return it == by_place.end() ? nullptr : it->second;
    };

    // 1. The other players' doors: played on ours when loaded; a door not loaded here drops its message.
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (const Door* d = loaded(it->message.placement)) {
            Take(*it, *d, now_us, out);
            it = pending_.erase(it);
        } else if (now_us >= it->at_us + kPendingUs) {
            Note(out, "P" + std::to_string(it->message.player_number) + "'s door " + Hex(it->message.placement) +
                          " is not loaded here: dropped");
            it = pending_.erase(it);
        } else {
            ++it;
        }
    }

    // 2. The plays we keep: done once shown (a shutting), given up when they never show, opened again when the door
    // shuts itself while the opener's stays open, shut when the opener's word lapsed.
    for (auto it = plays_.begin(); it != plays_.end();) {
        const Door* d = loaded(it->placement);
        const std::string what = (d ? d->name + " " : std::string()) + Hex(it->placement) + ": '" + it->command + "'";
        if (d == nullptr || d->address != it->address) {
            it = plays_.erase(it);  // unloaded or another actor now: nothing to show
            continue;
        }
        const bool shows = d->command == it->command;
        const bool live = now_us < it->heard_us + kOwnerLiveUs;  // the opener's door is open (its last word)
        if (!shows && it->shown) {
            if (IsOpening(it->command) && live && AtRest(d->command) && it->reopens < kMaxReopens) {
                // The door shut itself here (its own AI: nobody went through here) while the opener's stays open:
                // the opener's state wins, its opening is played again from its start.
                ++it->reopens;
                it->only_over = std::string(kRest) + "|Close_";
                it->since_us = now_us;
                it->shown = false;
                echo_[it->placement] = {it->command, now_us};
                Note(out, what + ": the door shut itself here ('" + d->command + "') while the opener's stays open: " +
                              "opened again (" + std::to_string(it->reopens) + ")");
                ++it;
                continue;
            }
            // The door's own AI chose another command over ours: never fought.
            Note(out, what + ": the door's own '" + d->command + "' took over: left to the door");
            if (IsOpening(it->command) && live) left_[it->placement] = it->heard_us;
            it = plays_.erase(it);
            continue;
        }
        it->shown = it->shown || shows;
        if (shows && IsOpening(it->command)) {
            // Shown once: the Mover plays a wish again whenever slot 0 is not its name, so an opening still allowed
            // over rest would start again from frame 0 each time the door's own graph went back to rest.
            it->only_over = it->command;
        }
        if (shows && IsShutting(it->command)) {
            Note(out, what + " shown here: shut, at rest");
            it = plays_.erase(it);
            continue;
        }
        if (shows && IsOpening(it->command) && !live) {
            // The opener's open state lapsed (no word for kOwnerLiveUs: it left, or its door never rests and is no
            // longer sent) and its shutting never came: the door's own shutting ends it here.
            Play shut = *it;
            shut.command = ShuttingOf(it->command);
            shut.only_over = it->command;
            shut.since_us = now_us;
            shut.shown = false;
            Note(out, what + ": no word from the opener in " + Seconds(kOwnerLiveUs) + ", '" + shut.command +
                          "' played here");
            echo_[it->placement] = {shut.command, now_us};
            watch_[it->placement] = {shut.command, d->command, now_us + kWatchUs, now_us};
            *it = std::move(shut);
            ++it;
            continue;
        }
        if (!shows && now_us >= it->since_us + kTakeUs) {
            Note(out, what + " did not take here (it plays '" + d->command + "'): left to the door");
            if (IsOpening(it->command) && live) left_[it->placement] = it->heard_us;
            it = plays_.erase(it);
            continue;
        }
        ++it;
    }

    // 3. Proof (design section 2, not proven): slot 0 of each door we played on, for kWatchUs after each play.
    for (auto it = watch_.begin(); it != watch_.end();) {
        const Door* d = loaded(it->first);
        if (d == nullptr || now_us >= it->second.until_us) {
            it = watch_.erase(it);
            continue;
        }
        if (d->command != it->second.last) {
            it->second.last = d->command;
            Note(out, "watch " + d->name + " " + Hex(it->first) + ": slot 0 now '" + d->command + "', " +
                          Seconds(now_us - it->second.since_us) + " after '" + it->second.played + "' was played");
        }
        ++it;
    }

    // 4. Our own doors: an opening by our Link, and the shutting of an opening we sent.
    std::map<std::uint64_t, std::string> last;
    while (!sends_.empty() && now_us >= sends_.front() + kSendWindowUs) sends_.pop_front();
    for (const auto& [placement, door] : by_place) {
        const Door& d = *door;
        last[placement] = d.command;
        const auto before = last_.find(placement);
        if (before == last_.end() || before->second == d.command) continue;
        const std::string& was = before->second;
        const auto opened = sent_open_.find(placement);
        const bool opening = IsOpening(d.command) && AtRest(was);
        const bool shutting = IsShutting(d.command) && opened != sent_open_.end() && opened->second.command == was;
        if (!opening && !shutting) continue;
        const std::string what = d.name + " " + Hex(placement) + " '" + d.command + "'";
        const auto echo = echo_.find(placement);
        const bool ours_played = std::any_of(plays_.begin(), plays_.end(),
                                             [&](const Play& q) { return q.placement == placement; });
        if (ours_played || (echo != echo_.end() && echo->second.first == d.command &&
                            now_us < echo->second.second + kEchoUs)) {
            continue;  // another player's, played here by us: never sent back
        }
        if (opening) {
            const float mine = link ? Distance(*link, d.at) : -1.0f;
            const bool near = link && mine <= kNearM;
            const bool nearest = near && std::none_of(others.begin(), others.end(), [&](const coop::protocol::Vec3& o) {
                                     return Distance(o, d.at) < mine;
                                 });
            if (opener_lines_ < kMaxOpenerLines) {
                ++opener_lines_;
                Note(out, "opener " + what + ": our Link " +
                              (link ? std::to_string(mine).substr(0, 4) + " m away" : std::string("not known")) +
                              ", its command '" + std::string(link_command) + "'" +
                              (near && !nearest ? ", another player is nearer" : ""));
            }
            if (!nearest) continue;  // not our Link's opening
        }
        if (others.empty()) {
            if (opening) sent_open_[placement] = Opened{d.command, now_us, now_us, false};  // sent if a player comes
            else sent_open_.erase(placement);
            continue;  // nobody else in our scene: nothing sent
        }
        if (sends_.size() >= kSendsPerWindow) {
            Note(out, what + ": not sent (more than " + std::to_string(kSendsPerWindow) + " a second)");
            continue;
        }
        coop::protocol::DoorPlay m;
        m.placement = placement;
        m.command = CommandHash(d.command);
        out.send.push_back(m);
        sends_.push_back(now_us);
        ++sent_;
        if (opening) sent_open_[placement] = Opened{d.command, now_us, now_us, false};
        else sent_open_.erase(placement);
        Note(out, what + ": sent");
    }
    last_ = std::move(last);

    // 5. Owner state (build-sync-world-0144 P1): our open doors' opening again every kResendUs, so the others hold the
    // door open as long as ours is (and a player who comes in the meantime sees it open); a door back at rest with no
    // shutting command sends its shutting; one that never comes back to rest is no longer sent.
    for (auto it = sent_open_.begin(); it != sent_open_.end();) {
        const auto door = by_place.find(it->first);
        if (door == by_place.end()) {
            it = sent_open_.erase(it);  // unloaded: nothing of ours to hold
            continue;
        }
        const Door& d = *door->second;
        Opened& o = it->second;
        const std::string what = d.name + " " + Hex(it->first) + " '" + o.command + "'";
        if (AtRest(d.command) && !IsShutting(d.command)) {
            if (!others.empty() && !o.quiet) {
                coop::protocol::DoorPlay m;
                m.placement = it->first;
                m.command = CommandHash(ShuttingOf(o.command));
                out.send.push_back(m);
                ++sent_;
                Note(out, what + ": back at rest with no shutting: '" + ShuttingOf(o.command) + "' sent");
            }
            it = sent_open_.erase(it);
            continue;
        }
        if (d.command != o.command || o.quiet || others.empty() || now_us < o.sent_us + kResendUs) {
            ++it;  // going on to its shutting (step 4 sends it), no longer sent, nobody here, or not due
            continue;
        }
        if (now_us >= o.since_us + kNeverRestUs) {
            o.quiet = true;
            Note(out, what + ": not back at rest in " + Seconds(kNeverRestUs) + ": no longer sent");
            ++it;
            continue;
        }
        coop::protocol::DoorPlay m;
        m.placement = it->first;
        m.command = CommandHash(o.command);
        out.send.push_back(m);
        o.sent_us = now_us;
        ++it;
    }
    for (auto it = left_.begin(); it != left_.end();) {
        it = now_us >= it->second + kOwnerLiveUs ? left_.erase(it) : std::next(it);  // the opener's word lapsed
    }
    for (auto it = echo_.begin(); it != echo_.end();) {
        it = now_us >= it->second.second + kEchoUs ? echo_.erase(it) : std::next(it);
    }
}

}  // namespace CoopDoorSeen
