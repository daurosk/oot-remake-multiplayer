// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_form_copies_game.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <system_error>
#include <utility>
#include <vector>

#include "common/fs/path_util.h"
#include "common/logging.h"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop_caller_orders.h"
#include "coop_enemy_forms.h"
#include "coop_enemy_forms_game.h"
#include "coop_enemy_forms_unlock.h"
#include "coop_fairy.h"
#include "coop_form_copies.h"
#include "coop_puppet.h"
#include "coop_spawn.h"
#include "coop_svc.h"

namespace CoopFormCopiesGame {
namespace {

namespace fc = CoopFormCopies;
namespace bn = CoopBossNative;
namespace proto = coop::protocol;

constexpr std::uint64_t kActorComponents = bn::addr::kActorComponents;      // 0x270
constexpr std::uint64_t kActorPosition = CoopPuppet::addr::kActorPosition;  // 0x31c
constexpr std::uint64_t kBlockSize = bn::addr::kRequestSize;
// The copy's bodies and the game's layer-mask setter (fc::Body has the citations).
constexpr std::uint64_t kLayerMaskSetter = 0x15b3a0;  // (body, u64 mask)
constexpr std::uint64_t kComponentPhysics = 0x50;     // [actor+0x270]+0x50
constexpr std::uint64_t kPhysicsBodies = 0x20;        // -> the body lists
constexpr std::uint64_t kBodyMask = 0x120, kBodyPendingA = 0x68, kBodyPendingB = 0x60, kPendingFlags = 0x100;
constexpr std::uint64_t kPendingBit = 1ull << 14;
constexpr std::int32_t kMaxBodyList = 64;  // (a sanity bound for the read)
constexpr float kPlaceM = 0.01f;           // put on its player's place when farther than this (every frame, moving)

// The copy's bodies as the game's OneshotChangeForceNoHitMode walks them (fc::Body). A part unread: skipped.
std::vector<fc::Body> ReadBodies(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::vector<fc::Body> out;
    std::uint64_t table = 0, physics = 0, lists = 0;
    if (actor == 0 || !guest.Read(actor + kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + kComponentPhysics, &physics, sizeof physics) || physics == 0 ||
        !guest.Read(physics + kPhysicsBodies, &lists, sizeof lists) || lists == 0) {
        return out;
    }
    constexpr std::array<std::pair<std::uint64_t, std::uint64_t>, 2> kLists{{{0x18, 0x20}, {0x38, 0x40}}};
    for (const auto& [count_at, list_at] : kLists) {
        std::int32_t n = 0;
        std::uint64_t list = 0;
        if (!guest.Read(lists + count_at, &n, sizeof n) || n <= 0 || n > kMaxBodyList ||
            !guest.Read(lists + list_at, &list, sizeof list) || list == 0) {
            continue;
        }
        for (std::int32_t i = 0; i < n; ++i) {
            std::uint64_t entry = 0, group = 0, items = 0;
            std::int32_t m = 0;
            if (!guest.Read(list + 8 * static_cast<std::uint64_t>(i), &entry, sizeof entry) || entry == 0 ||
                !guest.Read(entry + 8, &group, sizeof group) || group == 0 ||
                !guest.Read(group + 0x10, &m, sizeof m) || m <= 0 || m > kMaxBodyList ||
                !guest.Read(group + 0x18, &items, sizeof items) || items == 0) {
                continue;
            }
            for (std::int32_t j = 0; j < m; ++j) {
                fc::Body b;
                std::uint64_t a = 0, pending = 0, flags = 0;
                if (!guest.Read(items + 0x18 * static_cast<std::uint64_t>(j) + 8, &b.body, sizeof b.body) ||
                    b.body == 0 || !guest.Read(b.body + kBodyMask, &b.mask, sizeof b.mask) ||
                    !guest.Read(b.body + kBodyPendingA, &a, sizeof a) ||
                    !guest.Read(b.body + kBodyPendingB, &pending, sizeof pending)) {
                    continue;
                }
                b.settled = a == 0 && (pending == 0 || (guest.Read(pending + kPendingFlags, &flags, sizeof flags) &&
                                                        (flags & kPendingBit) == 0));
                out.push_back(b);
            }
        }
    }
    return out;
}

std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

void Say(const std::string& text) {
    LOG_INFO(Core, "coop: enemy form copies: {}", text);
}

std::string Hex(std::uint64_t v) {
    char text[24];
    std::snprintf(text, sizeof text, "%#llx", static_cast<unsigned long long>(v));
    return text;
}

// The same switch as our own form (coop_enemy_forms.h SwitchOn: on unless LICHII_COOP_ENEMY_FORMS=0; always off while
// CoopEnemyForms::kBuilt is false, so a peer's PLAYER_FORM, FORM_MOVES and KILL_CREDIT are dropped unread in OnEvent).
bool SwitchOnNow() {
    static const bool on = [] {
#ifdef _WIN32
        char* value = nullptr;
        std::size_t size = 0;
        if (_dupenv_s(&value, &size, "LICHII_COOP_ENEMY_FORMS") != 0 || value == nullptr) {
            return CoopEnemyForms::SwitchOn(nullptr);
        }
        const bool v = CoopEnemyForms::SwitchOn(value);
        std::free(value);
        return v;
#else
        return CoopEnemyForms::SwitchOn(std::getenv("LICHII_COOP_ENEMY_FORMS"));
#endif
    }();
    return on;
}

std::set<std::string> InstalledCopies() {
    // Every mod folder's coop_puppet.json under LoadDir/<title id>, as our own form's InstalledForms reads them.
    std::set<std::string> copies;
    std::error_code ec;
    const auto title = Common::FS::GetEdenPath(Common::FS::EdenPath::LoadDir) / "0400486024DEC000";
    // ++ with an error_code: a folder gone or denied mid-scan ends the scan instead of throwing.
    for (std::filesystem::directory_iterator it(title, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& mod = *it;
        std::ifstream in(mod.path() / "coop_puppet.json", std::ios::binary);
        if (!in) {
            continue;
        }
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        copies.merge(fc::PackCopiesIn(text));
    }
    return copies;
}

std::uint64_t KeyOf(std::uint8_t player, std::uint32_t epoch) {
    return CoopSpawn::Director::kFormCopyKeyBit | (std::uint64_t{player} << 32) | epoch;
}

// What the threads share.
struct Shared {
    std::mutex mutex;  // everything below
    fc::Copies copies;
    fc::Sender sender;
    bool resend = false;  // a player joined
    std::uint8_t self = 0;  // our player number (the session's client), 0 not known
    bool ours_on = false;
    std::uint32_t ours_epoch = 0;
    std::string ours_kind;
    // The present thread to the caller: the copies wanted now and their players' places.
    struct Target {
        std::uint64_t key = 0;
        std::uint8_t player = 0;
        std::uint32_t epoch = 0;
        std::array<float, 3> at{};
    };
    std::uint64_t main_base = 0;
    std::vector<Target> targets;
    // The caller to the present thread: the keys whose copy is on our actor list.
    std::set<std::uint64_t> live;

    // The wraps' side (any game thread): each live copy's BSA and its own AI's newest asking node.
    struct Node {
        std::uint64_t node = 0;
        std::int32_t slot = 0;
        std::uint16_t flags = 0;
    };
    std::mutex bsa_mutex;
    std::map<std::uint64_t, Node> bsas;  // (bsa_mutex)
    std::atomic<std::size_t> bsa_count{0};
};

Shared& TheShared() {
    static Shared s;
    return s;
}

// The caller: the calc thread's side, one game call at a time.
class Caller {
public:
    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t now_ms) {
        if (after_call) {
            Answer(result);
        } else {
            NewFrame(guest);
        }
        if (main_ == 0 || states_.empty()) {
            return std::nullopt;
        }
        if (block_ == 0) {
            if (malloc_tried_) {
                return std::nullopt;
            }
            malloc_tried_ = true;
            CoopPuppet::Call c;
            c.function = main_ + bn::addr::kMalloc;
            c.x[0] = kBlockSize;
            pending_ = Pending::malloc;
            return c;
        }
        Shared& s = TheShared();
        for (auto& [key, st] : states_) {
            if (st.bsa == 0) {
                continue;
            }
            std::optional<Shared::Node> node;
            {
                std::lock_guard lock(s.bsa_mutex);
                if (const auto it = s.bsas.find(st.bsa); it != s.bsas.end() && it->second.node != 0) {
                    node = it->second;
                }
            }
            if (!st.clear.empty()) {
                // Pushes nothing: each of its bodies to layer mask 0, through the game's own setter.
                const std::uint64_t body = st.clear.back();
                st.clear.pop_back();
                CoopPuppet::Call c;
                c.function = main_ + kLayerMaskSetter;
                c.x[0] = body;
                c.x[1] = 0;
                pending_ = Pending::layer;
                return c;
            }
            std::int32_t brain_now = 0;
            if (!node && !st.brain_done && (!st.brain_at_ms || now_ms - *st.brain_at_ms >= CoopEnemyFormsGame::kBrainReaskMs) &&
                guest.Read(st.bsa + bn::addr::kBsaBrainVerb, &brain_now, sizeof brain_now) &&
                CoopEnemyForms::SetDrivenBrainVerbNow(brain_now)) {
                // (the game's LandBattle enum number, only once its own brain chose its first verb and while not in
                // it: the rc17f/rc17j crash, as our own form's)
                // Held in the fight brain verb (as our own form) until its own fight AI asks a move: that names the
                // node the sender's moves are asked with.
                st.brain_done = true;
                st.brain_at_ms = now_ms;
                CoopPuppet::Call c;
                c.function = main_ + bn::addr::kSetBrainVerb;
                c.x[0] = st.bsa;
                c.x[1] = static_cast<std::uint64_t>(CoopEnemyFormsGame::kDrivenBrainVerb);
                c.x[2] = 1;  // force
                c.x[3] = 0;
                c.copy_game = true;
                pending_ = Pending::brain;
                return c;
            }
            if (!st.snap_done && st.target_known) {
                st.snap_done = true;
                const float dx = st.at[0] - st.target[0], dy = st.at[1] - st.target[1], dz = st.at[2] - st.target[2];
                if (std::sqrt(dx * dx + dy * dy + dz * dz) > kPlaceM &&
                    guest.Write(st.actor + kActorPosition, st.target.data(), sizeof st.target)) {
                    // On the player's place through the game's own physics-aware setter (as our form's Link).
                    st.at = st.target;
                    CoopPuppet::Call c;
                    c.function = main_ + CoopPuppet::addr::kSetMatrix;
                    c.x[0] = st.actor;
                    c.x[1] = 0;
                    pending_ = Pending::setter;
                    return c;
                }
            }
            if (node && !st.move_done) {
                st.move_done = true;
                if (auto call = Move(guest, key, st, *node)) {
                    return call;
                }
            }
        }
        return std::nullopt;
    }

private:
    enum class Pending : std::uint8_t { none, malloc, brain, setter, layer, move };
    struct State {
        std::uint8_t player = 0;
        std::uint32_t epoch = 0;
        std::uint64_t actor = 0;
        std::uint64_t bsa = 0;
        std::array<float, 3> at{};      // the copy's place (this frame's read)
        std::array<float, 3> target{};  // its player's sampled place
        bool target_known = false;
        std::optional<std::uint64_t> brain_at_ms;
        std::uint32_t done = 0;  // the seq of the newest move asked (fc::Copies::After)
        std::vector<std::uint64_t> clear;  // bodies still to set to layer mask 0 this frame
        // This frame's:
        bool brain_done = false;
        bool snap_done = false;
        bool move_done = false;
        // Said once:
        bool said_live = false;
        bool said_node = false;
        int refusals = 0;
        std::uint32_t asks_noted = 0;
    };

    void Answer(std::uint64_t result) {
        const Pending was = std::exchange(pending_, Pending::none);
        switch (was) {
        case Pending::malloc:
            block_ = result;
            if (block_ == 0) {
                Say("no memory for the request block from the game: asked again next frame");
            }
            break;
        case Pending::move: {
            const auto it = states_.find(pending_key_);
            if (it == states_.end()) {
                break;
            }
            State& st = it->second;
            if (result == bn::addr::kActionSlotBusy) {
                break;  // (asked again next frame)
            }
            st.done = pending_seq_;
            if (result != bn::addr::kActionTaken && st.refusals++ < 3) {
                Say("player " + std::to_string(st.player) + "'s copy: the game refused verb " +
                    std::to_string(pending_verb_) + " (" + std::to_string(result) + "), the next move goes on");
            }
            break;
        }
        case Pending::brain:
        case Pending::setter:
        case Pending::layer:
        case Pending::none:
            break;
        }
    }

    void NewFrame(CoopPuppet::Guest& guest) {
        Shared& s = TheShared();
        std::vector<Shared::Target> targets;
        {
            std::lock_guard lock(s.mutex);
            main_ = s.main_base;
            targets = s.targets;
        }
        if (main_ != main_seen_) {
            // A new game (or none): nothing we had is there any more.
            main_seen_ = main_;
            block_ = 0;
            states_.clear();
        }
        malloc_tried_ = false;
        const auto live = CoopSpawn::TheDirector().Live();
        std::map<std::uint64_t, State> next;
        std::set<std::uint64_t> live_keys;
        for (const Shared::Target& t : targets) {
            State st;
            if (const auto it = states_.find(t.key); it != states_.end()) {
                st = it->second;
            }
            st.player = t.player;
            st.epoch = t.epoch;
            st.target = t.at;
            st.target_known = true;
            st.brain_done = st.snap_done = st.move_done = false;
            std::uint64_t actor = 0;
            if (const auto it = live.find(t.key); it != live.end()) {
                actor = it->second;
            }
            std::uint64_t table = 0, bsa = 0;
            if (actor == 0 || !CoopFairy::ActorPresent(guest, actor) ||
                !guest.Read(actor + kActorComponents, &table, sizeof table) || table == 0 ||
                !guest.Read(table + bn::addr::kComponentBsa, &bsa, sizeof bsa) || bsa == 0 ||
                !guest.Read(actor + kActorPosition, st.at.data(), sizeof st.at)) {
                actor = 0;
                bsa = 0;
            }
            if (actor != st.actor) {
                // Made (or made again): its driving starts afresh, from the newest move.
                st.brain_at_ms.reset();
                st.done = 0;
                st.said_node = false;
                if (actor != 0) {
                    Say("player " + std::to_string(t.player) + "'s copy is live (actor " + Hex(actor) + ", BSA " +
                        Hex(bsa) + ")");
                }
            }
            st.actor = actor;
            st.bsa = bsa;
            st.clear = actor != 0 ? fc::BodiesToClear(ReadBodies(guest, actor)) : std::vector<std::uint64_t>{};
            if (actor != 0) {
                live_keys.insert(t.key);
            }
            next.emplace(t.key, std::move(st));
        }
        states_ = std::move(next);
        {
            std::lock_guard lock(s.bsa_mutex);
            std::map<std::uint64_t, Shared::Node> bsas;
            for (const auto& [key, st] : states_) {
                if (st.bsa != 0) {
                    const auto it = s.bsas.find(st.bsa);
                    bsas.emplace(st.bsa, it != s.bsas.end() ? it->second : Shared::Node{});
                }
            }
            s.bsas = std::move(bsas);
            s.bsa_count.store(s.bsas.size(), std::memory_order_release);
        }
        std::lock_guard lock(s.mutex);
        s.live = std::move(live_keys);
    }

    std::optional<CoopPuppet::Call> Move(CoopPuppet::Guest& guest, std::uint64_t key, State& st,
                                         const Shared::Node& node) {
        Shared& s = TheShared();
        fc::Copies::Next next;
        {
            std::lock_guard lock(s.mutex);
            next = s.copies.After(st.player, st.epoch, st.done);
        }
        if (!st.said_node) {
            st.said_node = true;
            Say("player " + std::to_string(st.player) + "'s copy: its own AI named its node, their moves drive it now");
        }
        const auto pick = fc::Copies::ToAsk(next.moves, st.done);
        if (!pick) {
            return std::nullopt;
        }
        const proto::FormMove& move = *pick;
        if (st.asks_noted < 12 || st.asks_noted % 50 == 0) {
            std::int32_t slot = -1;
            guest.Read(bn::addr::ActionVerbAt(st.bsa, 0), &slot, sizeof slot);
            Say("form copy: player " + std::to_string(st.player) + " verb " + std::to_string(move.action.verb) +
                " seq " + std::to_string(move.seq) + " asked (slot was " + std::to_string(slot) + ")");
        }
        ++st.asks_noted;
        const bn::Request r = bn::RequestFromAction(move.action, node.node);
        if (!guest.Write(block_, r.data(), r.size())) {
            return std::nullopt;
        }
        CoopPuppet::Call c;
        c.function = main_ + bn::addr::kRequestActionVerb;
        c.x[0] = st.bsa;
        c.x[1] = block_;
        c.x[2] = move.action.changed ? 1 : 0;
        c.copy_game = true;  // (what its move makes, a shot, is a copy's: harmless here, docs/objects.md)
        pending_ = Pending::move;
        pending_key_ = key;
        pending_seq_ = move.seq;
        pending_verb_ = move.action.verb;
        return c;
    }

    Pending pending_ = Pending::none;
    std::uint64_t pending_key_ = 0;
    std::uint32_t pending_seq_ = 0;
    std::int32_t pending_verb_ = 0;
    std::uint64_t main_ = 0;
    std::uint64_t main_seen_ = 0;
    std::uint64_t block_ = 0;
    bool malloc_tried_ = false;
    std::map<std::uint64_t, State> states_;
};

Caller& TheCaller() {
    static Caller c;
    return c;
}

void UseCaller() {
    static const bool registered = [] {
        CoopSpawn::UseDirector();  // (the copies are made by the copy director)
        CoopSvc::AddCaller(CoopCallerOrders::kFormCopies, [](CoopPuppet::Guest& guest, bool after_call,
                                                             std::uint64_t result, std::uint64_t now_ms) {
            return TheCaller().Next(guest, after_call, result, now_ms);
        });
        return true;
    }();
    (void)registered;
}

// The present thread's side.
struct FrameSide {
    std::optional<std::set<std::string>> pack;  // the installed packs' copies (read once)
    bool drawing = false;
    std::set<std::uint64_t> asked;  // keys asked from the director (for the log lines)
};

FrameSide& TheFrameSide() {
    static FrameSide f;
    return f;
}

void Stop(Shared& s, FrameSide& f) {
    if (f.drawing) {
        CoopSpawn::TheDirector().SetFormCopies(0, {});
        f.drawing = false;
        f.asked.clear();
    }
    std::lock_guard lock(s.mutex);
    s.copies.Clear();
    s.sender.Reset();
    s.resend = false;
    s.targets.clear();
    s.main_base = 0;
    s.live.clear();
}

}  // namespace

void SetOurs(bool on, std::uint64_t epoch, std::string_view kind) {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    s.ours_on = on;
    s.ours_epoch = static_cast<std::uint32_t>(epoch);
    s.ours_kind = std::string(kind);
}

void OurMoveTaken(const coop::protocol::BossAction& action) {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    if (s.ours_on) {
        s.sender.Taken(s.ours_epoch, action);
        // design-forms-control-452 P4: each move the others' copies get (first 12 a form, then every 50th).
        const std::uint32_t seq = s.sender.Seq();
        if (seq <= 12 || seq % 50 == 0) {
            Say("form copy: our verb " + std::to_string(action.verb) + " seq " + std::to_string(seq) + " sent");
        }
    }
}

void OnEvent(const coop::net::Event& event) {
    if (!SwitchOnNow()) {
        return;
    }
    Shared& s = TheShared();
    if (event.kind == coop::net::EventKind::player_left) {
        std::lock_guard lock(s.mutex);
        s.copies.Forget(event.player);
        return;
    }
    if (event.kind == coop::net::EventKind::player_joined) {
        std::lock_guard lock(s.mutex);
        s.resend = true;
        return;
    }
    if (event.kind != coop::net::EventKind::message) {
        return;
    }
    if (const auto* m = std::get_if<proto::PlayerForm>(&event.message)) {
        std::lock_guard lock(s.mutex);
        s.copies.Form(*m, SteadyMs());
    } else if (const auto* moves = std::get_if<proto::FormMoves>(&event.message)) {
        std::lock_guard lock(s.mutex);
        s.copies.Moves(*moves);
    } else if (const auto* kill = std::get_if<proto::KillCredit>(&event.message)) {
        std::uint8_t self = 0;
        {
            std::lock_guard lock(s.mutex);
            self = s.self;
        }
        if (const auto hash = fc::CreditFor(*kill, self, [](std::string_view enemy) -> std::optional<std::uint32_t> {
                if (const auto c = CoopEnemyFormsUnlock::CounterFor(enemy)) {
                    return c->hash;
                }
                return std::nullopt;
            })) {
            const bool added = CoopEnemyFormsUnlock::Credit(*hash);
            Say("player " + std::to_string(kill->player_number) + "'s game: our hit killed its " + kill->enemy +
                (added ? ": counted for our kill record" : ": not counted (dropped)"));
        }
    }
}

void Frame(std::uint64_t main_base, const std::optional<std::string>& scene, coop::host::Session* session,
           std::uint64_t server_now_us) {
    Shared& s = TheShared();
    FrameSide& f = TheFrameSide();
    if (!SwitchOnNow() || session == nullptr || main_base == 0) {
        Stop(s, f);
        return;
    }
    if (!f.pack) {
        f.pack = InstalledCopies();
        Say(f.pack->empty() ? std::string("the puppet pack has no form copy (made before row 342 P3): the others' "
                                          "forms show as their Link")
                            : "on: the others' forms show as the enemy");
    }
    const std::uint64_t now_ms = SteadyMs();

    // Ours.
    fc::Sender::Out out;
    {
        std::lock_guard lock(s.mutex);
        fc::Sender::Ours ours{s.ours_on, s.ours_epoch, s.ours_kind, scene.value_or("")};
        out = s.sender.Tick(ours, std::exchange(s.resend, false), now_ms);
    }
    if (out.form) {
        const bool sent = session->with_client([&](coop::net::Client& c) { return c.send(*out.form); });
        Say(std::string(out.form->on ? "our form " + out.form->kind + " (epoch " + std::to_string(out.form->epoch) +
                                           ") said to the others"
                                     : "back to Link said to the others") +
            (sent ? "" : " (not sent)"));
    }
    if (out.moves) {
        session->with_client([&](coop::net::Client& c) { return c.send(*out.moves); });
    }
    {
        std::uint8_t self = 0;
        session->with_client([&](coop::net::Client& c) {
            self = c.player_number();
            return true;
        });
        std::lock_guard lock(s.mutex);
        s.self = self;
    }

    // Theirs.
    std::vector<fc::Copies::Want> wants, gave_up;
    {
        std::lock_guard lock(s.mutex);
        wants = s.copies.Plan(scene, *f.pack, now_ms, &gave_up);
    }
    for (const auto& g : gave_up) {
        Say("player " + std::to_string(g.player) + "'s " + g.actor + " was not made within " +
            std::to_string(fc::Copies::kMakeMs) + " ms: their Link copy stays shown for this form");
    }
    std::vector<Shared::Target> targets;
    std::vector<CoopSpawn::Copy> copies;
    if (!wants.empty()) {
        UseCaller();
        std::map<std::uint8_t, CoopPuppet::Vec3> places;
        for (const CoopPuppet::Remote& r : CoopPuppet::Collect(session, server_now_us)) {
            places[r.number] = r.position;
        }
        for (const auto& w : wants) {
            const auto it = places.find(w.player);
            if (it == places.end()) {
                continue;  // (no fresh place of theirs: made once one comes)
            }
            const std::uint64_t key = KeyOf(w.player, w.epoch);
            CoopSpawn::Copy c;
            c.key = key;
            c.actor = w.actor;
            c.position = it->second;
            c.place = false;  // (the caller moves it)
            c.real = true;    // the pack's own actor by its name, never a stand-in
            copies.push_back(std::move(c));
            targets.push_back({key, w.player, w.epoch, it->second});
            if (f.asked.insert(key).second) {
                Say("player " + std::to_string(w.player) + " is a " + w.actor + ": asked at their place");
            }
        }
    }
    std::erase_if(f.asked, [&](std::uint64_t key) {
        return std::none_of(targets.begin(), targets.end(), [&](const Shared::Target& t) { return t.key == key; });
    });
    if (f.drawing || !copies.empty()) {
        CoopSpawn::TheDirector().SetFormCopies(main_base, std::move(copies));
        f.drawing = !targets.empty();
    }
    std::lock_guard lock(s.mutex);
    s.main_base = main_base;
    for (const auto& w : wants) {
        s.copies.Live(w.player, w.epoch, s.live.contains(KeyOf(w.player, w.epoch)));
    }
    s.targets = std::move(targets);
}

std::set<std::uint8_t> HideLinkOf() {
    if (!SwitchOnNow()) {
        return {};
    }
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    return s.copies.HideLinkOf();
}

bool IsCopy(std::uint64_t bsa) noexcept {
    Shared& s = TheShared();
    if (bsa == 0 || s.bsa_count.load(std::memory_order_acquire) == 0) {
        return false;
    }
    std::lock_guard lock(s.bsa_mutex);
    return s.bsas.contains(bsa);
}

bool OnBrainVerb(std::uint64_t bsa, bool own, std::int32_t now) noexcept {
    return CoopEnemyForms::RefuseOwnBrainVerb(IsCopy(bsa), own, now);
}

bool OnRequest(std::uint64_t bsa, const CoopBossNative::Request& request, bool own, std::uint64_t* answer,
               std::optional<std::int32_t> brain) {
    if (own || !IsCopy(bsa)) {
        return false;  // (every other actor's, and our caller's own asks of the sender's moves: the game's)
    }
    const auto a = bn::ActionFromRequest(request);
    if (!a) {
        return false;
    }
    std::uint64_t node = 0;
    std::memcpy(&node, request.data() + bn::addr::kReqNode, sizeof node);
    if (node != 0 && CoopEnemyForms::LearnsNodeIn(brain)) {  // (only the fight's node, as our own form's)
        Shared& s = TheShared();
        std::lock_guard lock(s.bsa_mutex);
        if (const auto it = s.bsas.find(bsa); it != s.bsas.end()) {
            it->second = Shared::Node{node, a->slot, a->flags};
        }
    }
    if (fc::WorldVerb(a->verb)) {
        return false;
    }
    // Driven by its player's moves: its own fight AI's asks are answered as taken and never run.
    *answer = bn::addr::kActionTaken;
    return true;
}

}  // namespace CoopFormCopiesGame
