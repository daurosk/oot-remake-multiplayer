// coop_rando_schema.h: OOTRR's settings schema (`ootrr settings-dump --compact`) read as plain data, and the rules the
// OOTRR website applies to a set of values (design-rando-settings-menu-0143 sections 2-3, phase 1). Nothing here runs a
// program or touches a file: coop_rando_tool.h asks OOTRR, this reads what it said. No setting is named in our code: the
// schema is the one source (its settings, the website's menu pages and the presets), so a new OOTRR brings its own.
//
// The rules follow the website's (OOTRR v0.9.1 web/assets/js/rules.js, read for behaviour, nothing copied): a setting
// is enabled when every dep holds against the values of the settings before it; a disabled one reads as its
// "disabled" value (else its default); a number is made whole and kept within min..max and below the value its
// "max_by" names (not snapped to its step: an off-step value OOTRR accepted stays); multi values keep the schema's choice order, list values are sorted; a preset is the defaults with its own
// values on top; values match a preset when their effective values are the same.
#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop_mod_json.h"

namespace CoopRandoSchema {

using Json = CoopModJson::Value;
// A set of setting values by id (as OOTRR's "settings" object).
using Values = std::map<std::string, Json>;

struct Choice {
    std::string id, label, tip;
};
// A setting's condition: the setting `on` is (kIs) / is not (kNot) / is one of (kIn) the values.
struct Dep {
    enum class Op { kIs, kNot, kIn };
    std::string on;
    Op op = Op::kIs;
    std::vector<Json> values;  // one for kIs / kNot
};
struct Setting {
    std::string id;
    int num = 0;
    std::string label, group, kind, tag, tip;  // kind: toggle, choice, number, multi, list
    Json def;                                   // "default"
    std::vector<Choice> choices;                // choice, multi
    double min = 0, max = 0, step = 1, times = 0;  // number (times 0: shown as the number itself)
    std::string max_by;                         // number: never above this setting's value
    std::size_t max_items = 0;                  // list
    std::vector<Dep> deps;
    std::optional<Json> disabled;               // the value when a dep does not hold (else the default)
    bool legacy = false, unsupported = false;
};
// The website's menu: pages > sections > items. An item is a setting (`id`), a setting shown through a `view`
// (its own label, tip and options), or a `stub` (a setting OOTRR has not made yet: shown greyed).
struct ViewOption {
    std::string label, ours, needs;  // ours: the setting's value as text; needs: "id" / "!id" (a toggle) or ""
    bool live = true;
};
struct View {
    std::string label, tip, kind;  // kind: check, pick, steps (options) or number (a range of the setting's own)
    std::vector<ViewOption> opts;
    std::optional<double> min, max;  // number / steps: the range the website offers (within the setting's)
};
struct Item {
    std::string id;             // empty for a stub
    std::optional<View> view;
    std::string stub, stub_kind, tip;  // a stub's label, kind and tip
};
struct Section {
    std::string label;
    std::vector<std::string> ids, hidden;
    std::vector<Item> items;
};
struct Page {
    std::string id, label, heading, warning;
    std::vector<Section> sections;
};
struct Preset {
    std::string id, name, tip;
    int order = 0;
    Values settings;  // only what differs from the defaults
};
struct Schema {
    int version = 0;
    std::string prefix;  // "OOTRR1-"
    std::vector<Setting> settings;  // in the dump's order (the rules read them in that order)
    std::vector<Page> menu;
    std::vector<Preset> presets;
    const Setting* Find(std::string_view id) const;
    const Preset* FindPreset(std::string_view id) const;
};

// The schema version this reads; another one is refused (the editor is then off with one line, design 7).
inline constexpr int kSchemaVersion = 1;

// The dump read (unknown fields are left out; a missing required field, another schema_version or no settings refuses
// it, `error` says what).
std::optional<Schema> Parse(std::string_view text, std::string* error = nullptr);
// "144 settings on 13 pages, 6 presets".
std::string CountLine(const Schema& schema);

// Two JSON values alike (an object's members in any order, numbers by value).
bool Same(const Json& a, const Json& b);
// Triforce Hunt on and "Also requires beating Ganon" off: the last piece ends the game (coop_rando.h kHuntAloneLine).
bool HuntAlone(const Values& now);
// A value as compact JSON (a request body).
std::string Compact(const Json& value);
// An object's members as Values (empty when it is no object).
Values ValuesOf(const Json& object);
Json ObjectOf(const Values& values);

Values Defaults(const Schema& schema);
bool Enabled(const Setting& s, const Values& values);
// Every setting's value as OOTRR reads it (see the top of this file).
Values Effective(const Schema& schema, const Values& values);
// `values` with `id` set to `v`, the numbers it bounds (max_by) cut to it.
Values WithValue(const Schema& schema, Values values, const std::string& id, Json v);
Values FromPreset(const Schema& schema, const Preset& preset);
// The first preset (the dump's order) whose effective values are these; "" when none.
std::string MatchPreset(const Schema& schema, const Values& values);
// The settings whose effective value is not the default's, in the dump's order.
std::vector<const Setting*> Changed(const Schema& schema, const Values& values);
// A value as the website words it: On / Off, a choice's label, a number (with `times`: "1.25x"), the picked labels.
std::string ValueLabel(const Setting& s, const Json& v);
// What a set of values is, in words, for help lines and logs: "Default", a preset's name ("Preset: Races ..."), or
// "Custom: 2 changed: Kokiri Forest: Open; Enemy health: 1.25x" (at most `max_names` named, then "and N more").
std::string Summary(const Schema& schema, const Values& values, std::size_t max_names = 4);
// "Logic: Glitchless": one setting's label and value for the log; "" when this schema has no such setting.
std::string Labelled(const Schema& schema, const Values& values, std::string_view id);

}  // namespace CoopRandoSchema
