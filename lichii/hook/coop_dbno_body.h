// SPDX-License-Identifier: GPL-3.0-or-later
//
// Down but not out: our downed Link's body, through the game's own systems
// (docs/play-online.md "Down but not out"; coop_dbno.h has the rules).
//
// - Crawl. The player's scheduler AI (Player.scheduler.*.module.ainb) enters a
//   crawlspace by asking its BSA for action verb 234 ("Crawl"); that runs
//   Player.action.crawl (ExecutePlayerCrawl) with its own animation and the
//   PlayerCamera's "Crawl" camera. A downed Link is asked for that verb through
//   the game's own "request action verb" (main+0xc08f0, the wrap of
//   hos_coop_bosses.h), with the scheduler's own asking node. Once the game has
//   taken it, the other actions the game asks for our Link are skipped at that
//   wrap (a hit's reaction no longer stands it up, row 34), except the ones the
//   world forces (kPassVerbs: falling, landing, sliding, swimming, diving, the
//   void, an event, the game's death): those run, and the crawl is asked again
//   once our Link is back on the ground (its next Walk or Wait).
//   The game takes ONE request per slot a frame (row 190; the lifted
//   main+0xc08f0): the BSA keeps a record per slot ([bsa + 0x1c0 + 8 * slot],
//   slots 0-4); a request finds bit 1 of its record's byte +0x7c set and
//   answers 3 (main+0xc1238), else the accept path sets it (|= 0xa, 0 at
//   main+0xc10f4) and the BSA update (main+0xcb9c0) clears it, once a slot.
//   (2 = the slot has no record.) So 3 is never about the verb, the node,
//   the flags or the ground: it says "this slot took a request this frame".
//   The scheduler asks our Link's main slot (Walk / Wait) nearly every frame
//   before our caller runs, so a Crawl asked on top always got 3. While a
//   crawl round is on (lying, no event, not in the air, not really refused,
//   asks left) the game's own requests ON THAT SLOT (except kPassVerbs) are
//   skipped, leaving it free for our Crawl; and in a frame where the game's
//   own request was let through on it (a kPassVerbs verb), nothing is asked:
//   the slot is known busy. A 3 all the same is asked again next frame. A
//   real refusal (any other result) skips nothing. A round is at most
//   kMaxAsks asks; the next one starts on the ground after the world moved
//   our Link (a kPassVerbs verb, or any other move of the game's that ran on
//   the slot: a ladder, an item), else kRetryMs after the last ask and at
//   most kSpotRounds times in a row: a crawl the game does not take where
//   our Link stands is not asked for ever.
//   Up again: the game's "Wait" (40) is asked once (answered 3 when the
//   game's own Walk or Wait took the slot first: that one stands our Link up).
//   The verb values are read from the scheduler modules' selector cases.
// - The adult's pose (row 190, adult). Crawl's clips (Tunnel_*) are in the
//   child's banks only, so an adult in Crawl stood upright and his puppet
//   copied that. The game's own adult AS has the lying start of its own
//   stand-up: the AS command DamageLStandStartPose (kLyingPose, command 62:
//   one clip, Damage_Down_Half_StandUp; the stand-up itself, DamageLStand,
//   command 61, is the one the game's LDamageStandUp (85) and the fairy's
//   revival (Player.event.action.revivalfairystandup) play, its clip picked
//   by the hit's direction, the slope and the item in hand: fix-dbno-adult-
//   pose-0144, at kLyingPose). While our adult Link is
//   in our Crawl, kLyingPose is played on his AS slot 0 at rate 0 through
//   the game's own play call (main+0x2022a0, the puppets' kPlayAs): frame 0
//   is him lying, held. Slot 0 is read every frame and played again when the
//   game played another command on it. Getting up: kStandUpPose (DamageLStand)
//   is played at rate 1 (the game's stand-up from that pose), and the game's own
//   LDamageStandUp (85) is asked, the game's getting up from lying (the
//   game's own requests on our slot are skipped until it is taken, as for the
//   crawl, at most kMaxAsks frames; refused: the game's own Wait stands him
//   up). The others see it through the existing paths: Link puppets copy his
//   bones (coop_pose.h), Character Select puppets play the AS command, frame
//   and rate PLAYER_SAMPLE reads from slot 0 (rate 0: held there too). A
//   child keeps the crawl's own clips; once the game's crawl ended (or could
//   not start) in a down, its lying wait is played on him (kChildLyingPose).
//   Riding (adult only: slot 0's command a horse one): no crawl is asked and
//   nothing skipped while our Link is on a horse (the game's ride goes on,
//   shielded and unseen); the round starts once he is off it.
// - Shield. The game's own named invincibility, as the AI node
//   OneShotLifeSetInvincible gives it (run main+0x8d7520; inputs Bool,
//   InvincibleFlagName, IsNoReaction). IsNoReaction picks the list and so the
//   function: main+0x8d75e0 keeps the no-reaction keys (Life+0x1c60),
//   main+0xb34800 the others (Life+0x1c28); each takes (x0 the Life component,
//   w1 Bool: 1 adds the key, 0 takes it out, x2 -> the name's u32 key). Ours:
//   our own key (kOurKey) in the no-reaction list: a hit takes nothing and
//   plays no reaction. We never touch the other list.
// - Unseen. The game's own perception switch, as the AI node
//   OneShotPerceptionSetEnableOrDisable does it with ApplyToEmitter (run
//   main+0x974a60): main+0x1278e0 (x0 the PerceptionEmitter component
//   [[actor+0x270]+0x328] + 0x20, x1 -> a u32 key, w2 IsEnable) keeps a set of
//   keys that turn the emitter off. Ours goes in while downed, so no enemy or
//   boss in our game perceives our Link (the same perception search picks
//   every enemy's and boss's target) and they go for someone else.
//   Shield and unseen go on while downed and off when up, each only on the
//   component it was put on; the game's own keys are never touched.
// - A downed teammate unseen here too (and any teammate not really here). With the puppets perceived (issue 150:
//   the pack gives each puppet the player's PerceptionEmitter), our game's
//   enemies and bosses would pick a downed (or spectating) teammate's lying
//   puppet: in the enemy's owner's game that is who it goes for, so the downed
//   player's own unseen key alone did not keep enemies off them. The same key
//   goes into that puppet's emitter ([[puppet+0x270]+0x328] + 0x20) while its
//   player is downed or spectating, out when they are up; only on the
//   component it was put on (a remade puppet has a new one). A pack without
//   perception: the puppet has no emitter (0), nothing is called.
//   The same for a teammate who is not really here (PLAYER_STATUS away: paused,
//   in a menu, loading, in their own event or dead; review of perception-on):
//   the enemy's owner would stick to that puppet (the game keeps a target while
//   it is perceived) or attack a talking player mid-event, which the game never
//   does to its own Link in an event. Out again when the bit clears.
// - Heal. The revive's life goes in through the game's own Life step (patch
//   0007) as a negative sum, written as life by the hook (HealInStep; as LifeWrite::heal for bosses);
//   written directly only when the step has not taken it in kHealWaitUs.
//
// The crawl needs Hookshot's action verb wrap (patch 0013) to learn our
// Link's own node: elsewhere no crawl is asked. Solo play never gets here:
// downed exists only in a session.
#pragma once

#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop_boss_native.h"
#include "coop_native_player.h"
#include "coop_puppet.h"

namespace CoopDbno::Body {

namespace addr {
inline constexpr std::uint64_t kComponentBsa = CoopBossNative::addr::kComponentBsa;  // [actor+0x270]+0x188
inline constexpr std::uint64_t kComponentEmitter = 0x328;  // [actor+0x270]+0x328, PerceptionEmitter
inline constexpr std::uint64_t kEmitterKeys = 0x20;        // its set of "off" keys
inline constexpr std::uint64_t kInvincibleNoReaction = 0x8d75e0;  // main+, (life, add, &key): the no-reaction list
inline constexpr std::uint64_t kInvincibleList = 0xb34800;  // main+, the same for the other list (not used: the test's check)
inline constexpr std::uint64_t kEmitterSwitch = 0x1278e0;  // main+, (emitter + 0x20, &key, enable)
inline constexpr std::uint64_t kAsSlotRate = 0xd4;         // an AS slot's rate (f32), as PLAYER_SAMPLE reads it
// Issue 337: our Link's "do action" (what the game's A press would do now). main+0x203b70 writes it each
// frame from the attention target's ActionType (only in some verbs: Walk and Wait yes, the damage verb 134
// no); the crawl's enter (ExecutePlayerCrawl, main+0x27d2bf0) fails at once unless it is Crawl.
inline constexpr std::uint64_t kActorComponents = 0x270;
inline constexpr std::uint64_t kComponentWork = 0x358;    // [actor+0x270]+0x358, the player's work object
inline constexpr std::uint64_t kWorkDoAction = 0x1850;    // u32
inline constexpr std::uint32_t kDoActionCrawl = 14;       // (= the attention ActionType Crawl)
// downed-fp-adult: the game's own 'Crawl' camera. ExecutePlayerCameraSwitcher (update main+0x27bf960, slot 30 of its
// vtable; name getter main+0x27c0900) reads its AI owner's camera state, [[owner+0x270]+0x360]+0x7d0 (u64), and at
// main+0x27bfba8 picks its camera type 4 = its 'Crawl' output (the child's low crawl view; one GameParameter preset
// for both ages) while bit 20 is set (after bits 12, 29 and 19, which win). A downed adult runs no crawl, so the game
// never sets it for him: StepPose sets it while he is held lying and clears it again when he is not.
// crawl-cam-child: nor for a downed child in open ground (owner's 0.12.0 / rc17 play: no low view while he crawls or
// lies). No store of bit 20 to +0x7d0/+0x7d2 is near any of the Player's crawl nodes (crawl-44-8), so the game's own
// crawl does not set it; the child's crawlspace view comes from elsewhere. So StepPose sets it for a downed child too,
// while our Crawl is taken (crawling or laid down); off while spectating, carried (an event) or up.
// crawl-44-8: the owner is the PlayerCamera actor (romfs Pack/Actor/PlayerCamera), NOT our Link. Component slot 0x360
// is read only by the ExecutePlayerCamera* AI nodes (main+0x279eac8..0x27c0870, every one of them) and by camera
// code that reaches the camera through an actor link (main+0xb913e0); the Player's own nodes use slot 0x358
// (ExecutePlayerCrawl main+0x27d2c20), and the owner's rc17f log read our Link's slot 0x360 as 0. So the bit is set
// on the PlayerCamera's component, found on the actor list by name.
inline constexpr std::uint64_t kComponentState = 0x360;   // [camera+0x270]+0x360, the PlayerCamera's state component
inline constexpr std::uint64_t kStateFlags = 0x7d0;       // its u64 flags (the camera's +2000)
inline constexpr std::uint32_t kCrawlCameraBit = 1u << 20;  // camera type 4, 'Crawl'
inline constexpr std::string_view kCameraActor = "PlayerCamera";  // the actor's name (actor+0x260 -> C string)
// The live actor list, as coop_objects.cpp / coop_drops.cpp walk it (docs/objects.md): [main+kActorManagerPtr]
// +0x118 -> lists; head = lists+0x670; node = [node] until head; a node's actor is [node+0x10] (its node at +0x538).
inline constexpr std::uint64_t kManagerLists = 0x118;
inline constexpr std::uint64_t kListHead = 0x670;
inline constexpr std::uint64_t kNodeOwner = 0x10;
inline constexpr std::uint64_t kActorNode = 0x538;
inline constexpr std::uint64_t kActorNameText = 0x260;
inline constexpr std::size_t kMaxActorWalk = 8192;
inline constexpr int kCameraFindFrames = 60;  // a missing PlayerCamera is looked up again at most this often
// Our key for both (the game keys each by a name's hash; any value no game name has).
inline constexpr std::uint32_t kOurKey = 0xC0DB0D01u;
// Our block in guest memory: the action request, the key, the AS play
// request (0x30, as the puppets' kPlayAs one), then the command's name.
inline constexpr std::size_t kBlockKey = CoopBossNative::addr::kRequestSize;
inline constexpr std::size_t kBlockPlay = kBlockKey + 8;
inline constexpr std::size_t kPlaySize = 0x30;
inline constexpr std::size_t kBlockText = kBlockPlay + kPlaySize;
inline constexpr std::size_t kTextSize = 0x20;
inline constexpr std::size_t kBlockDir = kBlockText + kTextSize;  // f32 x3: our steer's direction (patch 0056)
inline constexpr std::size_t kBlockSize = kBlockDir + 0x10;
// Rows 44 + 337 (patch 0056): the game's move + body turn along a direction, (work, &dir, speed s0), and its mover's
// wanted move alone (the same args; speed 0 = a stop). c_266.cpp f_7102e78250, c_053.cpp f_71009352f0.
inline constexpr std::uint64_t kMoveTurn = 0x2e78250;
inline constexpr std::uint64_t kMoverSet = 0x9352f0;
// downed-ledge-0122: the game's own "the world moves Link" checks, (actor[, 0]) -> bool in w0 bit 0. Its next-verb
// judgment main+0x7fb090 (c_046.cpp f_71007fb090, asked by Player.scheduler.wait / walk / fall ...) asks them in
// this order and answers Swim (84) / Fall (33) / Slide (35) (L_71007fb23c -> L_71007fb4d4 / 4dc / 4e4). x0 is the
// Player actor itself (each reads [x0+0x270]+0x358, the work object). Reads only, but for the Fall check's own
// bit 0x8000 in work+0x1c34 (the write the game makes on each such ask).
inline constexpr std::uint64_t kWantsSwim = 0x7f5390;   // c_045.cpp f_71007f5390
inline constexpr std::uint64_t kWantsFall = 0x7f76b0;   // c_046.cpp f_71007f76b0
inline constexpr std::uint64_t kWantsSlide = 0x7f7c80;  // c_046.cpp f_71007f7c80 (x1 = 0, as the judgment)
}  // namespace addr

// Player action verbs (Player.scheduler.*.module.ainb, ExecuteBSASetActionVerb).
namespace verb {
inline constexpr std::int32_t kWalk = 1;
inline constexpr std::int32_t kWaterDive = 18;
inline constexpr std::int32_t kLand = 32;
inline constexpr std::int32_t kFall = 33;
inline constexpr std::int32_t kSlippingDown = 34;
inline constexpr std::int32_t kSlide = 35;
inline constexpr std::int32_t kSlideLand = 36;
inline constexpr std::int32_t kWait = 40;
inline constexpr std::int32_t kLDamageStandUp = 85;  // getting up from lying (Player.scheduler.ldamagestandup)
inline constexpr std::int32_t kSwim = 84;
inline constexpr std::int32_t kPreDie = 141;
inline constexpr std::int32_t kPreAbyss = 156;
inline constexpr std::int32_t kPreEvent = 159;
inline constexpr std::int32_t kCrawl = 234;
}  // namespace verb
// What the world forces on a downed Link: never skipped.
inline constexpr std::array<std::int32_t, 10> kPassVerbs{verb::kFall,     verb::kLand,      verb::kSlippingDown,
                                                          verb::kSlide,    verb::kSlideLand, verb::kSwim,
                                                          verb::kWaterDive, verb::kPreAbyss, verb::kPreEvent,
                                                          verb::kPreDie};
// The lying verb: Crawl for both ages. Both run the same crawl AI (identical
// Player.action/scheduler.crawl modules in the Player_Child and Player_Adult
// packs) and their AS roots have the same commands; the crawl's clips
// (Tunnel_St / Tunnel_Wait / Tunnel_Move_F / Tunnel_Ed / Tunnel_Ed_B) are in
// the child's banks only (Player_Child_03_Animation), so an adult is laid
// down by kLyingPose on top (see the top). An adult was once given the
// game's HugeHit (136) instead: in its proof run (hs-dbno-adult, 2026-11-16)
// the knock-down threw our Link each time it was asked and he ended up away
// from the spot, so it is not used.
// The getting-up verb: the game's Wait for a child (the crawl ends), its
// LDamageStandUp for an adult laid down by kLyingPose (`lying_pose`).
constexpr std::int32_t DownVerb(bool /*adult*/) { return verb::kCrawl; }
constexpr std::int32_t UpVerb(bool lying_pose) { return lying_pose ? verb::kLDamageStandUp : verb::kWait; }
constexpr const char* VerbName(std::int32_t v) {
    return v == verb::kCrawl            ? "Crawl"
           : v == verb::kLDamageStandUp ? "LDamageStandUp"
           : v == verb::kSwim           ? "Swim"
           : v == verb::kFall           ? "Fall"
           : v == verb::kSlide          ? "Slide"
                                        : "Wait";
}
// downed-ledge-0122: the game's own checks for a move of the world (addr::kWantsSwim ...), in the order of its
// next-verb judgment, each with the verb it answers. Player.scheduler.crawl's selector (SelectorPlayerSchedulerCrawl,
// c_248.cpp f_7102b34290) never asks that judgment (its children: Crawl, Wait, Walk, LockOnWait, LockOnMove, nothing
// else): in the game a crawl is inside a tunnel, its walls the only edge. So a downed Link in our Crawl over a ledge or
// in deep water was never asked Fall or Swim; we ask them for him, the way the game's own Walk / Wait would.
struct WorldCheck {
    std::uint64_t function;  // main+
    std::int32_t verb;
};
inline constexpr std::array<WorldCheck, 3> kWorldChecks{WorldCheck{addr::kWantsSwim, verb::kSwim},
                                                        WorldCheck{addr::kWantsFall, verb::kFall},
                                                        WorldCheck{addr::kWantsSlide, verb::kSlide}};
// The adult's lying pose: the game's own AS command, held at frame 0, with no fade-in (CoopPuppet::addr::FadeInFrames:
// at rate 0 the game's default fade from the pose before never finishes, and the adult knelt half way, rc17j).
// fix-dbno-adult-pose-0144 (owner 12-14: "stays in a random pose"): it was DamageLStand, whose tree picks its clip from
// the game's own AS variables (AS/Player_Adult.root.asb, version 0x41b; node table at 0x58d0, 0x24 a node): its root
// (node 0x1ff1) is a tag switch, "Restart" -> Damage_Down_Half_StandUp, else node 0x1fe5's tree, in which node 0x1fdd
// picks by the float DamageStandAngle (blackboard float 24, the direction of the hit that knocked him down: [-45, 45]
// B on his back, [-135, -45] L, [45, 135] R, beyond 135 F face down) and the next ones by the slope (+-30 degrees:
// _U30 / _D30) and the item in hand (_Sword, _Shield, _Bow, _Hook, _Hammer, _Bottle, _LSword). We set none of them,
// so frame 0 was face down, on his back or on a side as the last hit and the ground had it, and a play of the same
// command again (each "held again") took the Restart branch: the Half pose. DamageLStandStartPose (command 62, the
// lying start of that same stand-up) is one clip, Damage_Down_Half_StandUp (node 0x1fef), no selector: the same pose
// every down, on any ground, with any item, on every screen (Character Select puppets play the command by name).
inline constexpr std::string_view kLyingPose = "DamageLStandStartPose";
// Getting up from it: the game's own stand-up command, played on at kPlayRate. The game's LDamageStandUp (85) plays
// this command with skip-if-same, so its node goes on with ours.
inline constexpr std::string_view kStandUpPose = "DamageLStand";
// Whether an AS command is the adult's held lying pose or the stand-up played from it.
constexpr bool AdultLyingCommand(std::string_view command) { return command == kLyingPose || command == kStandUpPose; }
inline constexpr float kHeldRate = 0.0f;
inline constexpr float kPlayRate = 1.0f;
// kStandUpPose plays at kPlayRate on getting up (the first, and again while slot 0 still shows a held one).
inline constexpr int kMaxReleases = 3;
// Whether our Link is laid down by kLyingPose now: an adult, lying, not in
// an event, in our Crawl (taken), not on a horse.
constexpr bool PoseWanted(bool adult, bool lying, bool event, bool crawling, bool riding) {
    return adult && lying && !event && crawling && !riding;
}
// Whether an AS command of our Link's is one of riding a horse (the adult
// AS root's Horse*, AimHorse*, Rideon*, RideOn*, DismountHorse).
bool Riding(std::string_view as_command);
// An actor's AS slot 0 (the command, its frame and rate), as the puppets and
// PLAYER_SAMPLE read it (CoopPuppet::addr::kControllerPath, docs/puppet.md).
struct AsSlot {
    std::string name;
    float frame = 0.0f;
    float rate = 1.0f;
};
// A278 (kicked while down: hearts back, verb 85 taken, and he lay there for good): whether slot 0 still runs at our held
// pose's rate 0. Only the game's play request (kPlayAs, main+0x2022a0: [slot+0xd4] = [request+0x14]) sets a slot's
// rate. The slot play under it (main+0x2028f0), which the Player's own state steps call straight, takes no rate and
// leaves the slot's. So a 'DamageS' of the ground verb between the frame that lets the pose go and our stand-up's play
// (two threads) takes the name off the slot and keeps rate 0, and the DamageLStand that LDamageStandUp then plays
// stands still at frame 0. Every up can meet it, not only a kick.
inline bool HeldRateLeft(const AsSlot& slot) { return slot.rate == kHeldRate; }
// The actor's AS controller ([[[actor+0x270]+0x40]+0x18]+0x18, CoopPuppet::addr::kControllerPath), or 0: the x0 of
// the game's slot play main+0x2028f0 (patch 0059) for that actor.
std::uint64_t ReadAsController(CoopPuppet::Guest& guest, std::uint64_t actor);
std::optional<AsSlot> ReadSlot0(CoopPuppet::Guest& guest, std::uint64_t actor);
// Issue 337: the actor's do action (addr::kWorkDoAction), or nothing (no actor, no work object).
std::optional<std::uint32_t> ReadDoAction(CoopPuppet::Guest& guest, std::uint64_t actor);
// Issue 337 (no offer at KokiriForest_Child FrontDekuTree, and in VolvagiaStage while Link was in LockOnWait):
// the do action is the ActionType of the receiver's pick, main+0x206d80(receiver, 0, -1, -1) (c_011.cpp:35500):
// the receiver ([actor+0x270]+0x158) keeps its targets as a sorted list ([recv+0x30] -> entry pointers, entry[0]
// -> the target record: u16 +0x20 bit 0 = valid, u32 +0x34 = ActionType); the pick walks the range from index
// [recv+0x38] up to the first of [recv+0x3c], [recv+0x40..0x60] that is set (else the count [recv+0x28]) and
// takes the first record whose ActionType is not 0. Read when the game offered no Crawl, so a run says whether
// our CrawlAnchor (ActionType 14) was in that range and what came before it. Not read in mode 2 (u32 +0x108).
namespace attn {
inline constexpr std::uint64_t kComponentReceiver = 0x158;
inline constexpr std::uint64_t kCount = 0x28, kList = 0x30, kStart = 0x38, kEnd = 0x3c, kEndMore = 0x40;
inline constexpr std::size_t kEndMoreSlots = 9;  // +0x40 .. +0x60
inline constexpr std::uint64_t kMode = 0x108;
inline constexpr std::uint64_t kRecordFlags = 0x20, kRecordActionType = 0x34;
inline constexpr std::size_t kMaxEntries = 16;
}  // namespace attn
struct AttentionRange {
    std::int32_t count = 0, start = -1, end = -1;
    std::uint32_t mode = 0;
    std::vector<std::int64_t> types;  // each entry's ActionType from 0 (-1: no record / not valid), at most kMaxEntries
};
std::optional<AttentionRange> ReadAttention(CoopPuppet::Guest& guest, std::uint64_t actor);
// Row 337 root fix (patch 0051, hos_coop_attention_pick.h): the receiver's list entry the pick answers for our downed
// child: the first in the whole list [0, count) (not only category 0) whose entry -> record is valid (+0x20 bit 0) and whose
// ActionType is Crawl (14): our CrawlAnchor's (or a crawlspace mouth's, the same crawl). Nothing when there is none
// (the game's own pick then runs). At most kPickEntries entries are read.
inline constexpr std::int32_t kPickEntries = 64;
using GuestRead = std::function<bool(std::uint64_t address, void* out, std::size_t size)>;
std::optional<std::uint64_t> CrawlEntry(const GuestRead& read, std::uint64_t receiver);
// One line: "mode M, N targets, pick range [S, E): i:type ...", our anchor's type (14) marked.
std::string DescribeAttention(const AttentionRange& r);
// Issue 337: whether an AS command of our child Link's is one of the game's
// own crawl: Crouch / CrouchLockOnMove / CrouchLockOnMoveEnd, the three
// commands of AS/Player_Child.root.asb that play the Tunnel_* clips. A Crawl
// verb "taken" by the BSA is only the crawl when slot 0 shows one of these.
bool CrawlCommand(std::string_view as_command);
// Issue 337, part 2: the three by name. kCrawlMove lies him down and moves him (Tunnel_St, Tunnel_Move_F),
// kCrawlEnd gets him up (Tunnel_Ed, Tunnel_Ed_B), kChildLyingPose is the lying wait (Tunnel_Wait).
// The game's crawl ends by itself as soon as there is room to stand up (ExecutePlayerCrawl's state 4 leaves on
// main+0x301ac50, a shape cast of his standing body): in a tunnel never, in open ground at once. A downed child
// then stood for the rest of the down. So once the game's crawl ran and ended in a down (or could not start:
// no offer in kOfferWaitReads frames, or kMaxFalseStarts false starts), the child is laid down the way the
// adult is: our Crawl holds the slot and the game's own kChildLyingPose is played on his AS slot 0 through
// the game's play call (at kPlayRate: the clip is the game's lying wait), played again whenever slot 0 shows
// anything else. The crawl's own get-up (kCrawlEnd) is left to finish first: its node waits for that clip's end.
inline constexpr std::string_view kChildLyingPose = "Crouch";
inline constexpr std::string_view kCrawlMove = "CrouchLockOnMove";
inline constexpr std::string_view kCrawlEnd = "CrouchLockOnMoveEnd";

// Issue 337: the game enters its crawl from a CrawlAnchor's attention (the
// actor at each crawlspace mouth: AttentionSender ClientParam "Crawl",
// ActionType Crawl, child only by Sequence_IsChildhood). The verb alone is
// taken by the BSA but does not crawl. So a downed child gets the game's own
// CrawlAnchor, made by the copy director (coop_spawn.h, a real actor, never
// sent), kAnchorAhead in front of him and facing him, the way a mouth's
// anchor faces an arriving Link (the scenes' anchors: +Z out of the tunnel).
// Moved with him each frame; deleted when he is up, in an event, or adult
// (an adult has no crawl: the anchor's check is childhood only).
inline constexpr std::string_view kAnchorActor = "CrawlAnchor";
inline constexpr float kAnchorAhead = 0.3f;
// The copy director's key: kAnchorKey + the down's number (a key it made once
// is never made anew), remade after it went by itself (a scene load) up to
// kAnchorRemakes times.
inline constexpr std::uint64_t kAnchorKey = 0x337c0000'00000000ull;
inline constexpr std::uint8_t kAnchorRemakes = 8;
struct AnchorSpot {
    std::array<float, 3> position{};
    CoopPuppet::Mat3 rotation{1, 0, 0, 0, 1, 0, 0, 0, 1};  // rows, a turn about Y only
    std::uint32_t down = 0;  // SetAnchor numbers each new one (none before it)
    bool operator==(const AnchorSpot&) const = default;
};
// Where the anchor goes for our Link at `link` turned by `rows` (his actor's
// rotation rows; +Z is his front), or nothing when no anchor is wanted.
std::optional<AnchorSpot> AnchorFor(bool lying, bool event, bool adult, const std::array<float, 3>& link,
                                    const CoopPuppet::Mat3& rows);
// The frame sets it, the copy director's feeder (coop_spawn) reads it.
void SetAnchor(std::optional<AnchorSpot> spot);
std::optional<AnchorSpot> Anchor();
// Issue 337: the copy director (coop_spawn, at "is actor") says the anchor of down `down` is a live actor. The
// game reads a Crawl ask against the CrawlAnchor's attention, so a child's Crawl is asked only once the anchor of
// this down is live (asked before it, verb 234 was taken and slot 0 stayed DamageS: run crawl-337-2-r2).
void AnchorLive(std::uint32_t down);
// The anchor of the current down is a live actor (a down with no anchor wanted: false). A child's Crawl waits
// only while an anchor is wanted and not live (no anchor wanted, e.g. no rotation read: asked as before).
bool AnchorReady();
constexpr bool Passes(std::int32_t v) {
    for (const std::int32_t p : kPassVerbs) {
        if (p == v) {
            return true;
        }
    }
    return false;
}

// A raise of our Link's life (a revive, a respawn) for the Life step: given
// as a negative sum, which the hook writes to the life itself (the game clamps
// a negative sum to 0: CoopActorEvents::HealInStep, review-b212-2); the frame
// writes it directly when the step has not within kHealWaitUs (it skips frames
// with no life value).
inline constexpr std::uint64_t kHealWaitUs = 250'000;

constexpr std::int32_t Raised(std::int32_t life, std::int32_t sum, std::int32_t to) {
    return to >= 0 && life - sum < to ? life - to : sum;
}

class Raising {
public:
    // The frame: raise to `to` from now (a new ask replaces an old one).
    void Start(std::int32_t to, std::uint64_t now_us) noexcept;
    // The frame, each frame: the life to write directly now (the step did not
    // take it in time), once; nothing while waiting or when done.
    std::optional<std::int32_t> Frame(std::optional<std::int32_t> life, std::uint64_t now_us) noexcept;
    void Drop() noexcept;
    // The Life step (any game thread): the life to raise to, or -1.
    std::int32_t Peek() const noexcept { return to_.load(std::memory_order_acquire); }

private:
    std::atomic<std::int32_t> to_{-1};
    std::uint64_t since_us_ = 0;
};

// Issue 150 + review-owner5c-u3-r2: player n's body that enemies see here, for their unseen (Crawl::SetPuppetActor):
// the director's LiveSeenActor(n) (`seen`: the drawn copy or look donor with perception, never the parked real
// Player a donor stands in for) while it is still a live slot's actor. Never looked up by slot number: slot n is the
// parked real Player while their donor (kDonorBase + n) is shown, so its emitter was turned off and the donor's not.
inline bool LiveBody(std::uint64_t actor, const std::vector<CoopPuppet::Director::SlotView>& slots) {
    if (actor == 0) return false;
    for (const auto& slot : slots) {
        if (slot.actor == actor && slot.phase == CoopPuppet::Phase::live) return true;
    }
    return false;
}
inline std::uint64_t SeenBodyOf(std::uint64_t seen, const std::vector<CoopPuppet::Director::SlotView>& slots) {
    return LiveBody(seen, slots) ? seen : 0;
}
// fix-darklink-nonowner-idle-0152: player n's real Player here, shown or parked (Wanted::unseen_reals); 0: none live.
inline std::uint64_t RealBodyOf(std::uint8_t number, const std::vector<CoopPuppet::Director::SlotView>& slots) {
    for (const auto& slot : slots) {
        if (slot.number == number && slot.actor != 0 && slot.phase == CoopPuppet::Phase::live &&
            CoopNativePlayer::IsPlayerActor(slot.actor_name)) {
            return slot.actor;
        }
    }
    return 0;
}

// Our Link's crawl, shield and unseen. Want() from the frame; Skip() from the
// action verb wrap (a game thread); Next() from the calc-thread caller.
class Crawl {
public:
    struct Wanted {
        bool lying = false;          // downed (or spectating): crawl, shielded, unseen
        bool event = false;          // our Link in an event: the event drives it
        bool shielded = false;       // design-pause-run-v2 rule 1: held by an event while the world runs (+ tail):
                                     // the same shield key as lying (one writer), nothing else of the body
        bool adult = false;          // our Link is Player_Adult (the same Crawl, laid down by kLyingPose)
        bool spectating = false;     // bled out, the camera watches a player still up (lying stays on): no Crawl view
        std::uint64_t actor = 0;     // our Link (the AS pose; 0: none)
        std::uint64_t bsa = 0;       // our Link's BSA component (0: none)
        std::uint64_t life = 0;      // our Link's Life component (0: none)
        std::uint64_t emitter = 0;   // our Link's PerceptionEmitter component (0: none)
        // Teammates downed, spectating or away (UnseenWhy): their puppets in
        // our game are unseen too. `why` goes into the log line.
        struct Unseen {
            std::uint8_t number = 0;
            std::string why;
        };
        std::vector<Unseen> unseen_puppets;
        // fix-darklink-nonowner-idle-0152: the players whose REAL PLAYER here is unseen too, while the mirror boss
        // (Dark Link) is: his brain picks its target by perception, once, and the pack gives a real Player copy the
        // player's emitter as well (native_copy.py), so in one game he took another player's copy, parked or not, and
        // never our Link. The puppet's own key (above) is never on a real Player. Every other boss: as before.
        std::vector<std::uint8_t> unseen_reals;
    };
    void Want(const Wanted& w);
    // Player n's body enemies see in our game (0: none). The calc thread, as Next (the module: SeenBodyOf on the
    // puppet director's LiveSeenActor and slots). `live`: that actor is still one of the director's live slots (its
    // components not freed), so a body that stopped being the shown one (review-owner5c-u3-r2: donor <-> real
    // Player <-> fresh spare) gets our key taken out of it; none: such a body is taken as gone.
    using PuppetActor = std::function<std::uint64_t(std::uint8_t number)>;
    using ActorLive = std::function<bool(std::uint64_t actor)>;
    void SetPuppetActor(PuppetActor find, ActorLive live = {});
    // Player n's real Player here, shown or parked (0: none), for Wanted::unseen_reals (the module: RealBodyOf).
    void SetRealActor(PuppetActor find);
    // Any thread (row 177): player n's puppet is unseen in our game now (Wanted::unseen_puppets).
    bool PuppetUnseen(std::uint8_t number) const;

    // design-trial-seats-0145 S2: a split-screen seat's downed body, in a list beside our Link (not a second Crawl):
    // the lying pose by age held on its AS slot 0 (an adult's kLyingPose at kHeldRate, a child's kChildLyingPose: the
    // game's own plays of anything else on that slot are skipped, SkipPlay / SkipSlotPlay), the game's named
    // invincibility and our PerceptionEmitter key, as our Link's (Step). No crawl, no CrawlAnchor, no camera bit, no
    // steer. Up: an adult's held pose is played on as the game's stand-up (kStandUpPose, the clip LDamageStandUp
    // plays; the verb itself needs the seat's own asking node, which only our Link's requests teach); a child's is let
    // go (the game's own plays from that frame). The seats' frame (calc thread) names every seat in play each frame; a
    // seat no longer named left play (its Player and its components are gone with it).
    static constexpr int kMostSeatBodies = 3;   // (CoopLocalInput::kMostExtra)
    struct SeatBody {
        int seat = 0;                // 1 to kMostSeatBodies
        std::uint8_t number = 0;     // its roster number (the log)
        std::uint64_t actor = 0;     // its Player (0: none read)
        std::uint64_t life = 0;      // its Life component (0: none)
        std::uint64_t emitter = 0;   // its PerceptionEmitter component (0: none)
        bool adult = false;
        bool lying = false;          // downed or spectating
    };
    void WantSeats(const std::vector<SeatBody>& seats);
    // A seat is still held by us: lying, posed, or one of our keys still on its components (the seats' frame names it
    // up until this is false, also after the run).
    bool SeatsHeld() const;
    // The Player whose slot-0 plays are skipped for seat k now (0: none). For tests and the log.
    std::uint64_t SeatHeldActor(int seat) const noexcept {
        return seat >= 1 && seat <= kMostSeatBodies
                   ? seat_held_actor_[static_cast<std::size_t>(seat - 1)].load(std::memory_order_acquire)
                   : 0;
    }

    // A request the game makes on any BSA; true: skip it (our downed Link in
    // the game's Crawl, any verb but Crawl and kPassVerbs, not our own call).
    // Learns our Link's own asking node.
    bool Skip(std::uint64_t bsa, const CoopBossNative::Request& request, bool own);
    // Our Link's own ask as Skip learnt it from this Link (its scheduler's node, main slot and flags); nothing until
    // his first Walk / Wait, and again from the moment he is another Link (Want) or torn down (EndGoneLink). The one
    // copy: whoever asks a verb of our Link reads it here and keeps none (fix-stale-ai-node-new-link-0152).
    struct OwnAsk {
        std::uint64_t bsa = 0;
        std::uint64_t node = 0;
        std::int32_t slot = 0;
        std::uint16_t flags = 0;
    };
    std::optional<OwnAsk> LinkAsk() const;
    // Whether `bsa` is our Link's (no lock; the wrap reads a request only then).
    bool IsOurs(std::uint64_t bsa) const noexcept {
        return bsa != 0 && bsa == bsa_.load(std::memory_order_acquire);
    }
    // Our Link's BSA component as the last Want named it (0: none). Any thread (the play-test state reads its verb).
    std::uint64_t OurBsa() const noexcept { return bsa_.load(std::memory_order_acquire); }

    // The next game call (CoopCallers::Caller).
    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t now_ms, std::uint64_t main_base);

    struct Counts {
        std::uint64_t skipped = 0;     // the game's own requests skipped while crawling
        std::uint64_t passed = 0;      // kPassVerbs let through while crawling
        std::uint64_t asked = 0;       // our Crawl / Wait requests made
        std::uint64_t refused = 0;     // ... that the game really refused (result not 0 and not kSlotBusy)
        std::uint64_t busy = 0;        // ... answered kSlotBusy: the slot had taken a request this frame
        std::uint64_t held_back = 0;   // frames nothing was asked: the game's own request ran on the slot
        std::uint64_t rounds = 0;      // crawl rounds started
        std::uint64_t cleared = 0;     // the game's own requests skipped to free the slot for our Crawl
        std::uint64_t shield_on = 0;   // our invincibility put on
        std::uint64_t unseen_on = 0;   // our emitter key put in
        std::uint64_t puppets_unseen_on = 0;  // ... into a downed teammate's puppet's emitter
        std::uint64_t poses = 0;       // kLyingPose played held on our adult Link (again: the game played another)
        std::uint64_t releases = 0;    // ... played on at kPlayRate (getting up)
        std::uint64_t riding = 0;      // frames lying on a horse (no crawl asked)
        std::uint64_t game_crawl = 0;  // frames a child's slot 0 showed the game's own crawl (issue 337)
        std::uint64_t crawl_ended = 0; // downs in which the game's crawl ran and ended by itself (issue 337)
        std::uint64_t lie_downs = 0;   // downs a child was laid down by kChildLyingPose (any reason)
        std::uint64_t late_offers = 0; // downed-move-0130: a laid-down child given back to the game's late Crawl offer
        std::uint64_t child_poses = 0; // kChildLyingPose played on our child Link (again: slot 0 showed another)
        std::uint64_t ground_moves = 0;   // the game's Walk / Wait let through for a Link held in a lying pose
        std::uint64_t kept_crawling = 0;  // the game's "room to stand up" answered "no room" (NoRoom, patch 0046)
        std::uint64_t plays_skipped = 0;  // the game's own slot-0 plays skipped on a Link held in a pose (SkipPlay, 0049)
        std::uint64_t crawl_picks = 0;    // the game's attention pick answered with the Crawl entry (PickCrawl, 0051)
        std::uint64_t crawl_turns = 0;    // frames the crawl's axis was turned toward the stick (TurnAxis, 0055)
        std::uint64_t steers = 0;         // frames our held lying Link was moved along the stick (StepSteer, 0056)
        std::uint64_t steer_stops = 0;    // ... and steers ended by a stop
        std::uint64_t still_holds = 0;    // frames our held lying Link was kept still, the stick let go (adult-slide)
        std::uint64_t crawl_camera = 0;   // frames the Crawl camera bit was wanted for our downed Link (CrawlCamera)
        std::uint64_t crawl_camera_set = 0;  // switcher updates that set it (SwitcherCamera, patch 0064: it was off)
        std::uint64_t up_leftovers = 0;   // row 329: stand-ups asked because our Crawl was still his action after up
        std::uint64_t up_holds = 0;       // row 329: holds of ours found still set after up (and let go)
        std::uint64_t world_checks = 0;   // downed-ledge-0122: the game's own Swim / Fall / Slide checks called
        std::uint64_t world_moves = 0;    // ... a yes, its verb asked for our crawling Link and taken
        std::uint64_t seat_poses = 0;     // design-trial-seats-0145 S2: a seat's lying pose played (again: another play)
        std::uint64_t seat_plays_skipped = 0;  // ... the game's own slot-0 plays skipped on a seat held lying
        std::vector<std::int32_t> skipped_verbs;  // the first distinct ones (the log)
    };
    Counts Totals() const;
    // Log lines since the last call.
    std::vector<std::string> TakeNotes();
    // Any thread (issue 337): our lying child's slot 0 shows the game's own
    // crawl now (CrawlCommand): the pad then gives the game the full stick.
    bool GameCrawl() const noexcept { return game_crawl_.load(std::memory_order_acquire); }
    // A game thread (patch 0046's wrap of main+0x301ac50, hos_coop_crawl.h; 0.13.0 downed-move): the game's crawl
    // asks whether `actor` has room to stand up; true would end it (its state 4 -> 5, the get-up). True here = answer
    // "no room" for this call: `actor` is our Link, lying, in no event, a child (the crawl's clips are the child's)
    // and our Crawl taken. So the game's crawl lasts the down where a standing body fits (open ground: it ended at
    // once, and the downed child lay still in kChildLyingPose with no movement and no crawl camera). Up again
    // (revived, bled out, rules off) or any other actor: the game's own check.
    bool NoRoom(std::uint64_t actor);
    // A game thread (patch 0049's wrap of the game's AS play request main+0x2022a0, hos_coop_pose_play.h; 0.13.0
    // downed-move root fix): the game asks to play `command` on `slot` of `actor`. True here = skip it as played
    // (the request's own "already playing" answer): `actor` is our Link held in a lying pose (an adult's kLyingPose,
    // a child's kChildLyingPose: held_actor_), the slot is 0 and the command is not the held pose itself
    // (DamageLStand for an adult, Crouch for a child) nor a horse's.
    // The game's ground verbs (kWalk 1 / kWait 40, let through by Skip so they read the stick) then move him without
    // playing their Wait / Walk / Run over the pose: before, StepPose played the pose again every frame the game had
    // played its own (3385x in run-182cd53b), and the game's Wait won on screen (he stood, flickering).
    // Any other actor, slot or time: the game's own play. Lock-free unless `actor` is the held one.
    bool SkipPlay(std::uint64_t actor, std::int32_t slot, std::string_view command);
    // The Link whose slot-0 plays SkipPlay skips now (0: none). For tests and the log.
    std::uint64_t HeldActor() const noexcept { return held_actor_.load(std::memory_order_acquire); }
    // Row 44 root fix (patch 0059's wrap of the game's slot play main+0x2028f0, hos_coop_pose_slot.h; a game thread):
    // every AS play reaches that function (x0 the AS controller, x1 the command's name, w2 the slot), also the plays
    // that never pass 0049's or 0057's request: the Player's own state steps call it straight (main+0x2681830,
    // main+0x2681970, ...), so in rc17f SkipPlay was never reached and a held downed Link stood upright on screen
    // ('LockOnWait' for a child, 'DamageS' for an adult) every frame. True = skip it as played, as SkipPlay answers:
    // `controller` is our held Link's (held_controller_), the slot 0. Lock-free unless the controller is the held one.
    bool SkipSlotPlay(std::uint64_t controller, std::int32_t slot, std::string_view command);
    // The held Link's AS controller (0: none held, or not read). For tests and the wrap.
    std::uint64_t HeldController() const noexcept { return held_controller_.load(std::memory_order_acquire); }
    // Row 337 root fix (patch 0051's wrap of the game's attention pick main+0x206d80, a game thread): the game's pick
    // takes only category 0 of the receiver's sorted list, so a target sorted before our CrawlAnchor (the Deku Tree's
    // Talk, the other player) hid it: no Crawl offer, no crawl, no crawl camera, and the child was laid down still
    // (runs at KokiriForest_Child FrontDekuTree; one offer in VolvagiaStage with nothing else near). For our downed
    // child's receiver (lying, no event, a child, this down's anchor wanted) and the arguments (0, -1, -1), the pick
    // answers the list's Crawl entry (CrawlEntry), so the game's do action reads Crawl and its crawl's enter finds the
    // anchor. Anything else (another receiver, other arguments, no Crawl entry): nothing, the game's own pick.
    // Lock-free unless `receiver` is ours.
    std::optional<std::uint64_t> PickCrawl(std::uint64_t receiver, std::uint64_t mask, std::uint32_t a2,
                                           std::uint32_t a3, const GuestRead& read);
    // Our downed child's attention receiver while PickCrawl answers for it (0: none). For tests and the log.
    std::uint64_t PickReceiver() const noexcept { return pick_receiver_.load(std::memory_order_acquire); }

    // Rows 44 + 337 (patch 0055's wrap of the crawl's move step main+0x27d3640, hos_coop_crawl_turn.h; a game thread):
    // the game's crawl moves Link by Tunnel_Move_F/B's root motion along the axis its enter wrote ONCE (node +0x6c,
    // from the anchor's facing: a tunnel is straight), and its main+0x2e78250 turns his body to that axis every frame
    // (main+0x9318e0 builds a look matrix from it, main+0x930b60 sets the body's turn toward it). The game has no turn
    // input, so a downed child crawled only straight on. TurnAxis turns that axis toward the stick (camera-relative,
    // the screen's sides, CoopEnemyForms::StickOnGround): the game's own step then crawls him and turns his body along it.
    // The line the stick points along is taken with the sign nearest the axis (stick back = the game's back crawl,
    // never a half turn), turned at most kCrawlTurnRadPerS; the axis keeps its height part and its length.
    // Nothing (the axis stays): the stick inside kCrawlTurnDeadZone or not a number, a horizontal axis of no length.
    // Pure.
    static std::optional<std::array<float, 3>> TurnedAxis(const std::array<float, 3>& axis, float stick_yaw,
                                                          float stick_length, double dt_s);
    // Our design value (no game turn rate exists for a crawl: a tunnel is straight): 120 degrees a second; the body
    // follows at the game's own turn (main+0x930b60). A step longer than kCrawlTurnMaxStepS (a stall) counts as it.
    static constexpr float kCrawlTurnRadPerS = 2.0943951f;
    static constexpr double kCrawlTurnMaxStepS = 1.0 / 15.0;
    static constexpr float kCrawlTurnDeadZone = 0.25f;  // the stick's length below which the axis stays
    // A stick more than this from the axis (within 60 degrees of straight back) is the back crawl; less, even
    // square to it, turns toward the stick (our design value: sideways is the turn input and is never a tie).
    static constexpr float kCrawlBackRad = 2.0943951f;  // 120 degrees
    // The crawl's state that moves (f_71027d2fb0's state 4: Tunnel_Move_F/B; c_229.cpp f_71027d3640).
    static constexpr std::uint32_t kCrawlMoveState = 4;
    // A stick noted longer ago than this is not used (the pad stopped: a pause, a load).
    static constexpr std::uint64_t kCrawlStickFreshUs = 200'000;
    // Any thread (the downed pad, coop_dbno_game OnPad): our Link's left stick, -1..1 each (y up = forward).
    // `camera_stick`: the right stick is held, so the player turns the camera (issue 620).
    void NoteStick(float x, float y, std::uint64_t now_us, bool camera_stick = false);
    struct StickNow {
        float x = 0;
        float y = 0;
    };
    // The stick noted within kCrawlStickFreshUs of now_us, or nothing.
    std::optional<StickNow> FreshStick(std::uint64_t now_us) const;
    // Our Link while the game's own crawl runs on him (a downed child, our Crawl taken, slot 0 the game's crawl),
    // else 0: the wrap's one compare for every other crawl. Lock-free.
    std::uint64_t TurnActor() const noexcept { return turn_actor_.load(std::memory_order_acquire); }
    // The axis to write for the crawl node of `actor` in `state` with `axis` now, or nothing (the game's own axis):
    // `actor` is our downed child (lying, no event, our Crawl taken, the game's crawl in slot 0), the state is
    // kCrawlMoveState and `ground` is the stick on the ground (StickOnGround: yaw, length) from a usable camera.
    struct Ground {
        float yaw = 0;
        float length = 0;
        float view = 0;  // the camera's own yaw (the stick straight ahead): the log's (PushTurn)
    };
    // Issue 620: one push of the stick on our downed Link, from leaving the dead zone to going back into it. Frames with
    // no step between (his crawl held up at a wall or a friend, no camera) are the same push for kPushGapUs. Pure.
    struct Push {
        // This frame is of a push: the one before goes on, or a new one begins (let go, the gap, another `id`).
        void Frame(const Ground& now, std::uint64_t now_us, std::uint32_t id);
        void End() { on = false; }

        // The steer. In child Link's crawl the low view turns with him, so a stick held to a side, read against the
        // view drawn now, was never reached: he went round for as long as it was held (a play test: Link -362 degrees,
        // the camera -350). So with `keep` the stick is read against the view the push began with. A stick moved more
        // than kPushTurnRad from where it was then takes the view of now, and that place is where it is measured
        // from next (never from the frame before: a slow roll takes it too). Not `keep`: the view drawn now.
        Ground Steer(const Ground& now, bool keep);

        // The log: how far he and the camera turned in this push. Both are summed step by step, since a camera that
        // went once round shows the angle it began with. True once a push, when he is past kSpinRad with `heading`.
        // The camera turned as well: the view went with him. It did not: the player's thumb went round.
        bool Turned(float heading, const Ground& now);

        bool on = false;
        std::uint32_t push_id = 0;
        std::uint64_t last_us = 0;
        bool kept = false;      // `view` and `view_stick` are taken
        float view = 0;         // the camera's yaw the stick is read against
        float view_stick = 0;   // the stick from the camera's ahead when it was taken, right positive
        bool summed = false;    // the log's: `last_heading` and `last_view` are this push's
        float last_heading = 0;
        float last_view = 0;
        float turned = 0;       // radians, signed, since the push began
        float view_turned = 0;
        float stick_start = 0;
        float stick = 0;
        bool noted = false;     // this push has its line
    };
    static constexpr float kPushTurnRad = 0.523598776f;  // 30 degrees
    static constexpr float kSpinRad = 6.28318531f;
    static constexpr std::uint64_t kPushGapUs = 500'000;
    std::optional<std::array<float, 3>> TurnAxis(std::uint64_t actor, std::uint32_t state,
                                                 const std::array<float, 3>& axis, std::optional<Ground> ground,
                                                 std::uint64_t now_us);

    // Rows 44 + 337, a downed Link held lying (an adult in kLyingPose, a child in kChildLyingPose: held_actor_,
    // patch 0056, hos_coop_steer_move.h). Held lying, the game's own Walk/Wait plays are skipped (patch 0049), and the
    // game's ground move follows the playing clip's root motion (main+0x973520 -> main+0x9340f0): the held pose has
    // none, so nothing moved him ("plays the crawl animation but cannot move"). The game's own move + body turn along a
    // direction is main+0x2e78250(Player work [[actor+0x270]+0x358], &dir f32x3, speed s0), the call the child's crawl
    // moves with (c_229.cpp f_71027d3640 state 4): main+0x9352f0 stores the wanted direction (mover +448, normalised)
    // and speed (x 60 per second, mover +472, capped at main+0x3e41004 = 0.926), main+0x9318e0 + main+0x930b60 turn
    // the body to the direction. The game's own nodes write the same mover (a stop: speed 0, f_71026b20d0), in any
    // order with our caller, so while we steer the wrap of main+0x9352f0 skips every write for our Link's work but
    // ours (SkipMove), and a steer's end is one stop through the same mover (speed 0).
    // adult-slide-0130 (rc17n: a downed adult slid ~5 m/s across Hyrule Field with no stick): held lying, his mover is
    // ours on EVERY frame, not only while the stick is pushed. The stick let go, our own call is the mover at speed 0
    // (main+0x9352f0, our direction block), and SkipMove keeps skipping the game's own writes for him. Else the game's
    // nodes still moved him: the adult's taken Crawl (verb 234, no adult clips) moves Link along slot 0's root motion
    // when it is over the game's threshold (c_229.cpp f_71027d3640 L_71027d37b4: main+0x973520 -> main+0x9352f0) or
    // walks him toward its start point (L_71027d3800), and slot 0 is the held DamageLStand at full weight since
    // crawl-adult-pose (fade-in 0).
    struct Steer {
        std::array<float, 3> dir{};  // on the ground, length 1
        float speed = 0;             // per frame (the mover's own x 60)
    };
    // The move for the stick on the ground (StickOnGround: yaw as Pad::camera_yaw, length 0..1), or nothing (inside
    // kCrawlTurnDeadZone, not a number). Pure.
    static std::optional<Steer> SteerFor(float stick_yaw, float stick_length);
    // crawl-44-turn (A's crawl design): the held steer's move along a heading, as the game's crawl turns (TurnAxis).
    // The first stick of a down sets the heading (`heading` empty: it becomes the stick's direction). Then any stick
    // off it, back too, turns the heading toward the stick at most kCrawlTurnRadPerS (dt_s capped at
    // kCrawlTurnMaxStepS) while he moves along it (dir = heading): the game's move + turn faces his body along his
    // move, so a back move along -heading turned him round anyway (crawl-44-6, rc17d). Nothing (the heading stays):
    // inside kCrawlTurnDeadZone, not a number. Pure.
    static std::optional<Steer> SteerAlong(std::optional<std::array<float, 3>>& heading, float stick_yaw,
                                           float stick_length, double dt_s);
    // Our design value (the game has no lying move; its crawl's speed is the child clip's root motion): 1 m/s at a
    // full stick, the slow crawl docs/play-online.md promises. The mover's own frame is 1/60 s (its x 60).
    static constexpr float kSteerMetresPerS = 1.0f;
    // Any thread (the downed pad): the stick on the ground from the camera, given the stick (-1..1, y up = forward).
    using GroundOf = std::function<std::optional<Ground>(float x, float y)>;
    void SetGroundOf(GroundOf ground);
    // Patch 0056's answer, lock-free (a game thread; main+0x9352f0 runs for every mover): skip the game's own
    // move write `work`, `dir` (its x0, x1) because it is our steered Link's and not our own call.
    // A steer not renewed within kSteerFreshUs is not ours any more (the callers stopped: a load, a pause), so a
    // mover reusing that work's memory is never skipped.
    bool SkipMove(std::uint64_t work, std::uint64_t dir, std::uint64_t now_us) const noexcept {
        const std::uint64_t ours = steer_work_.load(std::memory_order_acquire);
        if (ours == 0 || work != ours || dir == steer_dir_.load(std::memory_order_acquire)) {
            return false;
        }
        const std::uint64_t at = steer_at_us_.load(std::memory_order_acquire);
        return now_us >= at && now_us - at <= kSteerFreshUs;
    }
    static constexpr std::uint64_t kSteerFreshUs = 100'000;
    // Our steered Link's work (0: none): the tests and the log.
    std::uint64_t SteerWork() const noexcept { return steer_work_.load(std::memory_order_acquire); }
    // Whether the hello saw patch 0056 (without it the steer is not asked: the game's stops would cancel it).
    void SetSteerWrapped(bool on) noexcept { steer_wrapped_.store(on, std::memory_order_release); }
    // cam-shake-0131 (patch 0064, wrap 41): the PlayerCamera switcher's update (main+0x27bf960, x0 its node), on the
    // game's thread right before it reads its owner's flags word (main+0x27bfba8). The game rebuilds that word every
    // frame (owner-final3 B: 2618 of 2619 frames found bit 20 cleared again), so a set from the present thread landed
    // before or after the read by chance and the view flipped between Crawl and the normal camera: the camera shook.
    // Here bit 20 is set on the very word the switcher reads, only while CrawlCamera wants it there. True: set.
    bool SwitcherCamera(CoopPuppet::Guest& guest, std::uint64_t node);
    // Whether the hello saw patch 0064 (without it the Crawl view is not asked: no write from the present thread).
    void SetCameraWrapped(bool on) noexcept { camera_wrapped_.store(on, std::memory_order_release); }
    // The flags address the wrap sets the bit at (0: none): the tests and the log.
    std::uint64_t CameraWant() const noexcept { return camera_want_.load(std::memory_order_acquire); }

    // Ask again at most this often while lying and not known to crawl.
    static constexpr std::uint64_t kAskEveryMs = 500;
    static constexpr int kMaxAsks = 6;  // then left until our Link's next Walk/Wait (see kRetryMs)
    // Issue 337 (a child with this down's CrawlAnchor): a taken Crawl whose crawl is not in slot 0 after this
    // many frames gives the slot back to the game and waits for its next offer; at most kMaxFalseStarts in a
    // row a down (a crawl that ran in between starts the count again).
    static constexpr int kCrawlStartReads = 30;
    static constexpr int kMaxFalseStarts = 3;
    // Issue 337, part 2: a downed child the game offers no Crawl for this many frames is laid down by
    // kChildLyingPose (180: the patience of the game's own crawl, the timers of ExecutePlayerCrawl's states
    // 0, 1 and 2). kCrawlEnd's clip is over when its frame stood still for kEndStallReads reads.
    static constexpr int kOfferWaitReads = 180;
    // downed-move-0130 (rc17b game-out-B :12900 / :13011): the anchor can get into the receiver's list after the
    // kOfferWaitReads wait (he slid there), and the game then offers Crawl. A child laid down only because no offer
    // came (never after a crawl that ran) is given back to that late offer, as a false start gives the slot back:
    // the game's verbs run one frame, then Crawl is asked on the offer. At most kMaxLateOffers times a down.
    static constexpr int kMaxLateOffers = 1;
    static constexpr int kEndStallReads = 2;
    // Any thread: our child is laid down by kChildLyingPose in this down (the log, the tests).
    bool LaidDown() const;
    // A round that ended refused (or out of asks) on the spot starts again on
    // the ground only this long after its last ask (moved by the world: at once).
    static constexpr std::uint64_t kRetryMs = 5000;
    // ... and at most this many rounds in a row with no move between (then
    // only a move of our Link, an event or getting up starts another).
    static constexpr int kSpotRounds = 3;
    // The request's result when the slot already took one this frame.
    static constexpr std::uint64_t kSlotBusy = CoopBossNative::addr::kActionSlotBusy;
    // Row 329 ("revived, stuck in place": a revived Link who cannot move until a reload) + player-ideas item 3
    // (a revive is watched through to the end, and what the down left behind is cleared). Our Crawl (verb 234) holds
    // our Link's main action slot for the whole down (the adult has no crawl clips: it only holds the slot; a laid
    // down child's crawl node ended or never started). Getting up was left to ONE ask (Wait, or the adult's
    // LDamageStandUp), and to no ask at all when the game's own request ran on the slot that frame (held_back_: any
    // request, also one the BSA refused) or the stand-up was refused: whether the action really left our Crawl was
    // never read. If it did not, the game's crawl node with no anchor and no clips kept him where he lay.
    // The after-up watch: from the up of a down in which our Crawl was taken, for kUpWatchReads frames (not counted
    // while an event drives him), once kUpSettleReads frames have passed (the game's own stand-up has its frames),
    // our Link's main action verb is read where the game keeps it (the BSA's action verbs, CoopBossNative::addr::
    // ActionVerbAt: +0x54 + 4 x slot, as the game's own action queries read them). Still our Crawl: the game's own
    // stand-up is asked through its request (UpVerb: LDamageStandUp while slot 0 shows the adult's kLyingPose, else
    // Wait), at most kUpFixes times kUpFixEveryReads frames apart, each noted. Any other verb: the watch is over.
    // Not for a child whose game crawl ran at the up (CrawlCommand in slot 0, not laid down): that crawl is the
    // game's own, its "room to stand up" check is the game's again (NoRoom), it ends where he fits.
    // The same settle frame checks the holds the down put on him (SkipPlay's held Link, TurnAxis's, PickCrawl's
    // receiver, SkipMove's steer, the Crawl camera bit, the shield and the unseen key): one still set is noted and
    // let go.
    static constexpr int kUpWatchReads = 180;
    static constexpr int kUpSettleReads = 20;
    static constexpr int kUpFixEveryReads = 20;
    static constexpr int kUpFixes = 3;
    // Any thread: the after-up watch is on (for tests and the log).
    bool UpWatching() const;

private:
    enum class Pending : std::uint8_t { none, malloc, crawl, stand, shield, unseen, puppet, pose, steer, world, world_ask,
                                        seat, real };
    // downed-ledge-0122 (the lock is held): while our Crawl is his action (crawling_, either age), the game's own
    // Swim / Fall / Slide checks (kWorldChecks) once a frame, in its order, up to the first yes; a yes asks that
    // verb on his slot (Ask), and taken it is handled as a kPassVerbs verb the game let through (Skip): the crawl
    // ends, the mover is the game's (ReleaseMover), airborne_ until a ground verb, the crawl asked again there.
    std::optional<CoopPuppet::Call> StepWorld(CoopPuppet::Guest& guest, std::uint64_t main_base);
    // Our held Link's move this frame (SteerFor through main+0x2e78250), his still frame (the mover at speed 0, the
    // stick let go: adult-slide-0130), or the stop once he is not held any more.
    std::optional<CoopPuppet::Call> StepSteer(CoopPuppet::Guest& guest, std::uint64_t main_base, std::uint64_t now_us);
    // (the lock is held) adult-slide-0130 + review-c123-34: a pass verb (kPassVerbs: a fall, a slide, swimming, a
    // dive, the void, an event) was let through for our Link: the world moves him, so SkipMove stops skipping the
    // game's mover writes for him from this very write on (not a frame later when StepPose drops the hold), and
    // StepSteer neither steers nor stills him until a ground verb (Walk / Wait) clears airborne_. No stop of ours:
    // the game's fall / swim owns his mover.
    void ReleaseMover() noexcept { steer_work_.store(0, std::memory_order_release); }
    // A keyed state of ours on one component: on while lying.
    struct Hold {
        std::uint64_t on_at = 0;     // the component it is on (0: off)
        std::uint64_t on_actor = 0;  // a teammate's hold: the body whose component that is
        bool tried = false;          // this frame's step done
    };
    std::optional<CoopPuppet::Call> Ask(CoopPuppet::Guest& guest, std::int32_t verb, std::uint64_t main_base);
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, Hold& h, Pending kind, std::uint64_t now_at,
                                         std::uint64_t main_base, bool want);
    // A downed teammate's puppet's emitter, or none this frame.
    std::optional<CoopPuppet::Call> StepPuppets(CoopPuppet::Guest& guest, std::uint64_t main_base);
    // A real Player copy's emitter while the mirror boss is here (Wanted::unseen_reals), or none this frame.
    std::optional<CoopPuppet::Call> StepReals(CoopPuppet::Guest& guest, std::uint64_t main_base);
    void Note(std::string line);
    // The adult's lying pose this frame: play it held, or on to get up.
    std::optional<CoopPuppet::Call> StepPose(CoopPuppet::Guest& guest, std::uint64_t main_base);
    void StepOffer(CoopPuppet::Guest& guest);  // (the lock is held) once a frame: awaits_offer_
    std::optional<CoopPuppet::Call> Play(CoopPuppet::Guest& guest, std::string_view command, float rate,
                                         std::uint64_t main_base);
    std::optional<CoopPuppet::Call> PlayOn(CoopPuppet::Guest& guest, std::uint64_t actor, std::string_view command,
                                           float rate, std::uint64_t main_base);
    void LieDown(std::string why);  // (the lock is held) lie_ on, noted once a down
    // (the lock is held; the block exists) Row 329: the after-up watch's step this frame (kUpWatchReads).
    std::optional<CoopPuppet::Call> UpWatch(CoopPuppet::Guest& guest, std::uint64_t main_base);
    void UpHolds();             // (the lock is held) the settle frame's check of our own holds
    int up_watch_ = 0;          // frames the after-up watch still reads (0: off)
    bool up_tried_ = false;     // ... this frame's step done
    int up_reads_ = 0;          // ... frames read since the up
    int up_fixes_ = 0;          // ... stand-ups it asked
    int up_next_fix_ = 0;       // ... the up_reads_ of its next ask
    bool up_ours_ = false;      // ... the Crawl at the up was ours (not the game's crawl running on a child)
    // ... its ask is due but the game's own request took the slot first: Skip clears our slot for it (one frame).
    // Read by Skip under the lock.
    bool up_clear_ = false;

    mutable std::mutex mutex_;
    Wanted want_;
    std::atomic<std::uint64_t> bsa_{0};  // want_.bsa, read without the lock by Skip
    std::atomic<std::uint64_t> held_actor_{0};  // our Link while held in a lying pose (StepPose; 0 when up): SkipPlay
    std::atomic<std::uint64_t> held_controller_{0};  // held_actor_'s AS controller (SetHeld; 0 with it): SkipSlotPlay
    void SetHeld(CoopPuppet::Guest* guest, std::uint64_t actor);  // (the lock is held) held_actor_ + held_controller_
    bool play_noted_ = false;                   // SkipPlay's first skip of this hold noted
    std::atomic<std::uint64_t> pick_receiver_{0};  // our downed child's attention receiver (StepOffer; 0 when up): PickCrawl
    bool pick_noted_ = false;                   // PickCrawl's first answer of this down noted
    bool pick_none_noted_ = false;              // ... and its first "no Crawl entry in the list"
    std::atomic<std::uint64_t> turn_actor_{0};  // our Link while the game's crawl runs on him (StepPose): TurnAxis
    std::atomic<std::uint32_t> stick_x_bits_{0}, stick_y_bits_{0};  // NoteStick's floats
    std::atomic<std::uint64_t> stick_at_us_{0};                     // ... and when (0: never)
    std::uint64_t turn_last_us_ = 0;  // TurnAxis's last call that turned or held (0: none this crawl)
    bool turn_noted_ = false;         // TurnAxis's first turn of this down noted
    Push push_;                       // issue 620: the push of the stick now (TurnAxis, StepSteer)
    std::atomic<std::uint32_t> push_id_{0};     // counts each stick let go (NoteStick), also in a menu's short stay
    std::atomic<bool> camera_stick_{false};     // the player turns the camera now (NoteStick)
    bool KeepsView() const;
    void NoteSpin();
    void WorldMoves();                // a fall, water, the void: the world has him (airborne_), his push is over
    bool turn_camera_noted_ = false;  // ... and its first "no camera"
    // Patch 0056 (StepSteer): our held Link's work while we steer him (SkipMove's compare), our direction's
    // address (block_ + kBlockDir: our own call passes it), whether the hello saw the wrap.
    std::atomic<std::uint64_t> steer_work_{0};
    std::atomic<std::uint64_t> steer_dir_{0};
    std::atomic<std::uint64_t> steer_at_us_{0};  // the last steer's time (StepSteer's now)
    std::uint64_t steer_actor_ = 0;              // the Link of steer_work_ (the stop's check)
    std::atomic<bool> steer_wrapped_{false};
    bool steer_tried_ = false;        // this frame's StepSteer done
    bool steer_noted_ = false;        // the first steer of this down noted
    bool still_noted_ = false;        // the first still frame of this down noted (adult-slide)
    // crawl-44-turn: the held steer's heading (SteerAlong) for steer_heading_actor_, kept while the stick is let go,
    // reset by a new down or another held Link; the time of its last step (its turn's dt).
    std::optional<std::array<float, 3>> steer_heading_;
    std::uint64_t steer_heading_actor_ = 0;
    std::uint64_t steer_heading_us_ = 0;
    bool steer_camera_noted_ = false; // ... and its first "no camera"
    bool steer_unwrapped_noted_ = false;  // "no patch 0056" noted (once a session)
    // Learnt from our Link's own scheduler requests (Walk / Wait: its main slot).
    std::uint64_t node_ = 0;
    std::int32_t slot_ = 0;
    std::uint16_t flags_ = 0;
    bool learnt_ = false;
    void ForgetAsk();  // (the lock is held)
    bool crawling_ = false;      // our Crawl was taken (until up, an event or a pass verb)
    // fix-dbno-world-check-no-work-0144: want_.actor read at this frame's start with no component table or no player
    // work ([actor+0x270], its +0x358: a Link torn down or remade by a scene load, the title, Character Select's
    // Customize screen, a save load). No guest call of ours is made that frame; the down's holds on it end
    // (EndGoneLink). gone_actor_: the last such actor noted (one line per actor).
    bool link_gone_ = false;
    std::uint64_t gone_actor_ = 0;
    void EndGoneLink(CoopPuppet::Guest& guest, std::uint64_t main_base);  // (the lock is held)
    // The caller's (calc thread).
    bool was_lying_ = false;
    std::int32_t asked_verb_ = 0;  // the verb of the action ask in flight (the log)
    bool stand_due_ = false;     // up again after a crawl: ask Wait once
    int asks_ = 0;
    int refusals_noted_ = 0;  // crawl refusals and slot-busy waits logged since our Link went down (the first few only)
    std::uint64_t next_ask_ms_ = 0;
    std::uint64_t last_ask_ms_ = 0;
    bool blocked_ = false;      // this round's crawl was really refused (not kSlotBusy)
    bool airborne_ = false;     // a kPassVerbs verb let through, no Walk/Wait since
    std::size_t world_next_ = 0;   // StepWorld: this frame's next check (kWorldChecks.size(): done)
    std::int32_t world_verb_ = 0;  // ... the verb of this frame's yes (0: none)
    int world_refusals_noted_ = 0; // ... its asks refused, noted (the first three a down)
    bool moved_ = false;        // the world moved our Link since this round started
    bool ground_seen_ = false;  // a Walk/Wait of the game's while not crawling (Next may start a round)
    bool cleared_noted_ = false;
    bool kept_noted_ = false;   // NoRoom's line, once a down
    bool ground_noted_ = false; // the posed Link's ground move line, once a down
    int spot_rounds_ = 0;       // rounds since our Link last moved (kSpotRounds)
    // The game's own request ran on our slot since the caller's last frame
    // (Skip let it through): the slot is busy until the BSA's next update.
    bool slot_taken_ = false;
    bool held_back_ = false;    // ... as the caller read it at this frame's start
    // The adult's lying pose (kLyingPose).
    bool riding_ = false;              // slot 0 plays a horse command (read each frame, adults)
    bool anchor_wait_noted_ = false;  // (calc thread) the wait for this down's anchor logged once
    std::atomic<bool> game_crawl_{false};  // slot 0 plays the game's crawl (read each frame, a lying child)
    std::string crawl_seen_;           // slot 0's command when game_crawl_ last changed (the log)
    bool pose_tried_ = false;          // this frame's pose step done
    float pending_rate_ = 0.0f;        // the play call in flight
    std::uint64_t posed_actor_ = 0;    // the actor the pose was last held on (0: none)
    std::string pending_as_;           // ... and its command
    int releases_left_ = 0;            // plays at kPlayRate still allowed since the pose was last held (getting up)
    bool standing_ = false;            // an adult up from the pose: LDamageStandUp asked, the game's own skipped
    int up_asks_ = 0;
    std::string pose_seen_;            // what slot 0 played when the pose was played again (the log)
    // downed-fp-adult: the Link whose kCrawlCameraBit is wanted (0: none).
    std::uint64_t camera_actor_ = 0;
    std::uint64_t camera_flags_ = 0;   // the flags address it is wanted at ([[camera+0x270]+0x360]+0x7d0)
    // cam-shake-0131: the flags address the switcher's wrap (patch 0064) sets the bit at (0: none), published by
    // CrawlCamera; the sets it made (game's thread); whether the hello saw the wrap.
    std::atomic<std::uint64_t> camera_want_{0};
    std::atomic<std::uint64_t> camera_switch_sets_{0};
    std::atomic<bool> camera_wrapped_{false};
    bool camera_unwrapped_noted_ = false;  // (once a down) no wrap: no Crawl view
    std::uint64_t camera_cam_ = 0;     // crawl-44-8: the PlayerCamera actor that word belongs to (0: not found yet)
    int camera_find_wait_ = 0;         // frames until a missing PlayerCamera is looked up again
    bool camera_miss_noted_ = false;  // (once a down) the Crawl camera bit could not be set: which step failed
    void CrawlCamera(CoopPuppet::Guest& guest, std::uint64_t main_base, std::uint64_t actor);
    // A crawl round is on: the game's own requests are skipped to free the slot.
    // (Not while a child waits for the game's offer: the game works the offer out in its own Walk / Wait.)
    bool Trying() const noexcept {
        return want_.lying && !want_.event && learnt_ && !crawling_ && !airborne_ && !blocked_ &&
               !riding_ && asks_ < kMaxAsks && !awaits_offer_;
    }
    // Issue 337: a downed child with this down's CrawlAnchor, and the game's do action is not Crawl (yet):
    // nothing is asked and the game's own verbs run.
    bool awaits_offer_ = false;
    std::vector<std::uint32_t> offers_seen_;  // the other do actions read while waiting (the log, once each a down)
    int start_reads_ = 0;    // frames a taken Crawl has not been in slot 0
    int false_starts_ = 0;   // ... times in a row this down
    // Issue 337, part 2 (a child, this down).
    bool lie_ = false;         // laid down by kChildLyingPose: no offer is waited for, the slot is not given back
    bool lie_no_offer_ = false;  // ... because the game offered no Crawl in kOfferWaitReads frames (a late one is taken)
    int late_offers_ = 0;        // late offers taken this down (kMaxLateOffers)
    bool crawl_ran_ = false;   // slot 0 showed the game's crawl under our taken Crawl
    int crawl_frames_ = 0;     // ... for this many frames (the log)
    int offer_waits_ = 0;      // frames waited for the game's offer
    float end_frame_ = -1.0f;  // kCrawlEnd's frame at the last read
    int end_stalls_ = 0;       // reads it stood still
    bool pending_child_ = false;  // the play call in flight is kChildLyingPose
    Hold shield_;
    Hold unseen_;
    std::map<std::uint8_t, Hold> puppets_;  // by player number: their puppet's emitter
    std::map<std::uint8_t, Hold> reals_;    // by player number: their real Player's emitter (Wanted::unseen_reals)
    // fix-puppet-menu-stuck-0144: why each puppet held unseen was said to be (its off note), so a new reason while it
    // stays unseen is said too (one held "in a menu" for minutes then named only that first reason).
    std::map<std::uint8_t, std::string> unseen_said_;
    // design-trial-seats-0145 S2 (WantSeats): each seat in play, by seat (the lock).
    struct SeatHold {
        SeatBody want;
        Hold shield, unseen;
        bool pose_tried = false;   // this frame's pose step done
        bool posed = false;        // its lying pose was played in this down (an adult's stand-up is due at the up)
        int releases_left = 0;     // ... the stand-ups still to play (kMaxReleases)
    };
    std::map<int, SeatHold> seats_;
    std::optional<CoopPuppet::Call> StepSeats(CoopPuppet::Guest& guest, std::uint64_t main_base);
    void SetSeatHeld(CoopPuppet::Guest* guest, int seat, std::uint64_t actor, bool child);  // (the lock is held)
    // Lock-free (the slot play wraps): a seat held lying owns this controller / actor, and `command` is not its pose.
    bool SeatSkips(std::uint64_t controller, std::uint64_t actor, std::string_view command) noexcept;
    std::array<std::atomic<std::uint64_t>, kMostSeatBodies> seat_held_actor_{};
    std::array<std::atomic<std::uint64_t>, kMostSeatBodies> seat_held_controller_{};
    std::array<std::atomic<bool>, kMostSeatBodies> seat_held_child_{};
    std::atomic<bool> seats_held_{false};   // any of seat_held_actor_ set (the wraps' one load)
    std::atomic<std::uint64_t> seat_plays_skipped_{0};
    int pending_seat_ = 0;                  // the seat call in flight (Pending::seat) ...
    Pending pending_seat_kind_ = Pending::none;   // ... and what it is: shield, unseen or pose
    PuppetActor puppet_actor_;
    PuppetActor real_actor_;
    ActorLive actor_live_;
    GroundOf ground_of_;
    std::uint8_t pending_number_ = 0;  // the puppet hold call in flight
    std::string pending_why_;
    std::uint64_t pending_actor_ = 0;  // the body of that call's component
    bool pending_moved_ = false;       // that call takes our key out of a body no longer shown
    bool pending_on_ = false;    // the hold call in flight turns on (else off)
    std::uint64_t pending_at_ = 0;
    std::uint64_t block_ = 0;    // our request block in guest memory
    Pending pending_ = Pending::none;
    Counts counts_;
    std::vector<std::string> notes_;
};

// Why a teammate's puppet is unseen in our game, or nothing (they can be
// fought): downed or spectating (dbno), else their PLAYER_STATUS away bits.
std::optional<std::string> UnseenWhy(bool downed_or_spectating, std::uint8_t status);

Crawl& TheCrawl();
Raising& TheRaising();

}  // namespace CoopDbno::Body
