// SPDX-License-Identifier: GPL-3.0-or-later
// Match the host (coop_match_host.h, design-mods-match-host-0144).
#include "coop_match_host.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <system_error>

#include "coop/protocol/ini_text.hpp"

namespace fs = std::filesystem;

namespace CoopMatchHost {
namespace {

constexpr std::string_view kHead = "coop-match-host 1";

std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

std::vector<std::string_view> Lines(std::string_view text) {
    std::vector<std::string_view> out;
    while (!text.empty()) {
        const std::size_t n = text.find('\n');
        std::string_view line = text.substr(0, n);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        out.push_back(line);
        if (n == std::string_view::npos) break;
        text.remove_prefix(n + 1);
    }
    return out;
}

// "key = value" (or "key=value") of a plain ini text; the last one counts. Comments (# ;) and [sections] skipped.
std::optional<std::string> Get(std::string_view ini, std::string_view key) {
    std::optional<std::string> out;
    const std::string decoded = coop::protocol::ini_text(ini);   // (a hand-saved file's mark: fix-coop-ini-bom-0152)
    for (std::string_view line : Lines(decoded)) {
        line = Trim(line);
        if (line.empty() || line.front() == '#' || line.front() == ';' || line.front() == '[') continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        if (Trim(line.substr(0, eq)) != key) continue;
        out = std::string(Trim(line.substr(eq + 1)));
    }
    return out;
}

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool Yes(const std::optional<std::string>& v) {
    if (!v) return false;
    const std::string t = Lower(*v);
    return t == "on" || t == "1" || t == "yes" || t == "true";
}

bool ReadAll(const fs::path& file, std::string& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    std::ostringstream s;
    s << in.rdbuf();
    out = s.str();
    return true;
}

std::string Key(const coop::protocol::MatchPlan& p) {
    std::string k = SwitchKey(p);
    for (const auto& e : p.missing) k += "?" + e.id + " " + e.version + ";";
    for (const auto& e : p.other_version) k += "v" + e.id + " " + e.version + ";";
    for (const auto& e : p.other_files) k += "f" + e.id + ";";
    return k;
}

std::string Named(const coop::protocol::ModEntry& e) {
    return e.version.empty() ? e.id : e.id + " " + e.version;
}

std::string Count(std::size_t n, const char* one, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

}  // namespace

std::string SwitchKey(const coop::protocol::MatchPlan& p) {
    std::string k;
    for (const auto& id : p.off) k += "-" + id + ";";
    for (const auto& id : p.on) k += "+" + id + ";";
    return k;
}

std::string Text(const Record& r) {
    std::string t(kHead);
    t += "\nhost " + r.host + "\n";
    if (r.keep_next_start) t += "keep 1\n";
    if (r.joined) t += "joined 1\n";
    if (!r.asked.empty()) t += "asked " + r.asked + "\n";
    for (const auto& s : r.own) t += std::string("own\t") + (s.on ? "on" : "off") + "\t" + s.id + "\t" + s.path + "\n";
    return t;
}

std::optional<Record> Parse(std::string_view text) {
    const std::vector<std::string_view> lines = Lines(text);
    if (lines.empty() || Trim(lines[0]) != kHead) return std::nullopt;
    Record r;
    for (std::size_t i = 1; i < lines.size(); ++i) {
        const std::string_view line = lines[i];
        if (line.rfind("host ", 0) == 0) {
            r.host = std::string(line.substr(5));
            continue;
        }
        if (Trim(line) == "keep 1") {
            r.keep_next_start = true;
            continue;
        }
        if (Trim(line) == "joined 1") {
            r.joined = true;
            continue;
        }
        if (line.rfind("asked ", 0) == 0) {
            r.asked = std::string(line.substr(6));
            continue;
        }
        if (line.rfind("own\t", 0) != 0) continue;   // (a line a later version adds)
        std::string_view rest = line.substr(4);
        const std::size_t a = rest.find('\t');
        if (a == std::string_view::npos) continue;
        const std::string_view on = rest.substr(0, a);
        rest.remove_prefix(a + 1);
        const std::size_t b = rest.find('\t');
        if (b == std::string_view::npos || (on != "on" && on != "off") || b == 0) continue;
        CoopProfileMods::Switch s{std::string(rest.substr(0, b)), std::string(rest.substr(b + 1)), on == "on"};
        bool had = false;
        for (const auto& x : r.own) had = had || x.id == s.id;
        if (!had) r.own.push_back(std::move(s));
    }
    return r;
}

bool WriteRecord(const fs::path& file, const Record& r) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    fs::path tmp = file;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << Text(r);
        out.close();
        if (!out) {
            fs::remove(tmp, ec);
            return false;
        }
    }
    fs::rename(tmp, file, ec);   // (replaces the old record in one step)
    if (ec) fs::remove(tmp, ec);
    return !ec;
}

void Remember(Record& r, std::string_view host, const std::vector<CoopProfileMods::Switch>& before) {
    r.host = std::string(host);
    for (const auto& s : before) {
        const bool had = std::any_of(r.own.begin(), r.own.end(), [&](const auto& x) { return x.id == s.id; });
        if (!had) r.own.push_back(s);
    }
}

bool OnIn(std::string_view options_ini) {
    const std::optional<std::string> v = Get(options_ini, kOptionKey);
    if (!v) return true;
    const std::string t = Lower(*v);
    return !(t == "off" || t == "0" || t == "no" || t == "false");
}

bool AutoRejoinIn(std::string_view options_ini) { return Yes(Get(options_ini, "auto_rejoin")); }

bool JoinPending(std::string_view coop_ini, std::string_view options_ini, bool joined) {
    if (Yes(Get(coop_ini, "rejoin_once"))) return true;
    const std::optional<std::string> last = Get(coop_ini, "last_invite");
    return joined && AutoRejoinIn(options_ini) && last && !last->empty();
}

std::vector<std::string> BootRestore(const fs::path& profile, const fs::path& home, std::string_view coop_ini,
                                     std::string_view options_ini) {
    std::vector<std::string> log;
    const fs::path file = home / kFile;
    std::string text;
    if (!ReadAll(file, text)) return log;   // (no match made)
    const std::optional<Record> r = Parse(text);
    std::error_code ec;
    if (!r) {
        fs::remove(file, ec);
        log.push_back("coop: mods: match host: " + std::string(kFile) + " is not one: removed");
        return log;
    }
    if (r->keep_next_start || JoinPending(coop_ini, options_ini, r->joined)) {
        if (r->keep_next_start || r->joined || !r->asked.empty()) {
            Record kept = *r;
            if (!r->keep_next_start) kept.asked.clear();   // (only the start right after the match tells whether they took)
            kept.keep_next_start = false;
            kept.joined = false;   // (this run's own join says it again)
            if (!WriteRecord(file, kept)) {
                log.push_back("coop: mods: match host: " + std::string(kFile) +
                              " not written: the next start keeps the match too");
            }
        }
        log.push_back(std::string("coop: mods: match host: ") +
                      (r->keep_next_start ? "the start after the match" : "this start joins a game again") +
                      ": the mods stay as matched to " + (r->host.empty() ? std::string("the host") : r->host));
        return log;
    }
    std::string ids;
    bool all = true;
    for (const CoopProfileMods::Switch& s : r->own) {
        std::string error;
        if (!CoopProfileMods::AskAtStart(profile, s, &error)) {
            all = false;
            log.push_back("coop: mods: match host: " + s.id + " not put back (" + error + "): the next start tries again");
            continue;
        }
        ids += (ids.empty() ? "" : ", ") + s.id + (s.on ? " on" : " off");
    }
    if (all) fs::remove(file, ec);
    // (Auto-rejoin on, but the run before got into no game: its host is likely gone; a join that works matches again)
    log.push_back(std::string("coop: mods: match host: ") +
                  (JoinPending(coop_ini, options_ini, true) ? "the last start joined no game" : "no join this start") +
                  ": your own mods back" +
                  (ids.empty() ? std::string() : " (" + ids + ")"));
    return log;
}

std::vector<std::string> PlanLines(const coop::protocol::MatchPlan& plan, std::string_view host) {
    std::vector<std::string> out;
    const std::string who = host.empty() ? std::string("the host") : std::string(host);
    for (const auto& e : plan.missing) {
        out.push_back(Named(e) + ": you don't have it. Ask " + who + " for its mod folder.");
    }
    for (const auto& e : plan.other_version) {
        out.push_back(e.id + ": " + who + " uses version " + (e.version.empty() ? "?" : e.version) + ". Get that one.");
    }
    for (const auto& e : plan.other_files) {
        out.push_back(e.id + ": your copy differs from " + who + "'s. Ask for theirs.");
    }
    return out;
}

std::string OffLine(const std::vector<std::string>& names, std::string_view host) {
    if (names.empty()) return {};
    constexpr std::size_t kNamed = 4;
    const std::string who = host.empty() ? std::string("the host") : std::string(host);
    std::string list;
    for (std::size_t i = 0; i < names.size() && i < kNamed; ++i) list += (i == 0 ? "" : ", ") + names[i];
    if (names.size() > kNamed) list += " and " + std::to_string(names.size() - kNamed) + " more";
    return "Off for " + who + "'s game: " + list +
           (names.size() == 1 ? ". It changes the game and " + who + " does not run it; it comes back"
                              : ". They change the game and " + who + " does not run them; they come back") +
           " when you host or play alone. Your looks and sound mods stay on.";
}

std::string Leftover::Tick(const LeftFacts& f) {
    const bool alone = !f.connected && f.in_file;
    if (!alone) {
        alone_from_ = 0;
    } else if (alone_from_ == 0) {
        alone_from_ = f.now_ms == 0 ? 1 : f.now_ms;
    }
    if (told_ || f.record == nullptr || !f.still_off) return {};
    if (f.auto_rejoin && f.record->joined) return {};   // (the next start goes back to that game: still matched)
    const bool host = f.connected && f.hosting;
    if (!host && !(alone && f.now_ms >= alone_from_ + kAloneMs)) return {};
    told_ = true;
    return "Mods switched off for " + (f.record->host.empty() ? std::string("the host") : f.record->host) +
           "'s game are still off: they come back at the next start.";
}

Out Matcher::Tick(const Facts& f, const coop::protocol::MatchPlan& plan) {
    Out out = Decide(f, plan);
    if (out.why_not == why_not_) {
        out.why_not.clear();   // (said)
    } else {
        why_not_ = out.why_not;
    }
    return out;
}

Out Matcher::Decide(const Facts& f, const coop::protocol::MatchPlan& plan) {
    Out out;
    if (!f.guest || !f.lists_known) {
        notice_from_ = 0;
        if (!f.guest) {   // (a new session tells its plan again)
            told_.clear();
            told_off_.clear();
            told_waiting_ = false;
            acted_.clear();
        } else {
            out.why_not = "the host's mod list, or this game's own, is not known yet";
        }
        return out;
    }
    const std::string key = Key(plan);
    if (key != told_) {
        told_ = key;
        told_waiting_ = false;
        notice_from_ = 0;
        if (!plan.empty()) {
            for (std::string& l : PlanLines(plan, f.host)) out.lines.push_back(std::move(l));
        }
        if (plan.switches() && f.option_on && f.asked_before && key != acted_) {
            out.lines.push_back("Your mods could not be matched to the host's: switch them in Squadala's Mods tab.");
        }
    }
    if (!plan.switches() || !f.option_on || key == acted_ || f.asked_before) {
        notice_from_ = 0;
        out.why_not = !plan.switches() ? "nothing to switch (the Mods tab lists " +
                                             Count(f.differences, "difference", "differences") + ")"
                      : !f.option_on   ? std::string(kOptionKey) + " is off"
                      : key == acted_  ? std::string("these switches were asked for already in this session")
                                       : std::string("the last match asked for these switches and they did not take");
        return out;
    }
    out.holds_load = true;
    if (!f.at_title) {
        notice_from_ = 0;
        out.why_not = "not at the title";
        if (!told_waiting_) {
            told_waiting_ = true;
            out.lines.push_back("Your mods differ from the host's: they are matched at the title.");
        }
        return out;
    }
    if (notice_from_ == 0) {
        notice_from_ = f.now_ms == 0 ? 1 : f.now_ms;
        std::string what;
        if (!plan.off.empty()) what += Count(plan.off.size(), "mod off", "mods off");
        if (!plan.on.empty()) what += (what.empty() ? "" : ", ") + Count(plan.on.size(), "mod on", "mods on");
        if (told_off_ != key) {
            told_off_ = key;
            if (std::string off = OffLine(f.off_names, f.host); !off.empty()) out.lines.push_back(std::move(off));
        }
        out.lines.push_back("Matching the host's mods (" + what + "): Squadala restarts in 5 s" +
                            (f.refused ? std::string(". Then join again.") : std::string(" and joins again.")) +
                            (f.builds ? " The game may be built again first (5 to 25 minutes)." : ""));
        return out;
    }
    if (f.now_ms >= notice_from_ + kNoticeMs) {
        notice_from_ = 0;
        acted_ = key;
        out.act = true;
    }
    return out;
}

}  // namespace CoopMatchHost
