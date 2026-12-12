// Tests for the design-drop-owner-roll-0142 phase 0 log-only probe (lichii/hook/coop_drop_probe.h).
#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <map>
#include <string>

#include "coop_drop_probe.h"

namespace {

constexpr std::uint64_t kMain = 0x8000000;

struct Memory {
    std::map<std::uint64_t, std::uint8_t> bytes;
    void Put(std::uint64_t at, const void* v, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) bytes[at + i] = static_cast<const std::uint8_t*>(v)[i];
    }
    void Word(std::uint64_t at, std::uint64_t v) { Put(at, &v, 8); }
    void Text(std::uint64_t at, const std::string& s) { Put(at, s.c_str(), s.size() + 1); }
    void Actor(std::uint64_t actor, std::uint64_t name_at, const std::string& name, std::uint32_t state, float x) {
        Word(actor + CoopDropProbe::addr::kActorName, name_at);
        Text(name_at, name);
        Put(actor + CoopDropProbe::addr::kActorState, &state, 4);
        const float p[3] = {x, 0.f, 0.f};
        Put(actor + CoopDropProbe::addr::kActorPosition, p, sizeof p);
    }
    CoopDropProbe::Reader Reader() const {
        // (a short read is still a read: names are read 79 bytes at a time and may end before)
        return [this](std::uint64_t at, void* out, std::size_t n) {
            if (bytes.find(at) == bytes.end()) return false;
            auto* o = static_cast<std::uint8_t*>(out);
            for (std::size_t i = 0; i < n; ++i) {
                const auto it = bytes.find(at + i);
                o[i] = it == bytes.end() ? 0 : it->second;
            }
            return true;
        };
    }
};

}  // namespace

TEST_CASE("drop probe: the dying actor and the return address in the caller's frame are named") {
    Memory m;
    const std::uint64_t arg = 0x5000400;
    m.Actor(0x7000000, 0x7100000, "Enemy_Octarock", 9, 3.0f);
    m.Word(arg + 0x40, 0x7000000);              // the caller keeps the dying actor
    m.Word(arg - 0x18, 0x7000000);              // (the callee's saved copy: named once)
    m.Word(arg + 0x88, kMain + 0x123454);       // a return address above
    m.Word(arg + 0x10, 0x6000000);              // a pointer that is no actor
    m.Word(0x6000000 + CoopDropProbe::addr::kActorName, 0x6100000);
    m.Text(0x6100000, "not a name!");
    const float place[3] = {1.0f, 0.f, 0.f};
    const auto s = CoopDropProbe::Look(m.Reader(), "Obj_Rupee_G", kMain + 0x500000, kMain, arg, place, false);
    REQUIRE(s.actors.size() == 1);
    CHECK(s.actors[0].name == "Enemy_Octarock");
    CHECK(s.actors[0].slot == -0x18);
    REQUIRE(s.code.size() == 1);
    CHECK(s.code[0].offset == 0x123454);
    const std::string line = CoopDropProbe::Line(s);
    CHECK(line.find("drop create Obj_Rupee_G from main+0x500000 at (1.0, 0.0, 0.0)") == 0);
    CHECK(line.find("arg-0x18 Enemy_Octarock 0x7000000 state 9 2.0 m away") != std::string::npos);
    CHECK(line.find("code: arg+0x88 main+0x123454") != std::string::npos);
    CHECK(line.find("co-op's own") == std::string::npos);
}

TEST_CASE("drop probe: an unreadable frame gives a line with none, and co-op's own create is marked") {
    Memory m;
    const float place[3] = {0.f, 0.f, 0.f};
    const auto s = CoopDropProbe::Look(m.Reader(), "Obj_Fairy", 0x1234, kMain, 0x5000400, place, true);
    CHECK(s.actors.empty());
    CHECK(s.code.empty());
    const std::string line = CoopDropProbe::Line(s);
    CHECK(line.find("from 0x1234") != std::string::npos);
    CHECK(line.find("co-op's own; actors in the caller's frame: none; code: none") != std::string::npos);
}

TEST_CASE("drop probe: the queue keeps at most kQueue creates and counts the rest") {
    CoopDropProbe::Queue q;
    for (std::size_t i = 0; i < CoopDropProbe::kQueue + 3; ++i) q.Push(CoopDropProbe::Seen{});
    std::size_t lost = 0;
    CHECK(q.Take(&lost).size() == CoopDropProbe::kQueue);
    CHECK(lost == 3);
    CHECK(q.Take(&lost).empty());
    CHECK(lost == 0);
}
