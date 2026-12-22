// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_boss_scenes.h"

#include "coop_boss_watch.h"  // design-boss-event-flag-0142 P3: kAskScenes
#include "coop_boss_beaten.h"  // fix-ganondorf-end-black-0144: DeathScene (Ganondorf's and Ganon's)

#include <algorithm>
#include <cmath>
#include <utility>

namespace CoopBossScenes {

namespace proto = coop::protocol;

namespace {

// 0 to 7 in CoopBoss::Rooms() order (its intro/outro names are the same
// event flows); 8 and 9 have no room in that table. Event flows checked in
// the RomFS (Event/EventFlow, 2026-11-13). No mini-boss has an intro or
// death event of its own (no Dm_ flow names one), so none is listed.
// The settings a boss's logic asks (intro_asks/outro_asks) are from
// RSDB/EventSetting and each boss pack's DungeonBossCommonParam (2026-11-14).
// fix-boss-intro-unmade-0143: the appear setting of every event-appear boss (intro_asks), read from RSDB EventSetting
// and its flow (2026-12-13): each is the room asker's setting that makes the boss (EventWaitForActorPresence with a
// create request, or the boss's own appear flag) and then plays the room's Dm_*_BossIn by EventTransition. Our game's
// own ask of it is the fight's start in our game (never skipped, Skip). Barinade's stays empty: Jabu-Jabu's boss
// shutter asks Get_StoneOfWater_BossAppear at every pass (NomralEvent and ShutterEvent), and after the fight's start
// (Get_StoneOfWater_IsAfter_Step13_01_Exp) that flow only opens the door: no intro, so the name cannot say one.
constexpr std::array<Boss, kBossCount> kBosses{{
    {"Queen Gohma", "Dm_Deku_BossIn", "Dm_Deku_BossOut", 0, {}, {}},  // her appear and death: boss-asked (kBossActors)
    {"King Dodongo", "Dm_DodongoCave_BossIn", "Dm_DodongoCave_BossOut", 1, {"Get_StoneOfFire_AppearBoss"}, {}},
    {"Barinade", "Dm_InsideJabu_Jabu_BossIn", "Dm_InsideJabu_Jabu_BossOut", 2, {}, {}},
    {"Phantom Ganon", "Dm_ForestTemple_BossIn", "Dm_ForestTemple_BossOut", 3,
     {"ForestTemple_SageOfForest_PhantomGanonAppearance"}, {}},
    {"Volvagia", "Dm_FireTemple_BossIn", "Dm_FireTemple_BossOut", 4, {"SageOfFire_BossAppear"}, {}},
    {"Morpha", "Dm_WaterTemple_BossIn", "Dm_WaterTemple_BossOut", 5, {"Demo_SageOfWater_BossAppears"}, {}},
    {"Bongo Bongo", "Dm_ShadowTemple_BossIn", "Dm_ShadowTemple_BossOut", 6, {"ShadowTemple_BossAppear"}, {}},
    {"Twinrova", "Dm_SpiritTemple_BossIn", "Dm_SpiritTemple_BossOut", 7, {"SageOfSpirit_BossStart"}, {}},
    {"Ganondorf", "Dm_InsideGanonCastle_BossIn", "Dm_InsideGanonCastle_BossOut", -1, {}, {}},
    // (Ganon's first half asks InsideGanonCastle_Dungeon_Boss_GetMasterSword at 1% life: mid-fight, not its death)
    {"Ganon", "Dm_FinalBattle_BossIn", "Dm_FinalBattle_BossOut", -1, {}, {}},
    // Mid-fight cutscenes that make the next stage (2026-11-21): shared as an "intro" of their own, with no room
    // (nobody is moved: the area is near the starter). Koume and Kotake dead, the game asks SageOfSpirit_BossChange,
    // whose flow makes the merged Twinrova: in a two-game run only one game asked it, and the other never had a
    // Twinrova (her shots came out of nowhere there). Ganon's first half asks the Master Sword moment at 1% life.
    // An older game ignores a boss number it does not know.
    {"Twinrova (the sisters merge)", "SageOfSpirit_BossChange", "", -1, {}, {}},
    {"Ganon (the sword falls)", "InsideGanonCastle_Dungeon_Boss_GetMasterSword", "", -1, {}, {}},
    // Enemy survey: Ganon's second half asks InsideGanonCastle_Dungeon_BossBind0 (Zelda binds him for the last
    // blow): played in one game only, the other's Ganon was never bound.
    {"Ganon (bound for the last blow)", "InsideGanonCastle_Dungeon_BossBind0", "", -1, {}, {}},
}};

// design-boss-event-flag-0142 phase 3: each row's actor, whose own scenes (BossCommon.StartEvent: its Appear and Die,
// CoopBossWatch::kAskScenes, docs/boss-multiplayer.md "Who asks which scene") are this row's intro and death settings
// too; their names left intro_asks / outro_asks (one table, the boss's own). A setting that is another row's intro
// (Ganon's GetMasterSword at 1% life, the sisters' merge, Ganon's bind) is that row's, never derived. Empty: none.
constexpr std::array<std::string_view, kBossCount> kBossActors{
    "Enemy_DungeonBoss_Gohma",    "Enemy_DungeonBoss_Dodongo",  "Enemy_DungeonBoss_Barinade",
    "Enemy_DungeonBoss_PhantomGanon", "Enemy_DungeonBoss_Volvagia", "Enemy_DungeonBoss_Morpha",
    "Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_Twinrova", "Enemy_DungeonBoss_Ganondorf",
    "Enemy_DungeonBoss_Ganon",    "",                           "",
    "",
};

// fix-twinrova-join-stage2-0144: the boss row whose fight a mid-fight stage change row belongs to (-1: none, or not
// caught up). A game that was not there when the others went past the stage (it joined the session, came back, or
// walked into the room late) makes the stage before with its own door event (Koume and Kotake, never the fused
// Twinrova): it asks the stage's own event, whose flow makes the next stage, as a game that was there did. Ganon's
// two rows are not caught up: the sword moment is reached in one arena (no room, no pull-in), and Zelda's bind is
// the last blow, never a stage to start in a game that came late.
constexpr std::array<int, kBossCount> kStageOf{-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 7, -1, -1};
constexpr std::uint32_t kCatchUpAsks = 5;              // tries of our ask (another event of ours may hold it)
constexpr std::uint64_t kCatchUpEveryUs = 2'000'000;  // between them

int StageParent(std::size_t row) {
    return row < kStageOf.size() ? kStageOf[row] : -1;
}

bool AnyRowIntro(std::string_view setting) {
    return std::any_of(kBosses.begin(), kBosses.end(), [setting](const Boss& b) { return b.intro == setting; });
}

// The boss-asked setting of row i with this StartEvent key ("Appear", "Die"), n-th (nothing: none).
std::string_view AskedSetting(std::size_t i, std::string_view key, std::size_t n = 0) {
    if (i >= kBossActors.size() || kBossActors[i].empty()) return {};
    for (const CoopBossWatch::AskScene& s : CoopBossWatch::kAskScenes) {
        if (s.actor == kBossActors[i] && s.key == key && !AnyRowIntro(s.setting) && n-- == 0) return s.setting;
    }
    return {};
}

bool IsAsked(std::size_t i, std::string_view key, std::string_view name) {
    for (std::size_t n = 0;; ++n) {
        const std::string_view s = AskedSetting(i, key, n);
        if (s.empty()) return false;
        if (s == name) return true;
    }
}

const CoopBoss::Room* RoomOf(const Boss& b) {
    return b.room < 0 ? nullptr : CoopBoss::RoomByIndex(static_cast<std::uint8_t>(b.room));
}

// The death another player started, as our game is asked for it (player report #88: guests could not use the
// blue warp). A boss in a dungeon room: its own death setting (outro_asks), the entry of the boss's quest flow
// the boss's own logic asks (Gohma's InsideTheDekuTree_BossDie is Get_StoneOfForest's Boss_Win). That entry
// plays the death flow as a sub-event and moves the quest on in our game (EventExecuteProgressChallengeStep:
// DefeatBoss, GoToWarpPoint), and the room's logic makes the blue warp from that step (Logic
// InsideTheDekuTree_Level_Room_L_Common: Create_WarpPrefab, the Gimmick_Warp_FromDungeon module whose area asks
// the warp's event). The death flow alone (Dm_Deku_BossOut, a timeline) shows the warp in the cutscene but
// moves no quest, and the shared quest step waits until our Link is out of the dungeon (coop_hook.cpp): no
// warp to enter. Only in the boss room's own dungeon scene, and only when our game has the boss (Join); elsewhere (the boss
// rush) the death flow, as before.
// fix-ganondorf-end-black-0144: Ganondorf and Ganon have no room, and their death setting (the boss's own Die ask,
// InsideGanonCastle_Dungeon_BossDie_1 / _BossDie_2) is the flow that makes the next stage (the tower's collapse, the
// end): the death flow alone (Dm_InsideGanonCastle_BossOut) is only its timeline and ends black with no stage change,
// and our copy's own later ask of the setting was refused (one death cutscene per game) or held (the ask gate): every
// game but the final hitter's stayed black. In their own death scene (CoopBossBeaten::DeathScene, not a boss rush
// stage) the setting is asked, as in a room boss's dungeon.
std::string_view DeathToAsk(const Boss& b, const std::optional<std::string>& scene) {
    const CoopBoss::Room* room = RoomOf(b);
    const std::size_t i = static_cast<std::size_t>(&b - kBosses.data());
    const std::string_view asked = !b.outro_asks[0].empty() ? b.outro_asks[0] : AskedSetting(i, "Die");
    if (!scene || asked.empty()) {
        return b.outro;
    }
    if (room != nullptr) {
        return *scene == room->scene ? asked : b.outro;
    }
    const std::optional<std::string_view> death = CoopBossBeaten::DeathScene(static_cast<std::uint8_t>(i));
    return death && *scene == *death ? asked : b.outro;
}

// A death setting that makes the next stage (Ganondorf's, Ganon's: no room, DeathToAsk): its flow alone is no end.
bool StageDeath(const Boss& b, std::string_view setting) {
    return RoomOf(b) == nullptr && !b.outro.empty() && setting != b.outro;
}

bool Finite(const Vec& p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

} // namespace

std::span<const Boss> Bosses() {
    return kBosses;
}

std::optional<std::pair<std::uint8_t, Kind>> OfEvent(std::string_view name) {
    if (name.empty()) {
        return std::nullopt;  // (a mid-fight stage change has no death: its empty name is no event)
    }
    for (std::size_t i = 0; i < kBosses.size(); ++i) {
        const Boss& b = kBosses[i];
        const auto asks = [&](const std::array<std::string_view, 2>& list) {
            return std::find(list.begin(), list.end(), name) != list.end() && !name.empty();
        };
        if (name == b.intro || asks(b.intro_asks) || IsAsked(i, "Appear", name)) {
            return std::pair{static_cast<std::uint8_t>(i), Kind::intro};
        }
        if (name == b.outro || asks(b.outro_asks) || IsAsked(i, "Die", name)) {
            return std::pair{static_cast<std::uint8_t>(i), Kind::outro};
        }
    }
    return std::nullopt;
}

bool InArea(const Boss& b, std::string_view boss_scene, const std::optional<Vec>& starter, std::string_view scene,
            const Vec& p) {
    if (!Finite(p)) {
        return false;
    }
    if (const CoopBoss::Room* room = RoomOf(b); room != nullptr && scene == room->scene) {
        const float dx = p.x - room->centre_x;
        const float dz = p.z - room->centre_z;
        const float r = room->radius + kAnteGrow;
        // build-boss-rooms-0144 (design-boss-door-entry-0142 phase 2): the band reaches the boss door's own height
        // (its placement, scene data): Forest's door (59.5) is below its room's band, Shadow's (42.0) far above its
        // pit, so a Link waiting at those doors was outside the area (CoopBossDoor::GuessOf: its guess line).
        float low = room->y_low, high = room->y_high;
        if (const CoopLiveEvents::BossDoor* door = CoopLiveEvents::BossDoorOf(room->index)) {
            low = std::min(low, door->y);
            high = std::max(high, door->y);
        }
        return dx * dx + dz * dz <= r * r && p.y >= low - kAnteHigh && p.y <= high + kAnteHigh;
    }
    if (scene != boss_scene || !starter || !Finite(*starter)) {
        return false;
    }
    const float dx = p.x - starter->x, dy = p.y - starter->y, dz = p.z - starter->z;
    return dx * dx + dy * dy + dz * dz <= kNoRoomRange * kNoRoomRange;
}

bool InRoom(const Boss& b, std::string_view boss_scene, const std::optional<Vec>& starter, std::string_view scene,
            const Vec& p) {
    if (const CoopBoss::Room* room = RoomOf(b); room != nullptr && scene == room->scene) {
        return CoopBoss::Inside(*room, p);
    }
    return InArea(b, boss_scene, starter, scene, p);
}

bool AtBossDoor(const Boss& b, std::string_view scene, const Vec& p) {
    const CoopBoss::Room* room = RoomOf(b);
    if (room == nullptr || scene != room->scene || !InArea(b, room->scene, std::nullopt, scene, p)) {
        return false;
    }
    // The boss door's plane decides (CoopBoss::StillInside's plane: the placement's forward, turned into the room):
    // the room's circle and band do not. Jabu-Jabu's door stands inside Barinade's circle (17.6 of 21), and the floor
    // just past Phantom Ganon's and Bongo Bongo's doors is below their room's band (the area's band reaches the door).
    const CoopLiveEvents::BossDoor* door = CoopLiveEvents::BossDoorOf(room->index);
    float fx = door != nullptr ? door->forward_x : 0.0f, fz = door != nullptr ? door->forward_z : 0.0f;
    const float len = std::sqrt(fx * fx + fz * fz);
    if (door == nullptr || !std::isfinite(len) || len < 0.1f) {
        return !CoopBoss::Inside(*room, p);  // no plane to judge by: the circle
    }
    fx /= len;
    fz /= len;
    if ((room->centre_x - door->x) * fx + (room->centre_z - door->z) * fz < 0.0f) {
        fx = -fx;
        fz = -fz;
    }
    return (p.x - door->x) * fx + (p.z - door->z) * fz < -CoopBoss::kDoorSlack;
}

const char* PhaseName(Director::Phase phase) {
    switch (phase) {
    case Director::Phase::none: return "none";
    case Director::Phase::intro: return "intro";
    case Director::Phase::fight: return "fight";
    case Director::Phase::outro: return "outro";
    case Director::Phase::done: return "done";
    }
    return "?";
}

void Director::Receive(const proto::Message& message) {
    if (std::holds_alternative<proto::BossScene>(message) || std::holds_alternative<proto::BossHeart>(message) ||
        std::holds_alternative<proto::PlayerLeft>(message)) {
        std::lock_guard lock(inbox_mutex_);
        inbox_.push_back(message);
    }
}

void Director::Reset() {
    fights_ = {};
    merge_ = MergeWait{};
    holds_on_ = true;
    last_hold_ = 0;
    played_at_ = {};
    playing_.reset();
    event_ = false;
    max_life_.reset();
    std::lock_guard lock(inbox_mutex_);
    inbox_.clear();
}

std::int32_t Director::Base(const Local& local) const {
    // Last tick's reading (before anything this tick), else this tick's; 0: unread.
    return max_life_.value_or(local.max_life.value_or(0));
}

bool Director::DeathBegunHere(std::uint8_t boss, const Local& local) const {
    return boss < fights_.size() && fights_[boss].phase >= Phase::outro && Here(boss, local);
}

const CoopBoss::Room* Director::FightRoomIn(std::string_view scene) const {
    for (std::size_t i = 0; i < fights_.size(); ++i) {
        if (fights_[i].phase != Phase::intro && fights_[i].phase != Phase::fight) {
            continue;
        }
        const CoopBoss::Room* room = RoomOf(kBosses[i]);
        if (room != nullptr && room->scene == scene) {
            return room;
        }
    }
    return nullptr;
}

bool Director::Here(std::uint8_t b, const Local& local) const {
    const Fight& f = fights_[b];
    return local.scene && local.position && InArea(kBosses[b], f.scene, f.starter_at, *local.scene, *local.position);
}

void Director::Say(Actions& out, std::uint8_t b, proto::BossSceneKind kind, const Local& local,
                   std::uint16_t start_in_ms) const {
    proto::BossScene m;
    m.scene = local.scene.value_or(std::string());
    m.boss = b;
    m.kind = kind;
    m.start_in_ms = start_in_ms;
    if (local.position) {
        m.position = {local.position->x, local.position->y, local.position->z};
    }
    if (!m.scene.empty()) {
        out.send.push_back(std::move(m));
    }
}

void Director::ForgetStages(std::uint8_t boss, bool ours_again) {
    for (std::size_t st = 0; st < fights_.size(); ++st) {
        if (StageParent(st) != boss) continue;
        Fight& sf = fights_[st];
        // ours_again: our game made the boss again (its door event, the fight on): a stage it ran before is gone here
        // (a wipe, a reload), and whether the others are still past it is not known: forgotten until told anew. A
        // stage only heard of (we were away) is kept: ours still has to catch up on it.
        if (!ours_again || sf.stage_here) {
            sf = Fight{};
        }
    }
}

void Director::CatchUpStage(std::uint8_t s, const Local& local, std::uint64_t now_us, Actions& out) {
    const int parent = StageParent(s);
    if (parent < 0) return;
    Fight& f = fights_[s];
    const auto p = static_cast<std::uint8_t>(parent);
    if ((f.phase != Phase::intro && f.phase != Phase::fight) || f.stage_here || fights_[p].phase != Phase::fight ||
        out.play || playing_ || local.event || local.boss_made != true || !Here(p, local)) {
        return;  // (boss_made: the stage before lives in our game: Koume and Kotake, made by our own door event)
    }
    if (f.catch_asks >= kCatchUpAsks || (f.catch_at != 0 && now_us - f.catch_at < kCatchUpEveryUs)) {
        return;
    }
    ++f.catch_asks;
    f.catch_at = now_us;
    f.asked_at = now_us;
    out.play = std::string(kBosses[s].intro);
    out.log.push_back(*out.play + ": the others are past it (player " + std::to_string(f.starter) +
                      "), our game still has the stage before: asking it here, its own flow makes the next stage (" +
                      std::to_string(f.catch_asks) + " of " + std::to_string(kCatchUpAsks) + ")");
}

static_assert(kBosses[Director::kMergeRow].intro == "SageOfSpirit_BossChange");

void Director::MergeStep(const Local& local, std::uint64_t now_us, Actions& out) {
    const Fight& f = fights_[kMergeRow];
    const std::string_view merge = kBosses[kMergeRow].intro;
    const bool merged_here = f.stage_here || (playing_ && playing_->boss == kMergeRow) || local.twinrova_walked;
    if (out.play && *out.play == merge && !merged_here) {
        merge_.named_at = now_us;  // Join / CatchUpStage asked it by name now
    }
    if (merged_here) {
        merge_.named_at = 0;
    } else if (merge_.named_at != 0 && now_us - merge_.named_at >= kMergeNamedUs && !merge_.named_body &&
               !local.sister_body.empty() && !local.event) {
        // P2: dropped (a save that has it played) or refused: once through our own sister's performer.
        merge_.named_body = true;
        merge_.named_at = 0;
        out.body_ask = {std::string(merge), local.sister_body};
        out.log.push_back(std::string(merge) + ": asked by name " + std::to_string(kMergeNamedUs / 1'000'000) +
                          " s ago and not taken here: asking it through our " + local.sister_body +
                          "'s performer");
    }
    if (!local.sisters_dead) {
        if (local.sisters_alive) {
            const std::uint64_t named_at = merge_.named_at;
            const bool named_body = merge_.named_body;
            merge_ = MergeWait{};  // a new fight (or the sisters made again): its own sets
            merge_.named_at = named_at;  // (a late joiner's catch-up runs while its sisters live)
            merge_.named_body = named_body;
        } else {
            merge_.dead_since = 0;
        }
        return;
    }
    if (merge_.dead_since == 0) merge_.dead_since = now_us;
    if (merged_here || local.event || local.sister_body.empty()) return;
    const std::uint64_t dead_for = now_us - merge_.dead_since;
    const bool start_heard = f.phase != Phase::none && f.starter != 0 && f.starter != local.self;
    const std::uint64_t wait = local.sisters_ours || start_heard ? kMergeDeadUs : kMergeCopyUs;
    if (dead_for >= wait && merge_.sets < kMergeSets &&
        (merge_.set_at == 0 || now_us - merge_.set_at >= kMergeEveryUs)) {
        ++merge_.sets;
        merge_.set_at = now_us;
        out.merge_flag = local.sister_body;
        std::string who = local.sister_body;
        if (const auto at = who.rfind('_'); at != std::string::npos) who = who.substr(at + 1);
        out.log.push_back("the sisters died with no hit read: " + who + "'s own merge flag set (" +
                          std::to_string(merge_.sets) + " of " + std::to_string(kMergeSets) + ")");
        return;
    }
    const std::uint64_t ask_after = local.sisters_ours ? kMergeAskUs : kMergeAskLaterUs;
    if (dead_for >= ask_after && !merge_.body_asked && !out.play && !out.body_ask) {
        merge_.body_asked = true;
        out.body_ask = {std::string(merge), local.sister_body};
        out.log.push_back(std::string(merge) + ": no merge " + std::to_string(ask_after / 1'000'000) +
                          " s after both sisters died: asking it through our " + local.sister_body + "'s performer");
    }
}

bool Director::StageChangePlaying() const {
    return playing_ && kBosses[playing_->boss].outro.empty();
}

void Director::Skip(const char* why, std::uint64_t now_us, Actions& out) {
    if (!playing_ || playing_->skip) {
        return;
    }
    if (kBosses[playing_->boss].outro.empty()) {
        // fix-ganon-p2-black-0144: a mid-fight stage change (Twinrova's merge, the Master Sword moment that starts
        // Ganon's second half, Zelda's bind) is the flow that makes the next stage in our game: the game's force skip
        // left our Link held in a half-done event with the screen black (pisces 12-15: the host's GetMasterSword
        // skipped when the starter's ended, "still in its event after 240 s"). It plays out in every game, like the
        // boss's own start of the fight below.
        if (!std::exchange(playing_->kept_said, true)) {
            out.log.push_back(std::string(kBosses[playing_->boss].intro) + ": " + why +
                              ", but it is a mid-fight stage change (its flow makes the next stage here): not skipped");
        }
        return;
    }
    if (playing_->own_setting) {
        // The boss's own logic asked it: skipping it (the game's force skip) left its fight's start half done and
        // the player held in it (player report #30). It plays out; the boss is synced by its owner meanwhile.
        if (!std::exchange(playing_->kept_said, true)) {
            out.log.push_back(std::string(kBosses[playing_->boss].intro) + ": " + why +
                              ", but our game asked it as the boss's own start of the fight: not skipped");
        }
        return;
    }
    playing_->skip = true;
    playing_->skip_since = now_us;
    playing_->skip_at = 0;
    out.log.push_back(std::string(kBosses[playing_->boss].intro) + ": " + why + ": skipping ours");
}

// Another game's start in the area: ours plays it too (the game's own event
// start, by name); a Link before the door is moved in.
void Director::Join(std::uint8_t b, Kind kind, const Local& local, std::uint64_t now_us, Actions& out) {
    Fight& f = fights_[b];
    const Boss& boss = kBosses[b];
    if (!Here(b, local)) {
        if (!f.chatted) {
            f.chatted = true;
            out.chat.push_back({kind == Kind::intro ? f.starter : f.outro_by,
                                kind == Kind::intro ? "entered the boss room of " + std::string(boss.name)
                                                    : "beat " + std::string(boss.name)});
        }
        out.log.push_back(std::string(kind == Kind::intro ? boss.intro : boss.outro) +
                          ": not played here (we are not in the boss's area)");
        return;
    }
    f.joined = true;  // build-boss-rally-pd: in the area at the start (a later arrival waits at the door)
    if (playing_ && playing_->boss == b && playing_->kind == kind) {
        return;  // our own game has it running already
    }
    // fix-boss-intro-unmade-0143: no intro asked in its room's dungeon while our game has not made the boss (an
    // event-appear boss: CoopBoss::MayMoveIn, row 361). Only our own door's appear setting makes it, and the intro
    // flow asked alone left our save with the intro played and no boss: Fire Temple room 26's logic deletes its appear
    // asker once HavePlayedEvent.Dm_FireTemple_BossIn is set, and makes Volvagia only from her own appear flag. One
    // chat line says to walk in; the door's event then makes the boss and plays its intro here as a late one (Ours).
    // (Elsewhere, as in a boss rush stage, the intro is played as before.)
    if (const CoopBoss::Room* room = RoomOf(boss);
        kind == Kind::intro && room != nullptr && local.scene == room->scene &&
        !CoopBoss::MayMoveIn(*room, local.boss_made)) {
        if (f.start_at != 0 && !boss.intro_asks[0].empty()) {
            // build-boss-rally-pd (design-boss-rally-0151 part 4, guest 21775): a shared start: our Link is put at
            // its spot inside the room and our game asks the intro setting there (the one ask that makes the boss
            // and plays the movie), not the door entry, which left this game with no movie.
            out.move_to = CoopBoss::ArrivalFor(*room, local.self);
            f.setting_at = std::max<std::uint64_t>(now_us + kSettleAskUs, 1);
            out.log.push_back(std::string(boss.intro) + ": our game has not made the boss: put in the room, " +
                              std::string(boss.intro_asks[0]) + " asked there (player " + std::to_string(f.starter) +
                              " started it)");
            return;
        }
        if (DoorFor(*room) != nullptr) {
            // design-boss-door-entry-0142: no chat line here: the area's move rule takes our Link in through the
            // door's own event (DoorStep); only a door entry that fails says to walk in.
            out.log.push_back(std::string(boss.intro) +
                              ": not played here: our game has not made the boss; door entry instead (player " +
                              std::to_string(f.starter) + " started it)");
            return;
        }
        if (!std::exchange(f.chatted, true)) {
            out.chat.push_back({f.starter, "started the fight with " + std::string(boss.name) +
                                               ": walk in through the boss door"});
        }
        out.log.push_back(std::string(boss.intro) +
                          ": not played here: our game has not made the boss (only our own door's event makes it); "
                          "walk in through the boss door (player " + std::to_string(f.starter) + " started it)");
        return;
    }
    // The death setting only when our game has the boss (our walk saw its body): a save that beat it already
    // (no boss here, its warp there) would get its Complete quest set back by the setting's step (King Dodongo's
    // and Barinade's do not ignore a completed quest), and its death signal would go to no boss (review-guest-warp).
    // Not while our copy still lives (player report #105, a black screen after Gohma's death in the host's game):
    // the setting's flow waits for the boss's own death. Our copy is released this tick (the glue's SetDying runs
    // after this Tick: its own changes made late, its Life step lets it die), so the setting waits up to
    // kCopyWaitUs for our walk to read it dead (WaitForCopy); then the death flow alone, and nothing more. Review
    // boss-0113 must-fix 1: without that, every guest's copy (always alive here) got the flow alone and #88 came
    // back at every boss.
    const std::string_view setting = DeathToAsk(boss, local.scene);
    // build-boss-ganondorf-end-0144 (design-boss-softlocks-0144 1a): a stage death (Ganondorf's, Ganon's) never falls
    // back to its death flow alone, which ends black with no next stage: an owner not known with a live body waits
    // as a copy does (WaitForCopy then asks the setting), otherwise the setting is asked.
    const bool stage = StageDeath(boss, setting);
    const bool copy_alive =
        (stage ? local.boss_ours != true : local.boss_ours == false) && local.boss_alive == true;
    // fix-boss-end-hold-0144: outside its end's own scene (a stage: TwinrovaStage, a rematch) with the boss in our game,
    // the cutscene alone is not asked: it would be taken as played and the boss's own end refused after it, so the
    // stage never ended (rca-twinrova-downed-end-0144). Our boss's own death ask ends it (let through: LetAsk); the
    // death flow alone only if none was taken within kOwnAskWaitUs (WaitForOwnAsk).
    if (kind == Kind::outro && setting == boss.outro && !AskedSetting(b, "Die").empty() &&
        ((local.boss_walked >> b) & 1u) != 0) {
        f.own_wait_since = std::max<std::uint64_t>(now_us, 1);
        out.log.push_back(std::string(boss.outro) + ": player " + std::to_string(f.outro_by) +
                          "'s boss died; our game has the boss here (outside its end's scene): its own death ask "
                          "ends it, the death flow alone only if none is taken within " +
                          std::to_string(kOwnAskWaitUs / 1'000'000) + " s");
        return;
    }
    if (kind == Kind::outro && copy_alive && setting != boss.outro) {
        f.wait_copy_since = now_us;
        out.log.push_back(std::string(setting) + ": player " + std::to_string(f.outro_by) +
                          "'s boss died; our copy still lives: waiting for it to die here before asking it");
        return;
    }
    f.asked_at = now_us;
    out.play = std::string(kind == Kind::intro                         ? boss.intro
                           : (local.boss_ours.has_value() || stage) && !copy_alive ? setting
                                                                        : boss.outro);
    out.log.push_back(*out.play + ": playing it here too (player " +
                      std::to_string(kind == Kind::intro ? f.starter : f.outro_by) + " started it)");
}

// Another's death heard while our copy lived (Join): the boss's own death setting once our walk reads the copy
// dead (it runs the boss's death, the quest step and the warp here, as in the owner's game); the death flow alone
// if it still lives after kCopyWaitUs. Either way one death cutscene: once the flow alone played nothing is asked
// again, and a later ask of the setting by our own game is refused (refuse_deaths; review-boss-0114 risk 3).
void Director::WaitForCopy(std::uint8_t b, const Local& local, std::uint64_t now_us, Actions& out) {
    Fight& f = fights_[b];
    const Boss& boss = kBosses[b];
    if (out.play || f.wait_copy_since == 0) {
        return;
    }
    if (!Here(b, local)) {
        f.wait_copy_since = 0;
        return;
    }
    if (local.boss_alive == false) {
        f.wait_copy_since = 0;
        f.asked_at = now_us;
        out.play = std::string(DeathToAsk(boss, local.scene));
        out.log.push_back(*out.play + ": our copy of the boss died here: asking its own death (player " +
                          std::to_string(f.outro_by) + " started it)");
    } else if (const std::string_view setting = DeathToAsk(boss, local.scene);
               StageDeath(boss, setting) && now_us - f.wait_copy_since >= kCopyWaitUs) {
        // fix-ganondorf-end-black-0144: the flow alone would end black with no next stage: wait longer for our
        // released copy, then the setting anyway (its flow takes the copy's death when it comes).
        if (now_us - f.wait_copy_since < kStageDeathWaitUs) {
            return;
        }
        f.wait_copy_since = 0;
        f.asked_at = now_us;
        out.play = std::string(setting);
        out.log.push_back(*out.play + ": our copy of the boss still lives after " +
                          std::to_string(kStageDeathWaitUs / 1'000'000) + " s: asking its own death anyway (player " +
                          std::to_string(f.outro_by) + " started it); its death flow alone makes no next stage");
    } else if (now_us - f.wait_copy_since >= kCopyWaitUs) {
        f.wait_copy_since = 0;
        f.asked_at = now_us;
        out.play = std::string(boss.outro);
        out.log.push_back(*out.play + ": playing it here too (player " + std::to_string(f.outro_by) +
                          " started it), the death flow alone: our copy of the boss still lives (its own death "
                          "setting would wait for it); one death cutscene here, nothing asked again");
    }
}

void Director::WaitForOwnAsk(std::uint8_t b, const Local& local, std::uint64_t now_us, Actions& out) {
    Fight& f = fights_[b];
    if (f.own_wait_since == 0) {
        return;
    }
    if (f.death_played || (playing_ && playing_->boss == b && playing_->kind == Kind::outro) || !Here(b, local)) {
        f.own_wait_since = 0;  // its own death runs (or ran) here, or we left
        return;
    }
    if (out.play || now_us < f.own_wait_since || now_us - f.own_wait_since < kOwnAskWaitUs) {
        return;
    }
    f.own_wait_since = 0;
    if (std::exchange(f.flow_fallback, true)) {
        return;
    }
    f.asked_at = now_us;
    out.play = std::string(kBosses[b].outro);
    out.log.push_back(*out.play + ": no own death ask of our boss taken within " +
                      std::to_string(kOwnAskWaitUs / 1'000'000) + " s: the death flow alone, once (player " +
                      std::to_string(f.outro_by) + " started it)");
}

void Director::LetAsk(std::uint8_t b, const Local& local, Actions& out) const {
    const Fight& f = fights_[b];
    const bool ours_runs = playing_ && playing_->boss == b;
    const char* key = nullptr;
    if (f.phase == Phase::outro && !f.death_played && !(ours_runs && playing_->kind == Kind::outro)) {
        key = "Die";
    } else if (f.phase == Phase::intro && !f.intro_ran && !ours_runs) {
        key = "Appear";
    }
    if (key == nullptr || !Here(b, local)) {
        return;
    }
    for (std::size_t n = 0;; ++n) {
        const std::string_view s = AskedSetting(b, key, n);
        if (s.empty()) break;
        out.let_ask.emplace_back(s);
    }
}

void Director::Take(const proto::Message& m, const Local& local, std::uint64_t now_us, Actions& out) {
    if (const auto* left = std::get_if<proto::PlayerLeft>(&m)) {
        for (std::size_t b = 0; b < fights_.size(); ++b) {
            Fight& f = fights_[b];
            if (f.phase == Phase::intro && f.starter == left->player_number) {
                f.phase = Phase::fight;
                f.at = now_us;
                out.log.push_back(std::string(kBosses[b].intro) + ": its starter (player " +
                                  std::to_string(left->player_number) +
                                  ") left during it: nobody waits, ours plays to its end");
            }
        }
        return;
    }
    if (const auto* h = std::get_if<proto::BossHeart>(&m)) {
        if (!h->given || h->boss >= kBosses.size()) {
            return;
        }
        Fight& f = fights_[h->boss];
        if (f.phase == Phase::none) f.late = true;  // bsc-scenes-fix-close-0144: its start was never heard here
        if (f.heart == 0) {
            out.log.push_back(std::string(kBosses[h->boss].name) + "'s heart container: player " +
                              std::to_string(h->player_number) + " took it, everyone's maximum life " +
                              std::to_string(h->max_life));
            if (h->player_number != local.self) {
                out.chat.push_back({h->player_number, "got the heart container for everyone"});
                out.refill = true;
            }
        }
        f.heart = std::max(f.heart, h->max_life);
        f.heart_by = h->player_number;
        if (f.phase < Phase::done) {
            f.phase = Phase::done;  // the boss is beaten (a late joiner, or the death not heard)
        }
        return;
    }
    const auto* s = std::get_if<proto::BossScene>(&m);
    if (s == nullptr || s->boss >= kBosses.size() || s->player_number == local.self) {
        return;
    }
    Fight& f = fights_[s->boss];
    const Vec at{s->position[0], s->position[1], s->position[2]};
    switch (s->kind) {
    case proto::BossSceneKind::intro_start:
        if (s->start_in_ms == proto::kBossSceneAskOwner) {
            // The design, C2: a copy's game asks the boss's owner to start it. Our game, the owner, in the area: our
            // own start asked (held at the request, it starts it for the area at a shared time); anyone else waits.
            const Boss& bb = kBosses[s->boss];
            // (Not in the area, or our place not known: the asker starts it itself after kJoinUs. A boss with no room of
            // its own, Ganondorf or Ganon: the whole scene is the fight's.)
            const bool in_area = RoomOf(bb) == nullptr ||
                                 (local.scene && local.position && InArea(bb, s->scene, at, *local.scene, *local.position));
            if (f.phase == Phase::none && local.boss_ours == true && local.scene && local.scene == s->scene && in_area &&
                !out.play) {
                const std::string_view own = AskedSetting(s->boss, "Appear");
                out.play = std::string(!own.empty() ? own : !bb.intro_asks[0].empty() ? bb.intro_asks[0] : bb.intro);
                out.log.push_back(std::string(bb.intro) + ": player " + std::to_string(s->player_number) +
                                  "'s copy asked it first: our game (the owner) asks " + *out.play);
            }
            break;
        }
        if (f.phase == Phase::none) {
            f.phase = Phase::intro;
            f.starter = s->player_number;
            f.scene = s->scene;
            f.starter_at = at;
            f.at = now_us;
            if (s->start_in_ms != 0) {
                // build-boss-rally-pd: a shared start: every game of the area asks it at that time (ScheduleStep).
                const std::uint64_t in_us = std::uint64_t{s->start_in_ms} * 1000;
                f.start_at = now_us + in_us;
                f.join_at = std::max<std::uint64_t>(
                    now_us + in_us - std::min<std::uint64_t>(in_us, std::uint64_t{local.rtt_ms.value_or(0)} * 1000), 1);
                f.join_kind = Kind::intro;
                out.log.push_back(std::string(kBosses[s->boss].intro) + ": player " + std::to_string(s->player_number) +
                                  " starts it in " + std::to_string(s->start_in_ms) + " ms: ours at the same time");
            } else {
                Join(s->boss, Kind::intro, local, now_us, out);
            }
        } else if (f.phase == Phase::intro && s->player_number < f.starter) {
            // Two games took it together: the lower number starts it in every game.
            out.log.push_back(std::string(kBosses[s->boss].intro) + ": player " +
                              std::to_string(s->player_number) + " started it too: theirs leads (lower number)");
            f.starter = s->player_number;
            f.starter_at = at;
        } else if ((f.phase == Phase::fight || f.phase == Phase::outro) && local.scene == s->scene) {
            // A game that did not hear the start (it joined the session late)
            // took the intro while the fight is on here: tell it so.
            Say(out, s->boss, proto::BossSceneKind::intro_end, local);
            out.log.push_back(std::string(kBosses[s->boss].intro) + ": player " +
                              std::to_string(s->player_number) + " started it, but the fight is on: told them");
            // fix-twinrova-join-stage2-0144: and of each stage change of this fight our game is past (it ran it, and
            // the stage before is not alive here: a game whose boss was made again after a wipe tells nothing).
            for (std::size_t st = 0; st < fights_.size() && f.phase == Phase::fight; ++st) {
                const Fight& sf = fights_[st];
                if (StageParent(st) != s->boss || !sf.stage_here || local.boss_made == true ||
                    (sf.phase != Phase::intro && sf.phase != Phase::fight)) {
                    continue;
                }
                Say(out, static_cast<std::uint8_t>(st), proto::BossSceneKind::intro_end, local);
                out.log.push_back(std::string(kBosses[st].intro) + ": we are past it here: told player " +
                                  std::to_string(s->player_number) + " too");
            }
        }
        break;
    case proto::BossSceneKind::intro_end:
        // From the starter; or, to a starter that is us, from a game whose fight is on already: its answer to our
        // start (Take's intro_start above), so only within kJoinUs of our start. build-boss-rally-pd (host 22355): any
        // other player's end never ends the starter's intro.
        if (f.phase == Phase::intro && s->player_number != f.starter && f.starter == local.self &&
            now_us - f.at > kJoinUs) {
            out.log.push_back(std::string(kBosses[s->boss].intro) + ": player " + std::to_string(s->player_number) +
                              "'s intro is over, but we started it: ours plays on (only the starter's end ends it)");
        } else if (f.phase == Phase::intro && (s->player_number == f.starter || f.starter == local.self)) {
            const std::uint64_t began = f.start_at != 0 ? f.start_at : f.at;  // the starter's start, as heard here
            f.phase = Phase::fight;
            f.at = now_us;
            if (playing_ && playing_->boss == s->boss && playing_->kind == Kind::intro) {
                const std::uint64_t ours = playing_->started_at;
                const std::uint64_t apart = ours > began ? ours - began : began - ours;
                if (ours != 0 && apart > kApartUs) {
                    // The design, C3: the two cutscenes are not the same moment: ours plays to its own end.
                    out.log.push_back(std::string(kBosses[s->boss].intro) + ": the starter's intro is over, but the " +
                                      "cutscenes too far apart (" + std::to_string(apart / 1000) + " ms): ours plays on");
                } else {
                    Skip("the starter's intro is over", now_us, out);
                }
            }
        } else if (const int parent = StageParent(s->boss);
                   f.phase == Phase::none && parent >= 0 &&
                   (fights_[parent].phase == Phase::intro || fights_[parent].phase == Phase::fight)) {
            // fix-twinrova-join-stage2-0144: a game of this fight is past this stage change (its answer to our late
            // start): ours asks it once our game has made the stage before (CatchUpStage).
            f.phase = Phase::fight;
            f.late = true;
            f.starter = s->player_number;
            f.scene = s->scene;
            f.starter_at = at;
            f.at = now_us;
            out.log.push_back(std::string(kBosses[s->boss].intro) + ": player " + std::to_string(s->player_number) +
                              " is past it: ours comes when our game has the stage before");
        }
        break;
    case proto::BossSceneKind::outro_start:
        if (f.phase == Phase::none) f.late = true;  // bsc-scenes-fix-close-0144: its start was never heard here
        if (f.phase < Phase::outro) {
            f.phase = Phase::outro;
            f.outro_by = s->player_number;
            if (f.scene.empty()) {
                f.scene = s->scene;
                f.starter_at = at;
            }
            f.at = now_us;
            f.base = Base(local);  // our maximum when the boss died, wherever we are
            if (s->start_in_ms != 0) {
                // build-boss-rally-pd: the death at a shared start too (ScheduleStep joins it then).
                const std::uint64_t in_us = std::uint64_t{s->start_in_ms} * 1000;
                f.start_at = now_us + in_us;
                f.join_at = std::max<std::uint64_t>(
                    now_us + in_us - std::min<std::uint64_t>(in_us, std::uint64_t{local.rtt_ms.value_or(0)} * 1000), 1);
                f.join_kind = Kind::outro;
                out.log.push_back(std::string(kBosses[s->boss].outro) + ": player " + std::to_string(s->player_number) +
                                  " starts it in " + std::to_string(s->start_in_ms) + " ms: ours at the same time");
            } else {
                Join(s->boss, Kind::outro, local, now_us, out);
            }
        }
        break;
    case proto::BossSceneKind::outro_end:
        if (f.phase == Phase::outro && !(playing_ && playing_->boss == s->boss)) {
            f.phase = Phase::done;
        }
        break;
    }
}

// Our game took (or was refused) a boss event.
void Director::Ours(const Request& r, const Local& local, std::uint64_t now_us, Actions& out) {
    const auto of = OfEvent(r.name);
    if (!of) {
        return;
    }
    const auto [b, kind] = *of;
    if (!r.searched) {  // (every row: E2, a mid-fight stage change's start too)
        const std::uint32_t bit = 1u << (b + (kind == Kind::intro ? 0 : 16));
        Fight& hf = fights_[b];
        if (!r.taken && (last_hold_ & bit) != 0 && (hf.held.empty() || hf.held_done) &&
            (kind == Kind::intro ? hf.phase == Phase::none : hf.phase < Phase::outro)) {
            if (kind == Kind::intro && local.boss_ours == false) {
                // The design, C2: our copy asked its boss's start before its owner's game: the owner starts it for
                // the area (asked once; with no start from it within kJoinUs, ours starts it as before).
                if (hf.asked_owner_at == 0) {
                    hf.asked_owner_at = std::max<std::uint64_t>(now_us, 1);
                    hf.asked_owner_name = r.name;
                    Say(out, b, proto::BossSceneKind::intro_start, local, proto::kBossSceneAskOwner);
                    out.log.push_back(std::string(kBosses[b].intro) + ": our copy asked it first (" + r.name +
                                      "): its owner's game is asked to start it for the area");
                    return;
                }
                if (now_us - hf.asked_owner_at < kJoinUs) {
                    return;  // (held: the owner's start comes)
                }
                if (hf.asked_owner_at != 1) {
                    hf.asked_owner_at = 1;  // (said once)
                    out.log.push_back(std::string(kBosses[b].intro) + ": no start from the boss's owner within " +
                                      std::to_string(kJoinUs / 1'000'000) + " s: we start it");
                }
            }
            StartHeld(b, kind, r, local, now_us, out);  // build-boss-rally-pd: our held ask starts it for the area
            return;
        }
        if (!hf.held.empty() && !hf.held_done && hf.held_kind == kind) {
            if (!r.taken) {
                return;  // our held ask (its own logic asks again each frame): asked at the shared start
            }
            hf.held_done = true;
            out.log.push_back(std::string(kind == Kind::intro ? kBosses[b].intro : kBosses[b].outro) + ": held " +
                              std::to_string((now_us - hf.at) / 1000) + " ms, re-asked: taken (" + r.name + ")");
        }
    }
    if (r.searched) {
        const Fight& f = fights_[b];
        const auto* room = RoomOf(kBosses[b]);
        const bool here = room != nullptr && local.scene && *local.scene == room->scene;
        const bool fresh = kind == Kind::intro ? f.phase == Phase::none : f.phase < Phase::outro;
        if (!here || !fresh || !r.taken) {
            return;  // a leftover name: nothing starts or skips because of it
        }
        if (kind == Kind::outro && local.boss_ours != true) {
            // Only the owner's game's death is the boss's: a copy waits for the owner's (its outro_start).
            out.log.push_back(std::string(kBosses[b].outro) + ": the boss died here, but we do not own it: "
                                                              "waiting for its owner's death");
            return;
        }
    }
    const std::string_view flow = kind == Kind::intro ? kBosses[b].intro : kBosses[b].outro;
    // The flow's name starts each line (the proof lines name it); the setting the game asked, when not the flow,
    // ends every line this call adds.
    const std::string label(flow);
    struct Suffix {
        std::vector<std::string>& log;
        std::size_t first;
        std::string text;
        ~Suffix() {
            for (std::size_t i = first; i < log.size() && !text.empty(); ++i) {
                log[i] += text;
            }
        }
    } suffix{out.log, out.log.size(), r.name == flow ? std::string() : " (asked as " + r.name + ")"};
    Fight& f = fights_[b];
    if (!r.taken) {
        if (kind == Kind::outro && f.death_played) {
            if (!std::exchange(f.refused_said, true)) {  // (its logic asks every frame: said once per fight)
                out.log.push_back(label + ": our game asked it again, not taken (refused at the request once its "
                                          "event is over): its death cutscene played here already (one per game)");
            }
            return;
        }
        if (kind == Kind::intro && f.intro_refused) {  // (its room may ask every frame: said once per fight)
            if (!std::exchange(f.intro_refused_said, true)) {
                out.log.push_back(label + ": our game asked it again " +
                                  std::to_string((now_us - std::min(now_us, played_at_[b][0])) / 1'000'000) +
                                  " s after it ended here, not taken (refused at the request): one intro per fight");
            }
            return;
        }
        if (++f.not_taken <= 2) {  // fix-boss-end-hold-0144: a held ask is refused every frame
            out.log.push_back(label + ": our game did not take it");
        }
        if (kind == Kind::intro && b >= kHeldRows && f.asked_at != 0 && now_us - f.asked_at <= kJoinUs) {
            // E2: our own ask of a stage change (at the shared start, or asked again) was refused (another event
            // of ours may hold the manager for a moment): asked again, for kStageAskForUs at most: the next stage
            // hangs on it.
            if (f.stage_refused_since == 0) {
                f.stage_refused_since = now_us;
            }
            if (now_us - f.stage_refused_since < kStageAskForUs) {
                f.asked_at = now_us;
                out.play = r.name;
                if (f.stage_asks++ % 20 == 0) {
                    out.log.push_back(label + ": asking it again (" + std::to_string(f.stage_asks) +
                                      "x, for 10 s at most): the next stage hangs on it");
                }
            }
            return;
        }
        if (kind == Kind::outro && StageDeath(kBosses[b], r.name) && f.asked_at != 0 && now_us - f.asked_at <= kJoinUs) {
            // fix-ganondorf-end-black-0144: a stage death's flow alone ends black with no next stage: its setting is
            // asked again (a few times: another event of ours may hold the manager for a moment), never the flow.
            if (f.stage_refused_since == 0) {
                f.stage_refused_since = now_us;
            }
            if (now_us - f.stage_refused_since < kStageAskForUs) {
                f.asked_at = now_us;
                out.play = r.name;
                if (f.stage_asks++ % 20 == 0) {
                    out.log.push_back(label + ": asking it again (" + std::to_string(f.stage_asks) +
                                      "x, for 10 s at most): its death flow alone makes no next stage");
                }
            } else if (f.stage_asks != 0) {
                f.stage_asks = 0;
                out.log.push_back(label + ": still not taken after 10 s: nothing more asked");
            }
            return;
        }
        if (kind == Kind::outro && r.name != flow && f.asked_at != 0 && now_us - f.asked_at <= kJoinUs &&
            !std::exchange(f.flow_fallback, true)) {
            // Our ask of the boss's own death setting was refused: the death flow alone, once (the cutscene
            // still plays; the quest step and the warp then wait until our Link is out of the dungeon).
            // fix-boss-end-hold-0144: once a fight (a flag, not asked_at: a held ask is refused every frame and the
            // renewed asked_at kept this asking the cutscene again for 90 s).
            f.asked_at = now_us;
            out.play = std::string(flow);
            out.log.push_back(label + ": asking the death flow alone instead (no quest step, no warp here)");
        }
        return;
    }
    const bool asked = f.asked_at != 0 && now_us - f.asked_at <= kJoinUs;
    f.asked_at = 0;
    if (kind == Kind::outro) {
        f.wait_copy_since = 0;  // our game runs the death now (asked, or its own logic's): nothing more to ask
        f.death_played = true;  // one death cutscene here: a later ask is refused (refuse_deaths)
    }
    playing_ = Playing{b, kind};
    playing_->own_setting = r.name != flow;
    playing_->started_at = now_us;
    if (const std::uint64_t played = played_at_[b][kind == Kind::intro ? 0 : 1];
        played != 0 && now_us >= played && now_us - played <= kReplayUs && !r.searched) {
        // The design, C4: our game played it moments ago (an owner change, a reload): skipped, nobody else told.
        Skip(("played here " + std::to_string((now_us - played) / 1'000'000) + " s ago").c_str(), now_us, out);
        return;
    }
    if (kind == Kind::intro) {
        if (f.phase == Phase::none || f.phase == Phase::done) {
            f = Fight{};
            f.phase = Phase::intro;
            f.starter = local.self;
            f.scene = local.scene.value_or(std::string());
            f.starter_at = local.position;
            f.at = now_us;
            Say(out, b, proto::BossSceneKind::intro_start, local);
            out.log.push_back(label + ": our game started it: the others in the area play it too");
            ForgetStages(b, false);  // a new fight: none of its stages is past
        } else if (f.phase == Phase::intro) {
            out.log.push_back(label + (asked ? ": playing with player " : ": ours started with player ") +
                              std::to_string(f.starter) + "'s");
        } else {
            Skip("the fight is on already (we came in late)", now_us, out);
            ForgetStages(b, true);
        }
        fights_[b].stage_here = true;  // (a stage change row: our game runs it)
        return;
    }
    if (f.phase == Phase::none) f.late = true;  // bsc-scenes-fix-close-0144: its start was never heard here
    if (f.phase < Phase::outro) {
        f.phase = Phase::outro;
        f.outro_by = local.self;
        if (f.scene.empty()) {
            f.scene = local.scene.value_or(std::string());
            f.starter_at = local.position;
        }
        f.at = now_us;
        f.base = Base(local);
        Say(out, b, proto::BossSceneKind::outro_start, local);
        out.log.push_back(label + ": our game started the death: the others in the area play it too");
    } else {
        out.log.push_back(label + (asked ? ": playing with player " : ": ours started with player ") +
                          std::to_string(f.outro_by) + "'s");
    }
}

std::uint16_t Director::LeadMs(const Local& local) const {
    // design-boss-rally-0151 part 4: the slowest member's message must land before the start. Our round trip to the
    // server stands for theirs (the relay's legs); unknown: the most.
    const std::uint32_t rtt = local.rtt_ms.value_or(kLeadMaxMs);
    return static_cast<std::uint16_t>(std::min(rtt + kLeadMs, kLeadMaxMs));
}

std::uint32_t Director::Holds(const Local& local) const {
    if (!holds_on_ || !local.others || !local.scene) {
        return 0;  // Solo, or after a held ask failed: today's rules
    }
    std::uint32_t hold = 0;
    for (std::uint8_t b = 0; b < kBossCount; ++b) {
        const Fight& f = fights_[b];
        const Boss& boss = kBosses[b];
        const CoopBoss::Room* room = RoomOf(boss);
        if (!f.held.empty() && !f.held_done && last_now_ < f.start_at) {
            hold |= 1u << (b + (f.held_kind == Kind::intro ? 0 : 16));  // our held ask, until its time
            continue;
        }
        if (b >= kHeldRows) {
            // E2: a mid-fight stage change (Twinrova's merge, Ganon's sword moment, Zelda's bind) not known here
            // yet: our game's ask of it starts it for the area at a shared time (its setting is only asked in its
            // fight, so no scene test). It has no death of its own.
            if (f.phase == Phase::none) {
                hold |= 1u << b;
            }
            continue;
        }
        // A fresh intro (no fight of it known) in its room's scene, or Ganondorf's / Ganon's anywhere (no room: their
        // intro is only asked in their own scene). Not Gohma's: her intro is never asked by name (her own Appear is
        // the fight's start: docs/dungeons-boss.md "Boss cutscenes"), the others start from the seen start.
        if (b != 0 && f.phase == Phase::none && (room == nullptr || *local.scene == room->scene)) {
            hold |= 1u << b;
        }
        // The death, only in the owner's game (a copy's waits for the owner's start anyway), in a room boss's scene
        // (Ganondorf's and Ganon's are stage deaths: asked again at once, never held).
        if (room != nullptr && *local.scene == room->scene && local.boss_ours == true && f.phase < Phase::outro &&
            !f.death_played) {
            hold |= 1u << (b + 16);
        }
    }
    return hold;
}

void Director::StartHeld(std::uint8_t b, Kind kind, const Request& r, const Local& local, std::uint64_t now_us,
                         Actions& out) {
    Fight& f = fights_[b];
    const std::uint16_t lead = LeadMs(local);
    if (kind == Kind::intro) {
        f = Fight{};
        f.phase = Phase::intro;
        f.starter = local.self;
        f.scene = local.scene.value_or(std::string());
        f.starter_at = local.position;
        ForgetStages(b, false);  // a new fight: none of its stages is past
    } else {
        if (f.phase == Phase::none) f.late = true;  // (its start was never heard here)
        f.phase = Phase::outro;
        f.outro_by = local.self;
        if (f.scene.empty()) {
            f.scene = local.scene.value_or(std::string());
            f.starter_at = local.position;
        }
        f.base = Base(local);
    }
    f.at = now_us;
    f.start_at = now_us + std::uint64_t{lead} * 1000;
    f.held = r.name;
    f.held_kind = kind;
    f.held_done = false;
    f.joined = true;
    // The boss's own ask (its Appear / Die, CoopBossWatch::kAskScenes) is asked again by its own logic once let
    // through: by name only if that did not come (its starter is the boss); any other (a door's or room's setting,
    // a flow) by name at the start.
    const bool own = IsAsked(b, kind == Kind::intro ? "Appear" : "Die", r.name);
    f.reask_at = f.start_at + (own ? kReaskUs : 0);
    Say(out, b, kind == Kind::intro ? proto::BossSceneKind::intro_start : proto::BossSceneKind::outro_start, local,
        lead);
    const std::string_view flow = kind == Kind::intro ? kBosses[b].intro : kBosses[b].outro;
    out.log.push_back(std::string(flow) + ": our game asked it (" + r.name + "): held, every game of the area " +
                      "starts it in " + std::to_string(lead) + " ms (we start it)");
}

void Director::ScheduleStep(std::uint8_t b, const Local& local, std::uint64_t now_us, Actions& out) {
    Fight& f = fights_[b];
    const Boss& boss = kBosses[b];
    if (f.join_at != 0 && now_us >= f.join_at) {
        f.join_at = 0;
        if (f.phase == (f.join_kind == Kind::intro ? Phase::intro : Phase::outro)) {
            Join(b, f.join_kind, local, now_us, out);
        }
    }
    if (!f.held.empty() && !f.held_done) {
        const std::string_view flow = f.held_kind == Kind::intro ? boss.intro : boss.outro;
        if (f.reask_at != 0 && now_us >= f.reask_at && !out.play) {
            f.reask_at = 0;
            f.asked_at = now_us;
            out.play = f.held;
            out.log.push_back(std::string(flow) + ": the shared start: asking our held " + f.held + " (held " +
                              std::to_string((now_us - f.at) / 1000) + " ms)");
        } else if (const bool keep = f.held_kind == Kind::outro || b >= kHeldRows;
                   f.reask_at == 0 && !(keep && out.play) &&
                   now_us - f.start_at >= (keep ? kOutroAgainUs : kJoinUs + kReaskUs)) {
            // (keep: only on a tick with no other ask, so the re-ask below is never skipped)
            // Design N5 fallback: the held ask did not come back: nothing is held any more this session.
            f.held_done = true;
            holds_on_ = false;
            out.log.push_back(std::string(flow) + (f.held_kind == Kind::outro ? ": death" : b >= kHeldRows ? ": stage change" : ": intro") + " held " +
                              std::to_string((now_us - f.at) / 1000) +
                              " ms, re-asked: not taken: no more holds this session (each game starts on hearing)");
            // Review rule R4: a held death is never dropped (the boss's clear, its heart and its warp hang on it):
            // asked again at once, now that nothing is held. E2: nor a held stage change (the next stage hangs on it).
            if (keep) {
                f.asked_at = now_us;
                out.play = f.held;
                out.log.push_back(std::string(flow) +
                                  (f.held_kind == Kind::outro ? ": our held death" : ": our held stage change") +
                                  " asked again now (" + f.held + ")");
            }
            if (!keep && f.phase == Phase::intro && f.starter == local.self &&
                !(playing_ && playing_->boss == b)) {
                f.phase = Phase::fight;
                f.at = now_us;
                Say(out, b, proto::BossSceneKind::intro_end, local);
            }
        }
    }
    const CoopBoss::Room* asked_room = RoomOf(boss);
    if ((b >= kHeldRows || asked_room != nullptr) && f.asked_owner_at > 1 && now_us - f.asked_owner_at >= kJoinUs &&
        !out.play) {
        // E2: our copy asked the owner to start a stage change and no start came within kJoinUs (the owner was busy,
        // or its game had moved on): the stage's own logic may ask it only once, so our game starts it now. A room
        // boss's intro too (its room's or door's setting may be asked once; its owner may be out of the area: Take),
        // while our Link is still in the area.
        f.asked_owner_at = 1;  // (said once)
        const bool here = asked_room == nullptr ||
                          (local.scene && local.position &&
                           InArea(boss, asked_room->scene, std::nullopt, *local.scene, *local.position));
        if (f.phase == Phase::none && here) {
            const Request again{f.asked_owner_name, false, false};
            out.log.push_back(std::string(boss.intro) + ": no start from the boss's owner within " +
                              std::to_string(kJoinUs / 1'000'000) + " s: we start it (" + again.name + ")");
            if (Holds(local) & (1u << b)) {
                StartHeld(b, Kind::intro, again, local, now_us, out);
            } else {
                f.asked_at = now_us;
                out.play = again.name;
            }
        }
    }
    if (f.setting_at != 0 && now_us >= f.setting_at && !out.play) {
        f.setting_at = 0;
        if (f.phase == Phase::intro && !(playing_ && playing_->boss == b)) {
            f.asked_at = now_us;
            out.play = std::string(boss.intro_asks[0]);
            out.log.push_back(std::string(boss.intro) + ": in the room: asking " + *out.play +
                              " (it makes the boss and plays the intro here)");
        }
    }
    // A late arrival: in the area after the shared start, during the intro: it waits at the boss door (one line)
    // and comes in by the fight's rules once the starter's intro is over.
    const CoopBoss::Room* room = RoomOf(boss);
    if (f.phase == Phase::intro && f.start_at != 0 && now_us >= f.start_at && !f.joined && f.join_at == 0 &&
        f.starter != local.self && room != nullptr && Here(b, local) && !std::exchange(f.late_said, true)) {
        out.chat.push_back({0, "The intro of " + std::string(boss.name) + " is playing: wait at the boss door"});
        out.log.push_back(std::string(boss.intro) + ": we came in after its start: held at the boss door until the " +
                          "starter's intro is over");
        const CoopLiveEvents::BossDoor* door = CoopBossDoor::RowFor(room->index);
        if (door != nullptr && local.position && !out.move_to &&
            !InRoom(boss, f.scene, f.starter_at, *local.scene, *local.position)) {
            out.move_to = CoopBossDoor::StandFor(*door, local.self);
        }
    }
}

void Director::DoorStep(std::uint8_t b, const Local& local, const std::vector<Request>& ours, std::uint64_t now_us,
                        Actions& out) {
    Fight& f = fights_[b];
    if (!f.door.Started() || f.door.Over()) {
        return;
    }
    const CoopBoss::Room* room = RoomOf(kBosses[b]);
    const CoopLiveEvents::BossDoor* door = room != nullptr ? CoopBossDoor::RowFor(room->index) : nullptr;
    if (door == nullptr) {
        return;  // (not started for such a room)
    }
    const std::string_view event = CoopBossDoor::EventOf(*door);
    CoopBossDoor::Entry::In in;
    in.now_us = now_us;
    in.free = !local.event;
    in.here = local.scene == room->scene && Here(b, local);
    in.made = local.boss_made;
    in.door_found = local.boss_door;
    in.unlocked = local.boss_door_open;
    for (const Request& r : ours) {
        if (!r.searched && r.name == event) {
            in.answer = in.answer.value_or(false) || r.taken;  // our ask, or his own walk through the door
        }
    }
    const CoopBossDoor::Entry::Out d = f.door.Step(in);
    if (d.ask) {
        out.door_ask = std::string(event);
    }
    if (d.outcome) {
        out.door_log.push_back(std::string(room->scene) + " asked " + std::string(event) + " starter " +
                               door_starter_ + " -> " + CoopBossDoor::OutcomeName(*d.outcome) + " (asks " +
                               std::to_string(f.door.Asks()) + " of " + std::to_string(CoopBossDoor::kAsks) + ")");
    }
    if (d.fallback && !std::exchange(f.door_said, true)) {
        out.chat.push_back({f.starter, "started the fight with " + std::string(kBosses[b].name) +
                                           ": walk in through the boss door"});
    }
}

Actions Director::Tick(const Local& local, const std::vector<Request>& ours, std::uint64_t now_us) {
    Actions out;
    now_us = std::max(now_us, last_now_);
    last_now_ = now_us;
    std::vector<proto::Message> in;
    {
        std::lock_guard lock(inbox_mutex_);
        in.swap(inbox_);
    }
    for (const auto& m : in) {
        Take(m, local, now_us, out);
    }
    for (const auto& r : ours) {
        Ours(r, local, now_us, out);
    }

    // Our boss event ended. Only once it was seen running: the door's own event can end on the very
    // tick our game takes the intro, before the intro runs.
    const bool fell = event_ && !local.event;
    event_ = local.event;
    if (fell && playing_ && playing_->seen) {
        const std::uint8_t b = playing_->boss;
        Fight& f = fights_[b];
        played_at_[b][playing_->kind == Kind::intro ? 0 : 1] = now_us;  // C4
        if (playing_->kind == Kind::intro) {
            f.intro_over = true;  // fix-phantom-intro-replay-0152
            f.unmade_since = 0;
            if (f.phase == Phase::intro && f.starter == local.self) {
                f.phase = Phase::fight;
                f.at = now_us;
                Say(out, b, proto::BossSceneKind::intro_end, local);
                out.log.push_back(std::string(kBosses[b].intro) + ": ours is over: the others' end too");
            } else if (f.phase == Phase::intro) {
                out.log.push_back(std::string(kBosses[b].intro) + ": ours is over, player " +
                                  std::to_string(f.starter) + "'s still runs: the boss starts with theirs");
            }
        } else {
            // bsc-scenes-ledger: every game whose own death event ended says so (the starter's end, as before, and
            // each follower's), so the server's ledger knows which games played the death. A follower's end reaches
            // the others after the starter's outro_start: it only ends an outro that game is not playing (Take).
            Say(out, b, proto::BossSceneKind::outro_end, local);
            f.phase = Phase::done;
        }
        playing_.reset();
    }
    if (playing_ && local.event) {
        playing_->seen = true;
        // bsc-scenes-ledger: our game ran this boss's intro / death (the watch's end line says so).
        Fight& pf = fights_[playing_->boss];
        (playing_->kind == Kind::intro ? pf.intro_ran : pf.outro_ran) = true;
    }

    for (std::size_t i = 0; i < fights_.size(); ++i) {
        Fight& f = fights_[i];
        const auto b = static_cast<std::uint8_t>(i);
        WaitForCopy(b, local, now_us, out);
        WaitForOwnAsk(b, local, now_us, out);
        LetAsk(b, local, out);
        CatchUpStage(b, local, now_us, out);
        // Nobody waits for an end that never came (a lost message, a stuck game).
        if (f.phase == Phase::intro && f.starter != local.self && now_us - f.at >= kIntroMaxUs) {
            f.phase = Phase::fight;
            f.at = now_us;
            out.log.push_back(std::string(kBosses[b].intro) + ": no end heard from its starter: the fight is on");
        }
        // Moved in (the boss pull's move), so nobody in the area is shut out by the door: during the
        // intro every joiner is put at its own spot of the room's start (the room's circle takes in the
        // way to the door, so "in the room" alone does not say past it); during the fight one who
        // stands in the area outside the room.
        const CoopBoss::Room* room = RoomOf(kBosses[b]);
        ScheduleStep(b, local, now_us, out);  // build-boss-rally-pd
        DoorStep(b, local, ours, now_us, out);
        // A1: in the room, then out of its circle but not out of its door (a corner of Morpha's square): still in.
        const bool in_room = room != nullptr && local.scene == room->scene && local.position &&
                             InRoom(kBosses[b], f.scene, f.starter_at, *local.scene, *local.position);
        if (in_room) {
            f.was_in = true;
        } else if (f.was_in && local.scene && local.position &&
                   (room == nullptr || *local.scene != room->scene || !CoopBoss::StillInside(*room, *local.position))) {
            // Judged only on a frame with a scene and a position (as Sync::Step): a frame without them (a load, a
            // menu) keeps was_in, so it never alone makes a corner a reason to move.
            f.was_in = false;
        }
        if (room != nullptr && local.scene == room->scene && Here(b, local)) {
            const Vec to = CoopBoss::ArrivalFor(*room, local.self);
            const float dx = local.position->x - to.x, dy = local.position->y - to.y, dz = local.position->z - to.z;
            const bool move = f.phase == Phase::intro
                                  ? f.starter != local.self && dx * dx + dy * dy + dz * dz > kNearStart * kNearStart
                                  : f.phase == Phase::fight && !in_room && !f.was_in;
            const bool may_try = f.moves < kMoveTries && (f.moves == 0 || now_us - f.moved_at >= kMoveEveryUs) &&
                                 !out.move_to;
            // build-boss-rally-pd: a shared-start intro moves only its joiners whose game has the boss (Join puts the
            // others in the room with the intro setting; a late arrival waits at the door: ScheduleStep).
            const bool scheduled = f.phase == Phase::intro && f.start_at != 0 &&
                                   (!f.joined || !CoopBoss::MayMoveIn(*room, local.boss_made));
            if (scheduled) {
            } else if (!move && f.moves > 0 && f.move_rounds < kMoveRounds &&
                (f.phase == Phase::intro || f.phase == Phase::fight)) {
                // fix-boss-entry-giveup-0143: read where the move puts us after it (at our spot in the intro, in the
                // room in the fight): it worked, so a later step out (a knock-back past the door) gets its own tries.
                f.moves = 0;
                ++f.move_rounds;
                out.log.push_back(std::string(kBosses[b].name) +
                                  ": in the room after our move: move tries start over (" +
                                  std::to_string(f.move_rounds) + " of " + std::to_string(kMoveRounds) + ")");
            } else if (may_try && move && !CoopBoss::MayMoveIn(*room, local.boss_made)) {
                // Row 361 (meeshmouse, 3 players: no Barinade for player 3): the move put a Link past the door,
                // whose event is the only thing that makes an event-appear boss in that game. Walked in through the
                // door, the game makes the boss and asks its intro, skipped as a late one (Ours).
                // design-boss-door-entry-0142: in a door-entry room our Link is stood at the door and the door's
                // own event is asked (DoorStep), once per fight; it failing falls back to the line below.
                const CoopLiveEvents::BossDoor* door = DoorFor(*room);
                // fix-boss-sync-entry-0151: the door entry is for a Link still OUTSIDE the boss door. One on the
                // room's side of it (in the room, was in, or past the door's plane: CoopBoss::StillInside) came in
                // through the door himself, and his own game makes the boss (Jabu-Jabu's door event, the other rooms'
                // asker inside); standing him back outside the door undid his entry (Twinrova: shut out, a softlock)
                // and asking the door's appear a second time broke the fight (Barinade: camera, a second appear).
                const bool past_door = in_room || f.was_in || CoopBoss::StillInside(*room, *local.position);
                if (past_door) {
                    if (!std::exchange(f.past_door_said, true)) {
                        out.log.push_back(std::string(kBosses[b].name) +
                                          ": our game has not made the boss yet, but our Link is past its door: no "
                                          "door entry, no move (our own game's event in the room makes it)");
                    }
                } else if (door != nullptr && !f.door.Started() && !local.event) {
                    out.move_to = f.door.Start(*door, local.self, now_us).stand;
                    if (const std::string_view guess = CoopBossDoor::GuessOf(room->index); !guess.empty()) {
                        out.door_log.push_back("guess: " + std::string(guess));
                    }
                    out.door_log.push_back(std::string(room->scene) + ": our game has not made " +
                                           std::string(kBosses[b].name) + ": our Link stood at the boss door, its " +
                                           std::string(CoopBossDoor::EventOf(*door)) + " to be asked");
                } else if ((door == nullptr || f.door.Over()) && !std::exchange(f.unmade_said, true)) {
                    out.log.push_back(std::string(kBosses[b].name) +
                                      ": not moving in to the room's start: our game has not made the boss (it "
                                      "comes only with our own event at the door); walk in through it");
                }
            } else if (may_try && move) {
                ++f.moves;
                f.moved_at = now_us;
                out.move_to = to;
                out.log.push_back(std::string(kBosses[b].name) + ": moving in to the room's start (try " +
                                  std::to_string(f.moves) + ")");
            }
        }
        // The one heart container, in its beaten boss's area.
        const bool beaten_here = (f.phase == Phase::outro || f.phase == Phase::done) && Here(b, local);
        if (beaten_here && f.base == 0 && f.heart == 0 && max_life_) {
            f.base = *max_life_;  // the death was not heard (our maximum was unread then): from now
        }
        if (beaten_here && (f.base != 0 || f.heart != 0) && !out.max_life_cap) {
            // The flag watcher puts back, unsent, any rise of our own past this (a second pickup of
            // the container: the max rule would give it to everyone): one container on our maximum when
            // the boss died, or the server's answer once known, never below that maximum of ours.
            out.max_life_cap = f.heart != 0 ? std::max(f.heart, f.base) : f.base + kContainer;
        }
        if (beaten_here && local.max_life && max_life_ && *local.max_life > *max_life_ && !f.claimed &&
            local.max_life_from_others) {
            // Another game's container raised it (the shared MaxLife flag): not our pickup. Every game claimed then,
            // and the first claim to reach the server (not the player who took it) was named (2026-11-20).
            f.claimed = true;
            out.log.push_back(std::string(kBosses[b].name) + "'s heart container: our maximum " +
                              std::to_string(*local.max_life) + " came from another player's pickup: no claim");
        }
        if (beaten_here && local.max_life && max_life_ && *local.max_life > *max_life_ && !f.claimed) {
            f.claimed = true;
            if (*local.max_life > proto::kMaxBossHeartLife) {
                out.log.push_back(std::string(kBosses[b].name) + "'s heart container: our maximum " +
                                  std::to_string(*local.max_life) + " is past what a claim carries: none sent");
            } else {
                out.claims.push_back(proto::BossHeart{0, b, false, *local.max_life});
                out.log.push_back(std::string(kBosses[b].name) + "'s heart container: our pickup (maximum " +
                                  std::to_string(*local.max_life) + "): asking the server");
            }
        }
        // The server's answer: everyone's maximum is at least the winner's.
        if (f.heart != 0 && local.max_life && *local.max_life < f.heart && !out.set_max_life) {
            out.set_max_life = f.heart;
        }
    }
    if (local.max_life) {
        max_life_ = out.set_max_life.value_or(*local.max_life);  // what our game has once the write is done
    }

    // Skipping: the game's own skip, a few times until the event is gone.
    if (playing_ && playing_->skip && local.event && now_us - playing_->skip_since <= kSkipForUs &&
        (playing_->skip_at == 0 || now_us - playing_->skip_at >= kSkipEveryUs)) {
        playing_->skip_at = now_us;
        out.skip = true;
    }
    // One death cutscene per game (review-boss-0114 risk 3): while we are in its area and no event runs, a played
    // death is refused. (While its event runs the game's boss logic asks it again every frame and the manager
    // refuses those itself, as it always has: hs-gohma-death 20261115-191432 B, about 50 asks.)
    for (std::size_t i = 0; i < fights_.size(); ++i) {
        if (!local.event && fights_[i].death_played && Here(static_cast<std::uint8_t>(i), local)) {
            out.refuse_deaths |= 1u << i;
        }
    }
    // fix-phantom-intro-replay-0152: one intro per fight too. The Forest Temple's room asked Phantom Ganon's appear
    // setting again and again in his fight; taken, it replayed his intro over it (Skip never skips a boss's own
    // setting: skipping it left the player held, report #30), and the watch took that long event for his death.
    for (std::size_t i = 0; i < fights_.size(); ++i) {
        Fight& f = fights_[i];
        f.intro_refused = false;
        if (!f.intro_over) {
            continue;
        }
        // (Only in his area, with a body of his in our game: a Link who walked out needs the room's ask to make him.)
        const CoopBoss::Room* room = RoomOf(kBosses[i]);
        if (room != nullptr && local.scene == room->scene && local.boss_made == true && !local.boss_gone &&
            Here(static_cast<std::uint8_t>(i), local)) {
            f.unmade_since = 0;
            if (!local.event && !playing_ && (f.phase == Phase::intro || f.phase == Phase::fight)) {
                f.intro_refused = true;
                out.refuse_deaths |= 1u << (i + 16);
            }
        } else if (f.unmade_since == 0) {
            f.unmade_since = std::max<std::uint64_t>(now_us, 1);
        } else if (now_us - f.unmade_since >= kIntroUnmadeUs) {
            f.intro_over = false;
        }
    }
    MergeStep(local, now_us, out);  // fix-twinrova-merge-0144
    out.hold = Holds(local);  // build-boss-rally-pd
    last_hold_ = out.hold;
    return out;
}

bool Director::DeathMayRun(std::uint8_t boss) const {
    return DeathHold(boss) != nullptr;
}

const char* Director::DeathHold(std::uint8_t boss) const {
    if (boss >= fights_.size()) {
        return nullptr;
    }
    if (event_) {
        return "an event in our game at the boss director's last tick";
    }
    if (playing_ && playing_->boss == boss && playing_->kind == Kind::outro) {
        return "the boss director plays its death";
    }
    const Fight& f = fights_[boss];
    // fix-volvagia-death: a death held for its shared start is not asked yet. The beaten set given in that wait marks
    // the death event as played, so every game dropped its ask of it at the shared time. Both waits end by themselves
    // (ScheduleStep: the held ask taken, or asked again and given up; the join at its time).
    if ((!f.held.empty() && !f.held_done && f.held_kind == Kind::outro) ||
        (f.join_at != 0 && f.join_kind == Kind::outro)) {
        return "the wait for its death's shared start";
    }
    if (f.wait_copy_since != 0) {
        return "the wait for our copy of it to read dead";
    }
    if (f.asked_at != 0 && last_now_ - f.asked_at <= kJoinUs) {
        return "our game's ask of its death";
    }
    std::lock_guard lock(inbox_mutex_);
    const bool start = std::any_of(inbox_.begin(), inbox_.end(), [&](const proto::Message& m) {
        const auto* s = std::get_if<proto::BossScene>(&m);
        return s != nullptr && s->boss == boss && s->kind == proto::BossSceneKind::outro_start;
    });
    return start ? "an outro_start of it not yet taken by the boss director" : nullptr;
}

std::atomic<std::uint32_t>& RefusedDeaths() {
    static std::atomic<std::uint32_t> mask{0};
    return mask;
}

std::string_view StarterBody(std::string_view setting) {
    if (setting == "InsideGanonCastle_Dungeon_Boss_GetMasterSword") {
        return "Enemy_DungeonBoss_Ganon";
    }
    if (setting == "InsideGanonCastle_Dungeon_BossDie_2" || setting == "InsideGanonCastle_Dungeon_BossBind0") {
        return "Enemy_DungeonBoss_Ganon_SecondHalfBattle";
    }
    return {};
}

std::atomic<std::uint32_t>& HeldAsks() {
    static std::atomic<std::uint32_t> mask{0};
    return mask;
}

std::optional<std::string> AskLines::Line(std::string_view name, bool taken, bool by_us) {
    const auto it = refused_.find(name);
    if (taken) {
        if (it != refused_.end()) {
            refused_.erase(it);
        }
    } else if (it != refused_.end() && it->second == by_us) {
        return std::nullopt;
    } else {
        refused_.insert_or_assign(std::string(name), by_us);
    }
    return "the game asked the event '" + std::string(name) + "' " +
           (taken ? "(taken)" : by_us ? "(not taken): refused by co-op" : "(not taken)");
}

bool RefuseAsk(std::string_view name) {
    const std::uint32_t mask = RefusedDeaths().load(std::memory_order_acquire);
    const std::uint32_t held = HeldAsks().load(std::memory_order_acquire);
    if (mask == 0 && held == 0) {
        return false;
    }
    const auto of = OfEvent(name);
    if (!of) {
        return false;
    }
    if ((mask >> (of->first + (of->second == Kind::intro ? 16 : 0)) & 1u) != 0) {
        return true;
    }
    // build-boss-rally-pd: held for the area's shared start (the Director notes the refusal and starts it).
    return (held >> (of->first + (of->second == Kind::intro ? 0 : 16)) & 1u) != 0;
}

} // namespace CoopBossScenes
