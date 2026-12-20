// SPDX-License-Identifier: GPL-3.0-or-later
// profile.json's "mods" (coop_profile_mods.h).
#include "coop_profile_mods.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <system_error>

#include "coop_mod_json.h"

namespace CoopProfileMods {

namespace {

constexpr std::string_view kBom = "\xEF\xBB\xBF";

std::string_view NoBom(std::string_view text) {
    return text.substr(0, kBom.size()) == kBom ? text.substr(kBom.size()) : text;
}

// ---- positions in a JSON text already known to be valid (Parse ran first) ----

std::size_t SkipWs(std::string_view t, std::size_t i) {
    while (i < t.size() && (t[i] == ' ' || t[i] == '\t' || t[i] == '\n' || t[i] == '\r')) ++i;
    return i;
}

// The end (one past) of the string starting at t[i] == '"'.
std::size_t SkipString(std::string_view t, std::size_t i) {
    for (++i; i < t.size(); ++i) {
        if (t[i] == '\\') {
            ++i;
        } else if (t[i] == '"') {
            return i + 1;
        }
    }
    return std::string_view::npos;
}

// The end (one past) of the value starting at t[i].
std::size_t SkipValue(std::string_view t, std::size_t i) {
    if (i >= t.size()) return std::string_view::npos;
    if (t[i] == '"') return SkipString(t, i);
    if (t[i] == '{' || t[i] == '[') {
        int depth = 0;
        for (; i < t.size(); ++i) {
            const char c = t[i];
            if (c == '"') {
                i = SkipString(t, i);
                if (i == std::string_view::npos) return i;
                --i;
            } else if (c == '{' || c == '[') {
                ++depth;
            } else if (c == '}' || c == ']') {
                if (--depth == 0) return i + 1;
            }
        }
        return std::string_view::npos;
    }
    while (i < t.size() && t[i] != ',' && t[i] != '}' && t[i] != ']' && t[i] != ' ' && t[i] != '\t' && t[i] != '\n' &&
           t[i] != '\r') {
        ++i;
    }
    return i;
}

struct Span {
    std::size_t at = 0, end = 0;   // [at, end)
};
struct MemberAt {
    std::string key;
    Span key_span;
    Span value;
};

// The members of the object starting at t[i] == '{', with their places.
std::vector<MemberAt> Members(std::string_view t, std::size_t i) {
    std::vector<MemberAt> out;
    i = SkipWs(t, i + 1);
    while (i < t.size() && t[i] == '"') {
        MemberAt m;
        m.key_span.at = i;
        m.key_span.end = SkipString(t, i);
        if (m.key_span.end == std::string_view::npos) return out;
        const auto key = CoopModJson::Parse(t.substr(i, m.key_span.end - i));
        m.key = key && key->kind == CoopModJson::Value::Kind::String ? key->string : std::string{};
        i = SkipWs(t, m.key_span.end);
        if (i >= t.size() || t[i] != ':') return out;
        i = SkipWs(t, i + 1);
        m.value.at = i;
        m.value.end = SkipValue(t, i);
        if (m.value.end == std::string_view::npos) return out;
        out.push_back(m);
        i = SkipWs(t, m.value.end);
        if (i < t.size() && t[i] == ',') i = SkipWs(t, i + 1);
    }
    return out;
}

// The elements of the array starting at t[i] == '['.
std::vector<Span> Elements(std::string_view t, std::size_t i) {
    std::vector<Span> out;
    i = SkipWs(t, i + 1);
    while (i < t.size() && t[i] != ']') {
        Span s{i, SkipValue(t, i)};
        if (s.end == std::string_view::npos) return out;
        out.push_back(s);
        i = SkipWs(t, s.end);
        if (i < t.size() && t[i] == ',') i = SkipWs(t, i + 1);
    }
    return out;
}

// The place of the top-level object in a text Parse accepted (after a byte order mark and spaces).
std::size_t Top(std::string_view t) {
    std::size_t i = t.substr(0, kBom.size()) == kBom ? kBom.size() : 0;
    return SkipWs(t, i);
}

// A JSON string literal for a text (Write ends its text with a line break: not wanted inside a line).
std::string Quote(const std::string& text) {
    std::string s = CoopModJson::Write(CoopModJson::Value::Of(text));
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}

const MemberAt* Find(const std::vector<MemberAt>& ms, std::string_view key) {
    for (const auto& m : ms)
        if (m.key == key) return &m;
    return nullptr;
}

}  // namespace

List Parse(std::string_view text) {
    List list;
    if (text.size() >= kMaxText) {
        list.why = "the file is too long";
        return list;
    }
    std::string error;
    const auto v = CoopModJson::Parse(NoBom(text), &error);
    if (!v) {
        list.why = "not JSON: " + error;
        return list;
    }
    if (v->kind != CoopModJson::Value::Kind::Object) {
        list.why = "not one JSON object";
        return list;
    }
    const CoopModJson::Value* mods = nullptr;
    for (const auto& m : v->object) {
        if (m.first == kRecorded) list.recorded = true;
        if (m.first != "mods") continue;
        if (mods != nullptr) {
            list.why = "\"mods\" twice";
            return list;
        }
        mods = &m.second;
    }
    if (mods == nullptr) {
        list.ok = true;
        return list;
    }
    if (mods->kind != CoopModJson::Value::Kind::Array) {
        list.why = "\"mods\" is not an array";
        return list;
    }
    std::vector<Entry> entries;
    for (const auto& item : mods->array) {
        if (item.kind != CoopModJson::Value::Kind::Object) {
            list.why = "an entry of \"mods\" is not an object";
            return list;
        }
        Entry e;
        int ids = 0, ons = 0;
        for (const auto& m : item.object) {
            if (m.first == "id") {
                ++ids;
                if (m.second.kind != CoopModJson::Value::Kind::String) ids = 99;
                e.id = m.second.string;
            } else if (m.first == "on") {
                ++ons;
                if (m.second.kind != CoopModJson::Value::Kind::Bool) ons = 99;
                e.on = m.second.boolean;
            } else if (m.first == "path" && m.second.kind == CoopModJson::Value::Kind::String) {
                e.path = m.second.string;
            }
        }
        if (ids != 1) {
            list.why = "an entry of \"mods\" has no one \"id\" string";
            return list;
        }
        if (ons > 1) {
            list.why = "an entry's \"on\" is not one true or false";
            return list;
        }
        bool seen = false;
        for (const auto& had : entries) seen = seen || had.id == e.id;
        if (!seen) entries.push_back(std::move(e));   // (an id twice: its first entry is the mod's)
    }
    list.entries = std::move(entries);
    list.ok = true;
    return list;
}

std::string Folder(const Entry& e) {
    constexpr std::string_view kMods = "mods/";
    std::string_view p = e.path;
    if (p.substr(0, kMods.size()) != kMods) return {};
    p.remove_prefix(kMods.size());
    while (!p.empty() && p.back() == '/') p.remove_suffix(1);
    if (p.empty() || p.find('/') != std::string_view::npos || p == "." || p == "..") return {};
    return std::string(p);
}

std::string NameOf(const Entry& e) {
    std::string f = Folder(e);
    return f.empty() ? e.id : f;
}

void Fill(const List& list, HosCoopModsList* out) {
    std::memset(out, 0, sizeof *out);
    if (!list.ok) return;
    for (auto it = list.entries.rbegin(); it != list.entries.rend() && out->count < HOS_COOP_MODS_MAX; ++it) {
        const std::string name = NameOf(*it);
        if (name.empty() || name.size() >= HOS_COOP_MODS_NAME) continue;
        HosCoopModsRow& row = out->rows[out->count++];
        std::memcpy(row.name, name.c_str(), name.size() + 1);
        row.off = it->on ? 0 : 1;
    }
}

bool IsCodeFile(std::string_view rel) {
    if (rel == "sites.toml") return true;
    constexpr std::string_view kExefs = "exefs/";
    if (rel.substr(0, kExefs.size()) != kExefs) return false;
    const std::string_view file = rel.substr(kExefs.size());
    std::string l(file);
    for (auto& c : l)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    const auto ends = [&](std::string_view s) { return l.size() >= s.size() && l.compare(l.size() - s.size(), s.size(), s) == 0; };
    if ((l.size() > 4 && ends(".ips")) || (l.size() > 7 && ends(".pchtxt"))) return true;
    return file.size() == 7 && file.substr(0, 6) == "subsdk" && file[6] >= '0' && file[6] <= '9';
}

bool HasCode(const std::filesystem::path& folder) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(folder / "sites.toml", ec)) return true;
    const auto exefs = folder / "exefs";
    if (!std::filesystem::is_directory(exefs, ec)) return false;
    for (std::filesystem::recursive_directory_iterator it(exefs, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const std::string rel = "exefs/" + std::filesystem::relative(it->path(), exefs, ec).generic_string();
        if (!ec && IsCodeFile(rel)) return true;
    }
    return false;
}

std::optional<std::string> SetOnText(std::string_view text, std::string_view id, bool on) {
    if (!Parse(text).ok) return std::nullopt;
    const auto top = Members(text, Top(text));
    const MemberAt* mods = Find(top, "mods");
    if (mods == nullptr) return std::nullopt;
    for (const Span& el : Elements(text, mods->value.at)) {
        const auto ms = Members(text, el.at);
        const MemberAt* idm = Find(ms, "id");
        if (idm == nullptr) continue;
        const auto v = CoopModJson::Parse(text.substr(idm->value.at, idm->value.end - idm->value.at));
        if (!v || v->kind != CoopModJson::Value::Kind::String || v->string != id) continue;
        std::string out(text);
        const char* word = on ? "true" : "false";
        if (const MemberAt* onm = Find(ms, "on")) {
            out.replace(onm->value.at, onm->value.end - onm->value.at, word);
        } else {
            out.insert(idm->value.end, std::string(", \"on\": ") + word);
        }
        return out;
    }
    return std::nullopt;
}

std::optional<std::string> AddEntryText(std::string_view text, const Entry& e) {
    if (!Parse(text).ok) return std::nullopt;
    std::string entry = "{ \"id\": " + Quote(e.id);
    if (!e.path.empty()) entry += ", \"path\": " + Quote(e.path);
    entry += std::string(", \"on\": ") + (e.on ? "true" : "false") + " }";
    const std::size_t top_at = Top(text);
    const auto top = Members(text, top_at);
    std::string out(text);
    if (const MemberAt* mods = Find(top, "mods")) {
        const auto els = Elements(text, mods->value.at);
        if (els.empty()) {
            out.insert(mods->value.at + 1, entry);
        } else {
            out.insert(els.back().end, ", " + entry);
        }
        return out;
    }
    // (no "mods": one added as the object's last member)
    const std::size_t close = SkipValue(text, top_at) - 1;   // the object's '}'
    out.insert(close, std::string(top.empty() ? "" : ", ") + "\"mods\": [" + entry + "]");
    return out;
}

List Read(const std::filesystem::path& profile) {
    std::ifstream in(profile / kFile, std::ios::binary);
    if (!in) {
        List none;
        none.ok = true;
        return none;
    }
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return Parse(text);
}

std::filesystem::path GameFile(const std::filesystem::path& profile) {
    if (profile.empty()) return {};
    std::ifstream in(profile / kFile, std::ios::binary);
    if (!in) return {};
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.size() >= kMaxText) return {};
    const auto v = CoopModJson::Parse(NoBom(text));
    if (!v || v->kind != CoopModJson::Value::Kind::Object) return {};
    const CoopModJson::Value* game = nullptr;
    for (const auto& m : v->object) {
        if (m.first == "game") game = &m.second;   // a key twice: the last counts (as CoopModJson::Get)
    }
    if (game == nullptr || game->kind != CoopModJson::Value::Kind::String || game->string.empty()) return {};
    const std::string& s = game->string;
    const std::filesystem::path p(std::u8string(s.begin(), s.end()));
    return p.is_absolute() ? p : profile / p;
}

namespace {
std::mutex g_boot_mutex;
std::optional<List> g_boot;
}  // namespace

void SetBoot(List list) {
    const std::lock_guard lock(g_boot_mutex);
    g_boot = std::move(list);
}

std::optional<List> Boot() {
    const std::lock_guard lock(g_boot_mutex);
    return g_boot;
}

namespace {
// trust.json ({"mods": [{"id": ..., "accepted": ..., "granted": ["exefs", ...]}]}): whether `id` was granted exefs.
bool ExefsGranted(const CoopModJson::Value& trust, std::string_view id) {
    const CoopModJson::Value* mods = trust.Get("mods");
    if (mods == nullptr || mods->kind != CoopModJson::Value::Kind::Array) return false;
    for (const auto& m : mods->array) {
        const auto mid = m.Text("id");
        if (!mid || *mid != id) continue;
        const CoopModJson::Value* granted = m.Get("granted");
        if (granted == nullptr || granted->kind != CoopModJson::Value::Kind::Array) return false;
        for (const auto& g : granted->array) {
            if (g.kind == CoopModJson::Value::Kind::String && g.string == "exefs") return true;
        }
        return false;
    }
    return false;
}
}  // namespace

std::string BuiltCodeList(const std::filesystem::path& profile, const List& list) {
    if (profile.empty() || !list.ok) return {};
    std::optional<CoopModJson::Value> trust;
    if (std::ifstream in(profile / "trust.json", std::ios::binary); in) {
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (text.size() < kMaxText) trust = CoopModJson::Parse(NoBom(text));
    }
    std::string out = "# Longshot 4: profile.json's mods that are on with code files; code = ExeFS accepted (trust.json)\n";
    for (const Entry& e : list.entries) {
        const std::string folder = Folder(e);
        if (!e.on || folder.empty()) continue;
        if (!HasCode(profile / "mods" / std::filesystem::path(std::u8string(folder.begin(), folder.end())))) continue;
        const bool granted = trust && ExefsGranted(*trust, e.id);
        out += folder + "\t-\t-\t" + (granted ? "code" : "other") + "\tLongshot 4: " +
               (granted ? "built in behind its switch, on" : "ExeFS not accepted in trust.json: off") + "\n";
    }
    return out;
}

std::filesystem::path SwitchFile(const std::filesystem::path& profile) {
    return profile / "squadala" / kSwitchFile;
}

std::vector<Switch> ParseSwitches(std::string_view text) {
    std::vector<Switch> out;
    std::size_t i = 0;
    while (i < text.size()) {
        std::size_t end = text.find('\n', i);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(i, end - i);
        i = end + 1;
        while (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        const std::size_t a = line.find('\t');
        const std::size_t b = a == std::string_view::npos ? a : line.find('\t', a + 1);
        if (b == std::string_view::npos) continue;   // (a comment or a line that is not one)
        const std::string_view word = line.substr(0, a);
        if (word != "on" && word != "off") continue;
        Switch s{std::string(line.substr(a + 1, b - a - 1)), std::string(line.substr(b + 1)), word == "on"};
        if (s.id.empty()) continue;
        out.erase(std::remove_if(out.begin(), out.end(), [&](const Switch& x) { return x.id == s.id; }), out.end());
        out.push_back(std::move(s));
    }
    return out;
}

std::string SwitchesText(const std::vector<Switch>& switches) {
    std::string s = "# Squadala: mods the game switched while no window could; the next start makes them\n";
    for (const Switch& x : switches) s += (x.on ? "on\t" : "off\t") + x.id + "\t" + x.path + "\n";
    return s;
}

std::vector<Switch> ReadSwitches(const std::filesystem::path& profile) {
    std::ifstream in(SwitchFile(profile), std::ios::binary);
    if (!in) return {};
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return ParseSwitches(text);
}

namespace {

bool WriteSwitches(const std::filesystem::path& profile, const std::vector<Switch>& all, std::string* error) {
    const std::filesystem::path file = SwitchFile(profile);
    std::error_code ec;
    if (all.empty()) {
        std::filesystem::remove(file, ec);
        if (ec) {
            if (error != nullptr) *error = "could not remove " + file.generic_string() + " (" + ec.message() + ")";
            return false;
        }
        return true;
    }
    std::filesystem::create_directories(file.parent_path(), ec);
    std::filesystem::path tmp = file;
    tmp += ".new";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << SwitchesText(all);
        out.flush();
        if (!out) {
            if (error != nullptr) *error = "could not write " + tmp.generic_string();
            return false;
        }
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec) {
        if (error != nullptr) *error = "could not write " + file.generic_string() + " (" + ec.message() + ")";
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

}  // namespace

bool AskAtStart(const std::filesystem::path& profile, const Switch& s, std::string* error) {
    std::vector<Switch> all = ReadSwitches(profile);
    all.erase(std::remove_if(all.begin(), all.end(), [&](const Switch& x) { return x.id == s.id; }), all.end());
    all.push_back(s);
    return WriteSwitches(profile, all, error);
}

bool ForgetAtStart(const std::filesystem::path& profile, const std::vector<std::string>& ids, std::string* error) {
    std::vector<Switch> all = ReadSwitches(profile);
    const std::size_t before = all.size();
    all.erase(std::remove_if(all.begin(), all.end(),
                             [&](const Switch& x) { return std::find(ids.begin(), ids.end(), x.id) != ids.end(); }),
              all.end());
    if (all.size() == before) return true;
    return WriteSwitches(profile, all, error);
}

bool PackPresent(const std::filesystem::path& game_dir) {
    std::error_code ec;
    return std::filesystem::is_regular_file(PackDir(game_dir) / "coop_puppet.json", ec);
}

bool PackWaiting(const std::filesystem::path& game_dir) {
    std::error_code ec;
    return std::filesystem::is_regular_file(PackDir(game_dir).parent_path() / "_coop-puppet.new" / "coop_puppet.json", ec);
}

namespace {
// The kit's why from the variable 'name': one line, at most 240 characters (then "..."), or "".
std::string EnvWhy(const char* name) {
    std::string why;
    if (const char* w = std::getenv(name); w != nullptr) {
        why = w;
    }
    for (char& c : why) {
        if (c == '\n' || c == '\r') c = ' ';
    }
    if (why.size() > 240) {
        why.resize(240);
        why += "...";
    }
    return why;
}
}  // namespace

std::string PackKeptWhy() {
    const std::string why = EnvWhy(kPackKeptWhyEnv);
    return why.empty() ? std::string("the kit's start said nothing of the pack (started without the kit's launcher, or by an older kit?)")
                       : "the kit's start said: " + why;
}

std::string PackMissingLine(const std::filesystem::path& game_dir) {
    if (PackPresent(game_dir)) {
        return {};
    }
    const std::filesystem::path pack = PackDir(game_dir);
    const bool v4 = !ProfileFromEnv().empty();
    std::error_code ec;
    const bool folder = std::filesystem::is_directory(pack, ec);
    const bool waiting = PackWaiting(game_dir);
    const std::string why = EnvWhy(kPackWhyEnv);
    std::string line = "coop: look: no puppet pack at ";
    line += v4 ? "<profile>/mods/coop-puppet (Longshot 4)" : "<game>/mods/contents/0400486024DEC000/coop-puppet (Longshot 3)";
    line += folder ? ": the folder is there without its coop_puppet.json (a make cut off or a pack half put in)"
                   : ": no such folder";
    if (waiting) {
        line += "; a whole new pack waits in _coop-puppet.new (made while a game ran: the next start puts it in)";
    }
    line += why.empty() ? std::string("; the kit's start said nothing of it (started without the kit's launcher?)")
                        : "; the kit's start said: " + why;
    line += ". The other players show as names only and your own Link keeps the game's tunic colour; start Squadala "
            "again with no game running (it makes the pack)";
    return line;
}

}  // namespace CoopProfileMods
