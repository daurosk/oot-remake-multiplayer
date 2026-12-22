// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains (docs/heroes-villains.md "Possession"), the life a possessed enemy has. The difficulty makes an
// enemy last longer by shrinking the hits on its Life (CoopDifficulty::Kinds::Step); a form is struck by Heroes
// through PvP, which that step must leave alone, so the form's Life is given the enemy's life in force. A possessed
// enemy is then never weaker than the same enemy left alone. No game: coop_heroes_villains_game.cpp calls these.
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>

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

// A Life component's value and max words.
struct Pair {
    std::int32_t life = 0;
    std::int32_t max = 0;
    bool operator==(const Pair&) const = default;
};

// One possession's life (design-hv-open-options-0152 L1): the enemy's own numbers at the take, what the form is given
// for them and what the enemy gets back.
struct HandOver {
    Pair enemy;
    std::uint16_t bonus_pct = 0;  // the host's Bonus life
    std::uint16_t pct = 100;      // the life % the difficulty has on that enemy at the take

    // Its words as read (none: not read, or no live enemy's: the form then keeps its own actor's life, nothing back).
    static std::optional<HandOver> Of(Pair enemy, std::uint16_t bonus_pct, std::uint16_t pct) {
        if (enemy.life <= 0 || enemy.max <= 0) return std::nullopt;
        enemy.life = std::min(enemy.life, enemy.max);
        return HandOver{enemy, bonus_pct, pct};
    }
    Pair Form() const {
        return {FormLife(enemy.life, enemy.max, bonus_pct, pct), FormLife(enemy.max, enemy.max, bonus_pct, pct)};
    }
    // The enemy's life word to write when it is let go: `form_left` the form's last life (none: the form never held
    // the pair), `now` the enemy's word now. None: nothing to write (dead by now, or no change). Never a heal.
    std::optional<std::int32_t> Back(std::optional<std::int32_t> form_left, std::int32_t now) const {
        if (!form_left || now <= 0) return std::nullopt;
        const std::int32_t back = std::min(BackLife(*form_left, enemy.life, pct), now);
        if (back == now) return std::nullopt;
        return back;
    }
};

}  // namespace CoopHvLife
