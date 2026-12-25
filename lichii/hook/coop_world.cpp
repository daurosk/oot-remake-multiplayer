// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_world.h"
#include "coop_deeds.h"
#include "coop_dungeon.h"
#include "coop_gold_mode.h"
#include "coop_gs_item.h"
#include "coop_pickups.h"
#include "coop_seen.h"
#include "coop_shop_sale.h"
#include "coop_show_delay.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

#include "coop/host/game_items.hpp"
#include "coop/protocol/codec.hpp"
#include "coop/protocol/messages.hpp"
#include "coop/protocol/spawn_guard.hpp"
#include "coop/presence/show_delay.hpp"

namespace CoopWorld {

namespace {

// Every Obj_ pack of build e0f3ccfaf50065ae that has LifeRef and
// DestructionRef (read from the romfs, 2026-11-09), by name part. Left out:
// the chest Obj_TBox_A_04 (opening a chest is a flag, flags.md), shop
// targets and moving obstacles (minigames), the horseback archery's pots
// Obj_Gerudo_HorsebackArcheryPot_* (audit-minigames-coop-0152: they stand
// only while our own round runs and come back at its start, so one rider's
// kept breaks would empty another rider's course), icicles and hammer pillars
// (they fall or tilt rather than break: IsFaller shares their break, never
// their fall), Obj_Well_CandleStick_A_03.
constexpr std::array<std::string_view, 7> kPrefixes{
    "Obj_Pot_",          // pots, the respawning and dream ones too
    "Obj_BrokenBox_",    // crates
    "Obj_LiftRock_",     // rocks Link lifts and throws
    "Obj_BrokenRock_",   // rocks a bomb or hammer breaks
    "Obj_Plant_Grass_",  // grass
    "Obj_RedIce_",       // red ice (melted with blue fire: it goes, no life)
    "Obj_Gerudo_PalmFruit_",  // the Desert Colossus palms' fruit (IsHungFruit)
};
constexpr std::array<std::string_view, 10> kParts{
    "SignBoard_",  "Signboard_",  "GuidePost_",  // cuttable signs, every region's
    "CrackWall_",  "CrackFloor_",     // bombable walls and floors
    "BrokenRock_",                    // Goron and Death Mountain rocks
    "BrokenIcePillar_", "SkullPot_", "Beehive_", "SpiderWeb_",
};

// The grass that is an actor without an Obj_Plant_Grass_ name: every pack
// with the life of Obj_Plant_DestructibleGrass_Base (a pot's: 1, then gone).
// It has no DestructionRef, so the list above missed it; the 13 tufts by
// the Kokiri side of Hyrule Field are the third. The rest of the field's
// grass is foliage, no actor at all, and is not shared (world.md).
constexpr std::array<std::string_view, 4> kGrass{
    "Obj_Plant_DestructibleGrass_Base",
    "Land_Kokiri_Plant_G_01",
    "Land_kokiri_Plant_A_02_DropFixed_03",
    "Land_Kokiri_Zenmai_A_02",
};

} // namespace

bool IsLock(std::string_view name) {
    return name.starts_with("Obj_") && name.find("DoorChainLock") != std::string_view::npos &&
           name.find("HrlCity") == std::string_view::npos;
}

std::uint32_t SmallKeyFlag(std::string_view scene) {
    // One rule with KeyCountOf (rows 106/107): the dungeon is the scene, or the part before its first '_'
    // (GerudoFortress_Adult), and the dungeons are the item list's DungeonInfo.<name>.SmallKeyNum counts.
    const std::optional<std::string> count = KeyCountOf(scene);
    return count ? coop::protocol::flag_hash(*count) : 0;
}

namespace {
// The breakable test without the twin rule (IsGoldTwin needs it on the base name).
bool IsBreakableName(std::string_view name);
}  // namespace

bool IsGoldTwin(std::string_view name) {
    constexpr std::string_view kSuffix = "_Gold";  // OOTRR twin.rs SUFFIX
    if (!name.ends_with(kSuffix) || name.size() == kSuffix.size()) {
        return false;
    }
    return IsBreakableName(name.substr(0, name.size() - kSuffix.size()));
}

bool IsBreakable(std::string_view name) {
    // Row 484: a gold twin is not IsBreakable, so the objects sync (IsShared) and
    // every delete path for breakables leave it alone (a delete hides its item).
    // WorldSync takes it by IsGoldTwin itself (o.twin: life 0 only).
    return !IsGoldTwin(name) && IsBreakableName(name);
}

namespace {
bool IsBreakableName(std::string_view name) {
    if (IsLock(name)) {
        return true;
    }
    for (const auto grass : kGrass) {
        if (name == grass) {
            return true;
        }
    }
    if (!name.starts_with("Obj_")) {
        return false;
    }
    for (const auto prefix : kPrefixes) {
        if (name.starts_with(prefix)) {
            return true;
        }
    }
    for (const auto part : kParts) {
        if (name.find(part) != std::string_view::npos) {
            return true;
        }
    }
    return false;
}
}  // namespace

bool IsHungFruit(std::string_view name) {
    // census-families-rest-0152 p12 (romfs 1.1.1): Obj_Gerudo_PalmFruit_A_01, 40 placed in DesertColossus, life 1,
    // DestructionRef, DropRef (a heart, a nut or a rupee). Its AI (PalmFruit.root.ainb) binds it to a bone of its palm
    // (QueryActorGetReferenceLinkSrcActor, OneShotModelBindSetModelBind). A hit on the palm (Obj_PalmTree.root.ainb:
    // OneShotPalmTreeSendMessage; the palm itself has no drop node) lets it go, and it dies where it lands.
    return name.starts_with("Obj_Gerudo_PalmFruit_");
}

bool IsMovable(std::string_view name) {
    if (!name.starts_with("Obj_") || name.find("BasePosAnchor") != std::string_view::npos) {
        return false;
    }
    // Obj_Goron_Statue_A_01 (Goron City, 2 placed, linked to an Obj_Gimmick_AnswerPosAnchor): the game's movable-box
    // AI (ActorLogicMovableBox, ExecuteMovableBoxControl, IsOnAnswerPos) like the Armos statues (block survey,
    // 2026-11-21).
    return name.find("MovableBox_") != std::string_view::npos ||
           name.starts_with("Obj_SliderBox_") || name.starts_with("Obj_AmosStatue_") ||
           name.starts_with("Obj_Goron_Statue_") || IsRoller(name) || IsGravestone(name);
}

bool IsGravestone(std::string_view name) {
    // The graves Link pulls or pushes (Graveyard_Child: 17 Obj_Tombstone_A_01 and the brothers'
    // Obj_Graveyard_Tombstone_A_01/02). Not the Royal Tomb's A_03: it goes by its flag
    // GraveYard_RoyalFamilyTomb_Open (coop_story), never by a push.
    return name.starts_with("Obj_Tombstone_") || name == "Obj_Graveyard_Tombstone_A_01" ||
           name == "Obj_Graveyard_Tombstone_A_02";
}

bool IsRoller(std::string_view name) {
    return name.starts_with("Obj_") && name.find("RollingRock_") != std::string_view::npos &&
           name.find("RollingRockArea") == std::string_view::npos;
}

bool IsBlockAnchor(std::string_view name) {
    return name == "Obj_MovableBox_BasePosAnchor";
}

// Row 175: every Obj_MovableBox_BasePosAnchor that more than one placed movable
// links to (generated from the romfs Banc by tools/puppet_pack/shared_anchors.py).
// Such an anchor is no single block's own, even when a block stands on it (the
// Hyrule Castle boxes): it is never moved for one block's rest. The game's own
// link (node +0x40) is not read: its layout is not proven, the Banc is.
struct SharedAnchor {
    std::string_view scene;
    float at[3];
};
constexpr SharedAnchor kSharedAnchors[] = {
    {"DodongoCavern", {78.4250f, 99.1771f, -6.5000f}},  // 2 movables, nearest 3.51 m
    {"ForestTemple", {61.2500f, 103.9000f, 2.2500f}},  // 5 movables, nearest 2.25 m
    {"HyruleCastle", {31.6244f, 117.0387f, -146.6301f}},  // 2 movables, nearest 0.00 m
    {"HyruleField", {-145.3997f, 150.9243f, 267.2221f}},  // 7 movables, nearest 0.75 m
};
constexpr float kSharedAnchorM = 0.1f;  // a placed anchor is read back this near its Banc place

bool IsPushedByLink(std::string_view name) {
    return IsMovable(name) && !IsRoller(name);
}

bool IsPushBlock(std::string_view name) {
    return IsMovable(name) && (name.find("MovableBox_") != std::string_view::npos ||
                               name.starts_with("Obj_SliderBox_"));
}

bool IsSign(std::string_view name) {
    return name.starts_with("Obj_") &&
           (name.find("SignBoard_") != std::string_view::npos ||
            name.find("Signboard_") != std::string_view::npos ||
            name.find("GuidePost_") != std::string_view::npos);
}

bool IsFaller(std::string_view name) {
    // The Fire Temple's hammer pillars, and its hammer floor switches (life
    // SwitchHit: life 0 presses it once, its flag does the rest).
    // sync-holes-sweep-0152 p5: the falling icicles (Obj_FallingIcicle_A_01/_A_02, 43 placed: Ice Cavern and
    // Ganon's Castle; romfs: LifeRef MaxLife 4 + DestructionRef, AI isWait/isShake/isFall, no saved key, no room
    // graph reads a plug of theirs). An icicle a player broke (a hit, or its own fall over that player's Link ending
    // in its break) breaks in every game by its own life 0; its shake and fall are never sent or held (each
    // player's own hazard over their own Link, objects.md), and it is never deleted (a life 0 that does not take
    // leaves it hanging after kFallerTries, one line). Flip: drop this line and icicles are each game's own again.
    return name.starts_with("Obj_FireTemple_HammerSlipPillar_") ||
           name.starts_with("Obj_HammerSwitch_") || name.starts_with("Obj_FallingIcicle_");
}

bool IsLyingKey(std::string_view name) {
    return name.starts_with("Obj_Dungeon_SmallKey");
}

bool IsGoldToken(std::string_view name) {
    if (name == "Obj_Token_Gold") {
        return true;
    }
    return IsSeedGoldDrop(name);
}

bool IsSeedGoldDrop(std::string_view name) {
    // audit-rando-coop-locations-0152: OOTRR (pinned v0.9.1) shuffle_skulltulas has the Skulltula drop
    // "<pickup>_GS" (pickup_pack/kit.rs SUFFIX), or "<pickup>_GH" (HANG: one that hangs where the token hangs), in
    // place of its token. Only its pick-up sets the Skulltula's key (slice/skulls.rs NOTE), as the token's does, so
    // it is the token for the world sync: taken once, gone everywhere. Before, only the vanilla name was known and
    // another game's copy stayed takeable.
    // Not "Obj_Token_Gold_Fall": only a broken pot, crate, ... drops it (pot_slice/targets.rs actor_of; a Skulltula
    // that keeps its token drops Obj_Token_Gold, slice/skull_kit.rs kit_actor). As a Skulltula's token it was deleted
    // near a Skulltula taken before, and its pick-up went out as that Skulltula's.
    return CoopGsItem::IsGsItem(name);
}

std::uint64_t TokenId(std::uint64_t skulltula_hash) {
    const std::uint64_t id = skulltula_hash ^ 0x746f6b656e5f6f6bULL;  // "token_ok"
    return id == 0 || id == ~std::uint64_t{0} ? id ^ 1u : id;  // never 0 or ~0 on the wire
}

bool IsGoldSkulltulaKey(std::uint64_t hash) {
    const auto keys = coop::host::gold_skulltula_keys();
    return std::binary_search(keys.begin(), keys.end(), hash);
}

std::uint64_t GoldPlacementOfKey(std::uint64_t key) {
    if (IsGoldSkulltulaKey(key)) {
        return key;
    }
    const std::uint64_t placement = coop::host::gold_skulltula_twin(key);
    return IsGoldSkulltulaKey(placement) ? placement : 0;
}

std::uint64_t PlacementOfTokenId(std::uint64_t id) {
    // TokenId is a fixed XOR (and a flip away from 0 / ~0 on the wire), so the
    // way back is the same call; it only names a Skulltula when the result is one
    // of the 100 placements.
    const std::uint64_t hash = TokenId(id);
    return IsGoldSkulltulaKey(hash) ? hash : 0;
}

bool IsCapstan(std::string_view name) {
    // Turned in place by a player pushing a bar (CapstanParam, Capstan AI; block survey 2026-11-21): the Spirit
    // Temple's three light mirrors (8 turns a lap, CapstanMirrorDirIndex) and the Shadow Temple's room 1 statue
    // (CorrectDirIndex, 6 a lap). The statue's turn is shared as a shifter's (a turn is a move, its rotation sent) and
    // never held; a mirror turns by its bones and follows its Int, and both AIs' directions follow (coop_pivot.h
    // kCapstans); the mirrors' saved direction and the statue's right one are shared Ints (coop_dungeon.h CapstanDir). The Forest
    // Temple's turning floor goes by its named flag instead (coop_pivot.h).
    return name.starts_with("Obj_SpiritTemple_CapstanMirror_") || name == "Obj_ShadowTemple_Statue_A_01";
}

bool IsShifter(std::string_view name) {
    // From the romfs (breakables-2): no LifeRef, moved or turned by their AI
    // when hit, and no 64-bit key, so before this nothing of them was shared.
    return IsCapstan(name) || name.starts_with("Obj_FireTemple_HammerDropFloor_") ||
           name.starts_with("Obj_FireTemple_HammerDropPillar_") ||
           name.starts_with("Obj_FireTemple_HammerStair_") ||
           name.starts_with("Obj_InsideTheDekuTree_FallingLadder_") ||
           // The Deku Tree's falling floors (dungeon-switches): the keyed ones
           // (_A_01, _A_02, with _A_03 the slingshot room's bridge) are shifters
           // too, so the other games see them fall before their key takes them
           // (IsFallTaken). The Shadow Temple's keyed one stays as ground.
           name.starts_with("Obj_InsideTheDekuTree_FallingFloor_") ||
           name == "Obj_ShadowTemple_FallingFloor_A_03";
}

bool IsFallTaken(std::string_view name) {
    // A taken (keyed) piece whose fall or break plays in the game that did it:
    // the falling floors, and the visible parts of a web (the web itself is a
    // breakable and plays its own break on life 0).
    return (IsShifter(name) && name.find("FallingFloor_") != std::string_view::npos) ||
           (name.starts_with("Obj_") && name.find("SpiderWebParts_") != std::string_view::npos);
}

bool IsWorldObject(std::string_view name) {
    // A gold twin is a world object (WorldSync carries and breaks it, natively only), not an IsBreakable one.
    return IsBreakable(name) || IsMovable(name) || IsFaller(name) || IsLyingKey(name) ||
           IsGoldToken(name) || IsShifter(name) || IsGoldTwin(name);
}

// A shifter whose AI would put it back up (hammer drop floors, pillars and
// stair, the Deku Tree ladder): held at the place it was given. The
// falling floors `_A_03` have no AI in their packs: the normal settle.
bool HoldsPlace(std::string_view name) {
    // A capstan is turned again by the next push: never held.
    return IsShifter(name) && !IsCapstan(name) && name.find("FallingFloor_A_03") == std::string_view::npos;
}

std::optional<std::string> KeyCountOf(std::string_view scene) {
    // The scene, then the part before its first '_' (GerudoFortress_Adult).
    for (const std::string_view base : {scene, scene.substr(0, scene.find('_'))}) {
        const std::string name = "DungeonInfo." + std::string(base) + ".SmallKeyNum";
        for (const auto& item : coop::host::item_flags()) {
            if (item.name == name) {
                return name;
            }
        }
    }
    return std::nullopt;
}

namespace {
std::mutex give_back_mutex;
std::vector<std::string> give_backs;
std::vector<std::uint64_t> taken_placements;
} // namespace

// The frame that writes flags saw this Gold Skulltula placement's key go 0 -> 1
// here for another player (FlagWatcher::take_written_for_others, coop_hook.cpp).
// The world sync takes the Skulltula and the token it made away with it: the
// token has no placement of its own, and a game that never saw it through its
// walk (issue 89, 2026-11-17: the token lived less than one walk) would
// otherwise keep it for a second pickup.
void QueueTakenPlacement(std::uint64_t placement) {
    std::lock_guard lock(give_back_mutex);
    if (taken_placements.size() < 256) {
        taken_placements.push_back(placement);
    }
}

std::vector<std::uint64_t> TakeTakenPlacements() {
    std::lock_guard lock(give_back_mutex);
    return std::exchange(taken_placements, {});
}

void QueueGiveBack(std::string count) {
    std::lock_guard lock(give_back_mutex);
    if (give_backs.size() < 64) {
        give_backs.push_back(std::move(count));
    }
}

std::vector<std::string> TakeGiveBacks() {
    std::lock_guard lock(give_back_mutex);
    return std::exchange(give_backs, {});
}

namespace {
std::mutex token_keys_mutex;
std::vector<TokenKeyJob> token_keys;
}  // namespace

void QueueTokenKeys(std::uint64_t placement, int tries) {
    std::lock_guard lock(token_keys_mutex);
    if (token_keys.size() < 64) {
        token_keys.push_back(TokenKeyJob{placement, tries});
    }
}

std::vector<TokenKeyJob> TakeTokenKeys() {
    std::lock_guard lock(token_keys_mutex);
    return std::exchange(token_keys, {});
}

std::string WriteTokenKeys(coop::host::FlagStore& game, TokenKeyJob job) {
    int written = 0;
    int already = 0;
    int failed = 0;
    std::uint64_t missing = 0;  // a key the game's key list does not have: never asked again
    bool store_reads = false;   // the placement (always in the game's list) read: the store works this frame
    for (const std::uint64_t key : {job.placement, coop::host::gold_skulltula_twin(job.placement)}) {
        const coop::protocol::FlagKey k = coop::protocol::FlagKey::key64_flag(key);
        const auto now = game.read(k);
        if (key == job.placement) {
            store_reads = now.has_value();
        }
        if (now && now->value != 0) {
            ++already;
            continue;
        }
        if (game.write(coop::protocol::FlagEntry(k, coop::protocol::FlagKind::boolean, 1))) {
            ++written;
        } else if (!now && store_reads && key != job.placement && !game.busy(k)) {
            // The twin unreadable while the placement reads and the queue has room: not the game's key, no
            // retry can help. With nothing readable (no flag manager yet, a load) it is a refusal: tried again.
            missing = key;
        } else {
            ++failed;
        }
    }
    const int tries = job.tries + 1;
    char line[256];
    if (missing != 0 && failed == 0) {
        std::snprintf(line, sizeof line,
                      "world: %016llx token we made was taken here: %d of its 2 keys written (%d were set), "
                      "key %016llx is not in the game's key list: not written",
                      static_cast<unsigned long long>(job.placement), written, already,
                      static_cast<unsigned long long>(missing));
        return line;
    }
    if (failed > 0 && tries < kTokenKeyTries) {
        QueueTokenKeys(job.placement, tries);
        if (job.tries > 0) {
            return {};  // still refused: no line each frame
        }
        std::snprintf(line, sizeof line,
                      "world: %016llx token we made was taken here: %d of its 2 keys written (%d were set), "
                      "%d refused: trying again",
                      static_cast<unsigned long long>(job.placement), written, already, failed);
        return line;
    }
    if (failed > 0) {
        std::snprintf(line, sizeof line,
                      "world: %016llx token we made was taken here: %d of its 2 keys still refused after %d tries: "
                      "given up (the Skulltula can come back after a reload)",
                      static_cast<unsigned long long>(job.placement), failed, tries);
        return line;
    }
    std::snprintf(line, sizeof line,
                  "world: %016llx token we made was taken here: %d of its 2 keys written (%d were set)%s",
                  static_cast<unsigned long long>(job.placement), written, already,
                  job.tries > 0 ? ", after a retry" : "");
    return line;
}

std::string GiveBack(coop::host::FlagStore& game, std::string_view count) {
    const std::optional<std::string> name = count.empty() ? std::nullopt
                                                           : std::optional<std::string>(count);
    if (!name) {
        return "world: no count to give one back to";
    }
    for (const auto& item : coop::host::item_flags()) {
        if (item.name != *name) {
            continue;
        }
        const coop::host::FlagKey key(item.hash, 0);
        const auto now = game.read(key);
        if (!now) {
            return "world: " + *name + " not readable: nothing given back";
        }
        const auto was = static_cast<std::int32_t>(now->value);
        if (was <= 0) {
            return "world: " + *name + " is " + std::to_string(was) + ": nothing to give back";
        }
        if (!game.write(coop::protocol::FlagEntry(key, item.kind, static_cast<std::uint32_t>(was - 1)))) {
            return "world: " + *name + ": write failed";
        }
        return "world: one given back: " + *name + " " + std::to_string(was) + " -> " +
               std::to_string(was - 1);
    }
    return "world: " + *name + " is no item flag";
}

bool IsGrassActor(std::string_view name) {
    if (IsGoldTwin(name)) {
        return false;  // Obj_Plant_Grass_A_01_Gold: never the grass delete (a delete hides its item, row 484)
    }
    if (name.starts_with("Obj_Plant_Grass_")) {
        return true;
    }
    return std::find(kGrass.begin(), kGrass.end(), name) != kGrass.end();
}

namespace {

namespace proto = coop::protocol;

constexpr std::uint64_t kNoHash = ~std::uint64_t{0};
constexpr std::size_t kMaxInbox = 4096;

// The angle in radians between two turns (0 when either is unknown).
float Turn(const std::optional<CoopObjects::Mat3>& a, const std::optional<CoopObjects::Mat3>& b) {
    if (!a || !b) {
        return 0.0f;
    }
    float trace = 0.0f;  // of a transposed times b: the sum of the products
    for (std::size_t i = 0; i < 9; ++i) {
        trace += (*a)[i] * (*b)[i];
    }
    const float c = std::clamp((trace - 1.0f) / 2.0f, -1.0f, 1.0f);
    return std::acos(c);
}

float Distance(const proto::Vec3& a, const proto::Vec3& b) {
    const float x = a[0] - b[0];
    const float y = a[1] - b[1];
    const float z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

bool Finite(const proto::Vec3& v) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

// The rotation as a unit quaternion the codec takes; none: no turn.
proto::Quat UnitQuat(const std::optional<CoopObjects::Mat3>& m) {
    proto::Quat q{0.0f, 0.0f, 0.0f, 1.0f};
    if (!m) {
        return q;
    }
    const proto::Quat got = CoopObjects::QuatOf(*m);
    const float n =
        std::sqrt(got[0] * got[0] + got[1] * got[1] + got[2] * got[2] + got[3] * got[3]);
    if (!std::isfinite(n) || n < 0.5f || n > 2.0f) {
        return q;
    }
    for (std::size_t i = 0; i < 4; ++i) {
        q[i] = got[i] / n;
    }
    return q;
}

bool HeapPointer(std::uint64_t v);  // below, with the sign probe

const std::string* SceneOfMessage(const proto::Message& m) {
    if (const auto* b = std::get_if<proto::WorldBreak>(&m)) {
        return &b->scene;
    }
    if (const auto* v = std::get_if<proto::WorldMove>(&m)) {
        return &v->scene;
    }
    if (const auto* p = std::get_if<proto::WorldPlace>(&m)) {
        return &p->scene;
    }
    if (const auto* h = std::get_if<proto::WorldHit>(&m)) {
        return &h->scene;
    }
    if (const auto* c = std::get_if<proto::SignCut>(&m)) {
        return &c->scene;
    }
    if (const auto* d = std::get_if<proto::DropSpawn>(&m)) {
        return &d->scene;
    }
    if (const auto* a = std::get_if<proto::DropAsk>(&m)) {
        return &a->scene;
    }
    return nullptr;
}

// A log line: "%016llx" is the hash, the first "%s" the name, the second `more`.
std::string Line(std::string_view format, std::uint64_t hash, const std::string& name,
                 std::string_view more) {
    char hex[24];
    std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(hash));
    std::string out(format);
    if (const auto at = out.find("%016llx"); at != std::string::npos) {
        out.replace(at, 7, hex);
    }
    if (const auto at = out.find("%s"); at != std::string::npos) {
        out.replace(at, 2, name);
        if (const auto next = out.find("%s", at + name.size()); next != std::string::npos) {
            out.replace(next, 2, more);
        }
    }
    return out;
}

// The proof line of another player's move we drew (coop_seen.h, #177 and #84): a falling floor, a boulder or a
// pot, once per follow, when it ends (or the object leaves our walk while followed). Nothing for other objects.
template <class Object>
void SeenMove(const Object& o, std::uint64_t now_us, std::vector<std::string>& notes) {
    if (o.seen_from_us == 0 || o.seen_player == 0) {
        return;
    }
    const double moved = Finite(o.position) && Finite(o.seen_from) ? Distance(o.seen_from, o.position) : 0.0;
    const int p = o.seen_player;
    if (IsShifter(o.name) && o.name.find("FallingFloor_") != std::string::npos) {
        notes.push_back(CoopSeen::Floor(o.name, moved, (now_us - o.seen_from_us) / 1000, p));
    } else if (IsRoller(o.name)) {
        notes.push_back(CoopSeen::Boulder(o.name, moved, p));
    } else if (o.name.starts_with("Obj_Pot_")) {
        notes.push_back(CoopSeen::Pot(o.name, "carried", p));
    }
}

} // namespace

void WorldSync::Receive(const proto::Message& message) {
    if (SceneOfMessage(message) == nullptr) {
        return;
    }
    std::lock_guard lock(inbox_mutex_);
    if (inbox_.size() < kMaxInbox) {
        inbox_.push_back(message);
    }
}

void WorldSync::Reset() {
    trigger_said_.clear();
    trigger_spot_said_.clear();
    scene_.clear();
    scene_since_ = 0;
    objects_.clear();
    broken_.clear();
    held_breaks_.clear();
    remote_.clear();
    gone_.clear();
    went_.clear();
    hits_.clear();
    cuts_.clear();
    skulltulas_.clear();
    skulltulas_seen_us_.clear();
    skulltulas_dead_.clear();
    seed_items_.clear();
    owed_.clear();
    token_spots_.clear();
    // What TakenKey remembered belongs to the session that took it (review of
    // #257): a player who reconnects and loads a different save would otherwise
    // have the Gold Skulltulas that save never took deleted for him. The
    // sets are filled again from the keys of whatever save is loaded.
    taken_token_ids_.clear();
    taken_skulltulas_.clear();
    taken_places_.clear();
    early_.clear();
    anchors_.clear();
    anchor_holds_.clear();
    anchor_of_.clear();
    refunds_.clear();
    refund_notes_.clear();
    own_drops_.clear();
    lent_hash_ = 0;
    lent_key_ = 0;
    lend_back_.clear();
    lend_quiet_until_ = 0;
    player_.reset();
    probe_.Reset();
    // And a placement queued from another player's write just before the
    // session ended (QueueTakenPlacement): applied in the next session it would
    // take a Skulltula that save never took, the same fault as the sets above.
    TakeTakenPlacements();
    std::lock_guard lock(inbox_mutex_);
    inbox_.clear();
}

std::uint8_t WorldSync::MoverOf(std::uint64_t hash) const {
    for (const auto& [address, o] : objects_) {
        if (o.hash == hash && o.ours) {
            return self_;
        }
    }
    const auto r = remote_.find(hash);
    return r != remote_.end() && !r->second.samples.empty() ? r->second.player : 0;
}

std::vector<std::uint64_t> WorldSync::Removes() const {
    std::vector<std::uint64_t> out;
    for (const auto& [address, o] : objects_) {
        if (o.remove) {
            out.push_back(address);
        }
    }
    return out;
}

std::optional<std::string> WorldSync::TookKey(std::uint64_t hash) const {
    for (const Gone& g : gone_) {
        if (g.object.key && g.object.hash == hash) {
            return g.object.count;
        }
    }
    for (const auto& [address, o] : objects_) {
        if (!o.key || o.hash != hash || !player_ || !Finite(o.position) ||
            Distance(*player_, o.position) > kBreakReachM) {
            continue;
        }
        // Off the walk next to our Link: taken. Still on it but lifted from
        // where it lay: Link is picking it up (the game raises it to his
        // hands before it goes), so the count rises here too.
        if (o.missed > 0 || Distance(o.position, o.first_position) >= kLiftedM) {
            return o.count;
        }
    }
    return std::nullopt;
}

std::uint64_t WorldSync::IdentifyToken(const proto::Vec3& at, std::uint64_t now_us) {
    if (!Finite(at)) {
        return 0;
    }
    auto& spots = token_spots_[scene_];
    // The id only says which token a break is about; it is never written into
    // the game (see Token()). So the nearest guess is good enough here: the
    // side that receives the break finds its own token by where it was, not by
    // this id (Token()).
    std::uint64_t best = 0;
    float best_m = kTokenNearM;
    for (const auto& [hash, where] : skulltulas_) {
        if (const float m = Distance(where, at); m <= best_m) {
            best = TokenId(hash);
            best_m = m;
        }
    }
    if (best == 0) {
        best_m = kTokenSpotM;
        for (const auto& [id, where] : spots) {
            if (const float m = Distance(where, at); m <= best_m) {
                best = id;
                best_m = m;
            }
        }
    }
    if (best == 0) {
        // A Skulltula that died and left our walk a moment ago, farther off:
        // the one that left last, the nearer one on a tie. Never one whose
        // token is known already (a token of a Skulltula with no placement
        // must not take its id), nor one that left alive (its room unloaded).
        std::uint64_t latest = 0;
        best_m = kTokenFarM;
        for (const auto& [hash, where] : skulltulas_) {
            const auto seen = skulltulas_seen_us_.find(hash);
            if (seen == skulltulas_seen_us_.end() || seen->second >= now_us ||
                now_us - seen->second > kTokenAfterUs) {
                continue;  // still in this walk, or gone too long ago
            }
            if (!skulltulas_dead_.contains(hash) || spots.contains(TokenId(hash))) {
                continue;
            }
            const float m = Distance(where, at);
            if (m <= kTokenFarM && (seen->second > latest || (seen->second == latest && m < best_m))) {
                best = TokenId(hash);
                latest = seen->second;
                best_m = m;
            }
        }
    }
    if (best != 0 && spots.size() < 512) {
        spots[best] = at;
    }
    return best;
}

void WorldSync::Token(const proto::WorldBreak& b) {
    if (CoopGoldMode::OwnSkulltulas()) {
        return;  // race mode or items off: another game's token is nothing of ours
    }
    auto& spots = token_spots_[scene_];
    // The token whose key `b` names is taken here too, whichever id the two
    // games picked. The id is a distance guess; the placement is the fact, and
    // our own token may carry another guess entirely. So the key's own
    // placement (`PlacementOfTokenId`) is what decides: our token is deleted,
    // and so is any Gold token at the place the break names.
    std::uint64_t placement = PlacementOfTokenId(b.hash);
    if (placement != 0) {
        if (spots.size() < 512 && Finite(b.position)) {
            spots.emplace(b.hash, b.position);
        }
    }
    std::size_t deleted = 0;
    for (auto& [address, o] : objects_) {
        if (!IsGoldToken(o.name) || o.remove) {
            continue;
        }
        const bool same = placement != 0 && o.hash == TokenId(placement);
        const bool here = Finite(b.position) && Finite(o.position) &&
                          Distance(o.position, b.position) <= kTokenSpotM;
        if (same || here) {
            o.remove = true;
            ++deleted;
        }
    }
    if (deleted != 0) {
        char hex[24];
        std::snprintf(hex, sizeof hex, "%016llx",
                      static_cast<unsigned long long>(placement != 0 ? placement : b.hash));
        refund_notes_.push_back("world: token " + std::string(hex) +
                                " taken elsewhere: " + std::to_string(deleted) + " deleted here");
    }
}

void WorldSync::Drain(std::uint64_t now_us) {
    std::vector<proto::Message> inbox;
    {
        std::lock_guard lock(inbox_mutex_);
        inbox.swap(inbox_);
    }
    for (proto::Message& m : inbox) {
        if (*SceneOfMessage(m) != scene_) {
            // The server's replay for a scene can come before our walk has
            // seen that scene: kept until the scene changes.
            if (!std::holds_alternative<proto::WorldMove>(m) && early_.size() < kMaxInbox) {
                early_.push_back(std::move(m));
            }
            continue;
        }
        if (const auto* d = std::get_if<proto::DropSpawn>(&m)) {
            if (CoopShopSale::SeedTokensElsewhere() && (d->flags & proto::drop_spawn::sourced) != 0 &&
                d->source.kind == proto::ObjectKind::placed && IsGoldSkulltulaKey(d->source.value) &&
                proto::spawn_guard::IsSkulltulaDropActor(d->actor)) {
                seed_items_[d->source.value] = d->actor;
            }
        } else if (std::holds_alternative<proto::DropAsk>(m)) {
            for (auto& [address, o] : objects_) {
                o.named = false;  // a player came in: TellDrops says them again
            }
        } else if (const auto* b = std::get_if<proto::WorldBreak>(&m)) {
            if (CoopDungeon::IsOwnLock(b->hash)) {
                continue;  // an older game's: Ganondorf's chain is each player's own
            }
            if ((b->flags & proto::world_break::restored) != 0) {
                broken_.erase(b->hash);
                for (auto& [address, o] : objects_) {
                    if (o.hash == b->hash) {
                        o.remove = false;
                        o.life_written_us = 0;
                    }
                }
            } else if (const auto known = broken_.find(b->hash); known == broken_.end()) {
                Break k;
                k.got_us = now_us;
                k.kept = (b->flags & proto::world_break::kept) != 0;
                k.player = b->player_number;
                broken_.emplace(b->hash, k);
                // Our own take of the same small key that has not gone out
                // yet: the key is already off our walk next to our Link (or
                // waiting out kGoneHoldUs). Theirs was first: ours goes back.
                if (const auto count = TookKey(b->hash)) {
                    give_back_.push_back(*count);
                }
                Token(*b);
            } else if ((b->flags & proto::world_break::kept) != 0 && known->second.local && known->second.kept) {
                // Both games opened this lock at once: two keys went for one
                // door. The higher player number gives its key back.
                if (b->player_number != self_ && self_ > b->player_number &&
                    !known->second.refunded) {
                    Refund(known->second, b->hash, now_us, "opened by both at once");
                }
            } else if (known->second.local && known->second.key) {
                // We took this small key too, and the server, which keeps the
                // first break only, relayed theirs: they were first. Ours goes
                // back, so the shared count rose once (issue 102). A lying key's
                // break is kept (LocalBreak), and the server relays a repeated
                // kept break too, so both takers hear the other's: as for a lock
                // opened by both, only the higher player number gives back.
                const bool kept_key = (b->flags & proto::world_break::kept) != 0;
                if (!kept_key || (b->player_number != self_ && self_ > b->player_number)) {
                    known->second.key = false;
                    give_back_.push_back(known->second.count);
                    Token(*b);
                }
            } else if (known->second.local && now_us - known->second.got_us < kEchoUs) {
                // The life 0 we read a moment ago was this player's break
                // (it reached our copy through the enemy sharing first).
                known->second.local = false;
            }
        } else if (const auto* v = std::get_if<proto::WorldMove>(&m)) {
            Remote& r = remote_[v->hash];
            const bool fresh = !r.samples.empty() && now_us - r.got_us < kRemoteHoldUs;
            if (fresh && r.player != v->player_number) {
                if (v->player_number > r.player) {
                    continue;  // two movers: the lower number keeps it
                }
                r.samples.clear();
            }
            if (!fresh) {
                r.samples.clear();
            }
            r.player = v->player_number;
            r.got_us = now_us;
            if (r.samples.empty()) {
                r.seed = true;  // fix-box-sync-0144: a new run of moves starts from where our copy stands (Move)
            }
            if (r.samples.empty() || v->time_us > r.samples.back().time_us) {
                r.samples.push_back({v->time_us, v->position, v->rotation});
                if (r.samples.size() > kKeepSamples) {
                    r.samples.pop_front();
                }
            }
            // Row 305 (a lifted rock stayed at the lift spot in the other game while its carrier walked): the carrier
            // held it still, so its rest place came, then it walked on with it. A move sent after that place is the
            // newer pose; the old place would win in PoseAt whenever the moves are a little apart and pull our copy
            // back to it. A late move from before the place (moves are unreliable, places reliable) is stamped at
            // least kRestUs before the place was sent, so it leaves the place alone.
            // Part 2: a carrier who takes it again over a slow link (its move reaches us > kPlaceStaleUs after the
            // place) is caught in its own clock by place_after_us; the arrival test stays for a placer we had no
            // move from (and for a slowly drifting object, whose moves may run up to its place).
            if (r.place && ((r.place_after_us && v->time_us > *r.place_after_us) ||
                            v->time_us + kPlaceStaleUs > r.place->time_us)) {
                r.place.reset();
                r.place_after_us.reset();
            }
            if (r.newest_move_us == 0 || r.newest_mover != v->player_number || v->time_us > r.newest_move_us) {
                r.newest_move_us = v->time_us;
                r.newest_mover = v->player_number;
            }
        } else if (const auto* h = std::get_if<proto::WorldHit>(&m)) {
            auto& waiting = hits_[h->hash];
            if (waiting.size() < proto::kMaxWorldHitsPerObject) {
                waiting.emplace_back(h->at, h->from);
            }
        } else if (const auto* c = std::get_if<proto::SignCut>(&m)) {
            if (cuts_.contains(c->hash) || cuts_.size() < proto::kMaxWorldHitObjects) {
                cuts_[c->hash] = c->words;
            }
        } else if (const auto* p = std::get_if<proto::WorldPlace>(&m)) {
            Remote& r = remote_[p->hash];
            r.place = Sample{now_us, p->position, p->rotation};
            ++r.place_serial;
            r.place_after_us.reset();
            if (r.newest_move_us != 0 && r.newest_mover == p->player_number) {
                r.place_after_us = r.newest_move_us + kPlaceAfterUs;
            }
            if (r.samples.empty()) {
                r.player = p->player_number;
            }
        }
    }
}

void WorldSync::LocalBreak(Object& o, std::uint64_t now_us, const char* how, Out& out, bool held) {
    if (o.sent_break || broken_.contains(o.hash)) {
        return;
    }
    // fix-rock-midair-0140 (owner 12-10: thrown rocks break in mid air): our copy of an object another game was
    // moving live broke here (the stand-in's own drop lands at once while the thrower's rock still flies). Sent at
    // once it deleted the mover's rock in the air. So it is held (HeldBreaks): the mover's break, or its rest place
    // (put down whole), drops it; else it is sent once the mover stopped, so a real hit here is never lost.
    if (!held && !o.ours && o.followed_us != 0 && now_us - o.followed_us < kQuietUs) {
        if (!held_breaks_.contains(o.hash)) {
            Held h;
            h.object = o;
            h.at_us = now_us;
            h.how = how;
            if (const auto r = remote_.find(o.hash); r != remote_.end()) {
                h.place_serial = r->second.place_serial;
            }
            held_breaks_.emplace(o.hash, std::move(h));
            out.notes.push_back(Line("world: %016llx %s broken here while another player moves it (%s): held "
                                     "until the mover says", o.hash, o.name, how));
        }
        o.sent_break = true;
        return;
    }
    o.sent_break = true;
    Break k;
    k.got_us = now_us;
    k.local = true;
    k.key = o.key;
    k.count = o.count;
    k.kept = o.kept;
    // Our own lock: the key our game spent on it is used up here, so it can
    // never also pay for another lock's give-back.
    k.paid = o.kept && TakeOwnDrop(now_us);
    broken_.emplace(o.hash, k);
    proto::WorldBreak b;
    b.scene = scene_;
    b.hash = o.hash;
    b.position = Finite(o.position) ? o.position : proto::Vec3{};
    // A lying small key (fix-small-key-edges-0143) has no 64-bit key and no saved Bool of its own (the Shadow
    // Temple's is not mapped; the Gerudo Fortress ones are Obj_Dungeon_SmallKey_GerudoFortress_*): its break is kept as a lock's is, so the
    // server never forgets it when the scene empties and a later entrant or joiner never finds it lying again.
    if (o.kept || IsLyingKey(o.name)) {
        b.flags = proto::world_break::kept;
    }
    if (o.kept) {
        if (SmallKeyFlag(scene_) == 0 && !no_key_logged_) {
            no_key_logged_ = true;
            out.notes.push_back(Line("world: %016llx %s opened in a scene with no small key count%s",
                                     o.hash, o.name, " (a second key here cannot go back)"));
        }
    }
    out.send.emplace_back(std::move(b));
    if (o.name.starts_with("Obj_Pot_")) {
        ++CoopDeeds::Tally().pots;  // the dungeon report card
    }
    out.notes.push_back(Line("world: %016llx %s broken here (%s): sent", o.hash, o.name, how));
    if (IsGoldToken(o.name)) {
        // A token we made carries no placement for the game's own pickup to set: we set its keys.
        const std::uint64_t placement = PlacementOfTokenId(o.hash);
        if (const auto w = owed_.find(placement); placement != 0 && w != owed_.end() && w->second.made) {
            out.token_keys.push_back(placement);
        }
    }
}

void WorldSync::HeldBreaks(std::uint64_t now_us, Out& out) {
    for (auto it = held_breaks_.begin(); it != held_breaks_.end();) {
        const std::uint64_t hash = it->first;
        Held& h = it->second;
        if (broken_.contains(hash)) {
            out.notes.push_back(Line("world: %016llx %s: the mover's break came: ours not sent%s", hash,
                                     h.object.name, ""));
            it = held_breaks_.erase(it);
            continue;
        }
        const auto r = remote_.find(hash);
        if (r != remote_.end() && r->second.place && r->second.place_serial != h.place_serial) {
            // The mover put it down whole after our copy broke: the stand-in's drop broke ours, not a hit.
            out.notes.push_back(Line("world: %016llx %s: the mover put it down whole: ours not sent%s", hash,
                                     h.object.name, ""));
            it = held_breaks_.erase(it);
            continue;
        }
        const bool live = r != remote_.end() && !r->second.samples.empty() && now_us - r->second.got_us < kQuietUs;
        if (live || now_us - h.at_us < kQuietUs) {
            ++it;
            continue;
        }
        // No break and no rest place from the mover once it stopped: our break was a real one (a hit here).
        const bool here = std::any_of(objects_.begin(), objects_.end(),
                                      [hash](const auto& e) { return e.second.hash == hash; });
        const std::string how = h.how + ", held: the mover sent no break";
        LocalBreak(h.object, now_us, how.c_str(), out, true);
        if (const auto b = broken_.find(hash); b != broken_.end() && !here) {
            b->second.seen_go = true;
            b->second.gone_us = now_us;
        }
        it = held_breaks_.erase(it);
    }
}

void WorldSync::Refund(Break& b, std::uint64_t hash, std::uint64_t now_us, const char* why) {
    const std::uint32_t key = SmallKeyFlag(scene_);
    if (key == 0) {
        return;  // no key count here (logged once by LocalBreak)
    }
    // Both at once: our own break already took the key we spent on it (paid).
    // Else a drop of our count must be there, and is used up.
    if (!b.paid && !TakeOwnDrop(now_us)) {
        // Our count did not drop: our player spent nothing on it (the room
        // unloaded beside us, or another's spend came in): nothing back.
        refund_notes_.push_back(Line("world: %016llx lock %s, but no key of ours went: none back%s",
                                     hash, why, ""));
        return;
    }
    b.paid = false;
    b.refunded = true;
    refunds_.push_back(key);
    refund_notes_.push_back(Line("world: %016llx lock %s: one key back%s", hash, why, ""));
}

bool WorldSync::TakeOwnDrop(std::uint64_t now_us) {
    const std::uint32_t key = SmallKeyFlag(scene_);
    std::erase_if(own_drops_, [now_us](const auto& d) { return now_us - d.second > kOwnDropUs; });
    const auto drop = std::find_if(own_drops_.begin(), own_drops_.end(),
                                   [key](const auto& d) { return d.first == key; });
    if (key == 0 || drop == own_drops_.end()) {
        return false;
    }
    own_drops_.erase(drop);
    return true;
}

void WorldSync::OwnCountDrop(std::uint32_t key_flag, std::uint64_t now_us) {
    // A lent key's take-back is never seen as a drop (coop::host::LentKeys
    // keeps it from the flag watcher); a spend of the lent key comes here.
    if (own_drops_.size() < 16) {
        own_drops_.emplace_back(key_flag, now_us);
    }
}

void WorldSync::Lend(Object& o, Break& b, std::uint64_t now_us, Out& out) {
    // A boss door's lock opens on the boss key and spends no small key (BossDoorChainLock.root): a small
    // key lent there was only taken back again (row 73 phase 2). The boss key is shared already.
    if (const CoopDungeon::LockDoor* door = CoopDungeon::LockDoorOf(o.hash); door != nullptr && door->boss) {
        return;
    }
    const std::uint32_t key = SmallKeyFlag(scene_);
    if (key == 0 || b.lent || b.refunded || b.lends >= kMaxLends || lent_hash_ != 0 ||
        now_us < lend_quiet_until_ || now_us - o.held_us < kLendWaitUs) {
        return;
    }
    b.lent = true;
    ++b.lends;
    lent_hash_ = o.hash;
    lent_key_ = key;
    out.key_lends.push_back(key);
    out.notes.push_back(Line("world: %016llx %s was opened by another player and is shut here with our "
                             "Link at it: one key lent to open it%s",
                             o.hash, o.name, ""));
}

void WorldSync::TakeBack(Break& b, std::uint64_t hash, std::uint64_t now_us, const char* why) {
    b.lent = false;
    if (lent_hash_ != hash) {
        return;
    }
    lent_hash_ = 0;
    lend_back_.push_back(lent_key_);
    lend_quiet_until_ = now_us + kLendQuietUs;
    refund_notes_.push_back(Line("world: %016llx lent key not used (%s): taken back%s", hash, why, ""));
}

void WorldSync::LentGone(Break& b, std::uint64_t hash, std::uint64_t now_us) {
    if (!TakeOwnDrop(now_us)) {
        TakeBack(b, hash, now_us, "the lock went with no key of ours spent");
        return;
    }
    b.lent = false;
    b.refunded = true;  // settled: nothing more goes back for this lock
    lent_hash_ = 0;
    lend_quiet_until_ = now_us + kLendQuietUs;
    refund_notes_.push_back(Line("world: %016llx lock opened here with the lent key%s%s", hash, "", ""));
}

void WorldSync::ForgetKept() {
    lent_hash_ = 0;  // the save's key counts are written in: nothing to take back
    std::erase_if(broken_, [](const auto& b) { return b.second.kept; });
    for (auto& [address, o] : objects_) {
        if (o.kept) {
            o.remove = false;
            o.life_written_us = 0;
        }
    }
}

void WorldSync::DoorOpenedElsewhere(std::uint64_t lock, std::uint8_t from, std::uint64_t now_us) {
    if (lock == 0 || (from != 0 && from == self_) || broken_.contains(lock)) {
        return;  // ours, or the record is there (their WORLD_BREAK, our own open)
    }
    const auto o = std::find_if(objects_.begin(), objects_.end(),
                                [lock](const auto& e) { return e.second.hash == lock && e.second.kept; });
    if (o == objects_.end() || o->second.sent_break || o->second.remove) {
        return;  // not in our walk: it reads the Bool when its room loads and removes itself
    }
    Break k;
    k.got_us = now_us;
    k.kept = true;
    broken_.emplace(lock, k);
    char who[48];
    std::snprintf(who, sizeof who, " (player %u)", static_cast<unsigned>(from));
    refund_notes_.push_back(Line("world: %016llx %s: its door's open Bool came from another game%s: shut here, "
                                 "opened as their break",
                                 lock, o->second.name, who));
}

void WorldSync::OweToken(std::uint64_t placement, const proto::Vec3& at, std::uint64_t now_us) {
    if (placement == 0 || CoopGoldMode::OwnSkulltulas() || !Finite(at) || IsSkulltulaTaken(placement) ||
        IsTokenTaken(TokenId(placement)) || owed_.contains(placement) || owed_.size() >= 64) {
        return;
    }
    if (CoopShopSale::SeedTokensElsewhere()) {
        // The seed may have put another item here: a token of ours would count one the seed never placed and set the
        // spot's key, so its item was lost. It waits for the name from a game that has it lying (SettleOwed).
        refund_notes_.push_back("world: randomizer: a Gold Skulltula died in another game: its seed item is owed here");
    }
    Owed w;
    w.at = at;
    w.due_us = now_us + kTokenOwedUs;
    owed_.emplace(placement, w);
}

std::vector<WorldSync::MadeToken> WorldSync::MadeTokens() const {
    std::vector<MadeToken> made;
    for (const auto& [placement, w] : owed_) {
        if (w.made) {
            made.push_back({placement, w.at, w.actor, w.name});
        }
    }
    return made;
}

void WorldSync::BindMadeToken(std::uint64_t placement, std::uint64_t actor) {
    if (const auto w = owed_.find(placement); w != owed_.end() && w->second.made && w->second.actor == 0) {
        w->second.actor = actor;
    }
}

void WorldSync::SettleOwed(std::uint64_t now_us, Out& out) {
    for (auto it = owed_.begin(); it != owed_.end();) {
        const std::uint64_t placement = it->first;
        Owed& w = it->second;
        const std::uint64_t id = TokenId(placement);
        if (IsTokenTaken(id) || IsSkulltulaTaken(placement)) {
            it = owed_.erase(it);  // taken by someone: TakenKey removes what is here
            continue;
        }
        std::vector<Object*> tokens;
        for (auto& [address, o] : objects_) {
            if (IsGoldToken(o.name) && o.hash == id && !o.remove) {
                tokens.push_back(&o);
            }
        }
        if (!w.made) {
            if (!tokens.empty()) {
                out.notes.push_back(Line("world: %016llx %s owed here: our game made it itself", placement, tokens.front()->name, ""));
                it = owed_.erase(it);
                continue;
            }
            if (CoopShopSale::SeedTokensElsewhere()) {
                const auto item = seed_items_.find(placement);
                w.name = item != seed_items_.end() ? item->second : std::string();
            } else {
                w.name = "Obj_Token_Gold";
            }
            if (now_us >= w.due_us && !w.name.empty()) {
                w.made = true;
                out.notes.push_back(Line("world: %016llx %s owed here (its Gold Skulltula died in another game, "
                                         "none made here): made by us",
                                         placement, w.name, ""));
            }
            ++it;
            continue;
        }
        // Ours is the one the director made; any other of this id is our game's own, made late.
        for (Object* o : tokens) {
            if (w.actor != 0 && o->address != w.actor) {
                o->remove = true;
                out.notes.push_back(Line("world: %016llx %s made twice here: our game's own deleted", placement, o->name, ""));
            }
        }
        ++it;
    }
}

void WorldSync::TellDrops(std::uint64_t now_us, Out& out) {
    if (!CoopShopSale::SeedTokensElsewhere() || CoopGoldMode::OwnSkulltulas()) {
        return;  // every Skulltula leaves a token: nothing to name
    }
    for (auto& [address, o] : objects_) {
        if (o.named || o.remove || !IsGoldToken(o.name) || !Finite(o.position) ||
            !proto::spawn_guard::IsSkulltulaDropActor(o.name)) {
            continue;
        }
        const std::uint64_t placement = PlacementOfTokenId(o.hash);
        if (placement == 0 || IsSkulltulaTaken(placement)) {
            continue;
        }
        o.named = true;
        proto::DropSpawn d;
        d.id = {proto::ObjectKind::made, self_, placement};
        d.scene = scene_;
        d.actor = o.name;
        d.position = o.position;
        d.time_us = now_us;
        d.flags = proto::drop_spawn::sourced;
        d.source = {proto::ObjectKind::placed, 0, placement};
        out.send.emplace_back(std::move(d));
        out.notes.push_back(Line("world: randomizer: %016llx left %s here: named to the other games", placement, o.name, ""));
    }
}

void WorldSync::TakenKey(std::uint64_t placement) {
    if (placement == 0) {
        return;
    }
    const std::uint64_t id = TokenId(placement);
    // Kept for the rest of the scene: a token the game makes later (its own
    // copy of the Skulltula died after this) is taken away as the walk sees
    // it, without another key check.
    if (taken_token_ids_.size() < 256) {
        taken_token_ids_.insert(id);
    }
    // The Skulltula itself too: one killed in one game stayed standing in the
    // other, and its token was the second pickup (issue 89, 2026-11-17).
    if (taken_skulltulas_.size() < 256) {
        taken_skulltulas_.insert(placement);
    }
    // And where that Skulltula stood: the token our game makes may carry
    // another guess than ours (IdentifyToken is a distance match), so the place
    // is what finds it.
    if (const auto where = skulltulas_.find(placement); where != skulltulas_.end()) {
        RememberTakenPlace(where->second);
    }
    for (auto& [address, o] : objects_) {
        const bool gold = o.name == "Enemy_Skulltula_Gold" && o.hash == placement;
        // The token the Skulltula made carries the id; a token that never got one
        // carries no hash of ours and is left to its own walk.
        const bool token = IsGoldToken(o.name) && (o.hash == id || o.hash == placement);
        const bool near = IsGoldToken(o.name) && NearTakenPlace(o.position);
        if (o.remove || (!gold && !token && !near)) {
            continue;
        }
        o.remove = true;
        refund_notes_.push_back(gold ? "world: a Gold Skulltula here goes (its key is 1)"
                                    : "world: a Gold Skulltula's token here goes (its key is 1)");
    }
}

void WorldSync::NotTaken(std::uint64_t address) {
    if (const auto it = objects_.find(address); it != objects_.end()) {
        it->second.not_taken = true;
    }
}

void WorldSync::RememberTakenPlace(const proto::Vec3& at) {
    if (!Finite(at)) {
        return;
    }
    auto& places = taken_places_[scene_];
    if (places.size() >= 128) {
        return;
    }
    places.push_back(at);
}

bool WorldSync::NearTakenPlace(const proto::Vec3& at) const {
    const auto places = taken_places_.find(scene_);
    if (places == taken_places_.end() || !Finite(at)) {
        return false;
    }
    for (const proto::Vec3& p : places->second) {
        if (Distance(p, at) <= kTokenNearM) {
            return true;
        }
    }
    return false;
}

void WorldSync::MakeBreak(Object& o, Break& b, std::uint64_t now_us, Out& out) {
    if (ending_.contains(o.address)) {
        return;  // it burns, breaks or melts by its own end (a web or red ice has no life: deleted 0.4 s in before)
    }
    if (o.twin) {
        TwinBreak(o, b, now_us, out);
        return;
    }
    if (o.remove || b.local) {
        return;  // our own break: the game is doing it
    }
    if (o.kept && player_ && Finite(o.position)) {
        const float away = Distance(*player_, o.position);
        if (away <= kLockHoldM) {
            // Our Link is at this door: never take the lock from under them (they
            // may be opening it). A player with no key would be stuck here (the
            // opener spent the group's key), so a key is lent for it.
            if (o.held_us == 0) {
                o.held_us = now_us;
                // A fresh approach after kLendResetUs away from this lock: the lend count starts again, so the
                // cap only stops a quick to-and-fro and never leaves the door shut for the rest of the dungeon.
                if (b.lends > 0 && !b.lent && b.at_us != 0 && now_us - b.at_us >= kLendResetUs) {
                    b.lends = 0;
                    out.notes.push_back(Line("world: %016llx %s: away from it a while: keys can be lent again%s",
                                             o.hash, o.name, ""));
                } else if (b.lends >= kMaxLends && !b.lent) {
                    out.notes.push_back(Line("world: %016llx %s: %s keys lent for it already: none now until our "
                                             "Link was away from it a while",
                                             o.hash, o.name, std::to_string(kMaxLends)));
                }
            }
            b.at_us = now_us;
            Lend(o, b, now_us, out);
            return;
        }
        o.held_us = 0;
        if (b.lent) {
            if (away <= kLendAwayM) {
                return;  // a step back with the lent key: the lock stays
            }
            TakeBack(b, o.hash, now_us, "our Link left the lock");
        }
    }
    if (o.kept) {
        return;  // the lock stays: our player opens it with a lent key (Lend)
    }
    if (o.key) {
        // Taken in another game: ours goes at once (no life, no wait), also
        // in a game that loads the room later (the server's break).
        o.remove = true;
        out.notes.push_back(
            Line("world: %016llx %s taken by another player: deleted%s", o.hash, o.name, ""));
        return;
    }
    if (CoopPickups::IsOneTimeHolder(o.hash)) {
        // Row 219: a seed's one-time pot, crate or beehive gives its item once (the breaker got it); a life of 0
        // here would break ours natively and drop the item a second time. Ours goes at once, as a taken key.
        o.remove = true;
        out.notes.push_back(
            Line("world: %016llx %s broken by another player: a one-time holder, deleted%s", o.hash, o.name,
                 " (its item was given there)"));
        if (b.player != 0 && o.name.starts_with("Obj_Pot_")) {
            out.notes.push_back(CoopSeen::Pot(o.name, "broken", b.player));  // proof line (#84)
        }
        return;
    }
    if (o.faller) {
        // It falls and stays (a bridge): never deleted. Life 0 makes the
        // game drop it; written again each second until the life reads 0
        // (a pillar that loaded fallen reads 0 already, nothing to write),
        // at most kFallerTries times: then one line, and it is left standing.
        if (o.life && *o.life > 0 && o.faller_tries <= kFallerTries &&
            (o.life_written_us == 0 || now_us - o.life_written_us >= kFallerRetryUs)) {
            if (o.faller_tries == kFallerTries) {
                ++o.faller_tries;
                out.notes.push_back(Line("world: %016llx %s did not fall on life 0 (%s): left standing",
                                         o.hash, o.name, std::to_string(kFallerTries) + " tries"));
                return;
            }
            ++o.faller_tries;
            out.lives.push_back({o.address, 0, 0, {}});
            out.notes.push_back(Line("world: %016llx %s %s", o.hash, o.name,
                                     o.life_written_us == 0 ? "felled by another player"
                                                            : "still standing: life 0 again"));
            o.life_written_us = now_us;
        }
        return;
    }
    if (b.got_us <= o.first_us + kStaleUs) {
        // Broken before we ever saw it (we came later, or it loaded later).
        o.remove = true;
        out.notes.push_back(
            Line("world: %016llx %s was broken before we saw it: deleted%s", o.hash, o.name, ""));
        return;
    }
    const bool alive = !o.life || *o.life > 0;
    if (o.life_written_us == 0) {
        if (o.life && alive) {
            out.lives.push_back({o.address, 0, 0, {}});
        }
        o.life_written_us = now_us;
        // census-families-rest-0152 p12 review: the breaker threw it and its moves came with its break (both in one
        // walk after a stall, or held by KeepsForTrigger), so Move never followed them: still its mover's roll.
        if (const auto r = remote_.find(o.hash); !o.ours && !o.hung && r != remote_.end() && !r->second.place &&
                                                 !r->second.samples.empty() && r->second.player == b.player) {
            o.followed_us = now_us;
        }
        out.notes.push_back(Line("world: %016llx %s broken by another player%s", o.hash, o.name,
                                 o.life ? "" : " (no life: deleted after a wait)"));
        if (b.player != 0 && o.name.starts_with("Obj_Pot_")) {
            out.notes.push_back(CoopSeen::Pot(o.name, "broken", b.player));  // proof line (#84), once per break
        }
        return;
    }
    // Still standing. Grass does not go when its life is 0; something with
    // no life has nothing to write; a life that is back above 0 did not take.
    const std::uint64_t wait = o.grass || !o.life ? kDeleteGrassUs : kDeleteUs;
    if (now_us - o.life_written_us >= wait && (o.grass || alive)) {
        o.remove = true;
        out.notes.push_back(
            Line("world: %016llx %s still stands after the break: deleted%s", o.hash, o.name, ""));
    }
}

// fix-gold-twin-look-sync-0144: a randomizer gold twin broken in any game is broken in every game while anyone is
// in the scene (the server's list, as a pot's), but only ever by the game itself: OOTRR's scene logic makes the
// twin's item from the twin's own Dead, which a delete never raises (row 484). So: life 0, again each second while
// it stands, at most kFallerTries; never deleted. A twin has no saved row and always respawns when its room loads,
// so a copy seen after the break (a late joiner, a rejoin, its room loaded again, after our own break too) is
// broken again and its item (if nobody took it: then RandoBrk swaps the twin for the game's own actor) shows.
void WorldSync::TwinBreak(Object& o, const Break& b, std::uint64_t now_us, Out& out) {
    if (b.local && o.first_us <= b.got_us) {
        return;  // the copy that broke here: the game is doing it
    }
    if (!o.life) {
        if (o.faller_tries == 0) {
            ++o.faller_tries;
            out.notes.push_back(Line("world: %016llx %s broken elsewhere: a gold twin with no life here: left "
                                     "standing%s", o.hash, o.name, " (never deleted: its item shows when broken)"));
        }
        return;
    }
    if (*o.life <= 0 || o.faller_tries > kFallerTries ||
        (o.life_written_us != 0 && now_us - o.life_written_us < kFallerRetryUs)) {
        return;
    }
    if (o.faller_tries == kFallerTries) {
        ++o.faller_tries;
        out.notes.push_back(Line("world: %016llx %s did not break on life 0 (%s): left standing (a gold twin: "
                                 "never deleted)", o.hash, o.name, std::to_string(kFallerTries) + " tries"));
        return;
    }
    ++o.faller_tries;
    out.lives.push_back({o.address, 0, 0, {}});
    if (o.life_written_us != 0) {
        out.notes.push_back(Line("world: %016llx %s still standing: life 0 again%s", o.hash, o.name, ""));
    } else {
        const char* how = b.local                              ? "here before (it came back)"
                          : b.got_us <= o.first_us + kStaleUs ? "before we saw it"
                                                                : "by another player";
        out.notes.push_back(Line("world: %016llx %s broken %s: life 0 (a gold twin: the game breaks it, its item "
                                 "shows; never deleted)", o.hash, o.name, how));
        if (b.player != 0 && o.name.starts_with("Obj_Pot_")) {
            out.notes.push_back(CoopSeen::Pot(o.name, "broken", b.player));  // proof line (#84)
        }
    }
    o.life_written_us = now_us;
}

// Row 392 (review): moves come at most every kMoveEveryUs and are shown up to ShowDelay::kMaxUs late; the kept
// ones must reach back past that (a few to spare), or the copy sits on its oldest move on a slow link.
static_assert((WorldSync::kKeepSamples - 1) * WorldSync::kMoveEveryUs >=
                  coop::presence::ShowDelay::kMaxUs + 4 * WorldSync::kMoveEveryUs,
              "kKeepSamples must cover the longest show delay");

std::optional<WorldSync::Sample> WorldSync::PoseAt(const Remote& r, std::uint64_t now_us,
                                                   coop::protocol::Vec3* velocity) const {
    if (velocity != nullptr) {
        *velocity = {};  // held at a sample or its rest place: still
    }
    // #239: as late as the mover's puppet (its player's show delay; 100 ms on a LAN, as before).
    const std::uint64_t behind = std::max(kBehindUs, CoopShowDelay::Us(r.player));
    const std::uint64_t t = now_us > behind ? now_us - behind : 0;
    if (r.samples.empty() || (r.place && t >= r.samples.back().time_us)) {
        return r.place ? r.place : std::nullopt;
    }
    if (t <= r.samples.front().time_us) {
        return r.samples.front();
    }
    if (t >= r.samples.back().time_us) {
        return r.samples.back();
    }
    for (std::size_t i = 1; i < r.samples.size(); ++i) {
        const Sample& a = r.samples[i - 1];
        const Sample& b = r.samples[i];
        if (t > b.time_us) {
            continue;
        }
        const float f = static_cast<float>(t - a.time_us) / static_cast<float>(b.time_us - a.time_us);
        if (velocity != nullptr) {
            // Row 392: the speed between the two moves it is shown between (CoopObjects::Place follows it each game
            // frame with it, as jitter-b's townspeople: written where the present worked it out, a pot or crate
            // carried, thrown or pushed by another player stepped unevenly on our screen).
            const float dt = static_cast<float>(b.time_us - a.time_us) / 1e6f;
            for (std::size_t k = 0; k < 3; ++k) {
                (*velocity)[k] = (b.position[k] - a.position[k]) / dt;
            }
        }
        Sample s;
        s.time_us = t;
        float dot = 0.0f;
        for (std::size_t k = 0; k < 4; ++k) {
            dot += a.rotation[k] * b.rotation[k];
        }
        float n = 0.0f;
        for (std::size_t k = 0; k < 4; ++k) {
            s.rotation[k] = a.rotation[k] + f * ((dot < 0.0f ? -b.rotation[k] : b.rotation[k]) - a.rotation[k]);
            n += s.rotation[k] * s.rotation[k];
        }
        n = std::sqrt(n);
        for (std::size_t k = 0; k < 4; ++k) {
            s.rotation[k] = n > 1e-4f ? s.rotation[k] / n : (k == 3 ? 1.0f : 0.0f);
        }
        for (std::size_t k = 0; k < 3; ++k) {
            s.position[k] = a.position[k] + f * (b.position[k] - a.position[k]);
        }
        return s;
    }
    return r.samples.back();
}

namespace {
bool IsSharedAnchor(std::string_view scene, const coop::protocol::Vec3& at) {
    for (const SharedAnchor& s : kSharedAnchors) {
        if (s.scene == scene && Distance(at, {s.at[0], s.at[1], s.at[2]}) <= kSharedAnchorM) {
            return true;
        }
    }
    return false;
}
}  // namespace

std::uint64_t WorldSync::OwnAnchor(const Object& o, const coop::protocol::Vec3& from, bool& shared) {
    // An anchor is this block's own when it was paired with this block before,
    // or, not yet paired, when it lies at this block's first place (a block's
    // own base anchor is placed with it). Any other anchor near `from` is
    // another block's or a grid base several blocks share: never moved here.
    // An anchor in kSharedAnchors (several placed blocks link to it) is never
    // one block's own, even when a block stands on it (the Hyrule Castle boxes).
    std::uint64_t best_address = 0;
    float best = kAnchorNearM;
    for (const Anchor& a : anchors_) {
        const float d = Distance(a.position, from);
        if (d > best) {
            continue;
        }
        if (IsSharedAnchor(scene_, a.position)) {  // several blocks' grid base: no one's own
            shared = true;
            continue;
        }
        const auto paired = anchor_of_.find(a.address);
        const bool own = paired != anchor_of_.end() ? paired->second == o.hash
                                                     : Distance(a.position, o.first_position) <= kAnchorNearM;
        if (!own) {
            shared = true;
            continue;
        }
        best = d;
        best_address = a.address;
    }
    if (best_address != 0) {
        anchor_of_[best_address] = o.hash;
        shared = false;
    }
    return best_address;
}

void WorldSync::Poses(std::uint64_t now_us, std::vector<CoopObjects::PoseWrite>& out) const {
    for (const auto& [address, hold] : anchor_holds_) {
        if (now_us < hold.until_us) {
            CoopObjects::PoseWrite w;
            w.address = address;
            w.position = hold.to;  // place only: the anchor keeps its turn
            out.push_back(w);
        }
    }
    for (const auto& [address, o] : objects_) {
        if (!o.following || o.remove) {
            continue;
        }
        if (o.back_until != 0 && o.follow_rest) {  // fix-deku-blocks-0152: back to its last rest place (Move)
            CoopObjects::PoseWrite w;
            w.address = address;
            w.position = o.follow_rest->position;
            w.rotation = CoopObjects::MatOf(o.follow_rest->rotation);
            w.still = true;
            out.push_back(w);
            continue;
        }
        const auto r = remote_.find(o.hash);
        if (r == remote_.end()) {
            continue;
        }
        coop::protocol::Vec3 velocity{};
        if (const auto s = PoseAt(r->second, now_us, &velocity)) {
            CoopObjects::PoseWrite w;
            w.address = address;
            w.position = s->position;
            w.velocity = velocity;  // row 392: followed each game frame (0: settles where it is held)
            w.rotation = CoopObjects::MatOf(s->rotation);
            w.still = true;  // row 385: placed from another game's moves each frame (carried, thrown, pushed)
            // Row 414: its mover may hold it (a pot or rock carried): its real Player's Lifter holds our copy while
            // that player's sample shows the carry (object_hold::Wanted), else it follows these places.
            // fix-box-sync-0144 (owner 12-14, push blocks janky): a push block (pushed or pulled, never lifted), a shifter
            // or a roller is never in its mover's hands. Named as its holder, the pusher's real Player here tried to lift
            // the block ('P3's Lifter takes object' 4 times, carry arms over its 'Push') while it was placed each frame.
            const bool liftable = !IsPushBlock(o.name) && !o.shifter && !o.roller;
            w.held_by = liftable ? r->second.player : 0;
            out.push_back(w);
        }
    }
}

bool WorldSync::KeepsForTrigger(const Object& o, const char* what, Out& out) {
    if (!trigger_keepers_.contains(o.hash)) {
        return false;
    }
    if (trigger_said_.insert(o.hash).second) {
        out.notes.push_back(Line("world: trigger: %016llx %s: another game's state of it waits (%s): our asker of a "
                                 "room event our game has not played would ask it here; it lands once we played it",
                                 o.hash, o.name, what));
    }
    return true;
}

void WorldSync::Move(Object& o, std::uint8_t self, std::uint64_t now_us,
                     const std::optional<proto::Vec3>& player, Out& out) {
    if (o.faller || o.key || o.kept || o.hung) {
        // Its fall (or its taking) is the break, not a move (a palm fruit in the other games still hangs from its
        // palm's bone, which would fight every place written). A door's lock is
        // moved by its own game only: the two locks of a door part by 0.25 m
        // when a player comes near (run lock-open, 2026-11-12: sent as moves
        // and held in place in the other game).
        return;
    }
    if (ending_.contains(o.address)) {
        // fix-taken-obstacle-native-break-0152: it falls here by its own AI; the other game's fall is not laid over it.
        o.ours = false;
        o.following = false;
        o.rest = o.position;
        o.rest_rotation = o.rotation;
        return;
    }
    const std::optional<proto::Vec3> before = o.last_walk;
    o.last_walk = Finite(o.position) ? std::optional<proto::Vec3>(o.position) : std::nullopt;
    const auto found = remote_.find(o.hash);
    Remote* r = found != remote_.end() ? &found->second : nullptr;
    bool remote = r != nullptr && !r->samples.empty() && now_us - r->got_us < kRemoteHoldUs;
    if (r != nullptr && !remote && r->place) {
        r->samples.clear();  // the mover stopped: only its rest place counts now
    }
    if (o.ours && remote) {
        if (r->player < self) {
            o.ours = false;  // two movers: the lower number keeps it
            o.contested = true;  // row 166: our player may be mid-push here
            out.notes.push_back(Line("world: %016llx %s: another player moves it too; theirs%s",
                                     o.hash, o.name, ""));
        } else {
            remote = false;
        }
    }
    // Row 98(2): a keeper does not start following another game (its moves and its new rest place wait); one it
    // already follows (it became a keeper on the way) goes on to its rest place.
    // fix-deku-blocks-0152 (3.1): a keeper with a step switch (SetTriggerSpots) follows them while they stay away
    // from it; its stretch onto the switch waits, whether or not it follows already (that follow ends here, back at
    // its last rest place: stopped where it was in the push, it would stand off its push grid).
    bool kept = false;
    if (!o.ours && r != nullptr && (remote || (r->place && o.place_seen != r->place_serial))) {
        const auto spot = trigger_keepers_.contains(o.hash) ? trigger_spots_.find(o.hash) : trigger_spots_.end();
        if (spot != trigger_spots_.end()) {
            // A rest place still here is newer than the moves (Receive drops it at a newer move). Moves may be lost, so
            // it counts first: the last move we had can be far from the switch and the rest place on it.
            const proto::Vec3 to = r->place ? r->place->position : r->samples.back().position;
            const float dx = to[0] - spot->second[0];
            const float dz = to[2] - spot->second[2];
            const float across = std::sqrt(dx * dx + dz * dz);
            if (across <= kTriggerSpotM) {
                kept = KeepsForTrigger(o, "move onto its switch", out);
            } else if (trigger_spot_said_.insert(o.hash).second) {
                char more[96];
                std::snprintf(more, sizeof more, "%.1f m from its step switch; the last %.1f m onto it", across,
                              kTriggerSpotM);
                out.notes.push_back(Line("world: trigger: %016llx %s: another game's move followed %s waits until our "
                                         "game played the event",
                                         o.hash, o.name, more));
            }
        } else {
            kept = !o.following && KeepsForTrigger(o, "move", out);
        }
    }
    if (kept) {
        remote = false;
    }
    if (!kept && !o.ours && remote && r->seed) {
        // fix-box-sync-0144 (owner 12-14, boxes janky): a new run of moves (a push step after a rest, another player
        // taking over, a lift) starts kBlockStartM / kLooseStartM away from where the mover's copy rested: its game
        // only claims it that far out. PoseAt held our copy at the first move until the show delay reached it, so it
        // jumped those 5-15 cm at each start. The run now starts at our copy's own place one send period earlier.
        r->seed = false;
        const Sample first = r->samples.front();
        if (Finite(o.position) && Distance(o.position, first.position) <= kSeedNearM &&
            first.time_us > kMoveEveryUs) {
            r->samples.push_front({first.time_us - kMoveEveryUs, o.position,
                                   o.rotation ? UnitQuat(o.rotation) : first.rotation});
        }
    }
    const bool placed = !kept && !o.ours && r != nullptr && r->place && o.place_seen != r->place_serial;
    if (placed) {
        o.place_seen = r->place_serial;
        o.settle_us = now_us;
        if (!o.following) {
            out.notes.push_back(
                Line("world: %016llx %s put where another player left it%s", o.hash, o.name, ""));
        }
    }
    // A shifter with an AI is held where it was put for good: its AI would
    // put it back up (it was not hit here).
    const bool settling =
        !kept && !o.ours && o.settle_us != 0 && (o.hold || now_us - o.settle_us < kSettleUs);
    if (!o.ours && (remote || settling)) {
        // Push diagnostics (a player report: only one player could push the Forest Temple's blocks): our Link
        // right at a push block while our game still follows another player's move of it (each frame puts it
        // back where theirs is, so a push of ours is undone). Said at most every 10 s.
        if (IsPushBlock(o.name) && player && Finite(o.position) && Distance(*player, o.position) <= kAtBlockM &&
            (o.at_it_noted_us == 0 || now_us - o.at_it_noted_us >= kAtBlockNoteUs)) {
            o.at_it_noted_us = now_us;
            out.notes.push_back(Line("world: %016llx %s: our Link is at it while it follows another player's move%s; "
                                     "a push of ours now is undone",
                                     o.hash, o.name, remote ? " (theirs is live)" : " (settling at their rest place)"));
        }
        if (!o.following && !o.follow_from && !o.breakable && IsPushBlock(o.name)) {
            o.follow_from = o.rest;  // where our copy rested before (issue 147)
        }
        if (!o.following && remote) {
            out.notes.push_back(
                Line("world: %016llx %s moved by another player%s", o.hash, o.name, ""));
        }
        if (!o.following) {
            o.seen_from = o.position;  // (a rest place with no moves before it: drawn as a jump, 0 ms)
            o.seen_from_us = now_us;
            o.seen_player = r != nullptr ? r->player : 0;
            o.follow_rest = Sample{now_us, o.rest, UnitQuat(o.rest_rotation)};
        }
        if (placed) {
            o.follow_rest = r->place;
        }
        o.back_until = 0;
        o.following = true;
        if (remote) {
            o.followed_us = now_us;  // live moves only: a settling copy's breaks are ours to send at once
        }
        o.rest = o.position;
        o.rest_rotation = o.rotation;
        o.quiet_until = now_us + kQuietUs;
        return;
    }
    if (o.following && kept && o.follow_rest && (o.back_until == 0 || now_us < o.back_until)) {
        if (o.back_until == 0) {
            o.back_until = now_us + kSettleUs;
            out.notes.push_back(Line("world: trigger: %016llx %s goes back to its last rest place while the stretch onto "
                                     "its switch waits%s",
                                     o.hash, o.name, ""));
        }
        o.rest = o.position;
        o.rest_rotation = o.rotation;
        o.quiet_until = now_us + kQuietUs;
        return;
    }
    if (o.following) {
        o.following = false;
        o.back_until = 0;
        o.follow_rest.reset();
        SeenMove(o, now_us, out.notes);
        o.seen_from_us = 0;
        o.rest = o.position;
        o.rest_rotation = o.rotation;
        o.quiet_until = now_us + kQuietUs;
        if (o.follow_from && Finite(o.position) &&
            Distance(*o.follow_from, o.position) > kBlockStartM) {
            // Issue 147: our block's own memory still says it rests at
            // follow_from (its push node: the glue runs the node's own start
            // again, FindBlockNode), and its base anchor is put where it rests now.
            Out::BlockFix fix;
            fix.address = o.address;
            fix.hash = o.hash;
            fix.name = o.name;
            fix.from = *o.follow_from;
            fix.to = o.position;
            fix.untouched = !o.contested;
            // Row 175: only the block's OWN anchor is moved. Some puzzles push
            // several blocks on one grid from ONE placed anchor (the Forest
            // Temple's Amy blocks: Obj_MovableBox_BasePosAnchor 61.25 103.9
            // 2.25 is the grid base of all four); moving it for one block's
            // rest would shift the grid of the others in this game.
            bool shared = false;
            fix.anchor = OwnAnchor(o, fix.from, shared);
            if (fix.anchor != 0) {
                anchor_holds_[fix.anchor] = {fix.to, now_us + kAnchorHoldUs};
            }
            out.notes.push_back(Line("world: %016llx %s came to rest where another player left it; "
                                     "its base anchor%s",
                                     o.hash, o.name,
                                     fix.anchor != 0 ? " is put there too"
                                     : shared        ? " near its old place is another block's or a shared grid base: left"
                                                     : " was not found near its old place"));
            out.blocks.push_back(std::move(fix));
        }
        if (o.follow_from && Finite(o.position) &&
            Distance(*o.follow_from, o.position) > kBlockStartM) {
            o.stale_from = o.follow_from;  // watched for a push from there (kSnapM)
            o.agreed = o.position;
            o.stale_until = now_us + kSnapWatchUs;
        }
        o.follow_from.reset();
        o.contested = false;
    }
    if (o.stale_from && (o.ours || now_us >= o.stale_until)) {
        o.stale_from.reset();
    }
    if (o.stale_from && before && Finite(o.position) && Distance(*before, o.position) > kSnapM &&
        Distance(o.position, *o.stale_from) < Distance(o.position, o.agreed)) {
        // deku-visuals-b: our game's push started from where the block
        // rested before the other's push (its push node kept the old start,
        // issue 147: its own start did not run again here). Told only: the
        // push is ours and is sent as usual.
        Out::BlockFix fix;
        fix.address = o.address;
        fix.hash = o.hash;
        fix.name = o.name;
        fix.from = *o.stale_from;
        fix.to = o.agreed;
        fix.snap = true;
        out.blocks.push_back(std::move(fix));
        out.notes.push_back(Line("world: %016llx %s jumped back toward its old rest (a push from the "
                                 "stale place, issue 147)%s",
                                 o.hash, o.name, ""));
        o.stale_from.reset();
    }
    if (now_us < o.quiet_until) {
        o.rest = o.position;  // settling after another game's move: no claim
        o.rest_rotation = o.rotation;
        return;
    }
    if (!o.ours) {
        // A shifter moves only by its own AI, hit here: the game that shows it
        // moved sends it, from across the room too (the slingshot room's eye
        // is shot from the chest ledge, 17 m from the ladder).
        const bool near = player && Distance(*player, o.position) <=
                                        (o.shifter ? kShifterReachM : kMoverReachM);
        const bool shifted = Distance(o.position, o.rest) > (o.breakable ? kLooseStartM : kBlockStartM);
        // A shifter may only turn (the Deku Tree's ladder tips over on its foot).
        const bool turned = o.shifter && Turn(o.rest_rotation, o.rotation) > kShiftTurnRad;
        if (!near || !Finite(o.position) || (!shifted && !turned)) {
            return;
        }
        if (!o.breakable && IsPushedByLink(o.name)) {
            // build-sync-world-0144 P3: the pusher's game owns a pushed block. A start of a move with no Link of ours
            // at it is not a push of ours: the block's own push node sliding it to its grid cell after another
            // player's push (row 244), or another player's body pushing our copy before their moves came. Not sent
            // (the others would follow a move nobody made there); it rests here as it is, and the pusher's moves and
            // rest place still put it where theirs is.
            const float across = player ? std::hypot((*player)[0] - o.position[0], (*player)[2] - o.position[2])
                                        : -1.0f;
            if (!player || across > kPusherM) {
                if (o.self_moved_noted_us == 0 || now_us - o.self_moved_noted_us >= kSelfMoveNoteUs) {
                    o.self_moved_noted_us = now_us;
                    char away[48];
                    std::snprintf(away, sizeof away, "; our Link %.1f m across", static_cast<double>(across));
                    out.notes.push_back(Line("world: %016llx %s moved here with no Link of ours at it: not a push of "
                                             "ours, not sent (the pusher's game owns it)%s",
                                             o.hash, o.name, player ? away : "; our Link's place not known"));
                }
                o.rest = o.position;
                o.rest_rotation = o.rotation;
                return;
            }
        }
        o.ours = true;
        o.moved_us = now_us;
        o.sent_us = 0;
        out.notes.push_back(Line("world: %016llx %s moved here: sending%s", o.hash, o.name, ""));
    }
    if (o.stirred) {
        o.moved_us = now_us;
    }
    if (!Finite(o.position)) {
        o.ours = false;
        return;
    }
    if (now_us - o.moved_us >= kRestUs) {
        proto::WorldPlace p;
        p.scene = scene_;
        p.hash = o.hash;
        p.position = o.position;
        p.rotation = UnitQuat(o.rotation);
        out.send.emplace_back(std::move(p));
        o.ours = false;
        o.contested = false;
        o.rest = o.position;
        o.rest_rotation = o.rotation;
        out.notes.push_back(Line("world: %016llx %s at rest: place sent%s", o.hash, o.name, ""));
        return;
    }
    if (o.sent_us == 0 || (now_us - o.sent_us >= kMoveEveryUs &&
                           Distance(o.position, o.sent_position) > 0.003f)) {
        proto::WorldMove v;
        v.scene = scene_;
        v.hash = o.hash;
        v.time_us = now_us;
        v.position = o.position;
        v.rotation = UnitQuat(o.rotation);
        if (!o.shifter && !o.roller && player && Distance(*player, o.position) <= 1.5f) {
            v.flags |= proto::world_move::carried;
        }
        out.send.emplace_back(std::move(v));
        o.sent_us = now_us;
        o.sent_position = o.position;
    }
}

void WorldSync::Swing(const proto::GrassCut& cut, const std::optional<proto::Vec3>& player,
                      std::uint64_t now_us, Out& out) {
    if (cut.scene != scene_ || std::isnan(cut.sweep[0][0])) {
        return;  // a sphere cut (an AI's), no sword
    }
    std::vector<proto::Vec3> points{cut.position};
    for (const proto::Vec3& p : cut.sweep) {
        if (Finite(p)) {
            points.push_back(p);
        }
    }
    for (auto& [address, o] : objects_) {
        if (!o.sign || now_us - o.hit_sent_us < kHitEveryUs) {
            continue;
        }
        const proto::Vec3* best = nullptr;
        float best_level = kSignReachM;
        for (const proto::Vec3& p : points) {
            const float dx = p[0] - o.position[0];
            const float dz = p[2] - o.position[2];
            const float level = std::sqrt(dx * dx + dz * dz);
            if (level <= best_level && std::fabs(p[1] - o.position[1]) <= kSignHighM) {
                best_level = level;
                best = &p;
            }
        }
        if (best == nullptr) {
            continue;
        }
        o.hit_sent_us = now_us;
        proto::WorldHit h;
        h.scene = scene_;
        h.hash = o.hash;
        h.at = *best;
        h.from = player && Finite(*player) ? *player : *best;
        out.send.emplace_back(std::move(h));
        out.notes.push_back(Line("world: %016llx %s: our sword passed it: hit sent%s", o.hash, o.name, ""));
        probe_.Hit({address, o.hash, o.name, o.position}, true, now_us);
    }
}

void WorldSync::Tick(const std::string& scene, std::uint8_t self, std::uint64_t now_us,
                     const std::vector<CoopObjects::Seen>& seen,
                     const std::optional<proto::Vec3>& player, Out& out) {
    self_ = self;
    player_ = player;
    if (scene != scene_) {
        if (lent_hash_ != 0) {  // left the dungeon with a lent key: it goes back
            lent_hash_ = 0;
            lend_back_.push_back(lent_key_);
            refund_notes_.push_back("world: lent key not used (our Link left the scene): taken back");
            lend_quiet_until_ = now_us + kLendQuietUs;
        }
        probe_.Reset();
        scene_ = scene;
        scene_since_ = now_us;
        objects_.clear();
        broken_.clear();
        held_breaks_.clear();
        twins_said_ = false;
        seed_drops_said_ = false;
        remote_.clear();
        gone_.clear();
        went_.clear();
        hits_.clear();
        cuts_.clear();
        skulltulas_.clear();  // token_spots_ stay: a room loaded again
        skulltulas_seen_us_.clear();
        skulltulas_dead_.clear();
        owed_.clear();  // a token we made goes with its room; the keys say the rest
        seed_items_.clear();
        anchor_holds_.clear();
        anchor_of_.clear();  // the next room's anchors are new actors
        std::lock_guard lock(inbox_mutex_);
        for (proto::Message& m : early_) {
            if (*SceneOfMessage(m) == scene_) {
                inbox_.insert(inbox_.begin(), std::move(m));
            }
        }
        early_.clear();
    }
    for (const CoopObjects::Seen& s : seen) {
        if (s.name == "Enemy_Skulltula_Gold" && s.hash != 0 && s.hash != kNoHash &&
            Finite(s.position)) {
            skulltulas_[s.hash] = s.position;
            skulltulas_seen_us_[s.hash] = now_us;
            if (!s.life || s.life->life <= 0) {
                skulltulas_dead_.insert(s.hash);  // life 0, or its life can no longer be read
            } else {
                skulltulas_dead_.erase(s.hash);
            }
        }
    }
    Drain(now_us);
    for (std::string& count : give_back_) {
        if (count.empty()) {
            out.notes.push_back("world: taken here and by another player at once, and it raised no count here (a "
                                "randomizer item at a Gold Skulltula, ...): both keep it, none goes back");
            continue;
        }
        out.notes.push_back("world: taken here and by another player at once (" + count +
                            "): theirs came first, ours goes back");
        out.give_back.push_back(std::move(count));
    }
    give_back_.clear();
    for (const std::uint64_t placement : TakeTakenPlacements()) {
        TakenKey(placement);  // the Skulltula and its token go (issue 89, 2026-11-17)
    }

    // A token has no placement: it gets its Skulltula's id (TokenId).
    std::vector<CoopObjects::Seen> with_tokens;
    const std::vector<CoopObjects::Seen>* walk = &seen;
    if (std::any_of(seen.begin(), seen.end(),
                    [](const CoopObjects::Seen& s) { return IsGoldToken(s.name); })) {
        with_tokens = seen;
        for (CoopObjects::Seen& s : with_tokens) {
            if (IsGoldToken(s.name) && (s.hash == 0 || s.hash == kNoHash)) {
                // One we made (OweToken) is that placement's for sure; else the distance guess.
                for (const auto& [placement, w] : owed_) {
                    if (w.made && w.actor != 0 && s.address == w.actor) {
                        s.hash = TokenId(placement);
                        break;
                    }
                }
                if (s.hash == 0 || s.hash == kNoHash) {
                    s.hash = IdentifyToken(s.position, now_us);
                }
            }
        }
        walk = &with_tokens;
    }

    anchors_.clear();
    std::erase_if(anchor_holds_, [now_us](const auto& h) { return now_us >= h.second.until_us; });
    for (const CoopObjects::Seen& s : seen) {
        if (IsBlockAnchor(s.name)) {
            anchors_.push_back({s.address, s.position});
        }
    }
    if (!seed_drops_said_) {
        const auto drop = std::find_if(seen.begin(), seen.end(),
                                       [](const CoopObjects::Seen& s) { return IsSeedGoldDrop(s.name); });
        if (drop != seen.end()) {
            seed_drops_said_ = true;
            out.notes.push_back("world: randomizer: " + std::string(drop->name) +
                                " is a Gold Skulltula's seed item: shared as its token (taken once, gone in every game)");
        }
    }
    if (!twins_said_) {
        const auto twins = std::count_if(seen.begin(), seen.end(),
                                         [](const CoopObjects::Seen& s) { return IsGoldTwin(s.name); });
        if (twins > 0) {
            twins_said_ = true;
            out.notes.push_back("world: " + std::to_string(twins) +
                                " gold twins here: carry and break shared, a break made by life 0 only (their "
                                "checks go by the seed's flag)");
        }
    }
    std::set<std::uint64_t> now_seen;
    for (const CoopObjects::Seen& s : *walk) {
        if (s.hash == 0 || s.hash == kNoHash) {
            continue;
        }
        const bool faller = IsFaller(s.name);
        const bool token = IsGoldToken(s.name);
        if (token && CoopGoldMode::OwnSkulltulas()) {
            continue;  // race mode or items off: each game's tokens are its own (coop_gold_mode.h)
        }
        const bool key = IsLyingKey(s.name) || token;
        const bool shifter = IsShifter(s.name);
        const bool twin = IsGoldTwin(s.name);
        const bool breakable = IsBreakable(s.name) || faller || key || twin;
        if (!breakable && !shifter && !IsMovable(s.name)) {
            continue;
        }
        if (CoopDungeon::IsOwnLock(s.hash)) {
            continue;  // Ganondorf's chain: each player opens their own
        }
        now_seen.insert(s.address);
        // A Gold Skulltula whose key is already 1 (TakenKey) goes as the walk sees it,
        // and so does the token it made: a kill and a pickup that crossed no
        // walk of ours would otherwise leave both here for a second pickup
        // (issue 89, 2026-11-17: 41 -> 42).
        //
        // Cost measured (PR 257, a bench outside the tree: 300 actors, 500 walks
        // a second, so well above the real walk, kTwoFramesUs = 30 a second):
        // the name test for every actor and one set lookup is 0.38 ms a second,
        // 0.02 ms more than the token test that was already here. Hoisting a
        // `token || gold` branch doubled it. So this stays plain.
        if ((token && (IsTokenTaken(s.hash) || NearTakenPlace(s.position))) ||
            (s.name == "Enemy_Skulltula_Gold" && IsSkulltulaTaken(s.hash))) {
            if (objects_.size() < 4096) {
                Object& g = objects_[s.address];
                g.address = s.address;
                g.hash = s.hash;
                g.name = s.name;
                g.remove = true;
            }
            continue;
        }
        auto it = objects_.find(s.address);
        if (it != objects_.end() && it->second.hash != s.hash) {
            objects_.erase(it);  // the address has another actor now
            it = objects_.end();
        }
        std::optional<std::int32_t> life;
        if (s.life) {
            life = s.life->life;
        }
        if (it == objects_.end()) {
            Object o;
            o.address = s.address;
            o.hash = s.hash;
            o.name = s.name;
            o.breakable = breakable;
            o.grass = IsGrassActor(s.name);
            o.sign = IsSign(s.name);
            o.faller = faller;
            o.hung = IsHungFruit(s.name);
            o.twin = twin;
            o.key = key;
            if (token) {
                // A seed's drop that is not a token raised no token count, so a take by two at once gives none back
                // (what it gave stays: a shared item is one anyway; docs/items.md).
                const bool counts = !IsSeedGoldDrop(s.name) || s.name.starts_with("Obj_Token_Gold_");
                o.count = counts ? kTokenCount : "";
            } else if (key) {
                o.count = KeyCountOf(scene_).value_or("");
            }
            o.shifter = shifter;
            o.roller = IsRoller(s.name);
            o.hold = shifter && HoldsPlace(s.name);
            o.life = life;
            o.position = s.position;
            o.rotation = s.rotation;
            o.first_position = s.position;
            o.first_us = now_us;
            o.rest = s.position;
            o.rest_rotation = s.rotation;
            o.sent_position = s.position;
            o.kept = IsLock(s.name);
            // A Skulltula the group has taken is never "back": the game makes
            // the actor again because it reads the placement key only when it
            // places actors, and the key came in after this room loaded (issue
            // 89, 2026-11-17: ZoraRiver_Adult's token was taken twice — 44 -> 45
            // — because the Skulltula came back and this rule said "break
            // forgotten", undoing the take). A taken token's actor is removed by
            // TakenKey, never restored.
            const bool taken_token = IsGoldToken(s.name) && IsTokenTaken(s.hash);
            const bool taken_skulltula = s.name == "Enemy_Skulltula_Gold" && IsSkulltulaTaken(s.hash);
            if (taken_token || taken_skulltula) {
                // Made again for a key the group already has (the game reads a
                // placement's key only when it places actors). It is gone: ask
                // for its deletion, and never call it "back" — the take stands.
                o.remove = true;
                objects_.emplace(s.address, std::move(o));
                continue;
            }
            // A lying small key has the same fault as a token (review of #257):
            // no 64-bit flag, so a room reloaded in a game whose flag the other
            // player's take never set makes it again, and "it came back, so the
            // break was a lie" would undo the take for everyone — and it can be
            // taken a second time. Its break is what removes it, so it is never
            // called back. Pots and grass keep coming back as before.
            if (const auto b = broken_.find(s.hash);
                !o.kept && !o.key && !o.twin && b != broken_.end() &&
                b->second.seen_go && now_us - b->second.gone_us >= kRespawnUs &&
                (!life || *life > 0)) {
                // We saw it go and here it is again: the game put it back.
                broken_.erase(b);
                proto::WorldBreak back;
                back.scene = scene_;
                back.hash = o.hash;
                back.position = Finite(o.position) ? o.position : proto::Vec3{};
                back.flags = proto::world_break::restored;
                out.send.emplace_back(std::move(back));
                out.notes.push_back(
                    Line("world: %016llx %s is back: break forgotten%s", o.hash, o.name, ""));
            }
            objects_.emplace(s.address, std::move(o));
            continue;
        }
        Object& o = it->second;
        o.missed = 0;
        o.stirred = Finite(s.position) && Distance(s.position, o.position) > 0.003f;
        if (o.shifter && Turn(o.rotation, s.rotation) > 0.005f) {
            o.stirred = true;  // still turning
        }
        o.position = s.position;
        o.rotation = s.rotation;
        // As the enemy sharing reads it: a breakable whose life can no longer
        // be read has died (a crate's life object goes a frame after 0).
        if (!life && o.breakable && o.life && *o.life > 0) {
            life = 0;
        }
        if (life) {
            const bool died = o.life && *o.life > 0 && *life <= 0;
            o.life = life;
            if (died && o.breakable && !o.not_taken) {
                LocalBreak(o, now_us, "life 0", out);
            }
        }
    }

    for (auto it = objects_.begin(); it != objects_.end();) {
        Object& o = it->second;
        if (now_seen.contains(it->first) || ++o.missed < kMissedWalks) {
            ++it;
            continue;
        }
        const float from_link = player ? Distance(*player, o.position) : -1.0f;
        const bool far = !player || from_link > kBreakNearM;
        went_.emplace_back(now_us, far);
        if (const auto b = broken_.find(o.hash); b != broken_.end()) {
            b->second.seen_go = true;
            b->second.gone_us = now_us;
            if (o.kept && !b->second.local && !b->second.refunded && !o.remove && player &&
                from_link <= kLockHoldM + kBreakReachM) {
                // Another game's lock that we did not delete went next to our
                // Link: opened here too (a second key), or the room unloaded.
                // Decided after the same wait and unload test as a break.
                gone_.push_back({o, now_us, true});
            } else if (b->second.lent) {
                TakeBack(b->second, o.hash, now_us, "the lock left the walk");
            }
        } else if (o.breakable && player && (!o.life || *o.life > 0)) {
            // A Gold Skulltula or token the group has taken left because we
            // asked for its deletion (TakenKey): that is not a break of ours.
            // (Both sets are empty in a session that took nothing: the name test
            // is only reached then for a Gold Skulltula or a token, as o.breakable
            // holds for anything else.)
            const bool taken = (!taken_token_ids_.empty() && IsGoldToken(o.name) && IsTokenTaken(o.hash)) ||
                               (!taken_skulltulas_.empty() && o.name == "Enemy_Skulltula_Gold" &&
                                IsSkulltulaTaken(o.hash));
            const bool moved = Distance(o.position, o.first_position) >= 0.5f;
            if (!taken && !o.not_taken && from_link <= (moved ? kBreakNearM : kBreakReachM)) {
                gone_.push_back({o, now_us});
            }
        }
        if (o.following) {
            SeenMove(o, now_us, out.notes);  // taken while it fell (a keyed floor's 4 s, IsFallTaken)
        }
        it = objects_.erase(it);
    }
    SettleOwed(now_us, out);
    TellDrops(now_us, out);
    if (!player) {
        for (const Gone& g : gone_) {
            if (const auto b = broken_.find(g.object.hash); b != broken_.end() && b->second.lent) {
                TakeBack(b->second, g.object.hash, now_us, "no Link in the walk");
            }
        }
        gone_.clear();  // no Link in the walk: the scene is loading or going
    }
    for (auto it = gone_.begin(); it != gone_.end();) {
        if (now_us - it->at_us < kGoneHoldUs) {
            ++it;
            continue;
        }
        // Left the walk next to our Link. Broken, unless a crowd went with
        // it and some of that crowd was far away: then the area unloaded.
        int together = 0;
        bool any_far = false;
        for (const auto& [at, far] : went_) {
            const std::uint64_t apart = at > it->at_us ? at - it->at_us : it->at_us - at;
            if (apart <= kGoneHoldUs) {
                ++together;
                any_far = any_far || far;
            }
        }
        if (together >= kUnloadCount && any_far) {
            out.notes.push_back(Line("world: %016llx %s left with the area: no break%s",
                                     it->object.hash, it->object.name, ""));
            if (const auto b = broken_.find(it->object.hash); b != broken_.end() && b->second.lent) {
                TakeBack(b->second, it->object.hash, now_us, "the room unloaded");
            }
        } else if (it->refund) {
            if (const auto b = broken_.find(it->object.hash); b != broken_.end() && !b->second.refunded) {
                if (b->second.lent) {
                    LentGone(b->second, it->object.hash, now_us);
                } else if (lent_hash_ != 0 || now_us < lend_quiet_until_) {
                    // The door's other lock: the lent key opens (opened) the pair.
                    refund_notes_.push_back(Line("world: %016llx lock went with the one a lent key "
                                                 "opens: none back%s%s", it->object.hash, "", ""));
                } else {
                    Refund(b->second, it->object.hash, now_us, "opened here after another player");
                }
            }
        } else {
            LocalBreak(it->object, now_us, "gone next to Link", out);
            if (const auto b = broken_.find(it->object.hash); b != broken_.end()) {
                b->second.seen_go = true;
                b->second.gone_us = it->at_us;
            }
        }
        it = gone_.erase(it);
    }
    std::erase_if(went_, [now_us](const auto& w) { return now_us - w.first > 4 * kGoneHoldUs; });
    HeldBreaks(now_us, out);
    // Keys given back for locks opened twice (Drain and the walk above).
    out.key_refunds.insert(out.key_refunds.end(), refunds_.begin(), refunds_.end());
    refunds_.clear();
    for (auto& note : refund_notes_) {
        out.notes.push_back(std::move(note));
    }
    refund_notes_.clear();
    out.lend_returns.insert(out.lend_returns.end(), lend_back_.begin(), lend_back_.end());
    lend_back_.clear();

    for (auto& [address, o] : objects_) {
        // Another player's swings at this sign, once our copy has settled in.
        if (const auto waiting = hits_.find(o.hash);
            waiting != hits_.end() && o.sign && now_us - o.first_us >= kHitWaitUs) {
            for (const auto& [at, from] : waiting->second) {
                out.hits.push_back({address, at, from});
            }
            out.notes.push_back(Line("world: %016llx %s hit by another player's sword%s", o.hash,
                                     o.name, ""));
            probe_.Hit({address, o.hash, o.name, o.position}, false, now_us);
            hits_.erase(waiting);
            o.hit_given_us = now_us;
        }
        // Another player's cut of this sign: its words, once the hits are in.
        // Written only into components the probe has read whole (it copies
        // a sign once it is near): until then it waits.
        if (const auto cut = cuts_.find(o.hash);
            cut != cuts_.end() && o.sign && now_us - o.first_us >= kHitWaitUs &&
            !hits_.contains(o.hash) && now_us - o.hit_given_us >= kCutAfterHitUs &&
            probe_.Copied(address, o.hash)) {
            std::size_t taken = 0;
            for (const proto::SignWord& w : cut->second) {
                const auto part = probe_.PartOf(address, o.hash, (w.key >> 32) - 2);
                if (!SignCutKeyAllowed(w.key) || HeapPointer(w.value) || !part) {
                    continue;
                }
                out.words.push_back({address, o.hash, w.key, w.value, *part});
                ++taken;
            }
            char more[64];
            std::snprintf(more, sizeof more, ": %zu of %zu words to write", taken,
                          cut->second.size());
            out.notes.push_back(Line("world: %016llx %s cut by another player%s", o.hash, o.name, more));
            cuts_.erase(cut);
        }
        if (const auto b = broken_.find(o.hash); b != broken_.end()) {
            if (!b->second.local && KeepsForTrigger(o, "break", out)) {
                continue;  // made once our game has played the event
            }
            MakeBreak(o, b->second, now_us, out);
            o.ours = false;
            o.following = false;
            continue;
        }
        Move(o, self, now_us, player, out);
    }
    // A mover that stopped without a rest place (it left, or the place was
    // lost): forgotten once nothing follows it.
    std::erase_if(remote_, [now_us](const auto& e) {
        const Remote& r = e.second;
        return !r.place && (r.samples.empty() || now_us - r.got_us > 4 * kRemoteHoldUs);
    });
}

namespace {

constexpr int kBlockLines = 60;                      // per block and scene
constexpr int kNoisy = 6;  // a word that changed this often is a counter: no more lines for it
constexpr int kAllLines = 1500;                      // per session

bool LooksLikePointer(std::uint64_t v) {
    return (v >> 32) != 0 && v < (1ull << 40) && v % 4 == 0;
}

} // namespace

void FoliageProbe::Compare(const ReadWord& read, const std::string& key, std::uint64_t address,
                           std::size_t count, const std::string& where,
                           std::vector<std::string>& out) {
    std::vector<std::uint64_t> now(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto w = read(address + 8 * i);
        if (!w) {
            return;  // not readable: not a buffer
        }
        now[i] = *w;
    }
    Block& b = blocks_[key];
    if (b.lines >= kBlockLines || lines_ >= kAllLines) {
        b.address = address;
        b.words = std::move(now);
        b.changes.assign(count, 0);
        return;
    }
    char text[64];
    std::string line;
    if (b.address != address || b.words.size() != count) {
        std::snprintf(text, sizeof text, " at %#llx:", static_cast<unsigned long long>(address));
        line = "foliage: " + key + text;
        b.changes.assign(count, 0);
        for (const std::uint64_t w : now) {
            std::snprintf(text, sizeof text, " %llx", static_cast<unsigned long long>(w));
            line += text;
        }
    } else {
        for (std::size_t i = 0; i < count; ++i) {
            if (now[i] == b.words[i] || ++b.changes[i] > kNoisy + 1) {
                continue;
            }
            if (b.changes[i] == kNoisy + 1) {
                std::snprintf(text, sizeof text, " +%#zx:noisy", 8 * i);
            } else {
                std::snprintf(text, sizeof text, " +%#zx:%llx>%llx", 8 * i,
                              static_cast<unsigned long long>(b.words[i]),
                              static_cast<unsigned long long>(now[i]));
            }
            line += text;
        }
        if (line.empty()) {
            return;
        }
        line = "foliage: " + key + " changed" + line;
    }
    b.address = address;
    b.words = std::move(now);
    ++b.lines;
    ++lines_;
    out.push_back(line + where);
}

std::vector<std::string> FoliageProbe::Look(const ReadWord& read, std::uint64_t main,
                                            const std::optional<std::array<float, 3>>& link) {
    std::vector<std::string> out;
    if (++calls_ % 4 != 0 || main == 0) {
        return out;
    }
    const auto module = read(main + kFoliageModule);
    const std::uint64_t flags = module && *module ? read(*module + 0x30).value_or(0) & 0xff : 0;
    // As the game's own 0x2c013c0: with bit 0 of the module's byte +0x30 set there is no scene.
    const bool off = (flags & 1) != 0;
    const auto holder = module && *module ? read(*module + 0xf0) : std::nullopt;
    const auto scene = !off && holder && *holder ? read(*holder + 0x338) : std::nullopt;
    const std::uint64_t s = scene.value_or(0);
    char text[160];
    if (s != scene_) {
        scene_ = s;
        blocks_.clear();
        std::snprintf(text, sizeof text,
                      "foliage: module %#llx flags %#llx holder %#llx scene %#llx%s",
                      static_cast<unsigned long long>(module.value_or(0)),
                      static_cast<unsigned long long>(flags),
                      static_cast<unsigned long long>(holder.value_or(0)),
                      static_cast<unsigned long long>(s), off ? " (off)" : "");
        out.emplace_back(text);
    }
    if (s == 0) {
        return out;
    }
    std::string where;
    if (link) {
        std::snprintf(text, sizeof text, " | Link %.2f %.2f %.2f", (*link)[0], (*link)[1],
                      (*link)[2]);
        where = text;
    }
    // The scene's first 0x400 bytes: SsboGrassCut is +0x58, SsboGather +0x88. A cut that
    // lands in a field this walk does not follow still shows here.
    Compare(read, "scene", s, 128, where, out);
    for (std::uint64_t field = 0x58; field < 0x88; field += 8) {
        const auto p = read(s + field);
        if (!p || !LooksLikePointer(*p)) {
            continue;
        }
        std::snprintf(text, sizeof text, "cut+%#llx", static_cast<unsigned long long>(field));
        const std::string key = text;
        Compare(read, key, *p, 64, where, out);
        for (std::uint64_t inner = 0; inner < 0x40; inner += 8) {
            const auto q = read(*p + inner);
            if (!q || !LooksLikePointer(*q) || *q == *p) {
                continue;
            }
            std::snprintf(text, sizeof text, "->+%#llx", static_cast<unsigned long long>(inner));
            Compare(read, key + text, *q, 64, where, out);
        }
    }
    return out;
}

namespace {

constexpr std::uint64_t kMalloc = 0x14c6c90;  // main + this (coop_puppet.h)
constexpr float kRequestDefault = 0.3f;       // what the game puts at +0x10

float FloatAt(const GrassSync::Slot& s, std::size_t offset) {
    float f = 0.0f;
    std::memcpy(&f, s.data() + offset, 4);
    return f;
}

void PutFloat(GrassSync::Slot& s, std::size_t offset, float f) {
    std::memcpy(s.data() + offset, &f, 4);
}

// The same cut: position and radius, bit for bit.
bool SameCut(const GrassSync::Slot& a, const GrassSync::Slot& b) {
    return std::memcmp(a.data(), b.data(), 16) == 0;
}

std::optional<std::uint64_t> SceneOf(const GrassSync::ReadWord& read, std::uint64_t main) {
    const auto module = read(main + kFoliageModule);
    if (!module || *module == 0) {
        return std::nullopt;
    }
    if ((read(*module + 0x30).value_or(1) & 1) != 0) {
        return std::nullopt;  // off, as the game's 0x2c013c0 reads it
    }
    const auto holder = read(*module + 0xf0);
    if (!holder || *holder == 0) {
        return std::nullopt;
    }
    const auto scene = read(*holder + 0x338);
    if (!scene || *scene == 0) {
        return std::nullopt;
    }
    return scene;
}

} // namespace

coop::protocol::GrassCut GrassSync::ToMessage(const Slot& slot, const std::string& scene) {
    coop::protocol::GrassCut c;
    c.scene = scene;
    for (std::size_t i = 0; i < 3; ++i) {
        c.position[i] = FloatAt(slot, 4 * i);
        for (std::size_t j = 0; j < 3; ++j) {
            c.sweep[i][j] = FloatAt(slot, 0x18 + 0xc * i + 4 * j);
        }
    }
    c.radius = FloatAt(slot, 0xc);
    c.flags = slot[0x14];
    return c;
}

GrassSync::Slot GrassSync::ToSlot(const coop::protocol::GrassCut& cut) {
    Slot s{};
    for (std::size_t i = 0; i < 3; ++i) {
        PutFloat(s, 4 * i, cut.position[i]);
        for (std::size_t j = 0; j < 3; ++j) {
            PutFloat(s, 0x18 + 0xc * i + 4 * j, cut.sweep[i][j]);
        }
    }
    PutFloat(s, 0xc, cut.radius);
    PutFloat(s, 0x10, kRequestDefault);
    s[0x14] = cut.flags;
    return s;
}

std::vector<coop::protocol::GrassCut> GrassSync::Look(const ReadWord& read, std::uint64_t main,
                                                      const std::string& scene,
                                                      std::uint64_t now_ms) {
    std::vector<coop::protocol::GrassCut> out;
    std::optional<std::uint64_t> s;  // (made in place, not a conditional copy: gcc 13 -Werror=maybe-uninitialized)
    if (main != 0) {
        s = SceneOf(read, main);
    }
    {
        std::lock_guard lock(mutex_);
        main_ = main;
        if (scene != scene_) {
            scene_ = scene;
            // Cuts of the scene we left go; ones for this scene that came
            // before we knew we were here (the server's replay) stay.
            std::erase_if(waiting_, [&scene](const Waiting& w) { return w.scene != scene; });
        }
        while (!made_.empty() && now_ms - made_.front().first > kEchoMs) {
            made_.pop_front();
        }
    }
    if (!s) {
        scene_address_ = 0;
        last_index_.reset();
        SetReady(false);
        return out;
    }
    if (*s != scene_address_ || scene != settle_scene_) {
        scene_address_ = *s;
        settle_scene_ = scene;
        settle_ms_ = now_ms;
        last_index_.reset();
    }
    const auto capacity = read(*s + 0x20);
    const auto entries = read(*s + 0x28);
    const auto written = read(*s + 0x38);
    const std::uint64_t cap = capacity.value_or(0) & 0xffffffff;
    if (!entries || !written || cap == 0 || cap > 4096 || (cap & (cap - 1)) != 0) {
        return out;
    }
    // Ready once the scene and its foliage scene stayed the same a while: on
    // a scene change the name can change before the foliage is the new one.
    SetReady(!scene.empty() && now_ms - settle_ms_ >= kSettleMs);
    if (!last_index_ || *written < *last_index_) {
        last_index_ = *written;  // the queue is new to us: only cuts from now on
        return out;
    }
    std::uint64_t from = *last_index_;
    if (*written - from > cap) {
        from = *written - cap;
    }
    last_index_ = *written;
    std::optional<Slot> previous;
    for (std::uint64_t i = from; i < *written; ++i) {
        const std::uint64_t entry = *entries + 16 * (i & (cap - 1));
        const auto pointer = read(entry);
        const auto sequence = read(entry + 8);
        // i + 1 while queued, i + capacity once taken out (and not reused).
        if (!pointer || *pointer == 0 || !sequence ||
            (*sequence != i + 1 && *sequence != i + cap)) {
            continue;
        }
        Slot slot{};
        bool ok = true;
        for (std::size_t k = 0; k < kCutSlotSize && ok; k += 8) {
            const auto w = read(*pointer + k);
            ok = w.has_value();
            if (ok) {
                std::memcpy(slot.data() + k, &*w, std::min<std::size_t>(8, kCutSlotSize - k));
            }
        }
        if (!ok || (previous && SameCut(*previous, slot))) {
            continue;
        }
        previous = slot;
        coop::protocol::GrassCut cut = ToMessage(slot, scene);
        bool echo = false;
        {
            std::lock_guard lock(mutex_);
            for (auto it = made_.begin(); it != made_.end(); ++it) {
                if (SameCut(it->second, slot)) {
                    made_.erase(it);
                    echo = true;
                    break;
                }
            }
        }
        const coop::protocol::Message check = cut;
        std::vector<std::uint8_t> bytes;
        if (echo || scene.empty() ||
            coop::protocol::encode(check, bytes) != coop::protocol::Error::none) {
            continue;  // made here for another game, or not a cut we can send
        }
        out.push_back(std::move(cut));
    }
    return out;
}

void GrassSync::SetReady(bool ready) {
    std::lock_guard lock(mutex_);
    ready_ = ready;
}

void GrassSync::Receive(const coop::protocol::GrassCut& cut) {
    std::lock_guard lock(mutex_);
    // A cut for a scene we are not in is kept only while no cut of ours says
    // where we are: the server replays a scene's cuts when our first sample
    // there reaches it, which can be before our objects walk saw the scene.
    if (waiting_.size() >= kMaxWaiting || (cut.scene != scene_ && ready_)) {
        return;
    }
    waiting_.push_back({cut.scene, ToSlot(cut)});
}

std::optional<CoopPuppet::Call> GrassSync::Next(CoopPuppet::Guest& guest, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    // Only once the walk has seen this scene's foliage queue: a cut made
    // while the scene loads would go to the one we left.
    if (waiting_.empty() || main_ == 0 || !ready_ || this_frame_ >= kCutsPerFrame) {
        return std::nullopt;
    }
    while (!waiting_.empty() && waiting_.front().scene != scene_) {
        waiting_.pop_front();
    }
    if (waiting_.empty()) {
        return std::nullopt;
    }
    if (block_ == 0) {
        if (allocating_ || now_ms < retry_ms_) {
            return std::nullopt;
        }
        allocating_ = true;
        CoopPuppet::Call c;
        c.function = main_ + kMalloc;
        c.x[0] = 0x40;
        return c;
    }
    std::uint64_t module = 0;
    if (!guest.Read(main_ + kFoliageModule, &module, sizeof module) || module == 0) {
        waiting_.clear();
        return std::nullopt;
    }
    const Slot slot = waiting_.front().slot;
    waiting_.pop_front();
    if (!guest.Write(block_, slot.data(), slot.size())) {
        return std::nullopt;
    }
    made_.emplace_back(now_ms, slot);
    ++made_count_;
    ++this_frame_;
    CoopPuppet::Call c;
    c.function = main_ + kCutFoliage;
    c.x[0] = module;
    c.x[1] = block_;
    return c;
}

std::optional<CoopPuppet::Call> GrassSync::Step(CoopPuppet::Guest& guest, bool after_call,
                                                std::uint64_t result, std::uint64_t now_ms) {
    {
        std::lock_guard lock(mutex_);
        if (!after_call) {
            this_frame_ = 0;
        } else if (allocating_) {
            allocating_ = false;
            if (result == 0) {
                retry_ms_ = now_ms + 5000;
                notes_.emplace_back("grass: malloc gave nothing; again in 5 s");
            } else {
                block_ = result;
                char text[64];
                std::snprintf(text, sizeof text, "grass: request at %#llx",
                              static_cast<unsigned long long>(result));
                notes_.emplace_back(text);
            }
        }
    }
    return Next(guest, now_ms);
}

std::uint64_t GrassSync::Made() const {
    std::lock_guard lock(mutex_);
    return made_count_;
}

std::vector<std::string> GrassSync::TakeNotes() {
    std::lock_guard lock(mutex_);
    return std::exchange(notes_, {});
}

// ---- SignProbe (docs/world.md, "Signs: the probe") ----

namespace {

// Snapshot keys: region in the high half, byte offset in the low half.
// Region 0 is the actor, 1 its component table, 2 + i the component in
// table entry i.
constexpr std::uint64_t kRegionActor = 0;
constexpr std::uint64_t kRegionTable = 1;
constexpr std::uint64_t kRegionComponent = 2;

std::uint64_t Key(std::uint64_t region, std::uint64_t offset) {
    return (region << 32) | offset;
}

bool ProbePointer(std::uint64_t v) {
    return v >= 0x1000 && v < (1ull << 48) && v % 8 == 0;
}

} // namespace

std::string SignProbe::Where(std::uint64_t key) {
    const std::uint64_t region = key >> 32;
    const auto offset = static_cast<unsigned long long>(key & 0xffffffffu);
    char text[48];
    if (region == kRegionActor) {
        std::snprintf(text, sizeof text, "actor+0x%llx", offset);
    } else if (region == kRegionTable) {
        std::snprintf(text, sizeof text, "table+0x%llx", offset);
    } else {
        std::snprintf(text, sizeof text, "c+0x%llx+0x%llx",
                      static_cast<unsigned long long>((region - kRegionComponent) * 8), offset);
    }
    return text;
}

SignProbe::Snapshot SignProbe::Read(const ReadWord& read, std::uint64_t address) {
    Snapshot out;
    for (std::size_t i = 0; i < kActorWords; ++i) {
        const auto w = read(address + 8 * i);
        if (!w) {
            return {};  // the actor is not there
        }
        out[Key(kRegionActor, 8 * i)] = *w;
    }
    const std::uint64_t table = out[Key(kRegionActor, kActorTable)];
    if (!ProbePointer(table)) {
        return out;
    }
    std::vector<std::uint64_t> entries;
    for (std::size_t i = 0; i < kTableWords; ++i) {
        const auto w = read(table + 8 * i);
        if (!w) {
            break;
        }
        out[Key(kRegionTable, 8 * i)] = *w;
        entries.push_back(*w);
    }
    std::set<std::uint64_t> done;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const std::uint64_t c = entries[i];
        if (!ProbePointer(c) || !done.insert(c).second) {
            continue;  // empty, not a pointer, or read under an earlier entry
        }
        Snapshot part;
        bool ok = true;
        for (std::size_t j = 0; j < kComponentWords && ok; ++j) {
            const auto w = read(c + 8 * j);
            ok = w.has_value();
            if (ok) {
                part[Key(kRegionComponent + i, 8 * j)] = *w;
            }
        }
        if (ok) {
            out.insert(part.begin(), part.end());
        }
    }
    return out;
}

void SignProbe::Hit(const Sign& sign, bool ours, std::uint64_t now_us) {
    State& s = signs_[sign.address];
    if (s.hash != sign.hash) {
        s = State{};
        s.hash = sign.hash;
        s.name = sign.name;
    }
    if (s.event) {
        return;  // the first hit's lines are still to come
    }
    Event e;
    e.ours = ours;
    e.time_us = now_us;
    // Our swing is read from the grass queue a little after it was made:
    // take a copy from before that. A given hit lands after this call.
    const std::uint64_t age = ours ? kBaseAgeUs : 0;
    for (auto it = s.bases.rbegin(); it != s.bases.rend(); ++it) {
        if (it->time_us + age <= now_us) {
            e.base = *it;
            break;
        }
    }
    s.event = std::move(e);
}

std::string SignProbe::Report(const State& s, const Event& e, const Snapshot& now,
                              std::uint64_t after_us) {
    const std::uint64_t tenths = (after_us + 50'000) / 100'000;
    std::string line = Line("sign probe: %016llx %s", s.hash, s.name, "") +
                       (e.ours ? " our cut +" : " given hit +") + std::to_string(tenths / 10) +
                       "." + std::to_string(tenths % 10) + " s:";
    if (!e.base) {
        return line + " no copy from before the hit";
    }
    if (now.empty()) {
        return line + " not readable";
    }
    std::size_t changed = 0;
    std::string shown;
    auto note = [&](std::uint64_t key, std::optional<std::uint64_t> was,
                    std::optional<std::uint64_t> is) {
        if (s.noisy.contains(key) || was == is) {
            return;
        }
        if (++changed > kMaxShown) {
            return;
        }
        char text[64];
        std::snprintf(text, sizeof text, " %s:", Where(key).c_str());
        shown += text;
        if (was) {
            std::snprintf(text, sizeof text, "%llx", static_cast<unsigned long long>(*was));
            shown += text;
        } else {
            shown += "-";
        }
        shown += ">";
        if (is) {
            std::snprintf(text, sizeof text, "%llx", static_cast<unsigned long long>(*is));
            shown += text;
        } else {
            shown += "-";
        }
    };
    const Snapshot& before = e.base->words;
    for (const auto& [key, was] : before) {
        const auto it = now.find(key);
        note(key, was, it == now.end() ? std::nullopt : std::optional(it->second));
    }
    for (const auto& [key, is] : now) {
        if (!before.contains(key)) {
            note(key, std::nullopt, is);
        }
    }
    std::string tail = " " + std::to_string(changed) + " words changed";
    if (changed > kMaxShown) {
        tail += " (first ones shown)";
    }
    return line + tail + (changed > 0 ? ":" : "") + shown;
}

namespace {

// A guest heap pointer (as the logs show them: 0x21_xxxxxxxx): not portable.
bool HeapPointer(std::uint64_t v) {
    return v >= 0x10'0000'0000ull && v < 0x100'0000'0000ull && v % 8 == 0;
}

// Two floats that are a place or a turn (a body's transform): the pieces
// fly, a copy of where they were is no cut.
bool PoseWord(std::uint64_t v) {
    auto real = [](std::uint32_t bits) {
        float f;
        std::memcpy(&f, &bits, sizeof f);
        const float a = std::fabs(f);
        return std::isfinite(f) && a >= 1e-4f && a <= 1e6f;
    };
    return real(static_cast<std::uint32_t>(v)) && real(static_cast<std::uint32_t>(v >> 32));
}

} // namespace

bool SignCutKeyAllowed(std::uint64_t key) {
    // (component table entry offset, byte offset in the component)
    static constexpr std::array<std::pair<std::uint64_t, std::uint64_t>, 11> kCutWords{{
        {0x58, 0x120}, {0x60, 0xc8},                  // NaN -> a float
        {0x70, 0x18},                                 // flag 0x80000 (high half)
        {0x130, 0xb0}, {0x130, 0xc0},                 // contacts, their 0x400 bit
        {0x160, 0x60}, {0x160, 0x70},                 // the same, second component
        {0x268, 0x98}, {0x268, 0xa0}, {0x268, 0xa8},  // the cut point
        {0x268, 0x1e8},                               // flag 0x80000
    }};
    const std::uint64_t region = key >> 32;
    if (region < 2) {
        return false;
    }
    const std::pair<std::uint64_t, std::uint64_t> word{(region - 2) * 8, key & 0xffffffffu};
    return std::find(kCutWords.begin(), kCutWords.end(), word) != kCutWords.end();
}

bool SignWordWritable(std::uint64_t current, std::uint64_t value) {
    if (HeapPointer(value) || HeapPointer(current) || PoseWord(current)) {
        return false;
    }
    return !PoseWord(value) || current == 0;
}

std::vector<proto::SignWord> SignProbe::CutWords(const Snapshot& before, const Snapshot& now,
                                                  const std::set<std::uint64_t>& noisy) {
    constexpr std::uint64_t kLifeRegion = 2 + 0x2b8 / 8;  // the hit record: the replay's own
    std::vector<proto::SignWord> out;
    for (const auto& [key, is] : now) {
        const std::uint64_t region = key >> 32;
        if (region < 2 || region == kLifeRegion || region - 2 >= proto::kSignCutEntries ||
            (key & 0xffffffffu) >= proto::kSignCutBytes || noisy.contains(key)) {
            continue;
        }
        const auto was = before.find(key);
        if (!SignCutKeyAllowed(key) || was == before.end() || was->second == is || HeapPointer(is) ||
            HeapPointer(was->second) || (PoseWord(is) && PoseWord(was->second))) {
            continue;
        }
        out.push_back({key, is});
        if (out.size() == proto::kMaxSignCutWords) {
            break;
        }
    }
    return out;
}

std::vector<std::string> SignProbe::Look(const ReadWord& read, const std::vector<Sign>& signs,
                                         const std::optional<proto::Vec3>& player,
                                         std::uint64_t now_us, std::vector<Cut>* cuts) {
    std::vector<std::string> out;
    // Forget signs the walk no longer sees. One that went while a hit was
    // still to report is logged: a cut that deletes or replaces the actor.
    for (auto it = signs_.begin(); it != signs_.end();) {
        const bool seen = std::any_of(signs.begin(), signs.end(), [&it](const Sign& s) {
            return s.address == it->first && s.hash == it->second.hash;
        });
        if (seen) {
            ++it;
            continue;
        }
        const State& s = it->second;
        if (s.event && lines_ < kMaxLines) {
            ++lines_;
            const std::uint64_t after = now_us - s.event->time_us;
            const std::uint64_t tenths = (after + 50'000) / 100'000;
            out.push_back(Line("sign probe: %016llx %s", s.hash, s.name, "") +
                          (s.event->ours ? " our cut" : " given hit") + ": gone after the hit (+" +
                          std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " s)");
        }
        it = signs_.erase(it);
    }
    // The nearest few, a sign with a hit to report first.
    std::vector<std::pair<float, const Sign*>> pick;
    for (const Sign& sign : signs) {
        const auto st = signs_.find(sign.address);
        const bool hit = st != signs_.end() && st->second.event.has_value();
        float d = 1e9f;
        if (player) {
            const float dx = sign.position[0] - (*player)[0];
            const float dy = sign.position[1] - (*player)[1];
            const float dz = sign.position[2] - (*player)[2];
            d = std::sqrt(dx * dx + dy * dy + dz * dz);
        }
        if (hit) {
            pick.emplace_back(-1.0f, &sign);
        } else if (d <= kNearM) {
            pick.emplace_back(d, &sign);
        }
    }
    std::sort(pick.begin(), pick.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    if (pick.size() > kMaxSigns) {
        pick.resize(kMaxSigns);
    }
    for (const auto& [distance, sign] : pick) {
        State& s = signs_[sign->address];
        if (s.hash != sign->hash || s.name.empty()) {
            s = State{};
            s.hash = sign->hash;
            s.name = sign->name;
        }
        if (s.event) {
            Event& e = *s.event;
            const std::uint64_t after = now_us - e.time_us;
            const std::uint64_t due = e.reported == 0 ? kFirstReportUs : kLastReportUs;
            if (after < due) {
                continue;
            }
            const Snapshot now = Read(read, sign->address);
            if (lines_ < kMaxLines) {
                ++lines_;
                out.push_back(Report(s, e, now, after));
            }
            if (cuts != nullptr && e.ours && e.reported == 0 && e.base && !now.empty()) {
                Cut c{sign->address, s.hash, CutWords(e.base->words, now, s.noisy)};
                if (!c.words.empty()) {
                    cuts->push_back(std::move(c));
                }
            }
            if (++e.reported >= 2) {
                // After a cut the sign is not what it was: start again.
                s.event.reset();
                s.bases.clear();
            }
            continue;
        }
        if (!s.bases.empty() && now_us - s.bases.back().time_us < kBaseEveryUs) {
            continue;
        }
        Base b;
        b.time_us = now_us;
        b.words = Read(read, sign->address);
        if (b.words.empty()) {
            continue;
        }
        if (!s.bases.empty()) {
            const Snapshot& last = s.bases.back().words;
            for (const auto& [key, word] : b.words) {
                const auto it = last.find(key);
                if (it == last.end() || it->second != word) {
                    s.noisy.insert(key);
                }
            }
        }
        s.bases.push_back(std::move(b));
        while (s.bases.size() > 3) {
            s.bases.pop_front();
        }
    }
    return out;
}

const SignProbe::Snapshot* SignProbe::CopyOf(std::uint64_t address, std::uint64_t hash) const {
    const auto it = signs_.find(address);
    if (it == signs_.end() || it->second.hash != hash) {
        return nullptr;
    }
    const State& s = it->second;
    if (!s.bases.empty()) {
        return &s.bases.back().words;
    }
    return s.event && s.event->base ? &s.event->base->words : nullptr;
}

bool SignProbe::Copied(std::uint64_t address, std::uint64_t hash) const {
    return CopyOf(address, hash) != nullptr;
}

std::optional<SignProbe::Part> SignProbe::PartOf(std::uint64_t address, std::uint64_t hash,
                                                 std::uint64_t entry) const {
    const Snapshot* copy = CopyOf(address, hash);
    if (copy == nullptr || entry >= kTableWords) {
        return std::nullopt;
    }
    const auto table = copy->find(Key(kRegionActor, kActorTable));
    const auto part = copy->find(Key(kRegionTable, 8 * entry));
    if (table == copy->end() || part == copy->end() || !ProbePointer(table->second) ||
        !ProbePointer(part->second)) {
        return std::nullopt;
    }
    if (!copy->contains(Key(kRegionComponent + entry, 8 * (kComponentWords - 1)))) {
        return std::nullopt;  // not read whole (or read under another entry)
    }
    return Part{table->second, part->second};
}

std::optional<std::uint64_t> WorldSync::SignWordTarget(const SignProbe::ReadWord& read,
                                                       const Out::Word& w,
                                                       std::string* why) const {
    auto fail = [why](const std::string& reason) -> std::optional<std::uint64_t> {
        if (why) {
            *why = reason;
        }
        return std::nullopt;
    };
    auto hex = [](std::uint64_t v) {
        char text[24];
        std::snprintf(text, sizeof text, "%llx", static_cast<unsigned long long>(v));
        return std::string(text);
    };
    const auto o = objects_.find(w.address);
    if (o == objects_.end() || o->second.hash != w.hash || !o->second.sign) {
        return fail("the sign left the walk");
    }
    if (!SignCutKeyAllowed(w.key)) {
        return fail("word off the list");
    }
    if (!ProbePointer(w.part.table) || !ProbePointer(w.part.component)) {
        return fail("no component pointer from the probe");
    }
    const auto table = read(w.address + SignProbe::kActorTable);
    if (!table || *table != w.part.table) {
        return fail("component table moved (" + hex(table.value_or(0)) + ", probe saw " +
                    hex(w.part.table) + ")");
    }
    const std::uint64_t entry = (w.key >> 32) - 2;
    const auto part = read(*table + 8 * entry);
    const std::uint64_t offset = w.key & 0xffffffffu;
    if (!part || *part != w.part.component) {
        return fail("component moved (" + hex(part.value_or(0)) + ", probe saw " +
                    hex(w.part.component) + ")");
    }
    if (offset >= 8 * SignProbe::kComponentWords) {
        return fail("offset past the copy");
    }
    const auto now = read(*part + offset);
    if (!now) {
        return fail("not readable");
    }
    if (!SignWordWritable(*now, w.value)) {
        return fail("holds " + hex(*now) + " here (a pointer or two floats), " + hex(w.value) +
                    " not written over it");
    }
    return *part + offset;
}

void SignProbe::Reset() {
    signs_.clear();
}

void WorldSync::ProbeSigns(const SignProbe::ReadWord& read, std::uint64_t now_us, Out& out) {
    std::vector<SignProbe::Sign> signs;
    for (const auto& [address, o] : objects_) {
        if (o.sign) {
            signs.push_back({address, o.hash, o.name, o.position});
        }
    }
    std::vector<SignProbe::Cut> cuts;
    for (std::string& line : probe_.Look(read, signs, player_, now_us, &cuts)) {
        out.notes.push_back(std::move(line));
    }
    for (SignProbe::Cut& c : cuts) {
        proto::SignCut m;
        m.scene = scene_;
        m.hash = c.hash;
        m.words = std::move(c.words);
        char more[48];
        std::snprintf(more, sizeof more, ": %zu words sent", m.words.size());
        const auto it = objects_.find(c.address);
        out.notes.push_back(Line("world: %016llx %s cut here%s", c.hash,
                                 it != objects_.end() ? it->second.name : std::string("?"), more));
        out.send.emplace_back(std::move(m));
    }
}

bool IsGimmick(std::string_view name) {
    // dungeon-switches (the Scrub Brothers 2-3-1, docs/dungeon.md "Order
    // puzzles"): the brothers and their manager, so a run logs which words a
    // hit and the manager's count step.
    if (name == "Enemy_Scrub_Deku_Brothers" || name == "Scrub_Deku_Brothers_Manager") {
        return true;
    }
    if (!name.starts_with("Obj_")) {
        return false;
    }
    constexpr std::string_view kParts[] = {
        "StepSwitch_", "EyeSwitch_", "SwitchHit_", "SolarSwitch_", "SwitchCandleStick_",
        "WaterPlane", "SwitchShutter_", "CandleStick_", "ElevatorLift", "MoveFloor_",
        // world-objects: the push blocks and their base anchor (issue 147: which words a
        // real push steps), the Deku Tree ladder, its pillar and the trap floors (issue 129).
        "MovableBox_", "FallingLadder_", "Stopper_", "FallingFloor_",
    };
    for (const std::string_view p : kParts) {
        if (name.find(p) != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

void GimmickProbe::Reset() {
    states_.clear();
    last_us_ = 0;
}

std::vector<std::string> GimmickProbe::Look(const SignProbe::ReadWord& read,
                                            const std::vector<Gimmick>& gimmicks,
                                            const std::optional<proto::Vec3>& player, std::uint64_t now_us) {
    std::vector<std::string> lines;
    if (!player || (last_us_ != 0 && now_us >= last_us_ && now_us - last_us_ < kEveryUs)) {
        return lines;
    }
    last_us_ = now_us;
    std::vector<const Gimmick*> near;
    for (const Gimmick& g : gimmicks) {
        if (Distance(*player, g.position) <= kNearM) {
            near.push_back(&g);
        }
    }
    std::sort(near.begin(), near.end(), [&](const Gimmick* a, const Gimmick* b) {
        return Distance(*player, a->position) < Distance(*player, b->position);
    });
    if (near.size() > kMaxGimmicks) {
        near.resize(kMaxGimmicks);
    }
    std::set<std::uint64_t> looked;
    for (const Gimmick* g : near) {
        looked.insert(g->address);
        State& st = states_[g->address];
        if (st.hash != g->hash || st.name != g->name) {
            st = State{};
            st.hash = g->hash;
            st.name = g->name;
            if (lines_ < kMaxLines) {
                ++lines_;
                lines.push_back(Line("gimmick probe: watching %016llx %s", g->hash, g->name, ""));
            }
        }
        SignProbe::Snapshot now = SignProbe::Read(read, g->address);
        if (now.empty()) {
            continue;
        }
        if (st.copies.size() == 2) {
            const SignProbe::Snapshot& a = st.copies[0];
            const SignProbe::Snapshot& b = st.copies[1];
            std::string shown;
            std::size_t count = 0;
            for (const auto& [key, value] : now) {
                const auto ia = a.find(key);
                const auto ib = b.find(key);
                if (ia == a.end() || ib == b.end() || ia->second != ib->second || ib->second == value) {
                    continue;  // not stable before, or no step
                }
                int& n = st.steps[key];
                if (++n > kNoisySteps) {
                    continue;  // muted: it steps too often
                }
                ++count;
                if (count <= kMaxShown) {
                    char word[96];
                    std::snprintf(word, sizeof word, " %s:%llx>%llx", SignProbe::Where(key).c_str(),
                                  static_cast<unsigned long long>(ib->second),
                                  static_cast<unsigned long long>(value));
                    shown += word;
                }
            }
            if (count != 0 && lines_ < kMaxLines) {
                ++lines_;
                const float d = Distance(*player, g->position);
                char more[80];
                std::snprintf(more, sizeof more, "%.1f m from our Link: %zu words stepped:", d, count);
                lines.push_back(Line("gimmick probe: %016llx %s %s", g->hash, g->name, more) + shown);
            }
        }
        st.copies.push_back(std::move(now));
        while (st.copies.size() > 2) {
            st.copies.pop_front();
        }
    }
    // Forget what is out of reach (unloaded, or far): a fresh start when back.
    for (auto it = states_.begin(); it != states_.end();) {
        it = looked.contains(it->first) ? std::next(it) : states_.erase(it);
    }
    return lines;
}

std::optional<std::uint64_t> FindBlockNode(
    const std::function<std::optional<std::uint64_t>(std::uint64_t)>& read, std::uint64_t actor,
    std::uint64_t main, const NodeStarts& starts) {
    using namespace BlockNode;
    if (!HeapPointer(actor) || main == 0) {
        return std::nullopt;
    }
    for (const std::uint64_t node : starts.NewestFor(actor)) {
        if (!HeapPointer(node)) continue;
        const auto vtable = read(node);
        if (!vtable || !IsNodeVtable(*vtable, main)) continue;
        const auto a = read(node + kOwner);
        if (!a || !HeapPointer(*a)) continue;
        const auto b = read(*a + 8);
        if (!b || !HeapPointer(*b)) continue;
        const auto owner = read(*b + kOwnerActor);
        if (owner && *owner == actor) return node;
    }
    return std::nullopt;
}

RestScan NodeRestWords(const std::function<std::optional<std::uint64_t>(std::uint64_t)>& read,
                       std::uint64_t node, const proto::Vec3& from, const proto::Vec3& to, bool untouched) {
    RestScan out;
    if (!Finite(from) || !Finite(to) || Distance(from, to) < WorldSync::kBlockStartM) {
        return out;
    }
    const auto float_at = [&](std::uint64_t address) -> std::optional<float> {
        const auto word = read(address & ~std::uint64_t{7});
        if (!word) return std::nullopt;
        const auto b = static_cast<std::uint32_t>((address & 4) != 0 ? *word >> 32 : *word);
        float f = 0.0f;
        std::memcpy(&f, &b, 4);
        return f;
    };
    const auto holds = [&](std::uint64_t offset, const proto::Vec3& at) {
        for (int axis = 0; axis < 3; ++axis) {
            const auto v = float_at(node + offset + 4 * axis);
            if (!v || !std::isfinite(*v) || std::fabs(*v - at[axis]) > kRestMatchM) return false;
        }
        return true;
    };
    const auto holds_from = [&](std::uint64_t offset) { return holds(offset, from); };
    if (untouched) {
        // Row 166: no push of ours under way: stale unless it already starts from where the block rests now.
        if (holds(BlockNode::kTarget, to) && holds(BlockNode::kStart, to)) {
            return out;
        }
    } else {
        // Both or none (review): a node with only one of them at the old place is
        // mid-push here (its target is the next cell); writing just one would make
        // it run from the new place toward a cell figured from the old one.
        const bool target = holds_from(BlockNode::kTarget), start = holds_from(BlockNode::kStart);
        if (target != start) {
            out.busy = true;
            return out;
        }
        if (!target) {
            return out;
        }
    }
    char text[32];
    for (const std::uint64_t offset : {BlockNode::kTarget, BlockNode::kStart}) {
        for (int axis = 0; axis < 3; ++axis) {
            std::uint32_t b = 0;
            std::memcpy(&b, &to[axis], 4);
            out.writes.push_back({node + offset + 4 * axis, b});
        }
        std::snprintf(text, sizeof text, "node+%#llx", static_cast<unsigned long long>(offset));
        out.where.push_back(text);
    }
    return out;
}

RestScan NodeTargetAtRest(const std::function<std::optional<std::uint64_t>(std::uint64_t)>& read,
                          std::uint64_t node, const proto::Vec3& to) {
    RestScan out;
    if (!Finite(to)) {
        return out;
    }
    const auto float_at = [&](std::uint64_t address) -> std::optional<float> {
        const auto word = read(address & ~std::uint64_t{7});
        if (!word) return std::nullopt;
        const auto b = static_cast<std::uint32_t>((address & 4) != 0 ? *word >> 32 : *word);
        float f = 0.0f;
        std::memcpy(&f, &b, 4);
        return f;
    };
    // A place that cannot be read is left alone (nothing known to put right).
    const auto off = [&](std::uint64_t offset) {
        bool any = false;
        for (int axis = 0; axis < 3; ++axis) {
            const auto v = float_at(node + offset + 4 * axis);
            if (!v) return false;
            if (!std::isfinite(*v) || std::fabs(*v - to[axis]) > kRestMatchM) any = true;
        }
        return any;
    };
    char text[32];
    for (const std::uint64_t offset : {BlockNode::kTarget, BlockNode::kStart}) {
        if (!off(offset)) continue;
        for (int axis = 0; axis < 3; ++axis) {
            std::uint32_t b = 0;
            std::memcpy(&b, &to[axis], 4);
            out.writes.push_back({node + offset + 4 * axis, b});
        }
        std::snprintf(text, sizeof text, "node+%#llx", static_cast<unsigned long long>(offset));
        out.where.push_back(text);
    }
    return out;
}

bool NodeMayStartAgain(bool force_on, const proto::Vec3& goal, const proto::Vec3& to) {
    if (!force_on || !std::isfinite(goal[0]) || !std::isfinite(goal[2])) {
        return true;  // the start's grid end: the place it sets is put at the rest after it (NodeTargetAtRest)
    }
    const float dx = to[0] - goal[0], dz = to[2] - goal[2];
    return std::sqrt(dx * dx + dz * dz) <= BlockNode::kOnAnswerM;  // on its answer: the answer end agrees
}

} // namespace CoopWorld
