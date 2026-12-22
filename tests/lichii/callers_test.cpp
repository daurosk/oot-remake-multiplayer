// SPDX-License-Identifier: GPL-3.0-or-later
// The callers' stepper both runtimes share (lichii/hook/coop_callers.h): the
// emulator's cave asks one call at a time (Next), Hookshot runs a frame
// (RunFrame).
#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <future>
#include <map>
#include <stdexcept>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "coop_callers.h"

namespace {

class NoGuest : public CoopPuppet::Guest {
public:
    bool Read(std::uint64_t, void*, std::size_t) override {
        return false;
    }
    bool Write(std::uint64_t, const void*, std::size_t) override {
        return false;
    }
};

CoopPuppet::Call CallTo(std::uint64_t function, std::uint64_t x0 = 0) {
    CoopPuppet::Call c;
    c.function = function;
    c.x[0] = x0;
    return c;
}

// A caller that makes `calls` calls a frame to `function`, noting what it was
// told after each.
struct Scripted {
    std::string name;
    std::uint64_t function = 0;
    int calls = 0;
    int made = 0;
    std::vector<std::string>* log = nullptr;
    std::optional<CoopPuppet::Call> operator()(CoopPuppet::Guest&, bool after_call, std::uint64_t result,
                                               std::uint64_t) {
        if (!after_call) {
            made = 0;
            log->push_back(name + " start");
        } else {
            log->push_back(name + " got " + std::to_string(result));
        }
        if (made >= calls) {
            return std::nullopt;
        }
        ++made;
        return CallTo(function, static_cast<std::uint64_t>(made));
    }
};

}  // namespace

TEST_CASE("callers: one frame asks the first, then the others by order, with each call's result") {
    std::vector<std::string> log;
    CoopCallers::ResetForTest(Scripted{"first", 0x100, 1, 0, &log});
    CoopCallers::Add(20, Scripted{"late", 0x300, 1, 0, &log});
    CoopCallers::Add(10, Scripted{"early", 0x200, 2, 0, &log});
    NoGuest guest;
    std::vector<std::uint64_t> called;
    const auto made = CoopCallers::RunFrame(guest, 0, 256, [&](const CoopPuppet::Call& c) {
        called.push_back(c.function);
        return std::optional<std::uint64_t>(c.function + c.x[0]);
    });
    CHECK(made == 4);
    CHECK(called == std::vector<std::uint64_t>{0x100, 0x200, 0x200, 0x300});
    CHECK(log == std::vector<std::string>{"first start", "first got 257", "early start", "early got 513",
                                          "early got 514", "late start", "late got 769"});
    CoopCallers::ResetForTest();
}

TEST_CASE("callers: CurrentOrder names the caller whose call is being made (fix-crash-own-call-note-0144)") {
    std::vector<std::string> log;
    CoopCallers::ResetForTest(Scripted{"first", 0x100, 1, 0, &log});
    CoopCallers::Add(72, Scripted{"forms", 0x300, 1, 0, &log});
    CoopCallers::Add(10, Scripted{"spawn", 0x200, 2, 0, &log});
    NoGuest guest;
    std::vector<std::pair<std::uint64_t, int>> seen;
    CoopCallers::RunFrame(guest, 0, 256, [&](const CoopPuppet::Call& c) {
        seen.emplace_back(c.function, CoopCallers::CurrentOrder());
        return std::optional<std::uint64_t>(0);
    });
    const std::vector<std::pair<std::uint64_t, int>> want{{0x100, 0}, {0x200, 10}, {0x200, 10}, {0x300, 72}};
    CHECK(seen == want);
    CoopCallers::ResetForTest();
}

TEST_CASE("callers: a caller's step may add another caller, first asked in the next frame (fix-frame-deadlock-throw-0152)") {
    // (as the Mover's step does when a copy starts to burn: it threw "resource deadlock would occur" from Next)
    std::vector<std::string> log;
    CoopCallers::ResetForTest(Scripted{"first", 0x100, 0, 0, &log});
    bool added = false;
    CoopCallers::Add(20, [&, own = Scripted{"mover", 0x200, 2, 0, &log}](CoopPuppet::Guest& guest, bool after_call,
                                                                          std::uint64_t result,
                                                                          std::uint64_t now_ms) mutable {
        if (!after_call && !std::exchange(added, true)) {
            CoopCallers::Add(10, Scripted{"before", 0x300, 1, 0, &log});   // (earlier in the order than itself)
            CoopCallers::Add(30, Scripted{"after", 0x400, 1, 0, &log});
        }
        return own(guest, after_call, result, now_ms);
    });
    NoGuest guest;
    std::vector<std::pair<std::uint64_t, int>> called;
    const auto frame = [&] {
        called.clear();
        CoopCallers::RunFrame(guest, 0, 256, [&](const CoopPuppet::Call& c) {
            called.emplace_back(c.function, CoopCallers::CurrentOrder());
            return std::optional<std::uint64_t>(0);
        });
        return called;
    };
    using Calls = std::vector<std::pair<std::uint64_t, int>>;
    CHECK(frame() == Calls{{0x200, 20}, {0x200, 20}});   // the frame it was added in goes on as it was
    CHECK(frame() == Calls{{0x300, 10}, {0x200, 20}, {0x200, 20}, {0x400, 30}});
    CoopCallers::ResetForTest();
}

TEST_CASE("callers: Add never waits for a frame's callers (fix-frame-deadlock-throw-0152)") {
    // Another thread may Add under a lock of its own that a caller's step also takes (CoopFormCopiesGame::Frame with
    // UseSwapCaller): Add waiting for the running step would hang both threads.
    std::future<void> other;
    bool came = false;
    CoopCallers::ResetForTest([&](CoopPuppet::Guest&, bool, std::uint64_t, std::uint64_t) {
        other = std::async(std::launch::async, [] {
            CoopCallers::Add(1, [](CoopPuppet::Guest&, bool, std::uint64_t, std::uint64_t) {
                return std::optional<CoopPuppet::Call>();
            });
        });
        came = other.wait_for(std::chrono::seconds(10)) == std::future_status::ready;
        return std::optional<CoopPuppet::Call>();
    });
    NoGuest guest;
    CoopCallers::Next(guest, false, 0, 0);
    CHECK(came);
    other.get();
    CoopCallers::ResetForTest();
}

TEST_CASE("callers: the one-at-a-time stepper gives the same calls as a whole frame") {
    std::vector<std::string> log;
    CoopCallers::ResetForTest(Scripted{"first", 0x100, 2, 0, &log});
    CoopCallers::Add(5, Scripted{"next", 0x200, 1, 0, &log});
    NoGuest guest;
    std::vector<std::uint64_t> called;
    auto call = CoopCallers::Next(guest, false, 0, 0);
    while (call) {
        called.push_back(call->function);
        call = CoopCallers::Next(guest, true, 7, 0);
    }
    CHECK(called == std::vector<std::uint64_t>{0x100, 0x100, 0x200});
    CoopCallers::ResetForTest();
}

TEST_CASE("callers: a frame stops at the call limit and when a call cannot be made, and the next frame starts over") {
    std::vector<std::string> log;
    CoopCallers::ResetForTest(Scripted{"first", 0x100, 5, 0, &log});
    NoGuest guest;
    int n = 0;
    CHECK(CoopCallers::RunFrame(guest, 0, 3, [&](const CoopPuppet::Call&) {
              ++n;
              return std::optional<std::uint64_t>(0);
          }) == 3);
    CHECK(n == 3);
    log.clear();
    CHECK(CoopCallers::RunFrame(guest, 0, 256, [](const CoopPuppet::Call&) { return std::optional<std::uint64_t>(); }) ==
          0);
    CHECK(log == std::vector<std::string>{"first start"});
    log.clear();
    CHECK(CoopCallers::RunFrame(guest, 0, 256, [](const CoopPuppet::Call&) { return std::optional<std::uint64_t>(1); }) ==
          5);
    CHECK(log.front() == "first start");
    CoopCallers::ResetForTest();
}

namespace {
// A guest of single bytes (only what a test puts there), counting writes per address.
class ByteGuest : public CoopPuppet::Guest {
public:
    std::map<std::uint64_t, std::uint8_t> bytes;
    std::map<std::uint64_t, int> writes;
    bool Read(std::uint64_t at, void* out, std::size_t size) override {
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = bytes.find(at + i);
            if (it == bytes.end()) return false;
            static_cast<std::uint8_t*>(out)[i] = it->second;
        }
        return true;
    }
    bool Write(std::uint64_t at, const void* in, std::size_t size) override {
        for (std::size_t i = 0; i < size; ++i) {
            if (bytes.find(at + i) == bytes.end()) return false;
            bytes[at + i] = static_cast<const std::uint8_t*>(in)[i];
            ++writes[at + i];
        }
        return true;
    }
};
constexpr std::uint64_t kLive = 0x1016;    // a Bool's live byte (looks G3: the game's boots equip reads it)
constexpr std::uint64_t kSaved = 0x1017;   // its saved copy, which the save takes
}  // namespace

// Looks G3 (A #105, review-looks-0130): the byte reads 1 around the game call alone and gets back what was read.
TEST_CASE("callers: a call's hold_one byte reads 1 only while the game call runs, then what it was") {
    ByteGuest guest;
    guest.bytes[kLive] = 0;
    guest.bytes[kSaved] = 0;
    CoopPuppet::Call boots = CallTo(0x2df7b20);
    boots.hold_one = kLive;
    // The game's boots equip: its get reads the live byte; 0 would be a set of our save (counted).
    int game_sets = 0;
    const auto game = [&](const CoopPuppet::Call&) {
        if (guest.bytes[kLive] == 0) ++game_sets;
        return std::optional<std::uint64_t>(1);
    };
    SUBCASE("made: 1 during the call, 0 after, no game set, the saved copy never written") {
        CHECK(CoopCallers::Invoke(guest, boots, game) == 1u);
        CHECK(game_sets == 0);
        CHECK(guest.bytes[kLive] == 0);
        CHECK(guest.writes[kLive] == 2);
        CHECK(guest.writes.count(kSaved) == 0);
    }
    SUBCASE("the game call fails: put back too") {
        CHECK_FALSE(CoopCallers::Invoke(guest, boots, [&](const CoopPuppet::Call&) {
            CHECK(guest.bytes[kLive] == 1);
            return std::optional<std::uint64_t>();
        }));
        CHECK(guest.bytes[kLive] == 0);
    }
    SUBCASE("the game call throws: put back on the way out") {
        CHECK_THROWS(CoopCallers::Invoke(guest, boots, [&](const CoopPuppet::Call&) -> std::optional<std::uint64_t> {
            throw std::runtime_error("call");
        }));
        CHECK(guest.bytes[kLive] == 0);
    }
    SUBCASE("the game writes during the call (its own set applied): the read value comes back, the saved copy is the game's") {
        CHECK(CoopCallers::Invoke(guest, boots, [&](const CoopPuppet::Call&) {
                  guest.bytes[kSaved] = 1;   // (the applier, not us)
                  return std::optional<std::uint64_t>(1);
              }) == 1u);
        CHECK(guest.bytes[kLive] == 0);
        CHECK(guest.bytes[kSaved] == 1);
        CHECK(guest.writes.count(kSaved) == 0);   // never by the guard
    }
    SUBCASE("already 1: nothing written") {
        guest.bytes[kLive] = 1;
        CHECK(CoopCallers::Invoke(guest, boots, game) == 1u);
        CHECK(game_sets == 0);
        CHECK(guest.writes.count(kLive) == 0);
    }
    SUBCASE("the byte cannot be read: the call is not made") {
        boots.hold_one = 0x9999;
        bool made = false;
        CHECK_FALSE(CoopCallers::Invoke(guest, boots, [&](const CoopPuppet::Call&) {
            made = true;
            return std::optional<std::uint64_t>(1);
        }));
        CHECK_FALSE(made);
        CHECK(guest.writes.empty());
    }
    SUBCASE("a call without hold_one: nothing read or written") {
        CHECK(CoopCallers::Invoke(guest, CallTo(0x100), game) == 1u);
        CHECK(guest.writes.empty());
    }
    SUBCASE("dropped at the frame's call limit, or after a failed call: never set") {
        std::vector<std::string> log;
        int asked = 0;
        CoopCallers::ResetForTest([&](CoopPuppet::Guest&, bool, std::uint64_t,
                                      std::uint64_t) -> std::optional<CoopPuppet::Call> {
            return ++asked % 2 == 1 ? CallTo(0x100) : boots;   // a plain call, then the boots call
        });
        const auto invoke = [&](const CoopPuppet::Call& c) { return CoopCallers::Invoke(guest, c, game); };
        CHECK(CoopCallers::RunFrame(guest, 0, 1, invoke) == 1);   // the boots call is past the limit
        CHECK(guest.writes.empty());
        CHECK(guest.bytes[kLive] == 0);
        asked = 0;
        CHECK(CoopCallers::RunFrame(guest, 0, 8, [&](const CoopPuppet::Call& c) {
                  return c.hold_one != 0 ? CoopCallers::Invoke(guest, c, game)
                                         : std::optional<std::uint64_t>();   // the plain call fails: frame ends
              }) == 0);
        CHECK(guest.writes.empty());
        CoopCallers::ResetForTest();
    }
    // (Module stop: nothing is held outside one Invoke, so nothing is left to put back.)
}
