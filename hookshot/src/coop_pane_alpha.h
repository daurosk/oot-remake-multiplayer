// SPDX-License-Identifier: GPL-3.0-or-later
// A pane of ours that stayed paler than it should be (the others' map arrows after a load: drawn at about 0.30 with
// their own alpha 1 and their parent at 1, until the menu's Map page was opened).
//
// The game keeps a pane's drawn alpha (+0x78: its own x its parent's) and works it out again only while the pane's
// dirty word (+0) has bit 5 (the alpha calc main+0x152c890). A pane of ours shown while the screen still fades in after
// a load gets the parent's alpha of that moment. Refresh looks at the result: paler than own x parent, the pane is
// marked by the game's own call for it (main+0x152d600: dirty bits 5 and 6, and the layout told), and the game's next
// calc works it and everything under it out again. No drawn value is written by us.
#pragma once

#include <cmath>
#include <cstdint>

namespace CoopPaneAlpha {

inline constexpr std::uint64_t kParent = 0x209690;    // main+: (pane) -> its parent pane, 0 none (as the alpha calc's)
inline constexpr std::uint64_t kMarkAgain = 0x152d600;   // main+: (pane): its alpha and matrix worked out again
inline constexpr std::uint64_t kOwn = 0x74, kDrawn = 0x78, kFlags = 0xa8;   // pane+: f32, f32, u32
inline constexpr std::uint32_t kShown = 1u << 0;      // flags: visible (the calc skips a hidden pane)
inline constexpr std::uint32_t kOwnUsed = 1u << 3;    // flags: own alpha folded into the drawn one
inline constexpr std::uint32_t kNoParent = 1u << 4;   // flags: the parent's alpha not taken
inline constexpr float kSlack = 0.004f;               // (one step of 255: not to be seen)

constexpr std::uint32_t Kind(std::uint32_t flags) { return (flags >> 22) & 0xfu; }
inline constexpr std::uint32_t kKindNoAlpha = 5;      // a parent of this kind is not multiplied by

// `game` is CoopNativeTags::Game or CoopNativeUi::Game, `main` its main's base. Call it each step for a pane that is
// to be seen; true: marked. A pane as bright as its own alpha costs no game call.
template <class Game>
bool Refresh(Game& game, std::uint64_t main, std::uint64_t pane) {
    std::uint32_t flags = 0;
    float own = 0.0f, drawn = 0.0f;
    if (pane == 0 || !game.Read(pane + kFlags, &flags, sizeof flags) || (flags & kShown) == 0 ||
        !game.Read(pane + kOwn, &own, sizeof own) || !game.Read(pane + kDrawn, &drawn, sizeof drawn)) {
        return false;
    }
    const float most = (flags & kOwnUsed) != 0 ? own : 1.0f;
    if (!std::isfinite(most) || !std::isfinite(drawn) || drawn >= most - kSlack || (flags & kNoParent) != 0) return false;
    const auto parent = game.Call(main + kParent, {pane, 0, 0, 0, 0});
    std::uint32_t parent_flags = 0;
    float over = 0.0f;
    if (!parent || *parent == 0 || !game.Read(*parent + kFlags, &parent_flags, sizeof parent_flags) ||
        !game.Read(*parent + kDrawn, &over, sizeof over)) {
        return false;
    }
    if (Kind(parent_flags) == kKindNoAlpha) over = 1.0f;
    if (!std::isfinite(over) || drawn >= most * over - kSlack) return false;
    return game.Call(main + kMarkAgain, {pane, 0, 0, 0, 0}).has_value();
}

}  // namespace CoopPaneAlpha
