// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_hv_mode.h"

#include <mutex>
#include <optional>

#include "coop_race_mode.h"
#include "coop_rogue_run.h"

namespace CoopHvMode {
namespace {
namespace proto = coop::protocol;
std::mutex g_mutex;
proto::HvSettings g_choice;
std::optional<proto::HvSettings> g_taken_over;  // the session's values a host after a migration goes on with, never our own choice
proto::HvSettings g_told;
bool g_hosting = false;
bool g_in_session = false;
proto::HvStage g_stage = proto::HvStage::off;
std::uint32_t g_setup = 0;
}  // namespace

void SetChoice(const proto::HvSettings& s) {
    std::lock_guard lock(g_mutex);
    g_choice = s;
    g_taken_over.reset();
}

proto::HvSettings Choice() {
    std::lock_guard lock(g_mutex);
    return g_in_session && g_taken_over ? *g_taken_over : g_choice;
}

void OnWelcomed(bool hosting, bool rejoined) {
    std::lock_guard lock(g_mutex);
    if (!rejoined) g_taken_over.reset();  // (a rejoined host goes on with the session's values)
    g_in_session = true;
    g_hosting = hosting;
    g_told = proto::HvSettings{};
    g_stage = proto::HvStage::off;
    g_setup = 0;
}

void OnHosting() {
    std::lock_guard lock(g_mutex);
    // A host after a migration: the server keeps the session's values; ours count from our next change.
    // (kept beside our own choice: alone again, a mode we never chose refused Trial of Courage's Start)
    if (!g_hosting) g_taken_over = g_told;
    g_hosting = true;
}

void OnHostSettings(const std::vector<proto::ModSetting>& settings) {
    std::lock_guard lock(g_mutex);
    g_told = proto::hv_settings_of(settings);
}

void OnLeft() {
    std::lock_guard lock(g_mutex);
    g_in_session = false;
    g_hosting = false;
    g_told = proto::HvSettings{};
    g_stage = proto::HvStage::off;
    g_setup = 0;
}

void OnSetup(const proto::HvSetup& m) {
    std::lock_guard lock(g_mutex);
    if (!g_in_session) return;
    g_stage = m.stage;
    g_setup = m.number;
}

proto::HvStage Stage() {
    std::lock_guard lock(g_mutex);
    return g_in_session ? g_stage : proto::HvStage::off;
}

std::uint32_t SetupNumber() {
    std::lock_guard lock(g_mutex);
    return g_setup;
}

proto::HvSettings Wanted() {
    std::lock_guard lock(g_mutex);
    if (!g_in_session) return proto::HvSettings{};
    proto::HvSettings s = g_hosting ? g_taken_over.value_or(g_choice) : g_told;
    if (CoopRaceMode::InForce()) s.on = false;   // (a race shares no enemy: the two are never both on)
    if (CoopRogue::RunOn()) s.on = false;        // (design-rogue-core 4.6: one game mode at a time)
    return s;
}

proto::HvSettings InForce() {
    proto::HvSettings s = Wanted();   // (a race shares no enemy: the two are never both on)
    std::lock_guard lock(g_mutex);
    // design-hv-setup-menu-0144: wanted is only staged; in force once the host's Start passed the server's check.
    if (g_stage != proto::HvStage::started) s.on = false;
    return s;
}

bool SidesOpen() { return Wanted().on; }   // (a guest joining a staged setup is told no stage, only the host's on)

std::vector<proto::ModSetting> AsSettings() { return proto::hv_wire_entries(Wanted()); }

bool OwnKey(const proto::ModSetting& s) {
    return s.mod_id == proto::kHvModId && (s.key == "heroes_villains" || s.key.rfind("hv_", 0) == 0);
}

}  // namespace CoopHvMode
