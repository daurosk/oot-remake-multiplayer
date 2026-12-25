// SPDX-License-Identifier: GPL-3.0-or-later
//
// Player against player, the emulator side (coop_pvp.h has the rules,
// docs/play-online.md "PvP"). The attacker's game reads its own sword
// swings (the grass sync's foliage cuts) and its own shots' ends (the spawn
// sync) against the other players' Links as presence shows them, and sends
// PVP_HIT; the victim's game decides, gives the hurt to its Link through the
// object walk (CoopObjects::HurtOurLink) and sends PVP_HURT. All of it waits
// on the server's PVP_MODE: off until the host's server says on.

#include "coop_pvp_game.h"

#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <utility>
#include <variant>

#include "common/logging.h"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop_dbno_game.h"
#include "coop_enemy_forms_game.h"
#include "coop_heroes_villains_game.h"
#include "coop_hv_mode.h"
#include "coop_rogue_run.h"
#include "coop_objects.h"
#include "coop_puppet.h"
#include "coop_pvp.h"
#include "coop_pvp_native.h"
#include "coop_pvp_native_game.h"
#include "coop_pvp_stun_game.h"

namespace CoopPvp {
namespace {

namespace proto = coop::protocol;

std::uint64_t SteadyUs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

struct Glue {
    std::mutex mutex;
    Mode mode;                             // network thread writes, under mutex
    std::atomic<bool> on{false};           // mode.on, for any thread
    std::deque<proto::GrassCut> swings;    // present thread, ours
    struct Shot {
        proto::DamageCause cause;
        proto::Vec3 at;
    };
    std::deque<Shot> shots;
    std::deque<proto::PvpHit> hits;        // network thread -> present thread
    std::vector<std::string> lines;        // any thread -> chat box
    Attacker attacker;                     // present thread
    Victim victim;                         // present thread

    void Line(std::string text) {
        if (lines.size() < 32) {
            lines.push_back(std::move(text));
        }
    }
};

Glue& TheGlue() {
    static Glue glue;
    return glue;
}

std::string NameOf(const coop::net::Client& client, std::uint8_t number) {
    if (const auto* p = client.find_player(number); p != nullptr && !p->nickname.empty()) {
        return p->nickname;
    }
    return "P" + std::to_string(number);
}

} // namespace

bool On() {
    if (CoopRogue::RunOn()) return false;   // (design-rogue-core 4.6: no friendly fire in a run, P1)
    return HitsOn(TheGlue().on.load(), CoopHvMode::InForce().on);
}

bool SwitchOn() {
    return TheGlue().on.load();
}

namespace {
std::atomic<std::uint64_t>& SharedLastHurt() {
    static std::atomic<std::uint64_t> last{0};
    return last;
}
} // namespace

void NoteHurt(std::uint64_t server_us) {
    if (server_us != 0) SharedLastHurt().store(server_us, std::memory_order_relaxed);
}


void ForgetHurt() {
    SharedLastHurt().store(0, std::memory_order_relaxed);
}

std::uint64_t LastHurt() {
    return SharedLastHurt().load(std::memory_order_relaxed);
}

namespace {
struct SharedUp {
    std::mutex mutex;
    UpWatch watch;
    bool out = false;  // as last seen (for the log)
};
SharedUp& TheUp() {
    static SharedUp up;
    return up;
}
} // namespace

void SeeOurLink(std::uint8_t status, std::uint64_t server_us) {
    const auto dbno = CoopDbno::Shown();
    // (rca-trial-guest-again-0144 F1: a run's safe window counts as out: no PvP hit between the runs)
    const bool dbno_out = (dbno && (dbno->kind == CoopDbno::View::Kind::downed ||
                                    dbno->kind == CoopDbno::View::Kind::spectating)) ||
                          CoopRogue::TripSafe();
    const bool out = OurLinkOut(dbno_out, CoopObjects::OurLinkLife(), status);
    SharedUp& up = TheUp();
    std::lock_guard lock(up.mutex);
    up.watch.See(out, server_us);
    if (server_us != 0 && out != std::exchange(up.out, out)) {
        LOG_INFO(Core, "coop: pvp: our Link {}", out ? "is down or dead: no PvP hit"
                                                     : "got up: hittable again at once (row 388: no grace)");
    }
}

bool Rising(std::uint64_t server_us) {
    SharedUp& up = TheUp();
    std::lock_guard lock(up.mutex);
    return up.watch.Rising(server_us);
}

bool OnChat(std::string_view text, coop::host::Session& session) {
    const auto command = Parse(text);
    if (!command) {
        return false;
    }
    Glue& g = TheGlue();
    std::string line;
    session.with_client([&](coop::net::Client& client) {
        if (client.state() != coop::net::State::connected) {
            line = "pvp: not connected";
            return;
        }
        Mode now;
        {
            std::lock_guard lock(g.mutex);
            now = g.mode;
        }
        switch (command->kind) {
        case Command::Kind::show:
            line = ModeLine(now, client.player_number(), NameOf(client, now.set_by)) +
                   (client.hosts_rules() ? ". /pvp on or /pvp off changes it" : "");
            return;
        case Command::Kind::bad:
            line = "pvp: /pvp on, /pvp off, or /pvp alone to see it";
            return;
        case Command::Kind::on:
        case Command::Kind::off: {
            if (!client.hosts_rules()) {
                line = "pvp: only the host can change it";
                return;
            }
            const bool want = command->kind == Command::Kind::on;
            if (!client.send(proto::PvpMode{0, want})) {
                line = "pvp: could not be sent";
            }
            // The server's answer (PVP_MODE to everyone) shows the change.
            return;
        }
        }
    });
    if (!line.empty()) {
        std::lock_guard lock(g.mutex);
        g.Line(std::move(line));
    }
    return true;
}

void OnEvent(const coop::net::Event& event, coop::net::Client& client) {
    using coop::net::EventKind;
    Glue& g = TheGlue();
    if (event.kind == EventKind::welcomed || event.kind == EventKind::reconnected ||
        event.kind == EventKind::disconnected) {
        // Each connection starts with PvP off; the server says so when it is on.
        std::lock_guard lock(g.mutex);
        g.mode = Mode{};
        g.on.store(false);
        g.hits.clear();
        return;
    }
    if (event.kind != EventKind::message) {
        return;
    }
    if (const auto* m = std::get_if<proto::PvpMode>(&event.message)) {
        std::lock_guard lock(g.mutex);
        const bool changed = g.mode.on != m->on || m->set_by != 0;
        g.mode = Mode{m->on, m->set_by};
        g.on.store(m->on);
        if (!HitsOn(m->on, CoopHvMode::InForce().on)) {
            g.hits.clear();
        }
        if (changed) {
            g.Line(ModeLine(g.mode, client.player_number(), NameOf(client, m->set_by)));
        }
        LOG_INFO(Core, "coop: pvp: {} (set by {})", m->on ? "on" : "off", m->set_by);
    } else if (const auto* h = std::get_if<proto::PvpHit>(&event.message)) {
        std::lock_guard lock(g.mutex);
        if (HitsOn(g.mode.on, CoopHvMode::InForce().on) && g.hits.size() < 16) {
            g.hits.push_back(*h);
        }
    } else if (const auto* hurt = std::get_if<proto::PvpHurt>(&event.message)) {
        const auto line = HurtLine(*hurt, client.player_number(), NameOf(client, hurt->player_number),
                                   NameOf(client, hurt->attacker));
        // fix-owner5c-u10-nits: a guarded hurt (every receiver gets one per guarded swing) is said throttled.
        static std::atomic<std::uint32_t> guarded_said{0};
        const bool guarded = (hurt->flags & proto::pvp_hurt::guarded) != 0;
        if (const auto n = guarded ? guarded_said.fetch_add(1, std::memory_order_relaxed) + 1 : 1;
            n <= 16 || (n & (n - 1)) == 0) {
            LOG_INFO(Core, "coop: pvp: P{} hurt by P{}: {} (life {}, flags {}{})", hurt->player_number,
                     hurt->attacker, hurt->amount, hurt->life, hurt->flags,
                     guarded ? fmt::format("; {} guarded so far", n) : std::string());
        }
        if (line) {
            std::lock_guard lock(g.mutex);
            g.Line(*line);
        }
    }
}

void OwnSwing(const proto::GrassCut& cut) {
    Glue& g = TheGlue();
    if (!On()) {
        return;
    }
    std::lock_guard lock(g.mutex);
    if (g.swings.size() < 32) {
        g.swings.push_back(cut);
    }
}

void OwnShot(proto::DamageCause cause, const proto::Vec3& at) {
    Glue& g = TheGlue();
    if (!On()) {
        return;
    }
    std::lock_guard lock(g.mutex);
    if (g.shots.size() < 32) {
        g.shots.push_back({cause, at});
    }
}

void Frame(const std::optional<std::string>& scene, const std::optional<coop::host::PlayerReading>& reading,
           coop::host::Session* session, std::uint64_t server_now_us) {
    Glue& g = TheGlue();
    std::deque<proto::GrassCut> swings;
    std::deque<Glue::Shot> shots;
    std::deque<proto::PvpHit> hits;
    {
        std::lock_guard lock(g.mutex);
        swings.swap(g.swings);
        shots.swap(g.shots);
        hits.swap(g.hits);
    }
    if (session == nullptr || !On()) {
        g.attacker.Reset();
        g.victim.Reset();
        return;
    }
    const std::uint64_t now_us = SteadyUs();

    // Who we are, and our own status as we last sent it.
    std::uint8_t self = 0;
    std::uint8_t status = 0;
    session->with_client([&](coop::net::Client& client) {
        self = client.player_number();
        if (const auto* me = client.find_player(self)) {
            status = me->status.value_or(0);
        }
    });
    SeeOurLink(status, server_now_us);  // every frame (gap 10: since when we are up again)

    std::vector<Target> targets;
    for (const auto& r : CoopPuppet::Collect(session, server_now_us)) {
        targets.push_back(Target{r.number, r.scene, r.position, r.status});
    }

    std::vector<proto::Message> send;
    // Ours hitting them.
    if (reading && scene && self != 0) {
        for (const auto& cut : swings) {
            for (auto& h : g.attacker.Swing(cut, reading->position, *scene, self, targets, now_us)) {
                if (!CoopPvpNativeGame::SendsLegacy(h.victim, h.cause)) continue;  // it judges our strikes (gap 8)
                LOG_INFO(Core, "coop: pvp: our sword reached P{} at {:.2f} {:.2f} {:.2f}", h.victim, h.at[0],
                         h.at[1], h.at[2]);
                send.emplace_back(h);
            }
        }
        for (const auto& s : shots) {
            for (auto& h : g.attacker.Shot(s.cause, s.at, reading->position, *scene, self, targets, now_us)) {
                if (!CoopPvpNativeGame::SendsLegacy(h.victim, h.cause)) continue;  // it judges our strikes (gap 8)
                LOG_INFO(Core, "coop: pvp: our shot (cause {}) reached P{}", static_cast<int>(s.cause),
                         h.victim);
                send.emplace_back(h);
            }
        }
    }

    // Theirs hitting us: our game decides.
    if (!hits.empty()) {
        Local local;
        local.self = self;
        local.scene = scene;
        local.status = status;
        // G1 (coop/host/event_owner.hpp): only an event our Link is in. During another player's
        // event replayed here, and while playing the Ocarina, our Link stands in the open and
        // can be hit as usual.
        local.event = reading && coop::host::our_link_in_event(reading->event_running.value_or(false),
                                                               reading->event_whose);
        // fix-hv-combat-0152: with our own enemy form on, the form's life is ours, as for a native strike
        // (coop_pvp_native_game.cpp): an attacker with no body of us yet still sends these, and they emptied the
        // hidden Link's hearts.
        const bool form_on = CoopEnemyFormsGame::OurFormOn();
        const auto form_life = CoopEnemyFormsGame::OurFormLifePair();
        local.life = CoopPvpNative::StrikeLife(
            CoopObjects::OurLinkLife(), form_on,
            form_life ? std::optional<std::int32_t>(form_life->life) : std::nullopt);
        local.rising = Rising(server_now_us);
        if (!reading) {
            local.status |= proto::status::loading;  // no Link to read: a load
        }
        for (auto h : hits) {
            if (CoopPvpNativeGame::DropsLegacy(h.player_number, h.cause)) {
                // PvP on real bodies judges this player's hits (PVP_STRIKE: every weapon, shot, blast and magic,
                // gap 8): this one would count twice.
                LOG_INFO(Core, "coop: pvp: hit from P{} (cause {}) dropped: its strikes are judged natively",
                         h.player_number, static_cast<int>(h.cause));
                continue;
            }
            // sweep-fix-b1: a native attacker's melee 242 takes its weapon's own count, as its strikes do (the 242's
            // fixed sword 2 was double the Kokiri Sword's 1).
            if (const auto own = CoopPvpNativeGame::MeleeAmount(h.player_number, h.cause); own && *own > 0) {
                h.amount = *own;
            }
            Hitter who;
            for (const auto& t : targets) {
                if (t.number == h.player_number) {
                    who = Hitter{t.scene, t.status, true};
                }
            }
            const auto d = g.victim.Hit(h, true, local, who);
            if (!d) {
                continue;
            }
            if (d->take > 0) {
                NoteHurt(server_now_us);  // closes the native gate for this swing (row 309)
                // Row 388: the same swing's strike settles this take instead of taking again (no mercy).
                CoopPvpNativeGame::NoteLegacyTaken(h.player_number, h.cause, d->take, server_now_us);
                if (form_on) {
                    CoopObjects::HurtOurForm(CoopEnemyFormsGame::OurFormActor(),
                                             CoopPvpNative::FormTake(d->take, form_life ? form_life->max : 0), h.at,
                                             h.from);
                    CoopHvGame::NoteFormHit(h.player_number);  // Heroes vs Villains: the killer if the form dies of it
                    CoopEnemyFormsGame::AskReaction();
                    if (CoopPvpStunGame::Struck()) {  // a stunned form flinches and is free, as for a native strike
                        LOG_INFO(Core, "coop: pvp stun: P{}'s hit (cause {}) hit our held form: the stun ends",
                                 h.player_number, static_cast<int>(h.cause));
                    }
                } else {
                    CoopObjects::HurtOurLink(d->take, h.at, h.from);
                }
                local.life = local.life.value_or(0) - d->take;  // (not hurt.life: held to the message's most)
            }
            LOG_INFO(Core, "coop: pvp: hit from P{} ({} quarter hearts): {}", h.player_number, h.amount,
                     d->take > 0 ? "taken" : "kept off (cutscene, menu, load, down or dead)");
            send.emplace_back(d->hurt);
        }
    }

    if (send.empty()) {
        return;
    }
    std::vector<std::string> lines;
    session->with_client([&](coop::net::Client& client) {
        for (const auto& m : send) {
            client.send(m);
            if (const auto* hurt = std::get_if<proto::PvpHurt>(&m)) {
                proto::PvpHurt mine = *hurt;
                mine.player_number = self;
                if (auto line = HurtLine(mine, self, NameOf(client, self), NameOf(client, hurt->attacker))) {
                    lines.push_back(std::move(*line));
                }
            }
        }
    });
    if (!lines.empty()) {
        std::lock_guard lock(g.mutex);
        for (auto& l : lines) {
            g.Line(std::move(l));
        }
    }
}

std::vector<std::string> TakeLines() {
    Glue& g = TheGlue();
    std::lock_guard lock(g.mutex);
    std::vector<std::string> out;
    out.swap(g.lines);
    return out;
}

} // namespace CoopPvp
