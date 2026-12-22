// SPDX-License-Identifier: GPL-3.0-or-later
// Heroes vs Villains step 3 (docs/heroes-villains.md "Possession"): the pure part of the possession glue
// (coop_heroes_villains_game.cpp). What a POSSESS_STATE means for our game, the messages the Villain's game sends
// and who killed our form.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "coop/protocol/messages/player.hpp"
#include "coop/protocol/messages/modes.hpp"
#include "coop_form_anchor.h"

namespace CoopHvPossess {

namespace proto = coop::protocol;

// What a POSSESS_STATE asks of our game.
enum class Act : std::uint8_t {
    none,         // nothing for us
    take,         // ours, possessed: hide the enemy and start the form at its place
    refused,      // ours, refused: no take (the touch waits again)
    end,          // ours, released or died by the server (leash, round end ...): end the form, put the enemy back
    hide_copy,    // another player's, possessed: our copy of the enemy hidden
    show_copy,    // another player's, released: our copy back (the owner's place follows by the object sync)
    dead_copy,    // another player's, died: our copy back too; its death comes by the object sync
    stale,        // ours, possessed, but not what we wait for (it came after our ask's timeout): released at once
};

// A POSSESS_STATE's reason in words, for the log and the Villain's chat line (lane NEXT2-114: "reason 3" said nothing).
inline const char* ReasonText(proto::PossessReason r) {
    switch (r) {
    case proto::PossessReason::none: return "none";
    case proto::PossessReason::not_villain: return "not a Villain";
    case proto::PossessReason::mode_off: return "mode off";
    case proto::PossessReason::cooldown: return "wait after the last take";
    case proto::PossessReason::kind: return "not a kind a Villain takes";
    case proto::PossessReason::boss_or_group: return "a boss or a group's enemy";
    case proto::PossessReason::taken: return "taken already";
    case proto::PossessReason::dead_or_gone: return "dead or gone";
    case proto::PossessReason::range: return "out of reach";
    case proto::PossessReason::event_or_boss_room: return "an event, a boss room or out of bounds";
    case proto::PossessReason::leash: return "too far from the take place";
    case proto::PossessReason::lives_spent: return "no life left";
    case proto::PossessReason::near_hero: return "too near a Hero";
    case proto::PossessReason::engaged: return "in a fight";
    case proto::PossessReason::forced: return "the game made it leave";
    case proto::PossessReason::no_malice: return "not enough Malice";
    }
    return "unknown";
}

// The Villain's chat line for a refused take: the enemy, the reason in words, and the wait left if there is one.
inline std::string RefusedLine(const std::string& enemy, proto::PossessReason r, std::uint16_t cooldown_tenths) {
    std::string line = "Not taken: " + enemy + " (" + ReasonText(r);
    if (cooldown_tenths > 0) {
        line += ", " + std::to_string(cooldown_tenths / 10) + "." + std::to_string(cooldown_tenths % 10) + " s left";
    }
    return line + ")";
}

// `self` 0: not in a session (nothing). `asked`: the id of our open POSSESS_ASK, `taken`: the id of our possession.
inline Act ActFor(const proto::PossessState& m, std::uint8_t self, const std::optional<proto::ObjectId>& asked,
                  const std::optional<proto::ObjectId>& taken) {
    if (self == 0) return Act::none;
    if (m.player_number == self) {
        switch (m.status) {
        case proto::PossessStatus::possessed:
            if (taken && *taken == m.id) return Act::none;  // (our own release turned down after a hit: still in)
            return asked && *asked == m.id ? Act::take : Act::stale;
        case proto::PossessStatus::refused:
            return asked && *asked == m.id ? Act::refused : Act::none;
        case proto::PossessStatus::released:
        case proto::PossessStatus::died:
            return taken && *taken == m.id ? Act::end : Act::none;
        }
        return Act::none;
    }
    switch (m.status) {
    case proto::PossessStatus::possessed: return Act::hide_copy;
    case proto::PossessStatus::released: return Act::show_copy;
    case proto::PossessStatus::died: return Act::dead_copy;
    case proto::PossessStatus::refused: return Act::none;
    }
    return Act::none;
}

// Our copy of another player's possessed enemy is shown again once that possession ended (`ended`) or once we are
// out of the session (`self` 0: no one tells us its end any more).
inline bool ShowCopy(bool ended, std::uint8_t self) {
    return ended || self == 0;
}

inline proto::PossessAsk Ask(const proto::ObjectId& id, std::string kind, const std::array<float, 3>& at,
                             std::int32_t life) {
    proto::PossessAsk m;
    m.id = id;
    m.kind = std::move(kind);
    m.at = {at[0], at[1], at[2]};
    m.life = static_cast<std::uint16_t>(life < 0 ? 0 : life > 0xffff ? 0xffff : life);
    return m;
}

// Where the taken enemy goes back to (`held`: the place kept so far, first the place it was taken at). Once the form
// has been on, our Link is carried on the form's place: that is it. Before (the form asked, not on yet, or never on:
// Enemy forms off), our Link is still the spirit, flying or sunk under the floor by B: the enemy stays where it was
// taken. fix-hv-sink (lane NEXT2-114): the form never started, and the put-back moved a plain Moblin to the sinking
// spirit's place, under the floor, on both games.
inline std::array<float, 3> FormPlace(const std::array<float, 3>& held, const std::optional<std::array<float, 3>>& link,
                                      bool form_seen) {
    return form_seen && link ? *link : held;
}

// The Villain's end: died (`killer`: the last Hero to hit the form within kKillerMs; 0 nobody, the server also clears
// a killer that is not a Hero) or released. A release by the player's own press (`by_press`: the forms button) is
// reason none, which the server holds 3 s after a hit; every other release (a door, a loading zone, an event, the
// enemy gone, the form never made) is reason forced, taken at once. So is a press that gave the enemy a lower life back
// (`life_back`, bonus life L1): the server reads that fall on the enemy it still holds as a fresh hit and would hold
// the leave 3 s, the enemy hidden for the others meanwhile. The press itself already waited (HoldPress, the same 3 s).
inline proto::PossessState Ended(const proto::ObjectId& id, bool died, std::uint8_t killer, bool by_press,
                                 bool life_back = false) {
    proto::PossessState m;
    m.id = id;
    m.status = died ? proto::PossessStatus::died : proto::PossessStatus::released;
    m.reason = died || (by_press && !life_back) ? proto::PossessReason::none : proto::PossessReason::forced;
    m.killer = died ? killer : 0;
    return m;
}

// Who struck our form last. A hit older than kKillerMs is no one's kill (a fall, a hazard).
class LastHit {
public:
    static constexpr std::uint64_t kKillerMs = 5000;
    void Note(std::uint8_t player, std::uint64_t now_ms) {
        player_ = player;
        at_ms_ = now_ms;
    }
    std::uint8_t Killer(std::uint64_t now_ms) const {
        return player_ != 0 && now_ms - at_ms_ <= kKillerMs ? player_ : 0;
    }
    void Reset() { player_ = 0; }

private:
    std::uint8_t player_ = 0;
    std::uint64_t at_ms_ = 0;
};

// Our release while the server keeps us in (its answer "possessed" after a hit): asked again this often.
inline constexpr std::uint64_t kReleaseAgainMs = 1000;
// No answer to our release this long: the possession is taken as over here.
inline constexpr std::uint64_t kReleaseWaitMs = 5000;

// fix-form-floor: our possessed enemy, hidden, is carried onto our Link's place inside the form (coop_heroes_villains_
// game.cpp Possessing). Its entity bodies stayed on: the enemy's are on the Character layer, the form's own layer, so
// the two bodies pushed each other every physics step (coop_form_anchor.h, why our Link's bodies go off under a form),
// and each carry put it back inside: the form sank into the floor and could not walk. While carried, its entity
// bodies leave the layers the form and our hidden Link are on (as our Link's do, CoopFormAnchor::EntityOff; the ground
// and every other layer kept), every frame (the game may write a mask back); at the end the kept masks go back before
// the enemy is put back.
inline constexpr std::uint64_t kCarriedOffBits =
    CoopFormAnchor::addr::LinkOffBits(CoopFormAnchor::addr::kFormPressesSwitches);

class CarriedBodies {
public:
    // `carried`: the form is on (the enemy inside it); false: the end. `now`: the enemy's entity bodies read now.
    // The layer-mask setter calls to make this frame.
    std::vector<CoopFormAnchor::EntityOff::Set> Step(bool carried,
                                                     const std::vector<CoopFormAnchor::EntityOff::Body>& now) {
        return carried ? off_.Off(now) : off_.Back(now);
    }
    // Masks still kept: give them back (Step false) before the put-back.
    bool Kept() const { return off_.Kept() != 0; }
    // The enemy is gone: nothing to give back.
    void Reset() {
        off_.Reset();
        chain_.clear();
        back_ = false;
    }

    // The frame's setter calls as a chain, one call per game call (the frame's call cap can cut it short). Begin
    // builds it (Step); a back chain cut short last frame is resumed instead: Back cleared the kept masks when it was
    // built, so rebuilding finds nothing and the bodies not yet called would stay off the layers for good. Returns
    // the calls now pending.
    std::size_t Begin(bool carried, const std::vector<CoopFormAnchor::EntityOff::Body>& now) {
        if (!BackPending()) {
            const auto calls = Step(carried, now);
            chain_.assign(calls.begin(), calls.end());
            back_ = !carried;
        }
        return chain_.size();
    }
    // The call to make next, none when the chain is done. It leaves the chain until Done (the call is made).
    std::optional<CoopFormAnchor::EntityOff::Set> Next() const {
        if (chain_.empty()) return std::nullopt;
        return chain_.front();
    }
    // The call returned: it is made.
    void Done() {
        if (!chain_.empty()) chain_.pop_front();
    }
    // A give-back chain is cut short and has calls left.
    bool BackPending() const { return back_ && !chain_.empty(); }
    // The frame ended with the chain cut short: an Off chain is dropped (the next frame reads the bodies and asks
    // again), a Back chain stays for Begin to resume.
    void FrameCut() {
        if (!back_) chain_.clear();
    }

private:
    CoopFormAnchor::EntityOff off_{kCarriedOffBits};
    std::deque<CoopFormAnchor::EntityOff::Set> chain_;
    bool back_ = false;
};

// fix-hv-kinds-0143 (design-hv-villain-world-0143 V3): a Villain touching a live enemy it cannot take (no forms row, or a
// forms kind not in kHvKinds) gets the chat line "Not taken: <name> (not a kind a Villain takes)" (RefusedLine, the
// server's words for PossessReason::kind), once per actor per kUntakeableEveryMs. Touched within kUntakeableReachM of
// an enemy with no forms row (it has no museum radius).
inline constexpr std::uint64_t kUntakeableEveryMs = 5000;
inline constexpr float kUntakeableReachM = 1.0f;
class UntakeableNote {
public:
    // The actor is touched now: true when its line is due (said, then quiet for kUntakeableEveryMs).
    bool Due(std::uint64_t actor, std::uint64_t now_ms) {
        std::erase_if(said_, [now_ms](const std::pair<std::uint64_t, std::uint64_t>& s) {
            return now_ms - std::min(now_ms, s.second) >= kUntakeableEveryMs;
        });
        for (const auto& s : said_) {
            if (s.first == actor) return false;
        }
        said_.emplace_back(actor, now_ms);
        return true;
    }
    void Reset() { said_.clear(); }

private:
    std::vector<std::pair<std::uint64_t, std::uint64_t>> said_;  // (actor, said at)
};

// fix-hv-kinds-0143 line L1 (design-hv-villain-world-0143 V3 / V5): a possessed enemy's form held (stairs, a ledge): the
// stick asks a way on the ground and, over a window of kFormHeldMs, the form's place made less than kFormHeldMadeM of
// it. Said once until a window makes its way again or the ask turns (more than kFormHeldTurn, cosine). Log only.
inline constexpr std::uint64_t kFormHeldMs = 1500;
inline constexpr float kFormHeldMadeM = 0.4f;
inline constexpr float kFormHeldTurn = 0.9f;
struct FormHeldLine {
    std::uint64_t ms = 0;  // the window's length
    float made_m = 0.0f;   // the way made along the ask in it
};
class FormHeld {
public:
    // Each frame while our possession's form is live: its place and the stick's way on the ground (x, z; none: no
    // ask, or the stick is not ours this frame).
    std::optional<FormHeldLine> Step(std::uint64_t now_ms, const std::array<float, 3>& at,
                                     const std::optional<std::array<float, 2>>& ask) {
        const float len = ask ? std::hypot((*ask)[0], (*ask)[1]) : 0.0f;
        if (!ask || !(len > 0.01f) || !std::isfinite(at[0]) || !std::isfinite(at[2])) {
            Reset();
            return std::nullopt;
        }
        const std::array<float, 2> way{(*ask)[0] / len, (*ask)[1] / len};
        if (!from_ || way[0] * way_[0] + way[1] * way_[1] < kFormHeldTurn) {
            if (from_) said_ = false;  // (another way: a new question)
            from_ = at;
            way_ = way;
            since_ms_ = now_ms;
            return std::nullopt;
        }
        const std::uint64_t held = now_ms - std::min(now_ms, since_ms_);
        if (held < kFormHeldMs) return std::nullopt;
        const float made = (at[0] - (*from_)[0]) * way_[0] + (at[2] - (*from_)[2]) * way_[1];
        from_ = at;
        since_ms_ = now_ms;
        if (made >= kFormHeldMadeM) {
            said_ = false;
            return std::nullopt;
        }
        if (said_) return std::nullopt;
        said_ = true;
        return FormHeldLine{held, made};
    }
    void Reset() { from_.reset(), said_ = false; }

private:
    std::optional<std::array<float, 3>> from_;
    std::array<float, 2> way_{};
    std::uint64_t since_ms_ = 0;
    bool said_ = false;
};

}  // namespace CoopHvPossess
