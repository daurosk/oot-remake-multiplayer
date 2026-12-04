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

#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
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

// Frames the live list must read her (and our Link be ready) before the ask: a queued String64Array element reads so
// before the game's applier wrote the saved copy (as coop::host::OcarinaEquip::kSettleFrames).
inline constexpr int kSettleFrames = 30;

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
    void Frame(bool owned_live, bool ready) {
        std::lock_guard lock(mutex_);
        seen_ = (wanted_ && owned_live && ready) ? seen_ + 1 : 0;
    }
    bool Waiting() const {
        std::lock_guard lock(mutex_);
        return wanted_;
    }
    // The calc thread (CoopSvc caller): `after_call` false starts a frame; `result` is the last call's x0.
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t main) {
        std::lock_guard lock(mutex_);
        if (!after_call) {
            next_ = Next::none;
            if (!wanted_ || seen_ < kSettleFrames || main == 0) {
                return std::nullopt;
            }
            std::uint64_t got = 0, system = 0;
            if (!guest.Read(main + kGameSystemGot, &got, sizeof got) || got == 0 ||
                !guest.Read(got, &system, sizeof system) || system == 0) {
                return std::nullopt;  // no game system yet: a later frame
            }
            CoopPuppet::Call c;
            c.function = main + kOwnedHorseMgr;
            c.x[0] = system;
            next_ = Next::manager;
            return c;
        }
        const Next done = next_;
        next_ = Next::none;
        if (done == Next::create) {
            Spend("asked the game's horse manager for her, as an area load does (she comes to Epona's Song here now)");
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
    enum class Next { none, manager, create };
    void Spend(const char* why) {
        wanted_ = false;
        seen_ = 0;
        notes_.push_back(std::string("Epona registered by co-op in this area: ") + why + " (row 294)");
    }

    mutable std::mutex mutex_;
    bool wanted_ = false;
    int seen_ = 0;
    Next next_ = Next::none;
    std::vector<std::string> notes_;
};

inline Asker& TheAsker() {
    static Asker asker;
    return asker;
}

}  // namespace CoopHorseCall
