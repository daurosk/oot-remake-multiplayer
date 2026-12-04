// Squadala co-op: row 342 P-ANCHOR, our Link anchored under the player's enemy form (coop_form_anchor.h).
#include "coop_form_anchor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "coop_boss_native.h"

namespace CoopFormAnchor {
namespace {

namespace ef = CoopEnemyForms;
namespace bn = CoopBossNative;

constexpr std::uint64_t kActorComponents = bn::addr::kActorComponents;      // 0x270
constexpr std::uint64_t kActorPosition = CoopPuppet::addr::kActorPosition;  // 0x31c
constexpr std::uint64_t kActorFlags = CoopCharColours::kActorFlags;         // 0x4ac (ef::BodyHide bits)
static_assert(ef::BodyHide::kShownBit == CoopCharColours::kShownBit);

std::string Hex(std::uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "0x%llx", static_cast<unsigned long long>(v));
    return b;
}

void Put64(std::array<std::uint8_t, FakeNode::kSize>& out, std::size_t at, std::uint64_t v) {
    std::memcpy(out.data() + at, &v, sizeof v);
}

}  // namespace

std::vector<EntityOff::Set> EntityOff::Off(const std::vector<Body>& now) {
    std::vector<Set> calls;
    for (const Body& b : now) {
        if (b.body == 0 || !b.settled || (b.mask & bit_) == 0) {
            continue;  // (not read as the node reads it, or the layer already off: nothing to do)
        }
        auto it = std::find_if(kept_.begin(), kept_.end(), [&](const Set& k) { return k.first == b.body; });
        if (it == kept_.end()) {
            kept_.emplace_back(b.body, b.mask);
        } else {
            it->second = b.mask;  // the game turned it on again: its newer mask is the one given back
        }
        calls.emplace_back(b.body, b.mask & ~bit_);
    }
    return calls;
}

std::vector<EntityOff::Set> EntityOff::Back(const std::vector<Body>& now) {
    std::vector<Set> calls;
    for (const Set& k : kept_) {
        const auto it = std::find_if(now.begin(), now.end(), [&](const Body& b) { return b.body == k.first; });
        if (it != now.end() && it->mask == (k.second & ~bit_)) {
            calls.push_back(k);
        }
    }
    kept_.clear();
    return calls;
}

MoveState::Do MoveState::Step(bool in_form, std::optional<std::int32_t> now) {
    if (!now) {
        return Do::none;
    }
    if (in_form) {
        if (!std::exchange(seen_, true) && *now == addr::kStateFree) {
            return Do::none;  // (Free before our first ask: the game's own, never given back by us)
        }
        if (*now != addr::kStateFree) {
            ours_ = true;
            return Do::free;
        }
        return Do::none;
    }
    seen_ = false;
    if (!std::exchange(ours_, false)) {
        return Do::none;
    }
    return *now == addr::kStateFree ? Do::back : Do::none;
}

std::array<std::uint8_t, FakeNode::kSize> FakeNode::Build(std::uint64_t at, std::uint64_t actor) {
    std::array<std::uint8_t, kSize> out{};
    Put64(out, 0x08, at + 0x40);
    Put64(out, 0x40 + 0x08, at + 0x80);
    Put64(out, 0x80 + addr::kNodeActor, actor);
    return out;
}

void Anchor::Begin(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t link, std::uint64_t form,
                   const std::array<float, 3>& form_at, const std::optional<std::array<float, 9>>& form_rows,
                   bool keep_hidden) {
    pending_ = Pending::none;
    calls_.clear();
    lock_.reset();
    const bool placed_last = std::exchange(placed_, false);
    malloc_tried_ = state_done_ = false;
    if (main != main_) {
        // A new game (or none): the node block was the old game's heap, never written or called again
        // (as coop_form_copies_game.cpp NewFrame on a main change).
        block_ = 0;
        frees_ = 0;
    }
    if (main == 0 || link != link_) {
        // No game, or another Link (or none): nothing of ours is on him, never a call on his old bodies.
        hidden_ = false;
        body_.Reset();
        gear_.clear();
        Drop();
    }
    main_ = main;
    link_ = main == 0 ? 0 : link;
    const std::uint64_t was = form_;
    form_ = link_ == 0 ? 0 : form;
    form_at_ = form_at;
    form_rows_.reset();
    if (form_rows && std::all_of(form_rows->begin(), form_rows->end(), [](float v) { return std::isfinite(v); })) {
        form_rows_ = form_rows;
    }
    if (form_ != was) {
        form_entities_.Reset();  // design-forms-0433 F4: another form (or none): its bodies are new
        form_entities_said_ = false;
        layers_said_ = false;  // another form (or none): its sensor layers are logged afresh (design-form-attack A1 step 4)
    }
    if (link_ == 0) {
        return;
    }
    if (form_ != 0) {
        Hide(guest);
        CheckSelfLock(guest);
        std::array<float, 3> link_at{};
        if (placed_last && guest.Read(link_ + kActorPosition, link_at.data(), sizeof link_at)) {
            const float dx = link_at[0] - form_at_[0], dz = link_at[2] - form_at_[2];
            const float off = std::sqrt(dx * dx + dz * dz);
            if (std::isfinite(off)) {
                ++gap_.frames;
                gap_.sum_m += off;
                gap_.max_m = std::max(gap_.max_m, off);
            }
        }
    } else if (keep_hidden && hidden_) {
        Hide(guest);  // (form to form: the next form is on its way; Link is not seen between, design-form-unlock-counts)
    } else {
        self_locks_ = 0;
        Show(guest);
    }
}

void Anchor::CheckSelfLock(CoopPuppet::Guest& guest) {
    std::uint64_t manager = 0;
    std::uint32_t lock_id = addr::kNoLock, form_id = addr::kNoLock;
    if (!guest.Read(main_ + addr::kLockManagerSlot, &manager, sizeof manager) || manager == 0 ||
        !guest.Read(manager + addr::kLockLink + addr::kLockLinkId, &lock_id, sizeof lock_id) ||
        lock_id == addr::kNoLock || !guest.Read(form_ + addr::kActorId, &form_id, sizeof form_id)) {
        return;
    }
    if (!SelfLock(lock_id, form_id)) {
        lock_ = lock_id;
        return;
    }
    if (self_locks_++ % 600 == 0) {
        say_("our lock-on is on our own form (id " + Hex(form_id) + ", " + std::to_string(self_locks_) +
             " frames this spell): the form still has a lock-on sender (P-AI drops AttentionSenderRef)");
    }
}

std::optional<CoopPuppet::Call> Anchor::Next(CoopPuppet::Guest& guest) {
    if (main_ == 0 || link_ == 0 || pending_ != Pending::none) {
        return std::nullopt;
    }
    if (!calls_.empty()) {
        const CoopPuppet::Call c = calls_.front();
        calls_.erase(calls_.begin());
        pending_ = Pending::call;
        return c;
    }
    if (!state_done_) {
        if (form_ == 0 && !state_.Ours()) {
            state_.Reset();  // (nothing of ours on his controller)
            state_done_ = true;
        } else if (block_ == 0) {
            if (malloc_tried_) {
                state_done_ = true;  // (asked again next frame)
            } else {
                malloc_tried_ = true;
                CoopPuppet::Call c;
                c.function = main_ + bn::addr::kMalloc;
                c.x[0] = FakeNode::kSize;
                pending_ = Pending::malloc;
                return c;
            }
        } else {
            state_done_ = true;
            switch (state_.Step(form_ != 0, StateNow(guest))) {
            case MoveState::Do::free:
                if (frees_++ < 4) {
                    say_("anchor: our Link's controller to the game's Free move state (" + std::to_string(frees_) +
                         ")");
                }
                if (auto c = FreeCall(guest, addr::kFreeEnter)) {
                    return c;
                }
                break;
            case MoveState::Do::back:
                say_("anchor: our Link's controller back on the ground move state");
                if (auto c = FreeCall(guest, addr::kFreeLeave)) {
                    return c;
                }
                break;
            case MoveState::Do::none:
                break;
            }
            if (form_ != 0 && !StateNow(guest)) {
                Failed(kFailState, "his move state (no Free asked)");
            }
        }
    }
    if (form_ != 0 && !placed_) {
        placed_ = true;
        // Our Link on the form's place (its actor place: its ground point, no height added), through the game's own
        // setter (as ExecuteActorForceSetMtx): he keeps the camera, the loading zones and the attention there.
        if (guest.Write(link_ + kActorPosition, form_at_.data(), sizeof form_at_)) {
            if (form_rows_) {
                // The form's rotation rows as read (no maths of ours): Link faces as the form does, so the camera's
                // re-centre (a ZL tap with no target) goes behind the form.
                guest.Write(link_ + CoopPuppet::addr::kActorRotation, form_rows_->data(), sizeof *form_rows_);
            }
            CoopPuppet::Call c;
            c.function = main_ + CoopPuppet::addr::kSetMatrix;
            c.x[0] = link_;
            c.x[1] = 0;
            pending_ = Pending::call;
            return c;
        }
    }
    return std::nullopt;
}

void Anchor::Answer(std::uint64_t result) {
    if (std::exchange(pending_, Pending::none) == Pending::malloc) {
        block_ = result;
        if (block_ == 0) {
            say_("no memory from the game for the anchor's node block: asked again next frame");
        }
    }
}

std::optional<CoopPuppet::Call> Anchor::FreeCall(CoopPuppet::Guest& guest, std::uint64_t function) {
    const auto node = FakeNode::Build(block_, link_);
    if (!guest.Write(block_, node.data(), node.size())) {
        return std::nullopt;
    }
    CoopPuppet::Call c;
    c.function = main_ + function;
    c.x[0] = block_;
    pending_ = Pending::call;
    return c;
}

CoopCharColours::Game Anchor::GameOf(CoopPuppet::Guest& guest) const {
    CoopCharColours::Game g;
    g.main_base = main_;
    g.read = [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); };
    g.write = [&guest](std::uint64_t a, const void* in, std::size_t n) { return guest.Write(a, in, n); };
    return g;
}

// Hidden while the form is on: his model bits (ef::BodyHide: only the bits we cleared come back), his sensor bodies'
// no-hit, his entity bodies off the Character layer, his gear pieces. Done each frame: the game may change any of
// them itself.
void Anchor::Hide(CoopPuppet::Guest& guest) {
    std::uint32_t before = 0;
    if (!guest.Fetch32(link_ + kActorFlags, 0, ef::BodyHide::kBits, &before)) {
        Failed(kFailFlags, "his actor flags (nothing hidden this frame)");
        return;
    }
    body_.Hidden(before);
    const auto slots = NoHitSlots(guest);
    if (slots.empty()) {
        Failed(kFailSensors, "his sensor bodies or no-hit map (no sensor made no-hit)");
    }
    for (const Slot& slot : slots) {
        std::uint32_t was = 0;
        if (guest.Fetch32(slot.value_at, ef::NoHit::kOurBit, 0, &was) && no_hit_.Marked(slot.body, was)) {
            CoopPuppet::Call c;
            c.function = main_ + addr::kNoHitSetter;
            c.x[0] = slot.body;
            c.x[1] = 1;
            calls_.push_back(c);
        }
    }
    const auto entities = Entities(guest, link_);
    if (entities.empty()) {
        Failed(kFailEntities, "his entity bodies (no layer changed)");
    }
    for (const auto& [body, mask] : entities_.Off(entities)) {
        CoopPuppet::Call c;
        c.function = main_ + addr::kLayerMaskSetter;
        c.x[0] = body;
        c.x[1] = mask;
        calls_.push_back(c);
    }
    // design-forms-0433 F4 (row 476): our form's own entity bodies stop asking to hit the Player layer (our hidden
    // Link inside it), through the same setter, every frame (the game may write a mask back).
    const auto form_bodies = Entities(guest, form_);
    const auto form_calls = form_entities_.Off(form_bodies);
    for (const auto& [body, mask] : form_calls) {
        CoopPuppet::Call c;
        c.function = main_ + addr::kLayerMaskSetter;
        c.x[0] = body;
        c.x[1] = mask;
        calls_.push_back(c);
    }
    if (!form_bodies.empty() && !std::exchange(form_entities_said_, true)) {
        std::string masks;
        for (const auto& b : form_bodies) {
            masks += (masks.empty() ? "" : " ") + Hex(b.mask) + (b.settled ? "" : " (pending)");
        }
        say_("anchor: the form's " + std::to_string(form_calls.size()) + " of " + std::to_string(form_bodies.size()) +
             " entity bodies off the Player layer (masks " + masks + " before)");
    }
    CoopCharColours::HideGear(GameOf(guest), link_, gear_);
    if (!std::exchange(hidden_, true)) {
        // (design-forms-control-452 P1: the owner's play proves the Anchor ran by this line and its "off" twin.)
        say_("anchor: on (" + std::to_string(entities_.Kept()) + " entity bodies off the Character layer, move state " +
             (state_.Ours() ? "Free" : "Free asked next") + ", " + std::to_string(no_hit_.Count()) +
             " sensors no-hit; model-visible bits " + Hex(body_.Ours()) + " off, " + std::to_string(gear_.size()) +
             " gear pieces hidden)");
    }
    if (!layers_said_) {
        if (const auto note = FormSensorLayersNote(guest, form_)) {
            layers_said_ = true;
            say_(*note);
        }
    }
}

std::vector<std::uint64_t> SensorBodiesOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::vector<std::uint64_t> out;
    std::uint64_t table = 0, physics = 0, lists = 0, list = 0;
    std::int32_t n = 0;
    if (actor == 0 || !guest.Read(actor + kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + addr::kComponentPhysics, &physics, sizeof physics) || physics == 0 ||
        !guest.Read(physics + addr::kPhysicsBodies, &lists, sizeof lists) || lists == 0 ||
        !guest.Read(lists + addr::kSensorCount, &n, sizeof n) || n <= 0 || n > addr::kMaxBodyList ||
        !guest.Read(lists + addr::kSensorList, &list, sizeof list) || list == 0) {
        return out;
    }
    for (std::int32_t i = 0; i < n; ++i) {
        std::uint64_t entry = 0, group = 0, items = 0;
        std::int32_t m = 0;
        if (!guest.Read(list + 8 * static_cast<std::uint64_t>(i), &entry, sizeof entry) || entry == 0 ||
            !guest.Read(entry + 8, &group, sizeof group) || group == 0 ||
            !guest.Read(group + 0x10, &m, sizeof m) || m <= 0 || m > addr::kMaxBodyList ||
            !guest.Read(group + 0x18, &items, sizeof items) || items == 0) {
            continue;
        }
        for (std::int32_t j = 0; j < m; ++j) {
            std::uint64_t body = 0;
            if (guest.Read(items + 0x18 * static_cast<std::uint64_t>(j) + 8, &body, sizeof body) && body != 0) {
                out.push_back(body);
            }
        }
    }
    return out;
}

std::optional<std::vector<std::uint32_t>> SensorLayers(CoopPuppet::Guest& guest,
                                                       const std::vector<std::uint64_t>& bodies) {
    std::vector<std::uint32_t> layers;
    for (const std::uint64_t body : bodies) {
        std::uint64_t pending = 0, flags = 0, info = 0;
        std::uint32_t layer = 0;
        if (!guest.Read(body + addr::kBodyPendingB, &pending, sizeof pending)) {
            return std::nullopt;
        }
        if (pending != 0 && guest.Read(pending + addr::kBodyPendingFlags, &flags, sizeof flags) &&
            (flags & addr::kBodyPendingLayerBit) != 0) {
            if (!guest.Read(pending + addr::kBodyPendingLayer, &layer, sizeof layer)) {
                return std::nullopt;
            }
        } else if (!guest.Read(body + addr::kBodyLayerInfo, &info, sizeof info) || info == 0 ||
                   !guest.Read(info + addr::kBodyLayerInfoLayer, &layer, sizeof layer)) {
            return std::nullopt;
        } else {
            layer &= addr::kBodyLayerBits;
        }
        layers.push_back(layer);
    }
    return layers;
}

std::string SensorLayersLine(const std::vector<std::uint32_t>& layers) {
    std::string line = "follow: the form's sensor layers:";
    std::size_t attack = 0, enemy_attack = 0, target = 0, enemy = 0;
    for (const std::uint32_t l : layers) {
        line += " " + std::to_string(l);
        attack += l == addr::kLayerPlayerAttack ? 1 : 0;
        enemy_attack += l == addr::kLayerEnemyAttack ? 1 : 0;
        target += l == addr::kLayerPlayer ? 1 : 0;
        enemy += l == addr::kLayerEnemy ? 1 : 0;
    }
    line += " (" + std::to_string(attack) + " attack sensors on PlayerAttack, " + std::to_string(target) +
            " target sensors on Player";
    if (enemy_attack != 0 || enemy != 0) {
        line += "; still on EnemyAttack " + std::to_string(enemy_attack) + ", on Enemy " + std::to_string(enemy) +
                ": the pack's edit did not reach them";
    }
    return line + ")";
}

std::optional<std::string> FormSensorLayersNote(CoopPuppet::Guest& guest, std::uint64_t form) {
    const std::vector<std::uint64_t> bodies = SensorBodiesOf(guest, form);
    if (bodies.empty()) {
        return std::nullopt;
    }
    const auto layers = SensorLayers(guest, bodies);
    return layers ? std::optional<std::string>(SensorLayersLine(*layers)) : std::nullopt;
}

void Anchor::Show(CoopPuppet::Guest& guest) {
    if (!std::exchange(hidden_, false)) {
        return;
    }
    if (const std::uint32_t back = body_.Back(); back != 0) {
        guest.Fetch32(link_ + kActorFlags, back, 0, nullptr);
    }
    const std::size_t ours = no_hit_.Count();
    std::size_t cleared = 0;
    for (const Slot& slot : NoHitSlots(guest)) {
        std::uint32_t before = 0;
        if (no_hit_.Ours(slot.body) && guest.Fetch32(slot.value_at, 0, ef::NoHit::kOurBit, &before)) {
            ++cleared;
            if (ef::NoHit::Unmarked(before)) {
                CoopPuppet::Call c;
                c.function = main_ + addr::kNoHitSetter;
                c.x[0] = slot.body;
                c.x[1] = 0;
                calls_.push_back(c);
            }
        }
    }
    no_hit_.Reset();
    const std::size_t kept = entities_.Kept();
    const auto back = entities_.Back(Entities(guest, link_));
    form_entities_.Reset();  // (design-forms-0433 F4: nothing given back to the form, which is deleted)
    form_entities_said_ = false;
    for (const auto& [body, mask] : back) {
        CoopPuppet::Call c;
        c.function = main_ + addr::kLayerMaskSetter;
        c.x[0] = body;
        c.x[1] = mask;
        calls_.push_back(c);
    }
    const std::size_t shown = CoopCharColours::ShowOurGear(GameOf(guest), link_, gear_);
    failed_ = 0;  // (a new spell names its failed reads again)
    char gap[128];
    std::snprintf(gap, sizeof gap, "anchor: Link off the body before the set: mean %.2f m, max %.2f m over %llu frames",
                  gap_.frames != 0 ? static_cast<double>(gap_.sum_m) / static_cast<double>(gap_.frames) : 0.0,
                  static_cast<double>(gap_.max_m), static_cast<unsigned long long>(gap_.frames));
    say_(gap);
    gap_ = {};
    say_("anchor: off (" + std::to_string(back.size()) + " of " + std::to_string(kept) + " masks given back, move state " +
         (state_.Ours() ? "back to the ground next" : "not ours, left") + ", our no-hit bit off " +
         std::to_string(cleared) + " of " + std::to_string(ours) + " sensors, " + std::to_string(shown) +
         " gear pieces shown)");
}

void Anchor::Failed(std::uint32_t bit, const char* what) {
    if ((failed_ & bit) == 0) {
        failed_ |= bit;
        say_(std::string("anchor: could not read our Link's ") + what);
    }
}

void Anchor::Drop() {
    failed_ = 0;
    no_hit_.Reset();
    entities_.Reset();
    form_entities_.Reset();
    form_entities_said_ = false;
    state_.Reset();
    calls_.clear();
}

// Link's sensor bodies as the game's Life invincibility walks them, each with its no-hit map value's address
// (ef::NoHit). A part unread: that part is skipped (nothing done on it).
std::vector<Anchor::Slot> Anchor::NoHitSlots(CoopPuppet::Guest& guest) const {
    std::vector<Slot> out;
    std::uint64_t table = 0, physics = 0, lists = 0, list = 0, map = 0, keys = 0, values = 0;
    std::int32_t n = 0, slots = 0;
    if (link_ == 0 || !guest.Read(link_ + kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + addr::kComponentPhysics, &physics, sizeof physics) || physics == 0 ||
        !guest.Read(physics + addr::kPhysicsBodies, &lists, sizeof lists) || lists == 0 ||
        !guest.Read(lists + addr::kSensorCount, &n, sizeof n) || n <= 0 || n > addr::kMaxBodyList ||
        !guest.Read(lists + addr::kSensorList, &list, sizeof list) || list == 0 ||
        !guest.Read(table + bn::addr::kComponentNoHit, &map, sizeof map) || map == 0 ||
        !guest.Read(map + bn::addr::kNoHitKeys, &keys, sizeof keys) || keys == 0 ||
        !guest.Read(map + bn::addr::kNoHitValues, &values, sizeof values) || values == 0 ||
        !guest.Read(map + bn::addr::kNoHitSlots, &slots, sizeof slots) || slots <= 0 ||
        slots > bn::addr::kNoHitMaxSlots) {
        return out;
    }
    std::vector<std::uint64_t> bodies;
    for (std::int32_t i = 0; i < n; ++i) {
        std::uint64_t entry = 0, group = 0, items = 0;
        std::int32_t m = 0;
        if (!guest.Read(list + 8 * static_cast<std::uint64_t>(i), &entry, sizeof entry) || entry == 0 ||
            !guest.Read(entry + 8, &group, sizeof group) || group == 0 ||
            !guest.Read(group + 0x10, &m, sizeof m) || m <= 0 || m > addr::kMaxBodyList ||
            !guest.Read(group + 0x18, &items, sizeof items) || items == 0) {
            continue;
        }
        for (std::int32_t j = 0; j < m; ++j) {
            std::uint64_t body = 0;
            if (guest.Read(items + 0x18 * static_cast<std::uint64_t>(j) + 8, &body, sizeof body) && body != 0) {
                bodies.push_back(body);
            }
        }
    }
    for (std::int32_t i = 0; i < slots; ++i) {
        std::uint64_t key = 0;
        if (guest.Read(keys + 8 * static_cast<std::uint64_t>(i), &key, sizeof key) && key != 0 &&
            std::find(bodies.begin(), bodies.end(), key) != bodies.end()) {
            out.push_back({key, values + 4 * static_cast<std::uint64_t>(i)});
        }
    }
    return out;
}

// An actor's ENTITY bodies (only: Link's, or our form's for design-forms-0433 F4), each with its layer mask read as the
// layer-mask node's enter reads it.
std::vector<EntityOff::Body> Anchor::Entities(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::vector<EntityOff::Body> out;
    std::uint64_t table = 0, physics = 0, lists = 0, list = 0;
    std::int32_t n = 0;
    if (actor == 0 || !guest.Read(actor + kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + addr::kComponentPhysics, &physics, sizeof physics) || physics == 0 ||
        !guest.Read(physics + addr::kPhysicsBodies, &lists, sizeof lists) || lists == 0 ||
        !guest.Read(lists + addr::kEntityCount, &n, sizeof n) || n <= 0 || n > addr::kMaxBodyList ||
        !guest.Read(lists + addr::kEntityList, &list, sizeof list) || list == 0) {
        return out;
    }
    for (std::int32_t i = 0; i < n; ++i) {
        std::uint64_t entry = 0, group = 0, items = 0;
        std::int32_t m = 0;
        if (!guest.Read(list + 8 * static_cast<std::uint64_t>(i), &entry, sizeof entry) || entry == 0 ||
            !guest.Read(entry + 8, &group, sizeof group) || group == 0 ||
            !guest.Read(group + 0x10, &m, sizeof m) || m <= 0 || m > addr::kMaxBodyList ||
            !guest.Read(group + 0x18, &items, sizeof items) || items == 0) {
            continue;
        }
        for (std::int32_t j = 0; j < m; ++j) {
            EntityOff::Body b;
            std::uint64_t a = 0, pending = 0, flags = 0;
            if (!guest.Read(items + 0x18 * static_cast<std::uint64_t>(j) + 8, &b.body, sizeof b.body) ||
                b.body == 0 || !guest.Read(b.body + addr::kBodyMask, &b.mask, sizeof b.mask) ||
                !guest.Read(b.body + addr::kBodyPendingA, &a, sizeof a) ||
                !guest.Read(b.body + addr::kBodyPendingB, &pending, sizeof pending)) {
                continue;
            }
            if (pending != 0 && !guest.Read(pending + addr::kBodyPendingFlags, &flags, sizeof flags)) {
                continue;
            }
            b.settled = a == 0 && (flags & addr::kBodyPendingBit) == 0;
            out.push_back(b);
        }
    }
    return out;
}

// The controller's move state now, read as the Free node reads it (none: a part unread or no controller).
std::optional<std::int32_t> Anchor::StateNow(CoopPuppet::Guest& guest) const {
    std::uint64_t table = 0, physics = 0, lists = 0, cct = 0, controller = 0, machine = 0;
    std::int32_t now = 0;
    if (link_ == 0 || !guest.Read(link_ + kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + addr::kComponentPhysics, &physics, sizeof physics) || physics == 0 ||
        !guest.Read(physics + addr::kPhysicsBodies, &lists, sizeof lists) || lists == 0 ||
        !guest.Read(lists + addr::kCct, &cct, sizeof cct) || cct == 0 ||
        !guest.Read(cct + addr::kCctController, &controller, sizeof controller) || controller == 0 ||
        !guest.Read(controller + addr::kControllerStates, &machine, sizeof machine) || machine == 0 ||
        !guest.Read(machine + addr::kStateNow, &now, sizeof now)) {
        return std::nullopt;
    }
    return now;
}

}  // namespace CoopFormAnchor
