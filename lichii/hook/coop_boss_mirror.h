// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// design-150-darklink-mirror-0141 (row #150): Dark Link mirrors the Link of the game he runs in. Every game's copy
// runs its own AI, body, animation and place for the whole fight (CoopBossNative::Table: Entry::mirror), so each
// player meets their own Dark Link copying THEM; the object owner stays the one judge of his life (held life, hits
// sent whole) and his death releases every copy's held life (one death, one IsDeathEventPlay). Kill switch:
// LICHII_COOP_DARKLINK_MIRROR=0 (read once) = the code before: every copy plays the owner's mirror.
#include <string_view>

namespace CoopBossMirror {

inline constexpr std::string_view kBoss = "Enemy_MiddleBoss_DarkLink";

// The mirror boss's body or one of its parts (Enemy_MiddleBoss_DarkLink_EffectLocater).
constexpr bool MirrorsOwnLink(std::string_view name) {
    return name == kBoss || (name.size() > kBoss.size() && name.substr(0, kBoss.size()) == kBoss &&
                             name[kBoss.size()] == '_');
}

// LICHII_COOP_DARKLINK_MIRROR's text: on unless "0".
constexpr bool MirrorSwitch(std::string_view value) { return value != "0"; }

} // namespace CoopBossMirror
