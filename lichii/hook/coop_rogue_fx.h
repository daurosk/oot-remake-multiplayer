// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-element-fx-0152 phases 2 and 3: a band of an element (storm, frost, flame) flies from a sword to the foe it is
// locked on. Phase 3: thrown by a swing with an element sword power in a Trial, ours and the other players' (ROGUE_WAVE);
// phase 2 (dev only, LICHII_COOP_ROGUE_DEV=1): `/rogue fx storm|frost|flame` throws one. A picture only, by the game's
// own effect manager: nothing is hit or written to a foe here.
//
// The band's look (which set, its size and flicker, the five places' curve, speeds, range and gap) is from
// theprojectnavi's element effects kit (GPL-3.0-or-later, 2026-12), used with permission; the calls are ours.
//
// How the game does it itself (all read in main e0f3ccfaf50065ae):
// - the manager is [[main+kFxSystem]+kFxManager] (main+0x3b35d24 loads it so and asks main+0x6c2250 for a file);
// - a set is found by its name with kFindSet (unused, manager, name, &file, &set) -> bool: it asks each effect file the
//   game HAS LOADED, in order (is it there: main+0x6c2250; its set of that name: main+0x128c200). No file is asked for or
//   loaded, so a set of the always-loaded file is there in every scene;
// - an effect user makes a set (main+0x10e20c) only while the manager's byte kNoMake is clear, and under the manager's
//   mutex kMakeMutex: LockMutex, kMake (manager, file, set, group; the handle goes where x8 points), first values,
//   UnlockMutex. We hold the same mutex from the first make to the last first place;
// - a handle is {the set, its serial} and lives while the set's kSetOn is 1, its kSetKilled 0 and its kSetSerial still
//   the handle's (kAlive, main+0x10b940: read here, no call);
// - kPlace (set, &matrix) copies sixteen floats (the X, Y and Z axis, then the place, four each) and works the scale out;
// - kFade (set, 0) stops the emission and lets what is out end, as the game's own (main+0x10f65c).
// x8 is only ours to read on Longshot (CoopCallers::ResultPlace); elsewhere the command says so and makes nothing.
//
// Lifetime: a band flies at most kMaxSeconds + kHoldSeconds, then every set of it still alive is faded. These sets never
// end by themselves, so a scene change, a load, another Link, a menu or an event ends every band at once: its sets are
// faded, each only while the game's manager is the one that made it and the handle is still ours (Alive). Another manager:
// forgotten with no call (its sets went with it).
//
// Bursts (design-trial-powers-0152 P2a; the table is coop_rogue_bursts.h): one set each, made where asked, never moved, and
// killed at the end of its life. The bursts asked since the last frame are made together in the next one: a search a look,
// then under one hold of the mutex a make and a place each. Their colour and opacity are four floats of the set (kColour;
// the game's own setters main+0x1087a0 and main+0x108d60 only store them), written between the make and the place, so no
// frame shows them white. The end is kKill (set, 0), the game's own (main+0x1173d0). A scene change and all the other edges
// above kill every burst; one asked in a menu, an event or a load is dropped, so nothing old shows later.
//
// No emulator or Longshot code here: coop_rogue_fx_game.cpp reads the sword and the foe and gives the frames.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop_rogue_bursts.h"

namespace CoopPuppet {
class Guest;
struct Call;
}  // namespace CoopPuppet

namespace CoopRogueFx {

using Vec3 = std::array<float, 3>;
using Matrix = std::array<float, 16>;

namespace addr {
inline constexpr std::uint64_t kFxSystem = 0x4e82ea8;   // main+: -> the effect system
inline constexpr std::uint64_t kFxManager = 0x1030;     // effect system: -> the emitter set manager
inline constexpr std::uint64_t kNoMake = 0x2288;        // manager: u8, bit 0: no set may be made now (main+0x10e210)
inline constexpr std::uint64_t kMakeMutex = 0x2290;     // manager: the nn::os::Mutex held round a make (main+0x10e224)
inline constexpr std::uint64_t kFindSet = 0x3736800;    // main+: (unused, manager, name, &file, &set) -> bool
inline constexpr std::uint64_t kLockMutex = 0x3c42460;  // main+: nn::os::LockMutex (mutex)
inline constexpr std::uint64_t kUnlockMutex = 0x3c42470;  // main+: nn::os::UnlockMutex (mutex)
inline constexpr std::uint64_t kMake = 0x10f400;        // main+: (manager, file, set, group), x8 -> the handle, 20 bytes
inline constexpr std::uint64_t kPlace = 0x10ba70;       // main+: (set, &matrix)
inline constexpr std::uint64_t kFade = 0x10f6e0;        // main+: (set, 0)
inline constexpr std::uint64_t kKill = 0x117380;        // main+: (set, 0): it is gone at once
inline constexpr std::uint64_t kColour = 0x320;         // set: 4 x f32, red, green, blue, opacity (times its own)
inline constexpr std::uint64_t kSetOn = 0x18;           // set: u8, 1 while it runs
inline constexpr std::uint64_t kSetKilled = 0x1a;       // set: u8, not 0 once killed
inline constexpr std::uint64_t kSetSerial = 0x58;       // set: u32, new at each make
}  // namespace addr

enum class Element : std::uint8_t { storm, frost, flame };

struct Look {
    std::string_view name;   // the command's word
    std::string_view set;    // in a file the pack adds to the always-loaded ones (weapon_looks.py ELEMENT_FILES)
    std::string_view spare;  // always-loaded file (Effect/static): an older pack, or another mod's list
    float speed;             // metres a second
    float size, tall;        // the set's scale; its height on top of that
};
inline constexpr std::array<Look, 3> kLooks{{
    {"storm", "Enm_Bari_Electric_Wear_01", "Wpn_Item_Arrow_Light_Shoot_01", 30.0f, 0.32f, 1.0f},
    {"frost", "Obj_Magic_Item_Arrow_Ice_Core_00", "Wpn_Item_Arrow_Ice_Shoot_01", 23.0f, 0.48f, 1.0f},
    {"flame", "Obj_DinFire_Burn_Core_01", "Wpn_ItemArrowFire_Shoot_00", 20.0f, 0.48f, 1.85f},
}};
constexpr const Look& LookOf(Element e) { return kLooks[static_cast<std::size_t>(e)]; }

inline constexpr std::size_t kAnchors = 5;                   // a band's sets, side by side
inline constexpr float kMinRange = 2.4f, kMaxRange = 14.0f;  // metres, sword to foe
inline constexpr float kMinSeconds = 0.16f, kMaxSeconds = 1.5f;  // a band's flight
inline constexpr float kHoldSeconds = 0.08f;                 // it stands at the foe this long
inline constexpr std::uint64_t kGapMs = 340;                 // between two waves of one player
inline constexpr std::size_t kBandsEach = 2, kBandsAll = 8;  // a player's bands, a screen's (four players')
inline constexpr std::uint64_t kAskMs = 10'000;  // an ask waits this long for a drawn sword and a locked foe in range
inline constexpr std::uint64_t kMaxStepMs = 100;  // a stalled frame moves a band no further than this
inline constexpr std::uint32_t kGroup = 1;        // the manager's group an effect user starts from (main+0x10db10)
inline constexpr unsigned kBadMax = 3;            // so many throws in a row that made nothing: no more waves (Bad)
inline constexpr float kAheadMetres = 8.0f;       // a swing with no lock throws this far
inline constexpr std::size_t kBurstsAll = 16;     // a screen's bursts; one more is not shown

// "/rogue fx <element>": its element; "/rogue fx burst <name> [1 to 16]": that burst, so many at once. Nothing: not this
// command. bad: "/rogue fx" with anything else.
struct Command {
    bool bad = false;
    Element element = Element::storm;
    std::optional<BurstId> burst = std::nullopt;
    std::size_t count = 1;
};
std::optional<Command> ParseCommand(std::string_view text);
std::string Usage();

struct Blade {
    Vec3 at{};       // the sword's root
    Vec3 along{};    // its +Z axis
    float length = 0.0f;
};

// A band in the air.
struct Flight {
    Vec3 from{}, to{};     // the blade's middle, the foe
    float seconds = 0.0f;  // the whole flight
    std::uint8_t lean = 0;  // ROGUE_WAVE's: 1 to 255 for -90 to 90 degrees; 0: the usual tilt
};
float Distance(const Vec3& a, const Vec3& b);
bool InRange(float metres);
float FlightSeconds(float metres, float speed);
// Nothing: out of range (or a place is not a number).
std::optional<Flight> Between(const Vec3& from, const Vec3& to, float speed);
std::optional<Flight> Plan(const Blade& blade, const Vec3& foe, float speed);
// With no lock: level, kAheadMetres along `facing` (Link's +Z axis). Nothing: he faces nowhere.
std::optional<Flight> Ahead(const Blade& blade, const Vec3& facing, float speed);
// How the blade lies across the flight, as Flight::lean. 0: it points along the flight (or nowhere), so it says nothing.
std::uint8_t LeanOf(const Blade& blade, const Flight& f);
// The band opens in the first fifth of the way: a bow across it, its ends trailing and tilted, over a low arc.
Vec3 AnchorAt(const Flight& f, std::size_t anchor, float flown);
// The size of the element's set after `seconds`: storm flickers, the others breathe.
float SizeAt(Element e, float seconds);
// The set's matrix at `at`, its +Z along `way`.
Matrix PlaceMatrix(const Vec3& at, const Vec3& way);
// Upright at `at`, `size` in each axis and `tall` times that in height.
Matrix UprightMatrix(const Vec3& at, float size, float tall);

// When a swing throws a wave.
class Caster {
public:
    // Is `swings` (CoopLinkSound::OurSwings) a new swing? The first look only learns the count.
    bool NewSwing(std::uint32_t swings);
    // A wave now: its serial. Nothing: less than kGapMs since the last.
    std::optional<std::uint8_t> Cast(std::uint64_t now_ms);

private:
    std::optional<std::uint32_t> seen_;
    std::optional<std::uint64_t> last_ms_;
    std::uint8_t serial_ = 0;
};

struct Handle {
    std::uint64_t set = 0;
    std::uint32_t serial = 0;
};
bool Alive(CoopPuppet::Guest& guest, const Handle& h);

// What the game is this frame, given to Bands::Next.
struct In {
    std::uint64_t main = 0;    // 0: no game
    std::uint64_t link = 0;    // our Link's actor; 0: a load
    std::uint64_t result = 0;  // CoopCallers::ResultPlace
    std::uint64_t now_ms = 0;
    bool held = false;         // a menu or an event: bands end, nothing is thrown
    std::optional<Blade> blade;  // our drawn sword
    std::optional<Vec3> foe;     // the locked foe
};

// The bands and their game calls: a caller of its own (CoopCallers contract). Ask and Forget: any thread.
class Bands {
public:
    using Say = std::function<void(const std::string&)>;

    void Ask(Element e, std::uint64_t now_ms);
    // One band of player `who` (0: ours), begun at the next frame; dropped over the caps or when nothing may be thrown.
    void Throw(std::uint8_t who, Element e, const Flight& flight);
    // One burst of the table at `at` (a foe's or Link's feet), `scale` times its size (a foe's), begun at the next frame.
    // A picture only. Over kBurstsAll, or when nothing may be shown, it is dropped.
    void Burst(BurstId id, const Vec3& at, float scale = 1.0f);
    std::size_t BurstCount() const;
    // kBadMax throws in a row made nothing: this game cannot show them, throw no more (Forget: tried again).
    bool Bad() const;
    // Every band and burst ends at the next frame's start; bursts asked before this are dropped.
    void Forget();
    // Anything to do: an ask, a band, a burst, or a call under way.
    bool Busy() const;
    // An ask waits for a sword and a foe.
    bool Asked() const;
    std::size_t Count() const;

    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result, const In& in,
                                         const Say& say);

    // May `who` have one more band? (0: ourselves)
    bool Room(std::uint8_t who) const;

private:
    enum class Pending : std::uint8_t { none, malloc, find, lock, make, place, unlock, move, fade, kill };
    struct Band {
        std::uint8_t who = 0;
        Element element = Element::storm;
        Flight flight;
        float flown = 0.0f;
        std::array<Handle, kAnchors> sets{};
        std::array<bool, kAnchors> ended{};  // seen to have ended by itself in flight
        bool spare = false;                  // the look's spare set: at its own size, along the way
        bool over = false;                   // the flight is done: its sets are being faded
    };
    struct Wish {
        Element element;
        std::uint64_t until_ms;
    };
    struct Start {
        Band band;
        std::uint64_t manager = 0;
        std::int32_t file = -1, set = -1;
        std::size_t anchor = 0;  // the next one to make
        bool placed = true;      // the last one made has its first place
        float metres = 0.0f;
    };

    struct Thrown {
        std::uint8_t who = 0;
        Element element = Element::storm;
        Flight flight{};
    };

    struct Shot {  // a burst asked for, or alive
        BurstId id = BurstId::stun;
        Vec3 at{};
        float scale = 1.0f;
        Handle set{};
        float age = 0.0f;
        bool over = false;
    };
    struct Found {  // this frame's answer for one row of the table
        bool spare = false, missing = false;
        std::int32_t file = -1, set = -1;
    };
    struct Making {  // this frame's new bursts
        std::vector<Shot> shots{};
        std::array<Found, kBursts.size()> found{};
        std::uint64_t manager = 0;
        std::size_t next = 0;   // the next one to make
        std::size_t made = 0;
        bool placed = true;     // the last one made (shots_.back()) has its place
    };

    static std::string_view SetOf(const Band& b) { return b.spare ? LookOf(b.element).spare : LookOf(b.element).set; }
    static Matrix MatrixOf(const Band& b, std::size_t anchor);
    void NotMade(const Say& say, Element e, const std::string& why);
    bool Open(CoopPuppet::Guest& guest, const In& in, const Say& say, Element e, std::uint8_t who, const Flight& flight);
    bool RoomLocked(std::uint8_t who) const;
    void Begin(CoopPuppet::Guest& guest, const In& in, const Say& say);
    void Took(CoopPuppet::Guest& guest, std::uint64_t result, const In& in, const Say& say);
    void OpenBursts(CoopPuppet::Guest& guest, const In& in, const Say& say);
    void NoBursts(const Say& say, const std::string& why);
    void TookBurst(CoopPuppet::Guest& guest, Pending was, std::uint64_t result, const In& in, const Say& say);
    std::optional<CoopPuppet::Call> MakeBursts(CoopPuppet::Guest& guest, const In& in, const Say& say);
    std::optional<CoopPuppet::Call> EndBursts(CoopPuppet::Guest& guest, const In& in);
    std::optional<CoopPuppet::Call> Find(CoopPuppet::Guest& guest, const In& in, std::uint64_t manager, std::string_view set);
    bool FoundSet(CoopPuppet::Guest& guest, std::uint64_t result, std::int32_t& file, std::int32_t& set) const;
    std::optional<CoopPuppet::Call> StartStep(CoopPuppet::Guest& guest, const In& in, const Say& say);
    std::optional<CoopPuppet::Call> BandStep(CoopPuppet::Guest& guest, const In& in, const Say& say);
    CoopPuppet::Call Make(Pending p, std::uint64_t function);

    mutable std::mutex mutex_;
    std::optional<Wish> ask_;
    std::vector<Thrown> thrown_;
    unsigned bad_ = 0;            // throws in a row that made nothing
    bool forget_ = false;
    Pending pending_ = Pending::none;
    std::uint64_t block_ = 0;     // our memory in the game: the name, the search's answers, a matrix
    std::uint64_t locked_ = 0;    // the manager's mutex while we hold it
    std::uint64_t link_ = 0, manager_ = 0;  // whose bands these are
    std::uint64_t last_ms_ = 0;
    std::optional<Start> start_;
    std::vector<Band> bands_;
    std::size_t at_ = 0;          // this frame's next (band, anchor)
    std::vector<Shot> asked_, shots_;  // bursts for the next frame; alive
    std::optional<Making> making_;
    unsigned bursts_bad_ = 0;     // frames in a row that made none of theirs
};

// The block's layout.
inline constexpr std::uint64_t kName = 0x00, kNameMax = 0x40, kFile = 0x40, kSet = 0x44, kMatrix = 0x80;
inline constexpr std::uint64_t kBlockSize = 0x100;

}  // namespace CoopRogueFx
