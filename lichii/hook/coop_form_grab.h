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

#include <cstdint>
#include <optional>
#include <string>

namespace CoopFormGrab {

// Our Link's Rider as read this frame (coop_lift_player.h seat::, fact G11).
struct RiderRead {
    bool rides_any = false;                   // [rider+0x190] != -1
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

}  // namespace CoopFormGrab
