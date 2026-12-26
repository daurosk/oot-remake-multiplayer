// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// design-enhanced-enemies-squadala-side-0153 phase 1: which enemy files this game plays with, and how the projectiles
// a randomizer build cloned for its enemies are shared.
//
// The builder writes it all into enemies-manifest.json beside its mod. The kit's start merge reads the manifest of the
// one enemy source that is on (the seed, else the kit's own squadala-enemies: tools/puppet_pack/merge_tables.py
// enemy_set) into <mods>/coop-enemies.txt:
//   coop-enemies 1
//   source <mod folder>
//   built <64 hex>            the enemy files' own hash (the same for every host)
//   extra <64 hex, or ->      the extra folder's
//   bits <n>                  1 custom enemies, 2 enhanced, 4 an extra folder
//   skipped <n>               extra files the builder left out, then up to 8 "skip <file>" lines
//   flag <name>               a game data flag the build added
//   shot <actor> <maker> <word>
// A manifest of a newer format gives the first two lines and "unknown foundation" alone: no set, and the player is told
// (kUnknownSays: the Mods tab, and the chat at a session's start).
// LICHII_COOP_ENEMY_SET names the file. No file (a seed with no manifest, the base game): no set, and every table
// answers as without this header.
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/protocol/messages/session.hpp"
#include "coop/protocol/spawn_guard.hpp"

namespace CoopEnemySet {

inline constexpr const char* kFile = "coop-enemies.txt";
inline constexpr const char* kEnv = "LICHII_COOP_ENEMY_SET";
inline constexpr std::string_view kHead = "coop-enemies 1";
inline constexpr std::string_view kUnknown = "unknown foundation";
inline constexpr const char* kUnknownSays = "This seed's enemies are newer than this co-op version. Update co-op.";
inline constexpr std::uintmax_t kMaxBytes = 1u << 20;
inline constexpr std::size_t kMaxShots = 64;  // shot lines

using Digest = std::array<std::uint8_t, 32>;

namespace bits {
inline constexpr std::uint8_t custom = 1, enhanced = 2, extra = 4;
}

enum class Word : std::uint8_t {
    each = 0,  // per_player: each game keeps the one its own copy of the maker fires, none is sent
    shared,    // the maker's owner fires it for everyone, as an Octorok's rock
    beam,      // lasting_beam: never a shot nor a shared object, as BeamosBeam
};

// A cloned projectile (exact actor name).
struct Shot {
    Word word = Word::each;
    std::vector<std::string> makers{};  // exact actor names
    std::string note{};                 // why it is not handled as its recipe says; empty: it is
    bool operator==(const Shot&) const = default;
};

struct Set {
    std::string source{};
    Digest built{};
    Digest extra{};  // zeros without bits::extra
    std::uint8_t bits = 0;
    std::uint32_t skipped = 0;
    std::vector<std::string> skipped_files{};
    std::set<std::string, std::less<>> flags{};
    std::map<std::string, Shot, std::less<>> shots{};
    std::uint32_t bad = 0;  // shot lines left out
    bool operator==(const Set&) const = default;
};

namespace detail {
inline std::atomic<const Set*> g_set{nullptr};
inline std::atomic<bool> g_unknown{false};

inline std::optional<Digest> Hex(std::string_view text) {
    if (text.size() != 64) return std::nullopt;
    Digest out{};
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        int v = 0;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
        else return std::nullopt;
        out[i / 2] = static_cast<std::uint8_t>(out[i / 2] * 16 + v);
    }
    return out;
}

inline bool Name(std::string_view text) {
    return !text.empty() && text.size() <= 64 &&
           std::all_of(text.begin(), text.end(), [](char c) { return c > ' ' && c < 0x7f; });
}

inline std::optional<std::uint32_t> Number(std::string_view text, std::uint32_t most) {
    std::uint32_t out = 0;
    if (text.empty() || text.size() > 6) return std::nullopt;
    for (const char c : text) {
        if (c < '0' || c > '9') return std::nullopt;
        out = out * 10 + static_cast<std::uint32_t>(c - '0');
    }
    return out <= most ? std::optional(out) : std::nullopt;
}

inline Shot ShotOf(const std::string& actor, const std::string& word) {
    Shot out;
    if (word == "lasting_beam") {
        out.word = Word::beam;
    } else if (word == "shared") {
        // The server and every other game refuse a made actor that is no known shot (coop/protocol spawn_guard), and
        // count it toward the auto-kick: such a clone is never sent.
        if (coop::protocol::spawn_guard::KindOf(actor, false) == coop::protocol::spawn_guard::Kind::shot) {
            out.word = Word::shared;
        } else {
            out.note = "shared, but the spawn guard does not know its name";
        }
    } else if (word != "per_player") {
        out.note = "unknown sync word " + word;
    }
    return out;
}
}  // namespace detail

// The file's set; none for another format, or without its two hashes.
inline std::optional<Set> Parse(const std::string& text) {
    std::istringstream lines(text);
    std::string line;
    const auto next = [&lines, &line] {
        if (!std::getline(lines, line)) return false;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return true;
    };
    if (!next() || line != kHead) return std::nullopt;
    Set out;
    bool built = false, extra = false;
    std::size_t shots = 0;
    while (next()) {
        const std::size_t space = line.find(' ');
        if (space == std::string::npos) continue;
        const std::string key = line.substr(0, space), rest = line.substr(space + 1);
        if (key == "source") {
            out.source = rest;
        } else if (key == "built") {
            const auto hash = detail::Hex(rest);
            if (!hash) return std::nullopt;
            out.built = *hash;
            built = true;
        } else if (key == "extra") {
            const auto hash = detail::Hex(rest);
            if (!hash && rest != "-") return std::nullopt;
            out.extra = hash.value_or(Digest{});
            out.bits = static_cast<std::uint8_t>((out.bits & ~bits::extra) | (hash ? bits::extra : 0));
            extra = true;
        } else if (key == "bits") {
            // (the extra bit is the extra line's to say)
            const auto n = detail::Number(rest, 7);
            if (!n) return std::nullopt;
            out.bits = static_cast<std::uint8_t>((out.bits & bits::extra) | (*n & (bits::custom | bits::enhanced)));
        } else if (key == "skipped") {
            out.skipped = detail::Number(rest, 999'999).value_or(0);
        } else if (key == "skip") {
            if (out.skipped_files.size() < 8) out.skipped_files.push_back(rest);
        } else if (key == "flag") {
            if (detail::Name(rest)) out.flags.insert(rest);
        } else if (key == "shot") {
            std::istringstream words(rest);
            std::string actor, maker, word, more;
            words >> actor >> maker >> word;
            if (++shots > kMaxShots || !detail::Name(actor) || !detail::Name(maker) || !maker.starts_with("Enemy_") ||
                !detail::Name(word) || (words >> more)) {
                ++out.bad;
                continue;
            }
            Shot shot = detail::ShotOf(actor, word);
            const auto [it, fresh] = out.shots.try_emplace(actor, shot);
            if (!fresh && it->second.word != shot.word) {
                it->second.word = Word::each;
                it->second.note = "its makers name different sync words";
            }
            it->second.makers.push_back(maker);
        }
    }
    return built && extra ? std::optional(std::move(out)) : std::nullopt;
}

// Whether the file says only that this kit does not know the manifest's format.
inline bool SaysUnknown(const std::string& text) {
    std::istringstream lines(text);
    std::string line;
    bool head = false;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!std::exchange(head, true) && line != kHead) return false;
        if (line == kUnknown) return true;
    }
    return false;
}

// The set from now on. Asked on the game's threads without a lock, and the tables' views live on: a set once put here
// is kept (a new one only when it differs). True when it changed, or was never said before.
inline bool Put(std::optional<Set> set) {
    static std::mutex mutex;
    static std::vector<std::unique_ptr<const Set>> kept;
    static bool said = false;
    std::lock_guard lock(mutex);
    const bool first = !said;
    said = true;
    const Set* now = detail::g_set.load(std::memory_order_relaxed);
    if (now != nullptr ? set && *now == *set : !set) return first;
    if (!set) {
        detail::g_set.store(nullptr, std::memory_order_release);
        return true;
    }
    kept.push_back(std::make_unique<const Set>(std::move(*set)));
    detail::g_set.store(kept.back().get(), std::memory_order_release);
    return true;
}

// Reads `file` (UTF-8) and puts it; a missing or unusable file puts none. As Put.
inline bool Load(const std::string& file) {
    std::optional<Set> set;
    bool unknown = false;
    if (!file.empty()) {
        const std::filesystem::path path(std::u8string(file.begin(), file.end()));
        std::error_code ec;
        const auto size = std::filesystem::file_size(path, ec);
        if (!ec && size <= kMaxBytes) {
            std::ifstream in(path, std::ios::binary);
            const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
            set = Parse(text);
            unknown = !set && SaysUnknown(text);
        }
    }
    detail::g_unknown.store(unknown, std::memory_order_relaxed);
    return Put(std::move(set));
}

// The set this game plays with; null: none.
inline const Set* Now() { return detail::g_set.load(std::memory_order_acquire); }

// Whether the enemy source that is on has a manifest of a format this kit does not know (as of the last Load).
inline bool Unknown() { return detail::g_unknown.load(std::memory_order_relaxed); }

// The row of a cloned projectile; null for any other actor.
inline const Shot* ShotOf(std::string_view actor) {
    const Set* set = Now();
    if (set == nullptr) return nullptr;
    const auto it = set->shots.find(actor);
    return it == set->shots.end() ? nullptr : &it->second;
}

// Whether the build added this game data flag.
inline bool HasFlag(std::string_view name) {
    const Set* set = Now();
    return set != nullptr && set->flags.contains(name);
}

inline std::string HexOf(const Digest& digest, std::size_t bytes = 32) {
    std::string out;
    for (std::size_t i = 0; i < bytes && i < digest.size(); ++i) {
        out += "0123456789abcdef"[digest[i] >> 4];
        out += "0123456789abcdef"[digest[i] & 15];
    }
    return out;
}

// What HELLO says of the set (phase 3: the server lets a joiner in only with the host's); none: no set.
inline std::optional<coop::protocol::EnemyFiles> ForHello() {
    using Files = coop::protocol::EnemyFiles;
    static_assert(bits::custom == Files::kCustom && bits::enhanced == Files::kEnhanced && bits::extra == Files::kExtra);
    const Set* set = Now();
    if (set == nullptr) return std::nullopt;
    return Files{set->built, set->extra, set->bits};
}

// The log's lines about the set (after "coop: enemies: ").
inline std::vector<std::string> Lines() {
    const Set* set = Now();
    if (set == nullptr) return {Unknown() ? "none: the list is of a newer format than this kit knows" : "none"};
    std::vector<std::string> out;
    out.push_back("from " + set->source + ": built " + HexOf(set->built, 8) + ", extra " +
                  ((set->bits & bits::extra) != 0 ? HexOf(set->extra, 8) : std::string("none")) +
                  ((set->bits & bits::custom) != 0 ? ", custom" : "") +
                  ((set->bits & bits::enhanced) != 0 ? ", enhanced" : "") + ", " + std::to_string(set->shots.size()) +
                  " cloned shots, " + std::to_string(set->flags.size()) + " flags");
    if (set->bad != 0) out.push_back(std::to_string(set->bad) + " shot lines left out (unreadable, or over 64)");
    for (const auto& [actor, shot] : set->shots) {
        if (!shot.note.empty()) out.push_back(actor + ": each game keeps its own (" + shot.note + ")");
    }
    if (set->skipped != 0) {
        std::string names;
        for (const std::string& f : set->skipped_files) names += (names.empty() ? ": " : ", ") + f;
        out.push_back("the randomizer left out " + std::to_string(set->skipped) + " enemy files" + names);
    }
    return out;
}

}  // namespace CoopEnemySet
