// SPDX-License-Identifier: GPL-3.0-or-later
// The other players' name tags as the game's own balloons (BalloonMessage_00, the "Hey!" balloons over NPCs), not
// drawn by the overlay. docs/game-ui.md "The balloons" has the screen, its 16 parts and how a pane is moved and shown.
//
// Each frame on the game's thread (the frame hook): the overlay's name tag points (CoopHook::Markers, the game's
// camera) become points of the game's layout, the nearest 15 players get one balloon part each, from the last part
// down (the game takes its own from the first), with the name in the part's T_Text_00 (our text in a block of the
// game's own memory: the text box keeps the pointer), the player's colour on that text and the part's root pane moved
// there and shown. Parts we no longer need are hidden again. Nothing is drawn: no edge arrows, no dots (a player off
// screen has no tag, as an NPC off screen has no balloon).
//
// Split for tests (tests/hookshot/native_tags_test.cpp): the plan (Clean, LayoutPoint, PlanParts) is pure; the game
// steps go through the Game interface.
#pragma once

#include "coop_show_step.h"
#include "coop_text_slots.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace CoopNativeTags {

// Offsets in main (main build e0f3ccfaf50065ae; main is at CoopRuntime::MainBase(), 0x80020000 on Longshot). Each was
// read again on 1.1.1's main (native-tags-01112, tools/game_scan + a disassembly): f_8022a3e0 is the pane mover below,
// f_807906c0 makes the 16 parts (part 0 is the layout's own Pa_BalloonMessage_00, 1 to 15 copies of it), f_80235ec0
// (the balloons' projection) returns the point as NDC x 1920, y x 1080: the layout's canvas is 3840 x 2160, centre 0.
namespace addr {
inline constexpr std::uint64_t kBalloonVtable = 0x84c042e8 - 0x80020000;  // UIBalloonMessageScreen
inline constexpr std::size_t kParts = 16;
inline constexpr std::uint64_t kPartTable = 0xc60;    // screen+: 16 part objects, 0x20 apart (f_807906c0)
inline constexpr std::uint64_t kPartStride = 0x20;
// Row 430: a part's record (screen + kPartTable + i * kPartStride) has the part object at +0 and, at +0x18, a byte
// the game sets while one of its own balloons (an NPC's speech bubble) has the part: the balloon step f_8022b900
// clears it through the balloon's record pointer when that balloon ends (0x8022bc48: ldur x8,[x12,#-0x88];
// strb wzr,[x8,#0x18]). We set it on the parts our tags hold, so the game does not hand one to an NPC's bubble.
inline constexpr std::uint64_t kPartTaken = 0x18;
// The text box (*(*(pane+8)+8) of a text pane) keeps the pointer of the text it shows here (f_80459680).
inline constexpr std::uint64_t kTextBoxText = 0xf0;
inline constexpr std::uint64_t kScreenLayout = 0x28;  // screen+: its layout
inline constexpr std::uint64_t kPartRootPane = 0x80229650 - 0x80020000;  // (part + 0x40) -> the part's root pane
inline constexpr std::uint64_t kPaneShow = 0x8022aea0 - 0x80020000;      // (pane, 0/1)
inline constexpr std::uint64_t kPaneMarkA = 0x815457d0 - 0x80020000;     // what f_8022a3e0 calls after a move
inline constexpr std::uint64_t kPaneMarkB = 0x8154d540 - 0x80020000;
inline constexpr std::uint64_t kPaneByName = 0x8078e2b0 - 0x80020000;    // (layout, name) -> pane or 0
inline constexpr std::uint64_t kSetPaneText = 0x8045b970 - 0x80020000;   // (layout, name, &ref, 1, 0)
inline constexpr std::uint64_t kTextColour0 = 0x8152c740 - 0x80020000;   // (textbox, const float rgba[4])
inline constexpr std::uint64_t kTextColour1 = 0x8152c810 - 0x80020000;
inline constexpr std::uint64_t kMalloc = 0x14c6c90;                     // (bytes) -> guest memory
inline constexpr std::uint64_t kPaneXY = 0x6c;     // pane+: f32 x, y (the translation f_8022a3e0 sets)
inline constexpr std::uint64_t kPaneFlags = 0xa8;  // pane+: u32; bit 8 a pane placed elsewhere, bit 20 tell the layout
// A balloon part is a layout with its own open state (part+0x3a: 0 closed, 2 open, 3 closing; its in and out
// animations at part+0x8 / +0x10). The balloon step f_8022b900 opens a closed part with f_80020d00(part, 0, 0, 1,
// part+0x30 != 0) and closes one with f_80220320(part, 0, 0, 1), and shows or hides the part's root pane itself only
// when the part has neither animation. A part only shown, never opened, stays closed and is not seen (nametags-300,
// 0.12.0: "1 shown" in the log, no tag in the shots). The same step shows the screen's own root pane
// (f_80229650(layout+0x40), layout at screen+0x28) only while one of its NPC balloons is in front of the camera, and
// leaves it as it was when it has none.
inline constexpr std::uint64_t kLayoutOpen = 0x80020d00 - 0x80020000;    // (part, 0, 0, 1, part+0x30 != 0)
inline constexpr std::uint64_t kLayoutClose = 0x80220320 - 0x80020000;   // (part, 0, 0, 1)
inline constexpr std::uint64_t kLayoutState = 0x3a;   // part+: u8, 0 closed, 2 open, 3 closing
inline constexpr std::uint64_t kLayoutAnims = 0x8;    // part+: two pointers, its in and out animations
inline constexpr std::uint64_t kLayoutOpenArg = 0x30; // part+: a pointer; set: the open's last argument is 1
inline constexpr std::uint64_t kUiManagerGot = 0x84c9e098 - 0x80020000;  // **this: the UI manager
inline constexpr std::uint64_t kUiCount = 0x8;     // manager+: u32
inline constexpr std::uint64_t kUiScreens = 0x10;  // manager+: the screen pointers
inline constexpr float kHalfWidth = 1920.0f, kHalfHeight = 1080.0f;   // the 3840 x 2160 canvas, from its middle
}  // namespace addr

// The module's view of the game: guest memory and calls on the game's thread.
class Game {
public:
    virtual ~Game() = default;
    virtual std::uint64_t MainBase() const = 0;
    virtual bool Read(std::uint64_t address, void* out, std::size_t size) = 0;
    virtual bool Write(std::uint64_t address, const void* in, std::size_t size) = 0;
    // x0..x4; nothing when there is no function there.
    virtual std::optional<std::uint64_t> Call(std::uint64_t function, const std::array<std::uint64_t, 5>& x) = 0;
    // x0 and a float in s0 (an animation stopped at a frame: coop_map_icons.cpp); nothing by default.
    virtual std::optional<std::uint64_t> CallFloat(std::uint64_t /*function*/, std::uint64_t /*x0*/, float /*s0*/) {
        return std::nullopt;
    }
    // Row 411: a steady clock in ms for the name slots' reuse (CoopTextSlots); 0: none (the steps alone).
    virtual std::uint64_t NowMs() { return 0; }
};

// A player's name as a game text may hold it: every byte below 0x20 (the game's tag byte 0x0E included) and DEL
// dropped, a bad UTF-8 sequence as '?', cut at a whole character within `max_bytes`.
std::string Clean(std::string_view utf8, std::size_t max_bytes);
inline constexpr std::size_t kNameBytes = 48;

// A name tag where the overlay put it: CoopHook::Marker's tag point in the scene's pixels (width x height).
struct Spot {
    std::string name;
    float x = 0.0f, y = 0.0f;  // the bottom centre of the name, from the top left, y down
    float alpha = 1.0f;
    std::uint32_t rgb = 0xFFFFFF;  // the player's colour
    // Row 341: after the name, kept whole (coop_talk_marks.h Suffix: " …", " ♪", " ×"; ours, already clean)
    std::string mark;
};
// Row 387 (owner: a name tag's text in its player's tunic colour, every tunic): the tunic the player's puppet wears,
// exactly (never lightened as the HUD's names, CoopDraw::Lifted): the Goron or Zora Tunic's cloth (`goron`, `zora`:
// their look's, else the game's own) when `armor` (PLAYER_EQUIP's tunic piece) is that tunic, else `kokiri` (the
// Kokiri tunic as painted on their puppet: CoopLook::PuppetTunic). 0xRRGGBB.
std::uint32_t TagColour(std::string_view armor, std::uint32_t kokiri, std::uint32_t goron, std::uint32_t zora);

// How Longshot draws the 2D screens on a picture of width x height (host/hos_wide_ui.c hos_wide_ui_tick, at the
// default HUD layout, "Screen's edges"): the UI projection's across and up rows times {qx, qy}. 16:9: {1, 1}. Wider
// (r = width / height over 16:9 * 1.001): {16/9 / r, 1}. Narrower (under 16:9 * 0.999): the HUD drawn at k = r / 1.5
// (1 from 3:2 up), {k * 16/9 / r, k}; local co-op's 8:9 half (patch 0047): {1.185, 0.593}. Longshot's speech bubble
// hook divides the game's own bubble point by them (nx2/oot_wide.py BUBBLE), so a balloon lands over its speaker.
std::array<float, 2> PictureScale(float width, float height);

// A scene pixel as a point of the game's layout: centre 0, y up, as the game's own speech bubbles are placed (the
// picture's edge at +-1920 / qx across and +-1080 / qy up: PictureScale; +-1920 x +-1080 at 16:9). Owner, local co-op
// 0.13.0 (8:9): the name tags were not over the players, pulled toward the middle by (0.84, 0.59): the 16:9 mapping.
std::array<float, 2> LayoutPoint(float x, float y, float width, float height);
// The picture's half size in the layout's units: {1920 / qx, 1080 / qy} (PictureScale; {1920, 1080} at 16:9).
std::array<float, 2> PictureHalf(float width, float height);

// The game has 16 balloon parts; one is left for its own NPCs.
inline constexpr std::size_t kMaxTags = addr::kParts - 1;
// One part per tag: spots come far to near (as CoopHook::Markers), so the nearest get parts first, from the last
// part down; at most kMaxTags. Spots with no name, no alpha or no finite point are left out; a point off the
// picture too (PictureHalf: a tag there would be off screen).
struct PartTag {
    std::size_t part = 0;  // 1..15
    std::string name;      // cleaned
    std::array<float, 2> at{};
    std::uint32_t rgb = 0xFFFFFF;
    int label = -1;        // (mod API v5) a mod's label: its index in PlanParts' `labels`; -1 a player's tag
};
// (mod API v5, design-mod-balloon-text-api) The mods' labels (coop_mod_labels.h) share the parts: after the tags, on
// the parts that are left, at most kMaxLabels in all. What became of each label in a plan or step:
inline constexpr std::size_t kMaxLabels = 8;
enum class LabelFate : std::uint8_t {
    shown,
    off_picture,   // its point is off the picture
    in_hud,        // its balloon would touch a co-op HUD panel and could not be moved out (Avoid)
    over_cap,      // no part left (the tags first, 8 labels at most, or the game had the part)
    bad,           // no text after Clean, no alpha, a point not finite
};
// tag-hud-0130: a tag never sits over a co-op HUD panel (the party HUD, the minimap): `keep_out` are those panels'
// boxes this frame; a tag whose balloon would touch one is moved just out of it (Avoid), or left out when it cannot be.
struct Box {
    float left = 0.0f, right = 0.0f, bottom = 0.0f, top = 0.0f;   // on the layout's canvas (centre 0, y up)
};
// (mod API v5) `labels` nearest first, after the tags: the same checks and Avoid as a tag, parts on down from where
// the tags stopped; `fates` (optional) gets one LabelFate per label. With no labels the plan is exactly the tags'
// alone.
std::vector<PartTag> PlanParts(const std::vector<Spot>& far_to_near, float width, float height,
                               const std::vector<Box>& keep_out = {}, const std::vector<Spot>& labels = {},
                               std::vector<LabelFate>* fates = nullptr);

// A pane as the game draws it, as a Box: its global matrix (pane+0x28, 3 x 4 by column: x axis [0] [1], y axis [3]
// [4], its place [9] [10] on the canvas, centre 0, y up; as coop::overlay::map::pane_point reads it) and its own size
// (pane+0x58 / +0x5c, docs/game-ui.md), taken around its place. Nothing for a matrix or size that is not finite, no
// size, or a box larger than the canvas (not believable: it would keep every tag out).
std::optional<Box> PaneBox(const float m[12], float w, float h);
// The same for a part of a pane: `w` x `h` around (`x`, `y`) in the pane's own units (a pane as wide as the picture
// whose pieces lie in one corner of it: the d-pad's).
std::optional<Box> PaneBox(const float m[12], float x, float y, float w, float h);

// A tag's balloon, measured on rc17's hand shot 368-A-moves-A.png (1280 x 720, so x3 on the canvas): the balloon of
// "B" is 70 x 42 px with its tail (210 x 126), its letters T_Text_00's 54 units an em (its layout, and
// a 16-letter name's pictures of 2026-12-23: 948 for its letters, 1082 with the balloon's ends).
// The balloon is not centred on the tag's point: it starts just right of it and grows to the right, all of it above
// the point. PaBalloonMessage_00: N_Position_00 (-10, 78) and N_Loop_00 (7, 16) in it, then the base W_CommonBase_00,
// anchored at its left, middle height, 256 x 176 with an empty rim round the 210 x 126 that shows.
inline constexpr float kTagWidthOne = 210.0f, kTagHeight = 126.0f, kTagEm = 54.0f, kTagMargin = 24.0f;
inline constexpr float kTagLeft = 20.0f, kTagBottom = 31.0f;   // from the point to the balloon's left end and bottom
// The balloon's width for a name (kTagWidthOne for "B", wider by the name's width in the game's font).
float TagWidth(const std::string& name);
// What a tag's balloon takes round its point (the point at 0, 0), kTagMargin more on every side.
Box TagReach(const std::string& name);
// Where a tag's point goes so its balloon is whole on the picture (`half`: PictureHalf) and clear of every box:
// unchanged when it already is; else moved in from the edge, and out of the boxes to the nearest point that keeps the
// balloon on the picture and out of all of them. Nothing (the tag left out) when there is no such place.
std::optional<std::array<float, 2>> Avoid(const std::string& name, const std::array<float, 2>& at,
                                          const std::vector<Box>& keep_out,
                                          std::array<float, 2> half = {addr::kHalfWidth, addr::kHalfHeight});

// A screen the UI manager has, by its vtable (main offset); 0 when none.
std::uint64_t ScreenByVtable(Game& game, std::uint64_t vtable_offset);
// Moves a pane to a layout point as f_8022a3e0 does (x, y kept in the pane, then the layout told). False for a pane
// f_8022a3e0 would place another way (flag bit 8).
bool MovePane(Game& game, std::uint64_t pane, const std::array<float, 2>& at);
// The marking MovePane does after its write (the pane's dirty bit 6, then f_8154d540 tells the layout), for another
// word of the pane written (coop_map_icons.cpp: the arrow's turn).
bool MarkPaneMoved(Game& game, std::uint64_t pane);

// Row 379 (one-frame flash): a pane of ours shown or hidden as CoopShowStep::NextShow says (coop_show_step.h): on a
// hide its own alpha goes to 0 while it is still visible, and it is hidden at the next call (its own alpha then put
// back as it was, so the next calc after any show, ours or the game's, has it; the stored one stays 0 while hidden).
// Shown again, its one frame drawn with its last calc is that alpha 0: nothing at its old place, size or animation.
// A pane already hidden (by the game too) is not faded. Call it every step until Fading() is false.
namespace addr {
inline constexpr std::uint64_t kPaneAlpha = 0x2d8ac0;   // (pane, s0 0..1): its own alpha, marked dirty (as coop_pause_tab.h)
inline constexpr std::uint64_t kPaneOwnAlpha = 0x74;    // pane+: f32, its own alpha (main+0x2d8ac0: ldr s1, [x0, #0x74])
}  // namespace addr
using Fade = CoopShowStep::Fade;   // (coop_show_step.h: shared with the pause menu)
void FadeShow(Game& game, std::uint64_t pane, Fade& fade, bool want);

// B8's probe (LICHII_COOP_MAP_PROBE=1, a run to learn how the game makes its map icons): the layouts a screen object
// points at straight from its first `bytes` (8-byte words), with the name each layout's resource gives (layout+0xf8
// -> resource, resource+0x18 -> its name), kept when the name has `contains`. Other pointers are left out by that
// name not being 4 or more printable characters.
inline constexpr std::uint64_t kMapMenuVtable = 0x84c08300 - 0x80020000;   // UIMapMenuScreen (the HUD and its maps)
struct Held {
    std::uint64_t offset = 0;  // screen+
    std::uint64_t layout = 0;
    std::string name;
};
std::vector<Held> LayoutsHeld(Game& game, std::uint64_t screen, std::size_t bytes, std::string_view contains);

// Keeps the tags on the game's balloons. Step each frame on the game's thread; HideAll when co-op stops showing tags.
class Balloons {
public:
    // Row 449: the steps a part we let go may take to close before it is blanked and given back anyway.
    static constexpr std::uint32_t kGiveBackWaitSteps = 90;
    // False when the balloon screen is not there (the title, a load) or the game gave no memory for the names.
    // (mod API v5) `labels`: the mods' labels, nearest first (PlanParts); label_fates() says what became of each.
    bool Step(Game& game, const std::vector<Spot>& far_to_near, float width, float height,
              const std::vector<Box>& keep_out = {}, const std::vector<Spot>& labels = {});
    // (mod API v5) One per label of the last Step (empty when it found no balloon screen): shown only when its part
    // was taken, named, moved and opened.
    const std::vector<LabelFate>& label_fates() const { return label_fates_; }
    void HideAll(Game& game);
    std::size_t shown() const { return used_.size(); }
    // Row 379: no pane of ours still fading out (FadeShow): Step needs no more calls with no tags.
    bool Settled() const;
    // Read back after the last Step (nametags-300): how many of our parts the game holds open (state 2, or 1 while
    // opening) and whether the balloon screen's root pane is shown. Tags are seen only when both hold.
    struct Seen {
        std::size_t shown = 0, open = 0;
        bool screen_root = false;
    };
    Seen seen() const { return seen_; }
    // Row 430: how often a part of ours was found showing a text that is not ours (the game's own balloon set its
    // text on it) and was named again; and how often a tag went to another part because the game had its part.
    std::uint64_t renamed() const { return renamed_; }
    std::uint64_t moved_parts() const { return moved_parts_; }
    std::uint64_t screen() const { return screen_; }
    bool no_memory() const { return block_failed_; }

    // The guest block: per part kNameSlots 256-byte slots {ref (24 bytes), the name and its 0}, then 16 colour slots
    // of 16 bytes (rgba floats), then the pane name "T_Text_00".
    // give-revive-0130: the text box keeps only the pointer and the picture is drawn 1 to 3 frames after the step, so
    // a new name (row 341: the typing / talking mark coming and going after it) is never written over the slot the
    // box shows or showed within kNameReuseSteps steps: it goes into another of the part's slots, and waits a step
    // with the old name shown when none is free. (One slot per part, rewritten in place, could show a frame of a
    // half-written or wrong-length name.)
    // Row 411 (rc9: a tag glitched into random text): steps alone were not enough, a stalled frame (rc9: 150 to
    // 225 ms) still draws a slot left 4 steps ago, and a screen found again forgot every slot's age and wrote slot 0
    // at once. Now CoopTextSlots::Rotation: kNameReuseSteps steps AND CoopTextSlots::kReuseMs, ages kept over a
    // screen change, 8 slots so a mark blinking with the voice still follows.
    static constexpr std::size_t kSlotBytes = 256;
    static constexpr std::size_t kNameSlots = 8;
    static constexpr std::uint64_t kNameReuseSteps = CoopTextSlots::kReuseSteps;
    static constexpr std::size_t kBlockBytes = kSlotBytes * kNameSlots * addr::kParts + 16 * addr::kParts + 16;
    // A part's name slot k (< kNameSlots), from the block's start.
    static constexpr std::uint64_t NameSlot(std::size_t part_index, std::size_t k) {
        return kSlotBytes * (part_index * kNameSlots + k);
    }

private:
    bool Block(Game& game);
    bool Name(Game& game, std::size_t part_index, std::uint64_t part, const std::string& name);
    void Colour(Game& game, std::size_t part_index, std::uint64_t part, std::uint32_t rgb);
    std::uint64_t TextBox(Game& game, std::size_t part_index, std::uint64_t part);
    bool Take(Game& game, std::size_t part_index, std::uint64_t part);
    // Row 449: true once the part is the game's again (or was never ours); false while it still closes (kept marked,
    // asked again next step).
    bool GiveBack(Game& game, std::size_t part_index);
    // Row 468: the part shows a name of ours (its box points at a non-blank text in our block).
    bool Ours(Game& game, std::size_t part_index, std::uint64_t part);
    // Row 468: taken_, part_of_ and used_ rebuilt from the screen's records on a screen find; true when a part was ours.
    // `same`: the screen taken_ is of, in the same play-UI generation (its marks kept as before).
    bool Reclaim(Game& game, std::uint64_t screen, bool same);

    std::uint64_t screen_ = 0;
    std::uint64_t block_ = 0;
    bool block_failed_ = false;
    std::vector<std::uint64_t> used_;                       // the part objects opened last frame
    bool root_forced_ = false;                              // we showed the screen's root pane (it was hidden)
    Fade root_fade_;                                        // row 379: the screen's root pane, while forced by us
    std::uint64_t root_screen_ = 0;                         // the screen root_fade_ / root_forced_ are of (kept over a 0)
    std::uint64_t root_gen_ = 0;                            // ... and its CoopNativeUi::PlayUiGeneration
    std::array<Fade, addr::kParts> part_fade_{};            // ... each part's root pane (parts with no animations)
    std::array<std::uint64_t, addr::kParts> part_of_{};     // the part object last used at each index
    Seen seen_;
    std::array<std::string, addr::kParts> named_{};         // the name each part was given
    std::array<std::uint64_t, addr::kParts> named_on_{};    // ... on which part object
    std::array<std::uint32_t, addr::kParts> rgb_{};         // the colour each part's text was given
    std::array<std::uint64_t, addr::kParts> rgb_on_{};
    std::uint64_t steps_ = 0;                               // Steps (the reuse clock in steps)
    std::uint64_t now_ms_ = 0;                              // Game::NowMs at this step (the reuse clock in ms)
    // Which of each part's name slots its box shows, and when each was left (row 411).
    std::array<CoopTextSlots::Rotation<kNameSlots>, addr::kParts> slots_{};
    // Row 430 (owner rc0130: a tag "starts becoming a bunch of random letters" when an NPC has a speech bubble): our
    // tags are the game's own balloon parts, and the game never knew we held one. Its balloon step sets its own text
    // on a part it takes whenever that part is closed (f_8022b900 at 0x8022d420: f_8045b970(part, "T_Text_00",
    // balloon+0x30) only at state 0), which ours is each time its tag left the screen. The box then points at the
    // game's message, freed when the bubble ends, while we still believed our name was set (named_on_) and only
    // opened the part again: the box drew whatever lay in that memory. Two halves:
    // - Take / GiveBack: the parts we hold are marked taken in the game's own records (kPartTaken), given back when
    //   we let go; a part the game has is never ours (the tag goes to another free part).
    // - Name: the pointer the box held right after our own set (box_text_) is read again each step; another one
    //   there means someone else set the box: the name (and colour) are set again.
    std::array<std::uint64_t, addr::kParts> box_{};         // each part's text box (0 not found) ...
    std::array<std::uint64_t, addr::kParts> box_on_{};      // ... of which part object
    std::array<std::uint64_t, addr::kParts> box_text_{};    // the box's text pointer after our last set (0 not known)
    std::array<std::uint64_t, addr::kParts> taken_{};       // the part object whose record we marked taken (0 none)
    // The screen taken_ is of, and its CoopNativeUi::PlayUiGeneration (as root_screen_). Row 468 (foia, 0.13.1: ~14
    // copies of one player's name tag): the balloon screen and its records live through a scene load (owner P2 log
    // 4456-4985), so taken_ is never just dropped on a screen find: Reclaim reads it back from the records (dropped,
    // the mark stayed in the game's record with no owner, the part stayed open with our name, and the tag moved to
    // another part: one more copy each load).
    std::uint64_t taken_screen_ = 0, taken_gen_ = 0;
    // Row 449 (owner-0140: "Player 2 had the blue player 1 name tag over themselves the entire time"): a part given
    // back while still open or closing was taken by one of the game's own balloons at once (an NPC's speech bubble,
    // f_8022b900), which sets its own text only on a CLOSED part (state 0): its bubble showed our last name, in our
    // colour, over its own speaker for as long as it lasted (P2's log: 'a tag took another part while the game had its
    // part' on every step from the moment P1's copies came). A part is given back only once closed; one that has not
    // closed after kGiveBackWaitSteps is blanked first (no name of ours left on it) and given back all the same.
    std::array<std::uint32_t, addr::kParts> give_wait_{};   // steps each part has waited to close for its give-back
    std::uint64_t renamed_ = 0, moved_parts_ = 0;
    std::vector<LabelFate> label_fates_;
};

}  // namespace CoopNativeTags
