// Tests for the shared Threads of Time quests (lichii/hook/coop_quests.cpp, issue 193).
#include <doctest/doctest.h>

#include <algorithm>
#include <map>
#include <set>
#include <optional>
#include <string>
#include <vector>

#include "coop_quests.h"
#include "coop_story.h"
#include "coop/host/flag_watcher.hpp"
#include "coop/protocol/codec.hpp"

namespace host = coop::host;
namespace proto = coop::protocol;

namespace {

constexpr std::uint32_t kGotoCastle = 0xdb89c1a9u;  // Goto_HyruleCastle (the owl's quest)
constexpr std::uint32_t kFairy = 0x682d1169u;       // Meet_GreatFairy
constexpr std::uint32_t kEpona = 0x92431c55u;       // Get_Epona (its end only)
constexpr std::uint32_t kForest = 0x7d776b61u;      // Get_StoneOfForest (the Deku Tree)
constexpr std::uint32_t kFire = 0x1002b466u;        // Get_StoneOfFire (the Goron Ruby, issue 60)

host::FlagKey Key(std::uint32_t hash) {
    return host::FlagKey(hash, std::uint16_t{0});
}

// A game's saved Enums (quest hash -> step name's hash) and, below them, a
// plain store for every other flag.
struct Game {
    std::map<std::uint32_t, std::uint32_t> enums;
    std::uint64_t enum_writes = 0;

    class Inner : public host::FlagStore {
    public:
        std::map<host::FlagKey, proto::FlagEntry> values;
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
    } inner;

    CoopQuests::Store store{
        inner,
        [this](std::uint32_t hash) -> std::optional<std::uint32_t> {
            const auto it = enums.find(hash);
            if (it == enums.end()) return std::nullopt;
            return it->second;
        },
        [this](std::uint32_t hash, std::uint32_t value) {
            if (!enums.contains(hash)) return false;
            enums[hash] = value;
            ++enum_writes;
            return true;
        }};

    void step(std::uint32_t quest, const char* name) {
        enums[quest] = host::flag_hash(name);
    }
    bool at(std::uint32_t quest, const char* name) const {
        return enums.at(quest) == host::flag_hash(name);
    }
};

const CoopQuests::Quest& Q(std::uint32_t hash) {
    const auto* q = CoopQuests::Find(hash);
    REQUIRE(q != nullptr);
    return *q;
}

std::int32_t RankOf(std::uint32_t quest, const char* step) {
    const auto r = CoopQuests::Rank(Q(quest), host::flag_hash(step));
    REQUIRE(r.has_value());
    return *r;
}

} // namespace

TEST_CASE("quests: the table is sorted by hash, once, each from NotReady to Complete") {
    std::uint32_t last = 0;
    bool first = true;
    for (const auto& q : CoopQuests::Quests()) {
        if (!first) CHECK_MESSAGE(last < q.hash, q.name);
        last = q.hash;
        first = false;
        CHECK(CoopQuests::Find(q.hash) == &q);
        REQUIRE(q.steps.size() >= 3);
        CHECK(std::string(q.steps.front()) == "NotReady");
        CHECK(std::string(q.steps.back()) == "Complete");
        std::set<std::uint32_t> seen;
        for (const char* s : q.steps) CHECK_MESSAGE(seen.insert(host::flag_hash(s)).second, q.name);
    }
    CHECK(CoopQuests::Quests().size() == 16);
    CHECK(CoopQuests::Find(0x12345678u) == nullptr);
}

TEST_CASE("seed quests: only their end is shared, only in a seed (fix-rando-once-gifts-0152)") {
    std::optional<host::SharedFlags> base;
    CoopQuests::Merge(base, true);
    std::uint32_t last = 0;
    for (const auto& q : CoopQuests::SeedQuests()) {
        CHECK(last < q.hash);
        last = q.hash;
        CHECK(host::flag_hash("Step_" + std::string(q.name)) == q.hash);
        CHECK(CoopQuests::Find(q.hash) == &q);
        CHECK(CoopQuests::IsSeedQuest(q.hash));
        CHECK(q.complete_only);
        CHECK(host::flag_hash(q.steps.back()) == CoopQuests::kQuestComplete);
        CHECK_FALSE(base->contains(Key(q.hash)));  // the base game's list: unchanged
    }
    CHECK_FALSE(CoopQuests::IsSeedQuest(kEpona));
    CHECK(CoopQuests::Find(CoopQuests::kTokenQuest) != nullptr);
    CHECK(CoopQuests::MergeSeedQuests(base, false) == 0);
    CHECK(CoopQuests::MergeSeedQuests(base, true) == 3);
}

TEST_CASE("seed quests: A's Lost Dog ends B's, a game not ready yet takes it once it is (fix-rando-once-gifts-0152)") {
    constexpr std::uint32_t kDog = 0x93e84ee3u;
    std::optional<host::SharedFlags> list;
    CoopQuests::MergeSeedQuests(list, true);
    Game a, b, late;
    for (Game* g : {&a, &b, &late}) {
        for (const auto& q : CoopQuests::SeedQuests()) g->step(q.hash, "Ready");
    }
    b.step(kDog, "Step01");  // B walks the dog now
    late.step(kDog, "NotReady");
    host::FlagWatcher wa(*list, host::FlagRole::player), wb(*list, host::FlagRole::player),
        wl(*list, host::FlagRole::player);
    wa.frame(a.store);
    wb.frame(b.store);
    wl.frame(late.store);
    std::vector<proto::FlagEntry> sent;
    const auto collect = [&](const std::vector<host::Outgoing>& out) {
        for (const auto& o : out) {
            proto::Message m;
            REQUIRE(proto::decode(o.bytes, m) == proto::Error::none);
            if (const auto* s = std::get_if<proto::FlagSet>(&m)) sent.insert(sent.end(), s->flags.begin(), s->flags.end());
        }
    };
    a.step(kDog, "Step01");
    collect(wa.frame(a.store));
    CHECK(sent.empty());  // a step before the end stays A's own
    a.step(kDog, "Complete");
    collect(wa.frame(a.store));
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].key == Key(kDog));
    const proto::FlagState state{1, sent};
    wb.receive(proto::Message{state});
    wl.receive(proto::Message{state});
    wb.frame(b.store);
    wl.frame(late.store);
    CHECK(b.at(kDog, "Complete"));  // the lady pays B rupees, not the seed's item again
    CHECK(late.at(kDog, "NotReady"));
    late.step(kDog, "Ready");  // its quest manager readied it
    for (int i = 0; i < 3; ++i) wl.frame(late.store);
    CHECK(late.at(kDog, "Complete"));
    CHECK(b.at(CoopQuests::kTokenQuest, "Ready"));  // no other quest moved
}

TEST_CASE("seed quests: a save loaded with the quest at NotReady keeps the group's Complete for it (review of "
          "fix-rando-once-gifts-0152)") {
    constexpr std::uint32_t kDog = 0x93e84ee3u;
    for (const bool retry_host : {false, true}) {
        CAPTURE(retry_host);
        std::optional<host::SharedFlags> list;
        CoopQuests::MergeSeedQuests(list, true);
        Game g;
        for (const auto& q : CoopQuests::SeedQuests()) g.step(q.hash, "Ready");
        host::HoldFlagStore store(g.store, [&](host::FlagKey key) {
            const auto wait = CoopQuests::SeedQuestsNotReady(
                [&](std::uint32_t h) { return std::optional<std::uint32_t>(g.enums.at(h)); });
            return std::find(wait.begin(), wait.end(), key.hash) != wait.end();
        });
        host::FlagWatcher w(*list, retry_host ? host::FlagRole::host : host::FlagRole::player);
        w.set_native_loads(true);
        const auto frames = [&](int n) {
            for (int i = 0; i < n; ++i) w.frame(store);
        };
        frames(200);
        if (retry_host) {
            g.step(kDog, "Complete");  // the host's own prize
        } else {
            w.receive(proto::Message{proto::FlagState{1, {{Key(kDog), proto::FlagKind::int32, 3}}}});
        }
        frames(200);
        REQUIRE(g.at(kDog, "Complete"));
        // A guest's own load, or the host's Try Again: a save from before the quest was readied.
        w.set_loading(true);
        frames(40);
        g.step(kDog, "NotReady");
        w.note_save_loaded(retry_host);
        frames(40);
        w.set_loading(false);
        frames(300);
        CHECK(g.at(kDog, "NotReady"));  // not written before its own quest manager readied it
        g.step(kDog, "Ready");
        frames(10);
        CHECK(g.at(kDog, "Complete"));  // not paid a second time
    }
}

TEST_CASE("quests: Rank and ValueAt are each other's inverse") {
    const auto& q = Q(kGotoCastle);
    for (std::int32_t i = 0; i < static_cast<std::int32_t>(q.steps.size()); ++i) {
        const auto v = CoopQuests::ValueAt(q, i);
        REQUIRE(v.has_value());
        CHECK(CoopQuests::Rank(q, *v) == i);
    }
    CHECK_FALSE(CoopQuests::ValueAt(q, -1).has_value());
    CHECK_FALSE(CoopQuests::ValueAt(q, static_cast<std::int32_t>(q.steps.size())).has_value());
    CHECK_FALSE(CoopQuests::Rank(q, host::flag_hash("NoSuchStep")).has_value());
}

TEST_CASE("quests: the menu unlock is a shared story flag, the first-open prompt is not") {
    CHECK(CoopStory::Find(host::flag_hash("UI_IsFinishChallengeMenuOpenEvent")) != nullptr);
    CHECK(host::flag_hash("UI_IsFinishChallengeMenuOpenEvent") == 0x1450c74fu);
    CHECK(CoopStory::Find(host::flag_hash("UI_IsOpenChallengeMenuOnce")) == nullptr);
}

TEST_CASE("quests: Merge adds every quest, or none when off") {
    std::optional<host::SharedFlags> list;
    CHECK(CoopQuests::Merge(list, false) == 0);
    CHECK_FALSE(list.has_value());
    CHECK(CoopQuests::Merge(list, true) == CoopQuests::Quests().size());
    REQUIRE(list.has_value());
    CHECK(list->size() == CoopQuests::Quests().size());
    CHECK(CoopQuests::Merge(list, true) == 0);  // repeats dropped
}

TEST_CASE("quests: a quest reads as its step's place, a value not in the list is not read") {
    Game g;
    g.step(kGotoCastle, "Step02");
    const auto e = g.store.read(Key(kGotoCastle));
    REQUIRE(e.has_value());
    CHECK(e->kind == proto::FlagKind::int32);
    CHECK(static_cast<std::int32_t>(e->value) == RankOf(kGotoCastle, "Step02"));
    CHECK(g.store.is_max(Key(kGotoCastle)));
    g.enums[kGotoCastle] = 0xdeadbeefu;
    CHECK_FALSE(g.store.read(Key(kGotoCastle)).has_value());
    CHECK_FALSE(g.store.read(Key(kFairy)).has_value());  // no such Enum in this game
}

TEST_CASE("quests: a write raises, never lowers, write_exact sets, bad writes are refused") {
    Game g;
    g.step(kGotoCastle, "Step03");
    const auto key = Key(kGotoCastle);
    const auto entry = [&](const char* step) {
        return proto::FlagEntry{key, proto::FlagKind::int32,
                                static_cast<std::uint32_t>(RankOf(kGotoCastle, step))};
    };
    CHECK(g.store.write(entry("Step01")));  // lower: ours kept
    CHECK(g.at(kGotoCastle, "Step03"));
    CHECK(g.enum_writes == 0);
    CHECK(g.store.write(entry("Step04")));
    CHECK(g.at(kGotoCastle, "Step04"));
    const auto raised = g.store.take_raised();
    REQUIRE(raised.size() == 1);
    CHECK(std::string(raised[0].from) == "Step03");
    CHECK(std::string(raised[0].to) == "Step04");
    CHECK(g.store.take_raised().empty());
    CHECK(g.store.write_exact(entry("Ready")));  // the host's save load
    CHECK(g.at(kGotoCastle, "Ready"));

    CHECK_FALSE(g.store.write({key, proto::FlagKind::boolean, 1}));
    CHECK_FALSE(g.store.write({key, proto::FlagKind::int32, 99}));
    CHECK_FALSE(g.store.write({key, proto::FlagKind::int32, static_cast<std::uint32_t>(-1)}));
    CHECK(g.store.refused() == 3);
    CHECK(g.at(kGotoCastle, "Ready"));
}

TEST_CASE("quests: a value not in the list, or unread, is not written over (review must-fix 2)") {
    Game g;
    const auto key = Key(kFairy);
    g.enums[kFairy] = 0xdeadbeefu;
    CHECK(g.store.write({key, proto::FlagKind::int32, 0}));  // left alone
    CHECK(g.store.write({key, proto::FlagKind::int32, 3}));
    CHECK(g.enums[kFairy] == 0xdeadbeefu);
    CHECK(g.enum_writes == 0);
    // No such Enum readable: not written blind, the watcher tries again.
    CHECK_FALSE(g.store.write({Key(kGotoCastle), proto::FlagKind::int32, 3}));
    CHECK(g.enum_writes == 0);
    // The host's save load still sets an off-list value.
    CHECK(g.store.write_exact({key, proto::FlagKind::int32, 2}));
    CHECK(g.at(kFairy, "GoToTopOfMountain"));
}

TEST_CASE("quests: Goto_HyruleCastle moves a player on only from Step01 (still in the opening: left alone)") {
    Game g;
    const auto key = Key(kGotoCastle);
    const auto entry = [&](const char* step) {
        return proto::FlagEntry{key, proto::FlagKind::int32,
                                static_cast<std::uint32_t>(RankOf(kGotoCastle, step))};
    };
    CHECK(Q(kGotoCastle).floor == RankOf(kGotoCastle, "Step01"));
    for (const char* below : {"NotReady", "Ready"}) {
        g.step(kGotoCastle, below);
        CHECK(g.store.write(entry("Complete")));
        CHECK(g.at(kGotoCastle, below));
    }
    CHECK(g.enum_writes == 0);
    g.step(kGotoCastle, "Step01");
    CHECK(g.store.write(entry("Complete")));
    CHECK(g.at(kGotoCastle, "Complete"));
    // The host's save load is not held by the floor.
    g.step(kGotoCastle, "NotReady");
    CHECK(g.store.write_exact(entry("Step03")));
    CHECK(g.at(kGotoCastle, "Step03"));
    // Other quests have no floor.
    g.step(kFairy, "NotReady");
    CHECK(g.store.write({Key(kFairy), proto::FlagKind::int32, 3}));
    CHECK(g.at(kFairy, "GoToFountain"));
}

TEST_CASE("quests: other flags pass to the store below") {
    Game g;
    const auto other = host::FlagKey(host::flag_hash("SomeBool"), std::uint16_t{0});
    g.inner.values[other] = {other, proto::FlagKind::boolean, 0};
    CHECK(g.store.write({other, proto::FlagKind::boolean, 1}));
    CHECK(g.store.read(other)->value == 1);
    CHECK_FALSE(g.store.is_max(other));
}

TEST_CASE("quests: A's progress reaches B, B's progress reaches A (issue 193 scenario)") {
    std::optional<host::SharedFlags> list;
    CoopQuests::Merge(list, true);
    Game a;
    Game b;
    for (Game* g : {&a, &b}) {
        for (const auto& q : CoopQuests::Quests()) g->step(q.hash, "NotReady");
        g->step(kGotoCastle, "Step01");
    }
    host::FlagWatcher wa(*list, host::FlagRole::player);
    host::FlagWatcher wb(*list, host::FlagRole::player);
    wa.frame(a.store);
    wb.frame(b.store);

    const auto relay = [](host::FlagWatcher& from, Game& from_game, host::FlagWatcher& to, Game& to_game) {
        const auto out = from.frame(from_game.store);
        REQUIRE(out.size() == 1);
        proto::Message m;
        REQUIRE(proto::decode(out[0].bytes, m) == proto::Error::none);
        const auto* set = std::get_if<proto::FlagSet>(&m);
        REQUIRE(set);
        to.receive(proto::Message{proto::FlagState{1, set->flags}});
        to.frame(to_game.store);
    };

    // Both are out of the Deku Tree (Goto Step01, its floor). A meets the owl.
    a.step(kGotoCastle, "Step02");
    relay(wa, a, wb, b);
    CHECK(b.at(kGotoCastle, "Step02"));
    CHECK(wb.frame(b.store).empty());  // no echo back

    // B goes on with another quest; A gets it.
    b.step(kFairy, "GoToFountain");
    relay(wb, b, wa, a);
    CHECK(a.at(kFairy, "GoToFountain"));
    CHECK(a.at(kGotoCastle, "Step02"));
}

TEST_CASE("quests: below Goto's floor a player waits, then catches up once its game sends Step01") {
    std::optional<host::SharedFlags> list;
    CoopQuests::Merge(list, true);
    Game h;  // the host's game: past the owl
    Game b;  // a player still in the opening
    for (Game* g : {&h, &b}) {
        for (const auto& q : CoopQuests::Quests()) g->step(q.hash, "NotReady");
    }
    h.step(kGotoCastle, "Step03");
    b.step(kGotoCastle, "Ready");
    host::FlagWatcher wh(*list, host::FlagRole::host);
    host::FlagWatcher wb(*list, host::FlagRole::player);
    wh.frame(h.store);
    wb.frame(b.store);

    const auto decode_one = [](const std::vector<host::Outgoing>& out) {
        REQUIRE(out.size() == 1);
        proto::Message m;
        REQUIRE(proto::decode(out[0].bytes, m) == proto::Error::none);
        return m;
    };

    // The host's step reaches B below the floor: B's quest stays where it is.
    wb.receive(proto::Message{proto::FlagState{0, {{Key(kGotoCastle), proto::FlagKind::int32,
                                                   static_cast<std::uint32_t>(RankOf(kGotoCastle, "Step03"))}}}});
    wb.frame(b.store);
    CHECK(b.at(kGotoCastle, "Ready"));

    // B leaves the Deku Tree (Step01): its game sends it, the host keeps its
    // higher step and answers it, and B takes it now.
    b.step(kGotoCastle, "Step01");
    const auto sent = decode_one(wb.frame(b.store));
    const auto* set = std::get_if<proto::FlagSet>(&sent);
    REQUIRE(set);
    CHECK(wh.receive(proto::Message{proto::FlagSet{2, set->flags}}));
    const auto answer = decode_one(wh.frame(h.store));
    const auto* state = std::get_if<proto::FlagState>(&answer);
    REQUIRE(state);
    CHECK(h.at(kGotoCastle, "Step03"));  // never lowered on the host
    wb.receive(proto::Message{proto::FlagState{0, state->flags}});
    wb.frame(b.store);
    CHECK(b.at(kGotoCastle, "Step03"));
}

TEST_CASE("quests: a step held in a dungeon is not lost when our game takes a lower step of its own (review should-fix 4)") {
    std::optional<host::SharedFlags> list;
    CoopQuests::Merge(list, true);
    Game b;
    for (const auto& q : CoopQuests::Quests()) b.step(q.hash, "NotReady");
    b.step(kForest, "GoInside");
    bool in_dungeon = true;
    host::HoldFlagStore hold(b.store, [&](host::FlagKey key) {
        return in_dungeon && CoopQuests::Find(key.hash) != nullptr;
    });
    host::FlagWatcher wb(*list, host::FlagRole::player);
    wb.frame(hold);

    // A beat the boss: the death's step (GoToWarpPoint) comes in while B is inside, so it waits. (Row 1949: before,
    // this was DefeatBoss, the fight's own step, which arms the game's no-escape box: never shared now.)
    wb.receive(proto::Message{proto::FlagState{0, {{Key(kForest), proto::FlagKind::int32,
                                                   static_cast<std::uint32_t>(RankOf(kForest, "GoToWarpPoint"))}}}});
    wb.frame(hold);
    CHECK(b.at(kForest, "GoInside"));
    // B's own game moves on, still below A's step.
    b.step(kForest, "MeetBoss");
    wb.frame(hold);
    wb.frame(hold);
    CHECK(b.at(kForest, "MeetBoss"));
    // B leaves the dungeon: the held step is written.
    in_dungeon = false;
    wb.frame(hold);
    CHECK(b.at(kForest, "GoToWarpPoint"));
}

TEST_CASE("quests: a guest who joins later gets the group's steps") {
    std::optional<host::SharedFlags> list;
    CoopQuests::Merge(list, true);
    Game guest;
    for (const auto& q : CoopQuests::Quests()) guest.step(q.hash, "NotReady");
    guest.step(kGotoCastle, "Step01");
    host::FlagWatcher wg(*list, host::FlagRole::player);
    wg.frame(guest.store);
    proto::FlagSnapshot snap;
    snap.flags = {{Key(kGotoCastle), proto::FlagKind::int32,
                   static_cast<std::uint32_t>(RankOf(kGotoCastle, "Step03"))}};
    wg.receive(proto::Message{snap});
    wg.frame(guest.store);
    CHECK(guest.at(kGotoCastle, "Step03"));
    CHECK(wg.frame(guest.store).empty());
}

TEST_CASE("quests: Get_Epona shares its end only") {
    const auto key = Key(kEpona);
    const auto entry = [&](const char* step) {
        return proto::FlagEntry{key, proto::FlagKind::int32,
                                static_cast<std::uint32_t>(RankOf(kEpona, step))};
    };
    REQUIRE(Q(kEpona).complete_only);

    // A game on its way reads as NotReady; one that has won her reads as Complete.
    Game g;
    g.step(kEpona, "AfterTalkMalon");
    auto e = g.store.read(key);
    REQUIRE(e.has_value());
    CHECK(e->value == 0u);
    CHECK(g.store.is_max(key));

    // Another player's steps never move ours, neither does the host's save load.
    CHECK(g.store.write(entry("ReadyForGambleRace")));
    CHECK(g.store.write(entry("AfterWonGambleRace")));
    CHECK(g.store.write_exact(entry("NotReady")));
    CHECK(g.at(kEpona, "AfterTalkMalon"));
    CHECK(g.enum_writes == 0);

    // Another player won her: ours is Complete too, from any step before the race.
    CHECK(g.store.write(entry("Complete")));
    CHECK(g.at(kEpona, "Complete"));
    const auto raised = g.store.take_raised();
    REQUIRE(raised.size() == 1);
    CHECK(std::string(raised[0].quest) == "Get_Epona");
    CHECK(std::string(raised[0].to) == "Complete");
    e = g.store.read(key);
    REQUIRE(e.has_value());
    CHECK(static_cast<std::int32_t>(e->value) == RankOf(kEpona, "Complete"));
    CHECK(g.store.write_exact(entry("NotReady")));  // a host without her: ours stays
    CHECK(g.at(kEpona, "Complete"));

    Game fresh;  // a child who never went to the ranch
    fresh.step(kEpona, "NotReady");
    CHECK(fresh.store.write_exact(entry("Complete")));
    CHECK(fresh.at(kEpona, "Complete"));

    // A player in the race, or riding out after it, finishes it themselves (no race flag read: held).
    for (const char* step : {"GambleRacePlaying", "AfterWonGambleRace"}) {
        Game racing;
        racing.step(kEpona, step);
        CHECK_FALSE(racing.store.write(entry("Complete")));  // held, tried again
        CHECK(racing.store.busy(key));
        CHECK(racing.at(kEpona, step));
        CHECK(racing.enum_writes == 0);
    }

    // Lost the race (back to ReadyForGambleRace): the held end is written then.
    Game lost;
    lost.step(kEpona, "GambleRacePlaying");
    CHECK_FALSE(lost.store.write(entry("Complete")));
    lost.step(kEpona, "ReadyForGambleRace");
    CHECK_FALSE(lost.store.busy(key));
    CHECK(lost.store.write(entry("Complete")));
    CHECK(lost.at(kEpona, "Complete"));

    // Unread (GameData not up) or a value not in the list: not written.
    Game none;
    CHECK_FALSE(none.store.write_exact(entry("Complete")));
    Game odd;
    odd.enums[kEpona] = 0xdeadbeefu;
    CHECK(odd.store.write_exact(entry("Complete")));
    CHECK(odd.enums[kEpona] == 0xdeadbeefu);
}

TEST_CASE("quests: Get_StoneOfFire is shared, in the game's order, from Ready (issue 60)") {
    CHECK(host::flag_hash("Step_Get_StoneOfFire") == kFire);
    const auto& q = Q(kFire);
    CHECK(q.floor == RankOf(kFire, "Ready"));
    // The RSDB row's steps in order (Darunia sends Link to Saria, then the cavern).
    CHECK(RankOf(kFire, "KakarikoVillageNpc") == 2);
    CHECK(RankOf(kFire, "GoronCityDarniaTalk") < RankOf(kFire, "KokiriForestFire"));
    CHECK(RankOf(kFire, "KokiriForestFire") < RankOf(kFire, "KokiriForestIn"));
    CHECK(RankOf(kFire, "SariaMelodyPlay") < RankOf(kFire, "DodongoCavernOpne"));
    CHECK(RankOf(kFire, "EscapeDungeon") == RankOf(kFire, "Complete") - 1);
    const proto::FlagEntry done{Key(kFire), proto::FlagKind::int32,
                                static_cast<std::uint32_t>(RankOf(kFire, "Complete"))};
    // B was in Kakariko while A got the Goron Ruby: B's quest is Complete too,
    // so B's Get_StoneOfFire_IsCompleted_Exp (the Door of Time's check) holds.
    Game b;
    b.step(kFire, "KakarikoVillageLetter");
    CHECK(b.store.write(done));
    CHECK(b.at(kFire, "Complete"));
    // From Ready on (the manager's own step), not from a new save's NotReady.
    Game c;
    c.step(kFire, "NotReady");
    CHECK(c.store.write(done));
    CHECK(c.at(kFire, "NotReady"));
    c.step(kFire, "Ready");
    CHECK(c.store.write(done));
    CHECK(c.at(kFire, "Complete"));
}

// Issue 94: every shared quest's GameData step also goes to the game's own
// ChallengeMgr (the Threads of Time tab and the game's logic read it), not only
// after a reload.
namespace {

std::map<std::uint32_t, std::uint32_t> AllAt(const char* step_of_each) {
    std::map<std::uint32_t, std::uint32_t> at;
    for (const auto& q : CoopQuests::Quests()) at[q.hash] = host::flag_hash(step_of_each);
    return at;
}

CoopQuest::ReadEnum Reader(const std::map<std::uint32_t, std::uint32_t>& at) {
    return [&at](std::uint32_t h) -> std::optional<std::uint32_t> {
        const auto it = at.find(h);
        if (it == at.end()) return std::nullopt;
        return it->second;
    };
}

const CoopQuest::StepWant* WantOf(const std::vector<CoopQuest::StepWant>& wants, const char* name) {
    for (const auto& w : wants) {
        if (w.name == name) return &w;
    }
    return nullptr;
}

} // namespace

TEST_CASE("quests live: each challenge is flag_hash of the quest's name (the manager's own hashes)") {
    // The hashes the manager entries carry (read from the game, coop_quest.cpp).
    CHECK(host::flag_hash("Get_StoneOfFire") == 0xe4c584e6u);
    CHECK(host::flag_hash("DoorOfTime") == 0xe8dafe6cu);
    CHECK(host::flag_hash("Get_StoneOfForest") == 0x628de7a6u);
    CHECK(host::flag_hash("Get_StoneOfWater") == 0x0aa38424u);
    CHECK(host::flag_hash("SageOfFire") == 0x533999f4u);
    CHECK(host::flag_hash("SageOfForest") == 0x5a2be4b5u);
    CHECK(host::flag_hash("Get_Epona") == 0xe873ce22u);
}

TEST_CASE("quests live: a step past Ready goes to the manager, with the quest's steps in order") {
    auto at = AllAt("Complete");
    const auto wants = CoopQuests::LiveWants(Reader(at));
    const auto* forest = WantOf(wants, "Get_StoneOfForest");
    REQUIRE(forest != nullptr);
    CHECK(forest->challenge == 0x628de7a6u);
    CHECK(forest->step == host::flag_hash("Complete"));
    REQUIRE(forest->steps.size() == 8);
    CHECK(forest->steps.front() == host::flag_hash("NotReady"));
    CHECK(forest->steps.back() == host::flag_hash("Complete"));
    CHECK(WantOf(wants, "SageOfFire") != nullptr);
    CHECK(WantOf(wants, "Goto_HyruleCastle") != nullptr);
    // Get_StoneOfFire is CoopQuest's own (live since issue 171), and so is Get_Epona (row 150: from
    // AfterGetEponaSong, its end included): not twice.
    CHECK(WantOf(wants, "Get_StoneOfFire") == nullptr);
    CHECK(WantOf(wants, "Get_Epona") == nullptr);
    for (const auto& w : wants) {
        CHECK(w.challenge == host::flag_hash(w.name.c_str()));
    }
}

TEST_CASE("quests live: Ready, NotReady, an unknown or unread step and a step under the floor are not sent") {
    auto at = AllAt("Ready");
    CHECK(CoopQuests::LiveWants(Reader(at)).empty());
    at = AllAt("NotReady");
    CHECK(CoopQuests::LiveWants(Reader(at)).empty());
    at = AllAt("NoSuchStep");
    CHECK(CoopQuests::LiveWants(Reader(at)).empty());
    std::map<std::uint32_t, std::uint32_t> none;
    CHECK(CoopQuests::LiveWants(Reader(none)).empty());
    // Goto_HyruleCastle's floor is Step01 (index 2): Step01 itself is sent.
    at.clear();
    at[kGotoCastle] = host::flag_hash("Step01");
    CHECK(WantOf(CoopQuests::LiveWants(Reader(at)), "Goto_HyruleCastle") != nullptr);
}

TEST_CASE("quests live: Get_Epona reaches the manager once, through CoopQuest (row 150)") {
    // Its end (shared here) and the song's step (CoopQuest's rule) both go through CoopQuest::LiveWant, from
    // AfterGetEponaSong on; CoopQuests::LiveWants leaves the quest to it, so nothing is asked twice.
    const CoopQuest::Quest* epona = nullptr;
    for (const auto& q : CoopQuest::Quests()) {
        if (q.hash == kEpona) epona = &q;
    }
    REQUIRE(epona != nullptr);
    std::map<std::uint32_t, std::uint32_t> at;
    for (const char* step : {"ReadyForGetEponaSong", "AfterGetEponaSong", "Complete"}) {
        at[kEpona] = host::flag_hash(step);
        CHECK(WantOf(CoopQuests::LiveWants(Reader(at)), "Get_Epona") == nullptr);
    }
    at[kEpona] = host::flag_hash("ReadyForGetEponaSong");
    CHECK_FALSE(CoopQuest::LiveWant(*epona, Reader(at)).has_value());
    at[kEpona] = host::flag_hash("Complete");
    const auto w = CoopQuest::LiveWant(*epona, Reader(at));
    REQUIRE(w.has_value());
    CHECK(w->challenge == host::flag_hash("Get_Epona"));
    CHECK(w->step == host::flag_hash("Complete"));
}

TEST_CASE("quests live: a mid step goes as it is (Meet_GreatFairy GoToFountain)") {
    std::map<std::uint32_t, std::uint32_t> at;
    at[kFairy] = host::flag_hash("GoToFountain");
    const auto wants = CoopQuests::LiveWants(Reader(at));
    REQUIRE(wants.size() == 1);
    CHECK(wants[0].name == "Meet_GreatFairy");
    CHECK(wants[0].step == host::flag_hash("GoToFountain"));
}

namespace {

constexpr std::uint32_t kRaceRunning = 0xa253721cu;  // LonLonRanch_PlayingGambleRace

// Game, with the game's race flag (LonLonRanch_PlayingGambleRace) read through the store, as the hook does.
struct RanchGame : Game {
    std::map<std::uint32_t, bool> bools;
    CoopQuests::Store ranch{
        inner,
        [this](std::uint32_t hash) -> std::optional<std::uint32_t> {
            const auto it = enums.find(hash);
            if (it == enums.end()) return std::nullopt;
            return it->second;
        },
        [this](std::uint32_t hash, std::uint32_t value) {
            if (!enums.contains(hash)) return false;
            enums[hash] = value;
            ++enum_writes;
            return true;
        },
        [this](std::uint32_t hash) -> std::optional<bool> {
            const auto it = bools.find(hash);
            if (it == bools.end()) return std::nullopt;
            return it->second;
        }};
};

} // namespace

TEST_CASE("quests: row 150: Get_Epona's end waits only while a race against Ingo runs in our game") {
    CHECK(host::flag_hash("LonLonRanch_PlayingGambleRace") == kRaceRunning);
    const auto key = Key(kEpona);
    const proto::FlagEntry complete{key, proto::FlagKind::int32,
                                    static_cast<std::uint32_t>(RankOf(kEpona, "Complete"))};
    for (const char* step : {"GambleRacePlaying", "AfterWonGambleRace"}) {
        // The race runs (the game's own flow set the flag at its start): held, tried again.
        RanchGame racing;
        racing.step(kEpona, step);
        racing.bools[kRaceRunning] = true;
        CHECK(racing.ranch.busy(key));
        CHECK_FALSE(racing.ranch.write(complete));
        CHECK(racing.at(kEpona, step));
        // The flag unread (GameData not up yet): held as well.
        RanchGame unread;
        unread.step(kEpona, step);
        CHECK(unread.ranch.busy(key));
        CHECK_FALSE(unread.ranch.write(complete));
        // The player report's save: Dm_LonLon_0040 (another player's win) played here left the quest at
        // AfterWonGambleRace with no race and no horse. No race runs: the group's end is taken.
        RanchGame stuck;
        stuck.step(kEpona, step);
        stuck.bools[kRaceRunning] = false;
        CHECK_FALSE(stuck.ranch.busy(key));
        CHECK(stuck.ranch.write(complete));
        CHECK(stuck.at(kEpona, "Complete"));
        // The host's save load (Resync from host) gives the same.
        RanchGame resynced;
        resynced.step(kEpona, step);
        resynced.bools[kRaceRunning] = false;
        CHECK(resynced.ranch.write_exact(complete));
        CHECK(resynced.at(kEpona, "Complete"));
    }
    // Earlier steps never depended on the race flag.
    RanchGame before;
    before.step(kEpona, "AfterTalkMalon");
    before.bools[kRaceRunning] = true;
    CHECK_FALSE(before.ranch.busy(key));
    CHECK(before.ranch.write(complete));
    CHECK(before.at(kEpona, "Complete"));
}

namespace {

// A game with a horse list (OwnedHorseList.ActorName, 10 elements) and the hook's EnsureEpona in small: she is
// registered at the first empty element when the queue lets us (`room`).
struct HorseGame : Game {
    std::vector<std::optional<std::string>> horses = std::vector<std::optional<std::string>>(10, std::string());
    bool room = true;
    int registrations = 0;
    bool ensure() {
        const auto check = CoopQuests::CheckEpona([this](std::uint32_t i) { return horses.at(i); });
        if (check.state == CoopQuests::EponaHorse::owned || check.state == CoopQuests::EponaHorse::full) return true;
        if (check.state == CoopQuests::EponaHorse::unread || !room) return false;
        horses.at(check.free) = CoopQuests::kEponaActor;
        ++registrations;
        return true;
    }
    CoopQuests::Store horse_store{
        inner,
        [this](std::uint32_t hash) -> std::optional<std::uint32_t> {
            const auto it = enums.find(hash);
            if (it == enums.end()) return std::nullopt;
            return it->second;
        },
        [this](std::uint32_t hash, std::uint32_t value) {
            if (!enums.contains(hash)) return false;
            enums[hash] = value;
            ++enum_writes;
            return true;
        },
        nullptr, [this] { return ensure(); }};
};

} // namespace

TEST_CASE("quests: row 294: owning Epona is OwnedHorseList, read from the game's own data") {
    CHECK(CoopQuests::kGetEpona == kEpona);
    CHECK(host::flag_hash("Complete") == CoopQuests::kGetEponaComplete);
    CHECK(Q(kEpona).steps.back() == std::string("Complete"));
    const auto list = [](std::vector<std::optional<std::string>> v) {
        return CoopQuests::CheckEpona([v](std::uint32_t i) { return v.at(i); });
    };
    std::vector<std::optional<std::string>> empty(10, std::string());
    auto c = list(empty);
    CHECK(c.state == CoopQuests::EponaHorse::missing);
    CHECK(c.free == 0u);
    auto won = empty;
    won[0] = "Animal_Epona_Adult";  // the owner's wrld_03 and the defeated-Ganon save: element 0
    CHECK(list(won).state == CoopQuests::EponaHorse::owned);
    auto other = empty;
    other[0] = "Animal_Horse_Other";
    c = list(other);
    CHECK(c.state == CoopQuests::EponaHorse::missing);
    CHECK(c.free == 1u);
    std::vector<std::optional<std::string>> full(10, std::string("Animal_Horse_Other"));
    CHECK(list(full).state == CoopQuests::EponaHorse::full);
    auto unread = won;
    unread[0] = std::nullopt;  // nothing decided while an element is unread
    CHECK(list(unread).state == CoopQuests::EponaHorse::unread);
}

TEST_CASE("quests: row 294: Get_Epona's shared end comes only with the horse") {
    const auto key = Key(kEpona);
    const proto::FlagEntry complete{key, proto::FlagKind::int32,
                                    static_cast<std::uint32_t>(RankOf(kEpona, "Complete"))};
    // The player report: the guest won her; the host (no horse, before the race) takes the end. Her
    // registration comes first, then Complete.
    HorseGame host;
    host.step(kEpona, "AfterTalkMalon");
    CHECK(host.horse_store.write(complete));
    CHECK(host.at(kEpona, "Complete"));
    CHECK(host.horses[0] == std::string("Animal_Epona_Adult"));
    CHECK(host.registrations == 1);

    // The game's queue has no room for us: the end is held (tried again), the step untouched.
    HorseGame busy;
    busy.step(kEpona, "ReadyForGambleRace");
    busy.room = false;
    CHECK_FALSE(busy.horse_store.write(complete));
    CHECK(busy.at(kEpona, "ReadyForGambleRace"));
    CHECK(busy.enum_writes == 0);
    busy.room = true;
    CHECK(busy.horse_store.write(complete));
    CHECK(busy.at(kEpona, "Complete"));

    // The host's save load (write_exact) too: a game that takes the end gets her.
    HorseGame loaded;
    loaded.step(kEpona, "NotReady");
    CHECK(loaded.horse_store.write_exact(complete));
    CHECK(loaded.horses[0] == std::string("Animal_Epona_Adult"));

    // A game that won her itself: nothing registered again.
    HorseGame own;
    own.step(kEpona, "Complete");
    own.horses[0] = std::string("Animal_Epona_Adult");
    CHECK(own.horse_store.write(complete));
    CHECK(own.registrations == 0);

    // Another player's step before the end moves nothing and registers nothing.
    HorseGame early;
    early.step(kEpona, "AfterTalkMalon");
    CHECK(early.horse_store.write(proto::FlagEntry{key, proto::FlagKind::int32,
                                                   static_cast<std::uint32_t>(RankOf(kEpona, "ReadyForGambleRace"))}));
    CHECK(early.registrations == 0);
    CHECK(early.at(kEpona, "AfterTalkMalon"));
}

// fix-quests-sage-sync: SageOfShadow, SageOfSpirit and SageOfWater are shared.
namespace {
constexpr std::uint32_t kShadow = 0x7a91dbd5u;  // Step_SageOfShadow's Enum
constexpr std::uint32_t kSpirit = 0x19189e9du;
constexpr std::uint32_t kWater = 0x560a64afu;
}  // namespace

TEST_CASE("quests: sages: each hash is flag_hash of its Enum's name, in the table") {
    CHECK(host::flag_hash("Step_SageOfShadow") == kShadow);
    CHECK(host::flag_hash("Step_SageOfSpirit") == kSpirit);
    CHECK(host::flag_hash("Step_SageOfWater") == kWater);
    CHECK(std::string(Q(kShadow).name) == "SageOfShadow");
    CHECK(std::string(Q(kSpirit).name) == "SageOfSpirit");
    CHECK(std::string(Q(kWater).name) == "SageOfWater");
    for (std::uint32_t h : {kShadow, kSpirit, kWater}) {
        for (const char* s : Q(h).own) CHECK_MESSAGE(CoopQuests::Rank(Q(h), host::flag_hash(s)).has_value(), s);
    }
}

TEST_CASE("quests: sages: every step the flows reach in sequence has a rising rank") {
    const std::vector<std::pair<std::uint32_t, std::vector<const char*>>> paths{
        // Shadow, both branches of the Nocturne scene (Lens in the pouch or not).
        {kShadow, {"Ready", "GoToDungeon", "GetGlassTruth", "MeetBoss", "BattleOnShip", "BeforeBossRoom",
                   "DefeatBoss", "GoToWarpPoint", "Complete"}},
        {kShadow, {"Ready", "GotGlassTruth", "MeetBoss"}},
        {kShadow, {"GotGlassTruth", "GetGlassTruth"}},  // max of the two names: neither skips work
        {kSpirit, {"Ready", "Step01", "Step02", "Step03", "Step04", "Step05", "Step05_01", "Step05_02",
                   "Step05_03", "Step06", "Step07", "Step07_00", "Step08", "Step08_01", "Step09", "Step09_01",
                   "Step10", "Complete"}},
        {kSpirit, {"Step07", "Step07_pre00", "Step07_00"}},
        {kWater, {"Ready", "Step00", "Step01", "Step03", "Step04", "Step05", "Step06", "Step07", "Step07_00",
                  "Step07_1", "Step07_1_Safety", "Step07_2", "Step08", "Complete"}},
    };
    for (const auto& [quest, steps] : paths) {
        for (std::size_t i = 1; i < steps.size(); ++i) {
            CHECK_MESSAGE(RankOf(quest, steps[i - 1]) < RankOf(quest, steps[i]), steps[i]);
        }
    }
}

TEST_CASE("quests: sages: a fight step reads as the step below it and is never written to another game") {
    Game g;
    g.step(kWater, "Step07_00");  // Dark Link's room
    auto e = g.store.read(Key(kWater));
    REQUIRE(e.has_value());
    CHECK(static_cast<std::int32_t>(e->value) == RankOf(kWater, "Step07"));
    g.step(kShadow, "DefeatBoss");
    e = g.store.read(Key(kShadow));
    REQUIRE(e.has_value());
    CHECK(static_cast<std::int32_t>(e->value) == RankOf(kShadow, "MeetBoss"));

    Game other;
    other.step(kShadow, "MeetBoss");
    const auto entry = [](std::uint32_t q, const char* s) {
        return proto::FlagEntry{Key(q), proto::FlagKind::int32, static_cast<std::uint32_t>(RankOf(q, s))};
    };
    CHECK_FALSE(other.store.write(entry(kShadow, "BattleOnShip")));
    CHECK(other.at(kShadow, "MeetBoss"));
    CHECK(other.enum_writes == 0);
}

TEST_CASE("quests: sages: the step a boss's death sets is shared: a host save past the kill never reads as before it") {
    // CoopBossBeaten's "step after the boss" (Morpha Step08, Bongo Bongo GoToWarpPoint, Twinrova Step10): read as
    // itself, so the host's FLAG_RESET never puts a guest before the boss (HostReset would bring it back there).
    const std::vector<std::pair<std::uint32_t, const char*>> kills{
        {kWater, "Step08"}, {kShadow, "GoToWarpPoint"}, {kSpirit, "Step10"}};
    for (const auto& [quest, step] : kills) {
        CAPTURE(step);
        CHECK_FALSE(CoopQuests::OwnStep(Q(quest), RankOf(quest, step)));
        Game host;
        host.step(quest, step);
        const auto e = host.store.read(Key(quest));
        REQUIRE(e.has_value());
        CHECK(static_cast<std::int32_t>(e->value) == RankOf(quest, step));
        Game guest;  // beaten in the guest's game too, now at the sage's scene: the host's save load sets it exactly
        guest.step(quest, "Complete");
        CHECK(guest.store.write_exact(*e));
        CHECK(guest.at(quest, step));
        Game behind;  // a game before the boss takes the kill's step (as for Phantom Ganon and Volvagia)
        behind.step(quest, "Ready");
        CHECK(behind.store.write(*e));
        CHECK(behind.at(quest, step));
    }
}

TEST_CASE("quests: sages: a game in its own fight is held, then raised once it moves on") {
    Game g;
    g.step(kSpirit, "Step09_01");  // Twinrova
    const proto::FlagEntry complete{Key(kSpirit), proto::FlagKind::int32,
                                    static_cast<std::uint32_t>(RankOf(kSpirit, "Complete"))};
    CHECK_FALSE(g.store.write(complete));
    CHECK(g.store.busy(Key(kSpirit)));
    CHECK(g.at(kSpirit, "Step09_01"));
    g.step(kSpirit, "Step08_01");  // e.g. left the fight (save load)
    CHECK_FALSE(g.store.busy(Key(kSpirit)));
    CHECK(g.store.write(complete));
    CHECK(g.at(kSpirit, "Complete"));
}

TEST_CASE("quests: sages: re-entry steps never lower or jump a peer") {
    std::optional<host::SharedFlags> list;
    CoopQuests::Merge(list, true);
    Game a;
    Game b;
    for (Game* g : {&a, &b}) {
        for (const auto& q : CoopQuests::Quests()) g->step(q.hash, "NotReady");
    }
    a.step(kWater, "Step07_1");
    b.step(kWater, "Step07_1");
    a.step(kSpirit, "Step08_01");
    b.step(kSpirit, "Step08_01");
    host::FlagWatcher wa(*list, host::FlagRole::player);
    host::FlagWatcher wb(*list, host::FlagRole::player);
    wa.frame(a.store);
    wb.frame(b.store);

    // A walks into the Water Temple again: its door sets Step06. A lower value
    // written to B is kept higher; nothing is sent past Step07_1.
    a.step(kWater, "Step06");
    for (const auto& out : wa.frame(a.store)) {
        proto::Message m;
        REQUIRE(proto::decode(out.bytes, m) == proto::Error::none);
        if (const auto* set = std::get_if<proto::FlagSet>(&m)) {
            wb.receive(proto::Message{proto::FlagState{1, set->flags}});
        }
    }
    wb.frame(b.store);
    CHECK(b.at(kWater, "Step07_1"));
    // The group's higher step comes back to A (the host's max).
    proto::FlagSnapshot snap;
    snap.flags = {{Key(kWater), proto::FlagKind::int32, static_cast<std::uint32_t>(RankOf(kWater, "Step07_1"))}};
    wa.receive(proto::Message{snap});
    wa.frame(a.store);
    CHECK(a.at(kWater, "Step07_1"));

    // Spirit Step07_00 (adult arrival) written to a game at Step08_01 keeps it.
    const proto::FlagEntry low{Key(kSpirit), proto::FlagKind::int32,
                               static_cast<std::uint32_t>(RankOf(kSpirit, "Step07_00"))};
    CHECK(b.store.write(low));
    CHECK(b.at(kSpirit, "Step08_01"));
}

TEST_CASE("quests: sages: a player who joins late takes the group step") {
    std::optional<host::SharedFlags> list;
    CoopQuests::Merge(list, true);
    Game guest;
    for (const auto& q : CoopQuests::Quests()) guest.step(q.hash, "NotReady");
    guest.step(kShadow, "Ready");
    host::FlagWatcher wg(*list, host::FlagRole::player);
    wg.frame(guest.store);
    proto::FlagSnapshot snap;
    snap.flags = {{Key(kShadow), proto::FlagKind::int32, static_cast<std::uint32_t>(RankOf(kShadow, "MeetBoss"))},
                  {Key(kSpirit), proto::FlagKind::int32, static_cast<std::uint32_t>(RankOf(kSpirit, "Step05_02"))}};
    wg.receive(proto::Message{snap});
    wg.frame(guest.store);
    CHECK(guest.at(kShadow, "MeetBoss"));
    CHECK(guest.at(kSpirit, "Step05_02"));  // floor 0: a game not started takes the step too
}

TEST_CASE("quests: sages: off (LICHII_COOP_QUESTS=0) shares none of them") {
    std::optional<host::SharedFlags> list;
    CHECK(CoopQuests::Merge(list, false) == 0);
    CHECK_FALSE(list.has_value());
}

// design-boss-softlocks-0144 P2: the dungeon latch for shared quest steps (CoopQuests::StepLatch).
namespace {
using Latch = CoopQuests::StepLatch;
using Why = CoopQuests::StepLatch::Why;
struct Feed {
    Latch latch;
    std::uint64_t now = 1000;
    std::vector<Why> changes;
    // step frames of 100 ms in one state
    void run(std::optional<std::string_view> scene, bool link, bool in_event, std::uint64_t ms, bool title = false) {
        for (std::uint64_t t = 0; t < ms; t += 100) {
            Latch::Tick tick;
            tick.scene = scene;
            tick.dungeon = scene && (*scene == "WaterTemple" || *scene == "FireTemple");
            tick.link = link;
            tick.in_event = in_event;
            tick.title = title;
            tick.now_ms = now;
            if (const auto why = latch.Frame(tick)) changes.push_back(*why);
            now += 100;
        }
    }
};
}  // namespace

TEST_CASE("quests: latch: pad -> load -> SageRoom -> load -> arrival event: held all the way, let go 3 s after") {
    Feed f;
    f.run("WaterTemple", true, false, 5000);
    CHECK(f.latch.Holding());
    f.run("WaterTemple", true, true, 2000);   // the pad's warp
    f.run(std::nullopt, false, false, 4000);  // the load: before, the hold let go here (Link and scene unread)
    CHECK(f.latch.Holding());
    f.run("SageRoom", false, false, 1000);
    f.run("SageRoom", true, true, 20000);     // the Medallion scene
    f.run("SageRoom", true, false, 5000);     // SageRoom free: still held (not out yet)
    CHECK(f.latch.Holding());
    f.run(std::nullopt, false, false, 4000);  // the load to the lake, white cover
    f.run("HyruleField", true, false, 2900);  // Link reads before the boot event: under 3 s
    f.run("HyruleField", true, true, 30000);  // Demo_SageOfWater_Arrive_WaterSerenade (lake fills)
    CHECK(f.latch.Holding());
    f.run("HyruleField", true, false, 2900);
    CHECK(f.latch.Holding());
    f.run("HyruleField", true, false, 200);
    CHECK_FALSE(f.latch.Holding());
    REQUIRE(f.changes.size() == 2);
    CHECK(f.changes[0] == Why::held);
    CHECK(f.changes[1] == Why::settled);
}

TEST_CASE("quests: latch: walking out of a dungeon's front door: let go after 3 s") {
    Feed f;
    f.run("FireTemple", true, false, 3000);
    f.run(std::nullopt, false, false, 2000);
    f.run("DeathMtCrater", true, false, 2900);
    CHECK(f.latch.Holding());
    f.run("DeathMtCrater", true, false, 200);
    CHECK_FALSE(f.latch.Holding());
    CHECK(f.changes.back() == Why::settled);
}

TEST_CASE("quests: latch: a step that arrives in the load after the dungeon is held (the pisces order)") {
    Feed f;
    f.run("WaterTemple", true, false, 1000);
    f.run(std::nullopt, false, false, 300);  // "scene load began" ... the step arrives ... "scene load ended"
    CHECK(f.latch.Holding());
}

TEST_CASE("quests: latch: an event breaks the 3 s") {
    Feed f;
    f.run("WaterTemple", true, false, 1000);
    f.run("HyruleField", true, false, 2000);
    f.run("HyruleField", true, true, 500);
    f.run("HyruleField", true, false, 2900);
    CHECK(f.latch.Holding());
    f.run("HyruleField", true, false, 200);
    CHECK_FALSE(f.latch.Holding());
}

TEST_CASE("quests: latch: caps: no Link for 90 s, or 5 min since we left the dungeon") {
    Feed a;
    a.run("WaterTemple", true, false, 1000);
    a.run(std::nullopt, false, false, Latch::kNoLinkMs - 100);
    CHECK(a.latch.Holding());
    a.run(std::nullopt, false, false, 200);
    CHECK_FALSE(a.latch.Holding());
    CHECK(a.changes.back() == Why::no_link);

    Feed b;
    b.run("WaterTemple", true, false, 1000);
    b.run("HyruleField", true, true, Latch::kLeftMs - 100);  // one long event
    CHECK(b.latch.Holding());
    b.run("HyruleField", true, true, 200);
    CHECK_FALSE(b.latch.Holding());
    CHECK(b.changes.back() == Why::too_long);
}

TEST_CASE("quests: latch: never held outside dungeons, the title and a save load reset it") {
    Feed f;
    f.run("HyruleField", true, false, 5000);
    f.run(std::nullopt, false, false, 2000);
    CHECK_FALSE(f.latch.Holding());
    CHECK(f.changes.empty());
    f.run("WaterTemple", true, false, 1000);
    CHECK(f.latch.Holding());
    f.run(std::nullopt, false, false, 100, true);
    CHECK_FALSE(f.latch.Holding());
    CHECK(f.changes.back() == Why::reset);
    f.run("WaterTemple", true, false, 1000);
    CHECK(f.latch.Reset() == Why::reset);
    CHECK_FALSE(f.latch.Reset().has_value());
}

// Row 1949 ("Cannot exit right now." at every continue, 0.15.1): a step whose RSDB Challenge row arms the game's
// GameSafety NoEscape box (IsBossBattle under the quest's GameSafetySetting, or a ReplaceGameSafetySetting with a box)
// is each game's own: read as the step below, never written into another game's GameData (from there the host's
// autosave kept it, and the next load warped Link into the boss room).
TEST_CASE("quests: row 1949: every step that arms the game's no-escape box is the game's own") {
    constexpr std::uint32_t kStoneWater = 0x5bca02a6u;  // Get_StoneOfWater (Jabu-Jabu)
    constexpr std::uint32_t kSageFire = 0xeea87aecu;
    constexpr std::uint32_t kSageForest = 0xa9632ccau;
    constexpr std::uint32_t kStorm = 0x7a5b9537u;  // SubEvent_GetStormSong
    const std::vector<std::pair<std::uint32_t, const char*>> boxes{
        {kFire, "BossBattle"},          {kForest, "DefeatBoss"},     {kStoneWater, "Step12"},
        {kStoneWater, "Step13_01"},     {kSageFire, "DefeatBoss"},   {kSageForest, "Step08"},
        {kStorm, "BeforeBossRoom"},     {kWater, "Step07_00"},       {kWater, "Step07_2"},
        {kSpirit, "Step09_01"},         {kShadow, "BattleOnShip"},   {kShadow, "BeforeBossRoom"},
        {kShadow, "DefeatBoss"},
    };
    for (const auto& [quest, step] : boxes) {
        CAPTURE(step);
        CAPTURE(Q(quest).name);
        CHECK(CoopQuests::OwnStep(Q(quest), RankOf(quest, step)));
        const std::uint32_t below = CoopQuests::OutOfFight(quest, host::flag_hash(step));
        CHECK(below != host::flag_hash(step));
        CHECK(RankOf(quest, step) > CoopQuests::Rank(Q(quest), below).value_or(1000));
        Game fighter;  // the first player into the boss room: the box's step in its own game
        fighter.step(quest, step);
        const auto e = fighter.store.read(Key(quest));
        REQUIRE(e.has_value());
        CHECK(static_cast<std::int32_t>(e->value) < RankOf(quest, step));
        Game elsewhere;  // another player, before the boss: never given the fight's step
        elsewhere.step(quest, "Ready");
        (void)elsewhere.store.write(proto::FlagEntry{Key(quest), proto::FlagKind::int32,
                                                     static_cast<std::uint32_t>(RankOf(quest, step))});
        CHECK_FALSE(elsewhere.at(quest, step));
    }
    // The steps a boss's death sets stay shared (a host save past the kill never reads as before it).
    const std::vector<std::pair<std::uint32_t, const char*>> kills{
        {kFire, "EscapeDungeon"}, {kForest, "GoToWarpPoint"}, {kStoneWater, "Step14"},
        {kSageFire, "GoToWarpPoint"}, {kSageForest, "Step09"}};
    for (const auto& [quest, step] : kills) {
        CAPTURE(step);
        CHECK_FALSE(CoopQuests::OwnStep(Q(quest), RankOf(quest, step)));
        CHECK(CoopQuests::OutOfFight(quest, host::flag_hash(step)) == host::flag_hash(step));
    }
    // Gohma's fight reads as MeetBoss: the step a save made before her room holds (A256: GoToBossRoom is own too).
    CHECK(CoopQuests::OutOfFight(kForest, host::flag_hash("DefeatBoss")) == host::flag_hash("MeetBoss"));
    CHECK(CoopQuests::OutOfFight(0x12345678u, 0x9u) == 0x9u);  // not a shared quest: as it is
}

// A256 (saving refused for good): at a step whose RSDB Challenge row is IsMiniGame the game's GameSafety manager
// refuses every save. Such a step on the way to a boss, shared into another game's GameData, was saved there and gave
// that game's manager the step at the next load, with Link far from the room that ends it.
TEST_CASE("quests: A256: a step on the way to a boss that blocks saving is the game's own") {
    constexpr std::uint32_t kSageForest = 0xa9632ccau;
    constexpr std::uint32_t kStorm = 0x7a5b9537u;
    struct Row {
        std::uint32_t quest;
        const char* step;
        const char* before;  // the step a save holds, from which the game sets `step` itself
        const char* after;   // a shared step past it
    };
    const std::vector<Row> rows{{kForest, "GoToBossRoom", "MeetBoss", "GoToWarpPoint"},
                                {kSageForest, "Step06_1_1", "Step06_1_0", "Step06_1_2"},
                                {kSageForest, "Step07", "Step06_2", "Step09"},
                                {kStorm, "step04", "step03", "step05"}};
    for (const Row& r : rows) {
        CAPTURE(r.step);
        CHECK(CoopQuests::OwnStep(Q(r.quest), RankOf(r.quest, r.step)));
        CHECK(CoopQuests::OutOfFight(r.quest, host::flag_hash(r.step)) == host::flag_hash(r.before));
        const auto entry = [&](const char* s) {
            return proto::FlagEntry{Key(r.quest), proto::FlagKind::int32,
                                    static_cast<std::uint32_t>(RankOf(r.quest, s))};
        };
        Game there;  // the player at the step: shown as the step before it
        there.step(r.quest, r.step);
        const auto shown = there.store.read(Key(r.quest));
        REQUIRE(shown.has_value());
        CHECK(static_cast<std::int32_t>(shown->value) == RankOf(r.quest, r.before));
        // Not held there as in a fight: it may have left the place, and takes a shared step past it, never one below.
        CHECK_FALSE(there.store.busy(Key(r.quest)));
        CHECK(there.store.write(entry(r.before)));
        CHECK(there.at(r.quest, r.step));
        CHECK(there.store.write(entry(r.after)));
        CHECK(there.at(r.quest, r.after));
        Game elsewhere;  // another player: never given it, given the shared step past it
        elsewhere.step(r.quest, r.before);
        (void)elsewhere.store.write(entry(r.step));
        CHECK(elsewhere.at(r.quest, r.before));
        CHECK(elsewhere.store.write(entry(r.after)));
        CHECK(elsewhere.at(r.quest, r.after));
    }
}

TEST_CASE("quests: the store passes on what the ones under it know and refuse (rows 1180, 2207)") {
    class Under final : public host::FlagStore {
    public:
        std::optional<proto::FlagEntry> read(host::FlagKey) override { return std::nullopt; }
        bool write(const proto::FlagEntry&) override { return false; }
        bool holds_exact(const proto::FlagEntry&) override { return true; }
        Known known(host::FlagKey) override { return Known::no; }
        const char* refusal() override { return "under"; }
    } under;
    CoopQuests::Store store(
        under, [](std::uint32_t) { return std::optional<std::uint32_t>{}; },
        [](std::uint32_t, std::uint32_t) { return false; });
    const proto::FlagEntry other{host::FlagKey(0x12345678u, 0), proto::FlagKind::boolean, 1};
    CHECK(store.known(other.key) == host::FlagStore::Known::no);
    CHECK(store.holds_exact(other));
    CHECK_FALSE(store.write(other));
    CHECK(std::string(store.refusal()) == "under");
    CHECK_FALSE(store.write({host::FlagKey(CoopQuests::Quests().front().hash, 0), proto::FlagKind::int32, 1}));
    CHECK(std::string(store.refusal()).starts_with("CoopQuests::Store"));
}

TEST_CASE("quests: the Lost Dog's line says what is missing (fix-seed-lost-dog-ready-0153)") {
    // Said in the scene the game names, which has the age in it (coop_teleport.h: "Market" is no scene).
    CHECK(CoopQuests::InLostDogScene("Market_Child"));
    CHECK_FALSE(CoopQuests::InLostDogScene("Market_Adult"));
    CHECK_FALSE(CoopQuests::InLostDogScene("Market"));
    CHECK_FALSE(CoopQuests::InLostDogScene(std::nullopt));
    CHECK(proto::flag_hash("SubEvent_FindRichard") == CoopQuests::kLostDogLive);
    CHECK(CoopQuests::SeedQuests().size() == 3);
    CHECK(CoopQuests::IsSeedQuest(CoopQuests::kLostDog));
    const std::string head =
        "Lost Dog in the Market (at night, once Zelda's Letter was shown to the Kakariko guard): letter ";
    const std::uint32_t not_ready = host::flag_hash("NotReady"), ready = host::flag_hash("Ready");
    // The report's case: past the gate by the Lost Woods, the letter never shown.
    CHECK(CoopQuests::LostDogLine({false, not_ready, not_ready, 20u * 3600u}) ==
          head + "not shown, quest NotReady (live NotReady), night");
    CHECK(CoopQuests::LostDogLine({true, ready, ready, 14u * 3600u}) == head + "shown, quest Ready (live Ready), day");
    CHECK(CoopQuests::LostDogLine({true, ready, ready, 6u * 3600u - 1}) == head + "shown, quest Ready (live Ready), night");
    CHECK(CoopQuests::LostDogLine({true, ready, ready, 18u * 3600u}) == head + "shown, quest Ready (live Ready), night");
    // A letter shown with the quest still NotReady: our game's own manager did not move it.
    CHECK(CoopQuests::LostDogLine({true, not_ready, not_ready, 0u}) ==
          head + "shown, quest NotReady (live NotReady), night");
    CHECK(CoopQuests::LostDogLine({}) == head + "not read, quest not read (live not read), the time is not read");
    CHECK(CoopQuests::LostDogLine({true, 0x1234u, ready, 0u}) == head + "shown, quest another step (live Ready), night");
}
