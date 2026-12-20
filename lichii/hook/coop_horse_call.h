// SPDX-License-Identifier: GPL-3.0-or-later
//
// Row 294 family (ideas-study item 5, B #212): Epona given by co-op in the middle of an area answers Epona's Song
// there, not only after the next area load.
//
// Read from the game's code (build e0f3ccfa, dump/main.plain; docs/flags.md "Epona's Song and the game's horse
// manager"):
// - The song's flow (Dm_SY_Ocarina_EponaSong) calls her only when QueryOwnedHorseHasOwnedHorse (run main+0x2a8c540)
//   says yes: the OwnedHorseMgr's method main+0x329f870, true when the manager links a live horse actor at +0x70 and
//   bit 0x400 of its state word +0x2a0 is clear.
// - The manager gets that horse only by making her: on every area load (Sequence/OnLoadBancParam.module.ainb:
//   SeqOneShotInitializeOwnedHorseMgr, run main+0x32d5b00) it calls main+0x329c010(mgr, 0, flag, place) when the save's
//   OwnedHorseList has a horse (main+0x329ced0). main+0x329c010 asks nothing when a live horse is linked already;
//   else main+0x329c160 -> main+0x32a2280 reads OwnedHorseList.ActorName (main+0x329c200) and asks the actor system to
//   make her (main+0x372a70) at `place`, a 3x4 matrix whose first float NaN means "her saved place" (main+0x32a22d8 ->
//   main+0x32a2460); it sets bit 0x100 of +0x2a0 (0x500 with flag). The made horse links itself (main+0x329c7a0).
// - The game's own unlock does the same from the ranch's horse: ExecuteHorseCopyAndRegisterOwnedHorse (run
//   main+0x26fd8a0) -> main+0x329d500(mgr, horse) asks main+0x372a70 for a horse at that horse's place.
// - Every area unload resets the manager (Sequence/UnloadBanc.module.ainb: SeqOneShotTearDownOwnedHorseMgr, run
//   main+0x32eb530: +0x3d6 bit 0 cleared, main+0x329bee0 sets +0x2a0 to 1); the next load's build sets +0x3d6 again.
//
// Co-op's registration (coop_hook.cpp EnsureEpona: the shared Get_Epona end or the mend) writes the save's
// OwnedHorseList while an area runs. That area's build ran before her, so it asked for no horse, and the song finds
// none until the next area load. This asks the manager once, as the area load does: main+0x329c010(mgr, 0, 0, place
// = NaN "her saved place"), after the live list reads her, outside events, menus and loads, while our Link is an
// adult in play. Not asked when this area's build already asked (bit 0x100: then she is made or coming, and a second
// ask would make a second horse) or the manager is not built for this area (+0x3d6 bit 0 clear: the load's build will).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>
#include <string_view>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "coop_puppet.h"

namespace CoopHorseCall {

inline constexpr std::uint64_t kGameSystemGot = 0x4c7e178;  // main+: GOT -> the global holding the game system
                                                             // (main+0x2a8c550..0x2a8c55c, as coop_hookshot.cpp)
inline constexpr std::uint64_t kOwnedHorseMgr = 0xb3cc40;   // main+: (system) -> the OwnedHorseMgr, or 0 (subsystem
                                                             // 0x11 with its type check; main+0x2a8c560)
inline constexpr std::uint64_t kCreateFromSave = 0x329c010;  // main+: (mgr, 0, flag, place): the area load's ask
inline constexpr std::uint64_t kMgrPlace = 0x60;     // mgr+: a float the build sets to NaN and passes as the place's
                                                     // first word (main+0x32d5b84..0x32d5b98); NaN = her saved place
inline constexpr std::uint64_t kMgrState = 0x2a0;    // mgr+: u32; 0x100 = this area's build asked for the horse
inline constexpr std::uint32_t kStateAsked = 0x100;
inline constexpr std::uint64_t kMgrBuilt = 0x3d6;    // mgr+: u8; bit 0 = built for this area (main+0x32d5cb0)
inline constexpr std::uint64_t kMgrHorse = 0x70;     // mgr+: the horse link QueryOwnedHorseHasOwnedHorse reads
inline constexpr std::uint32_t kStateBlocked = 0x400;  // +0x2a0: the query says no while it is set
// design-epona-native-seat-0144 P1, read guard (c): the last-ridden link (OwnedHorseMgr+0xa0, set by main+0x329f0c0 via
// main+0x2bc440). With another player's horse copy live (the game's own Epona, coop_ride.h), the manager is read every
// kGuardEvery frames: +0x70 (owned, Epona's Song) or +0xa0 (last ridden) naming a copy is never expected (its brain is
// held, the game patch refuses the links): a note, and the copy is deleted (CoopRide::RefuseCopyHorse via TakeRefused).
inline constexpr std::uint64_t kMgrLastRidden = 0xa0;
inline constexpr int kGuardEvery = 30;

// Frames the live list must read her (and our Link be ready) before the ask: a queued String64Array element reads so
// before the game's applier wrote the saved copy (as coop::host::OcarinaEquip::kSettleFrames).
inline constexpr int kSettleFrames = 30;

// build-sync-epona-0144 P3, horse rescue. Our own Epona (won: OwnedHorseList) was on our actor list in this area and is
// not any more (gone from the world: she fell out of it or the game removed her) while our Link is an adult in play:
// after kRescueLostFrames the manager is asked for her as the area load asks (kCreateFromSave), but at a place
// kRescueBehindM behind our Link instead of her saved one: the place is the create's own {position, rotation 3x3}
// (the 3x4 the build passes; the actor holds the same two at +0x31c/+0x328, and requestCreateActorAsync's argument
// starts with them, docs/puppet.md), in a buffer from the game's malloc. Never while the manager still links a horse
// (its create would ask nothing: the game keeps her, asleep or far, and its own Epona's Song makes her near the
// caller, docs/flags.md), never twice for one loss (she must be on the list again first), at most kMaxRescues an area.
inline constexpr float kRescueBehindM = 4.0f;
inline constexpr int kRescueLostFrames = 120;   // 2 s of ready frames with her off the list
inline constexpr int kMaxRescues = 2;           // per area load
inline constexpr std::uint64_t kMalloc = 0x14c6c90;  // main+, as coop_puppet.h
inline constexpr std::uint64_t kPlaceBytes = 48;     // position (3 floats) + rotation (3x3, rows)
static_assert(kPlaceBytes == sizeof(std::array<float, 12>));

// Our Link's place, as the rescue puts her behind it.
struct LinkPlace {
    std::array<float, 3> position{};
    std::array<float, 9> rotation{1, 0, 0, 0, 1, 0, 0, 0, 1};
};

// Where a rescued horse goes: kRescueBehindM behind Link on the ground plane (against his forward, rows[2] and rows[8]
// as coop_rogue_effects.cpp), facing as he does. A Link with no readable forward: his own place's side, unturned.
inline std::array<float, 12> RescuePlace(const LinkPlace& link) {
    float fx = link.rotation[2], fz = link.rotation[8];
    const float len = std::sqrt(fx * fx + fz * fz);
    std::array<float, 12> out{};
    if (!std::isfinite(len) || len < 0.1f) {
        fx = 0.0f;
        fz = 1.0f;
    } else {
        fx /= len;
        fz /= len;
    }
    out[0] = link.position[0] - fx * kRescueBehindM;
    out[1] = link.position[1];
    out[2] = link.position[2] - fz * kRescueBehindM;
    for (std::size_t i = 0; i < 9; ++i) {
        out[3 + i] = link.rotation[i];
    }
    return out;
}

class Asker {
public:
    // Co-op registered her in this save while the game ran (EnsureEpona).
    void Want() {
        std::lock_guard lock(mutex_);
        wanted_ = true;
        seen_ = 0;
    }
    // Each frame: `owned_live` = the live OwnedHorseList reads her; `ready` = our Link an adult in play, no event,
    // menu, pause or load.
    // `list`: what the live list reads when it does not read her (for the probe's note).
    void Frame(bool owned_live, bool ready, std::string_view list = "has no Epona") {
        std::lock_guard lock(mutex_);
        seen_ = (wanted_ && owned_live && ready) ? seen_ + 1 : 0;
        // U14 (review C2): the probe settles on `ready` alone; at the settle frame a list without her ends it with
        // one note and no manager call (the likeliest "the song does nothing"), so it ends once per area either way.
        probe_seen_ = (probe_ && ready) ? probe_seen_ + 1 : 0;
        if (probe_ && probe_seen_ >= kSettleFrames && !owned_live) {
            probe_ = false;
            probe_seen_ = 0;
            notes_.push_back("Epona's Song in " + probe_scene_ + ": OwnedHorseList " + std::string(list) +
                             ": the song finds no horse here (U14)");
        }
    }
    bool Waiting() const {
        std::lock_guard lock(mutex_);
        return wanted_;
    }
    // P3 (rescue): a new area (its load builds the manager, and asks for her itself): nothing lost here yet.
    void NewArea() {
        std::lock_guard lock(mutex_);
        was_out_ = false;
        lost_frames_ = 0;
        rescue_ = false;
        rescues_ = 0;
    }
    // P3, each frame: `ready` as Frame's; `out`: our own Epona on our live actor list (CoopRide::OurEponaOut; none:
    // not known, or Epona not won here); `link`: our Link's place.
    void Watch(bool ready, std::optional<bool> out, const std::optional<LinkPlace>& link) {
        std::lock_guard lock(mutex_);
        if (out && *out) {
            was_out_ = true;  // she is here: a loss after this is one
            lost_frames_ = 0;
            rescue_ = false;  // (review-0144-o: back before the ask went out: nothing asked)
            return;
        }
        if (!ready) {
            rescue_ = false;  // (review-0144-o: a load, event, menu or child before the ask: never created then)
        }
        if (rescue_ || !ready || !out || !was_out_ || !link || rescues_ >= kMaxRescues) {
            lost_frames_ = 0;
            return;
        }
        if (++lost_frames_ >= kRescueLostFrames) {
            rescue_ = true;
            place_ = RescuePlace(*link);
        }
    }
    bool Rescuing() const {
        std::lock_guard lock(mutex_);
        return rescue_;
    }
    // Read guard: each frame, the horse copies live here (CoopRide::CopyHorseActors; empty: no read).
    void SetCopies(std::vector<std::uint64_t> copies) {
        std::lock_guard lock(mutex_);
        copies_ = std::move(copies);
        if (copies_.empty()) {
            guard_frames_ = 0;
        }
    }
    // The copies the manager linked since the last ask (to delete).
    std::vector<std::uint64_t> TakeRefused() {
        std::lock_guard lock(mutex_);
        return std::exchange(refused_, {});
    }
    // U14 (Discord 532: a player could not call Epona after leaving Kakariko; no log of theirs). Once per area
    // load, after the settle frames with the live list reading her and our Link an adult in play, the manager is
    // only read (no ask) and one note says whether Epona's Song can find her there: the manager built, its area
    // build's ask (0x100), the query's block (0x400) and the horse link (+0x70), as QueryOwnedHorseHasOwnedHorse
    // reads them. A diagnosis line: it changes nothing.
    void Probe(std::string scene) {
        std::lock_guard lock(mutex_);
        probe_ = true;
        probe_seen_ = 0;
        probe_scene_ = std::move(scene);
    }
    bool Probing() const {
        std::lock_guard lock(mutex_);
        return probe_;
    }
    // The calc thread (CoopSvc caller): `after_call` false starts a frame; `result` is the last call's x0.
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t main) {
        std::lock_guard lock(mutex_);
        if (!after_call) {
            next_ = Next::none;
            if (main != main_) {
                main_ = main;
                place_buf_ = 0;  // a new game: its heap is new
            }
            const bool ask = wanted_ && seen_ >= kSettleFrames;
            const bool look = !ask && probe_ && probe_seen_ >= kSettleFrames;
            if (!ask && !look && rescue_ && main != 0 && place_buf_ == 0) {
                CoopPuppet::Call c;  // P3: the place's buffer, once a game
                c.function = main + kMalloc;
                c.x[0] = kPlaceBytes;
                next_ = Next::alloc;
                return c;
            }
            const bool rescue = !ask && !look && rescue_;
            const bool guard = !ask && !look && !rescue && !copies_.empty() && ++guard_frames_ >= kGuardEvery;
            if ((!ask && !look && !rescue && !guard) || main == 0) {
                return std::nullopt;
            }
            if (guard) {
                guard_frames_ = 0;
            }
            std::uint64_t got = 0, system = 0;
            if (!guest.Read(main + kGameSystemGot, &got, sizeof got) || got == 0 ||
                !guest.Read(got, &system, sizeof system) || system == 0) {
                return std::nullopt;  // no game system yet: a later frame
            }
            CoopPuppet::Call c;
            c.function = main + kOwnedHorseMgr;
            c.x[0] = system;
            next_ = ask ? Next::manager : look ? Next::probe : rescue ? Next::rescue_manager : Next::guard;
            return c;
        }
        const Next done = next_;
        next_ = Next::none;
        if (done == Next::alloc) {
            place_buf_ = result;
            if (result == 0) {
                rescue_ = false;
                rescues_ = kMaxRescues;
                notes_.push_back("our Epona is gone from this area: no buffer for her place from the game (not asked)");
            }
            return std::nullopt;
        }
        if (done == Next::rescued) {
            rescue_ = false;
            was_out_ = false;  // she must be on the list again before another
            lost_frames_ = 0;
            ++rescues_;
            char line[200];
            std::snprintf(line, sizeof line,
                          "our Epona was gone from this area: asked the game's horse manager for her %.0f m behind "
                          "Link at %.1f %.1f %.1f (rescue %d of %d here)",
                          double(kRescueBehindM), double(place_[0]), double(place_[1]), double(place_[2]), rescues_,
                          kMaxRescues);
            notes_.push_back(line);
            return std::nullopt;
        }
        if (done == Next::rescue_manager) {
            return Rescue(guest, result, main);
        }
        if (done == Next::guard) {
            Guard(guest, result);
            return std::nullopt;
        }
        if (done == Next::create) {
            Spend("asked the game's horse manager for her, as an area load does (she comes to Epona's Song here now)");
            return std::nullopt;
        }
        if (done == Next::probe) {
            Look(guest, result);
            return std::nullopt;
        }
        if (done != Next::manager) {
            return std::nullopt;
        }
        const std::uint64_t mgr = result;
        std::uint8_t built = 0;
        std::uint32_t state = 0;
        if (mgr == 0 || !guest.Read(mgr + kMgrBuilt, &built, sizeof built) ||
            !guest.Read(mgr + kMgrState, &state, sizeof state)) {
            seen_ = 0;  // no manager now: tried again after the settle frames
            return std::nullopt;
        }
        if ((built & 1) == 0) {
            seen_ = 0;  // not built for this area yet: its load's build makes her, or a later frame asks
            return std::nullopt;
        }
        if ((state & kStateAsked) != 0) {
            Spend("this area's build already asked the game's horse manager for her: not asked again");
            return std::nullopt;
        }
        const float nan = std::numeric_limits<float>::quiet_NaN();
        std::uint32_t word = 0;
        std::memcpy(&word, &nan, sizeof word);
        if (!guest.Write(mgr + kMgrPlace, &word, sizeof word)) {
            seen_ = 0;
            return std::nullopt;
        }
        CoopPuppet::Call c;
        c.function = main + kCreateFromSave;
        c.x[0] = mgr;
        c.x[1] = 0;
        c.x[2] = 0;
        c.x[3] = mgr + kMgrPlace;
        next_ = Next::create;
        return c;
    }
    std::vector<std::string> TakeNotes() {
        std::lock_guard lock(mutex_);
        std::vector<std::string> out;
        out.swap(notes_);
        return out;
    }

private:
    enum class Next { none, manager, create, probe, alloc, rescue_manager, rescued, guard };
    // Read guard (c): a horse copy linked at +0x70 or +0xa0 is refused (deleted by the ride module).
    void Guard(CoopPuppet::Guest& guest, std::uint64_t mgr) {
        if (mgr == 0) {
            return;
        }
        constexpr std::array<std::pair<std::uint64_t, const char*>, 2> kLinks{
            {{kMgrHorse, "owned (+0x70, Epona's Song)"}, {kMgrLastRidden, "last ridden (+0xa0)"}}};
        for (const auto& [at, what] : kLinks) {
            std::uint64_t horse = 0;
            if (!guest.Read(mgr + at, &horse, sizeof horse) || horse == 0 ||
                std::find(copies_.begin(), copies_.end(), horse) == copies_.end()) {
                continue;
            }
            if (std::find(refused_.begin(), refused_.end(), horse) == refused_.end()) {
                refused_.push_back(horse);
                char line[200];
                std::snprintf(line, sizeof line,
                              "the game's horse manager links another player's horse copy 0x%llx as %s: the copy is "
                              "deleted (read guard, never expected)",
                              static_cast<unsigned long long>(horse), what);
                notes_.push_back(line);
            }
        }
    }
    // P3: the manager read; asked only when it is built for this area and links no horse.
    std::optional<CoopPuppet::Call> Rescue(CoopPuppet::Guest& guest, std::uint64_t mgr, std::uint64_t main) {
        std::uint8_t built = 0;
        std::uint64_t horse = 0;
        if (!rescue_) {
            return std::nullopt;  // (review-0144-o: called off by Watch while the manager was asked)
        }
        if (mgr == 0 || place_buf_ == 0 || !guest.Read(mgr + kMgrBuilt, &built, sizeof built) ||
            !guest.Read(mgr + kMgrHorse, &horse, sizeof horse) || (built & 1) == 0) {
            return std::nullopt;  // no manager (or not built yet): a later frame
        }
        if (horse != 0) {
            rescue_ = false;
            was_out_ = false;
            lost_frames_ = 0;
            notes_.push_back("our Epona is off our actor list but the game's horse manager still links her (asleep or "
                             "far): not asked, the game keeps her and Epona's Song calls her");
            return std::nullopt;
        }
        if (!guest.Write(place_buf_, place_.data(), kPlaceBytes)) {
            return std::nullopt;
        }
        CoopPuppet::Call c;
        c.function = main + kCreateFromSave;
        c.x[0] = mgr;
        c.x[1] = 0;
        c.x[2] = 0;
        c.x[3] = place_buf_;
        next_ = Next::rescued;
        return c;
    }
    void Look(CoopPuppet::Guest& guest, std::uint64_t mgr) {
        probe_ = false;
        probe_seen_ = 0;
        std::uint8_t built = 0;
        std::uint32_t state = 0;
        std::uint64_t horse = 0;
        if (mgr == 0 || !guest.Read(mgr + kMgrBuilt, &built, sizeof built) ||
            !guest.Read(mgr + kMgrState, &state, sizeof state) || !guest.Read(mgr + kMgrHorse, &horse, sizeof horse)) {
            notes_.push_back("Epona's Song in " + probe_scene_ + ": no horse manager read (U14)");
            return;
        }
        const bool finds = (built & 1) != 0 && horse != 0 && (state & kStateBlocked) == 0;
        char line[256];
        std::snprintf(line, sizeof line,
                      "Epona's Song in %s: horse manager built %d, state 0x%x (area ask %d, call block %d), horse "
                      "link 0x%llx: the song %s (U14)",
                      probe_scene_.c_str(), built & 1, state, (state & kStateAsked) != 0 ? 1 : 0,
                      (state & kStateBlocked) != 0 ? 1 : 0, static_cast<unsigned long long>(horse),
                      finds ? "finds her here" : "finds no horse here");
        notes_.push_back(line);
    }
    void Spend(const char* why) {
        wanted_ = false;
        seen_ = 0;
        notes_.push_back(std::string("Epona registered by co-op in this area: ") + why + " (row 294)");
    }

    mutable std::mutex mutex_;
    bool wanted_ = false;
    int seen_ = 0;
    bool probe_ = false;
    int probe_seen_ = 0;
    std::string probe_scene_;
    Next next_ = Next::none;
    std::vector<std::string> notes_;
    // P3 (rescue)
    bool was_out_ = false;   // our Epona was on our list in this area
    int lost_frames_ = 0;    // ready frames since she left it
    bool rescue_ = false;    // asking
    int rescues_ = 0;        // asked in this area
    std::array<float, 12> place_{};
    std::uint64_t place_buf_ = 0;  // the game's malloc, once a game (main_)
    std::uint64_t main_ = 0;
    // design-epona-native-seat-0144 read guard (c)
    std::vector<std::uint64_t> copies_;
    std::vector<std::uint64_t> refused_;
    int guard_frames_ = 0;
};

inline Asker& TheAsker() {
    static Asker asker;
    return asker;
}

}  // namespace CoopHorseCall
