// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage: our screens' run lifetime (reports/design-rogue-levelup.md section 2 SCREEN LIFETIME; phase P0).
// Our rows (tools/puppet_pack/rogue_ui.py) have NO LifetimeGroup, so the game never makes them by itself; this file
// makes one when the mode needs it and unloads it again, through the game's own calls (the ones patch 0087 uses), on
// the game's thread (coop_hookshot.cpp NativeStep). With the mode off nothing here is called: 0 bytes of the screens'
// heap (StaticScreenHeap).
//
// Read from main 1.1.1 (build e0f3ccfaf50065ae; the kit's .longshot_exefs/main, capstone, 2026-12-13):
//  - make = main+0x3bc7230 (manager, name hash): ldr x0,[x0,#0xf0]; mov w1,w1; mov w2,wzr; b main+0x9c1670 (the
//    screens' make: maker, hash, w2). w2 = 0, as the game's own load node SeqOneShotLoadScreen (main+0x9c15c0) calls
//    the make: main+0x9c1630 mov w2,wzr; main+0x9c1640 bl main+0x9c1670 (after its slot test main+0x9c1624).
//  - unload = main+0x3bc7240 (manager, name hash): ldr x0,[x0,#0xf0]; mov w1,w1; mov w2,wzr; b main+0xe44720 (the
//    screens' unload: maker, hash, 0, as SeqOneShotUnloadScreen calls it; patch 0087's).
//  - the manager: [[main+0x4c80968]] (a GOT slot -> the global -> the manager; CoopUiHeap::kUiScreensSlot, and the load
//    node's main+0x9c1628..0x9c1638 reads it the same way).
//  - the name hash: MurmurHash3 x86_32, seed 0 (docs/hookshot.md "Loading screen kept"; patch 0087's hashes).
//  - closed (safe to unload): u8 [screen+0x1a6] 0 and s8 [screen+0x1a5] not above 0 (patch 0087's test, from
//    SeqSelectorScreenOpenCloseState main+0x33036a0). An open one is shut (vtable slot 6) and unloaded a later step.
// Every word above is read and compared before the first call (Words); another build or another word: nothing is
// called, the screen counts as not made.
//
// After a make the slot may fill a few steps later (the game's own ExecuteWaitLoadScreen waits for it), so the screen
// is looked for once per step (ScreenByVtable's walk of the manager's table: made = a live screen of the banner's class
// whose layout has our own pane) for up to kMakeWaitMs; then 'rogue: screen <name> not made' and what was made is
// unloaded. After an unload every pointer to the screen is dropped the same step.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_native_ui.h"

namespace CoopRogueScreens {

namespace addr {
inline constexpr std::uint64_t kMake = 0x3bc7230;       // (manager, hash): the screens' make with w2 0
inline constexpr std::uint64_t kUnload = 0x3bc7240;     // (manager, hash): the screens' unload with w2 0
inline constexpr std::uint64_t kManagerSlot = 0x4c80968;   // main+: GOT slot -> the global -> the manager
inline constexpr std::uint64_t kScreenState = 0x1a6;    // u8: 0 closed
inline constexpr std::uint64_t kScreenPending = 0x1a5;  // s8: a pending open above 0
inline constexpr std::array<std::pair<std::uint64_t, std::uint32_t>, 12> kWords{{
    {0x3bc7230, 0xf9407800},   // ldr x0, [x0, #0xf0]: the maker
    {0x3bc7234, 0x2a0103e1},   // mov w1, w1
    {0x3bc7238, 0x2a1f03e2},   // mov w2, wzr
    {0x3bc723c, 0x1737e90d},   // b main+0x9c1670: the make
    {0x3bc7240, 0xf9407800},   // ldr x0, [x0, #0xf0]
    {0x3bc7244, 0x2a0103e1},   // mov w1, w1
    {0x3bc7248, 0x2a1f03e2},   // mov w2, wzr
    {0x3bc724c, 0x1749f535},   // b main+0xe44720: the unload
    {0x9c1670, 0xd503237f},    // pacibsp: the make's entry (patch 0087's word)
    {0xe44720, 0xd503237f},    // pacibsp: the unload's entry (patch 0087's word)
    {0x9c1630, 0x2a1f03e2},    // mov w2, wzr: the game's own load node's w2
    {0x9c1640, 0x9400000c},    // bl main+0x9c1670: ... and its make call
}};
}  // namespace addr

inline constexpr std::uint64_t kMakeWaitMs = 3000;
inline constexpr std::string_view kBuild = "e0f3ccfaf50065ae";

// MurmurHash3 x86_32 of `name` with seed 0 (the game's screen name hash).
std::uint32_t NameHash(std::string_view name);

enum class State : std::uint8_t { none, making, made, closing, failed };

// One screen's lifetime. The game's thread only.
class Lifetime {
public:
    // `screen`: the row's name ("CoopRoguePick_00"); `pane`: a pane only our layout has (how it is found again).
    Lifetime(std::string screen, std::string pane) : screen_(std::move(screen)), pane_(std::move(pane)) {}

    // Each frame step: `want` the screen made now. `build` the game's build id (hex). Returns the state after.
    State Step(CoopNativeUi::Game& game, bool want, std::string_view build, std::uint64_t now_ms);
    State Now() const { return state_; }
    // The live screen while made (0 otherwise); every pointer of ours is dropped at an unload. One found before the
    // last load or title is not it (kept-screen-close-0153: freed there, perhaps another at its address): 0 until Step
    // has found it again.
    std::uint64_t Screen() const {
        return state_ == State::made && found_gen_ == CoopNativeUi::PlayUiGeneration() ? screen_ptr_ : 0;
    }
    // Log lines ("rogue: screen CoopRoguePick_00 made after 2 steps (33 ms)"), taken once.
    std::vector<std::string> TakeLines() { return std::exchange(lines_, {}); }
    // True once after each make found or unload done: the module reads the screens' heap then (its heap line).
    bool TakeHeapAsk() { return std::exchange(heap_ask_, false); }
    std::uint64_t Calls() const { return calls_; }   // make + unload calls so far (a test's view)

private:
    bool Ready(CoopNativeUi::Game& game, std::string_view build);
    std::uint64_t Manager(CoopNativeUi::Game& game);
    std::uint64_t Find(CoopNativeUi::Game& game);
    bool Closed(CoopNativeUi::Game& game, std::uint64_t screen);
    void Unload(CoopNativeUi::Game& game, const char* why);
    void Say(std::string line) { if (lines_.size() < 64) lines_.push_back("rogue: screen " + screen_ + " " + line); }

    std::string screen_, pane_;
    State state_ = State::none;
    std::uint64_t name_block_ = 0;    // our pane's name in guest memory (the finder's argument)
    std::uint64_t screen_ptr_ = 0;
    std::uint64_t found_gen_ = 0;     // CoopNativeUi::PlayUiGeneration when screen_ptr_ was looked for (Find)
    std::uint64_t asked_ms_ = 0;
    int steps_ = 0;
    int ready_ = 0;                   // 0 not checked, 1 ok, -1 not this build
    bool heap_ask_ = false;
    bool shut_asked_ = false;         // closing: the close asked once
    std::uint64_t calls_ = 0;
    std::vector<std::string> lines_;
};

}  // namespace CoopRogueScreens
