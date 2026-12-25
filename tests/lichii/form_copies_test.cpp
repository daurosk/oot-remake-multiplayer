// Tests for enemy forms in co-op, the pure part (lichii/hook/coop_form_copies.cpp, row 342 P3).
#include <doctest/doctest.h>
#include "coop_test_paths.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <ostream>
#include <set>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_enemy_forms_game.h"
#include "coop_form_copies.h"
#include "coop_form_swap_effect.h"

using namespace CoopFormCopies;
namespace proto = coop::protocol;

namespace {

proto::BossAction Act(std::int32_t verb, float x = 0.0f) {
    proto::BossAction a;
    a.verb = verb;
    a.places[0] = proto::Vec3{x, 0.0f, 0.0f};
    return a;
}

proto::PlayerForm On(std::uint8_t player, std::uint32_t epoch, std::string scene = "HyruleField",
                     std::string kind = "Enemy_Stalchild") {
    return proto::PlayerForm{player, epoch, true, std::move(kind), std::move(scene)};
}

proto::PlayerForm Off(std::uint8_t player, std::uint32_t epoch) { return proto::PlayerForm{player, epoch, false, "", ""}; }

const std::set<std::string> kPack{"CoopForm_Stalchild", "CoopFormCopy_Stalchild"};
const std::optional<std::string> kField{"HyruleField"};

// The sender's moves as relayed to player `n`.
proto::FormMoves Relayed(proto::FormMoves m, std::uint8_t n) {
    m.player_number = n;
    return m;
}

}  // namespace

TEST_CASE("form copies: the copy actor is the pack's name of the kind") {
    CHECK(CopyActorFor("Enemy_Stalchild") == std::optional<std::string>{"CoopFormCopy_Stalchild"});
    CHECK_FALSE(CopyActorFor("Enemy_"));
    CHECK_FALSE(CopyActorFor("CoopForm_Stalchild"));
    CHECK_FALSE(CopyActorFor(""));
    CHECK(WorldVerb(32));
    CHECK(WorldVerb(33));
    CHECK(WorldVerb(134));
    CHECK(WorldVerb(141));
    CHECK_FALSE(WorldVerb(1));    // Walk: the sender's
    CHECK_FALSE(WorldVerb(112));  // BasicAttack: the sender's
}

TEST_CASE("form copies: the sender says its form on change, every 5 s, after a join, and off once") {
    Sender s;
    Sender::Ours none;
    CHECK_FALSE(s.Tick(none, false, 0).form);  // never in a form: nothing (solo, forms off, an old peer's view)
    CHECK_FALSE(s.Tick(none, true, 10).form);

    Sender::Ours ours{true, 1, "Enemy_Stalchild", "HyruleField"};
    auto out = s.Tick(ours, false, 100);
    REQUIRE(out.form);
    CHECK(*out.form == proto::PlayerForm{proto::kPlayerSelf, 1, true, "Enemy_Stalchild", "HyruleField"});
    CHECK_FALSE(out.moves);  // no move taken yet
    CHECK_FALSE(s.Tick(ours, false, 200).form);
    CHECK(s.Tick(ours, true, 300).form);  // a player joined
    CHECK_FALSE(s.Tick(ours, false, 400).form);
    CHECK(s.Tick(ours, false, 300 + proto::kPlayerFormRepeatMs).form);  // the repeat
    ours.scene = "LonLonRanch";
    out = s.Tick(ours, false, 6000);
    REQUIRE(out.form);
    CHECK(out.form->scene == "LonLonRanch");

    ours.on = false;
    out = s.Tick(ours, false, 7000);
    REQUIRE(out.form);
    CHECK(*out.form == Off(proto::kPlayerSelf, 1));
    CHECK_FALSE(s.Tick(ours, false, 8000).form);  // said once
    CHECK_FALSE(s.Tick(ours, true, 9000).form);   // a joiner needs no off
    // Every message the sender makes is a good one.
    CHECK(proto::encode(proto::Message{*out.form}).has_value());

    Sender::Ours bad{true, 0, "Enemy_Stalchild", "HyruleField"};  // (no epoch: never sent as on)
    Sender fresh;
    CHECK_FALSE(fresh.Tick(bad, false, 0).form);
    bad = {true, 2, "Enemy_Stalchild", ""};  // (no scene read)
    CHECK_FALSE(fresh.Tick(bad, false, 0).form);
}

TEST_CASE("form copies: the sender's moves, the newest eight of the epoch, at each new one and 5 a second") {
    Sender s;
    Sender::Ours ours{true, 3, "Enemy_Stalchild", "HyruleField"};
    s.Taken(3, Act(1));
    auto out = s.Tick(ours, false, 0);
    REQUIRE(out.moves);
    CHECK(out.moves->epoch == 3);
    CHECK(out.moves->seq == 1);
    REQUIRE(out.moves->recent.size() == 1);
    CHECK(out.moves->recent[0].action == Act(1));
    CHECK_FALSE(s.Tick(ours, false, 50).moves);
    CHECK(s.Tick(ours, false, Sender::kMovesRepeatMs).moves);  // the repeat (a lost one loses no move)
    for (int i = 0; i < 10; ++i) {
        s.Taken(3, Act(112, static_cast<float>(i)));
    }
    out = s.Tick(ours, false, 250);
    REQUIRE(out.moves);
    CHECK(out.moves->seq == 11);
    REQUIRE(out.moves->recent.size() == proto::kMaxBossChanges);
    CHECK(out.moves->recent.front().seq == 4);
    CHECK(out.moves->recent.back().seq == 11);
    CHECK(proto::encode(proto::Message{*out.moves}).has_value());

    // A new form: its own count from 1; the old epoch's moves are never sent with it.
    ours.epoch = 4;
    out = s.Tick(ours, false, 300);
    CHECK(out.form);
    CHECK_FALSE(out.moves);
    s.Taken(4, Act(1));
    out = s.Tick(ours, false, 310);
    REQUIRE(out.moves);
    CHECK(out.moves->epoch == 4);
    CHECK(out.moves->seq == 1);
    // Off: no moves.
    ours.on = false;
    s.Taken(4, Act(1));
    CHECK_FALSE(s.Tick(ours, false, 400).moves);
}

TEST_CASE("form copies: an older game's view: no PLAYER_FORM ever, so no copy and the Link copy stays") {
    // What a game sees from a player whose game is older (it sends neither type), or from a player never in a form:
    // nothing makes a copy and nobody's Link copy is hidden.
    Copies c;
    CHECK(c.Plan(kField, kPack, 0).empty());
    CHECK(c.HideLinkOf().empty());
    // Moves alone (no PLAYER_FORM) make nothing either.
    Sender s;
    s.Taken(1, Act(1));
    const auto out = s.Tick({true, 1, "Enemy_Stalchild", "HyruleField"}, false, 0);
    REQUIRE(out.moves);
    c.Moves(Relayed(*out.moves, 2));
    CHECK(c.Plan(kField, kPack, 10).empty());
    CHECK(c.HideLinkOf().empty());
}

TEST_CASE("form copies: a copy is wanted in our scene with our pack, Link hidden only while it is live") {
    Copies c;
    c.Form(On(2, 1), 0);
    auto wants = c.Plan(kField, kPack, 0);
    REQUIRE(wants.size() == 1);
    CHECK(wants[0] == Copies::Want{2, 1, "CoopFormCopy_Stalchild", false});
    CHECK(c.HideLinkOf().empty());  // not made yet: their Link copy stays shown
    c.Live(2, 1, true);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    c.Live(2, 1, false);  // the copy went (the game deleted it)
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});  // (NEXT2-15 R4: a moment for the off and a next form)
    c.Live(2, 1, true);

    // Another scene, no scene, an old pack (no copy actor): no copy, Link shown.
    CHECK(c.Plan(std::optional<std::string>{"LonLonRanch"}, kPack, 10).empty());
    CHECK(c.HideLinkOf().empty());
    CHECK(c.Plan(std::nullopt, kPack, 20).empty());
    CHECK(c.Plan(kField, std::set<std::string>{"CoopForm_Stalchild"}, 30).empty());
    CHECK(c.HideLinkOf().empty());
    // Back in the scene: wanted again (live again only once the game says so).
    CHECK(c.Plan(kField, kPack, 40).size() == 1);
    CHECK(c.HideLinkOf().empty());
    // A kind with no copy (not an enemy name): none.
    Copies k;
    k.Form(On(3, 1, "HyruleField", "Npc_Talon"), 0);
    CHECK(k.Plan(kField, kPack, 0).empty());
}

TEST_CASE("form copies NEXT2-15 R4: a copy killed here keeps Link hidden through the off to the spirit's form") {
    Copies c;
    c.Form(On(2, 1), 0);
    REQUIRE(c.Plan(kField, kPack, 0).size() == 1);
    c.Live(2, 1, true, 0);
    c.Live(2, 1, false, 5000);  // killed on our screen, before its player says anything
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    c.Plan(kField, kPack, 5010);  // (the lost copy is given up for its epoch)
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    c.Plan(kField, kPack, 6000);  // (the owner's form still plays its death: about 1.5 s before the off)
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    c.Form(Off(2, 1), 6600);
    c.Plan(kField, kPack, 6600);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    c.Form(On(2, 2), 6620);  // the spirit
    REQUIRE(c.Plan(kField, kPack, 6620).size() == 1);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    c.Live(2, 2, true, 6640);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});

    // A lost copy with nothing after it: Link shows once the window is out.
    Copies d;
    d.Form(On(3, 1), 0);
    REQUIRE(d.Plan(kField, kPack, 0).size() == 1);
    d.Live(3, 1, true, 0);
    d.Live(3, 1, false, 100);
    d.Plan(kField, kPack, 110);
    CHECK(d.HideLinkOf() == std::set<std::uint8_t>{3});
    d.Plan(kField, kPack, 100 + Copies::kLostHoldMs - 1);
    CHECK(d.HideLinkOf() == std::set<std::uint8_t>{3});
    d.Plan(kField, kPack, 100 + Copies::kLostHoldMs);
    CHECK(d.HideLinkOf().empty());
}

TEST_CASE("form copies: back to Link, a new epoch, a player leaving, silence: the copy goes and Link shows") {
    Copies c;
    c.Form(On(2, 1), 0);
    REQUIRE(c.Plan(kField, kPack, 0).size() == 1);
    c.Live(2, 1, true);
    c.Form(Off(2, 1), 100);
    CHECK(c.Plan(kField, kPack, 100).empty());
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});  // (NEXT2-13 R4: kept hidden a moment for a next form)
    CHECK(c.Plan(kField, kPack, 100 + Copies::kBridgeOffMs).empty());
    CHECK(c.HideLinkOf().empty());
    c.Live(2, 1, true);  // (a late report of the old copy: ignored)
    CHECK(c.HideLinkOf().empty());

    c.Form(On(2, 2), 200 + Copies::kBridgeOffMs);
    auto wants = c.Plan(kField, kPack, 200 + Copies::kBridgeOffMs);
    REQUIRE(wants.size() == 1);
    CHECK(wants[0].epoch == 2);
    c.Live(2, 1, true);  // the old epoch's copy: not this one
    CHECK(c.HideLinkOf().empty());
    c.Live(2, 2, true);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});

    // Silence (their game stopped sending: crashed, cable out): off after kStaleMs.
    CHECK(c.Plan(kField, kPack, 200 + Copies::kBridgeOffMs + Copies::kStaleMs - 1).size() == 1);
    CHECK(c.Plan(kField, kPack, 200 + Copies::kBridgeOffMs + Copies::kStaleMs).empty());
    CHECK(c.HideLinkOf().empty());

    // PLAYER_LEFT.
    c.Form(On(3, 1), 20000);
    REQUIRE(c.Plan(kField, kPack, 20000).size() == 1);
    c.Live(3, 1, true);
    c.Forget(3);
    CHECK(c.Plan(kField, kPack, 20001).empty());
    CHECK(c.HideLinkOf().empty());
}

// design-copy-giveup-retry-0141 phase 2: the game glue delays the make time each frame the spawn director still makes the
// copy (asking, loading, retrying): their Link copy stays shown until the form copy is live, then it is hidden.
TEST_CASE("form copies: a copy the director still makes is not given up, Link shown until it is live") {
    Copies c;
    c.Form(On(2, 1), 0);
    REQUIRE(c.Plan(kField, kPack, 0).size() == 1);
    std::vector<Copies::Want> gave_up;
    for (std::uint64_t ms = 16; ms <= 8000; ms += 16) {
        c.Delay(2, ms);  // the director: retrying
        REQUIRE(c.Plan(kField, kPack, ms, &gave_up).size() == 1);
        CHECK(c.HideLinkOf().empty());
    }
    CHECK(gave_up.empty());
    c.Live(2, 1, true);
    CHECK(c.Plan(kField, kPack, 8016, &gave_up).size() == 1);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
}

TEST_CASE("form copies: a new connection: players who started again (lower epoch, seq from 1) are taken") {
    Copies c;
    c.Form(On(2, 7), 1000);
    proto::FormMoves old;
    old.epoch = 7;
    old.seq = 40;
    c.Moves(Relayed(old, 2));
    c.Plan(kField, kPack, 1000);
    c.Live(2, 7, true);
    c.Clear();  // (OnEvent: welcomed, reconnected)
    CHECK(c.Plan(kField, kPack, 1100).empty());
    // They left the form meanwhile and started their game again: epoch 1, seq 1.
    c.Form(On(2, 1), 1200);
    proto::FormMoves fresh;
    fresh.epoch = 1;
    fresh.seq = 1;
    c.Moves(Relayed(fresh, 2));
    const auto want = c.Plan(kField, kPack, 1200);
    REQUIRE(want.size() == 1);
    CHECK(want[0].epoch == 1);
    // The game side does so on every WELCOME, whatever the forms switch says then, and tells them ours again.
    std::ifstream in(std::string(COOP_TEST_SOURCE_DIR) + "/../lichii/hook/coop_form_copies_game.cpp", std::ios::binary);
    const std::string game((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto event = game.find("void OnEvent(");
    const auto fresh_at = game.find("EventKind::reconnected", event);
    REQUIRE(event != std::string::npos);
    REQUIRE(fresh_at != std::string::npos);
    CHECK(fresh_at < game.find("if (!SwitchOnNow())", event));
    const std::string part = game.substr(fresh_at, 400);
    CHECK(part.find("s.copies.Clear();") != std::string::npos);
    CHECK(part.find("s.resend = true;") != std::string::npos);
}

TEST_CASE("form copies: a copy not made in time is given up for its epoch, tried again in a new scene or epoch") {
    Copies c;
    c.Form(On(2, 1), 0);
    REQUIRE(c.Plan(kField, kPack, 0).size() == 1);
    std::vector<Copies::Want> gave_up;
    CHECK(c.Plan(kField, kPack, Copies::kMakeMs - 1, &gave_up).size() == 1);
    CHECK(gave_up.empty());
    CHECK(c.Plan(kField, kPack, Copies::kMakeMs, &gave_up).empty());
    REQUIRE(gave_up.size() == 1);
    CHECK(gave_up[0].player == 2);
    CHECK(c.Plan(kField, kPack, Copies::kMakeMs + 100).empty());  // not asked again: their Link copy stays
    CHECK(c.HideLinkOf().empty());
    c.Form(On(2, 1), 5000);  // the 5 s repeat of the same form: still given up
    CHECK(c.Plan(kField, kPack, 5000).empty());
    c.Form(On(2, 1, "KokiriForest"), 6000);  // they went on: tried again there
    CHECK(c.Plan(std::optional<std::string>{"KokiriForest"}, kPack, 6000).size() == 1);
    c.Form(On(2, 2, "KokiriForest"), 7000);
    CHECK(c.Plan(std::optional<std::string>{"KokiriForest"}, kPack, 7000).size() == 1);
    // A live copy is never given up.
    c.Live(2, 2, true);
    CHECK(c.Plan(std::optional<std::string>{"KokiriForest"}, kPack, 7000 + Copies::kMakeMs * 2).size() == 1);  // (within kStaleMs)
}

TEST_CASE("form copies: the copy asks each move once, in order, fresh or behind it starts from the newest") {
    Sender s;
    Copies c;
    const Sender::Ours ours{true, 1, "Enemy_Stalchild", "HyruleField"};
    c.Form(On(2, 1), 0);
    for (int i = 1; i <= 3; ++i) {
        s.Taken(1, Act(1, static_cast<float>(i)));
    }
    c.Moves(Relayed(*s.Tick(ours, false, 0).moves, 2));

    // A fresh copy (or a late joiner): the newest move only, the state now.
    auto next = c.After(2, 1, 0);
    CHECK(next.restart);
    REQUIRE(next.moves.size() == 1);
    CHECK(next.moves[0].seq == 3);
    CHECK(next.moves[0].action == Act(1, 3.0f));
    CHECK(c.After(2, 1, 3).moves.empty());  // nothing new

    s.Taken(1, Act(112));
    s.Taken(1, Act(1, 9.0f));
    c.Moves(Relayed(*s.Tick(ours, false, 10).moves, 2));
    next = c.After(2, 1, 3);
    CHECK_FALSE(next.restart);
    REQUIRE(next.moves.size() == 2);
    CHECK(next.moves[0].seq == 4);
    CHECK(next.moves[0].action.verb == 112);
    CHECK(next.moves[1].seq == 5);
    // Asked one of them (the slot was busy for the other): the rest next time, once.
    next = c.After(2, 1, 4);
    REQUIRE(next.moves.size() == 1);
    CHECK(next.moves[0].seq == 5);

    // Missed more than the message holds: from the newest.
    for (int i = 0; i < 12; ++i) {
        s.Taken(1, Act(1, static_cast<float>(i)));
    }
    c.Moves(Relayed(*s.Tick(ours, false, 20).moves, 2));
    next = c.After(2, 1, 5);
    CHECK(next.restart);
    REQUIRE(next.moves.size() == 1);
    CHECK(next.moves[0].seq == 17);

    // A late, older FORM_MOVES (unreliable) changes nothing; another epoch's moves are not this copy's.
    proto::FormMoves old{2, 1, 2, {proto::FormMove{2, Act(1), ""}}};
    c.Moves(old);
    CHECK(c.After(2, 1, 17).moves.empty());
    CHECK(c.After(2, 2, 0).moves.empty());
    // Moves of a new epoch that came before its PLAYER_FORM are kept for it.
    proto::FormMoves early{2, 2, 1, {proto::FormMove{1, Act(4), ""}}};
    c.Moves(early);
    CHECK(c.After(2, 2, 0).moves.size() == 1);
    CHECK(c.After(2, 1, 17).moves.empty());
}

TEST_CASE("form copies: three players: each copy is its own player's, one leaving changes nobody else's") {
    Copies c;
    c.Form(On(2, 1), 0);
    c.Form(On(3, 5, "HyruleField"), 0);
    c.Form(On(4, 1, "KokiriForest"), 0);
    auto wants = c.Plan(kField, kPack, 0);
    REQUIRE(wants.size() == 2);
    CHECK(wants[0].player == 2);
    CHECK(wants[1].player == 3);
    CHECK(wants[1].epoch == 5);
    c.Live(2, 1, true);
    c.Live(3, 5, true);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2, 3});
    c.Forget(2);
    CHECK(c.Plan(kField, kPack, 10).size() == 1);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{3});
    c.Clear();
    CHECK(c.Plan(kField, kPack, 20).empty());
    CHECK(c.HideLinkOf().empty());
}

TEST_CASE("form copies: the pack's copies from its manifest, only kinds the hook knows") {
    CHECK(PackCopiesIn("").empty());
    CHECK(PackCopiesIn(R"({"puppets": ["CoopFormCopy_Stalchild"]})").empty());  // not in the forms list
    CHECK(PackCopiesIn(R"({"forms": [{"actor": "CoopForm_Stalchild"}]})").empty());  // a P1 pack: no copy
    CHECK(PackCopiesIn(R"({"forms": [{"actor": "CoopForm_Stalchild"}, {"actor": "CoopFormCopy_Stalchild",
                         "copy_of": "CoopForm_Stalchild"}]})") == std::set<std::string>{"CoopFormCopy_Stalchild"});
    CHECK(PackCopiesIn(R"({"forms": [{"actor": "CoopFormCopy_Peahat"}]})").empty());  // a kind the hook does not know
}

TEST_CASE("form copies: the copy's bodies all go to layer mask 0, settled ones only, each once") {
    CHECK(BodiesToClear({}).empty());
    const std::vector<Body> now{{0x10, 0x5, true}, {0x20, 0, true}, {0x30, 0x9, false}, {0x10, 0x5, true}, {0, 1, true}};
    CHECK(BodiesToClear(now) == std::vector<std::uint64_t>{0x10});  // 0x20 already off, 0x30 pending, 0x10 once
    CHECK(BodiesToClear({{0x30, 0x9, true}}) == std::vector<std::uint64_t>{0x30});  // settled a frame later
}

TEST_CASE("form copies: a kill credit is ours only when we are the killer, then counted through our own table") {
    const auto table = [](std::string_view enemy) -> std::optional<std::uint32_t> {
        if (enemy == "Enemy_Stalchild" || enemy == "Enemy_Stalchild_Big") return 0xabcd;  // a variant folds
        return std::nullopt;
    };
    CHECK(CreditFor({3, 2, "Enemy_Stalchild_Big"}, 2, table) == std::optional<std::uint32_t>{0xabcd});
    CHECK_FALSE(CreditFor({3, 4, "Enemy_Stalchild"}, 2, table));  // another player's kill
    CHECK_FALSE(CreditFor({3, 2, "Enemy_Stalchild"}, 0, table));  // our number not known yet
    CHECK_FALSE(CreditFor({3, 2, "Npc_Talon"}, 2, table));        // no counter for it
    CHECK_FALSE(CreditFor({3, 2, "Enemy_Stalchild"}, 2, nullptr));
}

// design-forms-control-452 P4: the copy plays each move whole, never a late walk over a newer attack.
TEST_CASE("form copies P4: the move a copy asks now") {
    using CoopFormCopies::Copies;
    auto move = [](std::uint32_t seq, std::int32_t verb) {
        coop::protocol::FormMove m;
        m.seq = seq;
        m.action.verb = verb;
        return m;
    };
    // An attack seq 5 asked, then a late Walk seq 4: not asked.
    CHECK_FALSE(Copies::ToAsk({move(4, 1)}, 5));
    // The attack's end: the Wait seq 6 is asked.
    auto m = Copies::ToAsk({move(6, 40)}, 5);
    REQUIRE(m);
    CHECK(m->seq == 6u);
    // Walks before a newer attack: the attack goes now (the walks would only cut it).
    m = Copies::ToAsk({move(6, 1), move(7, 4), move(8, 112), move(9, 1)}, 5);
    REQUIRE(m);
    CHECK(m->seq == 8u);
    // Moves that play go in order: the older attack first.
    m = Copies::ToAsk({move(6, 112), move(7, 13)}, 5);
    REQUIRE(m);
    CHECK(m->seq == 6u);
    // Plain walks in order.
    m = Copies::ToAsk({move(6, 1), move(7, 1)}, 5);
    REQUIRE(m);
    CHECK(m->seq == 6u);
    CHECK_FALSE(Copies::ToAsk({}, 0));
}

// design-forms-native-463 P1 (a): a copy has no AI, so it asks its player's moves at once with no AI node (node 0, as
// the game's own node-less ask), never gated on a node learnt from its own AI and never after a brain verb is set.
TEST_CASE("form copies native P1: a live copy asks at once with no AI node") {
    using CoopFormCopies::Copies;
    proto::FormMove first;
    first.seq = 1;
    first.action = Act(112);
    first.action.changed = true;
    proto::FormMove walk;
    walk.seq = 2;
    walk.action = Act(1);
    walk.action.changed = false;
    const std::vector<proto::FormMove> pending{first, walk};
    // Its first frame live: the first move pending is asked, node 0, `changed` the move's own.
    const auto ask = Copies::AskNow(true, pending, 0);
    REQUIRE(ask);
    CHECK(ask->move.seq == 1u);
    CHECK(ask->node == 0u);
    CHECK(ask->node == Copies::kCopyNode);
    CHECK(ask->changed);
    // Not live yet: nothing asked.
    CHECK_FALSE(Copies::AskNow(false, pending, 0));
    // After the attack: the walk, with its own `changed`.
    const auto ask2 = Copies::AskNow(true, {walk}, 1);
    REQUIRE(ask2);
    CHECK(ask2->move.seq == 2u);
    CHECK_FALSE(ask2->changed);
    CHECK(ask2->node == 0u);
    // Nothing newer than what it asked: nothing.
    CHECK_FALSE(Copies::AskNow(true, {walk}, 2));
}

// design-forms-native-463 P1 (c, review A1): the victim's game knows a formed attacker's kind from its PLAYER_FORM.
TEST_CASE("form copies native P1: the kind a player's form is now") {
    Copies c;
    CHECK_FALSE(c.FormKindOf(2));  // never heard
    c.Form(On(2, 1, "HyruleField", "Enemy_Moblin"), 1000);
    REQUIRE(c.FormKindOf(2));
    CHECK(*c.FormKindOf(2) == "Enemy_Moblin");
    CHECK_FALSE(c.FormKindOf(3));
    c.Form(Off(2, 1), 2000);
    CHECK_FALSE(c.FormKindOf(2));  // their Link again
}

namespace {

// design-form-move P1: a fake guest that records every write (address -> bytes).
struct FakeGuest {
    std::map<std::uint64_t, std::vector<std::uint8_t>> writes;
    bool fail = false;
    WriteFn Fn() {
        return [this](std::uint64_t at, const void* data, std::size_t size) {
            if (fail) {
                return false;
            }
            const auto* b = static_cast<const std::uint8_t*>(data);
            writes[at].assign(b, b + size);
            return true;
        };
    }
    template <typename T>
    std::optional<T> Got(std::uint64_t at) const {
        const auto it = writes.find(at);
        if (it == writes.end() || it->second.size() != sizeof(T)) {
            return std::nullopt;
        }
        T v{};
        std::memcpy(&v, it->second.data(), sizeof v);
        return v;
    }
};

constexpr std::uint64_t kCopyActor = 0x1000;
constexpr Rows kFacingZ{1, 0, 0, 0, 1, 0, 0, 0, 1};
constexpr Rows kFacingX{0, 0, 1, 0, 1, 0, -1, 0, 0};  // turned 90 degrees about y

}  // namespace

TEST_CASE("form move P1: the copy takes its player's whole transform") {
    const Place here{1.0f, 2.0f, 3.0f};
    const Place there{4.0f, 2.0f, 3.0f};

    SUBCASE("a target with rotation: place, rows and the pending transform written, one setter call") {
        const auto plan = SnapNow(here, kFacingZ, there, kFacingX);
        REQUIRE(plan);
        CHECK(plan->place);
        CHECK(plan->rows);
        FakeGuest g;
        CHECK(WriteSnap(g.Fn(), kCopyActor, *plan, there, kFacingX));  // true = the ONE kSetMatrix call
        CHECK(g.Got<Place>(kCopyActor + 0x31c) == there);
        CHECK(g.Got<Rows>(kCopyActor + 0x328) == kFacingX);
        CHECK(g.Got<Place>(kCopyActor + 0x358) == there);
        CHECK(g.Got<Rows>(kCopyActor + 0x364) == kFacingX);
        CHECK(g.writes.size() == 4);
    }
    SUBCASE("the player turns on the spot: same place, new rows -> a set") {
        const auto plan = SnapNow(here, kFacingZ, here, kFacingX);
        REQUIRE(plan);
        CHECK(plan->rows);
        CHECK(plan->place);  // (the setter applies the whole transform: the place is written with the rows)
        FakeGuest g;
        CHECK(WriteSnap(g.Fn(), kCopyActor, *plan, here, kFacingX));
        CHECK(g.Got<Rows>(kCopyActor + 0x328) == kFacingX);
        CHECK(g.Got<Place>(kCopyActor + 0x31c) == here);
    }
    SUBCASE("its own rows unread: they are written") {
        const auto plan = SnapNow(here, std::nullopt, here, kFacingX);
        REQUIRE(plan);
        CHECK(plan->rows);
    }
    SUBCASE("no rotation in the sample: place only, no row or pending write") {
        const auto plan = SnapNow(here, kFacingZ, there, std::nullopt);
        REQUIRE(plan);
        CHECK(plan->place);
        CHECK_FALSE(plan->rows);
        FakeGuest g;
        CHECK(WriteSnap(g.Fn(), kCopyActor, *plan, there, std::nullopt));
        CHECK(g.Got<Place>(kCopyActor + 0x31c) == there);
        CHECK(g.writes.size() == 1);
        // ... and standing still with no rotation: nothing.
        CHECK_FALSE(SnapNow(there, kFacingZ, there, std::nullopt));
    }
    SUBCASE("rows not finite: place only") {
        Rows bad = kFacingX;
        bad[4] = std::numeric_limits<float>::quiet_NaN();
        CHECK_FALSE(RowsUsable(bad));
        const auto plan = SnapNow(here, kFacingZ, there, bad);
        REQUIRE(plan);
        CHECK_FALSE(plan->rows);
        CHECK_FALSE(SnapNow(here, kFacingZ, here, bad));
    }
    SUBCASE("place and rows already match (within 0.01 m / 0.001): nothing written") {
        Rows near = kFacingX;
        near[0] += 0.0005f;
        CHECK_FALSE(SnapNow(here, kFacingX, Place{1.005f, 2.0f, 3.0f}, near));
    }
    SUBCASE("a row off by more than 0.001 is a set") {
        Rows off = kFacingX;
        off[0] += 0.01f;
        CHECK(SnapNow(here, kFacingX, here, off));
    }
    SUBCASE("the place write fails: no setter call, nothing else written") {
        const auto plan = SnapNow(here, kFacingZ, there, kFacingX);
        REQUIRE(plan);
        FakeGuest g;
        g.fail = true;
        CHECK_FALSE(WriteSnap(g.Fn(), kCopyActor, *plan, there, kFacingX));
        CHECK(g.writes.empty());
    }
    SUBCASE("the log's facing yaw") {
        CHECK(YawDegrees(kFacingZ) == doctest::Approx(0.0f));
        CHECK(YawDegrees(kFacingX) == doctest::Approx(90.0f));
    }
}

// design-form-move round 5 P2: the copy repeats a locomotion verb every frame, changed 0, 4 m along the sampled facing.
namespace {
// The caller's Move rule (coop_form_copies_game.cpp), frame by frame over `frames`: a new move by AskNow (its seq is
// then done), else the repeat by RepeatNow. Every ask made, in order.
struct Copy {
    Loco loco{1, 4, false};
    std::uint32_t done = 0;
    std::optional<proto::FormMove> repeat;
    bool lead = false;
    std::vector<Copies::Ask> Frame(const std::vector<proto::FormMove>& moves, std::optional<std::int32_t> slot,
                                   const Place& at, const std::optional<Rows>& rows) {
        std::vector<Copies::Ask> asks;
        auto ask = Copies::AskNow(true, moves, done);
        if (ask) {
            // (design-forms-487 R1 (6): every verb repeats; only a walk / run leads)
            repeat = Copies::RepeatOf(ask->move);  // (fix-form-copy-reactions-0143: a reaction never repeats)
            lead = RepeatsEachFrame(ask->move.action.verb, loco, ask->move.variant);
            done = ask->move.seq;
        } else {
            ask = Copies::RepeatNow(true, repeat, slot, at, rows, lead);
        }
        if (ask) {
            asks.push_back(*ask);
        }
        return asks;
    }
};
// Rows facing yaw `deg` (forward = (sin, 0, cos), as rows[2], rows[8]).
Rows Facing(float deg) {
    const float y = deg * 3.14159265f / 180.0f;
    return Rows{std::cos(y), 0, std::sin(y), 0, 1, 0, -std::sin(y), 0, std::cos(y)};
}
}  // namespace

TEST_CASE("fix-owner5c-u9: a ReDead / Gibdo scream ask on a copy, and whether our Link is in its reach") {
    const proto::FormMove scream{3, Act(1, 9.0f), "Paralysis"};
    const proto::FormMove walk{4, Act(1, 9.0f), ""};
    CHECK(IsScreamAsk("Enemy_ReDead", scream));
    CHECK(IsScreamAsk("Enemy_Gibdo", scream));
    CHECK_FALSE(IsScreamAsk("Enemy_ReDead", walk));         // (the plain walk after it)
    CHECK_FALSE(IsScreamAsk("Enemy_Wolfos", scream));       // (no RedeadParam)
    CHECK_FALSE(IsScreamAsk("Enemy_ReDead_Dictionary", scream));
    CHECK_FALSE(IsScreamAsk("", scream));                   // (kind not known yet)
    const Place copy{10, 2, 20};
    // Facing(90): its front is +x.
    CHECK(ScreamReaches(copy, Facing(90), Place{13, 2, 20}) == ScreamReach::in);
    CHECK(ScreamReaches(copy, Facing(90), Place{15.4f, 2, 20}) == ScreamReach::in);
    CHECK(ScreamReaches(copy, Facing(90), Place{15.6f, 2, 20}) == ScreamReach::far);
    CHECK(ScreamReaches(copy, Facing(90), Place{13, 5, 20}) == ScreamReach::other_floor);
    CHECK(ScreamReaches(copy, Facing(90), Place{13, 2, 22}) == ScreamReach::in);       // (33.7 degrees off its front)
    CHECK(ScreamReaches(copy, Facing(90), Place{12, 2, 23}) == ScreamReach::behind);   // (56 degrees off)
    CHECK(ScreamReaches(copy, Facing(90), Place{7, 2, 20}) == ScreamReach::behind);    // (behind it)
    CHECK(ScreamReaches(copy, std::nullopt, Place{7, 2, 20}) == ScreamReach::in);      // (no rotation: distance only)
    CHECK(ScreamReaches(copy, Facing(90), Place{10, 2, 20}) == ScreamReach::in);       // (on its place)
    CHECK(ScreamReaches(copy, Facing(90), Place{std::nanf(""), 2, 20}) == ScreamReach::unknown);
    CHECK(ScreamReachName(ScreamReach::behind) == "outside its front (over 45 degrees)");
}

TEST_CASE("form move r5 P2: a received Walk: one changed ask, then a changed-0 ask EVERY frame 4 m along the facing") {
    Copy c;
    proto::BossAction walk = Act(1, 9.0f);
    walk.flags = 0x10;  // (a start-over the sender's ask might carry: never on a repeat)
    const std::vector<proto::FormMove> moves{{1, walk, ""}};
    const Place at{10, 2, 20};
    auto asks = c.Frame(moves, 40, at, Facing(90));
    REQUIRE(asks.size() == 1);
    CHECK(asks[0].changed);  // (the move's own)
    CHECK(asks[0].move.action.verb == 1);
    for (int f = 2; f <= 300; ++f) {
        CAPTURE(f);
        asks = c.Frame(moves, 1, at, Facing(90));
        REQUIRE(asks.size() == 1);
        CHECK(asks[0].move.action.verb == 1);
        CHECK_FALSE(asks[0].changed);
        CHECK_FALSE(asks[0].move.action.changed);
        CHECK(asks[0].move.action.flags == 0);
        CHECK(asks[0].node == Copies::kCopyNode);
        REQUIRE(asks[0].move.action.places[0]);
        CHECK(asks[0].move.action.places[0]->at(0) == doctest::Approx(14.0f));  // 4 m along +X (yaw 90)
        CHECK(asks[0].move.action.places[0]->at(1) == doctest::Approx(2.0f));
        CHECK(asks[0].move.action.places[0]->at(2) == doctest::Approx(20.0f).epsilon(1e-4));
    }
    // The player turns: the place follows the sampled facing (yaw 0 = +Z).
    asks = c.Frame(moves, 1, at, Facing(0));
    REQUIRE(asks.size() == 1);
    CHECK(asks[0].move.action.places[0]->at(0) == doctest::Approx(10.0f).epsilon(1e-4));
    CHECK(asks[0].move.action.places[0]->at(2) == doctest::Approx(24.0f));
}

TEST_CASE("forms-487 R1 (6): Wait and abilities repeat too (own place, no start-over), a new verb replaces the repeat, a world verb blocks it") {
    Copy c;
    std::vector<proto::FormMove> moves{{1, Act(4), ""}};  // Run
    const Place at{0, 0, 0};
    REQUIRE(c.Frame(moves, 40, at, Facing(0)).size() == 1);
    CHECK(c.Frame(moves, 4, at, Facing(0)).size() == 1);  // repeated
    // A world verb in the slot (Fall 33, a hit reaction): no ask while it holds.
    CHECK(c.Frame(moves, 33, at, Facing(0)).empty());
    CHECK(c.Frame(moves, 32, at, Facing(0)).empty());
    CHECK(c.Frame(moves, 4, at, Facing(0)).size() == 1);  // (back on its walk: repeated again)
    // Wait received: one changed ask, then Wait asked again every frame, the walk no more.
    moves.push_back({2, Act(40), ""});
    auto asks = c.Frame(moves, 4, at, Facing(0));
    REQUIRE(asks.size() == 1);
    CHECK(asks[0].move.action.verb == 40);
    for (int f = 0; f < 100; ++f) {
        asks = c.Frame(moves, 40, at, Facing(0));
        REQUIRE(asks.size() == 1);
        CHECK(asks[0].move.action.verb == 40);
        CHECK_FALSE(asks[0].move.action.changed);
    }
    // An ability (BasicAttack 20) with its own place and a start-over: repeated each frame at THAT place, no flags.
    proto::BossAction bite = Act(20, 3.0f);
    bite.flags = 0x10;
    moves.push_back({3, bite, ""});
    asks = c.Frame(moves, 40, at, Facing(0));
    REQUIRE(asks.size() == 1);
    REQUIRE(asks[0].move.action.places[0]);
    const float own_x = asks[0].move.action.places[0]->at(0);
    CHECK(own_x == doctest::Approx(3.0f));
    for (int f = 0; f < 100; ++f) {
        asks = c.Frame(moves, 20, at, Facing(90));
        REQUIRE(asks.size() == 1);
        CHECK(asks[0].move.action.verb == 20);
        CHECK(asks[0].move.action.flags == 0);
        CHECK_FALSE(asks[0].move.action.changed);
        REQUIRE(asks[0].move.action.places[0]);
        CHECK(asks[0].move.action.places[0]->at(0) == doctest::Approx(own_x));  // (not the walk's lead: 4 m along +X)
    }
    // Not live: nothing.
    const std::optional<proto::FormMove> walk = proto::FormMove{4, Act(1), ""};
    CHECK_FALSE(Copies::RepeatNow(false, walk, 1, at, Facing(0)));
    CHECK_FALSE(Copies::RepeatNow(true, std::nullopt, 1, at, Facing(0)));
    CHECK(Copies::RepeatNow(true, walk, std::nullopt, at, Facing(0)));  // (slot unread: asked)
}

TEST_CASE("form move r5 P2: which verbs repeat: the kind's walk and run, never a hop kind's") {
    const Loco wolfos{1, 4, false};
    CHECK(RepeatsEachFrame(1, wolfos));
    CHECK(RepeatsEachFrame(4, wolfos));
    CHECK_FALSE(RepeatsEachFrame(40, wolfos));
    CHECK_FALSE(RepeatsEachFrame(20, wolfos));
    CHECK_FALSE(RepeatsEachFrame(0, Loco{}));
    const Loco moblin{1, 0, false};  // walk only
    CHECK(RepeatsEachFrame(1, moblin));
    CHECK_FALSE(RepeatsEachFrame(4, moblin));
    const Loco stalfos{4, 0, false};  // its walk is Run
    CHECK(RepeatsEachFrame(4, stalfos));
    // A hop kind (Tektite, fact 19): its move is asked once per FORM_MOVES, as an ability.
    const Loco tektite{4, 0, true};
    CHECK_FALSE(RepeatsEachFrame(4, tektite));
    Copy c;
    c.loco = tektite;
    const std::vector<proto::FormMove> moves{{1, Act(4), ""}};
    REQUIRE(c.Frame(moves, 40, Place{}, Facing(0)).size() == 1);
    // design-forms-487 R1 (6): the hop is repeated as an ability (its own place, not the walk's lead).
    const auto again = c.Frame(moves, 4, Place{}, Facing(0));
    REQUIRE(again.size() == 1);
    CHECK_FALSE(c.lead);
    CHECK(again[0].move.action.flags == 0);
}

TEST_CASE("form move r5 P2: the lead place: along the facing, the copy's place when the rows say nothing") {
    const Place at{1, 2, 3};
    const Place p = LeadPlace(at, Facing(180), kRepeatLeadM);
    CHECK(p[0] == doctest::Approx(1.0f).epsilon(1e-4));
    CHECK(p[2] == doctest::Approx(-1.0f));
    CHECK(LeadPlace(at, std::nullopt, kRepeatLeadM) == at);
    Rows up{};  // no flat forward
    up[5] = 1;
    CHECK(LeadPlace(at, up, kRepeatLeadM) == at);
    Rows bad = Facing(0);
    bad[0] = std::numeric_limits<float>::quiet_NaN();
    CHECK(LeadPlace(at, bad, kRepeatLeadM) == at);
    CHECK(kRepeatLeadM == 4.0f);
}

TEST_CASE("form move r5 P2: the gap bound is 1.5 x native x frame time: a normal Wolfos run is not flagged") {
    CHECK(GapBoundM() == doctest::Approx(0.5f));             // the fastest kind (Wolfos run 10 m/s) at 30 a second
    CHECK(GapBoundM(6.6f) == doctest::Approx(0.33f));        // the gate's example
    CHECK_FALSE(0.4f > GapBoundM());                         // a 0.4 m Wolfos run step: no DESIGN QUESTION
    CHECK(0.6f > GapBoundM());
}

// design-form-attack A3m step 1: PvP on for a player (as for their _Pvp body) -> their Foe copy when the pack has it;
// else (PvP off, or no Foe: Like Like, an older pack) the plain copy; neither in the pack: none.
TEST_CASE("form attack A3m: the copy's name: the Foe with PvP on and in the pack, else the plain copy") {
    const std::set<std::string> both{"CoopFormCopy_ReDead", "CoopFormFoe_ReDead"};
    CHECK(CopyActorFor("Enemy_ReDead", true, both) == std::optional<std::string>{"CoopFormFoe_ReDead"});
    CHECK(CopyActorFor("Enemy_ReDead", false, both) == std::optional<std::string>{"CoopFormCopy_ReDead"});
    const std::set<std::string> plain{"CoopFormCopy_LikeLike"};  // FOE_REFUSED: no Foe in the pack
    CHECK(CopyActorFor("Enemy_LikeLike", true, plain) == std::optional<std::string>{"CoopFormCopy_LikeLike"});
    CHECK_FALSE(CopyActorFor("Enemy_ReDead", true, std::set<std::string>{}));
    CHECK_FALSE(CopyActorFor("Npc_Talon", true, both));
    CHECK(IsFoeActor("CoopFormFoe_ReDead"));
    CHECK_FALSE(IsFoeActor("CoopFormCopy_ReDead"));
    CHECK_FALSE(IsFoeActor("CoopFormFoe_"));
    // The manifest lists the Foe beside the copy (phase A3p); only kinds the hook knows.
    CHECK(PackCopiesIn(R"({"forms": [{"actor": "CoopFormCopy_Stalchild"}, {"actor": "CoopFormFoe_Stalchild"}]})") ==
          std::set<std::string>{"CoopFormCopy_Stalchild", "CoopFormFoe_Stalchild"});
    CHECK(PackCopiesIn(R"({"forms": [{"actor": "CoopFormFoe_Peahat"}]})").empty());
}

TEST_CASE("form attack A3m: a PvP switch remakes the copy as a kind change does") {
    const std::set<std::string> pack{"CoopFormCopy_Stalchild", "CoopFormFoe_Stalchild"};
    Copies c;
    c.Form(On(2, 1), 0);
    auto wants = c.Plan(kField, pack, 0, nullptr, {2});
    REQUIRE(wants.size() == 1);
    CHECK(wants[0] == Copies::Want{2, 1, "CoopFormFoe_Stalchild", true});
    c.Live(2, 1, true);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    // PvP off for player 2: the plain copy, a new copy (not live yet), its own make time.
    wants = c.Plan(kField, pack, 1000, nullptr, {});
    REQUIRE(wants.size() == 1);
    CHECK(wants[0] == Copies::Want{2, 1, "CoopFormCopy_Stalchild", false});
    CHECK(c.HideLinkOf().empty());
    CHECK(c.Plan(kField, pack, 1000 + Copies::kMakeMs - 1, nullptr, {}).size() == 1);  // not given up: time anew
    // Held (a Foe under our riding Link): the new copy's make time starts again each frame of the hold.
    c.Delay(2, 1000 + Copies::kMakeMs);
    CHECK(c.Plan(kField, pack, 1000 + 2 * Copies::kMakeMs - 1, nullptr, {}).size() == 1);
    c.Live(2, 1, true);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    // Unchanged PvP: the same copy, still live.
    CHECK(c.Plan(kField, pack, 1000 + 2 * Copies::kMakeMs, nullptr, {}).size() == 1);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
}

// Step 1b (C15): a Foe's sensors are not cleared (attack sensors live); a plain copy's are.
TEST_CASE("form attack A3m: a Foe copy keeps its sensors list, a plain copy clears both") {
    CHECK(ClearsSensors(false));
    CHECK_FALSE(ClearsSensors(true));
}

// Step 1c (C17 + C18): a Foe copy our Link rides is held, asked Wait once, deleted once he is free.
TEST_CASE("form attack A3m: a ridden Foe copy's delete is held until the game's own release") {
    Hold h;
    const RiderView free{false, false, true};
    const RiderView rides{true, true, false};
    const RiderView landing{false, false, false};  // off it, the Rider not idle yet
    const RiderView horse{false, true, true};      // rides something else
    // Nothing wanted: nothing.
    CHECK(HoldDelete(h, false, rides) == HoldStep::none);
    // Not ridden: runs at once.
    CHECK(HoldDelete(h, true, free) == HoldStep::run);
    CHECK(h.frames == 0);
    CHECK(HoldDelete(h, true, horse) == HoldStep::run);
    // Ridden: held, ONE Wait, then held quietly.
    h = Hold{};
    CHECK(HoldDelete(h, true, rides) == HoldStep::hold_wait);
    CHECK(HoldDelete(h, true, rides) == HoldStep::hold);
    CHECK(HoldDelete(h, true, landing) == HoldStep::hold);  // the release landing: still held
    CHECK(HoldDelete(h, true, free) == HoldStep::run);      // free: runs once
    CHECK(h.frames == 3);
    CHECK_FALSE(h.held);
    // A hold that is no longer wanted (the copy wanted again) starts afresh.
    h = Hold{};
    CHECK(HoldDelete(h, true, rides) == HoldStep::hold_wait);
    CHECK(HoldDelete(h, false, rides) == HoldStep::none);
    CHECK(HoldDelete(h, true, rides) == HoldStep::hold_wait);
    // Held too long: said once at kHoldLongFrames, the copy stays.
    h = Hold{};
    int longs = 0;
    for (std::uint32_t i = 0; i < kHoldLongFrames + 50; ++i) {
        const HoldStep step = HoldDelete(h, true, rides);
        CHECK(step != HoldStep::run);
        longs += step == HoldStep::hold_long ? 1 : 0;
    }
    CHECK(longs == 1);
}

// design-form-damage D3 step 3: a formed player's Foe copy hit our Link (or our form) in our game: one PVP_HURT naming
// them, the amount the game took, the life after; died at life 0; nothing for a hit that took nothing.
TEST_CASE("form damage D3: a Foe hit is one PVP_HURT with that player as the attacker") {
    namespace fc = CoopFormCopies;
    fc::FoeHit h;
    h.player = 2;
    h.amount = 12;  // an Iron Knuckle's axe: BaseAttackPower 12 x1 (design-form-damage D1)
    h.life_after = 0;
    h.strength = 0x3020100u;
    auto hurt = fc::HurtOf(h);
    REQUIRE(hurt);
    CHECK(hurt->attacker == 2);
    CHECK(hurt->amount == 12);
    CHECK(hurt->life == 0);
    CHECK(hurt->flags == coop::protocol::pvp_hurt::died);
    CHECK(hurt->player_number == coop::protocol::kPlayerSelf);
    h.life_after = 10;
    hurt = fc::HurtOf(h);
    REQUIRE(hurt);
    CHECK(hurt->life == 10);
    CHECK(hurt->flags == 0);
    h.amount = 0;  // guarded / invincible frames: the game took nothing
    CHECK_FALSE(fc::HurtOf(h));
    h.amount = 2;
    h.player = 0;
    CHECK_FALSE(fc::HurtOf(h));
    h.player = coop::protocol::kMaxPlayers + 1;
    CHECK_FALSE(fc::HurtOf(h));
    h.player = 1;
    h.amount = 500;  // held to the protocol's range
    REQUIRE(fc::HurtOf(h));
    CHECK(fc::HurtOf(h)->amount == coop::protocol::kMaxPvpLife);
}

TEST_CASE("form damage D3: the Foe hit line names player, kind, body, quarters and strength") {
    namespace fc = CoopFormCopies;
    fc::FoeHit h;
    h.player = 3;
    h.amount = 2;
    h.life_after = 10;
    h.strength = 0x10u;
    CHECK(fc::FoeHitLine(h, "Enemy_Stalchild") ==
          "form foe: P3's Enemy_Stalchild hit our Link: 2 quarters, strength 0x10, life 10");
    h.on_form = true;
    h.life_after.reset();
    CHECK(fc::FoeHitLine(h, "") == "form foe: P3's form hit our form: 2 quarters, strength 0x10, life not read");
}

TEST_CASE("form copies actions P2: a move's variation goes on the wire and the copy asks verb and name once") {
    // design-form-actions-all P2: the sender keeps each taken move's variation (the request's plug name).
    Sender s;
    Sender::Ours ours{true, 3, "Enemy_ReDead", "HyruleField"};
    s.Taken(3, Act(1));
    s.Taken(3, Act(1), "Paralysis");  // the ReDead's scream (ZR)
    s.Taken(3, Act(8), "Left");
    auto out = s.Tick(ours, false, 0);
    REQUIRE(out.moves);
    REQUIRE(out.moves->recent.size() == 3);
    CHECK(out.moves->recent[0].variant.empty());
    CHECK(out.moves->recent[1].variant == "Paralysis");
    CHECK(out.moves->recent[2].variant == "Left");
    const auto bytes = proto::encode(proto::Message{*out.moves});
    REQUIRE(bytes.has_value());
    proto::Message back;
    REQUIRE(proto::decode(*bytes, back) == proto::Error::none);
    CHECK(std::get<proto::FormMoves>(back) == *out.moves);

    // On the other game: the scream is a move that plays, never a skipped walk; asked once with its name.
    Copies c;
    c.Form(On(2, 3, "HyruleField", "Enemy_ReDead"), 0);
    c.Moves(Relayed(*out.moves, 2));
    const auto next = c.After(2, 3, 1);  // (a copy that asked seq 1, the walk: a fresh one starts from the newest)
    const auto first = Copies::AskNow(true, next.moves, 1);
    REQUIRE(first);
    CHECK(first->move.seq == 2);
    std::uint32_t done = first->move.seq;
    std::vector<proto::FormMove> asked{first->move};
    while (const auto a = Copies::AskNow(true, next.moves, done)) {
        asked.push_back(a->move);
        done = a->move.seq;
    }
    std::vector<std::string> names;
    for (const auto& m : asked) {
        names.push_back(std::to_string(m.action.verb) + ":" + m.variant);
    }
    CHECK(std::find(names.begin(), names.end(), "1:Paralysis") != names.end());
    CHECK(std::count(names.begin(), names.end(), "1:Paralysis") == 1);
    CHECK(names.back() == "8:Left");
    // A plain walk followed by the scream: the walk is skipped (late locomotion), the scream asked.
    proto::FormMove walk{5, Act(1), ""};
    proto::FormMove scream{6, Act(1), "Paralysis"};
    const auto pick = Copies::ToAsk({walk, scream}, 4);
    REQUIRE(pick);
    CHECK(pick->seq == 6);
    CHECK(pick->variant == "Paralysis");
    // The scream then a walk: the scream plays first (in order), not passed over as a walk.
    const auto first2 = Copies::ToAsk({proto::FormMove{5, Act(1), "Paralysis"}, proto::FormMove{6, Act(1), ""}}, 4);
    REQUIRE(first2);
    CHECK(first2->seq == 5);
}

// design-form-actions-all P2 step 4: a Foe copy (A3m, PvP on) is asked through the same path as a plain copy: the same
// move with its variation, and the request (CoopEnemyFormsGame::PutPlug / VariantPlug, coop_form_copies_game.cpp Ask)
// carries the plug (has-plug 1, the name's slot).
TEST_CASE("form copies actions P2: a Foe copy given Walk:Paralysis is asked it with the plug") {
    const std::set<std::string> pack{"CoopFormCopy_ReDead", "CoopFormFoe_ReDead"};
    Copies c;
    c.Form(On(2, 1, "HyruleField", "Enemy_ReDead"), 0);
    const auto wants = c.Plan(kField, pack, 0, nullptr, {2});
    REQUIRE(wants.size() == 1);
    CHECK(wants[0].actor == "CoopFormFoe_ReDead");
    c.Live(2, 1, true);
    proto::FormMoves m{2, 1, 2, {proto::FormMove{1, Act(1), ""}, proto::FormMove{2, Act(1), "Paralysis"}}};
    c.Moves(m);
    const auto next = c.After(2, 1, 1);
    const auto ask = Copies::AskNow(true, next.moves, 1);
    REQUIRE(ask);
    CHECK(ask->move.action.verb == 1);
    CHECK(ask->move.variant == "Paralysis");
    const std::uint64_t block = 0x9000'0000;
    CoopBossNative::Request r{};
    CoopEnemyFormsGame::PutPlug(r, CoopEnemyFormsGame::VariantPlug(block, ask->move.variant));
    CHECK(r[CoopBossNative::addr::kReqHasPlug] == 1);
    std::uint64_t plug = 0;
    std::memcpy(&plug, r.data() + CoopBossNative::addr::kReqPlug, sizeof plug);
    CHECK(plug == block + CoopEnemyFormsGame::kVariantPoolAt +
                      *CoopEnemyForms::VariantIndex("Paralysis") * CoopBossNative::addr::kVariantSlotSize);
    CHECK(wants[0].foe);
}

// review-0140-j: a received Walk:Paralysis (the ReDead / Gibdo scream) is one ability: asked once, never repeated
// every frame as their plain Walk is; the plain Walk after it repeats again.
TEST_CASE("form actions P2: a copy repeats Walk:Paralysis as an ability (no lead), the plain walk after it leads") {
    CHECK_FALSE(RepeatsEachFrame(1, Loco{1, 0, false}, "Paralysis"));
    CHECK(RepeatsEachFrame(1, Loco{1, 0, false}));
    Copy c;
    c.loco = Loco{1, 0, false};  // (ReDead: walk 1, no run)
    std::vector<proto::FormMove> moves{proto::FormMove{1, Act(1, 9.0f), "Paralysis"}};
    const Place at{10, 2, 20};
    auto asks = c.Frame(moves, 40, at, Facing(90));
    REQUIRE(asks.size() == 1);
    CHECK(asks[0].move.variant == "Paralysis");
    // design-forms-487 R1 (6): repeated as the ability it is (its variation and own place, never the walk's lead).
    CHECK(c.repeat);
    CHECK_FALSE(c.lead);
    for (int f = 2; f <= 60; ++f) {
        CAPTURE(f);
        asks = c.Frame(moves, 1, at, Facing(90));
        REQUIRE(asks.size() == 1);
        CHECK(asks[0].move.variant == "Paralysis");
        REQUIRE(asks[0].move.action.places[0]);
        CHECK(asks[0].move.action.places[0]->at(0) == doctest::Approx(9.0f));
    }
    moves.push_back(proto::FormMove{2, Act(1, 9.0f), ""});
    asks = c.Frame(moves, 1, at, Facing(90));
    REQUIRE(asks.size() == 1);
    CHECK(asks[0].move.variant.empty());
    REQUIRE(c.repeat);
    asks = c.Frame(moves, 1, at, Facing(90));
    REQUIRE(asks.size() == 1);
    CHECK(asks[0].move.action.verb == 1);
    CHECK(asks[0].move.variant.empty());
    CHECK_FALSE(asks[0].changed);
}

// design-owner5c-u10: a Foe's touch that took nothing says why; a guard goes out as a guarded PVP_HURT (amount 0), so
// the former's game shows no flinch and says its swing was guarded; i-frames and a downed Link send nothing.
TEST_CASE("owner5c-u10: a Foe miss is downed, guard or no damage, only a guard is sent") {
    namespace fc = CoopFormCopies;
    CHECK(fc::FoeMissWhy(0, true) == fc::FoeMiss::downed);
    CHECK(fc::FoeMissWhy(0, false) == fc::FoeMiss::downed);
    CHECK(fc::FoeMissWhy(12, true) == fc::FoeMiss::guard);
    CHECK(fc::FoeMissWhy(12, false) == fc::FoeMiss::no_damage);
    CHECK(fc::FoeMissWhy(std::nullopt, true) == fc::FoeMiss::guard);
    CHECK(fc::FoeMissWhy(std::nullopt, false) == fc::FoeMiss::no_damage);
    fc::FoeHit h;
    h.player = 2;
    h.amount = 0;
    h.life_after = 12;
    h.miss = fc::FoeMiss::guard;
    auto hurt = fc::HurtOf(h);
    REQUIRE(hurt);
    CHECK(hurt->attacker == 2);
    CHECK(hurt->amount == 0);
    CHECK(hurt->life == 12);
    CHECK(hurt->flags == coop::protocol::pvp_hurt::guarded);
    CHECK(fc::FoeMissLine(h, "Enemy_Lizalfos") == "form foe: P2's Enemy_Lizalfos touched our Link: sum 0 (guard)");
    h.miss = fc::FoeMiss::no_damage;
    CHECK_FALSE(fc::HurtOf(h));
    h.miss = fc::FoeMiss::downed;
    h.life_after = 0;
    h.on_form = true;
    CHECK_FALSE(fc::HurtOf(h));
    CHECK(fc::FoeMissLine(h, "") == "form foe: P2's form touched our form: sum 0 (downed)");
    h.player = 0;
    h.miss = fc::FoeMiss::guard;
    CHECK_FALSE(fc::HurtOf(h));
}

TEST_CASE("form copies: a shown form that turns straight into a spirit keeps the Link copy hidden until the fairy is made") {
    // hv-night R4: the Villain's form died into its spirit (a new epoch, same scene): the Link copy was shown again.
    const std::set<std::string> pack{"CoopFormCopy_Stalchild", "CoopSpiritFairy"};
    Copies c;
    c.Form(On(2, 1), 0);
    REQUIRE(c.Plan(kField, pack, 0).size() == 1);
    c.Live(2, 1, true);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    c.Form(On(2, 2, "HyruleField", std::string(kSpiritKind)), 100);
    const auto wants = c.Plan(kField, pack, 100);
    REQUIRE(wants.size() == 1);
    CHECK(wants[0].actor == "CoopSpiritFairy");
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});  // not live yet, still hidden
    c.Live(2, 2, true);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    // Given up (never made): the Link copy shows.
    c.Form(On(2, 3), 200);
    c.Plan(kField, pack, 200);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    c.Plan(kField, pack, 200 + Copies::kMakeMs);
    CHECK(c.HideLinkOf().empty());
    // NEXT2-13 R4: the Villain's game says "back to Link" a frame before the spirit's form: still hidden.
    const std::uint64_t t = 300 + Copies::kMakeMs;
    c.Form(On(2, 4), t);
    c.Plan(kField, pack, t);
    c.Live(2, 4, true);
    c.Form(Off(2, 4), t + 100);
    CHECK(c.Plan(kField, pack, t + 100).empty());
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    c.Form(On(2, 5, "HyruleField", std::string(kSpiritKind)), t + 150);
    REQUIRE(c.Plan(kField, pack, t + 150).size() == 1);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    c.Plan(kField, pack, t + 150 + Copies::kBridgeOffMs);  // (past the off's window: the spirit's own wait now)
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    c.Live(2, 5, true);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    // A form ended (off) with no form after it: shown once kBridgeOffMs is over.
    const std::uint64_t u = t + 1000;
    c.Form(Off(2, 5), u);
    c.Plan(kField, pack, u);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    c.Plan(kField, pack, u + Copies::kBridgeOffMs);
    CHECK(c.HideLinkOf().empty());
}

TEST_CASE("form copies R4 2026-12-09: an off never cuts a lost copy's hold, and a Villain's off holds kLostHoldMs") {
    // The off 100 ms after the copy was lost: the hold still runs its kLostHoldMs (it was cut to 750 ms).
    Copies c;
    c.Form(On(2, 1), 0);
    REQUIRE(c.Plan(kField, kPack, 0).size() == 1);
    c.Live(2, 1, true, 0);
    c.Live(2, 1, false, 5000);
    c.Form(Off(2, 1), 5100);
    c.Plan(kField, kPack, 7000);  // (past the 750 ms an off alone keeps)
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    CHECK(c.Explain(2, 7000).find("hold") != std::string::npos);
    c.Plan(kField, kPack, 8000);
    CHECK(c.HideLinkOf().empty());

    // A Villain's off while its copy is still live here (dying): held kLostHoldMs for the spirit's form.
    Copies v;
    v.Form(On(3, 1), 0);
    REQUIRE(v.Plan(kField, kPack, 0).size() == 1);
    v.Live(3, 1, true, 0);
    v.Form(Off(3, 1), 1000, Copies::kLostHoldMs);
    v.Plan(kField, kPack, 3500);
    CHECK(v.HideLinkOf() == std::set<std::uint8_t>{3});
    v.Form(On(3, 2), 3600);  // the spirit, late
    REQUIRE(v.Plan(kField, kPack, 3600).size() == 1);
    CHECK(v.HideLinkOf() == std::set<std::uint8_t>{3});
}

TEST_CASE("R6: a formed player's tag counts their form's copy as live") {
    using CoopFormCopies::TagLiveMask;
    // Player 2's Link copy is hidden (their spirit fairy is shown): not in LivePuppets, but their tag stays.
    CHECK(TagLiveMask(0u, {2}) == (1u << 2));
    CHECK(TagLiveMask(1u << 3, {2}) == ((1u << 2) | (1u << 3)));
    CHECK(TagLiveMask(1u << 3, {}) == (1u << 3));
    CHECK(TagLiveMask(0u, {40}) == 0u);   // past the mask: nothing
}

TEST_CASE("row 4 (a): a Foe copy's charge targets our Link through its Target slots") {
    // Slot n of the component at C: C + 0x28 + n * 0x130; link +0x8, id +0x18, affiliation +0xdf, place +0xe0,
    // flags +0x120, kind +0x12a.
    const auto s1 = AimSlotAt(0x1000, 1);
    REQUIRE(s1.has_value());
    CHECK(s1->slot == 0x1000 + 0x28 + 0x130);
    CHECK(s1->link == s1->slot + 0x8);
    CHECK(s1->actor_id == s1->slot + 0x18);
    CHECK(s1->affiliation == s1->slot + 0xdf);
    CHECK(s1->place == s1->slot + 0xe0);
    CHECK(s1->flags == s1->slot + 0x120);
    CHECK(s1->kind == s1->slot + 0x12a);
    CHECK_FALSE(AimSlotAt(0, 0).has_value());
    CHECK_FALSE(AimSlotAt(~std::uint64_t{0}, 0).has_value());
    CHECK_FALSE(AimSlotAt(0x1000, 16).has_value());
    CHECK(aim::kAimSlots == std::array<std::uint32_t, 2>{0, 1});

    // Only the charge of a Foe copy, our Link within 8 m on the ground and 5 m in height.
    const Place copy{0, 0, 0};
    CHECK(AimsAtUs(116, true, copy, {3, 1, 4}));
    CHECK_FALSE(AimsAtUs(116, false, copy, {3, 1, 4}));
    CHECK_FALSE(AimsAtUs(118, true, copy, {3, 1, 4}));
    CHECK_FALSE(AimsAtUs(116, true, copy, {6, 0, 6}));    // 8.5 m off
    CHECK_FALSE(AimsAtUs(116, true, copy, {1, 500, 1}));  // a parked body
    CHECK_FALSE(AimsAtUs(116, true, copy, {std::nanf(""), 0, 0}));

    // The link is set again only when it names another actor or the slot is not an actor slot.
    CHECK(AimLinkStale(0xffffffffu, 0, 42));
    CHECK(AimLinkStale(7, 2, 42));
    CHECK(AimLinkStale(42, 0, 42));
    CHECK_FALSE(AimLinkStale(42, 2, 42));
}

TEST_CASE("design-form-moblin-rush-wall-0143: the charge's place goes into a Target slot as the game's own setter puts it") {
    // RushPlace: the charge (116) only, a finite place only (the received places[0]); none: no write.
    const Place p{1.5f, 2.0f, -3.0f};
    CHECK(RushPlace(116, p) == std::optional<Place>(p));
    CHECK_FALSE(RushPlace(118, p).has_value());
    CHECK_FALSE(RushPlace(116, std::nullopt).has_value());
    CHECK_FALSE(RushPlace(116, Place{std::nanf(""), 0, 0}).has_value());
    CHECK_FALSE(RushPlace(116, Place{0, std::numeric_limits<float>::infinity(), 0}).has_value());
    proto::FormMove move;
    move.action.verb = 116;
    move.action.places[0] = proto::Vec3{4, 5, 6};
    CHECK(RushPlace(move.action.verb, move.action.places[0]) == std::optional<Place>(Place{4, 5, 6}));  // copies: places[0]

    // The step: the game's clear first (once per slot per ask), then the writes; a slot holding exactly this place as a
    // place needs nothing (written once: no call a frame while the charge is re-asked).
    CHECK(AimPlaceStep(0, 0, {}, p, false) == PlaceStep::clear);
    CHECK(AimPlaceStep(0, 0, {}, p, true) == PlaceStep::write);
    CHECK(AimPlaceStep(aim::kPlaceKind, aim::kHasPlace, p, p, false) == PlaceStep::done);
    CHECK(AimPlaceStep(aim::kPlaceKind, 0xf0 | aim::kHasPlace, p, p, false) == PlaceStep::done);  // (other bits kept)
    CHECK(AimPlaceStep(aim::kActorKind, aim::kHasPlace, p, p, false) == PlaceStep::clear);  // a stale actor goes
    CHECK(AimPlaceStep(aim::kPlaceKind, 0x3, p, p, false) == PlaceStep::clear);   // with a rotation: not this one
    CHECK(AimPlaceStep(aim::kPlaceKind, aim::kHasPlace, Place{1.5f, 2.0f, -3.5f}, p, false) == PlaceStep::clear);  // a new charge
    CHECK(aim::kTargetSlotClear == 0x891ca0);

    // The writes main+0x891a00 makes after its clear (no rotation): +0x124 0, kind 1, the place, +0x110 zero and
    // the flags byte (b & 0xfc) | 2.
    struct Guest {
        std::map<std::uint64_t, std::vector<std::uint8_t>> writes;
        std::uint8_t flags = 0x41;
        bool Read(std::uint64_t, void* out, std::size_t size) {
            std::memset(out, 0, size);
            std::memcpy(out, &flags, 1);
            return true;
        }
        bool Write(std::uint64_t at, const void* in, std::size_t size) {
            const auto* b = static_cast<const std::uint8_t*>(in);
            writes[at].assign(b, b + size);
            return true;
        }
    } g;
    const auto s = AimSlotAt(0x2000, 1);
    REQUIRE(s);
    CHECK(PutRushPlace(g, *s, p));
    CHECK(g.writes.at(s->slot + 0x124) == std::vector<std::uint8_t>{0, 0, 0, 0});
    CHECK(g.writes.at(s->slot + 0x12a) == std::vector<std::uint8_t>{1});
    CHECK(g.writes.at(s->slot + 0x120) == std::vector<std::uint8_t>{0x42});
    CHECK(g.writes.at(s->slot + 0x110) == std::vector<std::uint8_t>(12, 0));
    Place got{};
    REQUIRE(g.writes.at(s->slot + 0xe0).size() == sizeof got);
    std::memcpy(got.data(), g.writes.at(s->slot + 0xe0).data(), sizeof got);
    CHECK(got == p);
    CHECK(g.writes.size() == 5);
}

TEST_CASE("fix-owner8-form-attacks: a Foe hit's state is the enemy's own AttackParam element") {
    using CoopFormCopies::HitStatus;
    using CoopFormCopies::HitStatusOf;
    // Frozen: the White Wolfos' claws (any move), the Freezard's breath (BasicAttack 112) but not its body's touch.
    CHECK(HitStatusOf("Enemy_Wolfos_White", 112) == HitStatus::frozen);
    CHECK(HitStatusOf("Enemy_Wolfos_White", 13) == HitStatus::frozen);
    CHECK(HitStatusOf("Enemy_Freezard", 112) == HitStatus::frozen);
    CHECK(HitStatusOf("Enemy_Freezard", 4) == HitStatus::none);
    CHECK(HitStatusOf("Enemy_Freezard", 0) == HitStatus::none);  // (no move known: no state)
    // Fire: the Torch Slug's attacks, the Dodongo's breath (112), not its tail (117).
    CHECK(HitStatusOf("Enemy_TorchSlug", 112) == HitStatus::burning);
    CHECK(HitStatusOf("Enemy_TorchSlug", 0) == HitStatus::burning);
    CHECK(HitStatusOf("Enemy_Dodongo", 112) == HitStatus::burning);
    CHECK(HitStatusOf("Enemy_Dodongo", 117) == HitStatus::none);
    // No state: the plain Wolfos, the Baby Dodongo (Bomb), the ReDead's grab (its scream is asked at the scream), "".
    for (const char* e : {"Enemy_Wolfos", "Enemy_BabyDodongo", "Enemy_ReDead", "Enemy_Gibdo", "Enemy_Stalfos", ""}) {
        CAPTURE(e);
        CHECK(HitStatusOf(e, 112) == HitStatus::none);
    }
    CHECK(CoopFormCopies::HitStatusName(HitStatus::frozen) == "frozen");
    CHECK(CoopFormCopies::HitStatusName(HitStatus::burning) == "burning");
}

TEST_CASE("form copies: fix-hv-spirit-415-0141, a copy given up is asked again once we were in another scene") {
    Copies c;
    c.Form(On(2, 1), 0);
    REQUIRE(c.Plan(kField, kPack, 0).size() == 1);
    CHECK(c.Plan(kField, kPack, Copies::kMakeMs).empty());  // given up in the field
    CHECK(c.Plan(kField, kPack, Copies::kMakeMs + 10).empty());
    CHECK(c.Plan(std::nullopt, kPack, Copies::kMakeMs + 20).empty());  // a load (no scene): still given up
    CHECK(c.Plan(kField, kPack, Copies::kMakeMs + 30).empty());
    // We went elsewhere (they stayed: the same PLAYER_FORM) and came back: asked again, its own make time.
    c.Form(On(2, 1), 5000);
    CHECK(c.Plan(std::optional<std::string>{"KokiriForest"}, kPack, 5000).empty());  // (not their scene)
    CHECK(c.Plan(kField, kPack, 5100).size() == 1);
    CHECK(c.Plan(kField, kPack, 5100 + Copies::kMakeMs - 1).size() == 1);
    // The game side holds it while the director still queues it (Delay), as while it makes it.
    c.Delay(2, 5100 + Copies::kMakeMs - 1);
    CHECK(c.Plan(kField, kPack, 5100 + 2 * Copies::kMakeMs - 2).size() == 1);
}

TEST_CASE("form copies: fix-form-copy-tag-marker-0143, where a player is shown: their live copy, else Link") {
    namespace fc = CoopFormCopies;
    const fc::Place link{1.0f, 2.0f, 3.0f};
    // Not live (forms off, no copy in our pack, an older peer, given up): today's answer, unchanged.
    const fc::Shown none = fc::ShownAt(std::nullopt, link, 1.35f);
    CHECK_FALSE(none.copy);
    CHECK(none.place == link);
    CHECK(none.head_m == doctest::Approx(1.35f));
    // A live Dodongo copy: its place, and the head from the kind's framing radius (over a big kind).
    const fc::ShownCopy dodongo{{10.0f, 100.0f, -5.0f}, "Enemy_Dodongo"};
    const fc::Shown d = fc::ShownAt(dodongo, link, 1.9f);
    CHECK(d.copy);
    CHECK(d.place == dodongo.place);
    CHECK(fc::RadiusOfKind("Enemy_Dodongo") > 1.9f);
    CHECK(d.head_m == doctest::Approx(fc::RadiusOfKind("Enemy_Dodongo")));
    // A kind smaller than Link's head, or one not in the table: never below Link's head.
    CHECK(fc::HeadOfKind("Enemy_Keese_NotAKind", 1.9f) == doctest::Approx(1.9f));
    CHECK(fc::RadiusOfKind("") == 0.0f);
    for (const auto& k : CoopEnemyForms::kKinds) {
        CAPTURE(k.enemy);
        CHECK(fc::HeadOfKind(k.enemy, 1.35f) >= 1.35f);
        CHECK(fc::RadiusOfKind(k.enemy) == doctest::Approx(k.camera_radius_m));
    }
    // A copy place not finite: Link's answer.
    const fc::ShownCopy bad{{std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f}, "Enemy_Dodongo"};
    CHECK_FALSE(fc::ShownAt(bad, link, 1.35f).copy);
}

TEST_CASE("form copies: fix-form-copy-tag-marker-0143, Teleport lands beside the copy, toward us") {
    namespace fc = CoopFormCopies;
    const fc::Place them{0.0f, 5.0f, 0.0f};
    const fc::Place b = fc::Beside(them, {10.0f, 0.0f, 0.0f}, 3.0f);
    CHECK(b[0] == doctest::Approx(3.0f));
    CHECK(b[1] == doctest::Approx(5.0f));  // their height, not ours
    CHECK(b[2] == doctest::Approx(0.0f));
    const fc::Place z = fc::Beside(them, {0.0f, 0.0f, -4.0f}, 2.0f);
    CHECK(z[2] == doctest::Approx(-2.0f));
    const fc::Place same = fc::Beside(them, them, 2.0f);  // on their place: +x
    CHECK(same[0] == doctest::Approx(2.0f));
    CHECK(fc::Beside(them, {10.0f, 0.0f, 0.0f}, 0.0f) == them);  // no radius: their place
}

TEST_CASE("form copies: fix-form-copy-tag-marker-0143, one line on each change of where a player is shown from") {
    CoopFormCopies::ShownFrom from;
    CHECK_FALSE(from.Note(2, false));  // first seen as Link: today's answer, unsaid
    const auto on = from.Note(2, true);
    REQUIRE(on);
    CHECK(*on == "form copy: player 2 shown place from copy");
    CHECK_FALSE(from.Note(2, true));
    const auto off = from.Note(2, false);
    REQUIRE(off);
    CHECK(*off == "form copy: player 2 shown place from link");
    CHECK_FALSE(from.Note(2, false));
    CHECK(from.Note(3, true));  // each player their own
    from.Forget(3);
    CHECK_FALSE(from.Note(3, false));
    // fix-hv-issue-400-0152: from a copy the line names the tag spot (a Villain spirit's fairy at its real place).
    const auto spot = from.Note(4, true, CoopFormCopies::Place{-0.35f, 101.0f, -8.82f}, 1.6f);
    REQUIRE(spot);
    CHECK(*spot == "form copy: player 4 shown place from copy, tag spot (-0.35, 101.00, -8.82) head 1.60 m");
}

TEST_CASE("form copies: hv-link-never-shown: a Villain's Link copy is hidden by side, copy or not") {
    const std::set<std::uint8_t> none;
    CHECK(HideLinkWithSides({}, true, {3}) == std::set<std::uint8_t>{3});  // no form heard, copy not made: hidden
    CHECK(HideLinkWithSides({2}, true, {3}) == std::set<std::uint8_t>{2, 3});
    CHECK(HideLinkWithSides({2}, false, {3}) == std::set<std::uint8_t>{2});  // mode off: the copies' rule only
    CHECK(HideLinkWithSides({}, true, none).empty());                       // no Villain: unchanged
    // A Villain whose fairy copy is still being made (Delay): their Link copy is not drawn meanwhile.
    Copies c;
    c.Form(On(3, 1), 0);
    REQUIRE(c.Plan(kField, kPack, 0).size() == 1);
    REQUIRE(c.HideLinkOf().empty());
    CHECK(HideLinkWithSides(c.HideLinkOf(), true, {3}) == std::set<std::uint8_t>{3});
}

// fix-torch-slug-glide-stuck-0144: one reaction entering the slot is one send, however long it stays there (the 42
// FORM_MOVES of a ping-pong came from 42 game asks; the Driver no longer re-asks the move under it).
TEST_CASE("form copy reactions: one Repelled in the slot is one send while it stays") {
    Reactions r;
    std::uint64_t asks = 0;
    CHECK_FALSE(r.Step(112, false, asks));
    asks = PackAsk(1, 146);
    CHECK(r.Step(146, true, asks) == std::optional<std::int32_t>(146));
    for (int f = 0; f < 120; ++f) {
        CHECK_FALSE(r.Step(146, true, asks));
    }
    CHECK_FALSE(r.Step(40, false, asks));
}

// fix-form-copy-reactions-0143: the form's own reactions (the game asks them, never our pad) reach the copies.
TEST_CASE("form copy reactions: a reaction in the sender's slot becomes one move, Land / Fall / rides never") {
    using CoopEnemyForms::verb::kInterruptDie;
    using CoopEnemyForms::verb::kInterruptSmallHit;
    Reactions r;
    std::uint64_t asks = 0;
    CHECK_FALSE(r.Step(40, false, asks));  // Wait
    CHECK_FALSE(r.Step(1, false, asks));   // Walk
    asks = PackAsk(1, kInterruptSmallHit);  // (OnRequest counts it before the game stores it in the slot)
    const auto hit = r.Step(kInterruptSmallHit, true, asks);
    REQUIRE(hit);
    CHECK(*hit == kInterruptSmallHit);
    for (int f = 0; f < 30; ++f) {
        CHECK_FALSE(r.Step(kInterruptSmallHit, true, asks));  // (held in the slot: once)
    }
    // A second hit of the same reaction while it plays: asked again by the game, sent again.
    asks = PackAsk(2, kInterruptSmallHit);
    CHECK(r.Step(kInterruptSmallHit, true, asks) == std::optional<std::int32_t>(kInterruptSmallHit));
    // An ask of another reaction the slot did not take (the slot still holds the first): nothing.
    asks = PackAsk(3, 135);
    CHECK_FALSE(r.Step(kInterruptSmallHit, true, asks));
    CHECK_FALSE(r.Step(40, false, asks));
    // A different reaction entered: sent (MediumHit 135, Frozen 148, Paralyze 149).
    for (const std::int32_t v : {135, 148, 149}) {
        CHECK(r.Step(v, true, asks) == std::optional<std::int32_t>(v));
        CHECK_FALSE(r.Step(40, false, asks));
    }
    // Land / Fall (the copy has no ground to end a Fall on) and the restraint rides: never.
    CHECK_FALSE(r.Step(33, true, asks));
    CHECK_FALSE(r.Step(32, true, asks));
    for (const std::int32_t v : {44, 45, 127}) {
        CHECK_FALSE(SentReaction(v));
        CHECK_FALSE(r.Step(v, true, asks));
    }
    CHECK_FALSE(SentReaction(32));
    CHECK_FALSE(SentReaction(33));
    CHECK_FALSE(SentReaction(40));
    CHECK_FALSE(SentReaction(112));
    // Not left to the game for this kind (InterruptDrown 157 of a kind that does not drown): never.
    CHECK_FALSE(r.Step(157, false, asks));
    CHECK(r.Step(40, false, asks) == std::nullopt);
    // The death: once, and nothing after it.
    asks = PackAsk(4, kInterruptDie);
    CHECK(r.Step(kInterruptDie, true, asks) == std::optional<std::int32_t>(kInterruptDie));
    CHECK_FALSE(r.Step(kInterruptDie, true, PackAsk(5, kInterruptDie)));
    CHECK_FALSE(r.Step(kInterruptSmallHit, true, PackAsk(6, kInterruptSmallHit)));
    r.Reset();  // (a new form)
    CHECK(r.Step(kInterruptSmallHit, true, PackAsk(1, kInterruptSmallHit)));
    // The game side's choice of what is left to it agrees: every sent reaction is a CoopEnemyFormsGame::WorldVerb.
    for (std::int32_t v = 0; v < 282; ++v) {
        if (SentReaction(v)) {
            CHECK(CoopEnemyFormsGame::WorldVerb(v));
        }
    }
}

TEST_CASE("form copy reactions: on the wire as a move, the copy asks it once, in order, never repeated") {
    using CoopEnemyForms::verb::kInterruptSmallHit;
    Sender s;
    Sender::Ours ours{true, 4, "Enemy_Stalchild", "HyruleField"};
    s.Taken(4, Act(1));  // walk
    proto::BossAction hit;
    hit.verb = kInterruptSmallHit;
    s.Taken(4, hit);
    s.Taken(4, Act(40));  // the Wait after it (sent again: the sender's SentVerb forgets at a reaction)
    auto out = s.Tick(ours, false, 0);
    REQUIRE(out.moves);
    REQUIRE(out.moves->recent.size() == 3);
    const auto bytes = proto::encode(proto::Message{*out.moves});
    REQUIRE(bytes.has_value());
    proto::Message back;
    REQUIRE(proto::decode(*bytes, back) == proto::Error::none);
    CHECK(std::get<proto::FormMoves>(back) == *out.moves);

    Copies c;
    c.Form(On(2, 4), 0);
    c.Moves(Relayed(*out.moves, 2));
    const Place at{0, 0, 0};
    Copy copy;
    copy.done = 1;  // (it asked the walk)
    // The walk before the reaction is not asked again; the reaction is asked once, changed, as sent.
    std::vector<proto::FormMove> moves{out.moves->recent[1]};
    auto asks = copy.Frame(moves, 1, at, Facing(0));
    REQUIRE(asks.size() == 1);
    CHECK(asks[0].move.action.verb == kInterruptSmallHit);
    CHECK(asks[0].changed);
    // While its slot holds the reaction, and after it ends: never asked again.
    for (int f = 0; f < 60; ++f) {
        CHECK(copy.Frame(moves, kInterruptSmallHit, at, Facing(0)).empty());
    }
    CHECK(copy.Frame(moves, 40, at, Facing(0)).empty());
    // The Wait after it comes as the next seq: asked.
    moves.push_back(out.moves->recent[2]);
    asks = copy.Frame(moves, 40, at, Facing(0));
    REQUIRE(asks.size() == 1);
    CHECK(asks[0].move.action.verb == 40);
    // A reaction is a move that plays: a late walk before it is skipped (the reaction goes at once), a walk after it
    // waits for it, and it is never passed over.
    const auto pick = Copies::ToAsk({proto::FormMove{5, Act(1), ""}, proto::FormMove{6, hit, ""}}, 4);
    REQUIRE(pick);
    CHECK(pick->seq == 6);
    CHECK(Copies::ToAsk({proto::FormMove{5, hit, ""}, proto::FormMove{6, Act(1), ""}}, 4)->seq == 5);
    CHECK(Copies::ToAsk({proto::FormMove{5, Act(1), ""}, proto::FormMove{6, hit, ""}}, 5)->seq == 6);
    // A walk that was repeated is not asked over a reaction in the slot.
    const std::optional<proto::FormMove> walk = proto::FormMove{7, Act(1), ""};
    CHECK_FALSE(Copies::RepeatNow(true, walk, 135, at, Facing(0)));
    CHECK_FALSE(Copies::RepeatNow(true, walk, 148, at, Facing(0)));
    CHECK_FALSE(Copies::RepeatOf(proto::FormMove{8, hit, ""}));
    CHECK(Copies::RepeatOf(proto::FormMove{8, Act(1), ""}));
}

TEST_CASE("form copy reactions: a copy that missed more than 8 starts from the newest, no old reaction replayed") {
    using CoopEnemyForms::verb::kInterruptSmallHit;
    Sender s;
    Sender::Ours ours{true, 5, "Enemy_Stalchild", "HyruleField"};
    s.Taken(5, Act(1));
    proto::BossAction hit;
    hit.verb = kInterruptSmallHit;
    s.Taken(5, hit);  // seq 2
    for (int i = 0; i < 9; ++i) {
        s.Taken(5, Act(i % 2 == 0 ? 40 : 1));  // seq 3 .. 11
    }
    const auto out = s.Tick(ours, false, 0);
    REQUIRE(out.moves);
    CHECK(out.moves->recent.front().seq == 4);
    Copies c;
    c.Form(On(2, 5), 0);
    c.Moves(Relayed(*out.moves, 2));
    const auto next = c.After(2, 5, 1);
    CHECK(next.restart);
    REQUIRE(next.moves.size() == 1);
    CHECK(next.moves[0].seq == 11);
    CHECK(next.moves[0].action.verb != kInterruptSmallHit);
}

TEST_CASE("form copy reactions: the death plays on the copy, then their Link copy shows, never a second death") {
    Copies c;
    c.Form(On(2, 6), 0);
    REQUIRE(c.Plan(kField, kPack, 0).size() == 1);
    c.Live(2, 6, true);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    c.Died(2, 6);  // (the copy asked InterruptDie)
    // Its death plays: still wanted and live, their Link copy hidden (nobody is ever shown as nothing).
    for (int f = 1; f < 100; ++f) {
        REQUIRE(c.Plan(kField, kPack, 16 * f).size() == 1);
        c.Live(2, 6, true);
        CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    }
    // The game's death took the copy: not made again for this form, their Link copy shows.
    REQUIRE(c.Plan(kField, kPack, 1700).size() == 1);
    c.Live(2, 6, false);
    CHECK(c.HideLinkOf().empty());
    for (int f = 0; f < 10; ++f) {
        CHECK(c.Plan(kField, kPack, 1800 + 16 * f).empty());
        CHECK(c.HideLinkOf().empty());
    }
    // Back to Link (PLAYER_FORM off at the end of the sender's death): nothing either.
    c.Form(Off(2, 6), 2000);
    CHECK(c.Plan(kField, kPack, 2000).empty());
    // Their next form (a new epoch) is made as always.
    c.Form(On(2, 7), 3000);
    CHECK(c.Plan(kField, kPack, 3000).size() == 1);
    // A copy whose PLAYER_FORM off comes while its death still plays: deleted then (Link copy shows), as always.
    c.Live(2, 7, true);
    c.Died(2, 7);
    c.Form(Off(2, 7), 3100);
    CHECK(c.Plan(kField, kPack, 3100).empty());
    CHECK(c.HideLinkOf().empty());
}

// fix-form-copy-reactions-0143-r2: a sent death and the NEXT2-15 R4 hold, combined.
TEST_CASE("form copy reactions r2: a sent death skips the R4 hold, a Villain's keeps it, no death keeps it") {
    // A player shown as Link after a form: the copy went after its death, then the off: Link at once, every frame.
    Copies c;
    c.Form(On(2, 1), 0);
    REQUIRE(c.Plan(kField, kPack, 0).size() == 1);
    c.Live(2, 1, true, 0);
    c.Died(2, 1);
    c.Live(2, 1, false, 1500);
    CHECK(c.HideLinkOf().empty());
    c.Plan(kField, kPack, 1510);
    CHECK(c.HideLinkOf().empty());
    c.Form(Off(2, 1), 2000);
    c.Plan(kField, kPack, 2000);
    CHECK(c.HideLinkOf().empty());
    // Their next form, no death: a lost copy keeps the R4 hold (the old epoch's death does not carry over) ...
    c.Form(On(2, 2), 3000);
    REQUIRE(c.Plan(kField, kPack, 3000).size() == 1);
    c.Live(2, 2, true, 3000);
    c.Live(2, 2, false, 4000);
    c.Plan(kField, kPack, 4010);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    c.Plan(kField, kPack, 4000 + Copies::kLostHoldMs);
    CHECK(c.HideLinkOf().empty());
    // ... and a plain off of a shown form keeps the kBridgeOffMs hold.
    c.Form(On(2, 3), 9000);
    REQUIRE(c.Plan(kField, kPack, 9000).size() == 1);
    c.Live(2, 3, true, 9000);
    c.Form(Off(2, 3), 9100);
    c.Plan(kField, kPack, 9100);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    c.Plan(kField, kPack, 9100 + Copies::kBridgeOffMs);
    CHECK(c.HideLinkOf().empty());
    // The death sent while the copy is live and the off at once (the copy not gone yet): Link at once too.
    c.Form(On(2, 4), 12000);
    REQUIRE(c.Plan(kField, kPack, 12000).size() == 1);
    c.Live(2, 4, true, 12000);
    c.Died(2, 4);
    c.Form(Off(2, 4), 12100);
    c.Plan(kField, kPack, 12100);
    CHECK(c.HideLinkOf().empty());

    // A Heroes vs Villains Villain (its game passes kLostHoldMs): its form's death is followed by the spirit's form,
    // and a Villain is never shown as Link: the death plays, then Link stays hidden through the off to the spirit.
    Copies v;
    v.Form(On(3, 1), 0, Copies::kLostHoldMs);
    REQUIRE(v.Plan(kField, kPack, 0).size() == 1);
    v.Live(3, 1, true, 0);
    v.Died(3, 1);
    v.Live(3, 1, false, 1500);
    CHECK(v.HideLinkOf() == std::set<std::uint8_t>{3});
    CHECK(v.Plan(kField, kPack, 1510).empty());  // (the dead copy is not made again)
    CHECK(v.HideLinkOf() == std::set<std::uint8_t>{3});
    v.Form(Off(3, 1), 2500, Copies::kLostHoldMs);
    v.Plan(kField, kPack, 2500);
    CHECK(v.HideLinkOf() == std::set<std::uint8_t>{3});
    v.Form(On(3, 2), 2600, Copies::kLostHoldMs);  // the spirit
    REQUIRE(v.Plan(kField, kPack, 2600).size() == 1);
    CHECK(v.HideLinkOf() == std::set<std::uint8_t>{3});
    v.Live(3, 2, true, 2620);
    CHECK(v.HideLinkOf() == std::set<std::uint8_t>{3});
    // A Villain's death and off while the copy still plays it: held for the spirit as well.
    Copies w;
    w.Form(On(4, 1), 0, Copies::kLostHoldMs);
    REQUIRE(w.Plan(kField, kPack, 0).size() == 1);
    w.Live(4, 1, true, 0);
    w.Died(4, 1);
    w.Form(Off(4, 1), 100, Copies::kLostHoldMs);
    w.Plan(kField, kPack, 100);
    CHECK(w.HideLinkOf() == std::set<std::uint8_t>{4});
    w.Plan(kField, kPack, 100 + Copies::kLostHoldMs);
    CHECK(w.HideLinkOf().empty());  // (no spirit came: Link once the hold is out)
}

TEST_CASE("form copy reactions: a Foe shows a hit once (its own reaction, the sent one skipped), a plain copy always") {
    using CoopEnemyForms::verb::kInterruptDie;
    using CoopEnemyForms::verb::kInterruptSmallHit;
    constexpr std::int32_t kMediumHit = 135;
    // A Foe whose own reaction ran 300 ms ago: the form's reaction to the same hit is skipped.
    CHECK(SkipSentReaction(true, kInterruptSmallHit, 10000, 10300));
    CHECK(SkipSentReaction(true, kMediumHit, 10000, 10000 + kFoeOwnReactionMs));
    // Past the window it is another hit (a real enemy's on their screen): asked.
    CHECK_FALSE(SkipSentReaction(true, kMediumHit, 10000, 10001 + kFoeOwnReactionMs));
    // No own reaction, a plain copy, a death, a move that is no reaction: never skipped.
    CHECK_FALSE(SkipSentReaction(true, kInterruptSmallHit, std::nullopt, 10300));
    CHECK_FALSE(SkipSentReaction(false, kInterruptSmallHit, 10000, 10300));
    CHECK_FALSE(SkipSentReaction(true, kInterruptDie, 10000, 10300));
    CHECK_FALSE(SkipSentReaction(true, 40, 10000, 10300));
    // A clock read before the note (another thread): not skipped.
    CHECK_FALSE(SkipSentReaction(true, kInterruptSmallHit, 10300, 10000));
}

// design-form-swap-effect-0143 phase 2: the watcher's rule (Copies::SwapStep).
namespace {
using SwapEmit = CoopFormSwapEffect::Emit;
// One frame of the game side: Plan, Live for each want (`live`: the copy is on our actor list), then SwapStep;
// player 2's emit.
SwapEmit SwapFrame(Copies& c, std::uint64_t t, bool live, bool quiet_starts = false,
                   const std::set<std::uint8_t>& quiet = {}, const std::optional<std::string>& scene = kField) {
    for (const auto& w : c.Plan(scene, kPack, t)) {
        c.Live(w.player, w.epoch, live, t);
    }
    for (const auto& s : c.SwapStep(scene, t, quiet_starts, quiet)) {
        if (s.player == 2) return s.emit;
    }
    return SwapEmit::none;
}
}  // namespace

TEST_CASE("form swap effect (watcher): in at a fresh want, the swirl again at a late live, out when the Link is shown") {
    Copies c;
    c.Form(On(2, 1), 1000);
    CHECK(SwapFrame(c, 1000, false) == SwapEmit::in);   // their Link copy still shown: the swirl, the copy comes
    CHECK(SwapFrame(c, 1016, false) == SwapEmit::none);
    CHECK(SwapFrame(c, 1100, true) == SwapEmit::none);  // live quickly: no second swirl
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    c.Form(Off(2, 1), 5000);
    CHECK(SwapFrame(c, 5000, false) == SwapEmit::none);  // the off's bridge keeps the Link hidden for a next form
    CHECK(SwapFrame(c, 5000 + Copies::kBridgeOffMs - 1, false) == SwapEmit::none);
    CHECK(SwapFrame(c, 5000 + Copies::kBridgeOffMs, false) == SwapEmit::out);  // shown again: the swirl
    CHECK(SwapFrame(c, 6000, false) == SwapEmit::none);
    // A slow make: the swirl once more when the copy arrives.
    c.Form(On(2, 2), 10000);
    CHECK(SwapFrame(c, 10000, false) == SwapEmit::in);
    CHECK(SwapFrame(c, 10000 + CoopFormSwapEffect::kCoverMs + 1, true) == SwapEmit::cover);
    // A copy given up (never live): their Link copy was never hidden, nothing more.
    Copies g;
    g.Form(On(2, 1), 0);
    CHECK(SwapFrame(g, 0, false) == SwapEmit::in);
    CHECK(SwapFrame(g, Copies::kMakeMs, false) == SwapEmit::none);
    CHECK(g.HideLinkOf().empty());
}

TEST_CASE("form swap effect (watcher): their switch is one out and no in, with or without an off between") {
    Copies c;
    c.Form(On(2, 1), 0);
    CHECK(SwapFrame(c, 0, false) == SwapEmit::in);
    CHECK(SwapFrame(c, 100, true) == SwapEmit::none);
    // Form to form as their game says it (the last form stays on until the next is live): a new epoch at once.
    c.Form(On(2, 2), 2000);
    CHECK(SwapFrame(c, 2000, false) == SwapEmit::out);  // the Link copy stays hidden (the bridge): one swirl
    CHECK(SwapFrame(c, 2900, true) == SwapEmit::none);  // the next copy: no in, no cover
    // An off, then a next form inside the bridge.
    c.Form(Off(2, 2), 4000);
    CHECK(SwapFrame(c, 4000, false) == SwapEmit::none);
    c.Form(On(2, 3), 4300);
    CHECK(SwapFrame(c, 4300, false) == SwapEmit::out);
    CHECK(SwapFrame(c, 5000, true) == SwapEmit::none);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});
    c.Form(Off(2, 3), 6000);
    SwapFrame(c, 6000, false);
    CHECK(SwapFrame(c, 6000 + Copies::kBridgeOffMs, false) == SwapEmit::out);
}

TEST_CASE("form swap effect (watcher): three players: each swirl is its own player's, a Villain's stays quiet") {
    Copies c;
    const std::set<std::uint8_t> villain{4};
    c.Form(On(2, 1), 0);
    c.Form(On(3, 7), 0);
    c.Form(On(4, 2), 0);
    for (const auto& w : c.Plan(kField, kPack, 0)) c.Live(w.player, w.epoch, false, 0);
    std::map<std::uint8_t, SwapEmit> got;
    for (const auto& s : c.SwapStep(kField, 0, false, villain)) got[s.player] = s.emit;
    CHECK(got[2] == SwapEmit::in);
    CHECK(got[3] == SwapEmit::in);
    CHECK(got[4] == SwapEmit::none);
    c.Forget(3);  // one leaving changes nobody else's
    for (const auto& w : c.Plan(kField, kPack, 100)) c.Live(w.player, w.epoch, true, 100);
    got.clear();
    for (const auto& s : c.SwapStep(kField, 100, false, villain)) got[s.player] = s.emit;
    CHECK(got.count(3) == 0);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2, 4});
}

TEST_CASE("form swap effect (watcher): quiet starts and quiet ends") {
    // A form heard long before its want (our scene change in, a repeat): no in; its later end still shows.
    Copies c;
    c.Form(On(2, 1), 0);
    CHECK(SwapFrame(c, 0, false, false, {}, std::optional<std::string>{"LonLonRanch"}) == SwapEmit::none);
    c.Form(On(2, 1), 4000);  // (the repeat)
    CHECK(SwapFrame(c, 4000, false) == SwapEmit::none);
    CHECK(SwapFrame(c, 4100, true) == SwapEmit::none);
    c.Form(Off(2, 1), 5000);
    SwapFrame(c, 5000, false);
    CHECK(SwapFrame(c, 5000 + Copies::kBridgeOffMs, false) == SwapEmit::out);
    // Our session just began (a late join): no in.
    Copies j;
    j.Form(On(2, 1), 0);
    CHECK(SwapFrame(j, 0, false, true) == SwapEmit::none);
    CHECK(SwapFrame(j, 1000, true, true) == SwapEmit::none);  // (and no cover)
    // A Heroes vs Villains Villain: no in, no out.
    Copies v;
    const std::set<std::uint8_t> villain{2};
    v.Form(On(2, 1), 0);
    CHECK(SwapFrame(v, 0, false, false, villain) == SwapEmit::none);
    CHECK(SwapFrame(v, 100, true, false, villain) == SwapEmit::none);
    v.Form(Off(2, 1), 1000);
    SwapFrame(v, 1000, false, false, villain);
    CHECK(SwapFrame(v, 1000 + Copies::kBridgeOffMs, false, false, villain) == SwapEmit::none);
    // Their death: the newest move of that epoch is InterruptDie, then the off: quiet.
    Copies d;
    d.Form(On(2, 1), 0);
    CHECK(SwapFrame(d, 0, false) == SwapEmit::in);
    SwapFrame(d, 100, true);
    d.Moves(proto::FormMoves{2, 1, 1, {proto::FormMove{1, Act(CoopEnemyForms::verb::kInterruptDie), ""}}});
    d.Form(Off(2, 1), 2000);
    SwapFrame(d, 2000, false);
    CHECK(SwapFrame(d, 2000 + Copies::kBridgeOffMs, false) == SwapEmit::none);
    // A live copy lost here (killed on our screen) while their form is on: its hold ends quietly.
    Copies l;
    l.Form(On(2, 1), 0);
    SwapFrame(l, 0, false);
    SwapFrame(l, 100, true);
    CHECK(SwapFrame(l, 500, false) == SwapEmit::none);  // lost: the Link kept hidden kLostHoldMs
    CHECK(SwapFrame(l, 500 + Copies::kLostHoldMs, false) == SwapEmit::none);
    CHECK(l.HideLinkOf().empty());
    // ... made again here (their form still on): its later end shows as any other.
    CHECK(SwapFrame(l, 500 + Copies::kLostHoldMs + 100, true) == SwapEmit::none);
    CHECK(l.HideLinkOf() == std::set<std::uint8_t>{2});
    l.Form(Off(2, 1), 9000);
    SwapFrame(l, 9000, false);
    CHECK(SwapFrame(l, 9000 + Copies::kBridgeOffMs, false) == SwapEmit::out);
    // Stale (no PLAYER_FORM for kStaleMs): the copy goes, the Link is shown, quietly.
    Copies s;
    s.Form(On(2, 1), 0);
    SwapFrame(s, 0, false);
    SwapFrame(s, 100, true);
    CHECK(SwapFrame(s, Copies::kStaleMs, false) == SwapEmit::none);
    CHECK(s.HideLinkOf().empty());
    // PLAYER_LEFT: forgotten, nothing.
    Copies f;
    f.Form(On(2, 1), 0);
    SwapFrame(f, 0, false);
    SwapFrame(f, 100, true);
    f.Forget(2);
    CHECK(SwapFrame(f, 200, false) == SwapEmit::none);
}


// fix-form-puppet-mirror-0144: a fresh move waits for the body shown (CoopShowDelay, at most 250 ms) since the frame it
// was first seen; the previous move repeats meanwhile; order kept, one a frame. The caller's Move rule with the clock.
namespace {
struct HeldCopy {
    Copies::AskClock clock;
    std::uint32_t epoch = 1, done = 0;
    std::optional<proto::FormMove> repeat;
    bool fresh = false;
    std::optional<Copies::Ask> Frame(const std::vector<proto::FormMove>& moves, std::uint64_t now, std::uint64_t wait) {
        clock.See(epoch, done, moves, now);
        auto ask = Copies::AskNow(true, moves, done);
        if (ask && !clock.Due(ask->move.seq, now, wait)) ask.reset();
        fresh = ask.has_value();
        if (ask) {
            repeat = Copies::RepeatOf(ask->move);
            done = ask->move.seq;
        } else {
            ask = Copies::RepeatNow(true, repeat, std::nullopt, Place{0, 0, 0}, std::nullopt, false);
        }
        return ask;
    }
};
}  // namespace

TEST_CASE("form-puppet-mirror: a move is asked once the copy's body shows it, the previous one repeats until then") {
    CHECK(Copies::AskWaitMs(60'000) == 60);
    CHECK(Copies::AskWaitMs(400'000) == Copies::kAskWaitCapMs);  // capped at 250 ms
    HeldCopy c;
    const proto::FormMove wait{1, Act(40), ""}, swing{2, Act(7), ""}, swing2{3, Act(8), ""};
    // The first move of a copy (start from the newest): waits the delay once.
    auto a = c.Frame({wait}, 1000, 80);
    CHECK_FALSE(a);
    a = c.Frame({wait}, 1064, 80);
    CHECK_FALSE(a);
    a = c.Frame({wait}, 1080, 80);
    REQUIRE(a);
    CHECK(c.fresh);
    CHECK(a->move.seq == 1);
    CHECK(c.clock.WaitedMs(1, 1080) == 80);  // (the ask line's "after 80 ms"; forgotten at the next See)
    // Two swings in one frame: the first waits 80 ms, the Wait repeats meanwhile; the second goes the frame after.
    std::uint64_t now = 2000;
    for (; now < 2080; now += 16) {
        a = c.Frame({wait, swing, swing2}, now, 80);
        REQUIRE(a);
        CHECK_FALSE(c.fresh);
        CHECK(a->move.action.verb == 40);  // the previous move's repeat
    }
    a = c.Frame({wait, swing, swing2}, now, 80);
    REQUIRE(a);
    CHECK(c.fresh);
    CHECK(a->move.seq == 2);
    now += 16;
    a = c.Frame({wait, swing, swing2}, now, 80);
    REQUIRE(a);
    CHECK(c.fresh);
    CHECK(a->move.seq == 3);  // stamped with seq 2: not a second delay
    // The cap: a 1 s delay holds a move 250 ms, no more.
    const proto::FormMove walk{4, Act(1), ""};
    a = c.Frame({swing2, walk}, 5000, 1000);
    CHECK_FALSE(c.fresh);
    a = c.Frame({swing2, walk}, 5249, 1000);
    CHECK_FALSE(c.fresh);
    a = c.Frame({swing2, walk}, 5250, 1000);
    CHECK(c.fresh);
    CHECK(a->move.seq == 4);
}

TEST_CASE("form-puppet-mirror: a reaction waits the same, a new epoch or a copy made again waits once from the newest") {
    const std::int32_t die = CoopEnemyForms::verb::kInterruptDie;
    REQUIRE(SentReaction(die));
    HeldCopy c;
    c.Frame({proto::FormMove{1, Act(40), ""}}, 1000, 60);
    REQUIRE(c.Frame({proto::FormMove{1, Act(40), ""}}, 1060, 60));
    const std::vector<proto::FormMove> hit{proto::FormMove{1, Act(40), ""}, proto::FormMove{2, Act(die), ""}};
    c.Frame(hit, 2000, 60);
    CHECK_FALSE(c.fresh);
    auto a = c.Frame(hit, 2060, 60);
    REQUIRE(a);
    CHECK(c.fresh);
    CHECK(a->move.action.verb == die);
    // A new epoch: its seqs start again; its newest waits the delay (no stamp of the old epoch counts).
    c.epoch = 2;
    c.done = 0;
    c.Frame({proto::FormMove{2, Act(7), ""}}, 3000, 60);
    CHECK_FALSE(c.fresh);
    c.Frame({proto::FormMove{2, Act(7), ""}}, 3060, 60);
    CHECK(c.fresh);
    // The copy made again (the game: done back to 0, its clock new): waits once.
    c.clock = {};
    c.done = 0;
    c.Frame({proto::FormMove{5, Act(8), ""}}, 4000, 60);
    CHECK_FALSE(c.fresh);
    c.Frame({proto::FormMove{5, Act(8), ""}}, 4060, 60);
    CHECK(c.fresh);
}

TEST_CASE("form copies: asks counted from 4 threads at once lose no count (design-thread-audit-part2 F1)") {
    std::atomic<std::uint64_t> word{0};
    constexpr int kThreads = 4;
    constexpr int kAsks = 10000;
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&word, t] {
            for (int i = 0; i < kAsks; ++i) CountAsk(word, 100 + t);
        });
    }
    for (auto& th : threads) th.join();
    const std::uint64_t w = word.load();
    CHECK((w >> 32) == std::uint64_t{kThreads} * kAsks);
    const auto newest = static_cast<std::int32_t>(static_cast<std::uint32_t>(w));
    CHECK(newest >= 100);
    CHECK(newest < 100 + kThreads);
    // One ask: count 1, that verb (as PackAsk).
    std::atomic<std::uint64_t> one{0};
    CountAsk(one, 37);
    CHECK(one.load() == PackAsk(1, 37));
}
