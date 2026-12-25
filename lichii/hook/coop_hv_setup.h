// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains setup (design-hv-setup-menu-0144), the pure part: what this game's puppet pack holds for the mode
// (HV_READY, from coop_puppet.json's "hv" key, tools/puppet_pack/build.py), the one "hv setup:" line every log and chat
// gets on a Start, and the "hv preflight: <player> <check> fail" lines when a check turns red. The server decides; this
// only words it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/heroes_villains.hpp"
#include "coop/protocol/messages.hpp"

namespace CoopHvSetup {

// What the pack made, from every mod folder's coop_puppet.json text: the spirit piece when any manifest's "hv" says
// "spirit": true; the kinds: every coop::protocol::kHvKinds name in an "hv" "kinds" list. No "hv" key anywhere (a pack
// older than 0.15.0): neither bit, every kind missing.
coop::protocol::HvReady PackReport(const std::vector<std::string>& manifests);

struct SetupFacts {
    std::uint32_t number = 0;
    std::uint8_t flags = 0;          // coop::protocol::kHvSetupTestAlone
    bool staged = false;             // not started yet (Copy setup before Start): "ready to start" after the number
    std::string release;             // this game's co-op release ("" unknown)
    std::string place;               // "" the whole world
    struct Side {
        std::string name;
        bool villain = false;
    };
    std::vector<Side> sides;
    coop::protocol::HvSettings rules;
    std::string difficulty;          // CoopDifficulty's words, "" unknown
    std::string seed;                // the randomizer seed word, "" none
    std::size_t mods = 0;
};
// "hv setup: #3 kit 0.15.0 protocol 27 place world sides Link=H,Zelda=V villains auto rules Casual rounds off
// difficulty Normal seed none mods 2" (one line; "test alone" after the number with that flag, "ready to start" for a
// staged setup).
std::string SetupLine(const SetupFacts& f);

// The checks that turned red since the last HV_PREFLIGHT (none before: every one is new), each
// "hv preflight: <name> <check> fail"; name_of names a player number.
template <typename NameOf>
std::vector<std::string> NewFails(const coop::protocol::HvPreflight* before, const coop::protocol::HvPreflight& now,
                                  NameOf name_of) {
    std::vector<std::string> out;
    for (const auto& p : now.players) {
        std::uint16_t was = 0;
        if (before != nullptr) {
            for (const auto& b : before->players) {
                if (b.player == p.player) was = b.bits;
            }
        }
        for (std::uint16_t bit = 1; bit <= coop::protocol::kHvCheckAll; bit = static_cast<std::uint16_t>(bit << 1)) {
            if ((p.bits & bit) != 0 && (was & bit) == 0) {
                out.push_back("hv preflight: " + std::string(name_of(p.player)) + " " +
                              std::string(coop::protocol::hv_check_word(bit)) + " fail");
            }
        }
    }
    return out;
}

// The /hv chat command (the setup page's Start, Test alone and Stop rows send it): "/hv start", "/hv start alone",
// "/hv stop"; anything else after /hv is bad. Not /hv: nothing.
enum class Command : std::uint8_t { start, start_alone, stop, bad };
std::optional<Command> ParseCommand(std::string_view text);
// What a player who is not the host reads for a start or stop, whatever the stage (the server drops theirs without an
// answer); "" for bad, which has its own line for everyone.
std::string NotHostLine(Command c);

// The first line that holds a Start back, "" when it may go (coop::protocol::hv_start_ok): this player's own, the
// session's, then another player's. flags: kHvSetupTestAlone. The setup page's grey Start and a refused /hv start.
std::string FirstFail(const coop::protocol::HvPreflight& p, std::uint8_t flags, std::uint8_t self,
                      const std::function<std::string(std::uint8_t)>& name_of);

// This player's own failing checks of an HV_PREFLIGHT, as the page and chat word them, first failing first, each once.
std::vector<std::string> OwnLines(const coop::protocol::HvPreflight& p, std::uint8_t self);

}  // namespace CoopHvSetup
