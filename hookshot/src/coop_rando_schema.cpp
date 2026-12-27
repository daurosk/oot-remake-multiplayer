// coop_rando_schema.h: OOTRR's settings schema and the website's rules, as plain functions.
#include "coop_rando_schema.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <utility>

namespace CoopRandoSchema {

namespace {

using Kind = Json::Kind;

std::string TextOr(const Json& o, std::string_view key) {
    return o.Text(key).value_or(std::string());
}

std::vector<std::string> Texts(const Json* a) {
    std::vector<std::string> out;
    if (a == nullptr || a->kind != Kind::Array) return out;
    for (const Json& v : a->array) {
        if (v.kind == Kind::String) out.push_back(v.string);
    }
    return out;
}

bool ParseSetting(const Json& j, Setting& s, std::string& why) {
    if (j.kind != Kind::Object) return why = "a setting is no object", false;
    s.id = TextOr(j, "id");
    s.kind = TextOr(j, "kind");
    s.label = TextOr(j, "label");
    const Json* def = j.Get("default");
    if (s.id.empty() || s.kind.empty() || s.label.empty() || def == nullptr) {
        return why = "setting " + (s.id.empty() ? std::string("?") : s.id) + " has no id, kind, label or default", false;
    }
    s.def = *def;
    s.num = static_cast<int>(j.Number("num").value_or(0));
    s.group = TextOr(j, "group");
    s.tag = TextOr(j, "tag");
    s.tip = TextOr(j, "tip");
    if (const Json* c = j.Get("choices"); c != nullptr && c->kind == Kind::Array) {
        for (const Json& x : c->array) {
            if (x.kind != Kind::Object || !x.Text("id")) continue;
            s.choices.push_back({TextOr(x, "id"), TextOr(x, "label"), TextOr(x, "tip")});
        }
    }
    if ((s.kind == "choice" || s.kind == "multi") && s.choices.empty()) {
        return why = "setting " + s.id + " has no choices", false;
    }
    if (s.kind == "number") {
        const auto lo = j.Number("min");
        const auto hi = j.Number("max");
        if (!lo || !hi) return why = "setting " + s.id + " has no min or max", false;
        s.min = *lo;
        s.max = *hi;
        s.step = j.Number("step").value_or(1);
        if (s.step <= 0) s.step = 1;
        s.times = j.Number("times").value_or(0);
        s.max_by = TextOr(j, "max_by");
    }
    s.max_items = static_cast<std::size_t>(j.Number("max_items").value_or(0));
    if (const Json* d = j.Get("deps"); d != nullptr && d->kind == Kind::Array) {
        for (const Json& x : d->array) {
            Dep dep;
            dep.on = TextOr(x, "on");
            if (dep.on.empty()) continue;
            if (const Json* v = x.Get("is")) {
                dep.op = Dep::Op::kIs, dep.values = {*v};
            } else if (const Json* v2 = x.Get("not")) {
                dep.op = Dep::Op::kNot, dep.values = {*v2};
            } else if (const Json* v3 = x.Get("in"); v3 != nullptr && v3->kind == Kind::Array) {
                dep.op = Dep::Op::kIn, dep.values = v3->array;
            } else {
                continue;  // (the website counts an unknown condition as holding)
            }
            s.deps.push_back(std::move(dep));
        }
    }
    if (const Json* d = j.Get("disabled")) s.disabled = *d;
    s.legacy = j.Bool("legacy").value_or(false);
    s.unsupported = j.Bool("unsupported").value_or(false);
    return true;
}

Item ParseItem(const Json& j) {
    Item it;
    if (j.kind == Kind::String) {
        it.id = j.string;
        return it;
    }
    it.id = TextOr(j, "id");
    it.stub = TextOr(j, "stub");
    it.stub_kind = TextOr(j, "kind");
    it.tip = TextOr(j, "tip");
    if (const Json* v = j.Get("view"); v != nullptr && v->kind == Kind::Object) {
        View view;
        view.label = TextOr(*v, "label");
        view.tip = TextOr(*v, "tip");
        view.kind = TextOr(*v, "kind");
        view.min = v->Number("min");
        view.max = v->Number("max");
        if (const Json* o = v->Get("opts"); o != nullptr && o->kind == Kind::Array) {
            for (const Json& x : o->array) {
                view.opts.push_back({TextOr(x, "label"), TextOr(x, "ours"), TextOr(x, "needs"), x.Bool("live").value_or(true)});
            }
        }
        it.view = std::move(view);
    }
    return it;
}

// rules.js holds(): the value `on` has so far (none: never equal to anything).
bool Holds(const Dep& d, const Values& values) {
    const auto at = values.find(d.on);
    const Json* x = at == values.end() ? nullptr : &at->second;
    const auto same = [&](const Json& v) { return x != nullptr && Same(*x, v); };
    switch (d.op) {
        case Dep::Op::kIs: return !d.values.empty() && same(d.values.front());
        case Dep::Op::kNot: return d.values.empty() || !same(d.values.front());
        case Dep::Op::kIn: return std::any_of(d.values.begin(), d.values.end(), same);
    }
    return true;
}

double MaxOf(const Setting& s, const Values& values) {
    double m = s.max;
    if (!s.max_by.empty()) {
        if (const auto at = values.find(s.max_by); at != values.end() && at->second.kind == Kind::Number) {
            m = std::min(m, at->second.number);
        }
    }
    return m;
}

Json Clamp(const Setting& s, const Values& values, const Json* v) {
    double x = s.def.kind == Kind::Number ? s.def.number : s.min;
    if (v != nullptr && v->kind == Kind::Number && std::isfinite(v->number)) x = std::trunc(v->number);
    return Json::Of(std::max(s.min, std::min(MaxOf(s, values), x)));
}

Json Canon(const Setting& s, const Json& v) {
    Json out;
    out.kind = Kind::Array;
    if (v.kind != Kind::Array) return out;
    std::vector<std::string> picked;
    for (const Json& x : v.array) {
        if (x.kind == Kind::String) picked.push_back(x.string);
    }
    if (s.kind == "multi") {
        for (const Choice& c : s.choices) {
            if (std::find(picked.begin(), picked.end(), c.id) != picked.end()) out.array.push_back(Json::Of(c.id));
        }
        return out;
    }
    const std::set<std::string> sorted(picked.begin(), picked.end());  // (unique, byte order: the site's sort for ASCII names)
    for (const std::string& x : sorted) out.array.push_back(Json::Of(x));
    return out;
}

std::string Number(double v) {
    char buf[64];
    if (std::fabs(v) < 1e15 && v == std::trunc(v)) {
        std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(v));
    } else {
        std::snprintf(buf, sizeof buf, "%.10g", v);
    }
    return buf;
}

void Write(const Json& v, std::string& out) {
    switch (v.kind) {
        case Kind::Null: out += "null"; return;
        case Kind::Bool: out += v.boolean ? "true" : "false"; return;
        case Kind::Number: out += Number(v.number); return;
        case Kind::String:
            out += '"';
            for (const char c : v.string) {
                const auto u = static_cast<unsigned char>(c);
                if (c == '"' || c == '\\') {
                    out += '\\', out += c;
                } else if (u < 0x20) {
                    char esc[8];
                    std::snprintf(esc, sizeof esc, "\\u%04x", u);
                    out += esc;
                } else {
                    out += c;
                }
            }
            out += '"';
            return;
        case Kind::Array:
            out += '[';
            for (std::size_t i = 0; i < v.array.size(); ++i) {
                if (i) out += ',';
                Write(v.array[i], out);
            }
            out += ']';
            return;
        case Kind::Object:
            out += '{';
            for (std::size_t i = 0; i < v.object.size(); ++i) {
                if (i) out += ',';
                Write(Json::Of(v.object[i].first), out);
                out += ':';
                Write(v.object[i].second, out);
            }
            out += '}';
            return;
    }
}

}  // namespace

const Setting* Schema::Find(std::string_view id) const {
    for (const Setting& s : settings) {
        if (s.id == id) return &s;
    }
    return nullptr;
}

const Preset* Schema::FindPreset(std::string_view id) const {
    for (const Preset& p : presets) {
        if (p.id == id) return &p;
    }
    return nullptr;
}

std::optional<Schema> Parse(std::string_view text, std::string* error) {
    const auto fail = [&](std::string why) -> std::optional<Schema> {
        if (error != nullptr) *error = std::move(why);
        return std::nullopt;
    };
    std::string why;
    const std::optional<Json> root = CoopModJson::Parse(text, &why);
    if (!root) return fail("not JSON: " + why);
    if (root->kind != Kind::Object) return fail("not a JSON object");
    Schema out;
    out.version = static_cast<int>(root->Number("schema_version").value_or(0));
    if (out.version != kSchemaVersion) {
        return fail("schema_version " + std::to_string(out.version) + ", this game reads " + std::to_string(kSchemaVersion));
    }
    out.prefix = TextOr(*root, "string_prefix");
    const Json* settings = root->Get("settings");
    const Json* menu = root->Get("menu");
    const Json* presets = root->Get("presets");
    if (settings == nullptr || settings->kind != Kind::Array || settings->array.empty()) return fail("no settings");
    if (menu == nullptr || menu->kind != Kind::Array) return fail("no menu");
    if (presets == nullptr || presets->kind != Kind::Array) return fail("no presets");
    for (const Json& j : settings->array) {
        Setting s;
        if (!ParseSetting(j, s, why)) return fail(why);
        out.settings.push_back(std::move(s));
    }
    for (const Json& p : menu->array) {
        if (p.kind != Kind::Object) return fail("a menu page is no object");
        Page page;
        page.id = TextOr(p, "id");
        page.label = TextOr(p, "label");
        page.heading = TextOr(p, "heading");
        page.warning = TextOr(p, "warning");
        if (const Json* secs = p.Get("sections"); secs != nullptr && secs->kind == Kind::Array) {
            for (const Json& sj : secs->array) {
                Section sec;
                sec.label = TextOr(sj, "label");
                sec.ids = Texts(sj.Get("ids"));
                sec.hidden = Texts(sj.Get("hidden"));
                if (const Json* items = sj.Get("items"); items != nullptr && items->kind == Kind::Array) {
                    for (const Json& ij : items->array) sec.items.push_back(ParseItem(ij));
                }
                page.sections.push_back(std::move(sec));
            }
        }
        out.menu.push_back(std::move(page));
    }
    for (const Json& p : presets->array) {
        Preset pr;
        pr.id = TextOr(p, "id");
        pr.name = TextOr(p, "name");
        pr.tip = TextOr(p, "tip");
        pr.order = static_cast<int>(p.Number("order").value_or(0));
        if (const Json* s = p.Get("settings")) pr.settings = ValuesOf(*s);
        if (pr.id.empty()) return fail("a preset has no id");
        out.presets.push_back(std::move(pr));
    }
    return out;
}

std::string CountLine(const Schema& schema) {
    return std::to_string(schema.settings.size()) + " settings on " + std::to_string(schema.menu.size()) + " pages, " +
           std::to_string(schema.presets.size()) + " presets";
}

bool HuntAlone(const Values& now) {
    const auto on = [&](const char* id) {
        const auto at = now.find(id);
        return at != now.end() && at->second.kind == Json::Kind::Bool && at->second.boolean;
    };
    return on("triforce_hunt") && !on("triforce_hunt_ganon");
}

bool Same(const Json& a, const Json& b) {
    if (a.kind != b.kind) return false;
    switch (a.kind) {
        case Kind::Null: return true;
        case Kind::Bool: return a.boolean == b.boolean;
        case Kind::Number: return a.number == b.number;
        case Kind::String: return a.string == b.string;
        case Kind::Array:
            if (a.array.size() != b.array.size()) return false;
            for (std::size_t i = 0; i < a.array.size(); ++i) {
                if (!Same(a.array[i], b.array[i])) return false;
            }
            return true;
        case Kind::Object: {
            if (a.object.size() != b.object.size()) return false;
            for (const auto& m : a.object) {
                const Json* o = b.Get(m.first);
                if (o == nullptr || !Same(m.second, *o)) return false;
            }
            return true;
        }
    }
    return false;
}

std::string Compact(const Json& value) {
    std::string out;
    Write(value, out);
    return out;
}

Values ValuesOf(const Json& object) {
    Values out;
    if (object.kind != Kind::Object) return out;
    for (const auto& m : object.object) out[m.first] = m.second;  // (a key twice: the last, as Get)
    return out;
}

Json ObjectOf(const Values& values) {
    Json out;
    out.kind = Kind::Object;
    for (const auto& [k, v] : values) out.object.emplace_back(k, v);
    return out;
}

Values Defaults(const Schema& schema) {
    Values out;
    for (const Setting& s : schema.settings) out[s.id] = s.def;
    return out;
}

bool Enabled(const Setting& s, const Values& values) {
    return std::all_of(s.deps.begin(), s.deps.end(), [&](const Dep& d) { return Holds(d, values); });
}

Values Effective(const Schema& schema, const Values& values) {
    Values out;
    for (const Setting& s : schema.settings) {
        const auto at = values.find(s.id);
        const Json v = at != values.end() ? at->second : s.def;
        out[s.id] = v;
        if (!Enabled(s, out)) {
            out[s.id] = s.disabled ? *s.disabled : s.def;
            continue;
        }
        if (s.kind == "number") {
            out[s.id] = Clamp(s, out, &v);
        } else if (s.kind == "multi" || s.kind == "list") {
            out[s.id] = Canon(s, v);
        }
    }
    return out;
}

Values WithValue(const Schema& schema, Values values, const std::string& id, Json v) {
    values[id] = std::move(v);
    for (const Setting& s : schema.settings) {
        if (s.kind != "number" || s.max_by != id) continue;
        const auto at = values.find(s.id);
        values[s.id] = Clamp(s, values, at == values.end() ? nullptr : &at->second);
    }
    return values;
}

Values FromPreset(const Schema& schema, const Preset& preset) {
    Values v = Defaults(schema);
    for (const auto& [k, x] : preset.settings) v = WithValue(schema, std::move(v), k, x);
    return Effective(schema, v);
}

std::string MatchPreset(const Schema& schema, const Values& values) {
    const Values now = Effective(schema, values);
    for (const Preset& p : schema.presets) {
        const Values base = FromPreset(schema, p);
        bool same = base.size() == now.size();
        for (auto a = base.begin(), b = now.begin(); same && a != base.end(); ++a, ++b) {
            same = a->first == b->first && Same(a->second, b->second);
        }
        if (same) return p.id;
    }
    return {};
}

std::vector<const Setting*> Changed(const Schema& schema, const Values& values) {
    const Values now = Effective(schema, values);
    const Values base = Effective(schema, Defaults(schema));
    std::vector<const Setting*> out;
    for (const Setting& s : schema.settings) {
        if (!Same(now.at(s.id), base.at(s.id))) out.push_back(&s);
    }
    return out;
}

std::string ValueLabel(const Setting& s, const Json& v) {
    if (s.kind == "toggle" && v.kind == Kind::Bool) return v.boolean ? "On" : "Off";
    if (s.kind == "choice" && v.kind == Kind::String) {
        for (const Choice& c : s.choices) {
            if (c.id == v.string) return c.label;
        }
        return v.string;
    }
    if (s.kind == "number" && v.kind == Kind::Number) {
        if (s.times > 0) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%.10gx", v.number / s.times);
            return buf;
        }
        return Number(v.number);
    }
    if ((s.kind == "multi" || s.kind == "list") && v.kind == Kind::Array) {
        std::string out;
        for (const Json& x : v.array) {
            std::string name = x.kind == Kind::String ? x.string : Compact(x);
            for (const Choice& c : s.choices) {
                if (x.kind == Kind::String && c.id == x.string) name = c.label;
            }
            out += (out.empty() ? "" : ", ") + name;
        }
        return out.empty() ? "None" : out;
    }
    return Compact(v);
}

std::string Summary(const Schema& schema, const Values& values, std::size_t max_names) {
    const std::string preset = MatchPreset(schema, values);
    if (const Preset* p = schema.FindPreset(preset)) return p->name.empty() ? p->id : p->name;
    const std::vector<const Setting*> changed = Changed(schema, values);
    if (changed.empty()) return "Default";  // (no preset named default in this schema)
    const Values now = Effective(schema, values);
    std::string out = "Custom: " + std::to_string(changed.size()) + " changed";
    for (std::size_t i = 0; i < changed.size() && i < max_names; ++i) {
        out += (i == 0 ? ": " : "; ") + changed[i]->label + ": " + ValueLabel(*changed[i], now.at(changed[i]->id));
    }
    if (changed.size() > max_names) out += "; and " + std::to_string(changed.size() - max_names) + " more";
    return out;
}

std::string Labelled(const Schema& schema, const Values& values, std::string_view id) {
    const Setting* s = schema.Find(id);
    if (s == nullptr) return {};
    const Values now = Effective(schema, values);
    const auto at = now.find(s->id);
    return at == now.end() ? std::string() : s->label + ": " + ValueLabel(*s, at->second);
}

}  // namespace CoopRandoSchema
