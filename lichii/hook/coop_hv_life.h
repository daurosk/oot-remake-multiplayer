// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains (docs/heroes-villains.md "Possession"), the life a possessed enemy has. The difficulty makes an
// enemy last longer by shrinking the hits on its Life (CoopDifficulty::Kinds::Step); a form is struck by Heroes
// through PvP, which that step must leave alone, so the form's Life is given the enemy's life in force. A possessed
// enemy is then never weaker than the same enemy left alone. No game: the glue (MVP step 3, not built) calls these.
#pragma once

#include <algorithm>
#include <cstdint>

namespace CoopHvLife {

// `life` of the enemy's own units as the difficulty has it. `pct`: the life % in force on that enemy (the enemies',
// a boss's, or a folded enemy's).
inline std::int32_t InForce(std::int32_t life, std::uint16_t pct) {
    if (life <= 0) return 0;
    return static_cast<std::int32_t>((std::int64_t{life} * std::max<std::uint16_t>(pct, 1) + 99) / 100);
}

// The form's Life at a take: the enemy's life in force, plus the host's bonus (a share of its max life in force).
inline std::int32_t FormLife(std::int32_t life, std::int32_t max_life, std::uint16_t bonus_pct, std::uint16_t pct) {
    const std::int64_t bonus = std::int64_t{InForce(max_life, pct)} * bonus_pct / 100;
    return std::max<std::int32_t>(static_cast<std::int32_t>(InForce(life, pct) + bonus), 1);
}

// The real enemy's own Life when it is let go with `form_left` in the form: the bonus is spent first, at most its
// life at the take, at least 1.
inline std::int32_t BackLife(std::int32_t form_left, std::int32_t take_life, std::uint16_t pct) {
    const std::int64_t left = std::clamp(form_left, 0, InForce(take_life, pct));
    const std::int64_t own = (left * 100 + std::max<std::uint16_t>(pct, 1) - 1) / std::max<std::uint16_t>(pct, 1);
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(own, 1, std::max(take_life, 1)));
}

}  // namespace CoopHvLife
