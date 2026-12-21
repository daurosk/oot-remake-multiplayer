// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-trial-upgrade-aura-0144: the game call for one Keeper step (coop_rogue_aura.h Op), on any body's effect user
// (F4: find main+0x37416c0, search main+0x43db00, emit main+0x440630, kill main+0x7cc120), with its cells in a block
// of ours (coop_rogue_aura_body.h Cells). Our own Link (coop_rogue_aura_game.cpp) and every other player's body
// (coop_puppet.cpp) make the same calls.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "coop_link_sound.h"
#include "coop_puppet.h"
#include "coop_puppet_flame.h"
#include "coop_rogue_aura_body.h"

namespace CoopRogueAura {

// None when a cell cannot be written or the user's asset accessor cannot be read: the caller drops the op
// (Keeper::Dropped, asked again at the next check).
inline std::optional<CoopPuppet::Call> MakeCall(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t user,
                                                std::uint64_t block, const Cells& cells, const Op& op) {
    if (main == 0 || user == 0 || block == 0) {
        return std::nullopt;
    }
    CoopPuppet::Call c;
    const std::uint64_t handle = block + cells.handles + kCellsHandleSize * op.leaf;
    if (op.type == Op::Type::find || op.type == Op::Type::search) {
        std::array<char, kCellsTextMax + 1> text{};
        const std::string_view key = op.Key();
        std::copy_n(key.begin(), std::min(key.size(), kCellsTextMax), text.begin());
        if (!guest.Write(block + cells.text, text.data(), text.size())) {
            return std::nullopt;
        }
    }
    switch (op.type) {
    case Op::Type::find: {
        // As the AI nodes start theirs: u8 0xff, u16 0xffff at +2, the rest 0 (coop_puppet_flame.cpp).
        std::array<std::uint8_t, kCellsHandleSize> h{};
        h[0] = 0xff;
        h[2] = 0xff;
        h[3] = 0xff;
        if (!guest.Write(block + cells.find, h.data(), h.size())) {
            return std::nullopt;
        }
        c.function = main + CoopPuppetFlame::addr::kFindPlaying;
        c.x[0] = user;
        c.x[1] = block + cells.find;
        c.x[2] = block + cells.text;
        break;
    }
    case Op::Type::search: {
        std::uint64_t resource = 0, accessor = 0;
        const std::uint64_t zero = 0;
        if (!guest.Read(user + CoopLinkSound::addr::kUserResource, &resource, sizeof resource) || resource == 0 ||
            !guest.Read(resource + CoopLinkSound::addr::kResourceAccessor, &accessor, sizeof accessor) ||
            accessor == 0 || !guest.Write(block + cells.asset, &zero, sizeof zero)) {
            return std::nullopt;
        }
        c.function = main + CoopLinkSound::addr::kSearchAsset;
        c.x[0] = accessor;
        c.x[1] = block + cells.asset;
        c.x[2] = block + cells.text;
        break;
    }
    case Op::Type::emit: {
        const std::array<std::uint8_t, kCellsHandleSize> clean{};
        if (!guest.Write(handle, clean.data(), clean.size())) {
            return std::nullopt;
        }
        c.function = main + CoopLinkSound::addr::kEmit;
        c.x[0] = user;
        c.x[1] = block + cells.asset;
        c.x[2] = handle;
        c.x[3] = 0;
        break;
    }
    case Op::Type::kill:
        c.function = main + CoopPuppetFlame::addr::kKill;
        c.x[0] = handle;
        break;
    }
    return c;
}

}  // namespace CoopRogueAura
