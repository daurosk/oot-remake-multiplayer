// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage: the pick-of-3 screen (reports/design-rogue-levelup.md section 2; phase P0), hidden: only with
// LICHII_COOP_ROGUE_DEV=1, no menu row. Without it nothing here runs (the pad and chat lines go on as before) and the
// screen is never made (coop_rogue_screens.h: its row has no LifetimeGroup).
//
// The pack's CoopRoguePick_00 (tools/puppet_pack/rogue_ui.py) is the game's item choice layout ShortCut_01 (its list
// part Pa_SlideListB_00 with the fixed cursor, arrows and the name T_Text_00; the Select / Back guides) with 3 slots
// Pa_RogueSlot_00..02 of the game's PaItemBtn_00 in a row (the middle one under the cursor) and two lines of the game's
// text Pa_RogueLine_0 (heading) / Pa_RogueLine_1 (timer), on a screen of the banner's class UISimpleInfoScreen (reads
// no pad, fills nothing). Screen opens it (vtable slot 5), writes it each frame on the game's thread from the pick's
// View (coop_rogue_pick.h: the 3 offers rotated so the cursor's sits in the middle) and closes it (slot 6); found by
// the class's vtable AND our own pane Pa_RogueSlot_00 (no game screen has it); never a screen not ours.
//
// Dev (P0): "/rogue pick" in the chat box (never sent), or L + R + D-pad Up held 1 s, queues a pick of 3 offers rolled
// from a 6-row dev table (CoopRogueLevel::Roll); the screen is made, then opened; Left / Right turn it, A takes the
// offer: 'rogue: pick <i> <id> <name>' in the log, it closes, the pad is Link's again once A is let go, and the screen
// is unloaded. Link stands still while it is open (every button and both sticks held). At timer 0 the auto-pick.
//
// P4 (design-rogue-levelup row P4; reports/read-rogue-icon-set.md section 1):
//  - Pictures: each slot's Pa_ReplaceIcon_00 gets the game's own icon object pair, made as the item choice makes them
//    (addr::kIconPartMake on a 0x40 part whose +0x20 is the part layout holding P_ReplaceIcon_00: it makes the picture
//    and its shadow, P_ReplaceIconSh_00) and set as the item choice's fill sets them (addr::kIconPartSet: "<name>" and
//    "<name>_Sh" from UI/Tex/Icon, the game's texture load; hidden until loaded). The offer's icon name: PictureOf (only
//    names of the game's 128 icons; every row has one, a stand-in where the game has no fitting icon: fault 12).
//    Both functions' first words are checked (addr::kIconWords): another word = no pictures, said once. The objects are
//    made once per layout in the UI screens' heap (fault 9) and dropped (never called again) when the layout changes or the
//    screen is made again (ForgetPictures); a load sets their names again (DropPictures).
//  - Guides: B "Skip" (the Back guide's words, Pa_Guide_02), X "Reroll (n)" in the Sort guide (A_Guide_00 >
//    Pa_Guide_01, the pack stores it hidden; its letter set to X) shown while rerolls are left, in the place of the
//    heading line Pa_RogueLine_0 (hidden meanwhile). The level and the time are on line 1.
// design-rogue-weapon-upgrades-0144 (W1b): what the offer under the cursor does (View::about) is the heading, else
// "Choose one"; while the X guide has the heading's place it is on line 1 with the time, in the level's place, so it is
// always on the card. The game's line draws past its 1000-wide box (coop_party_hud.h kLabelLeft's note).
#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_native_icon.h"
#include "coop_native_ui.h"
#include "coop_rogue_pick.h"
#include "coop_rogue_screens.h"

namespace CoopRoguePickUi {

inline constexpr const char* kScreen = "CoopRoguePick_00";
inline constexpr const char* kOwnPane = "Pa_RogueSlot_00";   // only our layout has it (how the screen is found)
inline constexpr const char* kNamePath = "Pa_SlideListB_00/T_Text_00";
inline constexpr const char* kArrowLeftPath = "Pa_SlideListB_00/N_Arrow_00";
inline constexpr const char* kArrowRightPath = "Pa_SlideListB_00/N_Arrow_01";
inline constexpr const char* kSlotPicture = "N_ReplaceIcon_00";
inline constexpr const char* kSlotCount = "N_Num_00";
inline constexpr const char* kSlotIconPath = "Pa_ReplaceIcon_00/P_ReplaceIcon_00";   // (under a slot: its picture)
inline constexpr const char* kRerollGuide = "A_Guide_00";
inline constexpr const char* kRerollText = "Pa_Guide_01/T_Guide_00";
inline constexpr const char* kRerollLetter = "Pa_Guide_01/T_Icon_00";
inline constexpr const char* kSkipText = "Pa_Guide_02/T_Guide_00";
inline constexpr const char* kLetterX = "\xEE\x81\x82";   // U+E042, the X button's letter (docs/game-ui.md)

namespace addr {   // (offsets from main, build e0f3ccfa; reports/read-rogue-icon-set.md section 1)
inline constexpr std::uint64_t kIconPartMake = 0xa37320;   // (part 0x40 with +0x20 the layout, heap): +0x30/+0x38
inline constexpr std::uint64_t kIconPartSet = 0xa737e0;    // (part, &(const char*) name, hide, pouch)
inline constexpr std::uint64_t kIconPart = 0x40, kIconLayoutAt = 0x20, kIconAt = 0x30, kIconShadowAt = 0x38;
inline constexpr std::array<std::pair<std::uint64_t, std::uint32_t>, 4> kIconWords{{
    {0xa37320, 0xd503237f}, {0xa37324, 0xa9bc7bfd},   // pacibsp; stp x29, x30, [sp, #-0x40]!
    {0xa737e0, 0xd503237f}, {0xa737e4, 0xd10343ff},   // pacibsp; sub sp, sp, #0xd0
}};
}  // namespace addr

// The game's icon name an offer shows (row id, the level it would become); "" none.
std::string_view PictureOf(std::uint8_t id, int level);
// design-trial-pictures-0145 (section 3.1): the pack-made pictures (tools/puppet_pack/pick_icons.py writes them as
// UI/Tex/Icon/<name> from the player's own romfs and lists the names in coop_puppet.json "pick_icons"). Local only:
// offers travel as ids, each player's card picks its own picture (nothing on the wire).
inline constexpr std::string_view kMadeHeartContainer = "CoopPick_HeartContainer";   // 0xE1, heart_vessel
inline constexpr std::string_view kMadeHeart = "CoopPick_Heart";                     // 0xF1 Heart Refill
inline constexpr std::string_view kMadeMagicJarSmall = "CoopPick_MagicJar_Small";    // 0xF2 Magic Refill
inline constexpr std::string_view kMadeMagicJarLarge = "CoopPick_MagicJar_Large";    // magic_font
inline constexpr std::array<std::string_view, 4> kMadeNames{kMadeHeartContainer, kMadeHeart, kMadeMagicJarSmall,
                                                            kMadeMagicJarLarge};
// The names a coop_puppet.json lists in "pick_icons" (parsed as CoopTalkMarks::PackMarks parses its list); none without
// the key, with a value that is not a list, or with a broken list.
std::vector<std::string> PackPictures(std::string_view manifest);
// The picture an offer shows: the row's made name when `pack` lists it, else PictureOf (the stand-in). A listed name
// that is no made name of ours changes nothing.
std::string_view PictureFor(std::uint8_t id, int level, const std::vector<std::string>& pack);
// The made names of ours `pack` lists, in kMadeNames order.
std::vector<std::string> MadeIn(const std::vector<std::string>& pack);
// 'rogue: pick screen: pack pictures N of 4 (<names>)' or '... 0 of 4 (older pack: stand-ins)'.
std::string PackLine(const std::vector<std::string>& pack);
// This start's pack list (set once by the module, coop_hookshot.cpp NativeStep; empty until then: the stand-ins).
void SetPack(std::vector<std::string> pack);
std::vector<std::string> Pack();
// A row with no picture (an id of another version): its log line the first time it is offered, then "" (any thread).
std::string NoPictureLine(std::uint8_t id, std::string_view name);
inline constexpr int kLines = 2;
// The widest card line (CoopNativeUi::Width, hundredths of an em): 3000 of the 3840-wide layout, 60 an em at the line's
// full size (coop_party_hud.h kLabelEm 45 at scale 0.75).
inline constexpr std::size_t kLineWidth = 5000;
std::string SlotPath(int slot);                     // "Pa_RogueSlot_01"
std::string LineText(int line, int box);            // "Pa_RogueLine_1/T_Text_00" (box 0) or ".../T_Text_01"

// What one frame writes (pure, tested).
struct Shown {
    std::array<bool, CoopRoguePick::kSlots> slots{};
    bool arrows = false;
    std::string name;                               // under the cursor
    std::array<std::string, kLines> lines;          // heading or caption, level (or caption) + timer
    std::array<std::string, CoopRoguePick::kSlots> pictures;   // the game's icon names ("" none)
    std::string reroll;                             // the X guide's words ("" : no rerolls left, guide hidden)
    std::string skip;                               // the B guide's words
    bool operator==(const Shown&) const = default;
};
Shown ShownFor(const CoopRoguePick::View& v);

// The screen's fill (the game's thread only).
class Screen {
public:
    // Each frame: `screen` the live screen (0: none), `shown` what it shows (none: closed). Opens, fills, closes.
    void Step(CoopNativeUi::Game& game, std::uint64_t screen, const std::optional<Shown>& shown);
    bool IsOpen() const { return open_; }
    // A load came: the panes found again and the pictures' names set again; the picture objects (made in the UI
    // screens' heap, CoopNativeIcon::UiHeap) kept while the layout is the one they were made on (fault 9d: the game never
    // frees them, so each make is a leak).
    void DropPictures();
    // The screen was made again or unloaded: the picture objects are never called again; made anew on the next fill.
    void ForgetPictures();
    std::vector<std::string> TakeLines() { return std::exchange(lines_, {}); }

    static constexpr std::size_t kPathBytes = 128;
    static constexpr std::size_t kOutAt = kPathBytes;
    static constexpr std::size_t kTextsAt = kPathBytes + 16;
    static constexpr std::size_t kTextBytes = 128;
    static constexpr std::size_t kTexts = 16;
    static constexpr std::size_t kBlockBytes = kTextsAt + kTexts * (sizeof(CoopNativeUi::Ref) + kTextBytes);
    static_assert(CoopNativeIcon::kScratchBytes <= kPathBytes, "FitTile's scratch is the path's room");

private:
    std::uint64_t Path(CoopNativeUi::Game& game, std::uint64_t layout, const std::string& path);
    bool SetText(CoopNativeUi::Game& game, std::uint64_t pane, const std::string& text);
    bool Fill(CoopNativeUi::Game& game, std::uint64_t screen, const Shown& s, bool all);
    void Say(const std::string& line);
    std::uint64_t PathOut(CoopNativeUi::Game& game, std::uint64_t layout, const std::string& path, std::uint64_t& out);
    std::uint64_t NextText();
    void MakePictures(CoopNativeUi::Game& game, std::uint64_t layout);
    bool SetPicture(CoopNativeUi::Game& game, std::size_t slot, const std::string& name);

    std::uint64_t block_ = 0, layout_ = 0;
    std::array<std::uint64_t, CoopRoguePick::kSlots> slot_{}, picture_{}, count_{};
    std::array<std::array<std::uint64_t, 2>, kLines> line_{};
    std::uint64_t name_ = 0, left_ = 0, right_ = 0;
    std::array<std::uint64_t, CoopRoguePick::kSlots> icon_part_{};
    std::uint64_t pictures_on_ = 0;   // the layout icon_part_ were made on (0: none made)
    std::array<std::string, CoopRoguePick::kSlots> icon_name_;
    std::uint64_t reroll_guide_ = 0, reroll_text_ = 0, reroll_letter_ = 0, skip_text_ = 0, heading_ = 0;
    int icons_ok_ = -1;   // the functions' words: -1 not read yet, 0 another, 1 as checked
    bool refill_ = false;
    bool open_ = false;
    bool close_due_ = false;   // closed for us, its screen not found again yet: shut once it is
    std::uint64_t open_screen_ = 0;
    std::optional<Shown> shown_;
    std::size_t next_text_ = 0;
    std::vector<std::string> lines_, said_;
};

// The dev trigger, the pick and the screen together. OnPad from the pad's thread; Request from the chat box's; Step on
// the game's thread (all under one lock).
class Dev {
public:
    void Request();                                 // a pick asked (chat line or chord)
    void Notice(std::string line);                  // a line for the player
    void Say(std::string line);                     // a line for the log and the player
    std::uint64_t OnPad(std::uint64_t buttons, std::int32_t stick[4], std::uint64_t now_ms);
    void Step(CoopNativeUi::Game& game, std::uint64_t now_ms, std::string_view build, bool solo);
    std::vector<std::string> TakeLines();
    std::vector<std::string> TakeNotices();         // lines for the player (the module's LocalNotice)
    bool TakeHeapAsk();
    CoopRogueScreens::State ScreenState();
    bool Busy();                                    // a pick open or waiting, or the screen still made

private:
    void Chosen(const CoopRoguePick::Chosen& c);
    CoopRoguePick::Pick DevPick(int level, std::uint32_t reroll, std::string& ids);

    std::mutex mutex_;
    CoopRoguePick::Picker picker_;
    CoopRogueScreens::Lifetime life_{kScreen, kOwnPane};
    Screen screen_;
    int requests_ = 0, level_ = 1;
    std::uint64_t chord_since_ = 0;
    bool chord_fired_ = false;
    std::uint64_t seed_ = 0x5eed;
    std::vector<std::string> lines_;
    std::vector<std::string> notices_;
};

inline constexpr std::uint64_t kChordMs = 1000;
inline constexpr std::uint64_t kPadL = 1ull << 6, kPadR = 1ull << 7, kPadUp = 1ull << 13;

// LICHII_COOP_ROGUE_DEV=1 (read once).
bool DevOn();
// The chat box's line: true when it was a /rogue command (done here, not sent). Always false without the dev switch.
// '/rogue pick' and '/rogue offer <id>' only; any other line false (the hook's /rogue commands take it).
bool OnChat(const std::string& text);
// '/rogue offer <id>' (tooling-test-rogue-offer-0144): <id> as a card row id, 1-255 in decimal; nullopt for anything else.
std::optional<std::uint8_t> OfferId(std::string_view arg);
// The card '/rogue offer' put in my NEXT pick's offer (a run's level-up pick, or the dev /rogue pick), handed over once:
// 0 none. Only ever set with the dev switch.
std::uint8_t TakeForced();
// The pad chain's step (coop_hookshot.cpp hos_coop_pad, before the forms' OnPad): as it came without the dev switch.
std::uint64_t OnPad(std::uint64_t buttons, std::int32_t stick[4], std::uint64_t now_ms) noexcept;
// NativeStep's step: nothing without the dev switch. Returns true when the screens' heap should be read now.
bool Step(CoopNativeUi::Game& game, std::uint64_t now_ms, std::string_view build, bool solo);
Dev& TheDev();

}  // namespace CoopRoguePickUi
