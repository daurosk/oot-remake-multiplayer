// SPDX-License-Identifier: GPL-3.0-or-later
//
// Enemy forms (row 342, docs/enemy-forms.md) phase 2: the form strip's pure part (no game memory). Hold the left
// stick in (design-ootrr-buttons, owner 12-04: the D-pad is the game's and OOTRR's quick gear switching's): a strip of
// the forms the player can take opens (Link always first), D-pad Left / Right or a stick moves the cursor, letting go
// of the stick takes the form under the cursor, B closes it with no change. In a form it opens on Link. The glue (coop_enemy_forms_game.cpp OnPad / Frame) gives it the pad and turns a
// pick into "become entries[pick]"; the native screen shows it with the game's own item choice layout.
//
// The look is the game's own R item choice, read from the 1.1.1 romfs (UI/Layout2Archive/Common...blarc.zs):
// - screen layout ShortCut_01 (RootPane, P_Bg_00, C_CaptureR_00, C_CaptureL_00, N_InOut_00, Pa_Guide_00..02,
//   Pa_SlideListB_00, Pa_SortWindow_00, A_Guide_00/01, P_MaskR_00, P_MaskL_00); its list part Pa_SlideListB_00 is a
//   PaShortCutSlideList_00 (N_Cursor_00, P_CursorEff_00, P_CursorLine_00, N_Arrow_00/01 with P_Arrow_00/01, N_All_00,
//   N_SlideListAll_00, Pa_ShortCutScrollBar_00, T_Text_00 = the name under the cursor, S_ScissorHT_00,
//   N_SlideList_00 = the slots); each slot is a PaItemBtn_00 (N_ShortCut, P_ShortcutBg_01, Pa_ReplaceIcon_00 = the
//   picture); the screen class is UIShortCutScreen (vtable main+0x4bed430, hookshot/src/coop_map_page.h).
// - Its guide texts (LayoutMsg/ShortCut_01.msbt): Pa_Guide_01 "Select", Pa_Guide_01-T_Guide_00 "Back".
//
// Keyboard: the game's pad hook (hos_coop_pad, coop_hookshot.cpp) gets the emulator's pad, keys already mapped to
// buttons, so the keyboard's left stick press (Longshot v3.2.0's default: Ctrl, host/nn_hid.c key_default LS, kit ini
// key_ls=17), D-pad Left / Right and B keys come through the same bits as a controller's.
//
// Only what can really be played is listed: a kind is in the strip only when the installed pack has its form actor
// (coop_puppet.json "forms": tools/puppet_pack keeps a kind out of it unless the kind passed its pack-time checks)
// and the player unlocked it (forms-gate-342: its number of kills on this save), or it is on the way there
// (design-form-unlock-counts: killed at least once; listed after the unlocked kinds with "Wolfos  2/8", not takeable). Forms off (LICHII_COOP_ENEMY_FORMS=0): the
// glue never calls any of this and the left stick press stays the game's.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace CoopEnemyFormsUi {

// One slot of the strip: an enemy kind and the pack's form actor made from it; Link is the slot with no enemy.
// design-form-unlock-counts phase 3: a kind on the way (killed, not yet its number) is `locked`, and a kind whose count
// is known carries it (kills/needed; needed 0: not known). Not an aggregate (the constructor's defaults): the many
// two-name inits {enemy, actor} stay whole.
struct Entry {
    std::string_view enemy;  // "Enemy_Stalchild"; empty: Link
    std::string_view actor;  // "CoopForm_Stalchild"; empty: Link
    bool locked = false;     // on the way: shown, never taken
    std::int32_t kills = 0;  // the kind's kills on this save (needed > 0)
    std::int32_t needed = 0; // its number; 0: no count known (Link, no read yet)
    constexpr Entry() = default;
    constexpr Entry(std::string_view enemy_, std::string_view actor_, bool locked_ = false, std::int32_t kills_ = 0,
                    std::int32_t needed_ = 0)
        : enemy(enemy_), actor(actor_), locked(locked_), kills(kills_), needed(needed_) {}
    bool IsLink() const { return enemy.empty(); }
    // The count is shown on the slot: known and not yet reached (a locked kind, or any kind in the playtest kit).
    bool ShowsCount() const { return needed > 0 && kills < needed; }
    bool operator==(const Entry&) const = default;
};

// Whether the player may take this kind (forms-gate-342's unlock, per save). None: nothing is unlocked.
using UnlockedFn = std::function<bool(std::string_view enemy)>;
// design-form-unlock-counts: a kind's (kills, needed) on this save; none: not read yet.
struct Count {
    std::int32_t kills = 0;
    std::int32_t needed = 0;
};
using ProgressFn = std::function<std::optional<Count>(std::string_view enemy)>;

// The strip: Link first, then each of `kinds` (the forms table, in its order; Link entries in it are skipped) whose
// actor the installed pack has (`pack_forms`, CoopEnemyForms::PackFormsIn) and that `unlocked` allows. A kind listed
// twice is listed once. design-form-unlock-counts phase 3, with `progress`: each entry carries its count, and after
// the unlocked kinds come the kinds on the way (1 <= kills < needed, not unlocked), then the kinds not killed yet
// (0 < needed; fix-owner7-forms-hold: so the menu opens on a save with nothing killed), all `locked`, each group in
// the table's order. A kind whose count was not read is not listed.
std::vector<Entry> StripEntries(const std::vector<Entry>& kinds, const std::set<std::string>& pack_forms,
                                const UnlockedFn& unlocked, const ProgressFn& progress = nullptr);
// How many entries can be taken (Link and the unlocked kinds: every entry not `locked`).
std::size_t Takeable(const std::vector<Entry>& entries);
// The strip was rebuilt while open (a kind reached its number and moved up among the forms): the slot of the kind the
// cursor was on (`before[cursor]`) in `after`; it is gone: the same slot, kept inside `after`.
std::size_t Follow(const std::vector<Entry>& before, std::size_t cursor, const std::vector<Entry>& after);

// The game's own name of the slot's enemy: the label in ActorMsg/Enemy.msbt (every language's Mals pack), the
// enemy's actor name + "_Name" ("Enemy_Stalchild_Name": "Stalchild" in USen, the same label in JPja and the rest;
// read from the 1.1.1 romfs, with Enemy_Moblin_Name, Enemy_Stalfos_Name and Enemy_Wolfos_Name). Link: empty (the
// glue shows the player's own name).
std::string NameLabel(const Entry& e);

// The strip as one line on the game's own banner (SimpleInfo_00, CoopNativeUi::HoldBanner, the path the down but
// not out line uses) until the ShortCut_01 screen of the native step shows it: the slot under the cursor in
// brackets with its neighbours, and where it is ("Link  [ Stalchild ]  Moblin  2/3"). A slot's word is its form
// actor's name after "CoopForm_" ("Stalchild"), Link "Link" (English only: the game's own name, NameLabel, is the
// native step's). An empty strip or a cursor past it: empty.
std::string ShownName(const Entry& e);
std::string BannerLine(const std::vector<Entry>& entries, std::size_t cursor);
// The same with each slot's word (ShownName, English) put through `word` (the i18n's Tr; review-a105-4 c).
std::string BannerLine(const std::vector<Entry>& entries, std::size_t cursor,
                       const std::function<std::string(std::string_view)>& word);

// The game's own names of the forms (A #105 01:35: the strip shows each kind as the game names it, not its actor's
// word "IronKnuckle_Black"): tools/puppet_pack/enemy_forms.py NAMES_FILE, coop_form_names.txt beside
// coop_puppet.json, written at pack time from each romfs/Mals/<code>.Product.<n>.sarc.zs ActorMsg/Enemy.msbt label
// <enemy>_Name (the player's own romfs; nothing of the game is in this file). Form actor -> Mals code ("USen",
// "JPja", "EUfr" ...) -> the name, UTF-8.
using FormNames = std::map<std::string, std::map<std::string, std::string, std::less<>>, std::less<>>;
// The file's text: "<actor>\t<code>\t<name>" lines (a CR before the line end dropped); any other line is skipped.
FormNames ParseFormNames(std::string_view text);
// The Mals archive of a game language code (language.txt / HOS_LANGUAGE, as CoopI18n reads it: "en-US", "ja", "fr",
// "zh-Hans" ...; any case): en/en-US USen, en-GB EUen, ja JPja, fr EUfr, fr-CA USfr, de EUde, it EUit, es EUes,
// es-419 USes, nl EUnl, ru EUru, pl EUpl, pt/pt-BR USpt, ko KRko, zh-CN/zh-Hans/zh CNzh, zh-TW/zh-HK/zh-Hant TWzh
// (the archives the romfs has: the same 16). A code with more parts ("fr-FR", "zh-Hans-CN") takes its first two,
// then its first; unknown: empty.
std::string_view MalsFor(std::string_view game_code);
// `actor`'s game name in the game's language (`game_code`): the native banner draws with the font set the game
// loaded for that language, so its letters are there. Not in the file for that language: its USen, then EUen name;
// none: empty.
std::string GameName(const FormNames& names, std::string_view actor, std::string_view game_code);
// The banner line with each kind's slot as its GameName; a slot with none (an older pack without the file) and
// Link: their word (ShownName) through `word`, as above. `fits` (none: anything fits): whether a line fits the
// banner (CoopNativeUi::Width <= kBannerWidth); when the whole line does not, the left neighbour is left out, then
// the right one too, never the slot under the cursor nor where it is.
std::string BannerLine(const std::vector<Entry>& entries, std::size_t cursor,
                       const std::function<std::string(std::string_view)>& word, const FormNames& names,
                       std::string_view game_code, const std::function<bool(std::string_view)>& fits = nullptr);

// A slot's word as the strip shows it: a kind's GameName in `game_code` when the pack has one (the game's own text,
// never through `word`), else its ShownName through `word` (none: English); Link: ShownName through `word`.
// design-form-unlock-counts: an entry that ShowsCount gets two spaces and "kills/needed" ("Wolfos  2/8": digits and
// "/" only, nothing to translate).
std::string SlotName(const Entry& e, const std::function<std::string(std::string_view)>& word, const FormNames& names,
                     std::string_view game_code);

// Row 342 P-MENU (reports/forms-design-342.md section 4): the native swap screen CoopFormSwap_00
// (tools/puppet_pack/form_swap_ui.py, hookshot/src/coop_form_swap_screen.h), the game's item choice layout ShortCut_01
// with kSwapSlots slots of the game's PaItemBtn_00 in a row (form_swap_ui.SLOTS), the middle one under the list's
// fixed cursor. The list slides under the cursor: each move shows the next entries in the same slots. The name under
// the cursor goes in the list's T_Text_00 (the game's item choice shows only that one name).
inline constexpr std::size_t kSwapSlots = 7;
inline constexpr std::size_t kSwapMiddle = kSwapSlots / 2;
inline constexpr int kNoEntry = -1;
// Which entry each slot shows for `count` entries and the cursor at `cursor`: slot kSwapMiddle the cursor's, the
// others its neighbours in order; kNoEntry past either end (that slot hidden). count 0 or a cursor past it: none.
std::array<int, kSwapSlots> SwapWindow(std::size_t count, std::size_t cursor);
// What the open swap screen shows, from the glue (coop_enemy_forms_game.h StripView).
struct SwapView {
    std::size_t cursor = 0;
    std::vector<std::string> names;    // SlotName of every entry, Link first
    std::vector<std::string> actors;   // each entry's picture: its form actor (P-ICONS), Link's LinkPicture
    std::array<int, kSwapSlots> slots{};   // SwapWindow(names.size(), cursor)
    bool operator==(const SwapView&) const = default;
};
// build-forms-link-slot-picture-0145 (design-trial-pictures-0145 job C): Link's slot's picture, the game's own icon
// of what he wears: a child Obj_Armor_Child_Normal; an adult his worn tunic's icon (Armor_Adult_Normal / _Goron /
// _Zora, the tunic's actor name), Armor_Adult_Normal when the worn name is none or not one of the three. The game's
// icon as it is (it does not follow the mod's tunic colours).
std::string_view LinkPicture(bool child, std::optional<std::string_view> armor);
// `link_picture`: the picture of Link's entry (the one with no form actor; LinkPicture); empty: none.
SwapView MakeSwapView(const std::vector<Entry>& entries, std::size_t cursor,
                      const std::function<std::string(std::string_view)>& word, const FormNames& names,
                      std::string_view game_code, std::string_view link_picture = {});

// The entry the player is now (`enemy` empty or not in the strip: Link, 0).
std::size_t IndexOf(const std::vector<Entry>& entries, std::string_view enemy);

// The pad bits the strip takes from the game (the glue clears Out::eat_mask; hookshot's pad bits:
// coop_pause_tab.h kPadB, kPadLeft, kPadUp, kPadRight, kPadDown, and the left stick's direction bits; the stick
// presses are Longshot's B_LS = 4 / B_RS = 5, ls32-src/host/nn_hid.c:51, the word's bit i = button i, :1442).
namespace pad {
inline constexpr std::uint64_t a = 1ull << 0;   // (hookshot/src/coop_pause_tab.h kPadA)
inline constexpr std::uint64_t b = 1ull << 1;
inline constexpr std::uint64_t stick_l = 1ull << 4;  // the left stick pressed in (the default forms button)
inline constexpr std::uint64_t stick_r = 1ull << 5;  // the right stick pressed in
inline constexpr std::uint64_t left = 1ull << 12;
inline constexpr std::uint64_t up = 1ull << 13;
inline constexpr std::uint64_t right = 1ull << 14;
inline constexpr std::uint64_t down = 1ull << 15;
inline constexpr std::uint64_t stick_l_dirs = 0xFull << 16;
inline constexpr std::uint64_t stick_r_dirs = 0xFull << 20;  // (coop_enemy_forms_game.h pad::stick_r_dirs)
inline constexpr std::uint64_t kDpad = left | up | right | down;
// While the hold is the strip's (open, or closed by B / A with the stick still held in): these and the opener's own
// bit (design-form-buttons-0143: CoopEnemyForms::OpenerBit, StripPad::opener_bit); the other stick's press is not
// kept (it never was: R3 with the left stick opener, L3 with the right one).
inline constexpr std::uint64_t kEatenWhileOpenBase = a | b | kDpad | stick_l_dirs | stick_r_dirs;
constexpr std::uint64_t EatenWhileOpen(std::uint64_t opener_bit) { return kEatenWhileOpenBase | opener_bit; }
// The buttons that stay kept from the game after the strip let them go, until each is let go (a D-pad Right still
// held when the stick is let go must not reach the game as a new press: forms-strip-fix, Navi's talk on rc17).
inline constexpr std::uint64_t kKeptUntilLetGo = a | b | kDpad;
}  // namespace pad

// The pad as the strip reads it: what is held this read.
struct StripPad {
    bool opener = false;  // the forms button held in (design-form-buttons-0143: the left stick by default, or the right)
    bool other = false;   // the OTHER stick held in (R3 with the left stick opener, L3 with the right): no open while held
    std::uint64_t opener_bit = pad::stick_l;  // the opener's pad bit (CoopEnemyForms::OpenerBit): the one kept
    bool down = false;    // D-pad Down (the game's and OOTRR's; moves nothing, kept only while the open strip has it)
    bool left = false;    // D-pad Left
    bool right = false;   // D-pad Right
    bool up = false;      // D-pad Up (forms-strip-fix: kept from the game with the rest of the D-pad)
    bool cancel = false;  // B
    bool select = false;  // A (P-MENU: a new press while open takes the slot under the cursor, as the guide says)
    float stick_x = 0;    // the left stick, -1 left .. 1 right
    float stick_rx = 0;   // the right stick, -1 left .. 1 right (row 467: moves the open strip too)
    float stick_ry = 0;   // the right stick, -1 down .. 1 up (only to know it is back at the centre: Out::keep_right)
};


// Row 483: the game gets the stick press only while it is really held and the strip does not keep it (a press the
// pad did not have reads as Event.module HoldLSPush = hide the text box, so every talk hung with no text). `opener_bit`:
// the forms button's (design-form-buttons-0143).
constexpr bool StickToGame(bool held, std::uint64_t eat_mask, std::uint64_t opener_bit = pad::stick_l) {
    return held && (eat_mask & opener_bit) == 0;
}

// Hold the forms button in to open (the left stick by default, or the right one: design-form-buttons-0143, StripPad::
// opener_bit; read "the stick" below as that button), move with the right stick (or the D-pad / left stick), let go to
// take: the game's own
// equipment swap (row 467, owner 12-04; its R item choice shows while R is held, ls32-src/host/oot_menu.c:436).
// The button: design-ootrr-buttons 2.5 / 4.3 (owner 12-04 "holding the left stick down"). One Step per pad read.
//
// - The D-pad is never the opener: as plain Link (and with the strip closed) no D-pad bit is touched, so the game's
//   four D-pad actions and OOTRR's holds (D-pad Up: next mask, D-pad Down: other boots) work as with no co-op.
// - Not armed (CoopEnemyForms::StickArmed false: a menu, an event, adult Link, forms off, nothing to take): the stick
//   press is the game's as it comes (events: its hide-the-text-box hold), an open strip closes with no pick. A hold
//   that began armed stays kept from the game until let go (B0: it would hide an event's text box).
// - Armed: the stick press is kept from the game from the hold's first read until let go (no game action reads it in
//   free play, design-ootrr-buttons B0). A tap does nothing. Held kOpenMs the strip opens on `open_on`
//   (design-form-unlock-counts 4.3 quick swap: the glue gives Link's slot in a form, so back to Link is hold and let
//   go; the last form's slot as Link, so the last form is hold and let go). The other stick pressed in before it opens: the hold is the game's (R3
//   / R1: OOTRR's Spawn enemies chord), never an open. In a form with nothing else to take, the hold is back to Link.
// - After the strip's hold: A, B and the D-pad that the open strip kept from the game stay kept until each is let go
//   (pad::kKeptUntilLetGo), so a button still held at the let go is never a new press.
// - Open (only while the stick stays held in): D-pad Left / Right or a stick past kStickOn (the right one, row 467, or
//   the left; back under kStickOff = centred) step the cursor; held, again after kRepeatFirstMs, then every kRepeatMs
//   (the D-pad first when both); it stops at both ends, as the game's list. A, B, the D-pad and both sticks are ours
//   while it is open. Letting go of the stick takes the slot under the cursor (a pick only when it is not the
//   current one); so does a new press of A (P-MENU: the screen's Select guide shows the A letter); a new press of B
//   closes it with no pick (a B / A already held when it opened must be let go first, review-a105-4); the rest of a
//   hold that closed it is ours. A slot on the way (`locked`, design-form-unlock-counts) is never taken: a let go on it
//   closes with no change, A on it does nothing (the strip stays open); both say `refused`.
// - The camera (fix-owner8-swap-camera): the right stick is kept from the game from an armed hold's first read until
//   the hold ends, and then until the stick is back under kStickOff (Out::keep_right).
class Strip {
public:
    static constexpr std::uint64_t kOpenMs = 500;  // CoopEnemyForms::HoldToggle::kHoldMs: the hold the owner has
    static constexpr std::uint64_t kRepeatFirstMs = 400;
    static constexpr std::uint64_t kRepeatMs = 150;
    static constexpr float kStickOn = 0.5f;
    static constexpr float kStickOff = 0.3f;

    struct Out {
        bool eat = false;           // this hold is the strip's (open, or closed by B / A with the stick still
                                    // held in): the glue keeps both sticks' moves from the game too
        std::uint64_t eat_mask = 0; // the pad bits the glue keeps from the game this read (pad::EatenWhileOpen
                                    // while `eat`; the opener's bit for an armed hold; kKeptUntilLetGo after)
        bool open = false;          // the strip shows
        bool opened = false;        // it opened this read
        bool closed = false;        // it closed this read (with or without a pick)
        const char* closed_by = ""; // why, for the log (forms-p0-452): "let go", "A", "B", "not armed",
                                    // "the form ended" / "a form started" (design-fix-496 F2)
        bool moved = false;         // the cursor moved this read (the game's cursor sound)
        std::size_t cursor = 0;     // the slot under the cursor (open only)
        std::optional<std::size_t> pick;  // take entries[*pick] now
        bool refused = false;       // a let go / A on a slot on the way (locked): no change (for the log)
        bool keep_right = false;    // the glue keeps the right stick's axes from the game (the camera) this read:
                                    // fix-owner8-swap-camera, see Step
    };

    // `count`: the strip's slots now (StripEntries' size, Link counted); `in_form`: a form is on; `current`: its slot
    // (IndexOf; 0 when it is not listed, e.g. its unlock went away: then every slot, Link too, is a change).
    // `open_on`: the slot it opens on (past the end: the last); `locked[i]`: slot i is on the way (none: no slot is).
    Out Step(const StripPad& p, std::uint64_t now_ms, bool armed, std::size_t count, bool in_form,
             std::size_t current, std::size_t open_on = 0, const std::vector<bool>& locked = {});

    bool Open() const { return open_; }
    // The glue rebuilt the strip under an open cursor (Follow): put the cursor on that slot.
    void Keep(std::size_t cursor) { cursor_ = cursor; }

private:
    enum class Dir : std::int8_t { none = -1, left = 0, right = 1 };
    bool Move(int step, std::size_t count);
    void Close();
    Out Decide(const StripPad& p, std::uint64_t now_ms, bool armed, std::size_t count, bool in_form,
               std::size_t current, std::size_t open_on, const std::vector<bool>& locked);

    std::optional<std::uint64_t> since_ms_;  // the stick held in since (armed)
    bool spent_ = false;     // this hold opened, closed or began unarmed: not counted again until let go
    bool ours_ = false;      // the strip's (open, or this hold opened / closed it, or turned a form back): not the game's
    bool open_ = false;
    std::size_t cursor_ = 0;
    Dir held_dir_ = Dir::none;  // the D-pad direction held, for the repeat
    std::uint64_t next_repeat_ms_ = 0;
    bool stick_out_ = false;    // the stick is past kStickOn (until back under kStickOff)
    bool cancel_held_ = false;  // B was held at the last read while open (a close needs a new press)
    bool select_held_ = false;  // A was held at the last read while open (a pick needs a new press)
    bool stick_ours_ = false;  // this hold of the stick press is kept from the game (began or went on armed), until let go
    bool game_hold_ = false;   // this hold is the game's (began unarmed, or R3), until let go
    bool open_in_form_ = false;  // design-fix-496 F2: `in_form` when it opened (a change closes it with no pick)
    std::uint64_t kept_ = 0;          // pad::kKeptUntilLetGo bits kept from the game, until each is let go
    bool right_kept_ = false;         // the right stick is kept from the camera until back under kStickOff (Step)
};

// test-owner-fix-revert-proof-0141: what OnPad (coop_enemy_forms_game.cpp) keeps of the sticks from the game after a
// Strip::Step, moved here unchanged. `armed` (OnPad's armed branch): an eaten hold keeps both sticks (the hold is the
// strip's: row 467); in both branches Out::keep_right keeps the right stick, the camera's (fix-owner8-swap-camera).
inline void StickToGame(const Strip::Out& o, bool armed, std::int32_t stick[4]) {
    if (armed && o.eat) {
        stick[0] = stick[1] = 0;
        stick[2] = stick[3] = 0;
    }
    if (o.keep_right) stick[2] = stick[3] = 0;
}

}  // namespace CoopEnemyFormsUi
