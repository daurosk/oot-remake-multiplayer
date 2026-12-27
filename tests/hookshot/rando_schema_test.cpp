// SPDX-License-Identifier: GPL-3.0-or-later
// OOTRR's settings schema and the website's rules (hookshot/src/coop_rando_schema.*, design-rando-settings-menu-0143
// phase 1) on the real dump of the kit's pinned OOTRR v0.9.1 (tests/data/ootrr-schema-0.9.1.json, README-ootrr.txt).
#include <doctest/doctest.h>

#include <fstream>
#include <iterator>
#include <map>
#include <string>

#include "coop_rando_schema.h"
#include "coop_test_paths.hpp"

using namespace CoopRandoSchema;

namespace {

std::string Dump() {
    std::ifstream in(std::string(COOP_TEST_SOURCE_DIR) + "/data/ootrr-schema-0.9.1.json", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

const Schema& Real() {
    static const Schema schema = [] {
        std::string why;
        auto s = Parse(Dump(), &why);
        REQUIRE_MESSAGE(s.has_value(), why);
        return *s;
    }();
    return schema;
}

Json Text(const char* t) { return Json::Of(std::string(t)); }
Json Num(double n) { return Json::Of(n); }
Json Flag(bool b) { return Json::Of(b); }

}  // namespace

TEST_CASE("rando schema: the pinned OOTRR's dump reads as 144 settings on 13 pages with 6 presets") {
    const Schema& s = Real();
    CHECK(s.version == 1);
    CHECK(s.prefix == "OOTRR1-");
    CHECK(s.settings.size() == 144);
    CHECK(s.menu.size() == 13);
    CHECK(s.presets.size() == 6);
    CHECK(CountLine(s) == "144 settings on 13 pages, 6 presets");
    std::map<std::string, int> kinds;
    for (const Setting& x : s.settings) ++kinds[x.kind];
    CHECK(kinds["toggle"] == 75);
    CHECK(kinds["choice"] == 41);
    CHECK(kinds["number"] == 24);
    CHECK(kinds["multi"] == 3);
    CHECK(kinds["list"] == 1);
    // a choice, a number with its step and times, a number bound by another, a list
    const Setting* forest = s.Find("open_forest");
    REQUIRE(forest != nullptr);
    CHECK(forest->label == "Kokiri Forest");
    CHECK(forest->def.string == "closed");
    CHECK(forest->choices.size() >= 2);
    const Setting* health = s.Find("enemy_health");
    REQUIRE(health != nullptr);
    CHECK(health->min == 50);
    CHECK(health->max == 500);
    CHECK(health->step == 25);
    CHECK(health->times == 100);
    const Setting* goal = s.Find("triforce_goal_per_world");
    REQUIRE(goal != nullptr);
    CHECK(goal->max_by == "triforce_count_per_world");
    REQUIRE(goal->deps.size() == 1);
    CHECK(goal->deps[0].on == "triforce_hunt");
    CHECK(goal->deps[0].op == Dep::Op::kIs);
    const Setting* excluded = s.Find("disabled_locations");
    REQUIRE(excluded != nullptr);
    CHECK(excluded->kind == "list");
    CHECK(excluded->max_items == 500);
    // every dep names a setting of the schema; every menu id is one
    for (const Setting& x : s.settings) {
        for (const Dep& d : x.deps) CHECK_MESSAGE(s.Find(d.on) != nullptr, (x.id + " depends on " + d.on));
    }
    int items = 0, stubs = 0, views = 0;
    for (const Page& p : s.menu) {
        CHECK(!p.label.empty());
        for (const Section& sec : p.sections) {
            for (const Item& it : sec.items) {
                ++items;
                if (!it.stub.empty()) {
                    ++stubs;
                    continue;
                }
                CHECK_MESSAGE(s.Find(it.id) != nullptr, (p.id + ": " + it.id));
                if (it.view) ++views;
            }
        }
    }
    CHECK(items == 75);
    CHECK(stubs == 11);
    CHECK(views > 0);
    CHECK(s.menu.front().label == "Logic / Goal");
    CHECK(s.menu.front().heading == "Randomizer");
    CHECK(s.FindPreset("races") != nullptr);
}

TEST_CASE("rando schema: a dump of another shape is refused with a reason, unknown fields are left out") {
    std::string why;
    CHECK_FALSE(Parse("not json", &why).has_value());
    CHECK(why.find("not JSON") == 0);
    CHECK_FALSE(Parse(R"({"schema_version":2,"settings":[],"menu":[],"presets":[]})", &why).has_value());
    CHECK(why == "schema_version 2, this game reads 1");
    CHECK_FALSE(Parse(R"({"schema_version":1,"settings":[],"menu":[],"presets":[]})", &why).has_value());
    CHECK(why == "no settings");
    CHECK_FALSE(Parse(R"({"schema_version":1,"settings":[{"id":"a","kind":"toggle","label":"A","default":false}],"presets":[]})", &why)
                    .has_value());
    CHECK(why == "no menu");
    CHECK_FALSE(Parse(R"({"schema_version":1,"settings":[{"id":"a","kind":"toggle","default":false}],"menu":[],"presets":[]})", &why)
                    .has_value());
    CHECK(why.find("setting a has no") == 0);
    const auto ok = Parse(R"({"schema_version":1,"new_field":7,"settings":[{"id":"a","kind":"toggle","label":"A","default":false,"later":1}],
        "menu":[{"id":"p","label":"P","sections":[{"label":"S","items":["a",{"id":"a"}]}]}],"presets":[{"id":"default","name":"Default","settings":{}}]})",
                          &why);
    REQUIRE_MESSAGE(ok.has_value(), why);
    CHECK(ok->menu[0].sections[0].items.size() == 2);
    CHECK(ok->menu[0].sections[0].items[0].id == "a");
}

TEST_CASE("rando schema: the website's rules - a dep not holding gives the off value, max_by cuts, lists are canonical") {
    const Schema& s = Real();
    Values v = Defaults(s);
    // Triforce Hunt off: its goal reads as its off value whatever is set
    v["triforce_goal_per_world"] = Num(7);
    Values e = Effective(s, v);
    const Setting* goal = s.Find("triforce_goal_per_world");
    CHECK(Same(e.at("triforce_goal_per_world"), goal->disabled ? *goal->disabled : goal->def));
    CHECK_FALSE(Enabled(*goal, e));
    // on: the goal is kept, but never above the pieces in the pool (max_by)
    v["triforce_hunt"] = Flag(true);
    v["triforce_count_per_world"] = Num(10);
    v["triforce_goal_per_world"] = Num(20);
    e = Effective(s, v);
    CHECK(Enabled(*goal, e));
    CHECK(e.at("triforce_goal_per_world").number == 10);
    // WithValue cuts the bound number when its bound changes
    Values w = WithValue(s, v, "triforce_count_per_world", Num(5));
    CHECK(w.at("triforce_goal_per_world").number == 5);
    // a number out of range and not whole: made whole, kept in min..max (not snapped to its step)
    v = Defaults(s);
    v["enemy_health"] = Num(9999.7);
    CHECK(Effective(s, v).at("enemy_health").number == 500);
    v["enemy_health"] = Num(130);
    CHECK(Effective(s, v).at("enemy_health").number == 130);
    v["enemy_health"] = Text("lots");
    CHECK(Effective(s, v).at("enemy_health").number == 100);
    // multi: the schema's order, unknown and doubled ids left out; list: sorted, unique
    const Setting* items = s.Find("starting_items");
    REQUIRE(items != nullptr);
    Json picked;
    picked.kind = Json::Kind::Array;
    picked.array = {Text("bow"), Text("nope"), Text("ocarina"), Text("bow")};
    v = Defaults(s);
    v["starting_items"] = picked;
    const Json got = Effective(s, v).at("starting_items");
    REQUIRE(got.array.size() == 2);
    CHECK(got.array[0].string == "ocarina");
    CHECK(got.array[1].string == "bow");
    Json names;
    names.kind = Json::Kind::Array;
    names.array = {Text("b place"), Text("a place"), Text("b place")};
    v = Defaults(s);
    v["disabled_locations"] = names;
    const Json list = Effective(s, v).at("disabled_locations");
    REQUIRE(list.array.size() == 2);
    CHECK(list.array[0].string == "a place");
}

TEST_CASE("rando schema: presets match their own values, Custom otherwise, and the summary words a string") {
    const Schema& s = Real();
    CHECK(MatchPreset(s, Defaults(s)) == "default");
    CHECK(MatchPreset(s, {}) == "default");
    for (const Preset& p : s.presets) CHECK_MESSAGE(MatchPreset(s, FromPreset(s, p)) == p.id, p.id);
    CHECK(Summary(s, Defaults(s)) == "Default");
    CHECK(Summary(s, FromPreset(s, *s.FindPreset("races"))) == s.FindPreset("races")->name);
    // the design's example: the pasted site string of Open forest + 1.25x enemy health
    Values v = Defaults(s);
    v["open_forest"] = Text("open");
    v["enemy_health"] = Num(125);
    CHECK(MatchPreset(s, v).empty());
    const auto changed = Changed(s, v);
    REQUIRE(changed.size() == 2);
    CHECK(changed[0]->id == "open_forest");
    CHECK(Summary(s, v) == "Custom: 2 changed: Kokiri Forest: Open; Enemy health: 1.25x");
    CHECK(Summary(s, v, 1) == "Custom: 2 changed: Kokiri Forest: Open; and 1 more");
    CHECK(Labelled(s, v, "logic_rules") == "Logic: Glitchless");  // (the default too: rando-log-full-settings-0153)
    v["logic_rules"] = Json::Of(std::string("no_logic"));
    CHECK(Labelled(s, v, "logic_rules") == "Logic: No logic");
    v.erase("logic_rules");
    CHECK(Labelled(s, v, "no_such_setting").empty());
    // a dep not holding hides a change: it is no change (the site's changed())
    Values hidden = Defaults(s);
    hidden["triforce_goal_per_world"] = Num(3);
    CHECK(Summary(s, hidden) == "Default");
}

TEST_CASE("rando schema: a Triforce Hunt that ends without Ganon") {
    CHECK_FALSE(HuntAlone(Defaults(Real())));
    CHECK(HuntAlone({{"triforce_hunt", Flag(true)}}));
    CHECK(HuntAlone({{"triforce_hunt", Flag(true)}, {"triforce_hunt_ganon", Flag(false)}}));
    CHECK_FALSE(HuntAlone({{"triforce_hunt", Flag(true)}, {"triforce_hunt_ganon", Flag(true)}}));
    CHECK_FALSE(HuntAlone({{"triforce_hunt_ganon", Flag(true)}}));
}

TEST_CASE("rando schema: values as the website words them, and compact JSON") {
    const Schema& s = Real();
    CHECK(ValueLabel(*s.Find("enemy_health"), Num(50)) == "0.5x");
    CHECK(ValueLabel(*s.Find("enemy_health"), Num(125)) == "1.25x");
    CHECK(ValueLabel(*s.Find("triforce_goal_per_world"), Num(20)) == "20");
    CHECK(ValueLabel(*s.Find("triforce_hunt"), Flag(true)) == "On");
    CHECK(ValueLabel(*s.Find("open_forest"), Text("closed")) != "closed");
    Json none;
    none.kind = Json::Kind::Array;
    CHECK(ValueLabel(*s.Find("starting_items"), none) == "None");
    Values v;
    v["b"] = Text("x\"y\\z\n");
    v["a"] = Num(125);
    v["c"] = Flag(false);
    CHECK(Compact(ObjectOf(v)) == "{\"a\":125,\"b\":\"x\\\"y\\\\z\\u000a\",\"c\":false}");
    CHECK(Compact(Num(1.5)) == "1.5");
    CHECK(Same(ObjectOf(ValuesOf(ObjectOf(v))), ObjectOf(v)));
}
