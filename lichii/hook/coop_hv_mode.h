// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains, the host's settings (docs/heroes-villains.md "Host options"; the values and their parsing in
// coop/protocol/heroes_villains.hpp). As the other host settings (coop_pause_world_mode.h): the host's choice is saved
// in coop-options.ini (hv_* lines; no line: the default) and goes to the guests in the host's MOD_SETTINGS (491) under
// mod id "coop". design-hv-setup-menu-0144: "on" only stages the mode (the host wants it); it is in force once the
// host's Start passed the server's check (HV_SETUP 589, stage started). The server holds the session's values.
#pragma once

#include <cstdint>
#include <vector>

#include "coop/protocol/heroes_villains.hpp"
#include "coop/protocol/messages/session.hpp"

namespace CoopHvMode {

// This player's own choice (the menu, coop-options.ini); the session's values while it hosts. Any thread.
void SetChoice(const coop::protocol::HvSettings& s);
coop::protocol::HvSettings Choice();
// The connection events (CoopModShare, the network thread), as CoopPauseWorldMode's.
void OnWelcomed(bool hosting, bool rejoined = false);  // rejoined: the same session again after a drop
void OnHosting();
void OnHostSettings(const std::vector<coop::protocol::ModSetting>& settings);
void OnLeft();
// The server's HV_SETUP (the network thread): the stage, off outside a session.
void OnSetup(const coop::protocol::HvSetup& m);
coop::protocol::HvStage Stage();
std::uint32_t SetupNumber();
// The session's values as the host wants them (on: staged or started), the defaults outside one. Any thread.
coop::protocol::HvSettings Wanted();
// The settings in force for this session: Wanted() with on only once started (the defaults, mode off, outside one or
// until told). Any thread.
coop::protocol::HvSettings InForce();
// A side can be picked (SIDE_PICK, SIDE_SET): the mode staged or started. The host's Start needs a Hero and a Villain,
// so the picks come before it. Any thread.
bool SidesOpen();
// The entries a host sends (coop::protocol::hv_wire_entries): its wish, on = staged.
std::vector<coop::protocol::ModSetting> AsSettings();
// A host's entry that is ours (mod id "coop", key heroes_villains or hv_*): a mod cannot give it.
bool OwnKey(const coop::protocol::ModSetting& s);

}  // namespace CoopHvMode
