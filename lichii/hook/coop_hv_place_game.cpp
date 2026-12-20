// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains setup, Phase 2 in the game (coop_hv_place_game.h).

#include "coop_hv_place_game.h"

#include <mutex>
#include <utility>

#include "common/logging.h"
#include "coop/protocol/codec.hpp"
#include "coop_hud.h"
#include "coop_hud_places.h"
#include "coop_hv_place.h"
#include "coop_teleport_game.h"

namespace CoopHvPlaceGame {
namespace {

namespace proto = coop::protocol;

// The entered bits are read again this often (a floor entered in play shows on the Place row within it).
constexpr std::uint64_t kReadEveryMs = 2000;

struct Glue {
    std::mutex mutex;
    CoopHvPlace::Mover mover;
    std::vector<std::string> lines;
    std::optional<std::uint16_t> entered;
    std::string place;   // the started setup's place ("" none, or not started)
    std::string scene;   // our Link's scene ("" not in play)
    std::uint64_t read_ms = 0;
    bool read_once = false;
    std::uint32_t number = 0;             // the last setup told
    std::optional<std::uint32_t> asked;   // the setup whose map change we asked (DropStaleAsk)
};

Glue& TheGlue() {
    static Glue glue;
    return glue;
}

const std::array<std::uint32_t, proto::kHvPlaces.size()>& FloorHashes() {
    static const auto hashes = [] {
        std::array<std::uint32_t, proto::kHvPlaces.size()> h{};
        for (std::size_t i = 0; i < h.size(); ++i) h[i] = proto::flag_hash(CoopHvPlace::FloorsFlag(i));
        return h;
    }();
    return hashes;
}

void Log(const std::vector<std::string>& lines) {
    for (const std::string& l : lines) LOG_INFO(Core, "coop: {}", l);
}

// A map change is held and asked again for a while (CoopTeleport::MapAsk): ours ends with its move (arrived, given up,
// another setup, the session over), never asked later. Called without the lock.
void DropStaleAsk() {
    Glue& g = TheGlue();
    {
        std::lock_guard lock(g.mutex);
        if (!g.asked || (g.mover.Waiting() && *g.asked == g.number)) return;
        g.asked.reset();
    }
    CoopTeleport::DropMapChange("the Heroes vs Villains move is over");
}

void TakeSetup(const proto::HvSetup& s, bool host) {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    g.number = s.number;
    g.place = s.stage == proto::HvStage::started ? s.scene : std::string();
    const bool was = g.mover.Waiting();
    g.mover.Setup(s, host);
    if (!was && g.mover.Waiting()) LOG_INFO(Core, "coop: hv place: #{} to {} at {} once in play", s.number, s.scene, s.start);
}

}  // namespace

void OnSetup(const proto::HvSetup& s, bool host) {
    TakeSetup(s, host);
    DropStaleAsk();
}

void OnWelcome() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    g.mover.NewSession();
    g.place.clear();   // (a new session has no started setup until its HV_SETUP: /round start is not held for the old place)
}

void OnDisconnect() {
    Glue& g = TheGlue();
    {
        std::lock_guard lock(g.mutex);
        g.mover.Drop();   // (a rejoin to this session keeps what was moved; a new session's WELCOME clears it)
        g.entered.reset();
        g.place.clear();
    }
    DropStaleAsk();
}

void Frame(const std::optional<coop::host::PlayerReading>& reading, const ReadUInt* read_uint, std::uint64_t now_ms) {
    Glue& g = TheGlue();
    const bool in_play = reading.has_value() && reading->scene.has_value();
    {
        std::lock_guard lock(g.mutex);
        g.scene = in_play ? *reading->scene : std::string();
    }
    // This save's entered dungeons: only with Link in play (the title and file select hold no save of ours yet).
    if (!in_play || read_uint == nullptr) {
        std::lock_guard lock(g.mutex);
        g.entered.reset();
        g.read_once = false;
    } else if (!g.read_once || now_ms - g.read_ms >= kReadEveryMs) {
        const auto& hashes = FloorHashes();
        const std::optional<std::uint16_t> bits =
            CoopHvPlace::Entered([&](std::size_t i) { return (*read_uint)(hashes[i]); });
        std::lock_guard lock(g.mutex);
        g.entered = bits;
        g.read_ms = now_ms;
        g.read_once = true;
    }
    CoopHvPlace::Mover::Facts f;
    f.in_play = in_play;
    if (in_play) {
        f.scene = *reading->scene;
        f.busy = reading->event_running.value_or(false) || reading->in_menu.value_or(false);
        f.link = reading->link_actor;
    }
    f.now_ms = now_ms;
    CoopHvPlace::Mover::Step step;
    {
        std::lock_guard lock(g.mutex);
        if (!g.mover.Waiting()) return;
        step = g.mover.Frame(f);
    }
    DropStaleAsk();   // (arrived or given up: before any new ask below)
    Log(step.log);
    if (step.ask && CoopTeleport::LentGearScene(f.scene)) {
        // design-darklink-black-after-win-0144: no map change out of a rematch stage (its lent gear would be kept)
        std::lock_guard lock(g.mutex);
        step = g.mover.Refused("we are in a boss rematch stage");
        Log(step.log);
    } else if (step.ask && !CoopTeleport::MapChange(step.scene, step.start)) {
        std::lock_guard lock(g.mutex);
        step = g.mover.Refused();
        Log(step.log);
    } else if (step.ask) {
        std::lock_guard lock(g.mutex);
        g.asked = g.number;
    }
    if (!step.chat.empty()) {
        std::lock_guard lock(g.mutex);
        if (g.lines.size() < 8) g.lines.push_back(std::move(step.chat));
    }
}

std::string RoundHeld() {
    std::string place, scene;
    {
        Glue& g = TheGlue();
        std::lock_guard lock(g.mutex);
        place = g.place;
        scene = g.scene;
    }
    const auto row = proto::hv_place_row(place);
    if (!row) return {};
    return CoopHvPlace::RoundOutsideLine(place, scene, Names()[*row]);
}

std::vector<std::string> TakeLines() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    return std::exchange(g.lines, {});
}

std::optional<std::uint16_t> Entered() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    return g.entered;
}

std::array<std::string, proto::kHvPlaces.size()> Names() {
    std::array<std::string, proto::kHvPlaces.size()> out;
    for (std::size_t i = 0; i < out.size(); ++i) {
        const std::string scene(proto::kHvPlaces[i].scene);
        std::string name = CoopHud::PlaceName(scene);
        // (PlaceName falls back to the scene name made readable: the table's name reads better then)
        out[i] = name.empty() || name == CoopHudPlaces::Readable(scene) ? std::string(proto::kHvPlaces[i].name)
                                                                         : std::move(name);
    }
    return out;
}

}  // namespace CoopHvPlaceGame
