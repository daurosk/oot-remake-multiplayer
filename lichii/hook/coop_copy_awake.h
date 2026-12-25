#pragma once

// design-enemy-copy-awake-0145 phase 1 (reports/design-enemy-copy-awake-0145.md, section 4.2): the hold rule.
//
// A copy of another player's enemy that its owner fights, in our camera's view within kHoldFarM of our Link (or, down
// and spectating, of the player we watch: WatchMetres), is
// HELD: the game's range sleep is not to put it to sleep, so a watcher 25-60 m away sees the fight. Phase 1 is the
// rule only: pure, fed by the Objects walk (coop_objects.cpp, after the boss feeder) from what the walk already read,
// and it says "would hold" / "would let go" in the log. It writes nothing into the game and calls no game function.
//
// Threads: one, the walk's (Step, Clear). Solo or co-op idle: Step is not called; an empty walk on an empty rule
// allocates nothing. Never a boss or a boss part. No wire (protocol 27): each game holds for itself.
//
// Phase 2 (design 2026-12-19 a, Hookshot patch 0101 / patches-v4 0087, hos_coop_far_skip.h): a held copy is one whose
// game's far-skip is REFUSED. The actor's own pre-calc reads the level-of-detail flags [[actor+0x270]+0xb0]+0xc4 at two
// tests and adds a "far" request for each (calc skip 0x248e9a85, level 0x69eb5887); while the Table below holds
// anything (its held count, one word), the patch asks it there (world events CALC_SKIP_ASK / LEVEL_SKIP_ASK) and an
// actor it holds takes the test's own "not far" exit. Only a copy in actor state 4 with no sleep reason (+0x30 bits
// 0-9 all 0) is held: a sleeper (state 6) is never. No game call on a hold or a release, nothing written to the game:
// release = the Table stops answering. LICHII_COOP_COPY_AWAKE=0 (or the emulator: no events) keeps phase 1's "would"
// lines and holds nothing (SetReal(false); the Table's count stays 0).

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace CoopCopyAwake {

using Vec3 = std::array<float, 3>;  // x, y (up), z

// ---- The rule's constants (design 4.2 / 4.5; one block). ----
inline constexpr std::uint64_t kFightKeepUs = 4'000'000;   // fight evidence counts this long
inline constexpr std::uint64_t kHoldInUs = 300'000;        // a candidate this long is held
inline constexpr std::uint64_t kHoldOutUs = 2'000'000;     // a held copy not a candidate this long is let go
inline constexpr float kHoldFarM = 60.0f;                  // the owner's place of it within this (WatchMetres)
inline constexpr std::size_t kHoldCap = 6;                 // held at once in one game
inline constexpr std::size_t kLookCap = 8;                 // switches kept awake at once (Table::PublishLooks)
// fix-copy-near-stays-awake-0153: a copy this near our Link (or one Navi targets) that our game far-skips stands
// unshown or in an old pose while it can still be targeted and hit. Near, a held copy is not let go because the fight
// is over, it is out of view, its owner rests or its owner's place is old; and one our game far-skips now is held with
// no fight evidence, ahead of the far ones (at the cap the farthest goes).
inline constexpr float kNearM = 15.0f;
inline constexpr float kSeatGapM = 3.0f;                   // a near copy takes a near one's seat only this much nearer
inline constexpr std::uint32_t kFarSkipBits = 0x3u | 0xc4u;  // +0x464: the calc skip, the BSA update's gate
inline constexpr std::uint64_t kTargetSayUs = 200'000;     // a target not updated this long is said
inline constexpr std::uint64_t kTargetEveryUs = 3'000'000;  // ... at most once in this long
inline constexpr float kViewMargin = 0.15f;                // in view: |ndc x|, |ndc y| <= 1 + this, in front
inline constexpr float kFallM = 3.0f;                      // fall guard: our read place this far under the owner's
inline constexpr int kFallWalks = 10;                      // ... on this many walks in a row
inline constexpr std::uint64_t kFallBanUs = 30'000'000;    // ... then not held again for this long
inline constexpr std::uint32_t kRangeReason = 3;           // the game's range sleep reason (phase 2: held never either)
inline constexpr std::uint32_t kSleepReasons = 0x3ffu;     // actor +0x30 bits 0-9: the sleep reasons (any: never held)
inline constexpr std::uint32_t kDeleteAsked = 1u << 16;    // actor +0x30 bit 16: the game's delete request was made
inline constexpr std::uint32_t kStateAwake = 4;            // actor +0x2c
inline constexpr std::uint32_t kStateAsleep = 6;
inline constexpr std::uint64_t kCountUs = 60'000'000;      // the count line, at most once in this long
inline constexpr std::uint64_t kActorRequests = 0x464;     // u32: the OR of the actor's requests (+0x468's tree)
inline constexpr int kRefusedWalks = 2;                    // the held line's second word: this many walks after a hold
inline constexpr std::uint32_t kSiteCalc = 1;              // the far-skip ask's sites (= HOS_COOP_FAR_SKIP_CALC)
inline constexpr std::uint32_t kSiteLevel = 2;             // (= HOS_COOP_FAR_SKIP_LEVEL)
// fix-copy-lod-area-0144: the LOD judge's answer for a BSA component (w0 after main+0x369df8, the value hos_coop_hold
// sees) bits 6 and 8 become the LOD flags' bits 6 and 8 (main+0x369e94..0x369edc, each kept per the manager's mask
// +0x930), and those become actor +0x464 bits 15 and 17 through the level request (main+0x12c2b8..0x12c2e4: built from
// the flags as stored, also after site 2's held exit, so the far-skip refusal never removed them). They are the kind's
// area tiers (LODParam AreaNear* x Middle0 scale: Enemy_TorchSlug 15 m, Enemy_BabyDodongo 20 m, Moblin and the 10/5
// default 50 m), measured from OUR Link: a held copy fighting a teammate past its tier is judged middle/far on our
// screen, not as on its owner's. +0x464 bit 17's one reader (main+0x3ad318c) sets bit 3 of every anim slot of the
// model before its pose step. For a held copy's LOD component the answer loses these bits (Table::Near): judged near.
inline constexpr std::uint32_t kTierBits = 0x140u;
inline constexpr std::uint64_t kLodJudgeCall = 0x369df8;      // main+: blr x8, the judge (hos_coop_hold right after)
inline constexpr std::uint64_t kTierRequestBuild = 0x12c2b8;  // main+: ldrh w8,[x21,#0xc4]: flags 6, 8 -> request 15, 17
inline constexpr std::uint64_t kAnimTierReader = 0x3ad318c;   // main+: ldr w10,[x20,#0x464]; tbnz w10,#17: slots' bit 3

// ---- The game's places this design names (phase 3: docs/objects.md "States seen" and "Why a present actor stands
// still"; design-enemy-copy-awake-0145 section 2). Named for the docs only: the module calls NONE of them (but
// kRequestSleep, reason 0, for a maker's own child: Sync::HolderSleeps) and writes none of the words; patch 0101 / patches-v4 0087 sit at the two far tests. ----

// main+: RequestSleep (actor, reason): sets bit reason of +0x30 (cas), state 6
inline constexpr std::uint64_t kRequestSleep = 0x99230;
// main+: the deferred sleep ask (writes actor +0x4ac)
inline constexpr std::uint64_t kRequestSleepLater = 0x9f550;
// main+: the game's wake (actor, reason mask, context*): clears the bits, vtable+0xf8 each
inline constexpr std::uint64_t kWakeMask = 0x94f30;
// main+: wrapper (actor, context*, reason) = b 0x94f30 with mask 1 << reason
inline constexpr std::uint64_t kWakeReason = 0xc0fbb0;
// main+: the game's DELETE request (actor, reason); reason 3 = the range unload. Never a wake
inline constexpr std::uint64_t kDeleteRequest = 0xa6490;
// main+: `mov w1,#3; bl 0xa6490` (the range unload)
inline constexpr std::uint64_t kRangeUnloadAsk = 0x1a4c6c;
// main+: the placement range pass (RequestSleep reason 3 at 0x1a7b44 while +0x4a8 bit 9)
inline constexpr std::uint64_t kRangePass = 0x1a7710;
// main+: RequestSleep (actor, 3)
inline constexpr std::uint64_t kRangeSleepAsk = 0x1a7b44;
// main+: RequestSleep (actor, 7 or 9), in the pre-check 0x1a7d30
inline constexpr std::uint64_t kPlacementSleepAsk = 0x1a8228;
// actor +0x270 table -> the component whose u16 +0xc4 holds the LOD flags
inline constexpr std::uint64_t kComponentFar = 0xb0;
// u16 LOD flags: bits 1+2 -> calc skip request, bit 4 -> level request
inline constexpr std::uint64_t kLodFlags = 0xc4;
// main+: the LOD pass that writes the flags each frame (judge [manager+0x950] virtual +0x48)
inline constexpr std::uint64_t kLodPass = 0x369b0c;
// main+: the LOD pass's second copy
inline constexpr std::uint64_t kLodPass2 = 0x3b54d30;
// main+: the actor's pre-calc (vtable 0x4b25e18 +0x190): reads the flags at two tests
inline constexpr std::uint64_t kPreCalc = 0x2c1bbb0;
// main+: test 1 `ldrh w9,[x20,#0xc4]; bics wzr,#6,w9; b.ne` (event site 1)
inline constexpr std::uint64_t kFarCalcTest = 0x2c1bc10;
// main+: test 1's "not far" exit (removes the request when on)
inline constexpr std::uint64_t kFarCalcExit = 0x2c1bd14;
// main+: called at 0x2c1c044, holds test 2
inline constexpr std::uint64_t kLevelStep = 0x12ba80;
// main+: test 2 `ldrh w8,[x21,#0xc4]; tbz w8,#4` (event site 2)
inline constexpr std::uint64_t kFarLevelTest = 0x12bac8;
// main+: test 2's "not far" exit (base mask 0: removed at 0x12d6b0)
inline constexpr std::uint64_t kFarLevelExit = 0x12c3e0;
// request key of test 1, mask 0x1 or 0x201 (adds 0x2c1be18 / 0x2c1bf28 / 0x2c1c00c)
inline constexpr std::uint64_t kCalcSkipKey = 0x248e9a85;
// request key of test 2, mask 0xe040 + flag bits (kept at component +0xc0)
inline constexpr std::uint64_t kLevelKey = 0x69eb5887;
// actor: the request tree (key, mask); +0x464 is its OR
inline constexpr std::uint64_t kActorRequestTree = 0x468;
// main+: add a request (actor, key, mask)
inline constexpr std::uint64_t kRequestAdd = 0x12e210;
// main+: remove a request (actor, key)
inline constexpr std::uint64_t kRequestRemove = 0x20f7b0;
// main+: where +0x464 (the OR) is rebuilt
inline constexpr std::uint64_t kRequestOr = 0x12ca24;
// actor: bits 16-17 "the calc skip request is on"
inline constexpr std::uint64_t kActorRequestOn = 0x6a4;
// main+: the actor's calc (vtable +0x198); +0x464 bits 0-1 -> short path
inline constexpr std::uint64_t kCalc = 0x2c1d740;
// main+: the short path (test at 0x2c1d77c): no Life step, no BSA update
inline constexpr std::uint64_t kCalcShortPath = 0x2c1d780;
// main+: the calc's only call of the Life step
inline constexpr std::uint64_t kLifeStepCall = 0x2c1ddbc;
// main+: the calc's only call of the BSA update (+0x464 bits 0xC4 gate it)
inline constexpr std::uint64_t kBsaUpdateCall = 0x2c1e33c;

// One copy as the walk read it this walk.
struct Copy {
    std::uint64_t address = 0;
    std::string name;
    std::uint8_t owner = 0;          // its owner's player number (0: unknown)
    bool boss = false;               // a boss or a boss part (IsBossOrPart): never held
    bool plain = false;              // a plain enemy (Enemy_, not a boss or part)
    bool form = false;               // a formed player's body (its Foe copy)
    std::optional<std::int32_t> life;  // its life as the walk read it (the owner's, through our copy)
    std::string move;                // the owner's move now: its newest animation (form body: the body's own)
    bool owner_rests = false;        // the owner's enemy rests (its LOD stand-in animation)
    std::optional<Vec3> owner_place; // the owner's place of it (the Mover's pose; none: stale samples)
    Vec3 place{};                    // where our game has it
    std::uint32_t state = 0;         // actor +0x2c
    std::uint32_t mask = 0;          // actor +0x30
    bool in_view = false;            // owner_place inside our camera's view (InView)
    float metres = 0.0f;             // owner_place to where we watch from (WatchMetres)
    bool refused = false;            // the event gate refuses it now
    std::optional<std::uint32_t> requests;  // actor +0x464 as the walk read it (phase 2's held line)
    // fix-copy-near-stays-awake-0153: the nearer of its owner's place and our own place of it to where we watch from
    // (WatchMetres), and whether our Navi or lock-on targets it.
    float near_metres = kHoldFarM + 1.0f;
    bool targeted = false;
};

// Near enough that we would see it missing: within kNearM, or the one we target.
inline bool Near(const Copy& c) {
    return c.near_metres <= kNearM || (c.targeted && c.near_metres <= kHoldFarM);
}
// Whether our game far-skips it now (present, but its calc or its BSA update does not run).
inline bool FarSkipped(const Copy& c) { return (c.requests.value_or(0) & kFarSkipBits) != 0; }

// Why a copy is not (or no longer) a candidate; none: it is one.
enum class Why : std::uint8_t {
    none,
    fight_over,     // no fight evidence newer than kFightKeepUs
    out_of_view,
    far,            // over kHoldFarM from our Link
    owner_rests,
    other_reason,   // its sleep mask holds a reason but the range one
    not_alive,      // neither awake nor asleep (dying, going)
    asleep,         // actor state 6: the game's own sleep (phase 2: never held)
    refused,        // the event gate refuses it
    no_place,       // no fresh owner place
    banned,         // the fall guard's ban
    // At once (held only):
    owner_now_us,
    owner_unknown,
    gone,           // not in the walk
    deleted,        // the game's delete request (+0x30 bit 16)
    fell,           // the fall guard
    scene,          // scene change
    cap,            // no seat: counted; held: its seat went to a near copy our game far-skips
};
std::string_view WhyName(Why why);

struct Line {
    enum class Kind : std::uint8_t { hold, let_go, count, refused } kind = Kind::hold;
    bool real = false;              // phase 2: the hold is real (the far-skip is refused); false: phase 1's "would"
    std::uint64_t address = 0;
    std::string name;
    std::uint8_t owner = 0;
    Why why = Why::none;
    bool life_evidence = false;     // hold: its evidence was a life change (else a move change)
    std::uint64_t evidence_age_us = 0;
    float metres = 0.0f;
    bool near = false;              // hold: near, with no fight evidence
    std::uint64_t held_us = 0;      // let go: how long it was held
    std::size_t held_now = 0;       // count
    std::size_t holds = 0;          // count: holds since the last count
    std::size_t cap_skips = 0;      // count: ready copies refused a seat since the last count
    std::uint64_t refused_calc = 0;   // count (real): far-skip asks refused since the last count, site 1 (the walk fills)
    std::uint64_t refused_level = 0;  // ... site 2
    std::uint64_t refused_tier = 0;   // ... LOD judge answers made near (fix-copy-lod-area-0144, Table::Near)
    std::optional<std::uint32_t> requests_before;  // refused: actor +0x464 when it was held
    std::optional<std::uint32_t> requests_after;   // ... kRefusedWalks walks later
};
// "coop: awake: would hold 'Enemy_Tektite_Blue' of player 2 (life 1.2 s ago, 34 m, in view)" (real: "hold ..."), ...;
// refused: "coop: awake: held Enemy_Dekubaba of player 1: its game's far-skip is refused (requests 0x2e241 -> 0x20000)"
std::string Text(const Line& line);

// fix-enemy-sync-gap-0144-2: how far `place` is from where we watch the world: our Link, or, while we are down and
// spectating (CoopDbno::SpectateOffset: the watched player's feet less our Link's), the player we watch, the nearer.
// Spectating moves the game's camera onto the watched player (hos_coop_view; the game then places its camera object
// from that view, main+0x4c50f8), so a fight beside them is the one on our screen; measured from our lying Link
// alone, a fight over kHoldFarM from it was never held and stood still far-skipped while we watched it. Pure.
inline float WatchMetres(const Vec3& place, const Vec3& link, const std::optional<Vec3>& spectate_offset) {
    const auto apart = [&place](float x, float y, float z) {
        const float dx = place[0] - x, dy = place[1] - y, dz = place[2] - z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };
    const float from_link = apart(link[0], link[1], link[2]);
    if (!spectate_offset) return from_link;
    const Vec3& o = *spectate_offset;
    const float from_watched = apart(link[0] + o[0], link[1] + o[1], link[2] + o[2]);
    return std::isfinite(from_watched) && from_watched < from_link ? from_watched : from_link;
}

// Whether `place` is inside the camera `clip_from_world` (row-major, clip = m * p) with kViewMargin, in front.
bool InView(const std::array<float, 16>& clip_from_world, const Vec3& place, float margin = kViewMargin);

class Rule {
public:
    // The walk's copies of other players' enemies (and anything else: what is not a remote plain enemy or form
    // body is skipped). `self` our player number; `scene` the scene now. Returns the lines to log.
    std::vector<Line> Step(const std::vector<Copy>& walk, std::uint8_t self, std::string_view scene,
                           std::uint64_t now_us);
    // Everything let go (no lines): a new session, co-op off.
    void Clear();
    // Phase 2: holds are real (the Table refuses the far-skip: Hookshot with LICHII_COOP_COPY_AWAKE not 0) or not
    // (phase 1's "would" lines only). Lines made from now on say which.
    void SetReal(bool real) { real_ = real; }
    bool Real() const { return real_; }
    // The held copies now (for Table::Publish), at most kHoldCap.
    std::vector<std::uint64_t> HeldAddresses() const;

    bool Held(std::uint64_t address) const;
    std::size_t HeldCount() const;
    std::size_t Tracked() const { return state_.size(); }

private:
    struct State {
        std::string name;
        std::uint8_t owner = 0;
        std::optional<std::int32_t> life;
        std::string move;
        bool form = false;
        bool known = false;              // seen on an earlier walk (a change needs a before)
        std::uint64_t evidence_at = 0;   // last fight evidence (0: none)
        std::uint64_t life_at = 0;       // last life change (0: none)
        std::uint64_t candidate_since = 0;
        std::uint64_t out_since = 0;     // held, not a candidate since (0: is one)
        Why last_why = Why::none;
        bool held = false;
        std::uint64_t held_since = 0;
        int fall_walks = 0;
        std::uint64_t banned_until = 0;
        bool cap_skipped = false;
        float metres = 0.0f;
        float near_metres = 0.0f;
        bool near = false;               // Near(copy) on the last walk
        bool targeted = false;
        bool needs = false;              // near and far-skipped by our game: goes before the far ones
        std::uint64_t seen_serial = 0;
        std::optional<std::uint32_t> requests;         // +0x464 on the last walk
        std::optional<std::uint32_t> requests_before;  // ... when held (the held line)
        int refused_walks = 0;                         // walks until the held line (0: none to say)
    };
    Why Reason(const Copy& c, const State& st, std::uint64_t now_us) const;
    void Release(std::uint64_t address, State& st, Why why, std::uint64_t now_us, std::vector<Line>& out);
    // Makes room for `in` (near, far-skipped): the farthest held copy that is not near goes, a form body last; all
    // near: the farthest plain one we do not target, when `in` is kSeatGapM nearer or is our target. False: every seat
    // stays.
    bool GiveSeat(const State& in, std::uint64_t now_us, std::vector<Line>& out);

    std::unordered_map<std::uint64_t, State> state_;
    std::string scene_;
    std::uint64_t serial_ = 0;
    std::uint64_t count_at_ = 0;
    std::size_t holds_ = 0;
    std::size_t cap_skips_ = 0;
    bool real_ = false;
};

// The walk's one rule (coop_objects.cpp).
Rule& TheRule();

// fix-copy-near-stays-awake-0153: the line that proves an unseen target: the copy we target is asleep or a far model in
// our game for kTargetSayUs. Once per target and kind of stop, at most every kTargetEveryUs. Nothing targeted, or a
// copy our game runs: nothing. `held`: the rule holds it.
// "coop: awake: we target 'Enemy_Skulltula' of player 2 but our game has it as a far model (9.6 m, requests 0x2e241,
// state 4, sleep mask 0x0, held no, ours 0.1 m from its owner's place)"
class TargetWatch {
public:
    std::optional<std::string> Step(const std::vector<Copy>& walk, const Rule& rule, std::uint64_t now_us);
    void Clear() { *this = TargetWatch{}; }

private:
    std::uint64_t address_ = 0;
    bool asleep_ = false;
    bool said_ = false;
    std::uint64_t since_ = 0;
    std::uint64_t said_at_ = 0;  // (0: never)
};

// Phase 2: the table the far-skip ask reads (Hookshot patch 0101 / patches-v4 0087 through the world events
// CALC_SKIP_ASK and LEVEL_SKIP_ASK). One writer, the walk (Publish, Clear, SetOn); Ask from any game thread (the
// actors' pre-calcs run on the game's workers): atomics only, no lock, no game call. Ask answers true only for an actor
// in the held set; a release is the next Publish without it (the next ask answers false). The held count is the one
// word the patch reads before it asks (0: nothing asked: solo, co-op idle, nothing held, off).
class Table {
public:
    // The held set now (at most kHoldCap are kept). Off: nothing held (count 0).
    void Publish(const std::vector<std::uint64_t>& held);
    // switch-look (coop_switch_look.h): the switches just told of another player's press, beside the held copies: their
    // far-skip is refused too, or their AI never reads what it was told. The walk's, each time; at most kLookCap.
    void PublishLooks(const std::vector<std::uint64_t>& looks);
    void Clear();  // nothing held (a scene change, the session's end)
    // LICHII_COOP_COPY_AWAKE (on unless "0"): off empties the table and keeps it empty (the told switches' too).
    void SetOn(bool on);
    bool On() const { return on_.load(std::memory_order_relaxed); }
    // The far-skip ask at `site` (kSiteCalc, kSiteLevel) for `actor`: true = refuse the skip (counted).
    bool Ask(std::uint64_t actor, std::uint32_t site);
    std::uint32_t Count() const;
    const std::uint32_t* Word() const { return &count_; }  // for Hookshot (hos_coop_far_skip_words); module's life
    // Hookshot looked the word up (hos_coop_far_skip_words was called): its game has the far-skip ask (patch 0101 /
    // patches-v4 0087). Not yet (an older game, the emulator): holds are not real, phase 1's "would" lines.
    void MarkLinked() { linked_.store(true, std::memory_order_relaxed); }
    bool Linked() const { return linked_.load(std::memory_order_relaxed); }
    struct Refused {
        std::uint64_t calc = 0;
        std::uint64_t level = 0;
        std::uint64_t tier = 0;  // judge answers made near (Near)
    };
    Refused TakeRefused();  // asks refused since the last take
    // fix-copy-lod-area-0144: the held copies' LOD components ([[actor+0x270]+0xb0]), the walk's, right after Publish
    // (a release empties them too). Near: the judge's answer for that component (hos_coop_hold, any game thread)
    // without kTierBits when it is a held copy's, else as judged. Nothing held (solo, idle): one load, bits unchanged.
    void PublishLods(const std::vector<std::uint64_t>& lods);
    std::uint32_t Near(std::uint64_t component, std::uint32_t bits);

private:
    std::array<std::atomic<std::uint64_t>, kHoldCap> slots_{};
    void Counted();  // count_ from the slots (the writer's thread)
    std::array<std::atomic<std::uint64_t>, kLookCap> looks_{};
    std::array<std::atomic<std::uint64_t>, kHoldCap> lods_{};  // (fix-copy-lod-area-0144)
    alignas(4) mutable std::uint32_t count_ = 0;  // a plain word (Hookshot's C loads it); written via std::atomic_ref
    std::atomic<bool> on_{true};
    std::atomic<bool> linked_{false};
    std::atomic<std::uint64_t> refused_calc_{0};
    std::atomic<std::uint64_t> refused_level_{0};
    std::atomic<std::uint64_t> refused_tier_{0};
};
Table& TheTable();

}  // namespace CoopCopyAwake
