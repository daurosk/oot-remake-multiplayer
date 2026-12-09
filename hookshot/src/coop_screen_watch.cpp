// SPDX-License-Identifier: GPL-3.0-or-later
// coop_screen_watch.h: the game's screens as the play-test bridge names them.
#include "coop_screen_watch.h"

#include <algorithm>
#include <cstdio>

namespace CoopScreenWatch {
namespace {

struct Row {
    std::uint64_t vtable;   // main offset
    const char* name;
    int rank;               // higher: takes input before the others; 0: takes no input
};
// docs/game-ui.md "The screens co-op cares about" (guest vtable - 0x80020000), and coop_pause_tab.h's blockers.
constexpr Row kRows[] = {
    {0x4befbf8, "system_window", 90},   // UISystemWindowScreen: the System page's and the title's questions
    {0x4bef840, "load_question", 90},   // UISystemSaveLoadScreen: the save and load questions
    {0x4be3820, "amiibo", 90},          // UIAmiiboWindowScreen
    {0x4be7068, "game_over", 85},       // UIGameOverScreen
    {0x4bef108, "options", 80},         // UISystemOptionScreen
    {0x4beeba0, "load_list", 75},       // UISystemLoadListScreen: the save list
    {0x4bef4a0, "system_overlay", 70},  // UISystemOverlayScreen: the System page's child windows
    {0x4be91f8, "talk", 65},            // MessageDialogScreen: a talk's message window
    {0x4bed430, "item_wheel", 60},      // UIShortCutScreen: the R button's item choice
    {0x4bea4f8, "ocarina", 60},         // UIOcarinaScreen: the ocarina's notes
    {0x4be7798, "key_items", 55},       // UIImportantMenuScreen: the - menu's Key Items panel
    {0x4be4a18, "threads", 55},         // UIChallengeMenuScreen: the - menu's Threads of Time panel
    {0x4bebaa8, "pause", 50},           // UIPlusMenuScreen: the pause menu's pages
    {0x4bf06e8, "title", 40},           // UITitleScreen
    {0x4be8aa0, "menu_strip", 0},       // UIMenuOverlayScreen: the pause menu's tabs
    {0x4be8300, "hud", 0},              // UIMapMenuScreen: the HUD and the Map page
    {0x4beb710, "player_status", 0},    // UIPlayerStatusScreen: hearts and rupees
    {0x4bed7c8, "banner", 0},           // UISimpleInfoScreen
    {0x4be9678, "subtitle", 0},         // UIMessageInGameScreen
    {0x4be42e8, "balloons", 0},         // UIBalloonMessageScreen
    {0x4be9a10, "message_log", 0},      // UIMessageLogScreen01
    {0x4be56b8, "name_card", 0},        // UIDemoNicknameScreen
};

int RankOf(std::string_view name) {
    for (const Row& r : kRows) {
        if (name == r.name) return r.rank;
    }
    return 0;
}

bool Shown(const Seen& s) {
    return s.state == 1 || s.state == 2;   // (0 not up, 3 closing)
}

std::string Quote(std::string_view s) {
    std::string out = "\"";
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (u < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", u);
            out += buf;
        } else {
            out += c;
        }
    }
    return out + "\"";
}

}  // namespace

const char* NameOf(std::uint64_t vtable_offset) {
    for (const Row& r : kRows) {
        if (r.vtable == vtable_offset) return r.name;
    }
    return nullptr;
}

bool TakesInput(std::string_view name) {
    return RankOf(name) > 0;
}

const char* CategoryWord(int category) {
    // docs/game-ui.md "The page index and the menu manager": the categories' names at 0x83f32720.
    static constexpr const char* kWords[] = {"collection", "threads", "map", "equipment", "items", "system", "key_items"};
    return category >= 0 && category < 7 ? kWords[category] : "";
}

void Watch::Note(const Seen& s) {
    std::lock_guard lock(mutex_);
    for (Seen& x : seen_) {
        if (x.name == s.name) {
            x = s;
            return;
        }
    }
    seen_.push_back(s);
}

std::vector<Seen> Watch::Up(std::uint64_t now_ms, std::uint64_t frame_now, bool held) const {
    std::vector<Seen> up;
    {
        std::lock_guard lock(mutex_);
        for (const Seen& s : seen_) {
            const bool recent = now_ms >= s.ms && now_ms - s.ms <= kFreshMs;
            const bool held_fresh = held && frame_now <= s.frame + kFreshFrames;
            if (Shown(s) && (recent || held_fresh)) up.push_back(s);
        }
    }
    Order(up);
    return up;
}

void Watch::Clear() {
    std::lock_guard lock(mutex_);
    seen_.clear();
}

Watch& TheWatch() {
    static Watch w;
    return w;
}

void Order(std::vector<Seen>& up) {
    std::stable_sort(up.begin(), up.end(), [](const Seen& a, const Seen& b) { return RankOf(a.name) > RankOf(b.name); });
}

std::string Json(const std::vector<Seen>& up, const std::string& page) {
    const Seen* top = !up.empty() && TakesInput(up.front().name) ? &up.front() : nullptr;
    const auto any = [&](std::string_view n) {
        return std::any_of(up.begin(), up.end(), [&](const Seen& s) { return s.name == n; });
    };
    // The pause menu is up while its pages or its tab strip are (the - menu's Map page has no screen of its own: the
    // strip and the HUD show it).
    const bool menu = any("pause") || any("menu_strip");
    std::string out = "{\"name\":";
    if (top) out += Quote(top->name);
    else out += menu ? "\"pause\"" : any("hud") ? "\"game\"" : "null";
    out += ",\"focused\":" + (top && !top->focused.empty() ? Quote(top->focused) : std::string("null"));
    out += ",\"focused_index\":" + (top && top->focused_index >= 0 ? std::to_string(top->focused_index) : std::string("null"));
    out += std::string(",\"ready\":") + (top && top->ready ? "true" : "false");
    out += ",\"page\":" + (menu && !page.empty() ? Quote(page) : std::string("null"));
    out += ",\"up\":[";
    bool first = true;
    for (const Seen& s : up) {
        out += std::string(first ? "" : ",") + Quote(s.name);
        first = false;
    }
    return out + "]}";
}

}  // namespace CoopScreenWatch
