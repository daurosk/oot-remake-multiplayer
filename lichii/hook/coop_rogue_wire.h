// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the wire of the run's features (design-trial-six-merge-0153 section 1; docs/protocol.md, MOD_DATA).
// Pure: no emulator code (tests/lichii/rogue_wire_test.cpp).
//
// They share one mod id of their own, "coop.trial" ("coop" has one free key left, planned for another feature), refused
// to real mods as "coop" is (hookshot/src/coop_mod_plugins.cpp). No message id and no protocol change: an older server
// keeps and relays any well-formed id, an older game never reads it.
//
// The rules of every key:
//  - The run owner's keys begin with the head: u8 version (1), u8 run tag (RunTag). A reader takes a value only of its
//    own run's tag. "ask" (each player's own) begins with the version alone.
//  - Fields are only ever ADDED AT THE END: a reader takes any version from 1 whose body is at least as long as the
//    fields it knows, and ignores the rest. Version 0 or a shorter value is no value. A layout that must change gets a
//    new key name.
//  - No key: the feature is off in that run. Length 0: cleared.
#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "coop_rogue_run.h"   // OutTag

namespace CoopRogueWire {

using Bytes = std::vector<std::uint8_t>;

inline constexpr std::string_view kModId = "coop.trial";
// Co-op's own mod ids: no mod gets their data channel.
constexpr bool OwnId(std::string_view id) { return id == "coop" || id == kModId || id == "coop.card"; }

// The run owner's keys (bodies after the head), then each player's own. 3 of the id's 8 keys are free.
inline constexpr std::string_view kShrineKey = "shrine";   // body 6 to 36: levels u8[5], n u8, n x 10 bytes
inline constexpr std::string_view kChestKey = "chest";     // body 21
inline constexpr std::string_view kPotsKey = "pots";       // body 20
inline constexpr std::string_view kTallyKey = "tally";     // body 62
inline constexpr std::string_view kAskKey = "ask";         // each player: version, then 5 bytes

inline constexpr std::uint8_t kVersion = 1;
inline constexpr std::size_t kHeadSize = 2;      // version, run tag
inline constexpr std::size_t kAskHeadSize = 1;   // version
inline constexpr std::size_t kMostValue = 64;    // (coop::protocol::kMaxModDataBytes)
inline constexpr std::size_t kMostBody = kMostValue - kHeadSize;

// A run id's tag in the head: OutTag's low byte, never 0.
inline std::uint8_t RunTag(std::uint32_t run_id) {
    const auto t = static_cast<std::uint8_t>(CoopRogue::OutTag(run_id) & 0xffu);
    return t == 0 ? std::uint8_t{1} : t;
}

namespace detail {
inline Bytes Join(std::initializer_list<std::uint8_t> head, std::span<const std::uint8_t> body) {
    if (body.empty() || head.size() + body.size() > kMostValue) return {};
    Bytes b(head);
    b.insert(b.end(), body.begin(), body.end());
    return b;
}
inline std::optional<std::span<const std::uint8_t>> Body(std::span<const std::uint8_t> value, std::size_t head,
                                                         std::size_t least) {
    if (value.size() < head + least || value.size() <= head || value[0] == 0) return std::nullopt;
    return value.subspan(head);
}
}  // namespace detail

// The owner's value of a body (empty, the cleared value: no body, or one too long to send).
inline Bytes Pack(std::uint32_t run_id, std::span<const std::uint8_t> body) {
    return detail::Join({kVersion, RunTag(run_id)}, body);
}
// Its body as a reader in run 'run_id' takes it, at least 'least' bytes; nothing: no value for us.
inline std::optional<std::span<const std::uint8_t>> Read(std::span<const std::uint8_t> value, std::uint32_t run_id,
                                                         std::size_t least) {
    const auto body = detail::Body(value, kHeadSize, least);
    return body && value[1] == RunTag(run_id) ? body : std::nullopt;
}
// A player's own value ("ask"): the version, no tag.
inline Bytes PackAsk(std::span<const std::uint8_t> body) { return detail::Join({kVersion}, body); }
inline std::optional<std::span<const std::uint8_t>> ReadAsk(std::span<const std::uint8_t> value, std::size_t least) {
    return detail::Body(value, kAskHeadSize, least);
}

}  // namespace CoopRogueWire
