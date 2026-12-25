// SPDX-License-Identifier: GPL-3.0-or-later
// Your Link's look, changed while the game runs (docs/puppet.md, "The Link
// customizer"). The Multiplayer tab's Customize page (coop_look_menu.h) shows
// a look and sets the one the player chose (SetPending); when the pause
// screen closes it calls ApplyOnUnpause, and on the next frame:
//   - your own Link wears it at once, no restart and no scene load: the
//     textures are rewritten in the game's memory (the tunic: coop_look_tunic.h
//     with the pack's colours; the gear: coop_look_parts.h, any colour);
//   - the others get it: the tunic's colour in PLAYER_EQUIP as at the start
//     (CoopHook::SetColor), every part in PLAYER_LOOK (CoopHook::SetLook); a
//     newcomer gets both;
//   - it is written to the settings files, so the next start keeps it.
// Co-op need not be running: alone, your Link changes and the look is saved.
//
// A look is one colour per part (docs/puppet.md, "The Link customizer"): the
// tunic, the Goron and Zora tunics' cloth, the cap's trims, and the parts of
// the shields, swords, boots and gauntlets that their textures keep apart.
// Each part has a number that never changes (the settings and the network use
// it); a new part takes the next number, whatever its place on the menu.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopLook {

enum class Part : std::uint8_t {
    tunic = 0,            // the Kokiri tunic and cap (the cap's cloth is the tunic's weave texture)
    goron_tunic = 1,      // the Goron Tunic's red cloth
    zora_tunic = 2,       // the Zora Tunic's blue cloth
    hylian_frame = 3,     // the Hylian Shield's metal rim and the cross on its back
    hylian_face = 4,      // its blue face
    hylian_emblem = 5,    // its red bird (the gold Triforce stays)
    mirror_rim = 6,       // the Mirror Shield's red rim
    mirror_face = 7,      // its mirror
    deku_shield = 8,      // the Deku Shield (one colour: it is all wood)
    kokiri_blade = 9,
    kokiri_hilt = 10,
    master_blade = 11,
    master_hilt = 12,     // the Master Sword's blue grip and wings (the gold and the gem stay)
    biggoron_blade = 13,
    biggoron_hilt = 14,
    boots = 15,           // the leather of every pair of boots
    gauntlets = 16,       // the metal of the Silver and the Golden Gauntlets
    cap_trim = 17,        // the cap's own trims: the child's headband and knot, the adult's hood trims
                          // (unset: as the tunic; on the puppets too since 0.11.9, with their tunic copy)
    eyes = 18,            // 0.11.9: the eyes' colour (the iris: Mt_Eye_Inner's ns_param_color2, set by the game's own
                          // model calls on your Link and the puppets, CoopCharColours); a kit before it passes it over
    hair = 19,            // 0.11.9: the hair's colour (the hair materials' ns_param_color0 / 1 and the brows', as the
                          // game colours its own characters' hair; Link models only)
    // npc-customize (owner 2026-11-23): a Character Select character's own parts, one set for every character (a
    // model without a part leaves it alone), dressed by CoopCharColours with the game's own model calls on your
    // character, its Customize picture and your puppets. Link's eyes and hair (18, 19) never go on a character.
    char_hair = 20,       // the hair: its own params in any colour and the mod's nearest hair palette texture
    char_eyes = 21,       // the iris (Mt_Eye_Inner's ns_param_color2), any colour
    char_cloth1 = 22,     // Clothing Color 1, 2, 3: the nearest of the mod's seven palette textures (kClothPresets)
    char_cloth2 = 23,
    char_cloth3 = 24,
    char_gear = 25,       // the equipment shown (unset) or hidden (kGearHidden)
    // C4-4 (owner 2026-11-26: a 0.11.12 look shows as in 0.11.12): the Cap trim on the Goron and Zora tunics' hoods
    // too (row 278), only when asked: off (unset, as 0.11.12: those hoods' trims follow their tunic) or on (kOn).
    // A switch, not a colour: the colour is cap_trim's. A kit before it passes it over (its hoods stay as 0.11.12).
    cap_trim_hoods = 26,
    // look-link-cs (player report 293, KaminoX: lost since 0.11.9 when co-op's rows took Character Select's Customize
    // screen): the mod's own options on a LINK model, which his screen had and ours had not. Link's hair keeps part 19
    // (now also the mod's nearest hair palette entry, ForModel). On Link the mod's Clothing Color 2 is the vest and 3
    // the leather and the boots (README v0.2.1); his Clothing Color 1 (tunic and cap) is co-op's tunic part. C #132
    // (11:0x UTC): all of them on every Link, without the mod too (solo as well): the hair, vest and leather painted on
    // Link's own textures by co-op's texture overrides in any colour (branches hair-link, vest-link, leather-link), the
    // equipment the game's shown bit. A kit before it passes 27 to 29 over.
    link_vest = 27,       // the vest's colour (unset: the tunic's, as 0.11.12)
    link_leather = 28,    // the leather and the boots' colour (unset: as 0.11.12)
    link_gear = 29,       // the equipment shown (unset) or hidden (kGearHidden)
    // Row 316 (owner 2026-11-27: Navi customization, a 'dark Navi' among it): your Navi's colours, on your own Navi
    // (solo too) and on her copy by your puppet in the others' games. Painted on the game's textures as your gear is
    // (coop_look_parts.cpp): the body on Npc_Navi_Body_Alb.00/.01 (and the cutscene Navi's Mt_Hair_Dm_Npc_Navi_Alb),
    // the wings on Npc_Navi_Wings_Alb/Emc/Gn0 (row 354: the emission too). The glow is her halo, an effect (patch 0054,
    // coop_navi_glow.h), not a texture. Unset: the
    // game's own. A kit before it passes 30 to 32 over (her game colours).
    navi_body = 30,
    navi_glow = 31,
    navi_wings = 32,
    // Your Epona's colours, on your own horse (solo too) and on its copy in the others' games: the coat, the mane and
    // tail, the saddle and the eyes (CoopCharColours::HorseLook: the model's own material params, no texture painting).
    // Unset: the game's own. A kit before it passes 33 to 36 over (her game colours).
    horse_coat = 33,
    horse_mane = 34,
    horse_saddle = 35,
    horse_eyes = 36,
};
inline constexpr std::size_t kParts = 37;
// An Epona part (the Epona page; on every character: the horse is always yours).
inline constexpr bool IsHorsePart(Part p) {
    return p == Part::horse_coat || p == Part::horse_mane || p == Part::horse_saddle || p == Part::horse_eyes;
}
// Row 316: a Navi part (the Navi page; on every character, Link or not: Navi is always yours).
inline constexpr bool IsNaviPart(Part p) {
    return p == Part::navi_body || p == Part::navi_glow || p == Part::navi_wings;
}
// Row 316, the owner's 'dark Navi' preset (reports/navi-sync-316.md D2): a deep indigo body, a dim violet glow,
// pale blue-grey wings. Row 354 (owner's spec: dim violet/indigo glow, pale wings, never black): the glow was
// red-magenta E0206A (pink in game); the halo is additive and multiplied by the game's light cyan, so 6A40C0 shows
// as a dim violet light. One press on the Navi page's Preset row sets all three.
// Row 358 (rc11 05-sky-up-B: up close her centre read bright WHITE with a thin violet rim, A's default Navi alike):
// the halo Npc_Navi_Wait_00/01 (Effect/static and Dm_Npc_Navi vsetb: emitters Glow_Inside, Glow_Outside, a
// PointLight) is drawn additive with bloom, and its core is many times brighter than its rim, so a mid violet
// multiplier (6A40C0) still drives the core past the tone curve's shoulder: every channel clips, white. The glow is
// only a multiplier of the game's own colour (patch 0054: event +0xb8 / executor +0xf0), so a dark Navi needs a
// DARK multiplier: 1A0640 (deep violet: blue the only strong channel, red over green, green near 0) keeps the core
// under the shoulder in violet and leaves a faint violet haze around her indigo body; never black (blue 0x40).
inline constexpr std::uint32_t kDarkNaviBody = 0x2A1050;
inline constexpr std::uint32_t kDarkNaviGlow = 0x1A0640;
// The rc kits' (never released) Dark glows, E0206A (rc8) and 6A40C0 (rc9-rc12): a saved Dark preset with either
// reads back as today's Dark (ReadParts).
inline constexpr std::uint32_t kDarkNaviGlowRc = 0xE0206A;
inline constexpr std::uint32_t kDarkNaviGlowRc2 = 0x6A40C0;
inline constexpr std::uint32_t kDarkNaviWings = 0xB8C4D8;
// char_gear's value when the equipment is hidden (any set value hides it; the settings say "hidden").
inline constexpr std::uint32_t kGearHidden = 1;
// cap_trim_hoods' value when it is on (any set value is on; the settings say "on").
inline constexpr std::uint32_t kOn = 1;
// A character's part (char_hair .. char_gear): on the Character page only, never on a Link model.
inline constexpr bool IsCharacterPart(Part p) {
    return static_cast<std::uint8_t>(p) >= static_cast<std::uint8_t>(Part::char_hair) &&
           static_cast<std::uint8_t>(p) <= static_cast<std::uint8_t>(Part::char_gear);
}
// look-link-cs: Link's parts of Character Select's options (its Hair, the vest, the leather, the equipment): rows on
// every Link (the Customize page and Character Select's screen's "Hair and clothes" page), with or without the mod.
inline constexpr bool IsLinkModPart(Part p) {
    return p == Part::hair || p == Part::link_vest || p == Part::link_leather || p == Part::link_gear;
}
// A part that is shown or hidden, not a colour (the settings say "hidden").
inline constexpr bool IsGearSwitch(Part p) { return p == Part::char_gear || p == Part::link_gear; }
// The clothing rows' colours: the mod's palette entries in their order (OoT Character Select v0.2.1 CLOTH_VALUES,
// 1 = Green .. 7 = White), as CoopColors names them; a colour chosen is worn as the nearest of them.
inline constexpr std::array<const char*, 7> kClothPresets = {"green", "red", "blue", "purple", "yellow", "black",
                                                            "white"};

// A part as the menu and the settings name it.
struct PartInfo {
    Part part;
    const char* key;    // in the settings files: look_<key> (the tunic: `color`)
    const char* item;   // the menu's heading: "Hylian Shield"
    const char* name;   // the row: "Frame"
};
// Every part, in the menu's order (by item; not by number).
const std::array<PartInfo, kParts>& Parts();
const PartInfo& InfoOf(Part part);
// A part by its number; nothing for a number this build does not know.
std::optional<Part> PartOf(std::uint8_t number);

struct Look {
    // 0xRRGGBB for each part, by its number. Unset: the game's own look (for
    // the tunic the others then see your player number's colour).
    std::array<std::optional<std::uint32_t>, kParts> colour{};

    std::optional<std::uint32_t>& operator[](Part p) { return colour[static_cast<std::size_t>(p)]; }
    const std::optional<std::uint32_t>& operator[](Part p) const { return colour[static_cast<std::size_t>(p)]; }
    bool operator==(const Look&) const = default;
};

// A part's colour as the settings files have it (coop-options.ini `color`):
// a colour name or #RRGGBB (CoopColors::Parse); "" for unset.
std::string ColourText(const std::optional<std::uint32_t>& colour);

// The look worn and the one waiting for the pause screen to close. No game,
// no files: the rules alone.
class Choice {
public:
    explicit Choice(Look worn = {}) : worn_(worn) {}
    const Look& Worn() const { return worn_; }
    // What a menu row shows: the waiting look, else the worn one.
    const Look& Shown() const { return pending_ ? *pending_ : worn_; }
    // The player chose `look` in the menu. Nothing changes yet. Choosing the
    // worn look again takes a waiting one away.
    void SetPending(const Look& look);
    // The pause screen closed: the waiting look becomes the worn one and is
    // returned, for the caller to apply. Nothing when none waits.
    std::optional<Look> Unpause();

private:
    Look worn_;
    std::optional<Look> pending_;
};

// The two settings files with the look in them: coop-options.ini when the
// game belongs to a kit (`options_ini` given; the kit's launcher hands its
// `color` on as LICHII_COOP_COLOR, which counts before coop.ini), else
// coop.ini. The tunic is `color`, every other part `look_<key>`; an unset
// part comments its line out. True when a text changed.
bool WriteSettings(const Look& look, std::string& coop_ini, std::string* options_ini);
// The parts other than the tunic as a settings text has them (the tunic comes
// with the co-op settings: CoopHook::LoadSettings). A value that is not a
// colour is left unset, and said in `errors`.
Look ReadParts(std::string_view text, std::vector<std::string>* errors = nullptr);
// The test switch LICHII_COOP_LOOK (in-game tests only; a kit never sets it) as a settings text for ReadParts:
// `key:value` pairs split by ',' (a part's settings key without `look_`, e.g. "cap_trim:yellow,boots:#FF0000").
// The module reads it INSTEAD of the settings' parts, so a test's look never takes a lane file's leftovers. A key
// that is no part (or the tunic: that is LICHII_COOP_COLOR) or a pair with no ':' goes to `errors`.
std::string EnvParts(std::string_view value, std::vector<std::string>* errors = nullptr);

// The look as the others get it (PLAYER_LOOK, docs/protocol.md): the set
// parts, by number.
std::vector<std::pair<std::uint8_t, std::uint32_t>> Wire(const Look& look);
// A received look; parts this build does not know are passed over.
Look FromWire(const std::vector<std::pair<std::uint8_t, std::uint32_t>>& parts);

// The tunic's colour as the puppet pack names it (coop_look/<name>.bin, the
// puppets' CoopTunic_<Age>_<Colour> models): the pack colour nearest it
// (CoopColors::TunicOf), lower case; "green", the game's own, when unset.
// The other players' puppets of you wear it. Your own Link is painted in the
// exact colour instead (CoopLookParts::TunicPainting).
std::string TunicName(const std::optional<std::uint32_t>& colour);

// The tunic colour your own Link wears: the chosen one; with none chosen
// ("by player number") your player number's slot colour
// (coop::protocol::slot_color), the colour the others see you in, once the
// number is known (0: not yet, or co-op off); else unset (the game's own).
std::optional<std::uint32_t> OwnTunic(const std::optional<std::uint32_t>& chosen, std::uint8_t number);

// The colour your own Link's tunic files in the puppet pack give it when the
// game starts (colour-agree): at each start the kit (Set-KitSelfTunic,
// puppet_pack/self_tunic.py for Linux and the autotest) copies coop_self/
// files in: green's when the pack has coop_look/green.bin (the module paints
// your colour on them: CoopLookParts::TunicPainted), else your colour's;
// your own tile romfs/Tex/Angin_Tile_S_Alb.bntx.zs (an older pack: over the
// game's Angin_Tile_A_Alb). A start that skipped it
// leaves whatever was copied last, and the game draws what is in the pack, so
// that is the start colour, not LICHII_COOP_SELF_TUNIC: `tile` is the pack's
// tile (nothing: none, "green", the game's own), `self_tile` a colour's
// coop_self file. A tile that is none of them: `hint` (the switch), else
// "green". `hint` is asked first, then every tunic colour (CoopColors::Tunics),
// then green (whose own copies a pack since npc-colour has).
using FileFn = std::function<std::optional<std::vector<std::uint8_t>>(const std::string&)>;
std::string PackStartTunic(const std::optional<std::vector<std::uint8_t>>& tile, const FileFn& self_tile,
                           const std::string& hint);

// The coop.ini the Nucleus Co-op handler wrote for this game (its first line, tools/nucleus/OoTCoop.js COOP_WRITTEN;
// row 194). Nucleus starts each game without the kit's launcher, and its instances share the kit's one puppet pack
// (mods is a link), so the pack's tunic files are never one player's colour there: the wardrobe's repaint is the way.
bool NucleusWrote(std::string_view coop_ini);

// ---------------------------------------------------------------------------
// The module's one look. Any thread, but Frame.

// What applying a look does (the module's: coop_look_live.cpp). Called on
// the game's thread, from Frame.
using Apply = std::function<void(const Look&)>;

// At the module's start: the look of the settings (LICHII_COOP_COLOR, else
// coop-options.ini's or coop.ini's `color`) and what applying one does.
// The worn look is not applied again: the game started in it.
// `unpaused`: called on the frame after any unpause with the look unchanged.
// `preview`: called on the frame after a look is chosen (SetPending), with
// it, while the menu is still open: your own Link wears it at once, for the
// Customize page's live picture (nothing saved or sent: `apply` does that on
// unpause).
void Init(const Look& worn, Apply apply, std::function<void()> unpaused = {}, Apply preview = {});
Look Worn();
Look Shown();
void SetPending(const Look& look);
// The pause screen closed. The look is applied on the game's next frame.
void ApplyOnUnpause();
// hos_coop_frame's every-frame site: applies a look ApplyOnUnpause asked
// for (Init's `apply`), else shows one chosen since the last frame (Init's
// `preview`).
void Frame();


// The Hookshot module's look (coop_look_live.cpp): Start, after the kit's
// switches are set, takes the settings' look (Init), and starts the worker
// that keeps your own Link's tunic in the worn colour; Stop ends it.
// Before the puppets' settings (CoopPuppetConfig::Configure, which reads it)
// and StartModule: sets LICHII_COOP_SELF_TUNIC to the colour of the tunic
// files in the pack (PackStartTunic), or takes it away for the game's green,
// so the puppets (green players' puppet) and the wardrobe (which texels to
// look for) agree with what the game draws (colour-agree).
void AgreeStartTunic();
void StartModule();
// The process ends: the look worker stopped and joined, nothing repainted or freed (the game's threads still run). No
// StartModule after it.
void StopModule();

// The one way your own Link's parts get their colours (coop_look_live.cpp):
// unpause (Init's `apply`) and the Customize page's live picture (`preview`)
// both come through here, so its inside can change without the menu or the
// picture. Any thread. Today a texel write over the gear's textures on the
// heap, not the game's own path (to be replaced: customizer-native).
void PaintOwnLink(const Look& look);
// Row 387: the colour player `number`'s puppet's (Kokiri) tunic is drawn in, as the look worker last painted the
// puppets' tunics (CoopColors::TunicsShown: their colour, or the shared copy's / preset's); unset before its first
// round or for a player it has not seen. For their name tag (coop_hookshot NativeTags). Any thread.
std::optional<std::uint32_t> PuppetTunic(std::uint8_t number);

}  // namespace CoopLook
