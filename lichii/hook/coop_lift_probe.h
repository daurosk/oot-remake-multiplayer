// SPDX-License-Identifier: GPL-3.0-or-later
//
// carry-chest-0130 (0.13.0 owner test): after being lifted by another player, our game starts no event (no chest,
// no talk: the A prompt shows, A does nothing) until a save load. Round 3 (reports/carry-chest-0130-3.md) narrowed
// it to the action start after the prompt but could not name the field. This is a LOG-ONLY probe: it reads the
// fields that report lists and writes one line (a) once before the first lift, (b) when a lift of our Link ends,
// (c) every kEveryUs after that until our Link's next event begins (at most kMaxAfter lines), for our Link and for
// every other real Player in the walk (the carrier's second Player). Diff (a) against (c): the field that differs
// is the cause. It reads only; nothing is written to the game. Only with the lift on (CoopLiftPlayerGame::On).
#pragma once

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>

#include "coop_event_member.h"

namespace CoopLiftProbe {

namespace addr {
inline constexpr std::uint64_t kComponents = 0x270;     // actor -> component table
inline constexpr std::uint64_t kPartPlayer = 0x358;     // table -> Player
inline constexpr std::uint64_t kPartLiftable = 0x2c0;   // table -> Liftable
inline constexpr std::uint64_t kPartLifter = 0x2c8;     // table -> Lifter
inline constexpr std::uint64_t kPartRider = 0x3a8;      // table -> Rider
inline constexpr std::uint64_t kEventManager = 0x4c7e090;   // main+: [[ ]] + 0x68 = the manager word
inline constexpr std::uint64_t kManagerWord = 0x68;
}  // namespace addr

inline constexpr std::uint64_t kEveryUs = 5'000'000;   // (c): about 300 frames
inline constexpr unsigned kMaxAfter = 60;               // (c): at most 5 minutes of lines after one lift

// One value as text: u8 / u16 / u32 / u64 at `at` (the 8-byte word read there, little endian), "?" when unread.
inline std::string Hex(const CoopEventMember::ReadWord& read, std::uint64_t at, unsigned bytes) {
    if (at == 0) return "?";
    const auto w = read(at);
    if (!w) return "?";
    std::uint64_t v = *w;
    if (bytes < 8) v &= (std::uint64_t{1} << (8 * bytes)) - 1;
    char text[24];
    std::snprintf(text, sizeof text, "%#llx", static_cast<unsigned long long>(v));
    return text;
}

inline std::uint64_t Part(const CoopEventMember::ReadWord& read, std::uint64_t actor, std::uint64_t slot) {
    const auto table = actor ? read(actor + addr::kComponents) : std::nullopt;
    const auto part = table && *table ? read(*table + slot) : std::nullopt;
    return part ? *part : 0;
}

// Whether the actor has a Player component (our Link, or a second real Player).
inline bool IsPlayer(const CoopEventMember::ReadWord& read, std::uint64_t actor) {
    return Part(read, actor, addr::kPartPlayer) != 0;
}

// The report's field list for one Player actor (reports/carry-chest-0130-3.md HANDOFF), one line.
inline std::string Fields(const CoopEventMember::ReadWord& read, std::uint64_t actor) {
    const std::uint64_t p = Part(read, actor, addr::kPartPlayer);
    const std::uint64_t l = Part(read, actor, addr::kPartLiftable);
    const std::uint64_t f = Part(read, actor, addr::kPartLifter);
    const std::uint64_t r = Part(read, actor, addr::kPartRider);
    const auto at = [](std::uint64_t base, std::uint64_t off) { return base ? base + off : 0; };
    // carry-rca-rc13: the event request main+0xd7a820 refuses a starter with actor +0x30 bit 16 or +0x4ac & 3.
    const std::uint64_t c10 = Part(read, actor, 0x10), cb0 = Part(read, actor, 0xb0);
    std::string s = "actor +30 " + Hex(read, actor + 0x30, 4) + " +4ac " + Hex(read, actor + 0x4ac, 4) + " c10+b0 " +
                    Hex(read, at(c10, 0xb0), 1) + " cb0+b5 " + Hex(read, at(cb0, 0xb5), 1) + " cb0+b8 " +
                    Hex(read, at(cb0, 0xb8), 8) + "; ";
    s += "player " + Hex(read, p, 8) + "(" + Hex(read, actor + addr::kComponents, 8) + ")";
    s += " P+1850 " + Hex(read, at(p, 0x1850), 4) + " P+1854 " + Hex(read, at(p, 0x1854), 4) + " P+1c2c " +
         Hex(read, at(p, 0x1c2c), 4) + " P+e4c " + Hex(read, at(p, 0xe4c), 4) + " P+e5d " + Hex(read, at(p, 0xe5d), 1);
    s += "; liftable " + std::string(l ? "" : "none") + (l ? "L+28 " + Hex(read, l + 0x28, 1) + " L+2c " +
                                                              Hex(read, l + 0x2c, 4) + " L+276 " + Hex(read, l + 0x276, 2) +
                                                              " L+273 " + Hex(read, l + 0x273, 1) + " cell " +
                                                              Hex(read, l + 0x10, 8) + " " + Hex(read, l + 0x18, 8) +
                                                              " " + Hex(read, l + 0x20, 4)
                                                        : std::string());
    s += "; lifter " + std::string(f ? "" : "none") +
         (f ? "+2b0 " + Hex(read, f + 0x2b0, 4) + " +1a8 " + Hex(read, f + 0x1a8, 4) + " +264 " + Hex(read, f + 0x264, 4)
            : std::string());
    s += "; rider " + std::string(r ? "" : "none") +
         (r ? "+38 " + Hex(read, r + 0x38, 4) + " +30 " + Hex(read, r + 0x30, 4) : std::string());
    const CoopEventMember::MemberRead m = CoopEventMember::ReadMember(read, actor);
    const auto bits = CoopEventMember::PerformerBits(read, actor);
    s += "; member " + CoopEventMember::MemberText(m) + " performer bits " +
         (bits ? CoopEventMember::Hex(*bits) : std::string("?"));
    return s;
}

inline std::string ManagerWord(const CoopEventMember::ReadWord& read, std::uint64_t main_base) {
    const auto m = main_base ? read(main_base + addr::kEventManager) : std::nullopt;
    const auto mgr = m && *m ? read(*m) : std::nullopt;
    return mgr && *mgr ? Hex(read, *mgr + addr::kManagerWord, 8) : std::string("?");
}

// When to write a line. One caller (the object walk); pure, tested in tests/lichii/lift_probe_test.cpp.
class Timer {
public:
    // carried: our Link is lifted now; event_began: our Link's event began since the last step; have_link: our Link
    // is read. Returns the line's reason, or none.
    std::optional<std::string> Step(bool carried, bool event_began, bool have_link, std::uint64_t now_us) {
        if (!have_link) return std::nullopt;
        if (carried) {
            was_carried_ = true;
            watching_ = false;
            return std::nullopt;
        }
        if (std::exchange(was_carried_, false)) {
            watching_ = true, after_ = 0, next_us_ = now_us + kEveryUs, ++lifts_;
            return "lift " + std::to_string(lifts_) + " ended";
        }
        if (!said_before_) {
            said_before_ = true;
            return std::string("before any lift");
        }
        if (!watching_) return std::nullopt;
        if (event_began) {
            watching_ = false;
            return "an event began after lift " + std::to_string(lifts_);
        }
        if (now_us < next_us_) return std::nullopt;
        next_us_ = now_us + kEveryUs;
        if (++after_ > kMaxAfter) {
            watching_ = false;
            return std::nullopt;
        }
        return "after lift " + std::to_string(lifts_) + ", no event yet (" + std::to_string(after_) + ")";
    }

private:
    bool said_before_ = false;
    bool was_carried_ = false;
    bool watching_ = false;
    unsigned after_ = 0;
    unsigned lifts_ = 0;
    std::uint64_t next_us_ = 0;
};

}  // namespace CoopLiftProbe
