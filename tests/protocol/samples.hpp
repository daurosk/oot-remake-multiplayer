#pragma once

// One filled-in example of every message, shared by the protocol tests.

#include <vector>

#include "coop/protocol/messages.hpp"
#include "coop/protocol/join_password.hpp"

namespace coop::protocol::test {

inline PlayerSample full_sample() {
  PlayerSample s;
  s.player_number = 2;
  s.time = {1'234'567'890'123ull, 42};
  s.position = Vec3{1.5f, -2.25f, 300.0f};
  s.velocity = Vec3{0.0f, -9.8f, 0.125f};
  s.rotation = Quat{0.0f, 0.70710677f, 0.0f, 0.70710677f};
  s.scene = "spot00";
  s.age = Age::adult;
  s.animation = Animation{"link_run", 12.5f, 1.0f};
  return s;
}

inline std::vector<FlagEntry> flag_entries() {
  return {
      {0x248bfa47u, 0, FlagKind::boolean, 1},
      {0x248bfa47u, 3, FlagKind::boolean, 0},  // same flag, another element
      {0x12345678u, 0, FlagKind::int32, 0xFFFFFFFFu},  // -1
      {0x9abcdef0u, 0, FlagKind::float32, 0x3FC00000u},  // 1.5
      {0x0badf00du, 7, FlagKind::uint32, 0xDEADBEEFu},
      {FlagKey::key64_flag(0x0123456789abcdefull), FlagKind::boolean, 1},  // a chest
      {FlagKey::key64_flag(0x0123456789abcdefull, 0x55u), FlagKind::boolean, 0},  // other table
      {FlagKey::key64_flag(0x248bfa47u), FlagKind::boolean, 1},  // not the named 0x248bfa47
  };
}

// A request, an accept and a refuse, as a client sends them.
inline std::vector<JoinPartner> join_messages() {
  JoinPartner ask{0, 2, 7, JoinKind::request, std::nullopt};
  JoinPartner yes{0, 1, 7, JoinKind::accept,
                  JoinTarget{"spot00", {10.0f, 0.5f, -3.0f}, {0.0f, 1.0f, 0.0f, 0.0f}}};
  JoinPartner no{0, 3, 8, JoinKind::refuse, std::nullopt, JoinRefuseReason::cannot_warp};
  return {ask, yes, no};
}

inline PlayerEquip equip_message() {
  PlayerEquip m;
  m.equipment.weapon = "Weapon_Sword_Kokiri";
  m.equipment.shield = "Weapon_Shield_Deku";
  m.equipment.armor = "";  // nothing in that slot
  m.equipment.head = "Armor_Child_Mask_Keaton";
  m.equipment.drawn = 0x05;
  m.equipment.held = "Weapon_Range_SlingShot";
  m.equipment.weapon_slot = "Weapon_Sword_Kokiri";
  m.equipment.sub_weapon = "";
  m.equipment.tool = "Weapon_Boomerang";
  m.equipment.color = 0x12AB7F;
  return m;
}

inline ObjectState full_object_state() {
  ObjectState s;
  s.time = {123456789, 42};
  s.position = Vec3{1.5f, -2.0f, 3.25f};
  s.velocity = Vec3{0.0f, 9.8f, -1.0f};
  s.rotation = Quat{0.0f, 0.0f, 0.0f, 1.0f};
  s.animation = Animation{"Wait", 3.0f, 1.0f};
  s.life = ObjectLife{5, 12};
  s.fuse = 2.5f;
  s.state = object_state::in_fight | object_state::held;
  return s;
}

inline const ObjectId kPlacedId{ObjectKind::placed, 0, 0xf9b880ab096a9cd6ull};
inline const ObjectId kMadeId{ObjectKind::made, 2, 7};

inline std::vector<Message> object_messages() {
  std::vector<Message> all;
  all.push_back(ObjectPresent{0, "Kakariko_Graveyard",
                              {{kPlacedId, object_presence::awake | object_presence::in_fight},
                               {kMadeId, 0}}});
  all.push_back(ObjectPresent{3, "", {}});
  all.push_back(ObjectOwner{kPlacedId, 2, 9, 4});
  all.push_back(ObjectOwner{kMadeId, 0, 0, 0});
  all.push_back(HandoverAsk{kPlacedId, 9, 3});
  all.push_back(ObjectGroup{0, {{kPlacedId, kMadeId, object_group::boss}, {kMadeId, kMadeId, 0}}});
  all.push_back(HandoverState{0, kPlacedId, 9, full_object_state()});
  all.push_back(ObjectSpawn{0, kMadeId, "NormalArrow", object_spawn::projectile, full_object_state()});
  all.push_back(ObjectSample{1, kPlacedId, 65535, full_object_state()});
  {
    PoseBone whole{0, 0x40, 0x20080200u, {{8192, -8192, 1}}, {{8192, 8192, 8192}}};
    PoseBone lean{236, 0, 0u, {}, {}};
    all.push_back(ObjectPose{1, kPlacedId, 65535, {123456789012ull, 7}, 0x1234u << 9 | 237u, 237, {whole, lean}});
  }
  ObjectSample minimal;
  minimal.id = kMadeId;
  minimal.state.time = {1, 2};
  all.push_back(minimal);
  all.push_back(ObjectRemove{0, kMadeId, 0, RemoveReason::exploded, {1.0f, 2.0f, 3.0f}});
  all.push_back(Damage{4, kPlacedId, 3, 2, static_cast<std::uint8_t>(DamageCause::sword), {0.5f, 0.0f, -0.5f}, Vec3{0.5f, 1.5f, -0.5f}});
  all.push_back(PlayerPose{2, {123456789, 7}, 0x00a1b2c3, {PoseBone{3, 0x1f, std::uint32_t{0xDFF7FDFFu}, std::array<std::int16_t, 3>{-8192, 1, 2}, std::nullopt}, PoseBone{300, 0, std::nullopt, std::nullopt, std::array<std::int16_t, 3>{8192, 8192, 8192}}}});
  all.push_back(PlayerPose{0, {1, 1}, 1, {}});
  all.push_back(TimeOfDay{3, 86399, time_of_day::jump});
  all.push_back(TimeOfDay{0, 0, 0});
  all.push_back(OcarinaNote{2, 11});
  all.push_back(OcarinaNote{0, 0});
  all.push_back(OcarinaBend{2, -128, kOcarinaVibratoMost});
  all.push_back(OcarinaBend{0, 0, 0});
  all.push_back(Whisper{0, 2, "meet at the well"});
  all.push_back(Whisper{3, 16, "x"});
  all.push_back(EventRing{0, {{0, 12}, {1, 0xffffffffu}}});
  all.push_back(EventRing{4, {{7, 0}}});
  {
    FlagDigest d{3, 0x9e3779b9u, 1200, 0x8000000000000001ull, {}};
    for (std::size_t i = 0; i < d.buckets.size(); ++i) d.buckets[i] = static_cast<std::uint32_t>(i * 0x01010101u);
    all.push_back(d);
  }
  all.push_back(FlagDigest{});
  all.push_back(FlagDigestAsk{2, 0x12345678u, {0, 63, 7}});
  all.push_back(FlagDigestAsk{0, 0, {5}});
  all.push_back(FlagLoad{0x9e3779b9u, 0xfffffffeu});
  all.push_back(FlagLoad{});
  all.push_back(FlagDelta{2, 0x0123456789abcdefull, 7, 3, FlagEntry{0x11223344u, 5, FlagKind::count_delta, 1}});
  all.push_back(FlagDelta{0, 1, 0xffffffffu, 0, FlagEntry{8, 0, FlagKind::count_delta, 0xffffffffu}});
  all.push_back(FlagDeltaAck{16, 0x0123456789abcdefull, 7, FlagEntry{0x11223344u, 5, FlagKind::int32, 4}});
  all.push_back(FlagDeltaAck{1, 1, 1, FlagEntry{8, 0, FlagKind::count_delta, 0}});
  all.push_back(VoiceFrame{2, 65535, 0, {0xf8, 0xff, 0xfe}});
  all.push_back(VoiceFrame{0, 7, voice::end, {}});
  all.push_back(LinkSound{2, "Pl_Voice_Attack_00"});
  all.push_back(LinkSound{0, "Ocarina_D"});
  all.push_back(LinkSound{3, "Voice_LockOnEnemy_Hey", kLinkEffectNavi});  // her Navi's voice (build-sync-net-lanes-0144)
  all.push_back(EnemySound{2, ObjectId{ObjectKind::placed, 0, 0xabcdef}, "Enemy_Keese_Fly"});  // build-sync-net-lanes-0144
  all.push_back(EnemySound{0, ObjectId{ObjectKind::made, 3, 9}, "Bite"});
  all.push_back(LinkEffect{2, 0, "RotationCut_ChargeFull"});
  all.push_back(LinkEffect{3, 0, "Blur_Default", 1});  // a held piece's key: slot 0's sword
  all.push_back(LinkEffect{0, kLinkEffectEnd, "DinFire"});
  all.push_back(RogueWave{2, kWaveFrost, 7, {1.0f, 2.0f, 3.0f}, {4.0f, 5.0f, -6.0f}});
  all.push_back(RogueWave{0, 200, 0, {}, {}});  // (an element of a later build)
  all.push_back(Emote{2, 5});
  all.push_back(Emote{0, 1});
  all.push_back(PlayerName{2, "Zelda"});
  all.push_back(ReportOffer{2, {0x5f, 0x0c, 0x2a, 0x7b, 0xe1, 0x9d, 0x4c, 0x3f, 0x8a, 0x61, 0xd2, 0xe4, 0xb7, 0x09, 0x3c, 0x15}});
  all.push_back(PlayerLook{0, {}});
  all.push_back(PlayerLook{3, {{0, 0xC83020}, {4, 0x2050FF}, {63, 0}}});
  all.push_back(DropSpawn{0, kMadeId, "Graveyard", "Obj_Rupee_Green", {1.0f, 2.0f, 3.0f}, 123456789, drop_spawn::owned});
  all.push_back(DropSpawn{2, kMadeId, "spot00", "Obj_Heart", {0.0f, 0.0f, 0.0f}, 0, drop_spawn::again});
  all.push_back(DropTake{0, kMadeId, DropTakeReason::picked_up});
  all.push_back(DropTake{3, kMadeId, DropTakeReason::gone});
  all.push_back(DropAsk{0, "Graveyard"});
  all.push_back(BossRoom{0, "InsideTheDekuTree", 0, BossState::in_room});
  all.push_back(BossRoom{4, "SpiritTemple", 7, BossState::defeated});
  all.push_back(PvpMode{0, true});
  all.push_back(PvpMode{2, false});
  all.push_back(PartyWaitMode{0, true});
  all.push_back(PartyWaitMode{1, false});
  all.push_back(Difficulty{});
  all.push_back(Difficulty{3, false, DifficultyPreset::custom, {500, 25, 300}});
  all.push_back(Difficulty{1, true, DifficultyPreset::custom, {150, 125, 200}, {175, 150, 125, 200, 75}});
  all.push_back(BossDifficulty{});
  all.push_back(BossDifficulty{16, 1600, 400});
  all.push_back(SceneEnemies{});
  all.push_back(SceneEnemies{"HyruleField", 0});
  all.push_back(SceneEnemies{"HyruleField", 300});
  all.push_back(PvpHit{0, 2, static_cast<std::uint8_t>(DamageCause::sword), 4, {1.0f, 2.0f, 3.0f}, {0.5f, 2.0f, 3.5f}});
  all.push_back(PvpHit{3, 1, 200, kMaxPvpLife, {0.0f, 0.0f, 0.0f}, {-1.0f, -2.0f, -3.0f}});
  all.push_back(PvpHurt{0, 1, 4, 8, 0});
  all.push_back(PvpHurt{2, 4, 0, 12, pvp_hurt::guarded});
  all.push_back(PvpHurt{1, 3, 6, 0, pvp_hurt::died});
  all.push_back(DbnoMode{});
  all.push_back(DbnoMode{2, false, kDbnoMaxBleedS, kDbnoMinReviveTenths, kDbnoMaxReviveLife});
  all.push_back(DbnoMode{1, true, 45, 50, 12, 0});
  all.push_back(DbnoMode{1, true, 45, 50, 12, kDbnoMaxBossGrow});
  all.push_back(DbnoStatus{});
  all.push_back(DbnoStatus{0, DbnoState::downed, 450, 0, 0, kDbnoMinReviveTenths});
  all.push_back(DbnoStatus{3, DbnoState::downed, kDbnoMaxLeftTenths, 1, 255, kDbnoMaxReviveTenths});
  all.push_back(DbnoStatus{2, DbnoState::out, 0, 0, 0});
  all.push_back(DbnoRevive{0, 2, true});
  all.push_back(DbnoRevive{4, 1, false});
  return all;
}

inline std::vector<Message> every_message() {
  std::vector<Message> all;
  all.push_back(Hello{kProtocolVersion, "lichii 0.1.0", "e0f3ccfaf50065ae", "1.1.1", "Navi"});
  all.push_back(Welcome{3, 987'654'321ull, 60, {{1, "Saria"}, {2, "Mido \xE2\x98\x85"}}});
  all.push_back(Refused{RefuseReason::server_full});
  JoinNonce nonce{};
  for (std::size_t i = 0; i < nonce.size(); ++i) nonce[i] = static_cast<std::uint8_t>(255 - i);
  all.push_back(JoinChallenge{nonce});
  all.push_back(JoinProof{join_proof("hunter2", nonce)});
  all.push_back(RejoinToken{nonce});
  RejoinTokenBytes claim = nonce;
  claim[0] ^= 0x5A;
  all.push_back(RejoinClaim{claim});
  all.push_back(DungeonEvent{1, "InsideTheDekuTree", "InsideTheDekuTree_Gimmick_RoomD_PlatformUp"});
  all.push_back(DoorPlay{1, 0x508e2bd85d7a21eaull, 0x9c2d1f00u});
  all.push_back(PickupShare{2, 0x9e3779b9u, 7, 0, 5});
  all.push_back(PickupShare{0, 1, 0, 8, kMaxPickupShareAmount});
  all.push_back(StoryEnd{1, 0x12345678u, story_end::skipped});
  all.push_back(StoryEnd{0, 7, 0});
  all.push_back(StoryRuns{1, "ForestTemple", "Dm_ForestTemple_0015", {0.0f, 100.0f, -3.5f}, story_runs::running});
  all.push_back(BossScene{2, "InsideTheDekuTree", 0, BossSceneKind::intro_start, {6.7f, 47.0f, 67.6f}});
  all.push_back(BossScene{0, "InsideGanonCastle", 9, BossSceneKind::outro_end, {}});
  all.push_back(BossHeart{0, 3, false, 16});
  all.push_back(BossHeart{2, 3, true, kMaxBossHeartLife});
  {
    ModList mods{3, {{"oot-remake-rando", "1.2.0", {}}, {"hd-hud", "", {}}}};
    for (std::size_t i = 0; i < mods.mods[0].hash.size(); ++i) mods.mods[0].hash[i] = static_cast<std::uint8_t>(i * 7);
    all.push_back(mods);
    all.push_back(ModList{});
    all.push_back(ModSettings{2, {{"oot-remake-rando", "seed", "ABCD-1234"}, {"oot-remake-rando", "logic", ""}}});
    all.push_back(ModData{3, "coop", "skin", {'m', 'a', 'l', 'o', 'n', 0, 0xff}});
    all.push_back(ModData{0, "my-mod", "score", {}});
  }
  all.push_back(PlayerJoined{4, "Darunia"});
  all.push_back(PlayerLeft{1, LeaveReason::timed_out});
  all.push_back(Ping{0xFFFF'FFFF'FFFF'FFFEull});
  all.push_back(Pong{111, 222});
  all.push_back(PlayerStatus{0, status::paused | status::in_menu});
  all.push_back(Chat{1, "hello, Hyrule"});
  all.push_back(full_sample());
  PlayerSample minimal;
  minimal.time = {5, 6};
  all.push_back(minimal);
  all.push_back(TestPayload{77, {1, 2, 3, 4, 5, 0, 255}});
  for (const JoinPartner& j : join_messages()) all.push_back(j);
  all.push_back(FlagSet{0, {flag_entries()[0]}});
  all.push_back(FlagState{1, flag_entries()});
  all.push_back(FlagSnapshot{0, 1, flag_entries()});
  all.push_back(FlagSnapshot{2, 3, {}});
  all.push_back(Host{2});
  all.push_back(equip_message());
  all.push_back(PlayerEquip{3, {}});
  all.push_back(PlayerLife{0, 11, 12});
  all.push_back(PlayerLife{4, 0, 0});
  all.push_back(PlayerRide{0, kRideRiding, "Animal_Epona_Adult", {0.1f, -1.2f, 0.3f}, {0, 0.7f, 0, 0.7f}, Animation{"Run", 4.5f, 1.0f}});
  all.push_back(PlayerRide{2, 0, "", {}, {0, 0, 0, 1}, std::nullopt});
  all.push_back(PlayerRide{5, kRideFree, "Animal_Epona_Adult", {}, {0, 0.7f, 0, 0.7f}, Animation{"Wait", 1.5f, 1.0f},
                           {12.5f, -3.0f, 840.25f}});
  all.push_back(NaviSample{0, kNaviShown, {0.2f, 0.8f, -0.1f}, {0, 0.38f, 0, 0.92f}});
  all.push_back(NaviSample{3, 0, {}, {0, 0, 0, 1}});
  all.push_back(NaviState{0, kNaviAttentionEnemy, kNaviLockingOn, 0, {}});
  all.push_back(NaviState{2, kNaviAttentionNone, kNaviHidden, 5, {0.1f, 1.9f, -0.4f}});
  all.push_back(MirrorBody{0, 1, kMirrorOn, "WaterTemple", {-77.9f, 125.5f, -60.0f}, 1.5f, "Wait", 12.5f});
  all.push_back(MirrorBody{3, 2, 0, "WaterTemple", {}, 0.0f, "", 0.0f});
  all.push_back(PlayerForm{0, 1, true, "Enemy_Stalchild", "HyruleField"});
  all.push_back(PlayerForm{4, 7, false, "", ""});
  {
    BossAction walk{0x2a, 0, 0x1, {Vec3{1.0f, 2.0f, 3.0f}, std::nullopt, std::nullopt}, std::nullopt, true};
    BossAction swing{0x2b, 0, 0, {}, std::array<float, 2>{0.5f, -1.0f}, false};
    all.push_back(FormMoves{0, 3, 9, {FormMove{8, walk, ""}, FormMove{9, swing, "Paralysis"}}});
    all.push_back(FormMoves{2, 1, 0, {}});
    all.push_back(KillCredit{0, 2, "Enemy_Stalchild"});
    all.push_back(KillCredit{3, 1, "Enemy_Moblin"});
    all.push_back(KillOwed{0, 2, 0x1122334455667788u, 1, false, "Enemy_MiddleBoss_BigOcta"});
    all.push_back(KillOwed{2, 1, 0x1122334455667788u, 1, true, "Enemy_MiddleBoss_BigOcta"});
    all.push_back(GrabState{0, 2, 5, 1, kGrabOn});
    all.push_back(GrabState{3, 1, 9, 4, static_cast<std::uint8_t>(static_cast<std::uint8_t>(GrabEnd::holder_gone) << 1)});
    all.push_back(SidePick{kHvSideOther});
    all.push_back(SideSet{3, 1});
    all.push_back(HvScore{{{1, 2, 0}, {3, 0, 4}}});
    all.push_back(MaliceState{2, 250, 0, PossessReason::none});
    all.push_back(MaliceState{3, 40, 7, PossessReason::no_malice});
    all.push_back(RaiseAsk{0, 255, "Enemy_Moblin", {1.0f, 2.0f, 3.0f}});
    all.push_back(SaveOffer{0, 1, 0x0123456789abcdefull, 7200, 170'000, 0xDEADBEEFu, 0x1234u, true});
    all.push_back(SaveOffer{3, 9, 1, 0, 1, 0, 0, false, true});
    all.push_back(SaveOfferAnswer{2, 1, SaveAnswer::take});
    all.push_back(SaveOfferAnswer{4, 9, SaveAnswer::keep});
    all.push_back(HvReady{3, 0});
    all.push_back(HvReady{0, 3});
    all.push_back(HvPreflight{0x05, {{1, 0}, {2, 0x11}}});
    all.push_back(HvPreflight{});
    all.push_back(HvSetup{HvStage::started, 7, 1, {}, {}});
    all.push_back(HvSetup{HvStage::staged, 2, 0, "Spot04", "Entrance"});
    all.push_back(SideState{{SideEntry{1, HvSide::hero, SideReason::taken},
                             SideEntry{2, HvSide::villain, SideReason::taken}}});
    all.push_back(SideState{});
    all.push_back(PossessAsk{0, ObjectId{ObjectKind::placed, 0, 0x1234}, "Enemy_Moblin", {1.0f, 2.0f, 3.0f}, 40});
    all.push_back(PossessState{2, ObjectId{ObjectKind::placed, 0, 0x1234}, 3, PossessStatus::died,
                               PossessReason::none, 1, 100});
    all.push_back(RoundState{RoundPhase::running, RoundWinner::none, RoundGoal::survive, 600,
                             {RoundEntry{1, 3}, RoundEntry{2, kRoundUnlimited}}});
  }
  for (Message& m : object_messages()) all.push_back(std::move(m));
  all.push_back(Refused{RefuseReason::kicked});
  all.push_back(Refused{RefuseReason::banned});
  all.push_back(LobbyAction{LobbyActionKind::kick, 2});
  all.push_back(LobbyAction{LobbyActionKind::unmute_chat, kMaxPlayers});
  all.push_back(LobbyMutes{3, lobby_mute::voice | lobby_mute::chat});
  all.push_back(LobbyMutes{1, 0});
  all.push_back(LobbyResult{LobbyActionKind::ban, 4, LobbyResultCode::done});
  all.push_back(LobbyResult{LobbyActionKind::mute_voice, 1, LobbyResultCode::not_host});
  // Banned players (design-perma-ban-0144 Phase 3).
  all.push_back(LobbyBans{});
  all.push_back(LobbyBans{lobby_bans::rules | lobby_bans::admin, 61, 14,
                          {LobbyBanRow{BanRowKind::ban, 15, 20804, BanWhy::none, 4, 0, "Riley", ""},
                           LobbyBanRow{BanRowKind::let_in, 16, 20805, BanWhy::none, 1, 0, "Max", ""},
                           LobbyBanRow{BanRowKind::turned_away, 3, 20805, BanWhy::same_pc, 0, ban_row::can_let_in,
                                       "A name of thirty-two characters!", "Riley"}}});
  all.push_back(LobbyBanEdit{LobbyBanOp::show, 7, ""});
  all.push_back(LobbyBanEdit{LobbyBanOp::unban, 15, "Riley"});
  all.push_back(LobbyBanEdit{LobbyBanOp::let_in, 3, "Max"});
  // Host approval (protocol 13).
  all.push_back(Refused{RefuseReason::not_let_in});
  all.push_back(JoinKnock{7, 60, join_knock::known, "Riley"});
  all.push_back(JoinKnock{0xFFFF'FFFFu, 0, 0, "Big Goron"});
  all.push_back(JoinAllow{7, true, true});
  all.push_back(JoinAllow{1, false, false});
  // Player ids (design-perma-ban-0144).
  all.push_back(HostId{IdPublicKey{1, 2, 3}, IdSignature{4, 5, 6}});
  all.push_back(PlayerId{std::vector<std::uint8_t>(kMinSealedPlayerIdBytes, 7)});
  all.push_back(PlayerId{std::vector<std::uint8_t>(kMaxSealedPlayerIdBytes, 9)});
  // Split screen (protocol 11, "Local players").
  all.push_back(LocalJoin{2, "Mido"});
  all.push_back(LocalJoined{1, 5, RefuseReason::server_full});
  all.push_back(LocalJoined{3, 0, RefuseReason::name_taken});
  all.push_back(LocalLeave{2});
  all.push_back(*local_envelope(1, full_sample()));
  all.push_back(*local_envelope(3, PlayerStatus{0, status::paused}));
  return all;
}

}  // namespace coop::protocol::test
