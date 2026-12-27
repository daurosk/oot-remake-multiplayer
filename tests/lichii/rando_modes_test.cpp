// SPDX-License-Identifier: GPL-3.0-or-later
// The modes of the randomizer's next release: the hunt's settings, the pieces counted for the group, the souls
// (lichii/hook/coop_rando_modes.h; Boss Shuffle: boss_beaten_test.cpp).
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/host/flags.hpp"
#include "coop/host/game_items.hpp"
#include "coop_rando_modes.h"

namespace {
namespace modes = CoopRandoModes;
namespace proto = coop::protocol;

class Ints : public coop::host::FlagStore {
public:
    std::map<std::uint32_t, std::int32_t> values;
    int writes = 0;
    std::optional<proto::FlagEntry> read(coop::host::FlagKey key) override {
        const auto it = values.find(key.hash);
        if (it == values.end()) return std::nullopt;
        return proto::FlagEntry{key, proto::FlagKind::int32, static_cast<std::uint32_t>(it->second)};
    }
    bool write(const proto::FlagEntry& e) override {
        ++writes;
        values[e.key.hash] = static_cast<std::int32_t>(e.value);
        return true;
    }
    std::int32_t& At(std::string_view name) { return values[proto::flag_hash(name)]; }
};

std::string Encode(const std::vector<std::pair<int, std::vector<std::uint8_t>>>& entries) {
    std::vector<std::uint8_t> b;
    const auto varint = [&b](std::size_t n) {
        for (; n >= 0x80; n >>= 7) b.push_back(static_cast<std::uint8_t>(n | 0x80));
        b.push_back(static_cast<std::uint8_t>(n));
    };
    for (const auto& [number, payload] : entries) {
        varint(static_cast<std::size_t>(number));
        varint(payload.size());
        b.insert(b.end(), payload.begin(), payload.end());
    }
    std::uint32_t check = modes::Murmur3(b, b.size(), 0x4F4F5452u);
    check = (check ^ check >> 16) & 0xffff;
    b.push_back(static_cast<std::uint8_t>(check >> 8));
    b.push_back(static_cast<std::uint8_t>(check & 0xff));
    std::string out = "OOTRR1-";
    std::uint32_t acc = 0;
    int bits = 0;
    for (const auto byte : b) {
        acc = (acc << 8 | byte) & 0xffff;
        for (bits += 8; bits >= 5; bits -= 5) out += "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567"[acc >> (bits - 5) & 31];
    }
    if (bits > 0) out += "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567"[acc << (5 - bits) & 31];
    return out;
}

// One game of a hunt seed. Piece: OOTRR's own flow (add 1, then ask whether the number equals).
struct Game {
    Ints flags;
    modes::PieceCounter counter;
    std::uint64_t now = 1'000'000;
    explicit Game(bool lacs) {
        flags.At(modes::kPieces) = flags.At(modes::kBridge) = flags.At(modes::kGanonKey) = 0;
        if (lacs) flags.At(modes::kLacs) = 0;
    }
    void Piece(const modes::Hunt& h) {
        const int n = ++flags.At(modes::kPieces);
        if (n == h.bridge) flags.At(modes::kBridge) = 1;
        if (n == h.goal && h.ganon) flags.At(modes::kGanonKey) = 1;
    }
    std::vector<std::string> Run(const modes::Hunt& h, bool ready = true) {
        std::vector<std::string> all;
        for (int i = 0; i < 30; ++i) {
            for (auto& l : counter.Frame(flags, h, ready, now += 100'000)) all.push_back(l);
        }
        return all;
    }
};
} // namespace

TEST_CASE("randomizer modes: the settings string is read as the randomizer writes it, a changed one is not") {
    // Strings from the randomizer's own source: nothing set, one setting, three settings, many.
    REQUIRE(modes::ReadSettings("OOTRR1-XZLA"));
    CHECK(modes::ReadSettings("OOTRR1-XZLA")->empty());
    const auto one = modes::ReadSettings("OOTRR1-BAAQCQ5V");
    REQUIRE(one);
    REQUIRE(one->size() == 1);
    CHECK(one->front().number == 8);
    CHECK(one->front().payload == std::vector<std::uint8_t>{1});
    CHECK(modes::ReadSettings("OOTRR1-EYAQCJYBAEZQCAKOAEBGSAIAQ4AQCAH2AEAQB35B"));
    CHECK_FALSE(modes::ReadSettings("OOTRR1-BAAQCQ5W"));
    CHECK_FALSE(modes::ReadSettings("OOTRR2-BAAQCQ5V"));
    CHECK_FALSE(modes::ReadSettings(""));

    CHECK_FALSE(modes::HuntOf("OOTRR1-BAAQCQ5V").on);  // a seed without the hunt
    const auto unread = modes::HuntOf("");
    CHECK((unread.on && !unread.read));
    // hunt on, goal 100 (zigzag 200: two bytes), Ganon too, bridge 15, cutscene at its default
    const auto h = modes::HuntOf(Encode({{32, {1}}, {34, {0xC8, 0x01}}, {180, {1}}, {181, {30}}}));
    CHECK((h.on && h.read && h.ganon));
    CHECK(h.goal == 100);
    CHECK(h.bridge == 15);
    CHECK(h.lacs == 20);
}

TEST_CASE("randomizer modes: two pieces picked up at the same moment step over the number, and it still opens") {
    const modes::Hunt hunt{true, true, true, 20, 10, 20};
    Game a(false), b(false);
    a.flags.At(modes::kPieces) = b.flags.At(modes::kPieces) = 8;
    a.Piece(hunt), b.Piece(hunt);  // 9 in each; the count rule then adds the other's
    a.flags.At(modes::kPieces) = b.flags.At(modes::kPieces) = 11;
    CHECK(a.Run(hunt, false).empty());  // our Link in an event: its own flow is asked first
    CHECK(a.flags.writes == 0);
    CHECK(a.Run(hunt).size() == 1);
    b.Run(hunt);
    for (Game* g : {&a, &b}) {
        CHECK(g->flags.At(modes::kBridge) == 1);
        CHECK(g->flags.At(modes::kGanonKey) == 0);
        CHECK(g->flags.writes == 1);  // once
    }
    a.flags.At(modes::kPieces) = 21;
    a.Run(hunt);
    CHECK(a.flags.At(modes::kGanonKey) == 1);
}

TEST_CASE("randomizer modes: the cutscene gives the key where it asks for pieces, and a hunt without Ganon gives none") {
    Game lacs(true), ends(false);
    lacs.flags.At(modes::kPieces) = ends.flags.At(modes::kPieces) = 25;
    lacs.Run({true, true, true, 20, 20, 20});
    CHECK(lacs.flags.At(modes::kLacs) == 1);
    CHECK(lacs.flags.At(modes::kGanonKey) == 0);
    ends.Run({true, true, false, 20, 20, 20});
    CHECK(ends.flags.At(modes::kGanonKey) == 0);
}

TEST_CASE("randomizer modes: nothing is written with no hunt, no piece flags or unread settings") {
    const modes::Hunt hunt{true, true, true, 1, 1, 1};
    Ints plain;
    modes::PieceCounter counter;
    for (std::uint64_t t = 1; t < 40; ++t) CHECK(counter.Frame(plain, hunt, true, t * 100'000).empty());
    CHECK(plain.writes == 0);
    CHECK(plain.values.empty());
    Game off(false), unread(false);
    off.flags.At(modes::kPieces) = unread.flags.At(modes::kPieces) = 50;
    CHECK(off.Run({}).empty());
    CHECK(off.flags.writes == 0);
    CHECK(unread.Run(modes::HuntOf("")).size() == 1);  // said once
    CHECK(unread.flags.writes == 0);
}

TEST_CASE("randomizer modes: the pieces are a shared count only in a hunt seed, souls are shared once each") {
    const auto pieces = modes::KeyOf(modes::kPieces);
    const auto* item = coop::host::find_item(pieces.hash);
    REQUIRE(item != nullptr);
    CHECK(item->rule == coop::host::ItemRule::count);
    CHECK_FALSE(coop::host::item_on(*item));
    CHECK_FALSE(coop::host::item_shared_flags().contains(pieces));
    modes::SetHunt({true, true, false, 20, 20, 20});
    CHECK(coop::host::item_on(*item));
    CHECK(coop::host::item_shared_flags().contains(pieces));
    modes::SetHunt({});
    CHECK_FALSE(coop::host::item_shared_flags().contains(pieces));

    std::optional<coop::host::SharedFlags> shared;
    CHECK(modes::Merge(shared) == 87);
    CHECK(modes::Merge(shared) == 0);
    CHECK(shared->contains(modes::KeyOf("Ootrr_BossSoul_Morpha")));
    CHECK(shared->contains(modes::KeyOf("Ootrr_EnemySoul_Region_Lake")));
    CHECK_FALSE(shared->contains(modes::KeyOf("OOTRR_BossFrom")));  // each player's own way in
}
