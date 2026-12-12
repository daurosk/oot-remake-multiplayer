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
// commands of AS/Door.root.asb and AS/DoorKokiri.root.asb (the same 13 names in both).
struct Kind {
    std::string_view actor;
    std::string_view as;
};
constexpr std::array<Kind, 2> kKinds{{
    {"Obj_Kokiri_Door_A_01", "Door"},        // both ages, 1 each; its own event root plays Push_R_ByPlayer
    {"Obj_Kokiri_Door_A_03", "DoorKokiri"},  // the adult village's houses (5), Door.root AI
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
    echo_.clear();
    watch_.clear();
    plays_.clear();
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
    if (IsOpening(command)) {
        if (!AtRest(door.command)) {
            // Our own Link's opening (or the door's own AI): never fought.
            Note(out, who + ": '" + std::string(command) + "' not played, this door plays '" + door.command +
                          "' here (not at rest)");
            return;
        }
        play.only_over = std::string(kRest) + "|Close_";
    } else {
        if (here == plays_.end() || !IsOpening(here->command)) {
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

    // 2. The plays we keep: done once shown (a shutting), given up when they never show, shut when no shutting came.
    for (auto it = plays_.begin(); it != plays_.end();) {
        const Door* d = loaded(it->placement);
        const std::string what = (d ? d->name + " " : std::string()) + Hex(it->placement) + ": '" + it->command + "'";
        if (d == nullptr || d->address != it->address) {
            it = plays_.erase(it);  // unloaded or another actor now: nothing to show
            continue;
        }
        const bool shows = d->command == it->command;
        if (!shows && it->shown) {
            // The door's own AI chose another command over ours: never fought.
            Note(out, what + ": the door's own '" + d->command + "' took over: left to the door");
            it = plays_.erase(it);
            continue;
        }
        it->shown = it->shown || shows;
        if (shows && IsShutting(it->command)) {
            Note(out, what + " shown here: shut, at rest");
            it = plays_.erase(it);
            continue;
        }
        if (shows && now_us >= it->since_us + kShutAfterUs) {
            // Fallback (design phase 1): the opener's shutting never came; the door's own shutting ends it here.
            Play shut = *it;
            shut.command = ShuttingOf(it->command);
            shut.only_over = it->command;
            shut.since_us = now_us;
            shut.shown = false;
            Note(out, what + ": no shutting came in " + Seconds(kShutAfterUs) + ", '" + shut.command +
                          "' played here");
            echo_[it->placement] = {shut.command, now_us};
            watch_[it->placement] = {shut.command, d->command, now_us + kWatchUs, now_us};
            *it = std::move(shut);
            ++it;
            continue;
        }
        if (!shows && now_us >= it->since_us + kTakeUs) {
            Note(out, what + " did not take here (it plays '" + d->command + "'): left to the door");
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
        const bool shutting = IsShutting(d.command) && opened != sent_open_.end() && opened->second == was;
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
            if (opening) sent_open_[placement] = d.command;  // its shutting is ours to send if a player comes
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
        if (opening) sent_open_[placement] = d.command;
        else sent_open_.erase(placement);
        Note(out, what + ": sent");
    }
    last_ = std::move(last);
    for (auto it = sent_open_.begin(); it != sent_open_.end();) {
        it = by_place.contains(it->first) ? std::next(it) : sent_open_.erase(it);
    }
    for (auto it = echo_.begin(); it != echo_.end();) {
        it = now_us >= it->second.second + kEchoUs ? echo_.erase(it) : std::next(it);
    }
}

}  // namespace CoopDoorSeen
