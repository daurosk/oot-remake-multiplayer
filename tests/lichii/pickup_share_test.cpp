// SPDX-License-Identifier: GPL-3.0-or-later
// CoopPickupShare (design-shared-pickups-0143 P1): the host's rule, the drop table, and the pure give / cap / dedup /
// confirm / coalesce logic.
#include <doctest/doctest.h>

#include <map>
#include <set>

#include "coop_cheat_give.h"
#include "coop_hv_mode.h"
#include "coop_pickup_share.h"
#include "coop_race_mode.h"

namespace {

namespace ps = CoopPickupShare;
namespace proto = coop::protocol;
using proto::FlagEntry;
using proto::FlagKey;
using proto::FlagKind;
using coop::host::flag_hash;

class PickupFlags final : public coop::host::FlagStore {
public:
    std::map<std::uint32_t, FlagEntry> flags;
    std::set<std::uint32_t> refuses;
    int writes = 0;

    void put(std::uint32_t hash, std::int32_t value, FlagKind kind = FlagKind::int32) {
        flags[hash] = FlagEntry(FlagKey(hash, 0), kind, static_cast<std::uint32_t>(value));
    }
    void put(const char* name, std::int32_t value, FlagKind kind = FlagKind::int32) { put(flag_hash(name), value, kind); }
    std::int32_t at(std::uint32_t hash) const { return static_cast<std::int32_t>(flags.at(hash).value); }
    std::int32_t at(const char* name) const { return at(flag_hash(name)); }
    std::optional<FlagEntry> read(FlagKey key) override {
        const auto it = flags.find(key.hash);
        if (it == flags.end()) return std::nullopt;
        return it->second;
    }
    bool write(const FlagEntry& entry) override {
        const auto it = flags.find(entry.key.hash);
        if (it == flags.end() || it->second.kind != entry.kind || refuses.count(entry.key.hash)) return false;
        it->second.value = entry.value;
        ++writes;
        return true;
    }
};

constexpr std::uint32_t kWallet = 0xe0010a50, kQuiver = 0x418db791, kBombBag = 0xe753508b;

// A player with a wallet of 200, 10 of 20 hearts (quarters 40 of 80), magic 0 of 240, no quiver, bombs 5 of 20.
PickupFlags Player() {
    PickupFlags f;
    f.put("PlayerStatus.CurrentRupee", 190);
    f.put(kWallet, 200);
    f.put("PlayerStatus.Life", 40);
    f.put("PlayerStatus.MaxLife", 80);
    f.put("PlayerStatus.MP", 0);
    f.put("PlayerStatus.MPMax", 240);
    f.put("PouchData.Item_Arrow_Normal.StockNum", 0);
    f.put(kQuiver, 0);
    f.put("PouchData.Item_Bomb.StockNum", 5);
    f.put(kBombBag, 20);
    f.put("PouchData.Item_Bombchu.StockNum", 0);
    f.put("IsGet.Item_Bombchu", 0, FlagKind::boolean);
    return f;
}

proto::PickupShare From(std::uint8_t player, std::uint32_t epoch, std::uint32_t seq, ps::Kind kind,
                        std::uint16_t amount) {
    return proto::PickupShare{player, epoch, seq, static_cast<std::uint8_t>(kind), amount};
}

}  // namespace

TEST_CASE("pickup share rule: own by default, the host's choice in force, guests follow, migration keeps it") {
    ps::SetChoice(false);
    ps::OnWelcomed(false);
    CHECK_FALSE(ps::InForce());  // a guest not told yet, or an older host (no entry): own
    ps::OnHostSettings({{"coop", "floor_switches", "off"}});
    CHECK_FALSE(ps::InForce());
    CHECK_FALSE(ps::Of({{"coop", "race", "on"}}).has_value());
    ps::OnHostSettings({{"coop", "pickups", "shared"}});
    CHECK(ps::InForce());
    CHECK(ps::AsSetting().value == "shared");
    CHECK(ps::ModeLine() == "coop: pickups: Shared (host)");
    ps::SetChoice(false);
    ps::OnHosting();  // the host left: the session keeps what its host told
    CHECK(ps::InForce());
    ps::OnHostSettings({{"coop", "pickups", "own"}});
    CHECK_FALSE(ps::InForce());
    CHECK(ps::ModeLine() == "coop: pickups: Not shared (host)");
    ps::SetChoice(true);
    ps::OnWelcomed(true);  // a new session, we host: our choice
    CHECK(ps::InForce());
    CHECK(ps::AsSetting().key == "pickups");
    CHECK(ps::AsSetting().mod_id == "coop");
    ps::SetChoice(false);
    ps::OnWelcomed(true);
    CHECK_FALSE(ps::InForce());
    CHECK(ps::AsSetting().value == "own");
}

TEST_CASE("pickup share rule: race mode and Heroes vs Villains force it off") {
    ps::SetChoice(true);
    CoopRaceMode::SetChoice(true);
    CoopRaceMode::OnWelcomed(true);
    ps::OnWelcomed(true);
    CHECK(ps::Setting());
    CHECK_FALSE(ps::InForce());
    CHECK(ps::AsSetting().value == "shared");  // the host's rule is still sent as it is
    CHECK(ps::ModeLine() == "coop: pickups: Not shared (race mode)");
    CoopRaceMode::SetChoice(false);
    CoopRaceMode::OnWelcomed(true);
    CHECK(ps::InForce());
    proto::HvSettings hv;
    hv.on = true;
    CoopHvMode::SetChoice(hv);
    CoopHvMode::OnWelcomed(true);
    CHECK(ps::InForce());  // staged (design-hv-setup-menu-0144): not in force until the host's Start
    CoopHvMode::OnSetup(proto::HvSetup{proto::HvStage::started, 1, 0, {}, {}});
    CHECK_FALSE(ps::InForce());
    CHECK(ps::ModeLine() == "coop: pickups: Not shared (Heroes vs Villains)");
    CoopHvMode::OnLeft();
    CoopHvMode::SetChoice(proto::HvSettings{});
    CHECK(ps::InForce());
    ps::SetChoice(false);
    ps::OnWelcomed(true);
}

TEST_CASE("pickup share table: the game's own amounts, and nothing for what is not shared") {
    CHECK(ps::Lookup("Obj_Rupee_Green")->amount == 1);
    CHECK(ps::Lookup("Obj_Rupee_Blue")->amount == 5);
    CHECK(ps::Lookup("Obj_Rupee_Red")->amount == 20);
    CHECK(ps::Lookup("Obj_Rupee_Gold")->kind == ps::Kind::rupee);
    CHECK(ps::Lookup("Obj_Heart")->kind == ps::Kind::life);
    CHECK(ps::Lookup("Obj_Heart")->amount == 4);  // one heart, in quarters
    CHECK(ps::Lookup("Obj_MagicJar_Large")->kind == ps::Kind::magic);
    CHECK(ps::Lookup("Obj_ArrowBundle_Large")->kind == ps::Kind::arrow);
    CHECK(ps::Lookup("Obj_Bombchu")->kind == ps::Kind::bombchu);
    CHECK(ps::Lookup("Obj_DekuStick")->kind == ps::Kind::stick);
    CHECK_FALSE(ps::Lookup("Obj_Fairy"));         // per player, could revive
    CHECK_FALSE(ps::Lookup("Obj_Rupee_Silver"));  // puzzle keys
    CHECK_FALSE(ps::Lookup("Obj_Arrow_Fire"));    // an item, not a count
    CHECK_FALSE(ps::Lookup("Enemy_Octarok"));
    CHECK(ps::KindOf(8) == ps::Kind::bombchu);
    CHECK_FALSE(ps::KindOf(9));
}

TEST_CASE("pickup share give: up to our own caps, none without the bag, nothing at full, never IsGet") {
    PickupFlags f = Player();
    ps::Inbox in;
    REQUIRE(in.Receive(From(2, 11, 0, ps::Kind::rupee, 20), 1, true, 0));
    REQUIRE(in.Receive(From(2, 11, 1, ps::Kind::arrow, 10), 1, true, 0));    // no quiver: cap 0
    REQUIRE(in.Receive(From(2, 11, 2, ps::Kind::bomb, 1), 1, true, 0));
    REQUIRE(in.Receive(From(2, 11, 3, ps::Kind::bombchu, 5), 1, true, 0));  // never had bombchus
    REQUIRE(in.Receive(From(3, 9, 0, ps::Kind::magic, 120), 1, true, 0));
    const auto given = in.Apply(f, ps::Own{}, 1000);
    REQUIRE(given.size() == 5);
    CHECK(given[0].given == 10);
    CHECK(given[0].capped == 10);  // the rest of a capped gain is lost, never banked
    CHECK(f.at("PlayerStatus.CurrentRupee") == 200);
    CHECK(given[1].given == 0);
    CHECK(f.at("PouchData.Item_Arrow_Normal.StockNum") == 0);
    CHECK(f.at(kQuiver) == 0);  // capacity untouched
    CHECK(f.at("PouchData.Item_Bomb.StockNum") == 6);
    CHECK(given[3].given == 0);
    CHECK(f.at("IsGet.Item_Bombchu") == 0);  // IsGet untouched
    CHECK(f.at("PlayerStatus.MP") == 120);
    CHECK(in.held() == 0);

    f.put("IsGet.Item_Bombchu", 1, FlagKind::boolean);  // had them once: the bomb bag's room
    f.put("PlayerStatus.Life", 80);                      // full hearts
    REQUIRE(in.Receive(From(2, 11, 4, ps::Kind::bombchu, 5), 1, true, 0));
    REQUIRE(in.Receive(From(2, 11, 5, ps::Kind::life, 4), 1, true, 0));
    const auto more = in.Apply(f, ps::Own{}, 2000);
    REQUIRE(more.size() == 2);
    CHECK(f.at("PouchData.Item_Bombchu.StockNum") == 5);
    CHECK(more[1].given == 0);
    CHECK(more[1].dropped.empty());
    CHECK(f.at("PlayerStatus.Life") == 80);
}

TEST_CASE("pickup share give: no revive, a downed or dead player gets no life or magic, a form no life") {
    PickupFlags f = Player();
    ps::Inbox in;
    auto tell = [&](std::uint32_t seq, ps::Kind kind, std::uint16_t n) {
        REQUIRE(in.Receive(From(2, 5, seq, kind, n), 1, true, 0));
    };
    tell(0, ps::Kind::life, 4);
    tell(1, ps::Kind::magic, 60);
    tell(2, ps::Kind::rupee, 5);
    auto g = in.Apply(f, ps::Own{true, false, false, false}, 10);  // downed
    REQUIRE(g.size() == 3);
    CHECK(g[0].dropped == "we are down");
    CHECK(g[1].dropped == "we are down");
    CHECK(g[2].given == 5);
    CHECK(f.at("PlayerStatus.Life") == 40);
    CHECK(f.at("PlayerStatus.MP") == 0);
    CHECK(in.held() == 0);  // dropped at once, not held
    tell(3, ps::Kind::life, 4);
    tell(4, ps::Kind::magic, 60);
    g = in.Apply(f, ps::Own{true, true, true, false}, 20);  // formed
    CHECK(g[0].dropped == "we are in a form");
    CHECK(g[1].given == 60);  // magic goes to Link's own
    f.put("PlayerStatus.Life", 0);  // dead
    tell(5, ps::Kind::life, 4);
    g = in.Apply(f, ps::Own{}, 30);
    CHECK(g[0].dropped == "we are down");
    CHECK(f.at("PlayerStatus.Life") == 0);
}

TEST_CASE("pickup share give: held without our Link, given when it is back, dropped after 30 s") {
    PickupFlags f = Player();
    ps::Inbox in;
    REQUIRE(in.Receive(From(2, 5, 0, ps::Kind::rupee, 5), 1, true, 0));
    REQUIRE(in.Receive(From(2, 5, 1, ps::Kind::life, 4), 1, true, 0));
    CHECK(in.Apply(f, ps::Own{false, true, false, false}, 1'000'000).empty());
    CHECK(in.held() == 2);
    CHECK(f.writes == 0);
    // Link back, but its Life component not found yet (LinkBackedFlags fails the write): held, the rupees given.
    f.refuses.insert(flag_hash("PlayerStatus.Life"));
    auto g = in.Apply(f, ps::Own{}, 2'000'000);
    REQUIRE(g.size() == 1);
    CHECK(g[0].kind == ps::Kind::rupee);
    CHECK(in.held() == 1);
    f.refuses.clear();
    g = in.Apply(f, ps::Own{}, 3'000'000);
    REQUIRE(g.size() == 1);
    CHECK(f.at("PlayerStatus.Life") == 44);
    REQUIRE(in.Receive(From(2, 5, 2, ps::Kind::rupee, 5), 1, true, 4'000'000));
    CHECK(in.Apply(f, ps::Own{false, true, false, false}, 33'999'999).empty());
    g = in.Apply(f, ps::Own{false, true, false, false}, 34'000'000);
    REQUIRE(g.size() == 1);
    CHECK(g[0].dropped == "no Link for 30 s");
    CHECK(ps::DroppedLine(g[0]) == "coop: pickup share: rupee x5 from player 2 dropped (no Link for 30 s)");
    CHECK(in.held() == 0);
}

TEST_CASE("pickup share receive: one pickup one gain, a new epoch starts again, ours, off or bad refused") {
    ps::Inbox in;
    CHECK(in.Receive(From(2, 7, 0, ps::Kind::rupee, 1), 1, true, 0));
    CHECK_FALSE(in.Receive(From(2, 7, 0, ps::Kind::rupee, 1), 1, true, 0));  // a resend
    CHECK(in.Receive(From(2, 7, 1, ps::Kind::rupee, 1), 1, true, 0));
    CHECK_FALSE(in.Receive(From(2, 7, 1, ps::Kind::rupee, 1), 1, true, 0));
    CHECK(in.Receive(From(2, 8, 0, ps::Kind::rupee, 1), 1, true, 0));  // rejoined: a new epoch, seq from 0
    CHECK(in.Receive(From(3, 7, 0, ps::Kind::rupee, 1), 1, true, 0));  // another player's own seq
    CHECK_FALSE(in.Receive(From(1, 9, 0, ps::Kind::rupee, 1), 1, true, 0));   // our own
    CHECK_FALSE(in.Receive(From(4, 9, 0, ps::Kind::rupee, 1), 1, false, 0));  // the rule not in force
    CHECK_FALSE(in.Receive(proto::PickupShare{4, 9, 0, 9, 1}, 1, true, 0));    // no such kind
    CHECK_FALSE(in.Receive(From(4, 9, 0, ps::Kind::rupee, 1001), 1, true, 0));
    CHECK(in.held() == 4);
    in.Reset();
    CHECK(in.held() == 0);
    CHECK(in.Receive(From(2, 7, 0, ps::Kind::rupee, 1), 1, true, 0));  // a new connection of ours forgets them
}

TEST_CASE("pickup share send: summed per kind, one message per kind per 250 ms, seq + 1, nothing when nothing") {
    ps::Outbox out(42);
    CHECK(out.Due(0).empty());  // no pickup: zero sends
    for (int i = 0; i < 5; ++i) out.Add(ps::Kind::rupee, 1, 1);
    out.Add(ps::Kind::life, 4, 0);
    auto sent = out.Due(1'000);
    REQUIRE(sent.size() == 2);
    CHECK(sent[0].message.kind == 0);
    CHECK(sent[0].message.amount == 5);
    CHECK(sent[0].message.epoch == 42);
    CHECK(sent[0].message.seq == 0);
    CHECK(sent[1].message.seq == 1);
    CHECK(ps::SentLine(sent[0]) == "coop: pickup share: sent rupee x5 seq 0 (table 5, game gave 5)");
    CHECK(ps::SentLine(sent[1]) == "coop: pickup share: sent life x4 seq 1 (table 4, game gave 0)");
    out.Add(ps::Kind::rupee, 20, 20);
    CHECK(out.Due(200'000).empty());  // within 250 ms of the last rupee message
    sent = out.Due(251'000);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].message.amount == 20);
    CHECK(sent[0].message.seq == 2);
    for (int i = 0; i < 6; ++i) out.Add(ps::Kind::rupee, 200, 200);  // 1200: more than one message's worth
    sent = out.Due(600'000);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].message.amount == 1000);
    sent = out.Due(900'000);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].message.amount == 200);
    out.Reset(43);
    out.Add(ps::Kind::bomb, 1, 1);
    sent = out.Due(900'001);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].message.seq == 0);
    CHECK(sent[0].message.epoch == 43);
    CHECK(ps::NewEpoch() != 0);
}

TEST_CASE("pickup share confirm: shared only when our count rose or stood at its cap") {
    PickupFlags f = Player();
    ps::Confirm c;
    CHECK_FALSE(c.Confirmed(ps::Kind::rupee, 0));  // nothing sampled
    c.Sample(0, ps::Read(f));
    c.Sample(100'000, ps::Read(f));
    CHECK_FALSE(c.Confirmed(ps::Kind::rupee, 50'000));  // a blink-out near our Link: no rise, room left
    f.put("PlayerStatus.CurrentRupee", 195);
    c.Sample(200'000, ps::Read(f));
    CHECK(c.Confirmed(ps::Kind::rupee, 150'000));
    CHECK(c.GainSince(ps::Kind::rupee, 150'000) == 5);
    CHECK(c.GainSince(ps::Kind::rupee, 0) == 5);
    f.put("PlayerStatus.Life", 80);  // full hearts: a heart taken for nothing still counts
    c.Sample(300'000, ps::Read(f));
    CHECK(c.Confirmed(ps::Kind::life, 290'000));
    CHECK(c.AtCap(ps::Kind::life));
    CHECK_FALSE(c.AtCap(ps::Kind::arrow));  // no quiver: cap 0, never "at cap"
    CHECK_FALSE(c.AtCap(ps::Kind::bombchu));  // never had bombchus: no room
    for (std::uint64_t t = 400'000; t <= 3'000'000; t += 100'000) c.Sample(t, ps::Read(f));
    CHECK(c.GainSince(ps::Kind::rupee, 150'000) == 0);  // the ring keeps 2 s: the rise is older
    c.Reset();
    CHECK_FALSE(c.GainSince(ps::Kind::rupee, 0));
}

TEST_CASE("pickup share log: one line per kind and sender at most once a second, summed") {
    ps::GivenLog log;
    ps::Given g;
    g.from = 2;
    g.kind = ps::Kind::rupee;
    g.amount = 5;
    g.given = 5;
    log.Add(g);
    auto lines = log.Due(0);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "coop: pickup share: rupee x5 from player 2: given 5, capped 0");
    log.Add(g);
    g.given = 2;
    g.capped = 3;
    log.Add(g);
    CHECK(log.Due(500'000).empty());
    lines = log.Due(1'000'000);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "coop: pickup share: rupee x10 from player 2: given 7, capped 3");
    CHECK(log.Due(5'000'000).empty());  // nothing new
}

// --- P2: the frame step (Share) ---

namespace {

struct FakeLink final : CoopCheatGive::LinkLife {
    bool here = true;
    std::int32_t life = -1, mp = -1;
    bool set_life(std::int32_t q) override {
        if (!here) return false;
        life = q;
        return true;
    }
    bool set_max(std::int32_t) override { return here; }
    bool set_mp(std::int32_t v) override {
        if (!here) return false;
        mp = v;
        return true;
    }
};

// Two games, each a Share over its own fake store; a frame of 16 ms.
struct ShareGame {
    ps::Share share;
    PickupFlags flags = Player();
    FakeLink link;
    std::uint8_t number;
    std::uint64_t now = 10'000'000;
    ps::Own own;
    std::vector<std::string> log;
    explicit ShareGame(std::uint8_t n) : number(n) {}
    std::vector<proto::PickupShare> Frame(std::vector<ps::Taken> taken = {}, std::uint64_t ms = 16) {
        now += ms * 1000;
        CoopCheatGive::LinkBackedFlags give(flags, &link);
        auto out = share.Frame(flags, give, taken, own, now, [&] {
            return std::optional<std::int32_t>(flags.at("PlayerStatus.CurrentRupee"));
        });
        log.insert(log.end(), out.log.begin(), out.log.end());
        for (auto& m : out.send) m.player_number = number;  // (the server sets the sender)
        return out.send;
    }
    void Deliver(const std::vector<proto::PickupShare>& sent) {
        for (const auto& m : sent) share.Receive(m, number, true, now);
    }
    bool Logged(std::string_view part) const {
        for (const auto& l : log)
            if (l.find(part) != std::string::npos) return true;
        return false;
    }
};

}  // namespace

TEST_CASE("pickup share frame: our pickup, confirmed by our own count, reaches the other game") {
    ShareGame a(1), b(2);
    a.Frame();
    const std::uint64_t seen = a.now;
    a.flags.put("PlayerStatus.CurrentRupee", 195);  // the game gave us the blue rupee
    a.Frame();
    auto sent = a.Frame({{"Obj_Rupee_Blue", seen}});
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].kind == static_cast<std::uint8_t>(ps::Kind::rupee));
    CHECK(sent[0].amount == 5);
    CHECK(sent[0].epoch != 0);
    CHECK(a.Logged("sent rupee x5 seq 0 (table 5, game gave 5)"));
    b.Frame();
    b.Deliver(sent);
    b.Deliver(sent);  // a resend: one pickup, one gain
    b.Frame();
    CHECK(b.flags.at("PlayerStatus.CurrentRupee") == 195);
    CHECK(b.Logged("rupee x5 from player 1: given 5, capped 0"));
    // N2: the wallet's live value read back a few frames later.
    for (int i = 0; i < ps::Share::kRupeeCheckFrames; ++i) b.Frame();
    CHECK(b.Logged("rupees held (195)"));
}

TEST_CASE("pickup share frame: a shop buy or payout with no pickup sends nothing, a blink-out is not confirmed") {
    ShareGame a(1);
    a.Frame();
    a.flags.put("PlayerStatus.CurrentRupee", 140);  // a buy
    a.Frame();
    a.flags.put("PlayerStatus.CurrentRupee", 190);  // +50: a payout, no picked drop
    for (int i = 0; i < 30; ++i) CHECK(a.Frame().empty());
    // A drop the drop sync calls picked up while our count did not rise (and is not at its cap): not shared.
    const std::uint64_t seen = a.now;
    a.Frame();
    CHECK(a.Frame({{"Obj_Rupee_Red", seen}}).empty());
    CHECK(a.Logged("Obj_Rupee_Red picked up here not confirmed"));
    // A drop that is not a shared kind: nothing, not even a line.
    a.log.clear();
    CHECK(a.Frame({{"Obj_Fairy", seen}}).empty());
    CHECK(a.log.empty());
}

TEST_CASE("pickup share frame: at our cap the pickup still shares its full amount") {
    ShareGame a(1), b(2);
    a.flags.put("PlayerStatus.CurrentRupee", 200);  // full wallet: the game took it for nothing
    a.Frame();
    const std::uint64_t seen = a.now;
    auto sent = a.Frame({{"Obj_Rupee_Red", seen}});
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].amount == 20);
    b.Deliver(sent);
    b.Frame();
    CHECK(b.flags.at("PlayerStatus.CurrentRupee") == 200);  // 190 + 10, the rest capped
    CHECK(b.Logged("rupee x20 from player 1: given 10, capped 10"));
}

TEST_CASE("pickup share frame: hearts and magic go through our Link, never to a downed player") {
    ShareGame a(1), b(2);
    a.Frame();
    const std::uint64_t seen = a.now;
    a.flags.put("PlayerStatus.Life", 44);
    a.flags.put("PlayerStatus.MP", 60);
    auto sent = a.Frame({{"Obj_Heart", seen}, {"Obj_MagicJar_Small", seen}});
    REQUIRE(sent.size() == 2);
    b.Deliver(sent);
    b.Frame();
    CHECK(b.link.life == 44);
    CHECK(b.flags.at("PlayerStatus.Life") == 44);
    CHECK(b.link.mp == 60);
    // Downed: life and magic dropped at once, rupees still given.
    a.flags.put("PlayerStatus.Life", 48);
    a.flags.put("PlayerStatus.CurrentRupee", 191);
    a.Frame();
    sent = a.Frame({{"Obj_Heart", a.now - 32'000}, {"Obj_Rupee_Green", a.now - 32'000}}, 300);
    REQUIRE(sent.size() == 2);
    b.own.up = false;
    b.Deliver(sent);
    b.Frame();
    CHECK(b.flags.at("PlayerStatus.Life") == 44);
    CHECK(b.flags.at("PlayerStatus.CurrentRupee") == 191);
    CHECK(b.Logged("life x4 from player 1 dropped (we are down)"));
}

TEST_CASE("pickup share frame: a new connection takes a new epoch, Off drops what is held") {
    ShareGame a(1), b(2);
    a.Frame();
    std::uint64_t seen = a.now;
    a.flags.put("PlayerStatus.CurrentRupee", 191);
    auto first = a.Frame({{"Obj_Rupee_Green", seen}});
    REQUIRE(first.size() == 1);
    a.share.Reset();  // a rejoin
    a.Frame();
    seen = a.now;
    a.flags.put("PlayerStatus.CurrentRupee", 192);
    auto second = a.Frame({{"Obj_Rupee_Green", seen}}, 300);
    REQUIRE(second.size() == 1);
    CHECK(second[0].epoch != first[0].epoch);
    CHECK(second[0].seq == 0);
    // No Link: held; the rule ends (race mode came on) before Link is back: dropped, never given.
    b.own.link = false;
    b.Deliver(second);
    b.Frame();
    b.share.Off();
    b.own.link = true;
    b.Frame();
    CHECK(b.flags.at("PlayerStatus.CurrentRupee") == 190);
}

TEST_CASE("pickup share chest: our own chest's rupees are shared once its get scene ends") {
    ShareGame a(1), b(2);
    a.Frame();
    a.share.ChestOpened(a.now);
    a.own.event = true;
    a.Frame();
    a.flags.put("PlayerStatus.CurrentRupee", 200);  // a red rupee, 10 of it room... the game gave 10
    a.flags.put(kQuiver, 30);                      // and a quiver came with it: the flag share's, not sent
    a.flags.put("PouchData.Item_Arrow_Normal.StockNum", 30);
    a.Frame();
    CHECK(a.Frame().empty());  // still in its get scene
    a.own.event = false;
    CHECK(a.Frame().empty());  // (summed, sent on the next)
    CHECK(a.Logged("our chest gave rupee x10: shared"));
    CHECK_FALSE(a.Logged("our chest gave arrow"));
    const auto sent = a.Frame();
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].kind == static_cast<std::uint8_t>(ps::Kind::rupee));
    CHECK(sent[0].amount == 10);
    b.Deliver(sent);
    b.Frame();
    CHECK(b.flags.at("PlayerStatus.CurrentRupee") == 200);
}

TEST_CASE("pickup share chest: no get scene of ours, or the others' gains, send nothing") {
    ShareGame a(1), b(2);
    a.Frame();
    a.share.ChestOpened(a.now);  // another player's opening the poll could not tell: no event of ours
    a.flags.put("PlayerStatus.CurrentRupee", 195);
    for (int i = 0; i < 80; ++i) CHECK(a.Frame().empty());
    CHECK(a.Logged("not our opening, nothing sent"));

    // Our chest, while a friend's blue rupee is given to us: only our own gain goes out.
    b.Frame();
    b.share.ChestOpened(b.now);
    b.own.event = true;
    b.Frame();
    b.Deliver({From(1, 7, 0, ps::Kind::rupee, 5)});
    b.Frame();
    CHECK(b.flags.at("PlayerStatus.CurrentRupee") == 195);
    b.own.event = false;
    b.Frame();
    CHECK_FALSE(b.Logged("our chest gave"));
    for (int i = 0; i < 30; ++i) CHECK(b.Frame().empty());
}

TEST_CASE("pickup share chest: a friend's gain given just before our chest opened is not sent back") {
    ShareGame b(2);
    b.Frame();
    b.Deliver({From(1, 7, 0, ps::Kind::rupee, 5)});
    b.Frame();  // given: 195
    CHECK(b.flags.at("PlayerStatus.CurrentRupee") == 195);
    b.Frame();
    b.share.ChestOpened(b.now);  // within kChestBeforeUs of the give
    b.own.event = true;
    b.Frame();
    b.flags.put("PlayerStatus.CurrentRupee", 200);  // our chest: 5
    b.Frame();
    b.own.event = false;
    b.Frame();
    CHECK(b.Logged("our chest gave rupee x5: shared"));
    CHECK_FALSE(b.Logged("our chest gave rupee x10"));
}
