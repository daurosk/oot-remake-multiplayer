// SPDX-License-Identifier: GPL-3.0-or-later
//
// Enemy forms (row 342, docs/enemy-forms.md), the game's side. The rules are in coop_enemy_forms.h; this file hands
// them the game, solo as in a session (nothing here needs Host or Join):
// - the pad hook (the game's input thread) watches the left stick press (StickButton / the strip) and, while a form
//   is on, keeps the left stick, B/Y, A, R and the item buttons from Link (he keeps the camera stick, ZL and the
//   pause buttons) and gives the stick (length and direction) and B/Y, A and R to the driver (design-form-move P1:
//   the enemy walks itself);
// - the module frame (present thread) runs the Session: the form copy is asked from the copy director
//   (CoopSpawn::Director::SetForms, the game's own create of the chosen kind's CoopForm_<Enemy> at Link's place) and
//   dropped (the director's delete) when the player is back to Link;
// - the caller (calc thread, CoopCallerOrders::kEnemyForms) finds our Link, reads his life, do action, place and
//   facing, has the Anchor carry him (CoopFormAnchor::Anchor: hidden, his sensors no-hit, his entity bodies off the
//   Character layer, the Free move state, put on the FORM's whole transform each frame with the game's physics-aware
//   setter CoopPuppet::addr::kSetMatrix; nothing is written to the form), and asks the driver's moves (the kind's own
//   Walk / Run every frame the stick is held, changed 0; abilities, ended by the form's own animation) through the
//   game's request action verb (CoopBossNative::addr::kRequestActionVerb), node 0;
// - the action verb wrap (hookshot, any game thread) learns the form's own AI node and, once the form is driven,
//   answers its own AI's other asks as taken (the world's falls, landings, hit reactions and death still run).
// Any part missing (no form actor in the pack, the create refused, no node, no camera, the cave off) leaves plain Link.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "coop_boss_native.h"
#include "coop_enemy_forms.h"
#include "coop_enemy_forms_ui.h"

namespace CoopEnemyFormsGame {

// Row 342 P-AI: the form has no enemy AI (enemy_forms.py build_form keeps only the action layer), so the pad's moves
// are asked with no AI node, as the game asks one itself: main+0xc3290 asks each action slot (its loop over slots
// 0..4, BSA+0x1c0 + 8*slot) through the request function main+0xc08f0 with the request's node (req+0x58) and flags
// (req+0x50) written 0 (dump c_004.cpp f_71000c3290, the stores to sp+0x90/sp+0x88 of the request at sp+0x38 before
// the call at 0xc3e4c). The request function only stores the node in the slot (slot+0x58, at 0xc1008); its name check
// (main+0xbe070) compares the slot's action module's name, never the node's. kFormSlot: the main action slot
// (BSA+0x1c0, the slot the form's own AI asked on: "asked verb 95 on slot 0", rc17j).
inline constexpr std::uint64_t kNoNode = 0;
inline constexpr std::int32_t kFormSlot = 0;

// The others' forms' copies (coop_form_copies_game.cpp, P-SYNC) still set this brain verb until P-SYNC drives a copy
// with no AI as the form is driven; our own form no longer sets any brain verb (row 342 P-AI). LandBattle, the game's
// BrainVerb enum number 12 (CoopEnemyForms::kFightBrainVerb; forcing the murmur3 860217336 crashed, rc17f/rc17j).
inline constexpr std::int32_t kDrivenBrainVerb = CoopEnemyForms::kFightBrainVerb;
inline constexpr std::uint64_t kBrainReaskMs = 1000;

// The body's own reactions (row 342 P-AI, review-forms-342-2): every action verb whose game name starts with
// `Interrupt` (the game's ActionVerb names in enum order, decompressed main file offset 0x3eea566 after "None":
// 282 names = CoopBossNative::addr::kActionVerbCount; InterruptSmallHit 134, InterruptMediumHit 135,
// InterruptHugeHit 136, InterruptDie 141, InterruptGuard 142, InterruptRepelled 146, InterruptFrozen 148,
// InterruptParalyze 149, InterruptDown 165 ...). The form keeps the enemy's interrupt root (its SchedulerParam's
// InterruptSeqParam, tools/puppet_pack/enemy_forms.py), which asks these from the damage/guard tables; they run as
// on any actor. The same numbers are enemy_forms.INTERRUPT_VERBS (tests/test_enemy_forms.py checks both).
inline constexpr std::int32_t kInterruptVerbs[] = {
    44, 45, 47, 53, 63, 81, 123, 127, 134, 135, 136, 137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148,
    149, 150, 151, 152, 153, 154, 155, 156, 157, 158, 159, 160, 162, 163, 165, 166, 194, 195, 198, 204, 219, 222,
    224, 226, 236, 239, 240, 241, 242, 248, 251, 254, 256, 259, 263, 264, 265, 266, 267, 268, 269, 274, 275, 276,
    277, 278, 279, 280, 281};
// The asks OnRequest leaves to the game: Land 32, Fall 33 and every kInterruptVerbs verb.
constexpr bool WorldVerb(std::int32_t v) {
    if (v == 32 /* Land */ || v == 33 /* Fall */) {
        return true;
    }
    for (const auto i : kInterruptVerbs) {
        if (i == v) {
            return true;
        }
    }
    return false;
}
static_assert(WorldVerb(CoopEnemyForms::verb::kInterruptSmallHit) && WorldVerb(CoopEnemyForms::verb::kInterruptDie));
static_assert(!WorldVerb(40 /* Wait */) && !WorldVerb(112 /* BasicAttack */) && !WorldVerb(1 /* Walk */));

// The pad's buttons as the hook gets them (hookshot/src/coop_pause_tab.h kPad*, coop_dbno.h pad::).
namespace pad {
inline constexpr std::uint64_t a = 1ull << 0;
inline constexpr std::uint64_t b = 1ull << 1;
inline constexpr std::uint64_t x = 1ull << 2;      // (hookshot/src/coop_pause_tab.h bits: A 0, B 1, X 2, Y 3)
inline constexpr std::uint64_t y = 1ull << 3;      // the sword (coop_dbno.h pad::revive's note)
inline constexpr std::uint64_t l = 1ull << 6;      // (coop_pause_tab.h: L 6)
inline constexpr std::uint64_t r = 1ull << 7;      // (hookshot/src/coop_pause_tab.h kPadR)
// The game's lock-on (Z-targeting): hookshot/src/coop_pause_tab.h kPadZL (bit 8); the in-game boss runs lock on with
// a real ZL press (coord reports/boss-autotest-b.md "ZL lock-on", tools/autotest/ingame/test_bosses.py 'press ZL').
inline constexpr std::uint64_t zl = 1ull << 8;
inline constexpr std::uint64_t zr = 1ull << 9;     // (coop_pause_tab.h: ZR 9)
inline constexpr std::uint64_t plus = 1ull << 10;
inline constexpr std::uint64_t minus = 1ull << 11;
inline constexpr std::uint64_t down = 1ull << 15;  // D-pad Down (in a form: never Link's or OOTRR's, R2)
inline constexpr std::uint64_t stick_l = 1ull << 4;  // the left stick pressed in: the forms button (ui::pad::stick_l)
inline constexpr std::uint64_t stick_r = 1ull << 5;  // the right stick pressed in (ui::pad::stick_r)
inline constexpr std::uint64_t stick_l_dirs = 0xFull << 16;
inline constexpr std::uint64_t stick_r_dirs = 0xFull << 20;
inline constexpr float kStickMax = 32767.0f;       // (the play-test bridge's MoveHold::Apply scale)
// While a form is on Link gets only these: the pause buttons, the camera stick and ZL (design-forms-control-452 P3,
// row 456: he keeps locking on; the camera, Navi and the form's aim follow his lock-on). Not the left stick
// (design-form-move P1 (2): it steers the enemy, which walks itself; OnPad also gives Link stick 0) and not its click
// (L3: the forms button's, branch forms-l3-button), which this whitelist never passes either.
constexpr std::uint64_t LinkInForm(std::uint64_t buttons) {
    return buttons & (plus | minus | stick_r_dirs | zl);
}
// design-pvp-nut-stun phase 2: a stunned form gets no input: of LinkInForm only the camera stick, ZL and the pause
// buttons stay (the left stick, which steers the form (design-form-move P1), is zeroed by OnPad too, its Driver copy
// included).
constexpr std::uint64_t StunnedInForm(std::uint64_t buttons) {
    return buttons & (plus | minus | stick_r_dirs | zl);
}
// fix-493 R3.3 (reports/fix-493-ztarget.md, CoopFormAnchor::GroundWindow): one pad read against the ground window.
// Neutral = no button but ZL and the camera stick's directions, and the left stick under kGroundStill of full in each
// axis (the right stick moves the camera only). Eaten (the window on and this read not neutral, or a close waiting
// for Free): the read is cut to LinkInForm's bits and the left stick zeroed, so neither Link nor the form acts on it
// (a held press reaches the form on the first uneaten read: delayed, not lost).
inline constexpr float kGroundStill = 0.15f;
struct GroundRead {
    std::uint64_t buttons = 0;
    bool neutral = false;
    bool eaten = false;
    std::uint8_t close = 0;  // CoopFormAnchor::GroundWindow::kPadButton / kPadStick when the window was on
};
inline GroundRead Ground(std::uint64_t buttons, std::int32_t stick[4], bool window_on, bool closing) {
    const float still = kGroundStill * kStickMax;
    const float sx = static_cast<float>(stick[0]), sy = static_cast<float>(stick[1]);
    const bool stick_still = (sx < 0 ? -sx : sx) < still && (sy < 0 ? -sy : sy) < still;
    const bool keys_still = (buttons & ~(zl | stick_r_dirs)) == 0;
    GroundRead r;
    r.neutral = stick_still && keys_still;
    r.eaten = closing || (window_on && !r.neutral);
    if (window_on && !r.neutral) {
        r.close = keys_still ? 2 : 1;  // (stick only: kPadStick; any button: kPadButton)
    }
    r.buttons = r.eaten ? LinkInForm(buttons) : buttons;
    if (r.eaten) {
        stick[0] = stick[1] = 0;
    }
    return r;
}
}  // namespace pad

// design-form-actions-all P1 step 3: the caller's request block is the 0x60 request bytes, then one name slot per
// CoopEnemyForms::kVariants entry (CoopBossNative::addr::kVariantSlotSize each, a 0-ended name), written once when
// the block is made and never moved (the game may keep a plug pointer past the request, coop_boss_native.h:172-181).
inline constexpr std::uint64_t kVariantPoolAt = CoopBossNative::addr::kRequestSize;
inline constexpr std::uint64_t kRequestBlockSize =
    kVariantPoolAt + CoopEnemyForms::kMaxVariants * CoopBossNative::addr::kVariantSlotSize;
static_assert(CoopEnemyForms::kMaxVariants <= CoopBossNative::addr::kVariantSlots);
using VariantPool = std::array<std::uint8_t, CoopEnemyForms::kMaxVariants * CoopBossNative::addr::kVariantSlotSize>;
// The name slots' bytes (each name, then 0s to its slot's end).
inline VariantPool VariantPoolBytes() {
    VariantPool out{};
    for (std::size_t i = 0; i < CoopEnemyForms::kVariants.count; ++i) {
        const std::string_view n = CoopEnemyForms::kVariants.names[i];
        for (std::size_t c = 0; c < n.size() && c + 1 < CoopBossNative::addr::kVariantSlotSize; ++c) {
            out[i * CoopBossNative::addr::kVariantSlotSize + c] = static_cast<std::uint8_t>(n[c]);
        }
    }
    return out;
}
// The game address of `variant`'s name in the block at `block` (none: empty or not a row's variation).
inline std::optional<std::uint64_t> VariantPlug(std::uint64_t block, std::string_view variant) {
    const auto i = variant.empty() ? std::nullopt : CoopEnemyForms::VariantIndex(variant);
    if (!i || block == 0) {
        return std::nullopt;
    }
    return block + kVariantPoolAt + *i * CoopBossNative::addr::kVariantSlotSize;
}
// The request's plug (design facts F2, F3): +0x38 the name's address and +0x40 1 for a variation; else 0 and 0, the
// plain command (as RequestFromAction leaves them).
inline void PutPlug(CoopBossNative::Request& r, std::optional<std::uint64_t> plug) {
    const std::uint64_t v = plug.value_or(0);
    for (std::size_t i = 0; i < 8; ++i) {
        r[CoopBossNative::addr::kReqPlug + i] = static_cast<std::uint8_t>(v >> (8 * i));
    }
    r[CoopBossNative::addr::kReqHasPlug] = plug ? 1 : 0;
}

// The forms' switch (forms-default-off-0140): the Mods tab's "Enemy forms" (default off; in co-op the host's,
// CoopEnemyForms::TabSwitch), or LICHII_COOP_ENEMY_FORMS "0" / "1" over it (read once), and still true while our form
// is on after it was turned off (until the frame sends us back to Link). Always false while CoopEnemyForms::kBuilt is
// false (forms-off-0131: out of 0.13.0).
bool SwitchOn() noexcept;
// LICHII_COOP_FORMS_ALL as the kill gate reads it (CoopEnemyFormsUnlock::AllSwitchOn: off unless "1"/"on"; read once).
// Always false while CoopEnemyForms::kBuilt is false.
bool AllUnlocked() noexcept;

// The swap strip (coop_enemy_forms_ui.h) on the game's banner. StripCanShow (present thread, every frame): the
// game's banner works (CoopNativeUi up); while it does not, holding the left stick in toggles the chosen kind as in P1 and no
// strip opens (never a strip nobody sees). StripLine: the open strip's banner line (none: closed), each slot's word
// through `word` (the module's i18n, CoopI18n::Tr: a word with a row in the menu's language shows translated, English
// otherwise; nullptr: English). A kind's slot shows the game's own name of it in `game_code` (the game's language,
// CoopI18n::GameLanguage; coop_enemy_forms_ui.h GameName, from the pack's coop_form_names.txt) when the pack has
// one, its word otherwise; `fits` (nullptr: anything fits) leaves neighbours out of a line too wide for the banner.
// (Named pointer types: MSVC 19.44 cannot parse an inline function-pointer parameter with a default followed by a
// `= {}` parameter; it reads the declaration as a variable and fails with C2065 'word' / C2275.)
using StripWordFn = std::string (*)(std::string_view);
using StripFitsFn = bool (*)(std::string_view);
void StripCanShow(bool can) noexcept;
std::optional<std::string> StripLine(StripWordFn word = nullptr, std::string_view game_code = {},
                                     StripFitsFn fits = nullptr) noexcept;
// Row 342 P-MENU: the open strip as the native swap screen shows it (hookshot/src/coop_form_swap_screen.h): every
// entry's name (as StripLine's words), its form actor, the cursor and the slots' entries; none while it is closed or
// cannot show.
std::optional<CoopEnemyFormsUi::SwapView> StripView(StripWordFn word = nullptr,
                                                    std::string_view game_code = {}) noexcept;

// design-form-unlock-banner (any thread): the game's own name of `enemy`'s form as the swap strip names its slot
// (CoopEnemyFormsUi::SlotName, `word` and `game_code` as StripLine's); none while the installed pack has no form actor
// for it (no notice for a form that cannot be taken) or the pack is not read yet.
std::optional<std::string> KindName(std::string_view enemy, StripWordFn word = nullptr,
                                    std::string_view game_code = {}) noexcept;
// Whether the swap strip is open now (any thread): the unlock notice waits (the strip holds the banner).
bool StripOpen() noexcept;

// The pad hook (the game's input thread), after down but not out: what the game gets.
std::uint64_t OnPad(std::uint64_t buttons, std::int32_t stick[4], std::uint64_t now_ms) noexcept;

// The kind the next form is made as (coop_enemy_forms_kinds.h kKinds; any thread, e.g. the swap strip's pick): its
// form actor's name. False: not a kind (nothing changes). A form already on stays what it is until it ends; a kind
// the installed pack has no actor for is refused at the next start (NoStart::not_in_pack), as the default is.
bool ChooseKind(std::string_view actor) noexcept;
// Heroes vs Villains (docs/heroes-villains.md; any thread): start the form of `enemy` (a kKinds `enemy` name) as the
// forms button would, the kill gate skipped. False: not a kind, or a form is already on (nothing changes). The
// Session's own start rules still apply (event, menu, downed, carried ...: it refuses with its line).
// Step 3: `villain` makes the Villain variant (CoopFormVillain_<X>, CoopEnemyForms::VillainActor); `at` (none: our
// Link's place) is where the form is made: the taken enemy's place.
bool StartFor(std::string_view enemy, bool villain = false, const std::array<float, 3>* at = nullptr) noexcept;
// End the form that is on, as the forms button would (nothing while none is on).
void EndForm() noexcept;
// The live form's life ran out (its death plays; any thread).
bool OurFormDied() noexcept;
// Heroes vs Villains (any thread): a hit on our form; the player's own end of a possession then waits
// CoopEnemyForms::kPossessNoLeaveMs from the next frame (EndForm is never held). The last form end's reason (none
// before any).
void HoldPress() noexcept;
CoopEnemyForms::Leave LastLeave() noexcept;
// The chosen kind's form actor (row 0, the Stalchild, until ChooseKind picks another).
std::string_view ChosenKind() noexcept;

// The module frame (present thread), every frame, co-op on or off. main_base 0: no game.
// `adult`: the player reading's age (none: not read); its life comes from CoopObjects::OurLinkLife (a session's walk).
void Frame(std::uint64_t main_base, const std::optional<std::string>& scene, bool event, bool menu,
           std::optional<bool> adult, std::uint64_t now_ms);

bool IsForm(std::uint64_t bsa) noexcept;
// design-forms-pvp-hit P1 (any thread): our own enemy form is live (the caller's form_live: made, found, on Link's
// place). A PvP strike on us then goes to the form's own Life (CoopPvpNative::ApplyPathB, design-form-damage D1).
bool OurFormOn() noexcept;
// design-form-damage D1 (any thread): the live form's actor (0: none), and its own life and max as the caller last read
// them (none: no live form, or not read yet). A PvP strike on our form is the game's hit on that actor
// (CoopObjects::HurtOurForm); PLAYER_LIFE carries this pair while formed (coop_hud.cpp).
std::uint64_t OurFormActor() noexcept;
struct FormLifePair {
    std::int32_t life = 0;
    std::int32_t max = 0;
};
std::optional<FormLifePair> OurFormLifePair() noexcept;
// design-form-attack A1 step 4b (any thread, the Life-step hook): the live form's Life component, 0 while none.
std::uint64_t OurFormLife() noexcept;
// carry-form (any thread): the frame's Session is on (s.on: from the form's start, also the up-to-4 s before its copy
// is live and OurFormOn turns true). Our player is then never lifted (CoopLiftPlayer::Local::formed).
bool OurFormStarted() noexcept;
// design-forms-pvp-hit P2 (any thread): a PvP strike was applied to our form (CoopPvpNative::PathBApply::form_life):
// the body's small-hit reaction is asked at the caller's next move (ef::Pad::hit), streamed to the others' copies
// by FORM_MOVES once taken. Nothing while no form is live.
void AskReaction() noexcept;
// The action verb wrap (any game thread): true when the request is not ours (our caller's, `own`) and is answered
// `*answer` (taken) without the game: only the pad asks the form's moves (row 342 P-AI), but for the world's verbs
// (WorldVerb: landing, falling and its body's own reactions, every Interrupt* verb). The form's brain verb is never changed by us and never refused (no AI to hold).
bool OnRequest(std::uint64_t bsa, const CoopBossNative::Request& request, bool own, std::uint64_t* answer);

// Row 458 (design-forms-camera-458, coop_form_camera.h), any thread (the gameplay view hook): while a form is on, its
// kind's camera radius (kKinds `camera_radius_m`), else none; its form actor's name (empty: none); and whether an
// event / cutscene runs (Frame's `event` = PlayerReading::event_running, coop/host/src/player_reader.cpp read():
// the game's event word or Link bound to an event), which puts the camera back to the game's at once.
std::optional<float> CameraRadius() noexcept;
std::string_view CameraKind() noexcept;
bool CameraEvent() noexcept;
// design-form-move P1 (6): the live form's actor and our Link's while a form is live (the view hook reads both places
// and moves the game's view onto the body, CoopFormCamera::ShiftOnto); none: no form.
std::optional<std::pair<std::uint64_t, std::uint64_t>> ViewActors() noexcept;

}  // namespace CoopEnemyFormsGame
