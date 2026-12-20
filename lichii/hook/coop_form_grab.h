#pragma once
// design-form-grab phase 1 (= design-form-attack A5, owner build 1): a formed ReDead / Gibdo player grabs our Link on
// OUR screen through the game's own grab. Their Foe copy (CoopFormFoe_<X>, design-form-attack A3p / A3m) carries the
// enemy's own AtkRestraint sensors, so the game itself mounts our Link on it (the Player rides the enemy: C2), runs
// the bites, the mash prompt and the release (its MaxRestraintFrame). Nothing of ours starts, steers or ends a grab:
// this file only READS whether our Link is held (G11: the Rider's generation and ridden actor) and says what the
// copy module and the form starter do meanwhile. No ride call of any mode (review-0140-e change 1). Every END of a
// hold from our side (PvP off, kind change, the holder left: the held delete, one Wait ask) is design-form-attack A3m
// step 1c (coop_form_copies.h HoldDelete), not restated here. The pure rules; the reads are coop_form_copies_game.cpp
// (A3m's Rider read). Tested in tests/lichii/form_grab_test.cpp.
// Phase 2 (below): GRAB_STATE's sender, the pair table and the holder's lock; the game side is coop_form_copies_game.cpp
// (OnEvent / Frame), coop_enemy_forms_game.cpp (the driver lock) and hookshot's Life step (NG5).

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "coop/protocol/messages.hpp"

namespace CoopFormGrab {

// Our Link's Rider as read this frame (coop_lift_player.h seat::, fact G11).
struct RiderRead {
    bool rides_any = false;                   // the game's "is riding": [rider+0x38] 1, [rider+0x30] != -1
    std::optional<std::uint8_t> foe_player;   // the ridden actor is that player's Foe copy (FoeCopyOf)
    bool ridden_is_horse = false;             // the ridden actor's name is a horse's (CoopRide::IsHorse)
};

// Step (1): our Link is held by `player`'s Foe copy now (nothing: not held by a Foe).
inline std::optional<std::uint8_t> Held(const RiderRead& r) {
    return r.rides_any ? r.foe_player : std::nullopt;
}

// n4 (CanStart's held_riding): the Rider rides something that is not a horse: any grab (a Foe copy's, a real ReDead's
// or Like Like's, Morpha's tentacle). Riding Epona is not a hold (the form starter's own horse rules apply).
inline bool HeldRiding(const RiderRead& r) {
    return r.rides_any && !r.ridden_is_horse;
}

// The copy module, per copy, while its player holds our Link: no place write, no move ask (step 2 / n4 addition: a
// holder who walks away in build 1 would drag the Foe with our Link on it). Its own grab module runs as the game's.
struct CopyStep {
    bool place = true;
    bool ask = true;
};
inline CopyStep StepFor(bool held_by_this_player) {
    return held_by_this_player ? CopyStep{false, false} : CopyStep{};
}

// The log, once per change with the frame count at the end: "grab: our Link held by P2's foe copy" / "grab: P2's foe
// copy let our Link go after 361 frames".
class Watch {
public:
    std::optional<std::string> Step(std::optional<std::uint8_t> held) {
        if (held == held_) {
            if (held_) {
                ++frames_;
            }
            return std::nullopt;
        }
        std::string line;
        if (held_) {
            line = "grab: P" + std::to_string(*held_) + "'s foe copy let our Link go after " +
                   std::to_string(frames_) + " frames";
        }
        if (held) {
            line += (line.empty() ? "" : "; ") + std::string("grab: our Link held by P") + std::to_string(*held) +
                    "'s foe copy (the game's own grab: bites, mash, release)";
        }
        held_ = held;
        frames_ = held ? 1 : 0;
        return line;
    }
    std::optional<std::uint8_t> Holder() const { return held_; }
    std::uint32_t Frames() const { return frames_; }

private:
    std::optional<std::uint8_t> held_;
    std::uint32_t frames_ = 0;
};

// ---- design-form-grab phase 2: GRAB_STATE (the attacker's and third screens learn of the hold) ----
// The victim's game owns the hold (4.1); it says so with GRAB_STATE: on at each change, every kGrabRepeatMs while on,
// once at off. Every other game keeps a pair table keyed by victim; the holder's game asks its form nothing new and
// sends no strike on that victim while a pair names its live form (step 3). No copy ride here (step 2b waits on the
// coordinator line `GRAB COPY RIDE GO`: the one earlier ride call crashed the game, P0b).

// The victim's side. `now`: who holds our Link this frame (the Foe copy's player and its form epoch), none: free.
class Sender {
public:
    struct Hold {
        std::uint8_t holder = 0;
        std::uint32_t epoch = 0;
        bool operator==(const Hold&) const = default;
    };
    // The messages to send this frame (an off before an on when one holder follows another in one frame). `why` is
    // the end said with an off.
    std::vector<coop::protocol::GrabState> Tick(std::optional<Hold> now, coop::protocol::GrabEnd why, std::uint64_t now_ms) {
        // Each path builds its whole list at once (one allocation of the exact size): an off/on pair grown by two
        // push_backs trips gcc 13's -Wstringop-overflow false positive ("writing 1 byte into a region of size 0" in
        // _M_realloc_insert after the first push_back, gcc PR 107852 family; CI Build full linux gcc -Werror).
        using coop::protocol::GrabEnd;
        using coop::protocol::GrabState;
        if (now && now->epoch == 0) {
            now.reset();  // (a Foe copy with no epoch: nothing to name)
        }
        if (now != cur_) {
            std::optional<GrabState> off;
            if (cur_) {
                off = Make(*cur_, ++seq_, false, why == GrabEnd::none ? GrabEnd::released : why);
            }
            cur_ = now;
            if (!cur_) {
                return off ? std::vector<GrabState>{*off} : std::vector<GrabState>{};
            }
            const GrabState on = Make(*cur_, ++seq_, true, GrabEnd::none);
            sent_ms_ = now_ms;
            return off ? std::vector<GrabState>{*off, on} : std::vector<GrabState>{on};
        }
        if (cur_ && now_ms - sent_ms_ >= coop::protocol::kGrabRepeatMs) {
            sent_ms_ = now_ms;
            return {Make(*cur_, seq_, true, GrabEnd::none)};  // (a repeat: the same seq)
        }
        return {};
    }
    std::optional<Hold> Current() const { return cur_; }
    // Our side stopped (forms off, no game): the hold is dropped unsaid (the others' 1.5 s silence ends it); the seq
    // goes on, so the next hold's on is a later seq than any the others heard from us this session.
    void Reset() {
        cur_.reset();
        sent_ms_ = 0;
    }

private:
    static coop::protocol::GrabState Make(const Hold& h, std::uint16_t seq, bool on, coop::protocol::GrabEnd why) {
        coop::protocol::GrabState m;
        m.holder = h.holder;
        m.epoch = h.epoch;
        m.seq = seq;
        m.flags = on ? coop::protocol::kGrabOn : static_cast<std::uint8_t>(static_cast<std::uint8_t>(why) << 1);
        return m;
    }
    std::optional<Hold> cur_;
    std::uint16_t seq_ = 0;
    std::uint64_t sent_ms_ = 0;
};

// A later seq (wrapping): a - b in (0, 0x8000).
inline bool SeqAfter(std::uint16_t a, std::uint16_t b) {
    const auto d = static_cast<std::uint16_t>(a - b);
    return d != 0 && d < 0x8000;
}

// Every other game: the holds now, keyed by the held player.
class Pairs {
public:
    struct Pair {
        std::uint8_t holder = 0;
        std::uint32_t epoch = 0;
        std::uint64_t heard_ms = 0;
    };
    // A GRAB_STATE from `victim` (its relayed player number): a line when the pair changed.
    std::optional<std::string> Apply(std::uint8_t victim, const coop::protocol::GrabState& m, std::uint64_t now_ms) {
        auto& v = victims_[victim];
        if (v.heard && !SeqAfter(m.seq, v.seq) && m.seq != v.seq) {
            return std::nullopt;  // (an older change, late)
        }
        if (v.heard && m.seq == v.seq) {
            if (m.On() && v.pair) {
                v.pair->heard_ms = now_ms;  // a repeat
            }
            return std::nullopt;  // (off is final per seq: a repeat of an older on never brings it back)
        }
        v.heard = true;
        v.seq = m.seq;
        const bool had = v.pair.has_value();
        if (m.On()) {
            const bool same = had && v.pair->holder == m.holder && v.pair->epoch == m.epoch;
            v.pair = Pair{m.holder, m.epoch, now_ms};
            if (same) {
                return std::nullopt;
            }
            return "grab: P" + std::to_string(victim) + " held by P" + std::to_string(m.holder) +
                   "'s form (their game's own hold)";
        }
        v.pair.reset();
        if (!had) {
            return std::nullopt;
        }
        return "grab: P" + std::to_string(victim) + " free (" + EndName(m.End()) + ")";
    }
    // Pairs with no repeat for kGrabLostMs end (their off was lost, or the victim's game stopped).
    std::vector<std::string> Expire(std::uint64_t now_ms) {
        std::vector<std::string> lines;
        for (auto& [victim, v] : victims_) {
            if (v.pair && now_ms - v.pair->heard_ms >= coop::protocol::kGrabLostMs) {
                v.pair.reset();
                lines.push_back("grab: P" + std::to_string(victim) + " free (no word for " +
                                std::to_string(coop::protocol::kGrabLostMs) + " ms)");
            }
        }
        return lines;
    }
    // A player left: their holds and the holds on them end, their seq starts again.
    void Forget(std::uint8_t player) {
        victims_.erase(player);
        for (auto& [victim, v] : victims_) {
            if (v.pair && v.pair->holder == player) {
                v.pair.reset();
            }
        }
    }
    void Clear() { victims_.clear(); }
    std::optional<Pair> Of(std::uint8_t victim) const {
        const auto it = victims_.find(victim);
        return it == victims_.end() ? std::nullopt : it->second.pair;
    }
    // The players `holder`'s form of `epoch` holds now.
    std::vector<std::uint8_t> HeldBy(std::uint8_t holder, std::uint32_t epoch) const {
        std::vector<std::uint8_t> out;
        for (const auto& [victim, v] : victims_) {
            if (v.pair && v.pair->holder == holder && v.pair->epoch == epoch) {
                out.push_back(victim);
            }
        }
        return out;
    }
    static std::string EndName(coop::protocol::GrabEnd e) {
        switch (e) {
        case coop::protocol::GrabEnd::released: return "the game's own release";
        case coop::protocol::GrabEnd::holder_gone: return "the holder's form went";
        case coop::protocol::GrabEnd::ended_here: return "ended on their side";
        default: return "off";
        }
    }

private:
    struct Victim {
        bool heard = false;
        std::uint16_t seq = 0;
        std::optional<Pair> pair;
    };
    std::map<std::uint8_t, Victim> victims_;
};

// Step 3 + 4 on the holder's game: the driver asks nothing and no strike goes to a held victim while a pair names our
// live form. One line per change; NG5's lines once per hold.
struct HolderStep {
    bool lock = false;                    // the driver asks nothing new
    std::vector<std::uint8_t> victims;    // no strike on these
};
inline HolderStep HolderFor(const Pairs& pairs, std::uint8_t self, bool ours_on, std::uint32_t ours_epoch) {
    HolderStep h;
    if (self == 0 || !ours_on || ours_epoch == 0) {
        return h;
    }
    h.victims = pairs.HeldBy(self, ours_epoch);
    h.lock = !h.victims.empty();
    return h;
}

// NG5 (review-0140-e 3, n2): the attacker's own hidden Link over one hold. Begin at the pair's on (our Link's life
// then), Bite for each NEW hit record on our Link whose attacker is our own form (refused: sum 0), End at off: the
// lines the builder promised ("record seen yes / no", "life unchanged over the hold").
class OwnBiteWatch {
public:
    void Begin(std::optional<std::int32_t> life) {
        on_ = true;
        bites_ = 0;
        life_ = life;
    }
    // A refused bite: the line once per hold.
    std::optional<std::string> Bite() {
        if (!on_) {
            return std::nullopt;
        }
        if (++bites_ == 1) {
            return std::string("grab: our own form's bite on our Link refused");
        }
        return std::nullopt;
    }
    std::optional<std::string> End(std::optional<std::int32_t> life) {
        if (!on_) {
            return std::nullopt;
        }
        on_ = false;
        std::string line = std::string("grab: bite on our Link: record seen ") + (bites_ ? "yes" : "no") + " (" +
                           std::to_string(bites_) + " refused)";
        if (life_ && life) {
            line += *life_ == *life ? "; life unchanged over the hold (" + std::to_string(*life) + ")"
                                    : "; life CHANGED over the hold (" + std::to_string(*life_) + " -> " +
                                          std::to_string(*life) + ": NG5 fails, the named fallback is due)";
        } else {
            line += "; life not read";
        }
        return line;
    }
    bool On() const { return on_; }

private:
    bool on_ = false;
    std::uint32_t bites_ = 0;
    std::optional<std::int32_t> life_;
};

// ---- design-form-grab step 2b: the copy ride (GRAB COPY RIDE GO, Coordinator #397, 12-14) ----
// Phase 2 step 2: on the holder's game (its own live form) and on a third game (the holder's Foe copy) the HELD
// player's Link copy rides the holder's form by the game's own ride call (coop_lift_player.h seat::kRide, mode 1,
// seat 0 as the Player's own ReactionEaten mount gives it: G3), so that game's own module plays the hold; at off the
// game's own get-off (main+0x11de7d0(rider, 1, 1)). NG3 (the ride call on a copy does not crash: P0b crashed once on a pack-made seat with
// the real Link) is NOT proven, so this ships OFF: only LICHII_COOP_GRAB_COPY_RIDE=1 turns it on (the owner's test).
// Off = phase 2 as built (no bind, no ride call: CoopPuppet::Director::GrabRideCall returns first).
inline constexpr const char* kCopyRideSwitch = "LICHII_COOP_GRAB_COPY_RIDE";
inline bool CopyRideOfEnv(const char* v) {
    return v != nullptr && v[0] == '1' && v[1] == '\0';
}

// Whose seat VICTIM's Link copy rides here: none, our own live form (we hold them), or the holder's Foe copy (a third
// game). Never our own Link (its hold is the game's own, phase 1) and never with the switch off.
enum class RideHost : std::uint8_t { none, our_form, holder_copy };
inline RideHost CopyRideHost(bool on, const std::optional<Pairs::Pair>& pair, std::uint8_t victim, std::uint8_t self,
                             bool ours_on, std::uint32_t ours_epoch) {
    if (!on || !pair || victim == 0 || self == 0 || victim == self || pair->holder == victim) {
        return RideHost::none;
    }
    if (pair->holder == self) {
        return ours_on && ours_epoch != 0 && ours_epoch == pair->epoch ? RideHost::our_form : RideHost::none;
    }
    return RideHost::holder_copy;
}

// ONE ride call per hold (design phase 2 step 2): the want given to CoopLiftPlayer::SeatRide for the copy's slot.
// host: the seat's actor this frame (0: no hold); bound, tries: the SeatRide's; idle, riding_host: the copy's Rider
// read ([rider+0x38] 0; riding: state 1 and the link at rider+0x20 names host, CoopPuppet::ReadRider). Spent (no further call this hold) once the copy rode and the game
// let it go (its own Attack_End) or the one call stayed idle for kRefusedFrames (the game refused it: NG3's "not
// ridden"). A new host (another hold, a re-made form) waits for the old cell's unbind.
class CopyRideGate {
public:
    static constexpr int kRefusedFrames = 3;
    bool Want(std::uint64_t host, bool bound, int tries, bool idle, bool riding_host) {
        if (host != host_) {
            if (bound) {
                return false;  // off the old seat and unbound first
            }
            *this = CopyRideGate{};
            host_ = host;
        }
        if (host == 0) {
            return false;
        }
        if (riding_host) {
            rode_ = true;
            idle_frames_ = 0;
            return !spent_;
        }
        if (tries >= 1 && idle) {
            if ((rode_ || ++idle_frames_ >= kRefusedFrames) && !spent_) {
                spent_ = true;
                refused_ = !rode_;
            }
        } else {
            idle_frames_ = 0;
        }
        return !spent_;
    }
    bool Spent() const { return spent_; }
    // Read once after the spend: the one call was refused (never rode).
    bool TakeRefused() { return std::exchange(refused_, false); }

private:
    std::uint64_t host_ = 0;
    bool rode_ = false;
    bool spent_ = false;
    bool refused_ = false;
    int idle_frames_ = 0;
};

}  // namespace CoopFormGrab
