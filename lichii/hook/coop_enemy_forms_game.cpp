// SPDX-License-Identifier: GPL-3.0-or-later
//
// Enemy forms, the game's side (coop_enemy_forms_game.h; the rules: coop_enemy_forms.h).

#include "coop_enemy_forms_game.h"

#include <array>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "common/fs/path_util.h"
#include "coop_pack_dir.h"
#include "common/logging.h"
#include "coop_caller_orders.h"
#include "coop_camera.h"
#include "coop_char_colours.h"
#include "coop_brain_state.h"  // design-form-actions-all P3: the Target slot layout (row 361)
#include "coop_dbno_body.h"
#include "coop_dbno_game.h"  // design-fix-496 F1: our DBNO state (OurState)
#include "coop_enemy_forms.h"
#include "coop_form_drive.h"  // owner8 form control P1: the form's controller calls
#include "coop_navi_pos.h"    // owner8 form control P2: Navi reads the form's root (patch 0075 wrap)
#include "coop_enemy_forms_ui.h"
#include "coop_enemy_forms_unlock.h"
#include "coop_fairy.h"
#include "coop_form_anchor.h"
#include "coop_form_camera.h"
#include "coop_form_copies.h"  // row 4: the Target slot helpers (fc::AimSlotAt)
#include "coop_form_copies_game.h"
#include "coop_form_grab.h"
#include "coop_pvp_native.h"  // row 4: ActorLink::Set, the actor id
#include "coop_hit_replay.h"  // design-form-damage D1: who hit the form (ResolveLifeAttacker)
#include "coop_life_gauge.h"
#include "coop_hv_mode.h"
#include "coop_hv_side.h"
#include "coop_hv_side_game.h"
#include "coop_lift_player.h"
#include "coop_lift_player_game.h"
#include "coop_lift_prompt.h"
#include "coop_link_sound.h"
#include "coop_objects.h"
#include "coop_pose.h"  // anim-sync P4: our form as a pose source (SetSources)
#include "coop_puppet.h"
#include "coop_ride.h"
#include "coop_pvp_stun_game.h"  // design-pvp-nut-stun phase 2: a stunned form gets no input
#include "coop_save.h"
#include "coop_spawn.h"
#include "coop_svc.h"

namespace CoopEnemyFormsGame {
namespace {

namespace ef = CoopEnemyForms;
namespace ui = CoopEnemyFormsUi;
namespace bn = CoopBossNative;
namespace fd = CoopFormDrive;

constexpr std::uint64_t kActorComponents = bn::addr::kActorComponents;  // 0x270
constexpr std::uint64_t kComponentLife = bn::addr::kComponentLife;      // 0x2b8
constexpr std::uint64_t kLifeValue = 0x1c10;  // the Life component's value entry, the life at its +8 (coop_spawn.cpp)
constexpr std::uint64_t kLifeMax = 0x1c18;    // its max entry, the max at its +8 (coop_objects.cpp kLifeMax; D19)
constexpr std::uint64_t kActorPosition = CoopPuppet::addr::kActorPosition;  // 0x31c
constexpr std::uint64_t kActorNamePointer = 0x260;  // the actor's name pointer (as coop_ride.cpp Name reads a horse's)
static_assert(CoopEnemyForms::BodyHide::kShownBit == CoopCharColours::kShownBit);
// The request, then the variation names (P1 step 3), then (owner8 form control P1) the 3 x f32 the drive's controller
// call points at (CoopFormDrive: the head direction or the zero stop).
constexpr std::uint64_t kDriveVecAt = (kRequestBlockSize + 15) & ~std::uint64_t{15};
constexpr std::uint64_t kBlockSize = kDriveVecAt + 16;
constexpr float kRadPerDeg = 3.14159265358979323846f / 180.0f;
constexpr std::uint64_t kBsaSlotRecords = 0x1c0;  // slot 0's record pointer (coop_boss_native.h kActionNoSlot's note)
constexpr std::uint64_t kRecordResult = 0x78;     // its result word (design-form-actions-all F7)
constexpr std::uint64_t kFindEveryFrames = 30;  // our Link found again on the actor list this often (or when he went)
// design-form-move P1 (3), N6: the Driver's stick dead zone is the module's existing one.
static_assert(ef::Driver::kStickDeadZone == CoopDbno::Body::Crawl::kCrawlTurnDeadZone);
// design-form-move N1's "form drift" line: one frame's step of Link over this is a placement (a door, a void
// respawn, a warp), not counted as "Link moved" (a CHOICE, the log line only).
constexpr float kDriftJumpM = 1.0f;
// design-form-unlock-counts phase 4: a form-to-form switch keeps Link hidden at most this long waiting for the next form
// (a refusal or a form that never goes live: Link is shown again after it).
constexpr std::uint64_t kSwitchHoldMs = 3000;


std::set<std::string> InstalledForms() {
    // Every mod folder's coop_puppet.json under LoadDir/<title id>, as coop_spawn's PackStandIns reads them.
    std::set<std::string> forms;
    std::error_code ec;
    const auto title = CoopPackDir::ModsDir();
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
    const auto title = CoopPackDir::ModsDir();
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

// forms-default-off-0140: the player's (in co-op the host's) switch, the Mods tab's "Enemy forms" (default off), or
// LICHII_COOP_ENEMY_FORMS ("0" / "1"; read once) over it (coop_enemy_forms.h SwitchOn). Read live: the tab's value may
// change at any time (a Set, the host's value coming or going); the frame ends a live form by it (Leave::switch_off).
bool Wanted() {
    static const std::optional<std::string> env = []() -> std::optional<std::string> {
#ifdef _WIN32
        char* value = nullptr;
        std::size_t size = 0;
        if (_dupenv_s(&value, &size, "LICHII_COOP_ENEMY_FORMS") != 0 || value == nullptr) {
            return std::nullopt;
        }
        std::string v(value);
        std::free(value);
        return v;
#else
        const char* value = std::getenv("LICHII_COOP_ENEMY_FORMS");
        return value == nullptr ? std::nullopt : std::optional<std::string>(value);
#endif
    }();
    return ef::SwitchOn(env ? env->c_str() : nullptr, ef::TabSwitch());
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
    ef::PossessLeave possess_leave;     // (pad_mutex) Heroes vs Villains: one press leaves a possession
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
    // form's first live frame): Link stays hidden (the Anchor's keep_hidden), the camera stays the form camera and the
    // others keep our last form's PLAYER_FORM, so nobody sees Link between two forms.
    std::atomic<bool> switching{false};
    std::optional<ui::Entry> pick;      // (pad_mutex) the strip's pick, taken by the frame
    bool strip_open = false;            // (pad_mutex) for StripLine
    std::size_t strip_cursor = 0;       // (pad_mutex)
    ui::FormNames names;                // (pad_mutex) the game's names of the forms, read with the pack
    std::optional<std::set<std::string>> pack_forms;  // (pad_mutex) the pack's form actors, for KindName
    // (pad_mutex) presses not yet taken by the caller (design-form-actions-all P1: X, ZR and L too; `dir` the left
    // stick's direction at the R press)
    bool attack = false, attack2 = false, special = false, sink = false, evade = false, pose = false;
    ef::Dir dir = ef::Dir::none;
    bool attack_held = false, attack2_held = false, special_held = false, sink_held = false, evade_held = false,
         pose_held = false;  // (pad_mutex)
    // design-form-move P1 (2): the player's left stick this pad read: its length (0..1) and its x / y (-1..1, for the
    // walk's direction), taken before Link is given stick 0; 0 while the strip has the stick. Read by the caller's
    // Move as the presses are.
    float move_stick = 0;               // (pad_mutex)
    float move_x = 0, move_y = 0;       // (pad_mutex)
    float look_stick = 0;               // (pad_mutex) owner8 form control N6: the right stick's length
    // A pressed in a form, for the frame's Session (World::a_pressed: a do-action prompt ends the form only with A).
    std::atomic<bool> a_leave{false};
    // fix-493 R3.3 (CoopFormAnchor::GroundWindow): the Anchor's ground window as told by it (on / close waiting for
    // Free), and the pad side's answer: neutral reads in a row, input seen while on (kPad*, cleared at each open), the
    // read count (the Anchor's "pad side unread" guard).
    std::atomic<bool> ground_on{false};
    std::atomic<bool> ground_closing{false};
    std::atomic<int> ground_neutral{0};
    std::atomic<std::uint8_t> ground_close{0};
    std::atomic<std::uint64_t> pad_reads{0};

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
    // design-form-grab phase 1 (4.4, n4; review-0140-e-2 F1): our Link's Rider rides something that is not a horse
    // (a Foe copy's grab, a real ReDead / Like Like, Morpha's tentacle); false when not read. Read here: this caller
    // runs solo too.
    std::atomic<bool> link_held_riding{false};
    std::mutex place_mutex;
    std::array<float, 3> link_at{};     // (place_mutex)
    std::atomic<bool> form_live{false};
    std::atomic<std::uint64_t> form_bsa{0};  // the wrap's fast check (0 none)
    std::atomic<std::uint64_t> form_life{0};  // design-form-attack A1 4b: the live form's Life component (0 none)
    std::atomic<bool> hit{false};  // design-forms-pvp-hit P2: AskReaction, taken by the caller's Move
    // design-form-move P1 (6): the caller to the view hook (ViewActors): the live form's actor and our Link's (0 none).
    std::atomic<std::uint64_t> view_form{0};
    std::atomic<std::uint64_t> view_link{0};
    // design-form-damage D1 (the caller to the frame and the PvP glue): the live form's actor (0 none), its own life and
    // max as the caller read them (-1 / 0: not read), its death (life 0 seen) and the death's end (ef::FormLife).
    std::atomic<std::uint64_t> form_actor{0};
    std::atomic<std::int32_t> form_life_now{-1};
    std::atomic<std::int32_t> form_life_max{0};
    std::atomic<bool> form_died{false};
    // Heroes vs Villains (docs/heroes-villains.md): a possession's form skips the kill gate (StartFor).
    std::atomic<bool> skip_gate{false};
    // Heroes vs Villains: EndForm asked the end (not the player's press); a hit on the form (HoldPress), which the
    // frame turns into: the player's press waits until this frame time; the last end's ef::Leave (LastLeave).
    std::atomic<bool> end_asked{false};
    std::atomic<bool> press_hit{false};
    std::atomic<std::uint64_t> press_held_until{0};
    std::atomic<std::uint8_t> last_leave{0};
    // Heroes vs Villains step 3: the possession's form is the Villain variant (CoopFormVillain_<X>, one team with the
    // real enemies) made at the taken enemy's place, not at our Link's (StartFor's `at`).
    std::atomic<bool> villain{false};
    std::atomic<bool> start_at_set{false};
    std::array<std::atomic<float>, 3> start_at{};
    std::atomic<bool> form_die_done{false};
    // The frame to the caller: the form left with Leave::form_dead, Link's lethal loss is due (ef::LethalLoss).
    std::atomic<bool> dead_loss{false};
    // design-fix-496 F3 (the caller to the frame): Link's lethal loss is owed (LethalLoss::Wanted). Set before
    // dead_loss is cleared and the frame reads dead_loss first (both seq_cst), so no frame sees neither.
    std::atomic<bool> loss_owed{false};

    // design-fix-492 step 4: OnRequest's stray asks on our form (any thread), logged by the caller.
    ef::StrayAsks strays;

};

Shared& TheShared() {
    static Shared s;
    return s;
}

void EndPossession(Shared& s) noexcept {
    s.skip_gate.store(false, std::memory_order_release);
    s.villain.store(false, std::memory_order_release);
    s.start_at_set.store(false, std::memory_order_release);
    s.press_held_until.store(0, std::memory_order_release);
}

// What the pad, the strip, the camera and the kill gate go by: the switch (Wanted), or our form not back to Link yet
// (turned off while in a form: the frame's Session leaves with Leave::switch_off, then this is false).
bool SwitchOnNow() {
    const Shared& s = TheShared();
    return Wanted() || s.on.load(std::memory_order_acquire) || s.switching.load(std::memory_order_acquire);
}

// fix-493 R4.1: the Anchor's ground window, told to the pad thread (before the open's call is made). An open starts
// with no input seen.
void GroundOut(bool on, bool closing) {
    Shared& s = TheShared();
    if (on) {
        s.ground_close.store(0, std::memory_order_release);
    }
    s.ground_closing.store(closing, std::memory_order_release);
    s.ground_on.store(on, std::memory_order_release);
}

// The frame to the gameplay view hook (row 458: CameraEvent): an event or cutscene runs.
std::atomic<bool> g_event{false};
// The frame to the caller (design-form-move P1 (3) M3): the pause menu (or another menu over play) shows.
std::atomic<bool> g_menu{false};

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
                } else {
                    // design-form-actions-all P1 step 3: the variation names, once, never moved (VariantPlug).
                    const VariantPool pool = VariantPoolBytes();
                    names_ok_ = guest.Write(block_ + kVariantPoolAt, pool.data(), pool.size());
                    if (!names_ok_) {
                        Say("could not write the variation names into the request block: variation moves not asked");
                    }
                }
                break;
            case Pending::anchor:
                first_.Answered(result);
                break;
            case Pending::move: {
                const bool taken = result == bn::addr::kActionTaken;
                if (hv_press_verb_ && *hv_press_verb_ == asked_verb_ && !asked_carry_) {
                    LOG_INFO(Core, "coop: hv: {}",
                             "possession press answer: verb " + std::to_string(asked_verb_) +
                                 (taken ? std::string(" taken")
                                  : result == bn::addr::kActionSlotBusy
                                      ? std::string(" busy (asked again next frame)")
                                      : " refused " + std::to_string(result) +
                                            (result == bn::addr::kActionNoSlot ? " (no slot record now)" : " (lasting)")) +
                                 ", result word " + ResultText(result_word_));
                    if (result != bn::addr::kActionSlotBusy) {
                        hv_press_end_due_ = taken;
                        hv_press_verb_.reset();
                    }
                }
                if (taken || result == bn::addr::kActionSlotBusy) {
                    driver_.Answer(taken, frame_no_);  // (busy: asked again next frame)
                } else {
                    // (any other answer: dropped, the pad goes on; review-0140-d. kActionNoSlot is momentary: the
                    // button stays live, review-0140-g)
                    driver_.Refused(result != bn::addr::kActionNoSlot);
                }
                if (asked_loco_ && asked_verb_ == ef::verb::kWait) {
                    // design-owner5c-u8 (6): the Wait asks of a DRIFT window (taken / busy / refused).
                    auto& count = taken                                     ? rest_asks_.taken
                                  : result == bn::addr::kActionSlotBusy ? rest_asks_.busy
                                                                        : rest_asks_.refused;
                    ++count;
                    const long long answer = static_cast<long long>(result);
                    if (!taken && result != bn::addr::kActionSlotBusy &&
                        std::find(wait_refused_noted_.begin(), wait_refused_noted_.end(), answer) ==
                            wait_refused_noted_.end()) {
                        // design-owner5c-u8 (5): once per form and answer.
                        wait_refused_noted_.push_back(answer);
                        Say("form loco: Wait refused (kind " + std::string(kind_->actor) + ", answer " +
                            std::to_string(answer) + ", lasting " +
                            (result != bn::addr::kActionNoSlot ? "yes" : "no") + ")");
                    }
                }
                // design-forms-487 R1 (1): the first carry-on answer of each verb a form, logged; a carry-on is never
                // sent to the others (their copy repeats the move itself, R1 (6)).
                if (asked_carry_ && carry_noted_.size() < kCarryNotes &&
                    std::find(carry_noted_.begin(), carry_noted_.end(), asked_verb_) == carry_noted_.end()) {
                    carry_noted_.push_back(asked_verb_);
                    Say("form move: verb " + VerbText(asked_verb_, asked_variant_) + " asked again (carry-on): answer " +
                        std::to_string(result) + (taken ? " (taken)" : "") + ", result word " +
                        ResultText(result_word_));
                }
                if (taken && !asked_carry_ && sent_.Take(asked_.verb, asked_loco_, asked_variant_)) {
                    // row 342 P3: the others' copies ask it too; design-form-move P1 (4): a locomotion verb only when
                    // it changed (never a per-frame repeat); design-form-actions-all P2: with its variation.
                    CoopFormCopiesGame::OurMoveTaken(asked_, asked_variant_);
                }
                if (asked_slot_ && result != bn::addr::kActionSlotBusy &&
                    (asks_noted_ < 12 || asks_noted_ % 50 == 0)) {
                    // design-form-actions-all P1 step 4 (N2, N3): each button's ask and the game's answer.
                    Say("form move: slot " + std::string(ef::Driver::ButtonName(*asked_slot_)) + " verb " +
                        VerbText(asked_verb_, asked_variant_) + " " +
                        (taken ? std::string("asked and taken")
                               : "refused " + std::to_string(result) +
                                     (result == bn::addr::kActionNoSlot ? " (no slot record now: the button stays live)"
                                                                        : " (that button stays empty for this form)")));
                }
                if (asked_slot_ && result != bn::addr::kActionSlotBusy) {
                    ++asks_noted_;
                } else if (!taken && result != bn::addr::kActionSlotBusy && refusals_++ < 3) {
                    Say("the game refused verb " + std::to_string(asked_verb_) + " (" + std::to_string(result) + ")");
                } else if (taken && taken_noted_++ < 4) {
                    Say("verb " + std::to_string(asked_verb_) + " asked and taken");
                }
                aim_next_ = 0;
                aim_due_ = taken && asked_verb_ == ef::verb::kRushAttack && aim_actor_ != 0;
                if (auto c = AimNext(guest, main)) return c;
                // (one move a frame; owner8 form control P1: then this frame's controller call, if any)
                return DriveNext(guest, main);
            }
            case Pending::aim:
                if (auto c = AimNext(guest, main)) return c;
                return DriveNext(guest, main);
            case Pending::drive:
                return std::nullopt;  // (the drive's call is the frame's last of this caller)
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
        // design-form-move P1 (1): the Anchor carries our Link while a form is on (hidden, no-hit, his entity bodies off
        // the Character layer, the Free move state, put on the form's whole transform) and gives him back when it
        // ends: every one of its calls first (the set BEFORE the ask), then ours.
        if (auto c = first_.Next(guest)) {
            pending_ = Pending::anchor;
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
            if (auto c = Move(guest, main)) {
                return c;
            }
        }
        return DriveNext(guest, main);
    }

private:
    enum class Pending : std::uint8_t { none, malloc, anchor, move, aim, drive };
    struct Frame {
        bool malloc_tried = false;
        bool move_done = false;
        bool drive_done = false;  // owner8 form control P1: at most one controller call a frame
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
            anchor_.Begin(guest, 0, 0, 0, {});  // (no game: nothing of ours kept, never a call)
            link_ = 0;
            s.link_known.store(false, std::memory_order_release);
            PublishView(0);
            s.link_lifts.store(false, std::memory_order_release);
            s.link_held_riding.store(false, std::memory_order_release);
            FormHides(false, ef::action::kNone);
            CoopLinkSound::SetFormBody(0, {});  // design-form-sound: no body kept past a walk
            ef::ClearFormShared(s);             // row 510 F2: no stale "in a form" while our Link is gone
            CoopNaviPos::TheOwnForm().Clear();  // owner8 form control P2
            return;
        }
        // Our Link (solo too: a walk of the actor list of our own, no session's object walk needed).
        if (link_ != 0 && !CoopFairy::ActorPresent(guest, link_)) {
            link_ = 0;  // (the Anchor drops what it kept on him: never a call on his old bodies)
        }
        // (At most every kFindEveryFrames frames, also while none is found: the title, a load.)
        if (++frames_ % kFindEveryFrames == 1 || (link_ == 0 && s.key.load(std::memory_order_acquire) != 0)) {
            std::uint64_t found = CoopFairy::FindActor(guest, main, "Player_Child");
            bool child = found != 0;
            if (found == 0) {
                found = CoopFairy::FindActor(guest, main, "Player_Adult");
            }
            link_ = found;  // (another Link: the Anchor's Begin drops what it kept on the old one)
            child_ = child;
        }
        s.link.store(link_, std::memory_order_release);
        s.link_child.store(child_, std::memory_order_release);
        s.link_known.store(link_ != 0, std::memory_order_release);
        if (link_ == 0) {
            anchor_.Begin(guest, main, 0, 0, {});
            PublishView(0);
            s.link_lifts.store(false, std::memory_order_release);
            s.link_held_riding.store(false, std::memory_order_release);
            FormHides(false, ef::action::kNone);
            CoopLinkSound::SetFormBody(0, {});  // design-form-sound: no body kept past a walk
            ef::ClearFormShared(s);             // row 510 F2: no stale "in a form" while our Link is gone
            CoopNaviPos::TheOwnForm().Clear();  // owner8 form control P2
            return;
        }
        std::array<float, 3> at{};
        link_facing_.reset();
        const bool at_read = guest.Read(link_ + kActorPosition, at.data(), sizeof at);
        if (at_read) {
            {
                std::lock_guard lock(s.place_mutex);
                s.link_at = at;
            }
            link_at_ = at;
            std::array<float, 9> rows{};
            if (guest.Read(link_ + CoopPuppet::addr::kActorRotation, rows.data(), sizeof rows) &&
                std::isfinite(rows[2]) && std::isfinite(rows[8]) && (rows[2] != 0.0f || rows[8] != 0.0f)) {
                // His forward's world yaw atan2(x, z) (as coop_objects.cpp's pivot reads one, rows[2] = sin, rows[8]
                // = cos as coop_boss_game.cpp's test face writes them).
                link_facing_ = std::atan2(rows[2], rows[8]);
            }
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
        // design-form-grab phase 1 (F1): our Link's Rider (G11, coop_lift_player.h seat::): the generation (-1:
        // rides nothing) and the ridden actor's name (a horse is no hold; a failed name read counts as a hold).
        {
            namespace seat = CoopLiftPlayer::seat;
            CoopFormGrab::RiderRead rider_read;
            std::uint64_t table = 0, rider = 0, record = 0, ridden = 0, name_at = 0;
            std::uint32_t generation = seat::kNoGeneration;
            if (guest.Read(link_ + kActorComponents, &table, sizeof table) && table != 0 &&
                guest.Read(table + seat::kComponentRider, &rider, sizeof rider) && rider != 0 &&
                guest.Read(rider + seat::kRiderGeneration, &generation, sizeof generation)) {
                rider_read.rides_any = generation != seat::kNoGeneration;
                std::array<char, 64> name{};
                if (rider_read.rides_any && guest.Read(rider + seat::kRiderRecord, &record, sizeof record) &&
                    record != 0 && guest.Read(record + seat::kRecordActor, &ridden, sizeof ridden) && ridden != 0 &&
                    guest.Read(ridden + kActorNamePointer, &name_at, sizeof name_at) && name_at != 0 &&
                    guest.Read(name_at, name.data(), name.size() - 1)) {
                    rider_read.ridden_is_horse =
                        CoopRide::IsHorse(std::string_view(name.data(), strnlen(name.data(), name.size())));
                }
            }
            s.link_held_riding.store(CoopFormGrab::HeldRiding(rider_read), std::memory_order_release);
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
            // A new form (or none): start its driving afresh.
            sent_.Reset();
            stall_ = {};
            prev_body_at_.reset();
            body_speed_ = 0;
            loco_frames_ = 0;
            loco_noted_ = 0;
            anim_noted_ = 0;
            rest_cmds_.clear();  // design-forms-0433 F1 (2): learned afresh per form (no typed name)
            rest_candidate_.clear();
            rest_run_ = 0;
            move_end_at_.reset();
            if (drift_.said && kind_ != nullptr) {
                DriftEnded("form end", drift_.run);
            }
            drift_.Reset();
            drift_noted_ = 0;
            navi_seen_frames_ = 0;
            navi_seen_lines_ = 0;
            look_lines_ = 0;
            look_frames_ = 0;
            look_prev_yaw_.reset();
            drift_ended_noted_ = 0;
            rest_asks_ = {};
            wait_refused_noted_.clear();
            move_body_noted_ = 0;
            carry_noted_.clear();
            drift_at_.clear();
            drift_off_.clear();
            prev_body_ms_.reset();
            key_ = key;
            kind_ = &ef::kKinds[std::min(s.form_kind.load(std::memory_order_acquire), ef::kKinds.size() - 1)];
            driver_ = ef::Driver(*kind_);
            life_.Reset();
            dying_noted_ = false;
            attackers_noted_.clear();
            s.form_died.store(false, std::memory_order_release);
            s.form_die_done.store(false, std::memory_order_release);
            s.form_life_now.store(-1, std::memory_order_release);
            s.form_life_max.store(0, std::memory_order_release);
            refusals_ = 0;
            taken_noted_ = 0;
            brain_noted_ = false;
            lock_noted_ = 0;
            started_ = false;
            slots_noted_.clear();  // (P3: the first ask of each move logs the Target slots again)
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
                s.strays.Reset();  // (design-fix-492 step 4: a new form's stray asks counted afresh)
                if (kept_hidden_frames_ != 0) {
                    // (design-form-unlock-counts phase 4 step 1: the frames between two forms; Link not drawn in them)
                    Say("form to form: Link kept hidden " + std::to_string(kept_hidden_frames_) +
                        " frames between the two forms");
                    kept_hidden_frames_ = 0;
                }
                if (!started_) {
                    // P4: its first ask is the kind's Appear, this same frame the Anchor hides Link (Begin below).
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
            NoteResult(guest, bsa);
        }
        s.form_bsa.store(bsa, std::memory_order_release);
        s.form_live.store(form != 0, std::memory_order_release);
        s.form_actor.store(form, std::memory_order_release);
        NaviForm(guest, main, form);  // owner8 form control P2 + N4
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
        // design-form-move P1 (1): the form's place (form_at_, read above) and rotation rows, for the Anchor to put
        // Link on both before this frame's ask; nothing is written to the form.
        std::optional<std::array<float, 9>> rows;
        if (form != 0) {
            std::array<float, 9> r{};
            if (guest.Read(form + CoopPuppet::addr::kActorRotation, r.data(), sizeof r)) {
                rows = r;
            }
            BodySpeed(now_ms);
            // design-forms-487 P0: the form's place and facing, and our Link's offset from it as the game's physics
            // left him (read above, before Begin puts him on the form), for the DRIFT lines.
            form_facing_ = rows ? ef::FacingDeg(*rows) : std::nullopt;
            DriftKeep(at_read ? std::optional<std::array<float, 2>>(std::array<float, 2>{
                                    link_at_[0] - form_at_[0], link_at_[2] - form_at_[2]})
                              : std::nullopt);
        }
        const bool keep_hidden = s.switching.load(std::memory_order_acquire);
        if (form != 0) {
            // design-fix-493-2 phase 1: the live lock = our Navi's LockingOn 1 (read by ShareNavi earlier this frame,
            // no session needed) AND the Navi manager's target id; never the cursor link (our own Link by default).
            const auto read = [&guest](std::uint64_t a, void* o, std::size_t n) { return guest.Read(a, o, n); };
            const std::uint32_t navi_id = CoopNaviState::NaviTarget(read, main, {}).navi_id;
            anchor_.SetLiveLock(CoopFormAnchor::LiveLock(CoopFairy::OwnLockingOn(), navi_id));
            // fix-493 R3.2 / R3.3: the same id for the ground window (enemies, P2 or nothing near alike), and the
            // pad side's answer for it.
            anchor_.SetNaviTarget(navi_id);
            anchor_.SetGroundPad({s.ground_neutral.load(std::memory_order_acquire),
                                  s.ground_close.load(std::memory_order_acquire),
                                  s.pad_reads.load(std::memory_order_acquire)});
        }
        anchor_.Begin(guest, main, link_, form, form_at_, rows, keep_hidden);
        PublishView(form);
        if (form == 0 && keep_hidden && anchor_.Hidden()) {
            ++kept_hidden_frames_;  // (form to form: Link kept hidden between, logged at the next form's first frame)
        } else if (form == 0 && kept_hidden_frames_ != 0) {
            Say("form to form: the switch ended with no new form after " + std::to_string(kept_hidden_frames_) +
                " frames (Link shown again)");
            kept_hidden_frames_ = 0;
        }
        lock_at_.reset();
        // design-form-damage D1: the form's own life (read only), its death, the heart gauge's pair, Link's lethal loss.
        if (key_ != 0) {
            ReadLife(guest, form, now_ms);
        }
        PublishGauge(now_ms);
        if (s.dead_loss.load()) {
            lethal_.Dead();
            s.loss_owed.store(true);   // (design-fix-496 F3: before dead_loss is cleared)
            s.dead_loss.store(false);
        }
        if (lethal_.Due(link_ != 0 && key_ == 0 && !anchor_.Hidden())) {
            GiveLethalLoss(guest, now_ms);
        }
        s.loss_owed.store(lethal_.Wanted());
        if (form != 0) {
            NoteBrain(guest);
            if (const auto id = anchor_.LockTarget()) {
                lock_at_ = LockPlace(guest, main, *id);
            }
        }
    }

    // Our lock-on target's place (design-forms-control-452 P3): the live lock's id (design-fix-493-2 phase 1: Navi
    // LockingOn 1 + her manager's target id, CoopFormAnchor::LiveLock; not the cursor link) found on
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
                Say("our lock-on as a form (live): target id " + Hex(id) +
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

    // design-form-damage D1 step 1 + 3 (ef::FormLife): the form's own life and max, read each frame through the Life
    // component's value entries ([life + 0x1c10] + 8, [life + 0x1c18] + 8: D19), never written. Its loss is the game's
    // own hit on the enemy (its reactions, its death); at 0 the death runs and FormLife says when it is over (the frame
    // then leaves with Leave::form_dead). `form` 0: the actor went (FormLife: present false).
    void ReadLife(CoopPuppet::Guest& guest, std::uint64_t form, std::uint64_t now_ms) {
        Shared& s = TheShared();
        std::uint64_t table = 0, life = 0, value = 0, max_value = 0;
        std::int32_t now = 0, max = 0;
        std::optional<std::int32_t> read, read_max;
        if (form != 0 && guest.Read(form + kActorComponents, &table, sizeof table) && table != 0 &&
            guest.Read(table + kComponentLife, &life, sizeof life) && life != 0 &&
            guest.Read(life + kLifeValue, &value, sizeof value) && value != 0 &&
            guest.Read(value + 8, &now, sizeof now)) {
            read = now;
            if (guest.Read(life + kLifeMax, &max_value, sizeof max_value) && max_value != 0 &&
                guest.Read(max_value + 8, &max, sizeof max)) {
                read_max = max;
            }
        }
        const std::optional<std::int32_t> verb = slot_ ? std::optional<std::int32_t>(slot_->verb) : std::nullopt;
        const auto out = life_.Step(read, read_max, form != 0 ? verb : std::nullopt, form != 0, now_ms);
        if (out.first) {
            Say("form life: " + std::string(kind_->enemy) + " " + std::to_string(*out.life) + "/max " +
                std::to_string(out.max) +
                (out.max_from_life ? " (the max word not read: the first life read stands for it, N8)"
                                   : read_max ? " (max word " + std::to_string(*read_max) + ", N8)" : std::string()));
        }
        if (out.lost) {
            // N5: who hit the form (the Life's incoming record's attacker, ResolveLifeAttacker), once per attacker.
            const std::uint64_t attacker = CoopHitReplay::ResolveLifeAttacker(
                life, [&guest](std::uint64_t a, void* o, std::size_t n) { return guest.Read(a, o, n); });
            std::string name = attacker != 0 ? ActorName(guest, attacker) : std::string("not named");
            if (attackers_noted_.size() < 16 && attackers_noted_.insert(name).second) {
                Say("form took a hit from " + name + ": " + std::to_string(out.lost_by) + ", life " +
                    std::to_string(out.before) + " -> " + std::to_string(*out.life));
            }
        }
        if (out.died_now) {
            Say("form died: life 0 (Die asked by the game: verb " + (verb ? std::to_string(*verb) : std::string("?")) +
                " now)");
        }
        if (out.died_now) died_ms_ = now_ms;
        if (out.done_now) {
            Say(std::string("form died: its death is over after ") +
                std::to_string(now_ms >= died_ms_ ? now_ms - died_ms_ : 0) + " ms (" + out.done_by + ")");
        }
        s.form_life_now.store(life_.Life().value_or(-1), std::memory_order_release);
        s.form_life_max.store(life_.Max(), std::memory_order_release);
        s.form_died.store(life_.Died(), std::memory_order_release);
        s.form_die_done.store(life_.Done(), std::memory_order_release);
    }

    static std::string ActorName(CoopPuppet::Guest& guest, std::uint64_t actor) {
        std::uint64_t at = 0;
        char text[48] = {};
        if (!guest.Read(actor + CoopPuppet::addr::kActorName, &at, sizeof at) || at == 0 ||
            !guest.Read(at, text, sizeof text - 1)) {
            return Hex(actor);
        }
        return std::string(text, strnlen(text, sizeof text - 1));
    }

    // design-form-damage D1 step 4 + design-fix-496 G2 (row 496): the heart gauge shows the form's pair while a form is
    // on (CoopLifeGauge::FormGauge: patch 0074's intake hook hands it to the game's own gauge code; the game's heart
    // gauge's own update takes it in and, at the end, Link's back; owner8: no hand write). Run-time switch: only once
    // this Hookshot's gauge intake hook has called the module (FormGauge::Hooked); without it (the Lichii emulator, an
    // older Hookshot) no pair, the HUD keeps Link's hearts as row 475's stop-gap did (no refill loop).
    void PublishGauge(std::uint64_t) {
        std::optional<CoopLifeGauge::FormPair> pair;
        auto& gauge = CoopLifeGauge::TheFormGauge();
        if (gauge.Hooked() && key_ != 0 && form_ != 0 && life_.Life() && life_.Max() > 0) {
            pair = CoopLifeGauge::FormPair{*life_.Life(), life_.Max()};
        }
        if (!gauge_said_ && gauge.Hooked()) {
            gauge_said_ = true;
            Say("form gauge: the game's heart gauge takes a form's hearts in (patch 0074): the row shows the form's");
        }
        if (gauge.Set(pair)) Say("form gauge: the form ended: Link's hearts back on the row");
    }
    bool gauge_said_ = false;

    // design-form-damage D1 step 3: the dead form's Link, shown again with his no-hit bit off, takes ONE lethal loss of
    // his whole life: in a session the object walk's HurtOurLink gives it as the game's own hit (down but not out's
    // guard downs him; alone the game's own death: a fairy saves him); with no walk (solo) his life word is written to
    // 0 and the gauge refresh asked, as the old hearts path's second door did (D21): the game's own death follows that
    // write as it did for a hit on the form before.
    void GiveLethalLoss(CoopPuppet::Guest& guest, std::uint64_t now_ms) {
        std::int32_t hearts = 0;
        if (link_life_at_ == 0 || !guest.Read(link_life_at_, &hearts, sizeof hearts)) {
            Say("form died: our Link's life not read: no lethal loss given");
            return;
        }
        if (hearts <= 0) {
            Say("form died: Link down (life already 0)");
            return;
        }
        if (CoopObjects::OurLinkActor()) {
            CoopObjects::HurtOurLink(hearts, link_at_, link_at_);
            Say("form died: Link down (life " + std::to_string(hearts) + " -> 0, by the game's hit: HurtOurLink)");
        } else {
            const std::int32_t zero = 0;
            guest.Write(link_life_at_, &zero, sizeof zero);
            CoopLifeGauge::TheRefresher().Want(now_ms);
            Say("form died: Link down (life " + std::to_string(hearts) + " -> 0, by the life word: no walk, solo)");
        }
    }

    // design-form-move P1 (6): the view hook's actors (ViewActors): the live form and our Link, else none.
    void PublishView(std::uint64_t form) {
        Shared& s = TheShared();
        s.view_link.store(form != 0 ? link_ : 0, std::memory_order_release);
        s.view_form.store(form, std::memory_order_release);
    }

    // design-form-actions-all P1 step 4 (N1): while an ability plays, slot 0's record result word (u32 at record +0x78,
    // the record [bsa + 0x1c0 + 8 * 0]: coop_boss_native.h kActionNoSlot's note; F7: 4 = not read this update, 2 / 3
    // = finished) each frame, and the first frame it is 2 or 3.
    void NoteResult(CoopPuppet::Guest& guest, std::uint64_t bsa) {
        if (!driver_.Playing()) {
            result_word_.reset();
            return;
        }
        std::uint64_t record = 0;
        std::uint32_t w = 0;
        if (!guest.Read(bsa + kBsaSlotRecords, &record, sizeof record) || record == 0 ||
            !guest.Read(record + kRecordResult, &w, sizeof w)) {
            result_word_.reset();
            return;
        }
        result_word_ = w;
        if ((w == 2 || w == 3) && !result_done_at_) {
            result_done_at_ = frame_no_;
        }
    }
    static std::string ResultText(std::optional<std::uint32_t> w) { return w ? std::to_string(*w) : "unread"; }
    static std::string VerbText(std::int32_t verb, std::string_view variant) {
        return std::to_string(verb) + (variant.empty() ? std::string() : ":" + std::string(variant));
    }

    // The body's ground speed for the "form loco" line and N9's STALLED check (log only, design-form-move P1 (7)):
    // its place change since the last frame at 60 game frames a second. A step over kStepJumpM is a placement (a
    // door, a void respawn), not a walk: no speed from it.
    // design-forms-487 P0: over the frame's real time step (now_ms since the last call, when 1..kStepMaxMs) instead of
    // a fixed 60 a second (the owner's 06:14 session ran about 47 calls a second: speeds read 1.28 x high);
    // speed_real_ says which (the loco and DRIFT lines print it). Reaches N9's STALLED check too (it only tests > 0).
    static constexpr float kStepJumpM = 1.0f;
    static constexpr std::uint64_t kStepMaxMs = 250;
    void BodySpeed(std::uint64_t now_ms) {
        body_speed_ = 0;
        const std::uint64_t dt = prev_body_ms_ && now_ms > *prev_body_ms_ ? now_ms - *prev_body_ms_ : 0;
        speed_real_ = dt >= 1 && dt <= kStepMaxMs;
        if (prev_body_at_) {
            const float dx = form_at_[0] - (*prev_body_at_)[0], dz = form_at_[2] - (*prev_body_at_)[2];
            const float step = std::sqrt(dx * dx + dz * dz);
            if (std::isfinite(step) && step <= kStepJumpM) {
                body_speed_ = speed_real_ ? step * 1000.0f / static_cast<float>(dt) : step * 60.0f;
            }
        }
        prev_body_at_ = form_at_;
        prev_body_ms_ = now_ms;
    }
    std::string SpeedClock() const { return speed_real_ ? " (real time)" : " (at 60 a second)"; }

    // The kinds' own speeds for the "form loco" line only (design-form-kinds-a R4 / section 2, design-form-kinds-b
    // section 2: MovementParam WalkSpeed / RunSpeed, m/s): what "body speed" should settle at. Never used to move.
    static std::string_view NativeSpeed(std::string_view actor) {
        static constexpr std::pair<std::string_view, std::string_view> kNative[] = {
            {"CoopForm_Stalchild", "1.3"},          {"CoopForm_Moblin", "1.4"},
            {"CoopForm_Stalfos", "6.7"},            {"CoopForm_Wolfos", "5.5/10.0"},
            {"CoopForm_Dinolfos", "4.0/7.0"},       {"CoopForm_IronKnuckle_Black", "1.0/3.8"},
            {"CoopForm_LikeLike", "0.5"},           {"CoopForm_TorchSlug", "0.6 or 2.0"},
            {"CoopForm_ReDead", "0.8"},             {"CoopForm_Gibdo", "0.8"},
            {"CoopForm_IronKnuckle_Silver", "1.0/3.8"}, {"CoopForm_IronKnuckle_White", "1.0/3.8"},
            {"CoopForm_Wolfos_White", "5.5/10.0"},  {"CoopForm_Dodongo", "1.5"},
            {"CoopForm_BabyDodongo", "3.0"},        {"CoopForm_Freezard", "6.0"},
            {"CoopForm_MiddleBoss_Lizalfos", "4.5/4.5"}, {"CoopForm_Tektite_Blue", "hop"},
            {"CoopForm_Tektite_Red", "hop"},        {"CoopForm_MiddleBoss_BigOcto", "circle"},
        };
        for (const auto& [a, n] : kNative) {
            if (a == actor) {
                return n;
            }
        }
        return "?";
    }

    // owner8 form control P1 (design-owner8-form-control-2 resolve items 1-2): the form's character controller: cct by the
    // getter's chain (CoopFormDrive::addr::kChain), its vtable and the two slots the drive calls, and its mover
    // [cct+0x28] (a POINTER step: the getter main+0x2aa9e40 reads [cct+0x28], then the float at +0x1d8; the old read of
    // cct+0x28+0x1d8 skipped it, so every "cmd 0.00" was the wrong address), with the wanted speed and direction. Read only.
    struct Controller {
        std::uint64_t cct = 0;
        std::uint64_t vtable = 0;
        std::uint64_t set_dir = 0;       // slot 0x50
        std::uint64_t set_velocity = 0;  // slot 0x78
        std::uint64_t mover = 0;
        std::optional<float> speed;                // mover+0x1d8, m/s
        std::optional<std::array<float, 3>> dir;  // mover+0x1c0
    };
    static Controller ReadController(CoopPuppet::Guest& guest, std::uint64_t actor) {
        Controller c;
        std::uint64_t at = actor;
        for (const std::uint64_t off : fd::addr::kChain) {
            std::uint64_t next = 0;
            if (at == 0 || !guest.Read(at + off, &next, sizeof next)) {
                return c;
            }
            at = next;
        }
        if (at == 0) {
            return c;
        }
        c.cct = at;
        if (guest.Read(at, &c.vtable, sizeof c.vtable) && c.vtable != 0) {
            if (!guest.Read(c.vtable + fd::addr::kSlotSetDir, &c.set_dir, sizeof c.set_dir)) {
                c.set_dir = 0;
            }
            if (!guest.Read(c.vtable + fd::addr::kSlotSetVelocity, &c.set_velocity, sizeof c.set_velocity)) {
                c.set_velocity = 0;
            }
        }
        if (guest.Read(at + fd::addr::kMover, &c.mover, sizeof c.mover) && c.mover != 0) {
            float v = 0;
            if (guest.Read(c.mover + fd::addr::kMoverSpeed, &v, sizeof v)) {
                c.speed = v;
            }
            std::array<float, 3> d{};
            if (guest.Read(c.mover + fd::addr::kMoverDir, d.data(), sizeof d)) {
                c.dir = d;
            }
        }
        return c;
    }
    // Design fact 17: the controller's COMMANDED forward speed (the "cmd" of the loco line). Log only.
    static std::optional<float> CommandedSpeed(CoopPuppet::Guest& guest, std::uint64_t actor) {
        return ReadController(guest, actor).speed;
    }

    // Design fact 20: slot 0's result word, record+0x24 of the slot's record [bsa + 0x1c0] (coop_boss_native.h, the
    // per-slot records), and when it is 4 the cached record+0x78. Log only ("4/x"); no rule is built on it.
    static std::string ResultWord(CoopPuppet::Guest& guest, std::uint64_t bsa) {
        std::uint64_t record = 0;
        std::int32_t r = 0;
        if (bsa == 0 || !guest.Read(bsa + 0x1c0, &record, sizeof record) || record == 0 ||
            !guest.Read(record + 0x24, &r, sizeof r)) {
            return "unread";
        }
        std::string out = std::to_string(r);
        std::int32_t cached = 0;
        if (r == 4 && guest.Read(record + 0x78, &cached, sizeof cached)) {
            out += "/" + std::to_string(cached);
        }
        return out;
    }

    static const char* EndName(ef::Driver::EndBy by) {
        switch (by) {
        case ef::Driver::EndBy::rest:
            return "rest clip";
        case ef::Driver::EndBy::result:
            return "result word";
        case ef::Driver::EndBy::count:
            return "count";
        case ef::Driver::EndBy::hit:
            return "hit";
        case ef::Driver::EndBy::clip:
            return "flag (the game's command finished)";  // design-forms-487 P1
        }
        return "?";
    }

    // owner8 form control P2 (design-owner8-form-control D1 section 3 P2): while our form is live, our Link's id and
    // the form's root (read this frame, form_at_) for the patch-0075 wrap (CoopNaviPos::EnterOwnForm): a Navi slot
    // holding our Link reads the form's root during her fly-to call. Cleared with no form (Link's own root again).
    // N4: one line in kNaviFollowEvery frames (at most kNaviFollowLines a form): Navi's root, Link's, the form's, and
    // the slot root the game held -> what it read in the wrap's calls since the last line.
    static constexpr std::uint32_t kNaviFollowEvery = 30;
    static constexpr int kNaviFollowLines = 8;
    void NaviForm(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t form) {
        std::uint32_t id = CoopNaviPos::kNoId;
        if (form == 0 || link_ == 0 || !guest.Read(link_ + CoopFormAnchor::addr::kActorId, &id, sizeof id) || id == CoopNaviPos::kNoId) {
            CoopNaviPos::TheOwnForm().Clear();
            return;
        }
        CoopNaviPos::TheOwnForm().Publish(id, form_at_);
        if (navi_seen_frames_++ % kNaviFollowEvery != 0 || navi_seen_lines_ >= kNaviFollowLines) return;
        ++navi_seen_lines_;
        const auto seen = CoopNaviPos::TheFollowSeen().Take();
        const auto v3 = [](const std::array<float, 3>& v) {
            return "(" + Fixed(v[0]) + " " + Fixed(v[1]) + " " + Fixed(v[2]) + ")";
        };
        const auto flat = [](const std::array<float, 3>& a, const std::array<float, 3>& b) {
            return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[2] - b[2]) * (a[2] - b[2]));
        };
        std::string navi = "unread";
        if (const std::uint64_t n = CoopFairy::FindActor(guest, main, "Npc_Navi"); n != 0) {
            if (std::array<float, 3> at{}; guest.Read(n + kActorPosition, at.data(), sizeof at)) {
                navi = v3(at) + " (flat " + Fixed(flat(at, form_at_)) + " m from the form, " +
                       Fixed(flat(at, link_at_)) + " m from Link)";
            }
        }
        Say("navi follow: f " + std::to_string(navi_seen_frames_ - 1) + ": navi " + navi + ", link " + v3(link_at_) +
            ", form " + v3(form_at_) + ", Link " + Fixed(flat(link_at_, form_at_)) + " m off; wrap " +
            (seen.calls == 0 ? std::string("no own-form call (no slot of hers held our Link)")
                             : std::to_string(seen.calls) + " calls, slot root " + v3(seen.slot_root) + " -> " +
                                   v3(seen.put)));
    }

    // owner8 form control N6 (D1 section 2): while the right stick is held in a form, the view's yaw change per
    // frame, every kLookEvery frames (at most kLookLines a form), with the body's speed: "sluggish at rest" = the
    // camera itself, "only while moving" = the turn loop. Read only.
    static constexpr std::uint32_t kLookEvery = 15;
    static constexpr int kLookLines = 8;
    static constexpr float kLookHeld = 0.5f;
    void LookLine(float look, float move) {
        const auto yaw = CoopFormCamera::LatestViewYaw();
        const auto prev = std::exchange(look_prev_yaw_, yaw);
        if (look < kLookHeld) {
            look_frames_ = 0;
            return;
        }
        if (look_frames_++ % kLookEvery != 0 || look_lines_ >= kLookLines || !yaw || !prev) return;
        ++look_lines_;
        Say("form camera: yaw rate " + Fixed(fd::AngleDeg(*prev, *yaw)) + " deg/frame, right stick " + Fixed(look) +
            ", left stick " + Fixed(move) + ", body " + Fixed(body_speed_) + " m/s (frame " +
            std::to_string(look_frames_ - 1) + " of the hold)");
    }

    static std::string Fixed(float v) {
        char text[24];
        std::snprintf(text, sizeof text, "%.2f", static_cast<double>(v));
        return text;
    }

    // design-form-actions-all P3 (appendix A3): the form's Target component slot `n`, read as row 361 reads it
    // (CoopBrainState::Table::TargetPosAt: [[actor + 0x270] + 0x418] + 0x28 + n x 0x130; place +0xe0, flags +0x120,
    // bit 0x2 = it holds a place). The NEEDS TARGET modules read slot 0 (kAimSlot).
    struct TargetSlot {
        bool read = false;            // the component and the slot's flags were read
        std::uint64_t place_at = 0;   // the slot's place address
        std::uint32_t flags = 0;
        std::array<float, 3> place{};
        bool HoldsPlace() const { return read && (flags & CoopBrainState::addr::kTargetHasPos) != 0; }
    };
    // EnemyCommon.common.CalcAngledPosBehindTarget (Wolfos / Lizalfos / Dinolfos / Stalfos Jump, Jump:ToBehind,
    // Jump:Bend) and Enemy_MiddleBoss_BigOcto.action.warp read QueryTargetGetTargetInfoActor with TargetSlot 0 (the AI
    // files' immediate parameter, puppet_pack ainb.int_params(data, "TargetSlot") on the romfs; Moblin RushAttack: 1, 0, 0).
    static constexpr std::uint32_t kAimSlot = 0;
    static constexpr std::uint32_t kSlotsLogged = 4;  // (step 1's line: slots 0-3)
    static TargetSlot ReadTargetSlot(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint32_t n) {
        namespace ba = CoopBrainState::addr;
        TargetSlot t;
        std::uint64_t components = 0;
        std::uint64_t target = 0;
        if (actor == 0 || n >= ba::kTargetSlotCount ||
            !guest.Read(actor + kActorComponents, &components, sizeof components) || components == 0 ||
            components == ~std::uint64_t{0} || !guest.Read(components + ba::kComponentTarget, &target, sizeof target) ||
            target == 0 || target == ~std::uint64_t{0}) {
            return t;
        }
        const std::uint64_t slot = target + ba::kTargetSlots + n * ba::kTargetSlotSize;
        if (!guest.Read(slot + ba::kTargetSlotFlags, &t.flags, sizeof t.flags)) {
            return t;
        }
        t.read = true;
        t.place_at = slot + ba::kTargetSlotPos;
        if (!guest.Read(t.place_at, t.place.data(), sizeof t.place)) {
            t.place = {};
        }
        return t;
    }
    static std::string SlotText(const TargetSlot& t) {
        if (!t.read) {
            return "unread";
        }
        char flags[16];
        std::snprintf(flags, sizeof flags, "%#x", t.flags);
        return std::string("flags ") + flags +
               (t.HoldsPlace() ? " place (" + Fixed(t.place[0]) + ", " + Fixed(t.place[1]) + ", " + Fixed(t.place[2]) + ")"
                               : std::string(" no place"));
    }
    // Step 1 (read-only): the form's Target slots 0-3 at the first ask of each move of this form (N2's data).
    void NoteSlots(CoopPuppet::Guest& guest, std::int32_t verb, std::string_view variant) {
        const std::string what = VerbText(verb, variant);
        if (slots_noted_.size() >= 24 || !slots_noted_.insert(what).second) {
            return;
        }
        std::string line = "form target slots at verb " + what + ":";
        for (std::uint32_t n = 0; n < kSlotsLogged; ++n) {
            line += " s" + std::to_string(n) + " " + SlotText(ReadTargetSlot(guest, form_, n)) + (n + 1 < kSlotsLogged ? ";" : "");
        }
        Say(line);
    }
    // Step 2 (runtime gate, row 361's own rule): write `place` into slot kAimSlot ONLY when it already holds a place;
    // a slot is never turned on by us (no flag written, no actor). True: the place is in.
    // Row 4: the other players' bodies on our game, their places. Heroes vs Villains on: only the other side's
    // (CoopHvSide::AimAt), each player's drawn body (Director::LivePvpAimActor, else LiveSeenActor). Off: every
    // other player's puppet (CoopPuppet_*, CoopNative_*).
    static constexpr float kFoeReachM = 8.0f;  // (ef::Driver's kRushAheadM: the charge's own length)
    static constexpr std::uint64_t kFoeEveryFrames = 10;
    struct Bodies {
        std::vector<std::array<float, 3>> at;
        std::vector<std::uint64_t> actor;  // (the same order as `at`)
        void Add(std::uint64_t a, const std::array<float, 3>& p) {
            at.push_back(p);
            actor.push_back(a);
        }
    };
    static Bodies OtherBodies(CoopPuppet::Guest& guest, std::uint64_t main) {
        Bodies out;
        const coop::protocol::HvSettings hv = CoopHvMode::InForce();
        if (hv.on) {
            const coop::protocol::HvSide mine = CoopHvSideGame::MySide();
            const auto& director = CoopPuppet::TheDirector();
            for (std::uint8_t n = 1; n <= coop::protocol::kMaxPlayers; ++n) {
                if (!CoopHvSide::AimAt(hv, mine, CoopHvSideGame::SideOf(n))) continue;
                std::uint64_t a = director.LivePvpAimActor(n);
                if (a == 0) a = director.LiveSeenActor(n);
                std::array<float, 3> at{};
                if (a != 0 && CoopFairy::ActorPresent(guest, a) &&
                    guest.Read(a + CoopPuppet::addr::kActorPosition, at.data(), sizeof at)) {
                    out.Add(a, at);
                }
            }
            return out;
        }
        CoopFairy::WalkActors(guest, main, [&](std::uint64_t a) {
            std::uint64_t text = 0;
            std::array<char, 12> name{};
            if (CoopFairy::ActorPresent(guest, a) && guest.Read(a + CoopFairy::addr::kActorName, &text, sizeof text) &&
                text != 0 && guest.Read(text, name.data(), 11)) {
                const std::string_view n(name.data());
                std::array<float, 3> at{};
                if ((n.starts_with("CoopPuppet_") || n.starts_with("CoopNative_")) &&
                    guest.Read(a + CoopPuppet::addr::kActorPosition, at.data(), sizeof at)) {
                    out.Add(a, at);
                }
            }
            return out.at.size() >= 64;
        });
        return out;
    }

    // Row 4 (NEXT2-32): after the charge (verb 116) is taken with no lock-on, the form's Target slots 0 and 1 (the
    // Moblin's RushAttack reads slot 1) hold the nearest player's body, as the A side's Foe copy holds A's Link
    // (CoopFormCopies Aim): its place, affiliation Player, kind actor, and the slot's ActorLink set by the game's own
    // Set (it keeps the actor's ref count). One call per slot that names another actor.
    std::optional<CoopPuppet::Call> AimNext(CoopPuppet::Guest& guest, std::uint64_t main) {
        namespace fc = CoopFormCopies;
        if (!aim_due_ || form_ == 0 || aim_actor_ == 0 || !CoopFairy::ActorPresent(guest, aim_actor_)) {
            aim_due_ = false;
            return std::nullopt;
        }
        std::uint32_t actor_id = CoopPvpNative::kNoLockId;
        std::uint64_t table = 0, component = 0;
        std::array<float, 3> aim_at{};
        if (!guest.Read(aim_actor_ + CoopPvpNative::kActorId, &actor_id, sizeof actor_id) ||
            actor_id == CoopPvpNative::kNoLockId || (aim_id_ != CoopPvpNative::kNoLockId && actor_id != aim_id_)) {
            aim_actor_ = 0;  // (gone, or its address now holds another actor)
            aim_due_ = false;
            return std::nullopt;
        }
        aim_id_ = actor_id;
        if (!guest.Read(aim_actor_ + CoopPuppet::addr::kActorPosition, aim_at.data(), sizeof aim_at) ||
            !guest.Read(form_ + kActorComponents, &table, sizeof table) ||
            table == 0 || table == ~std::uint64_t{0} ||
            !guest.Read(table + CoopBrainState::addr::kComponentTarget, &component, sizeof component)) {
            aim_due_ = false;
            return std::nullopt;
        }
        while (aim_next_ < fc::aim::kAimSlots.size()) {
            const std::uint32_t n = fc::aim::kAimSlots[aim_next_++];
            const auto slot = fc::AimSlotAt(component, n);
            if (!slot) {
                if (aim_said_ < 8) {
                    ++aim_said_;
                    Say("form aim: no Target component: the charge has no target");
                }
                break;
            }
            std::uint32_t id = 0, flags = 0;
            std::uint8_t kind = 0;
            if (!guest.Read(slot->actor_id, &id, sizeof id) || !guest.Read(slot->kind, &kind, sizeof kind) ||
                !guest.Read(slot->flags, &flags, sizeof flags)) {
                continue;
            }
            const std::uint8_t player = fc::aim::kPlayer, actor_kind = fc::aim::kActorKind;
            flags |= fc::aim::kHasPlace;
            guest.Write(slot->place, aim_at.data(), sizeof aim_at);
            guest.Write(slot->affiliation, &player, sizeof player);
            guest.Write(slot->flags, &flags, sizeof flags);
            guest.Write(slot->kind, &actor_kind, sizeof actor_kind);
            if (!fc::AimLinkStale(id, kind, actor_id)) {
                continue;
            }
            if (aim_said_ < 8) {
                ++aim_said_;
                Say("form aim: the charge targets the nearest player's body (Target slot " + std::to_string(n) +
                    ", it held id " + std::to_string(id) + ")");
            }
            CoopPuppet::Call c;
            c.function = main + CoopPvpNative::kActorLinkSet;
            c.x[0] = slot->link;
            c.x[1] = aim_actor_;
            c.x[2] = 0;
            pending_ = Pending::aim;
            return c;
        }
        aim_due_ = false;
        return std::nullopt;
    }

    bool PutAimPlace(CoopPuppet::Guest& guest, const TargetSlot& t, const std::array<float, 3>& place) {
        return t.HoldsPlace() && guest.Write(t.place_at, place.data(), sizeof place);
    }

    std::optional<CoopPuppet::Call> Move(CoopPuppet::Guest& guest, std::uint64_t main) {
        Shared& s = TheShared();
        ef::Pad p;
        // design-form-move P1: the player's stick steers the body (its length picks Walk / Run / Wait, its direction
        // turned by the camera's yaw gives the place); the buttons ask its abilities; Link's place and facing (he is
        // carried on the body with its rows) aim them.
        p.link_at = link_at_;
        p.facing_yaw = link_facing_;
        p.lock_at = lock_at_;
        p.body_at = form_at_;
        // owner8 form control P1 (review rule B1): the BODY's own facing (its rows), radians, the head turns from it.
        p.body_facing_yaw = form_facing_ ? std::optional<float>(*form_facing_ * kRadPerDeg) : std::nullopt;
        drive_out_ = {};  // (a dying form, or no Step this frame: no controller call)
        float sx = 0, sy = 0, look = 0;
        bool strip_open = false;
        {
            std::lock_guard lock(s.pad_mutex);
            // The presses go to the Driver every frame: one made while a move plays is kept there for its end.
            p.attack = std::exchange(s.attack, false);
            p.attack2 = std::exchange(s.attack2, false);
            p.special = std::exchange(s.special, false);
            p.sink = std::exchange(s.sink, false);
            p.evade = std::exchange(s.evade, false);
            p.pose = std::exchange(s.pose, false);
            p.dir = std::exchange(s.dir, ef::Dir::none);
            p.stick = s.move_stick;
            sx = s.move_x;
            sy = s.move_y;
            look = s.look_stick;
            strip_open = s.strip_open;
        }
        // Row 4: with no lock-on, the moves aim at the nearest other player in reach (ef::NearestFoe), found again on a
        // press and every kFoeEveryFrames (a press the Driver keeps for a move's end is asked on a later frame).
        if (lock_at_ || form_ == 0) {
            foe_at_.reset();
            foe_actor_ = 0;
            aim_actor_ = 0;  // (a lock-on or no form: the charge's carry-on asks no longer aim at the body)
        } else if (p.attack || p.attack2 || p.special || frames_ % kFoeEveryFrames == 0) {
            const auto was = foe_at_;
            const Bodies bodies = OtherBodies(guest, main);
            const auto i = ef::NearestFoeIndex(form_at_, bodies.at, kFoeReachM);
            foe_at_ = i ? std::optional<std::array<float, 3>>(bodies.at[*i]) : std::nullopt;
            foe_actor_ = i ? bodies.actor[*i] : 0;
            if (foe_at_.has_value() != was.has_value() && foe_noted_ < 8) {
                ++foe_noted_;
                Say(foe_at_ ? "form aim: no lock-on, moves aim at the nearest player (" + Fixed((*foe_at_)[0]) + ", " +
                                  Fixed((*foe_at_)[1]) + ", " + Fixed((*foe_at_)[2]) + ")"
                            : std::string("form aim: no player in reach, moves go ahead"));
            }
        }
        p.foe_at = foe_at_;
        LookLine(look, p.stick);  // owner8 form control N6
        if (!ef::FormMayMove(life_)) {
            // design-form-damage D1 (G1): the form is dying: nothing asked, the presses above and any PvP flinch dropped.
            s.hit.store(false, std::memory_order_release);
            if (!dying_noted_) {
                dying_noted_ = true;
                Say("form died: no move asked of it from now on (its own death plays)");
            }
            return std::nullopt;
        }
        // M3 (design-form-move P1 (3)): the strip, a menu over play, an event / cutscene: the stick is not ours. A
        // nut's stun holding our form (design-pvp-nut-stun phase 2, CoopPvpStunGame::FormHeld) is one more such state:
        // one Wait, no walk/run/hop asked until it ends (fable-gate-0140c-3 S3; OnPad also zeroes the stick then).
        p.no_input = strip_open || g_menu.load(std::memory_order_acquire) || g_event.load(std::memory_order_acquire) ||
                     CoopPvpStunGame::FormHeld();
        const auto camera = CoopCamera::Latest();
        p.stick_yaw = ef::MoveYaw(CoopFormCamera::LatestViewYaw(),
                                  camera ? std::optional<std::array<float, 16>>(camera->clip_from_world) : std::nullopt,
                                  sx, sy);
        // design-form-move P1 (5): the form's own animation (its AS controller's slot-0 command and frame).
        // design-forms-0433 F1 (2), round 2: read every frame. A command is learned as one of the form's rest clips
        // only after kRestLearnFrames frames in a row as slot 0's command while the action slot holds Wait or the
        // kind's walk / run (no world verb), no move plays and no move ended in the last kRestLearnFrames frames; an
        // empty or unread command is neither rest nor non-rest (that frame is skipped). No name is typed in.
        const auto command = form_ != 0 ? CoopPuppet::Director::PlayingCommand(guest, form_) : std::nullopt;
        const bool named = command && !command->empty();
        const bool rest_now =
            named && std::find(rest_cmds_.begin(), rest_cmds_.end(), *command) != rest_cmds_.end();
        if (!driver_.Playing()) {
            move_frames_ = 0;  // (design-forms-487 P1 (6): the move's frame for the "finished read" line)
        }
        if (driver_.Playing()) {
            rest_run_ = 0;
            p.anim_command = command;
            p.anim_frame = CoopPuppet::Director::PlayingFrame(guest, form_);
            p.anim_rest = rest_now;
            p.result_done = result_word_ && (*result_word_ == 2 || *result_word_ == 3);  // F1 (4)
            p.result_word = result_word_;  // design-forms-487 B2: a word other than 4 shows the move is stepped
            // design-forms-487 P1 (2): the game's own "current command finished" (main+0x815660's read, slot 0).
            const auto fin = CoopPuppet::Director::PlayingFinished(guest, main, form_);
            p.anim_done = fin.finished;
            // P1 (6): once per kind and command (at most kFinishedNotes a form), at the move's frame kAnimMinFrames.
            if (++move_frames_ == ef::Driver::kAnimMinFrames && named && finished_noted_.size() < kFinishedNotes &&
                std::find(finished_noted_.begin(), finished_noted_.end(), *command) == finished_noted_.end()) {
                finished_noted_.push_back(*command);
                Say("form anim: finished read: kind " + std::string(kind_->actor) + ", command " + *command +
                    (fin.player ? ", sel " + std::to_string(fin.sel) + ", node default " +
                                      (fin.node_default ? "yes" : "no") + ", cur same " + (fin.cur_same ? "yes" : "no") +
                                      ", flag " + (fin.flag ? std::to_string(*fin.flag) : std::string("unread"))
                                : std::string(", slot player unread")) +
                    ", finished " + (fin.finished ? (*fin.finished ? "yes" : "no") : "unread"));
            }
        } else if (named && slot_ && !slot_->world && driver_.SlotVariant().empty() &&
                   (slot_->verb == ef::verb::kWait ||
                    ((slot_->verb == kind_->walk || (kind_->run != 0 && slot_->verb == kind_->run)) &&
                     body_speed_ > Drift::kSpeed)) &&
                   (!move_end_at_ || frame_no_ - *move_end_at_ >= kRestLearnFrames)) {
            // design-owner5c-u8 (4): only under a plain slot ask (Walk:Paralysis holds the walk verb: its Shout is no
            // rest), and a walk / run frame only while the body moves (the walk's turn-in-place is no rest either).
            if (*command != rest_candidate_) {
                rest_candidate_ = *command;
                rest_run_ = 0;
            }
            if (++rest_run_ == kRestLearnFrames && !rest_now && rest_cmds_.size() < 16) {
                rest_cmds_.push_back(*command);
                Say("form anim: rest clip " + *command + " (kind " + std::string(kind_->actor) + ", slot verb " +
                    std::to_string(slot_->verb) + ", " + std::to_string(kRestLearnFrames) + " frames)");
            }
        } else if (named || !command) {
            rest_run_ = 0;  // (an empty name is skipped: it neither breaks nor adds to the run)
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
        // design-form-actions-all P3 step 3: a NEEDS TARGET special may be asked only while ZL holds a target and slot 0
        // can take its place (Driver::Aimed); else the press does nothing and says why, once per press.
        const TargetSlot aim = lock_at_ ? ReadTargetSlot(guest, form_, kAimSlot) : TargetSlot{};
        p.target_slot = aim.HoldsPlace();
        if (p.special && kind_->special.needs_target && !ef::Driver::Aimed(p)) {
            Say("form target: no slot (kind " + std::string(kind_->actor) + " verb " +
                VerbText(kind_->special.verb, kind_->special.variant) + " slot " + std::to_string(kAimSlot) + " " +
                (lock_at_ ? SlotText(aim) : std::string("no lock-on target")) + "): the press does nothing");
        }
        const bool pressed = p.attack || p.attack2 || p.special;
        const auto move = driver_.Step(p, frame_no_, slot_);
        // Heroes vs Villains row 4 (hv-night): a possession's B/Y/X/ZR press left the form in Wait; what the press met.
        if (pressed && hv_press_noted_ < 8 && s.villain.load(std::memory_order_acquire)) {
            ++hv_press_noted_;
            LOG_INFO(Core, "coop: hv: {}", std::string("possession press (") + (p.attack ? "B/Y" : p.attack2 ? "X" : "ZR") +
                          ") kind " + std::string(kind_->actor) + ": " +
                          (move ? "verb " + std::to_string(move->verb) + " asked" : std::string("nothing asked")) +
                          (driver_.Playing() ? ", a move plays" : "") + (p.no_input ? ", no input" : "") +
                          (strip_open ? " (strip open)" : "") +
                          (slot_ ? ", slot verb " + std::to_string(slot_->verb) + (slot_->world ? " (world)" : "")
                                 : std::string(", slot unread")) +
                          // NEXT2-15 row 4: how far the move's place is from the body (a rush stops at its place).
                          (move && move->place && p.body_at
                               ? ", place " + Fixed(std::hypot((*move->place)[0] - (*p.body_at)[0],
                                                               (*move->place)[2] - (*p.body_at)[2])) +
                                     " m off" + (p.facing_yaw ? "" : " (no facing)") + (p.lock_at ? " (lock-on)" : "")
                               : std::string(", no place")));
            // R4 row 4 (2026-12-09): the game's answer to that ask and how the move ended, whatever the other notes'
            // counts (the trace ended at the press line: "form move ... asked and taken" stops after 12 asks).
            hv_press_verb_ = move ? std::optional<std::int32_t>(move->verb) : std::nullopt;
        }
        drive_out_ = driver_.Drive();  // owner8 form control P1: called after this frame's ask (DriveNext)
        // design-forms-487 P1 step 8: each change of slot 0's command during a move (at most kClipNotesMove a move,
        // kClipNotesForm a form).
        if (const auto change = driver_.TakeClipChange()) {
            if (clip_move_noted_ < kClipNotesMove && clip_noted_ < kClipNotesForm) {
                ++clip_move_noted_;
                ++clip_noted_;
                Say("form anim: verb " + VerbText(asked_verb_, asked_variant_) + " clip " + change->from + " -> " +
                    change->to + " at frame " + std::to_string(change->frame));
            }
        }
        if (const auto ended = driver_.TakeEnded()) {
            clip_move_noted_ = 0;
            move_frames_ = 0;
            // design-forms-487 P1 (6) + step 8: the game's finished flag and the move's clips, on the end line.
            std::string clips;
            for (const auto& c : ended->clips) {
                clips += (clips.empty() ? "" : ", ") + c;
            }
            const std::string flag =
                "; clip done " +
                (ended->clip_done ? std::string(*ended->clip_done ? "yes" : "no") : std::string("unread")) +
                (ended->first_not_done ? ", first not-done at frame " + std::to_string(*ended->first_not_done)
                                       : std::string(", never not-done")) +
                "; clips: " + (clips.empty() ? std::string("none read") : clips) + "; asks " +
                std::to_string(ended->asks) + (ended->carry_refused ? " (a carry-on was refused)" : "") +
                // design-owner5c-u8 (8): which bound held at its end.
                "; bound " + (ended->held_bound ? "4x" : "1x") + " (flag now " +
                (ended->clip_done ? std::string(*ended->clip_done ? "true" : "false") : std::string("unread")) +
                "), stepped " + (ended->stepped ? "yes" : "no");
            if (hv_press_end_due_ && ended->verb != ef::verb::kInterruptSmallHit) {
                hv_press_end_due_ = false;
                LOG_INFO(Core, "coop: hv: {}",
                         "possession move ended: verb " + std::to_string(ended->verb) + " after " +
                             std::to_string(ended->frames) + " frames by " + EndName(ended->by) +
                             (ended->seen ? "" : ", never seen in the slot") + ", command " +
                             ended->command.value_or(std::string("none")) + ", slot verb now " +
                             (slot_ ? std::to_string(slot_->verb) : std::string("unread")) + ", result word " +
                             ResultText(result_word_) + flag);
            }
            move_end_at_ = frame_no_;  // (F1 (2): no rest clip learned within kRestLearnFrames of a move's end)
            // An ability's end (design-form-move P1 (5), N2's check: its animation; else the kind's count, a row), with
            // the slot record's result word (design-form-actions-all F7 / N1: +0x78, 2 or 3 = finished, read each frame).
            const std::string word = "; result word " + ResultText(result_word_) +
                                     (result_done_at_ ? ", first 2/3 at frame " + std::to_string(*result_done_at_)
                                                      : std::string());
            result_done_at_.reset();
            if (ended->unread) {
                Say(std::string("form anim: UNREAD kind ") + std::string(kind_->actor) + ": verb " +
                    VerbText(ended->verb, ended->variant) + " ended by its kind's count (" +
                    std::to_string(ended->frames) + " frames)" + word + flag);
            } else if (anim_noted_ < 24) {
                ++anim_noted_;
                Say("form anim: verb " + VerbText(ended->verb, ended->variant) + " command " +
                    ended->command.value_or(std::string("none (rest clips only)")) + ", " +
                    std::to_string(ended->frames) + " frames, ended by " + EndName(ended->by) + ", slot frame " +
                    (ended->frame ? Fixed(*ended->frame) : std::string("unread")) + (ended->seen ? "" : ", never seen in the slot") +
                    "; result " + ResultWord(guest, bsa_) + word + flag + "; next " +
                    (move ? std::to_string(move->verb) : std::string("none")));
            }
            if (!move && slot_ && slot_->verb == ef::verb::kWait && sent_.Take(ef::verb::kWait, true)) {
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
        NoteLoco(guest, p, move);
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
        a.changed = true;  // (what the copies get: each sent verb starts on their side)
        bn::Request r = bn::RequestFromAction(a, kNoNode);
        // design-form-actions-all P1 step 3: a variation is the request's plug (F2, F3), the name's slot in our block;
        // the same two writes RequestFromAction(a, OwnAsk{.plug, .has_plug = true, .named = true}) makes.
        if (!move->variant.empty()) {
            const auto plug = names_ok_ ? VariantPlug(block_, move->variant) : std::nullopt;
            if (!plug) {
                driver_.Refused();  // (no name to point at: never asked as the plain command instead)
                return std::nullopt;
            }
            PutPlug(r, plug);
        }
        if (driver_.AskedButton()) {
            // design-form-actions-all P3 steps 1-2: the slots logged at a move's first ask; the move's place (the lock-on
            // target's, else ahead) put into slot 0 when it already holds one. A NEEDS TARGET ask whose write did not
            // land is dropped (momentary: the button stays live), never asked blind.
            NoteSlots(guest, a.verb, move->variant);
            // Row 4 (NEXT2-32): the charge with no lock-on runs at the nearest player's body: its Target slots get
            // that body (AimNext, after the ask is taken). With a place only it plays Find -> Run on the spot.
            aim_actor_ = a.verb == ef::verb::kRushAttack && !lock_at_ && foe_at_ ? foe_actor_ : 0;
            aim_id_ = CoopPvpNative::kNoLockId;  // (read at its first AimNext; later ones need the same actor)
            const TargetSlot now = ReadTargetSlot(guest, form_, kAimSlot);
            const bool put = move->place && PutAimPlace(guest, now, *move->place);
            if (driver_.AskedNeedsTarget() && (!put || !lock_at_)) {
                Say("form target: no slot (kind " + std::string(kind_->actor) + " verb " +
                    VerbText(a.verb, move->variant) + " slot " + std::to_string(kAimSlot) + " " + SlotText(now) +
                    "): the press does nothing");
                driver_.Refused(false);
                return std::nullopt;
            }
            if (driver_.AskedNeedsTarget() && aim_noted_++ < 12) {
                Say("form target: slot " + std::to_string(kAimSlot) + " <- lock-on place (" + Fixed((*move->place)[0]) +
                    ", " + Fixed((*move->place)[1]) + ", " + Fixed((*move->place)[2]) + ") for verb " +
                    VerbText(a.verb, move->variant));
            }
        }
        if (!guest.Write(block_, r.data(), r.size())) {
            driver_.Answer(false, frame_no_);
            return std::nullopt;
        }
        CoopPuppet::Call c;
        c.function = main + bn::addr::kRequestActionVerb;
        c.x[0] = bsa_;
        c.x[1] = block_;
        // design-form-move P1 (4), fact 2: a locomotion ask is "changed" 0 as the game's own AI asks (a repeat only
        // stores the new place; another verb starts by itself, fact 4); abilities and hops stay "changed" 1.
        c.x[2] = move->changed ? 1 : 0;
        pending_ = Pending::move;
        asked_verb_ = a.verb;
        asked_loco_ = driver_.AskedLocomotion();
        asked_carry_ = driver_.AskedCarryOn();
        asked_variant_ = move->variant;
        asked_slot_ = driver_.AskedButton();
        asked_ = a;
        return c;
    }

    // design-form-move P1 (7): "form loco: stick L yaw Y -> verb V, slot verb S, AS command C, body speed X m/s,
    // native N, cmd C, result R" the first 8 frames a form the stick is held, then every 300th; N9's STALLED line.
    // owner8 form control P1 (design-owner8-form-control-2 section 2): this frame's controller call, after the frame's
    // ask: held -> slot 0x50 with the head direction (no speed: the kind's own Walk / Run keeps setting it); at rest on
    // a rest verb -> slot 0x78 with (0, 0, 0) = wanted speed 0, every rest frame. Only on the proven class
    // (CoopFormDrive::CallOk); else no call, one line a form, and today's ask alone. The F1-F3 lines read the controller
    // BEFORE our call. One call a frame at most: the caller's queue grows by one (anchor, malloc once, move, drive).
    std::optional<CoopPuppet::Call> DriveNext(CoopPuppet::Guest& guest, std::uint64_t main) {
        if (frame_.drive_done || form_ == 0 || block_ == 0) {
            return std::nullopt;
        }
        frame_.drive_done = true;
        const fd::Out want = std::exchange(drive_out_, fd::Out{});
        if (form_ != drive_form_) {
            drive_form_ = form_;
            walk_probe_.Reset();
            rest_probe_.Reset();
            drive_prev_at_.reset();
            drive_class_noted_ = drive_refused_noted_ = false;
            stop_failed_noted_ = 0;
            rest_frames_.reset();
        }
        const Controller ctl = ReadController(guest, form_);
        DriveLines(main, ctl, want);
        if (want.want == fd::Want::none) {
            return std::nullopt;
        }
        const std::uint64_t function = want.want == fd::Want::head ? ctl.set_dir : ctl.set_velocity;
        if (ctl.cct == 0 || !fd::CallOk(main, ctl.vtable, function, want.want)) {
            if (!drive_refused_noted_) {
                drive_refused_noted_ = true;
                Say("form drive: no call (kind " + std::string(kind_->actor) + ", controller " +
                    (ctl.cct == 0 ? std::string("unread") : "vtable " + MainRel(main, ctl.vtable) + ", slot " +
                         (want.want == fd::Want::head ? "0x50 " : "0x78 ") + MainRel(main, function)) +
                    "): not the proven class, today's ask alone");
            }
            return std::nullopt;
        }
        const std::array<float, 4> v{want.dir[0], want.dir[1], want.dir[2], 0.0f};
        if (!guest.Write(block_ + kDriveVecAt, v.data(), sizeof v)) {
            return std::nullopt;
        }
        CoopPuppet::Call c;
        c.function = function;
        c.x[0] = ctl.cct;
        c.x[1] = block_ + kDriveVecAt;
        pending_ = Pending::drive;
        drive_called_last_ = want;
        return c;
    }

    static std::string MainRel(std::uint64_t main, std::uint64_t at) {
        if (at == 0) {
            return "unread";
        }
        return at >= main ? "main+" + Hex(at - main) : Hex(at);
    }

    // F1 (once a form: the class in the running game), F2 (walk start frames 0/3/6/12/30: what drives the kind, does
    // the facing follow the mover, does our direction stay), F3 (rest frames 0/3/6/12/60: the value Wait left, does the
    // body stop; STOP FAILED at rest frame 60 = the push is outside the mover). At most 8 lines a probe a form.
    void DriveLines(std::uint64_t main, const Controller& ctl, const fd::Out& want) {
        if (!drive_class_noted_ && ctl.cct != 0) {
            drive_class_noted_ = true;
            Say("form drive: kind " + std::string(kind_->actor) + " cct vtable " + MainRel(main, ctl.vtable) +
                ", slot50 " + MainRel(main, ctl.set_dir) + ", slot78 " + MainRel(main, ctl.set_velocity) +
                (fd::CallOk(main, ctl.vtable, ctl.set_dir, fd::Want::head) &&
                         fd::CallOk(main, ctl.vtable, ctl.set_velocity, fd::Want::stop)
                     ? " (the proven class: head and stop called)"
                     : " (NOT the proven class: no call)"));
        }
        std::optional<float> heading;
        if (drive_prev_at_) {
            heading = ef::BearingDeg(form_at_[0] - (*drive_prev_at_)[0], form_at_[2] - (*drive_prev_at_)[2]);
        }
        drive_prev_at_ = form_at_;
        const std::optional<float> dir_yaw = ctl.dir ? ef::BearingDeg((*ctl.dir)[0], (*ctl.dir)[2]) : std::nullopt;
        const std::optional<fd::Out> last = drive_called_last_;
        drive_called_last_.reset();
        const bool walking = want.want == fd::Want::head;
        const bool resting = want.want == fd::Want::stop;
        if (const auto n = walk_probe_.Step(walking)) {
            std::string kept = "first";
            if (last && last->want == fd::Want::head) {
                kept = dir_yaw && fd::AngleDeg(std::atan2(last->dir[0], last->dir[2]), *dir_yaw * kRadPerDeg) < 1.0f
                           ? "yes"
                           : "no";
            }
            Say("form drive: move f " + std::to_string(*n) + ": wanted " + (ctl.speed ? Fixed(*ctl.speed) : "unread") +
                " m/s, dir yaw " + Deg(dir_yaw) + ", facing " + Deg(form_facing_) + ", body " + Fixed(body_speed_) +
                " m/s, heading " + Deg(heading) + ", head " + Deg(ef::BearingDeg(want.dir[0], want.dir[2])) +
                ", kept " + kept);
        }
        if (resting && !rest_frames_) {
            rest_y_ = form_at_[1];
        }
        rest_frames_ = resting ? std::optional<std::uint32_t>(rest_frames_ ? *rest_frames_ + 1 : 0) : std::nullopt;
        if (const auto n = rest_probe_.Step(resting)) {
            std::string kept = "first";
            if (last && last->want == fd::Want::stop) {
                kept = ctl.speed && std::fabs(*ctl.speed) < 0.01f ? "yes" : "no";
            }
            Say("form drive: rest f " + std::to_string(*n) + ": wanted " + (ctl.speed ? Fixed(*ctl.speed) : "unread") +
                ", dir yaw " + Deg(dir_yaw) + ", body " + Fixed(body_speed_) + " m/s, heading " + Deg(heading) +
                ", dy " + Fixed(form_at_[1] - rest_y_) + ", kept " + kept);
        }
        if (rest_frames_ && *rest_frames_ == fd::kRestProbeAt.back() && body_speed_ > fd::kStopFailedMps &&
            ctl.speed && std::fabs(*ctl.speed) < 0.01f && stop_failed_noted_ < 3) {
            ++stop_failed_noted_;
            Say("form drive: STOP FAILED (kind " + std::string(kind_->actor) + ", wanted 0, body " +
                Fixed(body_speed_) + " m/s, dy " + Fixed(form_at_[1] - rest_y_) + ", heading " + Deg(heading) +
                "): the push is outside the mover");
        }
    }

    void NoteLoco(CoopPuppet::Guest& guest, const ef::Pad& p, const std::optional<ef::Move>& move) {
        const ef::Kind& k = *kind_;
        // design-fix-492 step 4: "form stray asks: N (verb V x n, ...)" every 600 frames when the count rose.
        if (auto stray = TheShared().strays.Line(++stray_frames_)) {
            Say(*stray);
        }
        const bool held = p.stick > ef::Driver::kStickDeadZone && !p.no_input;
        const bool ours = slot_ && (slot_->verb == k.walk || (k.run != 0 && slot_->verb == k.run));
        if (stall_.Step(held && ours && !driver_.Playing(), body_speed_)) {
            Say("form loco: STALLED kind " + std::string(k.actor) + ": slot verb " + std::to_string(slot_->verb) +
                " at body speed 0 for " + std::to_string(ef::Stall::kFrames) + " frames with the stick held (result " +
                ResultWord(guest, bsa_) + ")");
        }
        // design-forms-0433 F4 (row 476, log only): stick under the dead zone, no move playing, body over kDriftSpeed
        // for kDriftFrames: "form loco: DRIFT", at most 8 a form.
        // design-forms-487 P0 (row 488, read only): the line names what pushes (heading vs facing, Link's offset, the
        // form's masks read back, Link's controller state); a "DRIFT ended" line when it stops (at most 8 each a form).
        const bool moving = driver_.Playing() || (slot_ && slot_->world);
        const bool was_drifting = drift_.said;
        const std::uint64_t run_before = drift_.run;
        if (drift_.Step(!held && !moving, body_speed_) && drift_noted_ < 8) {
            ++drift_noted_;
            Say("form loco: DRIFT kind " + std::string(k.actor) + ": stick " + Fixed(p.stick) +
                (p.no_input ? " (no input)" : "") + ", slot verb " +
                (slot_ ? std::to_string(slot_->verb) : std::string("unread")) + ", clip " +
                CoopPuppet::Director::PlayingCommand(guest, form_).value_or(std::string("unread")) + ", body speed " +
                Fixed(body_speed_) + " m/s" + SpeedClock() + " for " + std::to_string(Drift::kFrames) +
                " frames; heading " + DriftHeading() + ", facing " + Deg(form_facing_) + "; " + LinkOffText() +
                "; form masks now " + MasksText(guest) + "; Link controller state " + LinkStateText(guest) +
                RestAsksText());
        }
        if (drift_.run == 1) {
            drift_from_ = form_at_;  // (where this run started: the ended line's distance and heading)
        }
        if (was_drifting && !drift_.said) {
            DriftEnded(held ? "stick" : moving ? "move" : "slow", run_before);
        }
        if (drift_.run == 0) {
            rest_asks_ = {};  // design-owner5c-u8 (6): counted per DRIFT run (from its first frame)
        }
        if (held && driver_.Playing() && move_body_noted_ < 8) {
            // design-owner5c-u8 (7, P0): the body during a move with the stick held (Appear's slide: its own root
            // motion, or Link's input reaching his controller under the form).
            ++move_body_noted_;
            Say("form move: body during " + VerbText(asked_verb_, asked_variant_) + ": speed " + Fixed(body_speed_) +
                " m/s, heading " + DriftHeading() + ", facing " + Deg(form_facing_) + ", stick yaw " +
                (p.stick_yaw ? Fixed(*p.stick_yaw) : std::string("none")) + ", " + LinkOffText());
        }
        if (!held) {
            return;
        }
        ++loco_frames_;
        if (loco_noted_ >= 8 && loco_frames_ % 300 != 0) {
            return;
        }
        ++loco_noted_;
        const auto cmd = CommandedSpeed(guest, form_);
        Say("form loco: stick " + Fixed(p.stick) + " yaw " +
            (p.stick_yaw ? Fixed(*p.stick_yaw) : std::string("none")) + " -> verb " +
            (move ? std::to_string(move->verb) : std::string("none")) + ", slot verb " +
            (slot_ ? std::to_string(slot_->verb) : std::string("unread")) + ", AS command " +
            CoopPuppet::Director::PlayingCommand(guest, form_).value_or(std::string("unread")) + ", body speed " +
            Fixed(body_speed_) + " m/s" + SpeedClock() + ", native " + std::string(NativeSpeed(k.actor)) + ", cmd " +
            (cmd ? Fixed(*cmd) : std::string("unread")) + ", result " + ResultWord(guest, bsa_));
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
    std::uint64_t stray_frames_ = 0;  // design-fix-492 step 4: NoteLoco's frames (the stray-ask line's clock)
    std::uint64_t link_ = 0;
    bool child_ = false;
    bool prompt_hidden_ = false;  // carry-form: FormHides' last word (for its log line)
    CoopFormAnchor::Anchor anchor_{Say, GroundOut};  // our Link carried on the form (design-form-move P1 (1))
    CoopFormAnchor::FirstAnchor first_{anchor_};
    std::uint64_t key_ = 0;
    std::uint64_t form_ = 0;
    std::optional<std::array<float, 3>> foe_at_;  // row 4: the nearest other player in reach (no lock-on)
    std::uint64_t foe_actor_ = 0;                 // (its body, the actor)
    std::uint64_t aim_actor_ = 0;                 // row 4: the charge's target body (AimNext)
    std::uint32_t aim_id_ = 0xffffffffu;          // (its actor id, kept from the first AimNext)
    bool aim_due_ = false;
    std::size_t aim_next_ = 0;
    std::uint32_t aim_said_ = 0;
    std::uint32_t foe_noted_ = 0;
    std::uint64_t bsa_ = 0;
    // owner8 form control P1 (DriveNext / DriveLines)
    fd::Out drive_out_;                         // this frame's want (Driver::Drive after Step)
    std::uint64_t drive_form_ = 0;              // the form the probes below belong to
    fd::Probe walk_probe_{fd::kWalkProbeAt};    // F2
    fd::Probe rest_probe_{fd::kRestProbeAt};    // F3
    std::optional<fd::Out> drive_called_last_;  // the call made last frame ("kept")
    std::optional<std::array<float, 3>> drive_prev_at_;
    std::optional<std::uint32_t> rest_frames_;  // frames into this rest run (none: not at rest)
    float rest_y_ = 0;
    bool drive_class_noted_ = false;
    bool drive_refused_noted_ = false;
    int stop_failed_noted_ = 0;
    // owner8 form control P2 / N4 (NaviForm) and N6 (LookLine)
    std::uint32_t navi_seen_frames_ = 0;
    int navi_seen_lines_ = 0;
    std::uint32_t look_frames_ = 0;
    int look_lines_ = 0;
    std::optional<float> look_prev_yaw_;
    std::array<float, 3> form_at_{};
    ef::FormLife life_;    // design-form-damage D1: the form's own life (read only)
    ef::LethalLoss lethal_;
    bool dying_noted_ = false;  // G1's line, once a form
    std::set<std::string> attackers_noted_;  // N5: "form took a hit from" once per attacker
    std::uint64_t died_ms_ = 0;
    std::uint64_t link_life_at_ = 0;  // our Link's life word (this frame's read), 0 none
    const ef::Kind* kind_ = &ef::kKinds[0];  // the current form's row (Shared::form_kind at its key)
    ef::Driver driver_;
    std::int32_t asked_verb_ = 0;
    bool asked_loco_ = false;           // ... it was a locomotion ask (SentVerb: told to the copies on change only)
    bool asked_carry_ = false;          // ... it was a carry-on re-ask (design-forms-487 R1 (1): never sent)
    static constexpr std::size_t kCarryNotes = 12;
    std::vector<std::int32_t> carry_noted_;  // verbs whose first carry-on answer was logged (this form)
    std::string_view asked_variant_{};                  // (design-form-actions-all P1: its variation)
    std::optional<ef::Driver::Button> asked_slot_;      // ... the button that asked it (none: not a button's)
    std::uint64_t asks_noted_ = 0;
    bool names_ok_ = false;                             // the variation names are in the block (block_)
    std::optional<std::uint32_t> result_word_;          // slot 0's record result word (F7) this frame, while a move plays
    std::optional<std::uint64_t> result_done_at_;       // ... the frame it was first 2 or 3 during the move
    coop::protocol::BossAction asked_;  // the move asked (for the others' copies once taken)
    ef::SentVerb sent_;                 // design-form-move P1 (4): what the copies were last told
    int refusals_ = 0;
    int taken_noted_ = 0;
    bool brain_noted_ = false;
    std::uint64_t frame_no_ = 0;          // raised once a frame (NewFrame)
    std::optional<ef::Slot> slot_;        // the form's main action slot this frame (none: unread)
    std::array<float, 3> link_at_{};      // Link's place this frame
    std::optional<float> link_facing_;    // Link's facing yaw this frame (none: unread)
    std::optional<std::array<float, 3>> prev_body_at_;  // the form's place last frame (body speed, log only)
    float body_speed_ = 0;                // the body's ground speed this frame (m/s, log only)
    ef::Stall stall_;                     // design-form-move N9
    std::uint64_t loco_frames_ = 0;       // frames this form with the stick held ("form loco" every 300th)
    int loco_noted_ = 0;  // "form loco" lines this form
    int anim_noted_ = 0;  // "form anim" lines this form
    // design-forms-487 P1 (6): the commands a "finished read" line was said for (this form), and the move's frame.
    static constexpr std::size_t kFinishedNotes = 12;
    std::vector<std::string> finished_noted_;
    std::uint64_t move_frames_ = 0;
    // P1 step 8: "clip A -> B" lines, this move and this form.
    static constexpr int kClipNotesMove = 6;
    static constexpr int kClipNotesForm = 40;
    int clip_move_noted_ = 0;
    int clip_noted_ = 0;
    // design-forms-0433 F1 (2), round 2: the form's rest clips, learned per form (see the Pad fill).
    static constexpr std::uint64_t kRestLearnFrames = 20;
    std::vector<std::string> rest_cmds_;
    std::string rest_candidate_;              // the command counted toward a rest clip ...
    std::uint64_t rest_run_ = 0;              // ... frames in a row
    std::optional<std::uint64_t> move_end_at_;  // the frame the last move ended
    // design-forms-0433 F4: the body moving with no stick and no move (log only).
    struct Drift {
        static constexpr float kSpeed = 0.15f;        // m/s (design-forms-487 R1 (7): was 0.3; real-time speeds now)
        static constexpr std::uint64_t kFrames = 10;  // in a row
        std::uint64_t run = 0;
        bool said = false;  // once per drift (again after it stops)
        void Reset() { run = 0, said = false; }
        // True the frame a drift has lasted kFrames.
        bool Step(bool still, float speed) {
            if (!still || !(speed > kSpeed)) {
                Reset();
                return false;
            }
            ++run;
            if (run >= kFrames && !said) {
                said = true;
                return true;
            }
            return false;
        }
    };
    Drift drift_;
    int drift_noted_ = 0;
    // design-forms-487 P0 (row 488): the DRIFT lines' readings (log only).
    static constexpr std::size_t kDriftKeep = Drift::kFrames;
    std::deque<std::array<float, 3>> drift_at_;                  // the form's place, the last kDriftKeep + 1 frames
    std::deque<std::optional<std::array<float, 2>>> drift_off_;  // Link - form (x, z) at each frame's start
    std::array<float, 3> drift_from_{};                          // the form's place at the run's first frame
    std::optional<float> form_facing_;                           // the form's facing this frame (degrees)
    int drift_ended_noted_ = 0;
    std::optional<std::uint64_t> prev_body_ms_;  // BodySpeed's last call
    bool speed_real_ = false;                    // body_speed_ was over the real time step

    void DriftKeep(const std::optional<std::array<float, 2>>& off) {
        drift_at_.push_back(form_at_);
        while (drift_at_.size() > kDriftKeep + 1) {
            drift_at_.pop_front();
        }
        drift_off_.push_back(off);
        while (drift_off_.size() > kDriftKeep) {
            drift_off_.pop_front();
        }
    }
    static std::string Deg(const std::optional<float>& d) {
        if (!d) {
            return "none";
        }
        char text[16];
        std::snprintf(text, sizeof text, "%.0f", static_cast<double>(*d));
        return text;
    }
    std::string DriftHeading() const {
        if (drift_at_.size() < 2) {
            return "none";
        }
        return Deg(ef::BearingDeg(drift_at_.back()[0] - drift_at_.front()[0], drift_at_.back()[2] - drift_at_.front()[2]));
    }
    // "Link was D m off at bearing B": the mean of the kept frames' offsets (Link at each frame's start - the form).
    std::string LinkOffText() const {
        float x = 0, z = 0;
        int n = 0;
        for (const auto& o : drift_off_) {
            if (o) {
                x += (*o)[0];
                z += (*o)[1];
                ++n;
            }
        }
        if (n == 0) {
            return "Link's place unread";
        }
        x /= static_cast<float>(n);
        z /= static_cast<float>(n);
        char text[32];
        std::snprintf(text, sizeof text, "%.3f", std::sqrt(static_cast<double>(x * x + z * z)));
        return std::string("Link was ") + text + " m off at bearing " + Deg(ef::BearingDeg(x, z)) + " (mean of " +
               std::to_string(n) + " frames)";
    }
    std::string MasksText(CoopPuppet::Guest& guest) const {
        const auto bodies = CoopFormAnchor::Anchor::BodiesOf(guest, form_);
        if (bodies.empty()) {
            return "unread";
        }
        std::string out;
        std::size_t pending = 0;
        for (const auto& b : bodies) {
            out += (out.empty() ? "" : " ") + Hex(b.mask);
            pending += b.settled ? 0 : 1;
        }
        return out + " (pending " + std::to_string(pending) + " of " + std::to_string(bodies.size()) + ")";
    }
    std::string LinkStateText(CoopPuppet::Guest& guest) const {
        const auto st = anchor_.LinkState(guest);
        return st ? std::to_string(*st) : std::string("unread");
    }
    void DriftEnded(const char* by, std::uint64_t frames) {
        if (drift_ended_noted_ >= 8) {
            return;
        }
        ++drift_ended_noted_;
        const float dx = form_at_[0] - drift_from_[0], dz = form_at_[2] - drift_from_[2];
        char m[24];
        std::snprintf(m, sizeof m, "%.2f", std::sqrt(static_cast<double>(dx * dx + dz * dz)));
        Say("form loco: DRIFT ended: " + std::to_string(frames) + " frames, " + m + " m, heading " +
            Deg(ef::BearingDeg(dx, dz)) + ", facing " + Deg(form_facing_) + " (ended by: " + by + ")" + RestAsksText());
    }
    // design-owner5c-u8 (6, P0): a DRIFT run's Wait asks (W1: none asked / refused; W2: taken, yet it glides).
    struct RestAsks {
        std::uint64_t taken = 0;
        std::uint64_t busy = 0;
        std::uint64_t refused = 0;
    };
    RestAsks rest_asks_;
    std::vector<long long> wait_refused_noted_;  // (5): the Wait refusal answers logged this form
    int move_body_noted_ = 0;                    // (7): the "form move: body during" lines this form
    std::string RestAsksText() const {
        char dy[24];
        std::snprintf(dy, sizeof dy, "%.2f", static_cast<double>(form_at_[1] - drift_from_[1]));
        return "; Wait asks " + std::to_string(rest_asks_.taken) + " taken, " + std::to_string(rest_asks_.busy) +
               " busy, " + std::to_string(rest_asks_.refused) + " refused, wait_refused " +
               (driver_.WaitRefused() ? "yes" : "no") + "; result word " + ResultText(result_word_) + "; dy " + dy +
               " m";
    }
    int hit_noted_ = 0;          // design-forms-pvp-hit P2: the reaction lines
    int hv_press_noted_ = 0;     // Heroes vs Villains row 4: a possession's attack presses
    std::optional<std::int32_t> hv_press_verb_;  // R4 row 4: the noted press's verb, until the game answers it
    bool hv_press_end_due_ = false;              // R4 row 4: that move was taken: its end is logged
    int hit_refused_noted_ = 0;
    std::optional<std::array<float, 3>> lock_at_;  // Link's lock-on target's place this frame (P3)
    std::uint64_t lock_actor_ = 0;
    std::uint32_t lock_id_ = 0;
    int lock_noted_ = 0;
    std::set<std::string> slots_noted_;  // P3 step 1: the moves whose first ask logged the Target slots (this form)
    int aim_noted_ = 0;                  // P3: the "slot 0 <- lock-on place" lines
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

bool StartFor(std::string_view enemy, bool villain, const std::array<float, 3>* at) noexcept {
    Shared& s = TheShared();
    if (s.on.load(std::memory_order_acquire)) {
        return false;
    }
    s.villain.store(villain, std::memory_order_release);
    s.last_leave.store(static_cast<std::uint8_t>(ef::Leave::none), std::memory_order_release);
    if (at != nullptr) {
        for (std::size_t i = 0; i < 3; ++i) s.start_at[i].store((*at)[i], std::memory_order_release);
    }
    s.start_at_set.store(at != nullptr, std::memory_order_release);
    for (const ef::Kind& k : ef::kKinds) {
        if (k.enemy == enemy) {
            if (!ChooseKind(k.actor)) {
                return false;
            }
            s.skip_gate.store(true, std::memory_order_release);
            s.toggle.store(true, std::memory_order_release);
            return true;
        }
    }
    return false;
}

void EndForm() noexcept {
    Shared& s = TheShared();
    if (s.on.load(std::memory_order_acquire)) {
        s.end_asked.store(true, std::memory_order_release);
        s.toggle.store(true, std::memory_order_release);
    }
}

void HoldPress() noexcept {
    TheShared().press_hit.store(true, std::memory_order_release);
}

CoopEnemyForms::Leave LastLeave() noexcept {
    return static_cast<ef::Leave>(TheShared().last_leave.load(std::memory_order_acquire));
}

bool OurFormDied() noexcept {
    return TheShared().form_died.load(std::memory_order_acquire);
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
        // (design-fix-496 F2: a close by a form change names the slot the cursor was on, review-0140-n note 1)
        const std::string_view by = o.closed_by;
        const bool form_change = by == "the form ended" || by == "a form started";
        Say(std::string("swap menu: closed by ") + o.closed_by +
            (o.pick ? ", takes slot " + std::to_string(*o.pick)
                    : std::string(o.refused ? ", no change (that form is not unlocked yet)" : ", no change") +
                          (form_change ? " (cursor on slot " + std::to_string(o.cursor) + ")" : std::string())));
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
    // fix-493 R3.3: the ground window first (a read it eats is nobody's: not the strip's, the form's or Link's).
    {
        const bool on = s.ground_on.load(std::memory_order_acquire);
        const auto g = pad::Ground(buttons, stick, on, s.ground_closing.load(std::memory_order_acquire));
        buttons = g.buttons;
        const int n = s.ground_neutral.load(std::memory_order_relaxed);
        s.ground_neutral.store(g.neutral ? std::min(n + 1, 1 << 20) : 0, std::memory_order_release);
        if (g.close != 0 && s.ground_close.load(std::memory_order_acquire) == 0) {
            s.ground_close.store(g.close, std::memory_order_release);
        }
        s.pad_reads.fetch_add(1, std::memory_order_release);
    }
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
    p.stick_ry = static_cast<float>(stick[3]) / pad::kStickMax;
    const auto leave = s.possess_leave.Step(held, s.in_form && s.villain.load(std::memory_order_acquire));
    if (leave.leave) {
        s.toggle.store(true, std::memory_order_release);
        LOG_INFO(Core, "coop: hv: left stick press: leave the possession");
    }
    if (leave.eat) {
        // (the press is the possession's: no strip, no hold toggle, not the game's; both idle as when unarmed)
        to_game = false;
        p.opener = false;
        const auto o = s.strip.Step(p, now_ms, false, s.entries.size(), s.in_form, s.current);
        SayStrip(o);
        buttons &= ~o.eat_mask;
        s.strip_open = false;
        s.stick.Step(held, now_ms, false);
    } else if (s.can_show.load(std::memory_order_acquire)) {
        const auto o = s.strip.Step(p, now_ms, s.strip_armed.load(std::memory_order_acquire), s.entries.size(),
                                    s.in_form, s.current, s.open_on, s.locked);
        if (o.pick && *o.pick < s.entries.size()) {
            s.pick = s.entries[*o.pick];
        }
        SayStrip(o);
        s.strip_open = o.open;
        s.strip_cursor = o.cursor;
        to_game = ui::StickToGame(held, o.eat_mask);  // (row 483: never a press the pad did not have)
        // (forms-strip-fix: the D-pad from the hold's first read while it may become the strip's, and what the strip
        // kept until it is let go, so Navi's talk (D-pad) / the ocarina (D-pad Left) never fire under it)
        buttons &= ~o.eat_mask;
        if (o.eat) {
            // (the hold is the strip's: its B, the D-pad and the left stick are not the game's)
            stick[0] = stick[1] = 0;
            stick[2] = stick[3] = 0;  // (row 467: the right stick moves the strip, not the camera)
        }
        if (o.keep_right) {
            // (fix-owner8-swap-camera: the hold before it opens, and the right stick still out after the let go)
            stick[2] = stick[3] = 0;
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
        if (o.keep_right) stick[2] = stick[3] = 0;  // (a hold begun armed, as above: fix-owner8-swap-camera)
        s.strip_open = false;
    }
    // Row 483: the hook only ever takes the stick press away, never adds one the pad did not have.
    if (!to_game) {
        buttons &= ~pad::stick_l;
    }
    // design-form-move P1 (2): the player's stick, before Link is given stick 0 below (0 when the strip ate it).
    s.move_stick = ef::StickLength(stick[0], stick[1], pad::kStickMax);
    s.move_x = static_cast<float>(stick[0]) / pad::kStickMax;
    s.move_y = static_cast<float>(stick[1]) / pad::kStickMax;
    s.look_stick = ef::StickLength(stick[2], stick[3], pad::kStickMax);  // (after the strip kept it: what the camera gets)
    if (!s.on.load(std::memory_order_acquire)) {
        s.attack = s.attack2 = s.special = s.sink = s.evade = s.pose = false;
        s.dir = ef::Dir::none;
        s.attack_held = (buttons & (pad::b | pad::y)) != 0;
        s.attack2_held = (buttons & pad::x) != 0;
        s.special_held = (buttons & pad::zr) != 0;
        s.sink_held = (buttons & pad::a) != 0;
        s.evade_held = (buttons & pad::r) != 0;
        s.pose_held = (buttons & pad::l) != 0;
        return buttons;
    }
    // A form is on (design-form-move P1 (2)): the left stick steers the form (the Driver), Link keeps the camera stick,
    // ZL and the pause buttons (pad::LinkInForm); B/Y, A and R are the form's;
    // design-form-actions-all P1: X, ZR and L too (F8: already kept from Link by LinkInForm), and the left stick's
    // direction at the R press.
    const bool attack = (buttons & (pad::b | pad::y)) != 0;
    const bool attack2 = (buttons & pad::x) != 0;
    const bool special = (buttons & pad::zr) != 0;
    const bool sink = (buttons & pad::a) != 0;
    const bool evade = (buttons & pad::r) != 0;
    const bool pose = (buttons & pad::l) != 0;
    if (CoopPvpStunGame::FormHeld()) {
        // design-pvp-nut-stun phase 2: a nut's stun holds our form: no move, no attack, no A (the held flags follow
        // the buttons, so a press kept through the stun does not fire when it ends); camera, ZL and pause stay.
        s.attack_held = attack;
        s.sink_held = sink;
        s.attack2_held = attack2;
        s.special_held = special;
        s.evade_held = evade;
        s.pose_held = pose;
        stick[0] = stick[1] = 0;
        s.move_stick = s.move_x = s.move_y = 0;  // (design-form-move P1: the Driver walks the form by this stick)
        return pad::StunnedInForm(buttons);
    }
    s.attack = s.attack || (attack && !s.attack_held);
    s.attack2 = s.attack2 || (attack2 && !s.attack2_held);
    s.special = s.special || (special && !s.special_held);
    if (sink && !s.sink_held) {
        s.a_leave.store(true, std::memory_order_release);
    }
    s.sink = s.sink || (sink && !s.sink_held);
    if (evade && !s.evade_held) {
        s.evade = true;
        s.dir = ef::DirFor(static_cast<float>(stick[0]) / pad::kStickMax, static_cast<float>(stick[1]) / pad::kStickMax);
    }
    s.pose = s.pose || (pose && !s.pose_held);
    s.attack_held = attack;
    s.attack2_held = attack2;
    s.special_held = special;
    s.sink_held = sink;
    s.evade_held = evade;
    s.pose_held = pose;
    // Link is carried on the body: he gets stick 0 (as row 467's strip line), the enemy walks itself.
    stick[0] = stick[1] = 0;
    return pad::LinkInForm(buttons);
}

void Frame(std::uint64_t main_base, const std::optional<std::string>& scene, bool event, bool menu,
           std::optional<bool> adult, std::uint64_t now_ms) {
    Shared& s = TheShared();
    FrameSide& f = TheFrameSide();
    const bool wanted = Wanted();
    {
        // forms-default-off-0140: each change of the switch, once (the Mods tab's Enemy forms; in co-op the host's).
        static int said = -1;
        if (said != static_cast<int>(wanted)) {
            said = static_cast<int>(wanted);
            Say(!ef::kBuilt ? "not in this build (CoopEnemyForms::kBuilt): the left stick press stays the game's"
                : wanted    ? "on (Mods > Enemy forms, in co-op the host's; or LICHII_COOP_ENEMY_FORMS=1)"
                            : "off (Mods > Enemy forms, the default; in co-op the host's): the left stick press stays "
                              "the game's");
        }
    }
    // Off: nothing runs, unless our form is still on or being cleared (turned off mid-form: the Session below leaves
    // with Leave::switch_off, the next frames delete it and give the pad back).
    if (!wanted && !f.session.On() && !f.switching && !f.drawing && !s.on.load(std::memory_order_acquire)) {
        return;
    }
    s.main_base.store(main_base, std::memory_order_release);
    g_event.store(event, std::memory_order_release);  // (row 458: the form camera is the game's at once in events)
    g_menu.store(menu, std::memory_order_release);    // (design-form-move P1 (3) M3: a menu over play: Wait once)
    // anim-sync P4 (design-anim-sync-p4-r3 step 5): our live form is CoopPose's form source, its pose sent beside
    // Link's (each other game writes it on their copy of our form at its world build). LICHII_COOP_FORM_POSE=0: none.
    {
        static std::uint64_t source = 0;
        const std::uint64_t form = CoopPose::FormPoseOn() && s.form_live.load(std::memory_order_acquire)
                                       ? s.form_actor.load(std::memory_order_acquire)
                                       : 0;
        if (form != source) {
            source = form;
            CoopPose::SetSources(CoopPose::SourceKind::form,
                                 form != 0 ? std::vector<std::uint64_t>{form} : std::vector<std::uint64_t>{});
            Say(form != 0 ? "our form's pose is sent with ours (anim-sync P4)" : "our form's pose is no longer sent");
        }
    }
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
    // (read only with a toggle: an EndForm between the two reads keeps its flag for the toggle it sets)
    const bool asked_end = in.toggle && s.end_asked.exchange(false, std::memory_order_acq_rel);
    if (s.press_hit.exchange(false, std::memory_order_acq_rel)) {
        s.press_held_until.store(now_ms + ef::kPossessNoLeaveMs, std::memory_order_release);
    }
    {
        // The strip's pick: Link ends the form; a kind is chosen (ChooseKind) and started, after the current form
        // ended when one is on (the next frame, f.restart).
        std::optional<ui::Entry> pick;
        {
            std::lock_guard lock(s.pad_mutex);
            pick.swap(s.pick);
        }
        // design-fix-496 F3 (row 497): no pick while the form is dying (life 0, its death playing) or while Link's
        // lethal loss is owed (dead_loss read before loss_owed: Shared::loss_owed).
        const bool loss_owed = s.dead_loss.load() || s.loss_owed.load();
        if (pick && ef::PickDropped(f.session.On(), s.form_died.load(std::memory_order_acquire), loss_owed)) {
            f.restart = false;
            f.switching = false;
            Say("strip: pick dropped: the form is dying (" + ui::ShownName(*pick) + ")");
        } else if (pick) {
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
    if (in.toggle && f.session.On() &&
        ef::PressHeld(s.skip_gate.load(std::memory_order_acquire), asked_end, now_ms,
                      s.press_held_until.load(std::memory_order_acquire))) {
        // Heroes vs Villains (docs/heroes-villains.md): no leaving a possession to dodge a loss (the server keeps it 3 s).
        in.toggle = false;
        f.restart = false;
        f.switching = false;
        Say("the possession stays: hit under 3 s ago");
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
    in.start.switch_on = main_base != 0 && wanted;  // (off with a form on: Leave::switch_off, back to Link)
    // The chosen kind (row 0, the Stalchild, until ChooseKind picks another); kept for the form while it is on.
    const std::size_t chosen = std::min(s.chosen.load(std::memory_order_acquire), ef::kKinds.size() - 1);
    const std::size_t kind_at = f.session.On() ? s.form_kind.load(std::memory_order_acquire) : chosen;
    const ef::Kind& kind = ef::kKinds[kind_at];
    in.start.form_in_pack = ef::FormActorFor(kind.enemy, *f.pack).has_value();
    in.start.adult_ok = kind.age == ef::Age::any;
    in.start.killed = CoopEnemyFormsUnlock::Unlocked(kind.enemy) ||  // (forms-gate-342: killed on this save)
                      s.skip_gate.load(std::memory_order_acquire);   // (a possession: no gate)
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
    // design-form-grab phase 1 (4.4, n4): no form while the game holds our Link (riding a grab, not a horse).
    in.start.held_riding = s.link_held_riding.load(std::memory_order_acquire);
    // design-pvp-nut-stun gate S2: no form while a PvP stun holds our Link (left-stick hold refused, logged).
    in.start.stunned = CoopPvpStunGame::On();
    // design-fix-496 F1 / F4 (row 497): our Link downed (any DBNO state but up; up solo and with DBNO off): no form
    // starts, the stick is not armed, and a form that is on ends (World::link_downed).
    in.start.downed = CoopDbno::OurState() != CoopDbno::State::up;
    // design-fix-496 F3: Link's lethal loss is owed: no start until it was given (dead_loss read first).
    in.start.dying = s.dead_loss.load() || s.loss_owed.load();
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
    in.form_died = s.form_died.load(std::memory_order_acquire);
    in.form_die_done = s.form_die_done.load(std::memory_order_acquire);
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
        // review-0140-k C2: main_base stays set at the title (the game process runs: coop_hook passes view.game ?
        // base_ : 0), so the title is read from Hookshot's title module too (CoopSave::TitleUp; false on the emulator).
        if (main_base == 0 || CoopSave::TitleUp()) {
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
        // (armed when the menu has a form to show, takeable or not: fix-owner7-forms-hold, owner 12-09: with nothing
        // unlocked a hold did nothing at all; now it opens on Link with each kind's "kills/needed", a pick of one
        // refused as before. Link not counted.)
        strip_kinds = entries.size() - 1;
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
        a.downed = in.start.downed;  // design-fix-496 F1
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
            // Row 479 (design-forms-0433 F3): the real base with an empty list, so the director deletes the body
            CoopSpawn::TheDirector().SetForms(main_base, {});
            EndPossession(s);  // (the next form is a plain one unless StartFor asks again)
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
    if (out.left != ef::Leave::none) {
        s.last_leave.store(static_cast<std::uint8_t>(out.left), std::memory_order_release);
    }
    if (ef::OwesLethalLoss(out.left, s.skip_gate.load(std::memory_order_acquire))) {
        s.dead_loss.store(true);  // design-form-damage D1: the caller's lethal loss (seq_cst: Shared::loss_owed)
    }
    if (ef::DeathEndsRestart(out.left)) {
        // design-fix-496 F3 (row 497): a death ends any switch or restart (a pick made before it starts nothing after).
        f.restart = false;
        f.switching = false;
        s.switching.store(false, std::memory_order_release);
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
        CoopSpawn::TheDirector().SetForms(main_base, {});  // row 479 F3: the body is deleted, not forgotten
        EndPossession(s);  // (the next form is a plain one unless StartFor asks again)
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
    if (s.skip_gate.load(std::memory_order_acquire)) {  // (a possession, StartFor)
        if (s.villain.load(std::memory_order_acquire)) {
            c.actor = CoopEnemyForms::VillainActor(kind.actor);
        }
        if (s.start_at_set.load(std::memory_order_acquire)) {
            for (std::size_t i = 0; i < 3; ++i) c.position[i] = s.start_at[i].load(std::memory_order_acquire);
        }
    }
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

std::uint64_t OurFormActor() noexcept {
    return TheShared().form_actor.load(std::memory_order_acquire);
}

std::optional<FormLifePair> OurFormLifePair() noexcept {
    const Shared& s = TheShared();
    if (!s.form_live.load(std::memory_order_acquire)) return std::nullopt;
    const std::int32_t life = s.form_life_now.load(std::memory_order_acquire);
    const std::int32_t max = s.form_life_max.load(std::memory_order_acquire);
    if (life < 0 || max <= 0) return std::nullopt;
    return FormLifePair{life, max};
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
    TheShared().strays.Count(static_cast<std::int64_t>(a->verb));  // (design-fix-492 step 4: logged, read only)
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

std::optional<std::pair<std::uint64_t, std::uint64_t>> ViewActors() noexcept {
    const Shared& s = TheShared();
    if (!SwitchOnNow()) {
        return std::nullopt;
    }
    const std::uint64_t form = s.view_form.load(std::memory_order_acquire);
    const std::uint64_t link = s.view_link.load(std::memory_order_acquire);
    if (form == 0 || link == 0) {
        return std::nullopt;
    }
    return std::make_pair(form, link);
}

}  // namespace CoopEnemyFormsGame
