// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_title_menu.h"

#include "coop_difficulty.h"

#include "coop_steam_link.h"   // (IsSteamCode: a Steam code is never a name to look up)
#include "hos_coop_host.h"
#include "coop/net/client.hpp"
#include "coop/net/link_end.hpp"
#include "coop/protocol/ini_text.hpp"
#include "coop/protocol/join_password.hpp"
#include "options.hpp"   // (coop::server::host_password_problem)
#include "session.hpp"   // (coop::server::is_same_network: the server's own rule for a line without the password)

#include <algorithm>
#include <cctype>
#include <tuple>
#include <utility>

namespace CoopTitleMenu {

std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
        s.remove_suffix(1);
    }
    return s;
}

// Code points in UTF-8 text (a stray continuation byte counts as one).
std::size_t CodePoints(std::string_view s) {
    std::size_t n = 0;
    for (const char ch : s) {
        if ((static_cast<unsigned char>(ch) & 0xC0) != 0x80) {
            ++n;
        }
    }
    return n;
}

void PopCodePoint(std::string& s) {
    while (!s.empty()) {
        const unsigned char c = static_cast<unsigned char>(s.back());
        s.pop_back();
        if ((c & 0xC0) != 0x80) {
            break;
        }
    }
}

std::string Utf8(std::uint32_t cp) {
    std::string out;
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        if (cp >= 0xD800 && cp <= 0xDFFF) {
            return {};
        }
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp <= 0x10FFFF) {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    return out;
}

std::string OneLine(std::string_view text) {
    std::string out;
    for (const char c : text) {
        out += (c == '\r' || c == '\n' || c == '\t') ? ' ' : c;
    }
    return std::string(Trim(out));
}

namespace {

// The file's lines without their ends, and whether it uses CRLF.
std::vector<std::string> Lines(std::string_view text, bool& crlf) {
    // (a hand-saved file: a UTF-8 mark dropped, UTF-16 read as UTF-8, so line 1's key is found and written once, and
    // the text written back is UTF-8 without a mark; fix-coop-ini-bom-0152)
    const std::string decoded = coop::protocol::ini_text(text);
    text = decoded;
    crlf = text.find("\r\n") != std::string_view::npos;
    std::vector<std::string> out;
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view line = text.substr(at, end - at);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        out.emplace_back(line);
        at = end + 1;
    }
    return out;
}

std::string Join(const std::vector<std::string>& lines, bool crlf) {
    std::string out;
    for (const auto& l : lines) {
        out += l;
        out += crlf ? "\r\n" : "\n";
    }
    return out;
}

// "key = value" (or "key=value") without a comment mark: the value's start.
std::optional<std::string_view> ActiveValue(std::string_view line, std::string_view key) {
    const std::string_view t = Trim(line);
    if (t.size() <= key.size() || t.substr(0, key.size()) != key) {
        return std::nullopt;
    }
    const std::string_view rest = Trim(t.substr(key.size()));
    if (rest.empty() || rest.front() != '=') {
        return std::nullopt;
    }
    return Trim(rest.substr(1));
}

// "# key = ..." or "; key=...": a commented-out line of `key`.
bool CommentedKey(std::string_view line, std::string_view key) {
    std::string_view t = Trim(line);
    if (t.empty() || (t.front() != '#' && t.front() != ';')) {
        return false;
    }
    while (!t.empty() && (t.front() == '#' || t.front() == ';')) {
        t.remove_prefix(1);
    }
    return ActiveValue(t, key).has_value() || (Trim(t).size() == key.size() + 1 && Trim(t).substr(0, key.size()) == key &&
                                               Trim(t).back() == '=');
}

std::string Line(std::string_view key, std::string_view value, bool spaced) {
    std::string l(key);
    l += spaced ? " = " : "=";
    l += value;
    return l;
}

bool Off(const std::optional<std::string>& v) {
    if (!v) {
        return false;
    }
    std::string s = *v;
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s == "0" || s == "no" || s == "off" || s == "false";
}

bool On(const std::optional<std::string>& v) {
    if (!v || v->empty()) {
        return false;
    }
    return !Off(v);
}

}  // namespace

std::optional<std::string> IniGet(std::string_view text, std::string_view key) {
    bool crlf = false;
    std::optional<std::string> found;
    for (const auto& line : Lines(text, crlf)) {
        if (const auto v = ActiveValue(line, key)) {
            std::string_view value = *v;
            // a comment after the value: "blue  # mine"
            for (std::size_t i = 1; i < value.size(); ++i) {
                if ((value[i] == '#' || value[i] == ';') && (value[i - 1] == ' ' || value[i - 1] == '\t')) {
                    value = Trim(value.substr(0, i));
                    break;
                }
            }
            found = std::string(value);
        }
    }
    return found;
}

std::string IniSet(std::string_view text, std::string_view key, std::string_view value, bool spaced) {
    bool crlf = false;
    auto lines = Lines(text, crlf);
    bool done = false;
    for (auto& line : lines) {
        if (ActiveValue(line, key)) {
            line = done ? "# " + line : Line(key, value, spaced);
            done = true;
        }
    }
    if (!done) {
        for (auto& line : lines) {
            if (CommentedKey(line, key)) {
                line = Line(key, value, spaced);
                done = true;
                break;
            }
        }
    }
    if (!done) {
        lines.push_back(Line(key, value, spaced));
    }
    return Join(lines, crlf || text.empty());   // (a new file: Windows line ends, as the kit's)
}

std::string IniUnset(std::string_view text, std::string_view key) {
    bool crlf = false;
    auto lines = Lines(text, crlf);
    bool changed = false;
    for (auto& line : lines) {
        if (ActiveValue(line, key)) {
            line = "# " + line;
            changed = true;
        }
    }
    return changed ? Join(lines, crlf) : std::string(text);
}

namespace {
// The key of a "key = value" line without a comment mark, else nothing.
std::optional<std::string> ActiveKey(std::string_view line) {
    const std::string_view t = Trim(line);
    if (t.empty() || t.front() == '#' || t.front() == ';') {
        return std::nullopt;
    }
    const std::size_t eq = t.find('=');
    if (eq == std::string_view::npos || eq == 0) {
        return std::nullopt;
    }
    return std::string(Trim(t.substr(0, eq)));
}

// The player's keys set (or commented) in `text`, each once.
void PlayerKeysIn(std::string_view text, std::vector<std::string>& keys) {
    bool crlf = false;
    for (const auto& line : Lines(text, crlf)) {
        std::string_view t = Trim(line);
        while (!t.empty() && (t.front() == '#' || t.front() == ';')) {
            t.remove_prefix(1);
        }
        if (const auto k = ActiveKey(t); k && PlayerKey(*k) && std::find(keys.begin(), keys.end(), *k) == keys.end()) {
            keys.push_back(*k);
        }
    }
    for (const char* k : {"LICHII_COOP_PAD", "LICHII_COOP_KEYBOARD", "color"}) {
        if (std::find(keys.begin(), keys.end(), k) == keys.end()) {
            keys.emplace_back(k);
        }
    }
}

// `text` without any line of `key`, set or commented.
std::string DropKey(std::string_view text, std::string_view key) {
    bool crlf = false;
    std::vector<std::string> kept;
    bool changed = false;
    for (auto& line : Lines(text, crlf)) {
        std::string_view t = Trim(line);
        while (!t.empty() && (t.front() == '#' || t.front() == ';')) {
            t.remove_prefix(1);
        }
        if (const auto k = ActiveKey(t); k && *k == key) {
            changed = true;
            continue;
        }
        kept.push_back(line);
    }
    return changed ? Join(kept, crlf) : std::string(text);
}

bool Spaced(std::string_view key) {
    return key.rfind("LICHII_COOP_", 0) != 0;   // (the kit writes its LICHII_COOP_* switches as KEY=value)
}
}  // namespace

bool PlayerKey(std::string_view key) {
    // (LICHII_COOP_AIM_STICK goes with the controller: one game's one-stick pad never changes the other games' sticks)
    return key == "LICHII_COOP_PAD" || key == "LICHII_COOP_KEYBOARD" || key == "LICHII_COOP_AIM_STICK" || key == "LICHII_COOP_DPAD" ||
           key == "color" ||
           key.rfind("look_", 0) == 0;
}

namespace {
// The view keys and what no line (or an empty one) means: Options::Read's defaults.
struct ViewDefault {
    const char* key;
    const char* value;
};
constexpr ViewDefault kViewKeys[] = {
    {"LICHII_COOP_HUD", "1"},          {"LICHII_COOP_CHAT_KEY", "T"}, {"LICHII_COOP_SHOW_PLAYERS", "0"},
    {"LICHII_COOP_MAP", "1"},          {"LICHII_COOP_MAP_NAMES", "1"},    {"LICHII_COOP_OTHERS_MODELS", "1"},
    {"LICHII_COOP_NAME_TAGS", "1"},    {"LICHII_COOP_CHAT_BACKGROUND", "0"},
};

// The value `text` gives a view key: its line's, else the default.
std::string ViewValue(std::string_view text, const ViewDefault& v) {
    const auto got = IniGet(text, v.key);
    return got && !Trim(*got).empty() ? std::string(Trim(*got)) : std::string(v.value);
}
}  // namespace

bool ViewKey(std::string_view key) {
    for (const auto& v : kViewKeys) {
        if (key == v.key) return true;
    }
    return false;
}

std::string WithPlayerOptions(std::string_view kit, std::string_view player) {
    std::vector<std::string> keys;
    PlayerKeysIn(kit, keys);
    PlayerKeysIn(player, keys);
    std::string out(kit);
    for (const auto& k : keys) {
        const auto mine = IniGet(player, k);
        out = mine ? IniSet(out, k, *mine, Spaced(k)) : IniUnset(out, k);
    }
    for (const auto& v : kViewKeys) {   // (own, else the kit's: no line of the player's leaves the kit's as it is)
        if (const auto mine = IniGet(player, v.key)) {
            out = IniSet(out, v.key, *mine, Spaced(v.key));
        }
    }
    return out;
}

void SplitPlayerOptions(std::string_view merged, std::string& kit, std::string& player) {
    std::vector<std::string> keys;
    PlayerKeysIn(merged, keys);
    PlayerKeysIn(kit, keys);
    const std::string kit_before = kit;
    const std::string player_before = player;
    std::string out(merged);
    std::string own =
        "# This player's own co-op settings (controller, keyboard, look, view) on a PC where several games share one kit.\r\n"
        "# Everything else is in the kit's coop-options.ini. Written by the game.\r\n";
    for (const auto& k : keys) {
        if (const auto mine = IniGet(merged, k)) {
            own += Line(k, *mine, Spaced(k)) + "\r\n";
        }
        // (the kit's own line for it stays as it was; one the kit never had, set or commented, goes: WithPlayerOptions put it in)
        const auto theirs = IniGet(kit_before, k);
        const bool kit_had = DropKey(kit_before, k) != kit_before;
        out = theirs ? IniSet(out, k, *theirs, Spaced(k)) : kit_had ? IniUnset(out, k) : DropKey(out, k);
    }
    for (const auto& v : kViewKeys) {
        // this game's own once it has a line or now differs from the kit; the kit keeps its own line for the other games
        const std::string now = ViewValue(merged, v);
        if (IniGet(player_before, v.key) || now != ViewValue(kit_before, v)) {
            own += Line(v.key, now, Spaced(v.key)) + "\r\n";
        }
        const auto theirs = IniGet(kit_before, v.key);
        const bool kit_had = DropKey(kit_before, v.key) != kit_before;
        out = theirs ? IniSet(out, v.key, *theirs, Spaced(v.key)) : kit_had ? IniUnset(out, v.key) : DropKey(out, v.key);
    }
    kit = out;
    player = own;
}

const std::vector<std::string>& Colours() {
    // The ten tunic colours (lichii/hook/coop_colors.cpp kTunics), after "" (the player number's).
    static const std::vector<std::string> list = {"",     "red",   "orange", "yellow", "green", "cyan",
                                                  "blue", "purple", "pink",  "white",  "black"};
    return list;
}

const std::vector<std::string>& ChatKeys() {
    static const std::vector<std::string> list = {"T", "Y", "U", "C", "F2", "F3", "F4", "off"};
    return list;
}

bool NameOk(std::string_view name) {
    const std::string_view t = Trim(name);
    if (t.empty() || CodePoints(t) > kMaxNameChars) {
        return false;
    }
    return std::none_of(t.begin(), t.end(), [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u < 0x20 || u == 0x7F;
    });
}

bool PasswordOk(std::string_view password) {
    if (password.empty() || password.size() > kMaxPasswordBytes) {
        return false;
    }
    return std::none_of(password.begin(), password.end(), [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u <= 0x20 || u == 0x7F;
    });
}

std::string Options::RandomRoomName(std::uint64_t seed) {
    static constexpr const char* kWords[] = {"forest", "lake",  "field", "river",  "valley", "meadow",
                                             "canyon", "grove", "cliff", "marsh",  "harbor", "summit"};
    std::uint64_t x = seed * 0x9E3779B97F4A7C15ull + 0xD1B54A32D192ED03ull;   // (splitmix64)
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    x ^= x >> 31;
    const char* word = kWords[x % (sizeof kWords / sizeof kWords[0])];
    const unsigned digits = static_cast<unsigned>((x >> 16) % 9000) + 1000;
    return std::string(word) + "-" + std::to_string(digits);
}

namespace {

std::string LowerWord(std::string v) {
    std::transform(v.begin(), v.end(), v.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return v;
}

// The words as local-coop.ps1 reads them (Get-KitLocalPlan).
std::string LocalLayoutWord(const std::optional<std::string>& v) {
    const std::string w = LowerWord(v.value_or(std::string()));
    for (const char* known : {"auto", "monitors", "side", "stacked", "quarters", "tile", "free"}) {
        if (w == known) return w;
    }
    return {};
}

std::string LocalFitWord(const std::optional<std::string>& v) {
    const std::string w = LowerWord(v.value_or(std::string()));
    if (w == "16:9" || w == "16x9" || w == "169") return "16:9";
    return w == "fill" ? w : std::string();
}

}  // namespace

Options WithAccessNow(Options page, std::string_view options_ini) {
    // (the keys in any case, "Server_Allow" too, as the start scripts read them; the values are numbers)
    const std::string text = LowerWord(std::string(options_ini));
    page.server_allow = Trim(IniGet(text, "server_allow").value_or(""));
    page.server_bind = Trim(IniGet(text, "server_bind").value_or(""));
    return page;
}

Options Options::Read(std::string_view coop_ini, std::string_view options_ini, bool longshot4) {
    Options o;
    if (const auto v = IniGet(coop_ini, "name"); v && NameOk(*v)) {
        o.name = std::string(Trim(*v));
    }
    if (const auto v = IniGet(options_ini, "color"); v && !v->empty()) {
        // A tunic name (any case) shows as that row value; any other colour the game reads (gray, brown, #F82,
        // 0xFF8020, #FF8020FF, rgb(...): CoopColors::Parse) is kept as the player wrote it, never dropped.
        o.colour_in_file = *v;
        std::string c = *v;
        std::transform(c.begin(), c.end(), c.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        const auto& list = Colours();
        o.colour = std::find(list.begin(), list.end(), c) != list.end() ? c : *v;
        if (o.colour == c && c != *v) {
            o.colour_in_file = c;   // ("Orange": the same colour; written only if the row changes it)
        }
    }
    o.tunics = !Off(IniGet(options_ini, "LICHII_COOP_TUNICS"));
    o.hud = !Off(IniGet(options_ini, "LICHII_COOP_HUD"));
    if (const auto v = IniGet(options_ini, "LICHII_COOP_CHAT_KEY"); v && !v->empty()) {
        std::string k = *v;
        std::transform(k.begin(), k.end(), k.begin(), [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
        if (k == "OFF") {
            k = "off";
        }
        const auto& list = ChatKeys();
        o.chat_key = std::find(list.begin(), list.end(), k) != list.end() ? k : "T";
    }
    o.show_players = On(IniGet(options_ini, "LICHII_COOP_SHOW_PLAYERS"));
    // Row 309: PvP is on by default (no pvp line: on, as the kit's Read-KitServerAccess); a line says on or off.
    const auto pvp_line = IniGet(options_ini, "pvp");
    o.pvp = !pvp_line || On(pvp_line);
    o.enhance = !Off(IniGet(options_ini, "enhance"));
    o.party_wait = !Off(IniGet(options_ini, "party_wait"));   // (on unless turned off: owner 2026-11-29)
    o.approve_joins = On(IniGet(options_ini, "approve_joins"));
    o.public_approve_joins = !Off(IniGet(options_ini, "public_approve_joins"));
    o.ask_new_players = !Off(IniGet(options_ini, "ask_new_players"));
    o.local_layout = LocalLayoutWord(IniGet(options_ini, "local_layout"));
    o.local_fit = LocalFitWord(IniGet(options_ini, "local_fit"));
    o.local_split = !longshot4 && LowerWord(IniGet(options_ini, "local_split").value_or(std::string())) == "on";
    o.gold_own = IniGet(options_ini, "gold_skulltulas").value_or("") == "own";
    o.race = On(IniGet(options_ini, "race"));
    o.trial_feats_all = LowerWord(IniGet(options_ini, "trial_feat_rewards").value_or(std::string())) == "all";
    o.floor_switches = IniGet(options_ini, "floor_switches").value_or("") != "off";
    o.group_save_offer = !Off(IniGet(options_ini, "group_save_offer"));   // (on unless turned off: phase 4)
    o.pickups_shared = IniGet(options_ini, "pickups").value_or("") == "shared";
    o.pause_world = !Off(IniGet(options_ini, "pause_world"));   // (on unless turned off: owner 2026-11-29)
    o.trial_arena = IniGet(options_ini, "trial_arena").value_or("");   // (design-rogue-core 3; "": BarinadeStage)
    o.trial_kit = IniGet(options_ini, "trial_kit").value_or("");       // (design-trial-hero-kits-0153; "": Starter kit)
    if (const auto shrines = IniGet(options_ini, "trial_shrines"); shrines && !shrines->empty()) {
        o.trial_shrines = On(shrines);
    }
    {   // Heroes vs Villains: the same keys and values as the host's MOD_SETTINGS (coop/protocol/heroes_villains.hpp)
        std::vector<coop::protocol::ModSetting> hv;
        for (const auto& e : coop::protocol::hv_setting_entries(coop::protocol::HvSettings{.hero_respawns = 0})) {
            if (auto v = IniGet(options_ini, e.key)) hv.push_back({e.mod_id, e.key, *v});
        }
        o.hv = coop::protocol::hv_settings_of(hv);
    }
    // The password on this network (row 251, dauro 2026-11-22: LAN joins need none): not needed unless the kit's
    // documented line says so (same_network_password = on, as Host.bat reads it) or an older build's line was
    // hand-set to off (same_network_open = off). The host still lets only a private source address in that way.
    o.same_network_open = !On(IniGet(options_ini, "same_network_password")) && !Off(IniGet(options_ini, "same_network_open"));
    o.auto_rejoin = On(IniGet(options_ini, "auto_rejoin"));
    o.match_host_mods = !Off(IniGet(options_ini, "match_host_mods"));
    if (const std::string pct = IniGet(options_ini, "damage_taken").value_or("");
        !pct.empty() && pct.size() <= 4 && pct.find_first_not_of("0123456789") == std::string::npos) {
        o.damage_taken = CoopDifficulty::DamageTakenStep(std::stoi(pct));
    }
    o.reconnect = !Off(IniGet(options_ini, "reconnect"));   // (on unless turned off: defaults-0130)
    o.original_game = On(IniGet(options_ini, "original_game"));
    o.list_room = On(IniGet(options_ini, "list_room"));
    o.public_game = On(IniGet(options_ini, "public_game"));
    o.friends_only = On(IniGet(options_ini, "friends_only"));   // (design-lobby-sections-0144 phase 2: unset = off)
    {   // (steam-opt-in-0151: no line or an empty one, not asked)
        const auto v = IniGet(options_ini, "LICHII_COOP_STEAM");
        o.steam = !v || Trim(*v).empty() ? 0 : Off(std::string(Trim(*v))) ? 2 : 1;
    }
    o.upnp = !Off(IniGet(options_ini, "upnp"));
    o = WithAccessNow(std::move(o), options_ini);
    if (const auto v = IniGet(options_ini, "server_password"); v && PasswordOk(*v)) {
        o.password = *v;
    }
    o.debug_panel = On(IniGet(options_ini, "LICHII_COOP_DEBUG_PANEL"));
    o.cheats = On(IniGet(options_ini, "LICHII_COOP_CHEATS"));
    {
        const auto v = IniGet(options_ini, "LICHII_COOP_VOICE");
        o.voice = On(v);   // off by default (row 401, OWNER 2026-12-02 "mic should stay off for default"): only an on line
                           // (open, ptt, an older on/1/yes) turns it on; no line, an empty one or off: off
        std::string m(Trim(v.value_or("")));
        std::transform(m.begin(), m.end(), m.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        // push to talk only when the line turns voice on and is not open (an older on, 1, yes: as it meant);
        // open: open mic (the microphone opens only in a co-op session, coop_voice.cpp); no line or off: off
        o.voice_ptt = o.voice && !m.empty() && m != "open" && m != "open-mic";
        const std::string k(Trim(IniGet(options_ini, "LICHII_COOP_VOICE_KEY").value_or("")));
        if (k.size() == 1 && std::isalnum(static_cast<unsigned char>(k[0]))) {
            o.voice_key = std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(k[0]))));
        } else if (!k.empty()) {
            o.voice_key = "your key";   // (a key code: coop_voice's SettingsFrom reads it)
        }
        // (the whole line, as the launcher hands it over: a device's name may hold " #" or " ;", no comment here)
        for (const auto& [k, v] : KitVariables(options_ini)) {
            if (k == "LICHII_COOP_VOICE_MIC") {
                o.voice_mic = v;
            }
        }
    }
    o.map_players = !Off(IniGet(options_ini, "LICHII_COOP_MAP"));
    {
        const auto come_back = IniGet(options_ini, "LICHII_COOP_COME_BACK");
        o.come_back = !Off(come_back);
        o.come_back_start = come_back == std::optional<std::string>("start");
    }
    o.map_names = !Off(IniGet(options_ini, "LICHII_COOP_MAP_NAMES"));
    o.name_tags = !Off(IniGet(options_ini, "LICHII_COOP_NAME_TAGS"));   // (on unless 0: player-markers-toggle-0144)
    o.aim_stick = CoopAimStick::FromKey(IniGet(options_ini, "LICHII_COOP_AIM_STICK").value_or(""));   // (all off: no line)
    o.dpad = CoopDpadSlots::Read(IniGet(options_ini, "LICHII_COOP_DPAD").value_or(""));   // (as the game has it: no line)
    o.others_models = !Off(IniGet(options_ini, "LICHII_COOP_OTHERS_MODELS"));   // (on unless 0: design-custom-models-0145)
    o.enemy_hearts = On(IniGet(options_ini, "LICHII_COOP_ENEMY_HEARTS"));   // (off unless on: design-enemy-health-display)
    o.party_bar = On(IniGet(options_ini, "LICHII_COOP_PARTY_BAR"));   // (hearts unless on)
    o.chat_background = On(IniGet(options_ini, "LICHII_COOP_CHAT_BACKGROUND"));   // (off unless on)
    // The relay lines Host.bat reads too (coop-options.ini, "Advanced: relay"): the Multiplayer tab's Host uses them
    // the same way. Read only: the menu writes none of them.
    o.relay = std::string(Trim(IniGet(options_ini, "relay").value_or(kDefaultRelay)));
    if (o.relay.empty()) o.relay = kDefaultRelay;   // (an empty line: the built-in one, which is never removed)
    o.relay_key = std::string(Trim(IniGet(options_ini, "relay_key").value_or("")));
    o.relay_room = std::string(Trim(IniGet(options_ini, "relay_room").value_or("")));
    o.list_name = std::string(Trim(IniGet(options_ini, "list_name").value_or("")));
    if (const auto v = IniGet(options_ini, "max_players"); v && !v->empty() && v->size() <= 2 &&
        std::all_of(v->begin(), v->end(), [](char c) { return c >= '0' && c <= '9'; })) {
        o.max_players = std::clamp(std::stoi(*v), kMinPlayers, kMaxPlayers);
    }
    if (const auto v = IniGet(options_ini, "server_port")) {
        if (const auto p = ParsePort(*v)) {
            o.host_port = *p;
        }
    } else if (const auto v = IniGet(coop_ini, "host_port")) {
        if (const auto p = ParsePort(*v)) {
            o.host_port = *p;
        }
    }
    return o;
}

bool RoomNameOk(std::string_view room) {
    if (room.empty()) return true;
    if (room.size() < 3 || room.size() > 24) return false;
    return std::all_of(room.begin(), room.end(), [](unsigned char c) {
        return std::isalnum(c) != 0 || c == '-' || c == '_';
    });
}

static std::string LowerRoom(std::string_view room) {
    std::string out(Trim(room));
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

static bool KeepableOk(std::string_view password) {
    return PasswordOk(password) && coop::server::host_password_problem(password) == nullptr &&
           !coop::protocol::is_public_join_password(password);
}

std::string PasswordRoom(const Options& o, bool friends_only) {
    if (friends_only || o.public_game || !o.password.empty() || o.relay.empty() || o.relay_room.empty() ||
        !RoomNameOk(o.relay_room)) {
        return {};
    }
    return LowerRoom(o.relay_room);
}

std::string KeptPassword(std::string_view options_ini, std::string_view room) {
    if (Trim(room).empty() || LowerRoom(IniGet(options_ini, "kept_password_room").value_or("")) != LowerRoom(room)) {
        return {};
    }
    std::string kept(Trim(IniGet(options_ini, "kept_password").value_or("")));
    return KeepableOk(kept) ? kept : std::string();
}

std::string KeepPassword(std::string_view options_ini, std::string_view room, std::string_view password) {
    if (Trim(room).empty() || !KeepableOk(password)) return std::string(options_ini);
    return IniSet(IniSet(options_ini, "kept_password", password, true), "kept_password_room", LowerRoom(room), true);
}

bool RelayOk(std::string_view relay) {
    if (relay.empty()) return true;
    if (relay.size() > 128) return false;
    // host[:port], as the server reads it (server/relay_link.cpp parse_relay_address): a host of letters, digits, '.'
    // and '-', then a port from 1 to 65535 when one is given.
    std::string_view host = relay;
    if (const auto colon = relay.rfind(':'); colon != std::string_view::npos) {
        const std::string_view port = relay.substr(colon + 1);
        if (port != Trim(port) || !ParsePort(port)) return false;
        host = relay.substr(0, colon);
    }
    return !host.empty() && std::all_of(host.begin(), host.end(), [](unsigned char c) {
        return std::isalnum(c) != 0 || c == '.' || c == '-';
    });
}

void Options::Write(std::string& coop_ini, std::string& options_ini) const {
    coop_ini = IniSet(coop_ini, "name", Trim(name), true);
    std::string o = options_ini;
    if (colour != colour_in_file) {   // (unchanged: the line stays exactly as the player wrote it)
        o = colour.empty() ? IniUnset(o, "color") : IniSet(o, "color", colour, true);
    }
    o = tunics ? IniUnset(o, "LICHII_COOP_TUNICS") : IniSet(o, "LICHII_COOP_TUNICS", "0", false);
    o = hud ? IniUnset(o, "LICHII_COOP_HUD") : IniSet(o, "LICHII_COOP_HUD", "0", false);
    o = chat_key == "T" ? IniUnset(o, "LICHII_COOP_CHAT_KEY") : IniSet(o, "LICHII_COOP_CHAT_KEY", chat_key, false);
    o = show_players ? IniSet(o, "LICHII_COOP_SHOW_PLAYERS", "1", false) : IniUnset(o, "LICHII_COOP_SHOW_PLAYERS");
    o = IniSet(o, "pvp", pvp ? "on" : "off", true);
    // (Local co-op's rows: written once a row changed them; else the line stays as the player wrote it. Only from this
    // menu's own change: WriteChanges)
    if (!local_layout.empty() && LocalLayoutWord(IniGet(o, "local_layout")) != local_layout) {
        o = IniSet(o, "local_layout", local_layout, true);
    }
    if (!local_fit.empty() && LocalFitWord(IniGet(o, "local_fit")) != local_fit) {
        o = IniSet(o, "local_fit", local_fit, true);
    }
    o = enhance ? IniUnset(o, "enhance") : IniSet(o, "enhance", "off", true);   // (on, the default: no line)
    o = party_wait ? IniUnset(o, "party_wait") : IniSet(o, "party_wait", "off", true);   // (on, the default: no line)
    if (On(IniGet(o, "approve_joins")) != approve_joins) {   // (Co-op settings' Approve joins; unchanged: as written)
        o = approve_joins ? IniSet(o, "approve_joins", "on", true) : IniUnset(o, "approve_joins");
    }
    o = public_approve_joins ? IniUnset(o, "public_approve_joins") : IniSet(o, "public_approve_joins", "off", true);
    o = ask_new_players ? IniUnset(o, "ask_new_players") : IniSet(o, "ask_new_players", "off", true);
    o = gold_own ? IniSet(o, "gold_skulltulas", "own", true) : IniUnset(o, "gold_skulltulas");
    o = race ? IniSet(o, "race", "on", true) : IniUnset(o, "race");
    o = trial_feats_all ? IniSet(o, "trial_feat_rewards", "all", true) : IniUnset(o, "trial_feat_rewards");
    // (design-rogue-field-arena F1: the menu's Arena row; the first arena, BarinadeStage: no line)
    o = trial_arena.empty() ? IniUnset(o, "trial_arena") : IniSet(o, "trial_arena", trial_arena, true);
    o = trial_kit.empty() ? IniUnset(o, "trial_kit") : IniSet(o, "trial_kit", trial_kit, true);
    o = trial_shrines == kTrialShrinesByDefault ? IniUnset(o, "trial_shrines")
                                                : IniSet(o, "trial_shrines", trial_shrines ? "on" : "off", true);
    o = floor_switches ? IniUnset(o, "floor_switches") : IniSet(o, "floor_switches", "off", true);
    o = pickups_shared ? IniSet(o, "pickups", "shared", true) : IniUnset(o, "pickups");   // (not shared: no line)
    o = pause_world ? IniUnset(o, "pause_world") : IniSet(o, "pause_world", "off", true);   // (on, the default: no line)
    {   // Heroes vs Villains: a line for each value that is not the default
        const auto defaults = coop::protocol::hv_setting_entries(coop::protocol::HvSettings{});
        const auto mine = coop::protocol::hv_setting_entries(hv);
        for (const auto& e : coop::protocol::hv_setting_entries(coop::protocol::HvSettings{.hero_respawns = 0})) {
            const auto find = [&](const auto& list) -> const coop::protocol::ModSetting* {
                for (const auto& s : list) if (s.key == e.key) return &s;
                return nullptr;
            };
            const auto* now = find(mine);
            const auto* usual = find(defaults);
            o = now && !(usual && usual->value == now->value) ? IniSet(o, now->key, now->value, true) : IniUnset(o, e.key);
        }
    }
    o = auto_rejoin ? IniSet(o, "auto_rejoin", "on", true) : IniUnset(o, "auto_rejoin");
    o = match_host_mods ? IniUnset(o, "match_host_mods") : IniSet(o, "match_host_mods", "off", true);
    o = damage_taken == 100 ? IniUnset(o, "damage_taken") : IniSet(o, "damage_taken", std::to_string(damage_taken), true);
    o = original_game ? IniSet(o, "original_game", "on", true) : IniUnset(o, "original_game");
    // (one line for it, the kit's own: same_network_password = on while this network needs the password; the older
    // same_network_open line goes)
    o = same_network_open ? IniUnset(o, "same_network_password") : IniSet(o, "same_network_password", "on", true);
    o = IniUnset(o, "same_network_open");
    o = list_room ? IniSet(o, "list_room", "on", true) : IniUnset(o, "list_room");
    o = public_game ? IniSet(o, "public_game", "on", true) : IniUnset(o, "public_game");
    o = friends_only ? IniSet(o, "friends_only", "on", true) : IniUnset(o, "friends_only");
    if (steam != 0) o = IniSet(o, "LICHII_COOP_STEAM", steam == 1 ? "on" : "off", true);   // (not asked: no line)
    // (the relay: the kit's default needs no line; a room name, or none)
    // A line whose value did not change is kept as the player wrote it (its spacing and a comment after it).
    if (std::string(Trim(IniGet(o, "relay").value_or(kDefaultRelay))) != relay) {
        o = relay == kDefaultRelay ? IniUnset(o, "relay") : IniSet(o, "relay", relay, true);
    }
    if (std::string(Trim(IniGet(o, "relay_room").value_or(""))) != relay_room) {
        o = relay_room.empty() ? IniUnset(o, "relay_room") : IniSet(o, "relay_room", relay_room, true);
    }
    o = upnp ? IniUnset(o, "upnp") : IniSet(o, "upnp", "no", true);
    o = password.empty() ? IniUnset(o, "server_password") : IniSet(o, "server_password", password, true);
    o = debug_panel ? IniSet(o, "LICHII_COOP_DEBUG_PANEL", "1", false) : IniUnset(o, "LICHII_COOP_DEBUG_PANEL");
    o = cheats ? IniSet(o, "LICHII_COOP_CHEATS", "1", false) : IniUnset(o, "LICHII_COOP_CHEATS");
    // (voice-mode: open = on with open mic, ptt = push to talk, off = off; no line = off, the default since row 401)
    o = voice ? IniSet(o, "LICHII_COOP_VOICE", VoiceMode(), false) : IniSet(o, "LICHII_COOP_VOICE", "off", false);
    // (kept while voice is off too: turning it on again uses the same microphone)
    o = voice_mic.empty() ? IniUnset(o, "LICHII_COOP_VOICE_MIC") : IniSet(o, "LICHII_COOP_VOICE_MIC", voice_mic, false);
    o = IniSet(o, "max_players", std::to_string(std::clamp(max_players, kMinPlayers, kMaxPlayers)), true);
    const std::uint16_t port = host_port != 0 ? host_port : kDefaultPort;
    o = port == kDefaultPort ? IniUnset(o, "server_port") : IniSet(o, "server_port", std::to_string(port), true);
    o = map_players ? IniUnset(o, "LICHII_COOP_MAP") : IniSet(o, "LICHII_COOP_MAP", "0", false);
    o = !come_back         ? IniSet(o, "LICHII_COOP_COME_BACK", "0", false)
        : come_back_start ? IniSet(o, "LICHII_COOP_COME_BACK", "start", false)
                          : IniUnset(o, "LICHII_COOP_COME_BACK");
    o = IniUnset(o, "LICHII_COOP_HUD_SIZE");   // (0.11.8's "Player list" size, removed: a kit's old line goes)
    o = map_names ? IniUnset(o, "LICHII_COOP_MAP_NAMES") : IniSet(o, "LICHII_COOP_MAP_NAMES", "0", false);
    o = name_tags ? IniUnset(o, "LICHII_COOP_NAME_TAGS") : IniSet(o, "LICHII_COOP_NAME_TAGS", "0", false);
    {   // (design-n64-aim-stick-0152: a line only while a seat is not off, so an untouched file stays as it was)
        const std::string aim = CoopAimStick::ToKey(aim_stick);
        o = aim.empty() ? IniUnset(o, "LICHII_COOP_AIM_STICK") : IniSet(o, "LICHII_COOP_AIM_STICK", aim, false);
        const std::string slots = CoopDpadSlots::Write(dpad);   // (the same)
        o = slots.empty() ? IniUnset(o, "LICHII_COOP_DPAD") : IniSet(o, "LICHII_COOP_DPAD", slots, false);
    }
    o = others_models ? IniUnset(o, "LICHII_COOP_OTHERS_MODELS") : IniSet(o, "LICHII_COOP_OTHERS_MODELS", "0", false);
    o = enemy_hearts ? IniSet(o, "LICHII_COOP_ENEMY_HEARTS", "1", false) : IniUnset(o, "LICHII_COOP_ENEMY_HEARTS");
    o = party_bar ? IniSet(o, "LICHII_COOP_PARTY_BAR", "1", false) : IniUnset(o, "LICHII_COOP_PARTY_BAR");
    o = chat_background ? IniSet(o, "LICHII_COOP_CHAT_BACKGROUND", "1", false) : IniUnset(o, "LICHII_COOP_CHAT_BACKGROUND");
    options_ini = std::move(o);
}

void Options::WriteChanges(const Options& base, std::string& coop_ini, std::string& options_ini) const {
    // Both written over the file as it is now: a line differs only where a setting of this menu differs from base.
    std::string base_coop = coop_ini, base_options = options_ini, coop = coop_ini, mine = options_ini;
    base.Write(base_coop, base_options);
    Write(coop, mine);
    coop_ini = std::move(coop);
    std::vector<std::string> keys;
    for (const std::string* text : {&base_options, &mine}) {
        bool crlf = false;
        for (const auto& line : Lines(*text, crlf)) {
            const std::string_view t = Trim(line);
            const auto eq = t.find('=');
            if (t.empty() || t.front() == '#' || t.front() == ';' || t.front() == '[' || eq == std::string_view::npos) continue;
            const std::string key(Trim(t.substr(0, eq)));
            if (!key.empty() && std::find(keys.begin(), keys.end(), key) == keys.end()) keys.push_back(key);
        }
    }
    std::string o = options_ini;
    for (const auto& key : keys) {
        const auto was = IniGet(base_options, key);
        const auto now = IniGet(mine, key);
        if (was == now) continue;   // (not changed by this menu: the file's line stays, whoever wrote it)
        if (!now) {
            o = IniUnset(o, key);
            continue;
        }
        bool crlf = false, spaced = true;   // (the line as Write puts it: "key = value" or "key=value")
        for (const auto& line : Lines(mine, crlf)) {
            if (ActiveValue(line, key)) spaced = Trim(line).substr(key.size()).front() != '=';
        }
        o = IniSet(o, key, *now, spaced);
    }
    options_ini = std::move(o);
}

Options::Live Options::LiveChanges(const Options& base) const {
    Live c;
    c.voice = voice != base.voice || voice_ptt != base.voice_ptt;
    c.voice_mic = voice_mic != base.voice_mic;
    c.chat_key = chat_key != base.chat_key;
    c.map = map_players != base.map_players || map_names != base.map_names;
    c.name_tags = name_tags != base.name_tags;
    c.aim_stick = CoopAimStick::ToKey(aim_stick) != CoopAimStick::ToKey(base.aim_stick);
    c.enemy_hearts = enemy_hearts != base.enemy_hearts;
    c.party_bar = party_bar != base.party_bar;
    c.come_back = come_back != base.come_back;
    c.dpad = dpad != base.dpad;
    c.chat_background = chat_background != base.chat_background;
    return c;
}

std::vector<std::pair<std::string, std::string>> Options::Environment() const {
    return {
        {"LICHII_COOP_COLOR", colour},
        {"LICHII_COOP_TUNICS", tunics ? "" : "0"},
        {"LICHII_COOP_HUD", hud ? "" : "0"},
        {"LICHII_COOP_CHAT_KEY", chat_key == "T" ? "" : chat_key},
        {"LICHII_COOP_SHOW_PLAYERS", show_players ? "1" : ""},
        {"LICHII_COOP_DEBUG_PANEL", debug_panel ? "1" : ""},
        {"LICHII_COOP_CHEATS", cheats ? "1" : ""},
        {"LICHII_COOP_VOICE", voice ? VoiceMode() : "off"},
        {"LICHII_COOP_VOICE_MIC", voice_mic},
        {"LICHII_COOP_MAP", map_players ? "" : "0"},
        {"LICHII_COOP_MAP_NAMES", map_names ? "" : "0"},
        {"LICHII_COOP_NAME_TAGS", name_tags ? "" : "0"},
        {"LICHII_COOP_AIM_STICK", CoopAimStick::ToKey(aim_stick)},
        {"LICHII_COOP_DPAD", CoopDpadSlots::Write(dpad)},
        {"LICHII_COOP_OTHERS_MODELS", others_models ? "" : "0"},
        {"LICHII_COOP_ENEMY_HEARTS", enemy_hearts ? "1" : ""},
        {"LICHII_COOP_PARTY_BAR", party_bar ? "1" : ""},
        {"LICHII_COOP_CHAT_BACKGROUND", chat_background ? "1" : ""},
        {"LICHII_COOP_COME_BACK", !come_back ? "0" : come_back_start ? "start" : ""},
    };
}

std::string WithLaunchSwitches(
    std::string_view options_ini, const std::function<std::optional<std::string>(const std::string&)>& launched) {
    std::string o(options_ini);
    for (const auto& [key, unused] : Options{}.Environment()) {
        if (const auto value = launched(key); value && !value->empty()) {
            o = IniSet(o, key == "LICHII_COOP_COLOR" ? "color" : key, *value, false);
        }
    }
    return o;
}

bool ColourTaken(const std::optional<std::string>& had, const std::optional<std::string>& now,
                 const std::optional<std::string>& given) {
    return now != had || (given && *given != now.value_or(""));
}

std::vector<std::string> ChangedSwitches(const Options& shown, const Options& saved) {
    const auto was = shown.Environment();
    const auto now = saved.Environment();
    std::vector<std::string> out;
    for (std::size_t i = 0; i < now.size(); ++i) {
        if (was[i].second != now[i].second) out.push_back(now[i].first);
    }
    return out;
}

std::string Options::VoiceMode() const { return voice_ptt ? "ptt" : "open"; }

std::string CoopIniFor(std::string_view coop_ini, std::string_view server, std::string_view name,
                       std::string_view password) {
    std::string t = IniSet(coop_ini, "server", server, true);
    t = IniUnset(t, "port");   // the port is in `server`
    t = IniSet(t, "name", Trim(name), true);
    t = password.empty() ? IniUnset(t, "password") : IniSet(t, "password", password, true);
    return t;
}

std::vector<std::pair<std::string, std::string>> KitVariables(std::string_view options_ini) {
    bool crlf = false;
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& raw : Lines(options_ini, crlf)) {
        const std::string_view t = Trim(raw);
        if (t.empty() || t.front() == '#' || t.front() == ';') {
            continue;
        }
        if (ActiveValue(t, "color")) {
            if (const auto c = IniGet(t, "color"); c && !c->empty()) {
                out.emplace_back("LICHII_COOP_COLOR", *c);
            }
            continue;
        }
        const bool coop = t.rfind("LICHII_COOP_", 0) == 0, nx2 = t.rfind("EDEN_NX2_", 0) == 0;
        const std::size_t eq = t.find('=');
        if ((!coop && !nx2) || eq == std::string_view::npos) {
            continue;
        }
        const std::string_view key = Trim(t.substr(0, eq));
        if (!std::all_of(key.begin(), key.end(), [](char c) {
                return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
            })) {
            continue;
        }
        out.emplace_back(std::string(key), std::string(Trim(t.substr(eq + 1))));
    }
    return out;
}

std::optional<std::uint16_t> ParsePort(std::string_view text) {
    const std::string_view port = Trim(text);
    if (port.empty() || port.size() > 5 ||
        !std::all_of(port.begin(), port.end(), [](char c) { return c >= '0' && c <= '9'; })) {
        return std::nullopt;
    }
    const int p = std::stoi(std::string(port));
    if (p < 1 || p > 65535) {
        return std::nullopt;
    }
    return static_cast<std::uint16_t>(p);
}

bool AddressOk(std::string_view typed) {
    std::string_view t = Trim(typed);
    // Through a relay (issue 261): "<join code or room name>@relay[:port]", the relay's address checked as any other.
    if (const std::size_t at = t.find('@'); at != std::string_view::npos) {
        const std::string_view what = t.substr(0, at);
        if (what.size() < 3 || what.size() > 24 ||
            !std::all_of(what.begin(), what.end(), [](char c) {
                return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-';
            })) {
            return false;
        }
        t = t.substr(at + 1);
    }
    const std::size_t colon = t.find(':');
    const std::string_view host = t.substr(0, colon);
    if (host.empty() || host.size() > 253 ||
        !std::all_of(host.begin(), host.end(), [](char c) {
            return std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '_' || c == '-';
        })) {
        return false;
    }
    if (colon == std::string_view::npos) {
        return true;
    }
    const std::string_view port = t.substr(colon + 1);
    return port == Trim(port) && ParsePort(port).has_value();
}

bool NeedsNameLookup(std::string_view server) {
    server = Trim(server);
    if (server.find('@') != std::string_view::npos || CoopSteamLink::IsSteamCode(server)) {
        return false;
    }
    const std::string_view host = server.substr(0, server.rfind(':'));
    return std::any_of(host.begin(), host.end(), [](char c) { return c != '.' && (c < '0' || c > '9'); });
}

std::optional<std::string> BareJoinName(std::string_view join_line) {
    const std::string_view t = Trim(join_line);
    const std::string_view address = t.substr(0, t.find_first_of(" \t"));
    // fix-steam-code-tab-join-0151: a Steam code ("S-<code>", with or without its password) is never a PC or a room
    // name: it goes to the Steam join as it is (NeedsNameLookup no, HostMenu's IsSteamCode), as the title menu's
    // Join takes it. Read as a bare name, the Multiplayer tab joined "S-<code>@relay" and the relay had no room.
    if (address.empty() || address.find_first_of(".:@") != std::string_view::npos || !RoomNameOk(address) ||
        CoopSteamLink::IsSteamCode(address)) {
        return std::nullopt;
    }
    return std::string(address);
}

std::string RoomJoinLine(std::string_view join_line, std::string_view relay) {
    const std::string_view t = Trim(join_line);
    const std::size_t space = t.find_first_of(" \t");
    const std::string_view password = space == std::string_view::npos ? std::string_view{} : Trim(t.substr(space));
    std::string out = std::string(t.substr(0, space)) + "@" + std::string(Trim(relay));
    if (!password.empty()) out += " " + std::string(password);
    return out;
}

std::string RelayShareLine(std::string_view relay_line, std::string_view password) {
    const std::string_view line = Trim(relay_line);
    const std::string_view pass = Trim(password);
    if (line.empty() || line.find('@') == std::string_view::npos || pass.empty() || !PasswordOk(pass)) {
        return std::string(line);
    }
    return std::string(line) + " " + std::string(pass);
}

std::string HostShareText(std::string_view relay_room, std::string_view relay_code, std::string_view invite,
                          std::string_view password, bool copied, std::string_view steam_code) {
    if (const std::string_view steam = Trim(steam_code); !steam.empty()) {
        return copied && !Trim(password).empty() ? std::string(steam) + " " + std::string(Trim(password))
                                                 : std::string(steam);
    }
    const std::string_view line = !Trim(relay_room).empty() ? relay_room : !Trim(relay_code).empty() ? relay_code : invite;
    return copied ? RelayShareLine(line, password) : std::string(Trim(line));
}

const char* HostShareWords(std::string_view relay_room, std::string_view relay_code, std::string_view steam_code) {
    if (!Trim(steam_code).empty()) return "Steam code";
    return !Trim(relay_room).empty() ? "room name" : !Trim(relay_code).empty() ? "join code" : "invite code";
}

bool RelayLineWithoutPassword(std::string_view join_line) {
    const std::string_view t = Trim(join_line);
    return t.find('@') != std::string_view::npos && t.find_first_of(" \t") == std::string_view::npos && AddressOk(t);
}

std::optional<std::string> LocalSeatJoinLine(std::string_view coop_ini) {
    const auto server = IniGet(coop_ini, "server");
    if (!server || Trim(*server).empty()) {
        return std::nullopt;
    }
    std::string line(Trim(*server));
    const auto port = IniGet(coop_ini, "port");
    if (port && !Trim(*port).empty() && line.find(':') == std::string::npos) {
        line += ":" + std::string(Trim(*port));
    }
    const auto password = IniGet(coop_ini, "password");
    if (password && !Trim(*password).empty()) {
        line += " " + std::string(Trim(*password));
    }
    return line;
}

std::string StartJoinLine(std::string_view host, std::uint16_t port, std::string_view password) {
    host = Trim(host);
    if (host.empty() || host.find(':') != std::string_view::npos || !AddressOk(host)) return {};
    std::string line(host);
    if (port != 0 && port != kDefaultPort) line += ":" + std::to_string(port);
    password = Trim(password);
    if (!password.empty() && PasswordOk(password)) line += " " + std::string(password);
    return line;
}

std::string KeptStartLine(std::string_view coop_ini, std::string_view start_line) {
    const std::size_t space = start_line.find(' ');
    if (space == std::string_view::npos || IniGet(coop_ini, "last_invite").value_or("") == start_line ||
        IniGet(coop_ini, "password").value_or("") == start_line.substr(space + 1)) {
        return std::string(start_line);
    }
    return std::string(start_line.substr(0, space));
}

std::string LastInvite(std::string_view coop_ini, std::string_view start_line) {
    std::string kept = IniGet(coop_ini, "last_invite").value_or("");
    if (!kept.empty() && kept == start_line.substr(0, start_line.find(' '))) return std::string(start_line);
    return kept;
}

bool ThisPcAddress(std::string_view host) {
    host = Trim(host);
    std::string lower(host);
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return lower == "localhost" || (lower.starts_with("127.") && lower.find_first_not_of("0123456789.") == std::string::npos);
}

JoinTarget ReadJoin(std::string_view typed, const CodeResult& code) {
    const std::string_view t = Trim(typed);
    if (t.empty()) {
        return std::string("Paste or type the invite code your host sent you first.");
    }
    if (code.invite) {
        return *code.invite;
    }
    if (code.looks_like_code) {
        return code.error.empty() ? std::string("That invite code is not right; ask the host to copy it again.")
                                  : code.error;
    }
    const std::size_t space = t.find_first_of(" 	");
    const std::string_view address = t.substr(0, space);
    const std::string_view password = space == std::string_view::npos ? std::string_view{} : Trim(t.substr(space));
    if (AddressOk(address)) {
        if (!password.empty() && !PasswordOk(password)) {
            return std::string("The join password after the address: no spaces, at most 128 characters.");
        }
        return JoinAddress{std::string(address), std::string(password)};
    }
    return std::string("That is not an invite code or a server address.");
}

std::string LanLabel(std::string_view ipv4) {
    int part[4] = {0, 0, 0, 0};
    int n = 0;
    bool digit = false;
    for (const char c : ipv4) {
        if (c >= '0' && c <= '9') {
            part[n] = part[n] * 10 + (c - '0');
            digit = true;
            if (part[n] > 255) {
                return {};
            }
        } else if (c == '.' && digit && n < 3) {
            ++n;
            digit = false;
        } else {
            return {};
        }
    }
    if (n != 3 || !digit) {
        return {};
    }
    if (part[0] == 26) {
        return "Radmin VPN";
    }
    if (part[0] == 25) {
        return "Hamachi";
    }
    if (part[0] == 100 && part[1] >= 64 && part[1] <= 127) {
        return "Tailscale";
    }
    if (part[0] == 10 || (part[0] == 172 && part[1] >= 16 && part[1] <= 31) || (part[0] == 192 && part[1] == 168)) {
        return "home network";
    }
    return {};
}

std::vector<LanAddress> LanAddresses(const std::vector<std::string>& ipv4s) {
    std::vector<LanAddress> vpn;
    std::vector<LanAddress> home;
    for (const std::string& a : ipv4s) {
        const std::string label = LanLabel(a);
        const auto same = [&a](const LanAddress& x) { return x.address == a; };
        if (label.empty() || std::any_of(vpn.begin(), vpn.end(), same) || std::any_of(home.begin(), home.end(), same)) {
            continue;
        }
        (label == "home network" ? home : vpn).push_back(LanAddress{a, label});
    }
    vpn.insert(vpn.end(), home.begin(), home.end());
    return vpn;
}

std::string LanJoinText(std::string_view address, std::uint16_t port, std::string_view password) {
    std::string t(address);
    t += ":" + std::to_string(port);
    if (!password.empty()) {
        t += " ";
        t += password;
    }
    return t;
}

std::vector<LanAddress> HeardAddresses(std::vector<LanAddress> addresses, std::string_view server_bind) {
    if (!server_bind.empty()) {
        std::erase_if(addresses, [&](const LanAddress& a) { return a.address != server_bind; });
    }
    return addresses;
}

std::vector<std::string> LanLines(const std::vector<LanAddress>& addresses, std::uint16_t port,
                                  std::string_view password, bool copied) {
    if (addresses.empty()) {
        return {"No home-network or VPN address was found on this PC.",
                "On a VPN? Start your VPN program (Radmin VPN, Hamachi), then press this again."};
    }
    std::vector<std::string> out = {
        "Friends on your " + addresses.front().label + " paste this line in Join (address and password):",
        LanJoinText(addresses.front().address, port, password),
        copied ? "It is copied: paste it into your chat with them (Ctrl+V)."
               : "Type it into your chat with them, exactly as it is."};
    if (addresses.size() > 1) {
        std::string other = "If that does not work, try another of this PC's addresses in its place:";
        for (std::size_t i = 1; i < addresses.size() && i < 4; ++i) {
            other += " " + addresses[i].address + " (" + addresses[i].label + ")";
        }
        out.push_back(other);
    }
#ifdef _WIN32
    out.push_back("If Windows asks about the firewall, allow the game on private networks.");
#endif
    return out;
}

std::string VpnLabel(std::string_view adapter) {
    std::string a;
    for (const char c : adapter) {
        a.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    const auto has = [&a](std::string_view s) { return a.find(s) != std::string::npos; };
    const auto starts = [&a](std::string_view s) {
        return a.size() > s.size() && a.compare(0, s.size(), s) == 0 &&
               std::isdigit(static_cast<unsigned char>(a[s.size()])) != 0;
    };
    if (has("radmin")) {
        return "Radmin VPN";
    }
    if (has("hamachi") || starts("ham")) {
        return "Hamachi";
    }
    if (has("zerotier") || (a.size() > 2 && a.compare(0, 2, "zt") == 0 && a.find(' ') == std::string::npos)) {
        return "ZeroTier";
    }
    if (has("tailscale")) {
        return "Tailscale";
    }
    if (has("wireguard") || starts("wg")) {
        return "WireGuard";
    }
    return {};
}

namespace {
// A dotted IPv4 a friend's PC could reach over some network: not 0.x, loopback, link-local or multicast.
bool Reachable(std::string_view ipv4) {
    int part[4] = {0, 0, 0, 0};
    int n = 0;
    bool digit = false;
    for (const char c : ipv4) {
        if (c >= '0' && c <= '9') {
            part[n] = part[n] * 10 + (c - '0');
            digit = true;
            if (part[n] > 255) {
                return false;
            }
        } else if (c == '.' && digit && n < 3) {
            ++n;
            digit = false;
        } else {
            return false;
        }
    }
    return n == 3 && digit && part[0] != 0 && part[0] != 127 && part[0] < 224 && !(part[0] == 169 && part[1] == 254);
}

// Linux's bridges for containers and virtual machines on this PC only (Docker, libvirt, LXC, Podman): no friend
// reaches them.
bool VirtualBridge(std::string_view adapter) {
    const auto starts = [&adapter](std::string_view s) { return adapter.substr(0, s.size()) == s; };
    return starts("docker") || starts("virbr") || starts("br-") || starts("veth") || starts("lxcbr") ||
           starts("podman") || starts("cni");
}

std::vector<std::string> AddressLines(const std::vector<LanAddress>& a, std::uint16_t port, std::string_view password,
                                      bool copied, bool same_network_open) {
    const std::string_view shown = LanLinePassword(a.front().address, password, same_network_open);
    std::vector<std::string> out = {
        shown.empty() ? "Friends on your " + a.front().label + " paste this line in Join (no password needed):"
                      : "Friends on your " + a.front().label + " paste this line in Join (address and password):",
        LanJoinText(a.front().address, port, shown),
        copied ? "It is copied: paste it into your chat with them (Ctrl+V)."
               : "Type it into your chat with them, exactly as it is."};
    if (a.size() > 1) {
        std::string other = "If that does not work, try another of this PC's addresses in its place:";
        for (std::size_t i = 1; i < a.size() && i < 4; ++i) {
            other += " " + a[i].address + (a[i].label == a.front().label ? "" : " (" + a[i].label + ")");
        }
        out.push_back(other);
    }
#ifdef _WIN32
    out.push_back("If Windows asks about the firewall, allow the game on private networks.");
#endif
    return out;
}
}  // namespace

LanSplit SplitLan(const std::vector<LocalCard>& cards) {
    LanSplit out;
    std::vector<LanAddress> home_routed;
    std::vector<LanAddress> home_other;
    const auto seen = [&](const std::string& address) {
        const auto same = [&address](const LanAddress& x) { return x.address == address; };
        return std::any_of(out.vpn.begin(), out.vpn.end(), same) ||
               std::any_of(home_routed.begin(), home_routed.end(), same) ||
               std::any_of(home_other.begin(), home_other.end(), same);
    };
    for (const LocalCard& c : cards) {
        if (!Reachable(c.address) || seen(c.address) || VirtualBridge(c.adapter)) {
            continue;
        }
        std::string vpn = VpnLabel(c.adapter);
        const std::string range = LanLabel(c.address);
        if (vpn.empty() && !range.empty() && range != "home network") {
            vpn = range;   // no name it knows (none, renamed, another language): the address range says which VPN
        }
        if (!vpn.empty()) {
            out.vpn.push_back(LanAddress{c.address, vpn});
        } else if (range == "home network") {
            (c.gateway ? home_routed : home_other).push_back(LanAddress{c.address, range});
        }
    }
    out.home = std::move(home_routed);
    out.home.insert(out.home.end(), home_other.begin(), home_other.end());
    return out;
}

std::string_view LanLinePassword(std::string_view address, std::string_view password, bool same_network_open) {
    if (!same_network_open) {
        return password;
    }
    // (the address as the server sees a friend's: a private one gets in with the same-network key, docs/protocol.md
    // "Same network"; a VPN's public range (Radmin VPN, Hamachi) or Tailscale's 100.64/10 still needs the password)
    const auto r = coop::server::parse_address_range(address);
    return r && r->prefix == 32 && coop::server::is_same_network(r->first) ? std::string_view{} : password;
}

std::vector<std::string> HomeLines(const std::vector<LanAddress>& home, std::uint16_t port, std::string_view password,
                                   bool copied, bool same_network_open) {
    if (home.empty()) {
        return {"No home-network address was found on this PC.",
                "Friends somewhere else join with your invite code; on a VPN with you, they paste your VPN address line."};
    }
    return AddressLines(home, port, password, copied, same_network_open);
}

std::vector<std::string> VpnLines(const std::vector<LanAddress>& vpn, std::uint16_t port, std::string_view password,
                                  bool copied, bool same_network_open) {
    if (vpn.empty()) {
        return {"No VPN found.",
                "Using one (Radmin VPN, Hamachi, ZeroTier, Tailscale, WireGuard)? Start it, then press this again."};
    }
    return AddressLines(vpn, port, password, copied, same_network_open);
}


namespace {

// A status message ("the relay does not know this join code") as a line of the page.
std::string AsSentence(std::string text) {
    if (!text.empty() && text[0] >= 'a' && text[0] <= 'z') text[0] = static_cast<char>(text[0] - 'a' + 'A');
    if (!text.empty() && text.back() != '.' && text.back() != '?' && text.back() != '!') text += '.';
    return text;
}

}  // namespace

bool NextHostChange(const Options& a, const Options& b) {
    const auto rules = [](const Options& o) {
        return std::tie(o.public_game, o.friends_only, o.approve_joins, o.public_approve_joins, o.ask_new_players,
                        o.same_network_open, o.max_players, o.gold_own, o.race, o.floor_switches, o.pickups_shared,
                        o.pause_world, o.relay, o.relay_room, o.list_room, o.host_port);
    };
    return rules(a) != rules(b);
}

std::vector<std::string> PlainStatus(const HostView& v) {
    std::vector<std::string> out;
    if (v.host && v.problem == HOS_COOP_PROBLEM_BAD_CODE && !v.invite.empty()) {   // the friend's answer code
        return {"That answer code didn't work: ask your friend to copy it again.", "Your code for friends is still:",
                v.invite};
    }
    switch (v.problem) {
    case HOS_COOP_PROBLEM_BAD_CODE:
    case HOS_COOP_PROBLEM_NO_TARGET:
        return {"That code is not right.", "Ask your friend to copy their code again and send it to you."};
    case HOS_COOP_PROBLEM_PORT_TAKEN:
    case HOS_COOP_PROBLEM_ALREADY_RUNNING:
        return {"Another co-op window is already open on this PC.", "Close it (or restart the PC), then press Host again."};
    case HOS_COOP_PROBLEM_HELPER_PORT_TAKEN:
        return {"Another co-op window is already open on this PC.", "Close it (or restart the PC), then press Join again."};
    case HOS_COOP_PROBLEM_NETWORK:
    case HOS_COOP_PROBLEM_CLIENT_FAILED:
    case HOS_COOP_PROBLEM_INTERNAL:
        return {"Co-op could not start.", "Check that this PC is online, then try again. If it keeps failing, restart the game."};
    case HOS_COOP_PROBLEM_BAD_NAME:
        return {"Your name is too long.", "Pick a shorter one in Multiplayer, Settings, You."};
    case HOS_COOP_PROBLEM_BAD_ACCESS:
        return {"Not hosted: a line in coop-options.ini is wrong.", "Fix server_allow or server_bind there, then Host again."};
    case HOS_COOP_PROBLEM_BIND_NOT_HERE:
        return {"Not hosted: server_bind's address is not on this PC.", "Start your VPN, or fix that line, then Host again."};
    case HOS_COOP_PROBLEM_ACCESS_KIND:
        return {"Not hosted: server_allow or server_bind is set.", "Host a private game, or remove those lines."};
    default:
        break;
    }
    if (v.host) {
        switch (v.state) {
        // (starting, and hosting with a code: nothing here. The Host page's rows show it (Code: the code or
        // "Starting...", Players, Room) and the - page's gold line says "Starting your game..." / "Hosting: ...";
        // these lines were shown under them as the page's help, the same words twice, the audit's item 16)
        case HOS_COOP_STARTING:
            return {};
        case HOS_COOP_HOSTING:
            if (v.this_pc_only) return {"Only this PC can join."};
            if (!v.invite.empty() || v.code_shown || !v.invite_done) {
                // (nothing: see above)
            } else {
                out = {"No code could be made: your internet connection blocks it.",
                       "Friends on the same home network or VPN can still join."};
            }
            if (v.problem == HOS_COOP_PROBLEM_UPNP_PORT_TAKEN) {
                // (UPnP is on, so "turn on UPnP" would be wrong: an old forward of this port is in the way)
                out.push_back("Your router sends this port to another device: undo that there.");
            } else if (v.problem == HOS_COOP_PROBLEM_UPNP_REFUSED || v.problem == HOS_COOP_PROBLEM_SYMMETRIC_NAT) {
                out.push_back("Your router may block friends: if so, turn on UPnP in its settings.");
            }
            return out;
        case HOS_COOP_FAILED:
            // (a Steam refusal says why: being online is not what is missing)
            if (v.problem == HOS_COOP_PROBLEM_STEAM && !v.message.empty()) {
                return {"Hosting did not start.", AsSentence(v.message)};
            }
            return {"Hosting did not start.", "Check that this PC is online, then press Host again."};
        default:
            return {};
        }
    }
    switch (v.state) {
    case HOS_COOP_STARTING:
    case HOS_COOP_JOINING:
        return {};   // (the Join page's note says "Joining your friend's game"; the - page's gold line too)
    case HOS_COOP_WAIT_HOST:
        // (row 209: where the host pastes it, by the row's own name on their Host page)
        if (v.problem == HOS_COOP_PROBLEM_NO_WAY) {
            // Row 209: still no way in after the helper's wait (join_helper punch_ms). That is also a host who has not
            // pasted the code yet, so the code stays and the VPN is for when a paste did not help.
            return {"Your friend's router blocks the way in.",
                    "Send your friend this answer code; they press \"Paste answer code\" on their Host page:", v.answer,
                    "If they pasted it and nothing happens, both routers are strict or a provider shares one address (CGNAT): both join a free VPN network (Radmin VPN or Tailscale); the host copies their VPN line (Your game, Connection) and you paste it in Join a game."};
        }
        return {"Your friend's router blocks the way in.",
                "Send your friend this answer code; they press \"Paste answer code\" on their Host page:", v.answer,
                "Or ask them to turn on UPnP in their router's settings and host again."};
    case HOS_COOP_CONNECTED:
        if (!v.refused.empty()) {
            return {RefusedLine(v.refused), v.banned ? "Press Leave." : "Press Leave, then join again."};
        }
        if (!v.in_session) {
            return {};   // (still joining: as above)
        }
        return {"Connected! Choose your file and play."};
    case HOS_COOP_FAILED:
        if (v.local_seat) {
            // (player 1's game listens on 127.0.0.1 only: this seat joins it from the kit's coop.ini, LocalSeatJoinLine)
            return {"Player 1's game on this PC could not be reached.",
                    "Check that game 1 is still open and hosting, then press Join again (no code is needed).",
                    "Still nothing: close every game and start Local Co-op again."};
        }
        // (fix-refusal-text-in-game-0152: what the relay, Steam or the password check said was in the log only here, under
        // "check the code": too many wrong codes, say, needs a wait)
        if (!v.message.empty()) {
            if (v.problem == HOS_COOP_PROBLEM_RELAY_JOIN || v.problem == HOS_COOP_PROBLEM_STEAM) {
                return {"Your friend could not be reached.", AsSentence(v.message)};
            }
            if (v.problem == HOS_COOP_PROBLEM_NO_PASSWORD || v.problem == HOS_COOP_PROBLEM_BAD_PASSWORD) {
                return {AsSentence(v.message)};
            }
        }
        return {"Your friend could not be reached.",
                "Check that they are hosting right now and that the code is their newest one.",
                "Same home network or VPN as them? Ask them to copy their network or VPN line for you instead."};
    default:
        return {};
    }
}

bool SessionRuns(int state, bool launcher) {
    return launcher || state == HOS_COOP_HOSTING || state == HOS_COOP_CONNECTED || state == HOS_COOP_WAIT_HOST;
}

int ShownState(int state, bool host, bool in_session) {
    return !host && state == HOS_COOP_CONNECTED && !in_session ? HOS_COOP_JOINING : state;
}

int LauncherState(int state, bool launcher_live) {
    return launcher_live && state == HOS_COOP_IDLE ? HOS_COOP_CONNECTED : state;
}

std::string ShortReason(const std::string& reason) {
    return reason.substr(0, reason.find(':'));
}

std::string HostSentence(const std::string& reason) {
    using coop::protocol::RefuseReason;
    const std::string what = ShortReason(reason);
    // (the server's words for a kick or ban the host did not make: coop::net::removed_by_other)
    if (what.starts_with("you were ")) return "Y" + what.substr(1) + ".";
    for (const RefuseReason r : {RefuseReason::kicked, RefuseReason::banned}) {
        if (what == ShortReason(std::string(coop::net::refuse_reason_text(r)))) return "T" + what.substr(1) + ".";
    }
    return {};
}

bool IsHostSentence(const std::string& line) {
    if (!line.ends_with('.')) return false;
    const std::string rest = line.substr(1, line.size() - 2);
    return (line.starts_with("The host ") && HostSentence("t" + rest) == line) ||
           (line.starts_with("You were ") && HostSentence("y" + rest) == line);
}

std::string TurnedAwayLine(const std::string& reason) {
    const std::string host = HostSentence(reason);
    return host.empty() ? "Turned away: " + ShortReason(reason) : host;
}

std::string RefusedLine(const std::string& reason) {
    if (std::string host = HostSentence(reason); !host.empty()) return host;
    // (nobody turned it away: the link kept dropping and the client stopped, coop::net::link_loop_text)
    if (reason.starts_with(coop::net::kLinkLoopSays)) return reason + ".";
    return "Your friend's game turned this one away: " + ShortReason(reason) + ".";
}

void SaveWait::Start(std::uint64_t now_ms, std::string host, bool rows_wait) {
    phase_ = Phase::kWait;
    rows_wait_ = rows_wait;
    host_ = Trim(host).empty() ? std::string("your friend") : std::string(Trim(host));
    last_ms_ = now_ms;
    waited_ms_ = 0;
    live_seen_ = false;
}

SaveWait::Tick SaveWait::Step(std::uint64_t now_ms, const Input& in) {
    Tick t;
    const std::uint64_t dt = std::min<std::uint64_t>(now_ms >= last_ms_ ? now_ms - last_ms_ : 0, kStepGapMs);
    last_ms_ = now_ms;
    if (in.in_game && (watching() || told())) {
        phase_ = Phase::kDone;   // (Link is in: the host's save, or a file the player chose)
        return t;
    }
    if (in.hosting) {
        // Nobody chose to host: the server made this game the host because the host went (the player's own Host stops
        // the wait first). A wait for its save that has seen the session with another host says that it went. One that
        // has not is the join that hosts itself (a dedicated server's first player: nobody left). Every other line ends.
        if (waiting()) {
            phase_ = live_seen_ ? Phase::kHostGone : Phase::kDone;
        } else if (phase_ != Phase::kHostGone && (watching() || told())) {
            phase_ = Phase::kDone;
        }
        return t;
    }
    if (in.session_live) {
        live_seen_ = true;
    } else if (live_seen_ && waiting()) {
        phase_ = Phase::kHostGone;   // (the host dropped before the save came: nothing more comes)
        return t;
    } else if (live_seen_ && (phase_ == Phase::kOwnSaves || phase_ == Phase::kReady || phase_ == Phase::kHostNone)) {
        phase_ = Phase::kDone;   // (the session ended: the line goes with it; the title lists our own saves again)
        return t;
    }
    if (phase_ == Phase::kChose) {
        if (!in.title_up) {
            chose_gone_ = true;
            back_ms_ = 0;
        } else if (chose_gone_) {
            back_ms_ += dt;
            if (back_ms_ >= kBackMs) {
                phase_ = Phase::kWait;   // (backed out of their pick: the host's save again)
                waited_ms_ = 0;
                t.rearm = true;
            }
        }
        return t;
    }
    if (waiting()) {
        if (in.host_save_ready) {
            phase_ = Phase::kReady;   // (late too: the player loads it themselves now)
            return t;
        }
        if (in.save_coming) {
            phase_ = Phase::kWait;   // (on its way: "Getting ...", and the wait starts over)
            waited_ms_ = 0;
        } else if (in.title_up) {
            waited_ms_ += dt;
        }
        if (phase_ == Phase::kWait && waited_ms_ >= kWaitSaveMs) {
            phase_ = Phase::kLate;
        }
    }
    return t;
}

std::string SaveWait::Line() const {
    switch (phase_) {
    case Phase::kWait:
        return "Getting " + host_ + "'s save: don't load a save yet...";
    case Phase::kLate:
        return host_ + "'s save is not here yet (the chat says Success when it is): Continue plays your own save, "
                       "New Game starts a new one.";
    case Phase::kReady:
        return host_ + "'s save is in: load any save.";
    case Phase::kOwnSaves:
        return "Race mode is on: Continue plays your own save, New Game starts a new one.";
    case Phase::kHostNone:
        return host_ + " has no save yet: New Game starts one, Continue plays your own.";
    case Phase::kHostGone:
        return host_ + "'s game ended before the save came: Continue plays your own save, New Game starts a new "
                       "one.";
    default:
        return {};
    }
}

SaveListRefresh::Action SaveListRefresh::Step(const Input& in) {
    if (in.stale) {
        pending_ = true;   // (another switch while the game reads: it reads again after this one)
    }
    if (asked_) {
        if (in.manager && !in.busy && in.state == kRead) {
            asked_ = false, slow_ = false;
            return Action::done;
        }
        if (in.now_ms - asked_ms_ < kSlowMs) {
            return Action::none;
        }
        if (in.manager && !in.busy && in.state == 0) {
            asked_ = false, slow_ = false;   // (idle, cleared: the read never ran; a later switch asks again)
            return Action::stopped;
        }
        if (!slow_) {
            slow_ = true;   // (a slow disk: still reading, its end arranges the title as any done does)
            return Action::slow;
        }
        return Action::none;
    }
    if (!pending_) {
        wait_ = Wait::none;
        return Action::none;
    }
    wait_ = !in.title ? Wait::title : !in.manager ? Wait::manager : in.busy ? Wait::busy : Wait::none;
    if (wait_ != Wait::none) {
        return Action::none;   // (the game's own reading first: asked once it is idle)
    }
    pending_ = false;
    asked_ = true;
    asked_ms_ = in.now_ms;
    return Action::ask;
}

TitleArrangement ArrangementFor(bool any_save) {
    TitleArrangement a;
    if (any_save) {
        a.btn_num_frame = 3;
        a.sound_type = 1;
        a.texts = {{{"Pa_Button_00/T_Btn_00", "0001"}, {"Pa_Button_01/T_Btn_00", "0000"},
                    {"Pa_Button_02/T_Btn_00", "0002"}}};
        a.count = 3;
    } else {
        a.btn_num_frame = 2;
        a.sound_type = 0;
        a.texts = {{{"Pa_Button_00/T_Btn_00", "0000"}, {"Pa_Button_01/T_Btn_00", "0002"}, {}}};
        a.count = 2;
    }
    return a;
}

TitleMenuLook MenuFor(bool any_save, bool multiplayer, bool one_start, bool live) {
    TitleMenuLook l;
    if (multiplayer) {
        l.btn_num_frame = 4;
        if (live) {   // (docs/hookshot.md "The title menu"; B goes back, no row for it)
            l.rows = {{{"0100", TitleDo::kHost, -1, "Host"},
                       {"0101", TitleDo::kJoin, -1, "Join"},
                       {nullptr, TitleDo::kLocal, -1, "Local co-op"},
                       {"0102", TitleDo::kSettings, -1, "Settings"}}};
        } else {      // (the pack's labels: it has none for Local co-op)
            l.rows = {{{"0101", TitleDo::kJoin}, {"0100", TitleDo::kHost}, {"0102", TitleDo::kSettings},
                       {"0106", TitleDo::kBack}}};
        }
        l.count = 4;
        l.focus = 0;
        return l;
    }
    // Options always on the game's own Options button (its third with a save, its second without), Multiplayer on the
    // slot left: an Options row on another slot chose the game's Options in its place, and the game showed that
    // button pressed, the one with Multiplayer's word on it, a moment first (a tester's run, 2026-11-19).
    if (any_save && !one_start) {
        // (Continue and New Game each their own, no file select of a mod's that does both: the fourth slot shown)
        l.btn_num_frame = 4;
        l.rows = {{{"0001", TitleDo::kGame},
                   {"0000", TitleDo::kGame},
                   {"0105", TitleDo::kGame},
                   {"0104", TitleDo::kMultiplayer}}};
        l.count = 4;
        return l;
    }
    l.btn_num_frame = 3;
    if (any_save) {   // (one Start for Continue and New Game: Start on Continue's slot, Multiplayer on New Game's)
        l.rows = {{{"0103", TitleDo::kGame}, {"0104", TitleDo::kMultiplayer}, {"0105", TitleDo::kGame}, {}}};
    } else {          // (no save: New Game, or Start, then the game's Options, then Multiplayer on the third slot)
        l.rows = {{{one_start ? "0103" : "0000", TitleDo::kGame}, {"0105", TitleDo::kGame},
                   {"0104", TitleDo::kMultiplayer}, {}}};
    }
    l.count = 3;
    return l;
}

const char* MenuHint(TitleDo action) {
    switch (action) {
    case TitleDo::kJoin: return "Play in a friend's game or a public game. You play on their save.";
    case TitleDo::kHost: return "Start a game on this PC; your friends join it. They play on your save.";
    case TitleDo::kLocal: return "2-4 players on this PC: a window and a controller each.";
    case TitleDo::kSettings: return "Your name, voice, chat key, controller, map.";
    case TitleDo::kBack: return "Back to the title.";
    default: break;
    }
    return nullptr;
}

int RowOf(const TitleMenuLook& look, TitleDo action) {
    for (std::size_t i = 0; i < look.count; ++i) {
        if (look.rows[i].action == action) return static_cast<int>(i);
    }
    return -1;
}

const char* SkipTitleHold(const SkipTitleInput& in) {
    if (in.session_live) {
        return "a co-op session is live";
    }
    if (in.save_wait || in.save_coming) {
        return "the host's save is on its way";
    }
    if (in.trial_asked) {
        return "the launcher asked for Trial of Courage";
    }
    switch (in.host_state) {
    case HOS_COOP_IDLE: return nullptr;
    case HOS_COOP_STARTING:
    case HOS_COOP_HOSTING: return "co-op is hosting";
    case HOS_COOP_FAILED: return "a co-op host or join was tried";
    default: return "co-op is joining";
    }
}

std::filesystem::path PlayerOptionsDir(const std::filesystem::path& game_dir, const std::filesystem::path& profile) {
    return profile.empty() ? game_dir : profile / "squadala";
}

}  // namespace CoopTitleMenu
