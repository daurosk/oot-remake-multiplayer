// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_hv_mode.h"

#include <mutex>

#include "coop_race_mode.h"

namespace CoopHvMode {
namespace {
namespace proto = coop::protocol;
std::mutex g_mutex;
proto::HvSettings g_choice;
proto::HvSettings g_told;
bool g_hosting = false;
bool g_in_session = false;
}  // namespace

void SetChoice(const proto::HvSettings& s) {
    std::lock_guard lock(g_mutex);
    g_choice = s;
}

proto::HvSettings Choice() {
    std::lock_guard lock(g_mutex);
    return g_choice;
}

void OnWelcomed(bool hosting) {
    std::lock_guard lock(g_mutex);
    g_in_session = true;
    g_hosting = hosting;
    g_told = proto::HvSettings{};
}

void OnHosting() {
    std::lock_guard lock(g_mutex);
    // A host after a migration: the server keeps the session's values; ours count from our next change.
    if (!g_hosting) g_choice = g_told;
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
}

proto::HvSettings InForce() {
    std::lock_guard lock(g_mutex);
    if (!g_in_session) return proto::HvSettings{};
    proto::HvSettings s = g_hosting ? g_choice : g_told;
    if (CoopRaceMode::InForce()) s.on = false;   // (a race shares no enemy: the two are never both on)
    return s;
}

std::vector<proto::ModSetting> AsSettings() { return proto::hv_wire_entries(InForce()); }

bool OwnKey(const proto::ModSetting& s) {
    return s.mod_id == proto::kHvModId && (s.key == "heroes_villains" || s.key.rfind("hv_", 0) == 0);
}

}  // namespace CoopHvMode
