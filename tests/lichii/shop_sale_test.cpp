// Tests for the randomizer's one-time shop shelves shared between games (lichii/hook/coop_shop_sale.h).
#include <doctest/doctest.h>

#include <algorithm>
#include <map>
#include <optional>
#include <string>

#include "coop/host/flags.hpp"
#include "coop/host/game_items.hpp"
#include "coop_dungeon.h"
#include "coop_scrub_sale.h"
#include "coop_shop_sale.h"
#include "coop_story.h"

namespace {

namespace proto = coop::protocol;
using coop::host::FlagKey;

// OOTRR 0.7.3's own check (shelf/counters.rs): the Goron Shop's child slot 3 counter.
constexpr std::uint32_t kGoronChild3 = 0xe783dc08;
constexpr std::uint32_t kOther = 0x4b640f7e;  // DodongoCavern_Room02_EventFinish

class Ints : public coop::host::FlagStore {
public:
    std::map<std::uint32_t, std::int32_t> values;
    int writes = 0, exact = 0;
    std::optional<proto::FlagEntry> read(FlagKey key) override {
        const auto it = values.find(key.hash);
        if (it == values.end()) return std::nullopt;
        return proto::FlagEntry{key, proto::FlagKind::int32, static_cast<std::uint32_t>(it->second)};
    }
    bool write(const proto::FlagEntry& e) override {
        ++writes;
        values[e.key.hash] = static_cast<std::int32_t>(e.value);
        return true;
    }
    bool write_exact(const proto::FlagEntry& e) override {
        ++exact;
        values[e.key.hash] = static_cast<std::int32_t>(e.value);
        return true;
    }
};

proto::FlagEntry Count(std::uint32_t hash, std::int32_t v) {
    return {FlagKey(hash, 0), proto::FlagKind::int32, static_cast<std::uint32_t>(v)};
}

} // namespace

TEST_CASE("shop sale: the 96 sold counters, by OOTRR's names, and no other rule shares them") {
    CHECK(CoopShopSale::Counters().size() == 96);
    CHECK(proto::flag_hash(CoopShopSale::CounterName("Npc_Goron_011_Shop_Child", 3)) == kGoronChild3);
    CHECK(CoopShopSale::IsCounter(kGoronChild3));
    CHECK(CoopShopSale::IsCounter(proto::flag_hash("Shop_SoldNum.Npc_Kokiri_001_Shop_Child_ShortStock.7")));
    CHECK_FALSE(CoopShopSale::IsCounter(proto::flag_hash("Shop_SoldNum.Npc_Kokiri_001_Shop_Child.8")));
    CHECK_FALSE(CoopShopSale::IsCounter(kOther));
    const auto items = coop::host::item_shared_flags();
    for (const std::uint32_t h : CoopShopSale::Counters()) {
        CHECK_FALSE(items.contains(FlagKey(h, std::uint16_t{0})));  // one rule per flag
        CHECK_FALSE(CoopScrubSale::IsSaleFlag(h));
        CHECK(CoopStory::Find(h) == nullptr);
        for (const auto& d : CoopDungeon::Flags()) CHECK(d.hash != h);
    }
}

TEST_CASE("shop sale: merged into the shared list once") {
    std::optional<coop::host::SharedFlags> shared;
    CHECK(CoopShopSale::Merge(shared) == 96);
    CHECK(shared->contains(FlagKey(kGoronChild3, std::uint16_t{0})));
    CHECK(CoopShopSale::Merge(shared) == 0);
}

TEST_CASE("shop sale: a counter is kept at the highest value, all else passes") {
    Ints game;
    CoopShopSale::Store store(game);
    const FlagKey key(kGoronChild3, std::uint16_t{0});
    CHECK(store.is_max(key));
    CHECK_FALSE(store.is_max(FlagKey(kOther, std::uint16_t{0})));
    CHECK_FALSE(store.is_count(key));

    // Another player sold the slot out: our game takes it.
    game.values[kGoronChild3] = 0;
    CHECK(store.write(Count(kGoronChild3, 1)));
    CHECK(game.values[kGoronChild3] == 1);
    CHECK(game.writes == 1);
    // A lower or equal value (a daily reset in their game) is not written over ours.
    CHECK(store.write(Count(kGoronChild3, 0)));
    CHECK(store.write(Count(kGoronChild3, 1)));
    CHECK(game.values[kGoronChild3] == 1);
    CHECK(game.writes == 1);
    // The host's save load decides (exact).
    CHECK(store.write_exact(Count(kGoronChild3, 0)));
    CHECK(game.values[kGoronChild3] == 0);
    CHECK(game.exact == 1);
    // Not a counter: written as it comes.
    game.values[kOther] = 5;
    CHECK(store.write(Count(kOther, 2)));
    CHECK(game.values[kOther] == 2);
}

TEST_CASE("shop sale: another player's counter waits only while our Link is in an event") {
    CHECK(CoopShopSale::Waits(kGoronChild3, true));
    CHECK_FALSE(CoopShopSale::Waits(kGoronChild3, false));
    CHECK_FALSE(CoopShopSale::Waits(kOther, true));
}

TEST_CASE("shop sale: off until the randomizer says its seed has shops") {
    CHECK_FALSE(CoopShopSale::SeedHasShops());
    CoopShopSale::SetSeedHasShops(true);
    CHECK(CoopShopSale::SeedHasShops());
    CoopShopSale::SetSeedHasShops(false);
    CHECK_FALSE(CoopShopSale::SeedHasShops());
}

TEST_CASE("one-time gifts: each flag's name hashes to its listed hash, and no other list shares it") {
    CHECK(CoopShopSale::kOnceGifts.size() == 22);
    const auto items = coop::host::item_shared_flags();
    for (const auto& f : CoopShopSale::kOnceGifts) {
        CHECK(proto::flag_hash(std::string(f.name)) == f.hash);
        CHECK(CoopShopSale::FindGift(f.hash) == &f);
        CHECK_FALSE(CoopShopSale::IsCounter(f.hash));
        CHECK_FALSE(CoopScrubSale::IsSaleFlag(f.hash));
        CHECK_FALSE(items.contains(FlagKey(f.hash, std::uint16_t{0})));
        CHECK(CoopStory::Find(f.hash) == nullptr);  // one rule per flag: the pickup rule
        for (const auto& d : CoopDungeon::Flags()) CHECK(d.hash != f.hash);
    }
    CHECK_FALSE(CoopShopSale::IsGift(kOther));
    std::optional<coop::host::SharedFlags> shared;
    CHECK(CoopShopSale::MergeGifts(shared) == 22 + 20);  // (and the silver rupee counts)
    CHECK(CoopShopSale::MergeGifts(shared) == 0);
}

TEST_CASE("one-time gifts: OOTRR's cows and Medigoron, the frogs' payouts (row 237)") {
    using CoopShopSale::IsGift;
    for (const char* n : {"HavePlayedEvent.Dm_StaffCredit_0023", "HavePlayedEvent.Dm_StaffCredit_0024",
                          "HavePlayedEvent.Dm_StaffCredit_0025", "HavePlayedEvent.Dm_StaffCredit_0026",
                          "HavePlayedEvent.Dm_StaffCredit_0027", "HavePlayedEvent.Dm_StaffCredit_0028",
                          "HavePlayedEvent.Dm_StaffCredit_0029", "HavePlayedEvent.Dm_StaffCredit_0030",
                          "HaveTalked_Special.Npc_Goron_Medigoron_Adult_Talk_Event26",
                          "MiniGame_FrogTenors_ZeldaLullaby", "MiniGame_FrogTenors_EponaSong",
                          "MiniGame_FrogTenors_SariaSong", "MiniGame_FrogTenors_SunSong", "MiniGame_FrogTenors_TimeSong",
                          "MiniGame_FrogTenors_StormSong", "MiniGame_FrogTenors_InsectRepellent"}) {
        CHECK_MESSAGE(IsGift(proto::flag_hash(n)), n);
    }
    // Each game's own: the open bug game (each game's talk sets it once the six shared song Bools are 1), the payout
    // tier, the bug game's win count, and the credits' own scene.
    for (const char* n : {"MiniGame_FrogTenors_SongClear", "MiniGame_FrogTenors_GetCount",
                          "MiniGame_FrogTenors_InsectRepellent_Clearnumber", "HavePlayedEvent.Dm_StaffCredit_0000"}) {
        CHECK_FALSE_MESSAGE(IsGift(proto::flag_hash(n)), n);
    }
}

TEST_CASE("randomizer silver rupees: every count Bool is shared and never waits (audit-rando-coop-locations-0152)") {
    const auto items = coop::host::item_shared_flags();
    std::optional<coop::host::SharedFlags> shared;
    CoopShopSale::MergeGifts(shared);
    for (const auto& f : CoopShopSale::kSilverCounts) {
        CHECK_MESSAGE(proto::flag_hash(std::string(f.name)) == f.hash, f.name);
        CHECK(shared->contains(FlagKey(f.hash, std::uint16_t{0})));
        CHECK_FALSE(CoopShopSale::GiftWaits(f.hash, true));  // held, our own chest would set the same Bool again
        CHECK_FALSE(CoopShopSale::IsGift(f.hash));           // (not the cows' Dm_StaffCredit rows)
        CHECK_FALSE(items.contains(FlagKey(f.hash, std::uint16_t{0})));
        CHECK(CoopStory::Find(f.hash) == nullptr);
        for (const auto& d : CoopDungeon::Flags()) CHECK(d.hash != f.hash);
    }
    // What the fifth item sets is the dungeon list's.
    for (const char* n : {"InsideGanonCastle_Dungeon_Room03_SilverRupee", "InsideGanonCastle_Dungeon_Room14_SilverRupee",
                          "IceCavern_Room06_SilverRupeeGet", "IceCavern_Room06_Unlocked",
                          "BottomOfTheWell_Level_Room_09_A_SilverRupee_GetAll", "BottomOfTheWell_Level_Room_09_A_Clear",
                          "GerudoTrainingGround_Dungeon_Room02_SilverRupee"}) {
        const auto& all = CoopDungeon::Flags();
        CHECK_MESSAGE(std::any_of(std::begin(all), std::end(all),
                                  [&](const auto& d) { return d.hash == proto::flag_hash(n); }), n);
    }
}

TEST_CASE("seed prizes: hashes, one list each, shared only when merged (fix-rando-once-gifts-0152)") {
    const auto items = coop::host::item_shared_flags();
    std::optional<coop::host::SharedFlags> base;
    CoopShopSale::MergeGifts(base);
    for (const auto& f : CoopShopSale::kSeedGifts) {
        CHECK_MESSAGE(proto::flag_hash(std::string(f.name)) == f.hash, f.name);
        CHECK(CoopShopSale::IsSeedGift(f.hash));
        CHECK_FALSE(CoopShopSale::IsGift(f.hash));
        CHECK_FALSE(base->contains(FlagKey(f.hash, std::uint16_t{0})));  // the base game's list: unchanged
        CHECK_FALSE(items.contains(FlagKey(f.hash, std::uint16_t{0})));
        // The Skulltula House's two Bools are shared story flags in every game; a seed adds their wait.
        const bool house = f.hash == CoopShopSale::kSkullFatherHealed || f.hash == CoopShopSale::kSkullHouseClean;
        CHECK((CoopStory::Find(f.hash) != nullptr) == house);
        for (const auto& d : CoopDungeon::Flags()) CHECK(d.hash != f.hash);
    }
    CHECK(proto::flag_hash("MiniGame_Diving_Playing") == CoopShopSale::kDivingPlaying);
    CHECK(CoopShopSale::MergeSeedGifts(base) == CoopShopSale::kSeedGifts.size());
    CHECK(CoopShopSale::MergeSeedGifts(base) == 0);
    CHECK_FALSE(CoopShopSale::PlaysSeed());  // until the randomizer says so
}

TEST_CASE("seed prizes: each lands only where the game's own flow could have set it (fix-rando-once-gifts-0152)") {
    using namespace CoopShopSale;
    SeedGiftHere here{false, false, false, false, false, false};
    // Nothing runs: the diving game, the chest game and the shop's end land; the rest wait for what comes before.
    CHECK_FALSE(SeedGiftWaits(kDivingCleared, here));
    CHECK_FALSE(SeedGiftWaits(kTreasureCleared, here));
    CHECK_FALSE(SeedGiftWaits(kBottleCleared, here));
    CHECK(SeedGiftWaits(kBottleStarted, here));  // alone it would shut the shop on a player with no empty bottle
    CHECK(SeedGiftWaits(kBottleBugGone, here));
    CHECK(SeedGiftWaits(kSkullFatherHealed, here));
    CHECK(SeedGiftWaits(kSkullHouseClean, here));
    CHECK_FALSE(SeedGiftWaits(kOther, here));
    // The shop: open, then the bug gone, then started.
    here.bottle_cleared = true;
    CHECK_FALSE(SeedGiftWaits(kBottleBugGone, here));
    CHECK(SeedGiftWaits(kBottleStarted, here));
    here.bottle_bug_gone = true;
    CHECK_FALSE(SeedGiftWaits(kBottleStarted, here));
    // Our own tutorial runs: nothing lands in it.
    here.bottle_cleared = false;
    here.bottle_bug_gone = false;
    here.bottle_started = true;
    CHECK(SeedGiftWaits(kBottleCleared, here));
    // Our own round of the diving game keeps its target of 5.
    here.diving = true;
    CHECK(SeedGiftWaits(kDivingCleared, here));
    here.tokens_complete = true;
    CHECK_FALSE(SeedGiftWaits(kSkullFatherHealed, here));
    CHECK_FALSE(SeedGiftWaits(kSkullHouseClean, here));
    // In an event, or with nothing read (a load), all wait but the chest game's, which needs no other value.
    here.in_event = true;
    for (const auto& f : kSeedGifts) CHECK(SeedGiftWaits(f.hash, here));
    CHECK_FALSE(SeedGiftWaits(kOther, here));
    for (const auto& f : kSeedGifts) CHECK(SeedGiftWaits(f.hash, SeedGiftHere{}) == (f.hash != kTreasureCleared));
}

TEST_CASE("fairy gifts: another player's gift waits only while our Link is in an event") {
    CHECK(CoopShopSale::GiftWaits(0xbc9cec9b, true));
    CHECK_FALSE(CoopShopSale::GiftWaits(0xbc9cec9b, false));
    CHECK_FALSE(CoopShopSale::GiftWaits(kOther, true));
}
