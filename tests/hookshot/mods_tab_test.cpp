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
    CHECK(v.rows[0].kind == RowKind::kNote);  // "Restart needed: ..." on top
    CHECK(v.rows[0].name.rfind("Restart needed: ", 0) == 0);
    tab.Press(Input::kRight);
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
    CHECK(v.rows[0].kind == RowKind::kHeading);
    CHECK(v.rows[0].name == "Big HUD");
    CHECK(RowNamed(v, "By someone, version 2") > 0);
    CHECK(v.rows[v.selected].name == "About");   // (the page opens on its text: the description)
    CHECK(v.help == "Bigger hearts.");
    tab.Press(Input::kDown);  // On
    CHECK(tab.view().rows[tab.view().selected].name == "On");

    tab.Press(Input::kDown);  // Move up: first already
    tab.Press(Input::kDown);  // Move down
    tab.Press(Input::kDecide);
    CHECK(m.loader->Rows()[0].name == "a-tunic");
    tab.Press(Input::kUp);
    tab.Press(Input::kDecide);
    CHECK(m.loader->Rows()[0].name == "b-hud");

    // Size (number 1 to 3): Right, Right stops at 3.
    tab.Press(Input::kDown);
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
    // back on Big HUD's row, the first under the restart note's rows (the note breaks at the list's width: 1 or more)
    v = tab.view();
    int notes = 0;
    while (notes < static_cast<int>(v.rows.size()) && v.rows[static_cast<std::size_t>(notes)].kind == RowKind::kNote) ++notes;
    CHECK(notes >= 1);
    CHECK(v.rows[0].name.rfind("Restart needed: ", 0) == 0);
    CHECK(v.selected == notes);
}


TEST_CASE("mods tab: typing stops at the setting's max_length and a long value shows its end") {
    Mods m;
    Tab tab({m.loader.get(), nullptr, nullptr});
    tab.Show();
    tab.Press(Input::kDecide);
    for (int i = 0; i < 5; ++i) tab.Press(Input::kDown);   // (About first)
    tab.Press(Input::kDown);  // Size, look, Label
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
    for (int i = 0; i < 6; ++i) tab.Press(Input::kDown);   // (About first)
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
    for (int i = 0; i < 4; ++i) tab.Press(Input::kDown);   // (About first)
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
    CHECK(RowNamed(v, "Co-op: missing x (the host has it)") >= 0);
    CHECK(RowNamed(v, "Randomizer: seed AB is ready") < 0);  // on the randomizer's page, not the list
    tab.Click(static_cast<std::size_t>(RowNamed(v, "Big HUD 2")), 0);  // the name: its page
    v = tab.view();
    const int seed = RowNamed(v, "Seed");
    REQUIRE(seed > 0);
    CHECK(v.rows[seed].fixed);
    CHECK(v.rows[seed].value == "HOST");
    tab.Click(static_cast<std::size_t>(seed), 0);
    CHECK_FALSE(tab.typing());
    CHECK(tab.view().gold == "In this co-op game the host sets this.");
}

TEST_CASE("mods tab: the randomizer's row is its name and a Settings button that opens its page") {
    Mods m;
    Put(m.root / CoopRando::kFolder / "mod.json", CoopRando::ManifestText());
    m.loader->Refresh();
    Tab tab({m.loader.get(), nullptr, [] { return std::string("seed AB is ready"); }});
    tab.Show();
    auto v = tab.view();
    const int row = RowNamed(v, "OoT Remake Randomizer");  // no version, no Off / On
    REQUIRE(row >= 0);
    CHECK(v.rows[row].kind == RowKind::kAction);
    CHECK(v.rows[row].value == "Settings");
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
    tab.Click(static_cast<std::size_t>(row), 1);  // the value's half: the button too, no switch
    CHECK(tab.on_mod_page());
    CHECK(rando_on() == was_on);
    v = tab.view();
    CHECK(RowNamed(v, "Randomizer: seed AB is ready") > 0);
    const int sw = RowNamed(v, "Randomizer");
    REQUIRE(sw > 0);
    CHECK(v.rows[sw].kind == RowKind::kToggle);
    CHECK(tab.BackTaken());
    CHECK(tab.Press(Input::kBack));
    CHECK_FALSE(tab.on_mod_page());
    CHECK_FALSE(tab.BackTaken());
    tab.Select(static_cast<std::size_t>(row));
    CHECK(tab.Press(Input::kRight));  // Left / Right on the button change nothing
    CHECK_FALSE(tab.on_mod_page());
    CHECK(tab.Press(Input::kDecide));  // A: its page
    CHECK(tab.on_mod_page());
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
        tab.Click(static_cast<std::size_t>(RowNamed(tab.view(), "OoT Remake Randomizer")), 1);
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
    bool heading = false, caption = false, text = false;
    for (const auto& r : v.rows) {
        if (r.kind == RowKind::kHeading && r.name == "Big HUD") heading = r.own_name;
        if (r.name == "Size") caption = r.own_name && r.own_value;
        if (r.name == "Label") text = r.own_name && r.own_value;
        if (r.name == "Move up" || r.name == "On" || r.name == "Settings") CHECK_FALSE(r.own_name);   // (the tab's own words)
    }
    CHECK(heading);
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
    status = "seed JQT2YXCT (default) is built now";   // (the note comes, above the rows)
    v = tab.view();
    REQUIRE(RowNamed(v, "Randomizer: seed JQT2YXCT (default) is built now") > 0);
    const int moved = RowNamed(v, "Randomizer");
    CHECK(moved == sw + 1);
    CHECK(v.selected == moved);   // (the cursor on it, not on the row now at its old place)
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
    REQUIRE(v.rows[0].kind == RowKind::kNote);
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

TEST_CASE("mods tab: Reset game, the list's last row, resets on its second press only (rows 472 + 473)") {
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
    // First press: asks, nothing reset.
    CHECK(tab.Press(Input::kDecide));
    v = tab.view();
    CHECK(resets == 0);
    CHECK(v.rows[2].value == "Press again to confirm");
    CHECK(v.gold == "Press again to reset the game. Back cancels.");
    // Back cancels the ask (and does not close the menu); the next press asks again.
    CHECK(tab.BackTaken());
    CHECK(tab.Press(Input::kBack));
    CHECK(resets == 0);
    CHECK(tab.view().rows[2].value.empty());
    CHECK_FALSE(tab.BackTaken());
    CHECK(tab.Press(Input::kDecide));
    CHECK(resets == 0);
    // Moving away cancels it too.
    CHECK(tab.Press(Input::kUp));
    CHECK(tab.Press(Input::kDown));
    CHECK(tab.view().rows[2].value.empty());
    CHECK(tab.Press(Input::kDecide));
    CHECK(resets == 0);
    // The second press resets, once.
    CHECK(tab.Press(Input::kDecide));
    CHECK(resets == 1);
    CHECK(tab.view().rows[2].value.empty());
    // A click: the first selects and asks, the second on it resets.
    tab.Click(2, 0);
    CHECK(resets == 1);
    tab.Click(2, 0);
    CHECK(resets == 2);
    // Hiding the tab drops a first press.
    tab.Press(Input::kDecide);
    tab.Hide();
    tab.Show();
    CHECK(tab.view().rows[2].value.empty());
    tab.Press(Input::kDecide);
    CHECK(resets == 2);
    // A mod switched: the gold line names the reset.
    tab.Select(0);
    tab.Press(Input::kLeft);
    CHECK(tab.view().gold == "Reset the game to use the changes.");
}
