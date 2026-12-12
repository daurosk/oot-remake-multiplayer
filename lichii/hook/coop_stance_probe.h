// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-battle-stance-per-player-0142 P0: a log-only probe of the game's "in battle" state, the one our Link's ready
// (battle) stance reads. It writes nothing, skips nothing and answers nothing. It runs only while the objects walk
// publishes (a session): in Solo nothing is read and nothing is said.
//
// Read from main (build e0f3ccfa), 2026-12-12:
// - The state is game-wide: a u32 at [[main+0x4e371e8] + 0x3c90], the +8 of a battle object at +0x3c88 of that
//   holder (the same holder through the slot main+0x4c7dda0). 1 = in battle.
// - Its setter is the battle object's own per-frame update, main+0x36d620 (str w8, [x19, #8] at main+0x36df20), called
//   from main+0x36d0e0 with the holder's +0x3c88. Cleared at the holder's reset (main+0xe96ef8) and constructor
//   (main+0x651a04).
// - It names its enemies: the update decides from an actor list the battle object keeps. An actor joins it by
//   main+0xd58160 (battle, actor; called from main+0xd58020, the actor's own step) and leaves it by main+0xbc3ec0.
//   The list is intrusive: head at +0x10 (holder +0x3c98), count at +0x20 (holder +0x3ca8), the node's offset in its
//   actor at +0x24 (s32, holder +0x3cac); a node is {next, prev}. A second list (node offset +0x3c, count +0x38) holds
//   actors with bits 6 at actor +0x52; the probe reads only the first.
// - Its readers (each tests == 1): main+0xbbca0 in main+0xbbc5c (the stance test: reached through main+0xbbc50 from
//   14 callers; the read the design names, its cmp at main+0xbbca4), main+0xbbb00 in main+0xbbae0 (3 callers:
//   main+0x7fbfe4, main+0xc04adc, main+0xc065c8), main+0x55ada4, main+0x767700, main+0x9e50c4 (sets bit 0x80 of the
//   actor's +0xa38 when in battle) and main+0x3354450. Which of them is the battle music is not known from the code.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace CoopStanceProbe {

namespace addr {
inline constexpr std::uint64_t kBattleHolder = 0x4e371e8;  // main+: a pointer to the holder of the battle object
inline constexpr std::uint64_t kBattleState = 0x3c90;      // holder+: u32 "in battle" (1 = set), read at main+0xbbca0
inline constexpr std::uint64_t kBattleListHead = 0x3c98;   // holder+: the first node of the battle object's actor list
inline constexpr std::uint64_t kBattleListCount = 0x3ca8;  // holder+: s32 count of that list
inline constexpr std::uint64_t kBattleNodeOffset = 0x3cac;  // holder+: s32, the node's offset inside its actor
inline constexpr std::uint64_t kStanceRead = 0xbbca0;      // main+: ldr w8, [x8, #0x3c90] in the stance test main+0xbbc5c
inline constexpr std::uint64_t kStanceTest = 0xbbca4;      // main+: cmp w8, #1 right after it
inline constexpr std::uint64_t kActorName = 0x260;         // char*
inline constexpr std::uint64_t kActorPosition = 0x31c;     // 3 x f32
}  // namespace addr

inline constexpr std::uint32_t kStanceReadWord = 0xb97c9108;  // ldr w8, [x8, #0x3c90]
inline constexpr std::uint32_t kStanceTestWord = 0x7100051f;  // cmp w8, #1
inline constexpr std::size_t kMaxListed = 32;               // nodes followed at most

// Guest memory; false: not read.
using Reader = std::function<bool(std::uint64_t address, void* out, std::size_t size)>;

// An enemy as the objects walk last saw it (coop_objects.cpp, its thread).
struct Fight {
    std::uint64_t actor = 0;
    std::string name;
    std::optional<bool> ours;            // Sync::Ours
    std::optional<std::uint8_t> owner;   // Sync::OwnerOf
    bool targeting_us = false;           // Sync::TargetingUs (the chase / wake rule's flag)
    bool boss = false;                   // IsBossOrPart
};

// One actor in the game's battle list, as read this look.
struct Listed {
    std::uint64_t actor = 0;
    std::string name;
    float distance = -1.0f;              // from our Link (-1: not read)
    const Fight* fight = nullptr;        // the walk's view of it (nullptr: not on the walk)
};

// What one look found.
struct Look {
    bool read = false;                   // the state was read
    bool ready = false;                  // "in battle" set
    std::int32_t count = 0;              // the list's own count
    std::vector<Listed> listed;
    // Set and every listed actor is on the walk as another player's copy, not targeting us and no boss: the case the
    // design is about (our Link in the ready stance for someone else's fight).
    bool others_only = false;
};

// The listed actor nearest our Link (the first listed when no distance was read); nullptr when none.
const Listed* Nearest(const Look& look);
// Whether a set state is held only by others' copies (Look::others_only): pure, for the test.
bool OthersOnly(const std::vector<Listed>& listed);
// "ready=1 nearest fighting <name> owner N targeting_us=0/1 ..." for one look.
std::string LookText(const Look& look);

// Reads the state and the list. link: our Link's actor (0: none known; distances then stay -1).
Look ReadLook(const Reader& read, std::uint64_t main_base, std::uint64_t link, const std::vector<Fight>& fights);

class Probe {
public:
    static constexpr std::uint64_t kLookMs = 100;
    static constexpr std::uint64_t kLineMs = 30'000;
    static constexpr std::uint64_t kFreshMs = 1'500;  // the walk's view is used this long (none: not in a session)

    // The walk's enemies this round (its thread). Empty when the session ends.
    void Publish(std::vector<Fight> fights, std::uint64_t now_ms);

    // The frame hook (the game's thread): while the walk's view is fresh (a session), checks the read site's words once,
    // then looks every kLookMs and gives one counted line every kLineMs when the state was seen set.
    void Frame(const Reader& read, std::uint64_t main_base, std::uint64_t link, std::uint64_t now_ms);

    std::vector<std::string> TakeLines();

    struct Counts {
        std::uint64_t looks = 0;
        std::uint64_t ready = 0;
        std::uint64_t others_only = 0;
        bool operator==(const Counts&) const = default;
    };
    Counts GetCounts() const;  // since the last line
    void Reset();

private:
    mutable std::mutex mutex_;
    std::vector<Fight> fights_;
    std::uint64_t published_ms_ = 0;
    std::optional<bool> site_ok_;        // the read site's words as kStanceReadWord / kStanceTestWord
    std::uint64_t looked_ms_ = 0;
    std::uint64_t line_ms_ = 0;
    Counts counts_{};
    std::string last_ready_;             // the last look with the state set
    std::string last_others_;            // the last look held only by others' copies
    std::vector<std::string> lines_;
};

Probe& TheProbe();

}  // namespace CoopStanceProbe
