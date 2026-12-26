// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <cstddef>
#include <type_traits>
#include <utility>
#include <variant>

#include "coop/protocol/race.hpp"

namespace proto = coop::protocol;

TEST_CASE("race mode: the host's setting is read from the coop entry only") {
  CHECK_FALSE(proto::race_of({}).has_value());  // an older host: off
  CHECK_FALSE(proto::race_of({{"rando", "race", "on"}}).has_value());
  CHECK(proto::race_of({{"coop", "gold_skulltula", "own"}, {"coop", "race", "on"}}) == true);
  CHECK(proto::race_of({{"coop", "race", "off"}}) == false);
  CHECK(proto::race_of({proto::race_setting(true)}) == true);
}

TEST_CASE("own file: the live world stays out, the flags, the saves and what a join tells once come in") {
  CHECK(proto::own_file_private(proto::ObjectSample{}));
  CHECK(proto::own_file_private(proto::DropTake{}));
  CHECK(proto::own_file_private(proto::DungeonEvent{}));
  CHECK(proto::own_file_private(proto::StoryEnd{}));
  CHECK(proto::own_file_private(proto::PickupShare{}));
  CHECK_FALSE(proto::own_file_private(proto::FlagSnapshot{}));
  CHECK_FALSE(proto::own_file_private(proto::FlagLoad{}));
  CHECK_FALSE(proto::own_file_private(proto::SaveAsk{}));
  CHECK_FALSE(proto::own_file_private(proto::SavePart{}));
  CHECK_FALSE(proto::own_file_private(proto::SaveOffer{}));  // rehost-newer-save: its kept copy, on the way to the title too
  CHECK_FALSE(proto::own_file_private(proto::SaveOfferAnswer{}));
  CHECK_FALSE(proto::own_file_private(proto::BossScene{}));
  CHECK_FALSE(proto::own_file_private(proto::BossAlive{}));
  CHECK_FALSE(proto::own_file_private(proto::Chat{}));
  CHECK_FALSE(proto::own_file_private(proto::PlayerSample{}));
}

TEST_CASE("race mode: world messages stay in each game, the players' own do not") {
  CHECK(proto::race_private(proto::FlagSet{}));
  CHECK(proto::race_private(proto::FlagSnapshot{}));
  CHECK(proto::race_private(proto::ObjectSample{}));
  CHECK(proto::race_private(proto::DropTake{}));
  CHECK(proto::race_private(proto::SaveAsk{}));
  CHECK(proto::race_private(proto::SwitchState{}));
  CHECK(proto::race_private(proto::PickupShare{}));  // design-shared-pickups-0143: a race shares no pickup
  CHECK(proto::race_private(proto::JoinPartner{}));
  CHECK_FALSE(proto::race_private(proto::Chat{}));
  CHECK_FALSE(proto::race_private(proto::PlayerSample{}));
  CHECK_FALSE(proto::race_private(proto::PlayerLook{}));
  CHECK_FALSE(proto::race_private(proto::VoiceFrame{}));
  CHECK_FALSE(proto::race_private(proto::PvpHit{}));
  CHECK_FALSE(proto::race_private(proto::HorseHit{}));  // her horse is part of how a player looks
  CHECK_FALSE(proto::race_private(proto::ModSettings{}));
  CHECK_FALSE(proto::race_private(proto::Host{}));
}

namespace {
using namespace coop::protocol;
template <typename... T>
struct List {
  static constexpr std::size_t size = sizeof...(T);
};
template <typename T, typename L>
constexpr bool kIn = false;
template <typename T, typename... U>
constexpr bool kIn<T, List<U...>> = (std::is_same_v<T, U> || ...);

// Every message type is in exactly one list. A new type fails here until it is put in one, and a
// world type also goes in race_private (coop/protocol/src/race.cpp).
using Private = List<FlagSet, FlagState, FlagSnapshot, FlagReset, FlagOrigin, SaveAsk, SavePart, ObjectPresent,
                     ObjectOwner, HandoverAsk, HandoverState, ObjectSpawn, ObjectSample, ObjectPose, ObjectRemove, ObjectGroup,
                     Damage, BossRoom, BossScene, BossHeart, BossAlive, FishLure, WorldBreak, WorldMove, WorldPlace,
                     WorldHit, SignCut, GrassCut, DropSpawn, DropTake, DropAsk, DungeonEvent, StoryEnd, StoryRuns, DoorPlay, SwitchState, PickupShare,
                     PlatformClock, PlatformCounter, TimeOfDay, BombTake, BombAnswer, BombShare, LiftAsk,
                     LiftAnswer, LiftPlace, LiftShare, JoinPartner, FlagDigest, FlagDigestAsk, FlagLoad,
                     FlagDelta, FlagDeltaAck, SaveOffer, SaveOfferAnswer>;
using Public = List<Hello, Welcome, Refused, PlayerJoined, PlayerLeft, Ping, Pong, PlayerStatus, Chat, PlayerSample,
                    TestPayload, Host, PlayerEquip, PlayerPose, JoinChallenge, JoinProof, HostId, PlayerId, PlayerLife, PvpMode, PvpHit,
                    PvpHurt, RejoinToken, RejoinClaim, PlayerRide, OcarinaNote, DbnoMode, DbnoStatus, DbnoRevive,
                    DbnoThreat, Difficulty, BossDifficulty, SceneEnemies, VoiceFrame, ModList, ModSettings, ModData, LobbyAction, LobbyMutes, LobbyResult,
                    LocalJoin, LocalJoined, LocalLeave, LinkSound, LinkEffect, EnemySound, PlayerLook, JoinKnock, JoinAllow, PvpStrike,
                    PvpResult, PvpNative, Emote, PartyWaitMode, NaviSample, NaviState, PlayerInput, PlayerForm, FormMoves, KillCredit,
                    HorseHit, PlayerName, OcarinaSound, SidePick, SideState, PossessAsk, PossessState, RoundState, SideSet, HvScore, OcarinaBend, Whisper,
                    HvReady, HvPreflight, HvSetup, MaliceState, RaiseAsk, GrabState, KillOwed, EventRing,
                    PeerOffer, PeerLink, PeerEnd, SteamHere, SteamPath, MirrorBody, LobbyBans, LobbyBanEdit, ReportOffer, RogueWave>;
using Envelope = List<LocalSample, LocalMessage>;   // judged by what they carry

template <std::size_t I>
void check_alternative() {
  using T = std::variant_alternative_t<I, Message>;
  constexpr bool priv = kIn<T, Private>;
  constexpr bool pub = kIn<T, Public>;
  constexpr bool env = kIn<T, Envelope>;
  INFO("Message alternative ", I, " is in ", int(priv) + int(pub) + int(env), " lists");
  CHECK(int(priv) + int(pub) + int(env) == 1);
  if constexpr (!env) {
    CHECK(race_private(Message{T{}}) == priv);
  }
}
template <std::size_t... I>
void check_all(std::index_sequence<I...>) {
  (check_alternative<I>(), ...);
}
}  // namespace

TEST_CASE("race mode: every message type is classed private or public") {
  check_all(std::make_index_sequence<std::variant_size_v<Message>>{});
  CHECK(Private::size + Public::size + Envelope::size == std::variant_size_v<Message>);
}
