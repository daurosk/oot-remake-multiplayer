// Tests for the shared enemies' sounds (lichii/hook/coop_enemy_sound.cpp, build-sync-net-lanes-0144 P3): what the
// emit wrap keeps on the owner, the one-sound rule on a copy, and the game calls that start the owner's sound on the
// copy. Guest memory is fake pages.
#include <doctest/doctest.h>

#include <array>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop/protocol/messages.hpp"
#include "coop_enemy_sound.h"
#include "coop_link_sound.h"
#include "coop_puppet.h"
#include "coop_puppet_sound.h"

namespace {

using namespace CoopEnemySound;
namespace proto = coop::protocol;

class FakeGuest : public CoopPuppet::Guest {
public:
    void Map(std::uint64_t address, std::size_t size) {
        for (std::uint64_t p = address & ~0xfffULL; p < address + size; p += 0x1000) pages_[p];
    }
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = pages_.find((address + i) & ~0xfffULL);
            if (it == pages_.end()) return false;
            o[i] = it->second[(address + i) & 0xfff];
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = pages_.find((address + i) & ~0xfffULL);
            if (it == pages_.end()) return false;
            it->second[(address + i) & 0xfff] = p[i];
        }
        return true;
    }
    template <typename T>
    void Put(std::uint64_t address, T value) {
        Map(address, sizeof(T));
        Write(address, &value, sizeof(T));
    }
    void PutText(std::uint64_t address, const std::string& text) {
        Map(address, text.size() + 1);
        Write(address, text.c_str(), text.size() + 1);
    }
    std::string TextAt(std::uint64_t address) {
        std::string out;
        char c = 0;
        while (Read(address + out.size(), &c, 1) && c != '\0') out += c;
        return out;
    }
    CoopEnemySound::Read AsRead() {
        return [this](std::uint64_t a, void* out, std::size_t n) { return this->Read(a, out, n); };
    }

private:
    std::map<std::uint64_t, std::array<std::uint8_t, 0x1000>> pages_;
};

constexpr std::uint64_t kMain = 0x8000000;
constexpr std::uint64_t kCell = 0x20000;   // the game's emit's asset cell
constexpr std::uint64_t kAsset = 0x21000;
constexpr std::uint64_t kName = 0x22000;
constexpr std::uint64_t kOurEnemyUser = 0x30000;
constexpr std::uint64_t kCopyActor = 0x40000, kCopyParts = 0x41000, kCopyXLink = 0x42000;
constexpr std::uint64_t kCopyUser = 0x43000, kResource = 0x44000, kAccessor = 0x45000;
constexpr std::uint64_t kBlock = 0x60000;
const proto::ObjectId kOurs{proto::ObjectKind::placed, 0, 0x1234};
const proto::ObjectId kTheirs{proto::ObjectKind::made, 2, 7};

void PutAsset(FakeGuest& g, const std::string& name) {
    g.Put<std::uint64_t>(kCell, kAsset);
    g.Put<std::uint64_t>(kAsset, kName);
    g.PutText(kName, name);
}

// A copy whose sound user the game's walk would take (CoopPuppetSound::LooksLikeUser: an empty running list).
FakeGuest CopyHere() {
    namespace sa = CoopPuppetSound::addr;
    FakeGuest g;
    g.Put<std::uint64_t>(kCopyActor + sa::kActorParts, kCopyParts);
    g.Put<std::uint64_t>(kCopyParts + sa::kPartsXLink, kCopyXLink);
    g.Put<std::uint64_t>(kCopyXLink + sa::kXLinkSoundUser, kCopyUser);
    g.Put<std::uint32_t>(kCopyUser + sa::kUserFlags, 0);
    g.Put<std::int32_t>(kCopyUser + sa::kUserLinkOffset, 0x10);
    g.Put<std::uint64_t>(kCopyUser + sa::kUserFirstLink, kCopyUser + sa::kUserEvents);
    g.Put<std::uint64_t>(kCopyUser + CoopLinkSound::addr::kUserResource, kResource);
    g.Put<std::uint64_t>(kResource + CoopLinkSound::addr::kResourceAccessor, kAccessor);
    g.Map(kBlock, kBlockSize);
    return g;
}

struct Clean {
    Clean() { Reset(); }
    ~Clean() { Reset(); }
};

// Runs the director to its search call (a malloc first, when it has no block).
std::optional<CoopPuppet::Call> ToSearch(FakeGuest& g, std::uint64_t now_ms) {
    auto c = Next(g, false, 0, now_ms, kMain);
    if (c && c->function == kMain + CoopPuppet::addr::kMalloc) {
        c = Next(g, true, kBlock, now_ms, kMain);
    }
    return c;
}

}  // namespace

TEST_CASE("enemy sound: the owner keeps its shared enemies' starts by id, nothing else (build-sync-net-lanes-0144 P3)") {
    Clean clean;
    FakeGuest g;
    PutAsset(g, "Enemy_Octarock_Spit");
    CHECK_FALSE(OnEmit(kOurEnemyUser, kCell, g.AsRead(), 1000));  // nothing listed: not looked at
    CHECK(TakeCaught().empty());
    SetOurs({{kOurEnemyUser, kOurs}});
    CHECK_FALSE(OnEmit(kOurEnemyUser, kCell, g.AsRead(), 1000));  // kept, the game's own emit runs
    CHECK(TakeCaught() == std::vector<Out>{{kOurs, "Enemy_Octarock_Spit"}});
    CHECK_FALSE(OnEmit(0x99000, kCell, g.AsRead(), 1000));  // another user (not a shared enemy of ours)
    CHECK(TakeCaught().empty());
    SetOurs({});  // handed over: no longer ours
    CHECK_FALSE(OnEmit(kOurEnemyUser, kCell, g.AsRead(), 1000));
    CHECK(TakeCaught().empty());
    CHECK(CountsNow().caught == 1);
}

TEST_CASE("enemy sound: the sender's limit (one enemy's same name, and a second's worth)") {
    Limiter l;
    CHECK(l.Allow({kOurs, "Bite"}, 1000));
    CHECK_FALSE(l.Allow({kOurs, "Bite"}, 1000 + kRepeatMs - 1));
    CHECK(l.Allow({kTheirs, "Bite"}, 1001));  // another enemy's
    CHECK(l.Allow({kOurs, "Bite"}, 1000 + kRepeatMs));
    std::uint32_t allowed = 0;
    for (std::uint32_t i = 0; i < 2 * kSendPerSecond; ++i) {
        allowed += l.Allow({kOurs, "N" + std::to_string(i)}, 5000) ? 1 : 0;
    }
    CHECK(allowed == kSendPerSecond);
}

TEST_CASE("enemy sound: an owner's start is replayed on our copy with the game's search and emit") {
    Clean clean;
    FakeGuest g = CopyHere();
    SetCopies({{kTheirs, kCopyActor, kCopyUser}});
    CHECK_FALSE(Next(g, false, 0, 1000, kMain));  // nothing heard: no call, no memory
    Heard(proto::EnemySound{2, kTheirs, "Enemy_Keese_Fly"}, 1000);
    auto c = ToSearch(g, 1000);
    REQUIRE(c);
    CHECK(c->function == kMain + CoopLinkSound::addr::kSearchAsset);
    CHECK(c->x[0] == kAccessor);
    CHECK(c->x[1] == kBlock + kAssetAt);
    CHECK(g.TextAt(kBlock + kTextAt) == "Enemy_Keese_Fly");
    g.Put<std::uint64_t>(kBlock + kAssetAt, 0xa55e7);  // the search found it
    c = Next(g, true, 1, 1000, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + CoopLinkSound::addr::kEmit);
    CHECK(c->x[0] == kCopyUser);
    CHECK(c->x[1] == kBlock + kAssetAt);
    CHECK(CountsNow().played == 1);
    CHECK_FALSE(Next(g, true, 0, 1000, kMain));  // the emit ran: nothing waits
    // The replay's own emit passes the wrap (its asset cell is in our block) ...
    CHECK_FALSE(OnEmit(kCopyUser, kBlock + kAssetAt, g.AsRead(), 1010));
    // ... and the copy's own game starting the same name right after is answered: one sound, not two.
    PutAsset(g, "Enemy_Keese_Fly");
    CHECK(OnEmit(kCopyUser, kCell, g.AsRead(), 1100));
    CHECK(CountsNow().answered == 1);
    CHECK_FALSE(OnEmit(kCopyUser, kCell, g.AsRead(), 1000 + kSameMs + 1));  // later: its own, it plays
    CHECK(TakeCaught().empty());  // a copy's own start is never sent
}

TEST_CASE("enemy sound: not replayed over the copy's own start, nor when stale, nor without the copy") {
    Clean clean;
    FakeGuest g = CopyHere();
    SetCopies({{kTheirs, kCopyActor, kCopyUser}});
    PutAsset(g, "Enemy_Keese_Fly");
    CHECK_FALSE(OnEmit(kCopyUser, kCell, g.AsRead(), 1000));  // the copy's own game started it (its animation)
    Heard(proto::EnemySound{2, kTheirs, "Enemy_Keese_Fly"}, 1100);
    CHECK_FALSE(ToSearch(g, 1100));
    CHECK(CountsNow().same == 1);
    Heard(proto::EnemySound{2, kTheirs, "Enemy_Keese_Attack"}, 2000);
    CHECK_FALSE(ToSearch(g, 2000 + kStaleMs + 1));
    CHECK(CountsNow().stale == 1);
    Heard(proto::EnemySound{2, kOurs, "Enemy_Keese_Attack"}, 3000);  // no copy of that one here
    CHECK_FALSE(ToSearch(g, 3000));
    CHECK(CountsNow().no_copy == 1);
    // A copy whose actor no longer has that user (gone, the slot reused): not played on.
    SetCopies({{kTheirs, kCopyActor, kCopyUser + 0x1000}});
    Heard(proto::EnemySound{2, kTheirs, "Enemy_Keese_Attack"}, 4000);
    CHECK_FALSE(ToSearch(g, 4000));
    CHECK(CountsNow().no_copy == 2);
}

// review-0144-af: the owner's stop of a looped asset is not sent; without a kill a looped replay played on forever and
// its handle was reused for a newer one (no way left to stop it).
namespace {
// Runs one heard name to its emit on our copy; returns the emit call.
CoopPuppet::Call Replay(FakeGuest& g, const std::string& name, std::uint64_t now_ms) {
    Heard(proto::EnemySound{2, kTheirs, name}, now_ms);
    auto c = ToSearch(g, now_ms);
    REQUIRE(c);
    REQUIRE(c->function == kMain + CoopLinkSound::addr::kSearchAsset);
    g.Put<std::uint64_t>(kBlock + kAssetAt, 0xa55e7);
    c = Next(g, true, 1, now_ms, kMain);
    REQUIRE(c);
    return *c;
}
}  // namespace

TEST_CASE("enemy sound: a replay is stopped after kLongestMs, on a restart of its name, and before its handle is reused") {
    Clean clean;
    FakeGuest g = CopyHere();
    SetCopies({{kTheirs, kCopyActor, kCopyUser}});
    auto c = Replay(g, "Enemy_Keese_FlyLoop", 1000);
    CHECK(c.function == kMain + CoopLinkSound::addr::kEmit);
    CHECK(c.x[2] == kBlock + kHandlesAt);
    CHECK_FALSE(Next(g, true, 0, 1000, kMain));
    CHECK_FALSE(Next(g, false, 0, 1000 + kLongestMs - 1, kMain));  // still young: nothing heard, no call
    auto k = Next(g, false, 0, 1000 + kLongestMs, kMain);           // the game's handle kill on it
    REQUIRE(k);
    CHECK(k->function == kMain + CoopPuppetSound::addr::kKill);
    CHECK(k->x[0] == kBlock + kHandlesAt);
    CHECK_FALSE(Next(g, true, 0, 1000 + kLongestMs, kMain));  // stopped once, then nothing
    CHECK(CountsNow().stopped == 1);
    CHECK_FALSE(Next(g, false, 0, 1000 + 3 * kLongestMs, kMain));

    // The same name again on that copy (past kSameMs): the old one is stopped first, then it starts on that handle.
    c = Replay(g, "Enemy_Keese_FlyLoop", 10000);
    CHECK(c.x[2] == kBlock + kHandlesAt);
    CHECK_FALSE(Next(g, true, 0, 10000, kMain));
    const auto restart = Replay(g, "Enemy_Keese_FlyLoop", 10000 + kSameMs + 1);
    CHECK(restart.function == kMain + CoopPuppetSound::addr::kKill);
    CHECK(restart.x[0] == kBlock + kHandlesAt);
    c = *Next(g, true, 0, 10000 + kSameMs + 1, kMain);
    CHECK(c.function == kMain + CoopLinkSound::addr::kEmit);
    CHECK(c.x[2] == kBlock + kHandlesAt);
    CHECK_FALSE(Next(g, true, 0, 10000 + kSameMs + 1, kMain));

    // Every handle taken: the oldest is stopped before a newer name takes it.
    std::uint64_t t = 20000;
    Reset();
    SetCopies({{kTheirs, kCopyActor, kCopyUser}});
    for (std::size_t i = 0; i < kHandles; ++i, t += 10) {
        c = Replay(g, "N" + std::to_string(i), t);
        CHECK(c.x[2] == kBlock + kHandlesAt + 8 * i);
        CHECK_FALSE(Next(g, true, 0, t, kMain));
    }
    const auto reuse = Replay(g, "Newer", t);
    CHECK(reuse.function == kMain + CoopPuppetSound::addr::kKill);
    CHECK(reuse.x[0] == kBlock + kHandlesAt);  // N0, the oldest
    c = *Next(g, true, 0, t, kMain);
    CHECK(c.function == kMain + CoopLinkSound::addr::kEmit);
    CHECK(c.x[2] == kBlock + kHandlesAt);
}

TEST_CASE("enemy sound: a name not in the copy's user is said once") {
    Clean clean;
    FakeGuest g = CopyHere();
    SetCopies({{kTheirs, kCopyActor, kCopyUser}});
    for (int i = 0; i < 2; ++i) {
        Heard(proto::EnemySound{2, kTheirs, "Odd"}, 1000);
        REQUIRE(ToSearch(g, 1000));
        CHECK_FALSE(Next(g, true, 0, 1000, kMain));  // the search found nothing
    }
    CHECK(CountsNow().missing == 2);
    CHECK(TakeNotes().size() == 1);
}

TEST_CASE("enemy sound: ENEMY_SOUND on the wire") {
    using namespace coop::protocol;
    std::vector<std::uint8_t> b;
    REQUIRE(encode(EnemySound{0, kTheirs, "Enemy_Keese_Fly"}, b) == Error::none);
    Message back;
    REQUIRE(decode(b, back) == Error::none);
    CHECK(std::get<EnemySound>(back) == EnemySound{0, kTheirs, "Enemy_Keese_Fly"});
    CHECK(type_of(back) == MessageType::enemy_sound);
    CHECK(ring_lane_of(MessageType::enemy_sound) == RingLane::sounds);
    CHECK(may_send(Sender::client, MessageType::enemy_sound));
    CHECK(may_send(Sender::server, MessageType::enemy_sound));
    std::vector<std::uint8_t> bad;
    CHECK(encode(EnemySound{0, kTheirs, "a b"}, bad) == Error::bad_value);
    CHECK(encode(EnemySound{0, ObjectId{ObjectKind::made, 0, 1}, "Bite"}, bad) == Error::bad_value);  // no maker
}
