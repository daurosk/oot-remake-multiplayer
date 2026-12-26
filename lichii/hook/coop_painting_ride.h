// SPDX-License-Identifier: GPL-3.0-or-later
// fix-phantom-ride-handover-0152: Phantom Ganon made ours in his painting ride ('Run') and never coming out of it.
// In that move he waits for the pick of the painting he comes out of next. His AI asks for it (kPickAsked); his meta AI
// (main+0x27831b0) makes the pick only while no painting reports a running show. After an owner change one can report it
// for good:
//   a) it was asked to disappear and waits for the trigger, which his own Disappear move sends (kDisappear, +0x2783540):
//      that move ran in the old owner's game only;
//   b) its show never ends: ExecutePhantomGanonPaintingProc (main+0x2784a00) ends when the performer's
//      kPerformerFlag was seen true and then false.
// His AI choosing again frees neither. So, while the pick is asked and not made: the trigger, then the shows' end. Once
// picked, he waits ('Run' still) for the painting's notice that he may come out; that has a net too.
// Never for a copy (its owner's game decides). Solo from the start never gets here.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_brain_state.h"
#include "coop_puppet.h"

namespace CoopPaintingRide {

inline constexpr std::string_view kBoss = "Enemy_DungeonBoss_PhantomGanon";
inline constexpr std::string_view kRide = "Run";
inline constexpr std::string_view kCustomKey = "PhantomGanonCustomType";
inline constexpr std::string_view kPerformerFlag = "PhantomGanonPerformer_IsDuringPerformance";

// The blackboard's custom type group (main+0x2681d60).
inline constexpr std::uint64_t kCustomNameCount = 0x908;
inline constexpr std::uint64_t kCustomNames = 0x910;
inline constexpr std::uint64_t kCustomValueCount = 0x918;
inline constexpr std::uint64_t kCustomValues = 0x920;
// PhantomGanonCustomType (main+0x29c4170, +0x27831b0).
inline constexpr std::uint64_t kAppearPos = 0x08;
inline constexpr std::uint64_t kFlags = 0x2c;
inline constexpr std::uint8_t kAppearNotice = 0x01;  // the picked painting: he may come out
inline constexpr std::uint8_t kPickAsked = 0x02;     // his AI asked for the next painting, not picked yet
inline constexpr std::uint8_t kDisappear = 0x04;     // send the painting its disappear trigger

// Steps of the share walk: kStepsASecond, not game frames. Seen in the lane logs: 'Run' of a ride that went well, the
// waits for the pick and for the notice together, lasts 1.5 to 10 s (once 16 s), after a hand-over 7.5 s. Every help
// waits past that: ended early, a show that plays would be cut short.
inline constexpr std::uint64_t kStepsASecond = 30;  // CoopEvery::kTwoFramesUs
inline constexpr std::uint64_t kHandedSteps = 10 * kStepsASecond;  // made ours in the ride: the trigger its old owner kept
inline constexpr std::uint64_t kOwnSteps = 20 * kStepsASecond;     // any other ride of ours
inline constexpr std::uint64_t kShowSteps = 10 * kStepsASecond;    // after the trigger: a show it starts has ended by then
inline constexpr std::uint64_t kPulseSteps = kStepsASecond / 2;    // the performers' flag held true
inline constexpr std::uint64_t kAgainSteps = 30 * kStepsASecond;   // both again
inline constexpr int kCopyLines = 60;                              // a copy's lines, per actor
inline constexpr std::uint64_t kNoticeSteps = 20 * kStepsASecond;  // picked, no notice

constexpr bool IsPerformer(std::string_view name) {
    return name == "Enemy_GhostPicturePerformer_PhantomGanon" ||
           name == "Enemy_GhostPicturePerformer_PhantomGanonImitation";
}

struct Body {
    std::uint64_t actor = 0;
    std::string name;
    bool ours = false;
    std::string animation;
};

struct Performer {
    std::uint64_t actor = 0;
    std::string name;
};

template <typename T>
std::optional<T> Get(CoopPuppet::Guest& guest, std::uint64_t at) {
    T v{};
    return guest.Read(at, &v, sizeof v) ? std::optional<T>(v) : std::nullopt;
}

// The address of `key`'s value in a blackboard group (0: none).
inline std::uint64_t ValueAt(CoopPuppet::Guest& guest, std::uint64_t actor, std::string_view key,
                             const std::array<std::uint64_t, 4>& group, std::uint64_t size) {
    namespace bb = CoopBrainState::addr;
    const auto ptr = [&guest](std::uint64_t at) { return Get<std::uint64_t>(guest, at).value_or(0); };
    const std::uint64_t components = actor != 0 ? ptr(actor + bb::kActorComponents) : 0;
    const std::uint64_t holder = components != 0 ? ptr(components) : 0;
    const std::uint64_t board = holder != 0 ? ptr(holder + bb::kHolderBlackboard) : 0;
    if (board == 0 || board == ~std::uint64_t{0}) {
        return 0;
    }
    const std::int32_t names = Get<std::int32_t>(guest, board + group[0]).value_or(0);
    const std::int32_t values = Get<std::int32_t>(guest, board + group[2]).value_or(0);
    const std::uint64_t names_at = ptr(board + group[1]);
    const std::uint64_t values_at = ptr(board + group[3]);
    if (names_at == 0 || values_at == 0) {
        return 0;
    }
    std::string text(key.size() + 1, '\1');
    for (std::int32_t i = 0; i < names && i < values && i < bb::kMaxNames; ++i) {
        const std::uint64_t name = ptr(names_at + static_cast<std::uint64_t>(i) * 8);
        if (name != 0 && guest.Read(name, text.data(), text.size()) && text.back() == '\0' &&
            std::string_view(text.data(), key.size()) == key) {
            return values_at + static_cast<std::uint64_t>(i) * size;
        }
    }
    return 0;
}

// His PhantomGanonCustomType (0: none).
inline std::uint64_t Custom(CoopPuppet::Guest& guest, std::uint64_t actor) {
    const std::uint64_t at =
        ValueAt(guest, actor, kCustomKey, {kCustomNameCount, kCustomNames, kCustomValueCount, kCustomValues}, 8);
    return at != 0 ? Get<std::uint64_t>(guest, at).value_or(0) : 0;
}

inline std::uint64_t PerformerFlagAt(CoopPuppet::Guest& guest, std::uint64_t actor) {
    namespace bb = CoopBrainState::addr;
    return ValueAt(guest, actor, kPerformerFlag,
                   {bb::kBoolNameCount, bb::kBoolNames, bb::kBoolValueCount, bb::kBoolValues}, 1);
}

class Watch {
public:
    // Once a share walk (kStepsASecond) in a session: every Phantom Ganon in our game (copies too: a copy made ours is
    // a hand-over) and the painting performers.
    void Step(CoopPuppet::Guest& guest, const std::vector<Body>& bodies, const std::vector<Performer>& performers) {
        ++step_;
        performers_ = performers;
        EndPulse(guest);
        std::erase_if(rides_, [&bodies](const Ride& r) {
            return std::none_of(bodies.begin(), bodies.end(), [&r](const Body& b) { return b.actor == r.actor; });
        });
        for (const Body& b : bodies) {
            if (b.name != kBoss) {
                continue;
            }
            auto it = std::find_if(rides_.begin(), rides_.end(), [&b](const Ride& r) { return r.actor == b.actor; });
            if (it == rides_.end()) {
                Ride r;
                r.actor = b.actor;
                r.ours = b.ours;  // (first seen as ours: no hand-over)
                rides_.push_back(std::move(r));
                it = std::prev(rides_.end());
            }
            it->animation = b.animation;
            it->alone = 0;
            One(guest, *it, b.ours, false);
        }
    }

    // As often with no session: a copy its session left us in the ride, until its painting is picked. `is`: the
    // actor at that address still has that name.
    template <typename Is>
    void StepAlone(CoopPuppet::Guest& guest, Is&& is) {
        if (rides_.empty() && pulse_until_ == 0) {
            return;
        }
        ++step_;
        std::erase_if(performers_, [&is](const Performer& p) { return !is(p.actor, p.name); });
        EndPulse(guest);
        std::erase_if(rides_, [&](Ride& r) {
            if (!is(r.actor, kBoss)) {
                return true;
            }
            if (r.animation == "RideJumpAttack_End") {
                r.animation = kRide;  // (not read any more: his ride comes next)
            }
            One(guest, r, true, true);
            return !r.handed || ++r.alone > kHandedSteps + 3 * kAgainSteps;
        });
    }

    std::vector<std::string> TakeNotes() { return std::exchange(notes_, {}); }

private:
    struct Ride {
        std::uint64_t actor = 0;
        bool ours = false;
        bool handed = false;        // made ours in this ride, its painting not picked since
        bool picked_watch = false;  // picked after a hand-over or our help: waits for the notice
        std::uint64_t held = 0;     // steps in 'Run' as ours, the pick asked and not made
        std::uint64_t waits = 0;    // steps in 'Run' since the pick
        std::uint64_t alone = 0;    // steps since the session's end
        int triggers = 0;
        int pulses = 0;
        std::string copy_line;  // a copy: its line as last said
        int copy_said = 0;
        std::string animation;
    };

    void One(CoopPuppet::Guest& guest, Ride& r, bool ours, bool alone) {
        const bool made_ours = ours && !r.ours;
        r.ours = ours;
        if (!ours) {
            Forget(r);
            CopyLine(guest, r);
            return;
        }
        const bool riding = r.animation == kRide;
        const std::uint64_t custom = made_ours || riding || r.handed || r.picked_watch || r.held != 0 ? Custom(guest, r.actor) : 0;
        const auto flags = custom != 0 ? Get<std::uint8_t>(guest, custom + kFlags) : std::nullopt;
        if (made_ours) {
            Forget(r);
            r.handed = riding || r.animation == "RideJumpAttack_End" || (flags && (*flags & kPickAsked) != 0);
            if (r.handed) {
                Say("made ours in it", guest, r, custom, flags);
            }
        }
        if (!flags) {
            return;
        }
        if ((*flags & kPickAsked) != 0) {
            r.waits = 0;
            r.picked_watch = false;
            if (riding) {
                Pick(guest, r, custom, *flags);
            }
            return;
        }
        if (r.held != 0) {
            if (r.handed || r.triggers != 0) {
                Say("the next painting is picked after " + Seconds(r.held) + " s (disappear trigger sent " +
                        std::to_string(r.triggers) + ", shows ended " + std::to_string(r.pulses) + ")",
                    guest, r, custom, flags);
                r.picked_watch = !alone;
            }
            r.handed = false;
            r.held = 0;
            r.triggers = r.pulses = 0;
        }
        if (!r.picked_watch) {
            return;
        }
        if (!riding) {
            Say("over, " + Seconds(r.waits) + " s after the pick", guest, r, custom, flags);
            r.picked_watch = false;
            r.waits = 0;
            return;
        }
        if (++r.waits % kNoticeSteps == 0 && (*flags & kAppearNotice) == 0) {
            const auto at = Get<std::array<float, 3>>(guest, custom + kAppearPos);
            const bool valid = at && std::all_of(at->begin(), at->end(), [](float f) { return std::isfinite(f); }) &&
                               ((*at)[0] != 0.0f || (*at)[1] != 0.0f || (*at)[2] != 0.0f);
            if (valid) {
                SetFlag(guest, custom, kAppearNotice);
            }
            Say(std::string("no notice from the picked painting: ") + (valid ? "given here" : "NO PLACE to come out at"),
                guest, r, custom, flags);
        }
    }

    // fix-phantom-ganon-nonowner-0152: "you can't see him in the paintings" (a copy's game). Read only: whether this
    // game's own paintings are asked, picked and shown in the ride. Said at every change of the flags, the picked place
    // or a show: the ask alone is taken back by the pick in the same frame or the next, mostly between two walks.
    void CopyLine(CoopPuppet::Guest& guest, Ride& r) {
        const std::uint64_t custom = r.animation == kRide && r.copy_said < kCopyLines ? Custom(guest, r.actor) : 0;
        const auto flags = custom != 0 ? Get<std::uint8_t>(guest, custom + kFlags) : std::nullopt;
        if (!flags) {
            return;
        }
        if (std::string line = Line("a copy", guest, r, custom, flags); line != r.copy_line) {
            ++r.copy_said;
            r.copy_line = line;
            notes_.push_back(std::move(line));
        }
    }

    void Pick(CoopPuppet::Guest& guest, Ride& r, std::uint64_t custom, std::uint8_t flags) {
        ++r.held;
        const std::uint64_t first = r.handed ? kHandedSteps : kOwnSteps;
        if (r.held < first) {
            return;
        }
        const std::uint64_t at = (r.held - first) % kAgainSteps;
        if (at == 0) {
            ++r.triggers;
            Say("no painting picked in " + Seconds(r.held) + " s: disappear trigger sent (" +
                    std::to_string(r.triggers) + ")",
                guest, r, custom, flags);
            SetFlag(guest, custom, kDisappear);
        } else if (at == kShowSteps) {
            ++r.pulses;
            Say("no painting picked in " + Seconds(r.held) + " s: the painting shows are ended (" +
                    std::to_string(r.pulses) + ")",
                guest, r, custom, flags);
            for (const Performer& p : performers_) {
                WriteFlag(guest, p, 1);
            }
            pulse_until_ = step_ + kPulseSteps;
        }
    }

    // (also once he is no longer ours or picked: a flag left true would hold the next show for good)
    void EndPulse(CoopPuppet::Guest& guest) {
        if (pulse_until_ == 0 || step_ < pulse_until_) {
            return;
        }
        pulse_until_ = 0;
        for (const Performer& p : performers_) {
            WriteFlag(guest, p, 0);
        }
    }

    static void WriteFlag(CoopPuppet::Guest& guest, const Performer& p, std::uint8_t on) {
        if (const std::uint64_t at = PerformerFlagAt(guest, p.actor); at != 0) {
            guest.Write(at, &on, 1);
        }
    }

    static void SetFlag(CoopPuppet::Guest& guest, std::uint64_t custom, std::uint8_t flag) {
        if (const auto now = Get<std::uint8_t>(guest, custom + kFlags)) {  // (read again: the game writes it too)
            const std::uint8_t next = static_cast<std::uint8_t>(*now | flag);
            guest.Write(custom + kFlags, &next, 1);
        }
    }

    static std::string Seconds(std::uint64_t steps) {
        char text[24];
        std::snprintf(text, sizeof text, "%.1f", static_cast<double>(steps) / static_cast<double>(kStepsASecond));
        return text;
    }

    static void Forget(Ride& r) {
        r.handed = r.picked_watch = false;
        r.held = r.waits = 0;
        r.triggers = r.pulses = 0;
    }

    void Say(const std::string& what, CoopPuppet::Guest& guest, const Ride& r, std::uint64_t custom,
             std::optional<std::uint8_t> flags) {
        notes_.push_back(Line(what, guest, r, custom, flags));
    }

    std::string Line(const std::string& what, CoopPuppet::Guest& guest, const Ride& r, std::uint64_t custom,
                     std::optional<std::uint8_t> flags) const {
        char text[96] = "flags ?";
        if (custom != 0 && flags) {
            const auto at = Get<std::array<float, 3>>(guest, custom + kAppearPos).value_or(std::array<float, 3>{});
            std::snprintf(text, sizeof text, "flags %02x, comes out at %.1f %.1f %.1f", unsigned{*flags}, double{at[0]},
                          double{at[1]}, double{at[2]});
        }
        std::string line = std::string(kBoss) + ": painting ride: " + what + " ('" + r.animation + "', " + text;
        for (const Performer& p : performers_) {
            const std::uint64_t at = PerformerFlagAt(guest, p.actor);
            const auto on = at != 0 ? Get<std::uint8_t>(guest, at) : std::nullopt;
            line += std::string(p.name.ends_with("Imitation") ? ", imitation" : ", performer") + " show " +
                    (on ? std::to_string(*on) : std::string("?"));
        }
        return line + ")";
    }

    std::uint64_t step_ = 0;
    std::uint64_t pulse_until_ = 0;
    std::vector<Ride> rides_;
    std::vector<Performer> performers_;
    std::vector<std::string> notes_;
};

} // namespace CoopPaintingRide
