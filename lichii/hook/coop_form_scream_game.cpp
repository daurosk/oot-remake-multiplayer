// SPDX-License-Identifier: GPL-3.0-or-later
//
// Our ReDead / Gibdo form's scream on the real enemies of our game (coop_form_scream_game.h).
#include "coop_form_scream_game.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <tuple>
#include <utility>

#include "common/logging.h"
#include "coop/protocol/messages/objects.hpp"
#include "coop_boss_native.h"
#include "coop_colors.h"
#include "coop_difficulty.h"
#include "coop_fairy.h"
#include "coop_enemy_forms_game.h"
#include "coop_form_copies.h"
#include "coop_form_copies_game.h"

namespace CoopFormScream {
namespace {

namespace bn = CoopBossNative;
namespace fc = CoopFormCopies;

constexpr std::uint64_t kActorName = 0x260;  // -> the actor's name (coop_objects.cpp kActorName)
constexpr std::uint64_t kActorState = 0x2c;  // 4 present (coop_fairy.h, coop_objects.cpp kStateAlive)
constexpr std::uint32_t kStatePresent = 4;
constexpr std::uint64_t kLifeValue = 0x1c10;  // the Life component's value entry, the life at its +8 (coop_spawn.cpp)
constexpr CoopColors::Rgba kRed{1.0f, 0.0f, 0.0f, 1.0f};  // ExecuteSetAndCountModelDamageColor's red flash
constexpr CoopColors::Rgba kNoFlash{0.0f, 0.0f, 0.0f, 0.0f};  // ... and its end

enum class Pending : std::uint8_t { none, malloc, ask };

struct Target {
    Foe foe;
    std::int32_t verb = kInterruptParalyze;
    int busy = 0;
};

// A stunned enemy's red flash, held until `until` (steady ms).
struct Flash {
    Foe foe;
    std::uint64_t until = 0;
};

struct State {
    std::mutex mutex;
    // the scream waiting for its sensor frame
    std::optional<std::uint64_t> due;
    std::array<float, 3> at{};
    std::optional<std::array<float, 9>> rows;
    std::string enemy;
    std::uint32_t screams = 0;
    std::deque<Target> queue;
    std::uint64_t block = 0;  // our request's guest memory (one malloc)
    Pending pending = Pending::none;
    std::uint32_t lines = 0;  // answer lines said (bounded)
    std::vector<Flash> flashes;
};

State& S() {
    static State s;
    return s;
}

std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

std::string Hex(std::uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "%#llx", static_cast<unsigned long long>(v));
    return b;
}

const char* VerbName(std::int32_t v) {
    return v == kInterruptParalyze ? "InterruptParalyze" : "InterruptSleepParalysis";
}

// The actor is still the one the walk saw: its name pointer and the name's first 8 bytes.
bool Same(CoopPuppet::Guest& guest, const Foe& f) {
    std::uint64_t name_at = 0, name_word = 0;
    return f.name_at != 0 && guest.Read(f.actor + kActorName, &name_at, sizeof name_at) && name_at == f.name_at &&
           guest.Read(name_at, &name_word, sizeof name_word) && name_word == f.name_word;
}

// The game's live actor list, walked once at the scream's sensor frame (solo or not): each present, living real
// enemy (an Enemy_* actor CoopDifficulty::IsEnemy counts, life above 0), with its name stamp and place. Our own form
// and the others' form copies are Enemy_* actors too: Reached and Ask leave them out.
std::vector<Foe> Living(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    std::vector<Foe> out;
    CoopFairy::WalkActors(guest, main_base, [&](std::uint64_t a) {
        std::uint32_t state = 0;
        std::uint64_t name_at = 0;
        if (!guest.Read(a + kActorState, &state, sizeof state) || state != kStatePresent ||
            !guest.Read(a + kActorName, &name_at, sizeof name_at) || name_at == 0) {
            return false;
        }
        std::array<char, kMaxNameBytes> text{};
        if (!guest.Read(name_at, text.data(), text.size())) {
            return false;
        }
        const std::size_t length = std::find(text.begin(), text.end(), '\0') - text.begin();
        const std::string_view name(text.data(), length);
        if (length == text.size() || !name.starts_with("Enemy_") || !CoopDifficulty::IsEnemy(name, false)) {
            return false;
        }
        std::uint64_t table = 0, life = 0, value = 0;
        std::int32_t hearts = 0;
        if (!guest.Read(a + bn::addr::kActorComponents, &table, sizeof table) || table == 0 ||
            !guest.Read(table + bn::addr::kComponentLife, &life, sizeof life) || life == 0 ||
            !guest.Read(life + kLifeValue, &value, sizeof value) || value == 0 ||
            !guest.Read(value + 8, &hearts, sizeof hearts) || hearts <= 0) {
            return false;  // (no life, or dead: the objects' walk counts living enemies the same way)
        }
        Foe f;
        f.actor = a;
        f.name_at = name_at;
        std::memcpy(&f.name_word, text.data(), sizeof f.name_word);
        if (!guest.Read(a + CoopPuppet::addr::kActorPosition, f.at.data(), sizeof f.at)) {
            return false;
        }
        out.push_back(f);
        return false;
    });
    return out;
}

// (the lock is held) Each red flash held while it lasts (written again only when something else changed it), and
// ended with 0 when its time is up, only while it still shows our red and the actor is still the one stunned.
void Flashes(State& s, CoopPuppet::Guest& guest, std::uint64_t now_ms) {
    for (auto it = s.flashes.begin(); it != s.flashes.end();) {
        if (!Same(guest, it->foe)) {
            it = s.flashes.erase(it);  // (gone: its memory may hold another thing now)
            continue;
        }
        if (now_ms < it->until) {
            CoopColors::Apply(guest, it->foe.actor, kRed);
            ++it;
            continue;
        }
        const auto hurt = CoopColors::ReadHurt(guest, it->foe.actor);
        if (hurt && hurt->colour == kRed) {
            CoopColors::Apply(guest, it->foe.actor, kNoFlash);
        }
        it = s.flashes.erase(it);
    }
}

// (the lock is held) The front target's ask, or nothing (dropped) when its actor is no longer the one the walk saw.
std::optional<CoopPuppet::Call> Ask(State& s, CoopPuppet::Guest& guest, std::uint64_t main_base) {
    while (!s.queue.empty()) {
        const Target& t = s.queue.front();
        std::uint64_t table = 0, bsa = 0;
        const bool same = Same(guest, t.foe);
        if (!same || !guest.Read(t.foe.actor + bn::addr::kActorComponents, &table, sizeof table) || table == 0 ||
            !guest.Read(table + bn::addr::kComponentBsa, &bsa, sizeof bsa) || bsa == 0) {
            LOG_INFO(Core, "coop: form scream: enemy {} {}: not asked", Hex(t.foe.actor),
                     same ? "has no action component" : "is gone (its address holds another actor now)");
            s.queue.pop_front();
            continue;
        }
        if (CoopEnemyFormsGame::IsForm(bsa) || CoopFormCopiesGame::IsCopy(bsa)) {
            // A player's form (ours, or another player's copy here): never stunned by our scream.
            s.queue.pop_front();
            continue;
        }
        coop::protocol::BossAction action;
        action.slot = CoopEnemyFormsGame::kFormSlot;
        action.verb = t.verb;
        action.changed = true;
        const bn::Request r = bn::RequestFromAction(action, CoopEnemyFormsGame::kNoNode);
        if (!guest.Write(s.block, r.data(), r.size())) {
            return std::nullopt;
        }
        CoopPuppet::Call c;
        c.function = main_base + bn::addr::kRequestActionVerb;
        c.x[0] = bsa;
        c.x[1] = s.block;
        c.x[2] = 1;
        s.pending = Pending::ask;
        return c;
    }
    return std::nullopt;
}

}  // namespace

void OurScream(std::string_view enemy, const std::array<float, 3>& at, const std::optional<std::array<float, 9>>& rows) {
    const std::uint64_t now_ms = SteadyMs();
    State& s = S();
    std::lock_guard lock(s.mutex);
    s.due = now_ms + kArmDelayMs;
    s.at = at;
    s.rows = rows;
    s.enemy = std::string(enemy);
}

std::vector<Foe> Reached(const std::array<float, 3>& at, const std::optional<std::array<float, 9>>& rows,
                         const std::vector<Foe>& foes) {
    return ReachedBy(at, rows, foes, [](std::uint64_t actor) {
        return actor == CoopEnemyFormsGame::OurFormActor() || CoopFormCopiesGame::FoeCopyOf(actor);
    });
}

std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                     std::uint64_t /*now_ms*/, std::uint64_t main_base) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    const std::uint64_t now_ms = SteadyMs();
    if (!after_call) {
        s.pending = Pending::none;
        if (!s.flashes.empty()) {
            Flashes(s, guest, now_ms);
        }
        if (s.due && now_ms >= *s.due && main_base != 0) {
            s.due.reset();
            ++s.screams;
            const auto living = Living(guest, main_base);
            const auto reached = Reached(s.at, s.rows, living);
            if (s.screams <= 12 || s.screams % 20 == 0) {
                LOG_INFO(Core, "coop: form scream {}: our {}'s scream reaches {} real enemies (of {} living, our form "
                               "and the players' forms counted): {}",
                         s.screams, s.enemy, reached.size(), living.size(),
                         reached.empty() ? "none asked" : "their own paralysis asked");
            }
            s.queue.clear();
            const std::uint64_t ours = CoopEnemyFormsGame::OurFormActor();
            for (const Foe& f : reached) {
                // (our own form stands at the scream's centre; the others' forms are their players, not enemies)
                if (f.actor != ours && !CoopFormCopiesGame::FoeCopyOf(f.actor)) {
                    s.queue.push_back(Target{f});
                }
            }
        }
        if (s.queue.empty() || main_base == 0) {
            return std::nullopt;
        }
        if (s.block == 0) {
            CoopPuppet::Call c;
            c.function = main_base + bn::addr::kMalloc;
            c.x[0] = std::tuple_size_v<bn::Request>;
            s.pending = Pending::malloc;
            return c;
        }
        return Ask(s, guest, main_base);
    }
    const Pending was = std::exchange(s.pending, Pending::none);
    if (was == Pending::malloc) {
        s.block = result;
        if (s.block == 0) {
            LOG_WARNING(Core, "coop: form scream: the game's malloc gave 0: {} enemies not asked", s.queue.size());
            s.queue.clear();  // (asked again at the next scream, never every frame)
            return std::nullopt;
        }
        return Ask(s, guest, main_base);
    }
    if (was != Pending::ask || s.queue.empty()) {
        return std::nullopt;
    }
    Target& t = s.queue.front();
    const bool say = s.lines < 40;
    if (result == bn::addr::kActionTaken) {
        if (say) {
            ++s.lines;
            LOG_INFO(Core, "coop: form scream: enemy {} took {} (its own stun) and the red flash ({})", Hex(t.foe.actor),
                     VerbName(t.verb),
                     CoopColors::Apply(guest, t.foe.actor, kRed) == CoopColors::Applied::no_model ? "no model" : "put");
        } else {
            CoopColors::Apply(guest, t.foe.actor, kRed);
        }
        s.flashes.push_back(Flash{t.foe, now_ms + kFlashMs});
        s.queue.pop_front();
    } else if (result == bn::addr::kActionSlotBusy) {
        if (++t.busy >= kMaxBusy) {
            if (say) {
                ++s.lines;
                LOG_INFO(Core, "coop: form scream: enemy {}: its slot stayed busy {} frames: not stunned",
                         Hex(t.foe.actor), kMaxBusy);
            }
            s.queue.pop_front();
        } else {
            return std::nullopt;  // (asked again next frame)
        }
    } else if (t.verb == kInterruptParalyze) {
        if (say) {
            ++s.lines;
            LOG_INFO(Core, "coop: form scream: enemy {} refused InterruptParalyze ({}): InterruptSleepParalysis asked",
                     Hex(t.foe.actor), result);
        }
        t.verb = kInterruptSleepParalysis;
    } else {
        if (say) {
            ++s.lines;
            LOG_INFO(Core, "coop: form scream: enemy {} refused both paralyses ({}): not stunned", Hex(t.foe.actor),
                     result);
        }
        s.queue.pop_front();
    }
    return Ask(s, guest, main_base);
}

}  // namespace CoopFormScream
