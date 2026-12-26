// SPDX-License-Identifier: GPL-3.0-or-later
// The other players on the game's own maps (native-ui-audit item 8, issue #255): the game's map icon part, not drawn
// shapes or text. The pack (tools/puppet_pack/map_icons.py) puts kCopies hidden copies of MapMenu_00's Pa_MapIcon_00
// (layout PaMapIcon_00) under its clip S_MapIcon_00, beside the game's own icons; this module shows one per other
// player, as the game shows Link:
// - the copy's N_Player_00 (PaMapIconPlayer_00: Link's arrow, its N_Type_00 look), turned the way the player faces
//   (N_PlayerRotate_00), the other icon types hidden;
// - the player's name in the copy's N_Entrance_00 > Pa_Entrance_00 (PaMapIconEntrance_00): the game's own place-name
//   label of the map (T_Location_00, the game's font), its entrance pictures hidden, the text in the player's colour
//   as the balloons' names (coop_native_tags.h); "(1 below)" after it for another floor of a dungeon;
// - moved in the clip's own space (the inverse of S_MapIcon_00's global matrix), so the game's clip cuts it at the
//   map's edge, as it cuts its own icons; one past the edge is hidden (the game's clip, not an edge marker).
// When two arrows overlap only the name of the one nearer to us shows. Nobody else on the map (solo): every copy stays
// hidden and nothing of the game's is touched.
//
// The marks come from the present's thread (CoopDraw::MapMarks of the frame's MapShown, Publish), the panes are moved
// on the game's thread (Icons::Step at the frame hook, Taken). A part copy's own panes are in its own layout: found as
// the layout object the copy's pane points at whose resource has the part layout's name (CoopNativeTags::LayoutsHeld),
// then by name with the game's lookup.
//
// Split for tests (tests/hookshot/map_icons_test.cpp): Inverse, ToLocal and Plan are pure.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "coop_native_tags.h"

namespace CoopMapIcons {

inline constexpr char kCopyName[] = "Pa_CoopMapIcon_%02d";   // (tools/puppet_pack/map_icons.py COPY_NAME)
inline constexpr std::size_t kCopies = 15;                    // (MAP_ICONS)
inline constexpr char kClipPane[] = "S_MapIcon_00";
inline constexpr std::uint64_t kPaneMatrix = 0x28;   // pane+: the global matrix, 3 x 4 by column (CoopMapPage)
// pane+: the z turn (radians, as the layout files keep it). 0: NOT KNOWN YET, the arrows are not turned (no guessed
// value ships, worker-rules "NO GUESSED VALUES", B #142). The candidate is +0x68: a .buil pane record keeps scale
// +0x10/+0x14, rotation +0x18, translate +0x1c/+0x20 (tools/puppet_pack/ui_pack.py), and a pane in memory has that
// translate at +0x6c/+0x70 (CoopNativeTags addr::kPaneXY). The probe is the bridge test
// (tools/autotest/ingame/test_map_icons.py, run with --env LICHII_COOP_MAP_TURN_AT=68): the game's own arrow's word
// there must follow our facing a quarter a turn; only then is it set here, citing that run.
// LICHII_COOP_MAP_TURN_AT=<hex> tries one without a rebuild. With no place (0, or TURN_AT=0) the module leaves the
// copies down and the overlay's turned arrows stay (coop_hookshot.cpp MapIcons): never an unturned arrow.
inline constexpr std::uint64_t kPaneTurn = 0;
// map-icons-255-5 (B #175): the candidate checked on the game itself, each boot, before any copy is turned. The pack
// stores copy 0's pane (Pa_CoopMapIcon_00) with rotation kTurnMarkBits (map_icons.py TURN_MARK_BITS, its record's
// +0x18; the game's own panes keep 0 there). When the game's loaded pane holds exactly that word at kTurnMarkAt, the
// layout's rotation is stored there (proven, per boot, by the game's own load): the word is put back to 0 and the
// copies turn their arrows at kTurnMarkAt. Any other word (an old pack, another layout) leaves the v0.12.0 path: the
// copies stay down and the overlay keeps drawing the turned arrows. ON BY DEFAULT (row 311, DONE MEANS ON; was opt-in
// under B #178): the check runs with LICHII_COOP_MAP_TURN_AT unset or =check. An unproven mark falls back to the
// overlay's arrows, so the default can never show an unturned arrow. LICHII_COOP_MAP_TURN_AT=0 (or off) switches it off:
// no mark read, no copy stepped (the exact v0.12.0 path).
inline constexpr std::uint64_t kTurnMarkAt = 0x68;
inline constexpr char kTurnCheckEnv[] = "check";   // LICHII_COOP_MAP_TURN_AT=check (or unset): the mark-proven path
// True when LICHII_COOP_MAP_TURN_AT asks for the mark check: unset (the default, row 311) or "check".
inline bool TurnChecks(const std::string& turn_env) { return turn_env.empty() || turn_env == kTurnCheckEnv; }
inline constexpr std::uint32_t kTurnMarkBits = 0x3F9E0651;   // 1.2345678f: an exact word, no layout turn
// The turn place MapIcons uses from LICHII_COOP_MAP_TURN_AT: unset or "check" -> kTurnMarkAt only once the mark was
// seen (`proven` true), else 0 (the overlay's arrows); another value -> that hex place (the trial; "0" or "off" = not
// turned, the v0.12.0 path, no copies stepped).
std::uint64_t TurnPlace(const std::string& turn_env, std::optional<bool> proven);

// map-icons-0121 (owner rc1: no icon of the other player at all): the copies are shown, moved and named without one
// failed call, yet none was seen, and the overlay's arrows were off from the moment copy 0 was found (Up). So the
// overlay now stays on until the game itself proves a copy drawn (Icons::Drawn): a shown copy, on a frame after it was
// placed, read back as the game's layout computed it: still shown (flags bit 0), its alpha with its parents' (+0x78,
// CoopMapPage kPaneAlpha) above kDrawnAlpha, a real global matrix (+0x28, not all zeros) whose place is the clip's
// matrix applied to the spot we wrote (within kDrawnNear), and the copy's arrow N_PlayerRotate_00 the same (shown,
// alpha, its place within kOverlap of the copy's: the part's own layout computed, and open: it sits under the arrow
// part's N_InOut_00, whose alpha its In / AlphaOut animations drive). kDrawnChecks such checks in a row
// prove it for the boot; kDrawnGiveUp failed ones put what failed into DrawWhy (one log line), the overlay staying.
inline constexpr float kDrawnNear = 2.0f;       // layout units
inline constexpr float kDrawnAlpha = 0.05f;
inline constexpr int kDrawnChecks = 3;
inline constexpr int kDrawnGiveUp = 120;        // about 2 s of map shown with someone on it
inline constexpr std::uint64_t kPaneGlobalAlpha = 0x78;   // pane+: f32 its alpha with its parents' (coop_map_page.h)

// map-icons-0121, the cause (read from the game's code and the romfs, no run): the copies' parts were never OPENED.
// PaMapIcon_00, PaMapIconPlayer_00 and PaMapIconEntrance_00 are parts with an "In" animation (PaMapIconPlayer_00 also
// "AlphaOut": N_InOut_00's alpha 1 -> 0 over 16 frames), as PaBalloonMessage_00 (nametags-300: a part only shown,
// never opened, stays closed and is not seen); the heart parts the party HUD shows have none. A part's own layout
// object is [node + kPartObjectAt] of its parts-list node (the game's path walk f_8045c4a0: f_8045b1e0(node) =
// node + 0x10, then +0xa0), the object CoopNativeTags::addr::kLayoutOpen / kLayoutState work on. Step opens each
// shown copy's three parts (outer first) while closed, as the balloon step does.
inline constexpr std::uint64_t kPartObjectAt = 0xb0;
// The arrow's turn is PaMapIconPlayer_00's "PlayerRotate" animation (100 frames, N_PlayerRotate_00 and _01's z turn
// 0 -> 2 pi, linear: the romfs), which the layout applies every frame over any word written into the pane (why no
// pane word ever followed the facing, map-icons-255-*). So a copy's arrow is turned by stopping that animation at
// turn / 2 pi of its last frame (kAnimFind / kAnimLastFrame / kAnimStopAt, coop_party_hud.h's route).
inline constexpr char kRotateAnim[] = "PlayerRotate";
inline constexpr std::uint64_t kAnimFind = 0x43d870;       // (layout, "part/part/animation") -> animation, 0 none
inline constexpr std::uint64_t kAnimPlayer = 0x20;         // animation+: its player
inline constexpr std::uint64_t kAnimLastFrame = 0x2d1340;  // (player) -> s32 its last frame
// Read only, for the play-test state (from the code of kAnimStopAt, kAnimLastFrame and kLayoutOpen):
inline constexpr std::uint64_t kAnimSpeed = 0x10;          // animation+: f32, 0 stopped (kAnimStopAt)
inline constexpr std::uint64_t kAnimFlags = 0x14;          // animation+: u16
inline constexpr std::uint64_t kAnimPlayerFrame = 0x18;    // player+: f32 its frame
inline constexpr std::uint64_t kAnimDataLast = 0x28;       // [player]+: s32 its last frame
inline constexpr std::uint64_t kPartInAnim = 8, kPartOutAnim = 0x10;   // part+: its open and close animations, 0 none
inline constexpr std::uint64_t kAnimStopAt = 0x2d2d90;     // (animation, s0 frame): stopped at that frame
// The frame of a turn (radians counter-clockwise from up) on an animation of `last` frames: [0, last).
float RotateFrame(float turn, std::int32_t last);

// Row 383 (owner, 0.13.0 rc1 owner-final3: "the other players' map icons are huge and don't have any difference to the
// main player's icon"). Read from the romfs (MapMenu_00, PaMapIcon_00, PaMapIconPlayer_00; tools/puppet_pack/
// map_icons.py): a copy sits under S_MapIcon_00, at the end of the chain N_MapIcon_00 > N_PatternField_01 > ... >
// N_PatternDungeonMini_01 that follows the map shown, its pan AND its zoom, with every scale in its own part at 1; so
// its arrow was drawn at whatever scale that chain has, never at the game's own arrow's size. And it showed all the
// game's arrow shows, the view cone too (PaMapIconPlayer_00's N_IsCurrentLayer_01: N_LightRotate_00 and its P_Light_*
// pictures), so nothing told it from the own player's arrow but a name.
// The fix: each step, a shown copy's pane scale is set so its arrow (N_PlayerRotate_00's global matrix) is drawn
// kOtherScale of the game's own arrow as the game draws it now (GameArrowScale, CopyScale): on the minimap and the -
// menu's Map page, field and dungeon, at any zoom. And the copies hide N_IsCurrentLayer_01: the view cone, the game's
// own mark of the player you play, stays on your arrow only.
inline constexpr float kOtherScale = 0.75f;
inline constexpr char kOwnOnlyPane[] = "N_IsCurrentLayer_01";
// The pane's scale (f32 x, y): pane+0x60, the record's +0x10/+0x14 loaded with the same 0x50 shift as its turn (+0x18
// -> kTurnMarkAt, proven by the turn mark) and its translate (+0x1c -> kPaneXY +0x6c). Proven per screen as the turn:
// the pack stores copy 0 with scale x kScaleMarkBits (map_icons.py SCALE_MARK_BITS: 1.0000001f, an exact word, drawn as
// 1); seen at kPaneScaleAt on the loaded pane, it is put back to 1.0 and the copies are scaled. Any other word (an old
// pack) leaves every copy at the pack's scale, nothing written (as rc1).
inline constexpr std::uint64_t kPaneScaleAt = 0x60;
inline constexpr std::uint32_t kScaleMarkBits = 0x3F800001;
inline constexpr float kMinScale = 0.02f, kMaxScale = 4.0f;
inline constexpr float kScaleSlack = 0.02f;   // a change under 2% is not written (no rewrite every frame)
inline constexpr int kArrowRescan = 120;      // steps between looks for the game's own arrows (about 2 s)
// The uniform scale of a 3 x 4 by column global matrix (sqrt |det| of its 2D part); none for one that is not real.
std::optional<float> MatrixScale(const float m[12]);
// A copy's pane scale for its arrow to be drawn kOtherScale of the game's own: `clip` the clip's global scale, `inner`
// the arrow's scale under the copy's pane (its global scale over clip x pane scale, 1 until measured), `game` the
// game's own arrow's global scale. None when one is not usable; else within [kMinScale, kMaxScale].
std::optional<float> CopyScale(float clip, float inner, float game);

// One other player on the map shown, in the layout's units (3840 x 2160, x right, y down from the top left).
struct Mark {
    std::uint8_t number = 0;
    float x = 0.0f, y = 0.0f;
    std::optional<float> angle;   // facing on the screen: radians, 0 right, pi/2 down (map::Icon's)
    bool clamped = false;         // past the map's edge
    int floor_delta = 0;          // their floor minus the one shown
    std::uint32_t rgb = 0xFFFFFF;
    std::string name;             // with the floor words; empty: "P<n>"
};
// Our own place on the map shown, the same units (for the overlap rule); none: not known.
struct Frame {
    std::vector<Mark> marks;
    std::optional<std::array<float, 2>> self;
};
void Publish(Frame frame);   // the present's thread
Frame Taken();               // the game's thread: the newest frame

// The 2D part of a 3 x 4 by column matrix (x' = m0 x + m3 y + m9, y' = m1 x + m4 y + m10) inverted:
// {a, b, c, d, tx, ty} with x = a x' + c y' + tx, y = b x' + d y' + ty. None for one that cannot be.
std::optional<std::array<float, 6>> Inverse(const float m[12]);
// A layout point (y down from the top left) in the frame the inverse leaves (y up, as the pane's translation).
std::array<float, 2> ToLocal(const std::array<float, 6>& inverse, float x, float y);

inline constexpr float kOverlap = 64.0f;   // layout units: two arrows closer than this overlap (the arrow's width)
struct Slot {
    std::size_t copy = 0;
    std::array<float, 2> at{};      // in the clip's frame
    std::optional<float> turn;      // the arrow's z turn, radians counter-clockwise from up; none: not turned
    bool arrow = true;              // false: another floor (the game shows Link only on his own)
    std::string name;
    bool name_shown = true;
    std::uint32_t rgb = 0xFFFFFF;
};
// One copy per mark, at most kCopies, in the marks' order; clamped ones and those with no finite point are left out.
std::vector<Slot> Plan(const Frame& frame, const std::array<float, 6>& inverse);

// What the copies show now, for the play-test bridge's `map_native` member (docs/playtest.md): test-only read.
struct State {
    bool up = false, table = false, game_arrow = false;
    std::string why;
    std::uint64_t turn_at = 0;
    std::array<float, 8> game_arrow_words{};   // the game's own arrow's N_PlayerRotate_00 +0x60..+0x7c
    // ProbeArrow only: the same words of the arrows in the game's run-time icon copies under the map screen (Link's
    // arrow among them when the game shows him through a copy, not through its Pa_MapIcon_00 itself), at most 4
    std::vector<std::array<float, 8>> run_arrow_words;
    // ProbeArrow only (probe v2): each arrow's raw words +0x28..+0xbc (38 floats: the global matrix +0x28..+0x54, 3 x 4
    // by column, then the pane's own words), [0] the template's, [1..] the run-time copies' in run_arrow_words' order.
    // The drawn turn is atan2(m[1], m[0]) of the matrix: the test reads it from the frame itself and names the own word
    // that follows it (no guessed place).
    static constexpr std::size_t kRawWords = (0xc0 - 0x28) / 4;
    std::vector<std::array<float, kRawWords>> arrow_raw;
    bool probe = false;                        // true: ProbeArrow's (no copies looked at)
    struct Shown {
        std::size_t copy = 0;
        std::array<float, 2> at{};             // the copy pane's translate (+0x6c) in the clip's frame
        std::optional<float> turn;             // read back at turn_at
        std::optional<float> wrote_turn;       // what Step wrote there
        std::string name;
        bool name_set = false;
        // The arrow's alpha pane by pane from the copy down (A277: another player's arrow paler after each load):
        // each pane's own alpha (+0x74), alpha with its parents' (+0x78) and flags; -1 where not readable.
        struct Alpha {
            const char* pane = "";
            float own = -1.0f, drawn = -1.0f;
            std::uint32_t flags = 0;
        };
        std::vector<Alpha> alphas;
        std::array<int, 3> open{-1, -1, -1};   // the icon's, the arrow's, the label's part state (kLayoutState)
        struct Anim {
            const char* name = "";
            float frame = -1.0f, last = -1.0f, speed = 0.0f;   // -1: none or not readable
            std::uint32_t flags = 0;
        };
        std::vector<Anim> anims;   // the same parts' open (In) and close animations
    };
    std::vector<Shown> shown;
};
std::string Json(const State& st);
void PublishState(std::string json);   // the game's thread
std::string StateJson();               // the bridge's thread: "null" before the first

class Icons {
public:
    // False when the map screen, its clip or the copies are not there (no pack, the title, a load): the module then
    // draws nothing on the maps either (CoopHookshot: the overlay's map arrows and names stay until Drawn()).
    bool Step(CoopNativeTags::Game& game, const Frame& frame);
    void HideAll(CoopNativeTags::Game& game);
    // A scene load (or a new map screen): every pane known is dropped, with no game call (they may be freed).
    void Forget();
    void TurnAt(std::uint64_t pane_offset) { turn_at_ = pane_offset; }   // 0: not turned
    // The pack's turn mark on copy 0 (kTurnMarkBits at kTurnMarkAt), read once per map screen with nothing shown:
    // none while it cannot be read yet (no map screen, no pane table, no copy 0); true once the mark was seen (the word
    // then put back to 0; it stays true for the boot), false when copy 0 holds another word (an old pack).
    std::optional<bool> CheckTurn(CoopNativeTags::Game& game);
    std::optional<bool> TurnProven() const { return turn_proven_; }
    std::uint32_t TurnMarkSeen() const { return turn_seen_; }   // the word CheckTurn read (for the log)
    // Row 383: the pack's scale mark on copy 0 (kScaleMarkBits at kPaneScaleAt), read with the turn mark: none before,
    // true once seen (the copies are then scaled to the game's arrow), false for an old pack (left at its scale).
    std::optional<bool> ScaleProven() const { return scale_proven_; }
    // One line for the log when the scaling is decided or first applied (empty before; changes at most a few times).
    const std::string& ScaleNote() const { return scale_note_; }
    const std::string& why() const { return why_; }
    // True once the game was seen drawing a shown copy (kDrawnChecks in a row; for the boot, not reset by Forget):
    // only then may the overlay leave the others' arrows to the copies (coop_hookshot.cpp MapIcons, g_map_native).
    bool Drawn() const { return drawn_; }
    // What the last failed draw check read, once kDrawnGiveUp checks failed in a row (empty before, and once drawn).
    const std::string& DrawWhy() const { return draw_why_; }
    // The rotation-offset probe: an icon layout's (a PaMapIcon_00 the map screen holds) arrow N_PlayerRotate_00; 0
    // when not found.
    // `table`: the map layout's pane table.
    std::uint64_t ArrowTurnPane(CoopNativeTags::Game& game, std::uint64_t table);
    State Snapshot(CoopNativeTags::Game& game);
    // The turn place's probe on ONE game (solo too: no other player needed), the play-test bridge only: the game's own
    // arrow's words, every pane looked up fresh from the map screen (nothing cached, nothing written or shown).
    State ProbeArrow(CoopNativeTags::Game& game);
    // The probe's lines (coop_map_icons.cpp Icons::Probe): the game's own icon part and its run-time copies.
    std::vector<std::string> Probe(CoopNativeTags::Game& game);                      // what Step last missed (the log)
    bool Up() const { return up_; }
    std::size_t shown() const { return shown_.size(); }
    // Row 379: no copy or arrow still fading out (FadeShow): Step needs no more calls with nobody on the map.
    bool Settled() const;
    std::uint64_t copy(std::size_t i) const { return i < kCopies ? copies_[i].pane : 0; }

    // The guest block: the pane names (0-ended, kNameBytes each), then per copy a 256-byte slot (the label's path at
    // +kPathAt), then per copy 16 bytes of colour, then (row 411) per copy kTextSlots name slots {ref, text} of
    // kTextBytes, used in turn as CoopTextSlots::Rotation says: a name is never written under the label showing it.
    static constexpr std::size_t kNameBytes = 32;
    static constexpr std::size_t kNames = 40;
    static constexpr std::size_t kSlotBytes = 256;
    static constexpr std::size_t kTextSlots = 4;
    static constexpr std::size_t kTextBytes = 160;
    static constexpr std::size_t kTextsAt = kNames * kNameBytes + kCopies * (kSlotBytes + 16);
    static constexpr std::size_t kBlockBytes = kTextsAt + kCopies * kTextSlots * kTextBytes;

private:
    struct Copy {
        std::uint64_t pane = 0;
        std::uint64_t icon = 0, entrance = 0, player = 0;   // the part layouts inside it
        std::uint64_t turn = 0, label = 0;                  // N_PlayerRotate_00, T_Location_00
        std::uint64_t arrow = 0;                            // the icon's N_Player_00
        std::uint64_t parts[3] = {};                        // the icon's, the arrow's, the label's part objects
        std::uint64_t rotate = 0;                           // the arrow's PlayerRotate animation
        std::int32_t rotate_last = 0;
        std::optional<float> rotate_frame;
        bool arrow_shown = false;
        // Row 379: the copy's pane and its arrow shown and hidden through CoopNativeTags::FadeShow (alpha 0 first,
        // hidden at the next step), so a copy or arrow shown again never draws one frame where and as it last was.
        CoopNativeTags::Fade fade, arrow_fade;
        bool ready = false, name_set = false;
        bool mark_checked = false;   // copy 0: its pane's turn mark read (and cleared) on this screen
        // the spots written on the last two steps (the game may have computed the frame with either): the draw check
        std::optional<std::array<float, 2>> placed, placed_before;
        std::optional<float> turned;
        // Row 383: the scale written at kPaneScaleAt (the pack's 1 before), the arrow's own scale under it as measured
        // (1 until measured), steps since the write (the game's matrix is read only once it computed the new scale)
        float scale = 1.0f, inner = 1.0f;
        int scale_age = 0;
        std::string named;
        std::uint32_t rgb = 0;
        bool rgb_set = false;
    };
    bool Block(CoopNativeTags::Game& game);
    std::uint64_t Name(const char* name);   // the guest copy of a pane name, 0 when it is not one of ours
    std::uint64_t Find(CoopNativeTags::Game& game, std::uint64_t layout, const char* name);
    std::uint64_t Own(CoopNativeTags::Game& game, std::uint64_t table, const char* name);
    bool Ready(CoopNativeTags::Game& game, std::size_t i);
    bool Screen(CoopNativeTags::Game& game);      // the map screen and its layout (a new one: Forget); false: none
    bool TurnMark(CoopNativeTags::Game& game);    // copy 0's mark read + cleared once per screen; false: not yet
    void Show(CoopNativeTags::Game& game, std::uint64_t pane, bool shown);
    void FadeRest(CoopNativeTags::Game& game);   // row 379: copies faded on a step before, not shown since: hidden
    void Sweep(CoopNativeTags::Game& game);      // row 468: once per screen find, copies lit and not shown faded out
    void Open(CoopNativeTags::Game& game, const Copy& c);   // its closed parts opened (outer first)
    // The draw check over the copies shown on the last step, `clip` the clip's global matrix read now.
    void CheckDrawn(CoopNativeTags::Game& game, const float clip[12]);
    // Row 383: the game's own arrow (the template's or a run-time icon copy's N_PlayerRotate_00, shown, its part and
    // N_Player_00 shown, lit) as the game draws it now: its global scale; none while the game shows no arrow.
    std::optional<float> GameArrowScale(CoopNativeTags::Game& game);
    void Scale(CoopNativeTags::Game& game, Copy& c, float clip_scale);   // a shown copy to kOtherScale of game_scale_
    struct GameArrow {
        std::uint64_t part = 0, holder = 0, arrow = 0;   // the icon's pane, its N_Player_00, the arrow's turn pane
    };
    std::vector<GameArrow> game_arrows_;   // (per screen: Forget drops them)
    int arrow_scan_wait_ = 0;
    std::optional<bool> scale_proven_;     // (not reset by Forget, as turn_proven_: the log's verdict for the boot)
    // Review b212-2: the scale is written only on the screen whose copy 0 showed the mark (TurnMark sets it, Forget
    // drops it): a proof from another screen or before a load never writes +0x60 into panes it did not prove.
    bool scale_here_ = false;
    std::optional<float> game_scale_;      // the game's arrow's global scale last seen (kept while it is not shown)
    std::string scale_note_;
    bool scale_said_ = false;

    std::uint64_t screen_ = 0, layout_ = 0, clip_ = 0, table_ = 0;
    std::uint64_t block_ = 0;
    bool block_failed_ = false, up_ = false;
    std::uint64_t turn_at_ = kPaneTurn;
    std::optional<bool> turn_proven_;   // (not reset by Forget: the pack is the same all boot)
    std::uint32_t turn_seen_ = 0;
    std::string why_;
    bool drawn_ = false;   // (not reset by Forget: the pack and the game are the same all boot)
    int drawn_seen_ = 0, drawn_missed_ = 0;
    std::string draw_why_;
    std::vector<std::string> names_;
    std::array<Copy, kCopies> copies_{};
    std::vector<std::size_t> shown_;
    // Row 468: false after a Forget that may have dropped a lit copy, until Sweep ran on a found screen (true at the
    // start: nothing shown yet, nothing to sweep).
    bool swept_ = true;
    // Row 411: each copy's label: which name slot it shows and when each was left (kept over Forget: a label of the
    // screen before may still be drawn).
    std::array<CoopTextSlots::Rotation<kTextSlots>, kCopies> texts_{};
    std::uint64_t steps_ = 0, now_ms_ = 0;
};

}  // namespace CoopMapIcons
