// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_hv_spirit_game.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <mutex>
#include <vector>

#include <fmt/format.h>

#include "common/logging.h"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop_boss.h"
#include "coop_caller_orders.h"
#include "coop_dbno_body.h"
#include "coop_dbno_game.h"
#include "coop_form_anchor.h"
#include "coop_form_camera.h"
#include "coop_form_copies.h"
#include "coop_form_copies_game.h"
#include "coop_hv_mode.h"
#include "coop_hv_side_game.h"
#include "coop_life_gauge.h"
#include "coop_lift_player.h"
#include "coop_lift_player_game.h"
#include "coop_objects.h"
#include "coop_puppet.h"
#include "coop_spawn.h"
#include "coop_svc.h"
#include "coop_teleport_game.h"

namespace CoopHvSpiritGame {
namespace {

namespace proto = coop::protocol;
namespace sp = CoopHvSpirit;
namespace cg = CoopLiftPlayer::carried_gravity;
namespace tv = CoopLiftPlayer::thrown_velocity;
namespace body = CoopDbno::Body::addr;

constexpr std::uint32_t kUnseenKey = 0xC0DB0D02u;  // our own key in our Link's emitter (down but not out's is ..01)
constexpr std::uint64_t kBlockVelocity = 0;        // the block: 3 floats, then the key
constexpr std::uint64_t kBlockKey = 12;
constexpr std::uint64_t kEpochBase = 0x40000000;   // our fairy's PLAYER_FORM epochs (the forms' own are small)
constexpr std::uint64_t kDoorGapMs = 1000;         // after a pass through a door: none again this soon

void Say(const std::string& text) {
    LOG_INFO(Core, "coop: hv spirit: {}", text);
}

std::uint64_t NowMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

struct DoorActor {
    std::uint64_t actor = 0;
    bool boss = false;
};

struct Shared {
    std::atomic<bool> active{false};
    // Heroes vs Villains on, or a spirit still to undo (Frame's): off, the caller does nothing (Solo and plain co-op).
    std::atomic<bool> on{false};
    // The pad thread's.
    std::atomic<std::uint64_t> buttons{0};
    std::atomic<std::int32_t> stick_x{0}, stick_y{0};
    std::atomic<std::uint32_t> do_action{0};
    std::atomic<bool> do_known{false};
    // Frame -> caller, and the walk -> caller.
    std::mutex mutex;
    std::uint64_t main = 0;
    std::array<float, 3> velocity{};
    std::optional<std::int32_t> set_life;
    std::vector<DoorActor> door_actors;
    // Caller -> Frame.
    std::vector<sp::Door> doors;
};

Shared& TheShared() {
    static Shared s;
    return s;
}

std::optional<std::uint64_t> ReadAt(CoopPuppet::Guest& guest, std::uint64_t at) {
    std::uint64_t v = 0;
    if (at == 0 || !guest.Read(at, &v, sizeof v) || v == 0) return std::nullopt;
    return v;
}

// The calc thread: our Link hidden, unseen, weightless and moved, the life put back, the doors and the do action read.
class Caller {
public:
    Caller() : anchor_([](const std::string& line) { Say(line); }) {}

    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result) {
        if (after_call) {
            if (pending_ == Pending::malloc) {
                block_ = result;
            } else if (pending_ == Pending::anchor) {
                anchor_.Answer(result);
            }
            pending_ = Pending::none;
        } else {
            if (Idle()) return std::nullopt;  // (mode off, nothing of ours left in the game: no reads, no calls)
            Begin(guest);
        }
        if (main_ == 0) return std::nullopt;
        if (active_ && block_ == 0 && !malloc_asked_) {
            malloc_asked_ = true;
            CoopPuppet::Call c;
            c.function = main_ + tv::kMalloc;
            c.x[0] = tv::kBlockSize;
            pending_ = Pending::malloc;
            return c;
        }
        if (!built_) {
            built_ = true;
            Build(guest);
        }
        if (auto c = anchor_.Next(guest)) {
            pending_ = Pending::anchor;
            return c;
        }
        if (!calls_.empty()) {
            const CoopPuppet::Call c = calls_.front();
            calls_.pop_front();
            pending_ = Pending::own;
            return c;
        }
        return std::nullopt;
    }

private:
    enum class Pending : std::uint8_t { none, malloc, anchor, own };

    bool Idle() {
        Shared& s = TheShared();
        // (review-fix-hv-spirit-415-0141: the Free move state we set stays ours until it is given back to the ground,
        // as a state unread on the spirit's last frame would otherwise leave him in Free with the caller idle)
        if (s.on.load(std::memory_order_acquire) || active_ || anchor_.Hidden() || anchor_.FreeOurs() ||
            gravity_link_ != 0 || unseen_emitter_ != 0) {
            return false;
        }
        std::lock_guard lock(s.mutex);
        return !s.set_life;
    }

    void Begin(CoopPuppet::Guest& guest) {
        Shared& s = TheShared();
        std::uint64_t main = 0;
        std::vector<DoorActor> door_actors;
        {
            std::lock_guard lock(s.mutex);
            main = s.main;
            velocity_ = s.velocity;
            set_life_ = std::exchange(s.set_life, std::nullopt);
            door_actors = s.door_actors;
        }
        if (main != main_) {
            block_ = 0;  // (the old game's heap)
            gravity_link_ = 0;
            unseen_emitter_ = 0;
        }
        main_ = main;
        active_ = main != 0 && s.active.load(std::memory_order_acquire);
        link_ = main != 0 ? CoopObjects::OurLinkActor().value_or(0) : 0;
        door_actors_ = std::move(door_actors);
        pending_ = Pending::none;
        malloc_asked_ = false;
        built_ = false;
        calls_.clear();
        // fix-hv-spirit-415-0141 (issue 415: X and B never changed the height): his controller in the game's Free move
        // state as under a form; in the ground state the game kept him on the floor and the speed we set lost its up.
        anchor_.BeginHidden(guest, main_, link_, active_ && link_ != 0, true);
    }

    void Build(CoopPuppet::Guest& guest) {
        Shared& s = TheShared();
        if (link_ != 0) {
            const auto action = CoopDbno::Body::ReadDoAction(guest, link_);
            s.do_action.store(action.value_or(0), std::memory_order_relaxed);
            s.do_known.store(action.has_value(), std::memory_order_release);
        }
        Doors(guest);
        Life(guest);
        Gravity(guest);
        Velocity(guest);
        Unseen(guest);
    }

    void Doors(CoopPuppet::Guest& guest) {
        std::vector<sp::Door> doors;
        if (active_) {
            for (const DoorActor& d : door_actors_) {
                std::array<float, 3> at{};
                std::array<float, 9> rows{};
                if (guest.Read(d.actor + CoopPuppet::addr::kActorPosition, at.data(), sizeof at) &&
                    guest.Read(d.actor + CoopPuppet::addr::kActorRotation, rows.data(), sizeof rows)) {
                    if (auto door = DoorOf(at, rows, d.boss)) doors.push_back(*door);
                }
            }
        }
        Shared& s = TheShared();
        std::lock_guard lock(s.mutex);
        s.doors = std::move(doors);
    }

    void Life(CoopPuppet::Guest& guest) {
        if (!set_life_) return;
        const std::uint64_t component = CoopDbno::OurLifeComponent();
        const auto entry = ReadAt(guest, component != 0 ? component + CoopDbno::kLifeValueEntry : 0);
        const std::int32_t life = *set_life_;
        if (entry && guest.Write(*entry + 8, &life, sizeof life)) {
            CoopLifeGauge::TheRefresher().Want(NowMs());
            Say("life put back to " + std::to_string(life));
        }
    }

    // Our Link's character controller and the function in its vtable `slot`; none: not read or not a callable pair.
    std::optional<std::pair<std::uint64_t, std::uint64_t>> Controller(CoopPuppet::Guest& guest, std::uint64_t slot,
                                                                      bool velocity) const {
        std::uint64_t p = link_;
        for (const std::uint64_t offset : cg::kChain) {
            if (p == 0 || !guest.Read(p + offset, &p, sizeof p)) p = 0;
        }
        std::uint64_t vtable = 0, function = 0;
        if (p == 0 || !guest.Read(p, &vtable, sizeof vtable) || !guest.Read(vtable + slot, &function, sizeof function)) {
            return std::nullopt;
        }
        const bool ok = velocity ? CoopLiftPlayer::VelocityCallOk(main_, vtable, function)
                                 : CoopLiftPlayer::GravityCallOk(main_, vtable, function);
        if (!ok) return std::nullopt;
        return std::pair{p, function};
    }

    void Gravity(CoopPuppet::Guest& guest) {
        if (link_ == 0) {
            return;  // (unread: what was given stays known, as the held gravity does)
        }
        if (gravity_link_ != 0 && gravity_link_ != link_) {
            gravity_link_ = 0;  // (another Link: the game's own 1)
        }
        if (!active_ && gravity_link_ == 0) return;
        const auto controller = Controller(guest, cg::kSlotSetGravityScale, false);
        if (!controller) return;
        CoopPuppet::Call c;
        c.function = controller->second;
        c.x[0] = controller->first;
        c.s0 = active_ ? 0.0f : 1.0f;
        calls_.push_back(c);
        if (active_ && gravity_link_ == 0) Say("flight on (gravity 0)");
        if (!active_) Say("flight off (gravity 1)");
        gravity_link_ = active_ ? link_ : 0;
    }

    void Velocity(CoopPuppet::Guest& guest) {
        if (!active_ || link_ == 0 || block_ == 0) return;
        const auto controller = Controller(guest, tv::kSlotSetLinearVelocity, true);
        if (!controller || !guest.Write(block_ + kBlockVelocity, velocity_.data(), sizeof velocity_)) return;
        CoopPuppet::Call c;
        c.function = controller->second;
        c.x[0] = controller->first;
        c.x[1] = block_ + kBlockVelocity;
        calls_.push_back(c);
    }

    // The game's perception switch on our Link's emitter, as CoopDbno::Body's unseen, with our own key.
    void Unseen(CoopPuppet::Guest& guest) {
        std::uint64_t emitter = 0;
        if (link_ != 0) {
            const auto table = ReadAt(guest, link_ + body::kActorComponents);
            emitter = table ? ReadAt(guest, *table + body::kComponentEmitter).value_or(0) : 0;
        }
        if (unseen_emitter_ != 0 && unseen_emitter_ != emitter) {
            unseen_emitter_ = 0;  // (another Link or none: its emitter went with it)
        }
        const bool want = active_ && emitter != 0;
        if (want == (unseen_emitter_ != 0) || block_ == 0) return;
        const std::uint32_t key = kUnseenKey;
        if (!guest.Write(block_ + kBlockKey, &key, sizeof key)) return;
        CoopPuppet::Call c;
        c.function = main_ + body::kEmitterSwitch;
        c.x[0] = emitter + body::kEmitterKeys;
        c.x[1] = block_ + kBlockKey;
        c.x[2] = want ? 0 : 1;  // IsEnable
        calls_.push_back(c);
        unseen_emitter_ = want ? emitter : 0;
        Say(want ? "unseen by enemies" : "seen again");
    }

    CoopFormAnchor::Anchor anchor_;
    std::deque<CoopPuppet::Call> calls_;
    Pending pending_ = Pending::none;
    std::uint64_t main_ = 0, link_ = 0, block_ = 0;
    std::uint64_t gravity_link_ = 0;    // the Link given gravity 0 (0: none)
    std::uint64_t unseen_emitter_ = 0;  // the emitter our key is in (0: none)
    bool active_ = false, malloc_asked_ = false, built_ = false;
    std::array<float, 3> velocity_{};
    std::optional<std::int32_t> set_life_;
    std::vector<DoorActor> door_actors_;
};

void Register() {
    static const bool done = [] {
        CoopSvc::AddCaller(CoopCallerOrders::kHvSpirit, [](CoopPuppet::Guest& guest, bool after_call,
                                                            std::uint64_t result, std::uint64_t /*now_ms*/) {
            static Caller caller;
            return caller.Next(guest, after_call, result);
        });
        return true;
    }();
    (void)done;
}

// The present thread's.
struct Game {
    sp::Spirit spirit;
    bool was_active = false;
    bool was_formed = false;
    bool hop_asked = false;
    std::uint64_t epoch = 0;
    std::uint64_t spells = 0;
    std::uint64_t door_at_ms = 0;
    int vertical = 0;              // fix-hv-spirit-415-0141: X held (1), B held (-1), neither (0)
    std::uint64_t hold_ms = 0;     // ... since
    std::optional<float> hold_y;   // ... our Link's height then
    // fix-hv-barrier (lane NEXT2-110: the spirit held at every height by something unseen): the stick or X/B asks to
    // move and our Link makes little of that way (sp::Stuck): said once with what the lane needs.
    sp::Stuck stuck;
};

Game& TheGame() {
    static Game g;
    return g;
}

}  // namespace

bool Active() noexcept {
    return TheShared().active.load(std::memory_order_acquire);
}

std::uint64_t OnPad(std::uint64_t buttons, const std::int32_t stick[4]) noexcept {
    Shared& s = TheShared();
    if (!s.active.load(std::memory_order_acquire) || stick == nullptr) {
        s.buttons.store(0, std::memory_order_relaxed);
        return buttons;
    }
    s.buttons.store(buttons, std::memory_order_relaxed);
    s.stick_x.store(stick[0], std::memory_order_relaxed);
    s.stick_y.store(stick[1], std::memory_order_relaxed);
    const bool a = s.do_known.load(std::memory_order_acquire) &&
                   sp::AReachesGame(s.do_action.load(std::memory_order_relaxed));
    return SpiritPad(buttons, a);
}

void NoteActors(const std::unordered_map<std::uint64_t, std::pair<std::string, std::uint64_t>>& names) {
    if (!Active()) return;
    std::vector<DoorActor> doors;
    for (const auto& [actor, known] : names) {
        if (DoorCandidate(known.first)) doors.push_back({actor, BossDoor(known.first)});
    }
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    s.door_actors = std::move(doors);
}

void Frame(Core::System& system, std::uint64_t main_base, const std::optional<std::string>& scene,
           const std::optional<proto::Vec3>& position, std::optional<proto::Age> age, bool free,
           coop::host::Session* session, std::uint64_t server_now_us) {
    Shared& s = TheShared();
    Game& g = TheGame();
    const proto::HvSettings settings = CoopHvMode::InForce();
    if (!settings.on && !g.was_active && !g.hop_asked) {
        // Mode off and no spirit to undo: nothing collected, no caller (Solo and plain co-op pay nothing).
        s.on.store(false, std::memory_order_release);
        s.active.store(false, std::memory_order_release);
        g.spirit.Step(sp::Input{});  // (not a Villain: the spirit's own state starts again)
        g.was_formed = false;
        return;
    }
    s.on.store(true, std::memory_order_release);
    Register();
    const std::uint64_t now = NowMs();
    const bool villain = settings.on && main_base != 0 && CoopHvSideGame::MySide() == proto::HvSide::villain;
    const bool formed = CoopEnemyFormsGame::OurFormStarted() || CoopEnemyFormsGame::OurFormOn();
    const bool active = CoopHvSpirit::SpiritOn(villain, formed,
                                               CoopLiftPlayerGame::Carried() || CoopLiftPlayerGame::OurInputOff(),
                                               CoopLiftPlayerGame::Lifting());
    s.active.store(active, std::memory_order_release);

    // The Heroes, as down but not out builds its teammates (coop_dbno_game.cpp).
    std::vector<CoopDbno::Teammate> heroes;
    if (session != nullptr && villain) {  // (only a Villain's spirit hops to a Hero)
        std::uint8_t self = 0;
        session->with_client([&](coop::net::Client& c) {
            self = c.player_number();
            return true;
        });
        for (const CoopPuppet::Remote& r : CoopPuppet::Collect(session, server_now_us)) {
            if (r.number == self || CoopHvSideGame::SideOf(r.number) == proto::HvSide::villain) continue;
            CoopDbno::Teammate t;
            t.number = r.number;
            t.state = CoopDbno::StateOfPlayer(r.number);
            t.in_game = r.scene.has_value() && !r.scene->empty() && (r.status & proto::status::loading) == 0;
            t.loading = (r.status & proto::status::loading) != 0;
            t.status = r.status;
            t.scene = r.scene;
            t.position = r.position;
            heroes.push_back(std::move(t));
        }
    }

    const Asks asks = AsksOf(s.buttons.load(std::memory_order_relaxed));
    sp::Input in;
    in.now_ms = now;
    in.villain = villain;
    in.formed = formed;
    in.free = free && position.has_value() && !CoopTeleport::Underway();
    in.button = active && asks.hop;
    in.thrown_out = g.was_formed && !formed && CoopEnemyFormsGame::OurFormDied();
    in.life = CoopObjects::OurLinkLife();
    if (g.hop_asked) {
        in.moved = CoopTeleport::TakeRespawnMove(CoopTeleport::Asker::hv_spirit);
        if (in.moved) g.hop_asked = false;
    }
    in.hop_wait_ms = static_cast<std::uint32_t>(settings.hop_s) * 1000u;
    in.heroes = heroes;
    in.scene = scene;
    in.position = position.value_or(proto::Vec3{});
    in.age = age;
    const sp::Output out = g.spirit.Step(in);  // (out.release: the possession's own, coop_heroes_villains_game.h)
    g.was_formed = formed;
    if (out.hop_to != 0) {
        if (CoopTeleport::Beside(out.hop_to, "player " + std::to_string(out.hop_to), CoopTeleport::Asker::hv_spirit)) {
            g.hop_asked = true;
            Say("hop to player " + std::to_string(out.hop_to));
        }
    }

    // Flight: the stick along the camera's ground, X up, B down (the controller in the Free move state flies the
    // speed's y; fix-pr-416-420-428-on-dev: no place move for the height, so floors and ceilings stay solid).
    proto::Vec3 velocity{};
    if (active) {
        const float yaw = CoopFormCamera::LatestViewYaw().value_or(0.0f);
        velocity = sp::Velocity(static_cast<float>(s.stick_x.load(std::memory_order_relaxed)) / pad::kStickMax,
                                static_cast<float>(s.stick_y.load(std::memory_order_relaxed)) / pad::kStickMax,
                                std::sin(yaw), std::cos(yaw), asks.up, asks.down);
    }
    std::vector<sp::Door> doors;
    {
        std::lock_guard lock(s.mutex);
        s.main = main_base;
        s.velocity = {velocity[0], velocity[1], velocity[2]};
        if (out.set_life) s.set_life = out.set_life;
        doors = s.doors;
    }

    // Doors: flying at one, through it.
    if (active && in.free && now - g.door_at_ms >= kDoorGapMs) {
        for (const sp::Door& d : doors) {
            const auto to = sp::PassDoor(d, *position, velocity, false);  // (no Hero-in-boss-room state yet)
            if (to && CoopBoss::MoveLink(system, main_base, CoopBoss::Vec{(*to)[0], (*to)[1], (*to)[2]})) {
                g.door_at_ms = now;
                Say("through a door");
                break;
            }
        }
    }

    // Held while asking to move (fix-hv-barrier, fix-hv-barrier2): one line, with what holds the spirit there.
    const proto::Vec3 asked = velocity;  // (the stick along the ground, X or B as y)
    if (active && position) {
        if (const auto held_ms = g.stuck.Step(now, *position, asked)) {
            const auto& p = *position;
            Say(fmt::format("stuck at ({:.2f}, {:.2f}, {:.2f}) for {} ms: asks ({:.1f}, {:.1f}, {:.1f}) m/s, {}, free {}, "
                            "hop under way {}, teleport under way {}",
                            p[0], p[1], p[2], *held_ms, asked[0], asked[1], asked[2],
                            asks.up ? "X held" : asks.down ? "B held" : "no X/B", free ? "yes" : "no",
                            g.hop_asked ? "yes" : "no", CoopTeleport::Underway() ? "yes" : "no"));
        }
    } else {
        g.stuck.Reset();
    }

    // The fairy: ours for the others (PLAYER_FORM) and on our own game.
    if (active && !g.was_active) {
        g.epoch = kEpochBase + ++g.spells;
        Say("a spirit (our Link hidden, a fairy shown)");
    }
    // fix-hv-spirit-415-0141 (issue 415 U14 proof, one line a hold): how far X or B moved our Link while held.
    const int vertical = active ? (asks.up ? 1 : 0) - (asks.down ? 1 : 0) : 0;
    if (vertical != g.vertical) {
        if (g.vertical != 0 && position && g.hold_y) {
            Say(std::string(g.vertical > 0 ? "X" : "B") + " held " + std::to_string(now - g.hold_ms) +
                " ms: height " + std::to_string((*position)[1] - *g.hold_y) + " m (asked " +
                std::to_string(g.vertical * sp::kRiseMps) + " m/s)");
        }
        g.vertical = vertical;
        g.hold_ms = now;
        g.hold_y = position ? std::optional<float>((*position)[1]) : std::nullopt;
    }
    const sp::FairyStep fairy = sp::FairyStepOf(active, position.has_value(), g.was_active);
    if (fairy == sp::FairyStep::show) {
        CoopFormCopiesGame::SetOurs(true, g.epoch, CoopFormCopies::kSpiritKind);
        CoopSpawn::Copy c;
        c.key = CoopSpawn::Director::kFormKeyBit | g.epoch;
        c.actor = std::string(CoopFormCopies::kSpiritActor);
        c.position = *position;
        c.position[1] += CoopFormCopies::LiftFor(c.actor);
        c.real = true;  // (the pack's own actor; place on: the director puts it where we are)
        CoopSpawn::TheDirector().SetForms(main_base, {c});
    } else if (fairy == sp::FairyStep::clear) {
        if (sp::FairyOursStep(active, g.was_active, formed) == sp::FairyOurs::off) {
            CoopFormCopiesGame::SetOurs(false, 0, {});  // back to Link for the others (Enemy forms off: no one else)
        }
        if (!CoopEnemyFormsGame::OurFormStarted()) {
            CoopSpawn::TheDirector().SetForms(main_base, {});  // (a form started has put its own body there)
        }
        Say(formed ? "in an enemy (no longer a spirit)" : "no longer a spirit");
    }
    g.was_active = active;
}

}  // namespace CoopHvSpiritGame
