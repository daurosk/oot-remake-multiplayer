// coop_mods_rando_editor.h: the randomizer's Customize settings pages in the Mods tab (design-rando-settings-menu-0143
// phases 2-4): every page, section and setting of the installed OOTRR's own schema (its website's menu, nothing named
// here), edited as a draft and written by Apply as ONE value: OOTRR's own settings string (its encoder, through the
// tool's worker), or a preset when the draft is one the Settings row offers. Nothing is written while the player only
// looks (design 4.4: an equal draft writes nothing, a pasted string is never re-encoded). A guest sees the host's,
// read only. The tab (coop_mods_tab.cpp) draws the lines and moves the cursor; this keeps the state.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "coop_pause_menu.h"
#include "coop_rando_schema.h"
#include "coop_rando_tool.h"

namespace CoopModsTab {

// The installed OOTRR as the editor asks it (CoopRandoTool::Tool in the game, a fake in the tests). Not set: no
// Customize settings row.
struct RandoTool {
    std::function<std::shared_ptr<const CoopRandoSchema::Schema>()> schema;
    std::function<std::string()> problem;  // why there is no schema ("" while it is read)
    std::function<void(std::string settings_string, std::uint64_t generation)> decode;
    std::function<void(CoopRandoSchema::Values values, std::uint64_t generation)> encode;
    std::function<std::optional<CoopRandoTool::Tool::Result>(std::uint64_t generation)> take;
    // Phase 4: the location names Excluded locations offers (OOTRR's plando options), asked on first use; empty while
    // unknown or when OOTRR has none (then the page lists what is excluded, remove only: design phase 4 fallback).
    std::function<std::vector<std::string>(const CoopRandoSchema::Values& settings)> locations{};
    explicit operator bool() const { return schema && decode && encode && take; }
};

class RandoEditor {
public:
    struct Preset {
        std::string id, label;
    };
    struct Context {
        std::string settings;          // the valid settings string set now ("" none: the preset counts)
        std::string preset;            // the stored preset
        std::vector<Preset> offered;   // what the Settings row offers (the presets the installed OOTRR builds)
        bool locked = false;           // a guest's: the host's settings, read only
        // Co-op is on now (asked each time, so it follows a join or a leave while the page is open): the Apply question
        // says everyone restarts, and a hunt without Ganon is refused. Not set: no co-op.
        std::function<bool()> session;
        // One Set of the randomizer's setting "key" (the Loader's); false with the reason when refused.
        std::function<bool(const std::string& key, const std::string& value, std::string* problem)> set;
    };
    enum class Act { kNote, kHeading, kPage, kApply, kReset, kFrom, kSetting, kMulti, kPick, kList, kSearch, kAdd,
                     kRemove, kAbout, kYes, kNo, kStay, kCopy };
    struct Line {
        CoopPauseMenu::Row row;
        Act act = Act::kNote;
        std::string key;       // the line's identity ("" a note or heading)
        std::string help;
        bool own_help = true;  // OOTRR's words (Q2: English in every language) or a line already built
    };

    explicit RandoEditor(RandoTool tool) : tool_(std::move(tool)) {}

    bool open() const { return open_; }
    void Open(Context context);
    void Close();  // the draft is dropped (the tab is left, the menu closes, B)
    // The context it was opened with (a guest's "locked" is watched: Tab::Poll).
    const Context& context() const { return ctx_; }
    void Poll();   // OOTRR's answers (every frame the tab shows)
    std::vector<Line> Lines() const;
    // The page's title: "Customize settings" (ours: own false) or a page's / setting's label (OOTRR's: own true).
    std::string Title(bool* own) const;
    void Change(const std::string& key, int step);  // Left / Right: the only way a value changes (design 4.3)
    void Decide(const std::string& key);           // A
    bool Back();                                    // B; false: the editor closed (back on the randomizer's page)
    // Typing into Excluded locations' search (phase 4): the tab types into typed(), then EndTyping.
    bool typing() const { return typing_; }
    std::string& typed() { return search_typed_; }
    const std::string& typed() const { return search_typed_; }
    void EndTyping(bool keep);
    // The answer to the last press or Apply, for the foot of the page ("" none); taken once.
    std::string TakeNote() { return std::exchange(note_, std::string()); }
    // After a press that changed the screen: the line to put the cursor on ("" the first), taken once.
    std::optional<std::string> TakeFocus() { return std::exchange(focus_, std::nullopt); }
    bool busy() const { return wait_ != Wait::kNone; }
    // Copy settings string (phase 5): the string to put on the clipboard, once it is known (the one in use, or
    // OOTRR's for the draft a moment later); taken once by the module (CoopModsTab::TakeCopyRequest).
    std::optional<std::string> TakeCopy() { return std::exchange(copy_, std::nullopt); }

    // The Customize settings row's value for a set of decoded values: "Default", a preset's name or "N changed".
    static std::string ShortSummary(const CoopRandoSchema::Schema& schema, const CoopRandoSchema::Values& values);
    // Polls before "Reading OOTRR's settings..." shows (an answer takes 0.03-0.05 s: no flash).
    static constexpr int kLatePolls = 10;
    // Excluded locations' search shows this many matches (the website's 60).
    static constexpr std::size_t kSearchShown = 60;

private:
    enum class Screen { kTop, kPage, kMulti, kList, kAbout, kAsk };
    enum class Wait { kNone, kSchema, kRead, kApply, kCopy };
    bool Encoding() const { return wait_ == Wait::kApply || wait_ == Wait::kCopy; }
    void Copy();
    std::optional<std::string> copy_;
    struct From {
        std::string id, label;
        bool live = false;  // offered and its values known
    };
    std::vector<From> FromList() const;
    void StartReads();
    void NextRead();
    void Apply();
    bool WritePreset(const std::string& id);
    void Go(Screen to, std::string focus);
    const CoopRandoSchema::Setting* Find(const std::string& id) const;
    CoopRandoSchema::Values Now() const;  // the draft as OOTRR reads it
    std::vector<CoopRandoSchema::Item> PageItems(std::size_t page, std::vector<std::string>* headings = nullptr) const;
    void SettingLine(std::vector<Line>& out, const CoopRandoSchema::Item& item, const CoopRandoSchema::Values& now) const;
    std::string FullHelp(const CoopRandoSchema::Setting& s, const CoopRandoSchema::Item& item,
                         const CoopRandoSchema::Values& now) const;
    const CoopRandoSchema::Item* ItemOf(const std::string& id) const;
    bool Locked();  // says so when it is
    bool Frozen(const CoopRandoSchema::Setting& s) const;  // greyed: OOTRR has not made it, or our build refuses it
    std::vector<std::string> Excluded() const;

    RandoTool tool_;
    Context ctx_;
    bool open_ = false;
    std::shared_ptr<const CoopRandoSchema::Schema> schema_;
    Wait wait_ = Wait::kNone;
    std::uint64_t generation_ = 0;  // the answer awaited
    std::uint64_t next_generation_ = 1000;
    int waited_ = 0;
    std::vector<std::pair<std::string, std::string>> reads_;  // decodes to ask: ("" the current or a kit preset id, string)
    bool have_base_ = false;
    std::string broken_;  // the editor cannot work: why (no OOTRR, the string could not be read)
    std::vector<std::string> warnings_;  // OOTRR's on the current string (a retired setting)
    std::string error_;   // the last Apply's failure, in OOTRR's words
    CoopRandoSchema::Values base_, draft_;
    std::map<std::string, CoopRandoSchema::Values> kit_;  // the kit's own presets, decoded
    Screen screen_ = Screen::kTop;
    std::size_t page_ = 0;
    std::string about_;    // kAbout / kMulti / kList: the setting
    Screen about_from_ = Screen::kPage;
    std::size_t about_at_ = 0;
    std::size_t from_ = 0;  // Start from preset: the one on show
    std::string note_;
    std::optional<std::string> focus_;
    bool typing_ = false;
    std::string search_, search_typed_;
};

}  // namespace CoopModsTab
