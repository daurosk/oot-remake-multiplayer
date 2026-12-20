// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "coop/protocol/messages/player.hpp"
#include "coop_ocarina.h"
#include "coop_pose.h"

namespace {

// A fake game memory: our Link, the AS chain to the controller, two slots.
struct Memory {
    std::map<std::uint64_t, std::uint64_t> words;

    void Put(std::uint64_t at, std::uint64_t value) { words[at] = value; }
    void PutName(std::uint64_t at, const std::string& name) {
        std::string s = name;
        s.resize((s.size() / 8 + 1) * 8, '\0');
        for (std::size_t i = 0; i < s.size(); i += 8) {
            std::uint64_t w = 0;
            std::memcpy(&w, s.data() + i, 8);
            words[at + i] = w;
        }
    }
    CoopOcarina::OcarinaProbe::ReadWord Reader() const {
        return [this](std::uint64_t at) -> std::optional<std::uint64_t> {
            const auto it = words.find(at);
            return it == words.end() ? std::optional<std::uint64_t>(0) : std::optional<std::uint64_t>(it->second);
        };
    }
};

constexpr std::uint64_t kActor = 0x1000;
constexpr std::uint64_t kController = 0x5000;
constexpr std::uint64_t kSlot0 = 0x7000;
constexpr std::uint64_t kSlot1 = 0x8000;

Memory Link(const std::string& slot0, const std::string& slot1) {
    Memory m;
    m.Put(kActor + 0x270, 0x2000);
    m.Put(0x2000 + 0x40, 0x3000);
    m.Put(0x3000 + 0x18, 0x4000);
    m.Put(0x4000 + 0x18, kController);
    m.Put(kController + 0x18, 2);
    m.Put(kController + 0x20, 0x6000);
    m.Put(0x6000, kSlot0);
    m.Put(0x6000 + 0x48, kSlot1);
    m.Put(kSlot0 + 0x10, 0x9000);
    m.Put(kSlot1 + 0x10, 0x9100);
    m.PutName(0x9000, slot0);
    m.PutName(0x9100, slot1);
    return m;
}

bool Has(const std::vector<std::string>& lines, const std::string& part) {
    for (const auto& l : lines) {
        if (l.find(part) != std::string::npos) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("ocarina: note names are the game's SLink assets") {
    CHECK(CoopOcarina::NoteIndex("Ocarina_A") != 0);
    CHECK(CoopOcarina::NoteIndex("HighF") != 0);
    CHECK(CoopOcarina::NoteIndex("Ocarina_A") != CoopOcarina::NoteIndex("Ocarina_Asharp"));
    CHECK(CoopOcarina::NoteIndex("Ocarina_ZeldaLullaby") == 0);  // a song, not a note
    CHECK(CoopOcarina::NoteNames()[CoopOcarina::NoteIndex("Ocarina_Dsharp")] == "Dsharp");
}

TEST_CASE("ocarina: the probe says nothing until our Link plays the ocarina") {
    CoopOcarina::OcarinaProbe probe;
    Memory m = Link("Wait", "UpperWait");
    CHECK(probe.Look(m.Reader(), kActor, 100'000).empty());
    CHECK_FALSE(probe.Active());
    m.Put(kSlot1 + 0x30, 1);  // steps while not playing: not watched
    CHECK(probe.Look(m.Reader(), kActor, 200'000).empty());
}

TEST_CASE("ocarina: the probe logs the slots and the small words that step with each note") {
    CoopOcarina::OcarinaProbe probe;
    Memory m = Link("Ocarina", "Ocarina_Child_B_lp");
    auto lines = probe.Look(m.Reader(), kActor, 100'000);
    CHECK(probe.Active());
    CHECK(Has(lines, "plays the ocarina, 2 AS slots"));
    CHECK(Has(lines, "0=Ocarina 1=Ocarina_Child_B_lp"));
    // A note: a small word steps, the finger slot changes; a pointer-sized change is ignored.
    m.Put(kSlot1 + 0x30, 13);
    m.Put(kController + 0x100, 0x123456789);
    m.PutName(0x9100, "Ocarina_Child_A_lp");
    lines = probe.Look(m.Reader(), kActor, 200'000);
    CHECK(Has(lines, "1=Ocarina_Child_A_lp"));
    CHECK(Has(lines, "slot1+0x30:0>13"));
    CHECK_FALSE(Has(lines, "ctl+0x100"));
    // Too soon: the next look waits kEveryUs.
    m.Put(kSlot1 + 0x30, 14);
    CHECK(probe.Look(m.Reader(), kActor, 210'000).empty());
    CHECK(Has(probe.Look(m.Reader(), kActor, 300'000), "slot1+0x30:13>14"));
    // Put away.
    m.PutName(0x9000, "Wait");
    m.PutName(0x9100, "UpperWait");
    CHECK(Has(probe.Look(m.Reader(), kActor, 400'000), "ocarina put away"));
    CHECK_FALSE(probe.Active());
}

TEST_CASE("ocarina: a word that steps all the time is muted") {
    CoopOcarina::OcarinaProbe probe;
    Memory m = Link("Ocarina", "Ocarina_Child_B_lp");
    probe.Look(m.Reader(), kActor, 100'000);
    int seen = 0;
    for (int i = 1; i <= 60; ++i) {
        m.Put(kController + 0x40, static_cast<std::uint64_t>(i % 2));
        seen += Has(probe.Look(m.Reader(), kActor, 100'000 + 100'000ull * i), "ctl+0x40") ? 1 : 0;
    }
    CHECK(seen == CoopOcarina::OcarinaProbe::kNoisySteps);
}

namespace {

// Our Link with an EquipmentUser whose armor link 5 holds the Ocarina.
constexpr std::uint64_t kLink = 0x10000;
constexpr std::uint64_t kEu = 0x20000;
constexpr std::uint64_t kOcarina = 0x30000;
constexpr std::uint64_t kOcarinaParts = 0x38000;

Memory Belt() {
    using P = CoopOcarina::HoldProbe;
    Memory m;
    m.Put(kLink + P::kParts, 0x11000);
    m.Put(0x11000 + P::kPartsEquipment, kEu);
    for (std::uint32_t i = 0; i < P::kArmorLinkCount; ++i) {
        m.Put(kEu + P::kArmorLinks + P::kLinkStride * i + P::kLinkId, 0xffffffffu);
    }
    const std::uint64_t link5 = kEu + P::kArmorLinks + P::kLinkStride * 5;
    m.Put(link5 + P::kLinkId, 0x2f2);
    m.Put(link5 + P::kLinkHolder, 0x12000);
    m.Put(0x12000 + P::kHolderActor, kOcarina);
    m.Put(kOcarina + P::kActorName, 0x13000);
    m.PutName(0x13000, "Item_Ocarina_Fairy");
    m.Put(kOcarina + P::kParts, kOcarinaParts);
    m.Put(kOcarinaParts + 0x10, 0x39000);  // a component block (same heap)
    m.Put(kOcarinaParts + 0x18, 0x5);      // not a pointer
    return m;
}

} // namespace

TEST_CASE("ocarina hold probe: finds the Ocarina on the belt and its blocks") {
    CoopOcarina::HoldProbe probe;
    Memory m = Belt();
    const auto regions = probe.Regions(m.Reader(), kLink);
    REQUIRE(regions.size() == 4);
    CHECK(regions[0].base == kEu);
    CHECK(regions[1].base == kOcarina);
    CHECK(regions[2].base == kOcarinaParts);
    CHECK(regions[3].base == 0x39000);
    CHECK(regions[3].name == "ocaparts+0x10");
    m.PutName(0x13000, "Item_Ocarina_Fairy_Holder");  // only a holder: nothing
    CHECK(probe.Regions(m.Reader(), kLink).empty());
}

TEST_CASE("ocarina hold probe: logs the words that change while playing and come back") {
    CoopOcarina::HoldProbe probe;
    Memory m = Belt();
    CHECK(probe.Step(m.Reader(), kLink, false, 1'000'000).empty());
    auto lines = probe.Step(m.Reader(), kLink, true, 2'000'000);
    CHECK(Has(lines, "ocarina hold probe: playing; 4 regions"));
    m.Put(kEu + 0x500, 7);           // the bind: changes, comes back
    m.Put(0x39000 + 0x40, 0xabc);    // a counter: changes, stays
    lines = probe.Step(m.Reader(), kLink, true, 3'600'000);
    CHECK(Has(lines, "during"));
    CHECK(probe.Step(m.Reader(), kLink, false, 4'000'000).empty());
    m.Put(kEu + 0x500, 0);
    CHECK(probe.Step(m.Reader(), kLink, false, 4'500'000).empty());  // settling
    lines = probe.Step(m.Reader(), kLink, false, 5'600'000);
    CHECK(Has(lines, "eu 0x20000+0x500: 0x0 > 0x7"));
    CHECK_FALSE(Has(lines, "0x39000+0x40"));
    CHECK(Has(lines, "1 words changed"));
    CHECK(probe.Step(m.Reader(), kLink, true, 9'000'000).empty());  // once per session
}

namespace {

// The puppet's Ocarina (Belt() above) with its model bind on the belt, as A's
// own Ocarina was in run 20261111-192211.
constexpr std::uint64_t kBind = 0x3a000;
constexpr std::uint64_t kBeltWord = 0x2101330000;
constexpr std::uint64_t kBeltMatrix0 = 0xbf4c04abbf1522e0;

Memory Puppet() {
    using B = CoopOcarina::HandBind;
    Memory m = Belt();
    m.Put(kOcarinaParts, kBind);
    m.Put(kBind + B::kBindBone, kBeltWord);
    m.Put(kBind + B::kBindMatrix, kBeltMatrix0);
    m.Put(kBind + B::kBindMatrix + 8, 0x3cf5c28fbe23822c);
    m.Put(kBind + B::kBindName, B::kBeltName);
    return m;
}

CoopOcarina::HandBind::WriteWord Writer(Memory& m) {
    return [&m](std::uint64_t at, std::uint64_t w) {
        m.words[at] = w;
        return true;
    };
}

} // namespace

TEST_CASE("ocarina hand: an Ocarina animation is playing, others are not") {
    using B = CoopOcarina::HandBind;
    CHECK(B::Playing("Ocarina_Child_StartWait"));
    CHECK(B::Playing("DemoOcarina"));
    CHECK_FALSE(B::Playing("Wait"));
    CHECK_FALSE(B::Playing(""));
}

TEST_CASE("ocarina hand: finds the Ocarina's bind, never the holder's") {
    using B = CoopOcarina::HandBind;
    Memory m = Puppet();
    CHECK(B::Find(m.Reader(), kLink) == kBind);
    m.PutName(0x13000, "Item_Ocarina_Fairy_Holder");
    CHECK(B::Find(m.Reader(), kLink) == 0);
}

TEST_CASE("ocarina hand: to the hand while playing, back on the belt after") {
    using B = CoopOcarina::HandBind;
    B hand;
    Memory m = Puppet();
    CHECK(hand.Step(m.Reader(), Writer(m), kLink, false).empty());
    CHECK(m.words[kBind + B::kBindBone] == kBeltWord);
    CHECK(hand.Step(m.Reader(), Writer(m), kLink, true) == "ocarina to the hand");
    CHECK(m.words[kBind + B::kBindBone] == 0x2100440000);
    CHECK(m.words[kBind + B::kBindMatrix] == 0x3f800000);
    CHECK(m.words[kBind + B::kBindMatrix + 0x10] == 0x3f80000000000000);
    CHECK(m.words[kBind + B::kBindMatrix + 0x28] == 0x3f800000);
    // The game puts the belt back: written again, no new log line.
    m.Put(kBind + B::kBindBone, kBeltWord);
    CHECK(hand.Step(m.Reader(), Writer(m), kLink, true).empty());
    CHECK(m.words[kBind + B::kBindBone] == 0x2100440000);
    CHECK(hand.Step(m.Reader(), Writer(m), kLink, false) == "ocarina back on the belt");
    CHECK(m.words[kBind + B::kBindBone] == kBeltWord);
    CHECK(m.words[kBind + B::kBindMatrix] == kBeltMatrix0);
    CHECK(m.words[kBind + B::kBindName] == B::kBeltName);  // the name is never written
    CHECK_FALSE(hand.Held());
}

TEST_CASE("ocarina hand: an adult's Ocarina goes to the adult's own hand bone") {
    using B = CoopOcarina::HandBind;
    CHECK(B::HandFor(0x133) == 0x44);
    CHECK(B::HandFor(0x145) == 0x42);
    CHECK(B::HandFor(0x44) == 0);
    B hand;
    Memory m = Puppet();
    m.Put(kBind + B::kBindBone, 0x2101450000);  // the adult's Pod_B
    CHECK(hand.Step(m.Reader(), Writer(m), kLink, true) == "ocarina to the hand");
    CHECK(m.words[kBind + B::kBindBone] == 0x2100420000);
    CHECK(hand.Step(m.Reader(), Writer(m), kLink, false) == "ocarina back on the belt");
    CHECK(m.words[kBind + B::kBindBone] == 0x2101450000);
    CHECK_FALSE(hand.Held());
}

TEST_CASE("ocarina hand: an unknown bind (another layout) is left alone") {
    using B = CoopOcarina::HandBind;
    B hand;
    Memory m = Puppet();
    m.Put(kBind + B::kBindBone, 0x2100990000);  // neither skeleton's belt bone
    const std::string line = hand.Step(m.Reader(), Writer(m), kLink, true);
    CHECK(line.find("ocarina not moved") == 0);
    CHECK(m.words[kBind + B::kBindBone] == 0x2100990000);
    CHECK(hand.Step(m.Reader(), Writer(m), kLink, true).empty());  // said once
    CHECK_FALSE(hand.Held());
}

TEST_CASE("ocarina hand: a new puppet actor drops the old bind without writing it") {
    using B = CoopOcarina::HandBind;
    B hand;
    Memory m = Puppet();
    CHECK(hand.Step(m.Reader(), Writer(m), kLink, true) == "ocarina to the hand");
    const auto before = m.words;
    CHECK(hand.Step(m.Reader(), Writer(m), 0x99000, false).empty());
    CHECK(m.words == before);
    CHECK_FALSE(hand.Held());
}

TEST_CASE("ocarina hand: a new Ocarina block at the same puppet address is not written") {
    using B = CoopOcarina::HandBind;
    B hand;
    Memory m = Puppet();
    CHECK(hand.Step(m.Reader(), Writer(m), kLink, true) == "ocarina to the hand");
    // Re-made at the same address (equip refresh, reload): its Ocarina has a new bind block.
    constexpr std::uint64_t kNewBind = 0x3b000;
    m.Put(kOcarinaParts, kNewBind);
    m.Put(kNewBind + B::kBindBone, kBeltWord);
    m.Put(kNewBind + B::kBindName, B::kBeltName);
    m.Put(kBind + B::kBindBone, 0x1234);  // the old, freed block: must stay as it is
    CHECK(hand.Step(m.Reader(), Writer(m), kLink, true) == "ocarina changed while held; let go");
    CHECK(m.words[kBind + B::kBindBone] == 0x1234);
    CHECK(m.words[kNewBind + B::kBindBone] == kBeltWord);
    CHECK_FALSE(hand.Held());
    // Still playing: the new block is taken from the belt like the first.
    CHECK(hand.Step(m.Reader(), Writer(m), kLink, true) == "ocarina to the hand");  // held again
    CHECK(m.words[kNewBind + B::kBindBone] == 0x2100440000);
    CHECK(m.words[kBind + B::kBindBone] == 0x1234);
    // A reset (puppet gone or made again) forgets the block without writing.
    hand = {};
    const auto before = m.words;
    CHECK(hand.Step(m.Reader(), Writer(m), kLink, false).empty());
    CHECK(m.words == before);
}

TEST_CASE("ocarina look: the bone groups come from the skeleton's names and parents") {
    // 0 Root, 1 Spine, 2 Arm_R, 3 Hand_R, 4 Weapon_R, 5 Item_R (below the weapon bone), 6 Thumb, 7 Thumb_Tip,
    // 8 Index, 9 Head, 10 Face_Root, 11 Mouth_Root, 12 Lip (below the mouth), 13 Eyelid_L, 14 Hair.
    const std::vector<std::string> names{"Root",  "Spine", "Arm_R", "Hand_R",    "Weapon_R",   "Item_R", "Thumb", "Thumb_Tip",
                                         "Index", "Head",  "Face_Root", "Mouth_Root", "Lip", "Eyelid_L", "Hair"};
    const std::vector<int> parents{-1, 0, 1, 2, 3, 4, 3, 6, 3, 1, 9, 10, 11, 9, 9};
    const auto g = CoopOcarina::GroupBones(names, parents);
    using CoopOcarina::kGroupFace, CoopOcarina::kGroupFinger, CoopOcarina::kGroupHand;
    REQUIRE(g.kind.size() == names.size());
    CHECK(g.hand == 5);  // Weapon_R and every bone above it
    for (const int k : {0, 1, 2, 3, 4}) CHECK(g.kind[k] == kGroupHand);
    CHECK(g.kind[5] == 0);  // the weapon's own branch is no finger
    CHECK(g.finger == 3);
    for (const int k : {6, 7, 8}) CHECK(g.kind[k] == kGroupFinger);
    CHECK(g.face == 4);
    for (const int k : {10, 11, 12, 13}) CHECK(g.kind[k] == kGroupFace);
    CHECK(g.kind[9] == 0);
    CHECK(g.kind[14] == 0);
    // No Weapon_R (a skeleton of another shape): no hand chain, no fingers; a parent out of order is none.
    const auto none = CoopOcarina::GroupBones({"Root", "Face_Root", "Jaw"}, {-1, 5, 1});
    CHECK(none.hand == 0);
    CHECK(none.finger == 0);
    CHECK(none.face == 2);
}

TEST_CASE("ocarina look: the line text") {
    CoopOcarina::LookFacts f;
    f.hand = "to the hand";
    f.armor8 = "Item_Ocarina_Fairy";
    f.slot4 = "Ocarina_Child_Face";
    f.slot5 = "";
    f.named = true;
    f.bones = 61;
    f.hand_chain = 9;
    f.finger = 0;
    f.face = 3;
    f.hand_total = 12;
    f.finger_total = 15;
    f.face_total = 20;
    CHECK(CoopOcarina::LookText(2, f) ==
          "P2 ocarina look: hand to the hand, armor8 'Item_Ocarina_Fairy', slot4 'Ocarina_Child_Face' slot5 '', pose "
          "bones this second 61 (hand chain 9, finger 0, face 3); the skeleton has hand chain 12, finger 15, face 20");
    f.named = false;
    f.hand = "not moved: bind 0x0 bone 0x0 name 0x0";
    CHECK(CoopOcarina::LookText(1, f) ==
          "P1 ocarina look: hand not moved: bind 0x0 bone 0x0 name 0x0, armor8 'Item_Ocarina_Fairy', slot4 "
          "'Ocarina_Child_Face' slot5 '', pose bones this second 61 (the skeleton's bone names were not read: no groups)");
}

TEST_CASE("ocarina look: once per session, 1.5 s into the play, again after 12 s without playing") {
    using L = CoopOcarina::LookLine;
    L l;
    CHECK_FALSE(l.Due(false, 0));
    CHECK_FALSE(l.Due(true, 1000));
    CHECK_FALSE(l.Due(true, 1000 + L::kAfterMs - 1));
    CHECK(l.Due(true, 1000 + L::kAfterMs));
    CHECK_FALSE(l.Due(true, 4000));  // once
    CHECK_FALSE(l.Due(false, 5000));
    CHECK_FALSE(l.Due(true, 6000));  // the same session (a second song inside the tail)
    CHECK_FALSE(l.Due(true, 9000));
    CHECK_FALSE(l.Due(false, 9100));
    CHECK_FALSE(l.Due(false, 9000 + L::kQuietMs));  // the session ends
    CHECK_FALSE(l.Due(true, 30000));
    CHECK(l.Due(true, 30000 + L::kAfterMs));
    // The hand field: held, the bind's refusal, or none tried.
    L h;
    CHECK(h.HandText(true) == "to the hand");
    CHECK(h.HandText(false) == "not moved: no Ocarina bind found on the puppet");
    h.Hand("ocarina back on the belt");
    CHECK(h.HandText(false) == "not moved: no Ocarina bind found on the puppet");
    h.Hand("ocarina not moved: bind 0x3a000 bone 0x2101330000 name 0x0");
    CHECK(h.HandText(false) == "not moved: bind 0x3a000 bone 0x2101330000 name 0x0");
}

TEST_CASE("ocarina look: the armor link's actor and the AS slots' commands are read") {
    const Memory p = Puppet();
    std::vector<std::string> worn;
    for (std::uint32_t i = 0; i < CoopOcarina::HoldProbe::kArmorLinkCount; ++i) {
        const auto name = CoopOcarina::ArmorLinkName(p.Reader(), kLink, i);
        if (!name.empty()) worn.push_back(name);
    }
    CHECK(std::find(worn.begin(), worn.end(), "Item_Ocarina_Fairy") != worn.end());
    CHECK(CoopOcarina::ArmorLinkName(p.Reader(), kLink, CoopOcarina::HoldProbe::kArmorLinkCount).empty());
    CHECK(CoopOcarina::ArmorLinkName(p.Reader(), 0, 8).empty());
    const Memory m = Link("Ocarina_Child_A_lp", "Wait");
    CHECK(CoopOcarina::AsSlotCommands(m.Reader(), kActor) == std::vector<std::string>{"Ocarina_Child_A_lp", "Wait"});
    CHECK(CoopOcarina::AsSlotCommands(Memory{}.Reader(), kActor).empty());
}

TEST_CASE("ocarina look: the bones a player's poses carried in the last second") {
    CoopPose::ResetForTests();
    coop::protocol::PlayerPose m;
    m.player_number = 2;
    m.skeleton = 0x1234;
    for (const std::uint16_t b : {7, 3, 40}) {
        m.bones.push_back(coop::protocol::PoseBone{b, 0, std::uint32_t{0xDFF7FDFFu}, std::nullopt,
                                                   std::nullopt});
    }
    CoopPose::Receive(m, 1000);
    m.bones.resize(1);
    m.bones[0].bone = 9;
    CoopPose::Receive(m, 1800);
    CHECK(CoopPose::BonesHeard(2, 0x1234, 0) == std::vector<std::uint16_t>{3, 7, 9, 40});
    CHECK(CoopPose::BonesHeard(2, 0x1234, 1500) == std::vector<std::uint16_t>{9});
    CHECK(CoopPose::BonesHeard(2, 0x9999, 0).empty());  // another skeleton
    CHECK(CoopPose::BonesHeard(3, 0x1234, 0).empty());  // another player
    CoopPose::ResetForTests();
    CHECK(CoopPose::BonesHeard(2, 0x1234, 0).empty());
}


// fix-ocarina-puppet-upside-down-0143: the facts that tell the two causes of a turned Ocarina apart.
TEST_CASE("ocarina hand facts: the bind as text, identity or the offset's floats") {
    using B = CoopOcarina::HandBind;
    B hand;
    Memory m = Puppet();
    CHECK(CoopOcarina::BindText(m.Reader(), 0).empty());
    CHECK(CoopOcarina::BindBone(m.Reader(), kBind) == std::optional<std::uint16_t>(0x133));
    CHECK(CoopOcarina::BindText(m.Reader(), kBind).starts_with("bind bone 0x133, offset ("));
    REQUIRE(hand.Step(m.Reader(), Writer(m), kLink, true) == "ocarina to the hand");
    CHECK(CoopOcarina::BindText(m.Reader(), kBind) == "bind bone 0x44, offset identity");
}

TEST_CASE("ocarina hand facts: the turn between two rotations, either sign") {
    const std::array<float, 4> id{0, 0, 0, 1};
    const float h = 0.70710678f;
    CHECK(CoopOcarina::TurnDegrees(id, id) == doctest::Approx(0.0f).epsilon(0.001));
    CHECK(CoopOcarina::TurnDegrees(id, {0, 0, 0, -1}) == doctest::Approx(0.0f).epsilon(0.001));
    CHECK(CoopOcarina::TurnDegrees(id, {h, 0, 0, h}) == doctest::Approx(90.0f).epsilon(0.001));
    CHECK(CoopOcarina::TurnDegrees(id, {1, 0, 0, 0}) == doctest::Approx(180.0f).epsilon(0.001));
    CHECK(CoopOcarina::HandBoneText("Weapon_R", id, std::array<float, 4>{1, 0, 0, 0}) ==
          "'Weapon_R' shown (0.000, 0.000, 0.000, 1.000), heard (1.000, 0.000, 0.000, 0.000), apart 180.0 deg");
    CHECK(CoopOcarina::HandBoneText("Weapon_R", std::nullopt, id) ==
          "'Weapon_R' shown not read, heard (0.000, 0.000, 0.000, 1.000)");
}

TEST_CASE("ocarina hand facts: the look line carries the hand bone when read") {
    CoopOcarina::LookFacts f;
    f.hand = "to the hand";
    f.named = true;
    CHECK(CoopOcarina::LookText(2, f).find("hand bone") == std::string::npos);
    f.hand_bone = "'Weapon_R' shown x";
    CHECK(CoopOcarina::LookText(2, f).ends_with("; hand bone 'Weapon_R' shown x"));
}

TEST_CASE("ocarina hand facts: our own line once per Ocarina in hand, after kAfterMs") {
    using B = CoopOcarina::HandBind;
    Memory m = Puppet();
    CHECK(CoopOcarina::OwnHand::InHand(m.Reader(), 0) == std::nullopt);
    CHECK(CoopOcarina::OwnHand::InHand(m.Reader(), kBind) == std::optional<bool>(false));
    m.Put(kBind + B::kBindName, 0x7061655700000100);  // 0x100, "Weap": what the game writes there while it plays
    CHECK(CoopOcarina::OwnHand::InHand(m.Reader(), kBind) == std::optional<bool>(true));
    CoopOcarina::OwnHand own;
    CHECK_FALSE(own.Due(false, 1000));
    CHECK_FALSE(own.Due(true, 1000));
    CHECK_FALSE(own.Due(true, 1000 + CoopOcarina::OwnHand::kAfterMs - 1));
    CHECK(own.Due(true, 1000 + CoopOcarina::OwnHand::kAfterMs));
    CHECK_FALSE(own.Due(true, 9000));  // once per hand session
    CHECK_FALSE(own.Due(false, 9100));  // back on the belt
    CHECK_FALSE(own.Due(true, 9200));
    CHECK(own.Due(true, 9200 + CoopOcarina::OwnHand::kAfterMs));
}
