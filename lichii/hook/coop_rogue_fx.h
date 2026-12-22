// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-element-fx-0152 phase 2 (dev only, LICHII_COOP_ROGUE_DEV=1): `/rogue fx storm|frost|flame` throws a band of the
// element from our drawn sword to the foe we lock on. A picture only, and the proof that the game's effect manager shows
// an effect at a free, moving place when we ask it to. Nothing is hit, written to a foe, or sent.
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
// Lifetime: a band flies at most kMaxSeconds, then every set of it still alive is faded. On a scene change, a load or
// another Link the handles are forgotten with no game call: the sets asked for are the arrows' short shot bursts, never a
// "Loop" one. Whether each really ends by itself is not proven from the game's data: the line at a band's end says it.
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
inline constexpr std::uint64_t kSetOn = 0x18;           // set: u8, 1 while it runs
inline constexpr std::uint64_t kSetKilled = 0x1a;       // set: u8, not 0 once killed
inline constexpr std::uint64_t kSetSerial = 0x58;       // set: u32, new at each make
}  // namespace addr

enum class Element : std::uint8_t { storm, frost, flame };

struct Look {
    std::string_view name;  // the command's word
    std::string_view set;   // always-loaded file (Effect/static)
    float speed;            // metres a second
};
// CHOICE: the light, ice and fire arrows' own shot bursts; one speed for all three until the owner has seen them.
inline constexpr std::array<Look, 3> kLooks{{
    {"storm", "Wpn_Item_Arrow_Light_Shoot_01", 24.0f},
    {"frost", "Wpn_Item_Arrow_Ice_Shoot_01", 24.0f},
    {"flame", "Wpn_ItemArrowFire_Shoot_00", 24.0f},
}};
constexpr const Look& LookOf(Element e) { return kLooks[static_cast<std::size_t>(e)]; }

inline constexpr std::size_t kAnchors = 3;                                // a band's sets, along the blade
inline constexpr std::array<float, kAnchors> kShares{0.25f, 0.6f, 0.95f};  // where, in blade lengths
inline constexpr float kMinRange = 2.0f, kMaxRange = 15.0f;               // CHOICE: metres, sword to foe
inline constexpr float kMaxSeconds = 1.5f;                                // a band's longest flight
inline constexpr std::size_t kBandsEach = 2, kBandsAll = 8;               // a player's bands, a screen's (four players')
inline constexpr std::uint64_t kAskMs = 10'000;  // an ask waits this long for a drawn sword and a locked foe in range
inline constexpr std::uint64_t kMaxStepMs = 100;  // a stalled frame moves a band no further than this
inline constexpr std::uint32_t kGroup = 1;        // the manager's group an effect user starts from (main+0x10db10)

// "/rogue fx <element>": its element; nothing: not this command. bad: "/rogue fx" with no known element.
struct Command {
    bool bad = false;
    Element element = Element::storm;
};
std::optional<Command> ParseCommand(std::string_view text);
std::string Usage();

struct Blade {
    Vec3 at{};       // the sword's root
    Vec3 along{};    // its +Z axis
    float length = 0.0f;
};

// A band in the air: every anchor flies the same way for the same time.
struct Flight {
    std::array<Vec3, kAnchors> from{};
    Vec3 travel{};         // the blade's middle to the foe
    float seconds = 0.0f;  // the whole flight
};
float Distance(const Vec3& a, const Vec3& b);
bool InRange(float metres);
float FlightSeconds(float metres, float speed);
// Nothing: the foe is out of range (or a place is not a number).
std::optional<Flight> Plan(const Blade& blade, const Vec3& foe, float speed);
Vec3 AnchorAt(const Flight& f, std::size_t anchor, float flown);
// The set's matrix at `at`, its +Z along `way`.
Matrix PlaceMatrix(const Vec3& at, const Vec3& way);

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
    bool held = false;         // a menu or an event: bands stand, nothing is thrown
    std::optional<Blade> blade;  // our drawn sword
    std::optional<Vec3> foe;     // the locked foe
};

// The bands and their game calls: a caller of its own (CoopCallers contract). Ask and Forget: any thread.
class Bands {
public:
    using Say = std::function<void(const std::string&)>;

    void Ask(Element e, std::uint64_t now_ms);
    // Every handle dropped with no game call, at the next frame's start.
    void Forget();
    // Anything to do: an ask, a band, or a call under way.
    bool Busy() const;
    // An ask waits for a sword and a foe.
    bool Asked() const;
    std::size_t Count() const;

    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result, const In& in,
                                         const Say& say);

    // May `who` have one more band? (0: ourselves)
    bool Room(std::uint8_t who) const;

private:
    enum class Pending : std::uint8_t { none, malloc, find, lock, make, place, unlock, move, fade };
    struct Band {
        std::uint8_t who = 0;
        Element element = Element::storm;
        Flight flight;
        float flown = 0.0f;
        std::array<Handle, kAnchors> sets{};
        std::array<bool, kAnchors> ended{};  // seen to have ended by itself in flight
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

    bool RoomLocked(std::uint8_t who) const;
    void Begin(CoopPuppet::Guest& guest, const In& in, const Say& say);
    void Took(CoopPuppet::Guest& guest, std::uint64_t result, const In& in, const Say& say);
    std::optional<CoopPuppet::Call> StartStep(CoopPuppet::Guest& guest, const In& in, const Say& say);
    std::optional<CoopPuppet::Call> BandStep(CoopPuppet::Guest& guest, const In& in, const Say& say);
    CoopPuppet::Call Make(Pending p, std::uint64_t function);

    mutable std::mutex mutex_;
    std::optional<Wish> ask_;
    bool forget_ = false;
    Pending pending_ = Pending::none;
    std::uint64_t block_ = 0;     // our memory in the game: the name, the search's answers, a matrix
    std::uint64_t locked_ = 0;    // the manager's mutex while we hold it
    std::uint64_t link_ = 0, manager_ = 0;  // whose bands these are
    std::uint64_t last_ms_ = 0;
    std::optional<Start> start_;
    std::vector<Band> bands_;
    std::size_t at_ = 0;          // this frame's next (band, anchor)
};

// The block's layout.
inline constexpr std::uint64_t kName = 0x00, kNameMax = 0x40, kFile = 0x40, kSet = 0x44, kMatrix = 0x80;
inline constexpr std::uint64_t kBlockSize = 0x100;

}  // namespace CoopRogueFx
