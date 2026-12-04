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
#include "coop_form_anchor.h"
#include "coop_form_copies_game.h"
#include "coop_life_gauge.h"
#include "coop_lift_player.h"
#include "coop_lift_player_game.h"
#include "coop_lift_prompt.h"
#include "coop_link_sound.h"
#include "coop_objects.h"
#include "coop_puppet.h"
#include "coop_pvp_stun_game.h"  // design-pvp-nut-stun phase 2: a stunned form gets no input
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
static_assert(CoopEnemyForms::BodyHide::kShownBit == CoopCharColours::kShownBit);
constexpr std::uint64_t kBlockSize = bn::addr::kRequestSize;
constexpr std::uint64_t kFindEveryFrames = 30;  // our Link found again on the actor list this often (or when he went)
// design-form-unlock-counts phase 4: a form-to-form switch keeps Link hidden at most this long waiting for the next form
// (a refusal or a form that never goes live: Link is shown again after it).
constexpr std::uint64_t kSwitchHoldMs = 3000;
// design-forms-native-463 fact 10 / N1: the candidate "this action slot's action ended" byte, one per action slot at
// BSA+0x3000+3304.. (= BSA+0x3ce8+slot), read by the BSA's per-update function f_71000cb9c0 (dump c_004.cpp 24646+:
// `x[11] = x[24]+12288`, rd8(x[11]+3304..3308), tested == 3 and (v-1) <= 1). MEANING NOT PROVEN: P2 only logs its
// changes on slot 0 ("form status: ...") for phase 3.
constexpr std::uint64_t kBsaSlotStatus = 0x3ce8;
constexpr int kStatusNotes = 40;  // status changes logged a form
// Link's ground speed (design-forms-native-463 P2 (3)): over his last kSpeedFrames frames, |position change| x frames
// per second (both measured here: the place each frame, the frame's steady ms). One frame's step over kStepJumpM is a
// placement (a door, a void respawn, a warp), never a run: the trail starts again from there. (CHOICES.)
constexpr std::size_t kSpeedFrames = 6;
constexpr float kStepJumpM = 1.0f;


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
    std::atomic<bool> toggle{false};    // StickButton's toggle, taken by the frame
    std::atomic<bool> on{false};        // the frame's Session is on: the pad is kept from Link
    std::atomic<bool> armed{false};     // the frame's StickArmed: the stick press is watched (else the game's as it comes)
    std::mutex pad_mutex;
    ef::StickButton stick;              // (pad_mutex) P1's hold toggle: only while the banner cannot show the strip
    // The swap strip (coop_enemy_forms_ui.h), while the game's banner can show it (`can_show`, from DrawScene).
    std::atomic<bool> can_show{false};
    // The strip's own arming (review-a105-4 d): the frame's StickArmed without its "a form is on" pass through menus
    // and events, so a hold in the pause menu or an event never opens the strip, in a form too.
    std::atomic<bool> strip_armed{false};
    ui::Strip strip;                    // (pad_mutex)
    std::vector<ui::Entry> entries{ui::Entry{}};  // (pad_mutex) the frame's strip, Link first
    bool in_form = false;               // (pad_mutex) the frame's Session is on ...
    std::size_t current = 0;            // (pad_mutex) ... as entries[current] (0: Link, or a form not listed)
    // design-form-unlock-counts: the slot the strip opens on (Link's in a form, the last form's as Link) and the
    // slots on the way (entries[i].locked).
    std::size_t open_on = 0;            // (pad_mutex)
    std::vector<bool> locked;           // (pad_mutex)
    // design-form-unlock-counts phase 4: a form-to-form switch is under way (from the pick in a form to the next
    // form's first live frame): Link stays hidden (the Follow's keep_hidden), the camera stays the form camera and the
    // others keep our last form's PLAYER_FORM, so nobody sees Link between two forms.
    std::atomic<bool> switching{false};
    std::optional<ui::Entry> pick;      // (pad_mutex) the strip's pick, taken by the frame
    bool strip_open = false;            // (pad_mutex) for StripLine
    std::size_t strip_cursor = 0;       // (pad_mutex)
    ui::FormNames names;                // (pad_mutex) the game's names of the forms, read with the pack
    std::optional<std::set<std::string>> pack_forms;  // (pad_mutex) the pack's form actors, for KindName
    bool attack = false, sink = false, second = false;  // (pad_mutex) presses not yet taken by the caller
    bool attack_held = false, sink_held = false, second_held = false;  // (pad_mutex)
    // A pressed in a form, for the frame's Session (World::a_pressed: a do-action prompt ends the form only with A).
    std::atomic<bool> a_leave{false};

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
    // carry-form: our Link's own lift verbs say he picks up, holds or lets go of something (a pot, a rock, a cucco, a
    // player's copy; CoopLiftPlayer::LiftOfVerbs != none); false when not read.
    std::atomic<bool> link_lifts{false};
    std::mutex place_mutex;
    std::array<float, 3> link_at{};     // (place_mutex)
    std::atomic<bool> form_live{false};
    std::atomic<std::uint64_t> form_bsa{0};  // the wrap's fast check (0 none)
    std::atomic<std::uint64_t> form_life{0};  // design-form-attack A1 4b: the live form's Life component (0 none)
    std::atomic<bool> hit{false};  // design-forms-pvp-hit P2: AskReaction, taken by the caller's Move

};

Shared& TheShared() {
    static Shared s;
    return s;
}

// The frame to the gameplay view hook (row 458: CameraEvent): an event or cutscene runs.
std::atomic<bool> g_event{false};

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
            case Pending::follow:
                first_.Answered(result);
                break;
            case Pending::move: {
                const bool taken = result == bn::addr::kActionTaken;
                if (taken || result == bn::addr::kActionSlotBusy) {
                    driver_.Answer(taken, frame_no_);  // (busy: asked again next frame)
                } else {
                    driver_.Refused();  // (any other answer: dropped, the pad goes on; review-0140-d)
                }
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
            NewFrame(guest, main, now_ms);
        }
        if (main == 0) {
            return std::nullopt;
        }
        // design-forms-native-463 P2: the Follow hides our Link (and no-hits him) while a form is on, clears the
        // form's entity bodies and sets the form on Link's transform: every one of its calls first, then ours.
        if (auto c = first_.Next(guest)) {
            pending_ = Pending::follow;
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
        if (!frame_.move_done) {
            frame_.move_done = true;
            return Move(guest, main);
        }
        return std::nullopt;
    }

private:
    enum class Pending : std::uint8_t { none, malloc, follow, move };
    struct Frame {
        bool malloc_tried = false;
        bool move_done = false;
    };

    // carry-form: the forms' writer of patch 0062's no-prompt word (CoopLiftPrompt::SetFormHides), every frame; one
    // log line per change.
    void FormHides(bool hide, std::uint32_t do_action) {
        CoopLiftPrompt::SetFormHides(hide);
        if (hide != prompt_hidden_) {
            prompt_hidden_ = hide;
            LOG_INFO(Core, "coop: enemy form: Link's action prompt {} (do action {})", hide ? "hidden" : "shown",
                     do_action);
        }
    }

    void NewFrame(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t now_ms) {
        Shared& s = TheShared();
        ++frame_no_;  // (the Driver's clock: game frames, never wall ms; design-forms-control-452 P2)
        if (main == 0) {
            follow_.Begin(guest, 0, 0, 0);  // (no game: nothing of ours kept, never a call)
            link_ = 0;
            top_.reset();
            link_trail_.clear();
            s.link_known.store(false, std::memory_order_release);
            s.link_lifts.store(false, std::memory_order_release);
            FormHides(false, ef::action::kNone);
            CoopLinkSound::SetFormBody(0, {});  // design-form-sound: no body kept past a walk
            return;
        }
        // Our Link (solo too: a walk of the actor list of our own, no session's object walk needed).
        if (link_ != 0 && !CoopFairy::ActorPresent(guest, link_)) {
            link_ = 0;  // (the Follow drops what it kept on him: never a call on his old bodies)
        }
        // (At most every kFindEveryFrames frames, also while none is found: the title, a load.)
        if (++frames_ % kFindEveryFrames == 1 || (link_ == 0 && s.key.load(std::memory_order_acquire) != 0)) {
            std::uint64_t found = CoopFairy::FindActor(guest, main, "Player_Child");
            bool child = found != 0;
            if (found == 0) {
                found = CoopFairy::FindActor(guest, main, "Player_Adult");
            }
            link_ = found;  // (another Link: the Follow's Begin drops what it kept on the old one)
            child_ = child;
        }
        s.link.store(link_, std::memory_order_release);
        s.link_child.store(child_, std::memory_order_release);
        s.link_known.store(link_ != 0, std::memory_order_release);
        if (link_ == 0) {
            follow_.Begin(guest, main, 0, 0);
            link_trail_.clear();
            s.link_lifts.store(false, std::memory_order_release);
            FormHides(false, ef::action::kNone);
            CoopLinkSound::SetFormBody(0, {});  // design-form-sound: no body kept past a walk
            return;
        }
        std::array<float, 3> at{};
        link_facing_.reset();
        if (guest.Read(link_ + kActorPosition, at.data(), sizeof at)) {
            {
                std::lock_guard lock(s.place_mutex);
                s.link_at = at;
            }
            link_at_ = at;
            LinkTrail(at, now_ms);
            std::array<float, 9> rows{};
            if (guest.Read(link_ + CoopPuppet::addr::kActorRotation, rows.data(), sizeof rows) &&
                std::isfinite(rows[2]) && std::isfinite(rows[8]) && (rows[2] != 0.0f || rows[8] != 0.0f)) {
                // His forward's world yaw atan2(x, z) (as coop_objects.cpp's pivot reads one, rows[2] = sin, rows[8]
                // = cos as coop_boss_game.cpp's test face writes them).
                link_facing_ = std::atan2(rows[2], rows[8]);
            }
        } else {
            link_trail_.clear();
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
        const std::uint32_t do_action = CoopDbno::Body::ReadDoAction(guest, link_).value_or(ef::action::kNone);
        s.do_action.store(do_action, std::memory_order_release);
        // carry-form (owner 12-04: "the carry prompt should go away when you're a form"): Link's hidden picker still
        // sets the game's action prompt from Player+0x1850 (a liftable copy beside him: Lift), but A is the form's.
        // Patch 0062's no-prompt word hides it while a form is on, except where A sends back to Link.
        FormHides(ef::HidesPrompt(s.on.load(std::memory_order_acquire), do_action), do_action);
        // carry-form: Link's own lift from his own action verbs, as the director reads it (coop_puppet.cpp OwnLift):
        // a form does not start while he holds something (solo too: this caller runs solo).
        {
            std::uint64_t table = 0, bsa = 0;
            std::int32_t main_verb = 0, sub_verb = 0;
            const bool read = guest.Read(link_ + kActorComponents, &table, sizeof table) && table != 0 &&
                              guest.Read(table + bn::addr::kComponentBsa, &bsa, sizeof bsa) && bsa != 0 &&
                              guest.Read(bn::addr::ActionVerbAt(bsa, CoopLiftPlayer::kMainSlot), &main_verb,
                                         sizeof main_verb) &&
                              guest.Read(bn::addr::ActionVerbAt(bsa, CoopLiftPlayer::kSubSlot), &sub_verb,
                                         sizeof sub_verb);
            s.link_lifts.store(read && CoopLiftPlayer::LiftOfVerbs(main_verb, sub_verb) != CoopLiftPlayer::OurLift::none,
                               std::memory_order_release);
        }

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
            // A new form (or none): start its driving afresh. The one "form speed" line of the form that ends.
            if (key_ != 0) {
                Say("form speed: top " + Fixed(form_top_) + " m/s (Link's measured top this form; T used " +
                    Fixed(ef::Driver::TopFor(top_)) + " m/s, top seen so far " +
                    (top_ ? Fixed(*top_) : std::string("none")) + ")");
            }
            form_top_ = 0;
            status_.reset();
            status_notes_ = 0;
            key_ = key;
            kind_ = &ef::kKinds[std::min(s.form_kind.load(std::memory_order_acquire), ef::kKinds.size() - 1)];
            driver_ = ef::Driver(*kind_);
            hearts_.Reset();
            refusals_ = 0;
            taken_noted_ = 0;
            brain_noted_ = false;
            moves_noted_ = 0;
            lock_noted_ = 0;
            walk_left_noted_ = 0;
            started_ = false;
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
                if (kept_hidden_frames_ != 0) {
                    // (design-form-unlock-counts phase 4 step 1: the frames between two forms; Link not drawn in them)
                    Say("form to form: Link kept hidden " + std::to_string(kept_hidden_frames_) +
                        " frames between the two forms");
                    kept_hidden_frames_ = 0;
                }
                if (!started_) {
                    // P4: its first ask is the kind's Appear, this same frame the Follow hides Link (Begin below).
                    started_ = true;
                    driver_.Start();
                }
            }
            form_ = form;
        }
        bsa_ = bsa;
        slot_.reset();
        if (bsa != 0) {
            // The main action slot's verb as the game holds it (coop_boss_native.h ActionVerbAt): the Driver's "the
            // game moved on" (design-forms-control-452 P2 (1)).
            std::int32_t v = 0;
            if (guest.Read(bn::addr::ActionVerbAt(bsa, 0), &v, sizeof v)) {
                slot_ = ef::Slot{v, WorldVerb(v)};
            }
            NoteStatus(guest, bsa);
        }
        s.form_bsa.store(bsa, std::memory_order_release);
        s.form_live.store(form != 0, std::memory_order_release);
        {
            std::uint64_t table = 0, life = 0;
            if (form == 0 || !guest.Read(form + kActorComponents, &table, sizeof table) || table == 0 ||
                !guest.Read(table + kComponentLife, &life, sizeof life)) {
                life = 0;
            }
            s.form_life.store(life, std::memory_order_release);
        }
        // design-form-sound: the body's own sound user for the count log, from the live actor each frame (0: none).
        CoopLinkSound::SetFormBody(form != 0 ? CoopLinkSound::SoundUserOf(form, [&guest](std::uint64_t a, void* o,
                                                   std::size_t n) { return guest.Read(a, o, n); }) : 0,
                                   kind_->actor);
        const bool keep_hidden = s.switching.load(std::memory_order_acquire);
        follow_.Begin(guest, main, link_, form, keep_hidden);
        if (form == 0 && keep_hidden && follow_.Hidden()) {
            ++kept_hidden_frames_;  // (form to form: Link kept hidden between, logged at the next form's first frame)
        } else if (form == 0 && kept_hidden_frames_ != 0) {
            Say("form to form: the switch ended with no new form after " + std::to_string(kept_hidden_frames_) +
                " frames (Link shown again)");
            kept_hidden_frames_ = 0;
        }
        lock_at_.reset();
        if (form != 0) {
            form_top_ = std::max(form_top_, link_speed_);
            top_ = ef::Driver::TopAfter(top_, link_speed_, link_full_, true);  // (only in a form: review A1)
            TakeHits(guest, form);
            NoteBrain(guest);
            if (const auto id = follow_.LockTarget()) {
                lock_at_ = LockPlace(guest, main, *id);
            }
        }
    }

    // Link's lock-on target's place (design-forms-control-452 P3): the id the lock-on manager's link holds (read by
    // the Follow as coop_objects.cpp's lock hand-over reads it, CoopPvpNative kCursorManagerSlot..kActorId) found on
    // the game's actor list (CoopFairy::WalkActors, [actor + 0x18] = the id ActorLink::Set stores). The walk runs once
    // per new target (or every kFindEveryFrames while not found), the actor is kept and checked each frame.
    std::optional<std::array<float, 3>> LockPlace(CoopPuppet::Guest& guest, std::uint64_t main, std::uint32_t id) {
        std::uint32_t now = CoopFormAnchor::addr::kNoLock;
        if (lock_actor_ != 0 && lock_id_ == id && CoopFairy::ActorPresent(guest, lock_actor_) &&
            guest.Read(lock_actor_ + CoopFormAnchor::addr::kActorId, &now, sizeof now) && now == id) {
            // (kept)
        } else if (lock_id_ != id || lock_actor_ != 0 || frames_ % kFindEveryFrames == 0) {
            lock_id_ = id;
            lock_actor_ = CoopFairy::WalkActors(guest, main, [&guest, id](std::uint64_t a) {
                std::uint32_t v = CoopFormAnchor::addr::kNoLock;
                return guest.Read(a + CoopFormAnchor::addr::kActorId, &v, sizeof v) && v == id;
            });
            if (lock_noted_ < 4) {
                ++lock_noted_;
                Say("our lock-on as a form: target id " + Hex(id) +
                    (lock_actor_ != 0 ? " is actor " + Hex(lock_actor_) + ": moves aim at it"
                                      : std::string(" not on the actor list")));
            }
        }
        std::array<float, 3> at{};
        if (lock_actor_ == 0 || !guest.Read(lock_actor_ + kActorPosition, at.data(), sizeof at)) {
            return std::nullopt;
        }
        return at;
    }

    // Row 455's proof (design-forms-control-452 P1): once a form, the brain verb and the five action slots' verbs the
    // game holds for it (coop_boss_native.h kBsaBrainVerb, ActionVerbAt), so the owner's log shows no AI picks moves.
    void NoteBrain(CoopPuppet::Guest& guest) {
        if (brain_noted_ || bsa_ == 0) {
            return;
        }
        std::int32_t brain = 0;
        std::array<std::int32_t, bn::addr::kBsaActionSlots> slots{};
        if (!guest.Read(bsa_ + bn::addr::kBsaBrainVerb, &brain, sizeof brain) ||
            !guest.Read(bn::addr::ActionVerbAt(bsa_, 0), slots.data(), sizeof slots)) {
            return;
        }
        brain_noted_ = true;
        std::string line = "form brain verb " + std::to_string(brain) + ", slot verbs";
        for (const std::int32_t v : slots) {
            line += " " + std::to_string(v);
        }
        Say(line);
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

    // Link's ground speed (design-forms-native-463 P2 (3)): his places of the last kSpeedFrames frames with their
    // steady ms; a step over kStepJumpM starts the trail again (a placement, never a run). The top seen so far (top_,
    // kept across forms of one game) is measured over a full trail and only while a form is live (Driver::TopAfter).
    void LinkTrail(const std::array<float, 3>& at, std::uint64_t now_ms) {
        if (!link_trail_.empty()) {
            const auto& last = link_trail_.back().first;
            const float dx = at[0] - last[0], dz = at[2] - last[2];
            if (!(std::sqrt(dx * dx + dz * dz) <= kStepJumpM)) {
                link_trail_.clear();
            }
        }
        link_trail_.push_back({at, now_ms});
        if (link_trail_.size() > kSpeedFrames + 1) {
            link_trail_.erase(link_trail_.begin());
        }
        link_speed_ = 0.0f;
        link_full_ = false;
        if (link_trail_.size() < 2) {
            return;
        }
        const auto& [a, a_ms] = link_trail_.front();
        const auto& [b, b_ms] = link_trail_.back();
        if (b_ms <= a_ms) {
            return;
        }
        const float dx = b[0] - a[0], dz = b[2] - a[2];
        const float speed = std::sqrt(dx * dx + dz * dz) * 1000.0f / static_cast<float>(b_ms - a_ms);
        if (!std::isfinite(speed)) {
            return;
        }
        link_speed_ = speed;
        link_full_ = link_trail_.size() == kSpeedFrames + 1;
    }

    // N1's check (design-forms-native-463 P2 (5)): every change of slot 0's status byte (kBsaSlotStatus), the first
    // kStatusNotes a form, with the verb last asked.
    void NoteStatus(CoopPuppet::Guest& guest, std::uint64_t bsa) {
        std::uint8_t v = 0;
        if (!guest.Read(bsa + kBsaSlotStatus, &v, sizeof v)) {
            return;
        }
        if (status_ && *status_ != v && status_notes_ < kStatusNotes) {
            ++status_notes_;
            Say("form status: slot0 " + std::to_string(*status_) + "->" + std::to_string(v) + " at frame " +
                std::to_string(frame_no_) + " after verb " + std::to_string(asked_verb_));
        }
        status_ = v;
    }

    static std::string Fixed(float v) {
        char text[24];
        std::snprintf(text, sizeof text, "%.2f", static_cast<double>(v));
        return text;
    }

    std::optional<CoopPuppet::Call> Move(CoopPuppet::Guest& guest, std::uint64_t main) {
        Shared& s = TheShared();
        ef::Pad p;
        // design-forms-native-463 P2: what Link does (his speed, place, facing) picks the body's verb; the buttons
        // ask its abilities. The stick is Link's own (OnPad), never read here.
        p.speed = link_speed_;
        p.top = top_;
        p.link_at = link_at_;
        p.facing_yaw = link_facing_;
        p.lock_at = lock_at_;
        {
            std::lock_guard lock(s.pad_mutex);
            // The presses go to the Driver every frame: one made while a move plays is kept there for its end.
            p.attack = std::exchange(s.attack, false);
            p.sink = std::exchange(s.sink, false);
            p.second = std::exchange(s.second, false);
        }
        p.hit = s.hit.exchange(false, std::memory_order_acq_rel);  // design-forms-pvp-hit P2
        if (p.hit && driver_.HitRefused() && hit_refused_noted_++ == 0) {
            Say("pvp hit on the form: its kind's action root refused InterruptSmallHit: no reaction asked (hearts "
                "still drop)");
        } else if (p.hit && hit_noted_++ < 6) {
            Say("pvp hit on the form: its small-hit reaction asked (verb " +
                std::to_string(ef::verb::kInterruptSmallHit) + ", " + std::to_string(ef::Driver::kHitFrames) +
                " frames)");
        }
        if (ef::SendsBackToLink(s.do_action.load(std::memory_order_acquire))) {
            p.sink = false;  // (A at a door, a ladder, a talk is Link's: the Session ends the form, no A move asked)
        }
        const auto move = driver_.Step(p, frame_no_, slot_);
        if (const auto left = driver_.TakeWalkLeft(); left && walk_left_noted_ < 12) {
            // N2's check (design-forms-native-463 P2 (5)): a locomotion verb the carried body did not keep looping.
            ++walk_left_noted_;
            Say("form walk: slot verb left " + std::to_string(left->verb) + " after " + std::to_string(left->frames) +
                " frames (slot verb now " + std::to_string(left->now) + ")");
        }
        if (const auto ended = driver_.TakeEnded()) {
            // An ability's end (design-forms-native-463 P2 (4): its kind's frame count, a CHOICE until phase 3).
            if (moves_noted_ < 12 || moves_noted_ % 50 == 0) {
                Say("form move: verb " + std::to_string(ended->verb) + " played " + std::to_string(ended->frames) +
                    " frames (its kind's count)" + (ended->seen ? "" : ", never seen in the slot") + "; next " +
                    (move ? std::to_string(move->verb) : std::string("none")));
            }
            ++moves_noted_;
            if (!move && slot_ && slot_->verb == ef::verb::kWait) {
                // P4: the game fell to Wait by itself, so nothing is asked here; the others' copies still get that
                // Wait, so a copy leaves its last pose as this form did (CoopFormCopies::Sender seq order).
                coop::protocol::BossAction w;
                w.slot = kFormSlot;
                w.flags = 0;
                w.verb = ef::verb::kWait;
                w.changed = true;
                CoopFormCopiesGame::OurMoveTaken(w);
            }
        }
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
            driver_.Answer(false, frame_no_);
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
    bool prompt_hidden_ = false;  // carry-form: FormHides' last word (for its log line)
    CoopFormAnchor::Follow follow_{Say};  // our Link hidden, the form on him (design-forms-native-463 P2)
    CoopFormAnchor::FirstFollow first_{follow_};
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
    bool brain_noted_ = false;
    std::uint64_t frame_no_ = 0;          // raised once a frame (NewFrame)
    std::optional<ef::Slot> slot_;        // the form's main action slot this frame (none: unread)
    std::vector<std::pair<std::array<float, 3>, std::uint64_t>> link_trail_;  // Link's places, last frames
    float link_speed_ = 0;                // Link's ground speed this frame (m/s)
    bool link_full_ = false;              // ... measured over a full kSpeedFrames window
    std::optional<float> top_;            // Link's top ground speed seen in forms this game (Driver::TopFor)
    float form_top_ = 0;                  // ... during the current form (its "form speed" line)
    std::array<float, 3> link_at_{};      // Link's place this frame
    std::optional<float> link_facing_;    // Link's facing yaw this frame (none: unread)
    std::optional<std::uint8_t> status_;  // slot 0's status byte last read (N1)
    int status_notes_ = 0;
    int walk_left_noted_ = 0;
    int hit_noted_ = 0;          // design-forms-pvp-hit P2: the reaction lines
    int hit_refused_noted_ = 0;
    std::uint64_t moves_noted_ = 0;
    std::optional<std::array<float, 3>> lock_at_;  // Link's lock-on target's place this frame (P3)
    std::uint64_t lock_actor_ = 0;
    std::uint32_t lock_id_ = 0;
    int lock_noted_ = 0;
    std::uint64_t kept_hidden_frames_ = 0;  // form to form: frames Link was kept hidden with no form (phase 4)
    bool started_ = false;  // this form's Driver::Start was given (once a form)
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
    // design-form-unlock-counts 4.3: the kind of the last form that was on (this play since the title): the strip
    // opens on it as Link, so hold and let go takes it again.
    std::string last_form;
    // Phase 4: the form-to-form switch (Shared::switching), since when, whether our form was seen not live since the
    // pick (the old one gone: a live form after that is the new one), and our last PLAYER_FORM, kept for the others.
    bool switching = false;
    std::uint64_t switch_since_ms = 0;
    bool switch_gap_seen = false;
    std::uint64_t ours_epoch = 0;
    std::string ours_kind;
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

std::optional<std::string> KindName(std::string_view enemy, StripWordFn word, std::string_view game_code) noexcept {
    try {
        Shared& s = TheShared();
        std::lock_guard lock(s.pad_mutex);
        if (!s.pack_forms) {
            return std::nullopt;
        }
        const auto actor = ef::FormActorFor(enemy, *s.pack_forms);
        if (!actor) {
            return std::nullopt;
        }
        const std::string name = ui::SlotName(ui::Entry{enemy, *actor}, word, s.names, game_code);
        return name.empty() ? std::nullopt : std::optional<std::string>(name);
    } catch (...) {
        return std::nullopt;
    }
}

bool StripOpen() noexcept {
    Shared& s = TheShared();
    std::lock_guard lock(s.pad_mutex);
    return s.strip_open;
}

// forms-p0-452 / row 467: one line when the swap menu opens or closes, so the owner's log shows what closed it.
void SayStrip(const ui::Strip::Out& o) {
    if (o.opened) {
        Say("swap menu: opened on slot " + std::to_string(o.cursor) +
            " (while the left stick is held in; right stick or D-pad Left/Right move it, let go takes, B closes)");
    }
    if (o.closed) {
        Say(std::string("swap menu: closed by ") + o.closed_by +
            (o.pick ? ", takes slot " + std::to_string(*o.pick)
                    : std::string(o.refused ? ", no change (that form is not unlocked yet)" : ", no change")));
    } else if (o.refused) {
        Say("swap menu: A on slot " + std::to_string(o.cursor) + ": not unlocked yet, nothing taken");
    }
}

std::uint64_t OnPad(std::uint64_t buttons, std::int32_t stick[4], std::uint64_t now_ms) noexcept {
    if (!SwitchOnNow() || stick == nullptr) {
        return buttons;
    }
    Shared& s = TheShared();
    std::lock_guard lock(s.pad_mutex);
    // design-ootrr-buttons: the forms button is the left stick press; no D-pad bit is ours unless the strip is open.
    const bool held = (buttons & pad::stick_l) != 0;
    const bool armed = s.armed.load(std::memory_order_acquire);
    bool to_game = held;
    ui::StripPad p;
    p.opener = held;
    p.stick_r = (buttons & pad::stick_r) != 0;
    p.down = (buttons & ui::pad::down) != 0;
    p.left = (buttons & ui::pad::left) != 0;
    p.right = (buttons & ui::pad::right) != 0;
    p.up = (buttons & ui::pad::up) != 0;
    p.cancel = (buttons & ui::pad::b) != 0;
    p.select = (buttons & ui::pad::a) != 0;   // (P-MENU: A picks while the swap screen is open)
    p.stick_x = static_cast<float>(stick[0]) / pad::kStickMax;
    p.stick_rx = static_cast<float>(stick[2]) / pad::kStickMax;  // (row 467; nn_hid.c host_stick[2] = right x)
    if (s.can_show.load(std::memory_order_acquire)) {
        const auto o = s.strip.Step(p, now_ms, s.strip_armed.load(std::memory_order_acquire), s.entries.size(),
                                    s.in_form, s.current, s.open_on, s.locked);
        if (o.pick && *o.pick < s.entries.size()) {
            s.pick = s.entries[*o.pick];
        }
        SayStrip(o);
        s.strip_open = o.open;
        s.strip_cursor = o.cursor;
        to_game = (o.eat_mask & ui::pad::stick_l) == 0;
        // (forms-strip-fix: the D-pad from the hold's first read while it may become the strip's, and what the strip
        // kept until it is let go, so Navi's talk (D-pad) / the ocarina (D-pad Left) never fire under it)
        buttons &= ~o.eat_mask;
        if (o.eat) {
            // (the hold is the strip's: its B, the D-pad and the left stick are not the game's)
            stick[0] = stick[1] = 0;
            stick[2] = stick[3] = 0;  // (row 467: the right stick moves the strip, not the camera)
        }
        // P1's toggle stays idle meanwhile, unarmed with the real button: a hold under way when the banner goes is
        // never counted as a new one (review-a105-4 b).
        s.stick.Step(held, now_ms, false);
    } else {
        const auto d = s.stick.Step(held, now_ms, armed, p.stick_r);
        if (d.toggle) {
            s.toggle.store(true, std::memory_order_release);
        }
        to_game = d.to_game;
        // The strip unarmed the same way: an open strip closes with no pick, and a hold under way when the banner
        // comes back does not open it (review-a105-4 b).
        const auto o = s.strip.Step(p, now_ms, false, s.entries.size(), s.in_form, s.current);
        SayStrip(o);
        buttons &= ~o.eat_mask;
        s.strip_open = false;
    }
    buttons = to_game ? (buttons | pad::stick_l) : (buttons & ~pad::stick_l);
    if (!s.on.load(std::memory_order_acquire)) {
        s.attack = s.sink = s.second = false;
        s.attack_held = (buttons & (pad::b | pad::y)) != 0;
        s.sink_held = (buttons & pad::a) != 0;
        s.second_held = (buttons & pad::r) != 0;
        return buttons;
    }
    // A form is on (design-forms-native-463 P2 (1)): Link keeps the left stick (he moves by his own controller, the
    // body follows him), the camera stick, ZL and the pause buttons (pad::LinkInForm); B/Y, A and R are the form's.
    const bool attack = (buttons & (pad::b | pad::y)) != 0;
    const bool sink = (buttons & pad::a) != 0;
    const bool second = (buttons & pad::r) != 0;
    if (CoopPvpStunGame::FormHeld()) {
        // design-pvp-nut-stun phase 2: a nut's stun holds our form: no move, no attack, no A (the held flags follow
        // the buttons, so a press kept through the stun does not fire when it ends); camera, ZL and pause stay.
        s.attack_held = attack;
        s.sink_held = sink;
        s.second_held = second;
        stick[0] = stick[1] = 0;
        return pad::StunnedInForm(buttons);
    }
    s.attack = s.attack || (attack && !s.attack_held);
    if (sink && !s.sink_held) {
        s.a_leave.store(true, std::memory_order_release);
    }
    s.sink = s.sink || (sink && !s.sink_held);
    s.second = s.second || (second && !s.second_held);
    s.attack_held = attack;
    s.sink_held = sink;
    s.second_held = second;
    return pad::LinkInForm(buttons);
}

void Frame(std::uint64_t main_base, const std::optional<std::string>& scene, bool event, bool menu,
           std::optional<bool> adult, std::uint64_t now_ms) {
    if (!SwitchOnNow()) {
        static const bool said = [] {
            Say(ef::kBuilt ? "off (LICHII_COOP_ENEMY_FORMS=0): the left stick press stays the game's"
                           : "not in this build (CoopEnemyForms::kBuilt): the left stick press stays the game's");
            return true;
        }();
        (void)said;
        return;
    }
    Shared& s = TheShared();
    FrameSide& f = TheFrameSide();
    s.main_base.store(main_base, std::memory_order_release);
    g_event.store(event, std::memory_order_release);  // (row 458: the form camera is the game's at once in events)
    if (!f.pack) {
        f.pack = InstalledForms();
        {
            ui::FormNames names = InstalledFormNames();
            std::lock_guard lock(s.pad_mutex);
            s.names = std::move(names);
            s.pack_forms = *f.pack;  // (design-form-unlock-banner: KindName)
        }
        Say(f.pack->empty() ? std::string("the puppet pack has no form actor (made before forms, or without "
                                          "--enemy-forms): the left stick press stays the game's")
                            : "on: hold the left stick in for the " + std::string(ChosenKind()) +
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
            f.switching = false;
            if (pick->IsLink()) {
                in.toggle = f.session.On();
            } else if (ChooseKind(pick->actor)) {
                in.toggle = true;
                f.restart = f.session.On();
                if (f.restart) {
                    // (phase 4: form to form, Link kept hidden until the next form is live)
                    f.switching = true;
                    f.switch_since_ms = now_ms;
                    f.switch_gap_seen = false;
                }
            }
            Say("strip: " + ui::ShownName(*pick) + " picked");
        } else if (f.restart && !f.session.On()) {
            f.restart = false;
            in.toggle = true;
        }
    }
    if (in.toggle && !f.caller) {
        // The calc caller (and the copy director) only once a player holds the forms button: nobody else runs any of it.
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
    // carry-form: no form while another player carries (or threw) our Link, or while our Link holds something.
    in.start.carried = CoopLiftPlayerGame::OurInputOff() || CoopLiftPlayerGame::Carried();
    in.start.lifting = s.link_lifts.load(std::memory_order_acquire);
    in.scene = scene;
    in.link_known = s.link_known.load(std::memory_order_acquire);
    {
        std::lock_guard lock(s.place_mutex);
        in.link = s.link_at;
    }
    in.form_live = s.form_live.load(std::memory_order_acquire);
    in.node = in.form_live;  // (row 342 P-AI: no AI node is needed to ask a move, kNoNode)
    in.do_action = s.do_action.load(std::memory_order_acquire);
    in.a_pressed = s.a_leave.exchange(false, std::memory_order_acq_rel);
    std::size_t strip_kinds = 0;
    {
        // The strip: Link, then each kind of the pack this Link may be (child-only kinds need a child) that the
        // player unlocked on this save (forms-gate-342), then the kinds on the way (design-form-unlock-counts). Its
        // slot of the form that is on.
        const bool known = f.caller && in.link_known;
        const bool child = known ? in.start.child : !adult.value_or(false);
        std::vector<ui::Entry> kinds;
        for (const ef::Kind& k : ef::kKinds) {
            if (child || k.age == ef::Age::any) {
                kinds.push_back({k.enemy, k.actor});
            }
        }
        // design-form-unlock-counts phase 3: each kind's kills/needed, and the kinds on the way after the forms.
        auto entries = ui::StripEntries(
            kinds, *f.pack, [](std::string_view e) { return CoopEnemyFormsUnlock::Unlocked(e); },
            [](std::string_view e) -> std::optional<ui::Count> {
                const auto p = CoopEnemyFormsUnlock::ProgressOf(e);
                return p ? std::optional<ui::Count>(ui::Count{p->kills, p->needed}) : std::nullopt;
            });
        const std::size_t form_row = std::min(s.form_kind.load(std::memory_order_acquire), ef::kKinds.size() - 1);
        const std::size_t current = f.session.On() ? ui::IndexOf(entries, ef::kKinds[form_row].enemy) : 0;
        // Phase 4 (quick swap): the last form is remembered while a form is on, forgotten at the title; as Link the
        // strip opens on it while it is listed and takeable, else on the first form (none: Link); in a form on Link.
        if (main_base == 0) {
            f.last_form.clear();
        } else if (f.session.On()) {
            f.last_form = std::string(ef::kKinds[form_row].enemy);
        }
        std::size_t open_on = 0;
        if (!f.session.On()) {
            const std::size_t last = f.last_form.empty() ? 0 : ui::IndexOf(entries, f.last_form);
            if (last != 0 && !entries[last].locked) {
                open_on = last;
            } else if (entries.size() > 1 && !entries[1].locked) {
                open_on = 1;  // (the unlocked kinds come first)
            }
        }
        std::vector<bool> locked;
        for (const ui::Entry& e : entries) {
            locked.push_back(e.locked);
        }
        strip_kinds = ui::Takeable(entries) - 1;  // (armed only when there is a form to take; Link not counted)
        std::lock_guard lock(s.pad_mutex);
        if (s.strip.Open()) {
            // (a kind reached its number while the strip shows: it moves up among the forms; the cursor stays on it)
            const std::size_t keep = ui::Follow(s.entries, s.strip_cursor, entries);
            s.strip.Keep(keep);
            s.strip_cursor = keep;
        }
        s.entries = std::move(entries);
        s.in_form = f.session.On();
        s.current = current;
        s.open_on = open_on;
        s.locked = std::move(locked);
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
        const bool armed = ef::StickArmed(a);
        s.armed.store(armed, std::memory_order_release);
        s.strip_armed.store(armed && !event && !menu, std::memory_order_release);
    }
    if (f.switching) {
        // Phase 4: the switch ends at the next form's first live frame (seen after the old one went), or when no next
        // form comes (a refusal, nothing on and nothing asked) or after kSwitchHoldMs at most.
        f.switch_gap_seen = f.switch_gap_seen || !in.form_live;
        const bool live = f.session.On() && !f.restart && in.form_live && f.switch_gap_seen;
        const bool none = (!f.session.On() && !f.restart && !in.toggle) || now_ms - f.switch_since_ms > kSwitchHoldMs;
        if (live || none) {
            f.switching = false;
            if (none && !live) {
                Say("form to form: no next form (Link shown again)");
            }
        }
    }
    s.switching.store(f.switching, std::memory_order_release);
    if (!f.session.On() && !in.toggle) {
        CoopFormCopiesGame::SetOurs(false, 0, {});
        // (nothing to do: no lock, no copy list)
        if (f.drawing) {
            CoopSpawn::TheDirector().SetForms(0, {});
            f.drawing = false;
        }
        s.key.store(0, std::memory_order_release);
        s.on.store(false, std::memory_order_release);
        CoopLiftPrompt::SetFormHides(false);  // carry-form: no form, the game's prompt (the caller logs it)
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
    if (f.switching) {
        // (phase 4: our last form stays on for the others until the next one is live: no PLAYER_FORM off between)
        CoopFormCopiesGame::SetOurs(!f.ours_kind.empty(), f.ours_epoch, f.ours_kind);
    } else {
        const bool ours = out.want && in.form_live && in.node;
        CoopFormCopiesGame::SetOurs(ours, out.epoch, kind.enemy);
        if (ours) {
            f.ours_epoch = out.epoch;
            f.ours_kind = std::string(kind.enemy);
        } else {
            f.ours_kind.clear();
        }
    }
    if (!out.want) {
        CoopSpawn::TheDirector().SetForms(0, {});
        f.drawing = false;
        s.key.store(0, std::memory_order_release);
        s.on.store(false, std::memory_order_release);
        CoopLiftPrompt::SetFormHides(false);  // carry-form: no form, the game's prompt (the caller logs it)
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

bool OurFormOn() noexcept {
    return TheShared().form_live.load(std::memory_order_acquire);
}

std::uint64_t OurFormLife() noexcept {
    return TheShared().form_life.load(std::memory_order_acquire);
}

bool OurFormStarted() noexcept {
    return TheShared().on.load(std::memory_order_acquire);
}

void AskReaction() noexcept {
    Shared& s = TheShared();
    if (s.form_live.load(std::memory_order_acquire)) s.hit.store(true, std::memory_order_release);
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

std::optional<float> CameraRadius() noexcept {
    const Shared& s = TheShared();
    // (phase 4: the form camera stays through a form-to-form switch, the last kind's until the next is asked)
    if (!SwitchOnNow() || (!s.on.load(std::memory_order_acquire) && !s.switching.load(std::memory_order_acquire))) {
        return std::nullopt;
    }
    return ef::kKinds[std::min(s.form_kind.load(std::memory_order_acquire), ef::kKinds.size() - 1)].camera_radius_m;
}

std::string_view CameraKind() noexcept {
    const Shared& s = TheShared();
    if (!s.on.load(std::memory_order_acquire) && !s.switching.load(std::memory_order_acquire)) {
        return {};
    }
    return ef::kKinds[std::min(s.form_kind.load(std::memory_order_acquire), ef::kKinds.size() - 1)].actor;
}

bool CameraEvent() noexcept {
    return g_event.load(std::memory_order_acquire);
}

}  // namespace CoopEnemyFormsGame
