// SPDX-License-Identifier: GPL-3.0-or-later
//
// Enemy forms, the game's side (coop_enemy_forms_game.h; the rules: coop_enemy_forms.h).

#include "coop_enemy_forms_game.h"

#include <array>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <set>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "common/fs/path_util.h"
#include "common/logging.h"
#include "coop_caller_orders.h"
#include "coop_camera.h"
#include "coop_char_colours.h"
#include "coop_dbno_body.h"
#include "coop_enemy_forms.h"
#include "coop_enemy_forms_ui.h"
#include "coop_enemy_forms_unlock.h"
#include "coop_fairy.h"
#include "coop_form_copies_game.h"
#include "coop_life_gauge.h"
#include "coop_objects.h"
#include "coop_puppet.h"
#include "coop_spawn.h"
#include "coop_svc.h"

namespace CoopEnemyFormsGame {
namespace {

namespace ef = CoopEnemyForms;
namespace ui = CoopEnemyFormsUi;
namespace bn = CoopBossNative;

constexpr std::uint64_t kActorComponents = bn::addr::kActorComponents;  // 0x270
constexpr std::uint64_t kComponentLife = bn::addr::kComponentLife;      // 0x2b8
constexpr std::uint64_t kLifeValue = 0x1c10;  // the Life component's value entry, the life at its +8 (coop_spawn.cpp)
constexpr std::uint64_t kActorPosition = CoopPuppet::addr::kActorPosition;  // 0x31c
constexpr std::uint64_t kActorFlags = CoopCharColours::kActorFlags;        // 0x4ac (ef::BodyHide bits)
static_assert(CoopEnemyForms::BodyHide::kShownBit == CoopCharColours::kShownBit);
// Link's sensor bodies and the game's no-hit setter (ef::NoHit has the citations).
constexpr std::uint64_t kNoHitSetter = 0x158d40;  // (body, flag)
constexpr std::uint64_t kComponentPhysics = 0x50;  // [actor+0x270]+0x50 (coop_move_probe.h)
constexpr std::uint64_t kPhysicsBodies = 0x20;     // -> the body lists
constexpr std::uint64_t kSensorCount = 0x38, kSensorList = 0x40;
constexpr std::int32_t kMaxBodyList = 64;  // (a sanity bound for the read)
constexpr std::uint64_t kBlockSize = bn::addr::kRequestSize;
constexpr std::uint64_t kFindEveryFrames = 30;  // our Link found again on the actor list this often (or when he went)


std::set<std::string> InstalledForms() {
    // Every mod folder's coop_puppet.json under LoadDir/<title id>, as coop_spawn's PackStandIns reads them.
    std::set<std::string> forms;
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
        forms.merge(ef::PackFormsIn(text));
    }
    return forms;
}

ui::FormNames InstalledFormNames() {
    // The game's own names of the forms (coop_enemy_forms_ui.h FormNames): coop_form_names.txt beside each mod
    // folder's coop_puppet.json (tools/puppet_pack/enemy_forms.py NAMES_FILE). None (an older pack): empty, the strip
    // shows each form's word.
    ui::FormNames names;
    std::error_code ec;
    const auto title = Common::FS::GetEdenPath(Common::FS::EdenPath::LoadDir) / "0400486024DEC000";
    // ++ with an error_code: a folder gone or denied mid-scan ends the scan instead of throwing.
    for (std::filesystem::directory_iterator it(title, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& mod = *it;
        std::ifstream in(mod.path() / "coop_form_names.txt", std::ios::binary);
        if (!in) {
            continue;
        }
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        names.merge(ui::ParseFormNames(text));
    }
    return names;
}

bool SwitchOnNow() {
    static const bool on = [] {
#ifdef _WIN32
        char* value = nullptr;
        std::size_t size = 0;
        if (_dupenv_s(&value, &size, "LICHII_COOP_ENEMY_FORMS") != 0 || value == nullptr) {
            return ef::SwitchOn(nullptr);
        }
        const bool v = ef::SwitchOn(value);
        std::free(value);
        return v;
#else
        return ef::SwitchOn(std::getenv("LICHII_COOP_ENEMY_FORMS"));
#endif
    }();
    return on;
}

void Say(const std::string& text) {
    LOG_INFO(Core, "coop: enemy form: {}", text);
}

// What the threads share.
struct Shared {
    // The pad (input thread).
    std::atomic<bool> toggle{false};    // DownButton's toggle, taken by the frame
    std::atomic<bool> on{false};        // the frame's Session is on: the pad is kept from Link
    std::atomic<bool> armed{false};     // the frame's DownArmed: D-pad Down is watched (else the game's as it comes)
    std::mutex pad_mutex;
    ef::DownButton down;                // (pad_mutex) P1's hold toggle: only while the banner cannot show the strip
    // The swap strip (coop_enemy_forms_ui.h), while the game's banner can show it (`can_show`, from DrawScene).
    std::atomic<bool> can_show{false};
    // The strip's own arming (review-a105-4 d): the frame's DownArmed without its "a form is on" pass through menus
    // and events, so a hold in the pause menu or an event never opens the strip, in a form too.
    std::atomic<bool> strip_armed{false};
    ui::Strip strip;                    // (pad_mutex)
    std::vector<ui::Entry> entries{ui::Entry{}};  // (pad_mutex) the frame's strip, Link first
    bool in_form = false;               // (pad_mutex) the frame's Session is on ...
    std::size_t current = 0;            // (pad_mutex) ... as entries[current] (0: Link, or a form not listed)
    std::optional<ui::Entry> pick;      // (pad_mutex) the strip's pick, taken by the frame
    bool strip_open = false;            // (pad_mutex) for StripLine
    std::size_t strip_cursor = 0;       // (pad_mutex)
    ui::FormNames names;                // (pad_mutex) the game's names of the forms, read with the pack
    float stick_x = 0, stick_y = 0;     // (pad_mutex) -1..1
    bool attack = false, sink = false, second = false;  // (pad_mutex) presses not yet taken by the caller
    bool attack_held = false, sink_held = false, second_held = false;  // (pad_mutex)

    // The kind (coop_enemy_forms_kinds.h kKinds row): `chosen` by ChooseKind (any thread), `form_kind` the one the
    // frame asked the current form copy as (with `key`), read by the caller when the key changes.
    std::atomic<std::size_t> chosen{0};
    std::atomic<std::size_t> form_kind{0};

    // The frame (present thread) to the caller.
    std::atomic<std::uint64_t> main_base{0};
    std::atomic<std::uint64_t> key{0};  // the form copy's key while wanted (0 none)

    // The caller (calc thread) to the frame and the wrap.
    std::atomic<std::uint64_t> link{0};
    std::atomic<bool> link_child{false};
    std::atomic<bool> link_known{false};
    std::atomic<std::int32_t> link_life{-1};  // -1: not read
    std::atomic<std::uint32_t> do_action{0};
    std::mutex place_mutex;
    std::array<float, 3> link_at{};     // (place_mutex)
    std::atomic<bool> form_live{false};
    std::atomic<std::uint64_t> form_bsa{0};  // the wrap's fast check (0 none)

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
        Shared& s = TheShared();
        const std::uint64_t main = s.main_base.load(std::memory_order_acquire);
        if (after_call) {
            const Pending was = std::exchange(pending_, Pending::none);
            switch (was) {
            case Pending::malloc:
                block_ = result;
                if (block_ == 0) {
                    Say("no memory for the request block from the game: asked again next frame");
                }
                break;
            case Pending::setter:
            case Pending::no_hit:
                break;
            case Pending::move: {
                const bool taken = result == bn::addr::kActionTaken;
                driver_.Answer(taken, now_ms);
                if (taken) {
                    CoopFormCopiesGame::OurMoveTaken(asked_);  // row 342 P3: the others' copies ask it too
                }
                if (!taken && result != bn::addr::kActionSlotBusy && refusals_++ < 3) {
                    Say("the game refused verb " + std::to_string(asked_verb_) + " (" + std::to_string(result) + ")");
                } else if (taken && taken_noted_++ < 4) {
                    Say("verb " + std::to_string(asked_verb_) + " asked and taken");
                }
                return std::nullopt;  // (one move a frame)
            }
            case Pending::none:
                return std::nullopt;
            }
        } else {
            frame_ = {};
            NewFrame(guest, main);
        }
        if (main == 0) {
            return std::nullopt;
        }
        if (!no_hit_calls_.empty() && link_ != 0) {
            // Link's sensor bodies' no-hit flag on (in the form) or off (leaving), through the game's own setter.
            const auto [body, flag] = no_hit_calls_.front();
            no_hit_calls_.erase(no_hit_calls_.begin());
            CoopPuppet::Call c;
            c.function = main + kNoHitSetter;
            c.x[0] = body;
            c.x[1] = flag;
            pending_ = Pending::no_hit;
            return c;
        }
        const std::uint64_t key = s.key.load(std::memory_order_acquire);
        if (key == 0 || form_ == 0 || link_ == 0) {
            return std::nullopt;
        }
        if (block_ == 0) {
            if (frame_.malloc_tried) {
                return std::nullopt;
            }
            frame_.malloc_tried = true;
            CoopPuppet::Call c;
            c.function = main + bn::addr::kMalloc;
            c.x[0] = kBlockSize;
            pending_ = Pending::malloc;
            return c;
        }
        if (!frame_.setter_done) {
            frame_.setter_done = true;
            // Our Link on the form's place, through the game's own setter (as ExecuteActorForceSetMtx): he keeps
            // the camera, the loading zones and the attention (his do action) where the form is.
            if (guest.Write(link_ + kActorPosition, form_at_.data(), sizeof form_at_)) {
                CoopPuppet::Call c;
                c.function = main + CoopPuppet::addr::kSetMatrix;
                c.x[0] = link_;
                c.x[1] = 0;
                pending_ = Pending::setter;
                return c;
            }
        }
        if (!frame_.move_done) {
            frame_.move_done = true;
            return Move(guest, main, now_ms);
        }
        return std::nullopt;
    }

private:
    enum class Pending : std::uint8_t { none, malloc, setter, no_hit, move };
    struct Frame {
        bool malloc_tried = false;
        bool setter_done = false;
        bool move_done = false;
    };

    void NewFrame(CoopPuppet::Guest& guest, std::uint64_t main) {
        Shared& s = TheShared();
        if (main == 0) {
            ShowLink(guest);
            DropBodies();
            link_ = 0;
            s.link_known.store(false, std::memory_order_release);
            return;
        }
        // Our Link (solo too: a walk of the actor list of our own, no session's object walk needed).
        if (link_ != 0 && !CoopFairy::ActorPresent(guest, link_)) {
            link_ = 0;
            DropBodies();  // (his bodies went with him: never a call on them)
        }
        // (At most every kFindEveryFrames frames, also while none is found: the title, a load.)
        if (++frames_ % kFindEveryFrames == 1 || (link_ == 0 && s.key.load(std::memory_order_acquire) != 0)) {
            std::uint64_t found = CoopFairy::FindActor(guest, main, "Player_Child");
            bool child = found != 0;
            if (found == 0) {
                found = CoopFairy::FindActor(guest, main, "Player_Adult");
            }
            if (found != link_) {
                hidden_ = false;  // (another Link: nothing of ours on him)
                body_.Reset();
                DropBodies();
                gear_.clear();
            }
            link_ = found;
            child_ = child;
        }
        s.link.store(link_, std::memory_order_release);
        s.link_child.store(child_, std::memory_order_release);
        s.link_known.store(link_ != 0, std::memory_order_release);
        if (link_ == 0) {
            return;
        }
        std::array<float, 3> at{};
        if (guest.Read(link_ + kActorPosition, at.data(), sizeof at)) {
            std::lock_guard lock(s.place_mutex);
            s.link_at = at;
        }
        std::uint64_t parts = 0, life = 0, value = 0;
        std::int32_t hearts = -1;
        if (guest.Read(link_ + kActorComponents, &parts, sizeof parts) && parts != 0 &&
            guest.Read(parts + kComponentLife, &life, sizeof life) && life != 0 &&
            guest.Read(life + kLifeValue, &value, sizeof value) && value != 0 &&
            guest.Read(value + 8, &hearts, sizeof hearts)) {
            s.link_life.store(hearts, std::memory_order_release);
            link_life_at_ = value + 8;
        } else {
            s.link_life.store(-1, std::memory_order_release);
            link_life_at_ = 0;
        }
        s.do_action.store(CoopDbno::Body::ReadDoAction(guest, link_).value_or(ef::action::kNone),
                          std::memory_order_release);

        // The form.
        const std::uint64_t key = s.key.load(std::memory_order_acquire);
        std::uint64_t form = 0;
        if (key != 0) {
            const auto live = CoopSpawn::TheDirector().Live();
            if (const auto it = live.find(key); it != live.end()) {
                form = it->second;
            }
        }
        if (key != key_) {
            // A new form (or none): start its driving afresh.
            key_ = key;
            kind_ = &ef::kKinds[std::min(s.form_kind.load(std::memory_order_acquire), ef::kKinds.size() - 1)];
            driver_ = ef::Driver(*kind_);
            hearts_.Reset();
            refusals_ = 0;
            taken_noted_ = 0;
        }
        std::uint64_t bsa = 0;
        if (form != 0) {
            std::uint64_t table = 0;
            if (!guest.Read(form + kActorComponents, &table, sizeof table) || table == 0 ||
                !guest.Read(table + bn::addr::kComponentBsa, &bsa, sizeof bsa) || bsa == 0 ||
                !guest.Read(form + kActorPosition, form_at_.data(), sizeof form_at_)) {
                form = 0;
                bsa = 0;
            }
        }
        if (form != form_) {
            if (form != 0) {
                Say(std::string(kind_->actor) + " is live (actor " + Hex(form) + ", BSA " + Hex(bsa) + ")");
            }
            form_ = form;
        }
        bsa_ = bsa;
        s.form_bsa.store(bsa, std::memory_order_release);
        s.form_live.store(form != 0, std::memory_order_release);
        if (form != 0) {
            HideLink(guest);
            TakeHits(guest, form);
        } else {
            ShowLink(guest);
        }
    }

    // A hit on the form takes Link's hearts (ef::Hearts). In a session the object walk's HurtOurLink gives it to Link
    // as the game's own hit (down but not out's guard and PvP see it as any hit); solo the life word is written, as
    // that path's own fallback does, and the HUD's hearts are refreshed (coop_life_gauge.h).
    void TakeHits(CoopPuppet::Guest& guest, std::uint64_t form) {
        std::uint64_t table = 0, life = 0, value = 0;
        std::int32_t now = 0;
        std::optional<std::int32_t> read;
        if (guest.Read(form + kActorComponents, &table, sizeof table) && table != 0 &&
            guest.Read(table + kComponentLife, &life, sizeof life) && life != 0 &&
            guest.Read(life + kLifeValue, &value, sizeof value) && value != 0 &&
            guest.Read(value + 8, &now, sizeof now)) {
            read = now;
        }
        const auto out = hearts_.Step(read);
        if (out.write_form) {
            const std::int32_t v = *out.write_form;
            guest.Write(value + 8, &v, sizeof v);
        }
        if (out.hurt_link <= 0) {
            return;
        }
        const std::uint64_t now_ms = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                                    std::chrono::steady_clock::now().time_since_epoch())
                                                                    .count());
        if (CoopObjects::OurLinkActor()) {
            CoopObjects::HurtOurLink(out.hurt_link, form_at_, form_at_);
        } else if (link_life_at_ != 0) {
            std::int32_t hearts = 0;
            if (guest.Read(link_life_at_, &hearts, sizeof hearts)) {
                const std::int32_t left = std::max(hearts - out.hurt_link, std::int32_t{0});
                guest.Write(link_life_at_, &left, sizeof left);
                CoopLifeGauge::TheRefresher().Want(now_ms);
            }
        }
        if (hurt_noted_++ < 6) {
            Say("the form took a hit: " + std::to_string(out.hurt_link) + " quarter hearts off our Link" +
                (CoopObjects::OurLinkActor() ? " (as the game's hit)" : " (life written, solo)"));
        }
    }

    CoopCharColours::Game GameOf(CoopPuppet::Guest& guest) {
        CoopCharColours::Game g;
        g.read = [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); };
        g.write = [&guest](std::uint64_t a, const void* in, std::size_t n) { return guest.Write(a, in, n); };
        return g;
    }

    // Our Link hidden while the form is on: his body by the bit the game's own ExecuteModelSetVisible changes (with
    // the shown bit; ef::BodyHide, only the bits we cleared are set again) and his gear pieces (coop_char_colours.h
    // HideGear: only the pieces we hid are shown again). Written each frame: the game may show him again itself.
    void HideLink(CoopPuppet::Guest& guest) {
        std::uint32_t before = 0;
        if (link_ == 0 || !guest.Fetch32(link_ + kActorFlags, 0, ef::BodyHide::kBits, &before)) {
            return;
        }
        body_.Hidden(before);
        for (const NoHitSlot& slot : NoHitSlots(guest)) {
            std::uint32_t before = 0;
            if (guest.Fetch32(slot.value_at, ef::NoHit::kOurBit, 0, &before) && no_hit_.Marked(slot.body, before)) {
                no_hit_calls_.emplace_back(slot.body, 1);
            }
        }
        CoopCharColours::HideGear(GameOf(guest), link_, gear_);
        if (!std::exchange(hidden_, true)) {
            Say("our Link hidden under the form (model-visible bits " + Hex(body_.Ours()) + " off, " +
                std::to_string(gear_.size()) + " gear pieces, " + std::to_string(no_hit_.Count()) +
                " sensor bodies no-hit)");
        }
    }

    void DropBodies() {
        no_hit_.Reset();
        no_hit_calls_.clear();
    }

    // Link's sensor bodies as the game's Life invincibility walks them, each with its no-hit map value's address
    // (ef::NoHit). A part unread: that part is skipped (nothing done on it).
    struct NoHitSlot {
        std::uint64_t body = 0;
        std::uint64_t value_at = 0;
    };
    std::vector<NoHitSlot> NoHitSlots(CoopPuppet::Guest& guest) {
        std::vector<NoHitSlot> out;
        std::uint64_t table = 0, physics = 0, lists = 0, list = 0, map = 0, keys = 0, values = 0;
        std::int32_t n = 0, slots = 0;
        if (link_ == 0 || !guest.Read(link_ + kActorComponents, &table, sizeof table) || table == 0 ||
            !guest.Read(table + kComponentPhysics, &physics, sizeof physics) || physics == 0 ||
            !guest.Read(physics + kPhysicsBodies, &lists, sizeof lists) || lists == 0 ||
            !guest.Read(lists + kSensorCount, &n, sizeof n) || n <= 0 || n > kMaxBodyList ||
            !guest.Read(lists + kSensorList, &list, sizeof list) || list == 0 ||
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
                !guest.Read(group + 0x10, &m, sizeof m) || m <= 0 || m > kMaxBodyList ||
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

    void ShowLink(CoopPuppet::Guest& guest) {
        if (!hidden_) {
            return;
        }
        hidden_ = false;
        if (link_ == 0) {
            gear_.clear();
            body_.Reset();
            DropBodies();
            return;
        }
        if (const std::uint32_t back = body_.Back(); back != 0) {
            guest.Fetch32(link_ + kActorFlags, back, 0, nullptr);
        }
        const std::size_t ours = no_hit_.Count();
        std::size_t cleared = 0;
        for (const NoHitSlot& slot : NoHitSlots(guest)) {
            std::uint32_t before = 0;
            if (no_hit_.Ours(slot.body) && guest.Fetch32(slot.value_at, 0, ef::NoHit::kOurBit, &before)) {
                ++cleared;
                if (ef::NoHit::Unmarked(before)) {
                    no_hit_calls_.emplace_back(slot.body, 0);
                }
            }
        }
        no_hit_.Reset();
        Say("our Link takes hits again: our no-hit bit off " + std::to_string(cleared) + " of " + std::to_string(ours) +
            " sensor bodies");
        const std::size_t shown = CoopCharColours::ShowOurGear(GameOf(guest), link_, gear_);
        Say("our Link shown again (" + std::to_string(shown) + " gear pieces)");
    }

    std::optional<CoopPuppet::Call> Move(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t now_ms) {
        Shared& s = TheShared();
        ef::Pad p;
        {
            std::lock_guard lock(s.pad_mutex);
            p.attack = std::exchange(s.attack, false);
            p.sink = std::exchange(s.sink, false);
            p.second = std::exchange(s.second, false);
            const auto camera = CoopCamera::Latest();
            if (camera) {
                if (const auto ahead = ef::StickOnGround(camera->clip_from_world, 0.0f, 1.0f)) {
                    p.face_yaw = ahead->yaw;  // (the camera's own forward: where a move aims with no stick)
                }
            }
            const auto stick =
                camera ? ef::StickOnGround(camera->clip_from_world, s.stick_x, s.stick_y) : std::nullopt;
            if (stick) {
                // The stick already turned onto the ground by the camera: forward along it at its length.
                p.stick_y = stick->length;
                p.camera_yaw = stick->yaw;
            }
        }
        const auto move = driver_.Step(p, form_at_, now_ms);
        if (!move) {
            return std::nullopt;
        }
        // Row 342 P-AI: the form has no AI (enemy_forms.py), so no AI node asks with us: the pad's move is asked with
        // no node (kNoNode), on the action slot and with the flags the game's own node-less ask uses (kFormSlot, 0).
        coop::protocol::BossAction a;
        a.slot = kFormSlot;
        a.flags = 0;
        a.verb = move->verb;
        if (move->start_over) {
            a.flags |= bn::addr::kReqStartOver;
        }
        if (move->place) {
            a.places[0] = coop::protocol::Vec3{(*move->place)[0], (*move->place)[1], (*move->place)[2]};
        }
        a.changed = true;
        const bn::Request r = bn::RequestFromAction(a, kNoNode);
        if (!guest.Write(block_, r.data(), r.size())) {
            driver_.Answer(false, now_ms);
            return std::nullopt;
        }
        CoopPuppet::Call c;
        c.function = main + bn::addr::kRequestActionVerb;
        c.x[0] = bsa_;
        c.x[1] = block_;
        c.x[2] = 1;  // the verb changed
        pending_ = Pending::move;
        asked_verb_ = a.verb;
        asked_ = a;
        return c;
    }

    static std::string Hex(std::uint64_t v) {
        char text[24];
        std::snprintf(text, sizeof text, "%#llx", static_cast<unsigned long long>(v));
        return text;
    }

    Pending pending_ = Pending::none;
    Frame frame_;
    std::uint64_t block_ = 0;
    std::uint64_t frames_ = 0;
    std::uint64_t link_ = 0;
    bool child_ = false;
    bool hidden_ = false;
    ef::BodyHide body_;
    ef::NoHit no_hit_;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> no_hit_calls_;  // (body, flag) calls still to make, one a Next
    std::vector<CoopCharColours::GearPiece> gear_;
    std::uint64_t key_ = 0;
    std::uint64_t form_ = 0;
    std::uint64_t bsa_ = 0;
    std::array<float, 3> form_at_{};
    ef::Hearts hearts_;
    std::uint64_t link_life_at_ = 0;  // our Link's life word (this frame's read), 0 none
    std::int32_t hurt_noted_ = 0;
    const ef::Kind* kind_ = &ef::kKinds[0];  // the current form's row (Shared::form_kind at its key)
    ef::Driver driver_;
    std::int32_t asked_verb_ = 0;
    coop::protocol::BossAction asked_;  // the move asked (for the others' copies once taken)
    int refusals_ = 0;
    int taken_noted_ = 0;
};

Caller& TheCaller() {
    static Caller c;
    return c;
}

void UseCaller() {
    static const bool registered = [] {
        CoopSpawn::UseDirector();  // (the form is made by the copy director, solo too)
        CoopSvc::AddCaller(CoopCallerOrders::kEnemyForms, [](CoopPuppet::Guest& guest, bool after_call,
                                                             std::uint64_t result, std::uint64_t now_ms) {
            return TheCaller().Next(guest, after_call, result, now_ms);
        });
        return true;
    }();
    (void)registered;
}

// The present thread's side.
struct FrameSide {
    ef::Session session;
    std::optional<std::set<std::string>> pack;  // the installed packs' forms (read once)
    bool drawing = false;
    bool caller = false;                 // the calc caller registered (the first hold)
    bool restart = false;                // a strip pick of another kind while in a form: start it once this one ended
    std::uint64_t toggle_until_ms = 0;   // a hold waiting for the caller's first read of Link
};

FrameSide& TheFrameSide() {
    static FrameSide f;
    return f;
}

}  // namespace

bool ChooseKind(std::string_view actor) noexcept {
    for (std::size_t i = 0; i < ef::kKinds.size(); ++i) {
        if (ef::kKinds[i].actor == actor) {
            TheShared().chosen.store(i, std::memory_order_release);
            return true;
        }
    }
    return false;
}

std::string_view ChosenKind() noexcept {
    return ef::kKinds[std::min(TheShared().chosen.load(std::memory_order_acquire), ef::kKinds.size() - 1)].actor;
}

bool SwitchOn() noexcept {
    return SwitchOnNow();
}

bool AllUnlocked() noexcept {
    static const bool on = [] {
#ifdef _WIN32
        char* value = nullptr;
        std::size_t size = 0;
        if (_dupenv_s(&value, &size, CoopEnemyFormsUnlock::kAllSwitch) != 0 || value == nullptr) {
            return CoopEnemyFormsUnlock::AllSwitchOn(nullptr);
        }
        const bool v = CoopEnemyFormsUnlock::AllSwitchOn(value);
        std::free(value);
        return v;
#else
        return CoopEnemyFormsUnlock::AllSwitchOn(std::getenv(CoopEnemyFormsUnlock::kAllSwitch));
#endif
    }();
    return ef::kBuilt && on;  // (forms-off-0131: out of this build, LICHII_COOP_FORMS_ALL is ignored)
}

void StripCanShow(bool can) noexcept {
    TheShared().can_show.store(can && SwitchOnNow(), std::memory_order_release);
}

std::optional<std::string> StripLine(StripWordFn word, std::string_view game_code, StripFitsFn fits) noexcept {
    try {
        Shared& s = TheShared();
        std::lock_guard lock(s.pad_mutex);
        if (!s.strip_open || !s.can_show.load(std::memory_order_acquire)) {
            return std::nullopt;
        }
        // (a null function pointer makes an empty std::function: English words, anything fits)
        return ui::BannerLine(s.entries, s.strip_cursor, word, s.names, game_code, fits);
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<ui::SwapView> StripView(StripWordFn word, std::string_view game_code) noexcept {
    try {
        Shared& s = TheShared();
        std::lock_guard lock(s.pad_mutex);
        if (!s.strip_open || !s.can_show.load(std::memory_order_acquire)) {
            return std::nullopt;
        }
        return ui::MakeSwapView(s.entries, s.strip_cursor, word, s.names, game_code);
    } catch (...) {
        return std::nullopt;
    }
}

// forms-p0-452 (row 452): one line when the swap menu opens or closes, so the owner's log shows it stays open after
// the let go and what closed it.
void SayStrip(const ui::Strip::Out& o) {
    if (o.opened) {
        Say("swap menu: opened on slot " + std::to_string(o.cursor) +
            " (stays open after the let go; left stick or D-pad Left/Right move it, A takes, B closes)");
    }
    if (o.closed) {
        Say(std::string("swap menu: closed by ") + o.closed_by +
            (o.pick ? ", takes slot " + std::to_string(*o.pick) : std::string(", no change")));
    }
}

std::uint64_t OnPad(std::uint64_t buttons, std::int32_t stick[4], std::uint64_t now_ms) noexcept {
    if (!SwitchOnNow() || stick == nullptr) {
        return buttons;
    }
    Shared& s = TheShared();
    std::lock_guard lock(s.pad_mutex);
    const bool held = (buttons & pad::down) != 0;
    const bool armed = s.armed.load(std::memory_order_acquire);
    bool down = held;
    ui::StripPad p;
    p.down = held;
    p.left = (buttons & ui::pad::left) != 0;
    p.right = (buttons & ui::pad::right) != 0;
    p.up = (buttons & ui::pad::up) != 0;
    p.cancel = (buttons & ui::pad::b) != 0;
    p.select = (buttons & ui::pad::a) != 0;   // (P-MENU: A picks while the swap screen is open)
    p.stick_x = static_cast<float>(stick[0]) / pad::kStickMax;
    if (s.can_show.load(std::memory_order_acquire)) {
        const auto o = s.strip.Step(p, now_ms, s.strip_armed.load(std::memory_order_acquire), s.entries.size(),
                                    s.in_form, s.current);
        if (o.pick && *o.pick < s.entries.size()) {
            s.pick = s.entries[*o.pick];
        }
        SayStrip(o);
        s.strip_open = o.open;
        s.strip_cursor = o.cursor;
        down = o.down_to_game;
        // (forms-strip-fix: the D-pad from the hold's first read while it may become the strip's, and what the strip
        // kept until it is let go, so Navi's talk (D-pad) / the ocarina (D-pad Left) never fire under it)
        buttons &= ~o.eat_mask;
        if (o.eat) {
            // (the hold is the strip's: its B, the D-pad and the left stick are not the game's)
            stick[0] = stick[1] = 0;
        }
        // P1's toggle stays idle meanwhile, unarmed with the real button: a hold under way when the banner goes is
        // never counted as a new one (review-a105-4 b).
        s.down.Step(held, now_ms, false);
    } else {
        const auto d = s.down.Step(held, now_ms, armed);
        if (d.toggle) {
            s.toggle.store(true, std::memory_order_release);
        }
        down = d.down;
        // The strip unarmed the same way: an open strip closes with no pick, and a hold under way when the banner
        // comes back does not open it (review-a105-4 b).
        const auto o = s.strip.Step(p, now_ms, false, s.entries.size(), s.in_form, s.current);
        SayStrip(o);
        buttons &= ~o.eat_mask;
        s.strip_open = false;
    }
    buttons = down ? (buttons | pad::down) : (buttons & ~pad::down);
    if (!s.on.load(std::memory_order_acquire)) {
        s.stick_x = s.stick_y = 0;
        s.attack = s.sink = s.second = false;
        s.attack_held = (buttons & (pad::b | pad::y)) != 0;
        s.sink_held = (buttons & pad::a) != 0;
        s.second_held = (buttons & pad::r) != 0;
        return buttons;
    }
    // A form is on: the pad is the form's. Link gets only the pause buttons and the camera stick.
    s.stick_x = static_cast<float>(stick[0]) / pad::kStickMax;
    s.stick_y = static_cast<float>(stick[1]) / pad::kStickMax;
    const bool attack = (buttons & (pad::b | pad::y)) != 0;
    const bool sink = (buttons & pad::a) != 0;
    const bool second = (buttons & pad::r) != 0;
    s.attack = s.attack || (attack && !s.attack_held);
    s.sink = s.sink || (sink && !s.sink_held);
    s.second = s.second || (second && !s.second_held);
    s.attack_held = attack;
    s.sink_held = sink;
    s.second_held = second;
    stick[0] = stick[1] = 0;
    return buttons & (pad::plus | pad::minus | pad::stick_r_dirs);
}

void Frame(std::uint64_t main_base, const std::optional<std::string>& scene, bool event, bool menu,
           std::optional<bool> adult, std::uint64_t now_ms) {
    if (!SwitchOnNow()) {
        static const bool said = [] {
            Say(ef::kBuilt ? "off (LICHII_COOP_ENEMY_FORMS=0): D-pad Down stays the game's"
                           : "not in this build (CoopEnemyForms::kBuilt): D-pad Down stays the game's");
            return true;
        }();
        (void)said;
        return;
    }
    Shared& s = TheShared();
    FrameSide& f = TheFrameSide();
    s.main_base.store(main_base, std::memory_order_release);
    if (!f.pack) {
        f.pack = InstalledForms();
        {
            ui::FormNames names = InstalledFormNames();
            std::lock_guard lock(s.pad_mutex);
            s.names = std::move(names);
        }
        Say(f.pack->empty() ? std::string("the puppet pack has no form actor (made before forms, or without "
                                          "--enemy-forms): D-pad Down stays the game's")
                            : "on: hold D-pad Down for the " + std::string(ChosenKind()) +
                                  " (" + std::to_string(f.pack->size()) + " form(s) in the pack)");
    }
    ef::Session::In in;
    in.toggle = s.toggle.exchange(false, std::memory_order_acq_rel);
    {
        // The strip's pick: Link ends the form; a kind is chosen (ChooseKind) and started, after the current form
        // ended when one is on (the next frame, f.restart).
        std::optional<ui::Entry> pick;
        {
            std::lock_guard lock(s.pad_mutex);
            pick.swap(s.pick);
        }
        if (pick) {
            f.restart = false;  // (a Link pick in a switch's end-to-start frames cancels the restart: review-a105-4 a)
            if (pick->IsLink()) {
                in.toggle = f.session.On();
            } else if (ChooseKind(pick->actor)) {
                in.toggle = true;
                f.restart = f.session.On();
            }
            Say("strip: " + ui::ShownName(*pick) + " picked");
        } else if (f.restart && !f.session.On()) {
            f.restart = false;
            in.toggle = true;
        }
    }
    if (in.toggle && !f.caller) {
        // The calc caller (and the copy director) only once a player holds D-pad Down: nobody else runs any of it.
        f.caller = true;
        UseCaller();
    }
    const bool link_known = s.link_known.load(std::memory_order_acquire);
    if (in.toggle && !link_known && !f.session.On()) {
        f.toggle_until_ms = now_ms + 1000;  // (its first read of our Link is a frame or two away)
        in.toggle = false;
    } else if (!in.toggle && f.toggle_until_ms != 0 && link_known) {
        in.toggle = now_ms <= f.toggle_until_ms;
        f.toggle_until_ms = 0;
    } else if (f.toggle_until_ms != 0 && now_ms > f.toggle_until_ms) {
        f.toggle_until_ms = 0;
        in.toggle = true;  // (still unknown: the Session refuses it, with its line)
    }
    in.start.switch_on = main_base != 0;
    // The chosen kind (row 0, the Stalchild, until ChooseKind picks another); kept for the form while it is on.
    const std::size_t chosen = std::min(s.chosen.load(std::memory_order_acquire), ef::kKinds.size() - 1);
    const std::size_t kind_at = f.session.On() ? s.form_kind.load(std::memory_order_acquire) : chosen;
    const ef::Kind& kind = ef::kKinds[kind_at];
    in.start.form_in_pack = ef::FormActorFor(kind.enemy, *f.pack).has_value();
    in.start.adult_ok = kind.age == ef::Age::any;
    in.start.killed = CoopEnemyFormsUnlock::Unlocked(kind.enemy);  // (forms-gate-342: killed on this save)
    in.start.event = event;
    in.start.menu = menu;
    in.start.on_ground = true;  // (not read yet: a form made in the air falls, as any actor)
    in.start.child = s.link_child.load(std::memory_order_acquire);
    if (const std::int32_t life = s.link_life.load(std::memory_order_acquire); life >= 0) {
        in.start.link_life = life;
    }
    in.scene = scene;
    in.link_known = s.link_known.load(std::memory_order_acquire);
    {
        std::lock_guard lock(s.place_mutex);
        in.link = s.link_at;
    }
    in.form_live = s.form_live.load(std::memory_order_acquire);
    in.node = in.form_live;  // (row 342 P-AI: no AI node is needed to ask a move, kNoNode)
    in.do_action = s.do_action.load(std::memory_order_acquire);
    std::size_t strip_kinds = 0;
    {
        // The strip: Link, then each kind of the pack this Link may be (child-only kinds need a child) that the
        // player killed on this save (forms-gate-342). Its slot of the form that is on.
        const bool known = f.caller && in.link_known;
        const bool child = known ? in.start.child : !adult.value_or(false);
        std::vector<ui::Entry> kinds;
        for (const ef::Kind& k : ef::kKinds) {
            if (child || k.age == ef::Age::any) {
                kinds.push_back({k.enemy, k.actor});
            }
        }
        auto entries = ui::StripEntries(kinds, *f.pack, [](std::string_view e) {
            return CoopEnemyFormsUnlock::Unlocked(e);
        });
        const std::size_t form_row = std::min(s.form_kind.load(std::memory_order_acquire), ef::kKinds.size() - 1);
        const std::size_t current = f.session.On() ? ui::IndexOf(entries, ef::kKinds[form_row].enemy) : 0;
        strip_kinds = entries.size() - 1;
        std::lock_guard lock(s.pad_mutex);
        s.entries = std::move(entries);
        s.in_form = f.session.On();
        s.current = current;
    }
    {
        ef::ArmWorld a;
        a.form_on = f.session.On();
        a.switch_on = true;
        a.form_in_pack = in.start.form_in_pack;
        a.killed = in.start.killed;
        a.in_play = main_base != 0;
        a.event = event;
        a.menu = menu;
        a.link_known = f.caller && in.link_known;
        a.child = in.start.child;
        a.adult_ok = in.start.adult_ok;
        a.link_life = in.start.link_life;
        a.reading_adult = adult;
        a.reading_life = CoopObjects::OurLinkLife();
        if (s.can_show.load(std::memory_order_acquire)) {
            // (the strip: watched when it has a kind to take; its entries already hold only kinds for this age)
            a.form_in_pack = strip_kinds > 0;
            a.killed = true;
            a.adult_ok = true;
        }
        const bool armed = ef::DownArmed(a);
        s.armed.store(armed, std::memory_order_release);
        s.strip_armed.store(armed && !event && !menu, std::memory_order_release);
    }
    if (!f.session.On() && !in.toggle) {
        CoopFormCopiesGame::SetOurs(false, 0, {});
        // (nothing to do: no lock, no copy list)
        if (f.drawing) {
            CoopSpawn::TheDirector().SetForms(0, {});
            f.drawing = false;
        }
        s.key.store(0, std::memory_order_release);
        s.on.store(false, std::memory_order_release);
        return;
    }
    const auto out = f.session.Step(in, now_ms);
    if (out.refused != ef::NoStart::none) {
        Say("not now: " + std::string(ef::NoStartName(out.refused)));
    }
    if (out.left != ef::Leave::none) {
        Say("back to Link: " + std::string(ef::LeaveName(out.left)));
    }
    // Row 342 P3: our form for the others (coop_form_copies_game.h), on only once the form is live and driven.
    CoopFormCopiesGame::SetOurs(out.want && in.form_live && in.node, out.epoch, kind.enemy);
    if (!out.want) {
        CoopSpawn::TheDirector().SetForms(0, {});
        f.drawing = false;
        s.key.store(0, std::memory_order_release);
        s.on.store(false, std::memory_order_release);
        return;
    }
    CoopSpawn::Copy c;
    c.key = CoopSpawn::Director::kFormKeyBit | out.epoch;
    c.actor = std::string(kind.actor);
    c.position = {out.at[0], out.at[1], out.at[2]};
    c.place = false;  // (the driver moves it: the director only makes and deletes it)
    c.real = true;    // the pack's own actor by its name, never a stand-in
    if (!f.drawing || c.key != s.key.load(std::memory_order_relaxed)) {
        Say(c.actor + " asked at our Link's place");
    }
    s.form_kind.store(kind_at, std::memory_order_release);  // (before the key: the caller reads it on the key change)
    CoopSpawn::TheDirector().SetForms(main_base, {c});
    f.drawing = true;
    s.key.store(c.key, std::memory_order_release);
    s.on.store(true, std::memory_order_release);
}

bool IsForm(std::uint64_t bsa) noexcept {
    return bsa != 0 && bsa == TheShared().form_bsa.load(std::memory_order_acquire);
}


bool OnRequest(std::uint64_t bsa, const CoopBossNative::Request& request, bool own, std::uint64_t* answer) {
    if (!IsForm(bsa) || own) {
        return false;  // (every other actor's, and our caller's own asks: the game's)
    }
    const auto a = bn::ActionFromRequest(request);
    if (!a || WorldVerb(a->verb)) {
        return false;  // (the body's own hit reactions run, as on any actor)
    }
    // Row 342 P-AI: only our pad asks moves. The form's pack has no AI (enemy_forms.py), so an ask here is a stray
    // one (an AI the pack missed, or the game's own node-less ask of a slot, main+0xc3290); it is answered as taken
    // and never runs, from the form's first frame to its delete, so the form never moves or attacks by itself.
    *answer = bn::addr::kActionTaken;
    return true;
}

}  // namespace CoopEnemyFormsGame
