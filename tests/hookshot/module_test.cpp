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
#include "hos_coop_copy_ctx.h"
#include "hos_coop_copy_feel.h"
#include "hos_coop_horse_guard.h"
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

// A Longshot 4 patch (hookshot/patches-v4: one source; the v3 series is only the tag longshot3-last's).
std::string V4(const char* name) { return ReadFile(kRepo / "hookshot" / "patches-v4" / name); }

// The [[site]] row named `name` that `patch` adds to game/sites/sites.toml, without its '+' (empty: none).
std::string Site(const std::string& patch, const std::string& name) {
    const auto at = patch.find("\n+name = \"" + name + "\"\n");
    if (at == std::string::npos) return {};
    std::string out;
    for (std::size_t p = at + 1; p < patch.size();) {
        const auto end = patch.find('\n', p);
        const std::string line = patch.substr(p, end - p);
        if (line.empty() || line[0] != '+' || line == "+[[site]]") break;
        out += line.substr(1) + "\n";
        if (end == std::string::npos) break;
        p = end + 1;
    }
    return out;
}

// Where in main a site's code is: its build's function (f_<0x80020000 + main offset>) plus its offset (0 when none).
std::uint64_t SiteMain(const std::string& site) {
    const auto f = site.find("{ fn = \"f_");
    if (f == std::string::npos) return 0;
    std::uint64_t at = std::stoull(site.substr(f + 10, 8), nullptr, 16) - 0x80020000ull;
    const auto o = site.find("\noffset = 0x");
    if (o != std::string::npos) at += std::stoull(site.substr(o + 12), nullptr, 16);
    return at;
}

// A wrap site (patches-v4 0014's kind, v3's wrap table row): the game's function at main+addr runs inside
// hos_coop_wrap_<id>, the module's id; its C wrapper is made (COOP_WRAPPER) and its hello bit is in the mask.
void CheckWrapSite(const std::string& patch, const std::string& name, unsigned id, std::uint64_t addr) {
    INFO(name);
    const std::string s = Site(patch, name);
    REQUIRE_FALSE(s.empty());
    CHECK(s.find("at = \"wrap\"\n") != std::string::npos);
    CHECK(s.find("wrapper = \"hos_coop_wrap_" + std::to_string(id) + "\"\n") != std::string::npos);
    CHECK(SiteMain(s) == addr);
    CHECK(s.find("\nsignature = \"") != std::string::npos);   // (v3's row words: the kit build finds the function by them)
    CHECK(patch.find("COOP_WRAPPER(" + std::to_string(id) + ")") != std::string::npos);
    CHECK(patch.find("+" + name + "\tcore\n") != std::string::npos);   // (the builder's owner list)
}

// How many files a patch changes.
std::size_t FilesIn(const std::string& patch) {
    std::size_t n = 0;
    for (auto at = patch.find("\ndiff --git "); at != std::string::npos; at = patch.find("\ndiff --git ", at + 1)) ++n;
    return n;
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
    // patches-v4 0002 makes it (v3 0001 + 0004's title, 0032's settings and 0071's frame_cap in one), and 0022 adds
    // host_sym (design-longshot4-p4 R1) as the last member, which the module reads only when the table's size covers it.
    const std::string v4 = NewFile(V4("0002-coop-v4-frame-sites.patch"), "host/hos_coop_api.h");
    REQUIRE_FALSE(v4.empty());
    const std::string host_sym = V4("0022-coop-v4-host-save.patch");
    const std::string v4_made = Applied(v4, host_sym, "host/hos_coop_api.h");
    CHECK_FALSE(v4_made.empty());   // every hunk applied
    CHECK(v4_made == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_api.h"));
    // (0019's settings and 0003's frame cap fill the table's members; neither touches the header)
    CHECK(V4("0019-coop-v4-settings.patch").find("+++ b/host/hos_coop_api.h") == std::string::npos);
    CHECK(V4("0003-coop-v4-frame-cap.patch").find("+++ b/host/hos_coop_api.h") == std::string::npos);
}

TEST_CASE("hookshot: patch 0032 hands the module the Insert menu's settings, the control bridge's own two") {
    // patches-v4 0019 (v3 0032): the game's settings as v4's control bridge lists them (rx_control_game_setting and _set).
    const std::string p = V4("0019-coop-v4-settings.patch");
    CHECK(p.find("+    api.setting = bridge_setting, api.setting_set = bridge_setting_set;") != std::string::npos);
    CHECK(p.find("+    if (!out || index < 0 || !rx_control_game_setting(index, &s)) return 0;") != std::string::npos);
    // (the control bridge's own answer: 1 set, 0 no such row; *out the row after it)
    CHECK(p.find("+    const int r = rx_control_game_setting_set(setting_whole_key(key), value, &s);\n+    if (r && out) setting_copy(out, &s);\n"
                 "+    return r;") != std::string::npos);
    CHECK(p.find("+_Static_assert(sizeof(HosCoopSetting) == sizeof(HosControlSetting)") != std::string::npos);
    // (the bridge only: no game site, no menu code; the microphones' choice is one of the listed rows on v4)
    CHECK(p.find("diff --git a/game/sites/") == std::string::npos);
    CHECK(FilesIn(p) == 1);
    // A key the bridge handed out cut to 31 bytes is the row's it starts.
    CHECK(p.find("+    if (strlen(key) != sizeof ((HosControlSetting *)0)->key - 1) return key;") != std::string::npos);
    CHECK(p.find("+        if (r && r->key && strlen(r->key) > strlen(key) && !strncmp(r->key, key, strlen(key))) return r->key;") !=
          std::string::npos);
    // The module's table reads them only when the exe's table is that long (an older Hookshot goes without).
    static_assert(offsetof(HosCoopApi, setting) > offsetof(HosCoopApi, scratch));
    static_assert(offsetof(HosCoopApi, setting_set) > offsetof(HosCoopApi, setting));
    static_assert(offsetof(HosCoopApi, frame_cap) > offsetof(HosCoopApi, setting_set));   // (v3 0071's field)
    static_assert(sizeof(HosCoopSetting) == 32 + 48 + 64 + 16 + 6 * sizeof(int));
}

TEST_CASE("hookshot: patch 0004 hooks the title screen, hands the pad over and sets x8 for calls") {
    // patches-v4 0017 (v3 0004): three sites in the game's UITitleScreen, at v3's places, and the pad first in npad_states.
    const std::string p = V4("0017-coop-v4-native-screens.patch");
    CHECK(p.find("+    if (connected && !played) buttons = hos_coop_pad_filter(buttons, stick);") != std::string::npos);
    const std::pair<const char*, std::uint64_t> sites[] = {
        {"coop.title.setup", 0x3406940}, {"coop.title.step", 0x3406d70}, {"coop.title.gone", 0x34067b0}};
    for (const auto& [name, at] : sites) {
        const std::string s = Site(p, name);
        INFO(name);
        REQUIRE_FALSE(s.empty());
        CHECK(SiteMain(s) == at);
        CHECK(s.find("at = \"after\"") != std::string::npos);
    }
    CHECK(Site(p, "coop.title.setup").find("signature = \"f9401660 b0004961\"") != std::string::npos);   // (v3's words)
    // (the site's Ctx goes to the module: its call() may use it, as v3's x8 = a stack spot did)
    CHECK(p.find("+    if (f) f(c, screen, event);") != std::string::npos);
    CHECK(p.find("+        __atomic_store_n(&coop_pad, (hos_coop_pad_fn)hos_coop_bridge_sym(\"hos_coop_pad\"), __ATOMIC_RELAXED);") !=
          std::string::npos);
    CHECK(p.find("+        __atomic_store_n(&coop_title, (hos_coop_title_fn)hos_coop_bridge_sym(\"hos_coop_title\"), __ATOMIC_RELAXED);") !=
          std::string::npos);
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
    const std::string patch = V4("0023-coop-v4-voice.patch");   // (v3 0009 on v4)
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
    // patches-v4 0002: the frame hook is an `after` site on each `mov x0, x20` before the cave's calls (v3 0001's places).
    const std::string p = V4("0002-coop-v4-frame-sites.patch");
    const char* const names[] = {"coop.frameRare", "coop.frame"};
    static_assert(CoopSvc::kHooks.size() == 2);
    for (std::size_t i = 0; i < CoopSvc::kHooks.size(); ++i) {
        const auto& h = CoopSvc::kHooks[i];
        const std::string s = Site(p, names[i]);
        INFO(names[i]);
        REQUIRE_FALSE(s.empty());
        CHECK(SiteMain(s) == h.offset - 4);
        char words[48];
        std::snprintf(words, sizeof words, "signature = \"aa1403e0 %08x\"", h.original);   // (mov x0, x20; the call)
        CHECK(s.find(words) != std::string::npos);
    }
    // The AI hold: after the `blr x8` that answers the calc bits (the instruction after it leaves w0 alone).
    const std::string hold = Site(p, "coop.aiHold");
    REQUIRE_FALSE(hold.empty());
    CHECK(SiteMain(hold) == CoopHold::kHookOffset + 4);
    char word[32];
    std::snprintf(word, sizeof word, "signature = \"%08x ", CoopHold::kHookOriginal);
    CHECK(hold.find(word) != std::string::npos);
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
    // The fairy, the shot and ride stand-ins and a chosen other actor still are.
    CHECK_FALSE(CoopHookshot::RefuseCreate("Dm_Npc_Navi", false));
    CHECK_FALSE(CoopHookshot::RefuseCreate("CoopShot_Arrow", false));
    CHECK_FALSE(CoopHookshot::RefuseCreate("CoopRide_Epona", false));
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
    // fix-crash-own-call-note-0144 (row 1760): the crash note names the call while it runs, in that lambda too
    const auto note = src.find("const CoopCallNote::InFlight note(CoopCallers::CurrentOrder()", invoke);
    CHECK(note < call);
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
    // The bridge hands over the word nn::hid gave the game (patches-v4 0002: Longshot 4 keeps it in hos_hid_given).
    const std::string patch = V4("0002-coop-v4-frame-sites.patch");
    CHECK(patch.find("+extern volatile uint64_t hos_hid_given;") != std::string::npos);
    CHECK(patch.find("+static uint64_t bridge_pad_buttons(void) { return __atomic_load_n(&hos_hid_given, __ATOMIC_RELAXED); }") !=
          std::string::npos);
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
    // The patch calls the present site from the game's present, only once the module is loaded (patches-v4 0002).
    const std::string patch = V4("0002-coop-v4-frame-sites.patch");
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
    // (Longshot 3's ImGui draw table, v3 0001's gpu/vk/vk_coop.cpp, has no Longshot 4 twin: no patches-v4 file draws
    // through hos_coop_draw*; the module keeps its exports for that table, checked here.)
    for (const auto& e : std::filesystem::directory_iterator(kRepo / "hookshot" / "patches-v4")) {
        INFO(e.path().filename().string());
        CHECK(ReadFile(e.path()).find("\"hos_coop_draw") == std::string::npos);   // (no lookup of the exports)
    }
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_draw_wanted(void)") != std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT void hos_coop_draw(const HosCoopDraw* d)") != std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT void hos_coop_draw2(const HosCoopDraw* d)") != std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT void hos_coop_draw3(const HosCoopDraw* d)") != std::string::npos);
}

TEST_CASE("hookshot: the chat box gets Hookshot's keys first, and the game none while it types") {
    // patches-v4 0041 (v3 0001's key path, design-longshot4-ui row 0022): the window offers keys and typed text first.
    const std::string patch = V4("0041-coop-v4-typing-keys.patch");
    CHECK(patch.find("+            if (!menu_open && !hos_text_focus() && hos_coop_key((unsigned)wp, (lp & (1 << 30)) != 0)) {") !=
          std::string::npos);
    // (Longshot's own WM_CHAR for the Insert menu's text fields: the module is asked first, the menu closed)
    CHECK(patch.find("+        if (!trail && !menu_open && !hos_text_focus() && hos_coop_char((unsigned)wp)) return 0;") != std::string::npos);
    CHECK(patch.find("+    return !hos_input_held() && !hos_popout_focused() && keyboard_counts(vk) && (GetAsyncKeyState(vk) & 0x8000) != 0 &&\n"
                     "+           !hos_coop_keys_taken();") != std::string::npos);
    CHECK(patch.find("coop_sym(coop_module, \"hos_coop_keys_taken\")") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_key(uint32_t vk, int repeat)") != std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_char(uint32_t ch)") != std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_keys_taken(void)") != std::string::npos);
}

TEST_CASE("hookshot: the mouse reaches the cheats panel first, a click it takes never turns the camera") {
    // patches-v4 0063: the module's hos_coop_mouse gets the wheel while it has the keyboard (its chat box); 0041: a key the
    // module takes lets the captured mouse go, so the camera never turns under it. (Longshot 3's ImGui cheats panel
    // click has no v4 window: v4 has no ImGui draw table, see the draw case.)
    const std::string wheel = V4("0063-coop-v4-chat-wheel.patch");
    CHECK(wheel.find("+        coop_mouse = (hos_coop_mouse_fn)coop_sym(coop_module, \"hos_coop_mouse\");") != std::string::npos);
    CHECK(wheel.find("+                    taken |= hos_coop_mouse(fx, fy, 2 /* HOS_COOP_MOUSE_WHEEL_UP */);") != std::string::npos);
    CHECK(wheel.find("+                    taken |= hos_coop_mouse(fx, fy, 3 /* HOS_COOP_MOUSE_WHEEL_DOWN */);") != std::string::npos);
    const std::string keys = V4("0041-coop-v4-typing-keys.patch");
    CHECK(keys.find("+                if (__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED) && hos_coop_keys_taken()) mouse_capture(w, 0);") !=
          std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_mouse(float fx, float fy, int event)") != std::string::npos);
}

TEST_CASE("hookshot: on Linux the window's keys, typed text and mouse reach co-op too (display_sdl.c)") {
    // patches-v4 0041 (display_sdl.c), 0063 (its wheel).
    const std::string patch = V4("0041-coop-v4-typing-keys.patch");
    // SDL's text events are Longshot's own (hos_sdl.c); text input stays on while co-op has the keys.
    CHECK(patch.find("+            const int text_wanted = hos_text_focus() || hos_coop_keys_taken();") != std::string::npos);
    CHECK(patch.find("+            if (text_wanted != text_on) hos_sdl_text_input(window, text_on = text_wanted);") !=
          std::string::npos);
    CHECK(patch.find("diff --git a/host/hos_sdl.c") == std::string::npos);
    // Keys by virtual-key code first, text as code points, the wheel as on Windows.
    CHECK(patch.find("+                        if (cvk && !menu_open && !hos_text_focus() && hos_coop_key((unsigned)cvk, e.repeat)) {") !=
          std::string::npos);
    CHECK(patch.find("+                        coop_text(e.text);") != std::string::npos);
    CHECK(V4("0063-coop-v4-chat-wheel.patch").find("+                    else if (coop_wheel(ptr_ev_x, ptr_ev_y, (int)(e.wheel * 120))) {}") !=
          std::string::npos);
    // The key state for F6, F7 and the closing keys (patches-v4 0002).
    CHECK(V4("0002-coop-v4-frame-sites.patch").find("+    api.key_down = bridge_key_down;") != std::string::npos);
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
    // The renderer's side on Longshot 4 (vk_draw.cpp -> vk_coop_camera.cpp, the two exports, the colour target's format):
    // the case "v4's renderer hands the scene's camera to the module (patches-v4 0034, fix-v4-camera)".
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_camera_wanted(uint64_t frame, float width, float height)") !=
          std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT void hos_coop_camera(uint64_t frame, const float* block, float width, float height)") !=
          std::string::npos);
}

TEST_CASE("hookshot: the world hooks (patch 0005) hand the pause counter starts to the module") {
    // patches-v4 0005 makes the world hook's header (hookshot/src's) and the hello; 0015 (v3 0003) the counter start site.
    const std::string world = V4("0005-coop-v4-native-guard.patch");
    CHECK(NewFile(world, "host/hos_coop_world.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_world.h"));
    const std::string hooks = V4("0015-coop-v4-world-hooks.patch");
    char call[64];
    std::snprintf(call, sizeof call, "+    hos_coop_world_event(%uu, c->x[0], 0);", HOS_COOP_WORLD_COUNTER_START);
    CHECK(hooks.find(call) != std::string::npos);
    // (in the ExecuteGenericCounter start the cave patched: the same function, after its `mov x19, x0`)
    const std::string start = Site(hooks, "coop.world.counterStart");
    REQUIRE_FALSE(start.empty());
    char fn[48];
    std::snprintf(fn, sizeof fn, "{ fn = \"f_%08llx\" }", static_cast<unsigned long long>(0x80020000ull + CoopCounters::kStartOffset));
    CHECK(start.find(fn) != std::string::npos);
    CHECK(start.find("engine = \"hos_coop_site_counter_start\"") != std::string::npos);
    // The bridge keeps the exports only once the module says it is on, and sends the build's wraps as bits.
    CHECK(world.find("w(HOS_COOP_WORLD_HELLO, HOS_COOP_WORLD_VERSION, hos_coop_wrap_mask) != 1") != std::string::npos);
    // The hello's level: the first patch sent 0, 0 and had the flag applier's wrap; later ones their version and wraps.
    CHECK(CoopHookshot::HelloLevel(0, 0).version == 1);
    CHECK(CoopHookshot::HelloLevel(0, 0).wraps == 1ull << HOS_COOP_WRAP_FLAG_APPLY);
    CHECK(CoopHookshot::HelloLevel(HOS_COOP_WORLD_VERSION, 0x6).version == HOS_COOP_WORLD_VERSION);
    CHECK(CoopHookshot::HelloLevel(HOS_COOP_WORLD_VERSION, 0x6).wraps == 0x6);
    // The wraps (patches-v4 0014, v3 0005's three): each game function runs inside its wrapper, phase 0 then 1, and the
    // build's wraps go out as bits. The event request's wrap stands although Longshot edits that function's head.
    const std::string wraps = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(wraps, "coop.wrap.flagApply", HOS_COOP_WRAP_FLAG_APPLY, 0xb99980);
    CheckWrapSite(wraps, "coop.wrap.timeSet", HOS_COOP_WRAP_TIME_SET, 0xeee640);
    CheckWrapSite(wraps, "coop.wrap.eventRequest", HOS_COOP_WRAP_EVENT_REQUEST, 0xd7a820);
    CHECK(wraps.find("+        skip = hos_coop_wrap(id, 0, c) != 0;") != std::string::npos);
    CHECK(wraps.find("+    if (!skip && body) body(c);") != std::string::npos);
    CHECK(wraps.find("+        (void)hos_coop_wrap(id, 1, c);") != std::string::npos);
    CHECK(wraps.find("(1ull << 40) | COOP_BITS(1, 10) | COOP_BITS(24, 31) | COOP_BITS(33, 37) |") != std::string::npos);
}

TEST_CASE("hookshot: the actor events (patch 0007) use the world hook with the module's event numbers") {
    // patches-v4 0015 (v3 0007): each v3 lift hook is a site whose C handler sends the same events, at v3's places.
    const std::string patch = V4("0015-coop-v4-world-hooks.patch");
    const auto site_at = [&](const char* name) {
        const std::string s = Site(patch, name);
        INFO(name);
        CHECK_FALSE(s.empty());
        return s;
    };
    char call[160];
    std::snprintf(call, sizeof call, "+    hos_coop_world_event(%uu, c->x[30], c->x[2]);   /* CREATE_FROM */\n"
                  "+    hos_coop_world_event(%uu, c->x[1], c->x[3]);    /* CREATE_REQUEST */",
                  HOS_COOP_WORLD_CREATE_FROM, HOS_COOP_WORLD_CREATE_REQUEST);
    CHECK(patch.find(call) != std::string::npos);
    // A refused create leaves through the game's own "no creates now" exit (main+0x372c88), whose words are checked too.
    std::snprintf(call, sizeof call, "+    hos_coop_world_event(%uu, (uint64_t)(uintptr_t)&stop, 0);   /* CREATE_STOP */\n"
                  "+    leave();\n+    return stop != 0;", HOS_COOP_WORLD_CREATE_STOP);
    CHECK(patch.find(call) != std::string::npos);
    const std::string create = site_at("coop.actor.createRequest");
    CHECK(create.find("signature = \"39442408 37080f68\"") != std::string::npos);   // (.. tbnz w8, #1, main+0x372c88)
    CHECK(create.find("at = \"jump\"") != std::string::npos);
    CHECK(SiteMain(create) == 0x372a98);
    CHECK(SiteMain(create) - 0x28 + 0x218 == 0x372c88);   // (to = 0x218 in the same function: the exit)
    CHECK(create.find("\nto = 0x218\n") != std::string::npos);
    CHECK(HOS_COOP_WORLD_CREATE_STOP <= HOS_COOP_WORLD_ACTOR_LAST);
    // The shoot code names the shooter before its create (its x1 holds the actor first).
    std::snprintf(call, sizeof call, "+    hos_coop_world_event(%uu, c->x[1], c->x[0]);", HOS_COOP_WORLD_SHOOT_FROM);
    CHECK(patch.find(call) != std::string::npos);
    const std::string shoot = site_at("coop.actor.shootFrom");
    CHECK(SiteMain(shoot) == 0xc16d24);
    CHECK(shoot.find("signature = \"aa0103f6 ") != std::string::npos);
    CHECK(HOS_COOP_WORLD_SHOOT_FROM <= HOS_COOP_WORLD_ACTOR_LAST);
    std::snprintf(call, sizeof call, "+    hos_coop_world_event(%uu, c->x[19], c->x[20]);", HOS_COOP_WORLD_DELETE_REQUEST);
    CHECK(patch.find(call) != std::string::npos);
    std::snprintf(call, sizeof call, "+    hos_coop_world_event(%uu, c->x[19], (uint64_t)(uintptr_t)&sum);", HOS_COOP_WORLD_LIFE_STEP);
    CHECK(patch.find(call) != std::string::npos);
    CHECK(patch.find("+    c->x[9] = (uint32_t)sum;") != std::string::npos);
    // The sites, each at v3's place after its checked word (the delete where the request is accepted).
    const std::string del = site_at("coop.actor.deleteRequest");
    CHECK(SiteMain(del) == 0xa65d0);
    CHECK(del.find("signature = \"37800128 f94002c0\"") != std::string::npos);
    const std::string step = site_at("coop.actor.lifeStep");
    CHECK(SiteMain(step) == 0x49dcb0);
    CHECK(step.find("signature = \"0b090149 b940726a\"") != std::string::npos);
    // The life stops: the same step, before its stop test; the module's 1 clears w10 (no stops this frame).
    std::snprintf(call, sizeof call, "+    hos_coop_world_event(%uu, c->x[19], (uint64_t)(uintptr_t)&pass);", HOS_COOP_WORLD_LIFE_STOPS);
    CHECK(patch.find(call) != std::string::npos);
    CHECK(patch.find("+    if (pass) c->x[10] = 0;") != std::string::npos);
    const std::string stops = site_at("coop.actor.lifeStops");
    CHECK(SiteMain(stops) == 0x49dcbc);
    CHECK(stops.find("35006eaa") != std::string::npos);   // cbnz w10, main+0x49ea94
    CHECK(HOS_COOP_WORLD_LIFE_STOPS <= HOS_COOP_WORLD_ACTOR_LAST);
    // The revive: the same step at life 0, before its revive check; the module's 1 skips it (x0 = 0, on where the step
    // goes when the check answers 0: main+0x49dd18, a label of the same function).
    std::snprintf(call, sizeof call, "+    hos_coop_world_event(%uu, c->x[19], (uint64_t)(uintptr_t)&dead);", HOS_COOP_WORLD_LIFE_REVIVE);
    CHECK(patch.find(call) != std::string::npos);
    CHECK(patch.find("+    if (!dead) return 0;\n+    c->x[0] = 0;\n+    return 1;") != std::string::npos);
    const std::string revive = site_at("coop.actor.lifeRevive");
    CHECK(SiteMain(revive) == 0x49ed10);
    CHECK(revive.find("signature = \"97fffa68 ") != std::string::npos);   // bl main+0x49d6b0: the revive check
    CHECK(SiteMain(revive) - 0x1450 + 0x458 == 0x49dd18);   // (to = 0x458: the goto's target)
    CHECK(HOS_COOP_WORLD_LIFE_REVIVE <= HOS_COOP_WORLD_ACTOR_LAST);
    CHECK(HOS_COOP_WORLD_LIFE_REVIVE != HOS_COOP_WORLD_LIFE_STOPS);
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
    // patches-v4 0014 (v3 0013's two rows): wrap sites with the module's ids and the functions it calls for a copy.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.brainVerb", HOS_COOP_WRAP_BRAIN_VERB, CoopBossNative::addr::kSetBrainVerb);
    CheckWrapSite(patch, "coop.wrap.actionVerb", HOS_COOP_WRAP_ACTION_VERB, CoopBossNative::addr::kRequestActionVerb);
    // (their first words, as v3's table had them checked; the signature window starts past the prologue)
    CHECK(Site(patch, "coop.wrap.brainVerb").find("signature = \"a9024") != std::string::npos);
    // The module's ids are hookshot/src's header (v4 carries the numbers in the rows, no header copy).
    CHECK(Site(patch, "coop.wrap.brainVerb").find("v3 0013, wrap 4 (") != std::string::npos);
    CHECK(Site(patch, "coop.wrap.actionVerb").find("v3 0013, wrap 5 (") != std::string::npos);
    CHECK(ReadFile(kRepo / "hookshot" / "src" / "hos_coop_bosses.h").find("HOS_COOP_WRAP_BRAIN_VERB") != std::string::npos);
}

TEST_CASE("hookshot: the Multiplayer tab leads Hookshot's menu (patch 0012, hos_coop_menu.h)") {
    // Longshot 4: the module's tab is the game's own fifth pause tab (patches-v4 0017, v3 0030); Longshot 3's ImGui strip
    // (v3 0012, gpu/vk/hos_coop_menu.h) has no v4 twin. The bridge asks the module's page and its mouse hold.
    const std::string patch = V4("0017-coop-v4-native-screens.patch");
    CHECK(patch.find("hos_coop_bridge_sym(\"hos_coop_game_pause_page\")") != std::string::npos);
    CHECK(patch.find("hos_coop_bridge_sym(\"hos_coop_menu_mouse_held\")") != std::string::npos);
    CHECK(patch.find("hos_coop_bridge_sym(\"hos_coop_game_screen\")") != std::string::npos);
    // The module keeps the exports.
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
    // Longshot 3's ImGui help column picture (v3 0019's gpu/vk part) has no Longshot 4 twin (no ImGui menu). Its camera
    // half is patches-v4 0018: the bridge looks for the optional export, and the gameplay view asks it first.
    const std::string patch = V4("0018-coop-v4-view.patch");
    CHECK(patch.find("coop_sym(coop_module, \"hos_coop_view\")") != std::string::npos);
    CHECK(patch.find("+typedef int (*coop_view_fn)(double eye[3], double target[3]);   /* (hos_coop_view.h, patches-v4 0018) */") !=
          std::string::npos);
    CHECK(patch.find("+    if coop_view(view) || mod_view(view) {") != std::string::npos);
    CHECK(patch.find("+int hos_coop_view_hook(double *eye, double *target) {") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_menu_picture(int tab, HosCoopMenuPicture* out)") !=
          std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_view(double eye[3], double target[3])") != std::string::npos);
}

TEST_CASE("hookshot: the module may turn the player camera's yaw and pitch (patch 0040, hos_coop_turn.h)") {
    // patches-v4 0024 (v3 0040 + 0043): hos_coop_turn.h and hos_coop_turn_rules.h are hookshot/src's (the case "hookshot
    // v4: camera turn + wake and texture overrides keep v3's files"); the camera update asks the module first, whatever
    // the Mouse camera row, and writes the angles only by the rules (states 3 and 4, the pitch within the camera's limits).
    const std::string patch = V4("0024-coop-v4-camera-textures.patch");
    CHECK(NewFile(patch, "host/hos_coop_turn.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_turn.h"));
    CHECK(patch.find("+    coop_turn = (hos_coop_turn_fn)coop_sym(m, \"hos_coop_turn\");") != std::string::npos);
    CHECK(patch.find("+        if looks_like_camera(cam) && h.coop_turn(cam) {") != std::string::npos);
    CHECK(patch.find("+    if (r != 1 || !hos_coop_turn_apply(st, &yaw, &pitch, lo, hi)) return 0;") != std::string::npos);
    // (no game site: the camera update and the view are game-core's own calls)
    CHECK(patch.find("+++ b/game/sites/sites.toml") == std::string::npos);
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
    // patches-v4 0024 (v3 0043): the gameplay view wakes the camera; the module is asked with no angles, state -1.
    const std::string patch = V4("0024-coop-v4-camera-textures.patch");
    CHECK(patch.find("+        host_sys::mouse::camera::coop_wake();") != std::string::npos);
    CHECK(patch.find("+    const int want = coop_turn(NULL, NULL, -1);") != std::string::npos);
    CHECK(patch.find("+    if (want != 1) return;") != std::string::npos);
    CHECK(patch.find("+    if (*skip & NODE_SKIP_UPDATE) __atomic_fetch_and(skip, (char)~NODE_SKIP_UPDATE, __ATOMIC_SEQ_CST);") !=
          std::string::npos);
    CHECK(patch.find("+#define WAKE_AFTER_NS 50000000LL") != std::string::npos);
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

TEST_CASE("hookshot: the Discord status header in patch 0026 is hookshot/src's, and the module gives its line") {
    // Owner's rule: a co-op build's Discord status is always Squadala!'s. Longshot 4 (patches-v4 0021, v3 0026's rule):
    // Longshot's own Discord system mod is never looked at in a Squadala build, before any switch; the co-op module sends
    // Squadala!'s status itself (coop_discord_rpc.h: discord_rpc_test.cpp).
    const std::string patch = V4("0021-coop-v4-discord-off.patch");
    CHECK(patch.find("+pub const SQUADALA_OFF: &str = \"discord\";") != std::string::npos);
    CHECK(patch.find("+    if entry.name == SQUADALA_OFF {\n+        return true;") != std::string::npos);
    CHECK(FilesIn(patch) == 2);   // system.rs, and modtool's test that lists the system mods (new in v4.3.0)
    {   // the application's id: the kit's (tools/release/kit/scripts/discord_status.py APP_ID, its one place)
        const std::string kit = ReadFile(kRepo / "tools" / "release" / "kit" / "scripts" / "discord_status.py");
        const auto at = kit.find("\nAPP_ID = \"");
        REQUIRE(at != std::string::npos);
        const std::string id = kit.substr(at + 11, kit.find('"', at + 11) - (at + 11));
        CHECK(ReadFile(kRepo / "hookshot" / "src" / "coop_discord_rpc.h").find(id) != std::string::npos);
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
    // Longshot 4's Skip title screen is its own system mod (system/skip-title; patches-v4 0032 only keeps its setting over
    // a restart): no co-op hunk is left to read (v3 0028 changed Longshot 3's host/oot_autoload.c). The screens' order
    // (hos_skip_title.h) is skip_title_test.cpp's; the module still gives its hold.
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_title_hold(void) noexcept {") != std::string::npos);
    CHECK(V4("0032-coop-v4-run-keep.patch").find("system/skip-title:skip_title_screen") != std::string::npos);
    // No co-op patch adds a press of its own (hos_hid_tap is the host's press; the module's pad filter only takes
    // bits away: coop_title.cpp OnPad, coop_dbno.cpp).
    for (const auto& e : std::filesystem::directory_iterator(kRepo / "hookshot" / "patches-v4")) {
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
    // patches-v4 0024 (v3 0020): the header and the exe's side (the file texture_override_test.cpp builds) are
    // hookshot/src's; the bridge hands the two functions through host_sym; the renderer reads through the overlay.
    const std::string patch = V4("0024-coop-v4-camera-textures.patch");
    CHECK(NewFile(patch, "host/hos_coop_texture.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_texture.h"));
    CHECK(NewFile(patch, "host/coop_texture.c") == ReadFile(kRepo / "hookshot" / "src" / "coop_texture.c"));
    CHECK(patch.find("+    {\"hos_coop_texture_override\", (void *)hos_coop_texture_override},") != std::string::npos);
    CHECK(patch.find("+    coop_texture_made(o);") != std::string::npos);
    CHECK(patch.find("hos_coop_texture_gone(o);") != std::string::npos);
    CHECK(patch.find("+        x.overlay = (overlay_fn)look(\"hos_coop_texture_overlay\");") != std::string::npos);
    CHECK(patch.find("gpu/render/") == std::string::npos);
    // Nothing of the game is written: no game site, no guest write (only the pages marked for the renderers).
    CHECK(patch.find("+++ b/game/sites/sites.toml") == std::string::npos);
    // The module finds them by name and never writes the game's memory for a look.
    const std::string live = ReadFile(kRepo / "hookshot" / "src" / "coop_look_live.cpp");
    CHECK(live.find("look(\"hos_coop_texture_override\")") != std::string::npos);
    CHECK(live.find("CoopRuntime::Write") == std::string::npos);
}

TEST_CASE("hookshot: the sound wrap (patch 0014) is one row in 0005's table, its header hookshot/src's") {
    // patches-v4 0014 (v3 0014): one wrap site, the module's id; v4 carries the id in the row (no header copy).
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.soundEmit", HOS_COOP_WRAP_SOUND_EMIT, 0x440630);
    CHECK(Site(patch, "coop.wrap.soundEmit").find("v3 0014, wrap 24 (") != std::string::npos);
    // The id is free in the one wrap space (0005: 1-3, 0013: 4-5, 0010: 16-23).
    CHECK(HOS_COOP_WRAP_SOUND_EMIT > HOS_COOP_WRAP_EVENT_REQUEST);
    CHECK(HOS_COOP_WRAP_SOUND_EMIT < 64);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("if (id == HOS_COOP_WRAP_SOUND_EMIT) {") != std::string::npos);
}

TEST_CASE("hookshot: the pane text wrap (patch 0041) is one row in 0005's table, its header hookshot/src's") {
    // patches-v4 0014 (v3 0041): one wrap site, the module's id.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.paneText", HOS_COOP_WRAP_PANE_TEXT, 0x439520);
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
    // (Longshot 3's hos_coop_minimap_move.h hunk in host/oot_menu.c, v3 0068, has no Longshot 4 twin: no patches-v4 file
    // moves the minimap's groups; the rule's own checks below stay.)
    for (const auto& e : std::filesystem::directory_iterator(kRepo / "hookshot" / "patches-v4")) {
        INFO(e.path().filename().string());
        CHECK(ReadFile(e.path()).find("hos_coop_minimap_move.h") == std::string::npos);
    }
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
    // patches-v4 0014 (v3 0042): two wrap sites, the module's ids.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.paneBody", HOS_COOP_WRAP_PANE_BODY, 0x76a460);
    CheckWrapSite(patch, "coop.wrap.paneAlias", HOS_COOP_WRAP_PANE_ALIAS, 0x377a990);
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
    // patches-v4 0015 (v3 0029): one site and its C handler, one event naming the node (x0) and its actor (x9, just read
    // from [[[node + 8] + 8] + 0x1f0]).
    const std::string patch = V4("0015-coop-v4-world-hooks.patch");
    char call[96];
    std::snprintf(call, sizeof call, "+    hos_coop_world_event(%uu, c->x[0], c->x[9]);", HOS_COOP_WORLD_NODE_START);
    CHECK(patch.find(call) != std::string::npos);
    CHECK(HOS_COOP_WORLD_NODE_START >= HOS_COOP_WORLD_NEXT_FIRST);
    CHECK(HOS_COOP_WORLD_NODE_START <= HOS_COOP_WORLD_NEXT_LAST);
    // The push node's start (the module's BlockNode::kStartFn), after the actor's load; words checked.
    const std::string site = Site(patch, "coop.node.pushStart");
    REQUIRE_FALSE(site.empty());
    char fn[48];
    std::snprintf(fn, sizeof fn, "{ fn = \"f_%08llx\" }", static_cast<unsigned long long>(0x80020000ull + CoopWorld::BlockNode::kStartFn));
    CHECK(site.find(fn) != std::string::npos);
    CHECK(SiteMain(site) == 0x27517c0);
    CHECK(site.find("signature = \"f940f929 ") != std::string::npos);  // ldr x9, [x9, #0x1f0]
    CHECK(CoopWorld::BlockNode::kStartFn == 0x2751790);
    // Generic: no block-only event in the hook layer, and the world hook's header is 0005's (hookshot/src's).
    CHECK(patch.find("BLOCK") == std::string::npos);
    CHECK(patch.find("+++ b/host/hos_coop_world.h") == std::string::npos);
}

// Issue 264, piece 4 (the pause menu's Multiplayer tab): patch 0030 hands the module every menu screen's update and
// asks it which page the mouse's tab strip counts; with five tabs the mouse's zones follow co-op's layout.
TEST_CASE("hookshot: the game's menu screens reach the module, the mouse knows a fifth tab (patch 0030)") {
    // patches-v4 0017 (v3 0030): every menu screen's update (game-core's menu.update, before the screen's own) calls
    // hos_coop_game_screen_now; the mouse's tab strip asks hos_coop_game_pause_page_now.
    const std::string patch = V4("0017-coop-v4-native-screens.patch");
    REQUIRE_FALSE(patch.empty());
    CHECK(patch.find("+        unsafe { crate::ffi::hos_coop_game_screen_now(c, screen) }") != std::string::npos);
    CHECK(patch.find("+        unsafe { crate::ffi::hos_coop_game_pause_page_now() }") != std::string::npos);
    // The mouse: L and R past a fifth tab's number, five zones when the strip counts five, the module's page.
    CHECK(patch.find("+const TAB_L: i32 = 8;") != std::string::npos);
    CHECK(patch.find("+        if pause && strip_tabs() == 5 {") != std::string::npos);
    // (the fifth zone is a tab to step to only while the module has its page: -1 or 4; -2 without one)
    CHECK(patch.find("+        assert_eq!(tab_at_strip(1125.0, 1000.0, 5, -1), 4, \"usable: a tab to step to\");") != std::string::npos);
    CHECK(patch.find("+        assert_eq!(tab_at_strip(1125.0, 1000.0, 5, -2), -1, \"no module page: the pack keeps it hidden\");") !=
          std::string::npos);
    // The bridge asks the module's optional exports; without them, or with co-op off, nothing changes.
    CHECK(patch.find("+void hos_coop_game_screen_now(Ctx *c, uint64_t screen) {\n+    if (!enter()) return;") != std::string::npos);
    CHECK(patch.find("+int hos_coop_game_pause_page_now(void) {\n+    if (!enter()) return -2;") != std::string::npos);
    // No game site for it, the API header as it was.
    CHECK(patch.find("+++ b/host/hos_coop_api.h") == std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT void hos_coop_game_screen(void* ctx, uint64_t screen) noexcept {") !=
          std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_game_pause_page(void) noexcept {") != std::string::npos);
    CHECK(module.find("return g_on ? CoopPauseTab::MousePage() : -2;") != std::string::npos);   // (off: no page)
    // The menu mouse held off while co-op presses the game's buttons for the player (coop_auto_press.h): the menu's
    // mouse frame asks after taking its sample (the hunk's context: its !got return), so the sample is dropped (no hover moves the focus, no click later).
    CHECK(patch.find("hos_coop_bridge_sym(\"hos_coop_menu_mouse_held\")") != std::string::npos);
    CHECK(patch.find("hos_coop_menu_mouse_held_now") != std::string::npos);
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_menu_mouse_held(void) noexcept {") != std::string::npos);
    CHECK(module.find("return g_on && CoopTitle::MenuMouseHeld() ? 1 : 0;") != std::string::npos);
}

// build-nav-lock-seats-skip-title-0143: the local co-op seats are held during co-op's title load / way back to the title
// (patch 0091, patches-v4 0053: one more optional export), and skip title checks a press right before it chooses.
TEST_CASE("hookshot: the seats are held during co-op's menu runs, skip title rechecks a press (patch 0091, v4 0053)") {
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_seats_held(void) noexcept {") != std::string::npos);
    CHECK(module.find("return g_on && CoopNavLock::SeatsHeld(CoopGameClock::NowMs()) ? 1 : 0;") != std::string::npos);
    // patches-v4 0053 (v3 0091): the local co-op seats ask the module's optional export. (v3 0091's skip title recheck
    // was a hunk of Longshot 3's own oot_autoload.c; Longshot 4's skip title is its own system mod: no co-op hunk.)
    const std::string v4 = ReadFile(kRepo / "hookshot" / "patches-v4" / "0053-coop-v4-nav-lock-seats.patch");
    CHECK(v4.find("hos_coop_bridge_sym(\"hos_coop_seats_held\")") != std::string::npos);
    CHECK(v4.find("+int hos_coop_seats_held_now(void) {") != std::string::npos);
    CHECK(v4.find("+        const int menu = hos_input_held() || hos_coop_seats_held_now();") != std::string::npos);
}

TEST_CASE("hookshot: the save-load wraps (patch 0024) are four rows in 0005's table, their header hookshot/src's") {
    // patches-v4 0014 (v3 0024): four wrap sites, the module's ids, free in the one wrap space.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.saveLoaded", HOS_COOP_WRAP_SAVE_LOADED, 0x32d8690);
    CheckWrapSite(patch, "coop.wrap.saveLoadStart", HOS_COOP_WRAP_SAVE_LOAD_START, 0x32c1db0);
    CheckWrapSite(patch, "coop.wrap.tempLoadStart", HOS_COOP_WRAP_TEMP_LOAD_START, 0x32c2080);
    CheckWrapSite(patch, "coop.wrap.gameOverSave", HOS_COOP_WRAP_GAME_OVER_SAVE, 0x32bbce0);
    for (const unsigned id : {HOS_COOP_WRAP_SAVE_LOADED, HOS_COOP_WRAP_SAVE_LOAD_START, HOS_COOP_WRAP_TEMP_LOAD_START,
                              HOS_COOP_WRAP_GAME_OVER_SAVE}) {
        CHECK(id > HOS_COOP_WRAP_ACTION_VERB);
        CHECK(id < 16);
    }
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("CoopSave::NoteGameSaveLoad(id != HOS_COOP_WRAP_SAVE_LOADED)") != std::string::npos);
    CHECK(module.find("CoopSave::NoteGameOverSave()") != std::string::npos);
    CHECK(module.find("(level.wraps >> HOS_COOP_WRAP_GAME_OVER_SAVE & 1) != 0") != std::string::npos);
    CHECK(module.find("CoopSave::SetNativeSaveLoads(loads)") != std::string::npos);
}

TEST_CASE("hookshot: Longshot's own menu opens by a want, not a posted key (patch 0037, player report 261)") {
    // (Longshot 3's ImGui want, v3 0037's HOS_COOP_MENU_WANT_LONGSHOT, has no v4 twin: on v4 the module calls the game's
    // game_insert_menu_show through host_sym: the case "Longshot Settings on v4 opens the Insert menu through host_sym
    // (patches-v4 0045)".)
    CHECK(V4("0045-coop-v4-longshot-menu.patch").find("game_insert_menu_show") != std::string::npos);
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
    // patches-v4 0058 (v3 0039 on Longshot 4): the menu's pads come from the host with no front test; the host decides
    // which are the game's (hos_pad_raw), in front and behind through one function: Longshot's own pads_for_game from
    // v4.3.0 on (its host/tests/pads runs it), so the patch adds no function of its own.
    const std::string patch = V4("0058-coop-v4-menu-pads-behind.patch");
    CHECK(patch.find("\n+static uint64_t pads_") == std::string::npos);
    // The host: behind other windows the pads take the menu's path, or none at all.
    CHECK(patch.find("\n             pads_for_game(buttons, stick, ps, NULL);") != std::string::npos);
    CHECK(patch.find("+        // (oot-remake-multiplayer, patch-v4 0058) the pads with no focus test") != std::string::npos);
    CHECK(patch.find("\n+        let pads = i.pad;") != std::string::npos);
    CHECK(patch.find("+        } else InterlockedExchange(&pad_raw_now, 0);") != std::string::npos);
    // Only what the Linux AppImage ships (no tests/): the patch's test is ours.
    CHECK(patch.find("diff --git a/tests/") == std::string::npos);
    CHECK(ReadFile(kRepo / "tools" / "hookshot" / "tests" / "test_menu_pads_behind_v4.py").find("pads_for_game") !=
          std::string::npos);
}

TEST_CASE("hookshot: the boss orders wrap (patch 0036) is one row in 0005's table, its header hookshot/src's") {
    // patches-v4 0014 (v3 0036): one wrap site, the module's id and the function it answers for.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.bossOrder", HOS_COOP_WRAP_BOSS_ORDER, CoopBossOrders::addr::kReceive);
    // Free in the one wrap space (0005: 1-3, 0013: 4-5, 0024: 6-9, 0010: 16-23, 0014: 24).
    CHECK(HOS_COOP_WRAP_BOSS_ORDER > HOS_COOP_WRAP_GAME_OVER_SAVE);
    CHECK(HOS_COOP_WRAP_BOSS_ORDER < 16);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("id == HOS_COOP_WRAP_BOSS_ORDER && phase == 0") != std::string::npos);
    CHECK(module.find("t.OnReceive(x[0], actor, type, payload, t_own_call)") != std::string::npos);
    CHECK(module.find("WrapIn(HOS_COOP_WRAP_BOSS_ORDER) && Env(\"LICHII_COOP_BOSS_ORDERS\") != \"0\"") !=
          std::string::npos);
}

TEST_CASE("hookshot: Ganondorf's floor tiles wrap (patch 0081, patches-v4 0031) is one row more, its header hookshot/src's") {
    // (v3 0081's table row is v4's wrap site below, its function the module's kTileReceive.)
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
    // Free in the one wrap space: 11 is 0081's, 12-15 were unused (16-23 the pads').
    CHECK(HOS_COOP_WRAP_POSE_WORLD == HOS_COOP_WRAP_BOSS_TILE + 1);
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
    // patches-v4 0014 (v3 0046): one wrap site, the module's id.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.crawlRoom", HOS_COOP_WRAP_CRAWL_ROOM, 0x301ac50);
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
    // patches-v4 0012 (v3 0049): an entry site on the same function (can_return): the module's 1 answers the request with
    // x0 = 1 ("played"), 0 runs the game's play; the id it sends is the module's.
    const std::string patch = V4("0012-coop-v4-pose-play.patch");
    const std::string site = Site(patch, "coop.posePlay");
    REQUIRE_FALSE(site.empty());
    CHECK(SiteMain(site) == 0x2022a0);
    CHECK(site.find("can_return = true") != std::string::npos);
    char handler[96];
    std::snprintf(handler, sizeof handler, "+int hos_coop_site_pose_play(Ctx *c) { return pose_site(c, %uu); }", HOS_COOP_WRAP_POSE_PLAY);
    CHECK(patch.find(handler) != std::string::npos);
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
    // patches-v4 0012 (v3 0057): an entry site on the same function (can_return): the module's 1 answers the request with
    // x0 = 1 ("played"), 0 runs the game's play; the id it sends is the module's.
    const std::string patch = V4("0012-coop-v4-pose-play.patch");
    const std::string site = Site(patch, "coop.posePlay2");
    REQUIRE_FALSE(site.empty());
    CHECK(SiteMain(site) == 0xace1b0);
    CHECK(site.find("can_return = true") != std::string::npos);
    char handler[96];
    std::snprintf(handler, sizeof handler, "+int hos_coop_site_pose_play2(Ctx *c) { return pose_site(c, %uu); }", HOS_COOP_WRAP_POSE_PLAY_2);
    CHECK(patch.find(handler) != std::string::npos);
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
    // patches-v4 0014 (v3 0058): one wrap site, the module's id.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.equipSkip", HOS_COOP_WRAP_EQUIP_SKIP, 0x2df6c80);
    CHECK(HOS_COOP_WRAP_EQUIP_SKIP == 39);  // the next id after 0057's 38; in the hello's 64 bits
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_EQUIP_SKIP && phase == 0) {");
    REQUIRE(from != std::string::npos);
    const std::size_t to = module.find("if ((id == HOS_COOP_WRAP_POSE_PLAY", from);
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    // The EquipmentUser's actor (+0x18) and the Director's published actors, else the actor's name; no write.
    CHECK(branch.find("x[0] + 0x18") != std::string::npos);
    CHECK(branch.find("TheDirector().DressedByUsOrNew(guest, actor)") != std::string::npos);  // (a new copy too, by name)
    CHECK(branch.find("return 0;") < branch.find("return 1;"));  // (everything else runs the game's equip)
    CHECK(branch.find("Write(") == std::string::npos);
    CHECK(branch.find("find(\"") == std::string::npos);
    CHECK(module.find("WrapIn(HOS_COOP_WRAP_EQUIP_SKIP)") != std::string::npos);  // the hello's log line
}

TEST_CASE("hookshot: the event pause (patch 0067, design-pause-run-v2 phase 1): two rows after 0059's, first in the wrap, passes through when not in force") {
    // patches-v4 0014 (v3 0067): two wrap sites (the pause and its quick form), the module's ids.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.eventPause", HOS_COOP_WRAP_EVENT_PAUSE, 0xa6740);
    CheckWrapSite(patch, "coop.wrap.eventPauseQuick", HOS_COOP_WRAP_EVENT_PAUSE_QUICK, 0xa66a0);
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

TEST_CASE("hookshot: the PvP stun asks with the crawl's own-ask of our Link, no copy kept (fix-stale-ai-node-new-link-0152)") {
    // A node kept by the stun outlived its Link over a scene change or a save load. The crawl forgets it with the Link.
    const std::string stun = ReadFile(kRepo / "lichii" / "hook" / "coop_pvp_stun_game.cpp");
    const std::size_t from = stun.find("struct State {");
    REQUIRE(from != std::string::npos);
    const std::string state = stun.substr(from, stun.find("\n};", from) - from);
    CHECK(state.find("node") == std::string::npos);
    CHECK(state.find("bsa") == std::string::npos);
    CHECK(stun.find("TheCrawl().LinkAsk()") != std::string::npos);
    CHECK(stun.find("RequestFromAction(action, own.node)") != std::string::npos);
    CHECK(stun.find("c.x[0] = own.bsa;") != std::string::npos);
}

TEST_CASE("hookshot: the camera switcher (patch 0064, cam-shake-0131) is one row after 0059's, the Crawl bit is set there, on the game's thread") {
    // patches-v4 0014 (v3 0064): one wrap site, the module's id.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.crawlCamera", HOS_COOP_WRAP_CRAWL_CAMERA, 0x27bf960);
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
    // patches-v4 0014 (v3 0066): one wrap site, the module's id.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.itemStep", HOS_COOP_WRAP_ITEM_STEP, 0x30150a0);
    CHECK(HOS_COOP_WRAP_ITEM_STEP == 42);  // the next id after 0064's 41; in the hello's 64 bits
    // The patch says plainly that the skip also skips the step's two entry checks.
    CHECK(Site(patch, "coop.wrap.itemStep").find("0x573ee0 / 0x5741f0") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t from = module.find("if (id == HOS_COOP_WRAP_ITEM_STEP && phase == 0) {");
    REQUIRE(from != std::string::npos);
    const std::size_t to = NextWrapBranch(module, from);
    REQUIRE(to != std::string::npos);
    const std::string branch = module.substr(from, to - from);
    // The item object's actor (+0x110) and the Director's published actors, else the actor's name; no write to the game.
    CHECK(branch.find("x[0] + 0x110") != std::string::npos);
    CHECK(branch.find("TheDirector().DressedByUsOrNew(guest, actor)") != std::string::npos);  // (a new copy too, by name)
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
    // patches-v4 0079 (v3 0098): one wrap site, the module's id; the header is hookshot/src's; the bridge calls the module
    // for it only while a copy context note is open (the "open" word).
    const std::string patch = V4("0079-coop-v4-item-read.patch");
    CHECK(NewFile(patch, "host/hos_coop_item_read.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_item_read.h"));
    CheckWrapSite(patch, "coop.itemRead", HOS_COOP_WRAP_ITEM_READ, 0x17b6e0);
    CHECK(HOS_COOP_WRAP_ITEM_READ == 59);  // 56-58 claimed by the horse guard; in the hello's 64 bits
    CHECK(patch.find("+    if (id == HOS_COOP_WRAP_ITEM_READ && !hos_coop_item_read_open()) return 0;") != std::string::npos);
    CHECK(patch.find("__atomic_load_n(&m->open, __ATOMIC_RELAXED)") != std::string::npos);
    CHECK(patch.find("COOP_BITS(53, 55) | (1ull << 59);") != std::string::npos);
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
    // patches-v4 0014 (v3 0069): one wrap site, the module's id.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.eventVeto", HOS_COOP_WRAP_EVENT_VETO, 0xe559b0);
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
    // patches-v4 0014 (v3 0070): one wrap site, the module's id.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.killCount", HOS_COOP_WRAP_KILL_COUNT, 0x94ba80);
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
    // patches-v4 0042 (v3 0086): one wrap site, the module's id.
    const std::string patch = V4("0042-coop-v4-navi-pick.patch");
    CheckWrapSite(patch, "coop.wrap.naviPick", HOS_COOP_WRAP_NAVI_PICK, 0xbc3e0);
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
    // patches-v4 0014 (v3 0075): one wrap site, the module's id.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.naviPos", HOS_COOP_WRAP_NAVI_POS, 0x467340);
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
    // patches-v4 0013 (v3 0065): game-core's Link test (debug.rs is_link), the per-player tools' one way in.
    const std::string patch = V4("0013-coop-v4-lift-link.patch");
    CHECK(patch.find("+    if !is_link(actor, components) {") != std::string::npos);
    CHECK(patch.find("-        || !crate::session::is_player(movement - layout::MOVEMENT_IN_PLAYER)") != std::string::npos);
    // The component slots (Life, then Player) come first; the shipped fixed offset only last.
    const std::size_t slots = patch.find("+    for slot in [0x2b8u64, 0x358] {");
    const std::size_t shipped = patch.find("+        && crate::session::is_player(movement - layout::MOVEMENT_IN_PLAYER)");
    REQUIRE(shipped != std::string::npos);
    REQUIRE(slots != std::string::npos);
    CHECK(slots < shipped);
    CHECK(patch.find("+        if block == 0 || !crate::session::is_player(block) {\n+            continue;") != std::string::npos);
    // The slots are the module's own (the native-player probe's Life and Player parts).
    const std::string native = ReadFile(kRepo / "lichii" / "hook" / "coop_native_player.h");
    CHECK(native.find("kPartLife = 0x2b8;") != std::string::npos);
    CHECK(native.find("kPartPlayer = 0x358;") != std::string::npos);
}

TEST_CASE("hookshot: the game's AS slot play (patch 0059, row 44) is one row after 0051's, skipped on our held Link's controller, slot 0") {
    // patches-v4 0012 (v3 0059): an entry site on the same function (can_return): the module's 1 answers the request with
    // x0 = 1 ("played"), 0 runs the game's play; the id it sends is the module's.
    const std::string patch = V4("0012-coop-v4-pose-play.patch");
    const std::string site = Site(patch, "coop.poseSlot");
    REQUIRE_FALSE(site.empty());
    CHECK(SiteMain(site) == 0x2028f0);
    CHECK(site.find("can_return = true") != std::string::npos);
    char handler[96];
    std::snprintf(handler, sizeof handler, "+int hos_coop_site_pose_slot(Ctx *c) { return pose_site(c, %uu); }", HOS_COOP_WRAP_POSE_SLOT);
    CHECK(patch.find(handler) != std::string::npos);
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
    // patches-v4 0014 (v3 0051): one wrap site, the module's id.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.attentionPick", HOS_COOP_WRAP_ATTENTION_PICK, 0x206d80);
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
    // patches-v4 0014 (v3 0054): one wrap site, the module's id.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.naviGlow", HOS_COOP_WRAP_NAVI_GLOW, 0x105f60);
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
    // patches-v4 0014 (v3 0055): one wrap site, the module's id.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.crawlTurn", HOS_COOP_WRAP_CRAWL_TURN, 0x27d3640);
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
    // patches-v4 0014 (v3 0056): one wrap site, the module's id.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.steerMove", HOS_COOP_WRAP_STEER_MOVE, 0x9352f0);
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
    // patches-v4 0014 (v3 0045): three wrap sites, the module's ids and the functions its probe knows.
    const std::string patch = V4("0014-coop-v4-world-wraps.patch");
    CheckWrapSite(patch, "coop.wrap.shooterPrepare", HOS_COOP_WRAP_SHOOTER_PREPARE, CoopShooterProbe::addr::kPrepare);
    CheckWrapSite(patch, "coop.wrap.shooterShoot", HOS_COOP_WRAP_SHOOTER_SHOOT, CoopShooterProbe::addr::kShoot);
    CheckWrapSite(patch, "coop.wrap.shooterSleep", HOS_COOP_WRAP_SHOOTER_SLEEP, CoopShooterProbe::addr::kSleep);
    // Free in the one wrap space (0042: 26-27, 0044 on another branch: 11), and in the hello's 64 bits.
    CHECK(HOS_COOP_WRAP_SHOOTER_PREPARE == 28);
    CHECK(HOS_COOP_WRAP_SHOOTER_SLEEP < 64);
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
    CHECK(branch.find("table.OnCall(read, kind, x[0], x[1], x[2], t_own_call, &s, write,", guest) != std::string::npos);
    CHECK(branch.find("write", branch.find("&s, write,") + 10) == std::string::npos);  // used once
    // The table uses it only for a copy that has the owner's list (after the owner's and the not-started returns),
    // only in its own prepare (the prepare params' asked record and place: twinrova-286) and its own shoot (the
    // shoot params' key, record and place: the owner's shot record; design-ganon-copy-shots-0144: its other plain
    // words, when the node's class is the owner's).
    const std::string table = ReadFile(kRepo / "lichii" / "hook" / "coop_boss_shooter_table.cpp");
    std::vector<std::size_t> writes;
    for (auto at = table.find("write("); at != std::string::npos; at = table.find("write(", at + 1)) {
        writes.push_back(at);
    }
    REQUIRE(writes.size() == 7);
    CHECK(starts(table, writes[0], "write(x1 + addr::kPrepareIndex, &f.shot.asked, 4)"));
    CHECK(starts(table, writes[1], "write(x1 + addr::kPrepareTail, f.shot.tail.data(), kPrepareTailSize)"));
    CHECK(starts(table, writes[2], "write(x1 + addr::kShootKey, &f.shot.key, 4)"));
    CHECK(starts(table, writes[3], "write(x1 + addr::kShootIndex, &index, 4)"));
    CHECK(starts(table, writes[4], "write(x1 + addr::kShootTail, f.shot.tail.data(), kShootTailSize)"));
    CHECK(starts(table, writes[5], "write(x1 + addr::kShootPlain, b->plain.data(), kHead)"));
    CHECK(starts(table, writes[6], "write(x1 + addr::kShootPlain + kRest, b->plain.data() + kRest, b->plain.size() - kRest)"));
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
    CHECK(writes[6] < table.find("void Table::OnDone("));  // all in OnCall
}

TEST_CASE("hookshot: on Linux the exe exports every function the module finds in it by name") {
    // The module finds the exe's functions through host_sym first (coop_host_sym.h; Longshot 4's Linux link exports
    // hos_posix_* alone): every name it looks for is a host_sym row of a patches-v4 file, or one of the two the Linux link
    // exports by name (patches-v4 0017: the menu state and the HUD refresh, coop_map_page.cpp FindExport).
    std::vector<std::string> names;
    const auto collect = [&names](const std::string& text, const std::string& before) {
        for (auto at = text.find(before); at != std::string::npos; at = text.find(before, at + 1)) {
            const auto start = at + before.size();
            names.push_back(text.substr(start, text.find('"', start) - start));
        }
    };
    collect(ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp"), "CoopHostSym::Find(\"");
    const std::string pads = ReadFile(kRepo / "hookshot" / "src" / "hos_coop_pads.h");
    for (const char* d : {"#define HOS_COOP_PAD_INFO \"", "#define HOS_COOP_PAD_READ \"", "#define HOS_COOP_PAD_TAKE \""}) {
        collect(pads, d);
    }
    collect(ReadFile(kRepo / "hookshot" / "src" / "coop_look_live.cpp"), "look(\"");
    CHECK(names.size() >= 11);
    std::string rows;
    for (const auto& e : std::filesystem::directory_iterator(kRepo / "hookshot" / "patches-v4")) rows += ReadFile(e.path());
    for (const auto& name : names) {
        CAPTURE(name);
        CHECK(rows.find("{\"" + name + "\", (void *)") != std::string::npos);
    }
    const std::string screens = V4("0017-coop-v4-native-screens.patch");
    for (const char* name : {"hos_coop_menu_state", "hos_coop_hud_refresh"}) {
        CAPTURE(name);
        CHECK(screens.find(std::string("+                \"-Wl,--export-dynamic-symbol=") + name + "\".into(),") != std::string::npos);
    }
}

TEST_CASE("hookshot: typing in a co-op field keeps the keyboard from the menu (patch 0022), Insert and F1 stay the menu's") {
    // Longshot 4 (patches-v4 0041; v3 0022's ImGui menu has no v4 twin): while the module types (hos_coop_keys_taken) the
    // game reads no keys and no folder mod takes a typed letter as its action; the window offers keys to the module only
    // while the Insert menu is closed, so the menu keeps its own keys.
    const std::string patch = V4("0041-coop-v4-typing-keys.patch");
    REQUIRE_FALSE(patch.empty());
    CHECK(patch.find("+    if (hos_input_held() || hos_popout_focused() || hos_coop_keys_taken()) return 1;") != std::string::npos);
    CHECK(patch.find("!menu_open && !hos_text_focus() && hos_coop_key((unsigned)wp,") != std::string::npos);
    CHECK(patch.find("!menu_open && !hos_text_focus() && hos_coop_key((unsigned)cvk,") != std::string::npos);
    // the module says so while a field of its tab is typed into
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT int hos_coop_keys_taken(void) {") != std::string::npos);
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
    CHECK(frame.find("save::rejoined_in_game(g_decided, g_ended, connected, FolderBusyLocked())") != std::string::npos);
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
    CHECK(in_game.find("save::keeps_group_save(save::is_coop_dir(StoryDirLocked()), OthersIn(client))") != std::string::npos);
    CHECK(frame.find("HomeFrame();\n    PendingFrame();") != std::string::npos);
    CHECK(frame.find("save::home_due(") == std::string::npos);
    const std::string home = body("void HomeFrame() {");
    // remount-leave: every session end goes through OverLocked (SwitchFrame's `over`, and SoloFrame with no session:
    // the menu's Leave drops the session, so its frame never ran again); SoloFrame then goes home on the title.
    CHECK(frame.find("if (over) OverLocked();") != std::string::npos);
    CHECK(frame.find("save::decide_again(") == std::string::npos);
    const std::string over = body("void OverLocked() {");
    CHECK(over.find("save::decide_again(g_decided, true, FolderBusyLocked())") != std::string::npos);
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
    CHECK(pending.find("const bool safe = KeepGroupLocked(g_pending, true, true);", first) <
          pending.find("safe ? save::clear_coop_slots(g_pending) : 0", first));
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
    // build-trial-start-cooldown-0144: our own ask (a Trial Start) is told each answer of the gate, read by
    // CoopSave::OwnAutoSaveWait: its window ended, taken, step 2 at once (and it ends), and the cooldown measured too
    CHECK(ask.find("if (test) CoopSave::NoteOwnAutoSave(CoopSave::OwnAutoSave::Gate::ended);") <
          ask.find("base + kRequestAutoSave"));
    CHECK(ask.find("if (test) CoopSave::NoteOwnAutoSave(CoopSave::OwnAutoSave::Gate::taken);") !=
          std::string::npos);
    const auto own_off_at = ask.find("if (test && step == Refusal::off) {");
    REQUIRE(own_off_at != std::string::npos);
    CHECK(ask.find("CoopSave::NoteOwnAutoSave(CoopSave::OwnAutoSave::Gate::off);", own_off_at) <
          ask.find("return end(nullptr);", own_off_at));
    CHECK(ask.find("CoopSave::NoteOwnAutoSave(step == Refusal::cooldown ? Gate::cooldown : Gate::other, left);") !=
          std::string::npos);
    CHECK(ask.find("if (test) return;") == std::string::npos);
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
                    "!g_trial && !g_played.new_game(g_in_game, g_title_seen);") != std::string::npos);
    CHECK(save.find("if (!g_in_game) return own ? SaveRequest::test : SaveRequest::none;") <
          save.find("if (g_planner.take_save_request()) return SaveRequest::guests;"));
    // (the test commands' autosave and a Trial Start ask only off the title, and only where the call exists)
    CHECK(save.find("if (!g_save_requests || OnTitleLocked()) return false;") != std::string::npos);
    // (the calc thread's every-frame look takes no lock: an atomic set when an ask opens a round)
    const auto take = save.find("SaveRequest TakeSaveRequest() {");
    REQUIRE(take != std::string::npos);
    CHECK(save.find("if (!g_save_request_due.exchange(false, std::memory_order_acq_rel)) return SaveRequest::none;",
                    take) <
          save.find("std::lock_guard lock(g_mutex);", take));
    CHECK(save.find("if (fresh && !open) g_save_request_due.store(true, std::memory_order_release);") !=
          std::string::npos);
    CHECK(save.find(": send.fresh ? save::newest_slot(story)") != std::string::npos);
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
    // Longshot 4 tracks the screens on every platform itself (game-core menus.rs); patches-v4 0017 (v3 0018) gives the
    // module the menu state and the HUD refresh on both: exported from the exe (dllexport on Windows) and named in the
    // Linux link, so hos_coop_menu_state says in_menu/paused for Linux players too (issue 150).
    const std::string patch = V4("0017-coop-v4-native-screens.patch");
    REQUIRE_FALSE(patch.empty());
    CHECK(patch.find("+COOP_EXPORT int hos_coop_menu_state(void *out) { return game_coop_menu_state(out); }") != std::string::npos);
    CHECK(patch.find("+COOP_EXPORT int hos_coop_hud_refresh(void) { return game_coop_hud_refresh(); }") != std::string::npos);
    CHECK(patch.find("+                \"-Wl,--export-dynamic-symbol=hos_coop_menu_state\".into(),") != std::string::npos);
    CHECK(patch.find("+                \"-Wl,--export-dynamic-symbol=hos_coop_hud_refresh\".into(),") != std::string::npos);
    // no hunk on Longshot's tests/
    CHECK(patch.find("diff --git a/tests/") == std::string::npos);
}

TEST_CASE("hookshot: our patches call game functions as main + offset, never a bare 0x8 address (patch 0018's HUD refresh)") {
    // Patch 0018 called the HUD refresh at 0x833e4200: main's offset 0x33e4200 put on 0x80000000 (rtld's base), not on
    // main's 0x80020000. That is the middle of f_833e4190, so a64_lookup found nothing, guest_call gave 0 and the
    // refresh (rows 63/76) never ran while hud_refreshes still counted. No line a patch adds calls guest_call or
    // a64_lookup with a bare 0x8... literal: a function is named by a constant written as main + offset.
    const std::string bridge = V4("0002-coop-v4-frame-sites.patch");
    REQUIRE(bridge.find("+    api.main_base = 0x80020000ULL;") != std::string::npos);   // (the main the offsets are on)
    std::size_t patches = 0;
    for (const auto& entry : std::filesystem::directory_iterator(kRepo / "hookshot" / "patches-v4")) {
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
    // The HUD refresh on Longshot 4 (patches-v4 0017, v3 0018): game-core's GameFn main + 0x33e4200 (f_83404200),
    // looked up first; counted only when it ran.
    const std::string patch = V4("0017-coop-v4-native-screens.patch");
    CHECK(patch.find("+pub const HUD_REFRESH: GameFn = GameFn(0x8340_4200);") != std::string::npos);
    static_assert(0x80020000ull + 0x33e4200ull == 0x83404200ull);
    CHECK(patch.find("GameFn(0x833e_4200)") == std::string::npos);
    CHECK(patch.find("+    let f = call::fixed(layout::HUD_REFRESH, \"the HUD's refresh\")?;") != std::string::npos);
}

TEST_CASE("hookshot: co-op's log lines stay out of Longshot's crash report (patch 0027), its header hookshot/src's") {
    // patches-v4 0025 (v3 0027): the rule is the crash crate's (crash::coop::private, v3's host/hos_coop_crash.h rule in
    // Rust, its cases its own Rust tests); both readers of the run log skip such a line.
    const std::string patch = V4("0025-coop-v4-crash-report.patch");
    CHECK(patch.find("+        if crash::coop::private(&String::from_utf8_lossy(&line)) {") != std::string::npos);
    CHECK(patch.find("+                continue; // (patch-v4 0025; a pre-crash line's too, coop::private)") != std::string::npos);
    CHECK(patch.find("+pub fn private(line: &str) -> bool {") != std::string::npos);
    // The module's own C copy of the rule (hookshot/src/hos_coop_crash.h) keeps v3's cases:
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
    // patches-v4 0025 (v3 0027).
    const std::string patch = V4("0025-coop-v4-crash-report.patch");
    // Every address empty, so the build's stamp has none and a sender has nowhere to send (no Report automatically, no
    // silent send, no performance post).
    CHECK(patch.find("\n+crash_reports =\n") != std::string::npos);
    CHECK(patch.find("\n-crash_reports = https://") != std::string::npos);
    CHECK(patch.find("\n+perf_reports =\n") != std::string::npos);
    for (const char* key : {"crash_reports", "crash_issue", "perf_reports"})
        CHECK(patch.find(std::string("\n+") + key + " = http") == std::string::npos);
    // The release label is always false.
    CHECK(patch.find("-        c.release = facts::release(&c.bare_version, &source, &stamp_source);") != std::string::npos);
    CHECK(patch.find("A co-op build is never a Longshot release") != std::string::npos);
    // No performance summary is measured or written.
    CHECK(patch.find("+    if (true) return false;") != std::string::npos);
    // Report manually opens co-op's page, not Longshot's issue form.
    CHECK(patch.find("+pub const ISSUES: &str =\n+    \"https://github.com/daurosk/oot-remake-multiplayer/") != std::string::npos);
    CHECK(std::string(HOS_COOP_CRASH_REPORT_PAGE).rfind("https://github.com/daurosk/oot-remake-multiplayer/", 0) == 0);
    CHECK(patch.find("reporting a problem in your browser (this is a co-op build: not Longshot's to fix; patch-v4 0025)") !=
          std::string::npos);
    // (a player, 2026-11-24, took Report manually for a sent report) Both endings say nothing was sent and how
    // to send it: /bugreport with the kit's collect-logs zip.
    CHECK(patch.find("+pub const SEND_YOURSELF: &str = \"Nothing has been sent: send it yourself, as that page says (/bugreport") !=
          std::string::npos);
    CHECK(patch.find("+        s.push_str(&format!(\"Open {ISSUES}. {SEND_YOURSELF}\"));") != std::string::npos);
}

TEST_CASE("hookshot: no patch logs a microphone, pad, player or server name outside co-op's own lines") {
    // A line our patches add to Longshot's log reaches its crash report unless it is co-op's ("coop..."; patch 0027).
    // So a name a player chose or a device carries goes only into co-op's own lines (the device's own connect line is
    // Longshot's).
    static const char* const kNames[] = {"voice_name", "named ? name", "hos_sdl_pad_name", "nickname", "server", "src->want",
                                         "sel_name", "dev_names"};
    for (const auto& entry : std::filesystem::directory_iterator(kRepo / "hookshot" / "patches-v4")) {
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
    // patches-v4 0023 (v3 0009 + 0033): the voice's log lines are co-op's own, fixed words; 0029 (v3 0015): the pad's
    // number without its name.
    const std::string voice = V4("0023-coop-v4-voice.patch");
    CHECK(voice.find("+    hos_log(\"coop voice: on (the voices in the game's final mix)\");") != std::string::npos);
    const std::string pads = V4("0029-coop-v4-pads-split.patch");
    CHECK(pads.find("hos_log(\"hid: that controller is pad %d%s\", n, shared ? \"\" : \" (this game's own numbering)\");") !=
          std::string::npos);
    // A game behind other windows leaves the camera to its pad, in every keyboard mode: the mouse camera's last angles
    // are never put back over the right stick or the game's own follow.
    CHECK(pads.find("+        hos_mouse_native_stick(1);\n         game_walk_read(0, 0);") != std::string::npos);
    CHECK(pads.find("+        if (hos_input_keyboard_mode() == 2) hos_mouse_native_stick(1);") == std::string::npos);
    CHECK(pads.find("+        hos_mouse_native_stick(stick[2] != 0 || stick[3] != 0);") == std::string::npos);
}

TEST_CASE("hookshot: a picked Steam Controller is its real pad and Steam's stand-in together (player report 202)") {
    // Under Steam Input a Valve pad is two pads in SDL's list: the real one gives motion only, Steam's stand-in its
    // buttons. Picking the one named after the controller in Settings' Controller row left a game with no buttons.
    const std::string pads = V4("0029-coop-v4-pads-split.patch");   // (v3 0015 + 0016 on Longshot 4)
    // Only the real Valve pad (motion only) pairs, and only with exactly one stand-in open: two players' pads under
    // Steam Input (two stand-ins: PlayStation, Switch Pro, Xbox) never merge, each counts by its own number.
    CHECK(pads.find("+static int stand_in_pad(int i) { return pads[i].gc && steam_pads_stand_in(pads[i].vendor, pads[i].product, "
                    "pads[i].steam); }") != std::string::npos);
    CHECK(pads.find("+    if (picked < 0 || !(valve_real(picked) || stand_in_pad(picked))) return 0;\n"
                    "+    if (stand_ins != 1) {") != std::string::npos);
    CHECK(pads.find("+    return stand_in_pad(picked) ? valve_real(i) : stand_in_pad(i);") != std::string::npos);
    CHECK(pads.find("steam_side(") == std::string::npos);   // (ad2857c8's rule: every stand-in counted together)
    CHECK(pads.find("+    return !pick || pad_rank[i] == pick;") == std::string::npos);
    // Every user of the pick goes through pad_counts (buttons, motion; the local pads keep their own rule).
    CHECK(pads.find("+            if (!pad_counts(i) && !taken) {") != std::string::npos);
    CHECK(pads.find("pad_counts(i) && !pad_taken(i) &&") != std::string::npos);
    CHECK(pads.find("+        if (pads[i].gc && (uint32_t)pads[i].id == hid_pad && pad_counts(i)) hid_ours = 1;") != std::string::npos);
}

TEST_CASE("hookshot: the Insert menu files nothing with Longshot in a co-op build (patch 0027)") {
    // patches-v4 0025 (v3 0027): Bug report opens co-op's page, not Longshot's issue chooser or its game-problem form;
    // co-op's lines out of the copied logs; Save my pipeline list (Longshot issue 14) never shown, so never pressed.
    const std::string patch = V4("0025-coop-v4-crash-report.patch");
    CHECK(patch.find("-const ISSUES: &str = \"https://git.magicbean.dev/") != std::string::npos);
    CHECK(patch.find("+const ISSUES: &str = crash::names::ISSUES;") != std::string::npos);
    CHECK(patch.find("check(\"crash::coop::private(\" in bug and \"const ISSUES: &str = crash::names::ISSUES;\" in bug,") !=
          std::string::npos);
    CHECK(patch.find("+hideWhen = \"status.pipelineList >= 0\"") != std::string::npos);
    // No patch adds a Longshot issue, form or telemetry address anywhere (0025's own guards name them as strings).
    for (const auto& entry : std::filesystem::directory_iterator(kRepo / "hookshot" / "patches-v4")) {
        if (entry.path().extension() != ".patch") continue;
        std::istringstream lines(ReadFile(entry.path()));
        for (std::string line; std::getline(lines, line);) {
            if (line.rfind("+", 0) != 0 || line.rfind("+++", 0) == 0) continue;
            INFO(entry.path().filename().string() << ": " << line);
            CHECK((line.find("https://git.magicbean.dev") == std::string::npos));
            CHECK((line.find("https://data-services.magicbean.dev") == std::string::npos));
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
    // patches-v4 0022 (v3 0008): a remount of the folder already mounted copies it again when nothing is open or unpublished.
    const std::string p0008 = V4("0022-coop-v4-host-save.patch");
    CHECK(p0008.find("+    if (coop_restage && live && s && coop_same_dir(s->committed, committed)) {") != std::string::npos);
    CHECK(p0008.find("+        if (!s->handles && !s->writers && !s->notes && !s->deleted && !s->lost) {") !=
          std::string::npos);
    const auto later = save.find("if (g_root && g_remount && save::is_coop_dir(StoryDirLocked())) {");
    REQUIRE(later != std::string::npos);
    CHECK(save.find("g_pending = StoryDirLocked();", later) < save.find("WriteSlot(*slot);", later));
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

// Row 156 (three crashes, 0xc0000005 in SDL_GetAudioStreamAvailable on the thread reading the co-op voice's microphone):
// Longshot's rec_ready (host/hos_sdl.c) started SDL's audio for every microphone list and open; SDL3 counts those starts
// in 8 bits, so the 256th wrapped to 0 and the next restarted SDL's audio, destroying the open microphones' streams.
// v3 patch 0033 started it once. Longshot v4.2.0's own hos_sdl_init starts each subsystem once under its lock (its
// `started` mask), so patches-v4 0023 no longer carries 0033 (patch-0023-dead-on-v420-0144): no patch may change that.
TEST_CASE("hookshot: SDL's audio is started once by Longshot 4.2's own hos_sdl_init, no patch starts it again") {
    const std::string patch = V4("0023-coop-v4-voice.patch");
    REQUIRE_FALSE(patch.empty());
    CHECK(patch.find("diff --git a/host/hos_sdl.c") == std::string::npos);
    for (const auto& entry : std::filesystem::directory_iterator(kRepo / "hookshot" / "patches-v4")) {
        const std::string text = ReadFile(entry.path());
        for (auto at = text.find('\n'); at != std::string::npos; at = text.find('\n', at + 1)) {
            const std::string line = text.substr(at + 1, text.find('\n', at + 1) - at - 1);
            if (line.empty() || (line[0] != '+' && line[0] != '-') || line.rfind("+++", 0) == 0 || line.rfind("---", 0) == 0)
                continue;
            INFO(entry.path().filename().string() << ": " << line);
            CHECK(line.find("hos_sdl_init(") == std::string::npos);
            CHECK(line.find("SDL_InitSubSystem") == std::string::npos);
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
    CHECK(runtime.find("CoopShopSale::SetPlaysSeed(") < share);
}

TEST_CASE("hookshot: a player with no code mod has their mods matched too") {
    // Start returns early with no code mod to load; the match ran only behind g_running, which that never set.
    const std::string runtime = ReadFile(kRepo / "hookshot" / "src" / "coop_mods_runtime.cpp");
    const auto share = runtime.find("    StartSharing();\n");
    const auto ticks = runtime.find("    g_ticks = true;");
    const auto no_code = runtime.find("    if (g_loader->CodeToLoad().empty()) {");
    REQUIRE(share != std::string::npos);
    REQUIRE(ticks != std::string::npos);
    REQUIRE(no_code != std::string::npos);
    CHECK(share < ticks);
    CHECK(ticks < no_code);
    CHECK(ticks < runtime.find("Env(\"HOS_COOP_MODS_CODE\")", share));
    const auto step = runtime.find("    if (g_ticks) {");
    REQUIRE(step != std::string::npos);
    const auto match = runtime.find("        MatchTick();", step);
    REQUIRE(match != std::string::npos);
    CHECK(match < runtime.find("\n    }\n", step));
    // The host's save does not load by itself while the mods are being matched.
    const std::string title = ReadFile(kRepo / "hookshot" / "src" / "coop_title.cpp");
    CHECK(title.find("return CoopSave::HostSaveReady() && !CoopModsRuntime::MatchHoldsLoad();") != std::string::npos);
}

TEST_CASE("hookshot: the title's own line says that the mods are being matched, not 'load any save'") {
    // The title shows no chat: the match's notices were only in the log there (rc3 lane, 2026-12-24).
    const std::string runtime = ReadFile(kRepo / "hookshot" / "src" / "coop_mods_runtime.cpp");
    CHECK(runtime.find("g_match_note.Count({f.off_names, on_names, f.refused, f.builds}, out.restart_at_ms);") !=
          std::string::npos);
    CHECK(runtime.find("MatchOutcome(CoopMatchHost::kRestartByHand);") != std::string::npos);
    CHECK(runtime.find("MatchOutcome(CoopMatchHost::kNotTaken);") != std::string::npos);
    CHECK(runtime.find("|| g_match_restart_ms != 0 || note.holds;") != std::string::npos);
    const std::string title = ReadFile(kRepo / "hookshot" / "src" / "coop_title.cpp");
    CHECK(title.find("wait_line = match.now ? match.line : g_wait.Line();") != std::string::npos);   // the title's menu
    CHECK(title.find("if (match_line) look.hint = match.line;") != std::string::npos);   // co-op's page on it
    CHECK(title.find("const std::string line = match.now ? match.line : g_wait.Line()") != std::string::npos);   // no hint line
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
    // (the Squadala window's own count: with Longshot's it opened empty in free play)
    CHECK(module.find("return CoopMenuTabsRule::WindowTabs(g_on, longshot, CoopPause::Tabs());") != std::string::npos);
    CHECK(module.find("menu.tabs = [] { return hos_coop_menu_tabs(); };") == std::string::npos);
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
    // (the Squadala window over the - menu moves the same menu: its page is not sent back to the first one while it shows)
    CHECK(follow_body.find("if (!first && !CoopPause::TabShown()) CoopPause::NativeGo(P::kMain)") != std::string::npos);
    CHECK(tab.find("WantLobby(1, NowMs());") != std::string::npos);   // (F6: the Lobby tab's Players page; native-tabs P3 L6: kept until our tabs show)
    CHECK(tab.find("View::k") == std::string::npos);   // (G3b: the old views are gone, one home per thing)
}

TEST_CASE("hookshot: the party list waits while any tab of the Squadala window shows (fix-bugreport-page-look-0152)") {
    const std::string pause = ReadFile(kRepo / "hookshot" / "src" / "coop_pause.cpp");
    CHECK(pause.find("g_window_shown = g_shown_any.load() || g_tab_shown[kLobbyTab] || g_tab_shown[kModsTab];") != std::string::npos);
    const std::string hook = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t step = hook.find("void PartyStep(");
    REQUIRE(step != std::string::npos);
    const std::string body = hook.substr(step, hook.find("\n}\n", step) - step);
    const std::size_t wait = body.find("if (CoopPause::WindowShown()) blocks.clear(), own.clear();");
    CHECK(wait != std::string::npos);
    CHECK(wait < body.find("hud.Step("));
}

TEST_CASE("hookshot: only the title's rows open co-op's menu with the title's pages (A293)") {
    // The - menu opens the same menu through OpenNative, which took every caller for the title: Your game had the
    // title's 8 host rows right after Start hosting and no Unstuck, Title screen or Randomizer settings row.
    const std::string pause = ReadFile(kRepo / "hookshot" / "src" / "coop_pause.cpp");
    CHECK(pause.find("g_menu.SetTitle(g_native && g_native_title);") != std::string::npos);
    CHECK(pause.find("g_menu.SetTitle(g_native);") == std::string::npos);
    const std::string title = ReadFile(kRepo / "hookshot" / "src" / "coop_title.cpp");
    CHECK(title.find("CoopPause::OpenNative(*open, true);") != std::string::npos);
    const std::string tab = ReadFile(kRepo / "hookshot" / "src" / "coop_pause_tab_module.cpp");
    CHECK(tab.find("CoopPause::OpenNative(MenuTabPage(want), false);") != std::string::npos);
    CHECK(tab.find("CoopPause::OpenNative(page, false);") != std::string::npos);
}

TEST_CASE("hookshot: Customize Link goes on to the Characters tab from Settings > You too (Character Select's screen)") {
    // Beside the Title screen row it is on that page, not a button of the first one: TreeFollow hops from both.
    const std::string tab = ReadFile(kRepo / "hookshot" / "src" / "coop_pause_tab_module.cpp");
    const std::size_t from = tab.find("void TreeFollow() {");
    REQUIRE(from != std::string::npos);
    const std::string follow = tab.substr(from, tab.find("\n}\n", from) - from);
    const std::size_t under = follow.find("    if (!first) {");
    REQUIRE(under != std::string::npos);
    const std::string branch = follow.substr(under, follow.find("\n    }\n", under) - under);
    CHECK(branch.find("CoopPause::SnailHome() && !CoopPause::TabShown()") != std::string::npos);
    CHECK(branch.find("HopToCharacters();") != std::string::npos);
    CHECK(branch.find("leave();") != std::string::npos);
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
    // MapChange's MapAsk (rca-trial-start-warp-0144), which WantsSoloFrame reads, with the window and the starter Frame keeps after it.
    const std::string tp = ReadFile(kRepo / "lichii" / "hook" / "coop_teleport_game.cpp");
    const auto at = tp.find("bool WantsSoloFrame() {");
    REQUIRE(at != std::string::npos);
    const std::string body = tp.substr(at, tp.find("\n}\n", at) - at);
    for (const char* part : {"g.starter.active()", "g.trip.phase() != Trip::Phase::idle", "if (g.map_ask.active()) return true;",
                             "g.events_open || g.underway || g.entrance_until_us != 0",
                             // (PR 525: kept while our Link was held, then the session was left: still asked again)
                             "if (!g.held_asks.empty()) return true;", "g.relay_until_us != 0"}) {
        CHECK(body.find(part) != std::string::npos);
    }
    const std::string bridge = ReadFile(kRepo / "hookshot" / "src" / "coop_playtest.cpp");
    CHECK(bridge.find("if (!CoopTeleport::MapChange(r.scene, r.entrance)) {") != std::string::npos);
}

TEST_CASE("hookshot: rca-trial-no-enemies-0144: a Trial run played alone runs its parts, solo play without one does not") {
    const std::string hook = ReadFile(kRepo / "lichii" / "hook" / "coop_hook.cpp");
    const auto body = [&](const char* head) {
        const auto at = hook.find(head);
        REQUIRE(at != std::string::npos);
        return hook.substr(at, hook.find("\n}\n", at) - at);
    };
    const std::string solo = body("void LocalFrameOff(Core::System& system, bool writes) {");
    const auto gate = solo.find(
        "if (const bool rogue = CoopRogue::RunOn() || CoopObjects::RogueBusy(); rogue || rogue_until != 0) {");
    REQUIRE(gate != std::string::npos);
    const auto call = solo.find("RogueSoloFrame(system, base, memory, reading, after_session);", gate);
    REQUIRE(call != std::string::npos);
    CHECK(solo.find("}", gate) > call);              // (inside the gate)
    CHECK(gate > solo.find("if (!writes) {"));      // (a code mod's read-only frame: never)
    CHECK(call < solo.find("if (!step.Publish(CoopLocalGame::HasSeats())) return;"));
    // Solo play without a run: the parts are called from nowhere else in the solo frame.
    for (const char* part : {"CoopRogueEffectsGame::", "CoopObjects::Share(", "CoopSpawn::", "CoopTime::", "CoopDbno::Frame("}) {
        CAPTURE(part);
        CHECK(solo.find(part) == std::string::npos);
    }
    // The clean-up after a session: only while it is on, and only a session's end turns it on.
    CHECK(solo.find("const bool after_session = g_after_session.On();") != std::string::npos);
    CHECK(solo.find("} else if (after_session) {\n        AfterSessionRest(system, after);") != std::string::npos);
    const auto start = hook.find("g_after_session.Start();");
    REQUIRE(start != std::string::npos);
    CHECK(hook.find("g_after_session.Start();", start + 1) == std::string::npos);
    CHECK(hook.rfind("if (Coop* ended = last.Take(LastEnded(), g_mod_refused)) {", start) != std::string::npos);
    // The five parts, in the session frame's order.
    const std::string parts = body("void RogueSoloFrame(Core::System& system, u64 base, EmulatorMemory& memory,");
    std::size_t last = 0;
    for (const char* part : {"CoopRogueEffectsGame::Frame(", "CoopObjects::Share(system, nullptr, scene, 0);",
                             "CoopSpawn::Frame(system, nullptr, scene, 0);", "CoopTime::Frame(system, main, nullptr, 0,",
                             "CoopDbno::Frame(scene, reading, nullptr, 0, session_over);"}) {
        CAPTURE(part);
        const auto at = parts.find(part, last);
        REQUIRE(at != std::string::npos);
        last = at;
    }
    // The gate itself does no work: atomic loads, never the objects' instance.
    const std::string objects = ReadFile(kRepo / "lichii" / "hook" / "coop_objects.cpp");
    const auto busy = objects.find("bool RogueBusy() {");
    REQUIRE(busy != std::string::npos);
    CHECK(objects.substr(busy, objects.find("\n}\n", busy) - busy).find("Instance()") == std::string::npos);
}

TEST_CASE("hookshot: chat-box-340 (B #185): the unread notice counts only the lines H shows again") {
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("const std::size_t shown = std::min<std::size_t>(g_native.missed, kReplay);") != std::string::npos);
    CHECK(module.find("const std::string n = std::to_string(g_native.missed);") == std::string::npos);
    const std::string ui = ReadFile(kRepo / "hookshot" / "src" / "coop_native_ui.cpp");
    CHECK(ui.find("if (unshown > lines.size()) dropped_") == std::string::npos);   // (H's replay adds no count)
}

TEST_CASE("hookshot: patch 0078 (row 509): the seat Links' header is the module's, the export is there") {
    // patches-v4 0005 (v3 0078 + 0080): the header is the module's.
    CHECK(NewFile(V4("0005-coop-v4-native-guard.patch"), "host/hos_coop_seat_links.h") ==
          ReadFile(kRepo / "hookshot" / "src" / "hos_coop_seat_links.h"));
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT const uint64_t* hos_coop_seat_links(void) {") != std::string::npos);
    CHECK(module.find("if (std::string_view(name) == \"OutOfNoEscapeArea\") SayNoEscapeAsk(x[0] != 0);") !=
          std::string::npos);
}

TEST_CASE("hookshot: patch 0101 / patches-v4 0087 (far-skip ask): the module's header, numbers and export, no write") {
    // design-enemy-copy-awake-0145 phase 2: patches-v4 0087 (v3 0101) carries the module's header and the host C.
    const std::string v4 = V4("0087-coop-v4-far-skip.patch");
    const std::string header = ReadFile(kRepo / "hookshot" / "src" / "hos_coop_far_skip.h");
    CHECK(NewFile(v4, "host/hos_coop_far_skip.h") == header);
    const std::string c = NewFile(v4, "host/coop_far_skip.c");
    REQUIRE_FALSE(c.empty());
    // One load of the held count before any ask; the two event numbers the module knows.
    CHECK(c.find("return w && __atomic_load_n(&w[0], __ATOMIC_RELAXED) != 0;") != std::string::npos);
    char ask[96];
    std::snprintf(ask, sizeof ask, "site == HOS_COOP_FAR_SKIP_LEVEL ? %uu : %uu", HOS_COOP_WORLD_LEVEL_SKIP_ASK,
                  HOS_COOP_WORLD_CALC_SKIP_ASK);
    CHECK(c.find(ask) != std::string::npos);
    CHECK(HOS_COOP_WORLD_CALC_SKIP_ASK > HOS_COOP_WORLD_LIFE_REVIVE);
    CHECK(HOS_COOP_WORLD_LEVEL_SKIP_ASK <= HOS_COOP_WORLD_ACTOR_LAST);
    // The two loads' guards: jump sites at v3's places (before `ldrh w9, [x20, #0xc4]` and `ldrh w8, [x21, #0xc4]`),
    // each to the test's own exit in the same function.
    const std::string calc = Site(v4, "coop.actor.calcSkip");
    const std::string level = Site(v4, "coop.actor.levelSkip");
    REQUIRE_FALSE(calc.empty());
    REQUIRE_FALSE(level.empty());
    CHECK(SiteMain(calc) == 0x2c1bc10);
    CHECK(SiteMain(level) == 0x12bac8);
    CHECK(calc.find("at = \"jump\"") != std::string::npos);
    CHECK(level.find("at = \"jump\"") != std::string::npos);
    CHECK(v4.find("+signature = \"79418a89 6a29015f 540007e1\"") != std::string::npos);
    CHECK(v4.find("+signature = \"79418aa8 362048a8 f9400aa9\"") != std::string::npos);
    CHECK(v4.find("+builds.e0f3ccfa = { fn = \"f_82c3bbb0\" }") != std::string::npos);
    CHECK(v4.find("+builds.e0f3ccfa = { fn = \"f_8014ba80\" }") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT const uint32_t* hos_coop_far_skip_words(void) {") != std::string::npos);
    CHECK(module.find("case HOS_COOP_WORLD_CALC_SKIP_ASK:") != std::string::npos);
    // The walk's awake block reads only: no write, no game call, no request add or remove, no wake (main+0xa6490 is
    // the game's delete request: never).
    const std::string objects = ReadFile(kRepo / "lichii" / "hook" / "coop_objects.cpp");
    const std::size_t at = objects.find("design-enemy-copy-awake-0145 phase 1 (coop_copy_awake.h): the hold rule");
    REQUIRE(at != std::string::npos);
    const std::string block = objects.substr(at, objects.find("blast_drops_logged_", at) - at);
    for (const char* never : {".Write(", "Write<", "CoopPuppet::Call", "0xa6490", "0x20f7b0", "0x12e210", "0x94f30"}) {
        CAPTURE(never);
        CHECK(block.find(never) == std::string::npos);
    }
    CHECK(block.find("awake_table.Publish(awake.HeldAddresses());") != std::string::npos);
    CHECK(block.find("EnvOnUnlessZero(\"LICHII_COOP_COPY_AWAKE\")") != std::string::npos);
}

TEST_CASE("hookshot: patch 0089 (copy context): the header is the module's, the wraps, the filter and one test home") {
    // patches-v4 0077 (v3 0089): the header is the module's; the actor update pair and the 16 setters are wrap sites
    // (18 sites, 4 ids).
    const std::string patch = V4("0077-coop-v4-copy-context.patch");
    CHECK(NewFile(patch, "host/hos_coop_copy_ctx.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_copy_ctx.h"));
    CheckWrapSite(patch, "coop.copyCtx.update", HOS_COOP_WRAP_COPY_UPDATE, 0x2c1d740);
    CheckWrapSite(patch, "coop.copyCtx.update2", HOS_COOP_WRAP_COPY_UPDATE, 0x2c1fab0);
    CheckWrapSite(patch, "coop.copyCtx.setBool", HOS_COOP_WRAP_SAVE_SET_W3, 0x608a10);
    CheckWrapSite(patch, "coop.copyCtx.setVec", HOS_COOP_WRAP_SAVE_SET_W3, 0x608850);
    CheckWrapSite(patch, "coop.copyCtx.setFlagW3", HOS_COOP_WRAP_SAVE_SET_W3, 0xd5e860);
    CheckWrapSite(patch, "coop.copyCtx.setF32", HOS_COOP_WRAP_SAVE_SET_W2, 0x44c5d0);
    CheckWrapSite(patch, "coop.copyCtx.setFlagQ1", HOS_COOP_WRAP_SAVE_SET_W2, 0x163b70);
    CheckWrapSite(patch, "coop.copyCtx.setFlagW1", HOS_COOP_WRAP_SAVE_SET_W1, 0xba6f80);
    std::size_t n = 0;
    for (const unsigned id : {HOS_COOP_WRAP_SAVE_SET_W3, HOS_COOP_WRAP_SAVE_SET_W2, HOS_COOP_WRAP_SAVE_SET_W1}) {
        const std::string wrapper = "\n+wrapper = \"hos_coop_wrap_" + std::to_string(id) + "\"\n";
        for (std::size_t at = patch.find(wrapper); at != std::string::npos; at = patch.find(wrapper, at + 1)) ++n;
    }
    CHECK(n == 16);
    // host/coop_world.c sends ids 49-52 to the filter before the module; the filter calls the module only for another
    // player's update (and setters only while a note is open).
    CHECK(patch.find("+    if (id >= HOS_COOP_WRAP_COPY_UPDATE && id <= HOS_COOP_WRAP_SAVE_SET_W1) return "
                     "hos_coop_copy_ctx_wrap(id, phase, c);") != std::string::npos);
    CHECK(patch.find("+            if (k) m->enter(k, c->x[0], c, c->x[31]);") != std::string::npos);
    CHECK(patch.find("+    if (phase == 0 && __atomic_load_n(&m->open, __ATOMIC_RELAXED)) m->write(id, c->x, c);") !=
          std::string::npos);
    CHECK(patch.find("+unsigned hos_coop_other_kind(uint64_t actor) {") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT const HosCoopCopyCtx* hos_coop_copy_ctx(void) {") != std::string::npos);
    CHECK(module.find("        SetBossNative();\n        SetCopyCtx();\n") != std::string::npos);
    CHECK(module.find("Env(\"LICHII_COOP_COPY_CTX\")") != std::string::npos);
}

TEST_CASE("hookshot: copy ctx refuse on by default, patches-v4 0077-0079 carry the module's headers (native copies P2)") {
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("const bool refuse = CoopCopyCtx::Switch(Env(\"LICHII_COOP_COPY_CTX_REFUSE\").c_str());") !=
          std::string::npos);
    CHECK(module.find("Env(\"LICHII_COOP_COPY_CTX_REFUSE\") == \"1\"") == std::string::npos);
    const auto v4 = kRepo / "hookshot" / "patches-v4";
    CHECK(NewFile(ReadFile(v4 / "0077-coop-v4-copy-context.patch"), "host/hos_coop_copy_ctx.h") ==
          ReadFile(kRepo / "hookshot" / "src" / "hos_coop_copy_ctx.h"));
    CHECK(NewFile(ReadFile(v4 / "0078-coop-v4-copy-feel.patch"), "host/hos_coop_copy_feel.h") ==
          ReadFile(kRepo / "hookshot" / "src" / "hos_coop_copy_feel.h"));
    CHECK(NewFile(ReadFile(v4 / "0079-coop-v4-item-read.patch"), "host/hos_coop_item_read.h") ==
          ReadFile(kRepo / "hookshot" / "src" / "hos_coop_item_read.h"));
}

TEST_CASE("hookshot: patch 0092 (copy feel, count only): the header is the module's, three rows, the same filter") {
    // patches-v4 0078 (v3 0092 + 0096): the header is the module's, three wrap sites, the same filter.
    const std::string patch = V4("0078-coop-v4-copy-feel.patch");
    CHECK(NewFile(patch, "host/hos_coop_copy_feel.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_copy_feel.h"));
    CheckWrapSite(patch, "coop.feel.rumble", HOS_COOP_WRAP_FEEL_RUMBLE, 0xa44760);
    CheckWrapSite(patch, "coop.feel.shake", HOS_COOP_WRAP_FEEL_SHAKE, 0x2b8d190);
    CheckWrapSite(patch, "coop.feel.notice", HOS_COOP_WRAP_FEEL_NOTICE, 0x4b4180);
    // host/coop_world.c sends ids 53-55 to 0077's filter (the module only while a note is open), nothing else.
    CHECK(patch.find("+    if (id >= HOS_COOP_WRAP_FEEL_FIRST && id <= HOS_COOP_WRAP_FEEL_LAST) return "
                     "hos_coop_copy_ctx_wrap(id, phase, c);") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("if (CoopCopyFeel::RowOf(id)) {") != std::string::npos);
    CHECK(module.find("WrapIn(HOS_COOP_WRAP_FEEL_RUMBLE)") != std::string::npos);
}

TEST_CASE("hookshot: patch 0095 (horse guard): the header is the module's, three rows, the module refuses only copies") {
    // patches-v4 0069 (v3 0095): three wrap sites, the module's ids.
    const std::string patch = V4("0069-coop-v4-horse-guard.patch");
    CheckWrapSite(patch, "coop.wrap.horseLastRidden", HOS_COOP_WRAP_HORSE_LAST_RIDDEN, 0x329f0c0);
    CheckWrapSite(patch, "coop.wrap.horseCopyOwned", HOS_COOP_WRAP_HORSE_COPY_OWNED, 0x329d500);
    CheckWrapSite(patch, "coop.wrap.horseRegister", HOS_COOP_WRAP_HORSE_REGISTER, 0x2e3d170);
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
    // patches-v4 0078 (v3 0092 + 0096): 0077's filter skips a feel request the module refused, never a setter.
    const std::string patch = V4("0078-coop-v4-copy-feel.patch");
    CHECK(patch.find("diff --git a/host/coop_native_guard.c") != std::string::npos);
    CHECK(patch.find("+#include \"hos_coop_copy_feel.h\"") != std::string::npos);
    CHECK(patch.find("+        if (id >= HOS_COOP_WRAP_FEEL_FIRST && id <= HOS_COOP_WRAP_FEEL_LAST) return r == 1;") !=
          std::string::npos);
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
    // patches-v4 0005 (v3 0053): the header is the module's; each guarded load is a `replace` site (the handler makes the
    // load itself when the guard does not hold), at v3's places, its load word in the signature.
    const std::string patch = V4("0005-coop-v4-native-guard.patch");
    CHECK(NewFile(patch, "host/hos_coop_native_guard.h") ==
          ReadFile(kRepo / "hookshot" / "src" / "hos_coop_native_guard.h"));
    const struct { const char* name; std::uint64_t at; const char* word; } sites[] = {
        {"coop.native.contactPlayer", 0x2aad4d4, "f941ad08"}, {"coop.native.contactFallHeight", 0x2a0be38, "f941ad08"},
        {"coop.native.contactBoots", 0x2a2c054, "f941ad08"}, {"coop.native.potRollingPlayer", 0x2ac967c, "f941ad08"},
        {"coop.native.stepSwitchPlayer", 0x2ae9cfc, "f941ad09"}};
    for (const auto& [name, at, word] : sites) {
        INFO(name);
        const std::string s = Site(patch, name);
        REQUIRE_FALSE(s.empty());
        CHECK(SiteMain(s) == at);
        CHECK(s.find("at = \"replace\"") != std::string::npos);
        CHECK(s.find(word) != std::string::npos);
    }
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
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("COOP_HOOKSHOT_EXPORT const uint64_t* hos_coop_native_copies(void) {") != std::string::npos);
    CHECK(module.find("return CoopNativeGuard::Words();") != std::string::npos);
}

TEST_CASE("hookshot: design-pause-run phase 1: every path that makes WorldRuns false shows the backdrop's picture again") {
    const std::string src = ReadFile(kRepo / "hookshot" / "src" / "coop_pause_world_module.cpp");
    const std::size_t follow = src.find("void Follow(void* ctx, bool runs, MenuKind kind, bool hold_picture = false) {");
    REQUIRE(follow != std::string::npos);
    const std::size_t follow_end = src.find("\n}\n", follow);
    REQUIRE(follow_end != std::string::npos);
    const std::string body = src.substr(follow, follow_end - follow);
    // Follow sets WorldRuns and makes the picture follow it in the same update, also on its own fallback.
    CHECK(body.find("g_world_runs.store(runs);") != std::string::npos);
    // (fix-title-stuck-session-world-0144: held at System's question after it ran, the picture stays as it was)
    CHECK(body.find("Picture(ctx, runs || hold_picture, kind, why)") != std::string::npos);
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
    const std::size_t on = src.find("void OnScreen(void* ctx, MenuKind (*kind_now)(), Reads (*reads_now)()) noexcept {");
    REQUIRE(on != std::string::npos);
    const std::string on_body = src.substr(on, src.find("\nbool WorldRuns() noexcept", on) - on);
    std::size_t drops = 0;
    for (std::size_t at = on_body.find("Follow(ctx, false, menu);"); at != std::string::npos;
         at = on_body.find("Follow(ctx, false, menu);", at + 1)) {
        ++drops;
    }
    CHECK(drops == 4);
    CHECK(on_body.find("const bool runs = menu_up && g_let_go && WorldFree(s);") != std::string::npos);
    // (fix-title-stuck-black-0144 item 5: a held picture that failed while the menu closed is not kept until MenuUp)
    CHECK(on_body.find("Follow(ctx, runs, menu, !runs && g_title.Picture() && !g_hold_picture_off);") != std::string::npos);
    // The gate (design-pause-run Changes 2026-12-03): the plan and the release both take it; the tail follows menu_up.
    CHECK(on_body.find("const bool tail = InTail(g_last_menu_us, now_us);") != std::string::npos);
    // (fix-title-stuck-session-world-0144: and the latch at System's question)
    // (fix-title-stuck-root-0144: and our to-title drive: no menu hold goes while it is on)
    CHECK(on_body.find("const MenuGate gate = GateFor(menu, tail, g_event_menu || g_title.On() || drive_on);") !=
          std::string::npos);
    CHECK(on_body.find("const bool drive_on = reads.drive_phase >= 1;") != std::string::npos);
    // fix-emerald-menu-stuck-0141: the event's menu latch, read inside the turn before the gate
    CHECK(on_body.find("EventMenuNow(g_event_menu, menu, tail, menu_up && EventSessionNow())") != std::string::npos);
    CHECK(on_body.find("PlanFor(in_force, CanCall(), g_failed, s, gate, take_key != 0)") != std::string::npos);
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
    // (fix-title-stuck-session-world-0144: or the hold at System's question, from its atomic too)
    CHECK(src.find("const bool picture_live = (g_hidden_state.load(std::memory_order_relaxed) != 0 || g_hold_on.load()) &&") !=
          std::string::npos);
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
    // patches-v4 0015 (v3 0074): three `after` sites at v3's places, two handlers, world events 17 / 18.
    const std::string patch = V4("0015-coop-v4-world-hooks.patch");
    CHECK(HOS_COOP_WORLD_GAUGE_INTAKE == 17);  // 16 is the node start (0029)
    CHECK(HOS_COOP_WORLD_GAUGE_INTAKE != HOS_COOP_WORLD_NODE_START);
    CHECK(HOS_COOP_WORLD_GAUGE_INTAKE >= HOS_COOP_WORLD_NEXT_FIRST);
    CHECK(HOS_COOP_WORLD_GAUGE_INTAKE <= HOS_COOP_WORLD_NEXT_LAST);
    CHECK(HOS_COOP_WORLD_GAUGE_REFRESH_INTAKE == 18);
    CHECK(HOS_COOP_WORLD_GAUGE_REFRESH_INTAKE <= HOS_COOP_WORLD_NEXT_LAST);
    // The sites, from dump/main.plain: the update after `ldrh w10, [x19, #0x780]` (w8 = Life, w9 = MaxLife at the merge
    // point); the refresh after `add x21, x21, #0xe28` and its fill path after `mov w9, #0x3b49` ([x29+28] / [x29+24]).
    const std::string update = Site(patch, "coop.gauge.intake");
    const std::string refresh = Site(patch, "coop.gauge.refresh");
    const std::string refill = Site(patch, "coop.gauge.refill");
    REQUIRE_FALSE(update.empty());
    REQUIRE_FALSE(refresh.empty());
    REQUIRE_FALSE(refill.empty());
    CHECK(SiteMain(update) == 0x17dfdc);
    CHECK(SiteMain(refresh) == 0x33bc168);
    CHECK(SiteMain(refill) == 0x33bc1a0);
    CHECK(update.find("signature = \"794f026a 37083c6a\"") != std::string::npos);
    CHECK(refresh.find("signature = \"9138a2b5 395de269\"") != std::string::npos);
    CHECK(refill.find("52876929\"") != std::string::npos);
    CHECK(update.find("engine = \"hos_coop_site_gauge_intake\"") != std::string::npos);
    CHECK(refresh.find("engine = \"hos_coop_site_gauge_refresh\"") != std::string::npos);
    CHECK(refill.find("engine = \"hos_coop_site_gauge_refresh\"") != std::string::npos);
    char use[128];
    std::snprintf(use, sizeof use, "+    hos_coop_world_event(%uu, (uint64_t)(uintptr_t)&life, (uint64_t)(uintptr_t)&max);",
                  HOS_COOP_WORLD_GAUGE_INTAKE);
    CHECK(patch.find(use) != std::string::npos);
    std::snprintf(use, sizeof use, "+    hos_coop_world_event(%uu, (uint64_t)(uintptr_t)&life, (uint64_t)(uintptr_t)&max);",
                  HOS_COOP_WORLD_GAUGE_REFRESH_INTAKE);
    CHECK(patch.find(use) != std::string::npos);
    CHECK(patch.find("+    c->x[8] = (uint32_t)life;\n+    c->x[9] = (uint32_t)max;") != std::string::npos);
    CHECK(patch.find("+    const uint64_t l = c->x[29] + 28ull, m = c->x[29] + 24ull;") != std::string::npos);
    CHECK(patch.find("+    if (life != was_life) coop_put32(l, (uint32_t)life);") != std::string::npos);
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
    // patches-v4 0037 (v3 0083): wrap 13 at v3's place (main+0x3062350), the module's id.
    // Free in the one wrap space: 12 is the pose world's, 13-15 were unused (16-23 the pads').
    CHECK(HOS_COOP_WRAP_BOSS_SHIELD == HOS_COOP_WRAP_POSE_WORLD + 1);
    const std::string v4 = V4("0037-coop-v4-boss-shield-wrap.patch");
    CheckWrapSite(v4, "coop.wrap.bossShield", HOS_COOP_WRAP_BOSS_SHIELD, 0x3062350);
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

TEST_CASE("fix-twinrova-reenter-charge-0152: a shield cycle cut by a down, a death or a load does not hold the fight") {
    using CoopBossShield::Candidate;
    using CoopBossShield::kOurs;
    namespace st = coop::protocol::status;
    // The wrap's candidates (coop_hookshot.cpp): our Link, then every player the table gives a state for.
    const auto ask = [](CoopBossShield::Fight& f, const CoopBossShield::Table& t, std::uint32_t ours = 0) {
        Candidate c[CoopBossShield::kMaxCandidates]{};
        std::size_t n = 0;
        c[n++] = {kOurs, ours};
        for (std::uint8_t p = 1; p <= 16; ++p) {
            if (const auto s = t.Get(p)) c[n++] = {p, *s};
        }
        return f.Answer(c, n, kOurs, ours);
    };
    for (const int how : {0, 1, 2}) {  // downed, dead (Game Over), loading (Try Again, a walk out and in)
        CAPTURE(how);
        CoopBossShield::Table t;
        CoopBossShield::Fight f;
        const auto cut = [&](bool on) {
            if (how == 0) t.SetDown(2, on);
            else t.SetStatus(2, on ? (how == 1 ? st::dead : st::loading) : std::uint8_t{0});
        };
        t.Set(2, 1u);
        CHECK(ask(f, t) == 1u);
        CHECK(f.Held() == 2);
        cut(true);
        CHECK(ask(f, t) == 0u);  // the sisters go on, and their net (blocked while Held) may judge
        CHECK(f.Held() == 0);
        t.Set(2, 1u);  // the keep-alive sample repeats the stuck state
        CHECK(ask(f, t) == 0u);
        CHECK(ask(f, t, 1) == 1u);  // the player still up has a cycle of their own
        CHECK(f.Held() == kOurs);
        CHECK(ask(f, t) == 0u);
        cut(false);  // back in, the old state still there: not followed
        t.Set(2, 1u);
        CHECK(ask(f, t) == 0u);
        CHECK(f.Held() == 0);
        t.Set(2, 0u);  // over: their next cycle counts again
        t.Set(2, 1u);
        CHECK(ask(f, t) == 1u);
        CHECK(f.Held() == 2);
    }
    // A menu or a cutscene only pauses the cycle; typing does not.
    CoopBossShield::Table t;
    CoopBossShield::Fight f;
    t.Set(3, 2u);
    t.SetStatus(3, st::paused | st::in_menu);
    CHECK(ask(f, t) == 0u);
    t.SetStatus(3, st::typing);
    CHECK(ask(f, t) == 2u);
    // Several down at once, one up: the one up is followed.
    t.Set(4, 1u);
    t.Set(5, 3u);
    t.SetDown(3, true);
    t.SetDown(4, true);
    CHECK(ask(f, t) == 3u);
    CHECK(f.Held() == 5);
    // A player who left: the number is new again.
    t.Forget(3);
    CHECK_FALSE(t.Get(3).has_value());
    t.Set(3, 1u);
    CHECK(t.Get(3) == 1u);
    t.SetDown(0, true);   // no such player
    t.SetStatus(17, st::dead);

    // Our own Link: as read when never down (solo), else the same rule.
    CoopBossShield::Own own;
    CHECK(own.Of(0) == 0u);
    CHECK(own.Of(3) == 3u);
    own.SetDown(true);
    CHECK(own.Of(3) == 0u);
    own.SetDown(false);
    CHECK(own.Of(3) == 0u);
    CHECK(own.Of(0) == 0u);
    CHECK(own.Of(1) == 1u);

    const std::string puppets = ReadFile(kRepo / "lichii" / "hook" / "coop_puppet.cpp");
    CHECK(puppets.find("CoopBossShield::TheTable().SetStatus(event.player, event.status_flags);") != std::string::npos);
    CHECK(puppets.find("CoopBossShield::TheTable().SetDown(dbno->player_number,") != std::string::npos);
    CHECK(puppets.find("CoopBossShield::TheTable().Forget(event.player);") != std::string::npos);
    const std::string boss = ReadFile(kRepo / "lichii" / "hook" / "coop_boss_game.cpp");
    CHECK(boss.find("CoopBossShield::TheOwn().SetDown(CoopDbno::OurLinkState() != CoopDbno::State::up || "
                    "(our_life && *our_life <= 0));") != std::string::npos);
    CHECK(boss.find("const auto our_life = session != nullptr ? CoopObjects::OurLinkLife() : std::nullopt;") !=
          std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("ours ? CoopBossShield::TheOwn().Of(read_state) : read_state") != std::string::npos);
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

TEST_CASE("hookshot: patches-v4 0082 (live uses U3): the shoot node goes to the copy ctx filter, its refusal taken, the header is the module's") {
    const std::string patch = ReadFile(kRepo / "hookshot" / "patches-v4" / "0082-coop-v4-copy-shot.patch");
    CHECK(NewFile(patch, "host/hos_coop_copy_shot.h") == ReadFile(kRepo / "hookshot" / "src" / "hos_coop_copy_shot.h"));
    CHECK(patch.find("+COOP_WRAPPER(62)") != std::string::npos);
    CHECK(patch.find("(1ull << 59) | (1ull << 62);") != std::string::npos);
    CHECK(patch.find("+    if (id == HOS_COOP_WRAP_COPY_SHOOT) return hos_coop_copy_ctx_wrap(id, phase, c);") !=
          std::string::npos);
    CHECK(patch.find("+        if (id == HOS_COOP_WRAP_COPY_SHOOT) return r == 1;") != std::string::npos);
    CHECK(patch.find("+builds.e0f3ccfa = { fn = \"f_829608a0\" }") != std::string::npos);
    CHECK(patch.find("+coop.copyCtx.shoot\tcore") != std::string::npos);
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    // The guard is on only with both wraps, the context and its refusal on and the shot row refusing.
    CHECK(module.find("const bool shot_wraps = WrapIn(HOS_COOP_WRAP_COPY_SHOOT) && WrapIn(HOS_COOP_WRAP_COPY_UPDATE);") !=
          std::string::npos);
    CHECK(module.find("const bool guard = on && refuse && shot_wraps && shot_row && CoopCopyFeel::kRows[*shot_row].refuse;") !=
          std::string::npos);
    CHECK(module.find("CoopNativeInput::ShotGuardOn().store(guard, std::memory_order_relaxed);") != std::string::npos);
    // A refused shot sets the node done (the function's own end) before the filter skips it.
    CHECK(module.find("if (skip && id == HOS_COOP_WRAP_COPY_SHOOT) CopyShotDone(node);") != std::string::npos);
    CHECK(module.find("w = (w & HOS_COOP_COPY_SHOOT_KEEP) | HOS_COOP_COPY_SHOOT_DONE;") != std::string::npos);
    // N-U4's watch rides the PlayerCamera switcher's wrap, only while a copy can aim.
    CHECK(module.find("if (CoopNativeInput::AimWatch::Watching()) AimWatchCamera(x[0]);") != std::string::npos);
}

TEST_CASE("hookshot: design-rogue-core-p2-rows-0145 phase D: KitIn skips MapChange when in the arena scene") {
    const std::string rogue = ReadFile(kRepo / "hookshot" / "src" / "coop_rogue_module.cpp");
    // the run's file is written with the arena row's place (kit()); a dev /trial kit keeps the story's
    const auto to_title = rogue.find("void KitToTitle(State& s, std::uint64_t now) {");
    REQUIRE(to_title != std::string::npos);
    const std::string kt = rogue.substr(to_title, 5000);
    CHECK(kt.find("const auto place = s.run ? CoopRogue::ArenaPlace(g_run.Now(NowMs()).arena, s.age) : std::nullopt;") !=
          std::string::npos);
    CHECK(kt.find("CoopRogue::KitSlot(*slot, s.age, CoopRogue::KitOf(hero), &n, place)") != std::string::npos);
    CHECK(kt.find("\"kit: place \"") != std::string::npos);
    CHECK(kt.find("the arena by map change") != std::string::npos);
    // KitIn: loaded in the arena's scene -> straight to ArenaStep, no map change; else today's trip with its line
    const auto kit_in = rogue.find("void KitIn(State& s, std::uint64_t now) {");
    const auto arena = rogue.find("void ArenaStep(State& s, std::uint64_t now) {");
    REQUIRE(kit_in != std::string::npos);
    REQUIRE(arena != std::string::npos);
    const std::string body = rogue.substr(kit_in, arena - kit_in);
    const auto same = body.find("if (v.scene == scene) {");
    const auto change = body.find("CoopTeleport::MapChange(scene, start)");
    REQUIRE(same != std::string::npos);
    REQUIRE(change != std::string::npos);
    CHECK(same < change);
    const std::string skip = body.substr(same, body.find("return;\n    }", same) - same);
    CHECK(skip.find("MapChange") == std::string::npos);
    CHECK(skip.find("s.step = Step::arena;") != std::string::npos);
    CHECK(skip.find("s.scene = scene;") != std::string::npos);
    CHECK(skip.find("\"run: one load: the run file loaded in the arena \"") != std::string::npos);
    const auto other = body.find("\": on by map change\"");
    REQUIRE(other != std::string::npos);
    CHECK(same < other);
    CHECK(other < change);
}

TEST_CASE("hookshot: rca-trial-start-warp-0144: the trial's steps wait for our Link's actor, every map change is held for him") {
    const std::string rogue = ReadFile(kRepo / "hookshot" / "src" / "coop_rogue_module.cpp");
    CHECK(rogue.find("bool InGame(CoopHook::MapView& v) { return !CoopSave::OnTitle() && CoopHook::CurrentMapView(v) && v.link; }") !=
          std::string::npos);
    // KitIn counts its frames only with Link free (no event), in a row; capped with its line.
    const auto kit_in = rogue.find("void KitIn(State& s, std::uint64_t now) {");
    REQUIRE(kit_in != std::string::npos);
    const std::string kit = rogue.substr(kit_in, 700);
    CHECK(kit.find("if (!InGame(v) || v.event) {") != std::string::npos);
    CHECK(kit.find("s.frames = 0;") != std::string::npos);
    // A run that ends, goes home or starts again drops a held arena ask (never fired in the story save).
    for (const char* head : {"void Abort(State& s, const std::string& why) {", "void Back(State& s) {", "void RunHome(bool rejoin) {",
                             "void GuestAgain(State& s, std::uint64_t now) {", "void AgainRun(State& s) {"}) {
        const auto at = rogue.find(head);
        REQUIRE(at != std::string::npos);
        CHECK(rogue.substr(at, 1200).find("CoopTeleport::DropMapChange(") != std::string::npos);
    }
    // ArenaStep: a given-up map change ends the step at once; 90 s in all.
    const auto arena = rogue.find("void ArenaStep(State& s, std::uint64_t now) {");
    REQUIRE(arena != std::string::npos);
    const std::string step = rogue.substr(arena, 1800);
    CHECK(step.find("CoopTeleport::MapChangePhase(s.scene)") != std::string::npos);
    CHECK(step.find("phase == Phase::failed") != std::string::npos);
    CHECK(step.find("CoopRogue::kGatherMaxMs") != std::string::npos);
    // The teleport glue: no hold only for the arrival watch's retry any more; Local::link from the reading.
    const std::string glue = ReadFile(kRepo / "lichii" / "hook" / "coop_teleport_game.cpp");
    CHECK(glue.find("map_retry &&") == std::string::npos);
    CHECK(glue.find("g.map_ask.Tick(local, main_base != 0, game_now)") != std::string::npos);
    CHECK(glue.find("local.link = reading->link_actor;") != std::string::npos);
    // fix-trial-first-shrine-elsewhere-0152: a Link of the scene before is no Link of the arena's walk, in a session and
    // solo; the walk's own Link, never the last one's address.
    CHECK(glue.find("local.not_here = !g.link_home.Here(local.scene.value_or(\"\"), link, id);") != std::string::npos);
    CHECK(glue.find("g.link_home.Look(now);") != std::string::npos);
    const std::string walk = ReadFile(kRepo / "lichii" / "hook" / "coop_objects.cpp");
    CHECK(walk.find("LinkHomeNameless(system);") != std::string::npos);  // fix-teleport-always-busy-0152
    CHECK(walk.find("RogueLink(r, scene, rogue_link_, rogue_link_here_, walk);") != std::string::npos);
    CHECK(walk.find("RogueLink(r, *scene, link, here, walk);") != std::string::npos);
    CHECK(walk.find("if (link == 0 || !here) {") != std::string::npos);
    CHECK(glue.find("if (CoopSave::OnTitle()) DropMapChange(") != std::string::npos);
    // Heroes vs Villains: the session over, another setup, arrived or given up: its ask ends too.
    const std::string place = ReadFile(kRepo / "lichii" / "hook" / "coop_hv_place_game.cpp");
    const auto gone = place.find("void OnDisconnect() {");
    REQUIRE(gone != std::string::npos);
    CHECK(place.substr(gone, 500).find("DropStaleAsk();") != std::string::npos);
    const std::string hook = ReadFile(kRepo / "lichii" / "hook" / "coop_hook.cpp");
    CHECK(hook.find("view.link = reading->link_actor;") != std::string::npos);
    CHECK(hook.find("v.link = frame_.link;") != std::string::npos);
    CHECK(hook.find("out.link = solo.link;") != std::string::npos);
}

TEST_CASE("hookshot: patches-v4 0102 (larvae-targets): wrap 21, an AI's choice of its target, before the pad's sites") {
    const std::string header = ReadFile(kRepo / "hookshot" / "src" / "hos_coop_target_set.h");
    CHECK(header.find("#define HOS_COOP_WRAP_TARGET_SET 21u") != std::string::npos);
    const std::string v4 = ReadFile(kRepo / "hookshot" / "patches-v4" / "0102-coop-v4-target-set-wrap.patch");
    CHECK(NewFile(v4, "host/hos_coop_target_set.h") == header);
    for (const char* row : {"name = \"coop.wrap.targetSet\"", "wrapper = \"hos_coop_wrap_21\"", "f_808aeb10",
                            "+coop.wrap.targetSet\tcore", "+COOP_WRAPPER(21)", "(1ull << 21)",
                            "signature_offset = 0x24\n+signature = \"aa0203f5 39400042 aa0103f4\""})
        CHECK(v4.find(row) != std::string::npos);
    // 21 is the pad's stick site too (phase 2): the module answers the wrap first, and leaves phase 2 to the pad.
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t ours = module.find("if (id == HOS_COOP_WRAP_TARGET_SET && phase != CoopPlayerInput::kPadPhase) {");
    const std::size_t pads = module.find("if (CoopPlayerInput::IsPadSite(id)) {");
    CHECK(ours != std::string::npos);
    CHECK(pads != std::string::npos);
    CHECK(ours < pads);
}

// A261: the step ran inside the _Pvp shield caller, which does nothing until a first _Pvp body was seen. In a game
// where PvP was never on, an Iron Knuckle kept striking a dead player's body.
TEST_CASE("hookshot: who bosses and enemies go at, and hits on horses, do not wait for PvP (A261)") {
    const std::string src = ReadFile(kRepo / "lichii" / "hook" / "coop_objects.cpp");
    const auto shield = src.find("class PvpShieldCaller {");
    const auto shield_end = src.find("PvpShieldCaller& ThePvpShield()");
    REQUIRE(shield != std::string::npos);
    REQUIRE(shield_end != std::string::npos);
    const std::string caller = src.substr(shield, shield_end - shield);
    CHECK(caller.find("CoopBoss::AimFrame(") == std::string::npos);
    CHECK(caller.find("CoopBoss::AimCallDone(") == std::string::npos);
    CHECK(caller.find("CoopHorseHitGame::SetCopyLives(") == std::string::npos);
    // Each a caller of its own, among those every session adds (as the mover); the aim's result is handed back.
    const auto session = src.find("CoopSvc::AddCaller(kMoverCallerOrder,");
    const auto aim = src.find("CoopSvc::AddCaller(CoopCallerOrders::kBossAim,");
    const auto last = src.find("CoopSvc::AddCaller(kGrassCallerOrder,");
    const auto horses = src.find("CoopSvc::AddCaller(CoopCallerOrders::kHorseLives,");
    REQUIRE(session != std::string::npos);
    CHECK(horses != std::string::npos);
    CHECK(session < horses);
    CHECK(horses < last);
    REQUIRE(aim != std::string::npos);
    CHECK(session < aim);
    CHECK(aim < last);
    CHECK(src.find("CoopBoss::AimCallDone(result);", aim) < last);
    CHECK(src.find("return CoopBoss::AimFrame(guest, TheBossMain().load());", aim) < last);
}

TEST_CASE("hookshot: patch 0102 / patches-v4 0093 (boss copy CCT, design-boss-rally-0151 P-B): wrap 63, the module refuses a copy's own ask") {
    const std::string header = ReadFile(kRepo / "hookshot" / "src" / "hos_coop_cct_move.h");
    CHECK(header.find("#define HOS_COOP_WRAP_CCT_MOVE 63u") != std::string::npos);
    const std::string v4 = ReadFile(kRepo / "hookshot" / "patches-v4" / "0093-coop-v4-cct-move-wrap.patch");
    const std::string v3 = ReadFile(kRepo / "hookshot" / "patches" / "0102-coop-cct-move-wrap.patch");
    CHECK(NewFile(v4, "host/hos_coop_cct_move.h") == header);
    CHECK(NewFile(v3, "host/hos_coop_cct_move.h") == header);
    for (const char* row : {"name = \"coop.wrap.cctMove\"", "wrapper = \"hos_coop_wrap_63\"", "f_8291ff10",
                            "+coop.wrap.cctMove\tcore", "+COOP_WRAPPER(63)", "(1ull << 63)"})
        CHECK(v4.find(row) != std::string::npos);
    // (main+0x28fff10 = f_8291ff10; three words at 0x48, no relative words; v3's row checks the entry words)
    CHECK(v4.find("signature_offset = 0x48\n+signature = \"f9401009 f9402515 927ef529\"") != std::string::npos);
    CHECK(v3.find("+    (63, 0x28fff10, (0xf9400408, 0xf9400508, 0xf940f908, 0xf9413908)),") != std::string::npos);
    // The module answers through its one hos_coop_wrap: the node's done state written, then 1; only when the exe
    // carries bit 63 and LICHII_COOP_CCT_GATE is not 0 does the gate refuse anything.
    const std::string module = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    CHECK(module.find("if (id == HOS_COOP_WRAP_CCT_MOVE && phase == 0) {") != std::string::npos);
    CHECK(module.find("if (!t.Refuse(actor, asked, t_own_call)) {") != std::string::npos);
    CHECK(module.find("w = CoopMoveState::DoneWord(w);") != std::string::npos);
    CHECK(module.find("const bool cct = WrapIn(HOS_COOP_WRAP_CCT_MOVE) && Env(\"LICHII_COOP_CCT_GATE\") != \"0\";") !=
          std::string::npos);
}

TEST_CASE("hookshot: the party list and enemy hearts wait where the chat does, and are asked again every step (PR 527)") {
    const std::string hook = ReadFile(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const std::size_t step = hook.find("void PartyStep(NativeGame& game, void* ctx, std::uint64_t now) {");
    REQUIRE(step != std::string::npos);
    const std::size_t end = hook.find("\n}", step);
    // Only this step's own copies are emptied: g_party and g_enemy_hearts keep theirs, so the next step after shows them.
    const std::size_t hide = hook.find(
        "if ((!blocks.empty() || foe) && TalkBlocked(game)) blocks.clear(), own.clear(), foe.reset();", step);
    REQUIRE(hide != std::string::npos);
    const std::size_t draw = hook.find("hud.Step(party, blocks, bottom, &log, now, own, foe ? &*foe : nullptr);", hide);
    REQUIRE(draw != std::string::npos);
    CHECK(draw < end);
    // Nothing returns between the two: the HUD's step runs hidden too, so what it showed goes.
    CHECK(hook.substr(hide, draw - hide).find("return") == std::string::npos);
    // The one rule: a load or the title, our own event, a menu, the game's talk window, Game Over. None of it is latched.
    const std::size_t rule = hook.find("bool TalkBlocked(CoopNativeUi::Game& game) {");
    REQUIRE(rule != std::string::npos);
    const std::string body = hook.substr(rule, hook.find("\n}", rule) - rule);
    for (const char* part : {"PlayUiDown()", "view.event", "GameMenuCovers()", "kGameTalkVtable", "kGameOverVtable"})
        CHECK(body.find(part) != std::string::npos);
    CHECK(body.find("static") == std::string::npos);
}
