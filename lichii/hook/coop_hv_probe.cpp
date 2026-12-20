// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_hv_probe.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <utility>

#include "common/logging.h"
#include "coop_boss_native.h"
#include "coop_caller_orders.h"
#include "coop_enemy_forms_game.h"
#include "coop_enemy_forms_kinds.h"
#include "coop_fairy.h"
#include "coop_form_copies.h"
#include "coop_heroes_villains.h"
#include "coop_objects.h"
#include "coop_puppet.h"
#include "coop_svc.h"

namespace CoopHvProbe {
namespace {

namespace bn = CoopBossNative;
namespace ef = CoopEnemyForms;
namespace fc = CoopFormCopies;
namespace hv = CoopHeroesVillains;

constexpr std::uint64_t kActorComponents = bn::addr::kActorComponents;  // 0x270
constexpr std::uint64_t kComponentBsa = bn::addr::kComponentBsa;        // 0x188
constexpr std::uint64_t kBsaBrainVerb = bn::addr::kBsaBrainVerb;        // 0x28
constexpr std::uint64_t kSayEveryMs = 2000;
constexpr std::uint64_t kAfterMs = 3000;      // after a release: no take (the probe's cooldown)
constexpr std::uint64_t kFormWaitMs = 5000;   // the form not on this long after the ask: given up, enemy back

void Say(const std::string& text) {
    LOG_INFO(Core, "coop: hv probe: {}", text);
}

std::string Hex(std::uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "0x%llx", static_cast<unsigned long long>(v));
    return b;
}

std::string At(const std::array<float, 3>& p) {
    char b[64];
    std::snprintf(b, sizeof b, "(%.1f, %.1f, %.1f)", p[0], p[1], p[2]);
    return b;
}

float Distance(const std::array<float, 3>& a, const std::array<float, 3>& b) {
    float d2 = 0.0f;
    for (std::size_t i = 0; i < 3; ++i) {
        d2 += (a[i] - b[i]) * (a[i] - b[i]);
    }
    return std::sqrt(d2);
}

std::uint64_t NowMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

int Mode() {  // 0 off, 1 on, 2 kill
    static const int mode = [] {
        const char* v = std::getenv("LICHII_COOP_HV_PROBE");
        if (v == nullptr || *v == 0 || std::strcmp(v, "0") == 0) return 0;
        return std::strcmp(v, "kill") == 0 ? 2 : 1;
    }();
    return mode;
}

struct Snapshot {
    std::mutex mutex;
    std::vector<Seen> enemies;
    std::optional<std::array<float, 3>> link;
    std::uint64_t main = 0;
};

Snapshot& TheSnapshot() {
    static Snapshot s;
    return s;
}

class Probe {
public:
    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t main) {
        if (after_call) {
            return Answer(guest, result, main);
        }
        std::vector<Seen> enemies;
        std::optional<std::array<float, 3>> link;
        {
            Snapshot& s = TheSnapshot();
            std::lock_guard lock(s.mutex);
            enemies = s.enemies;
            link = s.link;
        }
        const std::uint64_t now = NowMs();
        switch (state_) {
        case State::idle:
            return Idle(guest, enemies, link, now, main);
        case State::possessing:
            return Possessing(guest, enemies, link, now, main);
        default:
            return std::nullopt;
        }
    }

private:
    enum class State : std::uint8_t { idle, hiding, possessing, carrying, placing, resuming };
    struct Taken {
        std::uint64_t actor = 0;
        std::uint64_t bsa = 0;
        std::string name;
        std::int32_t old_verb = 0;
        std::array<float, 3> taken_at{};
        std::array<float, 3> form_at{};
        std::int32_t life = 0;
        bool kill = false;
        bool form_seen = false;
        bool died = false;
        std::uint64_t since_ms = 0;
        std::uint64_t said_ms = 0;
    };

    std::optional<CoopPuppet::Call> Idle(CoopPuppet::Guest& guest, const std::vector<Seen>& enemies,
                                         const std::optional<std::array<float, 3>>& link, std::uint64_t now,
                                         std::uint64_t main) {
        if (!link || now < quiet_until_ms_ || CoopEnemyFormsGame::OurFormStarted()) {
            touch_.Reset();
            return std::nullopt;
        }
        const Seen* touching = nullptr;
        for (const Seen& e : enemies) {
            const ef::Kind* kind = nullptr;
            for (const ef::Kind& k : ef::kKinds) {
                if (k.enemy == e.name) kind = &k;
            }
            if (kind != nullptr && e.life > 0 && hv::Touching(*link, e.at, kind->camera_radius_m)) {
                touching = &e;
                break;
            }
        }
        const auto fired = touch_.Step(touching ? std::optional<std::uint64_t>(touching->actor) : std::nullopt, now);
        if (!fired) {
            return std::nullopt;
        }
        Taken t;
        t.actor = touching->actor;
        t.name = touching->name;
        t.taken_at = touching->at;
        t.form_at = touching->at;
        t.life = touching->life;
        t.kill = Mode() == 2;
        std::uint64_t table = 0;
        if (!guest.Read(t.actor + kActorComponents, &table, sizeof table) || table == 0 ||
            !guest.Read(table + kComponentBsa, &t.bsa, sizeof t.bsa) || t.bsa == 0 ||
            !guest.Read(t.bsa + kBsaBrainVerb, &t.old_verb, sizeof t.old_verb) ||
            !bn::addr::BrainVerbSettable(t.old_verb)) {  // rca-brain-root-null-c9a58-0144: Resume puts it back
            Say("touch " + t.name + " " + Hex(t.actor) + ": no BSA or brain verb read (or verb 0): not taken");
            quiet_until_ms_ = now + kAfterMs;
            return std::nullopt;
        }
        Say("U1 take: touched " + t.name + " " + Hex(t.actor) + " at " + At(t.taken_at) + " life " +
            std::to_string(t.life) + ", brain verb " + std::to_string(t.old_verb) + " -> " +
            std::to_string(hv::kHiddenBrainVerb) + " (EventAIAndHidden)");
        taken_ = std::move(t);
        state_ = State::hiding;
        CoopPuppet::Call c;
        c.function = main + bn::addr::kSetBrainVerb;
        c.x[0] = taken_->bsa;
        c.x[1] = static_cast<std::uint32_t>(hv::kHiddenBrainVerb);
        c.x[2] = 1;  // force
        c.x[3] = 0;  // (the asking node: not read)
        return c;
    }

    std::optional<CoopPuppet::Call> Possessing(CoopPuppet::Guest& guest, const std::vector<Seen>& enemies,
                                               const std::optional<std::array<float, 3>>& link, std::uint64_t now,
                                               std::uint64_t main) {
        Taken& t = *taken_;
        const bool started = CoopEnemyFormsGame::OurFormStarted();
        if (started) {
            t.form_seen = true;
        }
        if (link) {
            t.form_at = *link;  // (our Link is carried on the form's place while it is on)
        }
        if (started && CoopEnemyFormsGame::OurFormDied() && !t.died) {
            t.died = true;
            Say("form died: the enemy will be killed where the form stood (U4)");
        }
        const bool present = CoopFairy::ActorPresent(guest, t.actor);
        std::optional<Seen> seen;
        for (const Seen& e : enemies) {
            if (e.actor == t.actor) seen = e;
        }
        if (now - t.said_ms >= kSayEveryMs) {
            t.said_ms = now;
            std::int32_t verb = -1;
            if (present) guest.Read(t.bsa + kBsaBrainVerb, &verb, sizeof verb);
            Say("U5 hidden " + t.name + ": present " + std::string(present ? "yes" : "NO") + ", brain verb " +
                std::to_string(verb) + ", at " + (seen ? At(seen->at) : std::string("(not in the walk)")) +
                ", life " + (seen ? std::to_string(seen->life) : std::string("?")) + ", form at " + At(t.form_at) +
                " (" + std::to_string(static_cast<int>(Distance(t.form_at, t.taken_at))) + " m from the take)");
        }
        if (!present) {
            Say("U5: the hidden enemy is gone (unloaded or deleted): nothing to put back");
            CoopEnemyFormsGame::EndForm();
            End(now);
            return std::nullopt;
        }
        // The hidden enemy goes where the form goes, so it stays loaded and dies or comes back there (U10).
        if (started && seen && hv::NeedsCarry(seen->at, t.form_at)) {
            const auto plan = fc::SnapNow(seen->at, std::nullopt, t.form_at, std::nullopt);
            const fc::WriteFn write = [&guest](std::uint64_t at, const void* data, std::size_t size) {
                return guest.Write(at, data, size);
            };
            if (plan && fc::WriteSnap(write, t.actor, *plan, t.form_at, std::nullopt)) {
                state_ = State::carrying;
                CoopPuppet::Call c;
                c.function = main + CoopPuppet::addr::kSetMatrix;
                c.x[0] = t.actor;
                c.x[1] = 0;
                return c;
            }
        }
        if (!t.form_seen && now - t.since_ms > kFormWaitMs) {
            Say("U3: the form did not start in 5 s (see the enemy forms lines): the enemy is put back");
        } else if (started || !t.form_seen) {
            return std::nullopt;
        }
        // The form ended (or never started): the enemy at the form's place, then its old brain verb.
        if (seen) {
            const auto plan = fc::SnapNow(seen->at, std::nullopt, t.form_at, std::nullopt);
            const fc::WriteFn write = [&guest](std::uint64_t at, const void* data, std::size_t size) {
                return guest.Write(at, data, size);
            };
            if (plan && fc::WriteSnap(write, t.actor, *plan, t.form_at, std::nullopt)) {
                Say("release: " + t.name + " put at " + At(t.form_at));
                state_ = State::placing;
                CoopPuppet::Call c;
                c.function = main + CoopPuppet::addr::kSetMatrix;
                c.x[0] = t.actor;
                c.x[1] = 0;
                return c;
            }
        }
        return Resume(main);
    }

    std::optional<CoopPuppet::Call> Resume(std::uint64_t main) {
        state_ = State::resuming;
        CoopPuppet::Call c;
        c.function = main + bn::addr::kSetBrainVerb;
        c.x[0] = taken_->bsa;
        c.x[1] = static_cast<std::uint32_t>(taken_->old_verb);
        c.x[2] = 1;
        c.x[3] = 0;
        return c;
    }

    std::optional<CoopPuppet::Call> Answer(CoopPuppet::Guest& guest, std::uint64_t result, std::uint64_t main) {
        if (!taken_) {
            state_ = State::idle;
            return std::nullopt;
        }
        Taken& t = *taken_;
        const std::uint64_t now = NowMs();
        std::int32_t verb = -1;
        guest.Read(t.bsa + kBsaBrainVerb, &verb, sizeof verb);
        switch (state_) {
        case State::hiding:
            Say("U1 hide: setter answered " + std::to_string(result) + ", brain verb now " + std::to_string(verb) +
                "; asking the form of " + t.name);
            if (!CoopEnemyFormsGame::StartFor(t.name)) {
                Say("U3: the form was refused at once (not a kind, or a form is on): the enemy is put back");
            }
            t.since_ms = now;
            state_ = State::possessing;
            return std::nullopt;
        case State::carrying:
            state_ = State::possessing;
            return std::nullopt;
        case State::placing:
            return Resume(main);
        case State::resuming: {
            Say("U1 resume: brain verb " + std::to_string(t.old_verb) + " set again (answered " +
                std::to_string(result) + "), now " + std::to_string(verb));
            if (t.died || t.kill) {
                std::array<std::uint32_t, CoopObjects::kPvpKindWords> kind{};
                std::array<float, 3> from = t.form_at;
                from[2] += 1.0f;
                CoopObjects::HurtOurForm(t.actor, t.life > 0 ? t.life : 1, t.form_at, from, kind);
                Say("U4 kill: " + t.name + " hit for its life " + std::to_string(t.life) +
                    " through the game's hit path (watch: death animation, drops, kill counter; in a room that waits "
                    "on it, U7: the bars open)");
            }
            End(now);
            return std::nullopt;
        }
        default:
            return std::nullopt;
        }
    }

    void End(std::uint64_t now) {
        taken_.reset();
        state_ = State::idle;
        quiet_until_ms_ = now + kAfterMs;
        touch_.Reset();
    }

    State state_ = State::idle;
    std::optional<Taken> taken_;
    hv::TouchHold touch_;
    std::uint64_t quiet_until_ms_ = 0;
};

Probe& TheProbe() {
    static Probe p;
    return p;
}

}  // namespace

bool On() noexcept {
    return Mode() != 0;
}

void NoteEnemies(std::uint64_t main, std::vector<Seen> enemies, const std::array<float, 3>* link) {
    if (!On()) {
        return;
    }
    static const bool registered = [] {
        Say(std::string("on (") + (Mode() == 2 ? "kill: a release kills the enemy" : "a release puts the enemy back") +
            "): run into a Stalchild, Moblin, Stalfos, Wolfos or Dinolfos to take it");
        CoopSvc::AddCaller(CoopCallerOrders::kHvProbe, [](CoopPuppet::Guest& guest, bool after_call,
                                                          std::uint64_t result, std::uint64_t /*now_ms*/) {
            std::uint64_t main = 0;
            {
                Snapshot& s = TheSnapshot();
                std::lock_guard lock(s.mutex);
                main = s.main;
            }
            if (main == 0) return std::optional<CoopPuppet::Call>{};
            return TheProbe().Next(guest, after_call, result, main);
        });
        return true;
    }();
    (void)registered;
    Snapshot& s = TheSnapshot();
    std::lock_guard lock(s.mutex);
    s.main = main;
    s.enemies = std::move(enemies);
    if (link) {
        s.link = *link;
    } else {
        s.link.reset();
    }
}

}  // namespace CoopHvProbe
