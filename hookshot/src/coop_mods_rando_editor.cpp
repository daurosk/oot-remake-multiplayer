// coop_mods_rando_editor.h: the Customize settings pages, built from OOTRR's own schema.
#include "coop_mods_rando_editor.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "coop_i18n.h"
#include "coop_mods_tab.h"
#include "coop_rando.h"

namespace CoopModsTab {

namespace {

using CoopPauseMenu::Row;
using CoopPauseMenu::RowKind;
using CoopRandoSchema::Item;
using CoopRandoSchema::Json;
using CoopRandoSchema::Setting;
using CoopRandoSchema::Values;
using Kind = Json::Kind;

// Our build refuses this one though OOTRR offers it (coop_rando.h kSilverRupeesLine): greyed as an unsupported one.
constexpr const char* kSilverRupees = "shuffle_silver_rupees";
// The website's words for a value that stops the build (rules.js, design 2).
constexpr const char* kStopsBuild = "Not implemented yet. This value stops the build. Reset it.";
constexpr const char* kSilverWords = "This build cannot use Silver Rupee shuffle yet: Left or Right turns it off.";

std::string NumberText(double v) {
    if (v == std::floor(v) && std::fabs(v) < 1e15) return std::to_string(static_cast<long long>(v));
    char buf[32];
    std::snprintf(buf, sizeof buf, "%g", v);
    return buf;
}

// A value as a view option's "ours" names it.
std::string TextOf(const Json& v) {
    switch (v.kind) {
    case Kind::Bool: return v.boolean ? "true" : "false";
    case Kind::String: return v.string;
    case Kind::Number: return NumberText(v.number);
    default: return CoopRandoSchema::Compact(v);
    }
}

Json FromText(const Setting& s, const std::string& t) {
    if (s.kind == "toggle") return Json::Of(t == "true");
    if (s.kind == "number") return Json::Of(std::atof(t.c_str()));
    return Json::Of(std::string(t));
}

bool SameValues(const Values& a, const Values& b) {
    if (a.size() != b.size()) return false;
    for (auto x = a.begin(), y = b.begin(); x != a.end(); ++x, ++y) {
        if (x->first != y->first || !CoopRandoSchema::Same(x->second, y->second)) return false;
    }
    return true;
}

// OOTRR's tips put a blank line between paragraphs; the help box pages at a line end, so one is enough.
std::string Tidy(std::string t) {
    for (std::size_t at; (at = t.find("\n\n")) != std::string::npos;) t.erase(at, 1);
    while (!t.empty() && (t.back() == '\n' || t.back() == ' ')) t.pop_back();
    return t;
}

std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

Row Make(std::string name, std::string value, RowKind kind, bool own) {
    Row r;
    r.name = std::move(name);
    r.value = std::move(value);
    r.kind = kind;
    r.own_name = own;
    r.own_value = own;
    return r;
}

std::string Tr(const std::string& s) {
    return CoopI18n::Tr(s);
}

}  // namespace

std::string RandoEditor::ShortSummary(const CoopRandoSchema::Schema& schema, const Values& values) {
    if (const CoopRandoSchema::Preset* p = schema.FindPreset(CoopRandoSchema::MatchPreset(schema, values))) {
        return p->name.empty() ? p->id : p->name;
    }
    const std::size_t n = CoopRandoSchema::Changed(schema, values).size();
    return n == 0 ? "Default" : std::to_string(n) + " changed";
}

void RandoEditor::Open(Context context) {
    Close();
    ctx_ = std::move(context);
    open_ = true;
    focus_ = std::string();
    schema_ = tool_.schema ? tool_.schema() : nullptr;
    if (schema_) {
        StartReads();
    } else if (std::string why = tool_.problem ? tool_.problem() : std::string(); !why.empty()) {
        broken_ = "Needs the kit's OOTRR: " + why;
    } else {
        wait_ = Wait::kSchema;  // (read at the game's start, off its thread: a moment yet)
        waited_ = 0;
    }
}

void RandoEditor::Close() {
    open_ = false;
    ctx_ = Context{};
    wait_ = Wait::kNone;  // (an answer still coming is another generation's: Take drops it)
    reads_.clear();
    have_base_ = false;
    broken_.clear();
    warnings_.clear();
    error_.clear();
    base_.clear();
    draft_.clear();
    kit_.clear();
    screen_ = Screen::kTop;
    page_ = 0;
    about_.clear();
    about_at_ = 0;
    from_ = 0;
    typing_ = false;
    search_.clear();
    search_typed_.clear();
}

void RandoEditor::StartReads() {
    reads_.clear();
    have_base_ = false;
    if (!ctx_.settings.empty()) {
        reads_.emplace_back("", ctx_.settings);
    } else if (const std::string own = CoopRando::OwnPresetString(ctx_.preset); !own.empty()) {
        reads_.emplace_back(ctx_.preset, own);
    } else {
        const CoopRandoSchema::Preset* p = schema_->FindPreset(ctx_.preset);
        base_ = p != nullptr ? CoopRandoSchema::FromPreset(*schema_, *p)
                             : CoopRandoSchema::Effective(*schema_, CoopRandoSchema::Defaults(*schema_));
        draft_ = base_;
        have_base_ = true;
    }
    for (const Preset& p : ctx_.offered) {  // (the kit's own presets for Start from preset and Apply's preset match)
        const std::string own = CoopRando::OwnPresetString(p.id);
        if (own.empty()) continue;
        if (std::none_of(reads_.begin(), reads_.end(), [&](const auto& r) { return r.first == p.id; })) {
            reads_.emplace_back(p.id, own);
        }
    }
    NextRead();
}

void RandoEditor::NextRead() {
    if (reads_.empty()) {
        wait_ = Wait::kNone;
        return;
    }
    wait_ = Wait::kRead;
    generation_ = next_generation_++;
    waited_ = 0;
    tool_.decode(reads_.front().second, generation_);
}

void RandoEditor::Poll() {
    if (!open_) return;
    ++waited_;
    if (wait_ == Wait::kSchema) {
        schema_ = tool_.schema();
        if (schema_) {
            wait_ = Wait::kNone;
            StartReads();
        } else if (std::string why = tool_.problem ? tool_.problem() : std::string(); !why.empty()) {
            wait_ = Wait::kNone;
            broken_ = "Needs the kit's OOTRR: " + why;
        }
        return;
    }
    if (wait_ != Wait::kRead && !Encoding()) return;
    std::optional<CoopRandoTool::Tool::Result> r = tool_.take(generation_);
    if (!r) return;
    if (wait_ == Wait::kRead) {
        const auto [what, text] = reads_.front();
        reads_.erase(reads_.begin());
        const bool is_base = !have_base_ && (what.empty() || (ctx_.settings.empty() && what == ctx_.preset));
        if (r->settings.ok) {
            const Values eff = CoopRandoSchema::Effective(*schema_, r->settings.settings);
            if (!what.empty()) kit_[what] = eff;
            if (is_base) {
                base_ = draft_ = eff;
                have_base_ = true;
                if (what.empty()) warnings_ = r->settings.warnings;
            }
        } else if (is_base) {
            reads_.clear();
            broken_ = "OOTRR could not read the settings string: " +
                      (r->settings.error.empty() ? std::string("no answer") : r->settings.error);
        }
        NextRead();
        return;
    }
    const bool copying = wait_ == Wait::kCopy;
    wait_ = Wait::kNone;  // (kApply / kCopy: OOTRR's string for the draft)
    if (copying) {   // (phase 5: Copy settings string: the string goes to the clipboard, nothing is written)
        if (r->settings.ok && !r->settings.string.empty()) {
            copy_ = r->settings.string;
        } else {
            note_ = r->settings.error.empty() ? Tr("OOTRR did not make a settings string for these settings.")
                                              : r->settings.error;
        }
        return;
    }
    if (!r->settings.ok) {
        error_ = r->settings.error.empty() ? "OOTRR did not make a settings string for these settings." : r->settings.error;
        note_ = error_;
        return;
    }
    const std::string& string = r->settings.string;
    if (string.size() > CoopRando::kSettingsMax) {
        error_ = "These settings make a string of " + std::to_string(string.size()) + " characters; the randomizer " +
                 "takes at most " + std::to_string(CoopRando::kSettingsMax) + ". Take some out (starting items, " +
                 "hints, excluded locations).";
        note_ = error_;
        return;
    }
    if (string == ctx_.settings) {  // (the same string: nothing to build)
        note_ = Tr("Nothing changed: no new seed.");
        Close();
        return;
    }
    std::string problem;
    if (!ctx_.set || !ctx_.set("settings", string, &problem)) {
        error_ = problem.empty() ? std::string("The settings string could not be set.") : problem;
        note_ = error_;
        return;
    }
    note_ = Tr("Applied: the randomizer builds a seed with these settings.");
    Close();
}

const Setting* RandoEditor::Find(const std::string& id) const {
    return schema_ ? schema_->Find(id) : nullptr;
}

Values RandoEditor::Now() const {
    return schema_ ? CoopRandoSchema::Effective(*schema_, draft_) : Values{};
}

const Item* RandoEditor::ItemOf(const std::string& id) const {
    if (!schema_) return nullptr;
    for (const CoopRandoSchema::Page& p : schema_->menu) {
        for (const CoopRandoSchema::Section& sec : p.sections) {
            for (const Item& it : sec.items) {
                if (it.id == id) return &it;
            }
        }
    }
    return nullptr;
}

// A section's items as the website lists them: its items, else its ids; hidden ids are left out (they keep their values).
std::vector<Item> RandoEditor::PageItems(std::size_t page, std::vector<std::string>* headings) const {
    std::vector<Item> out;
    if (!schema_ || page >= schema_->menu.size()) return out;
    for (const CoopRandoSchema::Section& sec : schema_->menu[page].sections) {
        std::vector<Item> items = sec.items;
        if (items.empty()) {
            for (const std::string& id : sec.ids) items.push_back(Item{id, std::nullopt, {}, {}, {}});
        }
        if (headings != nullptr) {
            Item h;
            h.stub_kind = "\x01heading";  // (a marker for Lines: the section's heading)
            h.stub = sec.label;
            out.push_back(std::move(h));
        }
        for (Item& it : items) {
            if (!it.id.empty() && std::find(sec.hidden.begin(), sec.hidden.end(), it.id) != sec.hidden.end()) continue;
            out.push_back(std::move(it));
        }
    }
    return out;
}

bool RandoEditor::Frozen(const Setting& s) const {
    return s.unsupported || s.id == kSilverRupees;
}

std::string RandoEditor::FullHelp(const Setting& s, const Item& item, const Values& now) const {
    std::string text = item.view ? item.view->tip : s.tip;
    if (!item.view && s.kind == "choice") {
        const Json& v = now.at(s.id);
        for (const CoopRandoSchema::Choice& c : s.choices) {
            if (v.kind == Kind::String && c.id == v.string && !c.tip.empty()) text += "\n" + c.label + ": " + c.tip;
        }
    }
    text = Tidy(text);
    if (Frozen(s) && !CoopRandoSchema::Same(now.at(s.id), s.def)) {
        text = std::string(s.id == kSilverRupees ? kSilverWords : kStopsBuild) + (text.empty() ? "" : "\n" + text);
    }
    if (ctx_.locked) text = Tr("The host sets this") + ".\n" + text;
    return text;
}

void RandoEditor::SettingLine(std::vector<Line>& out, const Item& item, const Values& now) const {
    const auto note = [&](std::string text) {
        Line l;
        l.row = Make(std::move(text), "", RowKind::kNote, true);
        out.push_back(std::move(l));
    };
    // A fact and its reason: one row where both fit, else a row each, so no row ends in the middle of the reason and
    // reads as cut off (its rest can be on the next page of the list).
    const auto with_why = [&](const std::string& fact, const std::string& apart, const std::string& why) {
        const std::string one = fact + apart + why;
        note(CoopModsTab::NoteLines(one).size() <= 1 ? one : fact + "\n" + why);
    };
    if (item.id.empty()) {  // a stub: a setting OOTRR has not made yet
        if (!item.stub.empty()) with_why(item.stub + ":", " ", "not supported yet");
        return;
    }
    const Setting* s = Find(item.id);
    if (s == nullptr || s->legacy) return;
    const std::string label = item.view && !item.view->label.empty() ? item.view->label : s->label;
    const Json& v = now.at(s->id);
    if (!CoopRandoSchema::Enabled(*s, now)) {  // (a dep does not hold: the value OOTRR reads, and why)
        std::string why;
        for (const CoopRandoSchema::Dep& d : s->deps) {
            Setting one;
            one.deps = {d};
            if (CoopRandoSchema::Enabled(one, now)) continue;
            const Setting* on = Find(d.on);
            const std::string name = on != nullptr ? on->label : d.on;
            if (why.find(name) == std::string::npos) why += (why.empty() ? "" : ", ") + name;
        }
        with_why(label + ": " + CoopRandoSchema::ValueLabel(*s, v), " ", "(set by " + why + ")");
        return;
    }
    if (Frozen(*s) && CoopRandoSchema::Same(v, s->def)) {
        with_why(label + ": " + CoopRandoSchema::ValueLabel(*s, v) + ".", " ",
                 s->id == kSilverRupees ? "This build cannot use it yet." : "Not supported yet.");
        return;
    }
    Line l;
    l.key = "s:" + s->id;
    l.act = Act::kSetting;
    if (s->kind == "multi") {
        l.act = Act::kMulti;
        l.key = "m:" + s->id;
        l.row = Make(label, std::to_string(v.kind == Kind::Array ? v.array.size() : 0) + " picked", RowKind::kAction, true);
    } else if (s->kind == "list") {
        l.act = Act::kList;
        l.key = "l:" + s->id;
        l.row = Make(label, std::to_string(v.kind == Kind::Array ? v.array.size() : 0) + " excluded", RowKind::kAction, true);
    } else if (item.view && !item.view->opts.empty()) {
        const auto& opts = item.view->opts;
        const std::string t = TextOf(v);
        std::ptrdiff_t at = -1;
        for (std::size_t i = 0; i < opts.size(); ++i) {
            if (!opts[i].ours.empty() && opts[i].ours == t) at = static_cast<std::ptrdiff_t>(i);
        }
        l.row = Make(label, at >= 0 ? opts[static_cast<std::size_t>(at)].label : CoopRandoSchema::ValueLabel(*s, v),
                     RowKind::kChoice, true);
        const auto reach = [&](std::size_t i) {
            const CoopRandoSchema::ViewOption& o = opts[i];
            if (!o.live || o.ours.empty()) return false;
            if (o.needs.empty()) return true;
            const bool want = o.needs[0] != '!';
            const auto n = now.find(want ? o.needs : o.needs.substr(1));
            return n != now.end() && n->second.kind == Kind::Bool && n->second.boolean == want;
        };
        for (std::size_t i = 0; i < opts.size(); ++i) {
            if (!reach(i) || static_cast<std::ptrdiff_t>(i) == at) continue;
            (static_cast<std::ptrdiff_t>(i) < at ? l.row.left : l.row.right) = true;
        }
    } else if (s->kind == "toggle") {
        l.row = Make(label, "", RowKind::kToggle, true);
        l.row.on = v.kind == Kind::Bool && v.boolean;
    } else if (s->kind == "number") {
        l.row = Make(label, CoopRandoSchema::ValueLabel(*s, v), RowKind::kChoice, true);
        double lo = s->min, hi = s->max;
        if (item.view && item.view->min) lo = std::max(lo, *item.view->min);
        if (item.view && item.view->max) hi = std::min(hi, *item.view->max);
        l.row.left = v.number > lo + 1e-9;
        l.row.right = v.number + s->step <= hi + 1e-9;
    } else {  // choice
        std::size_t at = 0;
        for (std::size_t i = 0; i < s->choices.size(); ++i) {
            if (v.kind == Kind::String && s->choices[i].id == v.string) at = i;
        }
        l.row = Make(label, CoopRandoSchema::ValueLabel(*s, v), RowKind::kChoice, true);
        l.row.left = at > 0;
        l.row.right = at + 1 < s->choices.size();
    }
    l.row.fixed = ctx_.locked;
    const std::string full = FullHelp(*s, item, now);
    const std::vector<std::string> pages = HelpPages(full);
    if (pages.size() <= 1 || l.act != Act::kSetting) {
        l.help = pages.empty() ? std::string() : pages.front();
    } else {  // (r2 F4: cut: its first page with "A: more"; A opens its About pages)
        const std::string first = Tr("A: more.") + " ";
        const std::vector<std::string> more = HelpPages(first + full, first.size());
        l.help = more.empty() ? pages.front() : more.front();
    }
    out.push_back(std::move(l));
}

std::vector<std::string> RandoEditor::Excluded() const {
    std::vector<std::string> out;
    const Values now = Now();
    if (const auto at = now.find(about_); at != now.end() && at->second.kind == Kind::Array) {
        for (const Json& x : at->second.array) {
            if (x.kind == Kind::String) out.push_back(x.string);
        }
    }
    return out;
}

std::vector<RandoEditor::From> RandoEditor::FromList() const {
    std::vector<From> out;
    if (!schema_) return out;
    const auto offered = [&](const std::string& id) -> const Preset* {
        for (const Preset& p : ctx_.offered) {
            if (p.id == id) return &p;
        }
        return nullptr;
    };
    for (const CoopRandoSchema::Preset& p : schema_->presets) {
        const Preset* o = offered(p.id);
        out.push_back({p.id, o != nullptr && !o->label.empty() ? o->label : (p.name.empty() ? p.id : p.name), o != nullptr});
    }
    for (const Preset& p : ctx_.offered) {  // (the kit's own, decoded from their strings)
        if (schema_->FindPreset(p.id) != nullptr || CoopRando::OwnPresetString(p.id)[0] == '\0') continue;
        out.push_back({p.id, p.label.empty() ? p.id : p.label, kit_.count(p.id) != 0});
    }
    return out;
}

std::vector<RandoEditor::Line> RandoEditor::Lines() const {
    std::vector<Line> out;
    if (!open_) return out;
    const auto note = [&](std::string text, bool own = true) {
        Line l;
        l.row = Make(std::move(text), "", RowKind::kNote, own);
        out.push_back(std::move(l));
    };
    const auto action = [&](Act act, std::string key, std::string name, std::string value, std::string help) {
        Line l;
        l.act = act;
        l.key = std::move(key);
        l.row = Make(std::move(name), std::move(value), RowKind::kAction, false);
        l.help = std::move(help);
        l.own_help = false;
        out.push_back(std::move(l));
        return &out.back();
    };
    if (!broken_.empty()) {
        note(broken_);
        return out;
    }
    if (!have_base_ || wait_ == Wait::kSchema || Encoding()) {
        if (waited_ >= kLatePolls || Encoding()) note(Tr("Reading OOTRR's settings..."), true);
        if (!have_base_ || Encoding()) return out;
    }
    const Values now = Now();
    switch (screen_) {
    case Screen::kAsk: {
        Line h;
        h.row = Make("Apply your changes?", "", RowKind::kHeading, false);
        out.push_back(h);
        const std::string help = Tr("Apply builds a seed with these settings; a new seed needs a restart.") +
                                 (ctx_.session && ctx_.session() ? " " + Tr("In co-op every player restarts for it.") : std::string());
        action(Act::kStay, "stay", "Stay", "", help)->own_help = true;
        action(Act::kYes, "yes", "Apply", "", help)->own_help = true;
        action(Act::kNo, "no", "Drop the changes", "", help)->own_help = true;
        return out;
    }
    case Screen::kAbout: {
        const Setting* s = Find(about_);
        const Item* item = ItemOf(about_);
        const Item plain{about_, std::nullopt, {}, {}, {}};
        const std::vector<std::string> pages = s != nullptr ? HelpPages(FullHelp(*s, item ? *item : plain, now))
                                                            : std::vector<std::string>{};
        const std::size_t at = pages.empty() ? 0 : std::min(about_at_, pages.size() - 1);
        Line* a = action(Act::kAbout, "about", "About",
                         std::to_string(at + 1) + "/" + std::to_string(std::max<std::size_t>(pages.size(), 1)),
                         pages.empty() ? std::string() : pages[at]);
        a->own_help = true;
        return out;
    }
    case Screen::kMulti: {
        const Setting* s = Find(about_);
        if (s == nullptr) return out;
        const Json& v = now.at(s->id);
        for (const CoopRandoSchema::Choice& c : s->choices) {
            Line l;
            l.act = Act::kPick;
            l.key = "c:" + c.id;
            l.row = Make(c.label.empty() ? c.id : c.label, "", RowKind::kToggle, true);
            l.row.on = v.kind == Kind::Array &&
                       std::any_of(v.array.begin(), v.array.end(), [&](const Json& x) { return x.kind == Kind::String && x.string == c.id; });
            l.row.fixed = ctx_.locked;
            const std::vector<std::string> pages = HelpPages(Tidy(c.tip.empty() ? s->tip : c.tip));
            l.help = pages.empty() ? std::string() : pages.front();
            if (ctx_.locked) l.help = Tr("The host sets this");
            out.push_back(std::move(l));
        }
        return out;
    }
    case Screen::kList: {
        const Setting* s = Find(about_);
        if (s == nullptr) return out;
        const std::vector<std::string> have = Excluded();
        const std::vector<std::string> names = tool_.locations ? tool_.locations(now) : std::vector<std::string>{};
        const std::size_t cap = s->max_items == 0 ? 500 : s->max_items;
        if (!ctx_.locked) {
            Line l;
            l.act = Act::kSearch;
            l.key = "search";
            l.row = Make("Search", typing_ ? search_typed_ : search_, RowKind::kAction, false);
            l.row.own_value = true;
            l.help = Tr("A: type part of a location's name. A on a match adds it; A on an excluded one takes it off.");
            l.own_help = true;
            out.push_back(std::move(l));
            if (names.empty()) {
                note(Tr("This OOTRR gives no list of locations: the ones excluded can only be taken off here."));
            } else if (!search_.empty()) {
                const std::string want = Lower(search_);
                std::size_t shown = 0;
                for (const std::string& n : names) {
                    if (Lower(n).find(want) == std::string::npos) continue;
                    if (std::find(have.begin(), have.end(), n) != have.end()) continue;
                    if (shown++ == kSearchShown) break;
                    Line m;
                    m.act = Act::kAdd;
                    m.key = "a:" + n;
                    m.row = Make(n, Tr("Add"), RowKind::kAction, true);
                    m.row.own_value = false;
                    m.help = Tr("A: exclude it (no important item is placed there).");
                    m.own_help = true;
                    out.push_back(std::move(m));
                }
                if (shown == 0) note(Tr("No location matches."));
            }
        }
        Line h;
        h.row = Make("Excluded: " + std::to_string(have.size()) + " of " + std::to_string(cap), "", RowKind::kHeading, true);
        out.push_back(h);
        for (const std::string& n : have) {
            Line r;
            r.act = Act::kRemove;
            r.key = "r:" + n;
            r.row = Make(n, ctx_.locked ? std::string() : Tr("Remove"), RowKind::kAction, true);
            r.row.own_value = false;
            r.row.fixed = ctx_.locked;
            r.help = ctx_.locked ? Tr("The host sets this") : Tr("A: take it off the list.");
            r.own_help = true;
            out.push_back(std::move(r));
        }
        return out;
    }
    case Screen::kPage: {
        if (!schema_ || page_ >= schema_->menu.size()) return out;
        const CoopRandoSchema::Page& p = schema_->menu[page_];
        if (!p.warning.empty()) note(p.warning);  // (r2 F7a: the page's warning at its top)
        std::vector<std::string> unused;
        for (const Item& it : PageItems(page_, &unused)) {
            if (it.stub_kind == "\x01heading") {
                if (!it.stub.empty()) {
                    Line h;
                    h.row = Make(it.stub, "", RowKind::kHeading, true);
                    out.push_back(std::move(h));
                }
                continue;
            }
            SettingLine(out, it, now);
        }
        return out;
    }
    case Screen::kTop:
        break;
    }
    // The first page: one row per website page, under the website's headings; then Apply, Reset, Start from preset.
    if (ctx_.locked) note(Tr("The host sets these: you can look, not change."), true);
    for (const std::string& w : warnings_) note("OOTRR: " + w);
    if (!error_.empty()) note(error_);
    const Values def = CoopRandoSchema::Effective(*schema_, CoopRandoSchema::Defaults(*schema_));
    std::string heading;
    for (std::size_t i = 0; i < schema_->menu.size(); ++i) {
        const CoopRandoSchema::Page& p = schema_->menu[i];
        if (p.heading != heading && !p.heading.empty()) {
            heading = p.heading;
            Line h;
            h.row = Make(heading, "", RowKind::kHeading, true);
            out.push_back(std::move(h));
        }
        std::size_t settings = 0, unsupported = 0, changed = 0;
        for (const Item& it : PageItems(i)) {
            if (it.id.empty()) {
                ++unsupported;
                continue;
            }
            const Setting* s = Find(it.id);
            if (s == nullptr || s->legacy) continue;
            ++settings;
            if (Frozen(*s)) ++unsupported;
            if (!CoopRandoSchema::Same(now.at(s->id), def.at(s->id))) ++changed;
        }
        // (the website's page line: "Randomizer · 16 settings · 2 not supported yet")
        std::string help = (p.heading.empty() ? p.label : p.heading) + " \xC2\xB7 " + std::to_string(settings) + " settings";
        if (unsupported > 0) help += " \xC2\xB7 " + std::to_string(unsupported) + " not supported yet";
        Line l;
        l.act = Act::kPage;
        l.key = "p:" + std::to_string(i);
        l.row = Make(p.label, changed > 0 ? std::to_string(changed) + " changed" : std::string(), RowKind::kAction, true);
        l.help = help;
        out.push_back(std::move(l));
    }
    // (phase 5: the draft's string to the clipboard, for OOTRR's website or a friend; a guest too: it writes nothing)
    const auto copy = [&] {
        action(Act::kCopy, "copy", "Copy settings string", "",
               "Copies these settings' string (OOTRR1-...) to the clipboard: paste it on OOTRR's website or share it.");
    };
    if (ctx_.locked) {
        copy();
        return out;
    }
    Line h;
    h.row = Make("Settings", "", RowKind::kHeading, false);
    out.push_back(h);
    const std::size_t n = CoopRandoSchema::Changed(*schema_, draft_).size();
    action(Act::kApply, "apply", "Apply", ShortSummary(*schema_, draft_),
           "Builds a seed with these settings (a new seed needs a restart). Nothing changed: nothing is built.")
        ->row.own_value = true;
    action(Act::kReset, "reset", "Reset all to Default", n == 0 ? std::string() : std::to_string(n) + " changed",
           "Every setting back to OOTRR's default. Apply to use it.");
    const std::vector<From> from = FromList();
    if (!from.empty()) {
        const std::size_t at = std::min(from_, from.size() - 1);
        std::string skipped;
        for (const From& f : from) {
            if (!f.live) skipped += (skipped.empty() ? "" : ", ") + f.label;
        }
        Line l;
        l.act = Act::kFrom;
        l.key = "from";
        l.row = Make("Start from preset", from[at].label, RowKind::kChoice, false);
        l.row.own_value = true;
        for (std::size_t i = 0; i < from.size(); ++i) {
            if (from[i].live && i < at) l.row.left = true;
            if (from[i].live && i > at) l.row.right = true;
        }
        // (r2 F7d: the presets the installed OOTRR cannot build are skipped by Left / Right and named here, first)
        l.help = (skipped.empty() ? std::string() : Tr("This OOTRR cannot build:") + " " + skipped + ". ") +
                 Tr("A: start from this preset, then Apply.");
        const std::vector<std::string> pages = HelpPages(l.help);
        if (!pages.empty()) l.help = pages.front();
        out.push_back(std::move(l));
    }
    copy();
    return out;
}

std::string RandoEditor::Title(bool* own) const {
    if (own != nullptr) *own = true;
    if (screen_ == Screen::kPage && schema_ && page_ < schema_->menu.size()) return schema_->menu[page_].label;
    if (screen_ == Screen::kMulti || screen_ == Screen::kList || screen_ == Screen::kAbout) {
        const Item* item = ItemOf(about_);
        if (item != nullptr && item->view && !item->view->label.empty()) return item->view->label;
        if (const Setting* s = Find(about_)) return s->label;
    }
    if (own != nullptr) *own = false;
    return "Customize settings";
}

bool RandoEditor::Locked() {
    if (ctx_.locked) note_ = Tr("The host sets this");
    return ctx_.locked;
}

void RandoEditor::Go(Screen to, std::string focus) {
    screen_ = to;
    focus_ = std::move(focus);
}

void RandoEditor::Change(const std::string& key, int step) {
    if (!have_base_ || Encoding() || !schema_) return;
    if (key == "from") {
        const std::vector<From> from = FromList();
        for (std::ptrdiff_t i = static_cast<std::ptrdiff_t>(std::min(from_, from.size())) + step;
             i >= 0 && i < static_cast<std::ptrdiff_t>(from.size()); i += step) {
            if (from[static_cast<std::size_t>(i)].live) {
                from_ = static_cast<std::size_t>(i);
                break;
            }
        }
        return;
    }
    if (key == "about") {
        const Setting* s = Find(about_);
        const Item* item = ItemOf(about_);
        const Item plain{about_, std::nullopt, {}, {}, {}};
        const std::size_t n = s != nullptr ? HelpPages(FullHelp(*s, item ? *item : plain, Now())).size() : 0;
        if (n > 1) about_at_ = (about_at_ + n + (step > 0 ? 1 : n - 1)) % n;
        return;
    }
    const Values now = Now();
    if (key.rfind("c:", 0) == 0) {  // a multi page's choice: on / off
        if (Locked()) return;
        const Setting* s = Find(about_);
        if (s == nullptr) return;
        const std::string id = key.substr(2);
        Json v = now.at(s->id);
        if (v.kind != Kind::Array) {
            v = Json{};
            v.kind = Kind::Array;
        }
        const auto at = std::find_if(v.array.begin(), v.array.end(),
                                     [&](const Json& x) { return x.kind == Kind::String && x.string == id; });
        if (at != v.array.end()) {
            v.array.erase(at);
        } else {
            v.array.push_back(Json::Of(std::string(id)));
        }
        draft_ = CoopRandoSchema::WithValue(*schema_, draft_, s->id, std::move(v));
        return;
    }
    if (key.rfind("s:", 0) != 0) return;
    if (Locked()) return;
    const Setting* s = Find(key.substr(2));
    if (s == nullptr || !CoopRandoSchema::Enabled(*s, now)) return;
    const Json& v = now.at(s->id);
    if (Frozen(*s)) {  // (greyed: only back to its default)
        if (!CoopRandoSchema::Same(v, s->def)) draft_ = CoopRandoSchema::WithValue(*schema_, draft_, s->id, s->def);
        return;
    }
    const Item* item = ItemOf(s->id);
    if (item != nullptr && item->view && !item->view->opts.empty()) {  // (r2 F7b/c: live options only, needs met)
        const auto& opts = item->view->opts;
        const std::string t = TextOf(v);
        std::ptrdiff_t at = -1;
        for (std::size_t i = 0; i < opts.size(); ++i) {
            if (!opts[i].ours.empty() && opts[i].ours == t) at = static_cast<std::ptrdiff_t>(i);
        }
        const auto reach = [&](const CoopRandoSchema::ViewOption& o) {
            if (!o.live || o.ours.empty()) return false;
            if (o.needs.empty()) return true;
            const bool want = o.needs[0] != '!';
            const auto n = now.find(want ? o.needs : o.needs.substr(1));
            return n != now.end() && n->second.kind == Kind::Bool && n->second.boolean == want;
        };
        std::ptrdiff_t i = at < 0 ? (step > 0 ? -1 : static_cast<std::ptrdiff_t>(opts.size())) : at;
        for (i += step; i >= 0 && i < static_cast<std::ptrdiff_t>(opts.size()); i += step) {
            if (reach(opts[static_cast<std::size_t>(i)])) {
                draft_ = CoopRandoSchema::WithValue(*schema_, draft_, s->id, FromText(*s, opts[static_cast<std::size_t>(i)].ours));
                return;
            }
        }
        return;
    }
    if (s->kind == "toggle") {  // (native-tabs P4 D4: both ways flip it)
        draft_ = CoopRandoSchema::WithValue(*schema_, draft_, s->id, Json::Of(!(v.kind == Kind::Bool && v.boolean)));
    } else if (s->kind == "number") {
        double lo = s->min, hi = s->max;
        if (item != nullptr && item->view && item->view->min) lo = std::max(lo, *item->view->min);
        if (item != nullptr && item->view && item->view->max) hi = std::min(hi, *item->view->max);
        const double x = v.kind == Kind::Number ? v.number : s->min;
        // (an off-step value OOTRR accepted moves onto the step grid first: design 4.4, the last case)
        const double below = lo + std::floor((x - lo) / s->step + 1e-9) * s->step;
        double next = std::fabs(below - x) < 1e-9 ? x + step * s->step : (step > 0 ? below + s->step : below);
        if (next < lo - 1e-9 || next > hi + 1e-9) return;
        draft_ = CoopRandoSchema::WithValue(*schema_, draft_, s->id, Json::Of(next));
    } else if (s->kind == "choice") {
        std::ptrdiff_t at = 0;
        for (std::size_t i = 0; i < s->choices.size(); ++i) {
            if (v.kind == Kind::String && s->choices[i].id == v.string) at = static_cast<std::ptrdiff_t>(i);
        }
        const std::ptrdiff_t i = at + step;
        if (i < 0 || i >= static_cast<std::ptrdiff_t>(s->choices.size())) return;
        draft_ = CoopRandoSchema::WithValue(*schema_, draft_, s->id, Json::Of(std::string(s->choices[static_cast<std::size_t>(i)].id)));
    }
}

bool RandoEditor::WritePreset(const std::string& id) {
    if (ctx_.settings.empty() && id == ctx_.preset) return true;  // (design 4.4 rule 4: the active one, nothing to write)
    std::string problem;
    // (r2 F5: the preset FIRST, the string still wins so that Set plans nothing; THEN the string cleared, the one change)
    if (!ctx_.set || !ctx_.set("preset", id, &problem) ||
        (!ctx_.settings.empty() && !ctx_.set("settings", "", &problem))) {
        error_ = problem.empty() ? std::string("The preset could not be set.") : problem;
        note_ = error_;
        return false;
    }
    note_ = Tr("Applied: the randomizer builds a seed with these settings.");
    return true;
}

void RandoEditor::Copy() {
    if (!schema_ || !have_base_ || Encoding()) return;
    const Values now = Now();
    if (!ctx_.settings.empty() && SameValues(now, base_)) {   // (the string in use: never re-encoded, design 4.4)
        copy_ = ctx_.settings;
        return;
    }
    Values changed;
    for (const Setting* s : CoopRandoSchema::Changed(*schema_, draft_)) changed[s->id] = now.at(s->id);
    wait_ = Wait::kCopy;
    generation_ = next_generation_++;
    waited_ = 0;
    tool_.encode(std::move(changed), generation_);
}

void RandoEditor::Apply() {
    if (Locked() || !schema_ || !have_base_ || Encoding()) return;
    error_.clear();
    const Values now = Now();
    if (SameValues(now, base_)) {  // (design 4.4 rule 2: equal values, nothing written)
        note_ = Tr("Nothing changed: no new seed.");
        Close();
        return;
    }
    if (ctx_.session && ctx_.session() && CoopRandoSchema::HuntAlone(now)) {   // (co-op only; the changes stay on the page)
        note_ = Tr(CoopRando::kHuntAloneLine);
        return;
    }
    const auto offered = [&](const std::string& id) {
        return std::any_of(ctx_.offered.begin(), ctx_.offered.end(), [&](const Preset& p) { return p.id == id; });
    };
    // (rule 5: a draft equal to a buildable preset is that preset, so its own folder is used)
    std::string preset = CoopRandoSchema::MatchPreset(*schema_, draft_);
    if (!preset.empty() && !offered(preset)) preset.clear();
    if (preset.empty()) {
        for (const auto& [id, values] : kit_) {
            if (offered(id) && SameValues(values, now)) preset = id;
        }
    }
    if (!preset.empty()) {
        if (WritePreset(preset)) Close();
        return;
    }
    Values changed;
    for (const Setting* s : CoopRandoSchema::Changed(*schema_, draft_)) changed[s->id] = now.at(s->id);
    wait_ = Wait::kApply;
    generation_ = next_generation_++;
    waited_ = 0;
    tool_.encode(std::move(changed), generation_);
}

void RandoEditor::Decide(const std::string& key) {
    if (!open_ || Encoding()) return;
    if (!have_base_) return;
    if (key.rfind("p:", 0) == 0) {
        page_ = static_cast<std::size_t>(std::atoi(key.c_str() + 2));
        Go(Screen::kPage, "");
    } else if (key == "apply" || key == "yes") {
        Go(Screen::kTop, "apply");  // (an Apply OOTRR refuses says why on the first page)
        Apply();
    } else if (key == "copy") {
        Copy();
    } else if (key == "no") {
        Close();
        note_ = Tr("Your changes were dropped.");
    } else if (key == "stay") {
        Go(Screen::kTop, "apply");
    } else if (key == "reset") {
        if (Locked()) return;
        draft_ = CoopRandoSchema::Effective(*schema_, CoopRandoSchema::Defaults(*schema_));
        note_ = Tr("Every setting is back to Default: Apply to use it.");
    } else if (key == "from") {
        if (Locked()) return;
        const std::vector<From> from = FromList();
        if (from.empty()) return;
        const From& f = from[std::min(from_, from.size() - 1)];
        if (!f.live) {
            note_ = Tr("This OOTRR cannot build that preset.");
            return;
        }
        if (const CoopRandoSchema::Preset* p = schema_->FindPreset(f.id)) {
            draft_ = CoopRandoSchema::FromPreset(*schema_, *p);
        } else if (const auto k = kit_.find(f.id); k != kit_.end()) {
            draft_ = k->second;
        }
        note_ = Tr("Started from") + " " + f.label + ": " + Tr("Apply to use it.");
    } else if (key.rfind("s:", 0) == 0) {  // (r3 R2-2: A never changes a value; it opens the help when the box cuts it)
        const std::string id = key.substr(2);
        const Setting* s = Find(id);
        const Item* item = ItemOf(id);
        const Item plain{id, std::nullopt, {}, {}, {}};
        if (s != nullptr && HelpPages(FullHelp(*s, item ? *item : plain, Now())).size() > 1) {
            about_ = id;
            about_from_ = screen_;
            about_at_ = 0;
            Go(Screen::kAbout, "about");
        }
    } else if (key.rfind("m:", 0) == 0) {
        about_ = key.substr(2);
        Go(Screen::kMulti, "");
    } else if (key.rfind("l:", 0) == 0) {
        about_ = key.substr(2);
        search_.clear();
        Go(Screen::kList, "");
    } else if (key == "about") {
        Change("about", 1);
    } else if (key == "search") {
        if (Locked()) return;
        typing_ = true;
        search_typed_ = search_;
    } else if (key.rfind("a:", 0) == 0 || key.rfind("r:", 0) == 0) {
        if (Locked()) return;
        const Setting* s = Find(about_);
        if (s == nullptr) return;
        const std::string name = key.substr(2);
        std::vector<std::string> have = Excluded();
        const std::size_t cap = s->max_items == 0 ? 500 : s->max_items;
        if (key[0] == 'a') {
            if (have.size() >= cap) {
                note_ = Tr("The list is full") + " (" + std::to_string(cap) + ").";
                return;
            }
            if (std::find(have.begin(), have.end(), name) == have.end()) have.push_back(name);
        } else {
            have.erase(std::remove(have.begin(), have.end(), name), have.end());
            focus_ = "search";
        }
        Json v;
        v.kind = Kind::Array;
        for (const std::string& n : have) v.array.push_back(Json::Of(std::string(n)));
        draft_ = CoopRandoSchema::WithValue(*schema_, draft_, s->id, std::move(v));
    }
}

void RandoEditor::EndTyping(bool keep) {
    if (!typing_) return;
    typing_ = false;
    if (keep) search_ = search_typed_;
    search_typed_.clear();
}

bool RandoEditor::Back() {
    if (!open_) return false;
    if (typing_) {
        EndTyping(false);
        return true;
    }
    switch (screen_) {
    case Screen::kAbout: Go(about_from_, "s:" + about_); return true;
    case Screen::kMulti: Go(Screen::kPage, "m:" + about_); return true;
    case Screen::kList: Go(Screen::kPage, "l:" + about_); return true;
    case Screen::kPage: Go(Screen::kTop, "p:" + std::to_string(page_)); return true;
    case Screen::kAsk: Go(Screen::kTop, "apply"); return true;  // (N7: B on the question is Stay)
    case Screen::kTop: break;
    }
    // (design 4.3: on the first page with a changed draft, the question first)
    if (!ctx_.locked && broken_.empty() && have_base_ && !Encoding() && !SameValues(Now(), base_)) {
        Go(Screen::kAsk, "stay");
        return true;
    }
    Close();
    return false;
}

}  // namespace CoopModsTab
