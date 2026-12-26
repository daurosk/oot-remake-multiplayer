// coop_mods_tab.h, the module's part: the one Tab, handed to Hookshot as tab 2 (hos_coop_menu.h) through
// coop_pause.cpp's exports. Only in hookshot_coop.dll (the tests drive Tab itself).
#include "coop_mods_tab.h"

#include <memory>
#include <mutex>

#include "coop_enemy_set.h"
#include "coop_mod_share.h"
#include "coop_mods_runtime.h"
#include "coop_rando.h"
#include "coop_pause.h"

namespace CoopModsTab {

namespace {

std::mutex g_mutex;
std::unique_ptr<Tab> g_tab;

Tab* TheTab() {  // under g_mutex
    if (!g_tab && CoopModsRuntime::Loader() != nullptr) {
        Tab::Sources s;
        s.loader = CoopModsRuntime::Loader();
        s.coop = [] {
            const CoopModShare::View v = CoopModShare::Now();
            // (row 280: a part with files left out says so first, solo too: coop_part_fallback.h)
            std::vector<std::string> out = CoopModsRuntime::PartFallbackLines();
            if (CoopEnemySet::Unknown()) out.push_back(CoopEnemySet::kUnknownSays);
            if (!v.connected) return out;
            if (!v.hosting && !v.host_list_known) out.push_back("Co-op: waiting for the host's list of mods.");
            for (const std::string& d : v.differences) out.push_back("Co-op: " + d);
            for (const std::string& g : v.guests_differ) out.push_back("Co-op: " + g);
            if (!v.hosting && v.host_list_known && v.differences.empty()) {
                out.push_back("Co-op: your mods match the host's.");
            }
            return out;
        };
        s.rando = [] {
            CoopRando::Rando* r = CoopModsRuntime::Rando();
            return r != nullptr ? r->Status() : std::string();
        };
        s.rando_settings = [](const std::string& settings_string) {
            return CoopModsRuntime::RandoSettingsSummary(settings_string);
        };
        // design-rando-settings-menu-0143 phase 2: the Customize settings pages ask the installed OOTRR (its schema,
        // decode, encode, plando options) through the one tool, off the game's thread; every call looks it up anew.
        s.rando_tool.schema = []() -> std::shared_ptr<const CoopRandoSchema::Schema> {
            CoopRandoTool::Tool* t = CoopModsRuntime::RandoTool();
            return t != nullptr ? t->Schema() : nullptr;
        };
        s.rando_tool.problem = [] {
            CoopRandoTool::Tool* t = CoopModsRuntime::RandoTool();
            return t != nullptr ? t->Problem() : std::string("no OOTRR program");
        };
        s.rando_tool.decode = [](std::string text, std::uint64_t generation) {
            if (CoopRandoTool::Tool* t = CoopModsRuntime::RandoTool()) t->Decode(std::move(text), generation);
        };
        s.rando_tool.encode = [](CoopRandoSchema::Values values, std::uint64_t generation) {
            if (CoopRandoTool::Tool* t = CoopModsRuntime::RandoTool()) t->Encode(std::move(values), generation);
        };
        s.rando_tool.take = [](std::uint64_t generation) -> std::optional<CoopRandoTool::Tool::Result> {
            CoopRandoTool::Tool* t = CoopModsRuntime::RandoTool();
            return t != nullptr ? t->Take(generation) : std::nullopt;
        };
        s.rando_tool.locations = [](const CoopRandoSchema::Values& settings) {
            CoopRandoTool::Tool* t = CoopModsRuntime::RandoTool();
            return t != nullptr ? t->Locations(settings) : std::vector<std::string>{};
        };
        s.coop_on = [] { return CoopModShare::Now().connected; };
        g_tab = std::make_unique<Tab>(std::move(s));
        // (rows 472 + 473: Longshot's own Restart, asked through the menu: patch 0072, HOS_COOP_MENU_WANT_RESTART)
        g_tab->OnReset([] { CoopPause::WantRestart(); });
    }
    return g_tab.get();
}

}  // namespace

bool Available() {
    return CoopModsRuntime::Loader() != nullptr;
}

const char* TabName() {
    return "Mods";
}

bool View(CoopPauseMenu::View* out, bool* on_mod_page) {
    if (out == nullptr || on_mod_page == nullptr) return false;
    std::lock_guard lock(g_mutex);
    Tab* tab = TheTab();
    if (tab == nullptr) return false;
    tab->Poll();   // (v4: the window's answers to the page's edits, coop_mods_edits.h)
    *out = tab->view();
    *on_mod_page = tab->on_mod_page();
    return true;
}

bool MenuInput(int event, int arg, int arg2) {
    std::lock_guard lock(g_mutex);
    Tab* tab = TheTab();
    if (tab == nullptr) return false;
    switch (event) {
    case HOS_COOP_MENU_UP: return tab->Press(Input::kUp);
    case HOS_COOP_MENU_DOWN: return tab->Press(Input::kDown);
    case HOS_COOP_MENU_LEFT: return tab->Press(Input::kLeft);
    case HOS_COOP_MENU_RIGHT: return tab->Press(Input::kRight);
    case HOS_COOP_MENU_CONFIRM: return tab->Press(Input::kDecide);
    case HOS_COOP_MENU_BACK: return tab->Press(Input::kBack);
    case HOS_COOP_MENU_SHOW: tab->Show(); return true;
    case HOS_COOP_MENU_HIDE: tab->Hide(); return true;
    case HOS_COOP_MENU_SELECT:
        if (arg >= 0) tab->Select(static_cast<std::size_t>(arg));
        return true;
    case HOS_COOP_MENU_CLICK:
        if (arg >= 0) tab->Click(static_cast<std::size_t>(arg), arg2 < 0 ? -1 : arg2 > 0 ? 1 : 0);
        return true;
    default: return false;
    }
}

bool Key(std::uint32_t vk, bool repeat) {
    (void)repeat;
    std::lock_guard lock(g_mutex);
    Tab* tab = g_tab.get();
    if (tab == nullptr || !tab->typing()) return false;
    if (vk == 0x70 || vk == 0x2D) return false;  // F1, Insert: Hookshot's (the menu closes)
    switch (vk) {
    case 0x0D: tab->Press(Input::kDecide); break;
    case 0x1B: tab->Press(Input::kBack); break;
    case 0x08: tab->Press(Input::kErase); break;
    default: break;
    }
    return true;  // every other key while typing: its character comes as Char
}

bool Char(std::uint32_t cp) {
    std::lock_guard lock(g_mutex);
    return g_tab != nullptr && g_tab->Char(cp);
}

bool SetTyped(const std::vector<std::uint32_t>& text) {
    std::lock_guard lock(g_mutex);
    return g_tab != nullptr && g_tab->SetTyped(text);
}

void Paste(const std::optional<std::string>& clip, bool into_typing) {
    std::lock_guard lock(g_mutex);
    if (g_tab != nullptr) g_tab->Paste(clip, into_typing);
}

bool TakePasteRequest() {
    std::lock_guard lock(g_mutex);
    return g_tab != nullptr && g_tab->TakePasteRequest();
}

bool KeysTaken() {
    std::lock_guard lock(g_mutex);
    return g_tab != nullptr && g_tab->typing();
}

std::optional<std::string> TakeCopyRequest() {
    std::lock_guard lock(g_mutex);
    return g_tab != nullptr ? g_tab->TakeCopyRequest() : std::nullopt;
}

void Copied(bool ok) {
    std::lock_guard lock(g_mutex);
    if (g_tab != nullptr) g_tab->Copied(ok);
}

void OpenRandomizer() {
    std::lock_guard lock(g_mutex);
    if (g_tab != nullptr) g_tab->OpenMod(CoopRando::kId);
}

}  // namespace CoopModsTab
