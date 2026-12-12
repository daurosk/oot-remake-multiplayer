// SPDX-License-Identifier: GPL-3.0-or-later
// The Mods tab (hookshot/src/coop_mods_tab.*) on a real Loader in a
// temporary mods folder: the list, a mod's page, switching, moving, settings
// of each kind, typing, the host's locked values and the notes.
#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <optional>
#include <fstream>
#include <string>
#include <vector>

#include "mod_temp.h"
#include "coop_mods.h"
#include "coop_mods_tab.h"
#include "coop_pause_tab.h"
#include "coop_text_fit.h"
#include "coop_rando.h"
#include "coop_forms_switch.h"

namespace fs = std::filesystem;
using CoopModsTab::Input;
using CoopModsTab::Tab;
using CoopPauseMenu::RowKind;

namespace {

void Put(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << text;
}

struct Mods {
    fs::path root = ModTestDir("coop-mods-tab-test");
    std::unique_ptr<CoopMods::Loader> loader;
    Mods() {
        std::error_code ec;
        fs::remove_all(root, ec);
        // patch 0011's exe, this run, indexed both
        Put(root / "coop-mods.applied", "coop-mods-applied 1 1\non 1 a-tunic\non 1 b-hud\n");
        Put(root / "b-hud" / "romfs" / "UI" / "a.zs", "x");
        Put(root / "b-hud" / "mod.json", R"({"id": "hud", "name": "Big HUD", "version": "2", "author": "someone",
            "description": "Bigger hearts.", "settings": [
              {"key": "size", "name": "Size", "type": "number", "min": 1, "max": 3, "default": 2},
              {"key": "look", "type": "choice", "choices": ["plain", {"value": "gold", "name": "Gold"}]},
              {"key": "label", "name": "Label", "type": "text", "max_length": 8},
              {"key": "glow", "name": "Glow", "type": "toggle", "restart": true},
              {"key": "seed", "name": "Seed", "type": "text", "shared": true}]})");
        Put(root / "a-tunic" / "romfs" / "UI" / "a.zs", "y");
        loader = std::make_unique<CoopMods::Loader>(root, CoopMods::Loader::Hooks{nullptr, 1, nullptr, nullptr});
        loader->Start();
    }
    ~Mods() {
        loader.reset();
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    std::string Value(const std::string& key) const {
        for (const auto& s : loader->Settings("b-hud")) {
            if (s.setting.key == key) return s.value;
        }
        return "?";
    }
};

int RowNamed(const CoopPauseMenu::View& v, const std::string& name) {
    for (std::size_t i = 0; i < v.rows.size(); ++i) {
        if (v.rows[i].name == name) return static_cast<int>(i);
    }
    return -1;
}

}  // namespace

TEST_CASE("mods tab: the list shows each mod with its switch, and Left / Right switch it") {
    Mods m;
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.Show();
    auto v = tab.view();
    REQUIRE(v.rows.size() == 2);
    CHECK(v.rows[0].name == "Big HUD 2");  // Hookshot's winner first: the name that sorts last
    CHECK(v.rows[0].kind == RowKind::kToggle);
    CHECK(v.rows[0].on);
    CHECK(v.selected == 0);
    CHECK(v.help == "Bigger hearts.");
    tab.Press(Input::kLeft);
    v = tab.view();
    CHECK_FALSE(v.rows[RowNamed(v, "Big HUD 2")].on);
    CHECK(v.gold == "Reset the game to use the changes.");
    // fix-rc-mods-tab-0141: no note rows on the list; the notice heads the help box, the row's help after it
    for (const auto& r : v.rows) CHECK(r.kind != RowKind::kNote);
    CHECK(v.help.rfind("Reset the game to use the changes.", 0) == 0);
    CHECK(v.help.find("Bigger hearts.") != std::string::npos);
    tab.Press(Input::kRight);
    CHECK(tab.view().rows[RowNamed(tab.view(), "Big HUD 2")].on);
    // native-tabs P4 (D4, N10): an On/Off box flips on either side: Right turns it off, Left on again
    tab.Press(Input::kRight);
    CHECK_FALSE(tab.view().rows[RowNamed(tab.view(), "Big HUD 2")].on);
    tab.Press(Input::kLeft);
    CHECK(tab.view().rows[RowNamed(tab.view(), "Big HUD 2")].on);
    CHECK_FALSE(tab.BackTaken());  // (Hookshot's menu is answered from it: coop_menu_handoff.h)
    CHECK_FALSE(tab.Press(Input::kBack));  // the list: the menu closes
}

TEST_CASE("mods tab: a mod's page moves it and changes each kind of setting") {
    Mods m;
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.Show();
    tab.Press(Input::kDecide);  // Big HUD's page
    CHECK(tab.on_mod_page());
    auto v = tab.view();
    // (native-tabs P4 review 1: the mod's name is the page's title in the left column, its By line the first line of
    // its About: neither takes a slot of the sheet)
    CHECK(v.title == "Big HUD");
    for (const auto& r : v.rows) CHECK(r.kind != RowKind::kHeading);
    CHECK(RowNamed(v, "By someone, version 2") < 0);
    // owner6: a one-page About is no row (A on it did nothing): the page opens on On, the description first in its help
    CHECK(RowNamed(v, "About") < 0);
    CHECK(v.rows[v.selected].name == "On");
    CHECK(v.help == "By someone, version 2\nBigger hearts. Off: the game leaves this mod out from its next start.");

    // owner6 (2026-12-09): no Move up / Move down rows (they did nothing a v4 game plays by)
    CHECK(RowNamed(tab.view(), "Move up") < 0);
    CHECK(RowNamed(tab.view(), "Move down") < 0);

    // Size (number 1 to 3): Right, Right stops at 3.
    tab.Press(Input::kDown);  // over the heading
    v = tab.view();
    REQUIRE(v.rows[v.selected].name == "Size");
    CHECK(v.rows[v.selected].left);
    tab.Press(Input::kRight);
    tab.Press(Input::kRight);
    CHECK(m.Value("size") == "3");
    CHECK_FALSE(tab.view().rows[tab.view().selected].right);
    // look (choice): its caption shown.
    tab.Press(Input::kDown);
    tab.Press(Input::kRight);
    v = tab.view();
    CHECK(v.rows[v.selected].value == "Gold");
    CHECK(m.Value("look") == "gold");
    // Label (text): typed, Erase, Enter.
    tab.Press(Input::kDown);
    tab.Press(Input::kDecide);
    CHECK(tab.typing());
    for (const char c : std::string("Hey!")) tab.Char(static_cast<unsigned char>(c));
    tab.Press(Input::kErase);
    CHECK(tab.view().rows[tab.view().selected].value == "Hey_");
    tab.Press(Input::kDecide);
    CHECK_FALSE(tab.typing());
    CHECK(m.Value("label") == "Hey");
    // Too long for its max_length (8): typing stops at the limit (nothing longer can be Done).
    tab.Press(Input::kDecide);
    for (const char c : std::string("123456789")) tab.Char(static_cast<unsigned char>(c));
    tab.Press(Input::kDecide);
    CHECK(m.Value("label") == "Hey12345");
    // Glow (toggle, restart): Confirm flips it, the help says so.
    tab.Press(Input::kDown);
    v = tab.view();
    CHECK(v.help.find("Counts after a restart.") != std::string::npos);
    tab.Press(Input::kDecide);
    CHECK(m.Value("glow") == "1");

    CHECK(tab.BackTaken());
    CHECK(tab.Press(Input::kBack));
    CHECK_FALSE(tab.on_mod_page());
    CHECK_FALSE(tab.BackTaken());
    // back on Big HUD's row; the restart is the help's first line, no note rows (fix-rc-mods-tab-0141)
    v = tab.view();
    for (const auto& r : v.rows) CHECK(r.kind != RowKind::kNote);
    CHECK(v.selected == RowNamed(v, "Big HUD 2"));
    CHECK(v.help.rfind("Reset the game to use the changes.", 0) == 0);
}


TEST_CASE("mods tab: typing stops at the setting's max_length and a long value shows its end") {
    Mods m;
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.Show();
    tab.Press(Input::kDecide);
    for (int i = 0; i < 3; ++i) tab.Press(Input::kDown);   // (On first; no About of one page, no Move rows: Size, look, Label)
    auto v = tab.view();
    REQUIRE(v.rows[v.selected].name == "Label");
    tab.Press(Input::kDecide);
    for (const char c : std::string("123456789")) tab.Char(static_cast<unsigned char>(c));
    CHECK(tab.view().rows[tab.view().selected].value == "12345678_");   // max_length 8: the rest is not taken
    tab.Press(Input::kDecide);
    CHECK(m.Value("label") == "12345678");
    // The seed row (no max_length: 64): 100 typed show the END with "..." before it.
    tab.Press(Input::kDown);
    tab.Press(Input::kDown);
    v = tab.view();
    REQUIRE(v.rows[v.selected].name == "Seed");
    tab.Press(Input::kDecide);
    for (int i = 0; i < 100; ++i) tab.Char('a' + i % 26);
    v = tab.view();
    const std::string shown = v.rows[v.selected].value;
    CHECK(shown.rfind("...", 0) == 0);
    CHECK(shown.size() == 40 + 1);                       // 40 characters and the cursor
    CHECK(shown.back() == '_');
    CHECK(v.hint.find("64 bytes") != std::string::npos);
}

TEST_CASE("mods tab: Paste into a text row (the pad's way) and Ctrl+V while typing") {
    Mods m;
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.Show();
    tab.Press(Input::kDecide);
    for (int i = 0; i < 3; ++i) tab.Press(Input::kDown);   // (On first; no About of one page, no Move rows)
    auto v = tab.view();
    REQUIRE(v.rows[v.selected].name == "Label");
    CHECK(v.change == "Paste");
    // Right asks; the module hands the clipboard: the value is replaced, line breaks and spaces dropped.
    CHECK_FALSE(tab.TakePasteRequest());
    tab.Press(Input::kRight);
    REQUIRE(tab.TakePasteRequest());
    CHECK_FALSE(tab.TakePasteRequest());
    tab.Paste(std::string("  AB\r\nCD \n"), false);
    CHECK(m.Value("label") == "ABCD");
    CHECK(tab.view().gold.rfind("Pasted", 0) == 0);
    // Too long for max_length 8: nothing changes, and it says why.
    tab.Press(Input::kLeft);
    REQUIRE(tab.TakePasteRequest());
    tab.Paste(std::string("123456789"), false);
    CHECK(m.Value("label") == "ABCD");
    CHECK_FALSE(tab.view().gold.empty());
    // The clipboard could not be read: said, the value kept.
    tab.Press(Input::kRight);
    REQUIRE(tab.TakePasteRequest());
    tab.Paste(std::nullopt, false);
    CHECK(m.Value("label") == "ABCD");
    CHECK(tab.view().gold.find("clipboard") != std::string::npos);
    // A paste that comes after the player moved to another row is dropped.
    tab.Press(Input::kRight);
    REQUIRE(tab.TakePasteRequest());
    tab.Press(Input::kUp);
    tab.Paste(std::string("ZZ"), false);
    CHECK(m.Value("label") == "ABCD");
    tab.Press(Input::kDown);
    // Ctrl+V while typing joins the typed text (UTF-8 kept whole, cut on a character's edge at max_length).
    tab.Press(Input::kDecide);
    REQUIRE(tab.typing());
    tab.Paste(std::string("\xC3\xA9\xE4\xBD\xA0X"), true);   // e-acute (2), a CJK character (3), X (1): ABCD + 6 > 8
    CHECK(tab.view().rows[tab.view().selected].value == "ABCD\xC3\xA9_");   // room 4: the e-acute fits, the CJK character (3) does not
    CHECK_FALSE(tab.view().gold.empty());
}

TEST_CASE("mods tab: Paste is only for text rows (a number row still steps)") {
    Mods m;
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.Show();
    tab.Press(Input::kDecide);
    tab.Press(Input::kDown);   // (On first; no About of one page, no Move rows)
    auto v = tab.view();
    REQUIRE(v.rows[v.selected].name == "Size");
    CHECK(v.change == "Switch");
    tab.Press(Input::kRight);
    CHECK_FALSE(tab.TakePasteRequest());   // a number row's sides still step it
    CHECK(m.Value("size") == "3");
    tab.Paste(std::string("x"), false);    // nothing asked, not a text row: nothing happens
    tab.Paste(std::string("x"), true);
    CHECK(m.Value("size") == "3");
}

TEST_CASE("mods tab: the host's value is locked, and co-op has its line") {
    Mods m;
    m.loader->SetHostValues(std::vector<CoopMods::SharedValue>{{"hud", "seed", "HOST"}});
    Tab tab({m.loader.get(), [] { return std::vector<std::string>{"Co-op: missing x (the host has it)"}; },
             [] { return std::string("seed AB is ready"); }});
    tab.Show();
    auto v = tab.view();
    CHECK(RowNamed(v, "Co-op: missing x (the host has it)") < 0);   // (no row: the help's first line)
    CHECK(v.help.rfind("Co-op: missing x (the host has it)", 0) == 0);
    CHECK(RowNamed(v, "Randomizer: seed AB is ready") < 0);  // on the randomizer's page, not the list
    tab.Click(static_cast<std::size_t>(RowNamed(v, "Big HUD 2")), 0);  // the name: its page
    v = tab.view();
    const int seed = RowNamed(v, "Seed");
    REQUIRE(seed > 0);
    CHECK(v.rows[seed].fixed);
    CHECK(v.rows[seed].value == "HOST");
    tab.Select(static_cast<std::size_t>(seed));
    CHECK(tab.view().help == "The host sets this");   // (native-tabs P4, D7: the locked row says so where it stands)
    tab.Click(static_cast<std::size_t>(seed), 0);
    CHECK_FALSE(tab.typing());
    CHECK(tab.view().gold == "The host sets this");
}

TEST_CASE("mods tab: the randomizer's row is its own On/Off box, A opens its page (native-tabs P4, B9)") {
    Mods m;
    Put(m.root / CoopRando::kFolder / "mod.json", CoopRando::ManifestText());
    m.loader->Refresh();
    Tab tab({m.loader.get(), nullptr, [] { return std::string("seed AB is ready"); }});
    tab.Show();
    auto v = tab.view();
    const int row = RowNamed(v, "OoT Remake Randomizer");  // no version; its switch is its own "Randomizer" setting
    REQUIRE(row >= 0);
    CHECK(v.rows[row].kind == RowKind::kToggle);
    CHECK(v.rows[row].value.empty());
    CHECK_FALSE(v.rows[row].fixed);
    CHECK(RowNamed(v, "Randomizer: seed AB is ready") < 0);
    CHECK(v.rows[RowNamed(v, "Big HUD 2")].kind == RowKind::kToggle);  // the other mods keep their switch
    const auto rando_on = [&] {
        for (const auto& r : m.loader->Rows()) {
            if (r.id == CoopRando::kId) return r.on;
        }
        return false;
    };
    const bool was_on = rando_on();
    const auto switch_on = [&] { return m.loader->Value(CoopRando::kId, "on") == "1"; };
    const bool sw_was = switch_on();
    CHECK(v.rows[row].on == sw_was);
    tab.Click(static_cast<std::size_t>(row), 1);  // the value's half: flips the switch, stays on the list
    CHECK_FALSE(tab.on_mod_page());
    CHECK(switch_on() != sw_was);
    CHECK(rando_on() == was_on);   // (the mod itself stays on: only its switch setting)
    tab.Select(static_cast<std::size_t>(row));
    tab.Press(Input::kLeft);      // Left flips it back
    CHECK(switch_on() == sw_was);
    tab.Click(static_cast<std::size_t>(row), 0);  // the name: its page
    CHECK(tab.on_mod_page());
    v = tab.view();
    // (fix-mods-rando-page-fit-0141: the status is no row: it heads the switch row's help)
    CHECK(RowNamed(v, "Randomizer: seed AB is ready") < 0);
    const int sw = RowNamed(v, "Randomizer");
    REQUIRE(sw >= 0);
    CHECK(v.rows[sw].kind == RowKind::kToggle);
    CHECK(tab.BackTaken());
    CHECK(tab.Press(Input::kBack));
    CHECK_FALSE(tab.on_mod_page());
    CHECK_FALSE(tab.BackTaken());
    tab.Select(static_cast<std::size_t>(row));
    CHECK(tab.Press(Input::kRight));  // Right flips it, the list stays
    CHECK_FALSE(tab.on_mod_page());
    CHECK(switch_on() != sw_was);
    CHECK(tab.Press(Input::kDecide));  // A: its page
    CHECK(tab.on_mod_page());
}

TEST_CASE("mods tab: as a guest the randomizer's row is fixed and says the host sets it (native-tabs P4 review 2)") {
    Mods m;
    Put(m.root / CoopRando::kFolder / "mod.json", CoopRando::ManifestText());
    m.loader->Refresh();
    m.loader->SetHostValues(std::vector<CoopMods::SharedValue>{{CoopRando::kId, "on", "1"}});
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.Show();
    auto v = tab.view();
    const int row = RowNamed(v, "OoT Remake Randomizer");
    REQUIRE(row >= 0);
    CHECK(v.rows[row].kind == RowKind::kToggle);
    CHECK(v.rows[row].fixed);   // (looks locked, as the Enemy forms row and a locked setting)
    tab.Select(static_cast<std::size_t>(row));
    v = tab.view();
    REQUIRE(v.selected == row);
    CHECK(v.help == "The host sets this");
    const std::string before = m.loader->Value(CoopRando::kId, "on");
    tab.Press(Input::kRight);   // (no change: the host's)
    CHECK(m.loader->Value(CoopRando::kId, "on") == before);
    CHECK(tab.view().gold == "The host sets this");
    CHECK(tab.Press(Input::kDecide));   // A still opens its page
    CHECK(tab.on_mod_page());
    CHECK(tab.view().title == "OoT Remake Randomizer");
}

// Row 447 (Deeder): a ~700-character OOTRR settings string was refused ("longer than this setting takes (400)").
// It is pasted whole now, kept after a restart (the settings file), and only a string past the shared cap is refused.
TEST_CASE("mods tab: row 447 - a long OOTRR settings string is pasted whole and kept") {
    const std::string player = "OOTRR1-AMAQABABAAD" + std::string(676, 'Q') + "AQD365";   // 700 characters
    const std::string longest = "OOTRR1-" + std::string(CoopRando::kSettingsMax - 7, 'Q');
    for (const std::string& text : {player, longest}) {
        Mods m;
        Put(m.root / CoopRando::kFolder / "mod.json", CoopRando::ManifestText());
        m.loader->Refresh();
        Tab tab({m.loader.get(), nullptr, nullptr});
        tab.Show();
        tab.Click(static_cast<std::size_t>(RowNamed(tab.view(), "OoT Remake Randomizer")), 0);
        REQUIRE(tab.on_mod_page());
        const int row = RowNamed(tab.view(), "Settings string");
        REQUIRE(row > 0);
        tab.Select(static_cast<std::size_t>(row));
        tab.Press(Input::kRight);
        REQUIRE(tab.TakePasteRequest());
        tab.Paste(text + "\r\n", false);
        CHECK(m.loader->Value(CoopRando::kId, "settings") == text);
        CHECK(tab.view().gold.rfind("Pasted", 0) == 0);
        // One character past the cap: refused with the cap named, the value kept.
        tab.Press(Input::kRight);
        REQUIRE(tab.TakePasteRequest());
        tab.Paste("OOTRR1-" + std::string(CoopRando::kSettingsMax, 'Q'), false);
        CHECK(m.loader->Value(CoopRando::kId, "settings") == text);
        CHECK(tab.view().gold.find(std::to_string(CoopRando::kSettingsMax)) != std::string::npos);
        // A restart reads it back from the settings file whole.
        m.loader.reset();
        m.loader = std::make_unique<CoopMods::Loader>(m.root, CoopMods::Loader::Hooks{nullptr, 1, nullptr, nullptr});
        m.loader->Start();
        CHECK(m.loader->Value(CoopRando::kId, "settings") == text);
    }
}

// design-rando-settings-menu-0143 phase 1: a pasted string's help says what it changes (the words OOTRR's decode gives,
// CoopModsRuntime::RandoSettingsSummary), the row's own help after it; nothing asked for an empty or invalid value.
TEST_CASE("mods tab: the Settings string row's help names what a valid settings string changes") {
    Mods m;
    Put(m.root / CoopRando::kFolder / "mod.json", CoopRando::ManifestText());
    m.loader->Refresh();
    std::vector<std::string> asked;
    std::string words;
    Tab tab({m.loader.get(), nullptr, nullptr, [&](const std::string& s) {
                 asked.push_back(s);
                 return words;
             }});
    tab.Show();
    tab.Click(static_cast<std::size_t>(RowNamed(tab.view(), "OoT Remake Randomizer")), 0);
    REQUIRE(tab.on_mod_page());
    const int row = RowNamed(tab.view(), "Settings string");
    REQUIRE(row > 0);
    tab.Select(static_cast<std::size_t>(row));
    const std::string own = tab.view().help;
    CHECK(asked.empty());  // (no string: nothing to word)
    tab.Press(Input::kRight);
    REQUIRE(tab.TakePasteRequest());
    tab.Paste("  OOTRR1-AMAQAJQBAETQCAJTAEAU4AICNEAQA3QC7IAYOAIBABQKQ \r\n", false);
    REQUIRE(m.loader->Value(CoopRando::kId, "settings") == "OOTRR1-AMAQAJQBAETQCAJTAEAU4AICNEAQA3QC7IAYOAIBABQKQ");
    tab.Select(static_cast<std::size_t>(row));
    CHECK(tab.view().help == own);  // not known yet: the row's own help
    REQUIRE_FALSE(asked.empty());
    CHECK(asked.back() == "OOTRR1-AMAQAJQBAETQCAJTAEAU4AICNEAQA3QC7IAYOAIBABQKQ");
    words = "Custom: 2 changed: Kokiri Forest: Open; Enemy health: 1.25x";
    const std::string help = tab.view().help;
    CHECK_MESSAGE(help.rfind(words, 0) == 0, help);  // first; the row's own words after it as far as the box's page rule lets them
    CHECK(CoopModsTab::HelpPages(help).size() == 1);  // (one page of the help box)
}

// Row 359 (rc11 hand shots): the host cycled the randomizer's Settings preset and put it back to Default; every step
// was a Set, so a seed was built for Keysanity (and sent to the guest, who built it too). A "restart" choice is now
// browsed with Left / Right and set by A only.
TEST_CASE("mods tab: row 359 - browsing the randomizer's Settings preset sets nothing until A") {
    Mods m;
    Put(m.root / CoopRando::kFolder / "mod.json", CoopRando::ManifestText());
    m.loader->Refresh();
    int sets = 0;
    m.loader->OnSetting([&](const std::string& id, const std::string& key, const std::string&) {
        if (id == CoopRando::kId && key == "preset") ++sets;
    });
    const auto preset = [&] { return m.loader->Value(CoopRando::kId, "preset"); };
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.Show();
    tab.Select(static_cast<std::size_t>(RowNamed(tab.view(), "OoT Remake Randomizer")));
    tab.Press(Input::kDecide);
    REQUIRE(tab.on_mod_page());
    const auto to_settings = [&] {
        for (int i = 0; i < 40 && tab.view().rows[tab.view().selected].name != "Settings"; ++i) tab.Press(Input::kDown);
        REQUIRE(tab.view().rows[tab.view().selected].name == "Settings");
    };
    to_settings();
    const std::string was = preset();
    const std::string shown = tab.view().rows[tab.view().selected].value;
    // Right, Right, Left, Left: the row shows each preset, nothing is set, and back on the stored one nothing waits.
    tab.Press(Input::kRight);
    CHECK(tab.view().rows[tab.view().selected].value != shown);
    CHECK(tab.view().help == "Press again to confirm");
    tab.Press(Input::kRight);
    tab.Press(Input::kLeft);
    tab.Press(Input::kLeft);
    CHECK(tab.view().rows[tab.view().selected].value == shown);
    CHECK(tab.view().help != "Press again to confirm");
    CHECK(preset() == was);
    CHECK(sets == 0);
    // Browsed, then moved away or Back: dropped, nothing set.
    tab.Press(Input::kRight);
    tab.Press(Input::kUp);
    tab.Press(Input::kDown);
    CHECK(tab.view().rows[tab.view().selected].value == shown);
    tab.Press(Input::kRight);
    tab.Press(Input::kBack);
    tab.Press(Input::kDecide);
    to_settings();
    CHECK(tab.view().rows[tab.view().selected].value == shown);
    CHECK(sets == 0);
    // Browsed, then A: that one value is set, once.
    tab.Press(Input::kRight);
    const std::string picked = tab.view().rows[tab.view().selected].value;
    tab.Press(Input::kDecide);
    CHECK(sets == 1);
    CHECK(preset() != was);
    CHECK(tab.view().rows[tab.view().selected].value == picked);
    CHECK(tab.view().help != "Press again to confirm");
    // A setting without "restart" still changes at once (Big HUD's look, the test above).
}

TEST_CASE("mods tab: an empty folder says where mods go") {
    const fs::path root = ModTestDir("coop-mods-tab-empty");
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root);
    CoopMods::Loader loader(root, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Tab tab({&loader, nullptr, nullptr});
    tab.Show();
    const auto v = tab.view();
    // The folder's path is long, so the sentence comes as the rows a NOTE line is.
    std::string said;
    for (const auto& row : v.rows) {
        CHECK(row.kind == RowKind::kNote);
        said += (said.empty() ? "" : " ") + row.name;   // (the rows break at spaces: put them back)
    }
    REQUIRE_FALSE(v.rows.empty());
    CHECK(said.find("Put each mod in its own folder there.") != std::string::npos);
    CHECK(v.selected == -1);
    fs::remove_all(root, ec);
}

TEST_CASE("mods tab: a text longer than a row is handed over as several note rows") {
    using CoopModsTab::NoteLines;
    // A NOTE row is a line of the - page's list with no value: CoopPauseTab cuts it to kListLineChars letters of width
    // and bytes (row 139: 0.11.10 broke at 76 cells and the list cut each line at 30), so a longer text is broken here
    // within both, and the list never cuts a note's line.
    CHECK(CoopModsTab::kNoteLetters == CoopPauseTab::kListLineChars);
    const std::string text = "打乱宝箱、迷宫道具和奖励（OOTRR）。联机时所有人玩房主的种子，拾取共享。换种子只需重启游戏，不用重新构建。";
    const std::vector<std::string> lines = NoteLines(text);
    REQUIRE(lines.size() >= 2);
    std::string joined;
    for (const std::string& line : lines) {
        CHECK(line.size() <= CoopModsTab::kNoteLetters);
        CHECK(CoopTextFit::Halves(line) <= 2 * CoopModsTab::kNoteLetters);
        CHECK(CoopTextFit::Fit(line, CoopPauseTab::kListLineChars) == line);   // (the list shows it whole)
        joined += line;
    }
    CHECK(joined == text);
    CHECK(lines[0].rfind("打乱宝箱、", 0) == 0);
    // The Mods tab's co-op line of the 0.11.12 proof (cut at 30 beside an empty value box): one line, whole.
    const std::string coop = "Co-op: Player 2 (B): 1 mod differs from the host's";
    const std::vector<std::string> one = NoteLines(coop);
    REQUIRE(!one.empty());
    for (const std::string& line : one) CHECK(CoopTextFit::Fit(line, CoopPauseTab::kListLineChars) == line);

    // A newline is a break of its own; a short text is one row.
    CHECK(NoteLines("Short.") == std::vector<std::string>{"Short."});
    CHECK(NoteLines(std::string("a\nb")) == std::vector<std::string>{"a", "b"});

    // An English text breaks at a space rather than inside a word.
    const std::vector<std::string> words =
        NoteLines("Speeds the game up a little so that a long walk does not feel like one, and stops at once.");
    REQUIRE(words.size() >= 2);
    for (const std::string& line : words) {
        CHECK(line.front() != ' ');
        CHECK(line.back() != ' ');
        CHECK(line.find("  ") == std::string::npos);
    }
}

namespace {
// Whole in the help box (kHelpWidth x kHelpLines): a fifth line would be the cut.
bool FitsHelpBox(const std::string& text) {
    const std::string shown = CoopPauseTab::HelpText(text, CoopPauseTab::kHelpWidth, CoopPauseTab::kHelpLines + 1);
    return std::count(shown.begin(), shown.end(), '\n') < static_cast<std::ptrdiff_t>(CoopPauseTab::kHelpLines);
}
}  // namespace

TEST_CASE("mods tab: a long note and description are pages of the About row, the note first, nothing cut") {
    const fs::path root = ModTestDir("coop-mods-tab-long");
    std::error_code ec;
    fs::remove_all(root, ec);
    const std::string description =
        "Shuffles chests, dungeon items and rewards (OOTRR). In co-op everyone plays the host's seed and every pickup is shared. A new seed needs a restart of the game, never a game build.";
    Put(root / "long" / "mod.json",
        R"json({"id": "long", "name": "Long", "description": "Shuffles chests, dungeon items and rewards (OOTRR). In co-op everyone plays the host's seed and every pickup is shared. A new seed needs a restart of the game, never a game build."})json");
    {
        CoopMods::Loader loader(root, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Tab tab({&loader, nullptr, nullptr});
        tab.Show();
        // the list: the help is a first page that fits whole (no "...")
        const auto list = tab.view();
        CHECK(list.help.find("...") == std::string::npos);
        CHECK(FitsHelpBox(list.help));
        tab.Press(Input::kDecide);
        REQUIRE(tab.on_mod_page());
        for (const auto& row : tab.view().rows) CHECK((row.kind != RowKind::kNote || row.name.rfind("By ", 0) == 0));
        const auto first = tab.view();
        REQUIRE(first.rows[first.selected].name == "About");
        const std::string count = first.rows[first.selected].value;   // "1/2"
        REQUIRE(count.size() == 3);
        REQUIRE(count.rfind("1/", 0) == 0);
        const int pages = count[2] - '0';
        REQUIRE(pages >= 2);   // (183 letters do not fit 40 x 4)
        std::string joined;
        for (int page = 0; page < pages; ++page) {
            const auto v = tab.view();
            REQUIRE(v.rows[v.selected].name == "About");
            CHECK(FitsHelpBox(v.help));   // fits the help box whole: nothing cut
            CHECK(v.help.find("...") == std::string::npos);
            joined += (joined.empty() ? "" : " ") + v.help;
            tab.Press(Input::kDecide);   // the next page; the last one goes round to the first
        }
        CHECK(tab.view().rows[tab.view().selected].value == "1/" + std::to_string(pages));
        std::string flat;
        for (const char c : joined) flat += c == '\n' ? ' ' : c;
        CHECK(flat == description);
    }
    fs::remove_all(root, ec);
}

TEST_CASE("mods tab: HelpPages puts the note before the description and every page fits the help box") {
    const std::string note = "Start Squadala.bat once so the game is built with this mod, then turn it on.";
    const std::string text = note + "\n" +
        "Shuffles chests, dungeon items and rewards (OOTRR). In co-op everyone plays the host's seed.";
    const auto pages = CoopModsTab::HelpPages(text);
    REQUIRE(pages.size() >= 2);
    CHECK(pages.front().rfind("Start Squadala.bat", 0) == 0);
    for (const auto& p : pages) {
        CHECK(FitsHelpBox(p));
        CHECK(p.find("...") == std::string::npos);
    }
    CHECK(CoopModsTab::HelpPages("").empty());
    CHECK(CoopModsTab::HelpPages("Short.") == std::vector<std::string>{"Short."});
    // Chinese has no spaces: the pages still fit
    const auto zh = CoopModsTab::HelpPages("打乱宝箱、迷宫道具和奖励（OOTRR）。联机时所有人玩房主的种子，拾取共享。换种子只需重启游戏，不用重新构建。再加一句话让它变得更长一些。");
    for (const auto& p : zh) CHECK(FitsHelpBox(p));
}

TEST_CASE("mods tab: a help page ends where a sentence does (rc4: the list's help ended '... needs a restart of the')") {
    // tabs-card-0121: the Mods list shows the About text's first page alone; it ended mid-sentence at a word
    const std::string description =
        "Shuffles chests, dungeon items and rewards (OOTRR). In co-op everyone plays the host's seed and every pickup is shared. A new seed needs a restart of the game, never a game build.";
    const auto pages = CoopModsTab::HelpPages(description);
    // (row 373: the help box is the title's width now, so the pages are counted by the rule, not by their words)
    REQUIRE(pages.size() >= 2);
    std::string joined;
    for (const auto& p : pages) {
        CHECK(FitsHelpBox(p));
        CHECK_MESSAGE((!p.empty() && p.back() == '.'), p);   // (every page ends a sentence)
        joined += (joined.empty() ? "" : " ") + p;
    }
    CHECK(joined == description);   // (no word lost or added)
    CHECK(pages.back() == "A new seed needs a restart of the game, never a game build.");
    // a stop inside a word ("1.1.1") is no sentence's end; one in the first half is not taken (a word break then)
    for (const auto& p : CoopModsTab::HelpPages(
             "Only for other game files (1.1.1, with Pack, Banc, Event and System) that you keep somewhere else on this PC, "
             "beside the ones the kit brings for every player who joins.")) {
        CHECK(FitsHelpBox(p));
        const bool split = p.find("1.1") != std::string::npos && p.find("1.1.1") == std::string::npos;
        CHECK_FALSE(split);
    }
    // Chinese: a page ends after 。 when one is in its second half
    const auto zh = CoopModsTab::HelpPages(
        "打乱宝箱、迷宫道具和奖励（OOTRR）。联机时所有人玩房主的种子，拾取共享。换种子只需重启游戏，不用重新构建。再加一句话让它变得更长一些，再长一些，再长一些，再长一些。");
    REQUIRE(zh.size() >= 2);
    const std::string stop = "。";
    CHECK_MESSAGE(zh[0].compare(zh[0].size() - stop.size(), stop.size(), stop) == 0, zh[0] << " / " << zh[1]);
}

TEST_CASE("mods tab: a mod's title, settings and text are its author's own words, never looked up in the translation table") {
    Mods m;
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.Show();
    // the list: another mod's name is its own (a mod called "Swords" is not 剑); the Help of such a row too
    auto v = tab.view();
    REQUIRE(v.rows.size() == 2);
    for (const auto& r : v.rows) CHECK(r.own_name);
    tab.Press(Input::kDecide);  // Big HUD's page
    v = tab.view();
    bool caption = false, text = false;
    CHECK(v.title == "Big HUD");   // (its author's own name as the page's title, never looked up in the table)
    for (const auto& r : v.rows) {
        if (r.name == "Size") caption = r.own_name && r.own_value;
        if (r.name == "Label") text = r.own_name && r.own_value;
        if (r.name == "On" || r.name == "Settings") CHECK_FALSE(r.own_name);   // (the tab's own words)
    }
    CHECK(caption);
    CHECK(text);
}

TEST_CASE("mods tab (row 355 d): the row picked stays picked when the randomizer's note comes above it") {
    // rc8 hand shot 10: on the randomizer's page the player picked a setting; the seed was built, its status note
    // ("Randomizer: seed ... is built") came above, and the picked place then held the Settings heading: no row showed
    // the cursor and A did nothing. The row picked is kept by what it is, wherever it moves.
    Mods m;
    Put(m.root / CoopRando::kFolder / "mod.json", CoopRando::ManifestText());
    m.loader->Refresh();
    std::string status;   // (no note yet)
    Tab tab({m.loader.get(), nullptr, [&status] { return status; }});
    tab.Show();
    auto v = tab.view();
    const int row = RowNamed(v, "OoT Remake Randomizer");
    REQUIRE(row >= 0);
    tab.Select(static_cast<std::size_t>(row));
    REQUIRE(tab.Press(Input::kDecide));
    REQUIRE(tab.on_mod_page());
    v = tab.view();
    const int sw = RowNamed(v, "Randomizer");
    REQUIRE(sw > 0);
    tab.Select(static_cast<std::size_t>(sw));
    CHECK(tab.view().selected == sw);
    status = "seed JQT2YXCT (default) is built now";   // (the status comes: in the switch row's help, no row moves)
    v = tab.view();
    CHECK(RowNamed(v, "Randomizer: seed JQT2YXCT (default) is built now") < 0);
    const int moved = RowNamed(v, "Randomizer");
    CHECK(moved == sw);   // (fix-mods-rando-page-fit-0141: no note row above it any more)
    CHECK(v.selected == moved);
    CHECK(v.help.rfind("Randomizer: seed JQT2YXCT (default) is built now\n", 0) == 0);
    const auto switch_value = [&] {   // (the "Randomizer" row: the setting "on" of its folder)
        for (const auto& s : m.loader->Settings(CoopRando::kFolder)) {
            if (s.setting.key == "on") return s.value;
        }
        return std::string("?");
    };
    const std::string was = switch_value();
    CHECK(tab.Press(Input::kDecide));   // A: the row the player sees picked
    CHECK(switch_value() != was);
    status.clear();   // (the note goes again: still the same row)
    v = tab.view();
    CHECK(v.selected == RowNamed(v, "Randomizer"));
    CHECK(tab.Press(Input::kDown));   // (Down from it: the next row below it, as shown)
    v = tab.view();
    CHECK(v.selected > RowNamed(v, "Randomizer"));
}

TEST_CASE("mods tab (row 355 d, review): a press that brings a note above the row keeps that row picked") {
    // Left on a mod's switch on the list: the "Restart needed: ..." note comes on top, above every mod. The row the
    // player switched stays picked (it was the place that was kept, so the cursor went down onto another row).
    Mods m;
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.Show();
    auto v = tab.view();
    REQUIRE(v.selected == RowNamed(v, "Big HUD 2"));
    CHECK(tab.Press(Input::kLeft));   // switched off: a restart is needed now
    v = tab.view();
    for (const auto& r : v.rows) CHECK(r.kind != RowKind::kNote);   // (fix-rc-mods-tab-0141: the notice is in the help)
    CHECK(v.selected == RowNamed(v, "Big HUD 2"));
    CHECK_FALSE(v.rows[RowNamed(v, "Big HUD 2")].on);
    CHECK(tab.Press(Input::kRight));   // the same row switched back on, not the one under it
    v = tab.view();
    CHECK(v.rows[RowNamed(v, "Big HUD 2")].on);
    CHECK(v.selected == RowNamed(v, "Big HUD 2"));
    // Down then Up: by the rows as shown; a mod's page and Back land on the mod's own row.
    CHECK(tab.Press(Input::kDown));
    v = tab.view();
    const int other = v.selected;
    CHECK(other != RowNamed(v, "Big HUD 2"));
    CHECK(tab.Press(Input::kDecide));
    CHECK(tab.on_mod_page());
    CHECK(tab.Press(Input::kBack));
    CHECK(tab.view().selected == other);
}

TEST_CASE("mods tab: Reset game, the list's last row, asks first on a question page (rows 472 + 473, native-tabs P4)") {
    Mods m;
    {   // (no OnReset: no row, the list as it was)
        Tab plain({m.loader.get(), nullptr, nullptr});
        plain.Show();
        CHECK(RowNamed(plain.view(), "Reset game") == -1);
    }
    Tab tab({m.loader.get(), nullptr, nullptr});
    int resets = 0;
    tab.OnReset([&resets] { ++resets; });
    tab.Show();
    auto v = tab.view();
    REQUIRE(v.rows.size() == 3);
    const int reset = RowNamed(v, "Reset game");
    CHECK(reset == 2);   // below every mod
    CHECK(v.rows[2].kind == RowKind::kAction);
    CHECK(v.rows[2].value.empty());
    tab.Select(2);
    v = tab.view();
    CHECK(v.help.find("Save first.") != std::string::npos);
    CHECK(v.confirm == "Reset");
    // A: the question page, No, stay under the cursor; nothing reset, no "Press again".
    CHECK(tab.Press(Input::kDecide));
    v = tab.view();
    CHECK(resets == 0);
    REQUIRE(v.rows.size() == 3);
    CHECK(v.rows[0].name == "Reset the game?");
    CHECK(v.rows[0].kind == RowKind::kHeading);
    CHECK(v.rows[1].name == "No, stay");
    CHECK(v.rows[2].name == "Yes");
    CHECK(v.selected == 1);
    CHECK(v.help.find("Save first.") != std::string::npos);
    CHECK(v.back == "Back");
    CHECK(tab.on_mod_page());   // (the module: B goes back, it does not close the menu)
    for (const auto& r : v.rows) CHECK(r.name.find("Press again") == std::string::npos);
    // B is No: back on the Reset game row, nothing reset, the menu stays.
    CHECK(tab.BackTaken());
    CHECK(tab.Press(Input::kBack));
    CHECK(resets == 0);
    v = tab.view();
    CHECK(v.rows[v.selected].name == "Reset game");
    CHECK_FALSE(tab.BackTaken());
    // No, stay: the same.
    CHECK(tab.Press(Input::kDecide));
    CHECK(tab.Press(Input::kDecide));
    CHECK(resets == 0);
    CHECK(tab.view().rows[tab.view().selected].name == "Reset game");
    // Up never leaves the question for the heading; Down then A on Yes resets, once.
    CHECK(tab.Press(Input::kDecide));
    CHECK(tab.Press(Input::kUp));
    CHECK(tab.view().selected == 1);
    CHECK(tab.Press(Input::kDown));
    CHECK(tab.view().selected == 2);
    CHECK(tab.Press(Input::kDecide));
    CHECK(resets == 1);
    CHECK(tab.view().gold == "Resetting the game...");
    CHECK(tab.view().rows[tab.view().selected].name == "Reset game");
    // A click on the row asks; a click on Yes resets.
    tab.Click(2, 0);
    CHECK(resets == 1);
    CHECK(tab.view().rows[0].name == "Reset the game?");
    tab.Click(2, 0);
    CHECK(resets == 2);
    // Hiding the tab drops the question.
    tab.Press(Input::kDecide);
    tab.Hide();
    tab.Show();
    CHECK(tab.view().rows[2].name == "Reset game");
    CHECK_FALSE(tab.BackTaken());
    CHECK(resets == 2);
    // A mod switched: the gold line names the reset.
    tab.Select(0);
    tab.Press(Input::kLeft);
    CHECK(tab.view().gold == "Reset the game to use the changes.");
}

TEST_CASE("mods tab (owner6): Enemy forms is one switch, its row on the list, no page, no dead On row") {
    Mods m;
    Put(m.root / CoopFormsSwitch::kId / "mod.json", CoopFormsSwitch::ManifestText());
    m.loader->Refresh();
    m.loader->KeepOwn(CoopFormsSwitch::kId, CoopFormsSwitch::kKey);   // (CoopFormsSwitch::Start does this in the game)
    const auto forms_on = [&] { return CoopFormsSwitch::On(m.loader->Value(CoopFormsSwitch::kId, CoopFormsSwitch::kKey)); };
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.Show();
    auto v = tab.view();
    const int row = RowNamed(v, "Enemy forms");
    REQUIRE(row >= 0);
    CHECK(v.rows[row].kind == RowKind::kToggle);   // the switch itself, not a Settings button
    CHECK_FALSE(v.rows[row].on);                   // off by default
    CHECK_FALSE(v.rows[row].fixed);
    CHECK_FALSE(forms_on());
    // native-tabs P4 (D1): its help is its whole About (it has no page with an About row), not only the first page
    tab.Select(static_cast<std::size_t>(row));
    for (const auto& r : m.loader->Rows()) {
        if (r.id == CoopFormsSwitch::kId && !r.description.empty()) {
            CHECK(tab.view().help.find(r.description) != std::string::npos);
        }
    }
    // A on it: on, and the tab stays on the list (no page with a second control)
    tab.Select(static_cast<std::size_t>(row));
    tab.Press(Input::kDecide);
    CHECK_FALSE(tab.on_mod_page());
    v = tab.view();
    CHECK(v.rows[RowNamed(v, "Enemy forms")].on);
    CHECK(forms_on());
    CHECK(v.rows[v.selected].name == "Enemy forms");   // (still picked)
    // Left: off; Right: on; a click on its name flips it
    tab.Press(Input::kLeft);
    CHECK_FALSE(forms_on());
    tab.Press(Input::kRight);
    CHECK(forms_on());
    tab.Click(static_cast<std::size_t>(RowNamed(tab.view(), "Enemy forms")), 0);
    CHECK_FALSE(forms_on());
    // in a co-op game the host's value: locked, A says so and changes nothing
    m.loader->SetHostValues(std::vector<CoopMods::SharedValue>{{CoopFormsSwitch::kId, CoopFormsSwitch::kKey, "1"}});
    v = tab.view();
    CHECK(v.rows[RowNamed(v, "Enemy forms")].fixed);
    CHECK(v.rows[RowNamed(v, "Enemy forms")].on);
    tab.Select(static_cast<std::size_t>(RowNamed(v, "Enemy forms")));
    tab.Press(Input::kDecide);
    CHECK(tab.view().gold == "The host sets this");
    m.loader->SetHostValues(std::nullopt);
    CHECK_FALSE(forms_on());   // (the player's own again)
}

TEST_CASE("mods tab (owner6): the kit's own mods have no On row on their page, other mods keep theirs") {
    Mods m;
    Put(m.root / CoopRando::kFolder / "mod.json", CoopRando::ManifestText());
    m.loader->Refresh();
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.Show();
    tab.Select(static_cast<std::size_t>(RowNamed(tab.view(), "OoT Remake Randomizer")));
    tab.Press(Input::kDecide);
    REQUIRE(tab.on_mod_page());
    CHECK(RowNamed(tab.view(), "On") < 0);
    CHECK(RowNamed(tab.view(), "Move up") < 0);
    tab.Press(Input::kBack);
    tab.Select(static_cast<std::size_t>(RowNamed(tab.view(), "Big HUD 2")));
    tab.Press(Input::kDecide);
    REQUIRE(tab.on_mod_page());
    CHECK(RowNamed(tab.view(), "On") >= 0);
    CHECK(RowNamed(tab.view(), "Move down") < 0);
}

namespace {
// Everything a press can change that the player sees or the game keeps: the view, the page, the settings, mods' On.
std::string Seen(const Tab& tab, const Mods& m) {
    const CoopPauseMenu::View v = tab.view();
    std::string out = std::to_string(v.selected) + (v.typing ? "T" : "") + (tab.on_mod_page() ? "P|" : "L|") + v.help + "|" +
                      v.gold + "|";
    for (const auto& r : v.rows) out += r.name + "=" + r.value + (r.on ? "1" : "0") + ";";
    for (const auto& s : m.loader->Settings("b-hud")) out += s.setting.key + ":" + s.value + ";";
    for (const auto& r : m.loader->Rows()) out += r.name + (r.on ? "+" : "-");
    return out;
}
}  // namespace

TEST_CASE("mods tab (owner6): every row the cursor can stop on acts on A, Left or Right (list and a mod's page)") {
    // owner6 (2026-12-09): "there's still buttons that don't do anything". Each row the tab lets the cursor pick, on the
    // list and on each mod's page, checked on a fresh tab: A, else Right, else Left changes what the player sees.
    const auto check_page = [](const std::string& page_mod, bool pin_tunic = false) {
        std::size_t rows = 0;
        {
            Mods m;
            if (pin_tunic) m.loader->PinOn("a-tunic");   // (a fixed mod with no settings: its page has no row to pick)
            Tab tab({m.loader.get(), nullptr, nullptr});
            tab.Show();
            if (!page_mod.empty()) {
                tab.Select(static_cast<std::size_t>(RowNamed(tab.view(), page_mod)));
                tab.Press(Input::kDecide);
                REQUIRE(tab.on_mod_page());
            }
            rows = tab.view().rows.size();
        }
        int picked = 0;
        for (std::size_t i = 0; i < rows; ++i) {
            Mods m;
            if (pin_tunic) m.loader->PinOn("a-tunic");
            Tab tab({m.loader.get(), nullptr, nullptr});
            tab.Show();
            if (!page_mod.empty()) {
                tab.Select(static_cast<std::size_t>(RowNamed(tab.view(), page_mod)));
                tab.Press(Input::kDecide);
            }
            tab.Select(i);
            if (tab.view().selected != static_cast<int>(i)) continue;   // (a heading or a note: the cursor never stops)
            ++picked;
            const std::string name = tab.view().rows[i].name;
            const std::string before = Seen(tab, m);
            bool acted = false;
            for (const Input in : {Input::kDecide, Input::kRight, Input::kLeft}) {
                tab.Press(in);
                if (Seen(tab, m) != before) {
                    acted = true;
                    break;
                }
            }
            INFO("page '" << page_mod << "' row " << i << " '" << name << "'");
            CHECK(acted);
        }
        CHECK(picked > 0);
    };
    check_page("");          // (the list: each mod's row)
    check_page("Big HUD 2"); // (a mod's page: On and each setting)
    check_page("", true);    // (the list with a fixed mod: its row opens its page, which says why it is fixed)
}

namespace {
// The page's rows' text, one line each (what the player reads on it).
std::string PageText(const CoopPauseMenu::View& v) {
    std::string out;
    for (const auto& r : v.rows) out += r.name + "\n";
    return out;
}
}  // namespace

TEST_CASE("mods tab (owner6 review): a fixed mod with nothing to pick still shows why it is fixed and what it is") {
    // A mod that cannot be switched (pinned here; v4 while the window cannot edit, "Saving", a problem note: the same
    // rows) has no On row, and with no settings no row at all to carry its About as help: its note and description
    // stand on its page as notes, never a page of its title alone.
    Mods m;
    Put(m.root / "c-fixed" / "romfs" / "UI" / "a.zs", "z");
    Put(m.root / "c-fixed" / "mod.json", R"({"id": "fixed", "name": "Fixed Thing", "description": "Makes grass blue."})");
    m.loader->Refresh();
    m.loader->PinOn("c-fixed");
    m.loader->PinOn("a-tunic");
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.Show();
    for (const char* page : {"Fixed Thing", "a-tunic"}) {
        tab.Show();
        const int at = RowNamed(tab.view(), page);
        REQUIRE(at >= 0);
        tab.Select(static_cast<std::size_t>(at));
        REQUIRE(tab.view().selected == at);
        tab.Press(Input::kDecide);   // (the list row leads to a page that shows something)
        REQUIRE(tab.on_mod_page());
        const auto v = tab.view();
        INFO(page << ": " << PageText(v));
        CHECK(v.selected == -1);
        CHECK(RowNamed(v, "On") < 0);
        CHECK(RowNamed(v, "About") < 0);
        CHECK(PageText(v).find("Always on") != std::string::npos);   // (its note: why it cannot be switched)
        if (std::string(page) == "Fixed Thing") CHECK(RowNamed(v, "Makes grass blue.") > 0);   // (its description)
        for (const auto& r : v.rows) CHECK((r.kind == RowKind::kHeading || r.kind == RowKind::kNote));
        tab.Press(Input::kBack);
        CHECK_FALSE(tab.on_mod_page());
    }
}

TEST_CASE("mods tab (owner6 review): a fixed mod whose settings all have their own help keeps its About on the page") {
    Mods m;
    Put(m.root / "c-fixed" / "romfs" / "UI" / "a.zs", "z");
    Put(m.root / "c-fixed" / "mod.json", R"({"id": "fixed", "name": "Fixed Thing", "description": "Makes grass blue.",
        "settings": [{"key": "tint", "name": "Tint", "type": "toggle", "help": "Bluer still."}]})");
    m.loader->Refresh();
    m.loader->PinOn("c-fixed");
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.Show();
    tab.Select(static_cast<std::size_t>(RowNamed(tab.view(), "Fixed Thing")));
    tab.Press(Input::kDecide);
    REQUIRE(tab.on_mod_page());
    const auto v = tab.view();
    INFO(PageText(v));
    CHECK(RowNamed(v, "Makes grass blue.") > 0);                   // (the description, a note where About stood)
    CHECK(RowNamed(v, "Makes grass blue.") < RowNamed(v, "Tint"));
    CHECK(PageText(v).find("Always on") != std::string::npos);
    REQUIRE(v.selected == RowNamed(v, "Tint"));
    CHECK(v.help == "Bluer still.");                               // (the setting keeps its own help)
}

TEST_CASE("mods tab (native-tabs P4): a mod's page spends no slot on a Settings heading") {
    Mods m;
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.Show();
    tab.Click(static_cast<std::size_t>(RowNamed(tab.view(), "Big HUD 2")), 0);
    REQUIRE(tab.on_mod_page());
    const auto v = tab.view();
    // (On + 5 settings: 6 rows, inside the sheet's 7 slots, so no ZL / ZR paging. The title is the left column's
    // page title and the By line is in the About help (review 1); before P4 a Settings heading made it 9)
    CHECK(v.rows.size() <= 7);
    CHECK(v.rows.size() == 6);
    CHECK(v.title == "Big HUD");
    for (const auto& r : v.rows) CHECK_FALSE((r.kind == RowKind::kHeading && r.name == "Settings"));
    CHECK(RowNamed(v, "On") >= 0);
    CHECK(RowNamed(v, "Seed") > RowNamed(v, "On"));   // (the settings follow the On row)
}


// fix-mods-rando-page-fit-0141: every page the Mods tab can show, counted. The sheet has 7 slots; only a mod whose OWN
// settings are more than fit (a "mods > 7" long list) may page with ZL / ZR, never because of a title, note or On row.
namespace {
constexpr std::size_t kSheetRows = 7;

std::size_t Pickable(const CoopPauseMenu::View& v) {
    std::size_t n = 0;
    for (const auto& r : v.rows) n += r.kind != RowKind::kNote && r.kind != RowKind::kHeading;
    return n;
}

// Opens the page of the list row named name (its name's half: the page, not the switch).
void OpenPage(Tab& tab, const std::string& name) {
    const int row = RowNamed(tab.view(), name);
    REQUIRE(row >= 0);
    tab.Click(static_cast<std::size_t>(row), 0);
    REQUIRE(tab.on_mod_page());
}

std::string ManySettings(int n) {
    std::string s = R"({"id": "many", "name": "Many", "author": "someone", "description": "Lots of knobs.", "settings": [)";
    for (int i = 0; i < n; ++i) {
        s += std::string(i ? "," : "") + R"({"key": "k)" + std::to_string(i) + R"(", "name": "Knob )" +
             std::to_string(i) + R"(", "type": "toggle", "help": "A knob."})";
    }
    return s + "]}";
}
}  // namespace

TEST_CASE("mods tab: page fit: the list with the kit's two mods, two folder mods and Reset game fits the sheet") {
    Mods m;
    Put(m.root / CoopRando::kFolder / "mod.json", CoopRando::ManifestText());
    Put(m.root / CoopFormsSwitch::kId / "mod.json", CoopFormsSwitch::ManifestText());
    m.loader->Refresh();
    Tab tab({m.loader.get(), nullptr, [] { return std::string("seed AB is ready"); }});
    tab.OnReset([] {});
    tab.Show();
    const auto v = tab.view();
    CHECK(v.rows.size() == 5);   // Big HUD 2, a-tunic, the randomizer, Enemy forms, Reset game
    CHECK(v.rows.size() <= kSheetRows);
    CHECK(v.title.empty());      // (the list: the tab's own title, "Mods")
    CHECK(RowNamed(v, "Randomizer: seed AB is ready") < 0);
}

TEST_CASE("mods tab: page fit: a plain mod with no settings is its On row") {
    Mods m;
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.Show();
    const int row = [&] {
        const auto v = tab.view();
        for (std::size_t i = 0; i < v.rows.size(); ++i) {
            if (v.rows[i].name != "Big HUD 2" && v.rows[i].kind == RowKind::kToggle) return static_cast<int>(i);
        }
        return -1;
    }();
    REQUIRE(row >= 0);
    const std::string name = tab.view().rows[static_cast<std::size_t>(row)].name;
    OpenPage(tab, name);
    const auto v = tab.view();
    CHECK(v.rows.size() == 1);
    CHECK(v.rows[0].name == "On");
    CHECK(v.title == name);
}

TEST_CASE("mods tab: page fit: a mod with 5 settings is On + 5 (6), its name the left title") {
    Mods m;
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.Show();
    OpenPage(tab, "Big HUD 2");
    const auto v = tab.view();
    CHECK(v.rows.size() == 6);
    CHECK(v.title == "Big HUD");
    for (const auto& r : v.rows) CHECK(r.kind != RowKind::kNote);
}

TEST_CASE("mods tab: page fit: a mod with 6 settings fills the sheet (On + 6), with 8 only its own settings page") {
    for (const int n : {6, 8}) {
        CAPTURE(n);
        Mods m;
        Put(m.root / "c-many" / "mod.json", ManySettings(n));
        m.loader->Refresh();
        Tab tab({m.loader.get(), nullptr, nullptr});
        tab.Show();
        OpenPage(tab, "Many");
        const auto v = tab.view();
        CHECK(v.title == "Many");
        CHECK(v.rows.size() == static_cast<std::size_t>(n) + 1);   // On + its settings: no note, heading or About row
        CHECK(Pickable(v) == v.rows.size());
        if (n <= 6) CHECK(v.rows.size() <= kSheetRows);   // (8: the frame pages it, because its own settings are > 6)
    }
}

TEST_CASE("mods tab: page fit: the randomizer's page fits the sheet with its seed off, building, built or the host's") {
    for (const std::string& status : {std::string(), std::string("the randomizer waits for a seed"),
                                     std::string("seed JQT2YXCT (default) is being built"),
                                     std::string("seed JQT2YXCT (default) is built now")}) {
        CAPTURE(status);
        Mods m;
        Put(m.root / CoopRando::kFolder / "mod.json", CoopRando::ManifestText());
        m.loader->Refresh();
        Tab tab({m.loader.get(), nullptr, [&status] { return status; }});
        tab.Show();
        OpenPage(tab, "OoT Remake Randomizer");
        const auto v = tab.view();
        CHECK(v.title == "OoT Remake Randomizer");
        CHECK(v.rows.size() <= kSheetRows);
        CHECK(Pickable(v) == v.rows.size());   // (every row can be picked: no note row)
        // About (its author + description: more than one help page) + its 6 settings = 7; before this fix the status
        // note made it 8 whenever a status was set
        CHECK(v.rows.size() == 7);
        CHECK(RowNamed(v, "About") == 0);
        const int sw = RowNamed(v, "Randomizer");
        REQUIRE(sw >= 0);
        CHECK(v.rows[static_cast<std::size_t>(sw)].kind == RowKind::kToggle);
        tab.Select(static_cast<std::size_t>(sw));
        const auto picked = tab.view();
        if (status.empty()) {
            CHECK(picked.help.find("Randomizer: ") == std::string::npos);
        } else {
            CHECK(picked.help.rfind("Randomizer: " + status + "\n", 0) == 0);   // the seed first, readable
            CHECK(picked.help.find("On: the game plays a randomized seed") != std::string::npos);
        }
        // Left / Right flip it on its page too
        const std::string was = m.loader->Value(CoopRando::kId, "on");
        CHECK(tab.Press(Input::kRight));
        CHECK(m.loader->Value(CoopRando::kId, "on") != was);
        CHECK(tab.Press(Input::kLeft));
        CHECK(m.loader->Value(CoopRando::kId, "on") == was);
    }
}

TEST_CASE("mods tab: page fit: as a guest the randomizer's page fits, its rows say the host sets them, then the seed") {
    Mods m;
    Put(m.root / CoopRando::kFolder / "mod.json", CoopRando::ManifestText());
    m.loader->Refresh();
    m.loader->SetHostValues(std::vector<CoopMods::SharedValue>{
        {CoopRando::kId, "on", "1"}, {CoopRando::kId, "seed", "HOSTSEED"}, {CoopRando::kId, "preset", "default"}});
    Tab tab({m.loader.get(), nullptr, [] { return std::string("the host plays the seed HOSTSEED"); }});
    tab.Show();
    auto v = tab.view();
    const int row = RowNamed(v, "OoT Remake Randomizer");
    REQUIRE(row >= 0);
    tab.Select(static_cast<std::size_t>(row));
    CHECK(tab.view().help == "The host sets this");   // (the list's row)
    OpenPage(tab, "OoT Remake Randomizer");
    v = tab.view();
    CHECK(v.rows.size() <= kSheetRows);
    const int sw = RowNamed(v, "Randomizer");
    REQUIRE(sw >= 0);
    CHECK(v.rows[static_cast<std::size_t>(sw)].fixed);
    tab.Select(static_cast<std::size_t>(sw));
    const std::string help = tab.view().help;   // (its own lines first, the seed's after them)
    CHECK(help.rfind("The host sets this", 0) == 0);
    CHECK(help.find("\nRandomizer: the host plays the seed HOSTSEED") != std::string::npos);
    const int seed = RowNamed(v, "Seed");
    REQUIRE(seed >= 0);
    CHECK(v.rows[static_cast<std::size_t>(seed)].fixed);
    tab.Select(static_cast<std::size_t>(seed));
    CHECK(tab.view().help.rfind("The host sets this", 0) == 0);
}

TEST_CASE("mods tab: page fit: Reset game's question page is its question and two answers") {
    Mods m;
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.OnReset([] {});
    tab.Show();
    tab.Select(static_cast<std::size_t>(RowNamed(tab.view(), "Reset game")));
    REQUIRE(tab.Press(Input::kDecide));
    const auto v = tab.view();
    REQUIRE(v.rows.size() == 3);
    CHECK(v.rows[0].name == "Reset the game?");
    CHECK(v.rows[1].name == "No, stay");
    CHECK(v.rows[2].name == "Yes");
    CHECK(v.title.empty());
}

TEST_CASE("mods tab (fix-rc-mods-tab-0141): restart and co-op notices never become rows, Up / Down reach every mod") {
    // rc 0.14.1 (owner 12-11): "Restart needed: ..." x3 and co-op lines broke into 7 note rows above the mods, the
    // mods on page 2 of 3. Now the list is the mods alone, the notice one line at the top of the help box.
    Mods m;
    Tab tab({m.loader.get(),
             [] {
                 return std::vector<std::string>{"Co-op: Player 2 (B): 1 mod differs from the host's",
                                                 "Co-op: waiting for the host's list of mods."};
             },
             [] { return std::string("seed AB is ready"); }});
    tab.Show();
    auto v = tab.view();
    const std::size_t mods = v.rows.size();
    REQUIRE(mods >= 2);
    for (const auto& r : v.rows) CHECK(r.kind != RowKind::kNote);
    CHECK(v.help.rfind("Co-op: Player 2 (B): 1 mod differs from the host's", 0) == 0);
    CHECK(tab.Press(Input::kLeft));   // a switch flipped: a restart is needed, still no row
    v = tab.view();
    CHECK(v.rows.size() == mods);
    for (const auto& r : v.rows) CHECK(r.kind != RowKind::kNote);
    CHECK(v.help.rfind("Reset the game to use the changes.", 0) == 0);
    CHECK(v.help.find("Co-op:") == std::string::npos);   // (one notice line, not every message)
    // Up to the top, then Down through every row and back up
    for (std::size_t i = 0; i < mods; ++i) tab.Press(Input::kUp);
    CHECK(tab.view().selected == 0);
    for (std::size_t i = 1; i < mods; ++i) {
        tab.Press(Input::kDown);
        CHECK(tab.view().selected == static_cast<int>(i));
    }
    for (std::size_t i = mods - 1; i-- > 0;) {
        tab.Press(Input::kUp);
        CHECK(tab.view().selected == static_cast<int>(i));
    }
}
