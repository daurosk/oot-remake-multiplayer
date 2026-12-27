// SPDX-License-Identifier: GPL-3.0-or-later
//
// The modes of the randomizer's next release (OOTRR after v0.9.1): Triforce Hunt, boss and enemy souls, Boss Shuffle
// (docs/items.md, "The randomizer's next modes"). OOTRR adds its saved flags to the game only for a mode the seed
// uses: in the plain game and in a v0.9.1 seed none of them can be read, and nothing here writes anything.
//
// Triforce Hunt: each piece adds 1 to the saved Int OOTRR_TriforcePieceNum and then asks whether the number EQUALS the
// bridge's, the Light Arrows Cutscene's and the goal's. The number is shared by the items' count rule (as small keys:
// each game's own +1 is added). A group's sum can step over a number in every game (two pieces picked up at the same
// moment), so what a number opens is also set here, in every game, from the shared number.
//
// Souls: a saved Bool each. Shared by the pickup rule (a 1 crosses, a 0 never takes one away).
//
// Boss Shuffle: coop_boss_beaten.cpp (a moved boss's own flags).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/host/flags.hpp"
#include "coop/host/game_items.hpp"

namespace CoopRandoModes {

// ---- The seed's settings string: "OOTRR1-" and base32 of entries (varint number, varint length, payload) in rising
// order, then two check bytes. A setting at its default is left out. Written from the format's description.
struct SettingsEntry {
    std::uint64_t number = 0;
    std::vector<std::uint8_t> payload;
};

inline std::uint32_t Murmur3(const std::vector<std::uint8_t>& b, std::size_t size, std::uint32_t seed) {
    const auto rot = [](std::uint32_t x, int n) { return (x << n) | (x >> (32 - n)); };
    const auto mix = [&](std::uint32_t k) { return rot(k * 0xcc9e2d51u, 15) * 0x1b873593u; };
    std::uint32_t h = seed;
    std::size_t i = 0;
    for (; i + 4 <= size; i += 4) {
        const std::uint32_t k = std::uint32_t{b[i]} | std::uint32_t{b[i + 1]} << 8 | std::uint32_t{b[i + 2]} << 16 |
                                std::uint32_t{b[i + 3]} << 24;
        h = rot(h ^ mix(k), 13) * 5 + 0xe6546b64u;
    }
    std::uint32_t tail = 0;
    for (std::size_t j = size; j > i; --j) tail = tail << 8 | b[j - 1];
    if (i < size) h ^= mix(tail);
    h ^= static_cast<std::uint32_t>(size);
    h = (h ^ (h >> 16)) * 0x85ebca6bu;
    h = (h ^ (h >> 13)) * 0xc2b2ae35u;
    return h ^ (h >> 16);
}

// Nothing when the text is not such a string (another version, a cut or changed one).
inline std::optional<std::vector<SettingsEntry>> ReadSettings(std::string_view text) {
    constexpr std::string_view kHead = "OOTRR1-";
    if (!text.starts_with(kHead)) return std::nullopt;
    std::vector<std::uint8_t> bytes;
    std::uint32_t acc = 0;
    int bits = 0;
    for (const char c : text.substr(kHead.size())) {
        if (c == '-' || c == ' ') continue;
        std::uint32_t v = 0;
        if (c >= 'A' && c <= 'Z') {
            v = static_cast<std::uint32_t>(c - 'A');
        } else if (c >= 'a' && c <= 'z') {
            v = static_cast<std::uint32_t>(c - 'a');
        } else if (c >= '2' && c <= '7') {
            v = static_cast<std::uint32_t>(c - '2') + 26;
        } else {
            return std::nullopt;
        }
        acc = acc << 5 | v;
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            bytes.push_back(static_cast<std::uint8_t>(acc >> bits & 0xff));
            acc &= (1u << bits) - 1;
        }
    }
    if (bits >= 5 || acc != 0 || bytes.size() < 2) return std::nullopt;
    const std::size_t size = bytes.size() - 2;
    std::uint32_t check = Murmur3(bytes, size, 0x4F4F5452u);
    check = (check ^ check >> 16) & 0xffff;
    if (check != (std::uint32_t{bytes[size]} << 8 | bytes[size + 1])) return std::nullopt;
    std::size_t at = 0;
    const auto varint = [&]() -> std::optional<std::uint64_t> {
        std::uint64_t n = 0;
        for (int shift = 0; shift < 63 && at < size; shift += 7) {
            const std::uint8_t b = bytes[at++];
            n |= std::uint64_t{b & 0x7fu} << shift;
            if ((b & 0x80) == 0) return n;
        }
        return std::nullopt;
    };
    std::vector<SettingsEntry> out;
    while (at < size) {
        const auto number = varint();
        const auto length = number ? varint() : std::nullopt;
        if (!length || *length > size - at) return std::nullopt;
        const auto from = bytes.begin() + static_cast<std::ptrdiff_t>(at);
        out.push_back({*number, {from, from + static_cast<std::ptrdiff_t>(*length)}});
        at += static_cast<std::size_t>(*length);
    }
    return out;
}

// What the seed asks for its Triforce pieces.
struct Hunt {
    bool on = false;     // the seed has the hunt, or its settings are not read (a hand-put folder: it may have it)
    bool read = false;   // the numbers below are the seed's
    bool ganon = false;  // the goal gives Ganon's Boss Key; without it the piece that reaches the goal ends the game
    std::int32_t goal = 20;
    std::int32_t bridge = 20;
    std::int32_t lacs = 20;
};

// `settings`: the seed file's settings string.
inline Hunt HuntOf(std::string_view settings) {
    Hunt h;
    const auto entries = ReadSettings(settings);
    if (!entries) {
        h.on = true;  // not known: shared if the game turns out to have the number
        return h;
    }
    h.read = true;
    for (const SettingsEntry& e : *entries) {
        // A toggle is one byte, a number a zigzag varint (1 to 200 here: at most two bytes).
        std::uint32_t raw = 0;
        for (std::size_t i = 0; i < e.payload.size() && i < 4; ++i) raw |= (e.payload[i] & 0x7fu) << (7 * i);
        const auto number = static_cast<std::int32_t>(raw >> 1);
        switch (e.number) {
        case 32: h.on = raw != 0; break;      // triforce_hunt
        case 34: h.goal = number; break;      // triforce_goal_per_world
        case 180: h.ganon = raw != 0; break;  // triforce_hunt_ganon
        case 181: h.bridge = number; break;   // bridge_triforce
        case 182: h.lacs = number; break;     // lacs_triforce
        default: break;
        }
    }
    return h;
}

// The chat at a session's start with such a seed on already (hunt on, ganon off).
inline constexpr const char* kHuntAloneSays =
    "This seed's Triforce Hunt ends the game for one player only. For co-op, make one that also requires beating Ganon.";

// Set once at the module's start, before the session's shared list is made (coop_mods_runtime.cpp).
inline Hunt& TheHunt() {
    static Hunt hunt;
    return hunt;
}
inline void SetHunt(const Hunt& h) {
    TheHunt() = h;
    coop::host::share_triforce_pieces(h.on);
}

// ---- Flags shared by the pickup rule, only in a seed.
inline constexpr std::string_view kPieces = "OOTRR_TriforcePieceNum";
inline constexpr std::string_view kBridge = "OOTRR_TriforceBridge";
inline constexpr std::string_view kLacs = "OOTRR_TriforceLacs";
inline constexpr std::string_view kGanonKey = "DungeonInfo.InsideGanonCastle.IsGetBossKey";

inline constexpr std::array<std::string_view, 9> kBossSouls{"Gohma",  "Dodongo", "Barinade", "Phantom", "Volvagia",
                                                            "Morpha", "Bongo",   "Twinrova", "Ganon"};
// By enemy (43), by region (32) and the Gold Skulltulas'.
inline constexpr std::array<std::string_view, 76> kEnemySouls{
    "Anubis", "Armos", "Beamos", "Biri", "Bubble", "Dark_Link", "Dead_Hand", "Deku_Baba", "Dinolfos", "Dodongo",
    "False_Door", "Flare_Dancer", "Floormaster", "Flying_Pot", "Flying_Tile", "Freezard", "Gerudo", "Gohma_Larvae",
    "Guay", "Iron_Knuckle", "Keese", "Leever", "Like_Like", "Lizalfos", "Mad_Scrub", "Moblin", "Octorok", "Peahat",
    "Poe", "ReDead", "Shabom", "Shell_Blade", "Skull_Kid", "Skulltula", "Spike", "Stalchild", "Stalfos", "Stinger",
    "Tailpasaran", "Tektite", "Torch_Slug", "Wallmaster", "Wolfos",
    "Region_DekuTree", "Region_Dodongo", "Region_Jabu", "Region_Forest", "Region_Fire", "Region_Water",
    "Region_Shadow", "Region_Spirit", "Region_Well", "Region_Ice", "Region_GTG", "Region_GanonC", "Region_Kokiri",
    "Region_LostWd", "Region_SFM", "Region_HField", "Region_Market", "Region_HCastle", "Region_Grave", "Region_Kak",
    "Region_DMT", "Region_DMC", "Region_Goron", "Region_ZRiver", "Region_ZDomain", "Region_ZFount", "Region_Lake",
    "Region_Ranch", "Region_GValley", "Region_GFort", "Region_Waste", "Region_Coloss",
    "Gold_Skulltula"};

inline coop::protocol::FlagKey KeyOf(std::string_view name) {
    return coop::protocol::FlagKey(coop::host::flag_hash(std::string(name)), std::uint16_t{0});
}

inline std::vector<coop::protocol::FlagKey> PickupFlags() {
    std::vector<coop::protocol::FlagKey> keys{KeyOf(kBridge), KeyOf(kLacs)};
    for (const std::string_view s : kBossSouls) keys.push_back(KeyOf("Ootrr_BossSoul_" + std::string(s)));
    for (const std::string_view s : kEnemySouls) keys.push_back(KeyOf("Ootrr_EnemySoul_" + std::string(s)));
    return keys;
}

// Adds PickupFlags to the shared list; returns how many were new. (The piece count is an item: item_shared_flags.)
inline std::size_t Merge(std::optional<coop::host::SharedFlags>& shared) {
    std::vector<coop::protocol::FlagKey> keys;
    if (shared) keys = shared->keys();
    const std::size_t before = shared ? shared->size() : 0;
    for (const auto& k : PickupFlags()) keys.push_back(k);
    shared = coop::host::SharedFlags(std::move(keys));
    return shared->size() - before;
}

// Sets what the group's number of pieces opens, in every game.
class PieceCounter {
public:
    static constexpr std::uint64_t kPollUs = 500'000;
    // How long it must stay out of step with our Link in no event: our own piece's flow asks its questions itself.
    static constexpr std::uint64_t kSettleUs = 1'000'000;

    // Once a frame in a session that shares the items. ready: the save is in and our Link is in no event.
    // Returns log lines.
    std::vector<std::string> Frame(coop::host::FlagStore& game, const Hunt& hunt, bool ready, std::uint64_t now_us) {
        std::vector<std::string> notes;
        if (!hunt.on) return notes;
        if (!ready) {
            since_us_ = 0;
            return notes;
        }
        if (now_us < next_us_) return notes;
        next_us_ = now_us + kPollUs;
        const auto pieces = game.read(KeyOf(kPieces));
        if (!pieces) return notes;  // no hunt in this seed
        const auto count = static_cast<std::int32_t>(pieces->value);
        if (!hunt.read) {
            if (!std::exchange(told_, true)) {
                notes.push_back("randomizer: Triforce pieces are counted for the group, but this seed's settings are "
                                "not read: a number two players step over together opens nothing");
            }
            return notes;
        }
        std::vector<coop::protocol::FlagEntry> writes;
        const auto want = [&](std::string_view name, std::int32_t at) {
            auto v = game.read(KeyOf(name));
            if (v && v->value == 0 && count >= at) {
                v->value = 1;
                writes.push_back(*v);
            }
        };
        want(kBridge, hunt.bridge);
        want(kLacs, hunt.lacs);
        // With the cutscene asking for pieces, that cutscene gives the key, not the goal.
        if (hunt.ganon && !game.read(KeyOf(kLacs))) want(kGanonKey, hunt.goal);
        if (writes.empty()) {
            since_us_ = 0;
            return notes;
        }
        if (since_us_ == 0) {
            since_us_ = now_us;
            return notes;
        }
        if (now_us - since_us_ < kSettleUs) return notes;
        since_us_ = 0;  // looked at again: a write the game refused is made again
        for (const auto& e : writes) game.write(e);
        notes.push_back("randomizer: the group has " + std::to_string(count) + " Triforce pieces: " +
                        std::to_string(writes.size()) + " thing(s) that number opens set here");
        return notes;
    }

private:
    std::uint64_t since_us_ = 0;  // 0: in step
    std::uint64_t next_us_ = 0;
    bool told_ = false;
};

} // namespace CoopRandoModes
