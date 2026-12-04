// Tests for enemy forms in co-op, the pure part (lichii/hook/coop_form_copies.cpp, row 342 P3).
#include <doctest/doctest.h>

#include <algorithm>
#include <cstring>
#include <optional>
#include <ostream>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_enemy_forms_game.h"
#include "coop_form_copies.h"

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
    CHECK(c.HideLinkOf().empty());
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

TEST_CASE("form copies: back to Link, a new epoch, a player leaving, silence: the copy goes and Link shows") {
    Copies c;
    c.Form(On(2, 1), 0);
    REQUIRE(c.Plan(kField, kPack, 0).size() == 1);
    c.Live(2, 1, true);
    c.Form(Off(2, 1), 100);
    CHECK(c.Plan(kField, kPack, 100).empty());
    CHECK(c.HideLinkOf().empty());
    c.Live(2, 1, true);  // (a late report of the old copy: ignored)
    CHECK(c.HideLinkOf().empty());

    c.Form(On(2, 2), 200);
    auto wants = c.Plan(kField, kPack, 200);
    REQUIRE(wants.size() == 1);
    CHECK(wants[0].epoch == 2);
    c.Live(2, 1, true);  // the old epoch's copy: not this one
    CHECK(c.HideLinkOf().empty());
    c.Live(2, 2, true);
    CHECK(c.HideLinkOf() == std::set<std::uint8_t>{2});

    // Silence (their game stopped sending: crashed, cable out): off after kStaleMs.
    CHECK(c.Plan(kField, kPack, 200 + Copies::kStaleMs - 1).size() == 1);
    CHECK(c.Plan(kField, kPack, 200 + Copies::kStaleMs).empty());
    CHECK(c.HideLinkOf().empty());

    // PLAYER_LEFT.
    c.Form(On(3, 1), 20000);
    REQUIRE(c.Plan(kField, kPack, 20000).size() == 1);
    c.Live(3, 1, true);
    c.Forget(3);
    CHECK(c.Plan(kField, kPack, 20001).empty());
    CHECK(c.HideLinkOf().empty());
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
    CHECK(PackCopiesIn(R"({"forms": [{"actor": "CoopFormCopy_Octorok"}]})").empty());  // a kind the hook does not know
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
    CHECK(PackCopiesIn(R"({"forms": [{"actor": "CoopFormFoe_Octorok"}]})").empty());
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
