// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_hv_setup.h"

#include <algorithm>
#include <set>

namespace CoopHvSetup {
namespace proto = coop::protocol;

namespace {
// The text of the "hv" object in a manifest ("" none): from "hv": { to its closing brace (it holds no other object).
std::string_view HvPart(std::string_view text) {
    const std::size_t key = text.find("\"hv\"");
    if (key == std::string_view::npos) return {};
    const std::size_t open = text.find('{', key);
    if (open == std::string_view::npos) return {};
    const std::size_t close = text.find('}', open);
    if (close == std::string_view::npos) return {};
    return text.substr(open, close - open + 1);
}

bool SaysTrue(std::string_view hv, std::string_view key) {
    const std::size_t at = hv.find("\"" + std::string(key) + "\"");
    if (at == std::string_view::npos) return false;
    const std::size_t colon = hv.find(':', at);
    if (colon == std::string_view::npos) return false;
    const std::size_t value = hv.find_first_not_of(" \t\r\n", colon + 1);
    return value != std::string_view::npos && hv.substr(value, 4) == "true";
}
}  // namespace

proto::HvReady PackReport(const std::vector<std::string>& manifests) {
    bool spirit = false;
    bool any = false;
    std::set<std::string_view> kinds;
    for (const std::string& m : manifests) {
        const std::string_view hv = HvPart(m);
        if (hv.empty()) continue;
        any = true;
        spirit = spirit || SaysTrue(hv, "spirit");
        for (const std::string_view kind : proto::kHvKinds) {
            if (hv.find("\"" + std::string(kind) + "\"") != std::string_view::npos) kinds.insert(kind);
        }
    }
    proto::HvReady r;
    if (spirit) r.bits |= proto::kHvReadySpirit;
    r.kinds_missing = static_cast<std::uint8_t>(proto::kHvKinds.size() - kinds.size());
    if (any && r.kinds_missing == 0) r.bits |= proto::kHvReadyKinds;
    return r;
}

std::string SetupLine(const SetupFacts& f) {
    const proto::HvSettings& s = f.rules;
    std::string line = "hv setup: #" + std::to_string(f.number);
    if (f.staged) line += " ready to start";
    if ((f.flags & proto::kHvSetupTestAlone) != 0) line += " test alone";
    line += " kit " + (f.release.empty() ? std::string("unknown") : f.release);
    line += " protocol " + std::to_string(proto::kProtocolVersion);
    line += " place " + (f.place.empty() ? std::string("world") : f.place);
    line += " sides ";
    for (std::size_t i = 0; i < f.sides.size(); ++i) {
        if (i != 0) line += ",";
        line += f.sides[i].name + (f.sides[i].villain ? "=V" : "=H");
    }
    if (f.sides.empty()) line += "none";
    line += " villains " + (s.villains == 0 ? std::string("auto") : std::to_string(s.villains));
    const int preset = proto::hv_preset_of(s);
    line += " rules " + std::string(preset < 0 ? "Custom" : proto::kHvPresetNames[preset]);
    line += " rounds ";
    if (s.rounds) {
        line += std::string("on ") + (s.goal == proto::RoundGoal::banish ? "banish " : "survive ") +
                std::to_string(s.round_min) + "min";
    } else {
        line += "off";
    }
    line += " difficulty " + (f.difficulty.empty() ? std::string("unknown") : f.difficulty);
    line += " seed " + (f.seed.empty() ? std::string("none") : f.seed);
    line += " mods " + std::to_string(f.mods);
    return line;
}

std::optional<Command> ParseCommand(std::string_view text) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
    if (text != "/hv" && text.substr(0, 4) != "/hv ") return std::nullopt;
    std::string_view rest = text.substr(3);
    const auto next = [&rest] {   // the next space-separated part, lower case
        while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
        const std::size_t end = rest.find(' ');
        std::string part(rest.substr(0, end));
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end);
        for (char& c : part) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        return part;
    };
    const std::string word = next();
    const std::string more = next();
    const bool done = next().empty();
    if (!done) return Command::bad;
    if (word == "start" && more.empty()) return Command::start;
    if (word == "start" && more == "alone") return Command::start_alone;
    if (word == "stop" && more.empty()) return Command::stop;
    return Command::bad;
}

std::string NotHostLine(Command c) {
    switch (c) {
    case Command::start:
    case Command::start_alone: return "Only the host can start Heroes vs Villains.";
    case Command::stop: return "Only the host can stop Heroes vs Villains.";
    case Command::bad: break;
    }
    return {};
}

std::string FirstFail(const proto::HvPreflight& p, std::uint8_t flags, std::uint8_t self,
                      const std::function<std::string(std::uint8_t)>& name_of) {
    for (const auto& c : p.players) {
        if (c.player == self && c.bits != 0) return proto::hv_check_line(proto::hv_first_bit(c.bits), "", true);
    }
    std::uint8_t session = p.session;
    if ((flags & proto::kHvSetupTestAlone) != 0) session &= static_cast<std::uint8_t>(~proto::kHvSessionAlone);
    if (session != 0) return proto::hv_session_line(static_cast<std::uint8_t>(proto::hv_first_bit(session)));
    for (const auto& c : p.players) {
        if (c.bits != 0) return proto::hv_check_line(proto::hv_first_bit(c.bits), name_of(c.player), false);
    }
    return {};
}

std::vector<std::string> OwnLines(const proto::HvPreflight& p, std::uint8_t self) {
    std::vector<std::string> out;
    for (const auto& c : p.players) {
        if (c.player != self) continue;
        for (std::uint16_t bit = 1; bit <= proto::kHvCheckAll; bit = static_cast<std::uint16_t>(bit << 1)) {
            if ((c.bits & bit) == 0) continue;
            std::string line = proto::hv_check_line(bit, "", true);
            if (std::find(out.begin(), out.end(), line) == out.end()) out.push_back(std::move(line));
        }
    }
    return out;
}

}  // namespace CoopHvSetup
