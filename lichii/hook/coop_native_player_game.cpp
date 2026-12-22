// SPDX-License-Identifier: GPL-3.0-or-later
// The real second Player, the hook's side (coop_native_player_game.h).

#include "coop_native_player_game.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <string_view>
#include <variant>
#include <vector>

#include <fmt/format.h>

#include "common/logging.h"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop_body_count.h"
#include "coop_camera.h"
#include "coop_native_guard.h"
#include "coop_native_input.h"
#include "coop_native_player.h"
#include "coop_objects.h"
#include "coop_puppet.h"

namespace CoopNativePlayerGame {
namespace {

namespace proto = coop::protocol;
using CoopNativeInput::View;

struct Glue {
    CoopPlayerInput::WrapsVerdict wraps;  // from Hookshot's world hello (SetWrapsPresent)
    CoopPlayerInput::Wraps input;
    std::mutex mutex;                  // the senders and receivers, and the view below
    CoopNativeInput::Sender sender;
    std::array<CoopNativeInput::Receiver, CoopPlayerInput::Wraps::kMaxPlayers + 1> receivers;
    View ours{};                       // our camera on the ground (present thread writes; network thread reads)
    bool connected = false;
    bool solo_due = false;  // Frame ran since SoloFrame last finished (OnFrame's thread)
};

Glue& TheGlue() {
    static Glue glue;
    return glue;
}

std::uint64_t NowMs() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

// design-native-copies-uses-0144 U1: a copy's buttons read gets only what its player's ConfirmGate gives.
CoopPlayerInput::Frame GiveLive(std::uint8_t number, const CoopPlayerInput::Frame& raw) {
    return CoopNativeInput::TheGates().Give(number, raw, NowMs());
}

using CopyActors = std::array<std::uint64_t, CoopPlayerInput::Wraps::kMaxPlayers + 1>;

// The pad sites' and wraps' list of the other players' real Players, from the Director's slots. Returns each player's
// actor; `left`: any is in the game, or a stray of one.
CopyActors ListCopies(Glue& g, bool on, bool& left) {
    // Which actor is each player's real Player here: every Player_<Age> slot of the Director that has an actor in
    // the game (creating, live or deleting), so none of them ever reads our pad (review of the first run: a copy
    // the wraps did not know got the game's own read, our buttons, and its reads went out as our Link's input).
    // Only a live one that is not parked, in a session with no failure, gets its player's input; the rest a still
    // pad. Their strays (still being deleted) a still pad too.
    CopyActors actors{};
    std::array<bool, CoopPlayerInput::Wraps::kMaxPlayers + 1> parked{};  // row 11 animations: no input then
    std::vector<std::uint64_t> still;
    for (const auto& slot : CoopPuppet::TheDirector().Slots()) {
        if (slot.number < 1 || slot.number > CoopPlayerInput::Wraps::kMaxPlayers) continue;
        still.insert(still.end(), slot.stray_players.begin(), slot.stray_players.end());
        if (slot.actor == 0 || !CoopNativePlayer::IsPlayerActor(slot.actor_name) ||
            (slot.phase != CoopPuppet::Phase::creating && slot.phase != CoopPuppet::Phase::live &&
             slot.phase != CoopPuppet::Phase::deleting)) {
            continue;
        }
        actors[slot.number] = slot.actor;
        parked[slot.number] = slot.parked || slot.horse_seated || slot.phase != CoopPuppet::Phase::live || !on;
    }
    g.input.SetStill(still);
    left = !still.empty();
    static CopyActors gate_actors{};
    for (std::uint8_t n = 1; n <= CoopPlayerInput::Wraps::kMaxPlayers; ++n) {
        g.input.SetParked(n, parked[n]);
        g.input.SetRemote(n, actors[n]);
        // U1: a parked, gone or new copy keeps nothing waiting or held (its queue is cleared the same way).
        if (parked[n] || actors[n] != gate_actors[n]) CoopNativeInput::TheGates().Reset(n);
        gate_actors[n] = actors[n];
        left = left || actors[n] != 0;
    }
    return actors;
}

}  // namespace

bool Switch() {
    static const bool on = [] {
        // Row 438 (owner, Coordinator #250): ON by default from 0.13.2 (carrying players needs it; native-veto keeps
        // co-op talk and chests working); 0/off turns it off. (0.13.0/0.13.1: off unless 1/on, native-off-0130.)
        const char* v = std::getenv("LICHII_COOP_NATIVE_PLAYER");
        if (v == nullptr) return true;
        const std::string_view s(v);
        return !(s == "0" || s == "off" || s == "OFF" || s == "Off");
    }();
    return on;
}

void SetWrapsPresent(bool present) {
    CoopPuppet::SetNativeFail(&Fail);
    if (TheGlue().wraps.Set(present) && Switch()) {  // once per verdict, every world hello may call it
        if (present) {
            LOG_INFO(Core, "coop: native player: this game has the input wraps (patch 0017): a Link with the game's "
                           "own look moves as the game's own Link");
        } else {
            LOG_INFO(Core, "coop: native player: this game has no input wraps (patch 0017): every copy is the plain puppet");
        }
    }
}

bool On() {
    Glue& g = TheGlue();
    // Rows 368/369: and only once our Link ran through the Player's real pad read (patch 0017 r2's sites): a game
    // with the first 0017 alone has wraps 16-19, which never run, so a copy there would read our pad.
    // (fix-carry-refused-custom-models-0144: a failed real Player is that player's alone, CoopPuppet::NativeAllowed's
    // mask; before, one failure turned this off, so every copy was a puppet and every lift refused for the session)
    return Switch() && g.wraps.Present() && g.input.PadSeen();
}

bool Allowed(std::uint8_t number) {
    return number >= 1 && number <= CoopPlayerInput::Wraps::kMaxPlayers && On();
}

void Fail(std::uint8_t number, const std::string& why) {
    LOG_WARNING(Core, "coop: native player: P{}'s real Player {}: P{}'s copy is the plain puppet {} (the other players "
                      "keep theirs)",
                number, why, number, CoopPuppet::NativeRetryText(number));
}

int Wrap(std::uint32_t id, int phase, std::uint64_t* x, const CoopPlayerInput::Guest& guest) {
    Glue& g = TheGlue();
    if (!g.wraps.Present() || !Switch()) return 0;
    return g.input.Wrap(id, phase, x, guest);
}

int PadSite(std::uint32_t id, std::uint64_t* x, CoopPlayerInput::Vregs v, const CoopPlayerInput::Guest& guest,
            const std::function<std::uint64_t(int)>& controller) {
    Glue& g = TheGlue();
    if (!Switch()) return 0;
    return g.input.PadSite(id, x, v, guest, controller);
}

void SetLocalPads(CoopPlayerInput::Wraps::PadOfFn of) {
    TheGlue().input.SetLocalPads(of);
}

void OnEvent(const coop::net::Event& event) {
    Glue& g = TheGlue();
    if (!Switch()) return;
    using coop::net::EventKind;
    if (event.kind == EventKind::player_left) {
        std::lock_guard lock(g.mutex);
        if (event.player <= CoopPlayerInput::Wraps::kMaxPlayers) g.receivers[event.player].Reset();
        CoopNativeInput::TheGates().Reset(static_cast<std::uint8_t>(event.player), true);  // U1: their gate with them
        return;
    }
    if (event.kind != EventKind::message) return;
    const auto* m = std::get_if<proto::PlayerInput>(&event.message);
    if (m == nullptr || m->player_number < 1 || m->player_number > CoopPlayerInput::Wraps::kMaxPlayers) return;
    std::vector<CoopPlayerInput::Frame> frames;
    {
        std::lock_guard lock(g.mutex);
        frames = g.receivers[m->player_number].Accept(*m, g.ours);
    }
    if (!frames.empty()) {
        CoopPuppet::NativeInputHeard(m->player_number);  // fix-native-player-far-fallback-0144: their input is on time
        // U1: their edges wait aside in their gate until their own game confirms a use (the Planner's Enter).
        if (CoopNativeInput::LiveUsesSwitch()) CoopNativeInput::TheGates().Heard(m->player_number, frames, NowMs());
        g.input.Receive(m->player_number, frames);
    }
}

void SoloFrame(const std::function<std::uint64_t()>& link) {
    Glue& g = TheGlue();
    if (!g.solo_due) return;
    // A create still under way or landing late may put a copy in the game that no slot lists yet; one given up on (a
    // late create no longer watched, a stray the game kept) may stay in it with no list at all.
    bool left = false;
    ListCopies(g, false, left);
    for (const auto& slot : CoopPuppet::TheDirector().Slots()) {
        left = left || (slot.number >= 1 && slot.number <= CoopPlayerInput::Wraps::kMaxPlayers &&
                        slot.phase == CoopPuppet::Phase::creating);
    }
    const CoopBodyCount::Counts bodies = CoopBodyCount::Read();
    left = left || bodies.late != 0 || bodies.Leaked() != 0;
    g.input.SetLocalSolo(left, left ? link() : 0);
    g.solo_due = left;
}

void Frame(coop::host::Session* session, std::uint64_t main_base) {
    Glue& g = TheGlue();
    if (!Switch() || !g.wraps.Present()) {
        CoopPuppet::SetNativeAllowed(0);
        CoopNativeGuard::ClearAll();  // no copies: the game's contact queries see only Link (patch 0053)
        return;
    }
    g.input.SetMainBase(main_base);
    // U1 (LICHII_COOP_LIVE_USES, on unless 0/off): words sent and kept, given to a copy only through its gate.
    const bool live_uses = CoopNativeInput::LiveUsesSwitch();
    g.input.SetGive(live_uses ? &GiveLive : nullptr);
    g.input.SetLocal(CoopObjects::OurLinkActor().value_or(0));
    g.input.Tick(static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count()));
    {
        static bool said_pad = false;
        if (!said_pad && g.input.PadSeen()) {
            said_pad = true;
            LOG_INFO(Core, "coop: native player: the Player's pad read (main+0x574ab0) has co-op's sites (patch 0017): "
                           "another player's Link moves by that player's stick and never reads our pad");
        }
    }
    // Players 1 to 16 may get the real Player while connected (Planner::NativeShows decides per player).
    CoopPuppet::SetNativeAllowed(session != nullptr && On() ? 0x1fffeu : 0u);
    std::optional<View> view;
    if (const auto cam = CoopCamera::Latest()) view = CoopNativeInput::ViewOf(cam->clip_from_world);
    bool left = false;
    const CopyActors actors = ListCopies(g, On(), left);
    g.solo_due = true;  // (SoloFrame, once no session is left)
    // Row 11 G1: a player with no real Player in the game here has no copy table listed (the Director lists the
    // present remote ones, coop_puppet.cpp); one still being deleted, or of a failed session, stays listed until
    // its actor is gone, so the game's queries never take it for the player meanwhile.
    for (std::uint8_t n = 1; n <= CoopNativeGuard::kSlots; ++n) {
        if (n > CoopPlayerInput::Wraps::kMaxPlayers || actors[n] == 0) CoopNativeGuard::Clear(n);
    }
    // Rows 368/369: the copies' asks for a controller (wrap 19) got the game's still controller, never our pad. A
    // line when they changed (at most every 5 s); a manager without one, or one that is not still, fails the session.
    {
        static CoopPlayerInput::Wraps::AskCounts said{};
        static std::uint64_t said_ms = 0;
        const auto c = g.input.Asks();
        const auto now_ms = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                           std::chrono::steady_clock::now().time_since_epoch())
                                                           .count());
        if (c.copy_asks != said.copy_asks && now_ms - said_ms >= 5000) {
            LOG_INFO(Core, "coop: native player: wrap 19: {} copy asks for a controller given the game's still "
                           "controller {:#x} (last caller main+{:#x}), {} other asks the game's own; {} not still, {} "
                           "with none",
                     c.copy_asks, c.still, c.last_copy_caller, c.other_asks, c.not_still, c.no_still);
            said = c;
            said_ms = now_ms;
        }
        static std::uint64_t pads_ms = 0;
        static CoopPlayerInput::Wraps::PadCounts said_pads{};
        const auto p = g.input.Pads();
        if (now_ms - pads_ms >= 10000 && (p.copies != said_pads.copies || p.ours != said_pads.ours)) {
            // Rows 368/369 proof line: the pad sites 20-23 seen (all / for another Player than ours) and the copies'
            // moves by their player's stick.
            pads_ms = now_ms;
            said_pads = p;
            LOG_INFO(Core, "coop: native player: pad sites 20-23 calls {} {} {} {}, for copies {} {} {} {} (buttons "
                           "0, camera stick 0), ours {}, copy moves by their stick {}",
                     p.calls[0], p.calls[1], p.calls[2], p.calls[3], p.copies[0], p.copies[1], p.copies[2],
                     p.copies[3], p.ours, p.remote_moves);
        }
        if (c.no_still != 0) Fail(0, "asked for a controller and the game had no still one for it (wrap 19)");
        if (c.not_still != 0) Fail(0, "was given the game's still controller, but it had input (wrap 19)");
    }
    // Row 353: the events a copy asked for that the event-request wrap refused (coop_native_guard.h).
    for (const std::string& line : CoopNativeGuard::TakeRefusedLines()) {
        LOG_INFO(Core, "coop: native player: {}", line);
    }

    auto local = g.input.TakeLocal();
    std::optional<proto::PlayerInput> send;
    {
        std::lock_guard lock(g.mutex);
        g.ours = view.value_or(View{});
        g.sender.SetWords(live_uses);
        for (auto& r : g.receivers) r.SetWords(live_uses);
        if (session == nullptr) {
            if (g.connected) {
                g.sender.Reset();
                for (auto& r : g.receivers) r.Reset();
                CoopNativeInput::TheGates().ResetAll();
                CoopPuppet::ForgetNativeFailures();  // the next session tries every real Player again
            }
            g.connected = false;
            return;
        }
        g.connected = true;
        g.sender.Push(local);
        send = g.sender.Make(g.ours);
    }
    if (send) {
        session->with_client([&](coop::net::Client& client) { client.send(*send); });
    }
}

}  // namespace CoopNativePlayerGame
