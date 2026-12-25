// SPDX-License-Identifier: GPL-3.0-or-later
// larvae-targets-2: lichii/hook/coop_target_hold.h, the game's own choice of another player refused for a shared helper.
#include <doctest/doctest.h>

#include <array>
#include <cstring>
#include <map>
#include <vector>

#include "coop_boss_aim.h"
#include "coop_fresh.h"
#include "coop_target_hold.h"

namespace {
using CoopTargetHold::Entry;
using CoopTargetHold::Table;
constexpr std::uint64_t kSlotA = 0x1000, kSlotB = 0x2000, kLink = 0x10, kP2 = 0x20, kBomb = 0x30, kT = 1'000'000;
const std::vector<std::uint64_t> kPlayers{kLink, kP2};

// A game with one slot: the AI writes `chosen` into it, unless refused. Returns what the slot holds afterwards.
std::uint64_t Write(Table& t, std::uint64_t slot, std::uint64_t& held, std::uint64_t chosen, std::uint64_t now) {
    if (!t.Refuse(slot, chosen, now, 0x838570, [&] { return held; })) held = chosen;
    return held;
}
}  // namespace

TEST_CASE("target hold: larvae-targets: the AI's choice of the nearest Link does not take a helper off its player") {
    Table t;
    t.SetOn(true);
    t.Update(std::vector<Entry>{{kSlotA, kP2}}, kPlayers, kT);
    std::uint64_t held = kP2;
    for (int i = 0; i < 60; ++i) CHECK(Write(t, kSlotA, held, kLink, kT + 1) == kP2);
    CHECK(t.Refused() == 60);
    CHECK(t.LastCaller() == 0x838570);
    // Not a player (the bomb a baby eats), the same player again, another slot: as shipped.
    CHECK_FALSE(t.Refuse(kSlotA, kP2, kT, 0, [&] { return kP2; }));
    CHECK_FALSE(t.Refuse(kSlotB, kLink, kT, 0, [&] { return kP2; }));
    CHECK(Write(t, kSlotA, held, kBomb, kT) == kBomb);
    // The slot does not hold our player (not set yet, or their body is gone): the game's choice goes in.
    CHECK(Write(t, kSlotA, held, kLink, kT) == kLink);
    held = 0;
    CHECK(Write(t, kSlotA, held, kLink, kT) == kLink);
}

namespace {
struct Memory {
    std::map<std::uint64_t, std::uint64_t> words;
    bool operator()(std::uint64_t at, void* out, std::size_t size) const {
        const auto w = words.find(at);
        if (w == words.end()) return false;
        std::memcpy(out, &w->second, size);
        return true;
    }
};
}  // namespace

// Run NEXT268: asked 3202 times, refused never: the perceived object's address was taken for the actor's.
TEST_CASE("target hold: larvae-targets: the actor of a choice is the one the perceived object links to") {
    constexpr std::uint64_t kData = 0x5000, kObject = 0x6000, kRecord = 0x7000;
    Memory m{{{kData + 0xd0, kObject}, {kObject + 0x210, kRecord}, {kObject + 0x218, 0x956},
              {kRecord + 0x40, kLink}, {kRecord + 0x48, 0x956}}};
    CHECK(CoopTargetHold::ChosenActor(kData, m) == kLink);
    Table t;
    t.SetOn(true);
    t.Update(std::vector<Entry>{{kSlotA, kP2}}, kPlayers, kT);
    CHECK(t.Refuse(kSlotA, CoopTargetHold::ChosenActor(kData, m), kT, 0, [] { return kP2; }));
    CHECK_FALSE(t.Refuse(kSlotA, kObject, kT, 0, [] { return kP2; }));  // (what the run did)
    CHECK(t.NoPlayer() == 1);
    CHECK_FALSE(t.Refuse(kSlotA, kLink, kT, 0, [] { return kBomb; }));
    CHECK(t.NotOurs() == 1);
    m.words[kRecord + 0x48] = 0x957;  // its actor is gone
    CHECK(CoopTargetHold::ChosenActor(kData, m) == 0);
    m.words[kObject + 0x218] = 0xffffffff;  // names none
    CHECK(CoopTargetHold::ChosenActor(kData, m) == 0);
    m.words[kData + 0xd0] = 0;
    CHECK(CoopTargetHold::ChosenActor(kData, m) == 0);
    CHECK(CoopTargetHold::ChosenActor(0x9000, m) == 0);
}

TEST_CASE("target hold: larvae-targets: the hold ends with the share, the player, the co-op game and the steering") {
    Table t;
    t.SetOn(true);
    const std::vector<Entry> mine{{kSlotA, kP2}, {kSlotB, kLink}};
    std::uint64_t held = kP2;
    // The share moves the helper to our Link (P2 hit nothing, went down, away or out): P2 is held no more.
    t.Update(mine, kPlayers, kT);
    t.Update(std::vector<Entry>{{kSlotA, kLink}, {kSlotB, kLink}}, kPlayers, kT);
    CHECK(Write(t, kSlotA, held, kLink, kT) == kLink);
    CHECK(Write(t, kSlotA, held, kP2, kT) == kLink);  // (and our Link is held now)
    // Nobody to give: the helper is not handed in; the other one still is.
    t.Update(std::vector<Entry>{{kSlotB, kLink}}, kPlayers, kT);
    CHECK(Write(t, kSlotA, held, kP2, kT) == kP2);
    CHECK(t.Refuse(kSlotB, kP2, kT, 0, [] { return kLink; }));
    // The game stood still for 14 s (the test bridge, a hitch): held on in its next frame.
    CHECK(t.Refuse(kSlotB, kP2, kT + 14'000'000, 0, [] { return kLink; }));
    // The steering stopped while the game went on: over by itself.
    for (std::uint64_t i = 0; i < CoopFresh::kWalkPresents; ++i) CoopFresh::Present();
    CHECK(t.Refuse(kSlotB, kP2, kT + CoopTargetHold::kValidUs - 1, 0, [] { return kLink; }));
    CHECK_FALSE(t.Refuse(kSlotB, kP2, kT + CoopTargetHold::kValidUs + 1, 0, [] { return kLink; }));
    // Alone or forgotten: nothing held, the slot is not even read.
    t.Update(mine, kPlayers, kT);
    t.Clear();
    CHECK(t.Count() == 0);
    CHECK_FALSE(t.Refuse(kSlotA, kLink, kT, 0, [] { FAIL("read"); return kP2; }));
    // Switched off, or a game without the wrap.
    t.Update(mine, kPlayers, kT);
    t.SetOn(false);
    CHECK_FALSE(t.Refuse(kSlotA, kLink, kT, 0, [] { return kP2; }));
    CHECK_FALSE(Table{}.On());
}

namespace {
// The gate and the table together, as CoopBoss::Steer runs them: one helper, its AI's slot, 60 frames a second.
struct Helper {
    using V = CoopBossAim::TargetGate::Verdict;
    Table table;
    CoopBossAim::TargetGate gate;
    std::uint64_t slot = 0, now = kT;
    int sets = 0;
    Helper() { table.SetOn(true); }
    void Ai(std::uint64_t chosen) { Write(table, kSlotA, slot, chosen, now); }
    void Frame(std::uint64_t want, bool attacking = false) {
        now += 16'666;
        table.Update(std::vector<Entry>{{kSlotA, want}}, kPlayers, now);
        CoopBossAim::TargetGate::Frame f;
        f.want = want;
        f.current = slot;
        f.attacking = attacking;
        f.held = table.On();
        f.other = slot != 0 && slot != kLink && slot != kP2;
        const V v = gate.Judge(1, now, f);
        if (slot == 0 || (v != V::set && v != V::reassert)) return;  // (want_set: only while the AI goes at an actor)
        gate.Did(1, want, now);
        slot = want;
        ++sets;
    }
};
}  // namespace

TEST_CASE("target hold: larvae-targets: an AI that empties its slot and chooses again every second gets our player") {
    Helper h;
    for (int second = 0; second < 10; ++second) {
        h.slot = 0;
        for (int f = 0; f < 5; ++f) h.Frame(kP2);
        h.Ai(kLink);
        h.Frame(kP2);
        h.Frame(kP2);
        CHECK(h.slot == kP2);  // in within two frames, and kept against the AI's next choices
        for (int f = 0; f < 53; ++f) {
            h.Ai(kLink);
            h.Frame(kP2);
            CHECK(h.slot == kP2);
        }
    }
    CHECK(h.sets == 10);  // one for each time the AI emptied it
}

TEST_CASE("target hold: larvae-targets: not in its attack, our own changes 4 s apart, a bomb left alone") {
    Helper h;
    h.Ai(kLink);
    for (int f = 0; f < 60; ++f) h.Frame(kP2, true);
    CHECK(h.slot == kLink);
    h.Frame(kP2);
    CHECK(h.slot == kP2);
    // The share moves it to our Link: 4 s after our last Set, as before.
    for (int f = 0; f < 200; ++f) h.Frame(kLink);
    CHECK(h.slot == kP2);
    for (int f = 0; f < 60; ++f) h.Frame(kLink);
    CHECK(h.slot == kLink);
    h.Ai(kBomb);
    for (int f = 0; f < 600; ++f) h.Frame(kLink);
    CHECK(h.slot == kBomb);
}

namespace {
// Guest memory by the byte: the perceive lists, a Target slot and the search's outputs.
struct Bytes {
    std::map<std::uint64_t, std::uint8_t> at;
    template <class T>
    void Put(std::uint64_t a, T v) {
        std::array<std::uint8_t, sizeof(T)> b{};
        std::memcpy(b.data(), &v, sizeof v);
        for (std::size_t i = 0; i < b.size(); ++i) at[a + i] = b[i];
    }
    template <class T>
    T Get(std::uint64_t a) const {
        T v{};
        CHECK(Read(a, &v, sizeof v));
        return v;
    }
    bool Read(std::uint64_t a, void* out, std::size_t n) const {
        for (std::size_t i = 0; i < n; ++i) {
            const auto b = at.find(a + i);
            if (b == at.end()) return false;
            static_cast<std::uint8_t*>(out)[i] = b->second;
        }
        return true;
    }
    bool Write(std::uint64_t a, const void* in, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) at[a + i] = static_cast<const std::uint8_t*>(in)[i];
        return true;
    }
};
}  // namespace

// Run NEXT304 steps 1 and 5: the AI empties its slot, chooses the nearest Link again, and its outputs name that Link.
TEST_CASE("target hold: larvae-targets: a choice of another player is answered with ours, also into an emptied slot") {
    constexpr std::uint64_t kEnemy = 0x100000, kTable = 0x110000, kPerception = 0x120000, kList = 0x130000, kArray = 0x140000;
    constexpr std::uint64_t kOut = 0x150000, kTurn = 0x151000;
    Bytes m;
    const auto read = [&m](std::uint64_t a, void* o, std::size_t n) { return m.Read(a, o, n); };
    const auto write = [&m](std::uint64_t a, const void* i, std::size_t n) { return m.Write(a, i, n); };
    m.Put(kEnemy + 0x270, kTable);
    m.Put(kTable + 0x330, kPerception);
    m.Put(kPerception + 0x40, kList);  // sense 0; the others do not read
    m.Put(kList + 0x48, std::uint32_t{1});
    m.Put(kList + 0x50 + 0x20 + 8, kArray);
    const auto perceive = [&](int i, std::uint64_t actor, std::uint32_t id) {
        const std::uint64_t data = 0x200000 + 0x10000ull * static_cast<std::uint64_t>(i), object = data + 0x1000, record = data + 0x2000;
        m.Put(kArray + 8 * static_cast<std::uint64_t>(i), data);
        m.Put(data, std::uint8_t{2});
        for (int f = 0; f < 12; ++f) m.Put(data + 0x28 + 4 * static_cast<std::uint64_t>(f), static_cast<float>(100 * i + f));
        m.Put(data + 0xd0, object);
        m.Put(object + 0x10, id);
        m.Put(object + 0x210, record);
        m.Put(object + 0x218, std::uint32_t{7});
        m.Put(record + 0x40, actor);
        m.Put(record + 0x48, std::uint32_t{7});
        return data;
    };
    const std::uint64_t link = perceive(0, kLink, 11), p2 = perceive(1, kP2, 22);
    m.Put(kList + 0x50 + 0x20, std::int32_t{2});
    CHECK(CoopTargetHold::PerceivedData(kEnemy, 0, kP2, read) == p2);
    CHECK(CoopTargetHold::PerceivedData(kEnemy, 9, kLink, read) == link);  // (a number past the senses: sense 0)

    Table t;
    t.SetOn(true);
    t.Update(std::vector<Entry>{{kSlotA, kP2, kEnemy}}, kPlayers, kT);
    using CoopTargetHold::Answer;
    const auto ask = [&](std::uint64_t chosen, std::uint64_t held, std::uint64_t* data) {
        return t.Ask(kSlotA, chosen, kT, 0x838570, [held] { return held; },
                     [&](std::uint64_t enemy, std::uint64_t want) { return CoopTargetHold::PerceivedData(enemy, 0, want, read); },
                     data);
    };
    for (const std::uint64_t held : {std::uint64_t{0}, kP2, kLink}) {
        std::uint64_t data = 0;
        CHECK(ask(kLink, held, &data) == Answer::ours);
        CHECK(data == p2);
    }
    CHECK(t.Answered() == 3);
    CHECK(t.Empty() == 1);
    std::uint64_t none = 0;
    CHECK(ask(kP2, 0, &none) == Answer::run);
    CHECK(ask(kBomb, kP2, &none) == Answer::run);

    // The outputs: only those that hold the choice, then all of our player's.
    m.Put(kSlotA + 0xd0, std::uint32_t{22});
    m.Put(kOut + 0x10, kTurn);
    m.Put(kOut + 0x18, std::uint64_t{0x999});
    CHECK_FALSE(CoopTargetHold::AnswerOutputs(kOut, kSlotA, link, p2, read, write));
    m.Put(kOut + 0x18, link);
    REQUIRE(CoopTargetHold::AnswerOutputs(kOut, kSlotA, link, p2, read, write));
    CHECK(m.Get<float>(kOut) == 103.0f);
    CHECK(m.Get<float>(kOut + 4) == 107.0f);
    CHECK(m.Get<float>(kOut + 8) == 111.0f);
    CHECK(m.Get<float>(kTurn + 12) == 104.0f);
    CHECK(m.Get<std::uint64_t>(kOut + 0x18) == p2);
    CHECK(m.Get<std::uint8_t>(kOut + 0x20) == 1);

    // A slot the game cleared perceives nobody (-1): P2 chosen next is not "the same".
    m.Put(kSlotA + 0xd0, 0xffffffffu);
    m.Put(kOut + 0x18, link);
    REQUIRE(CoopTargetHold::AnswerOutputs(kOut, kSlotA, link, p2, read, write));
    CHECK(m.Get<std::uint8_t>(kOut + 0x20) == 0);

    // P2 leaves (not perceived): as before, refused while the slot holds them, else let through. Back again: answered.
    m.Put(kList + 0x50 + 0x20, std::int32_t{1});
    CHECK(ask(kLink, kP2, &none) == Answer::skip);
    CHECK(ask(kLink, 0, &none) == Answer::run);
    m.Put(kList + 0x50 + 0x20, std::int32_t{2});
    CHECK(ask(kLink, 0, &none) == Answer::ours);
}
