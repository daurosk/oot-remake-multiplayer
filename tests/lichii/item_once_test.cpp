// Tests for fix-rewards-items-off-0144 (lichii/hook/coop_item_once.h): with LICHII_COOP_ITEMS=0 the Bools that
// mark an item given once for the group (row 272's rewards, a scrub's sale, a one-time gift, a shop's shelf) are not
// shared, so one player's prize is not marked "given" in another game that never got the item.
#include <doctest/doctest.h>

#include <map>
#include <optional>
#include <vector>

#include "coop_item_once.h"
#include "coop/host/flag_watcher.hpp"
#include "coop/host/game_items.hpp"
#include "coop/protocol/codec.hpp"

namespace host = coop::host;
namespace proto = coop::protocol;

namespace {

constexpr std::uint32_t kOther = 0x4b640f7e;  // DodongoCavern_Room02_EventFinish: a flags-file flag
constexpr std::uint32_t kAnju = 0x7a7961c3;   // MiniGame_CatchCucco_IsCompleted: Anju's bottle

class Game : public host::FlagStore {
public:
    std::map<host::FlagKey, proto::FlagEntry> values;
    void set(host::FlagKey key, std::uint32_t v) { values[key] = {key, proto::FlagKind::boolean, v}; }
    std::optional<proto::FlagEntry> read(host::FlagKey key) override {
        const auto it = values.find(key);
        if (it == values.end()) return std::nullopt;
        return it->second;
    }
    bool write(const proto::FlagEntry& e) override {
        if (!values.contains(e.key)) return false;
        values[e.key] = e;
        return true;
    }
};

std::vector<proto::FlagEntry> Sent(const std::vector<host::Outgoing>& out) {
    std::vector<proto::FlagEntry> all;
    for (const auto& o : out) {
        proto::Message m;
        if (proto::decode(o.bytes, m) != proto::Error::none) continue;
        if (const auto* s = std::get_if<proto::FlagSet>(&m)) all.insert(all.end(), s->flags.begin(), s->flags.end());
        if (const auto* s = std::get_if<proto::FlagState>(&m)) all.insert(all.end(), s->flags.begin(), s->flags.end());
    }
    return all;
}

bool Has(const std::vector<proto::FlagEntry>& sent, host::FlagKey key) {
    for (const auto& e : sent) {
        if (e.key == key) return true;
    }
    return false;
}

// The list a session with LICHII_COOP_ITEMS=0 and a flags file shares: no item flag (coop_flags.cpp LoadShared).
host::SharedFlags ItemsOffList() { return host::SharedFlags({host::FlagKey(kOther, std::uint16_t{0})}); }

// As the hook's Begin does: the reward Bools only when the gate says so.
void Begin(host::FlagWatcher& w, const CoopItemOnce::Gate& gate) {
    if (gate.rewards) CoopItemOnce::ShareRewards(w, gate.scrub_sale);
}

// A wins Anju's bottle; what B's game holds after the host's answer.
std::uint32_t AnjuInB(const CoopItemOnce::Gate& gate, bool* a_sent) {
    const host::FlagKey key(kAnju, std::uint16_t{0});
    Game a;
    Game b;
    a.set(key, 0);
    b.set(key, 0);
    host::FlagWatcher wa(ItemsOffList(), host::FlagRole::player);
    host::FlagWatcher wb(ItemsOffList(), host::FlagRole::player);
    Begin(wa, gate);
    Begin(wb, gate);
    wa.frame(a);
    wb.frame(b);
    a.set(key, 1);  // A's Anju gives the bottle and sets her Bool
    const auto sent = Sent(wa.frame(a));
    *a_sent = Has(sent, key);
    // The host's answer (or another player's join snapshot with items on): the Bool at 1, to everyone.
    const proto::FlagState state{1, {proto::FlagEntry{key, proto::FlagKind::boolean, 1}}};
    wb.receive(proto::Message{state});
    wb.frame(b);
    return b.values[key].value;
}

}  // namespace

TEST_CASE("item once: LICHII_COOP_ITEMS=0 turns off every once-for-the-group switch, items on is as before") {
    const auto off = CoopItemOnce::For("0", true, true, true);
    CHECK_FALSE(off.items);
    CHECK_FALSE(off.rewards);
    CHECK_FALSE(off.scrub_sale);
    CHECK_FALSE(off.gifts);
    CHECK_FALSE(off.shop_sale);
    for (const char* env : {"", "1"}) {  // unset, or anything but 0: items shared
        const auto on = CoopItemOnce::For(env, true, true, true);
        CHECK(on.items);
        CHECK(on.rewards);
        CHECK(on.scrub_sale);
        CHECK(on.gifts);
        CHECK(on.shop_sale);
    }
    // Items on: the own switches still decide (LICHII_COOP_SCRUB_SALE=0, LICHII_COOP_SHOP_SALE=0, no shops).
    const auto own = CoopItemOnce::For("", false, true, false);
    CHECK(own.rewards);
    CHECK_FALSE(own.scrub_sale);
    CHECK(own.gifts);
    CHECK_FALSE(own.shop_sale);
    CHECK_FALSE(CoopItemOnce::For("", true, false, true).gifts);
    CHECK_FALSE(CoopItemOnce::For("", true, false, true).shop_sale);
}

TEST_CASE("item once: items off, A's won prize is not sent and not marked given in B's game") {
    bool a_sent = true;
    CHECK(AnjuInB(CoopItemOnce::For("0", true, true, false), &a_sent) == 0);
    CHECK_FALSE(a_sent);
}

TEST_CASE("item once: items on, the reward Bool is shared once for the group as before (row 272)") {
    bool a_sent = false;
    CHECK(AnjuInB(CoopItemOnce::For("", true, true, false), &a_sent) == 1);
    CHECK(a_sent);
}

TEST_CASE("item once: the old start (rewards shared whenever flags are) marked items-off B's prize given") {
    // What coop_hook.cpp did before the fix: ShareRewards on every sharing session, LICHII_COOP_ITEMS ignored.
    CoopItemOnce::Gate old = CoopItemOnce::For("0", true, true, false);
    old.rewards = true;
    bool a_sent = false;
    CHECK(AnjuInB(old, &a_sent) == 1);  // the bug: B never got the bottle, yet Anju says it was given
    CHECK(a_sent);
}

// fix-items-off-pickups-0144: chests, one-time pickups and Gold Skulltulas with items off.
namespace {

constexpr std::uint32_t kChestOpened = 0x5f6cc5c9;  // SpiritTemple_Room17_TBox_Open: a chest's opened Bool

// The start list as the merges make it (flags file + CoopDungeon + CoopChests), then, with items off, the item keys
// taken off as the hook's Begin does; what B's chest holds after A opened it and the host's answer came.
std::uint32_t ChestInB(bool items, bool* a_sent, bool* progress_sent) {
    const host::FlagKey chest(kChestOpened, std::uint16_t{0});
    const host::FlagKey progress(kOther, std::uint16_t{0});
    std::optional<host::SharedFlags> list = host::SharedFlags({progress, chest});
    if (!items) {
        const std::vector<host::FlagKey> own{chest};
        CHECK(CoopItemOnce::Unshare(list, own) == 1);
    }
    Game a;
    Game b;
    for (Game* g : {&a, &b}) {
        g->set(chest, 0);
        g->set(progress, 0);
    }
    host::FlagWatcher wa(*list, host::FlagRole::player);
    host::FlagWatcher wb(*list, host::FlagRole::player);
    wa.frame(a);
    wb.frame(b);
    a.set(chest, 1);     // A opens the chest
    a.set(progress, 1);  // and finishes a room: progress, shared either way
    const auto sent = Sent(wa.frame(a));
    *a_sent = Has(sent, chest);
    *progress_sent = Has(sent, progress);
    const proto::FlagState state{1, {proto::FlagEntry{chest, proto::FlagKind::boolean, 1}}};
    wb.receive(proto::Message{state});
    wb.frame(b);
    return b.values[chest].value;
}

}  // namespace

TEST_CASE("item once: items off, a chest A opened is still closed in B's game, progress still shared") {
    bool a_sent = true, progress_sent = false;
    CHECK(ChestInB(false, &a_sent, &progress_sent) == 0);
    CHECK_FALSE(a_sent);
    CHECK(progress_sent);
}

TEST_CASE("item once: items on, a chest A opened is opened for everyone as before") {
    bool a_sent = false, progress_sent = false;
    CHECK(ChestInB(true, &a_sent, &progress_sent) == 1);
    CHECK(a_sent);
    CHECK(progress_sent);
}

TEST_CASE("item once: which placed keys hand out an item (kept per game with items off)") {
    for (const char* a : {"Obj_TBox_A", "Obj_TBox_A_01_NoBake", "Obj_TBox_GlassTruth_A", "Enemy_Skulltula_Gold",
                          "Obj_Heart", "Obj_Heart_Container", "Obj_Heart_InWater", "Obj_Rupee_Green"}) {
        CHECK(CoopItemOnce::GivesItem(a));
    }
    for (const char* a : {"Obj_RupeeToken_Silver", "Obj_silverRupeeCounter", "Obj_EnemyCounter_A", "WallCrack",
                          "Obj_BrokenRock_A", "Land_Kokiri_HidingHoleCover_A", "Enemy_Anubis", "Obj_RedIce_A"}) {
        CHECK_FALSE(CoopItemOnce::GivesItem(a));
    }
    std::optional<host::SharedFlags> none;
    const std::vector<host::FlagKey> keys{host::FlagKey(kChestOpened, std::uint16_t{0})};
    CHECK(CoopItemOnce::Unshare(none, keys) == 0);  // no list: nothing shared, nothing to take off
}
