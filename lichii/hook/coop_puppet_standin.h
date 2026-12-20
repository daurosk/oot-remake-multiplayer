// design-no-pack-visible-players-0143: the stand-in. When this game cannot make another player's pack body, it shows
// them as the game's own pause-menu Link, PouchPlayer_<Age>: an actor in every player's ActorInfo (no pack), a Link of
// that age with no life, no sensors, no perception and no collision (design section 2). The Director makes it through the
// same slot, create and take as any copy and then writes only its place, its turn and its shown/hidden park
// (Director::StandInFrame); every other per-copy feature skips it by IsStandIn.
//
// Header only, standard C++ (tests/lichii/puppet_standin_test.cpp). Phase 1 (on by default): the players' Director hands
// Decide the pack facts (rule (a)) and the chain's last-name refusals and timeouts (rule (b)). Phase 2: a reason (b)
// decision is asked again at every scene change (Age::SceneChanged, kPlainRefusedAgain). The test switch
// LICHII_COOP_STANDIN: 1 = a stand-in for everyone, pack or not; 0 = never (names only, as before); unset = the rules.
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <optional>
#include <string>
#include <string_view>

namespace CoopStandIn {

inline constexpr std::string_view kChild = "PouchPlayer_Child";
inline constexpr std::string_view kAdult = "PouchPlayer_Adult";

inline std::string ActorFor(bool adult) { return std::string(adult ? kAdult : kChild); }
inline bool IsStandIn(std::string_view name) { return name == kChild || name == kAdult; }
inline bool IsAdult(std::string_view name) { return name == kAdult; }
// The plain pack puppet of that age (the last name of today's chain, rule (b)).
inline std::string PlainFor(bool adult) { return adult ? "CoopPuppet_Adult" : "CoopPuppet_Child"; }

// Rule (b): 'actor' is the LAST name of today's chain for an age (nothing falls back from it by refusals): the plain
// puppet CoopPuppet_<Age> or its quiet copy CoopPuppet_<Age>Quiet, or Link's real Player CoopNative_<Age> (which keeps
// retrying), each also as its _NoLift / _Carry / _Pvp twin. Its age, or none for every other name (a colour, _Green, a
// character, a character's real Player: those fall back first, exactly as before). 'timeouts': CoopNative_<Age> falls
// back to the puppet after its own timeouts (kNativeTimeouts), so for timeouts only the puppet names are last.
inline std::optional<bool> LastNameAge(std::string_view actor, bool timeouts = false) {
    for (const std::string_view tail : {std::string_view("_Pvp"), std::string_view("_NoLift"), std::string_view("_Carry")}) {
        if (actor.size() > tail.size() && actor.substr(actor.size() - tail.size()) == tail) {
            actor.remove_suffix(tail.size());
        }
    }
    for (const bool adult : {false, true}) {
        const std::string plain = PlainFor(adult);
        if (actor == plain || actor == plain + "Quiet") return adult;
        if (!timeouts && actor == (adult ? "CoopNative_Adult" : "CoopNative_Child")) return adult;
    }
    return std::nullopt;
}

// What shows a remote player in this game, in the order Decide asks for them (section 4.4).
enum class Body : std::uint8_t { native, puppet, standin, name_only };

inline const char* Name(Body b) {
    switch (b) {
    case Body::native: return "native";
    case Body::puppet: return "puppet";
    case Body::standin: return "stand-in";
    case Body::name_only: return "name tag only";
    }
    return "?";
}

// The body an actor name is: none (empty) = the name tag only; the stand-in; a real Player copy (the pack's
// CoopNative_<Age>*, or the game's Player_<Age>); every other name is a pack puppet.
inline Body BodyOf(std::string_view actor) {
    if (actor.empty()) return Body::name_only;
    if (IsStandIn(actor)) return Body::standin;
    if (actor.rfind("CoopNative_", 0) == 0 || actor == "Player_Child" || actor == "Player_Adult") return Body::native;
    return Body::puppet;
}

// A pack body of that age (rule (b): "CoopPuppet_<Age>*" or "CoopNative_<Age>*"); taken once, rung 3 is closed.
inline bool IsPackBodyOf(std::string_view actor, bool adult) {
    const std::string_view age = adult ? "Adult" : "Child";
    for (const std::string_view base : {std::string_view("CoopPuppet_"), std::string_view("CoopNative_")}) {
        if (actor.size() >= base.size() + age.size() && actor.substr(0, base.size()) == base &&
            actor.substr(base.size(), age.size()) == age) {
            return true;
        }
    }
    return false;
}

// Section 4.4's numbers.
inline constexpr int kPlainRefused = 6;       // rule (b): the player's refused streak at the chain's last name
inline constexpr int kPlainTimeouts = 2;      // rule (b): that last name timed out this often in a row
inline constexpr int kStandInRefused = 6;     // rung 4: the stand-in of an age refused this often in a row
inline constexpr int kStandInTimeouts = 2;    // rung 4: or timed out this often in a row
inline constexpr int kPlainRefusedAgain = 2;  // phase 2: a reason (b) decision re-asked at a scene change

// The test switch LICHII_COOP_STANDIN: "1" on (everyone a stand-in), "0" off (never), anything else unset.
enum class Switch : std::uint8_t { unset, on, off };
inline Switch SwitchOf(const char* v) {
    if (v == nullptr) return Switch::unset;
    const std::string_view s(v);
    return s == "1" ? Switch::on : s == "0" ? Switch::off : Switch::unset;
}
inline Switch SwitchFromEnv() { return SwitchOf(std::getenv("LICHII_COOP_STANDIN")); }

// One remote player's case at a create (section 4.4's inputs).
struct In {
    Switch sw = Switch::unset;
    bool rules = false;          // rules (a) and (b): phase 1 (phase 0: only the switch)
    bool adult = false;
    bool pack_missing = false;   // !HasPack() or PackMissingWhy() not empty
    std::string missing_why;     // PackMissingWhy() (Lichii: "")
    bool plain_taken = false;    // a pack body of this age was taken in this run (rung 3 closed)
    bool last_name = false;      // the name asked now is the last name of today's chain
    int refused_streak = 0;      // the player's refused_streak_ (not zeroed by today's fallbacks)
    int last_timeouts = 0;       // that last name's create timeouts in a row
    int standin_refused = 0;     // this age's stand-in refusals in a row
    int standin_timeouts = 0;    // this age's stand-in timeouts in a row
    // Phase 2 (decided again): a reason (b) decision re-asked at a scene change (Age::again), and the last name's
    // refusals since that re-ask (kPlainRefusedAgain of them put the stand-in back).
    bool again = false;
    int again_refused = 0;
};

struct Out {
    Body body = Body::puppet;    // puppet: today's rungs 1 and 2 (the real Player or the pack puppet), unchanged
    std::string why;             // the log line's reason (section 4.4's list); empty for today's rungs
};

// The one order: 1 native, 2 pack puppet (today's rules: Body::puppet), 3 stand-in, 4 the name tag only.
inline Out Decide(const In& in) {
    if (in.sw == Switch::off) return {};
    std::string why;
    if (in.sw == Switch::on) {
        why = "test switch";
    } else if (!in.rules) {
        return {};
    } else if (in.plain_taken) {
        return {Body::puppet, PlainFor(in.adult) + " made: the pack works"};
    } else if (in.pack_missing) {
        why = "no puppet pack (" + in.missing_why + ")";  // (reason (a) is never asked again in this run: phase 2)
    } else if (in.again) {
        return {Body::puppet, PlainFor(in.adult) + " asked again after a scene change"};  // phase 2: reason (b) re-asked
    } else if (in.last_name && in.refused_streak >= kPlainRefused && in.again_refused >= kPlainRefusedAgain) {
        why = PlainFor(in.adult) + " refused " + std::to_string(kPlainRefusedAgain) + "x again after a scene change";
    } else if (in.last_name && in.refused_streak >= kPlainRefused) {
        why = PlainFor(in.adult) + " refused " + std::to_string(kPlainRefused) + "x, never made";
    } else if (in.last_name && in.last_timeouts >= kPlainTimeouts) {
        why = PlainFor(in.adult) + " timed out " + std::to_string(kPlainTimeouts) + "x, never made";
    } else {
        return {};
    }
    if (in.standin_refused >= kStandInRefused) {
        return {Body::name_only, ActorFor(in.adult) + " refused " + std::to_string(kStandInRefused) + "x"};
    }
    if (in.standin_timeouts >= kStandInTimeouts) {
        return {Body::name_only, ActorFor(in.adult) + " timed out " + std::to_string(kStandInTimeouts) + "x"};
    }
    return {Body::standin, why};
}

// One age's stand-in counts in this run (the Director's; any refusal or timeout of another name leaves them).
struct Age {
    bool plain_taken = false;   // a pack body of this age was taken (IsPackBodyOf)
    int refused = 0;            // stand-in refusals in a row (a create that answered zeroes it)
    int timeouts = 0;           // stand-in timeouts in a row (a spawn zeroes it)
    // Rule (b), phase 1: the player's refused streak at the latest refusal of this age's LAST name (LastNameAge), and
    // that last name's create timeouts in a row. Kept once they open rung 3 (Opened): the decision stands this run.
    int last_streak = 0;
    int last_timeouts = 0;
    // Phase 2 (section 4.4 "Decided again"): a reason (b) decision re-asks the plain puppet at the first create after
    // every scene change ('again'); kPlainRefusedAgain refusals of the last name since then put the stand-in back, a
    // timeout of it at once (a guess of the builder: the create already waited kCreateTimeoutMs). Reason (a) (no pack
    // at start) never re-asks: Decide answers it before 'again' (the table is fixed for the run).
    bool again = false;
    int again_refused = 0;
    bool Ended() const { return refused >= kStandInRefused || timeouts >= kStandInTimeouts; }
    bool Opened() const { return last_streak >= kPlainRefused || last_timeouts >= kPlainTimeouts; }
    // A refusal of the last name with the player's streak (not zeroed by today's fallbacks) after it.
    void LastRefused(int streak) {
        if (!Opened()) {
            last_streak = streak;
        } else if (again && ++again_refused >= kPlainRefusedAgain) {
            again = false;
        }
    }
    void LastTimedOut() {
        if (!Opened()) {
            ++last_timeouts;
        } else {
            again = false;
        }
    }
    // A new scene: a standing reason (b) decision is asked again (true: it was). Nothing while rung 3 is closed.
    bool SceneChanged() {
        if (plain_taken || !Opened()) return false;
        again = true;
        again_refused = 0;
        return true;
    }
    // A pack body of this age was taken: rung 3 closed for the run and the age's stand-in state cleared. True when a
    // stand-in decision (reason (b)) stood until now: the "made: the pack works" line.
    bool Taken() {
        const bool cleared = !plain_taken && Opened();
        plain_taken = true;
        last_streak = last_timeouts = 0;
        again = false;
        again_refused = 0;
        return cleared;
    }
};

// The visible bits of actor+0x4ac (ExecuteModelSetVisible's 0x800000 with the shown bit 0x10000: coop_puppet.h).
inline constexpr std::uint32_t kDrawnBits = 0x800000u | 0x10000u;
inline constexpr float kMovedM = 0.01f;       // a place read back this far from ours: moved by the game
inline constexpr float kTurnedBy = 0.01f;     // a rotation element read back this far from ours: turned by the game
inline constexpr std::uint64_t kLineMs = 10000;
inline constexpr std::uint64_t kMinuteMs = 60000;

// Phase 0's probe (section 6, step 4): per player, what the game did to the stand-in between our frames. "By the
// game" = the value read back at the start of our frame differs from what we wrote the frame before.
class Meter {
public:
    using Vec3 = std::array<float, 3>;
    using Mat3 = std::array<float, 9>;
    // A stand-in create was asked (the count per minute stays across actors: N5's remake loop).
    void Created(std::uint64_t now_ms) {
        creates_.push_back(now_ms);
        Trim(now_ms);
        wrote_at_.reset();
        wrote_turn_.reset();
        shown_ = false;
        bits_.reset();
        menu_slot_ = -1;
    }
    // This frame's read-back, before our writes ('bits': actor+0x4ac).
    void Read(const std::optional<Vec3>& at, const std::optional<Mat3>& turn, std::optional<std::uint32_t> bits) {
        if (at && wrote_at_) {
            const float d = std::hypot((*at)[0] - (*wrote_at_)[0], (*at)[1] - (*wrote_at_)[1], (*at)[2] - (*wrote_at_)[2]);
            if (d > kMovedM) ++moved_;
        }
        if (turn && wrote_turn_) {
            float most = 0.0f;
            for (std::size_t i = 0; i < turn->size(); ++i) most = std::fmax(most, std::fabs((*turn)[i] - (*wrote_turn_)[i]));
            if (most > kTurnedBy) ++turned_;
        }
        if (bits) {
            // Hidden by the game: drawn last frame, wanted shown, not drawn now (we never write these bits).
            if (shown_ && bits_ && ((*bits_ & kDrawnBits) == kDrawnBits) && ((*bits & kDrawnBits) != kDrawnBits)) {
                ++hidden_;
            }
            bits_ = bits;
        }
    }
    // What we wrote this frame ('shown' false for a park: no hide is counted against it).
    void Wrote(const Vec3& at, const std::optional<Mat3>& turn, bool shown) {
        wrote_at_ = at;
        wrote_turn_ = turn;
        shown_ = shown;
    }
    // N3: the pause menu's model actors held our stand-in in slot 's' (kept for this actor); -1 none seen.
    void InMenu(int s) {
        if (menu_slot_ < 0) menu_slot_ = s;
    }
    void MenuKnown() { menu_known_ = true; }
    bool Due(std::uint64_t now_ms) {
        if (next_line_ms_ != 0 && now_ms < next_line_ms_) return false;
        next_line_ms_ = now_ms + kLineMs;
        return true;
    }
    int CreatesPerMinute(std::uint64_t now_ms) {
        Trim(now_ms);
        return static_cast<int>(creates_.size());
    }
    // standin: P<n> <actor> state <s> drawn bits <hex> hidden by the game x<c> turned by the game x<c> moved by the
    // game x<c> creates per minute <n> alive after load: <yes|no|-> in menu list: <no|slot s|n/a>
    std::string Line(unsigned number, std::string_view actor, std::optional<std::uint32_t> state,
                     std::optional<bool> alive_after_load, std::uint64_t now_ms) {
        char bits[16];
        std::snprintf(bits, sizeof bits, "%x", bits_.value_or(0));
        const std::string menu = !menu_known_ ? "n/a" : menu_slot_ < 0 ? "no" : "slot " + std::to_string(menu_slot_);
        return "standin: P" + std::to_string(number) + " " + std::string(actor) + " state " +
               (state ? std::to_string(*state) : std::string("-")) + " drawn bits " + (bits_ ? bits : "-") +
               " hidden by the game x" + std::to_string(hidden_) + " turned by the game x" + std::to_string(turned_) +
               " moved by the game x" + std::to_string(moved_) + " creates per minute " +
               std::to_string(CreatesPerMinute(now_ms)) + " alive after load: " +
               (alive_after_load ? (*alive_after_load ? "yes" : "no") : "-") + " in menu list: " + menu;
    }
    std::uint32_t hidden() const { return hidden_; }
    std::uint32_t turned() const { return turned_; }
    std::uint32_t moved() const { return moved_; }

private:
    void Trim(std::uint64_t now_ms) {
        while (!creates_.empty() && now_ms >= creates_.front() && now_ms - creates_.front() >= kMinuteMs) {
            creates_.pop_front();
        }
    }
    std::deque<std::uint64_t> creates_;
    std::optional<Vec3> wrote_at_;
    std::optional<Mat3> wrote_turn_;
    bool shown_ = false;
    std::optional<std::uint32_t> bits_;
    std::uint32_t hidden_ = 0, turned_ = 0, moved_ = 0;
    int menu_slot_ = -1;
    bool menu_known_ = false;
    std::uint64_t next_line_ms_ = 0;
};

}  // namespace CoopStandIn
