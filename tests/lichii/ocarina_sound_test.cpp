// Tests for the other players' Ocarina (issue 152): the sending side
// (lichii/hook/coop_ocarina_sound.cpp) and the calls that play a note on a
// puppet (lichii/hook/coop_puppet_sound.cpp). Guest memory is fake pages.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <span>
#include <optional>
#include <string>
#include <vector>

#include "coop/protocol/messages/player.hpp"
#include "coop_ocarina_sound.h"
#include "coop_event_owner.h"  // issue 621
#include "coop_link_sound.h"  // build-sync-net-lanes-0144: the block's end
#include "coop_puppet.h"
#include "coop_puppet_sound.h"

namespace {

using namespace CoopOcarinaSound;
namespace snd = CoopPuppetSound;

class FakeGuest : public CoopPuppet::Guest {
public:
    void Map(std::uint64_t address, std::size_t size) {
        for (std::uint64_t p = address & ~0xfffULL; p < address + size; p += 0x1000) {
            pages_[p];
        }
    }
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = pages_.find((address + i) & ~0xfffULL);
            if (it == pages_.end()) {
                return false;
            }
            o[i] = it->second[(address + i) & 0xfff];
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = pages_.find((address + i) & ~0xfffULL);
            if (it == pages_.end()) {
                return false;
            }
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
        while (Read(address + out.size(), &c, 1) && c != '\0') {
            out += c;
        }
        return out;
    }

private:
    std::map<std::uint64_t, std::array<std::uint8_t, 0x1000>> pages_;
};

constexpr std::uint64_t kBase = 0x80000000;
constexpr std::uint64_t kActor = 0x400002000;
constexpr std::uint64_t kParts = 0x400010000;
constexpr std::uint64_t kXLink = 0x400020000;
constexpr std::uint64_t kUser = 0x400030000;
constexpr std::uint64_t kResource = 0x400040000;
constexpr std::uint64_t kAccessor = 0x400050000;
constexpr std::uint64_t kBlock = 0x200000000;

// A puppet whose XLink component has a sound user named Player_Child.
FakeGuest PuppetWithSound() {
    FakeGuest g;
    g.Map(kBlock, 0x700);
    g.Put<std::uint64_t>(kActor + snd::addr::kActorParts, kParts);
    g.Put<std::uint64_t>(kParts + snd::addr::kPartsXLink, kXLink);
    g.Put<std::uint64_t>(kXLink + snd::addr::kXLinkSoundUser, kUser);
    g.Put<std::uint32_t>(kUser + snd::addr::kUserFlags, 0);
    g.Put<std::uint64_t>(kUser + snd::addr::kUserResource, kResource);
    g.Put<std::uint64_t>(kResource + snd::addr::kResourceAccessor, kAccessor);
    g.Put<std::uint64_t>(kResource + snd::addr::kResourceName, kResource + 0x100);
    g.PutText(kResource + 0x100, "Player_Child");
    // Nothing playing: the list's first link is its head.
    g.Put<std::uint64_t>(kUser + snd::addr::kUserFirstLink, kUser + snd::addr::kUserEvents);
    g.Put<std::int32_t>(kUser + snd::addr::kUserLinkOffset, 0x10);
    return g;
}

struct Run {
    std::vector<std::string> said;
    snd::Say say() {
        return [this](const std::string& s) { said.push_back(s); };
    }
};

} // namespace

TEST_CASE("the ocarina's notes are the game's table") {
    CHECK(kNoteCount == coop::protocol::kOcarinaNotes);
    CHECK(AssetName(1) == "Ocarina_LowB");
    CHECK(AssetName(4) == "Ocarina_D");
    CHECK(AssetName(16) == "Ocarina_HighD");
    CHECK(AssetName(19) == "Ocarina_HighF");
    CHECK(AssetName(0).empty());
    CHECK(AssetName(20).empty());
    // A note's id is its emit's place in the table, both ways (phase 2: the note sent is the one the game emitted).
    for (std::uint8_t id = 1; id <= kNoteCount; ++id) {
        CHECK(SoundId(AssetName(id)) == id);
    }
}

TEST_CASE("only the playing command counts as playing") {
    CHECK(Playing("DemoOcarina"));
    CHECK_FALSE(Playing("DemoOcarinaMelodyGet"));
    CHECK_FALSE(Playing("Wait"));
    CHECK_FALSE(Playing(""));
}

TEST_CASE("notes come from the caught emits: the newest wins, 0 when it left the list, nothing when not playing") {
    constexpr std::uint64_t kU = 0x6000;
    NoteSender n;
    CHECK_FALSE(n.Catch(4, kU, false, 0));  // not playing (song teaching, put away): never
    CHECK(n.sounding() == 0);
    CHECK_FALSE(n.Catch(0, kU, true, 0));
    CHECK_FALSE(n.Catch(32, kU, true, 0));  // a song is no note
    CHECK(n.Catch(4, kU, true, 100));
    CHECK(n.sounding() == 4);
    CHECK_FALSE(n.Watch(kU, Events{{0xA, "Ocarina_D"}}, 150));  // bound to 0xA
    CHECK(n.Catch(7, kU, true, 200));                            // a newer note wins
    CHECK(n.sounding() == 7);
    CHECK_FALSE(n.Watch(kU, Events{{0xA, "Ocarina_D"}, {0xB, "Ocarina_F"}}, 250));
    CHECK_FALSE(n.Watch(kU, Events{{0xB, "Ocarina_F"}}, 300));  // the old D's end is not ours any more
    CHECK_FALSE(n.Watch(kU + 8, Events{}, 350));                // another user's list: not ours
    CHECK(n.Watch(kU, Events{}, 400));                           // F left the list: 0
    CHECK(n.sounding() == 0);
    CHECK_FALSE(n.unseen());
    CHECK_FALSE(n.Watch(kU, Events{}, 500));                     // once
}

TEST_CASE("a note's end: a replay of the same note already sounding is not ours, a note never listed ends") {
    constexpr std::uint64_t kU = 0x6000;
    NoteSender n;
    CHECK_FALSE(n.Watch(kU, Events{{0xC, "Ocarina_D"}}, 500));  // another player's D replayed on the game-wide user
    CHECK(n.Catch(4, kU, true, 600));
    CHECK_FALSE(n.Watch(kU, Events{{0xC, "Ocarina_D"}}, 650));  // known before: never bound as ours
    CHECK_FALSE(n.Watch(kU, Events{{0xC, "Ocarina_D"}, {0xD, "Ocarina_D"}}, 700));
    CHECK(n.Watch(kU, Events{{0xC, "Ocarina_D"}}, 750));        // ours (0xD) gone, the replay plays on
    // Never seen in the list: ended after kNoteBindMs (the risk line's case).
    CHECK(n.Catch(11, kU, true, 2000));
    CHECK_FALSE(n.Watch(kU, Events{}, 2000 + kNoteBindMs - 1));
    CHECK(n.Watch(kU, Events{}, 2000 + kNoteBindMs));
    CHECK(n.unseen());
    // Stopped (put away, session closed): 0 once.
    CHECK(n.Catch(13, kU, true, 5000));
    CHECK(n.Stop());
    CHECK_FALSE(n.Stop());
}

TEST_CASE("the note sent is the game's emit, whatever key played it, and no puppet-block cell is ever sent") {
    // Phase 2 (OcarinaKeyAssign): no pad bit is read. A layout that plays F on any key sends F because the game
    // emitted Ocarina_F; the sender has no button input at all.
    ResetSender();
    constexpr std::uint64_t kU = 0x6000;
    Caught("Ocarina_F", kU, false, 50);  // closed session (co-op idle): nothing
    CHECK(Step(std::string("Wait"), "s", false, 50).notes.empty());
    Step(std::string("DemoOcarina"), "s", false, 100);
    Caught("Ocarina_F", kU, false, 110);
    Caught("Ocarina_HighF", kU, true, 111);  // a replay (puppet block): never
    auto out = Step(std::string("DemoOcarina"), "s", false, 120);
    CHECK(out.notes == std::vector<std::uint8_t>{7});
    CHECK(out.sends.empty());
    Caught("Ocarina_B", kU, false, 130);
    Caught("Ocarina_HighD", kU, false, 131);  // two in one frame: both, in order (the newest last)
    CHECK(Step(std::string("DemoOcarina"), "s", false, 140).notes == std::vector<std::uint8_t>{13, 16});
    // Put away (the 12 s tail still open): 0, and a note emitted now is not ours to send.
    CHECK(Step(std::string("Wait"), "s", false, 150).notes == std::vector<std::uint8_t>{0});
    Caught("Ocarina_D", kU, false, 160);
    out = Step(std::string("Wait"), "s", false, 170);
    CHECK(out.notes.empty());
    REQUIRE(out.lines.size() == 1);
    CHECK(out.lines[0].ends_with("'Ocarina_D' on user 0x6000 (cmd 'Wait'): note, not sent (our command is not playing "
                                 "the Ocarina)"));
    // A scene change mid-note (area change, reload, a late joiner never gets a stuck note): 0 and stop all.
    Step(std::string("DemoOcarina"), "s", false, 200);
    Caught("Ocarina_A", kU, false, 210);
    CHECK(Step(std::string("DemoOcarina"), "s", false, 220).notes == std::vector<std::uint8_t>{11});
    out = Step(std::string("DemoOcarina"), "t", false, 230);
    CHECK(out.notes == std::vector<std::uint8_t>{0});
    REQUIRE(out.sends.size() == 1);
    CHECK(out.sends[0].what == coop::protocol::ocarina_sound::stop_all);
    // Never listed: 0 after kNoteBindMs, and the risk line once a session.
    Caught("Ocarina_E", kU, false, 300);
    CHECK(Step(std::string("DemoOcarina"), "t", false, 310).notes == std::vector<std::uint8_t>{6});
    Watch(kU, Events{}, 300 + kNoteBindMs);
    out = Step(std::string("DemoOcarina"), "t", false, 320 + kNoteBindMs);
    CHECK(out.notes == std::vector<std::uint8_t>{0});
    REQUIRE(out.lines.size() == 1);
    CHECK(out.lines[0] == "ocarina heard: note 'Ocarina_E' never seen in user 0x6000's running list: note 0 sent after "
                          "1000 ms (said once a session)");
    // Down or a form closes it: 0 with the stop all.
    Caught("Ocarina_G", kU, false, 2000);
    Step(std::string("DemoOcarina"), "t", false, 2010);
    out = Step(std::string("DemoOcarina"), "t", true, 2020);
    CHECK(out.notes == std::vector<std::uint8_t>{0});
    ResetSender();
}

TEST_CASE("a note on a puppet: search the asset, then emit it on the sound user") {
    FakeGuest g = PuppetWithSound();
    Run run;
    snd::State st;
    snd::Wanted w{4, 1, 1000};
    auto c = snd::Next(st, w, g, kBase, kActor, kBlock, 1100, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kSearchAsset);
    CHECK(c->x[0] == kAccessor);
    CHECK(c->x[1] == kBlock + snd::block::kAsset);
    CHECK(c->x[2] == kBlock + snd::block::kText);
    CHECK(g.TextAt(kBlock + snd::block::kText) == "Ocarina_D");
    std::array<std::uint8_t, 8> handle{};
    g.Read(kBlock + snd::block::kHandle, handle.data(), handle.size());
    CHECK(handle == std::array<std::uint8_t, 8>{0xff, 0, 0xff, 0xff, 0, 0, 0, 0});
    REQUIRE(run.said.size() == 2);
    CHECK(run.said[0].find("'Player_Child' (SLink") != std::string::npos);
    CHECK(run.said[1].find("no 'Ocarina' sound user found") != std::string::npos);
    snd::Finish(st, 1, "P1", run.say());
    c = snd::Next(st, w, g, kBase, kActor, kBlock, 1110, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kEmit);
    CHECK(c->x[0] == kUser);
    CHECK(c->x[1] == kBlock + snd::block::kAsset);
    CHECK(c->x[2] == kBlock + snd::block::kHandle);
    CHECK(c->x[3] == 0);
    snd::Finish(st, 1, "P1", run.say());
    CHECK(st.sounding == 4);
    CHECK(run.said.back() == "P1 plays sound 'Ocarina_D' (returned 0x1)");
    CHECK_FALSE(snd::Next(st, w, g, kBase, kActor, kBlock, 1120, "P1", run.say()).has_value());

    // Let go: the handle is stopped, nothing new is searched.
    w = snd::Wanted{0, 2, 1200};
    c = snd::Next(st, w, g, kBase, kActor, kBlock, 1210, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kKill);
    CHECK(c->x[0] == kBlock + snd::block::kHandle);
    snd::Finish(st, 0, "P1", run.say());
    CHECK(st.sounding == 0);
    CHECK_FALSE(snd::Next(st, w, g, kBase, kActor, kBlock, 1220, "P1", run.say()).has_value());
}

TEST_CASE("a new note stops the one sounding first") {
    FakeGuest g = PuppetWithSound();
    Run run;
    snd::State st;
    snd::Wanted w{11, 1, 0};
    auto c = snd::Next(st, w, g, kBase, kActor, kBlock, 10, "P2", run.say());
    snd::Finish(st, 1, "P2", run.say());
    c = snd::Next(st, w, g, kBase, kActor, kBlock, 20, "P2", run.say());
    snd::Finish(st, 1, "P2", run.say());
    REQUIRE(st.sounding == 11);
    w = snd::Wanted{13, 2, 30};
    c = snd::Next(st, w, g, kBase, kActor, kBlock, 40, "P2", run.say());
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kKill);
    snd::Finish(st, 0, "P2", run.say());
    c = snd::Next(st, w, g, kBase, kActor, kBlock, 50, "P2", run.say());
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kSearchAsset);
    CHECK(g.TextAt(kBlock + snd::block::kText) == "Ocarina_B");
}

TEST_CASE("an asset the user lacks, a puppet with no sound user, an old note") {
    Run run;
    {
        FakeGuest g = PuppetWithSound();
        snd::State st;
        snd::Wanted w{4, 1, 0};
        REQUIRE(snd::Next(st, w, g, kBase, kActor, kBlock, 10, "P1", run.say()).has_value());
        snd::Finish(st, 0, "P1", run.say());  // not found
        CHECK(run.said.back() == "P1: the sound 'Ocarina_D' is not in its sound user");
        CHECK_FALSE(snd::Next(st, w, g, kBase, kActor, kBlock, 20, "P1", run.say()).has_value());
        CHECK(st.sounding == 0);
    }
    {
        FakeGuest g = PuppetWithSound();
        g.Put<std::uint64_t>(kXLink + snd::addr::kXLinkSoundUser, 0);
        snd::State st;
        CHECK_FALSE(snd::Next(st, snd::Wanted{4, 1, 0}, g, kBase, kActor, kBlock, 10, "P1",
                              run.say()).has_value());
        CHECK(run.said.back().find("has no sound user") != std::string::npos);
    }
    {
        FakeGuest g = PuppetWithSound();
        snd::State st;
        // Received 2 s before the puppet could play it: skipped.
        CHECK_FALSE(snd::Next(st, snd::Wanted{4, 1, 1000}, g, kBase, kActor, kBlock, 3000, "P1",
                              run.say()).has_value());
        CHECK(st.serial_done == 1);
    }
}

TEST_CASE("a player who comes back gets their first note though its serial is the old one") {
    FakeGuest g = PuppetWithSound();
    Run run;
    snd::State st;
    // Their first note (serial 1) is searched and played.
    REQUIRE(snd::Next(st, snd::Wanted{4, 1, 10}, g, kBase, kActor, kBlock, 10, "P1", run.say()).has_value());
    snd::Finish(st, 1, "P1", run.say());
    REQUIRE(snd::Next(st, snd::Wanted{4, 1, 10}, g, kBase, kActor, kBlock, 20, "P1", run.say()).has_value());
    snd::Finish(st, 1, "P1", run.say());
    REQUIRE(st.sounding == 4);
    CHECK_FALSE(snd::Next(st, snd::Wanted{4, 1, 10}, g, kBase, kActor, kBlock, 30, "P1", run.say()).has_value());
    // They leave (their serial goes back to 0) and come back: their new first note is serial 1 again, received
    // later. It is taken: the old note stops first, then the new one is searched.
    const snd::Wanted again{5, 1, 5000};
    REQUIRE(snd::Next(st, again, g, kBase, kActor, kBlock, 5010, "P1", run.say()).has_value());
    CHECK(st.serial_done == 1);
    CHECK(st.at_done == 5000);
    CHECK(st.want == 5);
    snd::Finish(st, 0, "P1", run.say());  // the kill
    CHECK(st.sounding == 0);
    REQUIRE(snd::Next(st, again, g, kBase, kActor, kBlock, 5020, "P1", run.say()).has_value());  // search
    snd::Finish(st, 1, "P1", run.say());
    REQUIRE(snd::Next(st, again, g, kBase, kActor, kBlock, 5030, "P1", run.say()).has_value());  // emit
    snd::Finish(st, 1, "P1", run.say());
    CHECK(st.sounding == 5);
    CHECK_FALSE(snd::Next(st, again, g, kBase, kActor, kBlock, 5040, "P1", run.say()).has_value());
}

TEST_CASE("a puppet made again starts silent") {
    FakeGuest g = PuppetWithSound();
    Run run;
    snd::State st;
    snd::Wanted w{4, 1, 0};
    snd::Next(st, w, g, kBase, kActor, kBlock, 10, "P1", run.say());
    snd::Finish(st, 1, "P1", run.say());
    snd::Next(st, w, g, kBase, kActor, kBlock, 20, "P1", run.say());
    snd::Finish(st, 1, "P1", run.say());
    REQUIRE(st.sounding == 4);
    // The same note on a new actor is not played again, and no stop is sent
    // to the old actor's handle.
    CHECK_FALSE(snd::Next(st, w, g, kBase, kActor + 0x1000, kBlock, 30, "P1", run.say()).has_value());
    CHECK(st.sounding == 0);
}

TEST_CASE("what a sound user plays is read from its event list") {
    FakeGuest g = PuppetWithSound();
    CHECK(snd::Playing(g, kUser).empty());
    // Two events: links at E + 0x10 (the list offset), names via +0x30.
    const std::uint64_t e1 = 0x400060000, e2 = 0x400061000;
    g.Put<std::uint64_t>(kUser + snd::addr::kUserFirstLink, e1 + 0x10);
    g.Put<std::uint64_t>(e1 + 0x10 + snd::addr::kLinkNext, e2 + 0x10);
    g.Put<std::uint64_t>(e2 + 0x10 + snd::addr::kLinkNext, kUser + snd::addr::kUserEvents);
    g.Put<std::uint64_t>(e1 + snd::addr::kEventAsset, e1 + 0x200);
    g.Put<std::uint64_t>(e1 + 0x200, e1 + 0x300);
    g.PutText(e1 + 0x300, "Ocarina_D");
    g.Put<std::uint64_t>(e2 + snd::addr::kEventAsset, e2 + 0x200);
    g.Put<std::uint64_t>(e2 + 0x200, e2 + 0x300);
    g.PutText(e2 + 0x300, "Player_FootStep");
    CHECK(snd::Playing(g, kUser) == "Ocarina_D, Player_FootStep");
    Run run;
    snd::State st;
    snd::LogPlaying(st, g, kActor, 1000, "P1", run.say());
    // Row 319: first the name the puppet's sound user was made with (its voice list), once per user.
    REQUIRE(run.said.size() == 2);
    CHECK(run.said[0] == "P1 sound user 0x400030000 is 'Player_Child'");  // kUser
    CHECK(run.said[1] == "P1 sounds: Ocarina_D, Player_FootStep");
    snd::LogPlaying(st, g, kActor, 1100, "P1", run.say());  // too soon, and the same
    CHECK(run.said.size() == 2);
    g.Put<std::uint64_t>(kUser + snd::addr::kUserFirstLink, kUser + snd::addr::kUserEvents);
    snd::LogPlaying(st, g, kActor, 1300, "P1", run.say());
    CHECK(run.said.back() == "P1 sounds: none");
    // Made again at the same addresses (heap reuse): the user is named again (row 319 review).
    const auto before = run.said.size();
    snd::LogPlaying(st, g, kActor, 1600, "P1", run.say());
    CHECK(run.said.size() == before);  // same user, nothing new
    snd::MadeAgain(st);
    snd::LogPlaying(st, g, kActor, 1900, "P1", run.say());
    REQUIRE(run.said.size() == before + 1);
    CHECK(run.said.back() == "P1 sound user 0x400030000 is 'Player_Child'");
}

TEST_CASE("the notes are searched and played on the game's Ocarina user when a list reaches it") {
    FakeGuest g = PuppetWithSound();
    // A circular list through both users at +0x40, with the system's head between them.
    constexpr std::uint64_t kOcarina = 0x400060000;
    constexpr std::uint64_t kOcarinaResource = 0x400070000;
    constexpr std::uint64_t kOcarinaAccessor = 0x400080000;
    constexpr std::uint64_t kHead = 0x400090000;
    g.Put<std::uint64_t>(kOcarina + snd::addr::kUserResource, kOcarinaResource);
    g.Put<std::uint64_t>(kOcarinaResource + snd::addr::kResourceAccessor, kOcarinaAccessor);
    g.Put<std::uint64_t>(kOcarinaResource + snd::addr::kResourceName, kOcarinaResource + 0x100);
    g.PutText(kOcarinaResource + 0x100, "Ocarina");
    g.Put<std::uint64_t>(kOcarina + snd::addr::kUserFirstLink, kOcarina + snd::addr::kUserEvents);
    g.Put<std::int32_t>(kOcarina + snd::addr::kUserLinkOffset, 0x10);
    g.Put<std::uint64_t>(kUser + 0x40, kHead);
    g.Put<std::uint64_t>(kHead, kOcarina + 0x40);
    g.Put<std::uint64_t>(kOcarina + 0x40, kUser + 0x40);
    std::uint64_t link = 0;
    CHECK(snd::FindUser(g, kUser, "Ocarina", &link) == kOcarina);
    CHECK(link == 0x40);
    CHECK(snd::FindUser(g, kUser, "Nobody") == 0);
    // Something that only points at the resource (no event list) is not a user.
    g.Put<std::uint64_t>(kOcarina + snd::addr::kUserFirstLink, 0);
    CHECK(snd::FindUser(g, kUser, "Ocarina") == 0);
    g.Put<std::uint64_t>(kOcarina + snd::addr::kUserFirstLink, kOcarina + snd::addr::kUserEvents);

    Run run;
    snd::State st;
    snd::Wanted w{16, 1, 1000};
    auto c = snd::Next(st, w, g, kBase, kActor, kBlock, 1100, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kSearchAsset);
    CHECK(c->x[0] == kOcarinaAccessor);
    CHECK(run.said.back().find("Ocarina notes go to sound user") != std::string::npos);
    snd::Finish(st, 1, "P1", run.say());
    c = snd::Next(st, w, g, kBase, kActor, kBlock, 1110, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kEmit);
    CHECK(c->x[0] == kOcarina);
    snd::Finish(st, 1, "P1", run.say());
    // The next note: no new lookup, no new user lines.
    const auto lines = run.said.size();
    w = snd::Wanted{4, 2, 1200};
    c = snd::Next(st, w, g, kBase, kActor, kBlock, 1210, "P1", run.say());  // kill
    snd::Finish(st, 0, "P1", run.say());
    c = snd::Next(st, w, g, kBase, kActor, kBlock, 1220, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->x[0] == kOcarinaAccessor);
    CHECK(run.said.size() == lines);
}

TEST_CASE("the Ocarina user is found in a module of the sound root's array") {
    FakeGuest g = PuppetWithSound();
    constexpr std::uint64_t kRoot = 0x4000a0000;
    constexpr std::uint64_t kModules = 0x4000b0000;
    constexpr std::uint64_t kModule = 0x4000c0000;
    constexpr std::uint64_t kOcarina = 0x400060000;
    constexpr std::uint64_t kOcarinaResource = 0x400070000;
    g.Put<std::uint64_t>(kBase + snd::addr::kSoundRootGot, kBase + 0x100000);
    g.Put<std::uint64_t>(kBase + 0x100000, kRoot);
    g.Put<std::int32_t>(kRoot + 0xc0, 2);
    g.Put<std::int32_t>(kRoot + 0xc4, 4);
    g.Put<std::uint64_t>(kRoot + 0xc8, kModules);
    g.Put<std::uint64_t>(kModules, kModule + 0x800);  // another module, nothing in it
    g.Put<std::uint64_t>(kModules + 8, kModule);
    g.Put<std::uint64_t>(kModule + 0x40, kOcarina);
    g.Put<std::uint64_t>(kOcarina + snd::addr::kUserResource, kOcarinaResource);
    g.Put<std::uint64_t>(kOcarinaResource + snd::addr::kResourceAccessor, 0x400080000);
    g.Put<std::uint64_t>(kOcarinaResource + snd::addr::kResourceName, kOcarinaResource + 0x100);
    g.PutText(kOcarinaResource + 0x100, "Ocarina");
    g.Put<std::uint64_t>(kOcarina + snd::addr::kUserFirstLink, kOcarina + snd::addr::kUserEvents);
    g.Put<std::int32_t>(kOcarina + snd::addr::kUserLinkOffset, 0x10);
    CHECK(snd::SoundRoot(g, kBase) == kRoot);
    std::string how;
    CHECK(snd::FindUserInModules(g, kRoot, "Ocarina", &how) == kOcarina);
    CHECK(how == "module 1 of the array at root +0xc0, field +0x40");

    Run run;
    snd::State st;
    auto c = snd::Next(st, snd::Wanted{4, 1, 0}, g, kBase, kActor, kBlock, 10, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->x[0] == 0x400080000);
    CHECK(run.said.back().find("module 1 of the array at root +0xc0") != std::string::npos);
}

TEST_CASE("the Ocarina module is found by its vtable one object below the sound root") {
    FakeGuest g = PuppetWithSound();
    constexpr std::uint64_t kRoot = 0x4000a0000;
    constexpr std::uint64_t kChild = 0x4000d0000;
    constexpr std::uint64_t kModules = 0x4000b0000;
    constexpr std::uint64_t kModule = 0x4000c0000;
    constexpr std::uint64_t kOcarina = 0x400060000;
    constexpr std::uint64_t kOcarinaResource = 0x400070000;
    constexpr std::uint64_t kVtableBase = kBase + 0x4b00000;
    g.Put<std::uint64_t>(kBase + snd::addr::kSoundRootGot, kBase + 0x100000);
    g.Put<std::uint64_t>(kBase + 0x100000, kRoot);
    g.Put<std::uint64_t>(kBase + snd::addr::kOcarinaModuleVtableGot, kVtableBase);
    g.Put<std::uint64_t>(kRoot + 0x48, kChild);
    g.Put<std::int32_t>(kChild + 0x10, 1);
    g.Put<std::int32_t>(kChild + 0x14, 2);
    g.Put<std::uint64_t>(kChild + 0x18, kModules);
    g.Put<std::uint64_t>(kModules, kModule);
    g.Put<std::uint64_t>(kModule, kVtableBase + 0x10);
    g.Put<std::uint64_t>(kModule + snd::addr::kModuleUser, kOcarina);
    // A sound bank, not a named SLink user (as in game): the module is found and logged,
    // but the notes are not played on it.
    g.Put<std::uint64_t>(kOcarina + snd::addr::kUserResource, kOcarinaResource);
    g.Put<std::uint64_t>(kOcarinaResource + snd::addr::kResourceAccessor, 0x400080000);
    g.Put<std::uint64_t>(kOcarina + snd::addr::kUserModuleBack, kModule + 0x38);
    std::string how;
    CHECK(snd::FindOcarinaModule(g, kBase, kRoot, &how) == kModule);
    CHECK(how == "root +0x48 -> array +0x10 [0]");
    CHECK(snd::DescribeModule(g, kModule).find("back link ok") != std::string::npos);

    Run run;
    snd::State st;
    auto c = snd::Next(st, snd::Wanted{4, 1, 0}, g, kBase, kActor, kBlock, 10, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->x[0] != 0x400080000);  // its own user, not the bank
    bool logged = false;
    for (const auto& line : run.said) {
        logged = logged || line.find("P1: Ocarina module 0x4000c0000") != std::string::npos;
        CHECK(line.find("Ocarina notes go to sound user 0x400060000") == std::string::npos);
    }
    CHECK(logged);
}

TEST_CASE("the Ocarina module's user is taken on a later note once it is a named SLink user") {
    FakeGuest g = PuppetWithSound();
    constexpr std::uint64_t kRoot = 0x4000a0000;
    constexpr std::uint64_t kModules = 0x4000b0000;
    constexpr std::uint64_t kModule = 0x4000c0000;
    constexpr std::uint64_t kOcarina = 0x400060000;
    constexpr std::uint64_t kOcarinaResource = 0x400070000;
    constexpr std::uint64_t kVtableBase = kBase + 0x4b00000;
    g.Put<std::uint64_t>(kBase + snd::addr::kSoundRootGot, kBase + 0x100000);
    g.Put<std::uint64_t>(kBase + 0x100000, kRoot);
    g.Put<std::uint64_t>(kBase + snd::addr::kOcarinaModuleVtableGot, kVtableBase);
    g.Put<std::int32_t>(kRoot + 0xc0, 1);
    g.Put<std::int32_t>(kRoot + 0xc4, 1);
    g.Put<std::uint64_t>(kRoot + 0xc8, kModules);
    g.Put<std::uint64_t>(kModules, kModule);
    g.Put<std::uint64_t>(kModule, kVtableBase + 0x10);
    g.Put<std::uint64_t>(kModule + snd::addr::kModuleUser, kOcarina);  // no resource yet

    Run run;
    snd::State st;
    auto c = snd::Next(st, snd::Wanted{4, 1, 0}, g, kBase, kActor, kBlock, 10, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->x[0] != 0x400080000);  // its own user's accessor
    snd::Finish(st, 0, "P1", run.say());

    g.Put<std::uint64_t>(kOcarina + snd::addr::kUserResource, kOcarinaResource);
    g.Put<std::uint64_t>(kOcarinaResource + snd::addr::kResourceAccessor, 0x400080000);
    g.Put<std::uint64_t>(kOcarinaResource + snd::addr::kResourceName, kOcarinaResource + 0x100);
    g.PutText(kOcarinaResource + 0x100, "Ocarina");
    g.Put<std::uint64_t>(kOcarina + snd::addr::kUserFirstLink, kOcarina + snd::addr::kUserEvents);
    g.Put<std::int32_t>(kOcarina + snd::addr::kUserLinkOffset, 0x10);
    c = snd::Next(st, snd::Wanted{6, 2, 500}, g, kBase, kActor, kBlock, 510, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->x[0] == 0x400080000);
    CHECK(run.said.back().find("on a later note") != std::string::npos);
}

namespace {
constexpr std::uint64_t kGameModule = 0x4000c0000;
constexpr std::uint64_t kGameBank = kGameModule + 0x360;
constexpr std::uint64_t kGameOcarina = kGameModule + 0x100;

// An "Ocarina" SLink user at `user` with its own resource at `resource`.
void PutOcarinaUser(FakeGuest& g, std::uint64_t user, std::uint64_t resource) {
    g.Put<std::uint64_t>(user + snd::addr::kUserResource, resource);
    g.Put<std::uint64_t>(resource + snd::addr::kResourceAccessor, resource + 0x800);
    g.Put<std::uint64_t>(resource + snd::addr::kResourceName, resource + 0x100);
    g.PutText(resource + 0x100, "Ocarina");
    g.Put<std::uint64_t>(user + snd::addr::kUserFirstLink, user + snd::addr::kUserEvents);
    g.Put<std::int32_t>(user + snd::addr::kUserLinkOffset, 0x10);
}

// The game's layout of 2026-11-14: the module in the sound root's array, its +0x40 the bank
// handle, the handle's +0x8 the "Ocarina" user.
FakeGuest GameWithOcarinaModule() {
    FakeGuest g = PuppetWithSound();
    constexpr std::uint64_t kRoot = 0x4000a0000;
    constexpr std::uint64_t kModules = 0x4000b0000;
    constexpr std::uint64_t kVtableBase = kBase + 0x4b00000;
    g.Put<std::uint64_t>(kBase + snd::addr::kSoundRootGot, kBase + 0x100000);
    g.Put<std::uint64_t>(kBase + 0x100000, kRoot);
    g.Put<std::uint64_t>(kBase + snd::addr::kOcarinaModuleVtableGot, kVtableBase);
    g.Put<std::int32_t>(kRoot + 0xc0, 1);
    g.Put<std::int32_t>(kRoot + 0xc4, 1);
    g.Put<std::uint64_t>(kRoot + 0xc8, kModules);
    g.Put<std::uint64_t>(kModules, kGameModule);
    g.Put<std::uint64_t>(kGameModule, kVtableBase + 0x10);
    g.Put<std::uint64_t>(kGameModule + snd::addr::kModuleUser, kGameBank);
    g.Put<std::uint32_t>(kGameBank + snd::addr::kUserFlags, 0x2);
    g.Put<std::uint64_t>(kGameBank + snd::addr::kModuleUserInner, kGameOcarina);
    PutOcarinaUser(g, kGameOcarina, 0x400070000);
    return g;
}
} // namespace

TEST_CASE("an Ocarina user gone between the search and the emit is never emitted on") {
    FakeGuest g = GameWithOcarinaModule();
    Run run;
    snd::State st;
    auto c = snd::Next(st, snd::Wanted{4, 1, 0}, g, kBase, kActor, kBlock, 10, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->x[0] == 0x400070800);
    snd::Finish(st, 1, "P1", run.say());
    // The bank is made again: the handle's +0x8 no longer points at that user.
    g.Put<std::uint64_t>(kGameBank + snd::addr::kModuleUserInner, 0);
    c = snd::Next(st, snd::Wanted{4, 1, 0}, g, kBase, kActor, kBlock, 20, "P1", run.say());
    CHECK_FALSE(c.has_value());
    CHECK(run.said.back() ==
          "P1: the Ocarina sound user 0x4000c0100 is gone; this note is dropped and the user looked for again");
    CHECK(st.ocarina_user == 0);
    CHECK_FALSE(st.ocarina_looked);
}

TEST_CASE("a cached Ocarina user made again elsewhere is looked for again before the next search") {
    FakeGuest g = GameWithOcarinaModule();
    Run run;
    snd::State st;
    auto c = snd::Next(st, snd::Wanted{4, 1, 0}, g, kBase, kActor, kBlock, 10, "P1", run.say());
    REQUIRE(c.has_value());
    snd::Finish(st, 1, "P1", run.say());
    c = snd::Next(st, snd::Wanted{4, 1, 0}, g, kBase, kActor, kBlock, 20, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->x[0] == kGameOcarina);
    snd::Finish(st, 1, "P1", run.say());
    // The old user's resource is freed (name gone), and a new user is at the handle's +0x8.
    g.PutText(0x400070000 + 0x100, "");
    constexpr std::uint64_t kNew = 0x4000e0000;
    PutOcarinaUser(g, kNew, 0x400090000);
    g.Put<std::uint64_t>(kGameBank + snd::addr::kModuleUserInner, kNew);
    c = snd::Next(st, snd::Wanted{6, 2, 500}, g, kBase, kActor, kBlock, 510, "P1", run.say());
    REQUIRE(c.has_value());
    if (c->function == kBase + snd::addr::kKill) {  // the note before stops first
        snd::Finish(st, 0, "P1", run.say());
        c = snd::Next(st, snd::Wanted{6, 2, 500}, g, kBase, kActor, kBlock, 520, "P1", run.say());
        REQUIRE(c.has_value());
    }
    CHECK(c->function == kBase + snd::addr::kSearchAsset);
    CHECK(c->x[0] == 0x400090800);  // the new user's accessor, never the old one's
    bool gone = false;
    for (const auto& line : run.said) {
        gone = gone || line == "P1: the Ocarina sound user 0x4000c0100 is gone; looked for again";
    }
    CHECK(gone);
    CHECK(st.ocarina_user == kNew);
}

TEST_CASE("the notes go to the user at +0x8 of the module's bank handle, where the game plays its own") {
    // As in the runs of 2026-11-14: the module's +0x40 object is the Ocarina.bars bank's
    // handle (no name, no accessor, flags 0x2) and its +0x8 is the SLink user the game
    // emitted 'Ocarina_D' ... on.
    FakeGuest g = PuppetWithSound();
    constexpr std::uint64_t kRoot = 0x4000a0000;
    constexpr std::uint64_t kModules = 0x4000b0000;
    constexpr std::uint64_t kModule = 0x4000c0000;
    constexpr std::uint64_t kBank = kModule + 0x360;
    constexpr std::uint64_t kOcarina = kModule + 0x100;
    constexpr std::uint64_t kOcarinaResource = 0x400070000;
    constexpr std::uint64_t kVtableBase = kBase + 0x4b00000;
    g.Put<std::uint64_t>(kBase + snd::addr::kSoundRootGot, kBase + 0x100000);
    g.Put<std::uint64_t>(kBase + 0x100000, kRoot);
    g.Put<std::uint64_t>(kBase + snd::addr::kOcarinaModuleVtableGot, kVtableBase);
    g.Put<std::int32_t>(kRoot + 0xc0, 1);
    g.Put<std::int32_t>(kRoot + 0xc4, 1);
    g.Put<std::uint64_t>(kRoot + 0xc8, kModules);
    g.Put<std::uint64_t>(kModules, kModule);
    g.Put<std::uint64_t>(kModule, kVtableBase + 0x10);
    g.Put<std::uint64_t>(kModule + snd::addr::kModuleUser, kBank);
    g.Put<std::uint32_t>(kBank + snd::addr::kUserFlags, 0x2);
    g.Put<std::uint64_t>(kBank + snd::addr::kModuleUserInner, kOcarina);
    g.Put<std::uint64_t>(kOcarina + snd::addr::kUserResource, kOcarinaResource);
    g.Put<std::uint64_t>(kOcarinaResource + snd::addr::kResourceAccessor, 0x400080000);
    g.Put<std::uint64_t>(kOcarinaResource + snd::addr::kResourceName, kOcarinaResource + 0x100);
    g.PutText(kOcarinaResource + 0x100, "Ocarina");
    g.Put<std::uint64_t>(kOcarina + snd::addr::kUserFirstLink, kOcarina + snd::addr::kUserEvents);
    g.Put<std::int32_t>(kOcarina + snd::addr::kUserLinkOffset, 0x10);

    std::string field;
    CHECK(snd::OcarinaModuleUser(g, kModule, &field) == kOcarina);
    CHECK(field == "+0x40 -> +0x8");
    CHECK(snd::DescribeModule(g, kModule).find("its +0x8 0x4000c0100 'Ocarina'") != std::string::npos);

    Run run;
    snd::State st;
    auto c = snd::Next(st, snd::Wanted{4, 1, 0}, g, kBase, kActor, kBlock, 10, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kSearchAsset);
    CHECK(c->x[0] == 0x400080000);  // the Ocarina user's accessor
    bool chosen = false;
    for (const auto& line : run.said) {
        chosen = chosen || line.find("Ocarina notes go to sound user 0x4000c0100 'Ocarina' "
                                     "(Ocarina module at root array +0xc0 [0], field +0x40 -> +0x8)") !=
                               std::string::npos;
    }
    CHECK(chosen);
    snd::Finish(st, 1, "P1", run.say());
    c = snd::Next(st, snd::Wanted{4, 1, 0}, g, kBase, kActor, kBlock, 20, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kEmit);
    CHECK(c->x[0] == kOcarina);  // emitted on the game's Ocarina user, as the game's own notes
}

TEST_CASE("a +0x8 word that is no user named Ocarina is never played on") {
    FakeGuest g = PuppetWithSound();
    constexpr std::uint64_t kModule = 0x4000c0000;
    constexpr std::uint64_t kBank = kModule + 0x360;
    g.Put<std::uint64_t>(kModule + snd::addr::kModuleUser, kBank);
    g.Put<std::uint64_t>(kBank + snd::addr::kModuleUserInner, kUser);  // Player_Child's user
    CHECK(snd::OcarinaModuleUser(g, kModule) == 0);
    g.Put<std::uint64_t>(kBank + snd::addr::kModuleUserInner, 0);
    CHECK(snd::OcarinaModuleUser(g, kModule) == 0);
    CHECK(snd::OcarinaModuleUser(g, 0) == 0);
}

// --- design-ocarina-songs-heard phase 1 ---------------------------------------------------------------------------

namespace os = coop::protocol::ocarina_sound;

TEST_CASE("the Ocarina list: notes 1 to 19, the twelve playbacks from 32, nothing else") {
    CHECK(SoundId("Ocarina_LowB") == 1);
    CHECK(SoundId("Ocarina_D") == 4);
    CHECK(SoundId("Ocarina_HighF") == 19);
    CHECK(SoundId("Ocarina_ZeldaLullaby") == 32);
    CHECK(SoundId("Ocarina_LightPrelude") == 43);
    CHECK(SoundName(32) == "Ocarina_ZeldaLullaby");
    CHECK(SoundName(40) == "Ocarina_WaterSerenade");
    CHECK(SoundName(4) == "Ocarina_D");
    CHECK(SoundName(20).empty());
    CHECK(SoundName(44).empty());
    for (std::uint8_t id = kSongFirst; id < kSongFirst + kSongCount; ++id) {
        CHECK(SoundId(SoundName(id)) == id);
        CHECK(SoundName(id).size() + 1 <= snd::block::kLongTextCapacity);
    }
    for (const char* never : {"System_Ocarina_D", "ExampleMelody_ZeldaLullaby", "Piccolo_D", "Ocarina_Finger_L",
                              "Ocarina_Putaway", "Ocarina_Correct", "Ocarina_", "ocarina_D"}) {
        CHECK(SoundId(never) == 0);
    }
    CHECK(kSongFirst == coop::protocol::kOcarinaSoundFirst);
    CHECK(kSongFirst + kSongCount - 1 <= coop::protocol::kOcarinaSoundLast);
}


TEST_CASE("issue 621: a played song's close-up (Melody_<Song>) ends our free Ocarina") {
    // The names: the twelve songs as Ocarina_<Song> and as Melody_<Song> (the close-up's, PR 632's test), nothing else.
    for (std::uint8_t id = kSongFirst; id < kSongFirst + kSongCount; ++id) {
        const std::string song = SoundName(id).substr(std::string("Ocarina_").size());
        CHECK(SongPlayback("Ocarina_" + song));
        CHECK(SongPlayback("Melody_" + song));
    }
    CHECK(SongPlayback("Melody_StormSong"));
    CHECK_FALSE(SongPlayback("Ocarina_D"));               // a note
    CHECK_FALSE(SongPlayback("ExampleMelody_StormSong"));  // the song book's example
    CHECK_FALSE(SongPlayback("System_Ocarina_StormSong"));
    CHECK_FALSE(SongPlayback("Melody_"));
    CHECK_FALSE(SongPlayback("Melody_Storm"));
    CHECK_FALSE(SongPlayback(""));
    // What is sent to the others is unchanged: the close-up's name is not on the list.
    CHECK(SoundId("Melody_StormSong") == 0);

    using coop::host::EventWhose;
    CoopEventOwner::Scene("spot00");
    CoopEventOwner::Classify(false, false, std::nullopt);
    CoopEventOwner::GameAsked("Dm_SY_Ocarina");
    CHECK(CoopEventOwner::Classify(true, true, std::string_view("DemoOcarina")) == EventWhose::ocarina);
    // A replay of another player's close-up (its cell in a puppet block) is never ours.
    Caught("Melody_StormSong", 0x6000, true, 10);
    CHECK(CoopEventOwner::Classify(true, true, std::string_view("DemoOcarina")) == EventWhose::ocarina);
    // Our game starts the close-up's sound: from the next frame the run is ours.
    Caught("Melody_StormSong", 0x6000, false, 20);
    CHECK(CoopEventOwner::Classify(true, true, std::string_view("DemoOcarina")) == EventWhose::ours);
    CoopEventOwner::Classify(false, false, std::nullopt);
}
TEST_CASE("the songs' session: the playing command opens it, a 12 s tail, a scene change, a form or down close it") {
    SessionRule r;
    CHECK_FALSE(r.Update(std::string("Wait"), "s", false, 0).open);
    CHECK_FALSE(r.Update(std::string("DemoOcarinaMelodyGet"), "s", false, 10).open);  // song-teaching: never
    auto s = r.Update(std::string("DemoOcarina"), "s", false, 100);
    CHECK(s.open);
    CHECK_FALSE(s.closed_now);
    CHECK(r.Update(std::string("OcarinaPlay"), "s", false, 200).open);
    CHECK(r.Update(std::string("Wait"), "s", false, 200 + kTailMs - 1).open);  // the tail
    s = r.Update(std::string("Wait"), "s", false, 200 + kTailMs);
    CHECK_FALSE(s.open);
    CHECK(s.closed_now);
    CHECK_FALSE(r.Update(std::string("Wait"), "s", false, 200 + kTailMs + 1).closed_now);  // once
    r.Update(std::string("DemoOcarina"), "s", false, 20000);
    s = r.Update(std::string("Wait"), "t", false, 20010);  // a scene change: at once
    CHECK(s.closed_now);
    CHECK_FALSE(s.open);
    r.Update(std::string("DemoOcarina"), "t", false, 30000);
    s = r.Update(std::string("DemoOcarina"), "t", true, 30010);  // a form or down
    CHECK(s.closed_now);
    CHECK_FALSE(r.Update(std::string("DemoOcarina"), "t", true, 30020).open);
    CHECK_FALSE(r.Update(std::nullopt, "t", false, 30030).open);
}

TEST_CASE("the tracker: limiter, list entry binding, stop on leaving the list") {
    SongTracker t;
    constexpr std::uint64_t kU = 0x5000;
    CHECK_FALSE(t.Catch(4, kU, 0));   // a note: never through here
    // The session's own Ocarina user is read before any catch (WatchedUsers names it while the session is open), so
    // another player's replay already playing (entry 0xA) is known before ours starts.
    CHECK(t.Watch(kU, Events{{0xA, "Ocarina_ZeldaLullaby"}}, 900).empty());
    CHECK(t.Catch(32, kU, 1000));
    CHECK_FALSE(t.Catch(32, kU, 1000 + kRepeatMs - 1));  // the same id again this soon
    // Another player's replay of the same song already plays on the game-wide user (entry 0xA): known before.
    CHECK(t.Watch(kU, Events{{0xA, "Ocarina_ZeldaLullaby"}}, 1001).empty());  // ours not in the list yet: waits
    CHECK(t.Watch(kU, Events{{0xA, "Ocarina_ZeldaLullaby"}, {0xB, "Ocarina_ZeldaLullaby"}}, 1020).empty());
    // The replay (0xA) ends: not ours, nothing sent.
    CHECK(t.Watch(kU, Events{{0xB, "Ocarina_ZeldaLullaby"}}, 1500).empty());
    CHECK(t.Users() == std::vector<std::uint64_t>{kU});
    // Ours (0xB) leaves the list: its stop.
    CHECK(t.Watch(kU, Events{}, 9000) == std::vector<std::uint8_t>{32});
    CHECK(t.empty());
    // Never seen in the list within kBindMs: ended.
    CHECK(t.Catch(33, kU, 10000));
    CHECK(t.Watch(kU, Events{}, 10000 + kBindMs - 1).empty());
    CHECK(t.Watch(kU, Events{}, 10000 + kBindMs) == std::vector<std::uint8_t>{33});
    // At most kStartsPerSecond starts a second.
    SongTracker many;
    std::uint32_t sent = 0;
    for (std::uint8_t id = 32; id < 44; ++id) sent += many.Catch(id, kU, 50000) ? 1 : 0;
    CHECK(sent == kStartsPerSecond);
}

TEST_CASE("the sender: a listed emit in an open session is sent once, replays, unlisted and closed never") {
    ResetSender();
    snd::ClearBlocks();
    constexpr std::uint64_t kU = 0x6000;
    // Closed (co-op idle / not playing): nothing caught, nothing sent.
    CHECK_FALSE(SessionOpen());
    Caught("Ocarina_ZeldaLullaby", kU, false, 100);
    auto out = Step(std::string("Wait"), "s", false, 100);
    CHECK(out.sends.empty());
    CHECK(out.lines.empty());
    out = Step(std::string("DemoOcarina"), "s", false, 200);
    CHECK(SessionOpen());
    CHECK(out.lines == std::vector<std::string>{"ocarina heard: session open (cmd 'DemoOcarina')"});
    CHECK(WatchedUsers().empty());                        // no note heard yet: nothing to read
    Caught("Ocarina_D", kU, false, 210);                  // a note: sent as OCARINA_NOTE (phase 2)
    CHECK(WatchedUsers() == std::vector<std::uint64_t>{kU});  // our Ocarina user: read before any song is caught
    Caught("System_Ocarina_D", kU + 8, false, 211);       // the score window: never
    Caught("ExampleMelody_ZeldaLullaby", kU, false, 212);
    Caught("Piccolo_D", kU, false, 213);
    Caught("Ocarina_SariaSong", kU, true, 214);           // a replay (puppet block): never
    Caught("Ocarina_ZeldaLullaby", kU, false, 300);
    Caught("Ocarina_ZeldaLullaby", kU, false, 310);       // the same again at once: once
    CHECK(OwnOcarinaUser() == kU);
    out = Step(std::string("DemoOcarina"), "s", false, 320);
    REQUIRE(out.sends.size() == 1);
    CHECK(out.sends[0].id == 32);
    CHECK(out.sends[0].what == os::start);
    CHECK(out.notes == std::vector<std::uint8_t>{4});
    REQUIRE(out.lines.size() == 6);
    CHECK(out.lines[0] == "ocarina heard: our game started 'Ocarina_D' on user 0x6000 (cmd 'DemoOcarina'): note, sent");
    CHECK(out.lines[1].ends_with("'System_Ocarina_D' on user 0x6008 (cmd 'DemoOcarina'): not on the list"));
    CHECK(out.lines[4].ends_with("'Ocarina_SariaSong' on user 0x6000 (cmd 'DemoOcarina'): a replay (its cell is in a "
                                 "puppet block): not sent"));
    CHECK(out.lines[5].ends_with("'Ocarina_ZeldaLullaby' on user 0x6000 (cmd 'DemoOcarina'): sent id 32"));
    // The walk: its entry appears, then leaves: a stop.
    CHECK(WatchedUsers() == std::vector<std::uint64_t>{kU});
    Watch(kU, Events{{0xC, "Ocarina_ZeldaLullaby"}}, 400);
    CHECK(Step(std::string("Wait"), "s", false, 500).sends.empty());
    Watch(kU, Events{}, 6000);
    out = Step(std::string("Wait"), "s", false, 6000);
    REQUIRE(out.sends.size() == 1);
    CHECK(out.sends[0].id == 32);
    CHECK(out.sends[0].what == os::stop);
    // A scene change closes the session: a stop all, and the wrap is closed again.
    Caught("Ocarina_SunSong", kU, false, 6100);
    out = Step(std::string("Wait"), "t", false, 6200);
    REQUIRE(out.sends.size() == 2);
    CHECK(out.sends[0].what == os::start);
    CHECK(out.sends[1].id == 0);
    CHECK(out.sends[1].what == os::stop_all);
    CHECK_FALSE(SessionOpen());
    CHECK(WatchedUsers().empty());
    // No session (co-op idle) blocks it: never opens.
    out = Step(std::string("DemoOcarina"), "t", true, 7000);
    CHECK_FALSE(SessionOpen());
    CHECK(out.sends.empty());
    ResetSender();
}

TEST_CASE("the puppet blocks: a cell inside one is a replay, the edges, a cleared slot, full at 8") {
    snd::ClearBlocks();
    constexpr std::uint64_t kB = 0x300000000;
    CHECK_FALSE(snd::InBlock(kB));  // every slot 0: outside
    CHECK(snd::AddBlock(kB));
    CHECK(snd::AddBlock(kB));       // already listed
    CHECK(snd::InBlock(kB));
    CHECK(snd::InBlock(kB + snd::block::kAsset));
    CHECK(snd::InBlock(kB + snd::block::kLongAsset));
    CHECK(snd::InBlock(kB + CoopPuppet::block::kSize - 1));
    CHECK_FALSE(snd::InBlock(kB + CoopPuppet::block::kSize));
    CHECK_FALSE(snd::InBlock(kB - 1));
    snd::RemoveBlock(kB);
    CHECK_FALSE(snd::InBlock(kB + snd::block::kAsset));
    for (std::uint64_t i = 0; i < snd::kBlocksMax; ++i) CHECK(snd::AddBlock(kB + 0x10000 * (i + 1)));
    CHECK_FALSE(snd::AddBlock(kB + 0x10000 * 20));  // full
    CHECK(snd::InBlock(kB + 0x10000 * 8 + 4));
    CHECK(snd::block::kLongEnd == CoopLinkSound::block::kNaviVoiceAsset);  // build-sync-net-lanes-0144: her voice follows
    CHECK(CoopLinkSound::block::kNaviVoiceEnd == CoopPuppetFlame::block::kLookText);  // the weapon looks' room after it
    CHECK(CoopPuppetFlame::block::kLookEnd <= CoopPuppet::block::kSize);
    CHECK(CoopPuppetFlame::block::kLookEnd <= CoopPuppet::block::kAura);  // (the aura cells follow)
    snd::ClearBlocks();
}

namespace {

constexpr std::uint64_t kSongUser = 0x400060000;
constexpr std::uint64_t kSongAccessor = 0x400080000;

// A puppet whose own user's list reaches the game's "Ocarina" user (as the notes' test above).
FakeGuest GameWithSongUser() {
    FakeGuest g = PuppetWithSound();
    g.Map(kBlock, CoopPuppet::block::kSize);
    constexpr std::uint64_t kRes = 0x400070000;
    constexpr std::uint64_t kHead = 0x400090000;
    g.Put<std::uint64_t>(kSongUser + snd::addr::kUserResource, kRes);
    g.Put<std::uint64_t>(kRes + snd::addr::kResourceAccessor, kSongAccessor);
    g.Put<std::uint64_t>(kRes + snd::addr::kResourceName, kRes + 0x100);
    g.PutText(kRes + 0x100, "Ocarina");
    g.Put<std::uint64_t>(kSongUser + snd::addr::kUserFirstLink, kSongUser + snd::addr::kUserEvents);
    g.Put<std::int32_t>(kSongUser + snd::addr::kUserLinkOffset, 0x10);
    g.Put<std::uint64_t>(kUser + 0x40, kHead);
    g.Put<std::uint64_t>(kHead, kSongUser + 0x40);
    g.Put<std::uint64_t>(kSongUser + 0x40, kUser + 0x40);
    return g;
}

struct Long {
    FakeGuest g = GameWithSongUser();
    snd::LongState s;
    snd::State notes;
    Run run;
    std::optional<CoopPuppet::Call> Next(std::uint64_t now, bool hear = true, bool silence = false) {
        return snd::NextLong(s, notes, g, kBase, kActor, kBlock, now, hear, silence, "hidden or past 40 m", kSongUser,
                             "P1", run.say());
    }
    void Finish(std::uint64_t result, std::uint64_t now) { snd::FinishLong(s, result, now, "P1", run.say()); }
    // Start id at `now` all the way (search, emit).
    void Start(std::uint8_t id, std::uint64_t now) {
        snd::PushLong(s, snd::LongEvent{id, os::start, now});
        auto c = Next(now);
        REQUIRE(c.has_value());
        REQUIRE(c->function == kBase + snd::addr::kSearchAsset);
        Finish(1, now);
        c = Next(now);
        REQUIRE(c.has_value());
        REQUIRE(c->function == kBase + snd::addr::kEmit);
        Finish(1, now);
    }
};

} // namespace

TEST_CASE("a received song is searched and emitted on the Ocarina user with its own cells, and stopped") {
    Long l;
    snd::PushLong(l.s, snd::LongEvent{32, os::start, 1000});
    auto c = l.Next(1010);
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kSearchAsset);
    CHECK(c->x[0] == kSongAccessor);
    CHECK(c->x[1] == kBlock + snd::block::kLongAsset);
    CHECK(c->x[2] == kBlock + snd::block::kLongText);
    CHECK(l.g.TextAt(kBlock + snd::block::kLongText) == "Ocarina_ZeldaLullaby");
    CHECK(std::find(l.run.said.begin(), l.run.said.end(),
                    "ocarina heard: P1's sounds go to user 0x400060000 ; our own notes use 0x400060000 (the same: "
                    "one user)") != l.run.said.end());
    CHECK_FALSE(l.Next(1011).has_value());  // one call at a time
    l.Finish(1, 1012);
    c = l.Next(1013);
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kEmit);
    CHECK(c->x[0] == kSongUser);
    CHECK(c->x[1] == kBlock + snd::block::kLongAsset);
    CHECK(c->x[2] == kBlock + snd::block::kLongHandle);
    l.Finish(1, 1014);
    CHECK(l.run.said.back() == "P1 ocarina sound 'Ocarina_ZeldaLullaby' started");
    CHECK(l.s.voices[0].id == 32);
    CHECK_FALSE(l.Next(2000).has_value());
    snd::PushLong(l.s, snd::LongEvent{32, os::stop, 5000});
    c = l.Next(5001);
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kKill);
    CHECK(c->x[0] == kBlock + snd::block::kLongHandle);
    l.Finish(0, 5002);
    CHECK(l.run.said.back() == "P1 ocarina sound 'Ocarina_ZeldaLullaby' stopped (stop)");
    CHECK_FALSE(l.s.sounding());
}

TEST_CASE("long voices: three at once, stop all, the 20 s cap, hidden or far, late starts, a gone user") {
    Long l;
    l.Start(32, 100);
    l.Start(33, 110);
    l.Start(34, 120);
    CHECK(l.s.voices[2].id == 34);
    // A fourth: the oldest voice stops first, then it starts there.
    snd::PushLong(l.s, snd::LongEvent{35, os::start, 130});
    auto c = l.Next(130);
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kKill);
    CHECK(c->x[0] == kBlock + snd::block::kLongHandle);
    l.Finish(0, 130);
    c = l.Next(131);
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kSearchAsset);
    l.Finish(1, 131);
    c = l.Next(132);
    REQUIRE(c.has_value());
    CHECK(c->x[2] == kBlock + snd::block::kLongHandle);
    l.Finish(1, 132);
    CHECK(l.s.voices[0].id == 35);
    // Stop all: every voice, one kill a call.
    snd::PushLong(l.s, snd::LongEvent{0, os::stop_all, 200});
    int kills = 0;
    while (auto k = l.Next(200)) {
        CHECK(k->function == kBase + snd::addr::kKill);
        l.Finish(0, 200);
        ++kills;
    }
    CHECK(kills == 3);
    CHECK_FALSE(l.s.sounding());
    // No stop came: stopped after 20 s.
    l.Start(36, 1000);
    CHECK_FALSE(l.Next(1000 + snd::kLongLongestMs - 1).has_value());
    c = l.Next(1000 + snd::kLongLongestMs);
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kKill);
    l.Finish(0, 1000 + snd::kLongLongestMs);
    CHECK(l.run.said.back() == "P1 ocarina sound 'Ocarina_TimeSong' stopped (no stop in 20 s)");
    // Hidden or past 40 m: a sounding voice stops; a start then is not begun.
    l.Start(37, 30000);
    c = l.Next(30001, false, true);
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kKill);
    l.Finish(0, 30001);
    CHECK(l.run.said.back() == "P1 ocarina sound 'Ocarina_StormSong' stopped (hidden or past 40 m)");
    snd::PushLong(l.s, snd::LongEvent{38, os::start, 30002});
    CHECK_FALSE(l.Next(30003, false, true).has_value());
    CHECK_FALSE(l.s.sounding());
    // Not shown or past 30 m (not heard), not far enough to stop: not started.
    snd::PushLong(l.s, snd::LongEvent{38, os::start, 30010});
    CHECK_FALSE(l.Next(30011, false, false).has_value());
    CHECK(l.run.said.back() == "P1 ocarina sound 'Ocarina_ForestMinuet' not started (not heard: hidden or past 30 m)");
    // A start older than 1.5 s on arrival: dropped (a late joiner never hears half a song).
    snd::PushLong(l.s, snd::LongEvent{38, os::start, 40000});
    CHECK_FALSE(l.Next(40000 + snd::kStaleMs + 1).has_value());
    CHECK(l.run.said.back().find("not started (") != std::string::npos);
    // The Ocarina user gone between the search and the emit: never emitted on.
    snd::PushLong(l.s, snd::LongEvent{39, os::start, 50000});
    c = l.Next(50000);
    REQUIRE(c.has_value());
    l.Finish(1, 50000);
    l.g.Put<std::uint64_t>(0x400070000 + snd::addr::kResourceName, 0x400070000 + 0x200);
    l.g.PutText(0x400070000 + 0x200, "Other");
    CHECK_FALSE(l.Next(50001).has_value());
    CHECK(l.run.said.back().find("not started (the Ocarina sound user 0x400060000 is gone)") != std::string::npos);
    CHECK_FALSE(l.s.sounding());
    CHECK(l.notes.ocarina_user == 0);
}

TEST_CASE("long voices wait while the notes' search or emit runs, and a call not made is asked again") {
    Long l;
    l.notes.step = snd::State::Step::emit;
    snd::PushLong(l.s, snd::LongEvent{32, os::start, 100});
    CHECK_FALSE(l.Next(100).has_value());
    l.notes.step = snd::State::Step::none;
    auto c = l.Next(101);
    REQUIRE(c.has_value());
    l.s.pending = snd::LongState::Step::none;  // the director could not make it
    c = l.Next(102);
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kSearchAsset);
}


// --- design-ocarina-songs-heard phase 4: bends and vibrato ---------------------------------------------------------

#include "coop/host/game_memory.hpp"

namespace {

class FakeMemory : public coop::host::GameMemory {
public:
    explicit FakeMemory(std::uint64_t base) : base_(base) {}
    std::uint64_t main_base() const override { return base_; }
    bool read(std::uint64_t address, std::span<std::uint8_t> out) override {
        for (std::size_t i = 0; i < out.size(); ++i) {
            const auto it = bytes_.find(address + i);
            if (it == bytes_.end()) return false;
            out[i] = it->second;
        }
        return true;
    }
    template <typename T>
    void Put(std::uint64_t address, T value) {
        std::array<std::uint8_t, sizeof(T)> raw{};
        std::memcpy(raw.data(), &value, sizeof(T));
        for (std::size_t i = 0; i < raw.size(); ++i) bytes_[address + i] = raw[i];
    }
    std::uint64_t reads = 0;

private:
    std::uint64_t base_;
    std::map<std::uint64_t, std::uint8_t> bytes_;
};

// The chain the game's own update walks to its OcarinaMgr (coop_ocarina_sound.h bend::).
constexpr std::uint64_t kMemBase = 0x7100000000;
constexpr std::uint64_t kRootCell = 0x7200000000;
constexpr std::uint64_t kRoot = 0x7200001000;
constexpr std::uint64_t kParts4 = 0x7200002000;
constexpr std::uint64_t kData4 = 0x7200003000;
constexpr std::uint64_t kMgr = 0x7200010000;
FakeMemory GameWithMgr(std::uint8_t bend_byte, std::uint8_t depth_byte, std::uint32_t state = 1,
                       std::uint8_t replay = 0) {
    FakeMemory m(kMemBase);
    m.Put<std::uint64_t>(kMemBase + bend::kMgrRootGot, kRootCell);
    m.Put<std::uint64_t>(kRootCell, kRoot);
    m.Put<std::uint64_t>(kRoot + bend::kRootParts, kParts4);
    m.Put<std::int32_t>(kParts4 + bend::kPartsCount, 40);
    m.Put<std::uint64_t>(kParts4 + bend::kPartsData, kData4);
    m.Put<std::uint64_t>(kData4 + bend::kMgrSlot, kMgr);
    m.Put<std::uint64_t>(kMgr, kMemBase + bend::kMgrVtable);
    m.Put<std::uint32_t>(kMgr + bend::kMgrState, state);
    m.Put<std::uint8_t>(kMgr + bend::kMgrBend, bend_byte);
    m.Put<std::uint8_t>(kMgr + bend::kMgrBend + 1, depth_byte);
    m.Put<std::uint8_t>(kMgr + bend::kMgrReplay, replay);
    return m;
}

} // namespace

TEST_CASE("bend: the manager bytes as the game uses them, rest on a replayed note") {
    CHECK(BendOf(0x80, 0x80, 1, 0) == Bend{});
    CHECK(BendOf(0x80, 0x80, 1, 0).rest());
    CHECK(BendOf(255, 128, 1, 0) == Bend{127, 0});
    CHECK(BendOf(0, 128, 0xd, 0) == Bend{-128, 0});
    CHECK(BendOf(128, 255, 1, 0) == Bend{0, 127});
    CHECK(BendOf(128, 10, 1, 0) == Bend{0, 0});   // below 128: no vibrato (the game's depth <= 0)
    for (const std::uint32_t state : {5u, 6u, 8u, 12u}) CHECK(BendOf(255, 255, state, 0).rest());
    CHECK(BendOf(255, 255, 0xe, 0) == Bend{127, 127});  // state 0xe keeps the real bytes
    CHECK(BendOf(255, 255, 1, 1).rest());                // the replay flag byte
}

TEST_CASE("bend: the receiver's ratio is the game's formula for five byte pairs, 128/128 = 1.0") {
    constexpr float kHalfPi = 1.57079632679f;
    const auto game = [](std::uint8_t b, std::uint8_t v, float phase) {
        const float bend_v = (static_cast<float>(b) - 128.0f) / 128.0f;
        const float depth = (static_cast<float>(v) - 128.0f) / 128.0f;
        float r = std::exp2(bend_v / 6.0f);
        if (depth > 0.0f) r *= std::exp2(depth / 96.0f * std::sin(phase));
        return r;
    };
    const std::array<std::array<std::uint8_t, 2>, 5> pairs{{{128, 128}, {255, 128}, {0, 128}, {128, 255}, {64, 200}}};
    for (const auto& p : pairs) {
        for (const float phase : {0.0f, kHalfPi, 3.0f * kHalfPi}) {
            CHECK(BendRatio(BendOf(p[0], p[1], 1, 0), phase) == doctest::Approx(game(p[0], p[1], phase)).epsilon(1e-6));
        }
    }
    CHECK(BendRatio(Bend{}, kHalfPi) == 1.0f);
    CHECK(BendRatio(Bend{127, 0}, 0.0f) == doctest::Approx(1.1215).epsilon(1e-3));   // + 2 semitones (just under)
    CHECK(BendRatio(Bend{-128, 0}, 0.0f) == doctest::Approx(0.8909).epsilon(1e-3));  // - 2 semitones
    CHECK(VibratoStep(0.0f, 0.1f) == doctest::Approx(3.927f));
    CHECK(VibratoStep(6.0f, 0.1f) == doctest::Approx(6.0f + 3.927f - 6.2831853f).epsilon(1e-4));
}

TEST_CASE("bend: read from the game's own OcarinaMgr, nothing when the chain or its type is not the manager's") {
    FakeMemory m = GameWithMgr(200, 160);
    CHECK(ReadBend(m) == Bend{72, 32});
    FakeMemory replayed = GameWithMgr(200, 160, 6);
    CHECK(ReadBend(replayed) == Bend{});
    FakeMemory wrong = GameWithMgr(200, 160);
    wrong.Put<std::uint64_t>(kMgr, kMemBase + 0x1234);  // another object in slot 32
    CHECK_FALSE(ReadBend(wrong).has_value());
    FakeMemory short_list = GameWithMgr(200, 160);
    short_list.Put<std::int32_t>(kParts4 + bend::kPartsCount, 32);  // the update's own count check
    CHECK_FALSE(ReadBend(short_list).has_value());
    FakeMemory none(kMemBase);
    CHECK_FALSE(ReadBend(none).has_value());
    FakeMemory no_base(0);
    CHECK_FALSE(ReadBend(no_base).has_value());
}

TEST_CASE("bend sender: only on change, at most 15 a second, rest at note end, every note starts at rest") {
    BendSender s;
    CHECK_FALSE(s.Frame(true, Bend{}, 10).has_value());           // at rest: nothing
    CHECK(s.Frame(true, Bend{10, 0}, 20) == Bend{10, 0});
    CHECK_FALSE(s.Frame(true, Bend{10, 0}, 200).has_value());     // unchanged
    CHECK(s.Frame(true, Bend{11, 0}, 210) == Bend{11, 0});
    CHECK_FALSE(s.Frame(true, Bend{12, 0}, 210 + kBendEveryMs - 1).has_value());  // too soon: waits
    CHECK(s.Frame(true, Bend{13, 5}, 210 + kBendEveryMs) == Bend{13, 5});        // the newest then
    // A stick moving every frame for one second: at most 15 sent.
    int sent = 0;
    for (std::uint64_t t = 1000; t < 2000; t += 16) {
        if (s.Frame(true, Bend{static_cast<std::int8_t>(t % 100), 0}, t)) ++sent;
    }
    CHECK(sent <= static_cast<int>(kBendsPerSecond));
    CHECK(sent >= 13);
    // The note ends: rest at once (not held back by the rate), then nothing.
    CHECK(s.Frame(false, Bend{50, 0}, 2001) == Bend{});
    CHECK_FALSE(s.Frame(false, Bend{50, 0}, 2002).has_value());
    // Unreadable while sounding: taken as rest.
    CHECK(s.Frame(true, Bend{20, 0}, 3000) == Bend{20, 0});
    CHECK(s.Frame(true, std::nullopt, 3100) == Bend{});
    // A new note went: the others are at rest, so the same held bend is sent again.
    CHECK(s.Frame(true, Bend{20, 0}, 4000) == Bend{20, 0});
    s.NoteSent();
    CHECK(s.Frame(true, Bend{20, 0}, 4100) == Bend{20, 0});
}

TEST_CASE("bend sender in the frame: idle and no note read nothing, a held note's bend goes after its note") {
    ResetSender();
    constexpr std::uint64_t kU = 0x6000;
    int reads = 0;
    std::optional<Bend> held = Bend{40, 0};
    const std::function<std::optional<Bend>()> read = [&]() -> std::optional<Bend> {
        ++reads;
        return held;
    };
    // Solo / co-op idle (blocked: no session): nothing read, nothing sent, the whole time.
    for (std::uint64_t t = 0; t < 500; t += 16) CHECK(Step(std::string("DemoOcarina"), "s", true, t, read).bends.empty());
    // Playing with no note: nothing read.
    Step(std::string("DemoOcarina"), "s", false, 1000, read);
    CHECK(Step(std::string("DemoOcarina"), "s", false, 1016, read).bends.empty());
    CHECK(reads == 0);
    Caught("Ocarina_D", kU, false, 1020);
    auto out = Step(std::string("DemoOcarina"), "s", false, 1032, read);
    CHECK(out.notes == std::vector<std::uint8_t>{4});
    CHECK(out.bends == std::vector<Bend>{Bend{40, 0}});
    CHECK(reads == 1);
    CHECK(std::find(out.lines.begin(), out.lines.end(), "ocarina: bend first sent (bend 40 depth 0)") != out.lines.end());
    CHECK(Step(std::string("DemoOcarina"), "s", false, 1048, read).bends.empty());  // unchanged
    held = Bend{-20, 50};
    CHECK(Step(std::string("DemoOcarina"), "s", false, 1060, read).bends.empty());  // within 67 ms of the last
    CHECK(Step(std::string("DemoOcarina"), "s", false, 1100, read).bends == std::vector<Bend>{Bend{-20, 50}});
    // A new note with the stick still held: sent again after it (the others start each note at rest).
    Caught("Ocarina_E", kU, false, 1110);
    out = Step(std::string("DemoOcarina"), "s", false, 1180, read);
    CHECK(out.notes == std::vector<std::uint8_t>{6});
    CHECK(out.bends == std::vector<Bend>{Bend{-20, 50}});
    // Put away: note 0, then rest; nothing read any more.
    const int before = reads;
    out = Step(std::string("Wait"), "s", false, 1200, read);
    CHECK(out.notes == std::vector<std::uint8_t>{0});
    CHECK(out.bends == std::vector<Bend>{Bend{}});
    CHECK(Step(std::string("Wait"), "s", false, 1300, read).bends.empty());
    CHECK(reads == before);
    // A form (no Ocarina): the session closes, nothing is sent or read.
    Caught("Ocarina_D", kU, false, 1400);
    CHECK(Step(std::string("DemoOcarina"), "s", true, 1410, read).bends.empty());
    CHECK(reads == before);
    ResetSender();
}

TEST_CASE("bend on a puppet: the game's SetPitch on the note's voice each frame, back to 1 at rest, reset per note") {
    FakeGuest g = PuppetWithSound();
    Run run;
    snd::State st;
    snd::Wanted w{4, 1, 1000};
    REQUIRE(snd::Next(st, w, g, kBase, kActor, kBlock, 1100, "P1", run.say()).has_value());  // search
    snd::Finish(st, 1, "P1", run.say());
    REQUIRE(snd::Next(st, w, g, kBase, kActor, kBlock, 1110, "P1", run.say()).has_value());  // emit
    snd::Finish(st, 1, "P1", run.say());
    REQUIRE(st.sounding == 4);
    CHECK_FALSE(snd::Next(st, w, g, kBase, kActor, kBlock, 1120, "P1", run.say()).has_value());  // at rest: none
    // OCARINA_BEND: pitch and vibrato on the same note (its serial unchanged).
    w.pitch = 64;
    w.vibrato = 100;
    auto c = snd::Next(st, w, g, kBase, kActor, kBlock, 1140, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + bend::kSetPitch);
    CHECK(c->x[0] == kBlock + snd::block::kHandle);
    CHECK(c->s0 == doctest::Approx(BendRatio(Bend{64, 100}, 0.0f)));  // the first frame: phase 0
    snd::Finish(st, 0, "P1", run.say());
    CHECK(st.pitched);
    CHECK_FALSE(snd::Next(st, w, g, kBase, kActor, kBlock, 1141, "P1", run.say()).has_value());  // one a frame
    c = snd::Next(st, w, g, kBase, kActor, kBlock, 1173, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->s0 == doctest::Approx(BendRatio(Bend{64, 100}, VibratoStep(0.0f, 0.033f))));
    snd::Finish(st, 0, "P1", run.say());
    // Back to rest: one call with 1, then none.
    w.pitch = 0;
    w.vibrato = 0;
    c = snd::Next(st, w, g, kBase, kActor, kBlock, 1206, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->s0 == 1.0f);
    snd::Finish(st, 0, "P1", run.say());
    CHECK_FALSE(st.pitched);
    CHECK_FALSE(snd::Next(st, w, g, kBase, kActor, kBlock, 1240, "P1", run.say()).has_value());
    // Hidden (the director's rest call): only while bent.
    CHECK_FALSE(snd::PitchCall(st, 0, 0, kBase, kBlock, 1300).has_value());
    w.pitch = -30;
    REQUIRE(snd::Next(st, w, g, kBase, kActor, kBlock, 1340, "P1", run.say()).has_value());
    snd::Finish(st, 0, "P1", run.say());
    c = snd::PitchCall(st, 0, 0, kBase, kBlock, 1380);
    REQUIRE(c.has_value());
    CHECK(c->s0 == 1.0f);
    snd::Finish(st, 0, "P1", run.say());
    // The note let go: the kill, and nothing bent after it.
    w.pitch = -30;
    REQUIRE(snd::Next(st, w, g, kBase, kActor, kBlock, 1420, "P1", run.say()).has_value());  // bent again
    snd::Finish(st, 0, "P1", run.say());
    w = snd::Wanted{0, 2, 1500};  // OCARINA_NOTE 0: a new Wanted, at rest
    c = snd::Next(st, w, g, kBase, kActor, kBlock, 1510, "P1", run.say());
    REQUIRE(c.has_value());
    CHECK(c->function == kBase + snd::addr::kKill);
    snd::Finish(st, 0, "P1", run.say());
    CHECK_FALSE(st.pitched);
    CHECK_FALSE(snd::PitchCall(st, 50, 0, kBase, kBlock, 1600).has_value());  // nothing sounds: never
    // No main or block: never.
    snd::State fresh;
    fresh.sounding = 4;
    CHECK_FALSE(snd::PitchCall(fresh, 50, 0, 0, kBlock, 10).has_value());
    CHECK_FALSE(snd::PitchCall(fresh, 50, 0, kBase, 0, 10).has_value());
}
