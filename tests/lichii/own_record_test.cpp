// SPDX-License-Identifier: GPL-3.0-or-later
// design-join-host-items-0143 phase 2: a player's own values kept per game id from the live game (coop_own_record.h).
#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>

#include "coop/host/flags.hpp"
#include "coop/host/save_transfer.hpp"
#include "coop_own_record.h"
#include "../test_temp.h"

namespace fs = std::filesystem;
namespace save = coop::host::save;
using CoopOwnRecord::Input;
using CoopOwnRecord::Writer;

namespace {
constexpr const char* kIdA = "0123456789abcdef";
constexpr const char* kIdB = "fedcba9876543210";
const std::uint32_t kLife = coop::host::flag_hash("PlayerStatus.Life");
const std::uint32_t kMP = coop::host::flag_hash("PlayerStatus.MP");

// A live game holding `values` (hash -> value); anything else cannot be read.
struct Game {
    std::map<std::uint32_t, std::uint32_t> values;
    save::OwnReader Reader() const {
        return [this](std::uint32_t h) -> std::optional<std::uint32_t> {
            const auto it = values.find(h);
            if (it == values.end()) return std::nullopt;
            return it->second;
        };
    }
};

Input Playing(const fs::path& records, std::int64_t now_ms) {
    Input in;
    in.records = records;
    in.in_game = true;
    in.now_ms = now_ms;
    return in;
}

std::optional<std::uint32_t> Kept(const fs::path& records, const char* id, std::uint32_t hash) {
    const auto r = save::load_own_record(records, id);
    if (!r) return std::nullopt;
    for (const auto& v : r->values) {
        if (v.hash == hash) return v.value;
    }
    return std::nullopt;
}
}  // namespace

TEST_CASE("own record: Solo / co-op idle: nothing bound, nothing read or written") {
    const fs::path records = ModTestDir("coop_tests_own_record_solo") / "own-values";
    Writer w;
    Game game{{{kLife, 12}}};
    int reads = 0;
    const save::OwnReader counting = [&](std::uint32_t h) { ++reads; return game.Reader()(h); };
    CHECK_FALSE(w.Due(Playing(records, 5000)));
    CHECK(w.Frame(Playing(records, 5000), counting).empty());
    w.OnLoadEnd("C:/saves/own");   // (the player's own save loaded)
    CHECK_FALSE(w.Due(Playing(records, 9000)));
    CHECK(reads == 0);
    CHECK_FALSE(fs::exists(records));
    // A host's own: only while it hosts its own session with a known id.
    Input host = Playing(records, 9000);
    host.host_own = true;
    CHECK_FALSE(w.Due(host));   // (no id)
    host.host_id = kIdA;
    REQUIRE(w.Due(host));
    CHECK(w.Due(host)->id == kIdA);
}

TEST_CASE("own record: a guest writes only once the slot written with the id is loaded, never in a load") {
    const fs::path records = ModTestDir("coop_tests_own_record_guest") / "own-values";
    const std::string coop = "C:/saves/0400486024DEC000-coop";
    Writer w;
    Game game{{{kLife, 12}, {kMP, 30}}};
    w.OnWritten(coop, kIdA, records);
    CHECK_FALSE(w.Due(Playing(records, 1000)));   // written, not loaded yet: the game still plays what it did
    w.OnLoadStart();
    CHECK_FALSE(w.Due(Playing(records, 1000)));
    w.OnLoadEnd(coop);
    REQUIRE(w.Due(Playing(records, 1000)));
    CHECK_FALSE(w.Frame(Playing(records, 1000), game.Reader()).empty());   // (said once)
    CHECK(Kept(records, kIdA, kLife) == 12u);
    CHECK(Kept(records, kIdA, kMP) == 30u);

    // In a load window: no write, whatever changed.
    game.values[kLife] = 8;
    w.OnLoadStart();
    CHECK(w.Frame(Playing(records, 5000), game.Reader()).empty());
    CHECK(Kept(records, kIdA, kLife) == 12u);
    w.OnLoadEnd(coop);
    w.Frame(Playing(records, 6000), game.Reader());
    CHECK(Kept(records, kIdA, kLife) == 8u);

    // A load of another folder (the player's own save): unbound.
    w.OnLoadEnd("C:/saves/0400486024DEC000");
    CHECK_FALSE(w.Due(Playing(records, 9000)));
    // Back to the co-op folder (same slot, same id): bound again.
    w.OnLoadEnd(coop);
    CHECK(w.Due(Playing(records, 9000)));
}

TEST_CASE("own record: at most once a second, only when a value changed, and never dead, formed,, Race mode or the title: none") {
    const fs::path records = ModTestDir("coop_tests_own_record_when") / "own-values";
    const std::string coop = "/saves/coop";
    Writer w;
    Game game{{{kLife, 12}, {kMP, 30}}};
    w.OnWritten(coop, kIdA, records);
    w.OnLoadEnd(coop);
    w.Frame(Playing(records, 10'000), game.Reader());
    REQUIRE(Kept(records, kIdA, kMP) == 30u);

    game.values[kMP] = 20;
    CHECK_FALSE(w.Due(Playing(records, 10'500)));   // (under a second: not even read)
    w.Frame(Playing(records, 10'500), game.Reader());
    CHECK(Kept(records, kIdA, kMP) == 30u);
    w.Frame(Playing(records, 11'000), game.Reader());
    CHECK(Kept(records, kIdA, kMP) == 20u);

    // Unchanged: the file is not written again (removed, it stays gone).
    fs::remove(*save::own_record_path(records, kIdA));
    w.Frame(Playing(records, 12'000), game.Reader());
    CHECK_FALSE(fs::exists(*save::own_record_path(records, kIdA)));
    game.values[kMP] = 19;
    w.Frame(Playing(records, 13'000), game.Reader());
    CHECK(Kept(records, kIdA, kMP) == 19u);

    // Dead (Life 0) or unreadable: the last alive record stands.
    game.values[kLife] = 0;
    game.values[kMP] = 5;
    w.Frame(Playing(records, 14'000), game.Reader());
    CHECK(Kept(records, kIdA, kLife) == 12u);
    CHECK(Kept(records, kIdA, kMP) == 19u);
    game.values.erase(kLife);
    w.Frame(Playing(records, 15'000), game.Reader());
    CHECK(Kept(records, kIdA, kMP) == 19u);
    game.values[kLife] = 3;

    Input formed = Playing(records, 16'000);
    formed.formed = true;
    CHECK_FALSE(w.Due(formed));
    Input hall = Playing(records, 16'000);
    hall.hall = true;  // design-rush-no-end-0144 P2: the rush's lent pouch is not ours
    CHECK_FALSE(w.Due(hall));
    Input race = Playing(records, 16'000);
    race.race_mode = true;
    CHECK_FALSE(w.Due(race));
    Input title = Playing(records, 16'000);
    title.in_game = false;
    CHECK_FALSE(w.Due(title));
    CHECK(w.Due(Playing(records, 16'000)));
}

TEST_CASE("own record: kept after a disconnect until the title, and a new id's slot takes over only once loaded") {
    const fs::path records = ModTestDir("coop_tests_own_record_bind") / "own-values";
    const std::string coop = "/saves/coop";
    Writer w;
    Game game{{{kLife, 12}, {kMP, 30}}};
    w.OnWritten(coop, kIdA, records);
    w.OnLoadEnd(coop);
    REQUIRE(w.Due(Playing(records, 1000)));

    // The host loads another save mid-session: its slot is written with id B, but our game still plays A's.
    w.OnWritten(coop, kIdB, records);
    REQUIRE(w.Due(Playing(records, 1000)));
    CHECK(w.Due(Playing(records, 1000))->id == kIdA);
    w.Frame(Playing(records, 1000), game.Reader());
    CHECK(Kept(records, kIdA, kLife) == 12u);
    CHECK_FALSE(Kept(records, kIdB, kLife));
    w.OnLoadStart();
    w.OnLoadEnd(coop);
    REQUIRE(w.Due(Playing(records, 1000)));   // (another id: no wait for the second)
    CHECK(w.Due(Playing(records, 1000))->id == kIdB);
    game.values[kLife] = 7;
    w.Frame(Playing(records, 1000), game.Reader());
    CHECK(Kept(records, kIdB, kLife) == 7u);
    CHECK(Kept(records, kIdA, kLife) == 12u);   // (A's record is left as it was)

    // A disconnect changes nothing here (the binding is the save's): the record goes on until the title.
    game.values[kLife] = 6;
    w.Frame(Playing(records, 2000), game.Reader());
    CHECK(Kept(records, kIdB, kLife) == 6u);
    w.OnTitle();
    CHECK_FALSE(w.Due(Playing(records, 3000)));
    // An older host (no id): the one host-unknown record.
    w.OnWritten(coop, "", records);
    w.OnLoadEnd(coop);
    w.Frame(Playing(records, 4000), game.Reader());
    CHECK(fs::exists(records / "host-unknown.txt"));
}

TEST_CASE("own record: the come-back (design-join-load-place-0142 phase 3) is armed only by the first load after a title") {
    const fs::path records = ModTestDir("coop_tests_own_record_come_back") / "own-values";
    Writer w;
    CHECK_FALSE(w.Guest());
    CHECK_FALSE(w.TakeComeBack());
    // the start, then the join: the host's slot written, then loaded: armed once, and the guest's binding
    w.OnWritten("coop-dir", kIdA, records);
    w.OnLoadStart();
    CHECK_FALSE(w.Guest());  // (nothing during a load)
    w.OnLoadEnd("coop-dir");
    REQUIRE(w.Guest());
    CHECK(w.Guest()->id == kIdA);
    const auto armed = w.TakeComeBack();
    REQUIRE(armed);
    CHECK(armed->id == kIdA);
    CHECK_FALSE(w.TakeComeBack());  // taken once
    // the host reloads mid-play (no title between): a new slot, a load, never a come-back
    w.OnWritten("coop-dir", kIdA, records);
    w.OnLoadStart();
    w.OnLoadEnd("coop-dir");
    CHECK(w.Guest());
    CHECK_FALSE(w.TakeComeBack());
    // back to the title: the binding goes; the rejoin's first load arms it again
    w.OnTitle();
    CHECK_FALSE(w.Guest());
    w.OnWritten("coop-dir", kIdB, records);
    w.OnLoadEnd("coop-dir");
    REQUIRE(w.TakeComeBack());
    // a first load of the player's own save (another folder) after a title ends the arming: nothing bound, none armed
    w.OnTitle();
    w.OnLoadEnd("own-dir");
    CHECK_FALSE(w.Guest());
    CHECK_FALSE(w.TakeComeBack());
    w.OnLoadEnd("coop-dir");   // (a later load of the slot is not the first after the title)
    CHECK_FALSE(w.TakeComeBack());
    // armed and not taken before the title: dropped there
    w.OnTitle();
    w.OnLoadEnd("coop-dir");
    w.OnTitle();
    CHECK_FALSE(w.TakeComeBack());
    // a host of its own session: never a guest's binding
    Writer host;
    CHECK_FALSE(host.Guest());
}
