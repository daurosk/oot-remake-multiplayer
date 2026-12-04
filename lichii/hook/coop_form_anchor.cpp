// Squadala co-op: design-forms-native-463 P2, Link drives, the body follows (coop_form_anchor.h).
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
namespace fc = CoopFormCopies;

constexpr std::uint64_t kActorComponents = bn::addr::kActorComponents;      // 0x270
constexpr std::uint64_t kActorPosition = CoopPuppet::addr::kActorPosition;  // 0x31c
constexpr std::uint64_t kActorRotation = CoopPuppet::addr::kActorRotation;  // 0x328
constexpr std::uint64_t kActorFlags = CoopCharColours::kActorFlags;         // 0x4ac (ef::BodyHide bits)
static_assert(ef::BodyHide::kShownBit == CoopCharColours::kShownBit);
static_assert(kActorRotation == kActorPosition + 12);  // (the setter's one +0x31c..+0x34b transform, design fact 5)

std::string Hex(std::uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "0x%llx", static_cast<unsigned long long>(v));
    return b;
}

std::string Metres(float v) {
    char b[24];
    std::snprintf(b, sizeof b, "%.3f", static_cast<double>(v));
    return b;
}

}  // namespace

void Follow::Begin(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t link, std::uint64_t form,
                   bool keep_hidden) {
    pending_ = false;
    calls_.clear();
    lock_.reset();
    placed_last_ = std::exchange(placed_, false);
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
    if (form_ != was) {
        // Another form (or none): its bodies and its gap are counted afresh; never a call on the old form's bodies.
        cleared_.clear();
        bodies_said_ = false;
        layers_said_ = false;
        placed_last_ = false;  // (the gap itself is logged by Show and reset there, or reset below for a new form)
    }
    link_at_.reset();
    if (link_ == 0) {
        return;
    }
    if (form_ != 0) {
        std::array<float, 3> at{};
        std::array<float, 9> rows{};
        const auto finite = [](float v) { return std::isfinite(v); };
        if (guest.Read(link_ + kActorPosition, at.data(), sizeof at) &&
            guest.Read(link_ + kActorRotation, rows.data(), sizeof rows) && std::all_of(at.begin(), at.end(), finite) &&
            std::all_of(rows.begin(), rows.end(), finite)) {
            link_at_ = at;
            link_rows_ = rows;
        } else {
            Failed(kFailLink, "our Link's transform (the form not set this frame)");
        }
        if (was != form_) {
            gap_ = {};  // (a new form: its own gap)
        }
        NoteGap(guest);
        Hide(guest);
        ClearForm(guest);
        CheckSelfLock(guest);
    } else if (keep_hidden && hidden_) {
        Hide(guest);  // (form to form: the next form is on its way; Link is not seen between, design-form-unlock-counts)
    } else {
        self_locks_ = 0;
        Show(guest);
    }
}

void Follow::NoteGap(CoopPuppet::Guest& guest) {
    std::array<float, 3> body{};
    if (!placed_last_ || !link_at_ || !guest.Read(form_ + kActorPosition, body.data(), sizeof body)) {
        return;
    }
    const float dx = body[0] - (*link_at_)[0], dz = body[2] - (*link_at_)[2];
    const float gap = std::sqrt(dx * dx + dz * dz);
    if (!std::isfinite(gap)) {
        return;
    }
    ++gap_.frames;
    gap_.sum_m += gap;
    gap_.max_m = std::max(gap_.max_m, gap);
}

void Follow::CheckSelfLock(CoopPuppet::Guest& guest) {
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

std::optional<CoopPuppet::Call> Follow::Next(CoopPuppet::Guest& guest) {
    if (main_ == 0 || link_ == 0 || pending_) {
        return std::nullopt;
    }
    if (!calls_.empty()) {
        const CoopPuppet::Call c = calls_.front();
        calls_.erase(calls_.begin());
        pending_ = true;
        return c;
    }
    if (form_ != 0 && link_at_ && !placed_) {
        placed_ = true;
        // The form on Link's whole transform (design facts 4-5), through the game's own setter as the others' copies
        // are put on their player's place (coop_form_copies_game.cpp snap): position and rotation rows as read from
        // Link (no maths of ours), then ONE kSetMatrix call on the FORM. Nothing is ever written to Link.
        if (guest.Write(form_ + kActorPosition, link_at_->data(), sizeof *link_at_) &&
            guest.Write(form_ + kActorRotation, link_rows_.data(), sizeof link_rows_)) {
            CoopPuppet::Call c;
            c.function = main_ + CoopPuppet::addr::kSetMatrix;
            c.x[0] = form_;
            c.x[1] = 0;
            pending_ = true;
            return c;
        }
        placed_ = false;
    }
    return std::nullopt;
}

void Follow::Answer(std::uint64_t) {
    pending_ = false;
}

CoopCharColours::Game Follow::GameOf(CoopPuppet::Guest& guest) const {
    CoopCharColours::Game g;
    g.main_base = main_;
    g.read = [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); };
    g.write = [&guest](std::uint64_t a, const void* in, std::size_t n) { return guest.Write(a, in, n); };
    return g;
}

// Hidden while the form is on: his model bits (ef::BodyHide: only the bits we cleared come back), his sensor bodies'
// no-hit, his gear pieces. Done each frame: the game may change any of them itself. His bodies' layers and his
// controller are left to the game (he moves as in plain play).
void Follow::Hide(CoopPuppet::Guest& guest) {
    std::uint32_t before = 0;
    if (!guest.Fetch32(link_ + kActorFlags, 0, ef::BodyHide::kBits, &before)) {
        Failed(kFailFlags, "our Link's actor flags (nothing hidden this frame)");
        return;
    }
    body_.Hidden(before);
    const auto slots = NoHitSlots(guest);
    if (slots.empty()) {
        Failed(kFailSensors, "our Link's sensor bodies or no-hit map (no sensor made no-hit)");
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
    CoopCharColours::HideGear(GameOf(guest), link_, gear_);
    if (!std::exchange(hidden_, true)) {
        // (the owner's play proves the Follow ran by this line and its "off" twin)
        say_("follow: on (Link drives, the form follows him; " + std::to_string(no_hit_.Count()) +
             " of his sensors no-hit; model-visible bits " + Hex(body_.Ours()) + " off, " +
             std::to_string(gear_.size()) + " gear pieces hidden)");
    }
}

// The form as our own copy: its entity bodies to layer mask 0 by the game's layer-mask setter, each once
// (CoopFormCopies::BodiesToClear: settled and with a layer on), its sensors kept.
void Follow::ClearForm(CoopPuppet::Guest& guest) {
    const FormBodies bodies = BodiesOf(guest, form_);
    if (bodies.entities.empty() && cleared_.empty()) {
        Failed(kFailForm, "the form's entity bodies (none cleared yet)");
    }
    for (const std::uint64_t body : fc::BodiesToClear(bodies.entities)) {
        CoopPuppet::Call c;
        c.function = main_ + addr::kLayerMaskSetter;
        c.x[0] = body;
        c.x[1] = 0;
        calls_.push_back(c);
        if (std::find(cleared_.begin(), cleared_.end(), body) == cleared_.end()) {
            cleared_.push_back(body);
        }
    }
    if (!bodies_said_ && !bodies.entities.empty()) {
        bodies_said_ = true;
        // (design-forms-native-463 section 7: the builder logs the counts; only entity bodies are cleared)
        say_("follow: the form's " + std::to_string(bodies.entities.size()) +
             " entity bodies to layer mask 0 (as a copy's), its " + std::to_string(bodies.sensors) +
             " sensor bodies kept");
    }
    if (!layers_said_ && bodies_said_) {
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

void Follow::Show(CoopPuppet::Guest& guest) {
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
    const std::size_t shown = CoopCharColours::ShowOurGear(GameOf(guest), link_, gear_);
    failed_ = 0;  // (a new spell names its failed reads again)
    const float mean = gap_.frames != 0 ? gap_.sum_m / static_cast<float>(gap_.frames) : 0.0f;
    say_("follow: off (our no-hit bit off " + std::to_string(cleared) + " of " + std::to_string(ours) + " sensors, " +
         std::to_string(shown) + " gear pieces shown; the form's gap to Link before each set: mean " + Metres(mean) +
         " m, max " + Metres(gap_.max_m) + " m over " + std::to_string(gap_.frames) + " frames)");
    gap_ = {};
}

void Follow::Failed(std::uint32_t bit, const char* what) {
    if ((failed_ & bit) == 0) {
        failed_ |= bit;
        say_(std::string("follow: could not read ") + what);
    }
}

void Follow::Drop() {
    failed_ = 0;
    no_hit_.Reset();
    calls_.clear();
}

// Link's sensor bodies as the game's Life invincibility walks them, each with its no-hit map value's address
// (ef::NoHit). A part unread: that part is skipped (nothing done on it).
std::vector<Follow::Slot> Follow::NoHitSlots(CoopPuppet::Guest& guest) const {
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

// An actor's ENTITY bodies (only), each with its layer mask read as the layer-mask node's enter reads it, and its
// sensor list's count.
FormBodies Follow::BodiesOf(CoopPuppet::Guest& guest, std::uint64_t actor) const {
    FormBodies out;
    std::uint64_t table = 0, physics = 0, lists = 0, list = 0;
    std::int32_t n = 0;
    if (actor == 0 || !guest.Read(actor + kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + addr::kComponentPhysics, &physics, sizeof physics) || physics == 0 ||
        !guest.Read(physics + addr::kPhysicsBodies, &lists, sizeof lists) || lists == 0) {
        return out;
    }
    std::int32_t sensors = 0;
    if (guest.Read(lists + addr::kSensorCount, &sensors, sizeof sensors) && sensors > 0 &&
        sensors <= addr::kMaxBodyList) {
        out.sensors = sensors;
    }
    if (!guest.Read(lists + addr::kEntityCount, &n, sizeof n) || n <= 0 || n > addr::kMaxBodyList ||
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
            fc::Body b;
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
            out.entities.push_back(b);
        }
    }
    return out;
}

}  // namespace CoopFormAnchor
