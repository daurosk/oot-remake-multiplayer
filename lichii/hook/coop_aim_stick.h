// design-n64-aim-stick-0152 (issue 439): "Aim with the left stick", for a pad with one stick (an original-style N64
// controller). While a seat's Link aims an item (its main action verb RangedAttack 121: slingshot, bow, boomerang, nut,
// first-person aim; HookshotShoot 5: hookshot/longshot aim, shot and pull) the move stick is given to the aim stick at
// the Player's own pad read (site 21, coop_hookshot.cpp) and the move stick reads 0; any other verb: nothing changes.
// Pure: no game code. The seat's mode is each player's own setting (LICHII_COOP_AIM_STICK), never sent.
#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace CoopAimStick {

enum class Mode : std::uint8_t { kOff = 0, kOn = 1, kInverted = 2 };
inline constexpr int kSeats = 4;   // seat 0 this game's first Link, 1-3 local co-op's extra players in this game

// The up/down sign "On" gives the aim (the move stick's Y times this); "Inverted" is always the other one. Flip this one
// constant to -1.0f to swap what the two words mean (N3 of the design: waits for the owner's check).
inline constexpr float kOnYSign = 1.0f;

// The aim verbs (the same numbers as CoopLiftPlayer::verb, static_asserted in coop_hookshot.cpp).
inline constexpr std::int32_t kRangedAttack = 121;
inline constexpr std::int32_t kHookshotShoot = 5;
inline constexpr bool IsAimVerb(std::int32_t verb) { return verb == kRangedAttack || verb == kHookshotShoot; }

// sticks = {s0, s1, s12, s11} as the pad site reads them: move X, move Y, aim X, aim Y. Mode on: per axis the move
// stick's value goes to the aim stick unless the aim stick is already pushed further on that axis (a pad with two
// sticks still aims with either), Y times kOnYSign (kInverted: negated); the move stick then reads 0. Mode off: untouched.
inline void Swap(std::array<float, 4>& sticks, Mode mode) {
    if (mode == Mode::kOff) return;
    const auto finite = [](float f) { return std::isfinite(f) ? f : 0.0f; };
    const float mx = finite(sticks[0]);
    const float my = finite(sticks[1]) * (mode == Mode::kInverted ? -kOnYSign : kOnYSign);
    if (std::fabs(mx) > std::fabs(finite(sticks[2]))) sticks[2] = mx;
    if (std::fabs(my) > std::fabs(finite(sticks[3]))) sticks[3] = my;
    sticks[0] = 0.0f;
    sticks[1] = 0.0f;
}

// What the site does for one read: the swap only with the mode on and an aim verb.
inline bool Applies(Mode mode, std::int32_t main_verb) { return mode != Mode::kOff && IsAimVerb(main_verb); }

inline std::string_view Text(Mode m) {
    return m == Mode::kOn ? "on" : m == Mode::kInverted ? "inverted" : "off";
}
// The ini word of one seat ("on", "1", "yes", "true" -> on; "inverted" / "invert" -> inverted; anything else off).
inline Mode ModeFromText(std::string_view t) {
    while (!t.empty() && (t.front() == ' ' || t.front() == '\t')) t.remove_prefix(1);
    while (!t.empty() && (t.back() == ' ' || t.back() == '\t' || t.back() == '\r')) t.remove_suffix(1);
    std::string s(t);
    for (char& c : s) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    if (s == "on" || s == "1" || s == "yes" || s == "true") return Mode::kOn;
    if (s == "inverted" || s == "invert") return Mode::kInverted;
    return Mode::kOff;
}

using Modes = std::array<Mode, kSeats>;
// LICHII_COOP_AIM_STICK = "on,off,inverted,off" (seat order; a missing entry is off). The seats are the players of ONE
// game: another game of this PC has its own line, in its coop-player.ini (CoopTitleMenu::PlayerKey).
inline Modes FromKey(std::string_view value) {
    Modes out{};
    for (int seat = 0; seat < kSeats; ++seat) {
        const auto comma = value.find(',');
        out[static_cast<std::size_t>(seat)] = ModeFromText(value.substr(0, comma));
        if (comma == std::string_view::npos) break;
        value.remove_prefix(comma + 1);
    }
    return out;
}
inline bool AllOff(const Modes& m) {
    for (const Mode x : m) {
        if (x != Mode::kOff) return false;
    }
    return true;
}
// The key's value ("" when every seat is off: no line is written then).
inline std::string ToKey(const Modes& m) {
    if (AllOff(m)) return {};
    std::string out;
    for (int seat = 0; seat < kSeats; ++seat) {
        if (seat != 0) out += ',';
        out += Text(m[static_cast<std::size_t>(seat)]);
    }
    return out;
}

// Each seat's mode in this game, as the menu or the options set it (any thread; one relaxed load per pad read).
class Seats {
public:
    // Whether an extra player's seat may swap here (the pad site looks no further when none does).
    static bool AnyExtra() {
        for (int seat = 1; seat < kSeats; ++seat) {
            if (Of(seat) != Mode::kOff) return true;
        }
        return false;
    }
    static void Set(int seat, Mode m) {
        if (seat >= 0 && seat < kSeats) At(seat).store(static_cast<std::uint8_t>(m), std::memory_order_relaxed);
    }
    static void SetAll(const Modes& m) {
        for (int seat = 0; seat < kSeats; ++seat) Set(seat, m[static_cast<std::size_t>(seat)]);
    }
    static Mode Of(int seat) {
        if (seat < 0 || seat >= kSeats) return Mode::kOff;
        return static_cast<Mode>(At(seat).load(std::memory_order_relaxed));
    }

private:
    static std::atomic<std::uint8_t>& At(int seat) {
        static std::atomic<std::uint8_t> seats[kSeats]{};
        return seats[seat];
    }
};

// Whether seat 0's swap ran at its last pad read (the struggle meter's mask reads it: aiming is no struggle).
inline std::atomic<bool>& OurSwapActive() {
    static std::atomic<bool> on{false};
    return on;
}

}  // namespace CoopAimStick
