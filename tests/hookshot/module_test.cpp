// SPDX-License-Identifier: GPL-3.0-or-later
// The Hookshot module (hookshot/src) and our patch to Hookshot
// (hookshot/patches): what can be checked without the game.
#include <doctest/doctest.h>
#include "coop_test_paths.hpp"

#include <array>
#include <thread>
#include <memory>
#include <chrono>
#include <atomic>
#include <cctype>
#include <cstddef>
#include <cstring>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <set>
#include <string>
#include <vector>

#include "coop_boss_native.h"
#include "coop_dbno_body.h"
#include "coop_counters.h"
#include "coop_world.h"
#include "coop_hold.h"
#include "coop_exit_thread.h"
#include "coop_hookshot.h"
#include "coop_null_page.h"
#include "coop_longshot_menu.h"
#include "hos_coop_save_load.h"
#include "hos_coop_crash.h"
#include "hos_coop_sound.h"
#include "hos_coop_pane_body.h"
#include "hos_coop_minimap_move.h"
#include "hos_coop_pane_text.h"
#include "hos_coop_world.h"
#include "hos_coop_item_read.h"   // (patch 0098)
#include "coop_item_read.h"
#include "hos_coop_actors.h"
#include "hos_coop_nodes.h"
#include "hos_coop_gauge_intake.h"
#include "hos_coop_bosses.h"
#include "hos_coop_boss_orders.h"
#include "hos_coop_boss_tiles.h"
#include "hos_coop_boss_shield.h"
#include "coop_boss_shield.h"
#include "coop_native_guard.h"
#include "hos_coop_pose_world.h"
#include "hos_coop_boss_shooter.h"
#include "hos_coop_crawl.h"
#include "hos_coop_pose_play.h"
#include "hos_coop_pose_play2.h"
#include "hos_coop_equip_skip.h"
#include "hos_coop_item_step.h"
#include "hos_coop_pose_slot.h"
#include "hos_coop_crawl_camera.h"
#include "hos_coop_event_pause.h"
#include "hos_coop_event_veto.h"
#include "hos_coop_kill_count.h"
#include "hos_coop_navi_pos.h"
#include "hos_coop_navi_pick.h"
#include "hos_coop_attention_pick.h"
#include "hos_coop_crawl_turn.h"
#include "hos_coop_steer_move.h"
#include "hos_coop_navi_glow.h"
#include "hos_coop_home.h"
#include "hos_coop_ini.h"
#include "coop_game_setting.h"
#include "coop_i18n.h"
#include "coop_boss_orders.h"
#include "coop_navi_pos.h"
#include "coop_shooter_probe.h"
#include "coop_svc.h"
#include "coop_voice_table.h"

namespace {

std::string ReadFile(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    std::string text = s.str();
    std::string out;  // without carriage returns
    for (const char c : text) {
        if (c != '\r') out += c;
    }
    return out;
}

const std::filesystem::path kRepo = std::filesystem::path(COOP_TEST_SOURCE_DIR) / "..";

std::string Patch() {
    return ReadFile(kRepo / "hookshot" / "patches" / "0001-coop-bridge.patch");
}

// Where the module's next wrap branch starts after the one at `from` (npos: none): a source check reads only its own
// branch, whichever branch a later patch puts after it (rows 44 + 337: 0055's branch, with its Write, went between
// 0051's and 0046's, and 0051's "no Write" check read it).
std::size_t NextWrapBranch(const std::string& module, std::size_t from) {
    return from == std::string::npos ? std::string::npos : module.find("\n    if (id == HOS_COOP_WRAP_", from + 1);
}

// The lines a patch adds to a new file, without their '+'.
std::string NewFile(const std::string& patch, const std::string& path) {
    const auto start = patch.find("+++ b/" + path + "\n");
    REQUIRE(start != std::string::npos);
    auto at = patch.find("@@", start);
    at = patch.find('\n', at) + 1;
    std::string out;
    while (at < patch.size()) {
        const auto end = patch.find('\n', at);
        const std::string line = patch.substr(at, end - at);
        if (line.empty() || line[0] != '+') break;
        out += line.substr(1) + "\n";
        at = end + 1;
    }
    return out;
}

// `text` without the lines `patch` adds to `path` (each once, the first match): what it was before that patch.
std::string WithoutAddedLines(std::string text, const std::string& patch, const std::string& path) {
    const std::size_t from = patch.find("diff --git a/" + path + " ");
    if (from == std::string::npos) return text;
    const std::size_t to = patch.find("\ndiff --git a/", from + 1);
    std::istringstream in(patch.substr(from, to == std::string::npos ? std::string::npos : to - from));
    for (std::string line; std::getline(in, line);) {
        if (line.size() < 1 || line[0] != '+' || line.rfind("+++", 0) == 0) continue;
        const std::string whole = line.substr(1) + "\n";
        const std::size_t at = text.find(whole);
        if (at != std::string::npos) text.erase(at, whole.size());
    }
    return text;
}

// `text` with a later patch's hunks for `path` applied (unified diff: context
// ' ', removed '-', added '+' lines; each hunk at its "@@ -line" in the text
// as the earlier hunks left it). Empty when a hunk does not match.
std::string Applied(const std::string& text, const std::string& patch, const std::string& path) {
    std::vector<std::string> lines;
    for (std::size_t at = 0; at < text.size();) {
        const auto end = text.find('\n', at);
        lines.push_back(text.substr(at, end - at));
        at = end == std::string::npos ? text.size() : end + 1;
    }
    auto at = patch.find("+++ b/" + path + "\n");
    REQUIRE(at != std::string::npos);
    at = patch.find('\n', at) + 1;
    long shift = 0;
    while (at < patch.size() && patch.compare(at, 3, "@@ ") == 0) {
        const long old_start = std::stol(patch.substr(at + 4));
        at = patch.find('\n', at) + 1;
        std::size_t pos = static_cast<std::size_t>(old_start - 1 + shift);
        while (at < patch.size()) {
            const auto end = patch.find('\n', at);
            const std::string line = patch.substr(at, end - at);
            if (line.empty() || (line[0] != ' ' && line[0] != '-' && line[0] != '+')) break;
            if (line[0] == '+') {
                lines.insert(lines.begin() + static_cast<long>(pos++), line.substr(1));
                ++shift;
            } else {
                if (pos >= lines.size() || lines[pos] != line.substr(1)) return {};
                if (line[0] == '-') {
                    lines.erase(lines.begin() + static_cast<long>(pos));
                    --shift;
                } else {
                    ++pos;
                }
            }
            at = end + 1;
        }
    }
    std::string out;
    for (const auto& l : lines) out += l + "\n";
    return out;
}

}  // namespace

TEST_CASE("hookshot: the API header in our patches is hookshot/src's") {
    // 0001 makes it, 0004 (the title menu), 0032 (the Settings tab) and 0071 (the local pace's frame_cap) add to it.
    const std::string first = NewFile(Patch(), "host/hos_coop_api.h");
    const std::string title = ReadFile(kRepo / "hookshot" / "patches" / "0004-coop-title-menu.patch");
    const std::string settings = ReadFile(kRepo / "hookshot" / "patches" / "0032-coop-settings.patch");
    const std::string frame_cap = ReadFile(kRepo / "hookshot" / "patches" / "0071-coop-frame-cap.patch");
    const std::string made = Applied(Applied(Applied(first, title, "host/hos_coop_api.h"), settings,
                                             "host/hos_coop_api.h"),
                                     frame_cap, "host/hos_coop_api.h");
    CHECK_FALSE(made.empty());  // every hunk applied
    // Longshot v4: patches-v4 0002 makes the same header, and 0022 adds host_sym (design-longshot4-p4 R1) as the last
    // member, which the module reads only when the table's size covers it (a v3 bridge's table ends at frame_cap).
    const std::string v4 = NewFile(ReadFile(kRepo / "hookshot" / "patches-v4" / "0002-coop-v4-frame-sites.patch"),
                                   "host/hos_coop_api.h");
    CHECK(v4 == made);
    const std::string host_sym = ReadFile(kRepo / "hookshot" / "patches-v4" / "0022-coop-v4-host-save.patch");
    const std::string v4_made = Applied(v4, host_sym, "host/hos_coop_api.h");
    CHECK_FALSE(v4_made.empty());
    CHECK(v4_made == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_api.h"));
    CHECK(Applied(made, host_sym, "host/hos_coop_api.h") == v4_made);
}

TEST_CASE("hookshot: patch 0032 hands the module the Insert menu's settings, the control bridge's own two") {
    const std::string p = ReadFile(kRepo / "hookshot" / "patches" / "0032-coop-settings.patch");
    CHECK(p.find("+    api.setting = bridge_setting, api.setting_set = bridge_setting_set;") != std::string::npos);
    CHECK(p.find("+    if (!out || !rx_control_setting(index, &s)) return 0;") != std::string::npos);
    // (the control bridge's own answer: 1 set, 0 no such row, -1 fixed, -2 unreachable; never a -1 or -2 as set)
    CHECK(p.find("+    const int r = rx_control_setting_set(key, value, &s);\n+    if (r && out) setting_copy(out, &s);\n"
                 "+    return r;") != std::string::npos);
    CHECK(p.find("+_Static_assert(sizeof(HosCoopSetting) == sizeof(HosControlSetting)") != std::string::npos);
    // (the bridge, the API header and the microphones' list: no lift hook)
    CHECK(p.find("diff --git a/nx2/") == std::string::npos);
    CHECK(p.find("diff --git a/host/oot_menu.c") == std::string::npos);   // (five tabs: the mouse's own table)
    // The microphones listed as the menu lists them when it opens, at an enumeration's start, when their count moved.
    // (Longshot 3.1: the microphones live in gpu/vk/menu/audio.cpp, mics_as_now)
    CHECK(p.find("+    if (index == 0) mics_as_now();") != std::string::npos);
    CHECK(p.find("+    if (!can_mic() || std::chrono::steady_clock::now() - asked < std::chrono::seconds(2)) return;") !=
          std::string::npos);
    CHECK(p.find("+    if (std::min(host->mic_count(), kMaxMics) != mic_listed) refresh_mics();") != std::string::npos);
    // A key the bridge handed out cut to 31 bytes is the row's it starts.
    CHECK(p.find("+    while (i < (int)std::size(rows) && !(bridge_row(i) && bridge_key_is(ini_key(rows[i]), key))) i++;") !=
          std::string::npos);
    // The module's table reads them only when the exe's table is that long (an older Hookshot goes without).
    static_assert(offsetof(HosCoopApi, setting) > offsetof(HosCoopApi, scratch));
    static_assert(offsetof(HosCoopApi, setting_set) > offsetof(HosCoopApi, setting));
    static_assert(offsetof(HosCoopApi, frame_cap) > offsetof(HosCoopApi, setting_set));   // patch 0071: the last field
    static_assert(sizeof(HosCoopSetting) == 32 + 48 + 64 + 16 + 6 * sizeof(int));
}

TEST_CASE("hookshot: patch 0004 hooks the title screen, hands the pad over and sets x8 for calls") {
    const std::string p = ReadFile(kRepo / "hookshot" / "patches" / "0004-coop-title-menu.patch");
    CHECK(p.find("+    if (connected && !played) buttons = hos_coop_pad_filter(buttons, stick);") != std::string::npos);
    CHECK(p.find("+    coop_title_hooks.install(lifter, img, build_id)") != std::string::npos);
    CHECK(p.find("+SITES = ((0x3406940, (0xf9401660, 0xb0004961), 1, 19),") != std::string::npos);
    CHECK(p.find("+    c->x[8] = (saved.x[31] - 0xb0) & ~0xfULL;") != std::string::npos);
    CHECK(p.find("+    coop_pad = (hos_coop_pad_fn)(void *)GetProcAddress(m, \"hos_coop_pad\");") != std::string::npos);
    CHECK(p.find("+    coop_title = (hos_coop_title_fn)(void *)GetProcAddress(m, \"hos_coop_title\");") != std::string::npos);
}

TEST_CASE("hookshot: the title menu needs patch 0004's table and can be turned off") {
    HosCoopApi api{};
    api.size = sizeof api;
    CHECK_FALSE(CoopHookshot::TitleMenuPossible(&api, ""));   // no scratch call
    api.scratch = [](void*, const void*, size_t) -> uint64_t { return 0; };
    CHECK(CoopHookshot::TitleMenuPossible(&api, ""));
    CHECK(CoopHookshot::TitleMenuPossible(&api, "1"));
    CHECK_FALSE(CoopHookshot::TitleMenuPossible(&api, "0"));
    api.size = offsetof(HosCoopApi, scratch);   // an older Hookshot's table
    CHECK_FALSE(CoopHookshot::TitleMenuPossible(&api, ""));
    CHECK_FALSE(CoopHookshot::TitleMenuPossible(nullptr, ""));
}

namespace {
// patches-v4 0044's field at the table's end (design-voice-linux P1): hookshot/src's header is v3 0009's and v4 0023's
// with exactly this appended.
const char* const kVoiceKeyHeld =
    "    /* (patches-v4 0044) Push to talk's key on Linux, where the module cannot read the game's keys itself: 1 while the\n"
    "       Windows virtual key vk is held and the game's window has the focus, any thread. NULL on Windows (the module reads\n"
    "       the key there, its own window checked). */\n"
    "    int (*key_held)(unsigned vk);\n";
std::string VoiceHeaderBefore0044() {
    std::string h = ReadFile(kRepo / "hookshot" / "src" / "hos_coop_voice.h");
    const auto at = h.find(kVoiceKeyHeld);
    REQUIRE(at != std::string::npos);
    return h.erase(at, std::strlen(kVoiceKeyHeld));
}
int g_held_vk = 0;
int FakeKeyHeld(unsigned vk) { return static_cast<int>(vk) == g_held_vk ? 1 : 0; }
int FakeMicList(char*, int, int) { return 0; }
void FakeMicChoose(const char*) {}
}  // namespace

TEST_CASE("hookshot: the voice header in patch 0009 is hookshot/src's") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0009-coop-voice.patch");
    CHECK(NewFile(patch, "host/hos_coop_voice.h") == VoiceHeaderBefore0044());   // (key_held: v4 0044 only)
    // The mixer's hunk and the module's exports it looks for.
    CHECK(patch.find("hos_coop_voice_mix(ch, vn, FRAME);") != std::string::npos);
    CHECK(patch.find("\"hos_coop_voice_attach\"") != std::string::npos);
    CHECK(patch.find("\"hos_coop_voice_render\"") != std::string::npos);
}

TEST_CASE("hookshot: patches-v4 0044 attaches the voice on Linux and appends key_held (design-voice-linux P1)") {
    const std::string v0023 = ReadFile(kRepo / "hookshot" / "patches-v4" / "0023-coop-v4-voice.patch");
    const std::string v0044 = ReadFile(kRepo / "hookshot" / "patches-v4" / "0044-coop-v4-voice-linux.patch");
    CHECK(NewFile(v0023, "host/hos_coop_voice.h") == VoiceHeaderBefore0044());
    // 0044 appends exactly hookshot/src's key_held lines after mic_choose.
    std::istringstream kh(kVoiceKeyHeld);
    std::string added = "     void (*mic_choose)(const char *name);\n";
    for (std::string line; std::getline(kh, line);) added += "+" + line + "\n";
    added += " } HosCoopVoiceApi;\n";
    CHECK(v0044.find(added) != std::string::npos);
    // The Linux-only branch is gone: the same attach on both; key_held filled only off Windows.
    CHECK(v0044.find("-#ifdef _WIN32\n     if (hos_coop_is_off()) {") != std::string::npos);
    CHECK(v0044.find("-    tried = 2;   /* (Linux: not yet; the module is a .so found another way) */") != std::string::npos);
    CHECK(v0044.find("+#ifndef _WIN32\n+    api.key_held = voice_key_held;") != std::string::npos);
    CHECK(v0044.find("GetForegroundWindow() && (GetAsyncKeyState((int)vk) & 0x8000)") != std::string::npos);
    // The module: Linux's key through the table, the Microphone row by mic_choose's own end (not the whole table's size).
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_voice_hookshot.cpp");
    CHECK(module.find("return CoopVoiceTable::KeyHeldByGame(g_voice, vk, false);") != std::string::npos);
    CHECK(module.find("if (CoopVoiceTable::HasMicChoose(api)) {") != std::string::npos);
    CHECK(module.find("sizeof(HosCoopVoiceApi)") == std::string::npos);
}

TEST_CASE("hookshot: the voice table's later fields count each by its own end (design-voice-linux P1)") {
    using namespace CoopVoiceTable;
    HosCoopVoiceApi api{};
    api.version = HOS_COOP_VOICE_VERSION;
    api.mic_list = FakeMicList;
    api.mic_choose = FakeMicChoose;
    api.key_held = FakeKeyHeld;
    g_held_vk = 0x56;   // V
    // A 0044 Linux game: all of it.
    api.size = sizeof api;
    CHECK(HasMicChoose(&api));
    CHECK(HasKeyHeld(&api));
    CHECK(KeyHeldByGame(&api, 0x56, false));
    CHECK_FALSE(KeyHeldByGame(&api, 0x42, false));   // another key
    CHECK_FALSE(KeyHeldByGame(&api, 0x56, true));    // the chat box takes the keys: typing is not talking
    CHECK_FALSE(KeyHeldByGame(&api, 0, false));
    CHECK_FALSE(KeyHeldByGame(&api, 0x156, false));
    g_held_vk = 0;
    CHECK_FALSE(KeyHeldByGame(&api, 0x56, false));   // not held
    g_held_vk = 0x56;
    // A game made before 0044 (every 0.14.x Windows game, any v3 game): the size ends at mic_choose. The Microphone row
    // stays; key_held is never read (past that game's table), so no key (open mic still works).
    api.size = static_cast<std::uint32_t>(offsetof(HosCoopVoiceApi, key_held));
    CHECK(HasMicChoose(&api));
    CHECK_FALSE(HasKeyHeld(&api));
    CHECK_FALSE(KeyHeldByGame(&api, 0x56, false));
    // Full size, key_held NULL (a 0044 Windows game): no key here (Windows reads its own).
    api.size = sizeof api;
    api.key_held = nullptr;
    CHECK(HasMicChoose(&api));
    CHECK_FALSE(HasKeyHeld(&api));
    CHECK_FALSE(KeyHeldByGame(&api, 0x56, false));
    // Older still: before mic_list (voice as before, the Insert menu's microphone).
    api.size = static_cast<std::uint32_t>(offsetof(HosCoopVoiceApi, mic_list));
    CHECK_FALSE(HasMicChoose(&api));
    CHECK_FALSE(HasMicChoose(nullptr));
    CHECK_FALSE(KeyHeldByGame(nullptr, 0x56, false));
}

TEST_CASE("hookshot: the patch's hook sites are the emulator cave's") {
    const std::string hooks = NewFile(Patch(), "nx2/coop_hooks.py");
    // The frame hook goes after the `mov x0, x20` before each of the cave's calls.
    for (const auto& h : CoopSvc::kHooks) {
        char site[64];
        std::snprintf(site, sizeof site, "(0x%llx, 0x%08x, ", static_cast<unsigned long long>(h.offset - 4), h.original);
        CHECK_MESSAGE(hooks.find(site) != std::string::npos, site);
    }
    char hold[48];
    std::snprintf(hold, sizeof hold, "HOLD_CALL = 0x%llx", static_cast<unsigned long long>(CoopHold::kHookOffset));
    CHECK(hooks.find(hold) != std::string::npos);
    char word[32];
    std::snprintf(word, sizeof word, "HOLD_WORDS = (0x%08x,", CoopHold::kHookOriginal);
    CHECK(hooks.find(word) != std::string::npos);
    CHECK(hooks.find("MAIN = 0x80020000") != std::string::npos);
}

TEST_CASE("hookshot: the module knows the game build by main's id as Hookshot gives it") {
    CHECK(CoopHookshot::BuildSupported("e0f3ccfaf50065ae4ea01eb5aeb13b1a"));
    CHECK(CoopHookshot::BuildSupported("E0F3CCFAF50065AE"));
    CHECK_FALSE(CoopHookshot::BuildSupported("d00e4f399e411d0613aa8d26b1c02fef"));
    CHECK_FALSE(CoopHookshot::BuildSupported("e0f3cc"));
    CHECK_FALSE(CoopHookshot::BuildSupported(""));
}

TEST_CASE("hookshot: Link-model puppets are not made (they crash Hookshot's game), the rest are") {
    // Plain and coloured, both ages: the crash is the same for all of them.
    CHECK(CoopHookshot::RefuseCreate("CoopPuppet_Child", false));
    CHECK(CoopHookshot::RefuseCreate("CoopPuppet_Adult", false));
    CHECK(CoopHookshot::RefuseCreate("CoopPuppet_Child_Red", false));
    CHECK(CoopHookshot::RefuseCreate("CoopPuppet_Adult_Cyan", false));
    // The fairy, the shot stand-ins, the ride copy (the game's own Epona) and a chosen other actor still are.
    CHECK_FALSE(CoopHookshot::RefuseCreate("Dm_Npc_Navi", false));
    CHECK_FALSE(CoopHookshot::RefuseCreate("CoopShot_Arrow", false));
    CHECK_FALSE(CoopHookshot::RefuseCreate("Animal_Epona_Adult", false));
    CHECK_FALSE(CoopHookshot::RefuseCreate("Animal_Cow_LinkHouse", false));
    CHECK_FALSE(CoopHookshot::RefuseCreate("", false));
    // LICHII_COOP_HOOKSHOT_LINK_PUPPETS=1: made again (to check a Hookshot fix).
    CHECK_FALSE(CoopHookshot::RefuseCreate("CoopPuppet_Child_Red", true));
}

TEST_CASE("hookshot: Link puppets follow the puppet guard in longshot.exe") {
    // Unset: on with patch 0002's guard in the exe, off without it.
    CHECK(CoopHookshot::AllowLinkPuppets("", true));
    CHECK_FALSE(CoopHookshot::AllowLinkPuppets("", false));
    // LICHII_COOP_HOOKSHOT_LINK_PUPPETS forces it either way.
    CHECK(CoopHookshot::AllowLinkPuppets("1", false));
    CHECK_FALSE(CoopHookshot::AllowLinkPuppets("0", true));
}

TEST_CASE("hookshot: no Link puppet where the null page could not be armed (player report 131)") {
    // Armed (or Linux): made. Not armed: refused, every held piece and the puppet's own update read through null.
    CHECK_FALSE(CoopHookshot::RefuseUnarmed("CoopPuppet_Child_Green", true, ""));
    CHECK(CoopHookshot::RefuseUnarmed("CoopPuppet_Child_Green", false, ""));
    CHECK(CoopHookshot::RefuseUnarmed("CoopPuppet_ChildQuiet_Red", false, "1"));
    // HOS_COOP_NULL_READS=0 asks for the faults (a test): still made.
    CHECK_FALSE(CoopHookshot::RefuseUnarmed("CoopPuppet_Adult", false, "0"));
    // Not a Link puppet (the fairy, gear): never refused here.
    CHECK_FALSE(CoopHookshot::RefuseUnarmed("Dm_Npc_Navi", false, ""));
    CHECK_FALSE(CoopHookshot::RefuseUnarmed("Weapon_Range_SlingShot", false, ""));
}

TEST_CASE("hookshot: the enemy forms arm the null page too (row 480)") {
    using CoopHookshot::NeedsNullPage;
    CHECK(NeedsNullPage("CoopPuppet_Child_Green"));
    CHECK(NeedsNullPage("CoopForm_Dinolfos"));
    CHECK(NeedsNullPage("CoopFormCopy_MiddleBoss_Lizalfos"));
    CHECK(NeedsNullPage("CoopFormFoe_Dinolfos"));
    // The game's own complete Player and the plain game actors: never.
    CHECK_FALSE(NeedsNullPage("CoopNative_Child_Pvp"));
    CHECK_FALSE(NeedsNullPage("Dm_Npc_Navi"));
    // Not armable: the form is refused, unless HOS_COOP_NULL_READS=0 asks for the faults.
    CHECK(CoopHookshot::RefuseUnarmed("CoopForm_Dinolfos", false, ""));
    CHECK_FALSE(CoopHookshot::RefuseUnarmed("CoopForm_Dinolfos", false, "0"));
    CHECK_FALSE(CoopHookshot::RefuseUnarmed("CoopForm_Dinolfos", true, ""));
    CHECK_FALSE(CoopHookshot::RefuseUnarmed("CoopNative_Child_Pvp", false, ""));
}

TEST_CASE("hookshot: the module's null page covers the guest's first MB only (issue 150)") {
    using CoopNullPage::GuestOffset;
    CHECK(GuestOffset(0x1000000007d8ULL) == std::optional<std::uint64_t>(0x7d8));  // the perception crash's read
    CHECK(GuestOffset(0x100000000000ULL) == std::optional<std::uint64_t>(0));
    CHECK(GuestOffset(0x1000000fffffULL) == std::optional<std::uint64_t>(0xfffff));
    CHECK_FALSE(GuestOffset(0x100000100000ULL));  // past the MB: a real fault
    CHECK_FALSE(GuestOffset(0x0fffffffffffULL));
    CHECK_FALSE(GuestOffset(0x7d8));
}

TEST_CASE("hookshot: perceived puppets only where null reads can give 0 (issue 150)") {
    using CoopNullPage::Armable;
    using CoopNullPage::Mb;
    CHECK(Armable("", Mb::Reserved));   // the module commits it
    CHECK(Armable("1", Mb::Committed));  // the exe's guard (or Linux) did already
    CHECK_FALSE(Armable("0", Mb::Reserved));  // HOS_COOP_NULL_READS=0
    CHECK_FALSE(Armable("", Mb::Other));
}

// Row 1113 (patches-v4 0057): the exe arms the first MB at the game's start, with 0035's draw job guard, so the
// module's first Arm (a puppet or a form) meets it committed: "mapped already", armed, nothing refused.
TEST_CASE("hookshot: a first MB the exe armed at the start counts as armed, no puppet or form refused (row 1113)") {
    using CoopNullPage::Armable;
    using CoopNullPage::Mb;
    CHECK(Armable("", Mb::Committed));  // the default (no HOS_COOP_NULL_READS) with 0057's page
    CHECK_FALSE(Armable("0", Mb::Committed));  // the switch still asks for the faults
    CHECK_FALSE(CoopHookshot::RefuseUnarmed("CoopPuppet_Child_Green", Armable("", Mb::Committed), ""));
    CHECK_FALSE(CoopHookshot::RefuseUnarmed("CoopForm_Dinolfos", Armable("", Mb::Committed), ""));
    // Arm's committed branch maps nothing more and adds no second handler: the exe's handler counts the reads
    const std::string src = ReadFile(kRepo / "hookshot" / "src" / "coop_null_page.cpp");
    const auto committed = src.find("} else if (mb == Mb::Committed) {");
    const auto next = src.find("} else if (mb == Mb::Other) {");
    REQUIRE(committed != std::string::npos);
    REQUIRE(next != std::string::npos);
    const std::string branch = src.substr(committed, next - committed);
    CHECK(branch.find("VirtualAlloc") == std::string::npos);
    CHECK(branch.find("AddVectoredExceptionHandler") == std::string::npos);
    CHECK(src.find("done = Armable(null_reads_env, mb);") != std::string::npos);
    // 0057 arms it from the command buffer procs' hand-out (0035's guard), Windows only, the switch kept
    const std::string p = ReadFile(kRepo / "hookshot" / "patches-v4" / "0057-coop-v4-drawjob-null-page.patch");
    CHECK(p.find("+    if (f && !strncmp(f->name, \"nvnCommandBuffer\", 16)) {") != std::string::npos);
    CHECK(p.find("+        hos_coop_null_page(\"for the draw job guard (row 502)\");") != std::string::npos);
    CHECK(p.find("+#ifdef _WIN32") != std::string::npos);
    CHECK(p.find("HOS_COOP_NULL_READS=0") != std::string::npos);
    CHECK(p.find("+    hos_coop_null_page(\"for a puppet\");") != std::string::npos);
    CHECK(p.find("coop: draw slots: %s (taken") != std::string::npos);  // the H1/H2 verdict first
}

TEST_CASE("hookshot: the null page is armed before the first puppet create reaches the game (issue 150)") {
    const std::string src = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const auto arm = src.find("if (ArmNullPage(actor)) return false;");  // (row 469: a refusal then holds the bodies)
    const auto call = src.find("g_api->call(ctx, &k, &x0)");
    REQUIRE(arm != std::string::npos);
    REQUIRE(call != std::string::npos);
    CHECK(arm < call);  // inside Refused(), which runs before the call
    CHECK(src.find("CoopPuppetConfig::Configure(PerceivedSafe())") != std::string::npos);
}

// owner5b-u1 (symptom 8): v4 has no hos_coop_draw bridge, so DrawScene never ran and its per-frame steps (the form
// strip's StripCanShow, the party HUD's blocks, free play) never happened. BuildScene holds them; the frame site steps
// it (SceneStep) before NativeStep whenever Hookshot's present thread does not ask for the scene.
TEST_CASE("hookshot: the scene's per-frame steps run on the game's thread when Hookshot never draws (owner5b-u1)") {
    const std::string src = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const auto build = src.find("static CoopDraw::Scene BuildScene() {");
    const auto draw = src.find("CoopDraw::Scene DrawScene() {");
    const auto step = src.find("static void SceneStep() {");
    REQUIRE(build != std::string::npos);
    REQUIRE(draw != std::string::npos);
    REQUIRE(step != std::string::npos);
    CHECK(build < draw);
    CHECK(draw < step);
    for (const char* in_build : {"CoopEnemyFormsGame::StripCanShow(true);", "CoopPauseTab::SetFreePlay(free_play);",
                                 "g_party.blocks = std::move(party);"}) {
        const auto at = src.find(in_build, build);
        CHECK_MESSAGE((at != std::string::npos && at < draw), in_build);
    }
    CHECK(src.find("return BuildScene();", draw) < step);
    CHECK(src.find("(void)BuildScene();", step) != std::string::npos);
    const auto scene_step = src.find("        SceneStep();");
    const auto native_step = src.find("        NativeStep(ctx);");
    REQUIRE(scene_step != std::string::npos);
    REQUIRE(native_step != std::string::npos);
    CHECK(scene_step < native_step);
    CHECK(native_step - scene_step < 200);
    // v4's bridge has no draw export (the reason): if one comes, SceneStep steps aside by itself (g_present_scene_ms)
    CHECK(src.find("g_present_scene_ms.store(SteadyMs()") != std::string::npos);
}

// fix-v4-camera: v4 never called hos_coop_camera_wanted / hos_coop_camera, so CoopCamera::Latest() was always empty
// (no name tags, markers or map marks). patches-v4 0034 hands each scene draw's camera block from the renderer, as v3's
// patch 0001 did: the same block (CameraBlockOk, kCameraMatrix), the module's exports by name, every scene draw.
TEST_CASE("hookshot: v4's renderer hands the scene's camera to the module (patches-v4 0034, fix-v4-camera)") {
    const std::string v4 = ReadFile(kRepo / "hookshot" / "patches-v4" / "0034-coop-v4-camera.patch");
    const std::string cpp = NewFile(v4, "gpu/vk/vk_coop_camera.cpp");
    REQUIRE(!cpp.empty());
    for (const char* in_cpp : {"\"hos_coop_camera_wanted\"", "\"hos_coop_camera\"", "\"hookshot_coop.dll\"",
                               "\"hookshot_coop.so\"", "camera_size < 0x130", "VK_FORMAT_B10G11R11_UFLOAT_PACK32",
                               "float block[0x130 / 4];", "texture_frame_no()",
                               "memory_read_as_submitted(camera, block, sizeof block)"}) {
        CHECK_MESSAGE(cpp.find(in_cpp) != std::string::npos, in_cpp);
    }
    // (the block the module checks: the target's size at 0x120, the world-to-clip matrix at 0x30, within 0x130 floats)
    CHECK(CoopHookshot::kCameraMatrix == 0x30 / sizeof(float));
    float block[0x130 / 4] = {};
    block[0x120 / 4] = 1920.0f;
    block[0x124 / 4] = 1080.0f;
    block[0xa8 / 4] = -1.0f;
    CHECK(CoopHookshot::CameraBlockOk(block, 1920.0f, 1080.0f));
    CHECK_FALSE(CoopHookshot::CameraBlockOk(block, 1280.0f, 720.0f));
    // (called in draw()'s scene block, before the upscalers' gates, with uniform buffer 3 = NVN's binding 0)
    const auto scene = v4.find(" if (at.n && at.color[0] && at.depth) {");
    const auto call = v4.find("+        coop::note_scene_draw(at.color[0], at.width, at.height, s.ubo[0][0].addr, s.ubo[0][0].size);");
    const auto gate = v4.find("         const bool temporal_scene_on =");
    REQUIRE(scene != std::string::npos);
    REQUIRE(call != std::string::npos);
    REQUIRE(gate != std::string::npos);
    CHECK(scene < call);
    CHECK(call < gate);
    // (the module's side, unchanged: what the renderer calls)
    const std::string src = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(src.find("COOP_HOOKSHOT_EXPORT int hos_coop_camera_wanted(uint64_t frame, float width, float height) {") != std::string::npos);
    CHECK(src.find("COOP_HOOKSHOT_EXPORT void hos_coop_camera(uint64_t frame, const float* block, float width, float height) {") != std::string::npos);
}

// rc3 smoke (0.13.0): SetWrapsPresent at the module's start read g_world_wraps before the world hello had set it,
// so every game logged "no input wraps" and the native player never ran. It is set from the hello, after the mask.
TEST_CASE("hookshot: the native player's wraps are set from the world hello, after its mask") {
    const std::string src = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::string call = "CoopNativePlayerGame::SetWrapsPresent(CoopPlayerInput::WrapsIn(level.wraps));";
    const auto store = src.find("g_world_wraps.store(level.wraps);");
    const auto set = src.find(call);
    REQUIRE(store != std::string::npos);
    REQUIRE(set != std::string::npos);
    CHECK(store < set);
    CHECK(set - store < 400);  // in the same hello case
    CHECK(src.find("SetWrapsPresent(", set + call.size()) == std::string::npos);  // the only call
    CHECK(src.find("SetWrapsPresent(") == set + std::string("CoopNativePlayerGame::").size());
}

TEST_CASE("hookshot: the module refuses puppet creates before they reach the game") {
    const std::string src = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const auto refused = src.find("if (Refused(c))");
    const auto call = src.find("g_api->call(ctx, &k, &x0)");
    REQUIRE(refused != std::string::npos);
    REQUIRE(call != std::string::npos);
    CHECK(refused < call);
    CHECK(src.find("LICHII_COOP_HOOKSHOT_LINK_PUPPETS") != std::string::npos);
}

// Looks G3: a call's hold_one byte is held by CoopCallers::Invoke around the game call itself, after the refusal.
TEST_CASE("hookshot: every game call goes through CoopCallers::Invoke, directly around g_api->call") {
    const std::string src = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const auto refused = src.find("if (Refused(c))");
    const auto invoke = src.find("return CoopCallers::Invoke(guest, c, [ctx](const CoopPuppet::Call& call) {");
    const auto call = src.find("g_api->call(ctx, &k, &x0)");
    REQUIRE(refused != std::string::npos);
    REQUIRE(invoke != std::string::npos);
    REQUIRE(call != std::string::npos);
    CHECK(refused < invoke);
    CHECK(invoke < call);
    CHECK(call - invoke < 700);   // in that lambda
}

TEST_CASE("hookshot: the module builds every hook file the emulator builds, but the cave") {
    const std::string cmake = ReadFile(kRepo / "hookshot" / "CMakeLists.txt");
    CHECK(cmake.find("lichii/hook/core.cmake") != std::string::npos);
    CHECK(cmake.find("NOT name STREQUAL \"coop_svc.cpp\"") != std::string::npos);
    // The test commands are built in (the autotest driver's place, give, ...).
    CHECK(cmake.find("NOT name STREQUAL \"coop_testinput.cpp\"") == std::string::npos);
    // The stand-ins for what the cave did.
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("std::string Refusal()") != std::string::npos);
    CHECK(module.find("CoopCallers::RunFrame") != std::string::npos);
    CHECK(module.find("namespace CoopTestInput") == std::string::npos);  // the real one is built
}

TEST_CASE("hookshot: the puppets' settings are the emulator's, not a copy") {
    // A shortened copy in the module dropped LICHII_COOP_TUNICS and
    // LICHII_COOP_SELF_TUNIC on Hookshot (issue 202): both call one function.
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::string svc = ReadFile(kRepo / "lichii" / "hook" / "coop_svc.cpp");
    CHECK(module.find("CoopPuppetConfig::Configure(PerceivedSafe())") != std::string::npos);
    CHECK(svc.find("CoopPuppetConfig::Configure()") != std::string::npos);
    CHECK(module.find("PlannerSettings") == std::string::npos);
    CHECK(svc.find("PlannerSettings") == std::string::npos);
    const std::string cmake = ReadFile(kRepo / "lichii" / "hook" / "core.cmake");
    CHECK(cmake.find("coop_puppet_config.cpp") != std::string::npos);
}

TEST_CASE("hookshot: test commands come from the driver's file, the pad stays the emulator's") {
    const std::string input = ReadFile(kRepo / "lichii" / "hook" / "coop_testinput.cpp");
    CHECK(input.find("\"LICHII_COOP_TEST_COMMANDS\"") != std::string::npos);
    CHECK(input.find("\"LICHII_COOP_TEST_SCRIPT\"") != std::string::npos);
    // The hid headers only for the emulator.
    const auto hid = input.find("#include \"hid_core/");
    REQUIRE(hid != std::string::npos);
    const auto guard = input.rfind("#ifndef COOP_HOOKSHOT", hid);
    CHECK(guard != std::string::npos);
    CHECK(hid - guard < 30);
    // The driver writes the same variable.
    const std::string driver = ReadFile(kRepo / "tools" / "autotest" / "hookshot.py");
    CHECK(driver.find("LICHII_COOP_TEST_COMMANDS") != std::string::npos);
}

namespace {
std::uint64_t TestPad() {
    return 0xC5;  // A, X, Y, L, R
}
}  // namespace

TEST_CASE("hookshot: own Ocarina notes read the pad word Hookshot gave the game (issue 152)") {
    // The table: an older bridge (no pad_buttons) still starts co-op, without notes.
    HosCoopApi api{};
    api.version = HOS_COOP_API_VERSION;
    api.size = static_cast<std::uint32_t>(CoopHookshot::kFirstApiSize);
    CHECK_FALSE(CoopHookshot::HasPadButtons(&api));
    api.size = sizeof api;
    CHECK_FALSE(CoopHookshot::HasPadButtons(&api));  // no function
    api.pad_buttons = TestPad;
    CHECK(CoopHookshot::HasPadButtons(&api));
    CHECK_FALSE(CoopHookshot::HasPadButtons(nullptr));
    // key_down (Linux's keys) is after it: an older table has none.
    CHECK_FALSE(CoopHookshot::HasKeyDown(&api));
    api.key_down = [](std::uint32_t vk) { return vk == 0x75 ? 1 : 0; };
    CHECK(CoopHookshot::HasKeyDown(&api));
    api.size = static_cast<std::uint32_t>(offsetof(HosCoopApi, key_down));
    CHECK_FALSE(CoopHookshot::HasKeyDown(&api));
    CHECK(CoopHookshot::HasPadButtons(&api));
    // The patch keeps the word nn::hid gives the game and hands it over.
    const std::string patch = Patch();
    CHECK(patch.find("+volatile uint64_t hos_coop_pad;") != std::string::npos);
    CHECK(patch.find("+    if (connected) __atomic_store_n(&hos_coop_pad, word, __ATOMIC_RELAXED);") != std::string::npos);
    // (Longshot 3.1 gives the game word itself, G64(e + 8) = word, so the patch only stores it)
    CHECK(patch.find("+    api.pad_buttons = bridge_pad_buttons;") != std::string::npos);
    // The hook asks for it on Hookshot instead of sending nothing.
    const std::string sound = ReadFile(kRepo / "lichii" / "hook" / "coop_ocarina_sound.cpp");
    CHECK(sound.find("CoopRuntime::PadButtons(buttons)") != std::string::npos);
    CHECK(sound.find("so our own notes are not sent") == std::string::npos);
}

TEST_CASE("hookshot: co-op's per-frame work runs at each present, the game calls at the frame site") {
    using CoopHookshot::WorkAt;
    // A Hookshot from an older patch: everything at the every-frame site.
    CHECK(WorkAt(HOS_COOP_SITE_FRAME, false).on_frame);
    CHECK(WorkAt(HOS_COOP_SITE_FRAME, false).calls);
    // Presents seen: OnFrame there only (as the emulator's composite), calls stay at the frame site.
    CHECK(WorkAt(HOS_COOP_SITE_PRESENT, true).on_frame);
    CHECK_FALSE(WorkAt(HOS_COOP_SITE_PRESENT, true).calls);
    CHECK_FALSE(WorkAt(HOS_COOP_SITE_FRAME, true).on_frame);
    CHECK(WorkAt(HOS_COOP_SITE_FRAME, true).calls);
    // The rare site does nothing, as before.
    CHECK_FALSE(WorkAt(HOS_COOP_SITE_RARE, false).on_frame);
    CHECK_FALSE(WorkAt(HOS_COOP_SITE_RARE, true).calls);
    // crash-age-0130 (rc17 smoke 1 heap corruption): one OnFrame at a time; the second caller skips, never waits.
    CoopHookshot::OnFrameGate gate;
    CHECK(gate.TryEnter());
    CHECK_FALSE(gate.TryEnter());  // the other site's call while one runs
    gate.Leave();
    CHECK(gate.TryEnter());
    gate.Leave();
    {
        const std::string src = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
        const auto at = src.find("if (w.on_frame) {");
        REQUIRE(at != std::string::npos);
        const auto body = src.substr(at, 400);
        CHECK(body.find("gate.TryEnter()") != std::string::npos);
        CHECK(body.find("gate.TryEnter()") < body.find("CoopHook::OnFrame(g_system);"));
        CHECK(body.find("gate.Leave();") != std::string::npos);
    }
    // The patch calls the present site from the game's present, only once the module is loaded.
    const std::string patch = Patch();
    CHECK(patch.find("+    hos_coop_present();") != std::string::npos);
    CHECK(patch.find("+    if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) == 2) coop_frame(NULL, HOS_COOP_SITE_PRESENT);") !=
          std::string::npos);
}

TEST_CASE("hookshot: crash-age-0130 row 377: a module-lifetime thread destroyed still joinable is let go of, not std::terminate") {
    // Longshot ends the game with ExitProcess (the window closed): the CRT atexit list (hos_coop_stop) never runs, the
    // other threads end, our DLL unloads and its globals are destroyed with their std::thread still joinable.
    auto go = std::make_shared<std::atomic<bool>>(false);
    auto done = std::make_shared<std::atomic<bool>>(false);
    {
        CoopExitThread::Thread t;
        CHECK_FALSE(t.joinable());
        t = std::thread([go, done] {
            while (!go->load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            done->store(true);
        });
        CHECK(t.joinable());
    }   // (a plain std::thread here calls std::terminate: the 0xC0000409 of the WER dumps)
    go->store(true);
    for (int i = 0; i < 2000 && !done->load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(done->load());   // the thread was let go of and ran on
    {
        CoopExitThread::Thread joined([] {});
        joined.join();     // a joined one is destroyed as before
    }
    // Every module-lifetime std::thread global is one (look worker: the dumps' g_worker; mods hasher; play-test bridge;
    // room list), and Longshot's window close is still ExitProcess (else this would not be needed).
    const std::pair<const char*, const char*> globals[] = {
        {"coop_look_live.cpp", "CoopExitThread::Thread g_worker;"},
        {"coop_mods_runtime.cpp", "CoopExitThread::Thread g_hasher;"},
        {"coop_playtest.cpp", "CoopExitThread::Thread g_thread;"},
        {"coop_room_list.cpp", "CoopExitThread::Thread g_thread;"},
    };
    for (const auto& [file, decl] : globals) {
        const std::string src = ReadFile(kRepo / "hookshot" / "src" / file);
        INFO(file);
        CHECK(src.find(decl) != std::string::npos);
        CHECK(src.find("\nstd::thread g_") == std::string::npos);
    }
}

TEST_CASE("hookshot: co-op draws over the picture through Hookshot's ImGui (chat lines, name tags)") {
    // The draw table in our patch is hookshot/src's.
    const std::string patch = Patch();
    CHECK(NewFile(patch, "gpu/vk/hos_coop_draw.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_draw.h"));
    // The renderer finds the module's two exports and draws in the menu's ImGui frame.
    const std::string vk = NewFile(patch, "gpu/vk/vk_coop.cpp");
    CHECK(vk.find("\"hos_coop_draw_wanted\"") != std::string::npos);
    CHECK(vk.find("\"hos_coop_draw\"") != std::string::npos);
    CHECK(patch.find("+    if (coop) coop::draw(w, h);") != std::string::npos);
    // Hookshot's build gives the ImGui headers only to the files it lists: vk_coop.cpp is one (else it does not compile),
    // after Longshot's own (rc.6 lists its crash window, vk_crash_window.cpp, too).
    CHECK(patch.find("+        imgui_users = (\"vk_imgui.cpp\", \"vk_menu.cpp\", \"vk_crash_window.cpp\", \"reshade.cpp\", \"vk_coop.cpp\")") !=
          std::string::npos);
    // The module has them.
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_draw_wanted(void)") != std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT void hos_coop_draw(const HosCoopDraw* d)") != std::string::npos);
    // The game look: the renderer prefers hos_coop_draw2 and hands it the font and picture calls; the module has it.
    CHECK(vk.find("\"hos_coop_draw2\"") != std::string::npos);
    CHECK(vk.find("font_load, use_font,") != std::string::npos);
    CHECK(vk.find("AddFontFromFileTTF") != std::string::npos);
    CHECK(vk.find("ImGui::RegisterUserTexture(t)") != std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT void hos_coop_draw2(const HosCoopDraw* d)") != std::string::npos);
    // Pictures turned natively (the maps' player arrows at any angle): hos_coop_draw3 first, its table with
    // draw_image_turned (ImGui's AddImageQuad); the module has it and keeps hos_coop_draw2 for an older Hookshot.
    CHECK(vk.find("\"hos_coop_draw3\"") != std::string::npos);
    CHECK(vk.find("image, draw_image, draw_image_turned}") != std::string::npos);
    CHECK(vk.find("if (const auto d3 = draw3_fn.load(std::memory_order_acquire)) d3(&c);") != std::string::npos);
    CHECK(vk.find("AddImageQuad") != std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT void hos_coop_draw3(const HosCoopDraw* d)") != std::string::npos);
}

TEST_CASE("hookshot: the chat box gets Hookshot's keys first, and the game none while it types") {
    const std::string patch = Patch();
    CHECK(patch.find("+        if (hos_coop_key((unsigned)wp, (lp & (1 << 30)) != 0)) {") != std::string::npos);
    // (Longshot rc.4 has its own WM_CHAR for the Insert menu's text fields: the module is asked first inside it)
    CHECK(patch.find("+        if (!trail && hos_coop_char((unsigned)wp)) return 0;") != std::string::npos);
    CHECK(patch.find("+static int key(int vk) { return !rx_option(1, 0) && !hos_coop_keys_taken() &&") != std::string::npos);
    CHECK(patch.find("GetProcAddress(m, \"hos_coop_keys_taken\")") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_key(uint32_t vk, int repeat)") != std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_char(uint32_t ch)") != std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_keys_taken(void)") != std::string::npos);
}

TEST_CASE("hookshot: the mouse reaches the cheats panel first, a click it takes never turns the camera") {
    const std::string patch = Patch();
    CHECK(patch.find("+    coop_mouse = (hos_coop_mouse_fn)(void *)GetProcAddress(m, \"hos_coop_mouse\");") != std::string::npos);
    CHECK(patch.find("+        if (coop_mouse(w, (POINT){(short)LOWORD(lp), (short)HIWORD(lp)}, 1)) return 0;") != std::string::npos);
    CHECK(patch.find("+        if (coop_mouse(w, at, GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 2 : 3)) return 0;") != std::string::npos);
    CHECK(patch.find("+            if (mouse_captured && hos_coop_keys_taken()) mouse_capture(w, 0);") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_mouse(float fx, float fy, int event)") != std::string::npos);
}

TEST_CASE("hookshot: on Linux the window's keys, typed text and mouse reach co-op too (display_sdl.c)") {
    const std::string patch = Patch();
    // SDL's text events are Longshot's own since rc.4 (hos_sdl.c); text input stays on while co-op has the keys.
    CHECK(patch.find("+            const int text_wanted = hos_text_focus() || hos_coop_keys_taken();") != std::string::npos);
    CHECK(patch.find("+            if (text_wanted != text_on) hos_sdl_text_input(window, text_on = text_wanted);") !=
          std::string::npos);
    CHECK(patch.find("diff --git a/host/hos_sdl.c") == std::string::npos);
    // Keys by virtual-key code first, text as code points, the mouse as on Windows.
    CHECK(patch.find("+                    if (cvk && hos_coop_key(cvk, e.repeat)) {") != std::string::npos);
    CHECK(patch.find("+                    if (!hos_text_focus()) coop_text(e.text);") != std::string::npos);
    CHECK(patch.find("+                    else if (e.button == 1 && !mouse_captured && coop_mouse(e.x, e.y, 1)) {}") !=
          std::string::npos);
    // The key state for F6, F7 and the closing keys.
    CHECK(patch.find("+    api.key_down = bridge_key_down;") != std::string::npos);
}

TEST_CASE("hookshot: the game's camera reaches the module for the name tags (no camera, no tags)") {
    // The block as the game fills it: the target's size at 0x120, the projection's w row (.., -1, 0) at 0xa0..0xac.
    std::array<float, 0x130 / 4> block{};
    block[0x120 / 4] = 1440.0f;
    block[0x124 / 4] = 810.0f;
    block[0xa8 / 4] = -1.0f;
    block[CoopHookshot::kCameraMatrix] = 1.5f;  // the world-to-clip matrix starts at 0x30
    CHECK(CoopHookshot::kCameraMatrix == 12);
    CHECK(CoopHookshot::CameraBlockOk(block.data(), 1440.0f, 810.0f));
    CHECK_FALSE(CoopHookshot::CameraBlockOk(block.data(), 1920.0f, 1080.0f));  // another target's block
    CHECK_FALSE(CoopHookshot::CameraBlockOk(nullptr, 1440.0f, 810.0f));
    block[0xa8 / 4] = 0.0f;  // not a perspective projection (a shadow or HUD pass)
    CHECK_FALSE(CoopHookshot::CameraBlockOk(block.data(), 1440.0f, 810.0f));
    // The patch: vk_draw.cpp hands each scene draw to vk_coop.cpp, which finds the module's two exports.
    const std::string patch = Patch();
    CHECK(patch.find("+        coop::note_scene_draw(at.color[0], at.width, at.height, s.ubo[0][0].addr, s.ubo[0][0].size);") !=
          std::string::npos);
    const std::string vk = NewFile(patch, "gpu/vk/vk_coop.cpp");
    CHECK(vk.find("\"hos_coop_camera_wanted\"") != std::string::npos);
    CHECK(vk.find("\"hos_coop_camera\"") != std::string::npos);
    CHECK(vk.find("color0->format != VK_FORMAT_B10G11R11_UFLOAT_PACK32") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_camera_wanted(uint64_t frame, float width, float height)") !=
          std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT void hos_coop_camera(uint64_t frame, const float* block, float width, float height)") !=
          std::string::npos);
}

TEST_CASE("hookshot: the world hooks (patch 0005) hand the pause counter starts to the module") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0005-coop-world-hooks.patch");
    CHECK(NewFile(patch, "host/hos_coop_world.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_world.h"));
    // The lift hook calls the world hook with the counter start's number, at the start function the cave patches.
    char call[64];
    std::snprintf(call, sizeof call, "hos_coop_world_event(%uu, c->x[0], 0)", HOS_COOP_WORLD_COUNTER_START);
    CHECK(patch.find(call) != std::string::npos);
    const std::string lift = ReadFile(kRepo / "hookshot" / "patches" / "0003-coop-platforms.patch");
    char word[48];
    std::snprintf(word, sizeof word, "((0x%llx, 0x%08x),", static_cast<unsigned long long>(CoopCounters::kStartOffset),
                  CoopCounters::kStartOriginal);
    CHECK(lift.find(word) != std::string::npos);
    // The guest ring is gone on Hookshot; the bridge keeps the export only once the module says it is on.
    CHECK(patch.find("deleted file mode 100644") != std::string::npos);
    CHECK(patch.find("--- a/host/coop_platform_ring.c") != std::string::npos);
    CHECK(patch.find("w(HOS_COOP_WORLD_HELLO, HOS_COOP_WORLD_VERSION, hos_coop_wrap_mask) != 1") != std::string::npos);
    // The hello's level: the first patch sent 0, 0 and had the flag applier's wrap; later ones their version and wraps.
    CHECK(CoopHookshot::HelloLevel(0, 0).version == 1);
    CHECK(CoopHookshot::HelloLevel(0, 0).wraps == 1ull << HOS_COOP_WRAP_FLAG_APPLY);
    CHECK(CoopHookshot::HelloLevel(HOS_COOP_WORLD_VERSION, 0x6).version == HOS_COOP_WORLD_VERSION);
    CHECK(CoopHookshot::HelloLevel(HOS_COOP_WORLD_VERSION, 0x6).wraps == 0x6);
    // Only a function the lift made is wrapped, a wrapped one stays hot, and the build's wraps go out as bits.
    CHECK(patch.find("the lift made no function there") != std::string::npos);
    CHECK(patch.find("+            if hot and \"f_%08x\" % e in hot:") != std::string::npos);
    CHECK(patch.find("const uint64_t hos_coop_wrap_mask = %#xull;") != std::string::npos);
    // The wraps: every call reaches the wrapper, the emit workers get the table, and the first wrap's id is the header's.
    CHECK(patch.find("return \"hos_coop_w_%08x\" % t") != std::string::npos);
    CHECK(patch.find("\"wraps\")   # (oot-remake-multiplayer's patch 0005)") != std::string::npos);
    char wrap[48];
    std::snprintf(wrap, sizeof wrap, "(%u, 0xb99980, (0xd503237f,", HOS_COOP_WRAP_FLAG_APPLY);
    CHECK(NewFile(patch, "nx2/coop_world_wraps.py").find(wrap) != std::string::npos);
    CHECK(patch.find("+    coop_world_wraps.install(lifter, img, build_id)") != std::string::npos);
    // Its install is not at the end of coop_hooks.py's install(), where each later patch adds its own line (0004, 0006,
    // 0007): the patches then apply in any order.
    CHECK(patch.find("+    coop_world_wraps.install(lifter, img, build_id)\n     import coop_puppet_guard") !=
          std::string::npos);
    // The event request's wrap, although Hookshot edits that function's head: only a call looked for by name bars a wrap.
    std::snprintf(wrap, sizeof wrap, "(%u, 0xd7a820, (0xb940b808,", HOS_COOP_WRAP_EVENT_REQUEST);
    CHECK(NewFile(patch, "nx2/coop_world_wraps.py").find(wrap) != std::string::npos);
    CHECK(patch.find("(\"f_%08x(c)\", \"TAILCALL(f_%08x)\")") != std::string::npos);
    // The time set's wrap: the function every time change of the game goes through.
    std::snprintf(wrap, sizeof wrap, "(%u, 0xeee640, (0xd503237f,", HOS_COOP_WRAP_TIME_SET);
    CHECK(NewFile(patch, "nx2/coop_world_wraps.py").find(wrap) != std::string::npos);
}

TEST_CASE("hookshot: the actor events (patch 0007) use the world hook with the module's event numbers") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0007-coop-actor-events.patch");
    const std::string lift = NewFile(patch, "nx2/coop_actor_lift.py");
    REQUIRE(!lift.empty());
    char call[160];
    std::snprintf(call, sizeof call, "hos_coop_world_event(%uu, c->x[30], c->x[2]); hos_coop_world_event(%uu, c->x[1], c->x[3])",
                  HOS_COOP_WORLD_CREATE_FROM, HOS_COOP_WORLD_CREATE_REQUEST);
    CHECK(lift.find(call) != std::string::npos);
    // A refused create leaves through the game's own "no creates now" exit, whose words are checked too.
    std::snprintf(call, sizeof call,
                  "hos_coop_world_event(%uu, (uint64_t)(uintptr_t)&coop_stop, 0); if (coop_stop) goto L_80392c88;",
                  HOS_COOP_WORLD_CREATE_STOP);
    CHECK(lift.find(call) != std::string::npos);
    CHECK(lift.find("(0x372a9c, 0x37080f68)") != std::string::npos);  // tbnz w8, #1, main+0x372c88
    CHECK(lift.find("(0x372c88, 0xb4000137)") != std::string::npos);
    CHECK(HOS_COOP_WORLD_CREATE_STOP <= HOS_COOP_WORLD_ACTOR_LAST);
    // The shoot code names the shooter before its create (its x1 holds the actor first).
    std::snprintf(call, sizeof call, "hos_coop_world_event(%uu, c->x[1], c->x[0])", HOS_COOP_WORLD_SHOOT_FROM);
    CHECK(lift.find(call) != std::string::npos);
    CHECK(lift.find("(0xc16d24, 0xaa0103f6)") != std::string::npos);
    CHECK(lift.find("(0xc172fc, 0x97dd6ddd)") != std::string::npos);  // its create call: the module's kShootCreateReturn - 4
    CHECK(HOS_COOP_WORLD_SHOOT_FROM <= HOS_COOP_WORLD_ACTOR_LAST);
    std::snprintf(call, sizeof call, "hos_coop_world_event(%uu, c->x[19], c->x[20])", HOS_COOP_WORLD_DELETE_REQUEST);
    CHECK(lift.find(call) != std::string::npos);
    std::snprintf(call, sizeof call,
                  "hos_coop_world_event(%uu, c->x[19], (uint64_t)(uintptr_t)&coop_sum); c->x[9] = (uint32_t)coop_sum;",
                  HOS_COOP_WORLD_LIFE_STEP);
    CHECK(lift.find(call) != std::string::npos);
    // The three sites, each after its checked word; the install is called from coop_hooks.py.
    CHECK(lift.find("(0x372a94, 0xf94037b7)") != std::string::npos);
    CHECK(lift.find("(\"delete request\", 0xa65d0,") != std::string::npos);  // (where the request is accepted)
    CHECK(lift.find("(0xa65d0, 0xf94002c0)") != std::string::npos);
    CHECK(lift.find("(0x49dcb0, 0x0b090149)") != std::string::npos);
    // The life stops: the same step, before its stop test; the module's 1 clears w10 (no stops this frame).
    std::snprintf(call, sizeof call,
                  "hos_coop_world_event(%uu, c->x[19], (uint64_t)(uintptr_t)&coop_pass); if (coop_pass) c->x[10] = 0;",
                  HOS_COOP_WORLD_LIFE_STOPS);
    CHECK(lift.find(call) != std::string::npos);
    CHECK(lift.find("(\"life stops\", 0x49dcbc,") != std::string::npos);
    CHECK(lift.find("(0x49dcb4, 0xb940726a)") != std::string::npos);  // ldr w10, [x19, #0x70]: the stops' count
    CHECK(lift.find("(0x49dcc0, 0x35006eaa)") != std::string::npos);  // cbnz w10, main+0x49ea94
    CHECK(HOS_COOP_WORLD_LIFE_STOPS <= HOS_COOP_WORLD_ACTOR_LAST);
    // The revive: the same step at life 0, before its revive check; the module's 1 skips it (x0 = 0, on where the
    // step goes when the check answers 0: main+0x49dd18, a label of the same function).
    std::snprintf(call, sizeof call, "hos_coop_world_event(%uu, c->x[19], (uint64_t)(uintptr_t)&coop_dead); ",
                  HOS_COOP_WORLD_LIFE_REVIVE);
    CHECK(lift.find(call) != std::string::npos);
    CHECK(lift.find("if (coop_dead) { c->x[0] = 0; goto L_804bdd18; }") != std::string::npos);
    CHECK(lift.find("(\"life revive\", 0x49ed0c,") != std::string::npos);
    CHECK(lift.find("(0x49ed10, 0x97fffa68)") != std::string::npos);  // bl main+0x49d6b0: the revive check
    CHECK(lift.find("(0x49ed18, 0x54ff800b)") != std::string::npos);  // b.lt main+0x49dd18: the goto's target
    CHECK(HOS_COOP_WORLD_LIFE_REVIVE <= HOS_COOP_WORLD_ACTOR_LAST);
    CHECK(HOS_COOP_WORLD_LIFE_REVIVE != HOS_COOP_WORLD_LIFE_STOPS);
    CHECK(patch.find("+    coop_actor_lift.install(lifter, img, build_id)") != std::string::npos);
    // New numbers follow the world hook's own (0 hello, 1 counter start).
    CHECK(HOS_COOP_WORLD_CREATE_REQUEST > HOS_COOP_WORLD_COUNTER_START);
}

TEST_CASE("hookshot: the boss wraps take the next ids of the one wrap space (native boss sync)") {
    // (patch 0005's wraps are 1 to 3; the hook table's rows 4 and 5 are the bosses')
    CHECK(HOS_COOP_WRAP_BRAIN_VERB == HOS_COOP_WRAP_EVENT_REQUEST + 1);
    CHECK(HOS_COOP_WRAP_ACTION_VERB == HOS_COOP_WRAP_BRAIN_VERB + 1);
    CHECK(HOS_COOP_WRAP_ACTION_VERB < 64);  // (one bit each in HELLO's b)
}

TEST_CASE("hookshot: patch 0013 adds the two boss rows to the wrap table, with the module's ids and addresses") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0013-coop-boss-wraps.patch");
    // Hookshot's copy of the ids is the module's file.
    CHECK(NewFile(patch, "host/hos_coop_bosses.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_bosses.h"));
    // The rows: the id, the function the module calls for a copy, and its first words (checked by the lift).
    char row[96];
    std::snprintf(row, sizeof row, "+    (%u, 0x%llx, (0xd503237f, 0xa9bd7bfd, 0xf9000bf5, 0xa9024ff4)),",
                  HOS_COOP_WRAP_BRAIN_VERB, static_cast<unsigned long long>(CoopBossNative::addr::kSetBrainVerb));
    CHECK(patch.find(row) != std::string::npos);
    std::snprintf(row, sizeof row, "+    (%u, 0x%llx, (0xd503237f, 0xd10743ff, 0xa9187bfd, 0xf900cbfc)),",
                  HOS_COOP_WRAP_ACTION_VERB, static_cast<unsigned long long>(CoopBossNative::addr::kRequestActionVerb));
    CHECK(patch.find(row) != std::string::npos);
    // It changes the table only (no lift code, no host code): the wrap machinery stays patch 0005's.
    CHECK(patch.find("diff --git a/nx2/coop_world_wraps.py b/nx2/coop_world_wraps.py") != std::string::npos);
    std::size_t files = 0;
    for (std::size_t at = patch.find("\ndiff --git "); at != std::string::npos;
         at = patch.find("\ndiff --git ", at + 1)) {
        ++files;
    }
    CHECK(files == 2);
    // The table's file is patch 0005's: 0013 applies after it.
    CHECK(ReadFile(kRepo / "hookshot" / "patches" / "0005-coop-world-hooks.patch")
              .find("+++ b/nx2/coop_world_wraps.py") != std::string::npos);
}

TEST_CASE("hookshot: the Multiplayer tab leads Hookshot's menu (patch 0012, hos_coop_menu.h)") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0012-coop-menu-tabs.patch");
    REQUIRE_FALSE(patch.empty());
    // The table in our patch is hookshot/src's.
    CHECK(NewFile(patch, "gpu/vk/hos_coop_menu.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_menu.h"));
    // Hookshot looks for the module's five exports (four, or no tabs) and leads its strip with the tabs.
    for (const char* name : {"\"hos_coop_menu_tabs\"", "\"hos_coop_menu_tab_name\"", "\"hos_coop_menu_page\"",
                             "\"hos_coop_menu_input\"", "\"hos_coop_menu_wanted\""}) {
        CHECK(patch.find(name) != std::string::npos);
    }
    CHECK(patch.find("+        draw_coop_page(c, hh);") != std::string::npos);
    CHECK(patch.find("+        coop_tick(press, tab_left, tab_right, mouse ? &ptr : nullptr, mx, my, moved, changed);") !=
          std::string::npos);
    // Only the Vulkan back end's files: no game rebuild (no lift), the same Hookshot build as the other patches.
    for (std::size_t at = patch.find("diff --git a/"); at != std::string::npos; at = patch.find("diff --git a/", at + 1)) {
        CHECK(patch.compare(at, 20, "diff --git a/gpu/vk/") == 0);
    }
    // The module has the exports.
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    for (const char* name : {"COOP_HOOKSHOT_EXPORT int hos_coop_menu_tabs(void)",
                             "COOP_HOOKSHOT_EXPORT const char* hos_coop_menu_tab_name(int tab)",
                             "COOP_HOOKSHOT_EXPORT int hos_coop_menu_page(int tab, HosCoopMenuPage* out)",
                             "COOP_HOOKSHOT_EXPORT int hos_coop_menu_input(int tab, int event, int arg, int arg2)",
                             "COOP_HOOKSHOT_EXPORT int hos_coop_menu_wanted(void)"}) {
        CHECK(module.find(name) != std::string::npos);
    }
}

TEST_CASE("hookshot: a module tab may draw a picture beside its page (patch 0019, hos_coop_menu_picture.h)") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0019-coop-menu-picture.patch");
    REQUIRE_FALSE(patch.empty());
    CHECK(NewFile(patch, "gpu/vk/hos_coop_menu_picture.h") ==
          ReadFile(kRepo / "hookshot" / "src" / "hos_coop_menu_picture.h"));
    // Hookshot looks for the optional export and draws the shapes in the help column.
    CHECK(patch.find("look(\"hos_coop_menu_picture\")") != std::string::npos);
    CHECK(patch.find("+        if (coop::menu_picture(coop_tab, &pic, where, ww / wh)) {") != std::string::npos);
    // A live picture: the dim leaves its square out.
    CHECK(patch.find("+    if (!(tune_mode && page == 0)) dim_game(c);") != std::string::npos);
    // The camera (hos_coop_view.h): the bridge looks for the optional export, and the gameplay view asks it before the
    // Debug tab's free camera.
    CHECK(NewFile(patch, "host/hos_coop_view.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_view.h"));
    CHECK(patch.find("GetProcAddress(m, \"hos_coop_view\")") != std::string::npos);
    CHECK(patch.find("+    if (oot_coop_view(c, view)) return;") != std::string::npos);
    // The Vulkan back end's files and the host's (the bridge, the view the game's own routine already calls): no lift,
    // no game code, no new hook in the game.
    for (std::size_t at = patch.find("diff --git a/"); at != std::string::npos; at = patch.find("diff --git a/", at + 1)) {
        bool allowed = false;
        for (const std::string prefix : {"diff --git a/gpu/vk/", "diff --git a/host/coop_bridge.c ",
                                         "diff --git a/host/hos_main.c ", "diff --git a/host/hos_coop_view.h "}) {
            allowed = allowed || patch.compare(at, prefix.size(), prefix) == 0;
        }
        CHECK(allowed);
    }
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_menu_picture(int tab, HosCoopMenuPicture* out)") !=
          std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_view(double eye[3], double target[3])") != std::string::npos);
}

TEST_CASE("hookshot: the module may turn the player camera's yaw and pitch (patch 0040, hos_coop_turn.h)") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0040-coop-camera-angles.patch");
    REQUIRE_FALSE(patch.empty());
    // hookshot/src's header is 0040's with 0043's added lines (the wake's state -1).
    CHECK(WithoutAddedLines(ReadFile(kRepo / "hookshot" / "src" / "hos_coop_turn.h"),
                            ReadFile(kRepo / "hookshot" / "patches" / "0043-coop-camera-wake.patch"),
                            "host/hos_coop_turn.h") == NewFile(patch, "host/hos_coop_turn.h"));
    // The bridge looks for the optional export; the camera hook asks it first, whatever the Mouse camera row, and
    // writes the angles only in states 3 and 4, the pitch within the camera's limits.
    CHECK(patch.find("GetProcAddress(m, \"hos_coop_turn\")") != std::string::npos);
    CHECK(patch.find("+    if (looks_like_camera(cam) && coop_turns(cam)) {") != std::string::npos);
    CHECK(patch.find("+    if ((state != STATE_FOLLOWS && state != STATE_PLAYER) || !isfinite(yaw) || !isfinite(pitch)) return 0;") !=
          std::string::npos);
    CHECK(patch.find("+    if (pitch < lo) pitch = lo;") != std::string::npos);
    // Host files only: no lift, no game code, no new hook in the game (hos_mouse_camera is already called).
    for (std::size_t at = patch.find("diff --git a/"); at != std::string::npos; at = patch.find("diff --git a/", at + 1)) {
        bool allowed = false;
        for (const std::string prefix : {"diff --git a/host/coop_bridge.c ", "diff --git a/host/mouse_native.c ",
                                         "diff --git a/host/hos_coop_turn.h "}) {
            allowed = allowed || patch.compare(at, prefix.size(), prefix) == 0;
        }
        CHECK(allowed);
    }
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_turn(float* yaw, float* pitch, int state)") !=
          std::string::npos);
    // Asked with co-op off too, so a camera still turned is put back (review of fd5949c1).
    CHECK(module.find("if (CoopLookView::Turn(yaw, pitch, state, g_on)) return 1;") != std::string::npos);
    // fix-quickswitch-camera-0144: under the R item choice the camera keeps its own angles (the mouse stays still),
    // only in states 3 and 4 and never on the wake question.
    CHECK(module.find("return yaw != nullptr && pitch != nullptr && (state == 3 || state == 4) && "
                      "CoopPauseWorld::CameraInputOff() ? 1 : 0;") != std::string::npos);
    const std::string live = ReadFile(kRepo / "hookshot" / "src" / "coop_look_live.cpp");
    CHECK(live.find("g_steer.Command({*yaw, *pitch}, state, coop_on && g_orbit.Asked(NowMs()))") != std::string::npos);
}

TEST_CASE("hookshot: the camera wake (patch 0043) asks the module with state -1 and clears only the skip bit") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0043-coop-camera-wake.patch");
    REQUIRE_FALSE(patch.empty());
    CHECK(patch.find("+    if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) == 2 && coop_turn_fn) hos_coop_camera_wake();") !=
          std::string::npos);
    CHECK(patch.find("+    if (hos_coop_turn_filter(NULL, NULL, -1) != 1) return;") != std::string::npos);
    CHECK(patch.find("+    if (*skip & NODE_SKIP_UPDATE) __atomic_fetch_and(skip, (char)~NODE_SKIP_UPDATE, __ATOMIC_SEQ_CST);") != std::string::npos);
    CHECK(patch.find("+#define WAKE_AFTER_NS 50000000LL") != std::string::npos);
    for (std::size_t at = patch.find("diff --git a/"); at != std::string::npos; at = patch.find("diff --git a/", at + 1)) {
        bool allowed = false;
        for (const std::string prefix : {"diff --git a/host/coop_bridge.c ", "diff --git a/host/mouse_native.c ",
                                         "diff --git a/host/hos_coop_turn.h "}) {
            allowed = allowed || patch.compare(at, prefix.size(), prefix) == 0;
        }
        CHECK(allowed);
    }
    const std::string view = ReadFile(kRepo / "hookshot" / "src" / "coop_look_view.h");
    CHECK(view.find("return asked && want_.has_value() && (phase_ != Phase::lost || RetryPending());") != std::string::npos);
}

TEST_CASE("hookshot: every export's guard site has a name of its own (a crash log names the right export)") {
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    REQUIRE_FALSE(module.empty());
    const std::string key = "CoopBoundary::Site site{\"";
    std::set<std::string> names;
    int sites = 0;
    for (std::size_t at = module.find(key); at != std::string::npos; at = module.find(key, at + 1)) {
        const std::size_t from = at + key.size();
        const std::string name = module.substr(from, module.find('"', from) - from);
        CAPTURE(name);
        CHECK(names.insert(name).second);
        ++sites;
    }
    CHECK(sites > 10);
    // The two camera exports: each its own.
    CHECK(module.find("COOP_HOOKSHOT_EXPORT void hos_coop_camera(uint64_t frame, const float* block, float width, float height) {\n"
                      "    static CoopBoundary::Site site{\"hos_coop_camera\"};") != std::string::npos);
}

namespace {

// s without spaces, tabs and line ends.
std::string Squashed(const std::string& s) {
    std::string out;
    for (const char c : s) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
            out += c;
        }
    }
    return out;
}

// A patched file's code as the patch leaves it (its hunks' '+' and ' ' lines, without the diff's first column),
// with every space, tab and line end taken out: a search matches the code, not the diff's layout, so a refreshed
// patch (other context, a statement that moved from '+' to context) still matches while the code is the same.
std::string PatchedCode(const std::string& patch, const std::string& path) {
    std::string code;
    auto at = patch.find("+++ b/" + path + "\n");
    if (at == std::string::npos) {
        return code;
    }
    at = patch.find('\n', at) + 1;
    while (at < patch.size()) {
        const auto end = patch.find('\n', at);
        const std::string line = patch.substr(at, end == std::string::npos ? std::string::npos : end - at);
        if (line.rfind("diff --git ", 0) == 0 || line == "-- ") {
            break;   // (the next file, or the patch's end)
        }
        if (!line.empty() && (line[0] == '+' || line[0] == ' ')) {
            code += line.substr(1);
        }
        if (end == std::string::npos) {
            break;
        }
        at = end + 1;
    }
    return Squashed(code);
}

}  // namespace

TEST_CASE("hookshot: the Discord status header in patch 0026 is hookshot/src's, and the module gives its line") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0026-coop-discord-status.patch");
    REQUIRE_FALSE(patch.empty());
    CHECK(NewFile(patch, "host/hos_discord_activity.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_discord_activity.h"));
    const std::string rpc = PatchedCode(patch, "host/discord_rpc.c");
    REQUIRE_FALSE(rpc.empty());
    const auto has = [&rpc](const char* code) { return rpc.find(Squashed(code)) != std::string::npos; };
    CHECK(has("GetProcAddress(m, \"hos_coop_discord_state\")"));
    CHECK(has("dlsym(m, \"hos_coop_discord_state\")"));
    // Owner's rule: a co-op build's Discord status is always Squadala!'s. Longshot v3.0.0 (as rc.8) writes its own from a
    // template (host/discord_activity.c); 0026 sends the header's frame in every state instead (title, play, pause,
    // idle), with no art (the Squadala! application's icon), and always on the Squadala! application.
    CHECK(has("if (1) { /* (patch 0026: always Squadala!'s frame, no art (the application's icon); Longshot's template below is"
              " never used) */ HosDiscordWords w = words; snprintf(w.image, sizeof w.image, \"none\");"));
    CHECK(has("if (!hos_discord_activity(activity, sizeof activity, COOP_DISCORD_NAME, \"\", \"none\", &w, module_line, started) ||"));
    CHECK(has("hos_discord_set_activity(json, cap, nonce, process_id(), activity); } return; }"));
    CHECK(has("snprintf(out, cap, \"%s\", COOP_DISCORD_APP_ID); /* (patch 0026: always the Squadala! application) */ }"));
    CHECK(has("discord_settings_line(&settings, line); read_words_line(line);"));
    CHECK(has("if (!module_state(module_line, sizeof module_line)) *module_line = 0;"));
    {   // the application's id: the kit's (tools/release/kit/scripts/discord_status.py APP_ID, its one place)
        const std::string kit = ReadFile(kRepo / "tools" / "release" / "kit" / "scripts" / "discord_status.py");
        const auto at = kit.find("\nAPP_ID = \"");
        REQUIRE(at != std::string::npos);
        const std::string id = kit.substr(at + 11, kit.find('"', at + 11) - (at + 11));
        CHECK(has(("#define COOP_DISCORD_APP_ID \"" + id + "\"").c_str()));
    }
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_discord_state(char* out, size_t cap) noexcept") != std::string::npos);
}

// Player report 133: the title loaded the newest save by itself (no New Game), the pad unplugged. Longshot's Skip title
// screen (host/oot_autoload.c, off by default; longshot_options.ini keeps it across kit updates) tapped A every 2 s from
// 20 s after the start. Owner (2026-11-17): keep the row, no pressed buttons: patch 0028 makes its choices the game's own
// way (Button::Decide on the focused button, at a menu screen's update), stops on any press of the player's and while
// the co-op module holds it.
TEST_CASE("hookshot: Skip title screen chooses the game's own way, presses nothing (patch 0028)") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0028-coop-skip-title-native.patch");
    REQUIRE_FALSE(patch.empty());
    CHECK_FALSE(std::filesystem::exists(kRepo / "hookshot" / "patches" / "0028-coop-title-no-autopress.patch"));
    const std::string autoload = PatchedCode(patch, "host/oot_autoload.c");
    REQUIRE_FALSE(autoload.empty());
    const auto has = [&autoload](const char* code) { return autoload.find(Squashed(code)) != std::string::npos; };
    // The taps are gone, the call and its declaration both.
    CHECK(patch.find("\n-    hos_hid_tap(\"0:A/200\");\n") != std::string::npos);
    CHECK(patch.find("\n-extern void hos_hid_tap(const char *presses);") != std::string::npos);
    CHECK(autoload.find(Squashed("hos_hid_tap(")) == std::string::npos);
    // The choice: the game's Button::Decide(button, 0) on the one focused button, steady first, its answer read.
    CHECK(has("static const uint64_t kButtonDecide = 0x80020000ULL + 0x3771db0ULL;"));
    CHECK(has("const A64Fn decide = a64_lookup(kButtonDecide);"));
    CHECK(has("c->x[0] = button, c->x[1] = 0, c->x[30] = 0; decide(c); const int chosen = (int)(c->x[0] & 1); *c = saved;"));
    CHECK(has("if (now - steady_ms < kSteadyMs) return;"));
    CHECK(has("if (state && (state & 0xfe) != 4) { if (found) return 0; found = button; }"));
    // Its stops: any press of the player's, the module's hold, the row off, Link running, the time and the count.
    CHECK(has("if (__atomic_load_n(&hos_coop_pad, __ATOMIC_RELAXED) != 0) {"));
    CHECK(has("if (hos_coop_title_hold_now()) {"));
    CHECK(has("if (!rx_option(HOS_OPT_SKIP_TITLE, 0)) { stop(\"the row was turned off while waiting\");"));
    CHECK(has("if (hos_oot_player_seen()) { stop(\"loaded, the player is running\");"));
    // Only the known screens, in order (hos_skip_title.h, the same file as hookshot/src's: skip_title_test.cpp); after
    // three choices nothing more is chosen.
    CHECK(NewFile(patch, "host/hos_skip_title.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_skip_title.h"));
    CHECK(has("#include \"hos_skip_title.h\""));
    CHECK(has("if (choices >= HOS_SKIP_STEPS) return;"));
    CHECK(has("const int next = hos_skip_title_next(choices, vtable, name, &why); if (next == HOS_SKIP_WAIT) return; "
              "if (next == HOS_SKIP_STOP) {"));
    CHECK(has("const uint64_t vtable = peek64(screen); char name[64]; button_name(button, name, sizeof name);"));
    // (Armed only by the row, off by default: Longshot's own start test, unchanged, outside the patch's hunks.)
    // The screen hook hands each menu screen to it, before the screen's own update. One tick for both platforms:
    // patch 0018 builds it on Linux too (Linux's stub is gone), so 0028 adds no Linux-only tick.
    const std::string menu = PatchedCode(patch, "host/oot_menu.c");
    CHECK(menu.find(Squashed("void hos_oot_menu_tick(Ctx *c, uint64_t screen) { if (!screen) return; "
                             "sprint_menu_tick(screen); hos_oot_autoload_screen(c, screen);")) != std::string::npos);
    CHECK(patch.find("+void hos_oot_menu_tick(") == std::string::npos);
    // The bridge asks the module's optional export; no module or co-op off: 0 (solo skips the title).
    const std::string bridge = PatchedCode(patch, "host/coop_bridge.c");
    CHECK(bridge.find(Squashed("coop_title_hold = (int (*)(void))(void *)GetProcAddress(m, \"hos_coop_title_hold\");")) !=
          std::string::npos);
    CHECK(bridge.find(Squashed("return __atomic_load_n(&state, __ATOMIC_ACQUIRE) == 2 && coop_title_hold ? "
                               "coop_title_hold() : 0;")) != std::string::npos);
    // The row stays (no menu change) and the module gives the hold.
    CHECK(patch.find("gpu/vk/vk_menu.cpp") == std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_title_hold(void) noexcept {") != std::string::npos);
    // No co-op patch adds a press of its own (hos_hid_tap is the host's press; the module's pad filter only takes
    // bits away: coop_title.cpp OnPad, coop_dbno.cpp).
    for (const auto& e : std::filesystem::directory_iterator(kRepo / "hookshot" / "patches")) {
        const std::string text = ReadFile(e.path());
        std::istringstream lines(text);
        for (std::string line; std::getline(lines, line);) {
            if (!line.empty() && line[0] == '+' && line.rfind("+++", 0) != 0) {
                INFO(e.path().filename().string() << ": " << line);
                CHECK(line.find("hos_hid_tap(") == std::string::npos);
            }
        }
    }
}

TEST_CASE("hookshot: a module may have a texture drawn with other texels (patch 0020, hos_coop_texture.h)") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0020-coop-texture-override.patch");
    REQUIRE_FALSE(patch.empty());
    CHECK(NewFile(patch, "host/hos_coop_texture.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_texture.h"));
    // The exe's side is the file the unit tests build (texture_override_test.cpp).
    CHECK(NewFile(patch, "host/coop_texture.c") == ReadFile(kRepo / "hookshot" / "src" / "coop_texture.c"));
    // The exe's exports, the textures it is told of, and both renderers reading through the overlay.
    CHECK(patch.find("+COOP_TEXTURE_EXPORT int hos_coop_textures(") != std::string::npos);
    CHECK(patch.find("+COOP_TEXTURE_EXPORT int hos_coop_texture_override(uint64_t address, uint64_t serial,") !=
          std::string::npos);
    CHECK(patch.find("+        hos_coop_texture_made(o, o->gpu, o->L.size,") != std::string::npos);
    CHECK(patch.find("+    hos_coop_texture_gone(o);") != std::string::npos);
    CHECK(patch.find("+        x.overlay = (overlay_fn)look(\"hos_coop_texture_overlay\");") != std::string::npos);
    // Longshot rc.5 has no WebGPU renderer (gpu/render keeps headers only): no patch reads through gpu/render.
    CHECK(patch.find("gpu/render/") == std::string::npos);
    CHECK_FALSE(std::filesystem::exists(kRepo / "hookshot" / "patches" / "0021-coop-texture-override-webgpu.patch"));
    // Nothing of the game is written: no lift, no guest write (only the pages marked for the renderers).
    for (std::size_t at = patch.find("diff --git a/"); at != std::string::npos; at = patch.find("diff --git a/", at + 1)) {
        CHECK((patch.compare(at, 18, "diff --git a/host/") == 0 || patch.compare(at, 17, "diff --git a/gpu/") == 0));
    }
    CHECK(patch.find("nx2/") == std::string::npos);
    // The module finds them by name and never writes the game's memory for a look.
    const std::string live = ReadFile(kRepo / "hookshot" / "src" / "coop_look_live.cpp");
    CHECK(live.find("look(\"hos_coop_texture_override\")") != std::string::npos);
    CHECK(live.find("CoopRuntime::Write") == std::string::npos);
}

TEST_CASE("hookshot: the sound wrap (patch 0014) is one row in 0005's table, its header hookshot/src's") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0014-coop-sound-wrap.patch");
    CHECK(NewFile(patch, "host/hos_coop_sound.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_sound.h"));
    char row[128];
    std::snprintf(row, sizeof row, "+    (%u, 0x440630, (0xd503237f, 0xa9bb7bfd, 0xa90167fa, 0xa9025ff8)),",
                  HOS_COOP_WRAP_SOUND_EMIT);
    CHECK(patch.find(row) != std::string::npos);
    // At the table's head, so 0013's rows after row 3 and this one apply in either order.
    CHECK(patch.find(" WRAPS = (\n+    # HOS_COOP_WRAP_SOUND_EMIT") != std::string::npos);
    // The id is free in the one wrap space (0005: 1-3, 0013: 4-5, 0010: 16-23).
    CHECK(HOS_COOP_WRAP_SOUND_EMIT > HOS_COOP_WRAP_EVENT_REQUEST);
    CHECK(HOS_COOP_WRAP_SOUND_EMIT < 64);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("if (id == HOS_COOP_WRAP_SOUND_EMIT) {") != std::string::npos);
}

TEST_CASE("hookshot: the pane text wrap (patch 0041) is one row in 0005's table, its header hookshot/src's") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0041-coop-pane-text-wrap.patch");
    CHECK(NewFile(patch, "host/hos_coop_pane_text.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_pane_text.h"));
    char row[128];
    std::snprintf(row, sizeof row, "+    (%u, 0x439520, (0xd503237f, 0xa9bd7bfd, 0xf9000bf5, 0xa9024ff4)),",
                  HOS_COOP_WRAP_PANE_TEXT);
    CHECK(patch.find(row) != std::string::npos);
    // After 0024's last row (9), at the table's end.
    CHECK(patch.find(" stp x20, x19\n+    # HOS_COOP_WRAP_PANE_TEXT") != std::string::npos);   // (after 0036's boss orders row)
    // The id is free in the one wrap space (1-9, 16-19, 24).
    for (const unsigned used : {HOS_COOP_WRAP_SOUND_EMIT, HOS_COOP_WRAP_GAME_OVER_SAVE, HOS_COOP_WRAP_SAVE_LOADED,
                                HOS_COOP_WRAP_EVENT_REQUEST, HOS_COOP_WRAP_BOSS_ORDER}) {
        CHECK(HOS_COOP_WRAP_PANE_TEXT != used);
    }
    CHECK(HOS_COOP_WRAP_PANE_TEXT < 64);
    // The module copies the text only while the play-test bridge is on, and never writes for it.
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const auto at = module.find("if (id == HOS_COOP_WRAP_PANE_TEXT) {");
    REQUIRE(at != std::string::npos);
    const std::string body = module.substr(at, module.find("return 0;", at) - at);
    CHECK(body.find("phase == 0 && CoopPlaytest::On()") != std::string::npos);
    CHECK(body.find("Write") == std::string::npos);
}

TEST_CASE("hookshot: minimap-blink-0130, patch 0068 gives the minimap's groups one move up and down, as across") {
    // Owner, local co-op 0.13.0 (8:9 halves, patch 0047): the minimap's icons drawn at the map, then 440 px of the 2160
    // picture above it, every other frame: up and down the icons' group took the plan's plany (bounds of the panes the
    // game places by code), across the one move ui_ex (live_map_anchor). Now one move up and down too: down by ui_ey.
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0068-coop-minimap-move.patch");
    CHECK(NewFile(patch, "host/hos_coop_minimap_move.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_minimap_move.h"));
    CHECK(patch.find("-    const float up = pushed_y != 0.0f ? 0.0f : n->plany;\n") != std::string::npos);
    CHECK(patch.find("+    const float up = hos_coop_minimap_up(pushed_y != 0.0f, live_map_anchor(n), ui_ey, n->plany);\n") !=
          std::string::npos);
    CHECK(patch.find("+#include \"hos_coop_minimap_move.h\"") != std::string::npos);
    const float ey = 1080.0f * (1.0f / (16.0f / 27.0f) - 1.0f);   // 742.5 at 8:9 (k = (8/9) / 1.5)
    // a minimap group: down by ey, whatever the plan said this present (0 or -ey: the old blink's two places)
    CHECK(hos_coop_minimap_up(0, 1, ey, 0.0f) == doctest::Approx(-742.5f));
    CHECK(hos_coop_minimap_up(0, 1, ey, -ey) == doctest::Approx(-742.5f));
    // made from a parent already moved: moves with it, never twice
    CHECK(hos_coop_minimap_up(1, 1, ey, 0.0f) == 0.0f);
    // every other pane: the plan's move, as before
    CHECK(hos_coop_minimap_up(0, 0, ey, ey) == doctest::Approx(742.5f));
    CHECK(hos_coop_minimap_up(1, 0, ey, ey) == 0.0f);
    // 16:9 and wider: ey 0, nothing moves up or down
    CHECK(hos_coop_minimap_up(0, 1, 0.0f, 0.0f) == 0.0f);
}

TEST_CASE("hookshot: the pane body wraps (patch 0042) are two rows after 0041's, its header hookshot/src's") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0042-coop-pane-body-wrap.patch");
    CHECK(NewFile(patch, "host/hos_coop_pane_body.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_pane_body.h"));
    char row[128];
    std::snprintf(row, sizeof row, "+    (%u, 0x76a460, (0xd503237f, 0xa9bc7bfd, 0xa9015ff8, 0xa90257f6)),",
                  HOS_COOP_WRAP_PANE_BODY);
    CHECK(patch.find(row) != std::string::npos);
    std::snprintf(row, sizeof row, "+    (%u, 0x377a990, (0xd503237f, 0xa9bc7bfd, 0xf9000bf7, 0xa90257f6)),",
                  HOS_COOP_WRAP_PANE_ALIAS);
    CHECK(patch.find(row) != std::string::npos);
    // After 0041's row, at the table's end.
    CHECK(patch.find(" stp x20, x19\n+    # HOS_COOP_WRAP_PANE_BODY") != std::string::npos);
    // The ids are free in the one wrap space (1-10, 16-19, 24, 25).
    for (const unsigned id : {HOS_COOP_WRAP_PANE_BODY, HOS_COOP_WRAP_PANE_ALIAS}) {
        for (const unsigned used : {HOS_COOP_WRAP_SOUND_EMIT, HOS_COOP_WRAP_GAME_OVER_SAVE, HOS_COOP_WRAP_SAVE_LOADED,
                                    HOS_COOP_WRAP_EVENT_REQUEST, HOS_COOP_WRAP_BOSS_ORDER, HOS_COOP_WRAP_PANE_TEXT}) {
            CHECK(id != used);
        }
        CHECK(id < 64);
    }
    CHECK(HOS_COOP_WRAP_PANE_BODY != HOS_COOP_WRAP_PANE_ALIAS);
    // The module copies the texts only while the play-test bridge is on, and never writes for them.
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const auto at = module.find("if (id == HOS_COOP_WRAP_PANE_BODY || id == HOS_COOP_WRAP_PANE_ALIAS) {");
    REQUIRE(at != std::string::npos);
    const std::string body = module.substr(at, module.find("return 0;", at) - at);
    CHECK(body.find("phase == 0 && CoopPlaytest::On()") != std::string::npos);
    CHECK(body.find("Write") == std::string::npos);
}

TEST_CASE("hookshot: the AI node starts (patch 0029) are one generic world event, their header hookshot/src's") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0029-coop-node-starts.patch");
    CHECK(NewFile(patch, "host/hos_coop_nodes.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_nodes.h"));
    const std::string lift = NewFile(patch, "nx2/coop_node_lift.py");
    REQUIRE(!lift.empty());
    // One event naming the node (x0) and its actor (x9, just read from [[[node + 8] + 8] + 0x1f0]).
    char call[96];
    std::snprintf(call, sizeof call, "hos_coop_world_event(%uu, c->x[0], c->x[9])", HOS_COOP_WORLD_NODE_START);
    CHECK(lift.find(call) != std::string::npos);
    CHECK(HOS_COOP_WORLD_NODE_START >= HOS_COOP_WORLD_NEXT_FIRST);
    CHECK(HOS_COOP_WORLD_NODE_START <= HOS_COOP_WORLD_NEXT_LAST);
    // The push node's start (the module's BlockNode::kStartFn), after the actor's load; words checked.
    CHECK(lift.find("(\"push node\", 0x27517c0,") != std::string::npos);
    CHECK(lift.find("(0x2751790, 0xd503237f)") != std::string::npos);
    CHECK(lift.find("(0x27517c0, 0xf940f929)") != std::string::npos);  // ldr x9, [x9, #0x1f0]
    CHECK(CoopWorld::BlockNode::kStartFn == 0x2751790);
    CHECK(patch.find("+    coop_node_lift.install(lifter, img, build_id)") != std::string::npos);
    // Generic: no block-only event or file in the hook layer, and patch 0005's files are left to it.
    CHECK(patch.find("BLOCK") == std::string::npos);
    CHECK(patch.find("diff --git a/host/hos_coop_world.h") == std::string::npos);
    CHECK(patch.find("diff --git a/host/coop_world.c") == std::string::npos);
}

// Issue 264, piece 4 (the pause menu's Multiplayer tab): patch 0030 hands the module every menu screen's update and
// asks it which page the mouse's tab strip counts; with five tabs the mouse's zones follow co-op's layout.
TEST_CASE("hookshot: the game's menu screens reach the module, the mouse knows a fifth tab (patch 0030)") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0030-coop-pause-tab.patch");
    REQUIRE_FALSE(patch.empty());
    const std::string menu = PatchedCode(patch, "host/oot_menu.c");
    REQUIRE_FALSE(menu.empty());
    const auto in_menu = [&menu](const char* code) { return menu.find(Squashed(code)) != std::string::npos; };
    // In the one tick of both platforms, after 0028's call, before the screen's own update.
    // (Longshot 3.1: the hunk's context starts inside the tick, the function's first line is its @@ header)
    CHECK(patch.find(" @@ void hos_oot_menu_tick(Ctx *c, uint64_t screen) {\n     if (!screen) return;\n") != std::string::npos);
    const auto tick = menu.find(Squashed("if (!screen) return; sprint_menu_tick(screen); hos_oot_autoload_screen(c, screen);"));
    const auto ours = menu.find(Squashed("hos_coop_game_screen_now(c, screen);"));
    CHECK(tick != std::string::npos);
    CHECK((ours != std::string::npos && ours > tick && ours - tick < 300));
    // The mouse: L and R past a fifth tab's number, five zones when the strip counts five, the module's page.
    CHECK(in_menu("enum { TAB_L = 8, TAB_R = 9 };"));
    CHECK(in_menu("return strip && peek(strip + 0x328, &n, sizeof n) && n == 5 ? 5 : 4;"));
    // (the fifth zone is a tab to step to only while the module has its page: -1 or 4; -2 without one)
    CHECK(in_menu("return x < -462 ? 0 : x < 6 ? 1 : x < 474 ? 2 : x < 916 ? 3 : hos_coop_game_pause_page_now() >= -1 "
                  "? 4 : -1;"));
    CHECK(in_menu("const int coop = hos_coop_game_pause_page_now(); return coop >= 0 ? coop : page_now;"));
    CHECK(in_menu("const int cur = pause ? pause_page() : page;"));
    // The bridge asks the module's optional exports; without them, or with co-op off, nothing changes.
    const std::string bridge = PatchedCode(patch, "host/coop_bridge.c");
    CHECK(bridge.find(Squashed("coop_game_screen = (void (*)(void *, uint64_t))(void *)GetProcAddress(m, "
                               "\"hos_coop_game_screen\");")) != std::string::npos);
    CHECK(bridge.find(Squashed("if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) == 2 && coop_game_screen) "
                               "coop_game_screen(c, screen);")) != std::string::npos);
    CHECK(bridge.find(Squashed("return __atomic_load_n(&state, __ATOMIC_ACQUIRE) == 2 && coop_pause_page ? "
                               "coop_pause_page() : -2;")) != std::string::npos);
    // Longshot's own call: no lift hook, no wrapped function, the API header as it was.
    CHECK(patch.find("diff --git a/nx2/") == std::string::npos);
    CHECK(patch.find("diff --git a/host/hos_coop_api.h") == std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT void hos_coop_game_screen(void* ctx, uint64_t screen) noexcept {") !=
          std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_game_pause_page(void) noexcept {") != std::string::npos);
    CHECK(module.find("return g_on ? CoopPauseTab::MousePage() : -2;") != std::string::npos);   // (off: no page)
    // The menu mouse held off while co-op presses the game's buttons for the player (coop_auto_press.h): the menu's
    // mouse frame asks after taking its sample (the hunk's context: its !got return), so the sample is dropped (no hover moves the focus, no click later).
    CHECK(patch.find("+    coop_menu_mouse_held = (int (*)(void))(void *)GetProcAddress(m, \"hos_coop_menu_mouse_held\");") !=
          std::string::npos);
    CHECK(patch.find("+    if (hos_coop_menu_mouse_held_now()) {") != std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_menu_mouse_held(void) noexcept {") != std::string::npos);
    CHECK(module.find("return g_on && CoopTitle::MenuMouseHeld() ? 1 : 0;") != std::string::npos);
}

// build-nav-lock-seats-skip-title-0143: the local co-op seats are held during co-op's title load / way back to the title
// (patch 0091, patches-v4 0053: one more optional export), and skip title checks a press right before it chooses.
TEST_CASE("hookshot: the seats are held during co-op's menu runs, skip title rechecks a press (patch 0091, v4 0053)") {
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_seats_held(void) noexcept {") != std::string::npos);
    CHECK(module.find("return g_on && CoopNavLock::SeatsHeld(CoopGameClock::NowMs()) ? 1 : 0;") != std::string::npos);
    const std::string v3 = ReadFile(kRepo / "hookshot" / "patches" / "0091-coop-nav-lock-seats.patch");
    CHECK(v3.find("+    coop_seats_held = (int (*)(void))(void *)GetProcAddress(m, \"hos_coop_seats_held\");") !=
          std::string::npos);
    CHECK(v3.find("+    return __atomic_load_n(&state, __ATOMIC_ACQUIRE) == 2 && coop_seats_held ? coop_seats_held() : 0;") !=
          std::string::npos);   // (co-op off or an older module: never held)
    CHECK(v3.find("+        const int held = rx_option(1, 0) || hos_coop_seats_held_now();") != std::string::npos);
    CHECK(v3.find("+        if (held) local_after_menu[id] = 1;") != std::string::npos);   // (then wait for the release)
    CHECK(v3.find("+        if (local && (held || local_after_menu[id] ||") != std::string::npos);
    // The recheck sits right before Button::Decide (after the steady wait), with input()'s own stop line.
    const std::size_t recheck = v3.find("+    if (__atomic_load_n(&hos_coop_pad, __ATOMIC_RELAXED) != 0) {");
    const std::size_t decide = v3.find("     decide(c);", recheck == std::string::npos ? 0 : recheck);
    REQUIRE(recheck != std::string::npos);
    REQUIRE(decide != std::string::npos);
    CHECK(v3.find("+        stop(\"stopped: a button, key or click of yours (the title is yours)\");", recheck) < decide);
    const std::string v4 = ReadFile(kRepo / "hookshot" / "patches-v4" / "0053-coop-v4-nav-lock-seats.patch");
    CHECK(v4.find("hos_coop_bridge_sym(\"hos_coop_seats_held\")") != std::string::npos);
    CHECK(v4.find("+int hos_coop_seats_held_now(void) {") != std::string::npos);
    CHECK(v4.find("+        const int menu = hos_input_held() || hos_coop_seats_held_now();") != std::string::npos);
}

TEST_CASE("hookshot: the save-load wraps (patch 0024) are four rows in 0005's table, their header hookshot/src's") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0024-coop-save-load-wrap.patch");
    CHECK(NewFile(patch, "host/hos_coop_save_load.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_save_load.h"));
    const struct {
        unsigned id;
        const char* rest;
    } rows[] = {
        {HOS_COOP_WRAP_SAVE_LOADED, "0x32d8690, (0xd503237f, 0xa9be7bfd, 0xf9000bf3, 0x910003fd)),"},
        {HOS_COOP_WRAP_SAVE_LOAD_START, "0x32c1db0, (0xd503237f, 0xa9bd7bfd, 0xf9000bf5, 0xa9024ff4)),"},
        {HOS_COOP_WRAP_TEMP_LOAD_START, "0x32c2080, (0xd503237f, 0xa9bf7bfd, 0x910003fd, 0xb000dea8)),"},
        {HOS_COOP_WRAP_GAME_OVER_SAVE, "0x32bbce0, (0xd503237f, 0xa9be7bfd, 0xf9000bf3, 0x910003fd)),"},
    };
    for (const auto& r : rows) {
        char row[128];
        std::snprintf(row, sizeof row, "+    (%u, %s", r.id, r.rest);
        CHECK_MESSAGE(patch.find(row) != std::string::npos, row);
        // Free in the one wrap space (0005: 1-3, 0013: 4-5, 0010: 16-23, 0014: 24).
        CHECK(r.id > HOS_COOP_WRAP_ACTION_VERB);
        CHECK(r.id < 16);
    }
    // After 0013's last row, at the table's end.
    CHECK(patch.find("     (5, 0xc08f0,") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("CoopSave::NoteGameSaveLoad(id != HOS_COOP_WRAP_SAVE_LOADED)") != std::string::npos);
    CHECK(module.find("CoopSave::NoteGameOverSave()") != std::string::npos);
    CHECK(module.find("(level.wraps >> HOS_COOP_WRAP_GAME_OVER_SAVE & 1) != 0") != std::string::npos);
    CHECK(module.find("CoopSave::SetNativeSaveLoads(loads)") != std::string::npos);
}

TEST_CASE("hookshot: Longshot's own menu opens by a want, not a posted key (patch 0037, player report 261)") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0037-coop-menu-want-longshot.patch");
    CHECK(patch.find("+#define HOS_COOP_MENU_WANT_LONGSHOT (-3)") != std::string::npos);
    CHECK(patch.find("coop_want == HOS_COOP_MENU_WANT_LONGSHOT") != std::string::npos);
    // The module's number is the patch's, and nothing posts a key to the game's window any more.
    const std::string pause = ReadFile(kRepo / "hookshot" / "src" / "coop_pause.h");
    CHECK(pause.find("kWantLongshotMenu = -3;") != std::string::npos);
    const std::string tab = ReadFile(kRepo / "hookshot" / "src" / "coop_pause_tab_module.cpp");
    CHECK(tab.find("&CoopPause::WantLongshotMenu") != std::string::npos);
    CHECK(tab.find("PostMessageA") == std::string::npos);
    CHECK(tab.find("WM_KEYDOWN") == std::string::npos);
    // The old header test (0012) still holds: the want is a new patch's line, not a change of 0012's file.
    CHECK(ReadFile(kRepo / "hookshot" / "src" / "hos_coop_menu.h").find("WANT_LONGSHOT") == std::string::npos);
}

namespace {
int g_menu_shows = 0, g_menu_wants = 0;
void FakeMenuShow() { ++g_menu_shows; }
void FakeMenuWant() { ++g_menu_wants; }
}  // namespace

// v4 never read the want above (no hos_coop_menu tabs there): the button made its sound and nothing opened. Patch-v4
// 0045 hands the module the game's game_insert_menu_show through host_sym; the module calls it when it is there.
TEST_CASE("hookshot: Longshot Settings on v4 opens the Insert menu through host_sym (patches-v4 0045)") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches-v4" / "0045-coop-v4-longshot-menu.patch");
    CHECK(patch.find("+    {\"game_insert_menu_show\", (void *)game_insert_menu_show},") != std::string::npos);
    CHECK(patch.find("+pub extern \"C\" fn game_insert_menu_show() {") != std::string::npos);
    CHECK(patch.find("+    menu::with(menu::Menu::open);") != std::string::npos);
    CHECK(patch.find("+void game_insert_menu_show(void);") != std::string::npos);
    CHECK(std::string(CoopLongshotMenu::kShowName) == "game_insert_menu_show");
    // v4: the game's open, no want. v3 (no such name): the want, as patch 0037 reads it.
    CHECK(CoopLongshotMenu::Open(&FakeMenuShow, &FakeMenuWant));
    CHECK(g_menu_shows == 1);
    CHECK(g_menu_wants == 0);
    CHECK_FALSE(CoopLongshotMenu::Open(nullptr, &FakeMenuWant));
    CHECK(g_menu_shows == 1);
    CHECK(g_menu_wants == 1);
    const std::string tab = ReadFile(kRepo / "hookshot" / "src" / "coop_pause_tab_module.cpp");
    CHECK(tab.find("CoopHostSym::Find(CoopLongshotMenu::kShowName)") != std::string::npos);
}

TEST_CASE("hookshot: the Insert menu takes the pads the game would, whichever window is in front (patch 0039, report 261)") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0039-coop-menu-pads-behind.patch");
    // The menu: no focus test on the pads; the host decides which are the game's.
    CHECK(patch.find("-    const uint32_t raw = mine && host && host->pad_raw ? host->pad_raw() : 0, pad_press = raw & ~pad_held;") !=
          std::string::npos);
    CHECK(patch.find("+    const uint32_t raw = host && host->pad_raw ? host->pad_raw() : 0, pad_press = raw & ~pad_held;") !=
          std::string::npos);
    // The host: behind other windows the pads take the menu's path, or none at all; a test's presses are the open menu's.
    CHECK(patch.find("+            pads_to_game(buttons, stick, NULL, 0);") != std::string::npos);
    CHECK(patch.find("+        else InterlockedExchange(&pad_raw_now, 0);") != std::string::npos);
    CHECK(patch.find("+    test_presses_to_menu(buttons, stick);") != std::string::npos);
    CHECK(patch.find("+uint32_t hos_pad_raw(void) { return (uint32_t)pad_raw_now | (uint32_t)pad_raw_test; }") !=
          std::string::npos);
    // Only what the Linux AppImage ships (no tests/): the behaviour test is ours, on the patched source.
    CHECK(patch.find("diff --git a/tests/") == std::string::npos);
    CHECK(ReadFile(kRepo / "tools" / "hookshot" / "menu_pads_behind_test.py").find("pads_to_game") != std::string::npos);
}

TEST_CASE("hookshot: the boss orders wrap (patch 0036) is one row in 0005's table, its header hookshot/src's") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0036-coop-boss-orders-wrap.patch");
    CHECK(NewFile(patch, "host/hos_coop_boss_orders.h") ==
          ReadFile(kRepo / "hookshot" / "src" / "hos_coop_boss_orders.h"));
    char row[160];
    std::snprintf(row, sizeof row, "+    (%u, 0x%llx, (0xd503237f, 0xd10103ff, 0xa9027bfd, 0xa9034ff4)),",
                  HOS_COOP_WRAP_BOSS_ORDER, static_cast<unsigned long long>(CoopBossOrders::addr::kReceive));
    CHECK_MESSAGE(patch.find(row) != std::string::npos, row);
    // Free in the one wrap space (0005: 1-3, 0013: 4-5, 0024: 6-9, 0010: 16-23, 0014: 24).
    CHECK(HOS_COOP_WRAP_BOSS_ORDER > HOS_COOP_WRAP_GAME_OVER_SAVE);
    CHECK(HOS_COOP_WRAP_BOSS_ORDER < 16);
    // After 0024's last row, at the table's end.
    CHECK(patch.find("     (9, 0x32bbce0,") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("id == HOS_COOP_WRAP_BOSS_ORDER && phase == 0") != std::string::npos);
    CHECK(module.find("t.OnReceive(x[0], actor, type, payload, t_own_call)") != std::string::npos);
    CHECK(module.find("WrapIn(HOS_COOP_WRAP_BOSS_ORDER) && Env(\"LICHII_COOP_BOSS_ORDERS\") != \"0\"") !=
          std::string::npos);
}

TEST_CASE("hookshot: Ganondorf's floor tiles wrap (patch 0081, patches-v4 0031) is one row more, its header hookshot/src's") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0081-coop-boss-tiles-wrap.patch");
    CHECK(NewFile(patch, "host/hos_coop_boss_tiles.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_boss_tiles.h"));
    // The row, with the function's first words (read from the game's main: pacibsp; stp x29, x30, [sp, #-0x20]!;
    // stp x20, x19, [sp, #0x10]; mov x29, sp), after 0058's last row at the table's end.
    char row[160];
    std::snprintf(row, sizeof row, "+    (%u, 0x%llx, (0xd503237f, 0xa9be7bfd, 0xa9014ff4, 0x910003fd)),",
                  HOS_COOP_WRAP_BOSS_TILE, static_cast<unsigned long long>(CoopBossOrders::addr::kTileReceive));
    CHECK_MESSAGE(patch.find(row) != std::string::npos, row);
    CHECK(patch.find("     (39, 0x2df6c80,") != std::string::npos);
    // Free in the one wrap space: the id after the boss orders' (12-15 unused, 16-23 the pads').
    CHECK(HOS_COOP_WRAP_BOSS_TILE == HOS_COOP_WRAP_BOSS_ORDER + 1);
    // Longshot v4: one wrap site with its own wrapper and hello bit, self-contained (appended, so it rebases).
    const std::string v4 = ReadFile(kRepo / "hookshot" / "patches-v4" / "0031-coop-v4-boss-tiles-wrap.patch");
    char fn[64];
    std::snprintf(fn, sizeof fn, "+builds.e0f3ccfa = { fn = \"f_%llx\" }",
                  static_cast<unsigned long long>(0x80020000ull + CoopBossOrders::addr::kTileReceive));
    CHECK_MESSAGE(v4.find(fn) != std::string::npos, fn);
    CHECK(v4.find("+name = \"coop.wrap.bossTile\"") != std::string::npos);
    CHECK(v4.find("+wrapper = \"hos_coop_wrap_11\"") != std::string::npos);
    CHECK(v4.find("+COOP_WRAPPER(11)") != std::string::npos);
    CHECK(v4.find("(1ull << 11);") != std::string::npos);
    CHECK(v4.find("+coop.wrap.bossTile\tcore") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("id == HOS_COOP_WRAP_BOSS_TILE && phase == 0") != std::string::npos);
    CHECK(module.find("t.OnTileReceive(x[0], actor, type, hash, t_own_call)") != std::string::npos);
}

TEST_CASE("hookshot: the skeletons' world build (patch 0082, patches-v4 0033) is wrap 12 on five rows, entry sites on v4") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0082-coop-pose-world.patch");
    CHECK(NewFile(patch, "host/hos_coop_pose_world.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_pose_world.h"));
    // Free in the one wrap space: 11 is 0081's, 12-15 were unused (16-23 the pads').
    CHECK(HOS_COOP_WRAP_POSE_WORLD == HOS_COOP_WRAP_BOSS_TILE + 1);
    // The five rows (six first words each, read from the game's main), after 0081's row.
    for (const char* row : {"+    (12, 0x14e0720, (0xa941a009, 0x52a1800b, 0xb940012a, 0x6a2a017f, 0x540002c1, 0xf9401c2a)),",
                            "+    (12, 0x14e0960, (0xa941a009, 0x79409403, 0x52a1800b, 0xb940012a, 0x6a2a017f, 0x540002c1)),",
                            "+    (12, 0x14e0a80, (0xd503237f, 0xd10203ff, 0xa9047bfd, 0xf9002bf7, 0xa90657f6, 0xa9074ff4)),",
                            "+    (12, 0x14e0d00, (0xd503237f, 0xd10283ff, 0xa9057bfd, 0xa90667fa, 0xa9075ff8, 0xa90857f6)),",
                            "+    (12, 0x14e0ff0, (0xd503237f, 0xd10183ff, 0xa9037bfd, 0xf90023f5, 0xa9054ff4, 0x9100c3fd)),"}) {
        CHECK_MESSAGE(patch.find(row) != std::string::npos, row);
    }
    CHECK(patch.find("     (11, 0x2718ee0,") != std::string::npos);
    // Longshot v4: a data entry site beside each actors.pose* (review-design-anim-sync-p4-r3 item 1), no wrap.
    const std::string v4 = ReadFile(kRepo / "hookshot" / "patches-v4" / "0033-coop-v4-pose-world.patch");
    for (const char* fn : {"f_81500ff0", "f_81500720", "f_81500960", "f_81500a80", "f_81500d00"}) {
        const std::string entry = std::string("+builds.e0f3ccfa = { fn = \"") + fn + "\" }";
        CHECK_MESSAGE(v4.find(entry) != std::string::npos, entry);
    }
    for (int n = 1; n <= 5; ++n) {
        const std::string k = std::to_string(n);
        CHECK(v4.find("+name = \"coop.poseWorld" + k + "\"") != std::string::npos);
        CHECK(v4.find("+engine = \"hos_coop_site_pose_world" + k + "\"") != std::string::npos);
        CHECK(v4.find("+coop.poseWorld" + k + "\tcore") != std::string::npos);
        CHECK(v4.find("+int hos_coop_site_pose_world" + k + "(Ctx *c) { return pose_world(c); }") != std::string::npos);
    }
    CHECK(v4.find("+    (void)hos_coop_wrap(12u, 0, c);") != std::string::npos);
    CHECK(v4.find("(1ull << 11) | (1ull << 12);") != std::string::npos);
    CHECK(v4.find("+at = \"wrap\"") == std::string::npos);
    CHECK(v4.find("COOP_WRAPPER(12)") == std::string::npos);
    // The module: first in Wrap (the hottest wrap), phase 0 writes, always 0; the hello tells CoopPose.
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t wrap = module.find("int Wrap(std::uint32_t id, int phase, std::uint64_t* x, void* ctx) {");
    const std::size_t pose = module.find("if (id == HOS_COOP_WRAP_POSE_WORLD) {");
    const std::size_t pause = module.find("if (id == HOS_COOP_WRAP_EVENT_PAUSE || id == HOS_COOP_WRAP_EVENT_PAUSE_QUICK) {");
    REQUIRE(wrap != std::string::npos);
    REQUIRE(pose != std::string::npos);
    CHECK(wrap < pose);
    CHECK(pose < pause);
    CHECK(module.find("CoopPose::ApplyAtWorldBuild(guest, x[0]);") != std::string::npos);
    CHECK(module.find("CoopPose::SetWorldWrap(WrapIn(HOS_COOP_WRAP_POSE_WORLD));") != std::string::npos);
}

TEST_CASE("hookshot: the crawl's room check (patch 0046, 0.13.0 downed-move) is one row after 0045's, answered only for our downed Link") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0046-coop-crawl-room.patch");
    CHECK(NewFile(patch, "host/hos_coop_crawl.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_crawl.h"));
    // The row, with the function's first words (read from the game's main: pacibsp; stp x29, x30, [sp, #-0x30]!;
    // str x28; stp x20, x19; mov x29, sp; sub sp, sp, #0xec0), right after 0045's last row.
    CHECK(patch.find("+    (31, 0x301ac50, (0xd503237f, 0xa9bd7bfd, 0xf9000bfc, 0xa9024ff4, 0x910003fd, 0xd13b03ff)),") !=
          std::string::npos);
    CHECK(patch.find("     (30, 0x2eb26b0,") != std::string::npos);
    CHECK(HOS_COOP_WRAP_CRAWL_ROOM == 31);  // free in the one wrap space (0045: 28-30) and in the hello's 64 bits
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    // Phase 0 only; "no room" (x0 = 0, the game's function skipped) only when the dbno body says so; else the game's.
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_CRAWL_ROOM && phase == 0) {");
    REQUIRE(from != std::string::npos);
    // (it sits before 0049's pose-play branch, which sits before the shooter branch: the shooter test reads that
    // branch up to the action verb's)
    const std::size_t to = module.find("if ((id == HOS_COOP_WRAP_POSE_PLAY || id == HOS_COOP_WRAP_POSE_PLAY_2) && phase == 0) {", from);
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    CHECK(branch.find("if (CoopDbno::Body::TheCrawl().NoRoom(x[0])) {") != std::string::npos);
    CHECK(branch.find("x[0] = 0;") != std::string::npos);
    CHECK(branch.find("Write(") == std::string::npos);  // no guest memory written
}

TEST_CASE("hookshot: the game's AS play request (patch 0049, 0.13.0 downed-move root fix) is one row after 0046's, skipped only on our held Link's slot 0") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0049-coop-pose-play.patch");
    CHECK(NewFile(patch, "host/hos_coop_pose_play.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_pose_play.h"));
    // The row, with the function's first words (read from the game's main, main+0x2022a0: pacibsp; sub sp, sp, #0x80;
    // stp x29, x30, [sp, #0x40]; str x23, [sp, #0x50]; stp x22, x21, [sp, #0x60]; stp x20, x19, [sp, #0x70]), right
    // after 0046's row. The same function the puppets play through (CoopPuppet::addr::kPlayAs).
    CHECK(patch.find("+    (32, 0x2022a0, (0xd503237f, 0xd10203ff, 0xa9047bfd, 0xf9002bf7, 0xa90657f6, 0xa9074ff4)),") !=
          std::string::npos);
    CHECK(patch.find("     (31, 0x301ac50,") != std::string::npos);
    CHECK(CoopPuppet::addr::kPlayAs == 0x2022a0);
    CHECK(HOS_COOP_WRAP_POSE_PLAY == 32);  // the next id after 0046's 31; in the hello's 64 bits
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t from = module.find("if ((id == HOS_COOP_WRAP_POSE_PLAY || id == HOS_COOP_WRAP_POSE_PLAY_2) && phase == 0) {");
    REQUIRE(from != std::string::npos);
    const std::size_t to = module.find("if (id == HOS_COOP_WRAP_SHOOTER_PREPARE ||", from);
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    // Every other actor: one read and the game's play (the held actor first, before any name read).
    CHECK(branch.find("HeldActor()") < branch.find("x[0] + 8"));
    CHECK(branch.find("slot != 0") != std::string::npos);
    CHECK(branch.find("TheCrawl().SkipPlay(actor, slot, std::string_view(name))") != std::string::npos);
    // design-carry-free-actions P3: our own carried Link is no longer held in a pose (lift-anim-0131's Body is gone).
    CHECK(branch.find("TheBody()") == std::string::npos);
    CHECK(branch.find("CoopCarriedPose::TheCarriers().Any()") < branch.find("x[0] + 8"));  // order 2: third-game carriers
    CHECK(branch.find("CoopCarriedPose::TheCarriers().SkipPlay(actor, slot, std::string_view(name),") != std::string::npos);
    CHECK(branch.find("x[0] = 1;") != std::string::npos);  // the request's own "already playing" answer
    CHECK(branch.find("Write(") == std::string::npos);     // no guest memory written
    CHECK(module.find("WrapIn(HOS_COOP_WRAP_POSE_PLAY)") != std::string::npos);  // the hello's log line
}

TEST_CASE("hookshot: the game's other AS play request (patch 0057, row 44) is one row after 0056's, skipped as 0049's on our held Link's slot 0") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0057-coop-pose-play2.patch");
    CHECK(NewFile(patch, "host/hos_coop_pose_play2.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_pose_play2.h"));
    // The row, with the function's first words (read from the game's main, main+0xace1b0: pacibsp; sub sp, sp, #0x80;
    // stp x29, x30, [sp, #0x40]; stp x24, x23, [sp, #0x50]; stp x22, x21, [sp, #0x60]; stp x20, x19, [sp, #0x70]),
    // right after 0056's row.
    CHECK(patch.find("+    (38, 0xace1b0, (0xd503237f, 0xd10203ff, 0xa9047bfd, 0xa9055ff8, 0xa90657f6, 0xa9074ff4)),") !=
          std::string::npos);
    CHECK(patch.find("     (37, 0x9352f0,") != std::string::npos);
    CHECK(HOS_COOP_WRAP_POSE_PLAY_2 == 38);  // the next id after 0056's 37; in the hello's 64 bits
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    // The same branch as 0049's (the same request, the same "already playing" answer): one handler for both ids.
    CHECK(module.find("if ((id == HOS_COOP_WRAP_POSE_PLAY || id == HOS_COOP_WRAP_POSE_PLAY_2) && phase == 0) {") !=
          std::string::npos);
    const std::size_t first = module.find("id == HOS_COOP_WRAP_POSE_PLAY_2");
    REQUIRE(first != std::string::npos);
    CHECK(module.find("id == HOS_COOP_WRAP_POSE_PLAY_2", first + 1) == std::string::npos);  // (no second branch)
    CHECK(module.find("WrapIn(HOS_COOP_WRAP_POSE_PLAY_2)") != std::string::npos);  // the hello's log line
}

TEST_CASE("hookshot: the game's equip from the save (patch 0058, gear-refused-0130) is one row after 0057's, skipped only for the actors we dress") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0058-coop-equip-skip.patch");
    CHECK(NewFile(patch, "host/hos_coop_equip_skip.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_equip_skip.h"));
    // The row, with the function's first words (read from the game's main, main+0x2df6c80: pacibsp; sub sp, sp,
    // #0x140; stp x29, x30, [sp, #0xe0]; stp x28, x27, [sp, #0xf0]; stp x26, x25, [sp, #0x100]; stp x24, x23,
    // [sp, #0x110]), right after 0057's row: a game build with other words leaves it unwrapped.
    CHECK(patch.find("+    (39, 0x2df6c80, (0xd503237f, 0xd10503ff, 0xa90e7bfd, 0xa90f6ffc, 0xa91067fa, 0xa9115ff8)),") !=
          std::string::npos);
    CHECK(patch.find("     (38, 0xace1b0,") != std::string::npos);
    CHECK(HOS_COOP_WRAP_EQUIP_SKIP == 39);  // the next id after 0057's 38; in the hello's 64 bits
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_EQUIP_SKIP && phase == 0) {");
    REQUIRE(from != std::string::npos);
    const std::size_t to = module.find("if ((id == HOS_COOP_WRAP_POSE_PLAY", from);
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    // One read (the EquipmentUser's actor, +0x18) and the Director's published actors; no name compare, no write.
    CHECK(branch.find("x[0] + 0x18") != std::string::npos);
    CHECK(branch.find("TheDirector().DressedByUs(actor)") != std::string::npos);
    CHECK(branch.find("return 0;") < branch.find("return 1;"));  // (everything else runs the game's equip)
    CHECK(branch.find("Write(") == std::string::npos);
    CHECK(branch.find("find(\"") == std::string::npos);
    CHECK(module.find("WrapIn(HOS_COOP_WRAP_EQUIP_SKIP)") != std::string::npos);  // the hello's log line
}

TEST_CASE("hookshot: the event pause (patch 0067, design-pause-run-v2 phase 1): two rows after 0059's, first in the wrap, passes through when not in force") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0067-coop-event-pause.patch");
    CHECK(NewFile(patch, "host/hos_coop_event_pause.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_event_pause.h"));
    // main+0xa6740 / main+0xa66a0's first words, from dump/main.plain (reports/pause-run-v2-p1.md): pacibsp; stp x29,
    // x30, [sp, #-0x40]!; stp x24, x23; stp x22, x21; stp x20, x19; mov x29, sp / ldr w8, [x0, #0x30]; mov w9, #1;
    // lsl w9, w9, w1; and w8, w9, w8, lsr #10; tst w8, #0x3f; b.ne.
    CHECK(patch.find("+    (43, 0xa6740, (0xd503237f, 0xa9bc7bfd, 0xa9015ff8, 0xa90257f6, 0xa9034ff4, 0x910003fd)),") !=
          std::string::npos);
    CHECK(patch.find("+    (44, 0xa66a0, (0xb9403008, 0x52800029, 0x1ac12129, 0x0a482928, 0x7200151f, 0x54000401)),") !=
          std::string::npos);
    CHECK(patch.find("     (40, 0x2028f0,") != std::string::npos);  // (context: after 0059's row, before 0064's)
    CHECK(HOS_COOP_WRAP_EVENT_PAUSE == 43);        // after 0066's 42; in the hello's 64 bits
    CHECK(HOS_COOP_WRAP_EVENT_PAUSE_QUICK == 44);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    // The module's wrap: not in force -> the game's (before any read); refused -> 1 at phase 0, x0 0 at phase 1; no write.
    const std::string run = ReadFile(kRepo / "hookshot" / "src" / "coop_event_run_module.cpp");
    const std::size_t wrap = module.find("int Wrap(std::uint32_t id, int phase, std::uint64_t* x, void* ctx) {");
    REQUIRE(wrap != std::string::npos);
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_EVENT_PAUSE || id == HOS_COOP_WRAP_EVENT_PAUSE_QUICK) {", wrap);
    REQUIRE(from != std::string::npos);
    // The second branch (hot: every pause of every actor), right after anim-sync P4's pose branch (hotter: every
    // skeleton, every frame; its own test checks it is first).
    const std::size_t first = module.find("if (id == ", wrap);
    CHECK(first == module.find("if (id == HOS_COOP_WRAP_POSE_WORLD) {", wrap));
    CHECK(module.find("if (id == ", first + 1) == from);
    CHECK(module.find("return CoopEventRun::Wrap(id, phase, x);", from) < NextWrapBranch(module, from));
    CHECK(module.find("CoopEventRun::NoteRequest(name, x[0] != 0);") != std::string::npos);
    // The kept latch is sampled every frame right after the load flag (appendix B's load-end fallback; review nit of
    // 9c7545a79: sampled only in the wrap, and never during a load, the fallback could end only by 30 s).
    CHECK(module.find("CoopNativeUi::SetSceneLoading(loading);\n            CoopEventRun::Frame();") != std::string::npos);
    CHECK(run.find("void Frame() {") != std::string::npos);
    CHECK(run.find("const bool kept = !load") == std::string::npos);
    CHECK(module.find("WrapIn(HOS_COOP_WRAP_EVENT_PAUSE) && WrapIn(HOS_COOP_WRAP_EVENT_PAUSE_QUICK)") != std::string::npos);
    const std::size_t w = run.find("int Wrap(std::uint32_t /*id*/, int phase, std::uint64_t* x) {");
    REQUIRE(w != std::string::npos);
    const std::string body = run.substr(w);
    const std::size_t gate = body.find("if (!CoopPauseWorldMode::InForce()) return 0;");
    REQUIRE(gate != std::string::npos);
    CHECK(gate < body.find("IsMember("));
    CHECK(gate < body.find("KeptNow()"));
    CHECK(gate < body.find("SceneLoading()"));
    CHECK(body.find("if (std::exchange(refused, false)) x[0] = 0;") < gate);
    CHECK(body.find("g_api->write") == std::string::npos);
    CHECK(body.find("Write(") == std::string::npos);
    // Phase 2 (cutscenes): the kind test is the plan's own table (0 and the hide-thoroughly 4), before any read.
    // Kind 4 only from f_80badf90's site: the site is the caller's return (x30) as main+ (review of 4e7701004).
    CHECK(body.find("const std::uint64_t site = x[30] - (g_api != nullptr ? g_api->main_base : 0);") != std::string::npos);
    CHECK(body.find("if (!RefusedKind(kind, site)) {") != std::string::npos);
    CHECK(body.find("EventRunPlan(true, kind, site, member, load, kept)") != std::string::npos);
    CHECK(body.find("kind != kEventKind") == std::string::npos);
    CHECK(gate < body.find("if (!RefusedKind(kind, site)) {"));
    CHECK(body.find("if (!RefusedKind(kind, site)) {") < body.find("IsMember("));
    // Phase 3 (appendix D3): only a refused actor goes in the refused set (after the plan said refuse), and the set
    // lives for one event (forgotten every frame on the event word's fall, a load's start, out of force).
    const std::size_t added = body.find("CoopEventRefused::TheSet().Add(x[0]);");
    REQUIRE(added != std::string::npos);
    CHECK(body.find("!= Answer::refuse) return 0;") < added);
    CHECK(run.find("forgetter.Frame(CoopEventShield::EventRunning()") < w);
    CHECK(run.find("CoopEventRefused::TheSet().Forget();") < w);
    // The shield has one writer: the downed system's key (coop_dbno_body.cpp Step), wanted while lying or shielded.
    const std::string dbno = ReadFile(kRepo / "lichii" / "hook" / "coop_dbno_body.cpp");
    CHECK(dbno.find("Step(guest, shield_, Pending::shield, want_.life, main_base, want_.lying || want_.shielded)") !=
          std::string::npos);
    CHECK(dbno.find("Step(guest, unseen_, Pending::unseen, want_.emitter, main_base, want_.lying)") != std::string::npos);
}

TEST_CASE("hookshot: the camera switcher (patch 0064, cam-shake-0131) is one row after 0059's, the Crawl bit is set there, on the game's thread") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0064-coop-crawl-camera.patch");
    CHECK(NewFile(patch, "host/hos_coop_crawl_camera.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_crawl_camera.h"));
    // main+0x27bf960's first words, from dump/main.plain (text at file offset 0x100): pacibsp; sub sp, sp, #0x1a0;
    // stp d13, d12, [sp, #0x110]; stp d11, d10, [sp, #0x120]; stp d9, d8, [sp, #0x130]; stp x29, x30, [sp, #0x140].
    CHECK(patch.find("+    (41, 0x27bf960, (0xd503237f, 0xd10683ff, 0x6d1133ed, 0x6d122beb, 0x6d1323e9, 0xa9147bfd)),") !=
          std::string::npos);
    CHECK(patch.find("     (40, 0x2028f0,") != std::string::npos);
    CHECK(HOS_COOP_WRAP_CRAWL_CAMERA == 41);  // the next id after 0059's 40; in the hello's 64 bits
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_CRAWL_CAMERA && phase == 0) {");
    REQUIRE(from != std::string::npos);
    const std::size_t to = NextWrapBranch(module, from);
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    CHECK(branch.find("SwitcherCamera(guest, x[0])") != std::string::npos);
    CHECK(branch.find("return 1") == std::string::npos);  // the game's switcher always runs
    CHECK(module.find("SetCameraWrapped(WrapIn(HOS_COOP_WRAP_CRAWL_CAMERA))") != std::string::npos);
    // The present thread no longer writes the bit: CrawlCamera only publishes the word (no Fetch32 / Write in it).
    const std::string body = ReadFile(kRepo / "lichii" / "hook" / "coop_dbno_body.cpp");
    const std::size_t a = body.find("void Crawl::CrawlCamera(");
    const std::size_t b = body.find("bool Crawl::SwitcherCamera(");
    REQUIRE(a != std::string::npos);
    REQUIRE(b != std::string::npos);
    const std::string crawl_camera = body.substr(a, b - a);
    CHECK(crawl_camera.find("Fetch32(") == std::string::npos);
    CHECK(crawl_camera.find("Write(") == std::string::npos);
}

TEST_CASE("hookshot: the game's selected-item step (patch 0066, design-carry-slot) is one row after 0064's, skipped only for the actors we dress") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0066-coop-item-step.patch");
    CHECK(NewFile(patch, "host/hos_coop_item_step.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_item_step.h"));
    // The row, with the function's first words (main+0x30150a0 in reports/main.flat: pacibsp; sub sp, sp, #0xe0;
    // stp x29, x30, [sp, #0x90]; stp x26, x25, [sp, #0xa0]; stp x24, x23, [sp, #0xb0]; stp x22, x21, [sp, #0xc0]),
    // right after 0064's row. Hookshot announces the hello's bit only when these words match (0005's check), so a game
    // build with other words leaves it unwrapped and the module's branch never runs.
    CHECK(patch.find("+    (42, 0x30150a0, (0xd503237f, 0xd10383ff, 0xa9097bfd, 0xa90a67fa, 0xa90b5ff8, 0xa90c57f6)),") !=
          std::string::npos);
    CHECK(patch.find("     (41, 0x27bf960,") != std::string::npos);
    CHECK(HOS_COOP_WRAP_ITEM_STEP == 42);  // the next id after 0064's 41; in the hello's 64 bits
    // The patch says plainly that the skip also skips the step's two entry checks.
    CHECK(patch.find("main+0x573ee0") != std::string::npos);
    CHECK(patch.find("main+0x5741f0") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_ITEM_STEP && phase == 0) {");
    REQUIRE(from != std::string::npos);
    const std::size_t to = NextWrapBranch(module, from);
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    // One read (the item object's actor, +0x110) and the Director's published actors; no write to the game.
    CHECK(branch.find("x[0] + 0x110") != std::string::npos);
    CHECK(branch.find("TheDirector().DressedByUs(actor)") != std::string::npos);
    CHECK(branch.find("return 0;") < branch.find("return 1;"));  // (everything else runs the game's step)
    // design-carry-slot P3b: the only writes are their item object's, by the game's own set item's stores (SetTheirs),
    // and only for an actor whose item the Director knows.
    CHECK(branch.find("Write(") == std::string::npos);
    CHECK(branch.find("CoopPuppet::TheDirector().ItemOf(actor)") < branch.find("SetTheirItem(x[0], *theirs);"));
    CHECK(module.find("CoopItemRead::SetTheirs(") != std::string::npos);
    CHECK(branch.find("item step skipped") != std::string::npos);  // the once-per-actor line (Not proven 5)
    CHECK(module.find("id == HOS_COOP_WRAP_ITEM_STEP", to) == std::string::npos);  // (no second branch)
    CHECK(module.find("WrapIn(HOS_COOP_WRAP_ITEM_STEP)") != std::string::npos);  // the hello's log line
}

TEST_CASE("hookshot: the saved item read (patch 0098, design-carry-slot P3b) answers their item only inside their real Player's update") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0098-coop-item-read.patch");
    CHECK(NewFile(patch, "host/hos_coop_item_read.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_item_read.h"));
    // The row, with the function's first words (main+0x17b6e0 in reports/main.flat: ldr x9, [x0, #0x3bc0]; cbz x9;
    // pacibsp; sub sp, sp, #0x50; stp x29, x30, [sp, #0x10]; str x23, [sp, #0x20]).
    CHECK(patch.find("+    (ITEM_READ, 0x17b6e0, (0xf95de009, 0xb4001c69, 0xd503237f, 0xd10143ff, 0xa9017bfd, 0xf90013f7)),") !=
          std::string::npos);
    CHECK(patch.find("+ITEM_READ = 59   # HOS_COOP_WRAP_ITEM_READ") != std::string::npos);
    CHECK(HOS_COOP_WRAP_ITEM_READ == 59);  // 56-58 claimed by patch 0095; in the hello's 64 bits
    // Hookshot calls the module for it only while a copy context note is open (the "open" word).
    CHECK(patch.find("+    if (id == HOS_COOP_WRAP_ITEM_READ && !hos_coop_item_read_open()) return 0;") != std::string::npos);
    CHECK(patch.find("__atomic_load_n(&m->open, __ATOMIC_RELAXED)") != std::string::npos);
    CHECK(patch.find("+    coop_item_read.install(lifter, img, build_id)") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_ITEM_READ && phase == 0) {");
    REQUIRE(from != std::string::npos);
    const std::size_t to = NextWrapBranch(module, from);
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    CHECK(branch.find("CoopCopyCtx::TheTable().Now(ctx)") != std::string::npos);
    CHECK(branch.find("CoopItemRead::Answer(") != std::string::npos);
    CHECK(branch.find("Write(") == std::string::npos);
    CHECK(module.find("WrapIn(HOS_COOP_WRAP_ITEM_READ)") != std::string::npos);  // the hello's log line

    // Answer: a note on their real Player with their item known -> w0 their item, 1.
    const std::uint64_t theirs = 0x80001000, other = 0x80002000;
    const auto item_of = [&](std::uint64_t a) -> std::optional<std::int32_t> {
        if (a == theirs) return 0x2e;
        return std::nullopt;   // (our Link, a seat, a puppet, unknown)
    };
    std::uint64_t x[2] = {0x1234, 7};
    CHECK(CoopItemRead::Answer(theirs, item_of, x) == 1);
    CHECK(x[0] == 0x2e);
    x[0] = 0x1234;
    CHECK(CoopItemRead::Answer(std::nullopt, item_of, x) == 0);   // no note on this context
    CHECK(CoopItemRead::Answer(other, item_of, x) == 0);          // a seat's / a puppet's note, or no item known
    CHECK(CoopItemRead::Answer(std::uint64_t{0}, item_of, x) == 0);
    CHECK(x[0] == 0x1234);
    const auto none = [](std::uint64_t) -> std::optional<std::int32_t> { return -1; };
    CHECK(CoopItemRead::Answer(theirs, none, x) == 1);   // their "none" is theirs too
    CHECK(x[0] == 0xffffffffu);
}

TEST_CASE("hookshot: their item object takes their item with the game's own set item stores (design-carry-slot P3b)") {
    std::map<std::uint64_t, std::uint64_t> mem;   // (address -> value of the size written)
    const auto read = [&](std::uint64_t a, auto& v) {
        const auto it = mem.find(a);
        if (it == mem.end()) return false;
        std::memcpy(&v, &it->second, sizeof v);
        return true;
    };
    const auto write = [&](std::uint64_t a, const auto& v) {
        std::uint64_t w = 0;
        std::memcpy(&w, &v, sizeof v);
        mem[a] = w;
        return true;
    };
    constexpr std::uint64_t obj = 0x9000, actor = 0xa000, table = 0xb000, player = 0xc000;
    const auto s32 = [&](std::uint64_t a) { return static_cast<std::int32_t>(static_cast<std::uint32_t>(mem[a])); };
    mem[obj + 0x110] = actor;
    mem[actor + 0x270] = table;
    mem[table + 0x358] = player;
    SUBCASE("the same item: nothing stored") {
        mem[obj + 0x10] = 0x2e;
        CHECK_FALSE(CoopItemRead::SetTheirs(read, write, obj, 0x2e));
        CHECK(mem.count(obj + 0x3c) == 0);
    }
    SUBCASE("an item outside both sets (Deku Nuts 1 -> the bow 0x2e): +0x10, +0x3c -1, the Player's two") {
        mem[obj + 0x10] = 1;
        mem[obj + 0x3c] = 9;
        CHECK(CoopItemRead::SetTheirs(read, write, obj, 0x2e));
        CHECK(s32(obj + 0x10) == 0x2e);
        CHECK(s32(obj + 0x3c) == -1);
        CHECK(mem.count(obj + 0x0c) == 0);   // item 1 is not in the "previous" set
        CHECK(mem[player + 0x1604] == 0);
        float blend = 0;
        std::memcpy(&blend, &mem[player + 0x160c], sizeof blend);
        CHECK(blend == -1.0f);
    }
    SUBCASE("from a counted item (14): +0x0c the old item, +0x40 its count") {
        mem[obj + 0x10] = 14;
        mem[obj + 0x3c] = 3;
        CHECK(CoopItemRead::SetTheirs(read, write, obj, 4));
        CHECK(s32(obj + 0x0c) == 14);
        CHECK(s32(obj + 0x40) == 3);
        CHECK(s32(obj + 0x10) == 4);
        CHECK(s32(obj + 0x3c) == -1);
    }
    SUBCASE("to a counted item (15): +0x3c is left (the game asks OUR save for it)") {
        mem[obj + 0x10] = 0;   // (in the previous set: bit 0)
        mem[obj + 0x3c] = 5;
        CHECK(CoopItemRead::SetTheirs(read, write, obj, 15));
        CHECK(s32(obj + 0x0c) == 0);
        CHECK(mem.count(obj + 0x40) == 0);   // item 0 is not counted
        CHECK(s32(obj + 0x3c) == 5);
    }
    SUBCASE("none (-1) or an unread object") {
        mem[obj + 0x10] = 0x2e;
        CHECK(CoopItemRead::SetTheirs(read, write, obj, -1));
        CHECK(s32(obj + 0x10) == -1);
        CHECK(s32(obj + 0x3c) == -1);
        CHECK_FALSE(CoopItemRead::SetTheirs(read, write, 0x7000, 4));
    }
    CHECK(CoopItemRead::In(0x32, CoopItemRead::kCountMask));
    CHECK_FALSE(CoopItemRead::In(0x33, ~0ull));
    CHECK_FALSE(CoopItemRead::In(-1, ~0ull));
}

TEST_CASE("hookshot: the Player's event veto slot (patch 0069, native-veto) is one row after the event request's, a copy's vote is dropped there") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0069-coop-event-veto.patch");
    CHECK(NewFile(patch, "host/hos_coop_event_veto.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_event_veto.h"));
    // main+0xe559b0's first words, from dump/main.plain (text at file offset 0x100): pacibsp; sub sp, sp, #0x30;
    // stp x29, x30, [sp, #0x10]; stp x20, x19, [sp, #0x20]; add x29, sp, #0x10; mov x20, x0 (x0 the Player component).
    CHECK(patch.find("+    (45, 0xe559b0, (0xd503237f, 0xd100c3ff, 0xa9017bfd, 0xa9024ff4, 0x910043fd, 0xaa0003f4)),") !=
          std::string::npos);
    CHECK(patch.find("     (3, 0xd7a820,") != std::string::npos);  // after 0005's row 3 (0066/0067 add after 40/41)
    CHECK(HOS_COOP_WRAP_EVENT_VETO == 45);  // 42 (0066), 43/44 (0067) taken; in the hello's 64 bits
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_EVENT_VETO) {");
    REQUIRE(from != std::string::npos);
    const std::size_t to = NextWrapBranch(module, from);
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    // Only a listed copy's vote is dropped (answered 0, the game's function not run); our Link's table is passed so
    // its vote is never dropped; every other Player runs the game's own answer.
    CHECK(branch.find("CoopNativeGuard::DropVetoVote(read, x[0], local_table)") != std::string::npos);
    CHECK(branch.find("x[0] = 0;") != std::string::npos);
    CHECK(branch.find("return 1;") != std::string::npos);
    CHECK(branch.find("CoopObjects::OurLinkActor()") != std::string::npos);
    // Counted in the 'calls per wrap id' line (ids up to 63).
    CHECK(module.find("std::array<std::atomic<std::uint64_t>, 64> g_wrap_entry_calls{};") != std::string::npos);
}

TEST_CASE("hookshot: the game's kill count add (patch 0070, form-unlock-counts 2a) is one row after 0069's, the count gate answers there") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0070-coop-kill-count.patch");
    CHECK(NewFile(patch, "host/hos_coop_kill_count.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_kill_count.h"));
    // main+0x94ba80's first words, from dump/main.plain (text at file offset 0x100): ldrh w8, [x0, #0x2c]; tbz w8, #0xb;
    // pacibsp; sub sp, sp, #0x40; stp x29, x30, [sp, #0x20]; str x19, [sp, #0x30] (not a prologue first, as row 3).
    CHECK(patch.find("+    (46, 0x94ba80, (0x79405808, 0x36581248, 0xd503237f, 0xd10103ff, 0xa9027bfd, 0xf9001bf3)),") !=
          std::string::npos);
    CHECK(patch.find("     (45, 0xe559b0,") != std::string::npos);  // after 0069's row 45
    CHECK(HOS_COOP_WRAP_KILL_COUNT == 46);  // 45 (0069) taken; in the hello's 64 bits
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_KILL_COUNT) {");
    REQUIRE(from != std::string::npos);
    const std::size_t to = NextWrapBranch(module, from);
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    // Bit 0x800 of [x0+0x2c] clear: nothing. The gate decides; "no" clears the bit as the game would and skips it.
    CHECK(branch.find("(bits & kCountBit) == 0") != std::string::npos);
    CHECK(branch.find("CoopKillGate::Decide(") != std::string::npos);
    CHECK(branch.find("CoopKillGate::IsHall(scene)") != std::string::npos);
    CHECK(branch.find("CoopEnemyFormsGame::SwitchOn()") != std::string::npos);
    CHECK(branch.find("bits & ~kCountBit") != std::string::npos);
    CHECK(branch.find("CoopRuntime::Write(x[0] + kCountBits") < branch.find("return 1;"));
    CHECK(branch.find("CoopKillGate::Line(") != std::string::npos);
    // design-form-kill-gate-on-0143 phase 2: never hit only from a Life read through to +0x1b94 (review MUST: a failed
    // read keeps kNoId and must not refuse), and the line says life=unread then.
    CHECK(branch.find("life_read = read(life + CoopHitReplay::kLifeLastRecordId") != std::string::npos);
    CHECK(branch.find(".never_hit = CoopKillGate::NeverHit(life_read, taken)") != std::string::npos);
    CHECK(branch.find("who, taken, life_read)") != std::string::npos);
    CHECK(module.find("id == HOS_COOP_WRAP_KILL_COUNT", to) == std::string::npos);  // (no second branch)
    CHECK(module.find("WrapIn(HOS_COOP_WRAP_KILL_COUNT)") != std::string::npos);  // the hello's log line
}

TEST_CASE("hookshot: Navi's own pick (patch 0086, fix-navi-swap-0140-2) is one row after 0075's, only her refill call") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0086-coop-navi-pick.patch");
    CHECK(NewFile(patch, "host/hos_coop_navi_pick.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_navi_pick.h"));
    // main+0xbc3e0's first words, from dump/main.plain (text at file offset 0x100): pacibsp; stp x29, x30, [sp, #-0x40]!;
    // stp x24, x23, [sp, #0x10]; stp x22, x21, [sp, #0x20]; stp x20, x19, [sp, #0x30]; mov x29, sp.
    CHECK(patch.find("+    (48, 0xbc3e0, (0xd503237f, 0xa9bc7bfd, 0xa9015ff8, 0xa90257f6, 0xa9034ff4, 0x910003fd)),") !=
          std::string::npos);
    CHECK(patch.find("     (47, 0x467340,") != std::string::npos);  // after 0075's row 47
    CHECK(HOS_COOP_WRAP_NAVI_PICK == 48);  // 47 (0075) taken; in the hello's 64 bits
    // The call site: main+0x498070 is bl main+0xbc3e0 (97f090dc), so the return address is main+0x498074.
    CHECK(CoopNaviPos::pick::kNaviPickReturn == 0x498074);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_NAVI_PICK) {");
    REQUIRE(from != std::string::npos);
    const std::size_t to = NextWrapBranch(module, from);
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    // Phase 0 of her refill only, the return address tested before anything is read; never while ZL is held or her
    // LockingOn reads 1; the game's function always runs; only w3 is changed.
    const std::size_t ret = branch.find("x[30] != CoopRuntime::MainBase() + CoopNaviPos::pick::kNaviPickReturn");
    REQUIRE(ret != std::string::npos);
    CHECK(ret < branch.find("ReadLockOnList("));
    CHECK(branch.find("CoopFairy::OwnZlHeld()") != std::string::npos);
    CHECK(branch.find("CoopFairy::OwnLockingOn()") != std::string::npos);
    CHECK(branch.find("CoopNaviPos::IsNaviPickCall(") != std::string::npos);
    CHECK(branch.find("CoopNaviPos::TheParked().Has(body)") != std::string::npos);
    CHECK(branch.find("x[3] = choice.index;") != std::string::npos);
    CHECK(branch.find("x[0] =") == std::string::npos);
    CHECK(branch.find("return 1;") == std::string::npos);  // never skipped
    CHECK(module.find("id == HOS_COOP_WRAP_NAVI_PICK", to) == std::string::npos);  // (no second branch)
    CHECK(module.find("WrapIn(HOS_COOP_WRAP_NAVI_PICK)") != std::string::npos);  // the hello's log line
}

TEST_CASE("hookshot: Navi's fly-to point (patch 0075, design-fix-494 C) is one row after 0070's, another player's body reads Enemy there") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0075-coop-navi-pos.patch");
    CHECK(NewFile(patch, "host/hos_coop_navi_pos.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_navi_pos.h"));
    // main+0x467340's first words, from dump/main.plain (text at file offset 0x100): pacibsp; sub sp, sp, #0xc0;
    // stp d15, d14, [sp, #0x40]; stp d13, d12, [sp, #0x50]; stp d11, d10, [sp, #0x60]; stp d9, d8, [sp, #0x70].
    CHECK(patch.find("+    (47, 0x467340, (0xd503237f, 0xd10303ff, 0x6d043bef, 0x6d0533ed, 0x6d062beb, 0x6d0723e9)),") !=
          std::string::npos);
    CHECK(patch.find("     (46, 0x94ba80,") != std::string::npos);  // after 0070's row 46
    CHECK(HOS_COOP_WRAP_NAVI_POS == 47);  // 46 (0070) taken; in the hello's 64 bits
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_NAVI_POS) {");
    REQUIRE(from != std::string::npos);
    const std::size_t to = NextWrapBranch(module, from);
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    // The game's function always runs (0 at both phases, never skipped): a slot on another player's PARKED body reads
    // our Link's root and Player during the call (fix-owner5c-u4 round 3, EnterParked, tried first), else the byte goes
    // Enemy for the held player's shown body; phase 1 puts back either. The held slot per thread (AI queries may run
    // off the main thread), the bodies and our Link's root from the once-a-frame snapshots.
    // test-owner-fix-revert-proof-0141: the steps' order (own form, parked, drawn, stray) is CoopNaviPos::EnterFirst's,
    // held by navi_pos_test "the navi wrap's order"; here the wrap asks it with the parked and drawn lists.
    const std::size_t parked = branch.find("CoopNaviPos::EnterFirst(");
    REQUIRE(parked != std::string::npos);
    CHECK(branch.find("own_form, CoopNaviPos::TheParked(), CoopNaviPos::TheBodies(),") != std::string::npos);
    // fix-navi-swap-0140: measured from our form's root while a form is live, else our Link's (HomeRoot, in EnterFirst).
    CHECK(branch.find("[] { return CoopNaviPos::TheLinkPlace().Get(); }") != std::string::npos);
    CHECK(branch.find("mode-8 root") != std::string::npos);  // round 4: the log names all three slot points
    CHECK(branch.find("return 1;") == std::string::npos);  // never skipped
    CHECK(branch.find("AnswerParked") == std::string::npos);  // round 2's manager-place branch is gone
    CHECK(branch.find("thread_local CoopNaviPos::Held held;") != std::string::npos);
    CHECK(branch.find("CoopNaviPos::Leave(read, write, held)") != std::string::npos);
    CHECK(branch.find("EnterFirst(") < branch.find("Leave("));
    CHECK(module.find("id == HOS_COOP_WRAP_NAVI_POS", to) == std::string::npos);  // (no second branch)
    CHECK(module.find("WrapIn(HOS_COOP_WRAP_NAVI_POS)") != std::string::npos);  // the hello's log line
    const std::string objects = ReadFile(kRepo / "lichii" / "hook" / "coop_objects.cpp");
    CHECK(objects.find("NaviPosBodies(guest, on, player);") != std::string::npos);  // once a frame (fix-owner5c-u4)
    CHECK(objects.find("CoopNaviPos::TheParked().Publish(parked, own)") != std::string::npos);  // round 2
    // fix-navi-swap-0140: the other players' drawn bodies our ZL lock does not hold wait by our Link too.
    CHECK(objects.find("CoopNaviPos::WaitBodyIds(held, all)") != std::string::npos);
    CHECK(objects.find("CoopNaviPos::TheLinkPlace().Publish(root);") != std::string::npos);  // round 3
    CHECK(objects.find("if (n == held) add(shown, n, aim, false);") != std::string::npos);  // the aim body only (item 2)
    CHECK(objects.find("CoopFairy::PlayerBodies(guest)) ids.push_back") == std::string::npos);  // never every body
}

TEST_CASE("hookshot: the per-player hook finds Link by his components, not slot 100's fixed offset (patch 0065, puppet-split-423-2)") {
    // Our pack's LiftableRef on Link (row 419) puts his Liftable (0x280 bytes) right after his Life component (0x1d20),
    // so slot 100 (components +800) lies at +0x1fd0 of the block, not the shipped +0x1d50 (lane-2 probe 12-02:
    // Life 0x1050147468, Liftable 0x1050149188, slot 100 0x1050149438); hos_oot_lift_player returned for our Link every
    // frame (no bridge teleport, map None, no 'cheats: inventory probe').
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0065-coop-lift-link.patch");
    CHECK(patch.find("+    if (!oot_lift_is_link(c, actor, components)) return;") != std::string::npos);
    CHECK(patch.find("-        !hos_oot_is_player(c, movement - 0x1d50)) return;") != std::string::npos);
    // The component slots (Life, then Player) come first; the shipped fixed offset only last.
    const std::size_t slots = patch.find("+    const uint64_t slots[] = {0x2b8, 0x358};");
    const std::size_t shipped = patch.find("+           hos_oot_is_player(c, movement - 0x1d50);");
    REQUIRE(shipped != std::string::npos);
    REQUIRE(slots != std::string::npos);
    CHECK(slots < shipped);
    CHECK(patch.find("+        if (!block || !hos_oot_is_player(c, block)) continue;") != std::string::npos);
    // The slots are the module's own (the native-player probe's Life and Player parts).
    const std::string native = ReadFile(kRepo / "lichii" / "hook" / "coop_native_player.h");
    CHECK(native.find("kPartLife = 0x2b8;") != std::string::npos);
    CHECK(native.find("kPartPlayer = 0x358;") != std::string::npos);
}

TEST_CASE("hookshot: the game's AS slot play (patch 0059, row 44) is one row after 0051's, skipped on our held Link's controller, slot 0") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0059-coop-pose-slot.patch");
    CHECK(NewFile(patch, "host/hos_coop_pose_slot.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_pose_slot.h"));
    // The row, with the function's first words (read from the game's main, main+0x2028f0: pacibsp; sub sp, sp, #0xb0;
    // stp d9, d8, [sp, #0x50]; stp x29, x30, [sp, #0x60]; stp x26, x25, [sp, #0x70]; stp x24, x23, [sp, #0x80]), right
    // after 0051's row (mid-table: a later patch's row at the table's end does not move its context).
    CHECK(patch.find("+    (40, 0x2028f0, (0xd503237f, 0xd102c3ff, 0x6d0523e9, 0xa9067bfd, 0xa90767fa, 0xa9085ff8)),") !=
          std::string::npos);
    CHECK(patch.find("     (33, 0x206d80,") != std::string::npos);
    CHECK(HOS_COOP_WRAP_POSE_SLOT == 40);  // after 0058's 39; in the hello's 64 bits
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_POSE_SLOT && phase == 0) {");
    REQUIRE(from != std::string::npos);
    const std::size_t to = module.find("if (id == HOS_COOP_WRAP_SHOOTER_PREPARE", from);
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    // Keyed by the controller (x0), slot w2; the name through x1's char*; the module's own SkipSlotPlay answers.
    CHECK(branch.find("TheCrawl().HeldController()") != std::string::npos);
    CHECK(branch.find("x[0] != held") != std::string::npos);
    CHECK(branch.find("x[2] & 0xffffffffu") != std::string::npos);
    CHECK(branch.find("CoopRuntime::Read(x[1], &text, sizeof text)") != std::string::npos);
    CHECK(branch.find("TheCrawl().SkipSlotPlay(x[0], slot, std::string_view(name))") != std::string::npos);
    CHECK(branch.find("CoopCarriedPose::TheBody()") == std::string::npos);  // design-carry-free-actions P3: no Body
    CHECK(branch.find("CoopCarriedPose::TheCarriers().SkipSlotPlay(x[0], slot, std::string_view(name),") != std::string::npos);
    CHECK(module.find("id == HOS_COOP_WRAP_POSE_SLOT", to) == std::string::npos);  // (no second branch after it)
    CHECK(module.find("WrapIn(HOS_COOP_WRAP_POSE_SLOT)") != std::string::npos);  // the hello's log line
}

TEST_CASE("hookshot: the game's attention pick (patch 0051, row 337 root fix) is one row after 0049's, answered only for our downed child's receiver") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0051-coop-attention-pick.patch");
    CHECK(NewFile(patch, "host/hos_coop_attention_pick.h") ==
          ReadFile(kRepo / "hookshot" / "src" / "hos_coop_attention_pick.h"));
    // The row, with the function's first words (read from the game's main, main+0x206d80 = dump/main.plain file
    // offset +0x100: pacibsp; sub sp, sp, #0x80; stp x29, x30, [sp, #0x20]; stp x28, x27, [sp, #0x30]; stp x26, x25,
    // [sp, #0x40]; stp x24, x23, [sp, #0x50]), right after 0049's row.
    CHECK(patch.find("+    (33, 0x206d80, (0xd503237f, 0xd10203ff, 0xa9027bfd, 0xa9036ffc, 0xa90467fa, 0xa9055ff8)),") !=
          std::string::npos);
    CHECK(patch.find("     (32, 0x2022a0,") != std::string::npos);
    CHECK(HOS_COOP_WRAP_ATTENTION_PICK == 33);  // the next id after 0049's 32; in the hello's 64 bits
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_ATTENTION_PICK && phase == 0) {");
    REQUIRE(from != std::string::npos);
    const std::size_t to = NextWrapBranch(module, from);  // (the next wrap's branch: only this one is read)
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    // Every other receiver: one compare and the game's pick (before any read).
    CHECK(branch.find("PickReceiver()") < branch.find("PickCrawl("));
    CHECK(branch.find("x[0] = *entry;") != std::string::npos);
    CHECK(branch.find("Write(") == std::string::npos);  // no guest memory written
    CHECK(module.find("WrapIn(HOS_COOP_WRAP_ATTENTION_PICK)") != std::string::npos);  // the hello's log line
}

TEST_CASE("hookshot: Navi's halo (patch 0054, row 316) is one row after 0052's, tinting only Navi users at phase 0") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0054-coop-navi-glow.patch");
    CHECK(NewFile(patch, "host/hos_coop_navi_glow.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_navi_glow.h"));
    // The row, with the function's first words (read from the game's main at main+0x105f60: pacibsp; sub sp, sp,
    // #0x50; stp x29, x30, [sp, #0x10]; stp x24, x23, [sp, #0x20]; stp x22, x21, [sp, #0x30]; stp x20, x19,
    // [sp, #0x40]), right after 0052's row.
    CHECK(patch.find("+    (35, 0x105f60, (0xd503237f, 0xd10143ff, 0xa9017bfd, 0xa9025ff8, 0xa90357f6, 0xa9044ff4)),") !=
          std::string::npos);
    CHECK(patch.find("     (34, 0xc5aa20,") != std::string::npos);
    CHECK(HOS_COOP_WRAP_NAVI_GLOW == 35);  // the next id after 0052's 34; in the hello's 64 bits
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_NAVI_GLOW) {");
    REQUIRE(from != std::string::npos);
    const std::size_t to = module.find("return 0;", from);
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    // Phase 0 only, through the one table (coop_navi_glow.h Apply: only a listed Navi user, never a game colour);
    // the game's function always runs.
    CHECK(branch.find("if (phase == 0) {") != std::string::npos);
    CHECK(branch.find("CoopNaviGlow::Apply(") != std::string::npos);
    CHECK(branch.find("return 1") == std::string::npos);
    // The table is filled every frame, on unless LICHII_COOP_NAVI_GLOW=0, and empty without the wrap.
    CHECK(module.find("NaviGlowFrame();") != std::string::npos);
    CHECK(module.find("!WrapIn(HOS_COOP_WRAP_NAVI_GLOW)") != std::string::npos);
    CHECK(module.find("Env(\"LICHII_COOP_NAVI_GLOW\") == \"0\"") != std::string::npos);
}

TEST_CASE("hookshot: the crawl's move step (patch 0055, rows 44 + 337) is one row after 0054's, turning only our downed child's crawl axis") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0055-coop-crawl-turn.patch");
    CHECK(NewFile(patch, "host/hos_coop_crawl_turn.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_crawl_turn.h"));
    // The row, with the function's first words (read from the game's main at main+0x27d3640 with
    // tools/game_scan/nso.py Main.load('dump/main.plain'), the reader that gives 0054's row: pacibsp; sub sp, sp,
    // #0x60; str d8, [sp, #0x30]; stp x29, x30, [sp, #0x38]; str x21, [sp, #0x48]; stp x20, x19, [sp, #0x50]),
    // right after 0054's row.
    CHECK(patch.find("+    (36, 0x27d3640, (0xd503237f, 0xd10183ff, 0xfd001be8, 0xa903fbfd, 0xf90027f5, 0xa9054ff4)),") !=
          std::string::npos);
    CHECK(patch.find("     (35, 0x105f60,") != std::string::npos);
    CHECK(HOS_COOP_WRAP_CRAWL_TURN == 36);  // the next id after 0054's 35; in the hello's 64 bits
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_CRAWL_TURN && phase == 0) {");
    REQUIRE(from != std::string::npos);
    const std::size_t to = NextWrapBranch(module, from);  // (the next wrap's branch: only this one is read)
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    // Every other crawl: one compare and the game's step (before any read); only the axis is written, and the
    // game's step always runs.
    CHECK(branch.find("TurnActor()") < branch.find("Read("));
    CHECK(branch.find("TurnAxis(") != std::string::npos);
    CHECK(branch.find("Write(x[0] + 0x6c,") != std::string::npos);
    CHECK(branch.find("return 1") == std::string::npos);
    CHECK(module.find("WrapIn(HOS_COOP_WRAP_CRAWL_TURN)") != std::string::npos);  // the hello's log line
}

TEST_CASE("hookshot: the game's mover (patch 0056, rows 44 + 337) is one row after 0055's, skipping only the game's own writes for our steered Link") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0056-coop-steer-move.patch");
    CHECK(NewFile(patch, "host/hos_coop_steer_move.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_steer_move.h"));
    // The row, with the function's first words (read from the game's main at main+0x9352f0 with
    // tools/game_scan/nso.py Main.load('dump/main.plain'), the reader that gives 0055's row: pacibsp; sub sp, sp,
    // #0x30; stp x29, x30, [sp, #0x20]; add x29, sp, #0x20; ldrb w8, [x0, #0xe51]; ldp s3, s2, [x1]: no PC-relative
    // word), right after 0055's row (its added lines are the hunk's context).
    CHECK(patch.find("+    (37, 0x9352f0, (0xd503237f, 0xd100c3ff, 0xa9027bfd, 0x910083fd, 0x39794408, 0x2d400823)),") !=
          std::string::npos);
    CHECK(patch.find("     (36, 0x27d3640,") != std::string::npos);
    CHECK(HOS_COOP_WRAP_STEER_MOVE == 37);  // the next id after 0055's 36; in the hello's 64 bits
    // The module's own calls are the game's (the dbno body's addresses).
    CHECK(CoopDbno::Body::addr::kMoverSet == 0x9352f0);
    CHECK(CoopDbno::Body::addr::kMoveTurn == 0x2e78250);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_STEER_MOVE && phase == 0) {");
    REQUIRE(from != std::string::npos);
    const std::size_t to = NextWrapBranch(module, from);  // (the next wrap's branch: only this one is read)
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    // Every other mover: one compare and the game's function (before the clock); nothing is read or written.
    CHECK(branch.find("SteerWork()") < branch.find("steady_clock"));
    CHECK(branch.find("x[0] != ours") < branch.find("steady_clock"));
    CHECK(branch.find("SkipMove(x[0], x[1], now_us) ? 1 : 0") != std::string::npos);
    CHECK(branch.find("Read(") == std::string::npos);
    CHECK(branch.find("Write(") == std::string::npos);
    // The hello tells the dbno body whether it may steer, and logs it.
    CHECK(module.find("SetSteerWrapped(WrapIn(HOS_COOP_WRAP_STEER_MOVE))") != std::string::npos);
    CHECK(module.find("patch 0056") != std::string::npos);
}

TEST_CASE("hookshot: the shooter wraps (patch 0045, row 286's probe) are three rows at the table's end, the probe reads only, rows 222/286's table answers a copy's own call") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0045-coop-shooter-wraps.patch");
    CHECK(NewFile(patch, "host/hos_coop_boss_shooter.h") ==
          ReadFile(kRepo / "hookshot" / "src" / "hos_coop_boss_shooter.h"));
    const auto row = [&](std::uint32_t id, std::uint64_t at) {
        char text[64];
        std::snprintf(text, sizeof text, "+    (%u, 0x%llx, (0x", id, static_cast<unsigned long long>(at));
        CHECK_MESSAGE(patch.find(text) != std::string::npos, text);
    };
    row(HOS_COOP_WRAP_SHOOTER_PREPARE, CoopShooterProbe::addr::kPrepare);
    row(HOS_COOP_WRAP_SHOOTER_SHOOT, CoopShooterProbe::addr::kShoot);
    row(HOS_COOP_WRAP_SHOOTER_SLEEP, CoopShooterProbe::addr::kSleep);
    // Free in the one wrap space (0042: 26-27, 0044 on another branch: 11), and in the hello's 64 bits.
    CHECK(HOS_COOP_WRAP_SHOOTER_PREPARE == 28);
    CHECK(HOS_COOP_WRAP_SHOOTER_SLEEP < 64);
    CHECK(patch.find("     (27, 0x377a990,") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("if (Env(\"LICHII_COOP_SHOOTER_PROBE\") != \"1\") {") != std::string::npos);
    // The probe writes nothing. The branch answers once: rows 222/286's table skips a copy's own AI call with the
    // game's "nothing free" (x0 only, coop_boss_shooter_table.h); no other register is written. Guest memory is
    // written only by the table's Writer (twinrova-fix-222), checked below.
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_SHOOTER_PREPARE ||");
    REQUIRE(from != std::string::npos);
    const std::size_t to = module.find("if (id == HOS_COOP_WRAP_ACTION_VERB && phase == 0) {", from);
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    const std::size_t answer = branch.find("return 1");
    REQUIRE(answer != std::string::npos);
    CHECK(branch.find("return 1", answer + 1) == std::string::npos);
    const std::size_t write = branch.find("] = ");
    REQUIRE(write != std::string::npos);
    CHECK(branch.find("] = ", write + 1) == std::string::npos);
    CHECK(branch.compare(write - 3, 12, "x[0] = a.x0;") == 0);
    const std::size_t skip = branch.find("if (a.skip) {");
    REQUIRE(skip != std::string::npos);
    CHECK(skip < write);
    CHECK(write < answer);
    // twinrova-fix-222: the branch's one guest write is the Writer it hands to the table (nothing else writes).
    const auto starts = [](const std::string& text, std::size_t pos, const std::string& lit) {
        return pos != std::string::npos && text.compare(pos, lit.size(), lit) == 0;
    };
    const std::size_t guest = branch.find("Write(");
    REQUIRE(guest != std::string::npos);
    CHECK(branch.find("Write(", guest + 1) == std::string::npos);
    CHECK(starts(branch, guest - 20, "return CoopRuntime::Write(at, in, n);"));
    const std::size_t lambda = branch.find("const CoopBossShooter::Writer write = [](");
    REQUIRE(lambda != std::string::npos);
    CHECK(lambda < guest);
    CHECK(branch.find("table.OnCall(read, kind, x[0], x[1], x[2], t_own_call, &s, write);", guest) != std::string::npos);
    CHECK(branch.find("write", branch.find("&s, write);") + 11) == std::string::npos);  // used once
    // The table uses it only for a copy that has the owner's list (after the owner's and the not-started returns),
    // only in its own prepare (the prepare params' asked record and place: twinrova-286) and its own shoot (the
    // shoot params' key, record and place: the owner's shot record).
    const std::string table = ReadFile(kRepo / "lichii" / "hook" / "coop_boss_shooter_table.cpp");
    std::vector<std::size_t> writes;
    for (auto at = table.find("write("); at != std::string::npos; at = table.find("write(", at + 1)) {
        writes.push_back(at);
    }
    REQUIRE(writes.size() == 5);
    CHECK(starts(table, writes[0], "write(x1 + addr::kPrepareIndex, &f.shot.asked, 4)"));
    CHECK(starts(table, writes[1], "write(x1 + addr::kPrepareTail, f.shot.tail.data(), kPrepareTailSize)"));
    CHECK(starts(table, writes[2], "write(x1 + addr::kShootKey, &f.shot.key, 4)"));
    CHECK(starts(table, writes[3], "write(x1 + addr::kShootIndex, &index, 4)"));
    CHECK(starts(table, writes[4], "write(x1 + addr::kShootTail, f.shot.tail.data(), kShootTailSize)"));
    const std::size_t owner_return = table.find("if (e.member.role == Role::owner) {\n        s.valid = true;");
    const std::size_t not_started = table.find("if (!e.started) {\n        ++counts_.copy_own_ran;", owner_return);
    const std::size_t own_prepare = table.find("if (kind == Kind::prepare) {", not_started);
    const std::size_t own_shoot = table.find("if (kind == Kind::shoot) {", not_started);
    REQUIRE(owner_return != std::string::npos);
    REQUIRE(not_started != std::string::npos);
    REQUIRE(own_prepare != std::string::npos);
    REQUIRE(own_shoot != std::string::npos);
    CHECK(own_prepare < writes[0]);
    CHECK(writes[1] < own_shoot);
    CHECK(own_shoot < writes[2]);
    CHECK(writes[4] < table.find("void Table::OnDone("));  // all five in OnCall
}

TEST_CASE("hookshot: on Linux the exe exports every function the module finds in it by name") {
    // The module finds these with dlsym(RTLD_DEFAULT, ...), which sees only an exe's dynamic symbols. Hookshot's Linux
    // link exports hos_posix_* alone, so patch 0001 names each of ours there; without it the module found none of them
    // on Linux (no host save for a guest, no pad choice, no local pads), while Windows finds them as dllexport.
    std::vector<std::string> names;
    const auto collect = [&names](const std::string& text, const std::string& before) {
        for (auto at = text.find(before); at != std::string::npos; at = text.find(before, at + 1)) {
            const auto start = at + before.size();
            names.push_back(text.substr(start, text.find('"', start) - start));
        }
    };
    // (coop_host_sym.h: host_sym first on v4, then the exe by these names, dlsym(RTLD_DEFAULT) on a v3 Linux game)
    collect(ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp"), "CoopHostSym::Find(\"");
    const std::string pads = ReadFile(kRepo / "hookshot" / "src" / "hos_coop_pads.h");
    for (const char* d : {"#define HOS_COOP_PAD_INFO \"", "#define HOS_COOP_PAD_READ \"", "#define HOS_COOP_PAD_TAKE \""}) {
        collect(pads, d);
    }
    // Patch 0020's texture exports: the module's live look finds two, the exe's own renderers the other two.
    collect(ReadFile(kRepo / "hookshot" / "src" / "coop_look_live.cpp"), "look(\"");
    collect(ReadFile(kRepo / "hookshot" / "patches" / "0020-coop-texture-override.patch"), "look(\"");
    // Patch 0018's exports (the menu state, the HUD refresh): every function it marks dllexport, which Linux builds too
    const std::string map_state = ReadFile(kRepo / "hookshot" / "patches" / "0018-coop-map-state.patch");
    const std::string exported = "\n+__declspec(dllexport) int ";
    std::size_t map_exports = 0;
    for (auto at = map_state.find(exported); at != std::string::npos; at = map_state.find(exported, at + 1)) {
        const auto start = at + exported.size();
        names.push_back(map_state.substr(start, map_state.find('(', start) - start));
        ++map_exports;
    }
    CHECK(map_exports == 2);
    CHECK(names.size() >= 13);
    const std::string patch = Patch();
    const auto start = patch.find("+++ b/nx2/build.py\n");
    REQUIRE(start != std::string::npos);
    const std::string build = patch.substr(start, patch.find("\ndiff --git", start) - start);
    // (the exe's link: Longshot's run_link since rc.5, subprocess.run before; the line's indent follows the call)
    const auto link = build.find("r = run_link([");
    REQUIRE(link != std::string::npos);
    REQUIRE(build.find("[\"-Wl,--gc-sections\", \"-Wl,--export-dynamic-symbol=hos_posix_*\"] + coop", link) !=
            std::string::npos);
    for (const auto& name : names) {
        CAPTURE(name);
        CHECK(build.find("\"" + name + "\"") != std::string::npos);
    }
}

TEST_CASE("hookshot: typing in a co-op field keeps the keyboard from the menu (patch 0022), Insert and F1 stay the menu's") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0022-coop-menu-typing-keys.patch");
    REQUIRE_FALSE(patch.empty());
    // the menu asks the module (by name, with its other exports) and drops its own key presses while it types:
    // Linux reads the keys' state, so Q and E changed the tab there (player report, Linux and Steam Deck)
    CHECK(patch.find("+    keys_taken_fn.store((int (*)(void))look(\"hos_coop_keys_taken\"), std::memory_order_release);") !=
          std::string::npos);
    CHECK(patch.find("+    const bool coop_typing = coop::keys_taken();") != std::string::npos);
    CHECK(patch.find("+            if (keys[i] != VK_INSERT && keys[i] != VK_F1) press[i] = false;") != std::string::npos);
    CHECK(patch.find("+            const bool down = (held[i] && !coop_typing) ||") != std::string::npos);   // no arrow repeat
    CHECK(patch.find("+    if (coop_typing) tune_cancelled = true;") != std::string::npos);   // Shift: no compact menu
    // the module says so while a field of its tab is typed into
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_keys_taken(void) {") != std::string::npos);
    // menu files only: no lift, no host change
    for (std::size_t at = patch.find("diff --git a/"); at != std::string::npos; at = patch.find("diff --git a/", at + 1)) {
        CHECK(patch.compare(at, 20, "diff --git a/gpu/vk/") == 0);
    }
}

TEST_CASE("hookshot: a guest that joins with a file loaded asks for the host's save and touches no folder") {
    // Player reports 107 and 120: one path with Resync from host (AskAtTitle), and nothing of the folder changes
    // under the game being played (no re-mount, no slots taken out): the title's PendingFrame does both.
    const std::string save = ReadFile(kRepo / "lichii" / "hook" / "coop_save.cpp");
    const auto body = [&](const char* head) {
        const auto at = save.find(head);
        REQUIRE(at != std::string::npos);
        const auto end = save.find("\n}\n", at);
        REQUIRE(end != std::string::npos);
        return save.substr(at, end - at);
    };
    const std::string in_game = body("void DecideInGame(coop::net::Client& client) {");
    CHECK(in_game.find("AskAtTitle();") != std::string::npos);
    CHECK(in_game.find("Remount") == std::string::npos);
    CHECK(in_game.find("clear_coop_slots") == std::string::npos);
    CHECK(in_game.find("TestOwnSave()") != std::string::npos);   // (the autotests' games keep their scenario's save)
    CHECK(in_game.find("save::GuestNotices::kJoinedPlaying") != std::string::npos);
    const std::string ask = body("void AskAtTitle() {");
    CHECK(ask.find("Remount") == std::string::npos);
    CHECK(ask.find("g_pending = save::coop_dir_of(own);") != std::string::npos);
    CHECK(ask.find("save::GuestNotices{g_in_game}") != std::string::npos);
    CHECK(body("void Resync(bool connected_guest, const coop::net::Client& client) {").find("AskAtTitle();") != std::string::npos);
    // Both choices reach it: the first one of a run, and a new session after one that ended during play.
    const std::string frame = body("void SwitchFrame(coop::net::Client& client) {");
    CHECK(frame.find("choice == save::FolderChoice::coop_later") != std::string::npos);
    // Row 378b: each choice says whether it was race mode's, and an ask for the host's save ends that.
    CHECK(in_game.find("g_own_race = !client.is_host() && client.race();") != std::string::npos);
    CHECK(frame.find("g_own_race = choice == save::FolderChoice::coop && client.race();") != std::string::npos);
    CHECK(ask.find("g_own_race = false;") != std::string::npos);
    CHECK(frame.find("save::rejoined_in_game(g_decided, g_ended, connected, g_in_game)") != std::string::npos);
    // Row 273: a role change in the same client (host migration, a reconnect to a restarted server) ends the choice,
    // every choice records its role, and on the title a game that is no live guest goes home through RemountLocked.
    CHECK(frame.find("save::role_changed(g_decided, connected, g_decided_host,") != std::string::npos);
    CHECK(frame.find("st == coop::net::State::refused || role;") != std::string::npos);
    CHECK(frame.find("g_decided_host = connected && client.is_host();") != std::string::npos);
    CHECK(in_game.find("g_decided_host = client.is_host();") != std::string::npos);
    // A new host with others staying keeps the group's save (no remount); HomeFrame runs after the choice (and with
    // no session), and only a game no live session holds goes home.
    CHECK(frame.find("g_group_save = g_decided_host && save::keeps_group_save(") != std::string::npos);
    CHECK(frame.find("if (own != g_dir && !g_group_save) {") != std::string::npos);
    CHECK(in_game.find("save::keeps_group_save(save::is_coop_dir(g_dir), OthersIn(client))") != std::string::npos);
    CHECK(frame.find("HomeFrame();\n    PendingFrame();") != std::string::npos);
    CHECK(frame.find("save::home_due(") == std::string::npos);
    const std::string home = body("void HomeFrame() {");
    // remount-leave: every session end goes through OverLocked (SwitchFrame's `over`, and SoloFrame with no session:
    // the menu's Leave drops the session, so its frame never ran again); SoloFrame then goes home on the title.
    CHECK(frame.find("if (over) OverLocked();") != std::string::npos);
    CHECK(frame.find("save::decide_again(") == std::string::npos);
    const std::string over = body("void OverLocked() {");
    CHECK(over.find("save::decide_again(g_decided, true, g_in_game)") != std::string::npos);
    CHECK(over.find("Remount") == std::string::npos);   // (never under a game played: HomeFrame decides)
    const std::string solo = body("void SoloFrame() {");
    const auto solo_over = solo.find("OverLocked();");
    REQUIRE(solo_over != std::string::npos);
    CHECK(solo.find("HomeFrame();", solo_over) != std::string::npos);
    CHECK(solo.find("g_live = false;") != std::string::npos);
    CHECK(solo.find("PendingFrame") == std::string::npos);   // (no host's save is written with no session)
    // Both no-session paths of the frame run it (solo, and solo reading only with a code mod: the folder only).
    const std::string hook = ReadFile(kRepo / "lichii" / "hook" / "coop_hook.cpp");
    const auto solo_path = hook.find("case CoopSessionEnd::Path::solo:");
    const auto read_only = hook.find("case CoopSessionEnd::Path::read_only:");
    REQUIRE(solo_path != std::string::npos);
    REQUIRE(read_only != std::string::npos);
    const auto solo_call = hook.find("CoopSave::SoloFrame();", solo_path);
    CHECK(solo_call < read_only);
    CHECK(hook.find("CoopSave::SoloFrame();", read_only) != std::string::npos);
    CHECK(home.find("g_decided && (g_use || g_group_save)") != std::string::npos);
    CHECK(home.find("RemountLocked(own)") != std::string::npos);
    // On the title before the new save is in, a game still on an earlier host's co-op folder goes back to its own
    // first, through the one switch path (never the older save offered).
    const std::string pending = body("void PendingFrame() {");
    const auto first = pending.find("save::old_coop_first(");
    REQUIRE(first != std::string::npos);
    CHECK(pending.find("RemountLocked(own)", first) < pending.find("save::clear_coop_slots(g_pending)", first));
    CHECK(pending.find("g_remount(") == std::string::npos);
}

TEST_CASE("hookshot: a guest's ask makes the host's game save first, with the call its own event node makes") {
    // Case 1 of the join's state (player reports 107, 129, 132): the host's file on disk is as old as its last door.
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const auto body = [&](const char* head) {
        const auto at = module.find(head);
        REQUIRE(at != std::string::npos);
        const auto end = module.find("\n}\n", at);
        REQUIRE(end != std::string::npos);
        return module.substr(at, end - at);
    };
    // main offsets read from the binary: EventTriggerRequestAutoSave's body (main+0x31f2f50) calls
    // main+0xba7880(system, 0xc) and then main+0xba7730(mgr, 5, 0); the system from the GOT at main+0x4c7e178.
    CHECK(module.find("constexpr std::uint64_t kGameSystemGot = 0x4c7e178;") != std::string::npos);
    CHECK(module.find("constexpr std::uint64_t kSystemComponent = 0xba7880;") != std::string::npos);
    CHECK(module.find("constexpr std::uint64_t kAutoSaveMgrIndex = 0xc;") != std::string::npos);
    CHECK(module.find("constexpr std::uint64_t kRequestAutoSave = 0xba7730;") != std::string::npos);
    CHECK(module.find("constexpr std::uint64_t kAutoSaveKindEvent = 5;") != std::string::npos);
    const std::string ask = body("void RequestHostAutoSave(void* ctx) {");
    CHECK(ask.find("const auto request = CoopSave::TakeSaveRequest();\n    if (request == CoopSave::SaveRequest::none && "
                   "g_autosave_ask.kind == CoopSave::SaveRequest::none) return;") !=
          std::string::npos);   // only a guest's ask (or the test commands' autosave), or one still open
    // rejoin-host-273-3: the gate's answer is read (the mark main+0xba77dc sets) and a refusal is asked again until
    // its window ends (the guests' round, or the test's own); the refusal logs the gate's inputs
    CHECK(module.find("constexpr std::uint64_t kAutoSaveMark = 5;") != std::string::npos);
    CHECK(ask.find("const bool before = marked(state);") < ask.find("base + kRequestAutoSave"));
    CHECK(ask.find("if (marked(state)) {") > ask.find("base + kRequestAutoSave"));
    CHECK(ask.find("g_autosave_ask.next_us = now + kAutoSaveRetryUs;") != std::string::npos);
    CHECK(ask.find("if (now >= g_autosave_ask.until_us) {") != std::string::npos);
    CHECK(ask.find(": coop::host::save::Planner::kFreshSaveUs);") != std::string::npos);
    CHECK(module.find("coop::host::save::Planner::Refusal AutoSaveRefusalStep(std::uint64_t mgr, std::string* why) {") !=
          std::string::npos);
    // row 600/620: the refusal log names the gate's step; step 2 (the Bool, read only) ends the round at once, step 4
    // alone extends both the ask's window and the round (the same note as "took"); a test's ask never notes
    CHECK(module.find("constexpr std::uint32_t kAutoSaveOffBool = 0x7c138e1f;") != std::string::npos);
    CHECK(module.find("CoopHookshot::GameBoolNow(kAutoSaveOffBool) == 1") != std::string::npos);
    CHECK(ask.find("if (!test) CoopSave::NoteSaveTaken();") < ask.find("std::string why;"));
    const auto off_at = ask.find("if (!test && step == Refusal::off) {");
    REQUIRE(off_at != std::string::npos);
    CHECK(ask.find("CoopSave::NoteSaveOff();", off_at) < ask.find("if (!test && step == Refusal::player", off_at));
    const auto player_at = ask.find("if (!test && step == Refusal::player && !g_autosave_ask.extended) {");
    REQUIRE(player_at != std::string::npos);
    CHECK(ask.find("g_autosave_ask.until_us = g_autosave_ask.start_us + coop::host::save::Planner::kFreshSaveCapUs;",
                   player_at) != std::string::npos);
    CHECK(ask.find("CoopSave::NoteSaveTaken();", player_at) != std::string::npos);
    CHECK(ask.find("base + kSystemComponent") != std::string::npos);
    CHECK(ask.find("base + kRequestAutoSave") != std::string::npos);
    CHECK(ask.find("g_api->write") == std::string::npos);   // the game's own call; nothing written by us
    CHECK(ask.find("Write(") == std::string::npos);
    // made on the calc thread's call site, after the module's own calls; the save module told at start
    const auto calls = module.find("        RunCalls(ctx);\n        RequestHostAutoSave(ctx);");
    CHECK(calls != std::string::npos);
    CHECK(module.find("CoopSave::SetSaveRequests(true);") != std::string::npos);
    // The host side asks only while it plays a file (not on the title, not in a new game never saved)
    const std::string save = ReadFile(kRepo / "lichii" / "hook" / "coop_save.cpp");
    CHECK(save.find("const bool fresh = g_save_requests && g_in_game && "
                    "!g_played.new_game(g_in_game, g_title_seen);") != std::string::npos);
    CHECK(save.find("if (!g_in_game) return SaveRequest::none;") <
          save.find("if (g_planner.take_save_request()) return SaveRequest::guests;"));
    // (the test commands' autosave asks only while a file is played, and only where the call exists)
    CHECK(save.find("if (!g_save_requests || !g_in_game) return false;") != std::string::npos);
    // (the calc thread's every-frame look takes no lock: an atomic set when an ask opens a round)
    const auto take = save.find("SaveRequest TakeSaveRequest() {");
    REQUIRE(take != std::string::npos);
    CHECK(save.find("if (!g_save_request_due.exchange(false, std::memory_order_acq_rel)) return SaveRequest::none;",
                    take) <
          save.find("std::lock_guard lock(g_mutex);", take));
    CHECK(save.find("if (fresh && !open) g_save_request_due.store(true, std::memory_order_release);") !=
          std::string::npos);
    CHECK(save.find(": send.fresh ? save::newest_slot(g_dir)") != std::string::npos);
}

TEST_CASE("hookshot: the title's and the Map page's main addresses are offsets, made guest ones only by MainBase()") {
    // The save list's addresses were once written as 0x80000000 + the offset (0x20000 short of main's base). Now
    // every main address in coop_title.cpp is a main offset (docs/hookshot.md names the save list's) used through
    // Main() = CoopRuntime::MainBase() + offset, and no guest address is written in the file.
    const std::string title = ReadFile(kRepo / "hookshot" / "src" / "coop_title.cpp");
    const std::string docs = ReadFile(kRepo / "docs" / "hookshot.md");
    CHECK(title.find("return CoopRuntime::MainBase() + offset;") != std::string::npos);
    const struct {
        const char* name;
        std::uint64_t main_offset;
        bool in_docs;
    } want[] = {{"kCaptionMgrGot", 0x4c81660, true}, {"kCaptionBusy", 0x33ad380, true},
                {"kCaptionReset", 0xbafd40, true},    {"kCaptionReload", 0xf6da40, true},
                {"kTitleVtable", 0x4bf06e8, false},   {"kMsgRefInit", 0xa66f70, false},
                {"kMsgRefSet", 0xa6afe0, false},      {"kPaneText", 0xa67d30, false},
                {"kAnimFind", 0x43d870, true},        {"kAnimLastFrame", 0x2d1340, true},
                {"kAnimStopAt", 0x2d2d90, true},      {"kTitleSoundType", 0x3407000, true}};
    for (const auto& w : want) {
        INFO(w.name);
        char doc_text[32];
        std::snprintf(doc_text, sizeof doc_text, "main+0x%llx", static_cast<unsigned long long>(w.main_offset));
        char code_text[96];
        std::snprintf(code_text, sizeof code_text, "constexpr std::uint64_t %s = 0x%llx;", w.name,
                      static_cast<unsigned long long>(w.main_offset));
        char use_text[64];
        std::snprintf(use_text, sizeof use_text, "Main(%s)", w.name);
        if (w.in_docs) CHECK(docs.find(doc_text) != std::string::npos);
        CHECK(title.find(code_text) != std::string::npos);
        CHECK(title.find(use_text) != std::string::npos);
    }
    // no guest address (0x8xxxxxxx) written as a constant in the file
    std::size_t at = 0;
    while ((at = title.find("constexpr std::uint64_t ", at)) != std::string::npos) {
        const auto line_end = title.find('\n', at);
        const std::string line = title.substr(at, line_end - at);
        INFO(line);
        const auto value = line.find("= 0x");
        at = line_end;
        if (value == std::string::npos) continue;   // (button bits: 1ull << n)
        std::size_t digits = 0;
        while (value + 4 + digits < line.size() &&
               std::isxdigit(static_cast<unsigned char>(line[value + 4 + digits]))) {
            ++digits;
        }
        CHECK(digits < 8);   // a main offset (main is under 0x5000000); a guest address has 8 digits
    }
    const std::string page_h = ReadFile(kRepo / "hookshot" / "src" / "coop_map_page.h");
    const std::string page = ReadFile(kRepo / "hookshot" / "src" / "coop_map_page.cpp");
    CHECK(page_h.find("inline constexpr std::uint64_t kFindPane = 0x76e2b0;") != std::string::npos);
    CHECK(page.find("k.function = CoopRuntime::MainBase() + kFindPane;") != std::string::npos);
}

TEST_CASE("hookshot: patch 0018's screens' tracker and menu state build on Linux too, the mouse stays Windows'") {
    // Linux's oot_menu.c was a stub: no tracker, so hos_coop_menu_state said nothing there (no in_menu/paused for
    // Linux players, issue 150). The file's one '#if defined(_WIN32)' is gone; each mouse block has its own guard.
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0018-coop-map-state.patch");
    REQUIRE_FALSE(patch.empty());
    CHECK(patch.find("\n-#if defined(_WIN32)\n+/* (oot-remake-multiplayer's patch 0018) The screens' tracker") != std::string::npos);
    CHECK(patch.find("\n-void hos_oot_menu_tick(Ctx *c, uint64_t screen) { (void)c; sprint_menu_tick(screen); }\n") != std::string::npos);
    // the guards open and close in pairs (the file's last '#else' stays Linux's focus hook, which Longshot's
    // tests/test_hold_toggle.py compiles alone)
    std::size_t opened = 0, closed = 0;
    for (auto at = patch.find("\n+#if defined(_WIN32)   /* (patch 0018: the mouse's"); at != std::string::npos;
         at = patch.find("\n+#if defined(_WIN32)   /* (patch 0018: the mouse's", at + 1)) {
        ++opened;
    }
    for (auto at = patch.find("\n+#endif   /* (patch 0018) */"); at != std::string::npos;
         at = patch.find("\n+#endif   /* (patch 0018) */", at + 1)) {
        ++closed;
    }
    CHECK(opened == 6);
    CHECK(closed == opened);
    // Linux's focus hook hands the tracker the pause menu's screen (its Map page is not the pause menu's frame)
    CHECK(patch.find("+    hos_oot_menu_pause_focus(screen);") != std::string::npos);
    CHECK(patch.find("+void hos_oot_menu_pause_focus(uint64_t screen) { InterlockedExchange64(&pause_screen, (LONG64)screen); }") !=
          std::string::npos);
    // no hunk on Longshot's tests/: the Linux kit patches the AppImage's source, which has none (CI linux-longshot,
    // 'apply_patch: tests/test_hold_toggle.py: not found'); the test below holds every patch to that
    CHECK(patch.find("diff --git a/tests/") == std::string::npos);
}

TEST_CASE("hookshot: every patch touches only what Longshot's Linux AppImage ships, so the Linux kit applies it") {
    // tools/release/kit/linux-longshot/scripts/build.sh applies every hookshot/patches/*.patch to a copy of the
    // AppImage's usr/share/longshot, which holds only what Longshot's scripts/linux/appimage.sh copies (v3.2.0, the same folders as v3.1.1):
    // no tests/, docs/, .forgejo/, most of third_party/. A hunk on anything else applies on Windows' full source and
    // stops every Linux build. Keep this list to appimage.sh's when the pin moves: the list is for kShippedFor, and
    // the test fails on any other tag in hookshot/LINUX.txt until the list is re-checked and kShippedFor moved.
    const std::string kShippedFor = "v3.2.0";
    const std::string linux_pin = ReadFile(kRepo / "hookshot" / "LINUX.txt");
    const auto tag_at = linux_pin.find("\ntag=");
    REQUIRE(tag_at != std::string::npos);
    const auto tag_start = tag_at + 5;
    const std::string tag = linux_pin.substr(tag_start, linux_pin.find('\n', tag_start) - tag_start);
    {
        INFO("hookshot/LINUX.txt moved to " << tag << ": re-check this list against that tag's scripts/linux/appimage.sh, "
             "then set kShippedFor to it");
        REQUIRE(tag == kShippedFor);
    }
    const char* const shipped[] = {
        "nx2/", "host/", "scripts/", "assets/", "builder/linux/", "gpu/vk/", "gpu/compat/", "gpu/third_party/",
        "third_party/opus/", "third_party/kenney_input/", "third_party/kenney_input_keyboard/", "third_party/imgui/",
        "third_party/zstd/", "third_party/fonts/", "third_party/fidelityfx/", "third_party/a64-kit/",
        "third_party/reshade_fx/", "third_party/stb_image/", "third_party/renhdrum/include/",   // (v3.1.0)
    };
    const auto ships = [&](const std::string& path) {
        for (const char* dir : shipped) {
            if (path.rfind(dir, 0) == 0) return true;
        }
        // gpu/render: only its headers, top level (cp -a gpu/render/*.h); third_party/zbic: its listed files
        const std::string render = "gpu/render/";
        if (path.rfind(render, 0) == 0 && path.find('/', render.size()) == std::string::npos &&
            path.size() > 2 && path.compare(path.size() - 2, 2, ".h") == 0) {
            return true;
        }
        for (const char* file : {"third_party/zbic/zstd.c", "third_party/zbic/zstd.h", "third_party/zbic/zstd_errors.h",
                                 "LICENSE", "README.md", "tools.lock"}) {
            if (path == file) return true;
        }
        return false;
    };
    std::size_t patches = 0, files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(kRepo / "hookshot" / "patches")) {
        if (entry.path().extension() != ".patch") continue;
        ++patches;
        const std::string patch = ReadFile(entry.path());
        const std::string head = "diff --git a/";
        for (auto at = patch.find(head); at != std::string::npos; at = patch.find(head, at + 1)) {
            if (at != 0 && patch[at - 1] != '\n') continue;
            const auto start = at + head.size();
            const std::string path = patch.substr(start, patch.find(' ', start) - start);
            ++files;
            INFO(entry.path().filename().string() << ": " << path);
            CHECK(ships(path));
        }
    }
    CHECK(patches >= 24);
    CHECK(files >= patches);
}

TEST_CASE("hookshot: our patches call game functions as main + offset, never a bare 0x8 address (patch 0018's HUD refresh)") {
    // Patch 0018 called the HUD refresh at 0x833e4200: main's offset 0x33e4200 put on 0x80000000 (rtld's base), not on
    // main's 0x80020000. That is the middle of f_833e4190, so a64_lookup found nothing, guest_call gave 0 and the
    // refresh (rows 63/76) never ran while hud_refreshes still counted. No line a patch adds calls guest_call or
    // a64_lookup with a bare 0x8... literal: a function is named by a constant written as main + offset.
    const std::string bridge = Patch();
    REQUIRE(bridge.find("+    api.main_base = 0x80020000ULL;") != std::string::npos);   // (the main the offsets are on)
    std::size_t patches = 0;
    for (const auto& entry : std::filesystem::directory_iterator(kRepo / "hookshot" / "patches")) {
        if (entry.path().extension() != ".patch") continue;
        ++patches;
        std::istringstream lines(ReadFile(entry.path()));
        for (std::string line; std::getline(lines, line);) {
            if (line.rfind("+", 0) != 0 || line.rfind("+++", 0) == 0) continue;
            for (const char* call : {"guest_call(", "a64_lookup("}) {
                const auto at = line.find(call);
                if (at == std::string::npos) continue;
                INFO(entry.path().filename().string() << ": " << line);
                CHECK(line.find("0x8", at) == std::string::npos);
            }
        }
    }
    CHECK(patches > 20);
    // The HUD refresh: main + 0x33e4200 (f_83404200), looked up first; counted only when it ran, else one log line.
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0018-coop-map-state.patch");
    CHECK(patch.find("+#define HUD_REFRESH_FN (0x80020000ULL + 0x33e4200ULL)\n") != std::string::npos);
    CHECK(patch.find("833e4200ULL") == std::string::npos);
    CHECK(patch.find("+        if (a64_lookup(HUD_REFRESH_FN)) {\n"
                     "+            guest_call(c, HUD_REFRESH_FN, screen, 0, NULL, NULL);\n"
                     "+            InterlockedIncrement(&hud_refreshes);\n"
                     "+        } else if (!InterlockedExchange(&hud_refresh_gone, 1)) {\n") != std::string::npos);
    // patch 0028's Button::Decide is written the same way
    const std::string skip = ReadFile(kRepo / "hookshot" / "patches" / "0028-coop-skip-title-native.patch");
    CHECK(skip.find("+static const uint64_t kButtonDecide = 0x80020000ULL + 0x3771db0ULL;") != std::string::npos);
}

TEST_CASE("hookshot: co-op's log lines stay out of Longshot's crash report (patch 0027), its header hookshot/src's") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0027-coop-crash-report.patch");
    CHECK(NewFile(patch, "host/hos_coop_crash.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_crash.h"));
    // Both readers of the run log skip such a line: read_log (the saved and copied report) and crash_lines (what Send posts).
    CHECK(patch.find("+        if (hos_coop_crash_private(line)) continue;   /* (patch 0027) */\n         char *clean = redacted(") !=
          std::string::npos);
    CHECK(patch.find("+        if (hos_coop_crash_private(line)) continue;   /* (patch 0027) */\n         if (!found && hos_crash_starts(") !=
          std::string::npos);
    // As hos_log writes them (host/hos_thread.c: "[hos <thread>] [<level>] "), the module's level word after.
    CHECK(hos_coop_crash_private("[hos main] coop: on, server 192.0.2.7:27015, name 'Saria', join password none\n"));
    CHECK(hos_coop_crash_private("[hos net] coop: player 2 'Mido' joined"));
    CHECK(hos_coop_crash_private("[hos main] [warn] warning: coop: voice: microphone Headset is not connected"));
    CHECK(hos_coop_crash_private("[hos main] error: coop: server refused"));
    CHECK(hos_coop_crash_private("[hos audio] coop voice: on (the voices in the game's final mix)"));
    CHECK(hos_coop_crash_private("coop: module loaded"));
    // Longshot's own lines stay (the crash itself, the renderer, the maps).
    CHECK_FALSE(hos_coop_crash_private("[hos main] CRASH: exception 0xc0000005 (read 0x8) at longshot.exe+0x1a2b3c"));
    CHECK_FALSE(hos_coop_crash_private("[hos main] vk: status: 3.1 of 15.9 GB"));
    CHECK_FALSE(hos_coop_crash_private("[hos main] hid: controller \"Pad\" is pad 1"));
    CHECK_FALSE(hos_coop_crash_private("[hos main] map: coop:"));
    CHECK_FALSE(hos_coop_crash_private("[hos main"));
    CHECK_FALSE(hos_coop_crash_private(""));
}

TEST_CASE("hookshot: crash privacy: every co-op family with 0-4 tags and the pre-crash mark is private (fix-crash-privacy-filter)") {
    // The families (reports/fix-crash-privacy-filter.md's table), each with a fake name, chat line, address or code.
    const char* const families[] = {
        "coop: on, server 203.0.113.5:9000, name 'Saria', join password hunter2",
        "coop: player 2 'Mido' joined",
        "coop: chat: Saria: meet at the well",
        "coop: lobby: invite code ABCD-1234",
        "coop voice: Saria is talking",
        "fairy coop: P2 fairy at 1 2 3 (Saria)",
        "fairy coop: puppet: P2: create Dm_Npc_Navi_Look1 requested",
        "coop: fairy coop: navi state: P2 'Saria'",
        "coop: restart: the Squadala window's question answered no",
        "coop camera: node 0x1 flags 0 0, Saria's camera",
        "Coop Lobby: Saria",
        "coop-net: 198.51.100.7",
    };
    const char* const levels[] = {"", "debug: ", "warning: ", "error: ", "critical: ", "warning: debug: "};
    const char* const tags[] = {"", "[hos Main] ", "[hos Main] [held] ", "[hos Main] [warn] [debug] ",
                                "[a] [hos Main] [held] [debug] "};
    for (const char* family : families)
        for (const char* level : levels)
            for (const char* tag : tags)
                for (const char* mark : {"", "[longshot pre-crash] "}) {
                    const std::string line = std::string(mark) + tag + level + family;
                    INFO(line);
                    CHECK(hos_coop_crash_private(line.c_str()));
                    CHECK(hos_coop_crash_private((line + "\n").c_str()));
                }
    // patch-v4 0025's coop.rs cases, the same rule.
    CHECK(hos_coop_crash_private("[longshot pre-crash] [hos Main] [held] coop: host: memory: 12 MB; server 203.0.113.5:9000"));
    CHECK(hos_coop_crash_private("[hos Main] [a] [b] [c] [d] coop: invite code ABCD-1234"));
    // Longshot's own lines always stay: the crash banner, the stack and registers, the renderer, maps, other words.
    const char* const kept[] = {
        "[hos main] CRASH: exception 0xc0000005 (read 0x8, guest 0x0) at hookshot_coop.dll+0x1a2b3c",
        "[longshot pre-crash] [hos Main] [error] CRASH: thread sead::MainThread, sp 0x1000",
        "[hos main] CRASH:   x0  0000000000000001  x1  0000000000000002",
        "[hos main] CRASH: [x3+0x010] 0000000000000000 0000000000000000",
        "[hos main] thread coop                     lr 0x0 sp 0x0 x0 0x0; frames 0x1 0x2",
        "[hos main] thread sead::MainThread         lr 0x80123456 sp 0x1000 x0 0x0; frames",
        "[hos main] thread sead::MainThread:   x3 0x1 -> \"coop: text in memory\"",
        "[hos main] [held] vk: status: 3.1 of 15.9 GB",
        "[hos main] [warn] vk: coop: not at the text's start",
        "[hos Main] cooperative: not co-op's word",
        "[hos Main] [error] coopx: another word",
        "[hos Main] hookshot_coop.dll: loaded",
        "[hos Main] info: coop: info is not a level word the module writes",
        "[hos Main] coop and nothing after",
        "[hos Main] audio in: co-op voice stream 0 started",
        "[longshot pre-crash] [hos Main] map: Kokiri Forest",
    };
    for (const char* line : kept) {
        INFO(line);
        CHECK_FALSE(hos_coop_crash_private(line));
    }
}

TEST_CASE("hookshot: a co-op build sends nothing to Longshot and is never a Longshot release (patch 0027)") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0027-coop-crash-report.patch");
    // No address is read, so neither Report automatically nor longshot_crash.ini's silent send is offered.
    CHECK(patch.find("+    s->reports[0] = 0;\n }") != std::string::npos);   // (Longshot 3.1: no crash_issue any more)
    CHECK(patch.find("-    char *stamp = join(path, sizeof path, s->dir, \"longshot_version.txt\")") != std::string::npos);
    // The release flag is always 0.
    CHECK(patch.find("-    in.release = hos_crash_release(in.bare_version, source, stamp_source);\n+    in.release = 0;") !=
          std::string::npos);
    // No performance summary is measured or written.
    CHECK(patch.find("bool perf_report_init() {\n     folder = game_dir_path();\n+") != std::string::npos);
    CHECK(patch.find("+    if (true) return false;") != std::string::npos);
    // Every address empty, so the build's stamp has none and a sender has nowhere to send.
    // (Longshot 3.1: crash_reports is the one address it fills; it has no crash_issue, and its perf_reports is empty)
    CHECK(patch.find("\n+crash_reports =\n") != std::string::npos);
    CHECK(patch.find("\n-crash_reports = https://") != std::string::npos);
    for (const char* key : {"crash_reports", "crash_issue", "perf_reports"})
        CHECK(patch.find(std::string("\n+") + key + " = http") == std::string::npos);
    // Report manually opens co-op's page, not Longshot's issue form.
    CHECK(patch.find("+#define HOS_CRASH_ISSUES HOS_COOP_CRASH_REPORT_PAGE") != std::string::npos);
    CHECK(patch.find("+    snprintf(out->url, sizeof out->url, \"%s\", HOS_COOP_CRASH_REPORT_PAGE);") != std::string::npos);
    CHECK(std::string(HOS_COOP_CRASH_REPORT_PAGE).rfind("https://github.com/daurosk/oot-remake-multiplayer/", 0) == 0);
    CHECK(patch.find("+                           \"your browser (this is a co-op build: not Longshot's to fix). %s\",") !=
          std::string::npos);
    // (a player, 2026-11-24, took Report manually for a sent report) Both endings say nothing was sent and how
    // to send it: /bugreport with the kit's collect-logs zip.
    CHECK(patch.find("+        opened ? \"Nothing has been sent: send it yourself, as the page") != std::string::npos);
    CHECK(patch.find("+        opened ? \"\" : \". Nothing has been sent: send it yourself as that page says (/bugreport") !=
          std::string::npos);
}

TEST_CASE("hookshot: no patch logs a microphone, pad, player or server name outside co-op's own lines") {
    // A line our patches add to Longshot's log reaches its crash report unless it is co-op's ("coop..."; patch 0027).
    // So a name a player chose or a device carries goes only into co-op's own lines (the device's own connect line is
    // Longshot's). 0009: the co-op voice's source logs a fixed word; 0015: the pad's number without its name again.
    static const char* const kNames[] = {"voice_name", "named ? name", "hos_sdl_pad_name", "nickname", "server", "src->want",
                                         "sel_name", "dev_names"};
    for (const auto& entry : std::filesystem::directory_iterator(kRepo / "hookshot" / "patches")) {
        if (entry.path().extension() != ".patch") continue;
        // (the whole call, from hos_log( to its ");", over every added line its arguments wrap to)
        std::istringstream lines(ReadFile(entry.path()));
        std::string call;
        for (std::string line; std::getline(lines, line);) {
            if (line.rfind("+", 0) != 0) {
                call.clear();
                continue;
            }
            if (call.empty()) {
                const auto at = line.find("hos_log(");
                if (at == std::string::npos) continue;
                call = line.substr(at);
            } else {
                call += " " + line.substr(1);
            }
            if (call.find(");") == std::string::npos) continue;
            const bool coop = call.rfind("hos_log(\"coop", 0) == 0;
            for (const char* name : kNames) {
                INFO(entry.path().filename().string() << ": " << call);
                CHECK((coop || call.find(name) == std::string::npos));
            }
            call.clear();
        }
    }
    const std::string voice = ReadFile(kRepo / "hookshot" / "patches" / "0009-coop-voice.patch");
    CHECK(voice.find("+    return src->own ? \"the co-op voice's microphone\" : src->mode == 2 ? src->want : \"the default microphone\";") !=
          std::string::npos);
    CHECK(voice.find("+    hos_log(\"coop voice: microphone: %s\"") != std::string::npos);
    // rc.6's fifth source (the microphone test's slot) is free for the co-op voice too.
    CHECK(voice.find("+    while (named && i < MAX_STREAMS + 1 && sources[i].used) i++;") != std::string::npos);
    const std::string pads = ReadFile(kRepo / "hookshot" / "patches" / "0015-coop-pad-select.patch");
    CHECK(pads.find("+                    hos_log(\"hid: that controller is pad %d\", n);") != std::string::npos);
    // A game with no keyboard or mouse leaves the camera to its pad; and any game behind other windows does, in every
    // keyboard mode (Nucleus Co-op's Ctrl+H puts every game behind; a solo pad player's game on a second screen; a
    // picked pad): the mouse camera's last angles are never put back over the right stick or the game's own follow.
    CHECK(pads.find("+        hos_mouse_native_stick(1);\n         walk_held(0, 0,") != std::string::npos);
    CHECK(pads.find("+        if (hos_input_keyboard_mode() == 2) hos_mouse_native_stick(1);") == std::string::npos);
    CHECK(pads.find("+        hos_mouse_native_stick(stick[2] != 0 || stick[3] != 0);") == std::string::npos);
}

TEST_CASE("hookshot: a picked Steam Controller is its real pad and Steam's stand-in together (player report 202)") {
    // Under Steam Input a Valve pad is two pads in SDL's list: the real one gives motion only, Steam's stand-in its
    // buttons. Picking the one named after the controller in Settings' Controller row left a game with no buttons.
    const std::string pads = ReadFile(kRepo / "hookshot" / "patches" / "0015-coop-pad-select.patch");
    // Only the real Valve pad (motion only) pairs, and only with exactly one stand-in open: two players' pads under
    // Steam Input (two stand-ins: PlayStation, Switch Pro, Xbox) never merge, each counts by its own number.
    CHECK(pads.find("+static int valve_real(int i) { return pads[i].gc && steam_pads_motion_only(pads[i].vendor, "
                    "pads[i].steam, 1); }") != std::string::npos);
    CHECK(pads.find("+    if (!pick || pad_rank[i] == pick) return 1;\n+    if (pick < 0) return 0;") != std::string::npos);
    CHECK(pads.find("+    if (picked < 0 || !(valve_real(picked) || pads[picked].steam)) return 0;\n"
                    "+    if (stand_ins != 1) {") != std::string::npos);
    CHECK(pads.find("+    return pads[picked].steam ? valve_real(i) : pads[i].steam != 0;") != std::string::npos);
    CHECK(pads.find("steam_side(") == std::string::npos);   // (ad2857c8's rule: every stand-in counted together)
    CHECK(pads.find("+    return !pick || pad_rank[i] == pick;") == std::string::npos);
    // Every user of the pick goes through pad_counts (buttons, motion; patch 0016's local pads keep their own rule).
    const std::string local = ReadFile(kRepo / "hookshot" / "patches" / "0016-coop-local-pads.patch");
    CHECK(local.find("+            if (!pad_counts(i) && !taken) {") != std::string::npos);
    CHECK(local.find("pad_counts(i) && !pad_taken(i) &&") != std::string::npos);
}

TEST_CASE("hookshot: the Insert menu files nothing with Longshot in a co-op build (patch 0027)") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0027-coop-crash-report.patch");
    // Bug report: co-op's page, not Longshot's issue chooser or its game-problem form; co-op's lines out of the copied logs.
    CHECK(patch.find("-constexpr const char* kIssues = \"https://git.magicbean.dev/") != std::string::npos);
    CHECK(patch.find("-constexpr const char* kForm = \"https://git.magicbean.dev/") != std::string::npos);
    CHECK(patch.find("+constexpr const char* kIssues = HOS_COOP_CRASH_REPORT_PAGE;") != std::string::npos);
    CHECK(patch.find("+    link = kIssues, link_short = false;") != std::string::npos);
    CHECK(patch.find("+        if (hos_coop_crash_private(line.c_str())) {") != std::string::npos);
    CHECK(patch.find("+    return \"Saved in the game folder as \" + folder + \". To send it, open co-op's Reporting a problem page") !=
          std::string::npos);
    // Save my pipeline list (Longshot issue 14): never listed on the Debug tab (Longshot 3.1: gpu/vk/menu/pipeline_list.cpp),
    // so it is never pressed.
    CHECK(patch.find("+              .shown = [] { return false; },   // (oot-remake-multiplayer's patch 0027") != std::string::npos);
    // No patch adds a Longshot issue, form or telemetry address anywhere.
    for (const auto& entry : std::filesystem::directory_iterator(kRepo / "hookshot" / "patches")) {
        if (entry.path().extension() != ".patch") continue;
        std::istringstream lines(ReadFile(entry.path()));
        for (std::string line; std::getline(lines, line);) {
            if (line.rfind("+", 0) != 0 || line.rfind("+++", 0) == 0) continue;
            INFO(entry.path().filename().string() << ": " << line);
            CHECK(line.find("git.magicbean.dev") == std::string::npos);
            CHECK(line.find("data-services.magicbean.dev") == std::string::npos);
        }
    }
}

TEST_CASE("hookshot: every switch of the save folder marks the game's save list for a re-read (player report 124)") {
    // One path: the only call of the exe's remount is in CoopSave's RemountLocked, which marks the list stale; the
    // title's step has the game re-read it (its own SeqOneshotRequestLoadAndSerializeCaption body).
    const std::string save = ReadFile(kRepo / "lichii" / "hook" / "coop_save.cpp");
    const auto first = save.find("g_remount(");
    REQUIRE(first != std::string::npos);
    CHECK(save.find("g_remount(", first + 1) == std::string::npos);
    const auto helper = save.find("bool RemountLocked(const fs::path& dir) {");
    REQUIRE(helper != std::string::npos);
    CHECK(first > helper);
    CHECK(save.find("g_list_stale = true;", helper) != std::string::npos);
    // (Navi's Saves row, ChooseSaveSet) the solo/multiplayer switch goes through it too: its new list shows at once.
    const auto apply = save.find("std::string ApplySaveSetLocked() {");
    REQUIRE(apply != std::string::npos);
    CHECK(save.find("if (!RemountLocked(want)) {", apply) != std::string::npos);
    // rejoin-host-273-2: Longshot 3.1 copies a folder into its work copy at the mount, so the slot fixes go in
    // before it, and a host's next save for the co-op folder already mounted is never written under the game: it
    // waits for the title, where the folder is left and mounted anew with it (save::old_coop_first).
    const auto fix = save.find("FixSlotsLocked(dir);", helper);
    REQUIRE(fix != std::string::npos);
    CHECK(fix < first);
    // ... and the first title's fixes (into the folder mounted at boot) mount it again at the title's idle step.
    CHECK(save.find("if (FixSlotsLocked(g_dir) > 0 && g_remount) g_restage_due = true;") != std::string::npos);
    const auto restage = save.find("void RestageSaveFolder() {");
    REQUIRE(restage != std::string::npos);
    CHECK(save.find("if (!g_restage_due || !g_title_up || g_in_game || g_dir.empty()) return;", restage) <
          save.find("RemountLocked(g_dir)", restage));
    const std::string title_step = ReadFile(kRepo / "hookshot" / "src" / "coop_title.cpp");
    const auto due = title_step.find("if (found && CoopSave::RestageDue()) {");
    REQUIRE(due != std::string::npos);
    CHECK(due < title_step.find("in.stale = CoopSave::TakeSaveListStale();"));
    CHECK(title_step.find("if (busy && (*busy & 1) == 0) CoopSave::RestageSaveFolder();", due) != std::string::npos);
    // Patch 0008: a remount of the folder already mounted copies it again when nothing is open or unpublished.
    const std::string p0008 = ReadFile(kRepo / "hookshot" / "patches" / "0008-coop-host-save.patch");
    CHECK(p0008.find("+    if (coop_restage && live && s && coop_same_dir(s->committed, committed)) {") != std::string::npos);
    CHECK(p0008.find("+        if (!s->handles && !s->writers && !s->notes && !s->deleted && !s->lost) {") !=
          std::string::npos);
    const auto later = save.find("if (g_root && g_remount && save::is_coop_dir(g_dir)) {");
    REQUIRE(later != std::string::npos);
    CHECK(save.find("g_pending = g_dir;", later) < save.find("WriteSlot(*slot);", later));
    const std::string title = ReadFile(kRepo / "hookshot" / "src" / "coop_title.cpp");
    CHECK(title.find("constexpr std::uint64_t kCaptionReload = 0xf6da40;") != std::string::npos);
    CHECK(title.find("constexpr std::uint64_t kCaptionBusy = 0x33ad380;") != std::string::npos);
    CHECK(title.find("constexpr std::uint64_t kCaptionReset = 0xbafd40;") != std::string::npos);
    // The game's order: its idle test, its reset, then its read (a read starts only from state 0).
    const auto busy = title.find("GameCall(ctx, Main(kCaptionBusy), mgr)");
    const auto reset = title.find("GameCall(ctx, Main(kCaptionReset), 0)");
    const auto read = title.find("GameCall(ctx, Main(kCaptionReload), mgr)");
    REQUIRE(busy != std::string::npos);
    REQUIRE(reset != std::string::npos);
    REQUIRE(read != std::string::npos);
    CHECK(busy < reset);
    CHECK(reset < read);
    CHECK(title.find("constexpr std::uint64_t kCaptionMgrGot = 0x4c81660;") != std::string::npos);
    CHECK(title.find("in.stale = CoopSave::TakeSaveListStale();") != std::string::npos);
    const auto step = title.find("if (event == HOS_COOP_TITLE_STEP) {");
    REQUIRE(step != std::string::npos);
    CHECK(title.find("RefreshSaveList(ctx);", step) != std::string::npos);
    // The open title is arranged again only once the game has read the list again (the done case, so only after a
    // switch of the save folder: solo with co-op idle never switches), and a failure changes nothing.
    const auto done = title.find("case R::Action::done:");
    const auto gave_up = title.find("case R::Action::slow:");   // (row 560: still watched; done arranges later)
    const auto arrange = title.find("ArrangeTitle(ctx, mgr)");
    REQUIRE(done != std::string::npos);
    REQUIRE(gave_up != std::string::npos);
    REQUIRE(arrange != std::string::npos);
    CHECK(done < arrange);
    CHECK(arrange < gave_up);
    CHECK(title.find("case R::Action::stopped:") > gave_up);
    // A switch during the read is asked again next step: the list stays not ready (join's auto-Continue waits).
    CHECK(title.find("g_list_open = g_list.pending();", done) < title.find("ArrangeTitle(ctx, mgr)"));
    CHECK(title.find("g_title_set_up = true;", title.find("if (event == HOS_COOP_TITLE_SETUP) {")) != std::string::npos);
    CHECK(title.find("ArrangeTitle(ctx, mgr)", arrange + 1) == std::string::npos);   // called nowhere else
    // The game's own request path's layout, checked against the title's before any call; the frame is stopped only
    // if BtnNum reaches it, as the game's own request does.
    const auto guard = title.find("CoopTitleMenu::RequestsLayout(");   // (row 193: the screen's +0xf0 object, its +0x28)
    const auto find = title.find("k.function = Main(kAnimFind);");
    const auto last = title.find("GameCall(ctx, Main(kAnimLastFrame), player)");
    const auto stop = title.find("k.function = Main(kAnimStopAt);");
    REQUIRE(guard != std::string::npos);
    REQUIRE(find != std::string::npos);
    REQUIRE(last != std::string::npos);
    REQUIRE(stop != std::string::npos);
    CHECK(guard < find);
    CHECK(find < last);
    CHECK(last < stop);
    CHECK(title.find("if (layout == 0 || used != layout) {", guard) != std::string::npos);
    CHECK(title.find("kTitleAnimLayout") == std::string::npos);   // (+0xe0 is the request queue, not a layout: 494768b0)
}

// Owner photo 2026-11-19 (patch 0031): the module tab's column is opaque (the game's own pause page showed through
// under a short page) and an action row with a value and `right` set draws the page arrow after the value.
TEST_CASE("hookshot: the module tab's column is opaque and a valued page row has its arrow (patch 0031)") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0031-coop-menu-column.patch");
    REQUIRE_FALSE(patch.empty());
    const std::string menu = PatchedCode(patch, "gpu/vk/vk_menu.cpp");
    REQUIRE_FALSE(menu.empty());
    const auto in_menu = [&menu](const char* code) { return menu.find(Squashed(code)) != std::string::npos; };
    CHECK(in_menu("c.d->AddRectFilled(ImVec2(cx0, hh), ImVec2(cx1, c.h), ui::rgba(34, 26, 17));"));
    CHECK(in_menu("if (r.right) ui::triangle(c, ImVec2(vb.x - 15 * s, (va.y + vb.y) * 0.5f), 10 * s, 1,"));
}

// Row 156 (three crashes, 0xc0000005 in SDL_GetAudioStreamAvailable on the thread reading the co-op voice's microphone):
// Longshot's rec_ready (host/hos_sdl.c) called SDL_InitSubSystem(SDL_INIT_AUDIO) for every microphone list and open and
// never quit it. SDL3 counts those calls in 8 bits: the 256th wrapped the count to 0 and the next call restarted SDL's
// audio, destroying every SDL_AudioStream (the open microphones' too), which nn_audio_in.c then read freed. Patch 0033
// starts SDL's audio once, under a lock of its own; a failed start (SDL leaves it uncounted) is tried again.
TEST_CASE("hookshot: SDL's audio is started once for the microphones, not at every list and open (patch 0033)") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0033-coop-sdl-audio-once.patch");
    REQUIRE_FALSE(patch.empty());
    const std::string sdl = PatchedCode(patch, "host/hos_sdl.c");
    REQUIRE_FALSE(sdl.empty());
    const auto has = [&sdl](const char* code) { return sdl.find(Squashed(code)) != std::string::npos; };
    // The old line, which counted one more start at every call, is gone.
    CHECK(patch.find("\n-    return rec.ok && hos_sdl_init(HOS_SDL_AUDIO);\n") != std::string::npos);
    CHECK_FALSE(has("return rec.ok && hos_sdl_init(HOS_SDL_AUDIO);"));
    // Once, remembered, and under the lock (the lists come from the menu's and the module's threads).
    CHECK(has("int audio_on;"));
    CHECK(has("static SRWLOCK rec_lock = SRWLOCK_INIT;"));
    const auto lock = sdl.find(Squashed("AcquireSRWLockExclusive(&rec_lock); if (!rec.tried) {"));
    const auto start = sdl.find(Squashed("if (rec.ok && !rec.audio_on) rec.audio_on = hos_sdl_init(HOS_SDL_AUDIO);"));
    const auto unlock = sdl.find(Squashed("const int ready = rec.ok && rec.audio_on; ReleaseSRWLockExclusive(&rec_lock); return ready;"));
    REQUIRE(lock != std::string::npos);
    REQUIRE(start != std::string::npos);
    REQUIRE(unlock != std::string::npos);
    CHECK(lock < start);
    CHECK(start < unlock);
    // No other patch starts SDL's audio from the host's code: one counted start for the microphones.
    for (const auto& entry : std::filesystem::directory_iterator(kRepo / "hookshot" / "patches")) {
        const std::string text = ReadFile(entry.path());
        for (auto at = text.find("\n+"); at != std::string::npos; at = text.find("\n+", at + 1)) {
            const std::string line = text.substr(at + 1, text.find('\n', at + 1) - at - 1);
            if (line.find("hos_sdl_init(HOS_SDL_AUDIO)") != std::string::npos) {
                CHECK(entry.path().filename().string() == "0033-coop-sdl-audio-once.patch");
                CHECK(line.find("!rec.audio_on") != std::string::npos);
            }
        }
    }
}

TEST_CASE("hookshot: the mods start before co-op at the game's start (start-order-audit)") {
    // Coop::Begin reads the seed's shops and tokens (CoopShopSale) and HELLO its seeds (CoopModShare's provider):
    // CoopModsRuntime::Start sets all three, so it comes first, as on a menu Host or Join.
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const auto mods = module.find("    CoopModsRuntime::Start();\n");
    const auto coop = module.find("    CoopHook::Start();\n    g_on = true;");
    REQUIRE(mods != std::string::npos);
    REQUIRE(coop != std::string::npos);
    CHECK(mods < coop);
    CHECK(module.find("CoopModsRuntime::Start();", mods + 5) == std::string::npos);   // (once; mods is the line's 4-space indent)
    const std::string runtime = ReadFile(kRepo / "hookshot" / "src" / "coop_mods_runtime.cpp");
    const auto shops = runtime.find("CoopShopSale::SetSeedHasShops(");
    const auto share = runtime.find("    StartSharing();\n");
    REQUIRE(shops != std::string::npos);
    REQUIRE(share != std::string::npos);
    CHECK(shops < share);
    CHECK(runtime.find("CoopShopSale::SetSeedTokensElsewhere(") < share);
}

TEST_CASE("hookshot: F1 in free play opens co-op's - menu, elsewhere Longshot's F1 menu with co-op's tabs") {
    // (menu-polish-01113, A #100: co-op's home is the game's - menu; the F1 tabs are Longshot's ImGui menu, not the game's)
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    // (f1-event-c31: by NOW, not by pack: where the - menu cannot open, Longshot's menu has co-op's tabs, F1 opens it on
    // Multiplayer; coop_menu_tabs_rule.h, menu_tabs_rule_test.cpp)
    CHECK(module.find("if (vk == 0x70 /* F1 */ && !repeat && g_on) {") != std::string::npos);
    CHECK(module.find("CoopMenuTabsRule::F1 route = CoopMenuTabsRule::OnF1(now);") != std::string::npos);
    CHECK(module.find("CoopPause::WantClose();") != std::string::npos);
    CHECK(module.find("CoopPause::WantMultiplayerTab();") != std::string::npos);
    CHECK(module.find("const int tabs = CoopMenuTabsRule::LongshotTabs(MenuNow(), CoopPause::Tabs());") != std::string::npos);
    CHECK(module.find("now.minus_now = now.minus_tabs && CoopPauseTab::MinusMenuNow();") != std::string::npos);
    CHECK(module.find("!CoopTitle::Up() && CoopPauseTab::OpenMultiplayer()") == std::string::npos);   // (the title too)
    CHECK(module.find("if (!g_on) return g_original_on ? 1 : 0;") != std::string::npos);   // (original game: its tab)
    const std::string tab = ReadFile(kRepo / "hookshot" / "src" / "coop_pause_tab_module.cpp");
    CHECK(tab.find("if (g_players_to_main.load()) OpenLongshotMenu();") != std::string::npos);   // (old pack: as before)
    CHECK(tab.find("ShowRunPage(g_run_page.exchange(-1));") != std::string::npos);   // (F1: main, or a test's page)
    // F1's run with no page, or any page (design-menu-ux G3b: the old views are gone): the page opens in the Multiplayer
    // tab's tree, as its button opens it. ShowRunPage hands it to TreeFollow (g_tree_go), which opens it once co-op's
    // menu is on the tab: NativeGo and the list has the pad (Customize Link with Character Select: its screen).
    const std::size_t run = tab.find("void ShowRunPage(int page) {");
    REQUIRE(run != std::string::npos);
    const std::string run_body = tab.substr(run, tab.find("\n}\n", run) - run);
    CHECK(run_body.find("g_tree_go = static_cast<int>(go);") != std::string::npos);
    CHECK(run_body.find("SetView") == std::string::npos);
    const std::size_t follow = tab.find("void TreeFollow() {");
    REQUIRE(follow != std::string::npos);
    const std::string follow_body = tab.substr(follow, tab.find("\n}\n", follow) - follow);
    CHECK(follow_body.find("if (const int go = g_tree_go.exchange(-1); go >= 0) {") != std::string::npos);
    CHECK(follow_body.find("CoopPause::NativeGo(page);") != std::string::npos);
    CHECK(follow_body.find("g_page.MinusEnterList();") != std::string::npos);
    CHECK(tab.find("WantLobby(1, NowMs());") != std::string::npos);   // (F6: the Lobby tab's Players page; native-tabs P3 L6: kept until our tabs show)
    CHECK(tab.find("View::k") == std::string::npos);   // (G3b: the old views are gone, one home per thing)
}

TEST_CASE("hookshot: the bridge's menu pages open where a player has them: F1's rule (C #145, f9f3b9c26 gate)") {
    // host170's `menu main` and test_menu_pages' `menu open PAGE` in free play wanted Longshot's co-op tab, which
    // Longshot's menu does not carry then (LongshotTabs 0) and whose want it drops (vk_menu.cpp coop_want < coop_tabs):
    // the page never came. Every page word now goes by OnF1: free play = the - menu's Multiplayer tab on that view.
    const std::string pause = ReadFile(kRepo / "hookshot" / "src" / "coop_pause.cpp");
    CHECK(pause.find("CoopMenuTabsRule::OnF1(now) == CoopMenuTabsRule::F1::kMinusMenu && "
                     "CoopPauseTab::OpenMultiplayerOn(page)") != std::string::npos);
    const std::size_t at = pause.find("bool TestMenu(const std::string& page) {");
    REQUIRE(at != std::string::npos);
    const std::size_t end = pause.find("    if (page == \"close\") {", at);
    REQUIRE(end != std::string::npos);
    const std::string body = pause.substr(at, end - at);
    CHECK(body.find("OpenAsPlayer(CoopPauseMenu::Page::kMain);") != std::string::npos);
    CHECK(body.find("OpenAsPlayer(CoopPauseMenu::Page::kCustomize);") != std::string::npos);
    CHECK(body.find("OpenAsPlayer(at);") != std::string::npos);
    CHECK(body.find(" Open(") == std::string::npos);   // (no page word goes to Longshot's tab past the rule)
    const std::string tab = ReadFile(kRepo / "hookshot" / "src" / "coop_pause_tab_module.cpp");
    CHECK(tab.find("g_tree_go = static_cast<int>(go);") != std::string::npos);   // (every page word: the tree's page, G3b)
}

TEST_CASE("hookshot: party-hud-crash-c126: the map page and the pause tab call into no screen that is not live") {
    // review-c123-5: CoopMapPage::Frame looked in other screens' layouts with the game's FindPane during a load
    // (Search, SearchStatus, the anew walk): it stops at CoopNativeUi::SceneLoading before any of it. The pause tab's
    // strip update calls into the pages' kept layout: only while that screen is live (CoopNativeUi::ScreenLive). Its
    // own screen's update is NOT gated on the load flag (party-hud-crash-c126-4: Sequence_IsLoadingBanc is on through
    // the whole title, where Character Select's Customize screen runs in SnailScreen).
    const std::string page = ReadFile(kRepo / "hookshot" / "src" / "coop_map_page.cpp");
    const std::size_t frame = page.find("void Frame(void* ctx, const HosCoopApi* api) {");
    REQUIRE(frame != std::string::npos);
    const std::size_t gate = page.find("if (CoopNativeUi::PlayUiDown()) {", frame);   // (c126-6: a load or the title)
    REQUIRE(gate != std::string::npos);
    CHECK(gate < page.find("SearchStatus(ctx, api, *menu);", frame));
    CHECK(gate < page.find("Search(ctx, api, menu->hud_screen, \"HUD\");", frame));
    CHECK(gate < page.find("Search(ctx, api, menu->panel_screen, \"panel's\");", frame));
    CHECK(page.find("ForgetStatus();", gate) < page.find("const auto menu = MenuState();", gate));
    CHECK(page.find("g_hud_at = {}, g_panel_at = {};", gate) != std::string::npos);
    // party-hud-crash-c126-6: patch 0018's HUD and panel screens are looked in only while they run (a freed one at the
    // title had its layout word changed: the anew walk called FindPane into it), and the frame site sets the title.
    // GitHub #340 (issue-340-0121): and only while each still is its class (patch 0018 knows a screen by its address:
    // another screen made there ran as 'the HUD'); draw_test pins HudSearchDue/PanelSearchDue's cases.
    CHECK(page.find("if (HudSearchDue(g_hud_at, *menu, main, now, Read64)) {", frame) != std::string::npos);
    CHECK(page.find("if (PanelSearchDue(g_panel_at, *menu, main, now, Read64)) {", frame) != std::string::npos);
    const std::string page_h = ReadFile(kRepo / "hookshot" / "src" / "coop_map_page.h");
    CHECK(page_h.find("return SearchDue(at, menu.hud_screen, menu.HudRuns(), main + kHudVtable, now_ms, read);") !=
          std::string::npos);
    CHECK(page_h.find("return SearchDue(at, menu.panel_screen, menu.Runs(menu.panel_screen), main + kPanelVtable, "
                      "now_ms, read);") != std::string::npos);
    CHECK(page.find("if (g_status_screen.load() != 0 || !menu.HudRuns() || menu.screen_count == 0) {") !=
          std::string::npos);
    const std::string site = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t loading = site.find("CoopNativeUi::SetSceneLoading(loading);");
    REQUIRE(loading != std::string::npos);
    const std::size_t title = site.find("CoopNativeUi::SetTitleUp(title);", loading);
    REQUIRE(title != std::string::npos);
    CHECK(title < site.find("CoopNativeUi::SetRunningScreens(std::move(running), hud_runs);", loading));
    CHECK(title < site.find("RunFlagSetters(ctx);", loading));
    const std::string tab = ReadFile(kRepo / "hookshot" / "src" / "coop_pause_tab_module.cpp");
    const std::size_t on = tab.find("void OnScreen(void* ctx, std::uint64_t screen) noexcept {");
    REQUIRE(on != std::string::npos);
    const std::size_t next = tab.find("\n}\n", on);   // (OnScreen's end)
    REQUIRE(next != std::string::npos);
    const std::string body = tab.substr(on, next - on);
    CHECK(body.find("if (CoopNativeUi::SceneLoading()) return;") == std::string::npos);
}

TEST_CASE("hookshot: chartab-0121: Character Select's Customize keys get their texts from the module before they count as shown") {
    // Owner, v0.12.0: the Characters tab's Customize screen showed neither the page key nor the exact-hue key. The
    // kit's copies of PaGuideKey_00 are not given their "<part>-<pane>" labels by the game (as the - tabs' copies,
    // which ApplyMinus sets), so SnailKeysLookUp sets each pane's text and shows the keys only when all took it.
    const std::string tab = ReadFile(kRepo / "hookshot" / "src" / "coop_pause_tab_module.cpp");
    const std::size_t at = tab.find("void SnailKeysLookUp(void* ctx, std::uint64_t layout) {");
    REQUIRE(at != std::string::npos);
    const std::size_t end = tab.find("\n}\n", at);
    REQUIRE(end != std::string::npos);
    const std::string body = tab.substr(at, end - at);
    CHECK(body.find("for (const char* key : CoopSnailCustom::kKeyParts)") != std::string::npos);
    CHECK(body.find("for (const char* pane : CoopSnailCustom::kKeyPanes)") != std::string::npos);
    CHECK(body.find("SetTextCount(ctx, layout, path, \"LayoutMsg/CharacterCustomize_00\", label)") != std::string::npos);
    CHECK(body.find("texts = n.value_or(0) != 0;") != std::string::npos);
    CHECK(body.find("g_snail.SetKeysShown(CoopSnailCustom::KeysShownFrom(") != std::string::npos);
    // (the 0.12.0 line, which took the parts alone for shown keys, is gone)
    CHECK(body.find("g_snail.SetKeysShown(g_snail_key_page != 0 && g_snail_key_mix != 0);") == std::string::npos);
    CHECK(body.find("if (!texts) g_snail_key_page = g_snail_key_mix = 0;") != std::string::npos);
}

TEST_CASE("hookshot: fix-local-controller-fov: local co-op keeps each player's own Field of view (row 325 undone)") {
    // (owner 0.14.0 rc1, 2026-12-08: "make the default fov on local play be normal". The kit gave every game it started
    // HOS_FOV_DEFAULT=150 and, on Longshot 4, LONGSHOT_SET system/fov:field_of_view=150; the page's game 1 asked for
    // the same through setting_set's "field_of_view_default". None of them now: each game has its player's own.)
    const std::string kit = ReadFile(kRepo / "tools" / "release" / "kit" / "scripts" / "local-coop.ps1");
    const std::string head = ReadFile(kRepo / "hookshot" / "src" / "coop_local_start.h");
    const std::string pause = ReadFile(kRepo / "hookshot" / "src" / "coop_pause.cpp");
    CHECK(kit.find("KitLocalFov") == std::string::npos);
    CHECK(kit.find("$env:HOS_FOV_DEFAULT =") == std::string::npos);
    CHECK(kit.find("system/fov:field_of_view=") == std::string::npos);
    CHECK(kit.find("'HOS_FOV_DEFAULT'") != std::string::npos);   // (still put back: no game inherits one)
    CHECK(head.find("kLocalFov") == std::string::npos);
    CHECK(head.find("kFovDefaultKey") == std::string::npos);
    CHECK(pause.find("field_of_view_default") == std::string::npos);
    CHECK(pause.find("kFovDefaultKey") == std::string::npos);
}

TEST_CASE("hookshot: map-icons-255-4: the bridge's map change warps run with no session (the --solo boot)") {
    // test_map_turn_probe SETUP-FAIL 2026-11-28 00:08: 'warp InsideTheDekuTree Entrance' in a --solo boot timed out
    // (57 s, no 'coop: teleport: map change' line): MapChange only stores the ask, CoopTeleport::Frame carries it
    // out, and only the session's frame called Frame. The solo frame now calls it while one is under way.
    const std::string hook = ReadFile(kRepo / "lichii" / "hook" / "coop_hook.cpp");
    const auto off = hook.find("void LocalFrameOff(Core::System& system, bool writes) {");
    REQUIRE(off != std::string::npos);
    const auto off_end = hook.find("\n}\n", off);
    REQUIRE(off_end != std::string::npos);
    const std::string solo = hook.substr(off, off_end - off);
    const auto wants = solo.find("if (CoopTeleport::WantsSoloFrame()) {");
    REQUIRE(wants != std::string::npos);
    CHECK(solo.find("CoopTeleport::Frame(system, base, full ? full : reader.read(), nullptr);", wants) !=
          std::string::npos);
    CHECK(wants > solo.find("if (!writes) {"));   // (a code mod's read-only frame writes nothing: no warp)
    CHECK(wants < solo.find("if (!step.Publish(CoopLocalGame::HasSeats())) return;"));  // (before the early return)
    const auto solo_case = hook.find("case CoopSessionEnd::Path::solo:");
    REQUIRE(solo_case != std::string::npos);
    CHECK(hook.find("LocalFrameOff(system, true);", solo_case) < hook.find("case CoopSessionEnd::Path::read_only:"));
    // Every warp the bridge sends by the map change event (an entrance, a boss stage, the other age) goes through
    // MapChange's want_map, which WantsSoloFrame reads, with the window and the starter Frame keeps after it.
    const std::string tp = ReadFile(kRepo / "lichii" / "hook" / "coop_teleport_game.cpp");
    const auto at = tp.find("bool WantsSoloFrame() {");
    REQUIRE(at != std::string::npos);
    const std::string body = tp.substr(at, tp.find("\n}\n", at) - at);
    for (const char* part : {"g.starter.active()", "g.trip.phase() != Trip::Phase::idle", "if (g.want_map) return true;",
                             "g.events_open || g.underway || g.entrance_until_us != 0"}) {
        CHECK(body.find(part) != std::string::npos);
    }
    const std::string bridge = ReadFile(kRepo / "hookshot" / "src" / "coop_playtest.cpp");
    CHECK(bridge.find("if (!CoopTeleport::MapChange(r.scene, r.entrance)) {") != std::string::npos);
}

TEST_CASE("hookshot: chat-box-340 (B #185): the unread notice counts only the lines H shows again") {
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("const std::size_t shown = std::min<std::size_t>(g_native.missed, kReplay);") != std::string::npos);
    CHECK(module.find("const std::string n = std::to_string(g_native.missed);") == std::string::npos);
    const std::string ui = ReadFile(kRepo / "hookshot" / "src" / "coop_native_ui.cpp");
    CHECK(ui.find("if (unshown > lines.size()) dropped_") == std::string::npos);   // (H's replay adds no count)
}

TEST_CASE("hookshot: patch 0078 (row 509): the seat Links' header is the module's, the export is there") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0078-coop-player-pos.patch");
    CHECK(NewFile(patch, "host/hos_coop_seat_links.h") ==
          ReadFile(kRepo / "hookshot" / "src" / "hos_coop_seat_links.h"));
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT const uint64_t* hos_coop_seat_links(void) {") != std::string::npos);
    CHECK(module.find("if (std::string_view(name) == \"OutOfNoEscapeArea\") SayNoEscapeAsk(x[0] != 0);") !=
          std::string::npos);
}

TEST_CASE("hookshot: patch 0089 (copy context): the header is the module's, the wraps, the filter and one test home") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0089-coop-copy-context.patch");
    CHECK(NewFile(patch, "host/hos_coop_copy_ctx.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_copy_ctx.h"));
    const std::string rows = NewFile(patch, "nx2/coop_copy_ctx.py");
    // The actor update pair and the 16 setters (words checked at kit build): 18 rows, 4 ids.
    for (const char* row : {"(UPDATE, 0x2c1d740,", "(UPDATE, 0x2c1fab0,", "(SET_W3, 0x608a10,", "(SET_W3, 0x608850,",
                            "(SET_W3, 0xd5e860,", "(SET_W2, 0x44c5d0,", "(SET_W2, 0x163b70,", "(SET_W1, 0xba6f80,"})
        CHECK(rows.find(row) != std::string::npos);
    std::size_t n = 0;
    for (std::size_t at = rows.find("\n    (SET_W"); at != std::string::npos; at = rows.find("\n    (SET_W", at + 1)) ++n;
    CHECK(n == 16);
    CHECK(rows.find("UPDATE = 49") != std::string::npos);
    CHECK(rows.find("SET_W1 = 52") != std::string::npos);
    // host/coop_world.c sends ids 49-52 to the filter before the module; the filter calls the module only for another
    // player's update (and setters only while a note is open).
    CHECK(patch.find("+    if (id >= HOS_COOP_WRAP_COPY_UPDATE && id <= HOS_COOP_WRAP_SAVE_SET_W1) return "
                     "hos_coop_copy_ctx_wrap(id, phase, c);") != std::string::npos);
    CHECK(patch.find("+            if (k) m->enter(k, c->x[0], c, c->x[31]);") != std::string::npos);
    CHECK(patch.find("+    if (phase == 0 && __atomic_load_n(&m->open, __ATOMIC_RELAXED)) m->write(id, c->x, c);") !=
          std::string::npos);
    // One test home: 0078 / 0080 / 0085's texts call hos_coop_other_site, their inline copies of the test are gone.
    for (const char* file : {"nx2/coop_player_pos.py", "nx2/coop_player_slot.py", "nx2/coop_player_status.py"}) {
        const std::size_t at = patch.find(std::string("diff --git a/") + file + " ");
        REQUIRE(at != std::string::npos);
        const std::size_t end = patch.find("diff --git", at + 1);
        const std::string hunk = patch.substr(at, end == std::string::npos ? std::string::npos : end - at);
        const bool calls_site = hunk.find("+            \"{ extern unsigned hos_coop_other_site(") != std::string::npos ||
                                hunk.find("+    return (\"extern unsigned hos_coop_other_site(") != std::string::npos;
        CHECK(calls_site);
        CHECK(hunk.find("\n-") != std::string::npos);
        CHECK(hunk.find("\n+") != std::string::npos);
        std::size_t inline_test = 0;   // (added lines that still test the lists inline)
        for (std::size_t p = hunk.find("\n+"); p != std::string::npos; p = hunk.find("\n+", p + 1)) {
            const std::string line = hunk.substr(p, hunk.find('\n', p + 1) - p);
            if (line.find("hos_coop_native_copy(coop_t)") != std::string::npos) ++inline_test;
        }
        CHECK(inline_test == 0);
    }
    CHECK(patch.find("+unsigned hos_coop_other_kind(uint64_t actor) {") != std::string::npos);
    CHECK(patch.find("+SITE_FIRST = 4") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT const HosCoopCopyCtx* hos_coop_copy_ctx(void) {") != std::string::npos);
    CHECK(module.find("        SetBossNative();\n        SetCopyCtx();\n") != std::string::npos);
    CHECK(module.find("Env(\"LICHII_COOP_COPY_CTX\")") != std::string::npos);
}

TEST_CASE("hookshot: patch 0092 (copy feel, count only): the header is the module's, three rows, the same filter") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0092-coop-copy-feel-count.patch");
    CHECK(NewFile(patch, "host/hos_coop_copy_feel.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_copy_feel.h"));
    const std::string rows = NewFile(patch, "nx2/coop_copy_feel.py");
    for (const char* row : {"(FEEL_RUMBLE, 0xa44760,", "(FEEL_SHAKE, 0x2b8d190,", "(FEEL_NOTICE, 0x4b4180,",
                            "FEEL_RUMBLE = 53", "FEEL_SHAKE = 54", "FEEL_NOTICE = 55"})
        CHECK(rows.find(row) != std::string::npos);
    // host/coop_world.c sends ids 53-55 to 0089's filter (the module only while a note is open), nothing else.
    CHECK(patch.find("+    if (id >= HOS_COOP_WRAP_FEEL_FIRST && id <= HOS_COOP_WRAP_FEEL_LAST) return "
                     "hos_coop_copy_ctx_wrap(id, phase, c);") != std::string::npos);
    CHECK(patch.find("+    coop_copy_feel.install(lifter, img, build_id)") != std::string::npos);
    CHECK(patch.find("diff --git a/host/coop_native_guard.c") == std::string::npos);   // (0089's filter, unchanged)
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("if (CoopCopyFeel::RowOf(id)) {") != std::string::npos);
    CHECK(module.find("WrapIn(HOS_COOP_WRAP_FEEL_RUMBLE)") != std::string::npos);
}

TEST_CASE("hookshot: patch 0095 (horse guard): the header is the module's, three rows, the module refuses only copies") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0095-coop-horse-guard.patch");
    CHECK(NewFile(patch, "host/hos_coop_horse_guard.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_horse_guard.h"));
    const std::string rows = NewFile(patch, "nx2/coop_horse_guard.py");
    for (const char* row : {"(HORSE_LAST_RIDDEN, 0x329f0c0, (0xd503237f,", "(HORSE_COPY_OWNED, 0x329d500, (0xb4000ea1,",
                            "(HORSE_REGISTER, 0x2e3d170, (0xd503237f,", "HORSE_LAST_RIDDEN = 56", "HORSE_COPY_OWNED = 57",
                            "HORSE_REGISTER = 58"})
        CHECK(rows.find(row) != std::string::npos);
    CHECK(patch.find("+    coop_horse_guard.install(lifter, img, build_id)") != std::string::npos);
    CHECK(patch.find("diff --git a/host/coop_world.c") == std::string::npos);   // (straight to the module's hos_coop_wrap)
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("if (id >= HOS_COOP_WRAP_HORSE_FIRST && id <= HOS_COOP_WRAP_HORSE_LAST) {") != std::string::npos);
    CHECK(module.find("if (horse == 0 || !CoopRide::IsCopyHorse(horse)) return 0;") != std::string::npos);
}

TEST_CASE("hookshot: patch-v4 0069 (horse guard, v3 0095 on v4): three wrap sites 56-58, the module's ids, the mask bits") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches-v4" / "0069-coop-v4-horse-guard.patch");
    const std::string ids = ReadFile(kRepo / "hookshot" / "src" / "hos_coop_horse_guard.h");
    CHECK(ids.find("HOS_COOP_WRAP_HORSE_LAST_RIDDEN 56u") != std::string::npos);
    CHECK(ids.find("HOS_COOP_WRAP_HORSE_COPY_OWNED 57u") != std::string::npos);
    CHECK(ids.find("HOS_COOP_WRAP_HORSE_REGISTER 58u") != std::string::npos);
    for (const char* row : {"name = \"coop.wrap.horseLastRidden\"", "wrapper = \"hos_coop_wrap_56\"", "f_832bf0c0",
                            "name = \"coop.wrap.horseCopyOwned\"", "wrapper = \"hos_coop_wrap_57\"", "f_832bd500",
                            "name = \"coop.wrap.horseRegister\"", "wrapper = \"hos_coop_wrap_58\"", "f_82e5d170",
                            "+coop.wrap.horseLastRidden\tcore", "+coop.wrap.horseCopyOwned\tcore",
                            "+coop.wrap.horseRegister\tcore", "+COOP_WRAPPER(56) COOP_WRAPPER(57) COOP_WRAPPER(58)",
                            "COOP_BITS(56, 58)"})
        CHECK(patch.find(row) != std::string::npos);
    // (three words inside each function, at signature_offset 0x1c / 0x14 / 0x34; the v3 table checks its entry words)
    CHECK(patch.find("signature = \"b9401828 b940b269 6b09011f\"") != std::string::npos);
    CHECK(patch.find("signature = \"a90e4ff4 910303fd f9413828\"") != std::string::npos);
    CHECK(patch.find("signature = \"aa0003f3 910023e1 910043e2\"") != std::string::npos);
    // (the module answers all three through its one hos_coop_wrap, as v3's 0095)
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("if (id >= HOS_COOP_WRAP_HORSE_FIRST && id <= HOS_COOP_WRAP_HORSE_LAST) {") != std::string::npos);
}

TEST_CASE("hookshot: patch-v4 0076 (boss hands, v3 0099 on v4): two wrap sites 60-61, the module's ids, the mask bits") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches-v4" / "0076-coop-v4-boss-hands-wrap.patch");
    const std::string ids = ReadFile(kRepo / "hookshot" / "src" / "hos_coop_boss_hands.h");
    CHECK(ids.find("HOS_COOP_WRAP_BOSS_HAND 60u") != std::string::npos);
    CHECK(ids.find("HOS_COOP_WRAP_BOSS_BODY 61u") != std::string::npos);
    for (const char* row : {"name = \"coop.wrap.bossHand\"", "wrapper = \"hos_coop_wrap_60\"", "f_8266ecb0",
                            "name = \"coop.wrap.bossBody\"", "wrapper = \"hos_coop_wrap_61\"", "f_82670550",
                            "+coop.wrap.bossHand\tcore", "+coop.wrap.bossBody\tcore",
                            "+COOP_WRAPPER(60) COOP_WRAPPER(61)", "COOP_BITS(60, 61)"})
        CHECK(patch.find(row) != std::string::npos);
    // (main+0x264ecb0 / main+0x2650550 = f_8266ecb0 / f_82670550; three words inside each, at 0x14 / 0x18, no relative
    // words; v3 0099's table checks the entry words)
    CHECK(patch.find("signature_offset = 0x14\n+signature = \"910183fd aa0003f4 91010000\"") != std::string::npos);
    CHECK(patch.find("signature_offset = 0x18\n+signature = \"9101c3fd aa0003f4 91010000\"") != std::string::npos);
    const std::string v3 = ReadFile(kRepo / "hookshot" / "patches" / "0099-coop-boss-hands-wrap.patch");
    CHECK(v3.find("(60, 0x264ecb0,") != std::string::npos);
    CHECK(v3.find("(61, 0x2650550,") != std::string::npos);
    // The module answers both through its one hos_coop_wrap, as v3's 0099, and makes the hands a player each only
    // when the exe's hello carries both bits (a kit without them keeps the body's owner for the hands).
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("if ((id == HOS_COOP_WRAP_BOSS_HAND || id == HOS_COOP_WRAP_BOSS_BODY) && phase == 0) {") !=
          std::string::npos);
    CHECK(module.find("const bool hand_wraps = WrapIn(HOS_COOP_WRAP_BOSS_HAND) && WrapIn(HOS_COOP_WRAP_BOSS_BODY);") !=
          std::string::npos);
    CHECK(module.find("CoopObjects::SetBongoHandWraps(hand_wraps);") != std::string::npos);
}

TEST_CASE("hookshot: patch 0096 (copy feel refuse): 0089's filter skips a feel request the module refused, never a setter") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0096-coop-copy-feel-refuse.patch");
    CHECK(patch.find("diff --git a/host/coop_native_guard.c") != std::string::npos);
    CHECK(patch.find("+#include \"hos_coop_copy_feel.h\"") != std::string::npos);
    CHECK(patch.find("+        if (id >= HOS_COOP_WRAP_FEEL_FIRST && id <= HOS_COOP_WRAP_FEEL_LAST) return r == 1;") !=
          std::string::npos);
    CHECK(patch.find("diff --git a/nx2/") == std::string::npos);   // (no new wrap, no lift change)
    CHECK(patch.find("coop-fetch@localhost") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("            return skip ? 1 : 0;\n") != std::string::npos);
    // The answers the module puts in x0 (x1) are the ones the header names for each function.
    const std::string feel = ReadFile(kRepo / "hookshot" / "src" / "hos_coop_copy_feel.h");
    CHECK(feel.find("0:0 when rumble is off (main+0xa448f8)") != std::string::npos);
    CHECK(feel.find("-1 for no shake (main+0x2b8d354)") != std::string::npos);
}

TEST_CASE("pack guards phase 2: the Director clears the room write of a seat's Link only, a copy's pack has it off") {
    const std::string director = ReadFile(kRepo / "lichii" / "hook" / "coop_puppet.cpp");
    const std::size_t seat = director.find("} else if (slot.native && CoopNativeGuard::IsSeatNumber(slot.number)) {");
    REQUIRE(seat != std::string::npos);
    const std::size_t first = director.find("clear_sets_room(table, local_table);");
    REQUIRE(first != std::string::npos);
    CHECK(first > seat);   // (no call in the remote copy's branch above it)
    CHECK(director.find("clear_sets_room(table, local_table);", first + 1) == std::string::npos);
    const std::string pack = ReadFile(kRepo / "tools" / "puppet_pack" / "native_copy.py");
    CHECK(pack.find("VOLUME_STATS_OFF = (\"IsSetDungeonRoomID\",)") != std::string::npos);
}

TEST_CASE("hookshot: patch-v4 0030 (row 521 seat case): the seat bodies' header is the module's, the export and the five areas are there") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches-v4" / "0030-coop-v4-area-own-link.patch");
    CHECK(NewFile(patch, "host/hos_coop_seat_bodies.h") ==
          ReadFile(kRepo / "hookshot" / "src" / "hos_coop_seat_bodies.h"));
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT const uint64_t* hos_coop_seat_bodies(void) {") != std::string::npos);
    // The site: main+0x830988 in f_808507c0 (the query's execute), the 8 words 0x830978-0x830994 (unique in main).
    CHECK(patch.find("signature = \"f940a808 f9401a69 b9400908 927ef529 b9400129 12001508 6b09011f 540000a1\"") !=
          std::string::npos);
    CHECK(patch.find("offset = 0x1c8\n") != std::string::npos);
    CHECK(patch.find("builds.e0f3ccfa = { fn = \"f_808507c0\" }") != std::string::npos);
    // Only the five map/room/save areas; never an exit's, a camera's or AreaCanCallPierre.
    for (const char* area : {"\"LocationArea\"", "\"LocationArea_LonLonRanch\"", "\"DungeonRoomArea\"",
                             "\"TemporarySaveArea\"", "\"ForbidSetWarpPointArea\""}) {
        CHECK_MESSAGE(patch.find(area) != std::string::npos, area);
    }
    CHECK(patch.find("\"AreaCanCallPierre\"") == std::string::npos);
    CHECK(patch.find("c->x[9] = 0xffffffffu;") != std::string::npos);
}

TEST_CASE("hookshot: the native guard (patch 0053, row 11 G1) guards the five Player-component contact loads with the module's copy list") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0053-coop-native-guard.patch");
    CHECK(NewFile(patch, "host/hos_coop_native_guard.h") ==
          ReadFile(kRepo / "hookshot" / "src" / "hos_coop_native_guard.h"));
    const std::string py = NewFile(patch, "nx2/coop_native_guard.py");
    // The sites (dump/main.plain of e0f3ccfa: the load, its register, the word before it), as the header lists them.
    for (const char* row : {"(0x2aad4d4, 0xf941ad08, 8, 0xb4000748,", "(0x2a0be38, 0xf941ad08, 8, 0xb4000088,",
                            "(0x2a2c054, 0xf941ad08, 8, 0xb4000088,", "(0x2ac967c, 0xf941ad08, 8, 0xf9413908,",
                            "(0x2ae9cfc, 0xf941ad09, 9, 0xf9413908,"}) {
        CHECK_MESSAGE(py.find(row) != std::string::npos, row);
    }
    CHECK(py.find("lifter.unless[MAIN + off] = text(off, rt, query)") != std::string::npos);
    CHECK(py.find("if MAIN + off in lifter.unless:") != std::string::npos);  // never over another guard
    CHECK(py.find("if build_id != BUILD_ID:") != std::string::npos);
    // Each load word is `ldr x<rt>, [x8, #0x358]` (base x8, imm12 0x358 / 8).
    for (const std::uint32_t rt : {8u, 9u}) {
        const std::uint32_t word = 0xf9400000u | ((0x358u / 8u) << 10) | (8u << 5) | rt;
        CHECK(word == (rt == 8 ? 0xf941ad08u : 0xf941ad09u));
    }
    const std::string c = NewFile(patch, "host/coop_native_guard.c");
    CHECK(c.find("if (!hos_coop_world_on()) return NULL;") != std::string::npos);  // a refused module is unloaded
    CHECK(c.find("\"hos_coop_native_copies\"") != std::string::npos);
    CHECK(c.find("i < HOS_COOP_NATIVE_GUARD_SLOTS") != std::string::npos);
    CHECK(patch.find("+int hos_coop_world_on(void) { return find(); }") != std::string::npos);
    CHECK(patch.find("+    import coop_native_guard") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT const uint64_t* hos_coop_native_copies(void) {") != std::string::npos);
    CHECK(module.find("return CoopNativeGuard::Words();") != std::string::npos);
}

TEST_CASE("hookshot: design-pause-run phase 1: every path that makes WorldRuns false shows the backdrop's picture again") {
    const std::string src = ReadFile(kRepo / "hookshot" / "src" / "coop_pause_world_module.cpp");
    const std::size_t follow = src.find("void Follow(void* ctx, bool runs, MenuKind kind) {");
    REQUIRE(follow != std::string::npos);
    const std::size_t follow_end = src.find("\n}\n", follow);
    REQUIRE(follow_end != std::string::npos);
    const std::string body = src.substr(follow, follow_end - follow);
    // Follow sets WorldRuns and makes the picture follow it in the same update, also on its own fallback.
    CHECK(body.find("g_world_runs.store(runs);") != std::string::npos);
    CHECK(body.find("Picture(ctx, runs, kind, why)") != std::string::npos);
    CHECK(body.find("g_world_runs.store(false);\n        std::string ignored;\n        Picture(ctx, false, kind, ignored);") !=
          std::string::npos);
    // Outside Follow, g_world_runs is stored only in OnScreen's last-resort catch, after Follow(ctx, false, ...) threw.
    std::size_t outside = 0;
    for (std::size_t at = src.find("g_world_runs.store("); at != std::string::npos;
         at = src.find("g_world_runs.store(", at + 1)) {
        if (at > follow && at < follow_end) continue;
        ++outside;
        const std::size_t tried = src.rfind("Follow(ctx, false, menu);", at);
        CHECK(tried != std::string::npos);
        CHECK(src.substr(tried, at - tried).find("} catch (...) {") != std::string::npos);
    }
    CHECK(outside == 1);
    // OnScreen: kIdle, kFallback, a failed release and the catch each Follow(false); the normal end Follows WorldRuns.
    const std::size_t on = src.find("void OnScreen(void* ctx, MenuKind (*kind_now)()) noexcept {");
    REQUIRE(on != std::string::npos);
    const std::string on_body = src.substr(on, src.find("\nbool WorldRuns() noexcept", on) - on);
    std::size_t drops = 0;
    for (std::size_t at = on_body.find("Follow(ctx, false, menu);"); at != std::string::npos;
         at = on_body.find("Follow(ctx, false, menu);", at + 1)) {
        ++drops;
    }
    CHECK(drops == 4);
    CHECK(on_body.find("Follow(ctx, menu_up && g_let_go && WorldFree(s), menu);") != std::string::npos);
    // The gate (design-pause-run Changes 2026-12-03): the plan and the release both take it; the tail follows menu_up.
    CHECK(on_body.find("const bool tail = InTail(g_last_menu_us, now_us);") != std::string::npos);
    CHECK(on_body.find("const MenuGate gate = GateFor(menu, tail, g_event_menu);") != std::string::npos);
    // fix-emerald-menu-stuck-0141: the event's menu latch, read inside the turn before the gate
    CHECK(on_body.find("EventMenuNow(g_event_menu, menu, tail, menu_up && EventSessionNow())") != std::string::npos);
    CHECK(on_body.find("PlanFor(in_force, CanCall(), g_failed, s, gate)") != std::string::npos);
    CHECK(on_body.find("const Hold* held = Releasable(s, gate);") != std::string::npos);
    CHECK(on_body.find("MenuHeld(") == std::string::npos);
    // The picture: the layer only when it reads hidden, under its own mutex; panes only as found.
    CHECK(src.find("if (before == 1) return true;") != std::string::npos);
    CHECK(src.find("return false;   // (never hide a pane we did not find)") != std::string::npos);
    // The call site passes which menu is in front.
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("CoopPauseWorld::OnScreen(ctx, +[]() -> CoopPauseWorld::MenuKind {") != std::string::npos);
    // design-pause-run-v2 phase 1a: the ocarina's notes screen is a menu kind at the same call site.
    CHECK(module.find(": ocarina ? CoopPauseWorld::MenuKind::kOcarina") != std::string::npos);
    CHECK(module.find("CoopPauseWorld::OcarinaOpen(menu_state->screens.data(), menu_state->screen_count)") !=
          std::string::npos);
    // carry-rca-rc13 on p1c: both input-off wraps (kWrapInputOff, the pad read) read OurInputOff, which keeps our
    // Link's input on under the ocarina's notes; none reads WorldRuns directly.
    CHECK(module.find("CoopPauseWorld::WorldRuns()") == std::string::npos);
    std::size_t input_reads = 0;
    for (std::size_t at = module.find("CoopPauseWorld::OurInputOff()"); at != std::string::npos;
         at = module.find("CoopPauseWorld::OurInputOff()", at + 1)) {
        ++input_reads;
    }
    // design-carry-free-actions P1: the third read is HeldFreeHere (held free never under a menu over a running world).
    CHECK(input_reads == 3);
    CHECK(module.find("return CoopLiftPlayerGame::HeldFree() && !CoopPauseWorld::OurInputOff();") != std::string::npos);
    CHECK(src.find("return InputOff(WorldRuns(), g_runs_kind.load(std::memory_order_relaxed), picture_live) || forms_live;") !=
          std::string::npos);
    // design-pause-run phase 2: the forms swap strip is the last kind at the call site; it lets nothing go (menu_up is
    // MenuLetsGo) and FormsInputOff is set in Follow, the one place every path of OnScreen passes.
    CHECK(module.find(": forms   ? CoopPauseWorld::MenuKind::kForms") != std::string::npos);
    CHECK(module.find("const bool forms = CoopEnemyFormsGame::StripOpen();") != std::string::npos);
    CHECK(on_body.find("const bool menu_up = MenuLetsGo(menu);") != std::string::npos);
    CHECK(src.find("g_forms_live.store(FormsInputOff(kind, g_free));") != std::string::npos);
    // design-pause-live-world C2 / review B2: the "row hidden by us" bit comes from the atomic, never g_hidden.
    CHECK(src.find("const bool picture_live = g_hidden_state.load(std::memory_order_relaxed) != 0 &&") != std::string::npos);
    // C5: per update no game call; the lookup only for screens allowed now, never under a held world.
    CHECK(src.find("now = ReadScreens(g_cache, game, UiMgr(), NowUs(), may_live ? all : ScreensOf(g_hidden));") !=
          std::string::npos);
    CHECK(src.find("FindBackdropPane") == std::string::npos);
    // G5: a line per open, capped; no once-a-session gate.
    CHECK(src.find("g_said_kinds") == std::string::npos);
    CHECK(src.find("inline constexpr unsigned kOpenLines = 200;") != std::string::npos);
    // Phase 2: a held row the game shows again is hidden again and said (the check of the read: the fills' visible bit
    // is ours), and the + menu's page changes are said with what we hold hidden; a menu's own screen has no lone line.
    CHECK(src.find(": the game showed it again: hidden again (said once a session)") != std::string::npos);
    CHECK(src.find("SayLine(std::string(\"coop: pause world: menu page change\") + PlusLook(ctx)") != std::string::npos);
    CHECK(src.find("kPictureScreens[s].with != MenuKind::kNone) continue;") != std::string::npos);
}

TEST_CASE("hookshot: the heart gauge intake (patch 0074, design-fix-496 G1) is two world events at three sites, the module hands in the form's pair") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0074-coop-gauge-intake.patch");
    CHECK(NewFile(patch, "host/hos_coop_gauge_intake.h") ==
          ReadFile(kRepo / "hookshot" / "src" / "hos_coop_gauge_intake.h"));
    const std::string lift = NewFile(patch, "nx2/coop_gauge_lift.py");
    REQUIRE(!lift.empty());
    CHECK(HOS_COOP_WORLD_GAUGE_INTAKE == 17);  // 16 is the node start (0029)
    CHECK(HOS_COOP_WORLD_GAUGE_INTAKE != HOS_COOP_WORLD_NODE_START);
    CHECK(HOS_COOP_WORLD_GAUGE_INTAKE >= HOS_COOP_WORLD_NEXT_FIRST);
    CHECK(HOS_COOP_WORLD_GAUGE_INTAKE <= HOS_COOP_WORLD_NEXT_LAST);
    CHECK(HOS_COOP_WORLD_GAUGE_REFRESH_INTAKE == 18);
    CHECK(HOS_COOP_WORLD_GAUGE_REFRESH_INTAKE <= HOS_COOP_WORLD_NEXT_LAST);
    CHECK(lift.find("CALL = \"hos_coop_world_event(%du, (uint64_t)(uintptr_t)&coop_life, (uint64_t)(uintptr_t)&coop_max); \"") !=
          std::string::npos);
    char use[32];
    std::snprintf(use, sizeof use, "EVENT + CALL %% %u +", HOS_COOP_WORLD_GAUGE_INTAKE);  // site 1, the update
    CHECK(lift.find(use) != std::string::npos);
    std::snprintf(use, sizeof use, "EVENT + CALL %% %u +", HOS_COOP_WORLD_GAUGE_REFRESH_INTAKE);  // the refresh sites
    CHECK(lift.find(use) != std::string::npos);
    // The sites and their words, from dump/main.plain (text at file offset 0x100). The update: w8 = Life, w9 = MaxLife
    // at the merge point; the refresh: [x29+28] / [x29+24] after both reads returned 1.
    CHECK(lift.find("UPDATE, REFRESH, REFILL = 0x17dfdc, 0x33bc168, 0x33bc1a0") != std::string::npos);
    CHECK(lift.find("(0x17dfdc, 0x794f026a),") != std::string::npos);    // ldrh w10, [x19, #0x780]
    CHECK(lift.find("(0x17dfe8, 0x6b08017f),") != std::string::npos);    // cmp w11, w8
    CHECK(lift.find("(0x17e380, 0xb9075e69),") != std::string::npos);    // str w9, [x19, #0x75c]
    CHECK(lift.find("(0x33bc160, 0x36000320),") != std::string::npos);   // tbz w0, #0: the 2nd read failed
    CHECK(lift.find("(0x33bc168, 0x9138a2b5),") != std::string::npos);   // add x21, x21, #0xe28
    CHECK(lift.find("(0x33bc1a0, 0x52876929),") != std::string::npos);   // mov w9, #0x3b49
    CHECK(lift.find("c->x[8] = (uint32_t)coop_life; c->x[9] = (uint32_t)coop_max;") != std::string::npos);
    // the stack pair through the lifted C's own A64_PTR / A64_MARK (a64.h has no rd32/wr32: the first text's link failed)
    CHECK(lift.find("\"*(int32_t *)A64_PTR(coop_l) = coop_life; \"") != std::string::npos);
    CHECK(lift.find("\"A64_MARK(coop_l, 4); *(int32_t *)A64_PTR(coop_m) = coop_max; A64_MARK(coop_m, 4); }\"") !=
          std::string::npos);
    CHECK(lift.find("rd32(") == std::string::npos);
    CHECK(lift.find("wr32(") == std::string::npos);
    CHECK(patch.find("     coop_copy_guide.install(lifter, img, build_id)\n+    import coop_gauge_lift") != std::string::npos);
    CHECK(patch.find("+    coop_gauge_lift.install(lifter, img, build_id)") != std::string::npos);
    // The module: the event answered from FormGauge::Intake (which also turns the run-time switch on); PublishGauge
    // publishes a form pair only once the hook called (no constant stop-gap left).
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const auto at = module.find("case HOS_COOP_WORLD_GAUGE_INTAKE:   ");
    REQUIRE(at != std::string::npos);
    const std::string body = module.substr(at, module.find("return 1;", at) - at);
    CHECK(body.find("CoopLifeGauge::TheFormGauge().Intake(life, max)") != std::string::npos);
    // Only site 1 (the per-frame update, 17) turns the switch on (design-fix-496's answer to G2).
    CHECK(module.find("case HOS_COOP_WORLD_GAUGE_REFRESH_INTAKE: {", at) != std::string::npos);
    CHECK(body.find("event == HOS_COOP_WORLD_GAUGE_INTAKE && CoopLifeGauge::TheFormGauge().SeeUpdate()") !=
          std::string::npos);
    CHECK(body.find("intake hook seen (site 1)") != std::string::npos);
    const std::string forms = ReadFile(kRepo / "lichii" / "hook" / "coop_enemy_forms_game.cpp");
    CHECK(forms.find("kFormGaugeWrites") == std::string::npos);
    CHECK(forms.find("gauge.Hooked() && key_ != 0 && form_ != 0") != std::string::npos);
}

TEST_CASE("hookshot v4: camera turn + wake and texture overrides keep v3's files (patch-v4 0024)") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches-v4" / "0024-coop-v4-camera-textures.patch");
    REQUIRE_FALSE(patch.empty());
    // The patch's new host files are hookshot/src's (the module and our unit tests build those).
    for (const char* name : {"hos_coop_turn.h", "hos_coop_turn_rules.h", "hos_coop_texture.h", "coop_texture.c"}) {
        CAPTURE(name);
        CHECK(NewFile(patch, std::string("host/") + name) == ReadFile(kRepo / "hookshot" / "src" / name));
    }
    // The bridge asks the module's optional export, counted in for the close wait, and hands the texture functions
    // through host_sym (design-longshot4-p4 R1, R2); the renderer finds the overlay by its Linux names there.
    CHECK(patch.find("+    coop_turn = (hos_coop_turn_fn)coop_sym(m, \"hos_coop_turn\");") != std::string::npos);
    CHECK(patch.find("+    if (!coop_turn || !enter()) return 0;") != std::string::npos);
    CHECK(patch.find("+    {\"hos_coop_textures\", (void *)hos_coop_textures},") != std::string::npos);
    CHECK(patch.find("+    {\"hos_coop_texture_override\", (void *)hos_coop_texture_override},") != std::string::npos);
    CHECK(patch.find("+int hos_posix_coop_texture_overlay(uint64_t address, uint8_t *data, uint64_t n) {") !=
          std::string::npos);
    CHECK(patch.find("+        x.overlay = (overlay_fn)look(\"hos_posix_coop_texture_overlay\");") != std::string::npos);
    // The mouse look asks the module first; the gameplay view wakes the camera.
    CHECK(patch.find("+        if looks_like_camera(cam) && h.coop_turn(cam) {") != std::string::npos);
    CHECK(patch.find("+        host_sys::mouse::camera::coop_wake();") != std::string::npos);
    // The texture's made/gone are told inside the three NV() bodies (Initialize, Finalize, FromNativeImage).
    std::size_t made = 0, gone = 0;
    for (auto at = patch.find("+    coop_texture_made(o);"); at != std::string::npos;
         at = patch.find("+    coop_texture_made(o);", at + 1))
        made++;
    for (auto at = patch.find("hos_coop_texture_gone(o);   /* (patch-v4 0024"); at != std::string::npos;
         at = patch.find("hos_coop_texture_gone(o);   /* (patch-v4 0024", at + 1))
        gone++;
    CHECK(made == 2);
    CHECK(gone == 3);
}

TEST_CASE("hookshot: patch-v4 0027 (design-longshot4-install I1): the module's one home is <version>/squadala, whichever builds/<name>/ plays") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches-v4" / "0027-coop-v4-module-home.patch");
    CHECK(NewFile(patch, "host/hos_coop_home.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_home.h"));
    char out[64];
    auto home = [&](const char* exe, std::size_t cap = 64) {   // (sizeof out: MSVC C2648 on a captured member)
        const std::size_t n = hos_coop_home(exe, out, cap);
        CHECK(n == std::strlen(out));
        return std::string(out);
    };
    // The builder's game folders (build.md "Play"): builds/default, and builds/<stamp> for a profile's code mods.
    CHECK(home(R"(C:\Users\a\AppData\Local\Squadala\longshot-4.0.0\builds\default\longshot-game.exe)") ==
          R"(C:\Users\a\AppData\Local\Squadala\longshot-4.0.0\squadala)");
    CHECK(home(R"(C:\S\longshot-4.0.0\builds\3f9a01\longshot-game.exe)") == R"(C:\S\longshot-4.0.0\squadala)");
    CHECK(home("/home/a/.local/share/squadala/longshot-4.0.0/builds/default/longshot-game") ==
          "/home/a/.local/share/squadala/longshot-4.0.0/squadala");
    // Not a builds/<name>/ game (a developer's game folder, beside the program, a near name): no home, no co-op.
    CHECK(home(R"(C:\dev\game\out\longshot-game.exe)").empty());
    CHECK(home(R"(C:\S\longshot-4.0.0\Builds2\default\longshot-game.exe)").empty());
    CHECK(home(R"(C:\S\longshot-4.0.0\xbuilds\default\longshot-game.exe)").empty());
    CHECK(home(R"(builds\default\longshot-game.exe)").empty());
    CHECK(home(R"(\builds\default\longshot-game.exe)").empty());
    CHECK(home(R"(C:\S\builds\\longshot-game.exe)").empty());
    CHECK(home("longshot-game.exe").empty());
    CHECK(home("").empty());
    CHECK(hos_coop_home(nullptr, out, sizeof out) == 0);
    // Too small: nothing written but "" (the exact fit is taken).
    const char* exe = R"(C:\S\v\builds\default\g.exe)";   // home C:\S\v\squadala: 15 bytes + NUL
    CHECK(home(exe, 15).empty());
    CHECK(home(exe, 16) == R"(C:\S\v\squadala)");
    // The bridge: loads from the home (with its own folder for the module's DLLs), the home is api.game_dir.
    CHECK(patch.find("+    const size_t home = hos_coop_home(exe, game_dir, sizeof game_dir);") != std::string::npos);
    CHECK(patch.find("+    coop_lib m = LoadLibraryExW(wpath, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);") != std::string::npos);
    CHECK(patch.find("-    coop_lib m = LoadLibraryW(wpath);") != std::string::npos);
    CHECK(patch.find("-    snprintf(game_dir, sizeof game_dir, \"%s\", path);") != std::string::npos);
}

namespace {
// hos_coop_ini_pick's file check, for the test: the one profile file that "is there".
const char* g_ini_there = "";
int IniThere(const char* path) { return std::strcmp(path, g_ini_there) == 0; }
int FakeSettingLine(const char* key, char* out, std::size_t cap) {
    const std::string k = key;
    const char* v = k == "menu_language" ? "5" : k == "game_language" ? "pt-BR" : nullptr;
    if (v == nullptr || cap == 0) { if (cap) out[0] = 0; return 0; }
    std::snprintf(out, cap, "%s", v);
    return 1;
}
}  // namespace

TEST_CASE("hookshot: patch-v4 0028 (design-longshot4-install A3 4+5): coop.ini profile-first, game_setting_line through host_sym") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches-v4" / "0028-coop-v4-settings-home.patch");
    CHECK(NewFile(patch, "host/hos_coop_ini.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_ini.h"));
    char out[96];
    auto pick = [&](const char* profile, const char* home, char sep, std::size_t cap = 96) {   // (sizeof out: MSVC C2648)
        const std::size_t n = hos_coop_ini_pick(profile, home, sep, IniThere, out, cap);
        CHECK(n == std::strlen(out));
        return std::string(out);
    };
    const char* home = R"(C:\S\longshot-4.0.0\squadala)";
    // The profile's own file when it is there (local co-op's profileB), else the module home's; no other fallback.
    g_ini_there = R"(C:\S\profileB\squadala\coop.ini)";
    CHECK(pick(R"(C:\S\profileB)", home, '\\') == R"(C:\S\profileB\squadala\coop.ini)");
    CHECK(pick(R"(C:\S\profileB\)", home, '\\') == R"(C:\S\profileB\squadala\coop.ini)");   // (trailing separator)
    CHECK(pick(R"(C:\S\profile)", home, '\\') == R"(C:\S\longshot-4.0.0\squadala\coop.ini)");   // (none there)
    CHECK(pick(nullptr, home, '\\') == R"(C:\S\longshot-4.0.0\squadala\coop.ini)");
    CHECK(pick("", home, '\\') == R"(C:\S\longshot-4.0.0\squadala\coop.ini)");
    g_ini_there = "/home/a/p/squadala/coop.ini";
    CHECK(pick("/home/a/p", "/home/a/v/squadala", '/') == "/home/a/p/squadala/coop.ini");
    CHECK(pick("/home/a/q", "/home/a/v/squadala", '/') == "/home/a/v/squadala/coop.ini");
    // No home: nothing. Too small for the profile's: the home's; too small for both: "".
    CHECK(pick("/home/a/p", "", '/').empty());
    CHECK(pick(nullptr, nullptr, '/').empty());
    CHECK(pick("/home/a/p", "/h", '/', 12) == "/h/coop.ini");
    CHECK(pick("/home/a/p", "/h", '/', 11).empty());
    CHECK(hos_coop_ini_pick("/home/a/p", "/h", '/', nullptr, out, sizeof out) == std::strlen("/h/coop.ini"));   // (no check: home)
    // The bridge: the pick at boot, and the two host_sym rows the module finds by name.
    CHECK(patch.find("+    {\"game_setting_line\", (void *)game_setting_line},") != std::string::npos);
    CHECK(patch.find("+    {\"hos_coop_ini_path\", (void *)hos_coop_ini_path},") != std::string::npos);
    CHECK(patch.find("+    coop_ini_choose();") != std::string::npos);
    CHECK(patch.find("_wgetenv(L\"LONGSHOT_PROFILE\")") != std::string::npos);
    // The module: its settings through game_setting_line, the coop.ini and bug-reports through one function each.
    CHECK(CoopGameSetting::LineWith(&FakeSettingLine, "menu_language") == std::optional<std::string>("5"));
    CHECK(CoopGameSetting::LineWith(&FakeSettingLine, "game_language") == std::optional<std::string>("pt-BR"));
    CHECK_FALSE(CoopGameSetting::LineWith(&FakeSettingLine, "nope"));
    CHECK_FALSE(CoopGameSetting::LineWith(nullptr, "menu_language"));
    CHECK(CoopI18n::MenuLanguageAfterRead(0, "menu_language=5\n", nullptr) == 5);
    const std::string files = ReadFile(kRepo / "hookshot" / "src" / "coop_pause_files.cpp");
    CHECK(files.find("CoopHostSym::Find(\"hos_coop_ini_path\")") != std::string::npos);
    for (const char* f : {"coop_hookshot.cpp", "coop_look_live.cpp", "coop_i18n.cpp", "coop_title.cpp"}) {
        const std::string src = ReadFile(kRepo / "hookshot" / "src" / f);
        CHECK_MESSAGE(src.find("EdenPath::ConfigDir) / \"coop.ini\"") == std::string::npos, f);
    }
    // fix-local-same-world (0.14.0-rc1, local co-op player 2 never joined): the emulator code's ConfigDir (CoopHook::Start's
    // coop.ini, player-key.txt, gold-race, coop-saves/difficulty/ngplus) is the chosen coop.ini's folder, as are the host's bans.
    const std::string paths = ReadFile(kRepo / "hookshot" / "compat" / "common" / "fs" / "path_util.h");
    CHECK(paths.find(": CoopFiles::PlayerDir();") != std::string::npos);
    CHECK(files.find("return CoopIni().parent_path();") != std::string::npos);
    const std::string pause = ReadFile(kRepo / "hookshot" / "src" / "coop_pause.cpp");
    CHECK(pause.find("CoopFiles::PlayerDir() / \"coop-bans.txt\"") != std::string::npos);
    CHECK(pause.find("GameDir() / \"coop-bans.txt\"") == std::string::npos);
    // (a local co-op seat: Join goes to player 1's game on 127.0.0.1 from its coop.ini, whose lines Join no longer unsets)
    CHECK(pause.find("CoopTitleMenu::LocalSeatJoinLine(ReadText(CoopIni()))") != std::string::npos);
    CHECK(pause.find("ThisLocalSeat() ? before") != std::string::npos);
    CHECK(pause.find("v.local_seat = !v.host && ThisLocalSeat();") != std::string::npos);
    const std::string i18n = ReadFile(kRepo / "hookshot" / "src" / "coop_i18n.cpp");
    CHECK(i18n.find("CoopGameSetting::Line(\"game_language\")") != std::string::npos);
    CHECK(i18n.find("CoopGameSetting::LineWith(line, \"menu_language\")") != std::string::npos);
}

TEST_CASE("hookshot: Twinrova's Mirror Shield query (patch 0083, patches-v4 0037) is wrap 13, it answers the fight's shield") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches" / "0083-coop-boss-shield-wrap.patch");
    CHECK(NewFile(patch, "host/hos_coop_boss_shield.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_boss_shield.h"));
    // Free in the one wrap space: 12 is 0082's, 13-15 were unused (16-23 the pads').
    CHECK(HOS_COOP_WRAP_BOSS_SHIELD == HOS_COOP_WRAP_POSE_WORLD + 1);
    CHECK(patch.find("+    (13, 0x3062350, (0xd503237f, 0xd10103ff, 0xa9027bfd, 0xf9001bf3)),") != std::string::npos);
    const std::string v4 = ReadFile(kRepo / "hookshot" / "patches-v4" / "0037-coop-v4-boss-shield-wrap.patch");
    CHECK(v4.find("+wrapper = \"hos_coop_wrap_13\"") != std::string::npos);
    CHECK(v4.find("+builds.e0f3ccfa = { fn = \"f_83082350\" }") != std::string::npos);
    CHECK(v4.find("+COOP_WRAPPER(13)") != std::string::npos);
    CHECK(v4.find("+                                    (1ull << 13);") != std::string::npos);
    CHECK(v4.find("+coop.wrap.bossShield\tcore") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("if (id == HOS_COOP_WRAP_BOSS_SHIELD) {") != std::string::npos);
    CHECK(module.find("CoopBossShield::TheFight().Answer(cands.data(), n, who, game)") != std::string::npos);
    const std::string puppets = ReadFile(kRepo / "lichii" / "hook" / "coop_puppet.cpp");
    CHECK(puppets.find("CoopBossShield::TheTable().Set(sample->player_number, sample->shield_state);") != std::string::npos);

    CoopBossShield::Table t;
    CHECK_FALSE(t.Get(2).has_value());  // P2 sent nothing (an older build): no candidate
    t.Set(2, 3u);
    CHECK(t.Get(2) == 3u);
    t.Set(2, std::nullopt);  // a sample without it forgets
    CHECK_FALSE(t.Get(2).has_value());
    t.Set(0, 9u);   // no such player
    t.Set(17, 9u);
    CHECK_FALSE(t.Get(0).has_value());
    CHECK_FALSE(t.Get(17).has_value());
    t.Set(16, 1u);
    t.Clear();
    CHECK_FALSE(t.Get(16).has_value());
}

TEST_CASE("Twinrova's Mirror Shield query follows one player's whole shield cycle (fix-twinrova-phase1-stuck-0141)") {
    using CoopBossShield::Candidate;
    using CoopBossShield::kOurs;
    CoopBossShield::Fight f;
    // Not a player (an enemy, a failed read): the game's own answer, whatever the players do.
    Candidate active[] = {{kOurs, 0}, {2, 3}};
    CHECK(f.Answer(active, 2, 0, 7) == 7u);
    CHECK(f.Held() == 0);

    // Solo in co-op (only our Link): the game's own answer for our Link, as before.
    Candidate solo[] = {{kOurs, 5}};
    CHECK(f.Answer(solo, 1, kOurs, 5) == 5u);
    CHECK(f.Held() == kOurs);
    solo[0].state = 0;
    CHECK(f.Answer(solo, 1, kOurs, 0) == 0u);
    CHECK(f.Held() == 0);

    // fix-twinrova-0140's case: the target is P2's copy (the copy's own shield 0), P2 charged: P2's state.
    Candidate copy_target[] = {{kOurs, 0}, {2, 3}};
    CHECK(f.Answer(copy_target, 2, 2, 0) == 3u);
    f.Clear();

    // Dyson's case (12-08, log 20261209-060645): the owner's manager targets the owner's own Link, which never
    // charged; P2 (the other player) charges and fires. Before, every answer was the owner's 0: one hit, then the
    // sisters circled forever. Now the query sees P2's whole cycle, then the neutral 0 again.
    Candidate owner_and_p2[] = {{kOurs, 0}, {2, 0}};
    CHECK(f.Answer(owner_and_p2, 2, kOurs, 0) == 0u);
    for (std::uint32_t s : {1u, 2u, 3u}) {
        owner_and_p2[1].state = s;
        CHECK(f.Answer(owner_and_p2, 2, kOurs, 0) == s);
        CHECK(f.Held() == 2);
    }
    owner_and_p2[1].state = 0;
    CHECK(f.Answer(owner_and_p2, 2, kOurs, 0) == 0u);
    CHECK(f.Held() == 0);

    // One cycle at a time: P2 began first; our Link's charge waits until P2's cycle is over (no jump between two
    // players' states in the middle of one).
    Candidate both[] = {{kOurs, 0}, {2, 1}};
    CHECK(f.Answer(both, 2, kOurs, 0) == 1u);
    both[0].state = 4;
    CHECK(f.Answer(both, 2, kOurs, 4) == 1u);
    both[1].state = 2;
    CHECK(f.Answer(both, 2, kOurs, 4) == 2u);
    both[1].state = 0;
    CHECK(f.Answer(both, 2, kOurs, 4) == 4u);  // P2 done: our Link's cycle
    CHECK(f.Held() == kOurs);
    both[0].state = 0;
    CHECK(f.Answer(both, 2, kOurs, 0) == 0u);

    // Two start in the same frame: the target's own first, else the first listed.
    Candidate two[] = {{kOurs, 6}, {3, 2}};
    CHECK(f.Answer(two, 2, 3, 0) == 2u);
    CHECK(f.Held() == 3);
    f.Clear();
    CHECK(f.Answer(two, 2, 0x11, 0) == 6u);  // a target with no candidate (a seat not listed): the first active
    f.Clear();

    // The held player leaves mid-cycle (gone from the candidates): the next active one, else the neutral 0.
    Candidate p2_only[] = {{kOurs, 0}, {2, 3}};
    CHECK(f.Answer(p2_only, 2, kOurs, 0) == 3u);
    Candidate p2_gone[] = {{kOurs, 0}};
    CHECK(f.Answer(p2_gone, 1, kOurs, 0) == 0u);
    CHECK(f.Held() == 0);

    // An older player (no carried state, so no candidate) asked about: the copy's own answer, as before.
    Candidate older[] = {{kOurs, 0}};
    CHECK(f.Answer(older, 1, 4, 9) == 9u);

    // Local co-op: the manager targets seat 17, seat 18's Link charged: seat 18's state.
    const auto s17 = static_cast<std::uint8_t>(CoopNativeGuard::kSeatFirst);
    const auto s18 = static_cast<std::uint8_t>(CoopNativeGuard::kSeatFirst + 1);
    Candidate seats[] = {{kOurs, 0}, {s17, 0}, {s18, 4}};
    CHECK(f.Answer(seats, 3, s17, 0) == 4u);
    CHECK(f.Held() == s18);
    CHECK(CoopBossShield::kMaxCandidates >= 1 + CoopNativeGuard::kSlots + CoopNativeGuard::kSeatSlots);
}

TEST_CASE("hookshot: native-puppets phase 4: the U5/U6 probe lines and the attacker's log-only recoil are gone, the "
          "guard's real lines stay") {
    const std::string game = ReadFile(kRepo / "lichii" / "hook" / "coop_pvp_native_game.cpp");
    const std::string rule = ReadFile(kRepo / "lichii" / "hook" / "coop_pvp_native.h");
    CHECK(game.find("U5 bits at P") == std::string::npos);
    CHECK(game.find("our Link's main AS at a strike") == std::string::npos);
    CHECK(game.find("guard_names") == std::string::npos);
    CHECK(game.find("attacker_recoil") == std::string::npos);
    CHECK(rule.find("attacker_recoil") == std::string::npos);
    // The guard itself is still judged by the game's bit, and a withheld flinch still settles (phase 1).
    CHECK(game.find("CoopObjects::OurLinkGuardWords()") != std::string::npos);
    CHECK(game.find("CoopPvpNative::SettleWithheld(g.withheld, r, self)") != std::string::npos);
}
