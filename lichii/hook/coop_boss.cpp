// SPDX-License-Identifier: GPL-3.0-or-later
//
// Boss rooms together: the rooms and the rules (coop_boss.h,
// docs/dungeons-boss.md). No emulator code.

#include "coop_boss.h"
#include "coop_dungeon.h"
#include "coop_live_events.h"  // BossDoorOf (StillInside)
#include "coop_quests.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <cmath>
#include <cstdio>
#include <utility>
#include <variant>

namespace CoopBoss {
namespace {

namespace proto = coop::protocol;

// Actor names of each boss and its parts (Pack/Actor), for the shared boss
// (docs/dungeons-boss.md, "One boss").
constexpr std::array<std::string_view, 2> kGohma{
    "Enemy_DungeonBoss_Gohma", "Enemy_DungeonBoss_Gohma_Egg"};
constexpr std::array<std::string_view, 6> kDodongo{
    "Enemy_DungeonBoss_Dodongo", "Enemy_DungeonBoss_Dodongo_Attention",
    "Enemy_DungeonBoss_Dodongo_Attention_RollingCenter", "Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo",
    "DungeonBossDodongo_Bullet_Fire", "DungeonBossDodongo_Bullet_StrongFire"};
constexpr std::array<std::string_view, 5> kBarinade{
    "Enemy_DungeonBoss_Barinade", "Enemy_DungeonBoss_Barinade_Arm",
    "Enemy_DungeonBoss_Barinade_Attention", "Enemy_DungeonBoss_Barinade_Beam",
    "Enemy_DungeonBoss_Barinade_Jellyfish"};
constexpr std::array<std::string_view, 2> kPhantomGanon{
    "Enemy_DungeonBoss_PhantomGanon", "DungeonBossPhantomGanon_Bullet_LightBall"};
constexpr std::array<std::string_view, 5> kVolvagia{
    "Enemy_DungeonBoss_Volvagia", "Dm_Enemy_DungeonBoss_Volvagia", "DungeonBossVolvagia_Appear_Sign",
    "DungeonBossVolvagia_FireBreath", "DungeonBossVolvagia_FireBreathField"};
constexpr std::array<std::string_view, 4> kMorpha{
    "Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_Morpha_Attention",
    "Enemy_DungeonBoss_Morpha_Attention_Spin", "Enemy_DungeonBoss_Morpha_Tentacle"};
constexpr std::array<std::string_view, 3> kBongoBongo{
    "Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_BongoBongo_LeftHand",
    "Enemy_DungeonBoss_BongoBongo_RightHand"};
constexpr std::array<std::string_view, 3> kTwinrova{
    "Enemy_DungeonBoss_Twinrova", "Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Kotake"};

// From the RomFS (checked 2026-11-09, docs/dungeons-boss.md): the room is
// the boss's DefaultDungeonRoomIndex; centre, radius and height band cover
// that room's placements (heart container, warp point, the room's own
// props); `arrive` is the boss rush's StartPos for that boss in DreamWorld
// (`<Boss>Stage`), the place the game itself starts that fight from; `start`
// a StartPos of the dungeon's own Banc in that room.
const std::array<Room, 8> kRooms{{
    {0, "InsideTheDekuTree", "Enemy_DungeonBoss_Gohma", Era::child, 10, 7.5f, 67.2f, 37.0f, 43.0f, 63.0f,
     {6.7f, 47.0f, 67.6f}, "StartPos_Get_StoneOfForest", "Dm_Deku_BossIn", "Dm_Deku_BossOut", kGohma},
    {1, "DodongoCavern", "Enemy_DungeonBoss_Dodongo", Era::child, 22, 24.0f, -63.0f, 22.0f, 69.0f, 90.0f,
     {24.0f, 73.4f, -77.5f}, "StartPos_Get_StoneOfFire", "Dm_DodongoCave_BossIn",
     "Dm_DodongoCave_BossOut", kDodongo},
    {2, "InsideJabuJabuBelly", "Enemy_DungeonBoss_Barinade", Era::child, 15, 42.3f, -110.3f, 21.0f, 97.0f,
     118.0f, {42.4f, 102.0f, -98.1f}, "StartPos_StoneOfWater", "Dm_InsideJabu_Jabu_BossIn",
     "Dm_InsideJabu_Jabu_BossOut", kBarinade},
    {3, "ForestTemple", "Enemy_DungeonBoss_PhantomGanon", Era::adult, 29, 0.0f, -62.6f, 20.0f, 71.0f, 95.0f,
     {-5.6f, 74.7f, -65.8f}, "StartPos_SageOfForest", "Dm_ForestTemple_BossIn", "Dm_ForestTemple_BossOut",
     kPhantomGanon},
    {4, "FireTemple", "Enemy_DungeonBoss_Volvagia", Era::adult, 33, -82.0f, 0.0f, 38.0f, 88.0f, 125.0f,
     {-64.5f, 102.6f, 0.0f}, "StartPos_SageOfFire", "Dm_FireTemple_BossIn", "Dm_FireTemple_BossOut", kVolvagia},
    {5, "WaterTemple", "Enemy_DungeonBoss_Morpha", Era::adult, 23, -4.5f, -91.8f, 20.0f, 120.0f, 145.0f,
     {0.2f, 131.4f, -87.1f}, "StartPos_SageOfWater", "Dm_WaterTemple_BossIn", "Dm_WaterTemple_BossOut", kMorpha},
    {6, "ShadowTemple", "Enemy_DungeonBoss_BongoBongo", Era::adult, 24, -138.3f, 37.0f, 22.0f, -16.0f, 6.0f,
     {-138.3f, -11.5f, 22.0f}, "StartPos_SageOfShadow", "Dm_ShadowTemple_BossIn", "Dm_ShadowTemple_BossOut",
     kBongoBongo},
    {7, "SpiritTemple", "Enemy_DungeonBoss_Twinrova", Era::adult, 33, 0.0f, -157.8f, 38.0f, 139.0f, 165.0f,
     {-0.7f, 142.2f, -158.6f}, "", "Dm_SpiritTemple_BossIn", "Dm_SpiritTemple_BossOut", kTwinrova},
}};

constexpr float kArrivalSpread = 1.5f;

}  // namespace

std::span<const Room> Rooms() {
    return kRooms;
}

const Room* RoomByIndex(std::uint8_t index) {
    return index < kRooms.size() ? &kRooms[index] : nullptr;
}

std::span<const std::string_view> Bodies(const Room& room) {
    static constexpr std::array<std::string_view, 3> kTwinrovaBodies{
        "Enemy_DungeonBoss_Twinrova", "Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Kotake"};
    if (room.boss == kTwinrovaBodies[0]) return kTwinrovaBodies;
    return {&room.boss, 1};
}

std::span<const std::string_view> AppearBodies(const Room& room) {
    static constexpr std::array<std::string_view, 2> kSisters{"Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Kotake"};
    if (room.boss == "Enemy_DungeonBoss_Gohma") return {};  // placed (no IsIntendedForEventAppear)
    if (room.boss == "Enemy_DungeonBoss_Twinrova") return kSisters;
    return {&room.boss, 1};
}

bool MayMoveIn(const Room& room, std::optional<bool> made) {
    return AppearBodies(room).empty() || made == true;
}

std::string_view ShutInFlag(const Room& room) {
    return room.index == 0 ? std::string_view("InsideTheDekuTree_BossArea_ShutIn") : std::string_view();
}

std::optional<SceneBoss> BossOfScene(std::string_view scene) {
    static constexpr std::array<std::string_view, 1> kGanondorf{"Enemy_DungeonBoss_Ganondorf"};
    static constexpr std::array<std::string_view, 1> kGanonFirst{"Enemy_DungeonBoss_Ganon"};
    static constexpr std::array<std::string_view, 1> kGanonSecond{"Enemy_DungeonBoss_Ganon_SecondHalfBattle"};
    for (const Room& r : kRooms) {
        if (r.scene == scene) {
            return SceneBoss{r.index, Bodies(r), {}, AppearBodies(r), &r};
        }
    }
    if (scene == "InsideGanonCastle") {
        return SceneBoss{8, kGanondorf, {}, {}, nullptr};
    }
    if (scene == "FinalBattleField") {
        return SceneBoss{9, kGanonFirst, kGanonSecond, {}, nullptr};
    }
    return std::nullopt;
}

std::vector<std::string_view> AllBodies(const SceneBoss& boss) {
    std::vector<std::string_view> out(boss.bodies.begin(), boss.bodies.end());
    out.insert(out.end(), boss.later.begin(), boss.later.end());
    return out;
}

std::vector<std::string_view> DyingBodies(const SceneBoss& boss, bool due) {
    return due ? std::vector<std::string_view>(boss.later.begin(), boss.later.end()) : AllBodies(boss);
}

const Room* RoomOfScene(std::string_view scene) {
    for (const Room& r : kRooms) {
        if (r.scene == scene) {
            return &r;
        }
    }
    return nullptr;
}

bool Inside(const Room& room, const Vec& p) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
        return false;
    }
    const float dx = p.x - room.centre_x;
    const float dz = p.z - room.centre_z;
    return dx * dx + dz * dz <= room.radius * room.radius && p.y >= room.y_low && p.y <= room.y_high;
}

bool StillInside(const Room& room, const Vec& p) {
    if (Inside(room, p)) {
        return true;
    }
    const CoopLiveEvents::BossDoor* door = CoopLiveEvents::BossDoorOf(room.index);
    if (door == nullptr || !std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
        return false;
    }
    float fx = door->forward_x, fz = door->forward_z;
    const float len = std::sqrt(fx * fx + fz * fz);
    if (!std::isfinite(len) || len < 0.1f) {
        return false;  // no plane to judge by: the circle, as before
    }
    fx /= len;
    fz /= len;
    // Into the room: a forward pointing away from the centre is turned round (King Dodongo's, as CoopBossDoor::StandFor).
    if ((room.centre_x - door->x) * fx + (room.centre_z - door->z) * fz < 0.0f) {
        fx = -fx;
        fz = -fz;
    }
    const float dx = p.x - room.centre_x;
    const float dz = p.z - room.centre_z;
    const float r = room.radius + kAnteGrow;
    if (dx * dx + dz * dz > r * r || p.y < room.y_low - kAnteHigh || p.y > room.y_high + kAnteHigh) {
        return false;
    }
    return (p.x - door->x) * fx + (p.z - door->z) * fz >= -kDoorSlack;
}

const Room* RoomAt(std::string_view scene, const Vec& p) {
    const Room* room = RoomOfScene(scene);
    return room != nullptr && Inside(*room, p) ? room : nullptr;
}

Vec ArrivalFor(const Room& room, std::uint8_t number) {
    Vec v = room.arrive;
    if (number < 1 || number > coop::protocol::kMaxPlayers) {
        return v;
    }
    // Ring 1, players 1 to 8 at kArrivalSpread: 1-4 a quarter turn each (as
    // with four players), 5-8 between them. Ring 2, players 9 to 16 at twice
    // that, an eighth of a turn each, half an eighth past ring 1's.
    constexpr float kEighth = 0.78539816f;
    float angle = 0.0f;
    float radius = kArrivalSpread;
    if (number <= 4) {
        angle = static_cast<float>(number) * 2.0f * kEighth;
    } else if (number <= 8) {
        angle = static_cast<float>(number - 4) * 2.0f * kEighth + kEighth;
    } else {
        angle = static_cast<float>(number - 8) * kEighth + kEighth / 2.0f;
        radius = 2.0f * kArrivalSpread;
    }
    v.x += radius * std::cos(angle);
    v.z += radius * std::sin(angle);
    return v;
}

bool Readiness::Step(std::uint8_t room, std::optional<bool> intro_played, std::optional<bool> pre_battle,
                     bool in_intro, std::optional<bool> hurt, bool appear_due) {
    if (room_ != room) {
        Reset();
        room_ = room;
    }
    if (in_intro) {
        // Row 244: the intro's boss is no fight's. Its own animations (Gohma's C01..C03) are no pre-battle pose
        // either, so they never count as "left the pre-battle phase".
        if (pre_battle == true) {
            seen_pre_battle_ = true;
        }
        return false;
    }
    if (pre_battle == true) {
        seen_pre_battle_ = true;
    } else if (!fought_ && ((pre_battle == false && seen_pre_battle_ && !appear_due) || hurt == true)) {
        fought_ = true;
        fought_news_ = true;
    }
    if (appear_due && !fought_) {
        return false;  // (no animation says the fight began: the door's cutscene itself walks her: 'Walk_Start')
    }
    return !(intro_played.has_value() && !*intro_played) || fought_;
}

void Readiness::Visit(std::uint32_t visit) {
    if (visit_ != visit) {
        visit_ = visit;
        Reset();
    }
}

void Readiness::Reset() {
    room_.reset();
    seen_pre_battle_ = false;
    fought_ = false;
    fought_news_ = false;
}

bool Sync::InIntro(bool event, std::uint64_t now_us) const {
    if (!event || here_ == nullptr || died_) {
        return false;
    }
    if (phase_ == Phase::waiting || phase_ == Phase::intro) {
        return true;  // waiting: this tick's event becomes the intro at our next Tick
    }
    return phase_ == Phase::fight && fight_at_ != 0 && now_us - fight_at_ < kMinFightUs;
}

namespace {

// fix-boss-intro-unmade-0143. A boss's arena floor flag (CoopDungeon::NotShared) and the boss's own appear flag:
// set by the boss's appear setting (Get_StoneOfFire_AppearBoss, SageOfFire_BossAppear), back to 0 by its death
// (coop_boss_beaten.inc), read by the room to make the boss (Fire Temple room 26 Create_Boss,
// Gimmick_DodongoCavern_BossBattle). Neither appear flag is shared. Romfs, 2026-12-13.
// boss-guest-kill-end: the floor is what the DEATH leaves: both rooms make the blue warp and the heart container and
// take the lava away from it alone (Create_WarpPrefab, Obj_Heart_Container_*). So it is no stale flag once the death is
// played here (`beaten`: the death setting, `death_flow`: its flow alone); clearing it took both from a player who
// left before using them.
struct OwnFight {
    std::string_view flag;
    std::string_view appear;
    std::string_view beaten;
    std::string_view death_flow;
    std::string_view moved_dead;  // a randomizer seed with Boss Shuffle: the moved boss's own flag (coop_boss_beaten.h)
};
constexpr std::array<OwnFight, 2> kOwnFights{{
    {"DodongoCavern_BossGroundChange", "Enemy_DungeonBoss_Dodongo_BossAppear",
     "HavePlayedEvent.Get_StoneOfFire_DefeatBoss", "HavePlayedEvent.Dm_DodongoCave_BossOut", "OOTRR_BossDodongo_Dead"},
    {"FireTemple_BossGroundChange", "Enemy_DungeonBoss_Volvagia_BossAppear",
     "HavePlayedEvent.SageOfFire_DefeatBoss", "HavePlayedEvent.Dm_FireTemple_BossOut", "OOTRR_BossVolvagia_Dead"},
}};

// A boss room whose logic deletes its appear asker once the intro flow is played: FireTemple_Level_Room_26's
// HoldGameDataHavePlayedEvent(Dm_FireTemple_BossIn).HavePlayed -> Delete_EventRequestActor, and Create_Boss from
// Enemy_DungeonBoss_Volvagia_BossAppear. No other boss room reads its Dm_*_BossIn (every Logic/*.ainb, 2026-12-13;
// Gohma's is placed, not event-appear). Beaten: the death setting's played flag (the room's own warp reads it), or
// the death flow's alone (a copy's death asked as the flow alone, Director::Join/WaitForCopy: no setting, its quest
// step and beaten set wait for G2 outside the scene; coop_boss_beaten.inc kBools4 lists both).
struct IntroMend {
    std::string_view played;
    std::string_view appear;
    std::string_view beaten;
    std::string_view death_flow;
    std::string_view moved_dead;
};
constexpr IntroMend kIntroMends[] = {
    {"HavePlayedEvent.Dm_FireTemple_BossIn", "Enemy_DungeonBoss_Volvagia_BossAppear",
     "HavePlayedEvent.SageOfFire_DefeatBoss", "HavePlayedEvent.Dm_FireTemple_BossOut", "OOTRR_BossVolvagia_Dead"},
};

// A boss's appear flag an older build shared: set in the save of a player who never met the boss, so the room makes it
// before that player's own appear event. `step`: the step of `quest` that same appear setting moves it to, right after the
// flag. Judged by the quest, not by SageOfForest_IsBefore_Step08: only his DEATH setting clears that Bool (romfs
// SageOfForest.bfevfl), so it is still 1 in our own fight. From the step on the flag is our own and stays: the room has no
// asker then (ForestTemple_Level_Room_22_Prefab_c724: Delete_EventRequestActor), only the flag makes the boss.
struct AppearMend {
    std::string_view appear;
    std::string_view quest;
    std::string_view step;
};
constexpr AppearMend kAppearMends[] = {
    {"ForestTemple_SageOfForest_BossAppearance", "SageOfForest", "Step08"},
};

// Our game's quest is before the mend's step. An unread quest or an unknown value: false (nothing is put back).
bool BeforeAppearance(const AppearMend& m, const StaleBossFlags::ReadQuest& read_quest) {
    if (!read_quest) return false;
    for (const CoopQuests::Quest& quest : CoopQuests::Quests()) {
        if (m.quest != quest.name) continue;
        const std::optional<std::uint32_t> value = read_quest(quest.hash);
        const auto now = value ? CoopQuests::Rank(quest, *value) : std::nullopt;
        const auto step = CoopQuests::Rank(quest, coop::protocol::flag_hash(m.step));
        return now && step && *now < *step;
    }
    return false;
}

} // namespace

bool StaleBossFlags::IsIntroMend(std::string_view name) {
    return std::any_of(std::begin(kIntroMends), std::end(kIntroMends), [&](const IntroMend& m) { return m.played == name; });
}

std::vector<std::string_view> StaleBossFlags::Check(const std::optional<std::string>& scene,
                                                    const std::optional<Vec>& position,
                                                    const std::function<bool(std::string_view)>& is_set,
                                                    bool session, const ReadQuest& read_quest) {
    if (!scene) {
        scene_.reset();  // loading: the scene after it (the same one too) arms it again
        return {};
    }
    if (!scene_ || *scene_ != *scene) {
        scene_ = scene;
        armed_ = true;
    }
    if (!armed_ || !position) {
        return {};
    }
    armed_ = false;  // once per scene load
    if (RoomAt(*scene, *position) != nullptr) {
        return {};  // in a boss room: maybe a real fight
    }
    std::vector<std::string_view> out;
    for (const std::string_view name : CoopDungeon::NotShared()) {
        const auto own = std::find_if(kOwnFights.begin(), kOwnFights.end(),
                                      [&](const OwnFight& o) { return o.flag == name; });
        if (own != kOwnFights.end() && (is_set(own->appear) || is_set(own->beaten) || is_set(own->death_flow) ||
                                       is_set(own->moved_dead))) {
            continue;  // our own fight is on in this save, or the boss is beaten in it: its floor stays
        }
        if (is_set(name)) {
            out.push_back(name);
        }
    }
    if (session) {
        for (const IntroMend& m : kIntroMends) {
            if (is_set(m.played) && !is_set(m.appear) && !is_set(m.beaten) && !is_set(m.death_flow) &&
                !is_set(m.moved_dead)) {
                out.push_back(m.played);
            }
        }
        for (const AppearMend& m : kAppearMends) {
            if (is_set(m.appear) && BeforeAppearance(m, read_quest)) {
                out.push_back(m.appear);
            }
        }
    }
    return out;
}

const char* PhaseName(Sync::Phase phase) {
    switch (phase) {
    case Sync::Phase::none: return "none";
    case Sync::Phase::waiting: return "waiting";
    case Sync::Phase::intro: return "intro";
    case Sync::Phase::fight: return "fight";
    case Sync::Phase::outro: return "outro";
    case Sync::Phase::done: return "done";
    }
    return "?";
}

void Sync::Receive(const proto::Message& message) {
    if (const auto* m = std::get_if<proto::BossRoom>(&message)) {
        std::lock_guard lock(inbox_mutex_);
        if (inbox_.size() < 256) {
            inbox_.push_back(*m);
        }
    }
}

bool MovableVerb(std::optional<std::int32_t> main_verb) {
    // The game's ActionVerb values (coop_dbno_body.h / coop_lift_player.h verb::, the Player AI's schedulers).
    constexpr std::array<std::int32_t, 18> kHeld{
        18,   // WaterDive
        24,   // Ride (Epona)
        25,   // CliffHold
        33,   // Fall
        34,   // SlippingDown
        35,   // Slide
        36,   // SlideLand
        68,   // Clamber
        70,   // Climb
        71,   // ClimbLadder
        82,   // AnimalGlide
        84,   // Swim
        85,   // LDamageStandUp (getting up from lying)
        114,  // JumpAttack
        141,  // PreDie
        156,  // PreAbyss
        159,  // PreEvent
        234,  // Crawl (downed)
    };
    return !main_verb || std::find(kHeld.begin(), kHeld.end(), *main_verb) == kHeld.end();
}

std::string_view BossName(const Room& room) {
    constexpr std::array<std::string_view, 8> kNames{"Queen Gohma", "King Dodongo", "Barinade", "Phantom Ganon",
                                                     "Volvagia",    "Morpha",       "Bongo Bongo", "Twinrova"};
    return room.index < kNames.size() ? kNames[room.index] : room.boss;
}

void Sync::ForgetPulls() {
    pulls_ = 0;
    gave_up_ = false;
    round_ = 1;
    gave_up_at_ = 0;
    giveup_said_ = false;
}

void Sync::Reset() {
    here_ = nullptr;
    phase_ = Phase::none;
    entered_at_ = sent_at_ = intro_at_ = skip_at_ = skip_since_ = 0;
    committed_ = false;
    own_intro_played_ = false;
    intro_told_ = false;
    skip_asked_ = false;
    event_ = false;
    outside_said_ = false;
    last_now_ = 0;
    scene_.reset();
    defeated_.clear();
    leaving_.clear();
    told_.clear();
    ForgetPulls();
    pulled_at_ = 0;
    movable_since_.reset();
    unmade_said_ = false;
    remotes_.clear();
    std::lock_guard lock(inbox_mutex_);
    inbox_.clear();
}

void Sync::Take(const proto::BossRoom& m, std::uint64_t now_us, std::uint8_t self) {
    const Room* room = RoomByIndex(m.room);
    if (room == nullptr || room->scene != m.scene || m.player_number == 0) {
        return;  // a room this build does not know
    }
    Remote& r = remotes_[m.player_number];
    if (r.scene != m.scene || r.room != m.room) {
        r = Remote{};
        r.scene = m.scene;
        r.room = m.room;
    }
    r.heard_at = now_us;
    switch (m.state) {
    case proto::BossState::in_room:
        r.in_room = true;
        break;
    case proto::BossState::intro_start:
        r.in_room = true;
        r.fighting = false;
        r.committed = true;
        break;
    case proto::BossState::intro_end:
        r.in_room = true;
        r.fighting = true;
        r.committed = true;
        break;
    case proto::BossState::left:
        // Past the door, then out (#50): tell us, if we are in that room, once the notice's wait is over.
        // A warp only once the boss is beaten (they or we saw it die); a walk-up that never got past the
        // door says nothing.
        if (m.player_number != self && here_ == room && (r.beaten || r.committed)) {
            const bool warp =
                r.beaten || std::find(defeated_.begin(), defeated_.end(), m.room) != defeated_.end();
            leaving_.push_back(Leaving{m.player_number, room, warp, now_us});
        }
        r.in_room = false;
        r.fighting = false;
        r.committed = false;
        break;
    case proto::BossState::defeated:
        r.beaten = true;
        r.in_room = false;
        r.fighting = false;
        r.committed = false;
        if (scene_ && *scene_ == m.scene &&
            std::find(defeated_.begin(), defeated_.end(), m.room) == defeated_.end()) {
            defeated_.push_back(m.room);
        }
        break;
    }
}

void Sync::EndFight(Actions& out) {
    Say(out, *here_, proto::BossState::defeated);  // the fight here is over: no proof of a death (protocol.md)
    if (std::find(defeated_.begin(), defeated_.end(), here_->index) == defeated_.end()) {
        defeated_.push_back(here_->index);
    }
}

void Sync::Died(Actions& out) {
    EndFight(out);
    out.beaten_here = here_;  // a body read at life 0: its death, proven
    out.log.push_back("boss beaten (" + std::string(here_->outro) + ")");
}

void Sync::GuessedOver(Actions& out, const char* why) {
    EndFight(out);  // pulls stop; never a death anyone keeps (no beaten_here; G2's record takes proofs only)
    out.log.push_back("boss beaten (" + std::string(here_->outro) + ") (a guess: " + why + ")");
}

void Sync::SettleGone(Actions& out, const char* why, bool event, std::uint64_t now_us) {
    phase_ = Phase::outro;
    provisional_ = true;
    gone_unread_ = true;
    gone_settle_at_ = event ? 0 : now_us + kGoneSettleUs;  // the event over already: the wait starts now
    gone_why_ = why;
    out.log.push_back(std::string(why) + ": decided when the event is over here (leaving the room is no death)");
}

void Sync::Commit(Actions& out, const char* why, bool event) {
    if (committed_ || here_ == nullptr) {
        return;
    }
    committed_ = true;
    const bool fight = phase_ == Phase::fight || phase_ == Phase::outro;
    Say(out, *here_, fight ? proto::BossState::intro_end : proto::BossState::intro_start);
    // fix-gohma-guest-pulled-0152: only while an event runs. The door shut with none (this session's fights forgotten in
    // the middle of one) is no intro: told as one, its end never came, and every other player was put back at the
    // room's start for 90 s. An intro that begins later is told then (Step).
    if (!fight && !intro_told_ && event && !no_boss_) {
        intro_told_ = true;
        out.intro_here = here_;  // past the door during our intro: it is the boss's (a door before it is not)
    }
    out.log.push_back(std::string("past the door (") + why + "): the others are moved in");
}

bool Sync::NoFight(const Local& local, std::uint64_t now_us) {
    boss_lived_ = boss_lived_ || local.boss_alive.value_or(!local.beaten.value_or(true));
    no_boss_ = local.beaten.value_or(false) && !boss_lived_;
    return no_boss_ && !FightActive(*here_, now_us);
}

void Sync::Say(Actions& out, const Room& room, proto::BossState state) {
    proto::BossRoom m;
    m.scene = std::string(room.scene);
    m.room = room.index;
    // No boss of ours here, only the others' fight: near it, never past the door. Said as fighting, two such players
    // kept each other's fight on after the last real fighter had left.
    const bool past = state == proto::BossState::intro_start || state == proto::BossState::intro_end;
    m.state = no_boss_ && past ? proto::BossState::in_room : state;
    out.send.push_back(std::move(m));
}

bool Sync::FightActive(const Room& room, std::uint64_t now_us) const {
    for (const auto& [number, r] : remotes_) {
        // Only a player past the door (intro started, or fighting): one who is
        // only near the room pulls no one (issue 148).
        if (r.in_room && r.committed && r.room == room.index && r.scene == room.scene &&
            now_us - r.heard_at <= kFightQuietUs) {
            return true;
        }
    }
    return false;
}

bool Sync::OtherFinishedIntro(const Room& room, std::uint64_t now_us) const {
    for (const auto& [number, r] : remotes_) {
        if (r.in_room && r.fighting && r.room == room.index && r.scene == room.scene &&
            now_us - r.heard_at <= kFightQuietUs) {
            return true;
        }
    }
    return false;
}

Actions Sync::Tick(const Local& local, std::uint64_t now_us) {
    Actions out = Step(local, now_us);
    // Only once our room is known again this frame (a load keeps here_ as it was). On Step's clock,
    // which never goes back: a server time stepping back must not cut the notice's wait.
    if (local.scene && local.position) {
        Notices(out, last_now_);
    }
    return out;
}

void Sync::Notices(Actions& out, std::uint64_t now_us) {
    std::erase_if(leaving_, [&](const Leaving& l) {
        if (now_us - l.at < kLeaveNoticeUs) {
            return false;
        }
        // We went out too meanwhile (the group left together): nobody here to tell.
        const std::uint32_t key = l.player | std::uint32_t{l.room->index} << 8 | std::uint32_t{l.warp} << 16;
        if (here_ == l.room && std::find(told_.begin(), told_.end(), key) == told_.end()) {
            told_.push_back(key);  // once per player per fight
            std::string text = l.warp ? "took the blue warp" : "left the boss room";
            out.log.push_back("player " + std::to_string(l.player) + " " + text + ": told in the chat");
            out.chat.push_back({l.player, std::move(text)});
        }
        return true;
    });
}

Actions Sync::Step(const Local& local, std::uint64_t now_us) {
    Actions out;
    // Server time can step back when its offset is estimated again; every
    // "since" below would then wrap.
    now_us = std::max(now_us, last_now_);
    last_now_ = now_us;
    {
        std::vector<proto::BossRoom> in;
        {
            std::lock_guard lock(inbox_mutex_);
            in.swap(inbox_);
        }
        for (const auto& m : in) {
            Take(m, now_us, local.self);
        }
    }
    // fix-boss-entry-giveup-0143: how long our Link has been movable (a scene, a place, no event, Local::movable).
    if (local.scene && local.position && !local.event && local.movable.value_or(true)) {
        if (!movable_since_) movable_since_ = now_us;
    } else {
        movable_since_.reset();
    }
    // boss-fight-reset: the title, or the load after our Link's death (Try Again): out of the room now, said at once.
    // The game may never read a scene again (the title), or puts him back inside, where no left would be said.
    if (!died_) {
        dead_unread_since_.reset();
    } else if (!local.scene && !dead_unread_since_) {
        dead_unread_since_ = now_us;
    }
    const bool dead_load = dead_unread_since_ && now_us - *dead_unread_since_ >= kDeadLoadUs;
    if (local.scene || dead_load) dead_unread_since_.reset();
    if (here_ != nullptr && (local.title || dead_load)) {
        Say(out, *here_, proto::BossState::left);
        out.log.push_back("left the boss room of " + std::string(here_->scene) +
                          (local.title ? " (the title)" : " (the load after our Link's death)"));
        here_ = nullptr;
        ++visits_;
        died_ = false;
        committed_ = false;
        provisional_ = false;
        phase_ = Phase::none;
    }
    // Nothing is decided while the game cannot be read (a load, a menu).
    if (local.title || !local.scene || !local.position) {
        return out;
    }
    if (!scene_ || *scene_ != *local.scene) {
        scene_ = local.scene;
        defeated_.clear();
        told_.clear();
        ForgetPulls();
    }
    const auto beaten = [this](const Room& room) {
        return std::find(defeated_.begin(), defeated_.end(), room.index) != defeated_.end();
    };
    const bool rose = local.event && !event_;
    const bool fell = !local.event && event_;
    event_ = local.event;

    // In or out of a boss room.
    const Room* room = RoomAt(*local.scene, *local.position);
    // build-boss-morpha-room-0144: a Link who was in leaves only through the boss door (StillInside), not by a
    // corner of the room outside its circle (Morpha's square walkway: the false 'left' and pull to an island).
    if (room == nullptr && here_ != nullptr && *local.scene == here_->scene && StillInside(*here_, *local.position)) {
        room = here_;
        if (!std::exchange(outside_said_, true)) {
            char where[64];
            std::snprintf(where, sizeof where, "%.1f %.1f %.1f", local.position->x - here_->centre_x,
                          local.position->y, local.position->z - here_->centre_z);
            out.log.push_back("boss: " + std::string(here_->scene) + ": our Link outside the circle (" + where +
                              "), still past the door: in the room");
        }
    } else if (room != nullptr) {
        outside_said_ = false;
    }
    const bool shut_in = local.shut_in.value_or(false);
    if (room != here_) {
        // Put there by our own pull a moment ago: inside, not on the way.
        const bool moved_in = pulls_ > 0 && now_us - pulled_at_ < kPullEveryUs;
        if (here_ != nullptr) {
            Say(out, *here_, proto::BossState::left);
            out.log.push_back("left the boss room of " + std::string(here_->scene));
        }
        here_ = room;
        ++visits_;
        outside_said_ = false;
        provisional_ = false;
        gone_unread_ = false;
        gone_settle_at_ = 0;
        died_ = false;
        entered_at_ = now_us;
        intro_at_ = 0;
        skip_asked_ = false;
        committed_ = false;
        own_intro_played_ = false;
        intro_told_ = false;
        boss_lived_ = false;
        no_boss_ = false;
        empty_room_ = false;
        phase_ = Phase::none;
        if (here_ != nullptr) {
            ForgetPulls();
            if (beaten(*here_)) {
                phase_ = Phase::done;
                out.log.push_back("in the boss room of " + std::string(here_->scene) + " (boss beaten)");
            } else if (NoFight(local, now_us)) {
                phase_ = Phase::done;
                empty_room_ = true;
                out.log.push_back("in the boss room of " + std::string(here_->scene) +
                                  " (boss beaten in this save: no fight)");
            } else {
                phase_ = Phase::waiting;
                Say(out, *here_, proto::BossState::in_room);
                sent_at_ = now_us;
                out.log.push_back("in the boss room of " + std::string(here_->scene) + ": " +
                                  std::string(here_->boss));
                if (local.event) {  // came in with an event running: that is the intro
                    phase_ = Phase::intro;
                    intro_at_ = now_us;
                    out.log.push_back("intro started (" + std::string(here_->intro) + ")");
                    if (moved_in) {
                        Commit(out, "moved in", local.event);
                    }
                }
            }
        }
    } else if (here_ != nullptr) {
        // fix-gohma-guest-pulled-0152: the quest may be read late, and a boss may stand all the same (a shared quest
        // ahead of the room): both ways, until the room says which.
        const bool had_no_boss = no_boss_;
        const bool none = NoFight(local, now_us);
        if (none != empty_room_ && !beaten(*here_)) {
            if (!none) {
                empty_room_ = false;
                phase_ = local.event ? Phase::intro : Phase::waiting;
                entered_at_ = intro_at_ = now_us;
                Say(out, *here_, proto::BossState::in_room);
                sent_at_ = now_us;
                out.log.push_back("a fight here after all: " + std::string(here_->boss));
            } else if (phase_ == Phase::waiting || phase_ == Phase::intro || phase_ == Phase::fight) {
                empty_room_ = true;
                phase_ = Phase::done;
                committed_ = false;
                Say(out, *here_, proto::BossState::left);
                out.log.push_back("the boss is beaten in this save: no fight");
            }
        } else if (no_boss_ && !had_no_boss && committed_ && phase_ != Phase::done) {
            Say(out, *here_, proto::BossState::left);  // said past the door before the quest was read: taken back
        }
        // Our Link died (a Game Over): its events are not the boss's; a fight
        // that is on goes on for the others.
        if (local.link_dead.value_or(false) && !died_) {
            died_ = true;
            out.log.push_back("our Link died: a Game Over, not the boss's death");
            // Only a body read at life 0 is the boss's death now: a Game Over takes the scene down, so the boss
            // reads gone without one (kd-twist run 20261120-072018: King Dodongo untouched, the group told beaten).
            const bool boss_died = local.boss_alive.has_value() && !*local.boss_alive && local.boss_read_dead;
            if (phase_ == Phase::outro && provisional_ && !boss_died) {
                provisional_ = false;
                gone_unread_ = false;
                phase_ = Phase::fight;
                fight_at_ = now_us;
            }
        } else if (died_ && local.link_dead.has_value() && !*local.link_dead && !local.event) {
            died_ = false;
            out.log.push_back("our Link is up again");
        }
        // The area's rules skip it (and log it). Taken before the end of the event is looked at: they ask after our
        // tick, so a cutscene that ends before the next one is over here in the tick that first tells of the skip.
        if (phase_ == Phase::intro && local.area_rules && local.area_skip) {
            skip_asked_ = true;
        }
        switch (phase_) {
        case Phase::waiting:
            if (rose && died_) {
                out.log.push_back("an event while our Link is dead: not the intro");
            } else if (rose) {
                // Not yet past the door: a door opening or a text on the way
                // is an event too (issue 148). Commit() below says when.
                phase_ = Phase::intro;
                intro_at_ = now_us;
                out.log.push_back("intro started (" + std::string(here_->intro) + ")");
            } else if (now_us - entered_at_ >= kNoIntroUs) {
                // No event said we are past the door (we may stand on the way
                // to it): a fight here, but nobody is moved in for it (issue 148).
                phase_ = Phase::fight;
                fight_at_ = now_us;
                out.log.push_back("no intro: the fight has begun here (the others are not moved in)");
            }
            break;
        case Phase::intro:
            // A room with no shut-in flag: our event, still running after kMinIntroUs, is the intro (a door's
            // event is shorter). Told to the area rules while it runs, so they see it end (issue 148). A room
            // with the flag tells it at Commit("shut in") instead.
            if (no_boss_) {
                // Not the boss's: told once a living one is read.
            } else if (local.event && !intro_told_ && committed_) {
                intro_told_ = true;  // past the door before our intro began (Commit had no event to tell)
                out.intro_here = here_;
            } else if (local.event && !intro_told_ && !local.shut_in.has_value() && now_us - intro_at_ >= kMinIntroUs) {
                intro_told_ = true;
                out.intro_here = here_;
                out.log.push_back("our event here ran " + std::to_string(kMinIntroUs / 1'000'000) +
                                  " s: the intro (" + std::string(here_->intro) + ")");
            }
            if (fell) {
                // Past the door? The game's shut-in flag where the room has
                // one; else an intro long enough (or skipped to follow).
                const bool past = committed_ || (local.shut_in.has_value()
                                                     ? *local.shut_in
                                                     : now_us - intro_at_ >= kMinIntroUs || skip_asked_);
                if (!past) {
                    phase_ = Phase::waiting;
                    entered_at_ = now_us;  // the wait for the intro starts again
                    intro_at_ = 0;
                    skip_asked_ = false;
                    out.log.push_back("that event was not the intro (not shut in the room): nobody is moved in");
                    break;
                }
                phase_ = Phase::fight;
                fight_at_ = now_us;
                if (committed_) {
                    Say(out, *here_, proto::BossState::intro_end);
                }
                own_intro_played_ = own_intro_played_ || !skip_asked_;
                out.log.push_back(skip_asked_ ? "intro ended (skipped to follow the others)" : "intro ended");
                Commit(out, local.shut_in.has_value() ? "shut in" : "the intro is over", local.event);
            }
            break;
        case Phase::fight:
            if (rose && no_boss_ && !local.boss_read_dead) {
                // Guessed as the boss's death, it would end the others' real fight.
                out.log.push_back("an event with no boss of ours here: not its death");
            } else if (rose && died_ && !local.boss_read_dead) {
                // The boss read gone with no reading at life 0 is the Game Over taking the scene down, not its
                // death (run 20261120-072018); one read at life 0 at the same time is its death all the same: below.
                out.log.push_back("an event while our Link is dead: the Game Over, not the boss's death");
            } else if (rose && local.stage_scene) {
                out.log.push_back("an event in the fight is a stage change of the boss: the fight goes on");
            } else if (rose && !committed_ && local.boss_alive.value_or(true)) {
                // The fight began here with no intro and nobody past the door
                // (no event yet, or one that was not the intro): this event
                // may be the real intro, not the boss's death (review of
                // issue 148: a real intro 10 s after a door event was taken
                // for an outro, so nobody was pulled, and a 15 s one for the
                // boss's death).
                phase_ = Phase::intro;
                intro_at_ = now_us;
                out.log.push_back("intro started (" + std::string(here_->intro) + ", after the wait)");
            } else if (rose && now_us - fight_at_ < kMinFightUs) {
                out.log.push_back("an event right after the intro: the rest of it, not the boss's death");
            } else if (rose) {
                phase_ = Phase::outro;
                outro_at_ = now_us;
                if (local.boss_alive.has_value() && *local.boss_alive) {
                    // Maybe the death, maybe a grab: decided while it runs.
                    provisional_ = true;
                    out.log.push_back("an event in the fight; the boss is still there: waiting to see");
                } else if (local.boss_read_dead) {
                    Died(out);  // read at life 0
                } else if (local.boss_alive.has_value()) {
                    // Its death, or our scene going down (a respawn's or a teleport's map change unloads it too):
                    // decided when the event is over and we are still here (kd-twist run 20261120-074938).
                    SettleGone(out, "an event in the fight, the boss gone without a reading at life 0", local.event, now_us);
                } else {
                    SettleGone(out, "an event in the fight, the boss not read", local.event, now_us);
                }
            }
            break;
        case Phase::outro:
            if (provisional_ && local.stage_scene) {
                // T1: the event that rose is the boss's stage change (seen a tick later than the rise): not its death.
                provisional_ = false;
                gone_unread_ = false;
                gone_settle_at_ = 0;
                phase_ = Phase::fight;
                out.log.push_back("a stage change of the boss: the fight goes on");
                break;
            }
            if (provisional_ && gone_unread_) {
                const bool gone = local.boss_alive.has_value() && !*local.boss_alive;
                if (gone && local.boss_read_dead) {
                    provisional_ = false;
                    gone_unread_ = false;
                    Died(out);
                } else if (local.boss_alive.value_or(false)) {
                    provisional_ = false;
                    gone_unread_ = false;
                    phase_ = Phase::fight;
                    out.log.push_back("the boss is there again: the fight goes on");
                    break;
                } else if (local.event) {
                    gone_settle_at_ = 0;  // still running (or another began): wait for its end
                } else if (gone_settle_at_ == 0) {
                    gone_settle_at_ = now_us + kGoneSettleUs;
                } else if (now_us >= gone_settle_at_) {
                    provisional_ = false;
                    gone_unread_ = false;
                    GuessedOver(out, gone_why_);
                }
                if (provisional_) {
                    break;
                }
                phase_ = Phase::done;
                break;
            }
            if (provisional_) {
                const bool gone = local.boss_alive.has_value() && !*local.boss_alive;
                // An untouched boss is not dying: a long event with the boss at
                // full life is a scene of the fight (Gohma's ceiling intro).
                const bool untouched = local.boss_hurt.has_value() && !*local.boss_hurt;
                const bool long_event = now_us - outro_at_ >= kLongEventUs && !untouched;
                if (gone && died_ && !local.boss_read_dead) {
                    // Gone at our Game Over without a reading at life 0: the scene going down, not the boss's death.
                    provisional_ = false;
                    phase_ = Phase::fight;
                    out.log.push_back("the boss read gone while our Link is dead, never at life 0: the Game Over, "
                                      "not the boss's death");
                    break;
                }
                if (gone && !local.boss_read_dead) {
                    // Alive when the event began, gone since with no reading at life 0: a respawn's, song's or
                    // Farore's map change unloads it a few frames in (review-0118-2 of 0cda04cf).
                    SettleGone(out, "the boss gone without a reading at life 0", local.event, now_us);
                    break;
                }
                if (gone || (long_event && local.event)) {
                    provisional_ = false;
                    if (gone) {
                        Died(out);  // read at life 0
                    } else {
                        GuessedOver(out, "a long event with the boss hurt");
                    }
                } else if (fell) {
                    if (!local.boss_alive.has_value()) {
                        SettleGone(out, "the event ended with the boss not read", local.event, now_us);
                        break;
                    }
                    provisional_ = false;
                    phase_ = Phase::fight;
                    out.log.push_back("the event is over and the boss is alive: the fight goes on");
                    break;
                }
            }
            if (fell && !provisional_ && phase_ == Phase::outro) {
                phase_ = Phase::done;
            }
            break;
        case Phase::none:
        case Phase::done:
            break;
        }
        // The game says the door has shut behind us (issue 148).
        if (shut_in && phase_ != Phase::done && !(phase_ == Phase::outro && !provisional_)) {
            Commit(out, "shut in", local.event);
        }
        // A defeat heard from another game while we fight: stop the heartbeat. Our fight here is over too, so we say
        // so (BOSS_ROOM defeated, as EndFight): the server's ledger counts the end per game, and a game whose copy
        // dies after its owner's (the usual order) heard the owner's defeat first and never said its own (reports
        // 892/896/959: "missing beaten" from a game that ran the death). No death of ours is claimed (no beaten_here).
        if ((phase_ == Phase::waiting || phase_ == Phase::fight) && beaten(*here_)) {
            phase_ = Phase::done;
            Say(out, *here_, proto::BossState::defeated);
            out.log.push_back("boss beaten in another game");
        }
    }

    if (here_ != nullptr) {
        // Leave the intro with the others: skip ours once another player in
        // this room has finished theirs.
        if (phase_ == Phase::intro && local.event && !no_boss_ && !local.area_rules &&
            OtherFinishedIntro(*here_, now_us)) {
            if (!skip_asked_) {
                skip_asked_ = true;
                skip_since_ = now_us;
                skip_at_ = 0;
                out.log.push_back("another player's intro is over: skipping ours");
            }
            if (now_us - skip_since_ <= kSkipForUs && (skip_at_ == 0 || now_us - skip_at_ >= kSkipEveryUs)) {
                out.skip_intro = true;
                skip_at_ = now_us;
            }
        }
        const bool fighting = phase_ == Phase::waiting || phase_ == Phase::intro || phase_ == Phase::fight ||
                              (phase_ == Phase::outro && provisional_);
        if (fighting && now_us - sent_at_ >= kSendEveryUs) {
            // The heartbeat says how far we are, so a game that joins late
            // knows whether to move in (issue 148).
            const auto state = !committed_ ? proto::BossState::in_room
                               : phase_ == Phase::intro || phase_ == Phase::waiting ? proto::BossState::intro_start
                                                                                    : proto::BossState::intro_end;
            Say(out, *here_, state);
            sent_at_ = now_us;
        }
        return out;
    }

    // Not in a boss room: follow a fight in this dungeon.
    const Room* dungeon = RoomOfScene(*local.scene);
    if (dungeon == nullptr || beaten(*dungeon) || !FightActive(*dungeon, now_us)) {
        ForgetPulls();
        unmade_said_ = false;
        return out;
    }
    if (!pull_in_) {
        if (!std::exchange(pull_off_said_, true)) {
            out.log.push_back("another player is in the boss room of " + std::string(dungeon->scene) +
                              ": not moving in (boss pull-in is off: LICHII_COOP_SYNC_BOSS_PULL=0)");
        }
        return out;
    }
    if (!MayMoveIn(*dungeon, local.boss_made)) {
        // Row 361: past the door our game would have no boss (its appear event is the door's): walk in.
        if (!std::exchange(unmade_said_, true)) {
            out.log.push_back("another player is in the boss room of " + std::string(dungeon->scene) +
                              ": not moving in (our game makes " + std::string(dungeon->boss) +
                              " only with its own event at the door; walk in through it)");
        }
        return out;
    }
    if (gave_up_) {
        // fix-boss-entry-giveup-0143: a round given up (our Link was swimming, in the air, in a menu or an event all
        // along) starts again once he has been movable for kMovableUs: at most kPullRounds rounds a fight.
        if (round_ >= kPullRounds || !movable_since_ || now_us - *movable_since_ < kMovableUs ||
            now_us - gave_up_at_ < kMovableUs) {
            return out;
        }
        gave_up_ = false;
        pulls_ = 0;
        ++round_;
        out.log.push_back("our Link can be moved again: pull round " + std::to_string(round_) + " of " +
                          std::to_string(kPullRounds) + " into the boss room of " + std::string(dungeon->scene));
    }
    if (pulls_ > 0 && now_us - pulled_at_ < kPullEveryUs) {
        return out;
    }
    if (pulls_ >= kPullTries) {
        gave_up_ = true;
        gave_up_at_ = now_us;
        const bool last = round_ >= kPullRounds;
        out.log.push_back("could not move into the boss room of " + std::string(dungeon->scene) + " after " +
                          std::to_string(kPullTries) + " tries (round " + std::to_string(round_) + " of " +
                          std::to_string(kPullRounds) + "); " +
                          (last ? "giving up for this fight" : "again once our Link can be moved"));
        if (!std::exchange(giveup_said_, true)) {
            // Player 0: our own line, no name before it (the glue's chat).
            out.chat.push_back({0, "Could not bring you into the " + std::string(BossName(*dungeon)) +
                                       " fight: walk in through the boss door"});
            out.log.push_back("the give-up is told in the chat");
        }
        return out;
    }
    ++pulls_;
    pulled_at_ = now_us;
    out.pull = Pull{dungeon, ArrivalFor(*dungeon, local.self), local.event};
    out.log.push_back("another player is in the boss room of " + std::string(dungeon->scene) + ": moving in (round " +
                      std::to_string(round_) + ", try " + std::to_string(pulls_) + ")");
    return out;
}

} // namespace CoopBoss
