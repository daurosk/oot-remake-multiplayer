#pragma once
// fix-rewards-items-off-0144: what marks an item "given once for the group" is shared only when the items are.
// With LICHII_COOP_ITEMS=0 the bags, bottles, wallets and heart pieces stay each player's own; sharing the Bool
// that says "this prize was given" then took the prize from everyone but the first winner (Anju's bottle, the
// galleries, a scrub's sale, a Great Fairy's gift). Items on: every switch is as it was.
// One decision for every site in coop_hook.cpp (the start merge, the watcher's pickups, the hold, the guard).
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "coop/host/flags.hpp"
#include "coop/host/game_items.hpp"
#include "coop/protocol/messages/flags.hpp"

namespace CoopItemOnce {

struct Gate {
    bool items = true;        // LICHII_COOP_ITEMS not 0: the item flags are shared
    bool rewards = true;      // row 272's once-per-save reward Bools (game_items.hpp rewards::)
    bool scrub_sale = true;   // a Business Scrub's one-time sale (coop_scrub_sale.h kSaleFlags)
    bool gifts = true;        // one-time gifts (coop_shop_sale.h kOnceGifts: Great Fairies, cows, ...)
    bool shop_sale = false;   // a randomizer seed's one-time shelves (sold counters)
};

// `items_env`: LICHII_COOP_ITEMS ("" when unset); the other switches as the hook reads them.
inline Gate For(std::string_view items_env, bool scrub_sale_on, bool shop_sale_on, bool seed_has_shops) {
    const bool items = items_env != "0";
    return Gate{items, items, items && scrub_sale_on, items && shop_sale_on, items && shop_sale_on && seed_has_shops};
}

// Row 272: the once-per-save reward Bools, given once for the group, each family guarded on its own. Only when
// Gate::rewards; `scrub_sale`: Gate::scrub_sale (C2-5: a scrub's bag tier is paid by its own sale Bool).
template <class Watcher>
void ShareRewards(Watcher& w, bool scrub_sale) {
    for (const auto family : coop::host::rewards::kFamilies) {
        std::vector<coop::protocol::FlagKey> sources = coop::host::rewards::sources(family);
        if (scrub_sale) {
            const auto sales = coop::host::rewards::sales(family);
            sources.insert(sources.end(), sales.begin(), sales.end());
        }
        w.guard_reward(coop::host::rewards::units(family), sources);
    }
    for (const auto& r : coop::host::rewards::kOther) {
        w.share_pickup_named(coop::protocol::FlagKey(r.hash, std::uint16_t{0}));
    }
}

// fix-items-off-pickups-0144: a placed thing whose one-time 64-bit key hands out an item (the dungeon and world key
// tables' actors): a chest, a Gold Skulltula, a heart piece or container, a rupee placed once. With items off each
// game keeps these. Not a silver rupee (Obj_RupeeToken_Silver: the room's puzzle), a cracked wall, a rock or a room's
// enemies: progress, shared either way.
inline bool GivesItem(std::string_view actor) {
    return actor.starts_with("Obj_TBox") || actor == "Enemy_Skulltula_Gold" || actor.starts_with("Obj_Heart") ||
           actor.starts_with("Obj_Rupee_");
}

// fix-items-off-pickups-0144: items off takes every key of `keys` (chests, one-time pickups, Gold Skulltulas) off the
// start's shared list, whichever merge or flags file put it there: a key not on the list is neither sent nor applied
// (FlagWatcher::takes), so one player's take no longer empties the others' chest or Skulltula. Returns how many went.
inline std::size_t Unshare(std::optional<coop::host::SharedFlags>& shared, std::span<const coop::host::FlagKey> keys) {
    if (!shared) return 0;
    std::size_t gone = 0;
    for (const auto& k : keys) gone += shared->remove(k) ? 1 : 0;
    return gone;
}

}  // namespace CoopItemOnce
