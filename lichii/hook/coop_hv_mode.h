// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains, the host's settings (docs/heroes-villains.md "Host options"; the values and their parsing in
// coop/protocol/heroes_villains.hpp). As the other host settings (coop_pause_world_mode.h): the host's choice is saved
// in coop-options.ini (hv_* lines; no line: the default) and goes to the guests in the host's MOD_SETTINGS (491) under
// mod id "coop". Unlike them, a host's change counts at once: the server takes the new values (a change while a round
// runs at the next round), so the host's choice is in force while it hosts. The server holds the session's values.
#pragma once

#include <vector>

#include "coop/protocol/heroes_villains.hpp"
#include "coop/protocol/messages.hpp"

namespace CoopHvMode {

// This player's own choice (the menu, coop-options.ini); in force at once while it hosts. Any thread.
void SetChoice(const coop::protocol::HvSettings& s);
coop::protocol::HvSettings Choice();
// The connection events (CoopModShare, the network thread), as CoopPauseWorldMode's.
void OnWelcomed(bool hosting);
void OnHosting();
void OnHostSettings(const std::vector<coop::protocol::ModSetting>& settings);
void OnLeft();
// The settings in force for this session (the defaults, mode off, outside one or until told). Any thread.
coop::protocol::HvSettings InForce();
// The entries a host sends (coop::protocol::hv_wire_entries).
std::vector<coop::protocol::ModSetting> AsSettings();
// A host's entry that is ours (mod id "coop", key heroes_villains or hv_*): a mod cannot give it.
bool OwnKey(const coop::protocol::ModSetting& s);

}  // namespace CoopHvMode
