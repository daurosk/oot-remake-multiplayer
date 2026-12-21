// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_local_start.h"

#include <algorithm>
#include <cctype>
#include <charconv>

#include "coop_title_menu.h"

namespace CoopLocalStart {

namespace {

std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::vector<int> Numbers(std::string_view text, int lowest = 2) {
    std::vector<int> out;
    std::size_t at = 0;
    while (at <= text.size()) {
        const std::size_t comma = std::min(text.find(',', at), text.size());
        const std::string_view part = CoopTitleMenu::Trim(text.substr(at, comma - at));
        int n = 0;
        if (!part.empty() && std::from_chars(part.data(), part.data() + part.size(), n).ec == std::errc{} && n >= lowest &&
            n <= 9) {
            out.push_back(n);
        }
        at = comma + 1;
    }
    return out;
}

// "2, 3, 4" (row R2's lines: shorter than List's "and", so four players fit a list line)
std::string Commas(const std::vector<int>& players) {
    std::string out;
    for (std::size_t i = 0; i < players.size(); ++i) out += (i == 0 ? "" : ", ") + std::to_string(players[i]);
    return out;
}

bool Has(const std::vector<int>& players, int p) {
    return std::find(players.begin(), players.end(), p) != players.end();
}

std::string List(const std::vector<int>& players) {
    std::string out;
    for (std::size_t i = 0; i < players.size(); ++i) {
        out += (i == 0 ? "" : i + 1 == players.size() ? " and " : ", ") + std::to_string(players[i]);
    }
    return out;
}

// One argument for powershell -File: in quotes, a quote inside doubled backslashes before it (CommandLineToArgvW's
// rules; a folder name with spaces, "OOT REMAKE", stays one argument).
std::string Quoted(const std::string& arg) {
    std::string out = "\"";
    std::size_t slashes = 0;
    for (const char c : arg) {
        if (c == '\\') {
            ++slashes;
            continue;
        }
        if (c == '"') {
            out.append(slashes * 2 + 1, '\\');
        } else {
            out.append(slashes, '\\');
        }
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, '\\');   // (before the closing quote)
    out += '"';
    return out;
}

std::string Utf8(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

std::string ShellPath(const std::filesystem::path& p) {   // (a word of the Linux line: always '/')
    const auto u = p.generic_u8string();
    return std::string(u.begin(), u.end());
}

}  // namespace

int PlayerOf(const std::filesystem::path& game_dir) {
    std::filesystem::path dir = game_dir;
    if (!dir.empty() && !dir.has_filename()) dir = dir.parent_path();   // (a trailing slash)
    const std::string leaf = Lower(Utf8(dir.filename()));
    const std::string parent = Lower(Utf8(dir.parent_path().filename()));
    if (parent != "local-players" || leaf.size() != 7 || leaf.rfind("player", 0) != 0) return 1;
    const char d = leaf[6];
    return d >= '2' && d <= '9' ? d - '0' : 1;
}

int ThisPlayer(const std::filesystem::path& game_dir, const char* profile) {
    if (profile == nullptr || *profile == 0) return PlayerOf(game_dir);
    const int p = PlayerOfProfile(profile);
    return p >= 2 ? p : 1;
}

std::filesystem::path ProfileOf(const std::filesystem::path& profile, int player) {
    std::filesystem::path dir = profile;
    if (!dir.empty() && !dir.has_filename()) dir = dir.parent_path();   // (a trailing slash)
    std::string leaf = "profile";
    if (player >= 2 && player <= 9) leaf += static_cast<char>('A' + player - 1);
    return dir.parent_path() / leaf;
}

std::filesystem::path PlayerCoopIni(const std::filesystem::path& game_dir, const char* profile, int player) {
    if (profile != nullptr && *profile != 0) return ProfileOf(std::filesystem::path(profile), player) / "squadala" / "coop.ini";
    return game_dir / "local-players" / ("player" + std::to_string(player)) / "coop.ini";
}

std::optional<Session> SessionOf(std::string_view coop_ini) {
    std::string server(CoopTitleMenu::Trim(CoopTitleMenu::IniGet(coop_ini, "server").value_or("")));
    std::optional<std::uint16_t> port;
    if (const auto colon = server.rfind(':'); colon != std::string::npos && server.find(':') == colon) {
        port = CoopTitleMenu::ParsePort(server.substr(colon + 1));
        server.resize(colon);
    } else {
        port = CoopTitleMenu::ParsePort(CoopTitleMenu::IniGet(coop_ini, "port").value_or(""));
    }
    if ((server != "127.0.0.1" && Lower(server) != "localhost") || !port) return std::nullopt;
    Session s;
    s.port = *port;
    s.password = std::string(CoopTitleMenu::Trim(CoopTitleMenu::IniGet(coop_ini, "password").value_or("")));
    if (s.password.empty()) return std::nullopt;   // (a local session always has one)
    return s;
}

int GamesListed(std::string_view text) {
    int most = 0;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        const std::string_view line = CoopTitleMenu::Trim(text.substr(at, end - at));
        if (line.size() >= 3 && line[0] >= '2' && line[0] <= '9' && line[1] == '=') most = std::max(most, line[0] - '0');
        at = end + 1;
    }
    return most;
}

std::optional<Result> ParseResult(std::string_view text) {
    const auto started = CoopTitleMenu::IniGet(text, "started");
    if (!started) return std::nullopt;   // (not written yet, or not the launcher's)
    Result r;
    r.started = Numbers(*started);
    r.running = Numbers(CoopTitleMenu::IniGet(text, "running").value_or(""));
    r.failed = Numbers(CoopTitleMenu::IniGet(text, "failed").value_or(""));
    r.restart = Numbers(CoopTitleMenu::IniGet(text, "restart").value_or(""), 1);
    r.restarted = Numbers(CoopTitleMenu::IniGet(text, "restarted").value_or(""), 1);
    r.lost = Numbers(CoopTitleMenu::IniGet(text, "lost").value_or(""), 1);
    r.notrefit = Numbers(CoopTitleMenu::IniGet(text, "notrefit").value_or(""), 1);
    r.problem = std::string(CoopTitleMenu::Trim(CoopTitleMenu::IniGet(text, "problem").value_or("")));
    return r;
}

std::optional<std::string> ParseWorking(std::string_view text) {
    if (CoopTitleMenu::IniGet(text, "started")) return std::nullopt;   // (the answer is there)
    const auto working = CoopTitleMenu::IniGet(text, "working");
    if (!working) return std::nullopt;
    std::string line(CoopTitleMenu::Trim(*working));
    if (line.size() > kWorkingChars) line = line.substr(0, kWorkingChars - 3) + "...";
    return line;
}

std::optional<int> ParsePlayer1Pad(std::string_view text) {
    const auto v = CoopTitleMenu::IniGet(text, "pad1");
    if (!v) return std::nullopt;
    const std::string_view s = CoopTitleMenu::Trim(*v);
    if (Lower(std::string(s)) == "none") return -1;
    int n = 0;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
    if (ec != std::errc{} || end != s.data() + s.size() || n < 1 || n > 8) return std::nullopt;   // (pad_sdl.c MAX_PADS)
    return n;
}

Waited WaitVerdict(std::uint64_t now_ms, std::uint64_t heard_ms, Launcher launcher) {
    if (launcher == Launcher::kEnded) return Waited::kGone;
    const std::uint64_t quiet = now_ms > heard_ms ? now_ms - heard_ms : 0;
    return quiet > (launcher == Launcher::kRunning ? kHungMs : kAnswerMs) ? Waited::kSilent : Waited::kWait;
}

std::string ResultNote(const Result& r) {
    // (a native list line holds 46 letters: the most important first, the problem line in the page's help)
    if (!r.lost.empty()) return "Did not come back: player " + Commas(r.lost) + ".";
    if (!r.failed.empty()) return "Did not start: player " + List(r.failed) + ".";
    if (!r.restart.empty()) {
        // (every player loses what they did since their last save: the ask names them all)
        return Has(r.restart, 1) ? std::string("Everyone save, then Yes: all games restart.")
                                 : "Everyone save, then Yes: restarts " + Commas(r.restart) + ".";
    }
    if (!r.restarted.empty()) {
        return r.started.empty() ? "Restarted to fit: player " + Commas(r.restarted) + "."
                                 : "Restarted " + Commas(r.restarted) + "; started " + Commas(r.started) +
                                       ". They join soon.";
    }
    if (!r.started.empty()) return "Started: player " + List(r.started) + ". They join soon.";
    if (!r.notrefit.empty()) return "Placed; not refit: " + Commas(r.notrefit) + " (see help).";
    if (!r.running.empty()) return "Windows placed.";
    return r.problem.empty() ? std::string("No game was started.") : std::string("Not started: see Start's help.");
}

std::string ResultHelp(const Result& r) {
    std::string out;
    const auto add = [&out](const std::string& s) { out += (out.empty() ? "" : " ") + s; };
    if (Has(r.restart, 1)) {
        add("When all games restart, each takes its part's picture again; a picture a player chose in the game comes "
            "back if they choose it again.");
    }
    if (Has(r.notrefit, 1)) add("Restart Squadala to refit game 1.");
    std::vector<int> others;
    for (const int p : r.notrefit) {
        if (p != 1) others.push_back(p);
    }
    if (!others.empty()) {
        const bool one = others.size() == 1;
        add(std::string(one ? "Game " : "Games ") + List(others) +
            (one ? " was not started by this Place or its player chose its own picture: close it"
                 : " were not started by this Place or their players chose their own picture: close one") +
            " and press Start missing games to refit it.");
    }
    return out;
}

Ask ParseAsk(std::string_view text) {
    Ask a;
    text = CoopTitleMenu::Trim(text);
    const std::size_t space = std::min(text.find(' '), text.size());
    std::from_chars(text.data(), text.data() + space, a.games);
    if (space < text.size()) a.reshape = Numbers(text.substr(space + 1), 1);
    return a;
}

bool AutoPlace::Step(std::uint64_t now_ms, int joined, bool allowed) {
    if (!seen_ || !allowed) {   // (the first count, or one the launcher's own order may still change: the new lowest)
        seen_ = true;
        lowest_ = last_ = joined;
        since_ms_ = now_ms;
        return false;
    }
    if (joined != last_) {
        last_ = joined;
        since_ms_ = now_ms;
    }
    lowest_ = std::min(lowest_, joined);
    if (joined <= lowest_ || now_ms - since_ms_ < kSettleMs) return false;
    lowest_ = joined;   // (one order a rise: the next needs a drop and a rise again)
    return true;
}

std::string NewPassword(std::uint64_t seed) {
    static constexpr char kLetters[] = "abcdefghijkmnpqrstuvwxyz23456789";
    std::uint64_t x = seed ? seed : 0x9e3779b97f4a7c15ull;
    std::string out;
    for (int i = 0; i < 12; ++i) {
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;   // (xorshift: a password nobody types, only this PC's games read)
        out += kLetters[x % (sizeof kLetters - 1)];
    }
    return out;
}

bool RestartWanted(const char* aspect, const char* local_host) {
    const auto set = [](const char* v) { return v != nullptr && *v != 0; };
    return !set(aspect) && !set(local_host);
}

std::string CommandLine(const std::filesystem::path& kit, const std::filesystem::path& exe, int players,
                        const Session& session, std::uint32_t host_pid, const std::filesystem::path& result,
                        const LineFlags& flags) {
    const std::filesystem::path script = kit / "scripts" / kScript;
    std::string out = "powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -WindowStyle Hidden -File ";
    out += Quoted(Utf8(script));
    out += " -Kit " + Quoted(Utf8(kit));
    out += " -Exe " + Quoted(Utf8(exe));
    out += " -Players " + std::to_string(std::clamp(players, 2, 4));
    out += " -Port " + std::to_string(session.port);
    out += " -Password " + Quoted(session.password);
    out += " -HostPid " + std::to_string(host_pid);
    out += " -Result " + Quoted(Utf8(result));
    if (flags.place_only) {
        out += " -PlaceOnly";   // (nothing started or restarted: -Restart and -Reshape never with it)
    } else {
        if (flags.restart && host_pid != 0) out += " -Restart";
        if (!flags.reshape.empty()) {
            std::string list;
            for (const int p : flags.reshape) list += (list.empty() ? "" : ",") + std::to_string(p);
            out += " -Reshape " + Quoted(list);
        }
    }
    if (flags.keep_host) out += " -KeepHost";
    return out;
}

LauncherLines Lines(const std::filesystem::path& kit, const std::filesystem::path& exe, int players,
                    const Session& session, std::uint32_t host_pid, const std::filesystem::path& result,
                    LineFlags flags) {
    LauncherLines out;
#ifdef _WIN32
    flags.keep_host = false;
    out.line = CommandLine(kit, exe, players, session, host_pid, result, flags);
    flags.keep_host = true;
    out.in_job = CommandLine(kit, exe, players, session, host_pid, result, flags);
#else
    flags.keep_host = false;
    out.line = ShellLine(ShellArgs(kit, exe, players, session, host_pid, result, flags));
    flags.keep_host = true;
    out.in_job = ShellLine(ShellArgs(kit, exe, players, session, host_pid, result, flags));
#endif
    return out;
}

std::filesystem::path ShellScript(const std::filesystem::path& kit) {
    std::filesystem::path data = kit;
    if (!data.has_filename()) data = data.parent_path();   // ("<kit>/data/")
    return data.parent_path() / "scripts" / kShellScript;
}

std::vector<std::string> ShellArgs(const std::filesystem::path& kit, const std::filesystem::path& exe, int players,
                                   const Session& session, std::uint32_t host_pid, const std::filesystem::path& result,
                                   const LineFlags& flags) {
    std::vector<std::string> out = {"bash", ShellPath(ShellScript(kit)), "--add", "--exe", ShellPath(exe), "--players",
                                    std::to_string(std::clamp(players, 2, 4)), "--port", std::to_string(session.port),
                                    "--password", session.password, "--host-pid", std::to_string(host_pid),
                                    "--result", ShellPath(result)};
    if (flags.place_only) {
        out.emplace_back("--place-only");   // (as -PlaceOnly: never with --restart or --reshape)
    } else {
        if (flags.restart && host_pid != 0) out.emplace_back("--restart");
        if (!flags.reshape.empty()) {
            std::string list;
            for (const int p : flags.reshape) list += (list.empty() ? "" : ",") + std::to_string(p);
            out.emplace_back("--reshape");
            out.push_back(list);
        }
    }
    if (flags.keep_host) out.emplace_back("--keep-host");
    return out;
}

std::string ShellLine(const std::vector<std::string>& args) {
    std::string out;
    for (const std::string& a : args) {
        if (!out.empty()) out += ' ';
        out += '\'';
        for (const char c : a) {
            if (c == '\'') {
                out += "'\\''";
            } else {
                out += c;
            }
        }
        out += '\'';
    }
    return out;
}

std::vector<std::string> SplitShellLine(std::string_view line) {
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && line[i] == ' ') ++i;
        if (i >= line.size()) break;
        std::string word;
        while (i < line.size() && line[i] != ' ') {
            const char c = line[i];
            if (c == '\'') {   // ('...': every character as it is, up to the next ')
                const std::size_t end = line.find('\'', i + 1);
                if (end == std::string_view::npos) return {};
                word.append(line.substr(i + 1, end - i - 1));
                i = end + 1;
            } else if (c == '\\') {   // (only the \' of '\'')
                if (i + 1 >= line.size() || line[i + 1] != '\'') return {};
                word += '\'';
                i += 2;
            } else if (c == '"' || c == '$' || c == '`' || c == '\t' || c == '\n') {
                return {};   // (nothing ShellLine writes: never read as a shell would)
            } else {
                word += c;
                ++i;
            }
        }
        out.push_back(std::move(word));
    }
    return out;
}

}  // namespace CoopLocalStart
