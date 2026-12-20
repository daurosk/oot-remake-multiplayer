// design-form-grab phase 1: the pure rules (lichii/hook/coop_form_grab.h) and Copies::HoldBack (coop_form_copies.h).
#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <sstream>

#include "../coop_test_paths.hpp"

#include "../../lichii/hook/coop_form_copies.h"
#include "../../lichii/hook/coop_form_grab.h"
#include "../../lichii/hook/coop_puppet.h"
#include "../../lichii/hook/coop_ride.h"
#include "coop/protocol/codec.hpp"

using namespace CoopFormGrab;
namespace proto = coop::protocol;

TEST_CASE("form grab: Held from the Rider's words") {
    RiderRead r;
    CHECK_FALSE(Held(r));
    CHECK_FALSE(HeldRiding(r));
    r.rides_any = true;  // rides something that is no Foe copy (a real ReDead, Morpha's tentacle)
    CHECK_FALSE(Held(r));
    CHECK(HeldRiding(r));
    r.foe_player = 2;
    CHECK(Held(r) == std::optional<std::uint8_t>{2});
    CHECK(HeldRiding(r));
    r.rides_any = false;  // generation -1: rides nothing, whatever the stale record says
    CHECK_FALSE(Held(r));
    CHECK_FALSE(HeldRiding(r));
    RiderRead horse;
    horse.rides_any = true;
    horse.ridden_is_horse = true;  // Epona: no hold
    CHECK_FALSE(HeldRiding(horse));
    // F1: the form starter's read (coop_enemy_forms_game.cpp, solo too): a real ReDead / Like Like / Morpha hold (no
    // Foe copy, no session) refuses; a ridden actor whose name was not read counts as a hold (conservative)
    RiderRead real;
    real.rides_any = true;
    CHECK(HeldRiding(real));
    CHECK_FALSE(Held(real));
}

TEST_CASE("form grab: a held copy is neither placed nor asked") {
    CHECK(StepFor(true).place == false);
    CHECK(StepFor(true).ask == false);
    CHECK(StepFor(false).place);
    CHECK(StepFor(false).ask);
}

TEST_CASE("form grab: the log says each change once, with the frames held") {
    Watch w;
    CHECK_FALSE(w.Step(std::nullopt));
    const auto on = w.Step(2);
    REQUIRE(on);
    CHECK(on->find("held by P2") != std::string::npos);
    for (int i = 0; i < 359; ++i) {
        CHECK_FALSE(w.Step(2));
    }
    CHECK(w.Frames() == 360);
    const auto off = w.Step(std::nullopt);
    REQUIRE(off);
    CHECK(*off == "grab: P2's foe copy let our Link go after 360 frames");
    CHECK_FALSE(w.Step(std::nullopt));
    w.Step(3);
    const auto swap = w.Step(4);  // (one holder to another in one frame: both said)
    REQUIRE(swap);
    CHECK(swap->find("grab: P3's foe copy let our Link go after 1 frames; grab: our Link held by P4") == 0);
}

namespace {
proto::PlayerForm FormOf(std::uint8_t player, std::uint32_t epoch) {
    proto::PlayerForm f;
    f.player_number = player;
    f.on = true;
    f.epoch = epoch;
    f.kind = "Enemy_ReDead";
    f.scene = "S";
    return f;
}
proto::FormMoves MovesOf(std::uint8_t player, std::uint32_t epoch, std::uint32_t from, std::uint32_t to) {
    proto::FormMoves m;
    m.player_number = player;
    m.epoch = epoch;
    m.seq = to;
    for (std::uint32_t s = from; s <= to; ++s) {
        proto::FormMove move;
        move.seq = s;
        move.action.verb = static_cast<std::int32_t>(s);
        m.recent.push_back(move);
    }
    return m;
}
}  // namespace

TEST_CASE("form grab: HoldBack keeps the moves, asks none, then restarts from the newest") {
    CoopFormCopies::Copies c;
    c.Form(FormOf(2, 7), 0);
    c.Moves(MovesOf(2, 7, 1, 3));
    CHECK(c.After(2, 7, 2).moves.size() == 1);  // (normal: seq 3 after 2)
    c.HoldBack(2, true);
    CHECK(c.Held(2));
    CHECK_FALSE(c.Held(3));
    CHECK(c.After(2, 7, 2).moves.empty());
    c.Moves(MovesOf(2, 7, 2, 5));  // walks while holding: kept (newest only), not asked
    CHECK(c.After(2, 7, 2).moves.empty());
    c.HoldBack(2, false);
    CHECK_FALSE(c.Held(2));
    const auto next = c.After(2, 7, 2);
    CHECK(next.restart);
    REQUIRE(next.moves.size() == 1);
    CHECK(next.moves.front().seq == 5);  // nothing missed while holding is replayed
    c.Moves(MovesOf(2, 7, 4, 6));
    const auto later = c.After(2, 7, 5);
    CHECK_FALSE(later.restart);
    REQUIRE(later.moves.size() == 1);
    CHECK(later.moves.front().seq == 6);
    c.HoldBack(9, true);  // (a player never heard: nothing)
    CHECK_FALSE(c.Held(9));
}

// ---- phase 2: GRAB_STATE's sender, the pair table, the holder's lock, NG5's watch ----

TEST_CASE("form grab P2: the victim's sender: on at the change, a repeat every 500 ms, off once, seq per change") {
    Sender s;
    CHECK(s.Tick(std::nullopt, proto::GrabEnd::none, 0).empty());
    auto out = s.Tick(Sender::Hold{2, 7}, proto::GrabEnd::none, 100);
    REQUIRE(out.size() == 1);
    CHECK(out[0].On());
    CHECK(out[0].holder == 2);
    CHECK(out[0].epoch == 7);
    CHECK(out[0].seq == 1);
    CHECK(s.Tick(Sender::Hold{2, 7}, proto::GrabEnd::none, 599).empty());
    out = s.Tick(Sender::Hold{2, 7}, proto::GrabEnd::none, 600);
    REQUIRE(out.size() == 1);
    CHECK(out[0].seq == 1);  // a repeat keeps its seq
    out = s.Tick(std::nullopt, proto::GrabEnd::released, 700);
    REQUIRE(out.size() == 1);
    CHECK_FALSE(out[0].On());
    CHECK(out[0].End() == proto::GrabEnd::released);
    CHECK(out[0].seq == 2);
    CHECK(s.Tick(std::nullopt, proto::GrabEnd::none, 5000).empty());  // off is said once
    // one holder to another in one frame: the off first, then the on
    s.Tick(Sender::Hold{3, 1}, proto::GrabEnd::none, 6000);
    out = s.Tick(Sender::Hold{4, 2}, proto::GrabEnd::holder_gone, 6016);
    REQUIRE(out.size() == 2);
    CHECK_FALSE(out[0].On());
    CHECK(out[0].holder == 3);
    CHECK(out[0].End() == proto::GrabEnd::holder_gone);
    CHECK(out[1].On());
    CHECK(out[1].holder == 4);
    CHECK(out[1].seq == out[0].seq + 1);
    // every message the sender makes encodes
    for (const auto& m : out) {
        proto::GrabState relayed = m;
        relayed.player_number = 1;
        std::vector<std::uint8_t> b;
        CHECK(proto::encode(proto::Message{relayed}, b) == proto::Error::none);
    }
    // an off with no reason given says the game's own release; a Foe copy with no epoch names nothing
    Sender t;
    t.Tick(Sender::Hold{2, 1}, proto::GrabEnd::none, 0);
    out = t.Tick(std::nullopt, proto::GrabEnd::none, 10);
    REQUIRE(out.size() == 1);
    CHECK(out[0].End() == proto::GrabEnd::released);
    CHECK(t.Tick(Sender::Hold{2, 0}, proto::GrabEnd::none, 20).empty());
}

namespace {
proto::GrabState Gs(std::uint8_t holder, std::uint32_t epoch, std::uint16_t seq, bool on,
                    proto::GrabEnd why = proto::GrabEnd::none) {
    proto::GrabState m;
    m.holder = holder;
    m.epoch = epoch;
    m.seq = seq;
    m.flags = on ? proto::kGrabOn : static_cast<std::uint8_t>(static_cast<std::uint8_t>(why) << 1);
    return m;
}
}  // namespace

TEST_CASE("form grab P2: the pair table: newest seq wins, repeats refresh, off is final, 1.5 s silence ends it") {
    Pairs p;
    const auto on = p.Apply(1, Gs(2, 7, 1, true), 0);
    REQUIRE(on);
    CHECK(*on == "grab: P1 held by P2's form (their game's own hold)");
    REQUIRE(p.Of(1));
    CHECK(p.Of(1)->holder == 2);
    CHECK(p.HeldBy(2, 7) == std::vector<std::uint8_t>{1});
    CHECK(p.HeldBy(2, 8).empty());  // another epoch of theirs: not this hold
    CHECK_FALSE(p.Apply(1, Gs(2, 7, 1, true), 1000));  // a repeat
    CHECK(p.Expire(2400).empty());                      // heard at 1000
    const auto off = p.Apply(1, Gs(2, 7, 2, false, proto::GrabEnd::released), 2450);
    REQUIRE(off);
    CHECK(*off == "grab: P1 free (the game's own release)");
    CHECK_FALSE(p.Apply(1, Gs(2, 7, 1, true), 2500));  // the older on, late: never brings it back
    CHECK_FALSE(p.Of(1));
    CHECK_FALSE(p.Apply(1, Gs(2, 7, 2, true), 2600));  // (same seq as the off: a repeat of nothing)
    CHECK_FALSE(p.Of(1));
    p.Apply(1, Gs(3, 1, 3, true), 3000);
    const auto lost = p.Expire(4500);
    REQUIRE(lost.size() == 1);
    CHECK(lost[0] == "grab: P1 free (no word for 1500 ms)");
    // seq wraps
    CHECK(SeqAfter(1, 0xFFFF));
    CHECK_FALSE(SeqAfter(0xFFFF, 1));
    // a player leaving ends their holds and the holds on them
    p.Apply(4, Gs(2, 7, 1, true), 5000);
    p.Apply(5, Gs(6, 1, 1, true), 5000);
    p.Forget(2);
    CHECK_FALSE(p.Of(4));
    p.Forget(5);
    CHECK_FALSE(p.Of(5));
    CHECK(p.Apply(5, Gs(6, 1, 1, true), 5100));  // (their seq starts again after a rejoin)
}

TEST_CASE("form grab P2: the holder locks its driver and sends no strike only while a pair names its live form") {
    Pairs p;
    p.Apply(1, Gs(2, 7, 1, true), 0);
    p.Apply(3, Gs(2, 7, 1, true), 0);  // two victims? one seat each enemy: the table still says both
    auto h = HolderFor(p, 2, true, 7);
    CHECK(h.lock);
    CHECK(h.victims == std::vector<std::uint8_t>{1, 3});
    CHECK_FALSE(HolderFor(p, 2, true, 8).lock);   // a newer form of ours: not held by it
    CHECK_FALSE(HolderFor(p, 2, false, 7).lock);  // our form is off
    CHECK_FALSE(HolderFor(p, 0, true, 7).lock);   // no session number yet
    CHECK_FALSE(HolderFor(p, 4, true, 7).lock);   // someone else's hold
    p.Apply(1, Gs(2, 7, 2, false, proto::GrabEnd::released), 10);
    p.Apply(3, Gs(2, 7, 2, false, proto::GrabEnd::holder_gone), 10);
    CHECK_FALSE(HolderFor(p, 2, true, 7).lock);
}

TEST_CASE("form grab P2: NG5's watch: one refusal line per hold, the record and life lines at its end") {
    OwnBiteWatch w;
    CHECK_FALSE(w.Bite());  // no hold: nothing said
    CHECK_FALSE(w.End(10));
    w.Begin(12);
    REQUIRE(w.Bite());
    CHECK_FALSE(w.Bite());
    auto end = w.End(12);
    REQUIRE(end);
    CHECK(*end == "grab: bite on our Link: record seen yes (2 refused); life unchanged over the hold (12)");
    w.Begin(12);
    end = w.End(8);
    REQUIRE(end);
    CHECK(end->find("record seen no (0 refused); life CHANGED over the hold (12 -> 8") != std::string::npos);
    w.Begin(std::nullopt);
    CHECK(w.End(5)->find("life not read") != std::string::npos);
}

TEST_CASE("form grab P2: a sender reset mid-session keeps its seq, so the others take its next hold") {
    Sender s;
    Pairs p;
    for (const auto& m : s.Tick(Sender::Hold{2, 7}, proto::GrabEnd::none, 0)) {
        p.Apply(1, m, 0);
    }
    REQUIRE(p.Of(1));
    s.Reset();  // (forms switched off here: no off said)
    CHECK_FALSE(s.Current());
    p.Expire(2000);
    CHECK_FALSE(p.Of(1));
    const auto out = s.Tick(Sender::Hold{3, 9}, proto::GrabEnd::none, 3000);
    REQUIRE(out.size() == 1);
    CHECK(out[0].seq == 2);
    p.Apply(1, out[0], 3000);
    REQUIRE(p.Of(1));
    CHECK(p.Of(1)->holder == 3);
}

// ---- step 2b: the copy ride (off by default: LICHII_COOP_GRAB_COPY_RIDE=1) ----
namespace {
std::string GrabSourceOf(const char* file) {
    std::ifstream f(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "lichii" / "hook" / file, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
}  // namespace

TEST_CASE("form grab 2b: the copy ride's switch is off unless LICHII_COOP_GRAB_COPY_RIDE is exactly 1") {
    CHECK_FALSE(CopyRideOfEnv(nullptr));
    CHECK_FALSE(CopyRideOfEnv(""));
    CHECK_FALSE(CopyRideOfEnv("0"));
    CHECK_FALSE(CopyRideOfEnv("on"));
    CHECK_FALSE(CopyRideOfEnv("11"));
    CHECK(CopyRideOfEnv("1"));
    CHECK(std::string(kCopyRideSwitch) == "LICHII_COOP_GRAB_COPY_RIDE");
}

TEST_CASE("form grab 2b: whose seat a held player's copy rides: switch off = none") {
    const std::optional<Pairs::Pair> by2 = Pairs::Pair{2, 7, 0};
    // switch off: never a host, whoever holds whom
    CHECK(CopyRideHost(false, by2, 1, 2, true, 7) == RideHost::none);
    CHECK(CopyRideHost(false, by2, 1, 3, false, 0) == RideHost::none);
    // on: we (2) hold P1 with our live form of that epoch -> our form; another epoch or no form -> none
    CHECK(CopyRideHost(true, by2, 1, 2, true, 7) == RideHost::our_form);
    CHECK(CopyRideHost(true, by2, 1, 2, true, 8) == RideHost::none);
    CHECK(CopyRideHost(true, by2, 1, 2, false, 7) == RideHost::none);
    // a third game (3) -> the holder's foe copy
    CHECK(CopyRideHost(true, by2, 1, 3, false, 0) == RideHost::holder_copy);
    // our own Link held (we are the victim): the game's own hold, never a copy ride; no pair: none
    CHECK(CopyRideHost(true, by2, 1, 1, false, 0) == RideHost::none);
    CHECK(CopyRideHost(true, std::nullopt, 1, 3, false, 0) == RideHost::none);
    CHECK(CopyRideHost(true, by2, 1, 0, false, 0) == RideHost::none);  // (self not known yet)
}

TEST_CASE("form grab 2b: ONE ride call a hold: a refused call or the game's own let-go is not asked again") {
    const std::uint64_t host = 0x1000;
    {  // refused: the one call stays idle for kRefusedFrames
        CopyRideGate g;
        CHECK(g.Want(host, false, 0, true, false));  // bind
        CHECK(g.Want(host, true, 1, true, false));   // called, idle 1
        CHECK(g.Want(host, true, 1, true, false));   // idle 2
        CHECK_FALSE(g.Want(host, true, 1, true, false));  // idle 3: spent
        CHECK(g.TakeRefused());
        CHECK_FALSE(g.TakeRefused());
        CHECK_FALSE(g.Want(host, false, 0, true, false));  // unbound, same hold: no new call
    }
    {  // pending, mounted, the game lets go: spent, not refused
        CopyRideGate g;
        CHECK(g.Want(host, false, 0, true, false));  // bind
        CHECK(g.Want(host, true, 1, false, false));  // pending (state 1)
        CHECK(g.Want(host, true, 1, false, true));   // on the seat
        CHECK_FALSE(g.Want(host, true, 1, true, false));  // let go by the game
        CHECK_FALSE(g.TakeRefused());
        CHECK_FALSE(g.Want(host, false, 0, true, false));
        // the pair ends (host 0), a new hold of the same form: a new call
        CHECK_FALSE(g.Want(0, false, 0, true, false));
        CHECK(g.Want(host, false, 0, true, false));
    }
    {  // another host while bound: off first, then the new one
        CopyRideGate g;
        CHECK(g.Want(host, false, 0, true, false));  // bind
        CHECK(g.Want(host, true, 1, false, true));   // on the seat
        CHECK_FALSE(g.Want(0x2000, true, 1, false, true));
        CHECK(g.Want(0x2000, false, 0, true, false));
    }
}

TEST_CASE("form grab 2b: switch off = no ride call (the puppet director returns before any read, bind or call)") {
    CoopPuppet::SetGrabCopyRide(false);
    CHECK_FALSE(CoopPuppet::GrabCopyRide());
    const std::string src = GrabSourceOf("coop_puppet.cpp");
    const auto a = src.find("std::optional<Call> Director::GrabRideCall(Slot& slot, Guest& guest, bool ending) {");
    REQUIRE(a != std::string::npos);
    const auto b = src.find("\n}\n", a);
    REQUIRE(b != std::string::npos);
    const std::string fn = src.substr(a, b - a);
    const auto off = fn.find("if (!GrabCopyRide() && !slot.grab_ride.Bound()) return std::nullopt;");
    REQUIRE(off != std::string::npos);
    CHECK(off < fn.find("ReadValue("));
    CHECK(off < fn.find("th::kBind"));
    CHECK(off < fn.find("st::kRide;"));
    // the host is never asked with the switch off, and a copy only (never our real Link, never a real Player)
    CHECK(fn.find("ending || !GrabCopyRide() ? 0 : GrabRideHost(victim)") != std::string::npos);
    CHECK(fn.find("if (slot.native ||") != std::string::npos);
    CHECK(fn.find("CoopPose::FindPlayer") == std::string::npos);
    CHECK(fn.find("slot.grab_ride.Frame(want, riding_host, riding_any, rider_state == 0)") != std::string::npos);
    CHECK(src.find("if (going && slot.grab_ride.HoldsDelete()) return std::nullopt;") != std::string::npos);
    // the form copies side publishes no host with the switch off (CopyRideHost(false, ...) is none, tested above)
    const std::string game = GrabSourceOf("coop_form_copies_game.cpp");
    CHECK(game.find("cg::CopyRideHost(ride_on, pair, v, s.self, s.ours_on, s.ours_epoch)") != std::string::npos);
    CHECK(game.find("const bool ride_on = CoopPuppet::GrabCopyRide();") != std::string::npos);
}

// fix-epona-seat-p3-drop-0144: the two forms readers read the Rider by the game's own "is riding" (main+0x11dc770:
// state [rider+0x38] == 1 AND the link at rider+0x20 valid, generation +0x30), one reader for all (CoopPuppet::ReadRider).
// Before, they read +0x190 (never written by a ride): a Link who really rides read as riding nothing.
TEST_CASE("epona-seat-p3-drop: the forms readers use the game's riding rule (ReadRider)") {
    const std::string forms = GrabSourceOf("coop_enemy_forms_game.cpp");
    const std::string copies = GrabSourceOf("coop_form_copies_game.cpp");
    CHECK(forms.find("CoopPuppet::ReadRider(guest, link_, 0)") != std::string::npos);
    CHECK(copies.find("CoopPuppet::ReadRider(guest, *link, 0)") != std::string::npos);
    CHECK(forms.find("seat::kRiderGeneration") == std::string::npos);
    CHECK(copies.find("seat::kRiderGeneration") == std::string::npos);
}

TEST_CASE("epona-seat-p3-drop: a Link on a horse reads as riding a horse, which is no hold") {
    namespace seat = CoopLiftPlayer::seat;
    CHECK(seat::RidesAny(1, 7));
    CHECK_FALSE(seat::RidesAny(0, 7));                     // got off (state 0)
    CHECK_FALSE(seat::RidesAny(1, seat::kNoGeneration));   // no valid link
    RiderRead horse;
    horse.rides_any = seat::RidesAny(1, 7);
    horse.ridden_is_horse = CoopRide::IsHorse("Animal_Epona_Adult");
    CHECK(horse.rides_any);
    CHECK(horse.ridden_is_horse);
    CHECK_FALSE(HeldRiding(horse));
    CHECK_FALSE(Held(horse));
}
