// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-rogue-stun-burn-0145 B1 / B2: the flames of a burning enemy, as a picture only. The game's Burning condition
// (BadConditionType 0) that our rows start through CoopStatus' start request runs its timer, but nothing in it draws
// fire: the flames belong to the chemistry, and our request never sets an element alight (design F1-F4). So while the
// condition is on, the enemy's own Chemical_Fire effect plays with the two calls the chemistry itself uses (design F6,
// re-read in main.img for this build):
//   - start: 0x43fd50(xlink = [[actor + 0x270] + 0x68], &keyPointer, &handles, 2) at main+0x2ddc3f4, the key pointer
//     the address of the text "Chemical_Fire" (main+0x3dd9803 there), 2 = the ELink and the SLink key;
//   - stop:  0x605690(&handles, -1) at main+0x2ddc684.
// handles = 16 bytes, ELink at +0 and SLink at +8, each {s8 pool, s16 index at +2, u32 serial at +4}; empty = 0xff /
// 0xffff (0x43fe24, 0x6056b0-0x605718, 0x6057c0-0x6057f8). The stop compares the serial, so a stale handle (the effect
// ended, the actor gone) is ignored.
// The chemistry, the element and the enemy's settings are never written (no real fire: no grass, torches or Link lit,
// no second fire in another player's world, as coop_puppet_flame.h). Before the start the enemy's effect user is asked
// for the key (kSearchAsset: no key, e.g. Tektites, TorchSlug, Freezard: refused, said once per kind) and for a
// Chemical_Fire already playing (kFindPlaying: a real fire, left alone).
//
// Rule: a body listed here (B1: one WE set burning, StartCond type 0; B2: a copy StatusLooks started burning) whose
// Condition bit 0 is on wears the flame; it goes off when the bit goes off (why=ended), the actor goes (why=gone) or
// sharing ends (EndAll, why=all), or the enemy really catches fire while ours plays (RealFire, why=real: only the
// game's own flame stays, never two). At most kMaxBodies bodies; nothing listed = no read and no call (idle, solo too).
// No emulator code here: the game side (coop_burn_look_game.cpp) gives the facts and runs the calls.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopPuppet {
class Guest;
struct Call;
}  // namespace CoopPuppet

namespace CoopBurnLook {

namespace addr {
inline constexpr std::uint64_t kStart = 0x43fd50;          // (xlink, &keyPointer, &handles, 2): the chemistry's own start
inline constexpr std::uint64_t kStop = 0x605690;           // (&handles, -1): its own stop
inline constexpr std::uint64_t kFindPlaying = 0x37416c0;   // (user, &handle, key) -> bool (coop_puppet_flame.h)
inline constexpr std::uint64_t kSearchAsset = 0x43db00;    // (accessor, &asset, key) -> bool
// The chemistry's own flame (its update, 0x2ddc3b4-0x2ddc434): component [[actor + 0x270] + 0x198] (its actor at
// +0x18), handle at +0x88; event = [[kPoolBases] + 8 * pool] + [[kPoolStrides] + 8 * pool] * index, serial at +0x20.
inline constexpr std::uint64_t kPartsChemistry = 0x198, kChemActor = 0x18, kChemHandle = 0x88;
inline constexpr std::uint64_t kPoolBases = 0x4c7e260, kPoolStrides = 0x4c7e268, kEventSerial = 0x20;
}  // namespace addr

inline constexpr char kKey[] = "Chemical_Fire";

enum class Side : std::uint8_t { owner, copy };
enum class Why : std::uint8_t { ended, gone, all, real };
std::string_view SideName(Side s);
std::string_view WhyName(Why w);

// What the game side reads for a listed body (the calc thread, only while bodies are listed).
struct Facts {
    std::function<bool(std::uint64_t)> present;                    // the actor is still there (not being deleted)
    std::function<std::optional<bool>(std::uint64_t)> burning;    // its Condition bit 0 (none: unreadable)
    std::function<bool(std::uint64_t)> real_fire;                 // the chemistry's own flame plays on it (RealFire)
};
// The event a handle (its ELink or SLink half) names, 0 when it is empty or the event has ended. Reads only.
std::uint64_t LiveEvent(CoopPuppet::Guest& guest, std::uint64_t handle, std::uint64_t main_base);
// Whether the actor's chemistry has its own Chemical_Fire playing (its handle names a live event). Reads only.
bool RealFire(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint64_t main_base);
using Say = std::function<void(const std::string&)>;

class Look {
public:
    static constexpr std::size_t kMaxBodies = 8;
    static constexpr std::uint64_t kWaitMs = 1000;     // a listed body whose bit never comes on this long: dropped
    static constexpr std::size_t kCallsPerFrame = 8;   // game calls in one frame at most (the rest next frame)
    static constexpr std::size_t kMaxLines = 96;       // lines a session
    // Block layout (one block of the game's malloc, made at the first listed body; never freed, as the swap effect's).
    static constexpr std::uint64_t kText = 0x00;       // "Chemical_Fire", written once (the start may keep the pointer)
    static constexpr std::uint64_t kTextMax = 0x20;
    static constexpr std::uint64_t kKeyCell = 0x20;    // -> kText (the start's &keyPointer)
    static constexpr std::uint64_t kAsset = 0x28;      // the search's asset
    static constexpr std::uint64_t kFind = 0x30;       // the find's handle (16 bytes)
    static constexpr std::uint64_t kHandles = 0x40;    // 16 bytes per body slot
    static constexpr std::uint64_t kHandleSize = 0x10;
    static constexpr std::uint64_t kBlockSize = kHandles + kHandleSize * kMaxBodies;

    enum class Listed : std::uint8_t { ok, again, full, refused };
    // Any thread. 'name' is the actor's name (its kind: a refusal holds for the kind).
    Listed List(std::uint64_t actor, Side side, std::string name, std::uint64_t now_ms);
    // B2, the calc thread each frame: the copies StatusLooks wears burning now (actor, name). A body new in the set is
    // listed side=copy once; one that left it is forgotten here (the bit rule still stops its flame: the owner's end
    // is the game's heal request, which clears the bit).
    // Returns the new ones refused for room (kMaxBodies listed already).
    std::size_t Copies(const std::vector<std::pair<std::uint64_t, std::string>>& worn, std::uint64_t now_ms);
    // Sharing ended (side copy) or the run ended (side owner): every flame of that side stops at the next frame.
    void EndAll(Side side);
    bool Busy();
    std::size_t Bodies();
    std::uint64_t Block();
    // The caller's step (the calc thread's svc caller): the next game call, or none.
    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t now_ms, std::uint64_t main_base, const Facts& facts,
                                         const Say& say);

private:
    enum class Step : std::uint8_t { wait, search, find, start, on, stop };
    enum class Pending : std::uint8_t { none, malloc, search, find, start, stop };
    struct Body {
        std::uint64_t actor = 0;
        Side side = Side::owner;
        std::string name;
        Step step = Step::wait;
        std::size_t slot = 0;
        std::uint64_t listed_ms = 0;
        std::uint64_t on_ms = 0;
        Why why = Why::ended;
    };
    Listed ListLocked(std::uint64_t actor, Side side, std::string name, std::uint64_t now_ms);
    void Frame(std::uint64_t now_ms, const Facts& facts, const Say& say);
    std::optional<CoopPuppet::Call> CallFor(CoopPuppet::Guest& guest, Body& b, std::uint64_t main_base,
                                            const Say& say);
    void Line(const Say& say, const std::string& text);
    std::string Head(const Body& b) const;

    std::mutex mutex_;
    std::vector<Body> bodies_;
    std::set<std::uint64_t> copies_seen_;   // B2: the worn set of the last Copies
    std::set<std::string> refused_;   // kinds with no key, or whose start gave no flame handle (said once each)
    bool end_owner_ = false;
    bool end_copy_ = false;
    Pending pending_ = Pending::none;
    std::uint64_t pending_actor_ = 0;
    std::uint64_t block_ = 0;
    std::size_t calls_ = 0;
    std::size_t lines_ = 0;
};
Look& TheLook();

}  // namespace CoopBurnLook
