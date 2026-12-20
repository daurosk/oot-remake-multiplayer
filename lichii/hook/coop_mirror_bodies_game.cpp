// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_mirror_bodies_game.h"

#include <chrono>
#include <cstdlib>
#include <mutex>
#include <set>
#include <utility>

#include "common/logging.h"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop_boss_native.h"
#include "coop_race_mode.h"

namespace CoopMirrorBodiesGame {
namespace {

namespace mb = CoopMirrorBodies;
namespace proto = coop::protocol;

constexpr std::uint64_t kOursFreshMs = 500;  // our walk's word on our Dark Link is good this long

std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

void Say(const std::string& text) {
    LOG_INFO(Core, "coop: dark link bodies: {}", text);
}

bool ShowSwitch() {
    static const bool on = [] {
#ifdef _WIN32
        char* value = nullptr;
        std::size_t size = 0;
        if (_dupenv_s(&value, &size, "LICHII_COOP_DARKLINK_SHOW") != 0 || value == nullptr) {
            return true;
        }
        const bool v = mb::ShowSwitch(value);
        std::free(value);
        return v;
#else
        const char* value = std::getenv("LICHII_COOP_DARKLINK_SHOW");
        return value == nullptr || mb::ShowSwitch(value);
#endif
    }();
    return on;
}

struct Shared {
    std::mutex mutex;  // everything below
    std::optional<mb::Ours> ours;
    std::uint64_t ours_ms = 0;  // when the walk last told it (an older one is none: the walk stopped, a load)
    mb::Bodies bodies;
    std::vector<mb::Show> wanted;
    std::vector<std::string> lines;  // OnEvent's, said by Frame
};

Shared& TheShared() {
    static Shared s;
    return s;
}

struct FrameSide {
    mb::Sender sender;
    std::set<std::pair<std::uint8_t, std::uint32_t>> shown;  // (player, epoch) planned last frame
    bool off_said = false;
};

FrameSide& TheFrameSide() {
    static FrameSide f;
    return f;
}

}  // namespace

bool On() {
    return ShowSwitch() && CoopBossNative::TheTable().MirrorOn();
}

void SetOurs(std::optional<mb::Ours> ours) {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    s.ours = std::move(ours);
    s.ours_ms = SteadyMs();
}

void OnEvent(const coop::net::Event& event) {
    Shared& s = TheShared();
    if (event.kind == coop::net::EventKind::player_left) {
        std::lock_guard lock(s.mutex);
        s.bodies.Left(event.player);
        return;
    }
    if (event.kind != coop::net::EventKind::message || !On()) {
        return;
    }
    if (const auto* m = std::get_if<proto::MirrorBody>(&event.message)) {
        std::lock_guard lock(s.mutex);
        if (auto line = s.bodies.Heard(*m, SteadyMs()); line && s.lines.size() < 64) {
            s.lines.push_back(std::move(*line));
        }
    }
}

void Frame(const std::optional<std::string>& scene, coop::host::Session* session,
           const std::optional<proto::Vec3>& our_link) {
    Shared& s = TheShared();
    FrameSide& f = TheFrameSide();
    const std::uint64_t now_ms = SteadyMs();
    const bool on = On();
    const bool race = CoopRaceMode::InForce();
    const bool can_send = session != nullptr && on && !race;
    std::optional<mb::Ours> ours;
    std::vector<std::string> lines;
    {
        std::lock_guard lock(s.mutex);
        if (now_ms - s.ours_ms <= kOursFreshMs) {
            ours = s.ours;
        }
        lines = std::exchange(s.lines, {});
    }
    const mb::Sender::Out out = f.sender.Tick(ours, scene.value_or(""), can_send, now_ms);
    if (out.body && session != nullptr) {
        const proto::Message message{*out.body};
        const bool sent = session->with_client([&](coop::net::Client& c) {
            return out.reliable ? c.send_on(message, proto::kChannelSession) : c.send(message);
        });
        if (!out.line.empty()) {
            lines.push_back(out.line + (sent ? "" : " (not sent)"));
        }
    } else if (!out.line.empty()) {
        lines.push_back(out.line + " (no session: not sent)");
    }
    std::vector<mb::Show> wanted;
    {
        std::lock_guard lock(s.mutex);
        if (session == nullptr || !on || race) {
            s.bodies.Clear();
        } else {
            wanted = s.bodies.Plan(scene.value_or(""), our_link, now_ms);
        }
        s.wanted = wanted;
    }
    if (!on && !f.off_said) {
        f.off_said = true;
        lines.push_back(std::string("off (") +
                        (!ShowSwitch() ? "LICHII_COOP_DARKLINK_SHOW=0" : "the Dark Link mirror is off") +
                        "): the others' Dark Links are not shown, ours is not sent");
    }
    std::set<std::pair<std::uint8_t, std::uint32_t>> shown;
    for (const mb::Show& w : wanted) {
        shown.emplace(w.player, w.epoch);
        if (!f.shown.contains({w.player, w.epoch})) {
            lines.push_back("P" + std::to_string(w.player) + "'s Dark Link shown here (epoch " + std::to_string(w.epoch) +
                            ", '" + w.animation + "')");
        }
    }
    for (const auto& [player, epoch] : f.shown) {
        if (!shown.contains({player, epoch})) {
            lines.push_back("P" + std::to_string(player) + "'s Dark Link no longer shown (epoch " + std::to_string(epoch) +
                            ": ended, stale, out of the room, or a nearer one)");
        }
    }
    f.shown = std::move(shown);
    for (const std::string& line : lines) {
        Say(line);
    }
}

std::vector<mb::Show> Wanted() {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    return s.wanted;
}

}  // namespace CoopMirrorBodiesGame
