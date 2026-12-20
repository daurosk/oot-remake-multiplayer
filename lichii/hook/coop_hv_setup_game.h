// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains setup on the network (design-hv-setup-menu-0144; the wording in coop_hv_setup.h): this game's
// pack report (HV_READY 586) after each WELCOME, the server's check (HV_PREFLIGHT 587) and stage (HV_SETUP 589) kept
// for the setup page, the "hv setup:" and "hv preflight:" lines, and the host's Start and Stop.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages.hpp"

namespace coop::host {
class Session;
}
namespace coop::net {
class Client;
struct Event;
}

namespace CoopHvSetupGame {

// The connection's events (the network thread).
void OnEvent(const coop::net::Event& event, coop::net::Client& client);
// The chat lines since the last call. Any thread.
std::vector<std::string> TakeLines();

struct View {
    coop::protocol::HvStage stage = coop::protocol::HvStage::off;
    std::uint32_t number = 0;
    std::optional<coop::protocol::HvPreflight> preflight;  // the server's last check (none: not told yet)
    std::uint8_t self = 0;                                 // this game's player number
    bool starting = false;                                 // a Start sent, no answer yet
};
View Now();

// A chat line: true when it was /hv (handled here): "/hv start", "/hv start alone" (kHvSetupTestAlone), "/hv stop", the
// setup page's Start, Test alone and Stop rows. Its answer shows as a chat line. Any thread.
bool OnChat(std::string_view text, coop::host::Session& session);
// The host's Start (flags: kHvSetupTestAlone) and Stop; false when not connected. Any thread.
bool Start(coop::host::Session& session, std::uint8_t flags);
bool Stop(coop::host::Session& session);
// The setup page's Copy setup (Phase 3): a started setup's "hv setup:" line exactly as logged on its Start; a staged one's
// line now ("hv setup: #n ready to start ..."); "" with the mode off or no session. Any thread.
std::string CopyLine();

}  // namespace CoopHvSetupGame
