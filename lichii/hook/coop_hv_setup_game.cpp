// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains setup on the network (coop_hv_setup_game.h).

#include "coop_hv_setup_game.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <utility>
#include <variant>

#include "common/logging.h"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop/protocol/heroes_villains.hpp"
#include "coop_difficulty.h"
#include "coop_hook.h"
#include "coop_hv_mode.h"
#include "coop_hv_place_game.h"
#include "coop_hv_setup.h"
#include "coop_hv_side_game.h"
#include "coop_mod_share.h"
#include "coop_pack_dir.h"

namespace CoopHvSetupGame {
namespace {

namespace proto = coop::protocol;

struct Glue {
    std::mutex mutex;
    View view;
    std::vector<std::string> lines;
    std::uint8_t asked_flags = 0;       // the flags of the Start under way (view.starting)
    std::vector<std::string> own_told;  // this game's failing lines already in chat (each once until it passes)
    std::string started_line;           // the last Start's "hv setup:" line, as logged (Copy setup)
    std::vector<std::pair<std::uint8_t, std::string>> names;  // the session's players by the last HV_PREFLIGHT

    void Line(std::string text) {
        if (lines.size() < 32) lines.push_back(std::move(text));
    }
};

Glue& TheGlue() {
    static Glue glue;
    return glue;
}

std::string NameOf(const coop::net::Client& client, std::uint8_t number) {
    if (const auto* p = client.find_player(number); p != nullptr && !p->nickname.empty()) return p->nickname;
    return "P" + std::to_string(number);
}

// The pack's report, read once a run from every mod folder's coop_puppet.json (CoopSpawn's PackStandIns reads the same
// files): a pack is installed before the game starts.
proto::HvReady PackReport() {
    static const proto::HvReady report = [] {
        std::vector<std::string> manifests;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(CoopPackDir::ModsDir(), ec), end; !ec && it != end;
             it.increment(ec)) {
            std::ifstream in(it->path() / "coop_puppet.json", std::ios::binary);
            if (!in) continue;
            manifests.emplace_back(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        const proto::HvReady r = CoopHvSetup::PackReport(manifests);
        LOG_INFO(Core, "coop: hv setup: pack report spirit {} kinds missing {} ({} manifests)",
                 (r.bits & proto::kHvReadySpirit) != 0, static_cast<int>(r.kinds_missing), manifests.size());
        return r;
    }();
    return report;
}

std::string Difficulty() {
    const CoopDifficulty::Values v = CoopDifficulty::Now();
    return "life " + std::to_string(v.hp_pct) + "% damage " + std::to_string(v.damage_pct) + "%";
}

// The facts of the "hv setup:" line but the number, flags, place and sides (the same for the logged and the copied line).
CoopHvSetup::SetupFacts Facts(const proto::HvSettings& rules) {
    CoopHvSetup::SetupFacts f;
    f.release = CoopHook::OwnRelease();
    f.rules = rules;
    f.difficulty = Difficulty();
    const CoopModShare::View mods = CoopModShare::Now();
    f.seed = mods.seed;
    f.mods = mods.mods;
    return f;
}

}  // namespace

void OnEvent(const coop::net::Event& event, coop::net::Client& client) {
    using coop::net::EventKind;
    Glue& g = TheGlue();
    if (event.kind == EventKind::welcomed || event.kind == EventKind::reconnected ||
        event.kind == EventKind::disconnected) {
        {
            std::lock_guard lock(g.mutex);
            g.view = View{};
            g.own_told.clear();
            g.started_line.clear();
            g.names.clear();
            g.view.self = event.kind == EventKind::disconnected ? 0 : client.player_number();
        }
        // Phase 2's place move: a new session numbers its setups again; a reconnect keeps what was moved.
        if (event.kind == EventKind::welcomed) CoopHvPlaceGame::OnWelcome();
        if (event.kind == EventKind::disconnected) CoopHvPlaceGame::OnDisconnect();
        // Each connection: what this game's pack holds for the mode, so the host's page can check it.
        if (event.kind != EventKind::disconnected && !client.send(PackReport())) {
            LOG_WARNING(Core, "coop: hv setup: HV_READY not sent");
        }
        return;
    }
    if (event.kind != EventKind::message) return;
    if (const auto* s = std::get_if<proto::HvSetup>(&event.message)) {
        CoopHvMode::OnSetup(*s);
        CoopHvPlaceGame::OnSetup(*s, client.is_host());   // (Phase 2: a started setup's place, once per number)
        std::string line;
        {
            std::lock_guard lock(g.mutex);
            g.view.stage = s->stage;
            g.view.number = s->number;
            g.view.starting = false;
        }
        if (s->stage == proto::HvStage::started) {
            CoopHvSetup::SetupFacts f = Facts(CoopHvMode::InForce());
            f.number = s->number;
            f.flags = s->flags;
            f.place = s->scene;
            for (const auto& p : client.players()) {
                f.sides.push_back({NameOf(client, p.number), CoopHvSideGame::PickOf(p.number) == proto::HvSide::villain});
            }
            line = CoopHvSetup::SetupLine(f);
        } else {
            line = "hv setup: #" + std::to_string(s->number) +
                   (s->stage == proto::HvStage::staged ? " ready to start" : " off");
        }
        LOG_INFO(Core, "coop: {}", line);
        std::lock_guard lock(g.mutex);
        if (s->stage == proto::HvStage::started) g.started_line = line;
        g.Line(std::move(line));
    } else if (const auto* p = std::get_if<proto::HvPreflight>(&event.message)) {
        std::lock_guard lock(g.mutex);
        const std::uint8_t self = client.player_number();
        for (const std::string& fail :
             CoopHvSetup::NewFails(g.view.preflight ? &*g.view.preflight : nullptr, *p,
                                   [&](std::uint8_t n) { return NameOf(client, n); })) {
            LOG_INFO(Core, "coop: {}", fail);
        }
        // Once per failing check: the line in this player's chat, with what to change.
        const std::vector<std::string> own = CoopHvSetup::OwnLines(*p, self);
        std::vector<std::string> said;   // (told by this very check: a refused Start's reason is not said twice)
        for (const std::string& line : own) {
            if (std::find(g.own_told.begin(), g.own_told.end(), line) != g.own_told.end()) continue;
            g.Line("Heroes vs Villains: your game is not ready: " + line);
            said.push_back(line);
        }
        g.own_told = own;
        // A Start of ours under way: the server answers a refused one with the check alone, so its reason is said here.
        if (g.view.starting) {
            std::string why = CoopHvSetup::FirstFail(*p, g.asked_flags, self,
                                                     [&](std::uint8_t n) { return NameOf(client, n); });
            // (a check that passes is a recheck sent before our Start came: the Start's own answer is still to come)
            g.view.starting = why.empty();
            if (!why.empty() && std::find(said.begin(), said.end(), why) == said.end()) g.Line(std::move(why));
        }
        g.names.clear();
        for (const auto& c : p->players) g.names.emplace_back(c.player, NameOf(client, c.player));
        g.view.preflight = *p;
        g.view.self = self;
    }
}

std::vector<std::string> TakeLines() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    return std::exchange(g.lines, {});
}

View Now() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    View v = g.view;
    v.stage = CoopHvMode::Stage();
    return v;
}

namespace {
bool Ask(coop::host::Session& session, proto::HvStage stage, std::uint8_t flags) {
    bool sent = false;
    session.with_client([&](coop::net::Client& client) {
        if (client.state() != coop::net::State::connected) return;
        sent = client.send(proto::HvSetup{stage, 0, flags, {}, {}});
    });
    if (sent) {
        Glue& g = TheGlue();
        std::lock_guard lock(g.mutex);
        g.view.starting = stage == proto::HvStage::started;
        g.asked_flags = flags;
    }
    LOG_INFO(Core, "coop: hv setup: {} asked ({})", stage == proto::HvStage::started ? "start" : "stop",
             sent ? "sent" : "not connected");
    return sent;
}
}  // namespace

bool Start(coop::host::Session& session, std::uint8_t flags) { return Ask(session, proto::HvStage::started, flags); }

bool OnChat(std::string_view text, coop::host::Session& session) {
    const std::optional<CoopHvSetup::Command> command = CoopHvSetup::ParseCommand(text);
    if (!command) return false;
    using Kind = CoopHvSetup::Command;
    std::string line;
    const View v = Now();
    bool guest = false;
    session.with_client([&](coop::net::Client& client) {
        guest = client.state() == coop::net::State::connected && !client.is_host();
    });
    if (guest && *command != Kind::bad) {
        line = CoopHvSetup::NotHostLine(*command);
    } else if (*command == Kind::start || *command == Kind::start_alone) {
        if (v.stage == proto::HvStage::off) {
            line = "Heroes vs Villains is off: turn it on first (Host a game or Game modes > Heroes vs Villains).";
        } else if (v.stage == proto::HvStage::started) {
            line = "Heroes vs Villains is already running.";
        } else if (Start(session, *command == Kind::start_alone ? proto::kHvSetupTestAlone : 0)) {
            line = "Heroes vs Villains: starting...";
        } else {
            line = "Not connected.";
        }
    } else if (*command == Kind::stop) {
        if (v.stage != proto::HvStage::started) {
            line = "Heroes vs Villains is not running.";
        } else {
            line = Stop(session) ? "Heroes vs Villains: stopping..." : "Not connected.";
        }
    } else {
        line = "Use /hv start, /hv start alone or /hv stop (the host).";
    }
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    g.Line(std::move(line));
    return true;
}
bool Stop(coop::host::Session& session) { return Ask(session, proto::HvStage::staged, 0); }

std::string CopyLine() {
    const proto::HvStage stage = CoopHvMode::Stage();
    std::vector<std::pair<std::uint8_t, std::string>> names;
    std::uint32_t number = 0;
    {
        Glue& g = TheGlue();
        std::lock_guard lock(g.mutex);
        if (stage == proto::HvStage::started) return g.started_line;
        if (stage != proto::HvStage::staged) return {};
        names = g.names;
        number = g.view.number;
    }
    // Staged: the values Start would use now (the host's kept place, the sides so far).
    const proto::HvSettings wanted = CoopHvMode::Wanted();
    CoopHvSetup::SetupFacts f = Facts(wanted);
    f.number = number;
    f.staged = true;
    f.place = wanted.place;
    for (const auto& [n, name] : names) {
        f.sides.push_back({name, CoopHvSideGame::PickOf(n) == proto::HvSide::villain});
    }
    return CoopHvSetup::SetupLine(f);
}

}  // namespace CoopHvSetupGame
