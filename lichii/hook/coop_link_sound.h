// SPDX-License-Identifier: GPL-3.0-or-later
//
// The other Links' sounds (issues 131 and 152, docs/puppet.md "Link sounds"):
// every sound the game itself starts on our own Link is heard from our Link in
// the other games, from the game's own calls on both sides.
//
// Sending. Every named sound the game starts goes through xlink2's
// searchAndEmit, main + 0x440630 (user, &asset, &handle, 0); on Hookshot that
// function is wrapped (patch 0014, HOS_COOP_WRAP_SOUND_EMIT). Before it runs,
// the module hands its user and asset cell here (OnEmit): when the user is our
// Link's own SLink user ([[[link + 0x270] + 0x68] + 0x78], set each walk with
// SetOurUser), the asset's name ([[cell]], a char*) is kept. Voice, footsteps,
// sword, shield, items, water: whatever the game itself plays on our Link.
// Each frame the kept names go out as LINK_SOUND (500) through a Limiter.
//
// Playing. A LINK_SOUND for a player goes into that player's Heard queue if
// their Link is near ours (InHearing); the puppet director then starts the
// same asset on the puppet's own SLink user with the game's own calls:
// 0x43db00 (accessor, &asset, name) once per name (the asset is kept), then
// 0x440630 (user, &asset, &handle, 0). The puppet's user is placed at the
// puppet, so the game itself makes it positional and fades it with distance.
// A name the puppet already plays (its own animation made it) is not started
// again. A Budget caps the starts per second for the whole game (16 players).
//
// Effects (row 310, docs/puppet.md "Link effects"): the same path for our
// Link's ELink user ([[[link + 0x270] + 0x68] + 0x70], SetOurEffectUser): each
// key the game starts there goes out as LINK_EFFECT (501), and a sent key the
// user no longer plays (TrackOurEffects, every kTrackEveryMs) goes out again as
// an end. The receiver plays it on the puppet's own ELink user through a second
// Player with the effect cells (EffectCells), and kills it on the end.
#pragma once

#include <cstddef>
#include <cstdint>
#include <algorithm>
#include <array>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopPuppet {
class Guest;
struct Call;
}
namespace coop::host {
class Session;
}

namespace CoopLinkSound {

namespace addr {
inline constexpr std::uint64_t kEmit = 0x440630;         // (user, &asset, &handle, 0)
inline constexpr std::uint64_t kSearchAsset = 0x43db00;  // (accessor, &asset, name) -> bool
inline constexpr std::uint64_t kUserResource = 0x58;
inline constexpr std::uint64_t kResourceAccessor = 0x18;
}  // namespace addr

// Room in the puppet's block (CoopPuppet::block). The Ocarina notes' asset and
// text cells (coop_puppet_sound.h) are shared: the two never run at once.
namespace block {
inline constexpr std::uint64_t kHandle = 0x6f8;  // kHandleSlots handles of 8 bytes, after the notes' text
inline constexpr std::size_t kHandleSlots = 8;   // sounds that may still play per puppet
// The sound cells (= CoopPuppetSound::block::kAsset / kText, checked in the .cpp).
inline constexpr std::uint64_t kSoundAsset = 0x6b8;
inline constexpr std::uint64_t kSoundText = 0x6c0;
// The effects' own cells (row 310), after CoopPuppet::block::kDress's 0x100.
inline constexpr std::uint64_t kEffectAsset = 0x880;   // 8 bytes
inline constexpr std::uint64_t kEffectText = 0x888;    // kNameMax + 1 bytes
inline constexpr std::uint64_t kEffectHandle = 0x8c0;  // kHandleSlots handles of 8 bytes
inline constexpr std::uint64_t kEffectEnd = 0x900;
// The held pieces' effect cells (the sword trail on the puppet's sword), the same layout after them.
inline constexpr std::uint64_t kPieceAsset = 0x900;   // 8 bytes
inline constexpr std::uint64_t kPieceText = 0x908;    // kNameMax + 1 bytes
inline constexpr std::uint64_t kPieceHandle = 0x940;  // kHandleSlots handles of 8 bytes
inline constexpr std::uint64_t kPieceEnd = 0x980;
// Row 316: her Navi's effects (LINK_EFFECT piece kNaviPiece) on her player's fairy, after CoopPuppet::block::kNativeLook.
inline constexpr std::uint64_t kNaviAsset = 0x990;   // 8 bytes
inline constexpr std::uint64_t kNaviText = 0x998;    // kNameMax + 1 bytes
inline constexpr std::uint64_t kNaviHandle = 0x9d0;  // kHandleSlots handles of 8 bytes
inline constexpr std::uint64_t kNaviEnd = 0xa10;
// Row 316 (Status_Red): the command name the fairy's red is played with, and its play request, after the Navi's cells.
inline constexpr std::uint64_t kNaviRedText = 0xa10;     // 0x20 bytes ("Mat_Status_Red" and the 0)
inline constexpr std::uint64_t kNaviRedRequest = 0xa30;  // 0x30 bytes (CoopPuppet::block::kPlayRequest's layout)
inline constexpr std::uint64_t kNaviRedEnd = 0xa60;
// build-sync-net-lanes-0144 P3: her Navi's voice (LINK_SOUND piece kNaviPiece) on her player's fairy's sound user, after
// CoopPuppetSound::block::kLongEnd (the block grew by 0x80 to end with these).
inline constexpr std::uint64_t kNaviVoiceAsset = 0xbe0;   // 8 bytes
inline constexpr std::uint64_t kNaviVoiceText = 0xbe8;    // kNameMax + 1 bytes
inline constexpr std::uint64_t kNaviVoiceHandle = 0xc20;  // kHandleSlots handles of 8 bytes
inline constexpr std::uint64_t kNaviVoiceEnd = 0xc60;
}  // namespace block

// Limits (one place, so the tests and docs/puppet.md say the same).
inline constexpr std::size_t kNameMax = 55;            // = coop::protocol::kMaxLinkSoundChars
inline constexpr std::size_t kCaughtMax = 32;          // kept between two frames, then dropped
inline constexpr std::uint64_t kRepeatMs = 80;         // the same name again this soon: not sent
inline constexpr std::uint32_t kSendPerSecond = 20;    // per player sent
inline constexpr std::uint32_t kSendVoicePerSecond = 10;  // and this many voice keys (VoiceKey) with that full of steps
inline constexpr float kHearDistance = 30.0f;          // game units (about metres)
inline constexpr std::size_t kHeardMax = 6;            // waiting per player; the oldest goes
inline constexpr std::uint64_t kHeardStaleMs = 400;    // older than this when it could play: dropped
inline constexpr std::uint64_t kLongestMs = 3000;      // a started sound is stopped after this (loops)
inline constexpr std::uint32_t kPlayPerSecond = 24;    // started per second, all puppets together
inline constexpr std::uint64_t kEffectLongestMs = 30000;  // an effect whose end never came is stopped after this
inline constexpr std::uint64_t kTrackEveryMs = 100;       // our effects user's playing list read this often
inline constexpr std::uint64_t kEndAfterMs = 300;         // a sent key is ended only once it was started this long ago
inline constexpr std::size_t kTrackedMax = 32;            // sent keys watched for their end
inline constexpr std::size_t kEndedMax = 8;               // ends waiting per player
// design-nayru-puppet (owner 12-04: "nayrus love shield does not appear around puppets"): a held key (Nayru's Love,
// 34 s; the spin charge) is per-PLAYER state, kept true on the body shown. The sender sends the start of each key its
// Link still plays again every kRefreshEveryMs (a lost start, a late joiner, a scene change are healed); the receiver
// starts each held key older than kCarryAfterMs on whichever body of that player is shown, and stops a hidden body's.
inline constexpr std::uint64_t kRefreshAfterMs = 2000;    // a key is repeated once it was started this long ago
inline constexpr std::uint64_t kRefreshEveryMs = 2000;    // and then this often while its user plays it
inline constexpr std::uint64_t kCarryAfterMs = 1000;      // a held key this old is carried to the body shown
inline constexpr std::uint64_t kMissingRetryMs = 5000;  // owner5c U2: a name a search did not find is looked for again
inline constexpr std::size_t kReportedMax = 64;         // owner5c U2: outcome lines kept per Player (then no more)
inline constexpr std::uint64_t kHeldCheckMs = 1000;       // a body's started held keys are checked against its list

// --- Sending ------------------------------------------------------------------

// The player's own sounds (tracker row 163): the game's system sounds (its
// SE_Sys_ bank, played flat, not at Link) that a few of Link's own assets
// start, which in the solo game only that player hears. The low-health beep
// HeartAlert (SE_Sys_HeartAlert, the one system sound in Player.bars; the
// game's own heart check, f_71004aaa80, starts it on our Link's sound user by
// name, and it ran only for the own Link: a puppet has no Player component),
// the hearts' and magic's HeartRecover / HeartReduce (UI_Static.bars) and the
// Lens of Truth's GlassTruth_* (ExpressionSound.bars SE_Sys_GlassTruth_*).
// Never sent, and never played on a puppet (a 0.11.7 or older sender still
// sends them).
bool OwnOnly(std::string_view name);

// The Lens of Truth, by the sounds the game starts on our own Link: GlassTruth_On / _MP_On put it on, any _Off one
// takes it off, other names leave it. LensOn is false again with a new Link (a load).
std::optional<bool> LensFromSound(std::string_view name);
bool LensOn();

// Our Link's sound user (0: none, nothing is caught). The calc thread, each walk.
void SetOurUser(std::uint64_t user);
std::uint64_t OurUser();
// Our Link's effect (ELink) user, the same way (row 310).
// fix-puppet-link-effects-0144: `xlink` the Link's xlink2 object (the user's property names), for the props line.
void SetOurEffectUser(std::uint64_t user, std::uint64_t xlink = 0);
std::uint64_t OurEffectUser();
// The ELink users of the pieces our Link holds, by equipment slot (0: none): a held piece's own keys (the sword
// trail `Blur_Default` is the sword's user's, not the Link's: romfs ELink2 table) go out as LINK_EFFECT piece
// slot + 1, and the receiver plays them on the same slot's piece of the puppet.
inline constexpr std::size_t kPieces = 8;  // = coop::protocol::kLinkEffectPieces
void SetOurPieceEffectUsers(const std::array<std::uint64_t, kPieces>& users);
std::uint64_t OurPieceEffectUser(std::size_t slot);
// Row 316: our own Navi's ELink user (CoopPose::OurNavi, [[[navi + 0x270] + 0x68] + 0x70]; 0: she is not out). Her
// keys (LockOn_St / LockOn_Ed, Talk, Wait, Trail: the romfs ELink2 Npc_Navi user; the fairy's Dm_Npc_Navi user has
// the same table) go out as LINK_EFFECT piece kNaviPiece, and each other game plays them on our fairy's own user.
inline constexpr std::uint8_t kNaviPiece = static_cast<std::uint8_t>(kPieces + 1);  // = coop::protocol::kLinkEffectNavi
void SetOurNaviEffectUser(std::uint64_t user);
std::uint64_t OurNaviEffectUser();
// build-sync-net-lanes-0144 P3: our own Navi's sound (SLink) user ([[[navi + 0x270] + 0x68] + kXLinkSoundUser]; 0: she
// is not out). Her voice (the game's call when the player calls her, "Hey!", "Listen!": names NaviVoice takes) goes out
// as LINK_SOUND piece kNaviPiece, and each other game starts it on our fairy's own sound user (NaviVoicePlayer). Only
// her voice: her other sounds (her wings) are her fairy's own on each screen, so they are not sent twice.
void SetOurNaviSoundUser(std::uint64_t user);
std::uint64_t OurNaviSoundUser();
inline constexpr std::string_view kNaviVoicePrefix = "Voice_";
inline bool NaviVoice(std::string_view name) {
    return name.size() > kNaviVoicePrefix.size() && name.starts_with(kNaviVoicePrefix);
}

// Reads guest memory; false when it cannot.
using Read = std::function<bool(std::uint64_t address, void* out, std::size_t size)>;

// The emit wrap's phase 0 (any game thread; quick, no game call): x0 the user,
// x1 the asset cell. Keeps the name when the user is ours and the name is one
// the protocol takes. Returns whether it kept one.
bool OnEmit(std::uint64_t user, std::uint64_t asset_cell, const Read& read);
// fix-throw-boom-sound-0144 (owner rc-0144-3: "that sound that plays when you throw someone ... like a boom ... when I
// run near another player or when they are running. Get rid of this sound entirely"): a Link key whose sound the
// player's XLink properties pick, and that only a real paralysis (InterruptSleepParalysis 239) should sound. Every
// body here that shows another player (puppet, look donor, twin, their real Player copy) has those properties at
// their defaults (docs/puppet.md "Sound"), so there it plays the default: the boom (heard at throws, lifts, jumps
// and runs: owner 0140-14 log.4 3317 'lifting_02,SleepParalysis_Mashing,Throw_02,LiftThrow'). fix-random-sfx-0144
// stopped only the relayed copy of it; the bodies' own AS events still emitted it. So it is never sent, never
// started from a relayed name, and the game's own emit of it on such a body is answered (x0 = 0, not run). Our own
// Link keeps its emit (its properties are real: silent unless it really is paralysed).
inline constexpr std::array<std::string_view, 1> kBoomKeys{"SleepParalysis_Mashing"};
inline bool BoomKey(std::string_view name) {
    return std::find(kBoomKeys.begin(), kBoomKeys.end(), name) != kBoomKeys.end();
}
inline constexpr std::size_t kBodyUsersMax = 96;          // live bodies at once (16 players: real Player, puppet,
                                                          // donor, spare; their fairies)
inline constexpr std::uint64_t kBodyUserStaleMs = 5000;  // a body user not noted again for this long is gone
inline constexpr std::size_t kBodyNamesSaidMax = 64;     // a body's own emit names said once each, at most
// The Director, each pass over a shown body of another player: its sound user (0: nothing). Any thread.
void NoteBodyUser(std::uint64_t user, std::uint64_t now_ms);
// fix-puppet-voices-0152 (owner rc4: "randomly another players puppet can make a link sound"): Link's voice keys. Every
// body that shows another player runs the game's own animation events, so it said voice clips by itself: another clip of
// the set than their player's (each game rolls its own SwordAttack_S_01 to _05), an idle's breath their player never made,
// a hurt their player did not have. Every sound their Link makes, his voice too, is sent (LINK_SOUND), so a body's own
// voice key is answered (not played) and only the relayed one is heard. The names: each key of the game's SLink users
// Player_Child / Player_Adult that plays Link's voice clips: a stem of kVoiceStems and a number ("SwordAttack_S_03",
// "Flail00", "Wait_31_00"), or a whole name of kVoiceNames. A stem alone (BackFlip, Climb, JumpAttack, SideStep) is the
// cloth and the body, not the voice. The demos' own keys (Dm_, TimeTemple_) are left out.
inline constexpr std::array<std::string_view, 103> kVoiceStems{
    "AntlionDamage", "BS_JumpAttack", "BackFlip", "BigSwordAttack_B", "BigSwordAttack_M", "BigSwordAttack_S",
    "Boomerang", "BoomerangC", "Climb", "ClimbJump", "ClimbSt", "CrawlingForward", "CrawlingPosition", "Damage_B",
    "Damage_M", "Damage_S", "Death", "DinsFire_Charge", "DinsFire_Shoot", "Diving", "Drink", "DrinkEnd",
    "DyingStandup", "ElectricDamage_L", "ElectricDamage_S", "Emerge", "FallSuddenly", "FallingScream",
    "FaroresWind_Chage", "FaroresWind_Charge", "FaroresWind_Shoot", "FireDamage_L", "FireDamage_S", "Flail",
    "GrabFall", "GrabJump", "H_JumpAttack", "Hammer", "HeavyBbreathing", "HookShot", "HorseGetoff", "HorseJumpoff",
    "HorseRide", "HorseSpurs_B", "HorseSpurs_M", "HorseSpurs_S", "IceDamage", "JumpAttack", "JumpCliffs", "Jump_B",
    "Jump_S", "LandingDamage", "LavaDamage", "NayrsLove_Charge", "NayrsLove_Shoot", "Nod", "NormalBlock", "Plug",
    "PoisonDamage", "Push", "RC_Store", "ReachingTop", "Release", "RollAttack", "RollAttackDamage_B",
    "RollAttackDamage_S", "RotaryCut_B", "RotaryCut_S", "Shield_B", "Shield_S", "Shoes", "SideStep",
    "SilverGloveLiftUp", "SilverGloveLiftUpEnd", "SilverGloveLiftUpStart", "SilverGloveThrow", "SleepingBreath",
    "SlidingSlope", "StandDesperately", "StandUp", "StickBurnsOut", "Stretching", "Surprised", "Swing",
    "SwordAttack_B", "SwordAttack_M", "SwordAttack_S", "Throw", "ThrowingBom", "ThrowingNuts", "TreasureBox_B",
    "TreasureBox_S", "Wait", "WakeUp", "WallMasterReturn_Scream", "WaterDeath", "WaterInBubble", "WaveArms",
    "ZeroBullet", "ZeroMasterSword", "ZeroTool", "lifting", "liftingImpossible"};
inline constexpr std::array<std::string_view, 22> kVoiceNames{
    "Bottle_Drink", "Bottle_DrinkBreath", "Bottle_DrinkDamage", "Bottle_DrinkEd", "BoxClimb_Voice",
    "BoxLidLiftUp_Voice", "DinsFire_01_Charge", "DinsFire_01_Shoot", "DinsFire_02_Charge", "DinsFire_02_Shoot",
    "EvtEscaped_Breath", "FallingScream_For_Demo", "FaroresWind_01_Charge", "FaroresWind_01_Shoot",
    "FaroresWind_02_Charge", "FaroresWind_02_Shoot", "NayrsLove_01_Charge", "NayrsLove_01_Shoot",
    "NayrsLove_02_Charge", "NayrsLove_02_Shoot", "OpenBox_Voice", "TurnInFrontOfBox_Voice"};
bool VoiceKey(std::string_view name);
// A LINK_SOUND of player `player`'s Link came: their game sends his sounds, so his bodies here need no voice of their own
// (a game without the sound wrap sends none: his bodies then speak by themselves, as before). ForgetPlayer ends it.
void NoteVoiceRelayed(std::uint8_t player);
bool VoiceRelayed(std::uint8_t player);
// The Director, each frame, every live body of another player (shown, hidden, parked, a donor or a spare): its sound
// user, whether that player's voice is relayed, and the block our relayed starts on it use (0: none yet), whose asset
// cell tells such a start from the body's own emit (AnswerBoomEmit).
void NoteBodyVoice(std::uint64_t user, bool relayed, std::uint64_t block, std::uint64_t now_ms);
std::uint64_t VoiceEmitsAnswered();
// The emit wrap's phase 0: true when `user` is a noted body's (not our Link's) and the asset is a BoomKey, or a VoiceKey
// of a body whose player's voice is relayed (not one of our relayed starts, NoteBodyVoice); the
// caller then answers the call (x0 = 0). Reads the name only for a noted body's user. The first answer is said once.
// fix-boom-sound-again-0144: our_carry = our Link lifts or is lifted by another player now (CoopLiftPlayerGame):
// then the boom key on our own Link is answered too (no real paralysis in a co-op carry; owner: "when I lift or
// throw a player"). Off (Solo, co-op idle): our Link's own emit runs as before.
bool AnswerBoomEmit(std::uint64_t user, std::uint64_t asset_cell, const Read& read, std::uint64_t now_ms,
                    bool our_carry = false);
std::uint64_t BoomEmitsAnswered();
void ResetBodyUsers();  // tests, and nothing else
// fix-boom-sound-again-0144 (owner rc-0144-7: "Boom sound still happens"): another player's real Player copy is
// parked kNativeParkLift (500 m) above their place while their look donor stands in (within lift reach of our Link,
// a throw, an action), and put back on their place when it is shown again (Director, coop_puppet.cpp). Up there it is
// in the game's fall, so once back it lands as from 500 m and its own AS emits the hard-landing keys: rc-0144-7
// A 2082 'P2 real Player back on their place' -> 2084 'Falling_Wind', 2085 'FallDamage'; B 2097 -> 2111/2112 (the
// boom heard at throws and when running beside another player: each lift-reach park ends in a put-back). Their
// player never fell; a real fall of theirs is relayed from their own Link onto the body shown then. So these keys,
// emitted on such a copy's own user while it is parked or for kParkFallMs after its put-back, are answered too.
inline constexpr std::array<std::string_view, 2> kParkFallKeys{"Falling_Wind", "FallDamage"};
inline bool ParkFallKey(std::string_view name) {
    return std::find(kParkFallKeys.begin(), kParkFallKeys.end(), name) != kParkFallKeys.end();
}
inline constexpr std::uint64_t kParkFallMs = 2000;  // after the put-back: it lands at once (one frame on the ground)
// The Director: a real Player copy's sound user each frame it is parked, and at its put-back (also notes the body).
void NoteParkFall(std::uint64_t user, std::uint64_t now_ms);
std::uint64_t ParkFallsAnswered();
// fix-random-sfx-0144 (owner 12-14: a random "boom" like the throw sound while players only run): our Link's sound
// user is asked for keys whose sound is chosen by the player's XLink properties (docs/puppet.md "Sound": the puppet
// has no such table, so there they take the user's default). 'SleepParalysis_Mashing' was ~1 in 10 of all sent
// names (owner log 1214 'link sound ... sent' samples) at jumps, equips, a dismount, with nobody paralysed: our game
// starts nothing for it, each other game started the default on our puppet. So a sound name kept by phase 0 is sent
// only when that very emit added an event of its asset to our sound user's running list (phase 1, same thread, right
// after the game's searchAndEmit). EmitBegin: the wrap's phase 0, first thing (also when phase 0 answers the call);
// OnEmitDone: the wrap's phase 1. The check is on from the first phase 1 seen (a host with no phase 1 sends as
// before); after kEmitCheckProof checked sounds with none made, it steps aside (said once) and every name goes out.
inline constexpr std::size_t kEmitCheckProof = 40;
inline constexpr int kEmitCheckWalk = 64;          // events of our user walked per look (the list's real length)
inline constexpr std::size_t kUnheardSaidMax = 32;  // names said once as "not sent"
void EmitBegin();
void OnEmitDone(const Read& read);
struct EmitCheck {
    std::uint64_t checked = 0, made = 0, unmade = 0;
    bool on = false, aside = false;
};
EmitCheck EmitCheckNow();
void ResetEmitCheck();  // tests, and nothing else
// The names kept since the last call, oldest first.
std::vector<std::string> TakeCaught();
// build-sync-net-lanes-0144 P3: our Navi's voice names kept since the last call (sent as LINK_SOUND piece kNaviPiece).
std::vector<std::string> TakeCaughtNaviVoices();

// design-fix-coop-sfx-dropout phase 1 (row 707): one count line every kSoundCountEveryMs while co-op is live and
// another player's real Player copy was listed in that window. It counts what our Link's sound user emitted (the
// wrap, OnEmit), what the copies' own sound users emitted, what the relayed starts on bodies here did (Next), the
// system actors' pauses the event run kept (coop_event_run_module.cpp Wrap, World runs on only) and the copies'
// event asks refused (coop_native_guard.cpp NoteRefused). Counting runs only while a copy is listed: Solo and co-op
// idle bump nothing and say nothing.
inline constexpr std::uint64_t kSoundCountEveryMs = 60000;
inline constexpr std::uint64_t kCopyUserStaleMs = 2000;  // a copy user not listed again for this long is gone
inline constexpr std::size_t kCopyUsersMax = 16;         // players 1..16 (= CoopNativeGuard::kSlots)
// A step's sound (FootStep, EquipmentNoise_FootStep, ...): its name holds "FootStep".
bool StepName(std::string_view name);
// The Director, each pass over a remote real Player copy run by the game (number 1..kCopyUsersMax): its sound user.
void NoteCopyUser(std::uint8_t number, std::uint64_t user, std::uint64_t now_ms);
// Whether a copy's sound user is listed now (any thread).
bool CopyListed();
// The event run's system-actor branch (World runs on): a pause the game keeps for the actor named; the event is
// the last taken request's name ("" when its lock was busy). Any game thread.
void NoteSystemPauseKept(std::string_view actor, std::string_view event);
struct SoundCounts {
    std::uint64_t ours = 0, ours_steps = 0, copies = 0, copy_steps = 0;
    std::uint64_t relayed_started = 0, relayed_playing = 0, relayed_dropped = 0;
    bool world_runs = false;  // the host's World runs option in force: kept is counted only then
    std::uint64_t kept = 0, kept_sound = 0;
    std::string kept_event;
    std::uint64_t refused = 0;
    std::string refused_event;  // the event most asked for in the window
};
std::string SoundCountLine(const SoundCounts& c);
// The copies' refused event asks since the last take: (count, the most asked event's name).
using TakeRefused = std::function<std::pair<std::uint64_t, std::string>()>;
// Each frame while co-op is live (the frame's thread): drops copy users not listed for kCopyUserStaleMs; every
// kSoundCountEveryMs takes every count (zeroed) and returns the line when a copy was listed in that window.
std::optional<std::string> SoundCountDue(std::uint64_t now_ms, bool world_runs, const TakeRefused& take_refused);
// Zeroes the counts, the copy list and the window (tests; a session's end).
void ResetSoundCounts();
// fix-puppet-link-effects-0144 phase 1: what the relayed effect starts did (effect, piece and Navi cells), counted
// whenever a body plays one (no copy needed); one line per kSoundCountEveryMs window that counted anything.
struct EffectCounts {
    std::uint64_t started = 0;           // emits made
    std::uint64_t at_once = 0, never = 0;  // its user listed the key on the first read after it / did not
    std::uint64_t stale = 0;             // starts dropped by Heard::Pop (older than kHeardStaleMs)
    std::uint64_t budget_waits = 0;      // starts that waited on the shared effect budget (each once)
    std::uint64_t killed_by_end = 0;     // starts killed by the sender's end
    std::uint64_t killed_age_sum = 0, killed_age_max = 0;  // their age at the kill (ms since our emit)
    std::uint64_t killed_young = 0;      // of them, killed under kEndAfterMs after our emit
    bool Any() const {
        return started || at_once || never || stale || budget_waits || killed_by_end;
    }
};
std::string EffectCountLine(const EffectCounts& c);
// The line of the window SoundCountDue closed last, once (the frame's thread).
std::optional<std::string> TakeEffectCountLine();
// An effect key to send: a start, or with `end` the end of one sent before.
struct EffectOut {
    std::string name;
    bool end = false;
    std::uint8_t piece = 0;  // 0 our Link's user; slot + 1 a held piece's; kNaviPiece our Navi's
    bool operator==(const EffectOut&) const = default;
};
// The effect keys kept (and the ends found) since the last call, oldest first.
std::vector<EffectOut> TakeCaughtEffects();
// How often a held piece of our Link started its swing trail (`Blur_Default`): one more is a new swing.
inline constexpr std::string_view kSwingTrail = "Blur_Default";
std::uint32_t OurSwings();
// Row 343: a key of an actor our Link's cast made (CoopSpawn::CastFieldKey: Din's Fire's dome), sent as our
// Link's effect: its start when the actor appears, `end` when it goes (the spawn walk sees both; not the tracker
// below, which reads only our Link's own user). False when the frame's list is full.
bool NoteOurCastField(std::string name, bool end);
// The calc thread, every kTrackEveryMs while our Link is known: `playing` is
// what our effect user plays now (CoopPuppetSound::Playing). A key caught and
// sent at least kEndAfterMs ago that is no longer in it gets an end.
// `piece` (slot + 1): the same for that held piece's user, each with its own tracker; kNaviPiece our Navi's.
void TrackOurEffects(std::string_view playing, std::uint64_t now_ms, std::uint8_t piece = 0);
// The tracker itself (one per sender; TrackOurEffects uses the module's).
class EffectEnds {
public:
    void Started(std::string_view name, std::uint64_t now_ms);
    // The keys that ended (each once), given what the user plays now.
    std::vector<std::string> Check(std::string_view playing, std::uint64_t now_ms);
    // design-nayru-puppet: the keys to send again (a start): still in `playing`, started at least kRefreshAfterMs ago
    // and not sent for kRefreshEveryMs; never a Din's Fire key (CoopSpawn::CastFieldStandIn: a second dome). Does not
    // change Check's end timing.
    std::vector<std::string> Refresh(std::string_view playing, std::uint64_t now_ms);
    std::size_t Size() const { return started_.size(); }

private:
    struct Sent {
        std::uint64_t started_ms = 0;  // caught (again): its end is counted from then
        std::uint64_t sent_ms = 0;     // last sent, a repeat included
    };
    std::map<std::string, Sent, std::less<>> started_;
};
// Debug (LICHII_COOP_DEBUG_SOUND=1): every emit is counted by user and name,
// ours or not, and the first sighting of each pair is logged by the frame.
void SetProbe(bool on);
std::vector<std::string> TakeProbeLines();

// --- Form sounds (design-form-sound phase 1) ----------------------------------
// A form's sounds are made by the game itself: the enemy body (ours, and each other game's copy of it) runs the
// enemy's own action / AS node / clip and its sound link user starts every sound from those names. We start and send
// none. Our part: while our Link is inside a form (CoopEnemyFormsGame::OurFormOn), the emit wrap answers every emit on
// our Link's own sound user, effect user and held pieces' effect users itself (not run, not caught, not sent), except
// the player's own system sounds (OwnOnly: low-health beep, hearts, Lens). Our Navi's effect user is NOT muted: she is
// still ours over the form (her lock-on / talk keys stay). Plus a count log of what our body and the copies emit.
// Whether `user` is one our Link's mute covers: our sound user, effect user or a held piece's effect user (0: no).
bool OurLinkUser(std::uint64_t user);
// The mute's rule (pure on the users set above): `user` is OurLinkUser and, on our sound user, `name` is not OwnOnly.
bool MuteOurLink(std::uint64_t user, std::string_view name);
// The emit wrap's phase 0 while our form is on (any game thread): true = answer the call (x0 = 0, the game's function
// not run). Reads the asset's name only on our sound user (the OwnOnly test). Counts each answer for the form's line.
bool AnswerFormEmit(std::uint64_t user, std::uint64_t asset_cell, const Read& read);
// design-form-swap-effect-0143: the form swap effect's own block (CoopFormSwapEffect::Starter, the game's malloc): an
// emit whose asset cell is in it is our own swap swirl / sound on our Link, never answered by the form mute above and
// never caught for LINK_EFFECT / LINK_SOUND (each other game plays its own on our Link copy). 0 size: none yet.
// design-trial-upgrade-aura-0144: the upgrade looks' own block (CoopRogueAuraGame) is the list's second entry: its
// leaves on our Link are never caught (each other game shows them from PLAYER_EQUIP) nor answered by the form mute.
// InSwapBlock is true for an asset cell in either block.
void SetSwapBlock(std::uint64_t block, std::uint64_t size);
void SetAuraBlock(std::uint64_t block, std::uint64_t size);
bool InSwapBlock(std::uint64_t asset_cell);
// The emits answered since the form began (reset by a new form body).
std::uint64_t FormEmitsAnswered();
// An actor's sound link user [[[actor + 0x270] + 0x68] + 0x78] (0: none).
std::uint64_t SoundUserOf(std::uint64_t actor, const Read& read);
// Our form body's sound user and its kind's name (the calc thread, every frame; 0 when no body). A body that goes
// logs `form sound: our Link muted (N emits answered this form)`. Never kept across a walk: set from the live actor.
void SetFormBody(std::uint64_t user, std::string_view kind);
// The other players' form copies on this screen (the calc thread, every frame): user 0 = none; label "P<n>'s <kind>".
inline constexpr std::size_t kFormCopiesMax = 15;
struct FormCopy {
    std::uint64_t user = 0;
    std::string label;
};
void SetFormCopies(const std::vector<FormCopy>& copies);
// Every emit (the emit wrap's phase 0, any game thread; one load + compares when no form is around): counts what our
// body and each copy emit; each key's first emit and then every kFormLogEvery-th is logged. Never answers.
inline constexpr std::uint64_t kFormLogEvery = 200;
inline constexpr std::size_t kFormKeysMax = 64;  // distinct keys counted per body / copy
void OnFormEmit(std::uint64_t user, std::uint64_t asset_cell, const Read& read);
std::vector<std::string> TakeFormLines();

// Each frame (the hook's present step): logs the probe's lines and sends the
// names caught since the last frame through one Limiter. Emulator and Hookshot
// builds only (LICHII_COOP).
void Frame(coop::host::Session* session, std::uint64_t now_ms);

// The name at [[cell]], if it is a name the protocol takes; else "".
std::string NameAt(std::uint64_t asset_cell, const Read& read);

// The sender's rule: the same name again within kRepeatMs is dropped (the
// game starting one sound twice in a frame), and at most kSendPerSecond
// names go out in any second. A voice key (VoiceKey) past that still goes, kSendVoicePerSecond more: the others' bodies
// say no voice of their own (fix-puppet-voices-0152), so one held back behind the steps and the cloth would be missing.
class Limiter {
public:
    bool Allow(std::string_view name, std::uint64_t now_ms);

private:
    std::map<std::string, std::uint64_t, std::less<>> last_ms_;
    std::deque<std::uint64_t> sent_ms_;
};

// --- Receiving ----------------------------------------------------------------

// Whether a sound from a Link at `from` is heard by ours at `at` (no position
// known: not heard).
bool InHearing(const std::optional<std::array<float, 3>>& at, const std::array<float, 3>& from);

struct Sound {
    std::string name;
    std::uint64_t at_ms = 0;  // received (steady ms)
    bool effect = false;      // a LINK_EFFECT key (row 310), not a sound
    bool end = false;         // with effect: its end
    std::uint8_t piece = 0;   // with effect: 0 the Link's user, slot + 1 a held piece's; kNaviPiece (also a sound:
                              // her Navi's voice, build-sync-net-lanes-0144) her Navi's
    bool waited = false;      // fix-puppet-link-effects-0144: it waited on the budget once (counted once)
};

// One player's sounds waiting to be played on their puppet.
class Heard {
public:
    void Push(std::string name, std::uint64_t now_ms);
    void PushFront(Sound sound);  // one taken out that must wait (its age kept)
    // The next one still fresh, dropping stale ones.
    std::optional<Sound> Pop(std::uint64_t now_ms);
    std::uint64_t Dropped() const { return dropped_; }  // stale ones dropped by Pop, ever (the count line's D)
    void Remove(std::string_view name);  // every waiting one of that name
    bool Empty() const { return queue_.empty(); }
    void Clear() { queue_.clear(); }
    std::size_t Size() const { return queue_.size(); }

private:
    std::deque<Sound> queue_;
    std::uint64_t dropped_ = 0;
};

// The whole game's starts: at most kPlayPerSecond in any second.
class Budget {
public:
    bool Take(std::uint64_t now_ms);

private:
    std::deque<std::uint64_t> taken_ms_;
};

// One puppet's player: the search/emit steps and the assets found so far.
struct Player {
    enum class Step : std::uint8_t { none, search, emit, kill };
    // Where in the puppet's block this player's calls keep their asset, the
    // name's text and the handles; how long a start may play before it is stopped.
    struct Cells {
        std::uint64_t asset = block::kSoundAsset;
        std::uint64_t text = block::kSoundText;
        std::uint64_t handle = block::kHandle;
        std::uint64_t longest_ms = kLongestMs;
        const char* what = "sound";
    };
    Cells cells;
    std::uint8_t piece = 0;  // the piece Player: the held slot + 1 it plays on now (0: none yet)
    std::uint8_t want = 0;   // the slot + 1 the newest key is for; moved to by Leave once the old piece plays nothing
    // Ends received (effects): the slot still playing that name is stopped first.
    std::deque<std::string> ended;
    // A sound started on the puppet: its handle cell is block::kHandle + 8 * slot.
    // The sender's loop end is not sent, so a looped asset (spin charge, swim)
    // is stopped by the game's own handle kill after kLongestMs, or when the
    // same name starts again; a one-shot has ended by then (the kill does nothing).
    struct Started {
        std::string name;  // empty: the slot is free
        std::uint64_t at_ms = 0;
    };
    std::uint64_t actor = 0;   // the puppet; a new one forgets the assets
    std::uint64_t user = 0;    // its sound user the assets belong to
    Step pending = Step::none;
    std::string name;          // the sound being started
    bool found = false;        // its asset was just found: it is emitted as the next call
    std::map<std::string, std::uint64_t, std::less<>> assets;  // 0: not in its user
    Heard heard;
    bool missing_said = false;
    std::array<Started, block::kHandleSlots> started{};
    std::size_t killing = 0;   // the slot of the kill call made
    // design-nayru-puppet: held keys pushed by a carry, when (not pushed again while they wait, see CarryNames).
    std::map<std::string, std::uint64_t, std::less<>> carried;
    std::uint64_t held_check_ms = 0;  // the last ForgetStopped
    // owner5c U2: when a search found a name missing from this user (assets 0): it is looked for again after
    // kMissingRetryMs, so one refused search (a body made a moment ago) does not mute a held key on that body for good.
    std::map<std::string, std::uint64_t, std::less<>> missing_ms;
    std::uint64_t search_ms = 0;  // when the search call waiting (Step::search) was asked
    // owner5c U2: the Link effect Player's receiver outcomes, said ungated once per key and outcome (ReportEffect),
    // and the name of its effect user (set by the caller: HeardCall), for those lines.
    std::set<std::string, std::less<>> reported;
    std::string user_name;
    std::string who;  // the label Next was last given (Finish's lines use it too)
    // owner5c U2 review 3: keys started (emit made) and when: Next says kRefreshEveryMs later whether the user plays them.
    std::map<std::string, std::uint64_t, std::less<>> verify_ms;
    // fix-puppet-link-effects-0144: each start is checked on the first read kTrackEveryMs after it (verify_ms); a held
    // key (Casting of player cast_of) listed then is read again kRefreshEveryMs after its start (verify_held_ms).
    std::map<std::string, std::uint64_t, std::less<>> verify_held_ms;
    std::uint8_t cast_of = 0;  // the player whose held keys this body plays (set by the caller; 0: none)
};

// fix-puppet-link-effects-0144 phase 1: the ground / water keys whose assets are chosen by the user's properties.
inline constexpr std::array<std::string_view, 8> kPropKeys{"FootEffect",   "LandGround",    "Jump",
                                                            "Rolling",      "BrakeInWater",  "JumpInWater",
                                                            "JumpLandInWater", "SideJump"};
inline bool PropKey(std::string_view name) {
    return std::find(kPropKeys.begin(), kPropKeys.end(), name) != kPropKeys.end();
}
inline constexpr std::size_t kPropsMax = 256;      // property names read per xlink
inline constexpr std::size_t kPropsListMax = 24;   // values written in one line
// An ELink user's property values with their names (the xlink's tables, CoopNaviState::FindIndex's order).
struct PropSnapshot {
    std::vector<std::string> names;
    std::vector<std::uint32_t> values;  // the 4-byte values at [user + addr::kUserFloats], by index
};
PropSnapshot ReadProps(const std::function<bool(std::uint64_t, void*, std::size_t)>& read, std::uint64_t xlink,
                       std::uint64_t user);
// A value as text: a float, or a small integer when its bits are one.
std::string PropText(std::uint32_t bits);
// The line for a key in a body's list at once: its values next to ours at our last emit of the key (the ones that
// differ), or all of them when we never emitted it.
// review-0144-t: also for a start never listed (an asset that chose no child by its properties makes no event), so
// "in_list" says which of the two first reads it was.
std::string PropsLine(std::string_view name, std::string_view body, const PropSnapshot& theirs,
                      const std::optional<PropSnapshot>& ours, bool in_list = true);
// Our Link's values at our last emit of a PropKey (the emit wrap keeps them; any thread).
void NoteOurProps(std::string_view name, PropSnapshot snap);
std::optional<PropSnapshot> OurProps(std::string_view name);
void ForgetOurProps();  // tests

using Say = std::function<void(const std::string&)>;

// What each player's game plays on its Link now, from the LINK_EFFECTs received
// (row 310; the hand-over to puppet-pvp: its fallback area test reads it). Any
// thread. A key without an end is dropped after kEffectLongestMs.
struct Cast {
    std::string name;
    std::uint64_t at_ms = 0;     // its last start was received (steady ms; a repeat renews it)
    std::uint64_t since_ms = 0;  // its first start was received (kept on a repeat; design-nayru-puppet)
};
void NoteEffect(std::uint8_t player, std::string_view name, bool end, std::uint64_t now_ms);
std::vector<Cast> Casting(std::uint8_t player, std::uint64_t now_ms);

// fix-owner6-nayru: the Nayru's Love asset (ELink, emitter set Chm_Magic_Item_NayruLove_00 on Skl_Root) draws its
// crystal through curves on the ELink user's property "Nayru's Love time left" (kNayruTimeProp). Only the game's own
// Player code feeds it, every frame (main+0x5ea528: its timer at player+0x1634 / 60, or -1 when the timer is 0), so
// on a body that shows another player (puppet, look donor, twin) the asset plays with nothing drawn. HeardCall feeds
// that body's property from the held key, the same way: the value and its dirty bit.
inline constexpr std::string_view kNayruKey = "NayruLove";
inline constexpr std::string_view kNayruTimeProp =
    "\xe3\x83\x8d\xe3\x83\xbc\xe3\x83\xab\xe3\x81\xae\xe6\x84\x9b\xe6\xae\x8b\xe3\x82\x8a\xe6\x99\x82\xe9\x96\x93";  // ネールの愛残り時間
inline constexpr float kNayruLoveSeconds = 34.0f;  // NayruLoveTime (Player.game__player__PlayerGameParam)
inline constexpr float kNayruLeastLeft = 0.05f;    // a held key past its time still shows until its end comes
inline constexpr float kNayruOff = -1.0f;          // the game's value with no Nayru's Love
inline constexpr std::uint64_t kNayruCheckMs = 2000;  // the value is read back once this long after the first feed
namespace addr {
inline constexpr std::uint64_t kUserFloats = 0x98;  // ELink user -> its 4-byte property values, by index
inline constexpr std::uint64_t kUserDirty = 0x88;   // ELink user -> two u64 dirty words: bit (index & 63) of word (index >> 6) & 1
}  // namespace addr
// The value for kNayruTimeProp from a player's held keys: seconds left of kNayruLoveSeconds since its first start
// (at least kNayruLeastLeft), or kNayruOff when it holds no kNayruKey.
float NayruTimeLeft(const std::vector<Cast>& held, std::uint64_t now_ms);
// Writes `value` as the user's property `index` and sets its dirty bit, as the game's Player code does; nothing when
// it holds it already. Returns whether it wrote.
bool WriteUserFloat(CoopPuppet::Guest& guest, std::uint64_t user, std::int32_t index, float value);
// One shown body's feed of kNayruTimeProp (a Slot's, kept across frames).
struct NayruFeed {
    std::uint64_t xlink = 0;            // the body's xlink the index was looked up in (a new one: looked up again)
    std::optional<std::int32_t> index;  // the property's index there; none: not in its table (said once)
    bool fed = false;                   // we wrote a value other than kNayruOff that has not been put back yet
    float value = kNayruOff;            // the last value written
    std::uint64_t check_ms = 0;         // the read-back is due then (0: none waits)
    bool checked = false;               // the read-back was said for this body
};
// Each HeardCall: on the body `actor` (ELink user `user`), the time left of `player`'s Nayru's Love; kNayruOff once
// after it ends; nothing for a body never fed. Says once per body when the property is missing and whether a value
// fed is still there kNayruCheckMs later (kept / overwritten by the body's own Player code).
void FeedNayru(NayruFeed& feed, CoopPuppet::Guest& guest, std::uint64_t actor, std::uint64_t user,
               const std::vector<Cast>& held, std::uint64_t now_ms, const std::string& body,
               const std::function<void(const std::string&)>& say);

// fix-owner6-nayru-3: a body that IS a Player (a walking remote player's real Player, RemoteNative) runs the Player
// code above every frame itself: with its timer at 0 it writes kNayruOff over any value fed from outside (the game
// skips only an equal value), so FeedNayru cannot hold there. Such a body gets the spell the game's own way instead:
// its Player part ([[actor + 0x270] + 0x358]) is started with the game's start (main+0x2e77f90: NayruLoveTime * 60
// frames at part + 0x1634 / + 0x1638, -1 at + 0x163c), its own Player update counts it down (main+0x2e761e4 ->
// 0x5ed3d0) and feeds the asset's property in the game's order (main+0x5ea528), and it is ended with the game's stop
// (main+0x2e78050: timer 0, the property -1). Both, and the countdown, also write the one PlayerStatus "Nayru time
// left" value (GameData 0x60890b0 / 0xd59b0d24) that a Player made later starts from (main+0x2e72038).
namespace addr {
inline constexpr std::uint64_t kNayruStart = 0x2e77f90;   // (Player part): the spell's timer started
inline constexpr std::uint64_t kNayruStop = 0x2e78050;    // (Player part): timer 0, the property -1
inline constexpr std::uint64_t kBodyParts = 0x270;        // actor -> its component table
inline constexpr std::uint64_t kBodyPlayerPart = 0x358;   // table -> the Player part (0: not a Player)
inline constexpr std::uint64_t kNayruTimer = 0x1634;      // Player part -> f32 frames left of Nayru's Love
}  // namespace addr
inline constexpr float kNayruFramesPerSecond = 60.0f;      // the start's 60.0 (0x42700000): the timer counts frames
inline constexpr float kNayruSlackFrames = 30.0f;          // a timer this close to the time left is left alone
inline constexpr std::uint64_t kNayruStopRetryMs = 1000;   // a stray timer is stopped again at most this often
// One Player body's Nayru's Love timer (a Slot's, kept across frames).
struct NayruTimer {
    std::uint64_t part = 0;  // the body's Player part it was last seen with (another one: a new body)
    bool on = false;         // our start ran on that part and its stop has not yet
    enum class Ask { none, start, stop } asked = Ask::none;  // the call made, waiting for NayruTimerFinish
    std::uint64_t stop_ms = 0;  // the last stop asked (a stray timer's)
};
// The Player part of `actor` (0: none or not a Player).
std::uint64_t PlayerPart(CoopPuppet::Guest& guest, std::uint64_t actor);
// Each HeardCall on a Player body: the game's start when `held` has kNayruKey and our start has not run on it; while
// held, the timer set to the time left when it is more than kNayruSlackFrames off (a joiner mid-spell, a start the
// game cut short); the game's stop once after the end, or on a timer we never started (the body made with the
// PlayerStatus value of our own spell). Returns the call to make, or none (the timer write is done here).
std::optional<CoopPuppet::Call> NayruTimerNext(NayruTimer& timer, CoopPuppet::Guest& guest, std::uint64_t main_base,
                                               std::uint64_t actor, const std::vector<Cast>& held,
                                               std::uint64_t now_ms, const std::string& body,
                                               const std::function<void(const std::string&)>& say);
// The call NayruTimerNext asked ran / was not made.
void NayruTimerFinish(NayruTimer& timer);
void NayruTimerDropped(NayruTimer& timer);
// fix-owner6-nayru-4 (review-fix-owner6-nayru-3 CHANGES 1): a remote body's timer (above) runs the game's own
// countdown, which writes the one PlayerStatus "Nayru time left" each frame (main+0x2e767fc); our Link made again
// while it ran (a door, a load) starts from it (main+0x2e72038) and would get a crystal and no damage it never cast.
// Keeping that write off the shared PlayerStatus would be a game patch (as patch 0078 does for CurrentPos): not done
// here. Instead: our Link's Player part and its timer are watched each frame; when the part changes (made again),
// the old part's last timer was 0 (we were not casting; the very first Link seen is skipped), the new part's timer is
// > 0, and a remote body's timer ran since our last Link was made -> the game's stop on our new part, once.
struct OurNayru {
    std::uint64_t part = 0;       // our Link's Player part last seen (0: none seen yet)
    float last = 0.0f;            // its timer then
    bool remote = false;          // a remote body's timer ran since that part was first seen
    std::uint64_t stop_part = 0;  // a stop asked on this part, not yet made (asked again while it is ours)
};
// Each director pass: `link` our Link's actor (0: none now, nothing changes), `remote_on` any slot's NayruTimer on
// now. Returns the game's stop on our new part when due (x0 = the part), or none.
std::optional<CoopPuppet::Call> OurNayruNext(OurNayru& our, CoopPuppet::Guest& guest, std::uint64_t main_base,
                                             std::uint64_t link, bool remote_on,
                                             const std::function<void(const std::string&)>& say);
// The stop OurNayruNext asked ran / was not made (asked again on the next pass).
void OurNayruFinish(OurNayru& our);
// design-nayru-puppet: a player number that left the session: its held keys go (the next player of that number
// starts with none).
void ForgetPlayer(std::uint8_t player);

// The effect Player's cells (row 310).
Player::Cells EffectCells();
// A Player with them.
Player EffectPlayer();
// Row 316: her Navi's effect Player (one per puppet slot, its own cells block::kNavi*), played on her player's fairy.
Player NaviEffectPlayer();
// build-sync-net-lanes-0144 P3: her Navi's voice Player (one per puppet slot, block::kNaviVoice*), on her fairy's sound user.
Player NaviVoicePlayer();
// The held pieces' effect Player (one per puppet, on the piece in `slot`: a key for another slot moves it there).
Player PieceEffectPlayer();
// The piece Player's move to `want` (review-c123-22): while the old piece (still on the puppet) has a key started,
// the kill call for it (one a call, the game's handle kill); then `piece` = `want`, no call. Nothing while a call waits.
std::optional<CoopPuppet::Call> Leave(Player& player, std::uint64_t main_base, std::uint64_t block);
// An end for `name` (effects): stops it if it still plays, and drops it from the queue. A name already waiting
// to end is not added twice; with kEndedMax waiting, an end for a key not started goes first (it stops nothing).
void End(Player& player, std::string name);
// design-nayru-puppet: a received start for the Link's effect user. A key this body has started gets its life renewed
// (its kEffectLongestMs counts from now: a 34 s Nayru's Love sent again every 2 s is never stopped early); it is
// queued as before too, so a key that is no longer played starts again and one still played is not started twice
// (Next: AlreadyPlaying).
void HeardStart(Player& player, std::string name, std::uint64_t at_ms);
// design-nayru-puppet: the body is hidden: nothing waits to start on it, and the kill call for its first started key
// (one a call, as Leave); nothing when every key is stopped or a call waits.
std::optional<CoopPuppet::Call> StopAll(Player& player, std::uint64_t main_base, std::uint64_t block);
// design-nayru-puppet: the held keys (Casting) to start on this shown body now: older than kCarryAfterMs, not a
// Din's Fire key, and on this body neither started, waiting, being started nor known missing from its user. A name
// pushed by a carry is not pushed again for kCarryAfterMs while it waits to play (Player::carried).
std::vector<std::string> CarryNames(const Player& player, const std::vector<Cast>& held, std::uint64_t now_ms);
// Pushes CarryNames on the body's queue (and notes them in Player::carried).
void Carry(Player& player, const std::vector<Cast>& held, std::uint64_t now_ms);
// design-nayru-puppet, once every kHeldCheckMs on a shown body with held keys: a started held key its user no longer
// plays (`playing`) is forgotten, so the next Carry starts it again. Returns whether it is time to read the list.
bool HeldCheckDue(const Player& player, std::uint64_t now_ms);
void ForgetStopped(Player& player, const std::vector<Cast>& held, std::string_view playing, std::uint64_t now_ms);
// Room for one more in a received queue of `max`: drops the OLDEST entry that is not an effect's end (an end
// lost leaves a held effect, the spin charge, on the puppet until kEffectLongestMs); only ends: the oldest.
void MakeRoom(std::vector<Sound>& queue, std::size_t max);

// The next call for this puppet's sounds, if any (one at a time). `playing`
// is what the puppet's user plays now (CoopPuppetSound::Playing), read only
// when a sound is about to start. `debug` logs each start.
std::optional<CoopPuppet::Call> Next(Player& player, Budget& budget, CoopPuppet::Guest& guest,
                                     std::uint64_t main_base, std::uint64_t actor,
                                     std::uint64_t user, std::uint64_t block, std::uint64_t now_ms,
                                     const std::function<std::string()>& playing,
                                     const std::string& who, const Say& say, bool debug);
// The call Next gave was not made (the cave's limit): the sound is lost, the next one goes.
void Dropped(Player& player);
// The puppet is made again (row 319 review): the next Next forgets the old user's assets even when the new actor
// and user reuse the old addresses.
void MadeAgain(Player& player);
// The result (x0) of the call Next gave.
void Finish(Player& player, std::uint64_t result, CoopPuppet::Guest& guest, std::uint64_t block,
            const std::string& who, const Say& say, bool debug);
// Whether `name` is one of the names in a ", "-joined Playing list.
bool AlreadyPlaying(std::string_view playing, std::string_view name);
// Row 707 phase 2: the step names our Link's footstep component emits and the sender relays (host log
// tributoo-20261211-202024: 'FootStep', 'EquipmentNoise_FootStep'); a body that steps by itself plays its own.
inline constexpr std::array<std::string_view, 2> kOwnSteps{"FootStep", "EquipmentNoise_FootStep"};
inline bool OwnStep(std::string_view name) {
    return std::find(kOwnSteps.begin(), kOwnSteps.end(), name) != kOwnSteps.end();
}
// The caller (Director::HeardCall), before Next on a body that steps by itself: its waiting step names go.
inline void DropOwnSteps(Heard& heard) {
    for (const auto name : kOwnSteps) heard.Remove(name);
}

// --- Row 316: her Navi's red (Status_Red) ----------------------------------------------------------------------
// The game's own Navi turns red at low life (AI/Navi.utility.root.ainb in Pack/Actor/Npc_Navi: OneShotASPlay of the
// AS command Mat_Status_Red on the partial MaterialAnim; else OneShotASRemove of that partial's slot). It is a
// material animation (Npc_Navi_Color, the clip Status_Red), not an ELink key, so the Navi keys (piece kNaviPiece)
// never carried it. Sender: while one of our Navi's AS slots plays it, the key kNaviRedKey goes as piece kNaviPiece
// (no protocol change), again every kNaviRedRepeatMs (a late joiner, a reconnect), and an end when it stops or she
// is put away. Receiver: the key is not given to ELink; it turns the red on her player's fairy on (the game's own
// play of Mat_Status_Red, kPlayAs, on the partial MaterialAnim found the game's way) and off (the game's own remove,
// kRemoveAs). The fairy copies carry Navi's own AS file for it (tools/puppet_pack look_items.NAVI_COPY_AS).
// A build before this one plays the key through ELink: its search finds no such key, nothing is shown.
inline constexpr std::string_view kNaviRedKey = "Status_Red";
inline constexpr std::string_view kNaviRedCommand = "Mat_Status_Red";
inline constexpr std::string_view kNaviRedPartial = "MaterialAnim";
inline constexpr std::uint64_t kNaviRedRepeatMs = 2000;
inline constexpr std::uint64_t kNaviRedHoldMs = 5000;  // no start heard this long: the red goes (a lost end)
namespace addr {
// OneShotASRemove's call (its execute, vtable 0x84a0d4b0 slot 39 = main+0x7390c0): (controller, slot,
// w2 = b == 1 ? 3 : (s8)b with b = u8 [controller + kAsBlendKind], s0 = blend frames, < 0 the controller's own).
// It refuses a slot < 0 or >= the slot count. reports/navi-red-316.md (Session 2, item 6).
inline constexpr std::uint64_t kRemoveAs = 0x739630;
inline constexpr std::uint64_t kAsBlendKind = 0x131;
// The game's partial lookup (OneShotASPlay's execute, main+0x201f80): r = [[controller + 0x48] + 0x10], the ASB
// file [r + 8], its partial count s32 [file + 0x24], its string pool file + u32 [file + 0x3c], partial i's name
// at pool + s32 [[r + 0x30] + 16 i]; its command count u32 [file + 0x0c] (the game's Dm_Npc_Navi file: 0).
inline constexpr std::uint64_t kAsResource = 0x48;
inline constexpr std::uint64_t kAsResourceInner = 0x10;
inline constexpr std::uint64_t kAsFile = 0x8;
inline constexpr std::uint64_t kAsPartials = 0x30;
inline constexpr std::uint64_t kAsbCommandCount = 0x0c;
inline constexpr std::uint64_t kAsbPartialCount = 0x24;
inline constexpr std::uint64_t kAsbPool = 0x3c;
}  // namespace addr

// A slot command of our Navi's that is her red.
bool IsNaviRed(std::string_view slot_command);
// The sender's rule: what to send, given whether our Navi is red now (each kTrackEveryMs).
class NaviRedSender {
public:
    std::optional<EffectOut> Step(bool red, std::uint64_t now_ms);

private:
    bool sent_ = false;
    std::uint64_t sent_ms_ = 0;
};
// The calc thread, every kTrackEveryMs: our Navi red now (false: not red, or not out). Puts what Step gives with
// the caught effects (sent next frame).
void NoteOurNaviRed(bool red, std::uint64_t now_ms);

// The receiver's state (one per puppet slot).
struct NaviRed {
    std::uint64_t until_ms = 0;  // red wanted until then (each start heard: now + kNaviRedHoldMs; an end: 0)
    std::uint64_t fairy = 0;     // the fairy the last call was for (a new fairy: her AS starts with no red)
    bool shown = false;          // the fairy plays it (the last call made)
    bool asked = false;          // what the waiting call does
    std::uint64_t unable = 0;    // a fairy with no command or no MaterialAnim partial (the game's file): not asked again
};
void HeardNaviRed(NaviRed& red, bool end, std::uint64_t now_ms);
// The AS controller of an actor (CoopPuppet::addr::kControllerPath), 0 none.
std::uint64_t AsController(CoopPuppet::Guest& guest, std::uint64_t actor);
// The partial's slot as the game finds it; -1 not found or unreadable; -2 the file has no commands.
std::int32_t PartialSlot(CoopPuppet::Guest& guest, std::uint64_t controller, std::string_view partial);
// The next call for the fairy's red, if any: its play or its remove.
std::optional<CoopPuppet::Call> NaviRedNext(NaviRed& red, CoopPuppet::Guest& guest, std::uint64_t main_base,
                                            std::uint64_t fairy, std::uint64_t block, std::uint64_t now_ms);
// The call was made (Finish) or not (Dropped: asked again later).
void NaviRedFinish(NaviRed& red);
void NaviRedDropped(NaviRed& red);

} // namespace CoopLinkSound
