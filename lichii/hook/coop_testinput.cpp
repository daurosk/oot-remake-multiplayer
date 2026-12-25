// Scripted controller input for automatic tests; see coop_testinput.h.
// The parser and the stepper have no emulator code (the tests build them
// alone); the part that drives the emulated pad is only built with LICHII_COOP.
#include "coop_testinput.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "coop_teleport.h"

namespace CoopTestInput {

namespace {

constexpr std::uint32_t kPressTicks = 6;
constexpr std::uint32_t kMaxStepTicks = 60 * 60 * 10;  // 10 minutes

std::vector<std::string_view> Words(std::string_view line) {
    std::vector<std::string_view> words;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) {
            ++i;
        }
        const std::size_t start = i;
        while (i < line.size() && !std::isspace(static_cast<unsigned char>(line[i]))) {
            ++i;
        }
        if (i > start) {
            words.push_back(line.substr(start, i - start));
        }
    }
    return words;
}

std::string Upper(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return out;
}

bool Ticks(std::string_view word, std::uint32_t& out) {
    if (word.empty() || word.size() > 9) {
        return false;
    }
    std::uint32_t value = 0;
    for (const char c : word) {
        if (c < '0' || c > '9') {
            return false;
        }
        value = value * 10 + static_cast<std::uint32_t>(c - '0');
    }
    if (value == 0 || value > kMaxStepTicks) {
        return false;
    }
    out = value;
    return true;
}

// One scenario grammar for both readers (row 325 review): tools/autotest/hookshot.py's parse takes the same words for
// TICKS and numbers as this parser (its _ticks, _await_ticks, _number, _whole_in, _int32), so a line one of them
// plays is never refused by the other.
//
// A runner-only step's TICKS (await): hookshot.py's _await_ticks, any whole number from 0 up (the most it waits; 0: no
// wait). Not Ticks: that is the rule of the module's own timed steps (1 up to kMaxStepTicks), and a line the runner
// plays must not be refused here.
// A burst's NAME and FRAMES (hookshot.py _BURST_NAME, BURST_MAX): the shots' file names, 1..600 shots.
bool BurstName(std::string_view word) {
    if (word.empty()) {
        return false;
    }
    for (const char c : word) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                        c == '.' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

bool RunnerTicks(std::string_view word);

bool BurstFrames(std::string_view word) {
    if (!RunnerTicks(word) || word.size() > 9) {
        return false;
    }
    const long n = std::stol(std::string(word));
    return n >= 1 && n <= 600;
}

// A `song` line's HOLD or GAP: 1 to 36000 ticks (a wait's or a press's most), ASCII digits only, at most 9 of them (ocarina_notes.py _ticks).
bool SongTicks(std::string_view word) {
    if (!RunnerTicks(word) || word.size() > 9) {
        return false;
    }
    const long n = std::stol(std::string(word));
    return n >= 1 && n <= 36000;
}

bool RunnerTicks(std::string_view word) {
    if (word.empty()) {
        return false;
    }
    for (const char c : word) {
        if (c < '0' || c > '9') {
            return false;
        }
    }
    return true;
}

// A plain decimal: [+-] digits [. digits] or [+-] . digits, then an optional exponent (e [+-] digits); hookshot.py's
// _DECIMAL. strtod alone also takes hex ("0x10"), "inf" and "nan", which Python's float() reads otherwise or not.
bool Decimal(std::string_view word) {
    std::size_t i = 0;
    const auto digits = [&] {
        const std::size_t from = i;
        while (i < word.size() && word[i] >= '0' && word[i] <= '9') {
            ++i;
        }
        return i - from;
    };
    if (i < word.size() && (word[i] == '+' || word[i] == '-')) {
        ++i;
    }
    std::size_t mantissa = digits();
    if (i < word.size() && word[i] == '.') {
        ++i;
        mantissa += digits();
    }
    if (mantissa == 0) {
        return false;
    }
    if (i < word.size() && (word[i] == 'e' || word[i] == 'E')) {
        ++i;
        if (i < word.size() && (word[i] == '+' || word[i] == '-')) {
            ++i;
        }
        if (digits() == 0) {
            return false;
        }
    }
    return i == word.size();
}

bool Axis(std::string_view word, std::int32_t& out) {
    if (!Decimal(word)) {
        return false;
    }
    const std::string s(word);
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (s.empty() || end != s.c_str() + s.size() || !std::isfinite(v) || v < -1.0 || v > 1.0) {
        return false;
    }
    out = static_cast<std::int32_t>(std::lround(v * kStickMax));
    return true;
}

// Adds `word` ("A+LSTICK_UP") to the step. False on an unknown name.
bool Keys(std::string_view word, Step& step, std::string& bad) {
    struct Name {
        const char* name;
        std::uint64_t button;
    };
    static constexpr Name kNames[] = {
        {"A", kA},          {"B", kB},           {"X", kX},           {"Y", kY},
        {"L", kL},          {"R", kR},           {"ZL", kZL},         {"ZR", kZR},
        {"PLUS", kPlus},    {"MINUS", kMinus},   {"LCLICK", kLClick}, {"RCLICK", kRClick},
        {"DUP", kDUp},      {"DDOWN", kDDown},   {"DLEFT", kDLeft},   {"DRIGHT", kDRight},
    };
    std::size_t start = 0;
    while (start <= word.size()) {
        std::size_t end = word.find('+', start);
        if (end == std::string_view::npos) {
            end = word.size();
        }
        const std::string key = Upper(word.substr(start, end - start));
        start = end + 1;
        bool found = false;
        for (const Name& n : kNames) {
            if (key == n.name) {
                step.buttons |= n.button;
                found = true;
                break;
            }
        }
        if (!found && (key.rfind("LSTICK_", 0) == 0 || key.rfind("RSTICK_", 0) == 0)) {
            auto& stick = key[0] == 'L' ? step.left : step.right;
            if (!stick) {
                stick = Stick{};
            }
            const std::string dir = key.substr(7);
            found = true;
            if (dir == "UP") {
                stick->y = kStickMax;
            } else if (dir == "DOWN") {
                stick->y = -kStickMax;
            } else if (dir == "LEFT") {
                stick->x = -kStickMax;
            } else if (dir == "RIGHT") {
                stick->x = kStickMax;
            } else {
                found = false;
            }
        }
        if (!found) {
            bad = key;
            return false;
        }
    }
    return true;
}

bool Number(std::string_view word, float& out) {
    if (!Decimal(word)) {
        return false;
    }
    const std::string s(word);
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (s.empty() || end != s.c_str() + s.size() || !std::isfinite(v) || std::fabs(v) > 1e6) {
        return false;
    }
    out = static_cast<float>(v);
    return true;
}

constexpr double kPi = 3.14159265358979323846;

double Wrap(double a) {
    while (a > kPi) {
        a -= 2 * kPi;
    }
    while (a < -kPi) {
        a += 2 * kPi;
    }
    return a;
}

} // namespace

// wear: the PlayerStatus flag of each gear slot (docs/items.md), or nothing.
std::optional<std::string> WearFlag(std::string_view slot) {
    std::string low(slot);
    for (auto& ch : low) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    if (low == "weapon") return "EquipWeapon";
    if (low == "shield") return "EquipShield";
    if (low == "head") return "EquipHeadArmor";
    if (low == "armor") return "EquipArmor";
    if (low == "boots") return "EquipBoot";
    if (low == "hand") return "EquipHandArmor";
    return std::nullopt;
}

// dress: the slot kinds of the game's GameData equip call 0x2df6c80, as the puppet director's kGearKinds
// (coop_puppet.h) names them: sword 0, shield 6, head 7, tunic 8, boots 9, hand 10.
std::optional<std::uint32_t> DressKind(std::string_view slot) {
    std::string low(slot);
    for (auto& ch : low) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    if (low == "weapon") return 0;
    if (low == "shield") return 6;
    if (low == "head") return 7;
    if (low == "armor") return 8;
    if (low == "boots") return 9;
    if (low == "hand") return 10;
    return std::nullopt;
}

namespace {
std::mutex g_dress_mutex;
std::deque<std::uint32_t> g_dress;
}  // namespace

void DressAsk(std::uint32_t kind) {
    std::lock_guard lock(g_dress_mutex);
    g_dress.push_back(kind);
}

std::optional<std::uint32_t> DressNext() {
    std::lock_guard lock(g_dress_mutex);
    if (g_dress.empty()) return std::nullopt;
    const std::uint32_t kind = g_dress.front();
    g_dress.pop_front();
    return kind;
}

// assign: the values of PlayerStatus.AssignableItem.Child / .Adult (Enum,
// GameDataList of build e0f3ccfaf50065ae).
static const std::string_view* AssignableValues(std::size_t& count) {
    static constexpr std::string_view kValues[] = {
        "Empty", "DekuStick", "DekuNut", "Bomb", "Boomerang", "SlingShot", "Hookshot",
        "Longshot", "Hammer", "GlassTruth", "Bombchu", "DinFire", "FaroreWind", "NayruLove",
        "MagicBean", "BottleA", "BottleB", "BottleC", "BottleD", "FishingRod", "Lure",
        "KeatonMask", "SkullMask", "SpookyMask", "BunnyMask", "TruthMask", "GoronMask",
        "ZoraMask", "GerudoMask", "HeavyBoot", "HoverBoot", "Bow", "WeirdEgg", "AlarmCucco",
        "ZeldaLetter", "PocketEgg", "PocketCucco", "CojiroCucco", "OddMushroom", "OddPowder",
        "PoacherSaw", "BrokenSword", "Prescription", "EyeballFrog", "EyeDrop", "ClaimCheck",
        "SheikahWarp", "FireArrow", "IceArrow", "LightArrow", "ScrubBusinessSeed", "BottleE",
        "Amiibo", "SinkLure", "NormalLure"};
    count = std::size(kValues);
    return kValues;
}

bool AssignableItem(std::string_view name) {
    std::size_t count = 0;
    const std::string_view* values = AssignableValues(count);
    for (std::size_t i = 0; i < count; ++i) {
        if (values[i] == name) return true;
    }
    return false;
}

namespace {

constexpr std::uint32_t kGotoTicks = 600;  // 10 s
constexpr float kMovedM = 0.4f;            // movement that teaches the camera model
constexpr double kMinMagnitude = 0.45;     // slower near the point, never a crawl

} // namespace

std::string WarpProblem(std::string_view scene, std::string_view start) {
    if (!CoopTeleport::IsKnownScene(scene)) {
        std::string why = "unknown scene '" + std::string(scene) + "'";
        const auto like = CoopTeleport::ScenesLike(scene);
        if (!like.empty()) {
            why += " (did you mean ";
            for (std::size_t i = 0; i < like.size(); ++i) {
                why += (i ? ", " : "") + like[i];
            }
            why += "?)";
        }
        return why;
    }
    if (!start.empty()) {
        const bool plain = start.size() <= 63 && std::all_of(start.begin(), start.end(), [](unsigned char c) {
            return std::isalnum(c) || c == '_';
        });
        if (!plain) {
            return "bad start name '" + std::string(start) + "' (letters, digits and _ only, at most 63)";
        }
    }
    return {};
}

std::string WarpGiveUpLine(std::string_view target, double seconds, const std::optional<std::string>& scene) {
    std::string line = "coop: test warp to " + std::string(target) + " did not happen in " +
                       std::to_string(static_cast<int>(seconds)) + " s (";
    line += scene ? "scene " + *scene : std::string("no save loaded: Link is in no scene");
    return line + ")";
}

WarpWait::Act WarpWait::Tick(const std::optional<std::string>& scene, bool loading, double now) {
    if (scene && *scene == scene_) return Act::done;
    if (now - since_ > kGiveUpS) return Act::give_up;
    if (loading || now - asked_ < kAgainS) return Act::none;
    asked_ = now;
    return Act::again;
}

bool AllDigits(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
}

// The words of "kill [ID] NAME" and "hit [ID] NAME N": a first word that is all digits is the actor's id (its address, as
// get_world lists it), and then the actor's name must follow (never a number). `at` is where the NAME is; `id` the id
// (0: none given). False for an id of 0 or too long, or an id with no name after it.
bool StrikeId(const std::vector<std::string_view>& w, std::size_t& at, std::uint64_t& id) {
    at = 1;
    id = 0;
    if (w.size() < 2 || !AllDigits(w[1])) {
        return true;
    }
    const std::string_view n = w[1];
    const auto r = std::from_chars(n.data(), n.data() + n.size(), id);
    if (r.ec != std::errc{} || r.ptr != n.data() + n.size() || id == 0 || w.size() < 3 || AllDigits(w[2])) {
        return false;
    }
    at = 2;
    return true;
}

bool ParseTimeOfDay(std::string_view text, std::uint32_t& seconds) {
    struct Word {
        std::string_view name;
        std::uint32_t at;
    };
    static constexpr Word kWords[] = {{"night", 0}, {"midnight", 0}, {"dawn", 6 * 3600}, {"day", 12 * 3600},
                                      {"noon", 12 * 3600}, {"dusk", 18 * 3600}};
    std::string lower(text);
    for (char& ch : lower) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    for (const Word& w : kWords) {
        if (lower == w.name) {
            seconds = w.at;
            return true;
        }
    }
    const auto whole = [](std::string_view part, std::uint32_t& out) {
        const auto r = std::from_chars(part.data(), part.data() + part.size(), out);
        return !part.empty() && part.size() <= 5 && r.ec == std::errc{} && r.ptr == part.data() + part.size();
    };
    if (text.find(':') == std::string_view::npos) {
        std::uint32_t n = 0;
        if (!whole(text, n) || n >= 86400) {
            return false;
        }
        seconds = n;
        return true;
    }
    std::uint32_t parts[3] = {0, 0, 0};
    std::size_t count = 0;
    std::string_view rest = text;
    while (true) {
        const auto colon = rest.find(':');
        const std::string_view piece = rest.substr(0, colon);
        if (count == 3 || !whole(piece, parts[count++])) {
            return false;
        }
        if (colon == std::string_view::npos) {
            break;
        }
        rest = rest.substr(colon + 1);
    }
    if (count < 2 || parts[0] > 23 || parts[1] > 59 || parts[2] > 59) {
        return false;
    }
    seconds = parts[0] * 3600 + parts[1] * 60 + parts[2];
    return true;
}

std::optional<Script> Parse(std::string_view text, std::string& error) {
    Script script;
    int number = 0;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view line = text.substr(pos, end - pos);
        pos = end + 1;
        ++number;
        if (const auto hash = line.find('#'); hash != std::string_view::npos) {
            line = line.substr(0, hash);
        }
        const auto w = Words(line);
        if (w.empty()) {
            continue;
        }
        const std::string cmd = Upper(w[0]);
        const auto fail = [&](const std::string& why) {
            error = "line " + std::to_string(number) + ": " + why;
            return std::nullopt;
        };
        Step step;
        step.line = number;
        std::string bad;
        if (cmd == "WAIT") {
            if (w.size() != 2 || !Ticks(w[1], step.ticks)) {
                return fail("want: wait TICKS");
            }
        } else if (cmd == "HOLD") {
            // An optional mark is said halfway through the hold, while the
            // keys are still down (an item aimed with ZR is put away when it
            // lets go, so a mark after the hold sees nothing in the hand).
            if (w.size() < 3 || w.size() > 4 || !Ticks(w[2], step.ticks)) {
                return fail("want: hold KEYS TICKS [MARK]");
            }
            if (w.size() == 4) {
                step.mark = std::string(w[3]);
            }
            if (!Keys(w[1], step, bad)) {
                return fail("unknown key " + bad);
            }
        } else if (cmd == "PRESS") {
            std::uint32_t ticks = kPressTicks;
            if (w.size() < 2 || w.size() > 3 || (w.size() == 3 && !Ticks(w[2], ticks))) {
                return fail("want: press KEYS [TICKS]");
            }
            if (!Keys(w[1], step, bad)) {
                return fail("unknown key " + bad);
            }
            step.ticks = ticks;
            script.steps.push_back(step);
            Step release;
            release.line = number;
            release.ticks = ticks;
            step = release;
        } else if (cmd == "STICK" || cmd == "RSTICK") {
            Stick s;
            if (w.size() < 4 || w.size() > 5 || !Axis(w[1], s.x) || !Axis(w[2], s.y) ||
                !Ticks(w[3], step.ticks)) {
                return fail("want: " + Upper(w[0]) + " X Y TICKS [KEYS], X and Y from -1 to 1");
            }
            if (w.size() == 5 && !Keys(w[4], step, bad)) {
                return fail("unknown key " + bad);
            }
            (cmd == "STICK" ? step.left : step.right) = s;
        } else if (cmd == "GOTO") {
            step.kind = Kind::go;
            step.ticks = kGotoTicks;
            if (w.size() < 3 || w.size() > 5 || !Number(w[1], step.x) || !Number(w[2], step.z) ||
                (w.size() >= 4 && (!Number(w[3], step.radius) || step.radius < 0.2f)) ||
                (w.size() == 5 && !Ticks(w[4], step.ticks))) {
                return fail("want: goto X Z [RADIUS] [TICKS], radius at least 0.2");
            }
        } else if (cmd == "TOWARD") {
            step.kind = Kind::toward;
            if (w.size() < 4 || w.size() > 5 || !Number(w[1], step.x) || !Number(w[2], step.z) ||
                !Ticks(w[3], step.ticks)) {
                return fail("want: toward X Z TICKS [KEYS]");
            }
            if (w.size() == 5 && !Keys(w[4], step, bad)) {
                return fail("unknown key " + bad);
            }
        } else if (cmd == "WARP") {
            if (w.size() < 2 || w.size() > 3) {
                return fail("want: warp SCENE [START]");
            }
            step.kind = Kind::warp;
            step.mark = std::string(w[1]);
            if (w.size() == 3) {
                step.start = std::string(w[2]);
            }
            if (const auto problem = WarpProblem(w[1], step.start); !problem.empty()) {
                return fail(problem);
            }
        } else if (cmd == "PLACE") {
            step.kind = Kind::place;
            // #196: "place PLATFORM UP": UP metres over the live place of the moving platform of that name nearest
            // our Link (CoopObjects::TestPlatformPlace), for a rider on a floor that waves.
            if (w.size() == 3 && !Number(w[1], step.x) && Number(w[2], step.y)) {
                step.mark = std::string(w[1]);
            } else if (w.size() != 4 || !Number(w[1], step.x) || !Number(w[2], step.y) || !Number(w[3], step.z)) {
                return fail("want: place X Y Z, or place PLATFORM UP");
            }
        } else if (cmd == "FACE") {
            step.kind = Kind::face;
            if (w.size() != 3 || !Number(w[1], step.x) || !Number(w[2], step.z)) {
                return fail("want: face X Z");
            }
        } else if (cmd == "GUARD") {
            // guard ACTOR TICKS (kit-shield-aim): Link is turned to the nearest actor of that name (as `face`), then
            // ZL is held for TICKS: the game's own lock-on and shield (ZL held without the sword raises the shield,
            // tools/autotest/kit_fight.py), so the lock-on keeps him facing it, e.g. a Mirror Shield up at a beam.
            // With no TICKS only the turn (tools/autotest/hookshot.py holds ZL itself after it).
            if (w.size() < 2 || w.size() > 3 || AllDigits(w[1]) || (w.size() == 3 && !Ticks(w[2], step.ticks))) {
                return fail("want: guard ACTOR [TICKS]");
            }
            Step turn;
            turn.line = number;
            turn.kind = Kind::face;
            turn.mark = std::string(w[1]);
            if (w.size() == 3) {
                script.steps.push_back(turn);
                step.buttons = kZL;
            } else {
                step = turn;
            }
        } else if (cmd == "AIM") {
            step.kind = Kind::aim;
            if (w.size() != 4 || !Number(w[1], step.x) || !Number(w[2], step.y) || !Number(w[3], step.z)) {
                return fail("want: aim X Y Z");
            }
        } else if (cmd == "CHAT") {
            if (w.size() < 2) {
                return fail("want: chat TEXT");
            }
            step.kind = Kind::chat;
            const auto from = static_cast<std::size_t>(w[1].data() - line.data());
            const auto to = static_cast<std::size_t>(w.back().data() + w.back().size() - line.data());
            step.mark = std::string(line.substr(from, to - from));
        } else if (cmd == "MENU") {
            // menu customize|close|host|paste|leave|main: the Customize page opened, the menu closed, the game hosts through the
            // Multiplayer page's Host (hookshot.py --host-in-game: LICHII_COOP_TEST_HOST), joins with the clipboard's
            // code as the page's "Paste code and join" (private-lobby-fix), or leaves the
            // session as the page's Leave row does (remount-leave), or the Multiplayer page opened and nothing pressed (its
            // rows for a shot, row 170); `menu open PAGE` (B #138): any page of the tab, nothing pressed (kMenuPages,
            // coop_testinput.h). gear-link: menu look KEY=VALUE (a settings key without look_, e.g. link_gear=hidden;
            // VALUE none unsets it): that part chosen as the Customize page chooses it and worn as when the menu closes.
            // Test only.
            const auto low = [](std::string_view v) {
                std::string out(v);
                std::transform(out.begin(), out.end(), out.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                return out;
            };
            const auto joined = [](const auto& list) {
                std::string out;
                for (std::size_t i = 0; i < list.size(); ++i) out += (i ? "|" : "") + std::string(list[i]);
                return out;
            };
            const std::string page = w.size() >= 2 ? low(w[1]) : std::string{};
            const std::string arg = w.size() == 3 ? low(w[2]) : std::string{};
            if (page == "hold" && w.size() == 4 && low(w[2]) == "release") {
                // row 299 probe (hookshot/src/coop_pause_world.h): menu hold release N, the game's own release of the
                // PauseMgr's hold N at the next menu screen update. Test only.
                step.kind = Kind::menu;
                step.mark = "hold release " + std::string(w[3]);
            } else if (page == "look" && arg.find('=') != std::string::npos) {
                step.kind = Kind::menu;
                step.mark = "look " + arg;
            } else if (page == "open") {
                if (std::find(kMenuPages.begin(), kMenuPages.end(), arg) == kMenuPages.end()) {
                    return fail("want: menu open " + joined(kMenuPages));
                }
                step.kind = Kind::menu;
                step.mark = "open " + arg;
            } else {
                if (w.size() != 2 || std::find(kMenuWords.begin(), kMenuWords.end(), page) == kMenuWords.end()) {
                    return fail("want: menu " + joined(kMenuWords) + ", menu open " + joined(kMenuPages) +
                                ", or menu look KEY=VALUE");
                }
                step.kind = Kind::menu;
                step.mark = page;
            }
        } else if (cmd == "KILL") {
            // kill NAME, or kill ID NAME (the ID is the address get_world lists; the NAME is the one it lists with it)
            std::size_t at = 1;
            if (!StrikeId(w, at, step.id)) {
                return fail("want: kill [ID] ACTOR (an ID needs the actor's name after it)");
            }
            if (w.size() != at + 1) {
                return fail("want: kill [ID] ACTOR");
            }
            step.kind = Kind::kill;
            step.mark = std::string(w[at]);
        } else if (cmd == "DROP") {
            // drop ACTOR METRES: test only (row 178's fall guard): the nearest boss of that name that our game owns
            // is put METRES straight down by the set-matrix call the copies are placed with (a copy: not moved).
            int metres = 0;
            const std::string_view n = w.size() == 3 ? std::string_view(w[2]) : std::string_view();
            const auto r = std::from_chars(n.data(), n.data() + n.size(), metres);
            if (w.size() != 3 || r.ec != std::errc{} || r.ptr != n.data() + n.size() || metres < 1 || metres > 500) {
                return fail("want: drop ACTOR METRES (1 to 500)");
            }
            step.kind = Kind::drop;
            step.mark = std::string(w[1]);
            step.start = std::string(w[2]);
        } else if (cmd == "VERB") {
            // verb ACTOR N: test only (row 287): the boss of that name that our game owns runs action verb N (slot 0)
            // through the game's own request, so a move the harness cannot bring about (his knock-down) is played.
            int verb = 0;
            const std::string_view n = w.size() == 3 ? std::string_view(w[2]) : std::string_view();
            const auto r = std::from_chars(n.data(), n.data() + n.size(), verb);
            if (w.size() != 3 || r.ec != std::errc{} || r.ptr != n.data() + n.size() || verb < 1 || verb > 500) {
                return fail("want: verb ACTOR N (1 to 500)");
            }
            step.kind = Kind::verb;
            step.mark = std::string(w[1]);
            step.start = std::string(w[2]);
        } else if (cmd == "BOSSPHASE") {
            // bossphase ACTOR N: test only (coop_boss_phase.h): the boss of that name is brought into phase N of its
            // fight the game's own way (Phantom Ganon 2: the ball half), in the game that owns it.
            int phase = 0;
            const std::string_view n = w.size() == 3 ? std::string_view(w[2]) : std::string_view();
            const auto r = std::from_chars(n.data(), n.data() + n.size(), phase);
            if (w.size() != 3 || r.ec != std::errc{} || r.ptr != n.data() + n.size() || phase < 1 || phase > 9) {
                return fail("want: bossphase ACTOR N (1 to 9)");
            }
            step.kind = Kind::bossphase;
            step.mark = std::string(w[1]);
            step.start = std::string(w[2]);
        } else if (cmd == "BOSSVAR") {
            // bossvar ACTOR KEY VALUE [FRAMES]: test only: the boss of that name that our game owns has its blackboard
            // key KEY held at VALUE for FRAMES frames through the game's own setter (CoopBrainState::Table::ForceVar),
            // so its AI reads it when it next picks (Morpha's grab: ..._NextTentacleAttack 2).
            if (w.size() != 4 && w.size() != 5) {
                return fail("want: bossvar ACTOR KEY VALUE [FRAMES]");
            }
            step.kind = Kind::bossvar;
            step.mark = std::string(w[1]);
            step.start = std::string(w[2]) + " " + std::string(w[3]) + " " +
                         (w.size() == 5 ? std::string(w[4]) : std::string("1"));
            if (!ReadBossVar(step.start)) {
                return fail("want: bossvar ACTOR KEY VALUE [FRAMES] (a whole number, true or false; 1 to 1200)");
            }
        } else if (cmd == "HIT") {
            int amount = 0;
            std::size_t at = 1;
            if (!StrikeId(w, at, step.id)) {
                return fail("want: hit [ID] ACTOR N (1 to 80; an ID needs the actor's name after it)");
            }
            // `real` last (pg-phase2): the hit goes through the game's damage step as a hit record, so the boss's
            // own hit reaction runs (CoopObjects::QueueTestHit).
            const bool real = w.size() == at + 3 && w[at + 2] == "real";
            const std::size_t words = real ? at + 3 : at + 2;
            const std::string_view n = w.size() == words ? std::string_view(w[at + 1]) : std::string_view();
            const auto r = std::from_chars(n.data(), n.data() + n.size(), amount);
            if (w.size() != words || r.ec != std::errc{} || r.ptr != n.data() + n.size() || amount < 1 || amount > 80) {
                return fail("want: hit [ID] ACTOR N [real] (1 to 80)");
            }
            step.kind = Kind::hit;
            step.mark = std::string(w[at]);
            step.start = real ? "real " + std::to_string(amount) : std::to_string(amount);
        } else if (cmd == "STUN") {
            if (w.size() != 2) {
                return fail("want: stun BOSS");
            }
            step.kind = Kind::stun;
            step.mark = std::string(w[1]);
        } else if (cmd == "HURT") {
            int quarters = 0;
            const std::string_view n = w.size() == 2 ? std::string_view(w[1]) : std::string_view();
            const auto r = std::from_chars(n.data(), n.data() + n.size(), quarters);
            if (w.size() != 2 || r.ec != std::errc{} || r.ptr != n.data() + n.size() || quarters < 1 ||
                quarters > 80) {
                return fail("want: hurt QUARTER_HEARTS (1 to 80)");
            }
            step.kind = Kind::hurt;
            step.mark = std::to_string(quarters);
        } else if (cmd == "TRIALKILL") {
            // trialkill: test only (build-trial-counts-0144, fix 7): the play-test bridge's way to a run's kills
            // (level-ups, picks, the wave-10 boss) without the game's Life step; a commands file's is refused (Do).
            if (w.size() != 1) {
                return fail("want: trialkill");
            }
            step.kind = Kind::trialkill;
        } else if (cmd == "SETTIME") {
            // settime TIME: our clock set to a time of day through the game's own time set (the Sun's Song's call),
            // in solo too (CoopTime::RequestSet). Test only (field-night): Stalchildren rise at night. On a guest the
            // host's clock takes over again.
            std::uint32_t seconds = 0;
            if (w.size() != 2 || !ParseTimeOfDay(w[1], seconds)) {
                return fail("want: settime TIME (H:MM or HH:MM:SS on a 24 hour clock, seconds under 86400, or night, "
                            "midnight, dawn, day, noon, dusk)");
            }
            step.kind = Kind::settime;
            step.start = std::to_string(seconds);
        } else if (cmd == "GIVE") {
            if (w.size() != 2) {
                return fail("want: give ITEM");
            }
            step.kind = Kind::give;
            step.mark = std::string(w[1]);
        } else if (cmd == "EVENT") {
            // event NAME: our game asked to play the event setting NAME (an RSDB EventSetting row) by name, through
            // the hook's live-event requester (the path the shared boss intros take). Test only. boss-route-01112:
            // a boss rush stage reached by `warp` misses the boot event the game's own rematch reserves with the
            // scene change (DreamBossStage's BossStageEnterBase calls: BootEventName), and Barinade and Ganondorf
            // appear only through theirs (DreamBossStage_Rematch_<Boss>_Start: DreamWorld_BossAppear on, the
            // boss's EventTriggerSetWasAppearInEvent); their stages have no asker of their own.
            if (w.size() != 2) {
                return fail("want: event NAME");
            }
            step.kind = Kind::event;
            step.mark = std::string(w[1]);
        } else if (cmd == "AUTOSAVE") {
            // autosave: our game asked for its own autosave, the call its EventTriggerRequestAutoSave node makes
            // (Hookshot; CoopSave::AskOwnAutoSave). Test only. rejoin-host-273-2: a `warp` is a scene change the game
            // never saves on (no save in any run after one), so a scenario that checks a save on disk asks for it.
            if (w.size() != 1) {
                return fail("want: autosave");
            }
            step.kind = Kind::autosave;
        } else if (cmd == "SETFLAG") {
            // setflag NAME VALUE: this game's Int or Bool flag NAME (a GameDataList
            // name) to VALUE, through the game's queue. Test only.
            // (ec checked too: a number past int32 is all digits, so the end alone passed it and the hook's
            // conversion then threw on the game's thread; review-01111-b)
            std::int32_t value = 0;
            const std::string_view n = w.size() == 3 ? std::string_view(w[2]) : std::string_view();
            const auto r = std::from_chars(n.data(), n.data() + n.size(), value);
            if (w.size() != 3 || n.empty() || r.ec != std::errc{} || r.ptr != n.data() + n.size()) {
                return fail("want: setflag NAME VALUE (an Int or Bool flag, a whole number that fits 32 bits)");
            }
            step.kind = Kind::setflag;
            step.mark = std::string(w[1]);
            step.start = std::to_string(value);
        } else if (cmd == "NOFAIRY") {
            // nofairy: every bottle emptied (each BottleItem Enum, coop/host game_items.hpp letters::kBottles, set to
            // Empty: five setenum steps). A bottled fairy makes a lethal hit the game's own death and revive, never
            // down-but-out, so a scenario that downs a player starts with it (tools/autotest/hookshot.py the same).
            if (w.size() != 1) {
                return fail("want: nofairy (no arguments)");
            }
            static constexpr std::string_view kBottleItems[] = {"0x7d48df76", "0x1edd164a", "0xb80c70a8",
                                                                "0xe4c1b1fc", "0x365e1953"};
            step.kind = Kind::setenum;
            step.start = "Empty";
            for (std::size_t i = 0; i + 1 < std::size(kBottleItems); ++i) {
                Step bottle = step;
                bottle.mark = std::string(kBottleItems[i]);
                script.steps.push_back(std::move(bottle));
            }
            step.mark = std::string(kBottleItems[std::size(kBottleItems) - 1]);
        } else if (cmd == "DUMP") {
            // dump TAG: this game's shared dungeon and story flags (their values now) written as JSON next to the
            // commands file (<file>.dump-TAG.json), for tools/autotest/desync_check.py. Test only (play-test kit).
            const auto tag_char = [](char c) {
                return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '-' || c == '_';
            };
            if (w.size() != 2 || w[1].empty() || !std::all_of(w[1].begin(), w[1].end(), tag_char)) {
                return fail("want: dump TAG (letters, digits, - and _)");
            }
            step.kind = Kind::dump;
            step.mark = std::string(w[1]);
        } else if (cmd == "SETENUM") {
            // setenum NAME VALUE: this game's Enum flag NAME (a GameDataList name,
            // or 0x and its hash: a Threads of Time quest's name is not in the
            // romfs) to the value named VALUE (flag_hash), through the game's
            // queue. Test only (issue 193).
            if (w.size() != 3) {
                return fail("want: setenum NAME VALUE (an Enum flag, or 0xHASH, and a value's name)");
            }
            step.kind = Kind::setenum;
            step.mark = std::string(w[1]);
            step.start = std::string(w[2]);
        } else if (cmd == "WEAR") {
            if (w.size() != 3 || !WearFlag(w[1])) {
                return fail("want: wear weapon|shield|head|armor|boots|hand NAME");
            }
            step.kind = Kind::wear;
            step.start = std::string(w[1]);
            step.mark = std::string(w[2]);
        } else if (cmd == "DRESS") {
            std::string low;
            if (w.size() == 2) {
                low = std::string(w[1]);
                for (auto& ch : low) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            if (w.size() != 2 || (low != "all" && !DressKind(w[1]))) {
                return fail("want: dress weapon|shield|head|armor|boots|hand|all");
            }
            step.kind = Kind::dress;
            step.start = low;
        } else if (cmd == "ASSIGN") {
            if (w.size() != 2 || !AssignableItem(w[1])) {
                return fail("want: assign ITEM (Bow, Hookshot, Hammer, SlingShot, Bomb, ...: "
                            "the item button enum's names)");
            }
            step.kind = Kind::assign;
            step.mark = std::string(w[1]);
        } else if (cmd == "SYNC") {
            std::uint32_t games = 0;
            if (w.size() != 3 || !Ticks(w[2], games) || games < 1 || games > 4) {
                return fail("want: sync NAME GAMES (one word, then 1 to 4)");
            }
            step.kind = Kind::sync;
            step.mark = std::string(w[1]);
            step.ticks = games;
        } else if (cmd == "MARK") {
            if (w.size() != 2) {
                return fail("want: mark NAME (one word)");
            }
            step.kind = Kind::mark;
            step.mark = std::string(w[1]);
        } else if (cmd == "AWAIT") {
            // tools/autotest/hookshot.py's own step (row 325): it reads the game's log until a new line matches, the
            // module is never asked anything for it (never in the commands file). One scenario grammar for both
            // readers: its shape is checked here and it makes no module step (test_hookshot.py checks that every
            // verb the runner reads is one of this parser's).
            if (w.size() < 3 || !RunnerTicks(w[1])) {
                return fail("want: await TICKS REGEX (the runner's own step)");
            }
            continue;
        } else if (cmd == "LOADSAVE") {
            // tools/autotest/hookshot.py's own step too (smoke-b-in-load): "loadsave TICKS", A until this game's log
            // says its save load, else the runner's SETUP-FAIL. Its shape only: it makes no module step.
            if (w.size() != 2 || !RunnerTicks(w[1])) {
                return fail("want: loadsave TICKS (the runner's own step)");
            }
            continue;
        } else if (cmd == "SKIPTO") {
            // tools/autotest/hookshot.py's own step too (epona-seen): "skipto MARK REGEX", the script goes on at the
            // later mark once the game's log has a matching line. Its shape only: a script played here never skips.
            if (w.size() < 3) {
                return fail("want: skipto MARK REGEX (the runner's own step)");
            }
            continue;
        } else if (cmd == "SONG") {
            // epona-seen-2: "song NAME [HOLD [GAP]]", an Ocarina song written out as its key presses by the runners
            // from the ONE key table (tools/autotest/ocarina_notes.py expand: hookshot.py, and run.ps1 before the
            // emulator reads the script). Its shape only; the module never plays one: a script that still has one
            // when it is loaded is refused (Load, PlayNow), so a song is never skipped without a word.
            if (w.size() < 2 || w.size() > 4 || (w.size() >= 3 && !SongTicks(w[2])) || (w.size() >= 4 && !SongTicks(w[3]))) {
                return fail("want: song NAME [HOLD [GAP]] (the runner's own step)");
            }
            if (!script.song_line) {
                script.song_line = number;
            }
            continue;
        } else if (cmd == "BURST") {
            // tools/autotest/hookshot.py's own step too (issue 166): "burst NAME FRAMES [TICKS REGEX]", the game held
            // and shot frame by frame through the bridge; nothing for the module. Its shape only.
            if (!(w.size() == 3 || w.size() >= 5) || !BurstName(w[1]) || !BurstFrames(w[2]) ||
                (w.size() >= 5 && !RunnerTicks(w[3]))) {
                return fail("want: burst NAME FRAMES [TICKS REGEX] (the runner's own step)");
            }
            continue;
        } else {
            return fail("unknown command " + std::string(w[0]));
        }
        script.steps.push_back(std::move(step));
    }
    if (script.steps.empty()) {
        error = "no steps";
        return std::nullopt;
    }
    return script;
}

std::string SongNotWrittenOut(const Script& script) {
    if (!script.song_line) {
        return {};
    }
    return "line " + std::to_string(script.song_line) +
           ": SETUP-FAIL song not written out as presses (tools/autotest/run.ps1 and hookshot.py write it out from "
           "ocarina_notes.py; the module never plays a song line)";
}

Runner::Runner(Script script) : script_(std::move(script)) {}

bool Runner::Steering() const {
    return index_ < script_.steps.size() && (script_.steps[index_].kind == Kind::go ||
                                             script_.steps[index_].kind == Kind::toward);
}

// The left stick now points at `stick_angle` (none: centred or not ours).
// A new direction starts a new window to learn from.
void Runner::Hold(std::optional<double> stick_angle, double now_s) {
    const bool same = stick_angle && stick_angle_ &&
                      std::fabs(Wrap(*stick_angle - *stick_angle_)) < 0.2;
    if (!same) {
        stick_since_ = now_s;
        window_pos_.reset();
    }
    stick_angle_ = stick_angle;
}

// Learns the camera from how Link moved while the stick held one direction:
// from kSettleS after it took that direction, every 0.4 m walked.
void Runner::Learn(double now_s, std::optional<std::array<float, 2>> player) {
    if (player && prev_player_ &&
        std::hypot((*player)[0] - (*prev_player_)[0], (*player)[1] - (*prev_player_)[1]) > 3.0f) {
        // A jump: a new scene or a warp, with a new camera. Learn again.
        heading_.reset();
        mirror_known_ = false;
        mirror_ = 1.0;
        window_pos_.reset();
    }
    if (player) {
        prev_player_ = player;
    }
    if (!player || !stick_angle_ || now_s - stick_since_ < kSettleS) {
        return;
    }
    if (!window_pos_) {
        window_pos_ = player;
        return;
    }
    const float dx = (*player)[0] - (*window_pos_)[0];
    const float dz = (*player)[1] - (*window_pos_)[1];
    if (std::hypot(dx, dz) < kMovedM) {
        return;
    }
    const double seen = std::atan2(dz, dx);
    const double stick = *stick_angle_ - kPi / 2;
    if (heading_ && !mirror_known_) {
        // The probe: stick off up (right first). Unmirrored, Link walks the
        // stick's turn from heading; mirrored, the same turn the other way.
        if (std::fabs(stick) > 0.7) {  // any stick well off up tells the two apart
            const double plain = std::fabs(Wrap(seen - (*heading_ + stick)));
            const double flipped = std::fabs(Wrap(seen - (*heading_ - stick)));
            mirror_ = plain <= flipped ? 1.0 : -1.0;
            mirror_known_ = true;
        }
        window_pos_ = player;
        return;
    }
    const double fresh = Wrap(seen - mirror_ * stick);
    heading_ = heading_ ? Wrap(*heading_ + 0.5 * Wrap(fresh - *heading_)) : fresh;
    window_pos_ = player;
}

void Runner::Advance(double now_s, std::optional<std::array<float, 2>> player,
                     std::vector<std::string>& log, std::optional<Camera> camera) {
    camera_ = camera;
    Learn(now_s, player);
    while (index_ < script_.steps.size()) {
        const Step& s = script_.steps[index_];
        const double length = static_cast<double>(s.ticks) / kTicksPerSecond;
        if (s.kind == Kind::mark) {
            log.push_back("mark " + s.mark);
            ++index_;  // the next step starts when this one did
            continue;
        }
        if (s.kind == Kind::sync) {
            if (!barrier_ || barrier_(s.mark, s.ticks)) {
                log.push_back("sync " + s.mark + " passed");
                ++index_;
                step_start_ = now_s;  // what follows starts together in every game
                continue;
            }
            out_ = Output{};  // let go of every button while we wait
            Hold(std::nullopt, now_s);
            return;
        }
        if (s.kind == Kind::warp || s.kind == Kind::give || s.kind == Kind::wear ||
            s.kind == Kind::assign || s.kind == Kind::dress || s.kind == Kind::chat || s.kind == Kind::kill || s.kind == Kind::drop || s.kind == Kind::verb || s.kind == Kind::bossphase || s.kind == Kind::bossvar || s.kind == Kind::hurt ||
            s.kind == Kind::hit || s.kind == Kind::stun ||
            s.kind == Kind::setflag || s.kind == Kind::setenum || s.kind == Kind::menu || s.kind == Kind::dump ||
            s.kind == Kind::event || s.kind == Kind::autosave || s.kind == Kind::settime || s.kind == Kind::trialkill) {
            requests_.push_back(Request{s.kind, s.mark, s.start, {}, s.id});
            ++index_;
            continue;
        }
        if (s.kind == Kind::place || s.kind == Kind::face || s.kind == Kind::aim) {
            requests_.push_back(Request{s.kind, s.mark, {}, {s.x, s.y, s.z}});
            ++index_;
            continue;
        }
        if (s.kind == Kind::go) {
            const bool there =
                player && std::hypot(s.x - (*player)[0], s.z - (*player)[1]) <= s.radius;
            if (there || now_s - step_start_ >= length) {
                if (!there) {
                    log.push_back("goto timed out at line " + std::to_string(s.line));
                }
                ++index_;
                step_start_ = now_s;
                aimed_at_ = -1.0;
                progress_pos_.reset();
                continue;
            }
            Steer(s, now_s, player);
            return;
        }
        if (s.kind == Kind::timed && !s.mark.empty() && marked_index_ != index_ &&
            now_s - step_start_ >= length / 2) {
            log.push_back("mark " + s.mark);  // hold KEYS TICKS MARK: halfway
            marked_index_ = index_;
        }
        if (now_s - step_start_ >= length) {
            ++index_;
            step_start_ += length;  // timed steps keep exact time between them
            aimed_at_ = -1.0;
            continue;
        }
        if (s.kind == Kind::toward) {
            Steer(s, now_s, player);
            return;
        }
        out_ = Output{s.buttons, s.left, s.right};
        std::optional<double> angle;
        if (s.left && (s.left->x != 0 || s.left->y != 0)) {
            angle = std::atan2(static_cast<double>(s.left->y), s.left->x);
        }
        Hold(angle, now_s);
        return;
    }
    out_ = Output{};
    Hold(std::nullopt, now_s);
}

void Runner::Steer(const Step& step, double now_s, std::optional<std::array<float, 2>> player) {
    out_.buttons = step.buttons;
    out_.right.reset();
    if (!player) {
        out_.left = Stick{0, 0};
        Hold(std::nullopt, now_s);
        return;
    }
    // Keep the last aim for a while so Link walks one way long enough to
    // learn from; a toward step aims once.
    const double dist = std::hypot(step.x - (*player)[0], step.z - (*player)[1]);
    // With the camera given, aim every frame (it turns as Link walks); else
    // keep an aim long enough to learn from, shorter when close.
    const double every = camera_ ? 0.0 : (dist > 2.5 ? kAimEveryS : 0.1);
    const bool keep = aimed_at_ >= 0.0 && out_.left && now_s >= detour_until_ &&
                      (step.kind == Kind::toward || now_s - aimed_at_ < every);
    if (keep) {
        return;
    }
    // Stuck (a wall, the other player's puppet): no progress for kStuckS
    // turns the push a quarter turn, the other side each time, for a moment.
    if (!progress_pos_ || std::hypot((*player)[0] - (*progress_pos_)[0],
                                     (*player)[1] - (*progress_pos_)[1]) >= 0.3f) {
        progress_pos_ = player;
        progress_at_ = now_s;
    } else if (now_s - progress_at_ >= kStuckS) {
        detour_until_ = now_s + kDetourS;
        detour_side_ = -detour_side_;
        progress_pos_ = player;
        progress_at_ = now_s;
    }
    const double detour = now_s < detour_until_ ? detour_side_ * kPi / 2 : 0.0;
    if (camera_) {
        // Straight from the camera: the stick that walks Link toward the point.
        double wx = step.x - (*player)[0];
        double wz = step.z - (*player)[1];
        const double len = std::hypot(wx, wz);
        if (len > 1e-6) {
            wx /= len;
            wz /= len;
        }
        double sx = wx * camera_->right_x + wz * camera_->right_z;
        double sy = wx * camera_->forward_x + wz * camera_->forward_z;
        double angle = std::atan2(sy, sx) + detour;
        const double magnitude = (step.kind == Kind::go && detour == 0.0)
                                     ? std::clamp(dist / 2.0, kMinMagnitude, 1.0)
                                     : 1.0;
        out_.left = Stick{
            static_cast<std::int32_t>(std::lround(std::cos(angle) * magnitude * kStickMax)),
            static_cast<std::int32_t>(std::lround(std::sin(angle) * magnitude * kStickMax))};
        aimed_at_ = now_s;
        Hold(angle, now_s);
        return;
    }
    // No camera model yet: stick up, then stick right once, and learn from both.
    double angle = (!heading_ ? kPi / 2 : 0.0) + detour;
    double magnitude = 1.0;
    if (heading_ && mirror_known_) {
        const double want = std::atan2(step.z - (*player)[1], step.x - (*player)[0]);
        angle = kPi / 2 + mirror_ * Wrap(want - *heading_) + detour;
        if (step.kind == Kind::go && detour == 0.0) {
            magnitude = std::clamp(dist / 2.0, kMinMagnitude, 1.0);
        }
    }
    out_.left = Stick{static_cast<std::int32_t>(std::lround(std::cos(angle) * magnitude * kStickMax)),
                      static_cast<std::int32_t>(std::lround(std::sin(angle) * magnitude * kStickMax))};
    aimed_at_ = now_s;
    Hold(angle, now_s);
}

std::optional<AimNudged> AimNudge(const std::array<float, 3>& at, const std::array<float, 3>& flight,
                                  const std::array<float, 3>& target, float max_deg, float max_side_m) {
    const float d[3] = {target[0] - at[0], target[1] - at[1], target[2] - at[2]};
    const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    const float fl = std::sqrt(flight[0] * flight[0] + flight[1] * flight[1] + flight[2] * flight[2]);
    if (!std::isfinite(dl) || !std::isfinite(fl) || !std::isfinite(max_deg) || !std::isfinite(max_side_m) || dl < 1e-3f || fl < 1e-6f) {
        return std::nullopt;
    }
    const float f[3] = {flight[0] / fl, flight[1] / fl, flight[2] / fl};
    const float along = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];   // how far along the flight the target is passed
    AimNudged out;
    out.off_deg = std::acos(std::clamp(along / dl, -1.0f, 1.0f)) * 57.2957795f;
    out.side_m = dl * std::sin(out.off_deg / 57.2957795f);
    if (along <= 0.0f || out.off_deg > max_deg || out.side_m > max_side_m) return out;
    // The place whose line along f goes through the target, `along` before it: only the sideways miss is taken away.
    std::array<float, 3> p{};
    for (int i = 0; i < 3; ++i) p[i] = target[i] - f[i] * along;
    out.put = p;
    return out;
}

} // namespace CoopTestInput

namespace CoopTestInput {

std::optional<BossVar> ReadBossVar(std::string_view text) {
    const auto a = text.find(' ');
    const auto b = a == std::string_view::npos ? a : text.find(' ', a + 1);
    if (a == 0 || b == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view value = text.substr(a + 1, b - a - 1);
    const std::string_view frames = text.substr(b + 1);
    BossVar out;
    out.key = std::string(text.substr(0, a));
    if (value == "true" || value == "false") {
        out.value = value == "true" ? 1 : 0;
    } else {
        const auto r = std::from_chars(value.data(), value.data() + value.size(), out.value);
        if (r.ec != std::errc{} || r.ptr != value.data() + value.size()) {
            return std::nullopt;
        }
    }
    const auto r = std::from_chars(frames.data(), frames.data() + frames.size(), out.frames);
    if (r.ec != std::errc{} || r.ptr != frames.data() + frames.size() || out.frames < 1 || out.frames > 1200) {
        return std::nullopt;
    }
    return out;
}

const std::vector<Kind>& ActKinds() {
    static const std::vector<Kind> kinds = {Kind::kill, Kind::hit,  Kind::hurt,    Kind::place, Kind::face,
                                            Kind::aim,  Kind::wear, Kind::dress,   Kind::assign, Kind::chat,
                                            Kind::menu, Kind::setflag, Kind::setenum, Kind::verb, Kind::bossphase, Kind::bossvar,
                                            Kind::event, Kind::settime, Kind::trialkill};   // a boss stage's boot event after a warp (boss-hit-react-138)
    return kinds;
}

const char* KindWord(Kind kind) {
    switch (kind) {
    case Kind::timed: return "timed";
    case Kind::mark: return "mark";
    case Kind::go: return "goto";
    case Kind::toward: return "toward";
    case Kind::warp: return "warp";
    case Kind::give: return "give";
    case Kind::wear: return "wear";
    case Kind::assign: return "assign";
    case Kind::dress: return "dress";
    case Kind::chat: return "chat";
    case Kind::place: return "place";
    case Kind::face: return "face";
    case Kind::aim: return "aim";
    case Kind::kill: return "kill";
    case Kind::hurt: return "hurt";
    case Kind::hit: return "hit";
    case Kind::stun: return "stun";
    case Kind::drop: return "drop";
    case Kind::verb: return "verb";
    case Kind::bossphase: return "bossphase";
    case Kind::bossvar: return "bossvar";
    case Kind::setflag: return "setflag";
    case Kind::setenum: return "setenum";
    case Kind::event: return "event";
    case Kind::sync: return "sync";
    case Kind::menu: return "menu";
    case Kind::dump: return "dump";
    case Kind::autosave: return "autosave";
    case Kind::settime: return "settime";
    case Kind::trialkill: return "trialkill";
    }
    return "?";
}

std::string NotAllowed(const Script& script, const std::vector<Kind>& allowed) {
    for (const Step& s : script.steps) {
        if (std::find(allowed.begin(), allowed.end(), s.kind) != allowed.end()) {
            continue;
        }
        std::string list;
        for (const Kind k : allowed) {
            list += (list.empty() ? "" : " ") + std::string(KindWord(k));
        }
        return "line " + std::to_string(s.line) + ": " + KindWord(s.kind) + " is not allowed here (allowed: " + list + ")";
    }
    return {};
}

} // namespace CoopTestInput

#ifdef LICHII_COOP

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>

#include "common/logging.h"
#include "coop/host/flags.hpp"
#include "coop/host/game_flags.hpp"
#include "coop/host/player_reader.hpp"
#include "coop_brain_state.h"
#include "coop_cheat_give.h"
#include "coop_cheats.h"
#include "coop_every.h"
#include "coop_boss.h"
#include "coop_camera.h"
#include "coop_flags.h"
#include "coop_dungeon.h"
#include "coop_hook.h"
#include "coop_link_life.h"
#include "coop_objects.h"
#include "coop_rogue_spawn.h"
#include "coop_save.h"
#include "coop_saved_fights.h"
#include "coop_story.h"
#include "coop_time.h"
#include "coop_world_snapshot.h"
#include "core/arm/debug.h"
#include "core/core.h"
#include "core/hle/kernel/k_process.h"
#include "core/loader/loader.h"
#include "core/memory.h"
#ifndef COOP_HOOKSHOT
#include "hid_core/frontend/emulated_controller.h"
#include "hid_core/hid_core.h"
#include "hid_core/hid_types.h"
#endif

namespace CoopTestInput {

namespace {

using Clock = std::chrono::steady_clock;

MenuOpener g_menu_opener;  // (set once at the module's start, before any script runs)

// What the injector gives the pad: written on the present thread, read on
// the input thread.
struct Shared {
    std::mutex mutex;
    Output out;
};

struct Running {
    std::unique_ptr<Runner> runner;
    std::shared_ptr<Shared> shared;
    Clock::time_point start;
#ifndef COOP_HOOKSHOT
    Core::HID::EmulatedController* controller = nullptr;
#endif
};

struct State {
    bool checked_env = false;
    std::optional<std::array<float, 3>> link;  // our Link's place this frame (x, height, z)
    std::filesystem::path path;  // empty: off
    std::filesystem::file_time_type seen_time{};
    std::uintmax_t seen_size = 0;
    bool seen = false;
    CoopEvery::Every check{CoopEvery::kQuarterUs};
    Kernel::KProcess* process = nullptr;
    u64 main = 0;
    std::optional<Running> running;
    struct PendingWarp {
        std::string scene;
        std::string start;
        WarpWait wait;
        int asks = 1;                              // times the request was written (the first one logs)
        bool said_waiting = false;                 // "no save loaded yet" said once
    };
    std::optional<PendingWarp> warp;
} g_state;  // only touched on the present thread
// g_state's lock: OnFrame (the present thread) and the play-test bridge (PlayNow on the held calc thread; the flag
// reads on its own thread). Recursive: PlayNow's dump reads the flags.
std::recursive_mutex g_play_mu;

// The emulator plays LICHII_COOP_TEST_SCRIPT whole, input and all. Hookshot's
// driver (tools/autotest/hookshot.py) gives the input through Hookshot's
// control bridge and writes only the steps that need the game's inside (place,
// give, assign, chat, setflag, setenum, wear, kill) to LICHII_COOP_TEST_COMMANDS,
// a few lines at a time; the module plays them at once and empties the file,
// so the driver knows they were taken.
#ifdef COOP_HOOKSHOT
#define COOP_TEST_ENV "LICHII_COOP_TEST_COMMANDS"
#else
#define COOP_TEST_ENV "LICHII_COOP_TEST_SCRIPT"
#endif
#define COOP_WIDEN2(x) L##x
#define COOP_WIDEN(x) COOP_WIDEN2(x)

std::filesystem::path EnvPath() {
#ifdef _WIN32
    wchar_t* value = nullptr;
    std::size_t size = 0;
    if (_wdupenv_s(&value, &size, COOP_WIDEN(COOP_TEST_ENV)) != 0 || value == nullptr) {
        return {};
    }
    std::filesystem::path p(value);
    std::free(value);
    return p;
#else
    const char* value = std::getenv(COOP_TEST_ENV);
    return value ? std::filesystem::path(value) : std::filesystem::path{};
#endif
}

#ifndef COOP_HOOKSHOT
Core::HID::EmulatedController* PickController(Core::System& system) {
    auto& hid = system.HIDCore();
    auto* player1 = hid.GetEmulatedController(Core::HID::NpadIdType::Player1);
    if (player1 != nullptr && player1->IsConnected()) {
        return player1;
    }
    auto* handheld = hid.GetEmulatedController(Core::HID::NpadIdType::Handheld);
    if (handheld != nullptr && handheld->IsConnected()) {
        return handheld;
    }
    return nullptr;
}
#endif

// Link's position (x, z), for goto and toward.
std::optional<std::array<float, 2>> PlayerXZ(Core::System& system) {
    auto* process = system.ApplicationProcess();
    if (process == nullptr) {
        return std::nullopt;
    }
    if (process != g_state.process) {
        g_state.process = process;
        Loader::AppLoader::Modules modules;
        if (system.GetAppLoader().ReadNSOModules(modules) != Loader::ResultStatus::Success ||
            modules.empty()) {
            modules = Core::FindModules(process);
        }
        g_state.main = 0;
        for (const auto& [address, name] : modules) {
            if (name == "main" || name.starts_with("main.")) {
                g_state.main = address;
            }
        }
        if (g_state.main == 0) {
            g_state.main = GetInteger(Core::FindMainModuleEntrypoint(process));
        }
    }
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), g_state.main);
    coop::host::PlayerReader reader(memory);
    const auto p = reader.read_position();
    if (!p) {
        g_state.link.reset();
        return std::nullopt;
    }
    g_state.link = std::array<float, 3>{(*p)[0], (*p)[1], (*p)[2]};
    return std::array<float, 2>{(*p)[0], (*p)[2]};
}

// The camera's ground directions from the last frame's world-to-clip matrix
// (row-major): clip w grows along the view (row 3), clip x to the right
// (row 0). Nothing when there is no recent camera or it looks straight down.
std::optional<Runner::Camera> CameraXZ() {
    const auto frame = CoopCamera::Latest();
    if (!frame || Clock::now() - frame->at > std::chrono::milliseconds(500)) {
        return std::nullopt;
    }
    const auto& m = frame->clip_from_world;
    const float fl = std::hypot(m[12], m[14]);
    const float rl = std::hypot(m[0], m[2]);
    if (fl < 1e-4f || rl < 1e-4f) {
        return std::nullopt;
    }
    return Runner::Camera{m[12] / fl, m[14] / fl, m[0] / rl, m[2] / rl};
}

// warp: asks the game's own sequence for a scene change. ChangeBancOnMain
// changes scene when Sequence_ReservedNextBanc is set (and clears it);
// ChangeBancOnEvent also reads Sequence_ReservedNextStartPosName. The start
// name is written first, so it is there when the scene is read.
// Nothing is written for a scene the game does not have (WarpProblem), whoever asked: false then. `log`: the
// request's own line; a re-ask (every 0.5 s) writes the same and says nothing.
// No start given: the scene's first start point (CoopTeleport::DefaultStart, as CoopTeleport::MapChange does). Before,
// nothing was written there, so the start name of the scene Link was in stayed: the new scene has no such start, Link
// was put at the scene's origin and fell out of the world, and every respawn did the same (rc17f smoke
// rc0121-c5e293a23, game B: 'test warp to KakarikoVillage_Child (start -)' from the bridge's warp during an event,
// then Link at (0, -9.6, 0) and a void-out loop: no pause menu could open). A scene the list has no start for: as before.
bool Warp(Core::System& system, const std::string& scene, const std::string& asked_start, bool log) {
    const std::string start = asked_start.empty() ? CoopTeleport::DefaultStart(scene).value_or(std::string()) : asked_start;
    if (const auto problem = WarpProblem(scene, start); !problem.empty()) {
        LOG_ERROR(Core, "coop: test warp to {} refused, nothing written: {}", scene, problem);
        return false;
    }
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), g_state.main);
    coop::host::GameFlags flags(memory);
    const auto banc = coop::host::flag_hash("Sequence_ReservedNextBanc");
    const auto start_name = coop::host::flag_hash("Sequence_ReservedNextStartPosName");
    const auto position = coop::host::flag_hash("Sequence_ReservedNextPosition");
    const auto start_type = flags.find_type(start_name);
    bool start_ok = start.empty();
    if (!start.empty() && start_type == 16) {
        start_ok = coop::host::GameFlags::set_string64_now(memory, start_name, start);
    }
    // A scene of the other era (X_Adult, X_Child) also asks for that age:
    // Sequence_IsChildhood (a bool in GameDataList) is set through the game's
    // queue before the scene change is asked, so Link loads at that age.
    const auto childhood = coop::host::flag_hash("Sequence_IsChildhood");
    const std::string_view name = scene;
    std::optional<bool> child;
    if (name.size() > 6 && name.substr(name.size() - 6) == "_Adult") {
        child = false;
    } else if (name.size() > 6 && name.substr(name.size() - 6) == "_Child") {
        child = true;
    }
    const bool era_ok = child && coop::host::GameFlags::set_bool(memory, childhood, *child);
    const bool banc_ok = coop::host::GameFlags::set_string64_now(memory, banc, scene);
    if (!log) {
        return true;
    }
    LOG_INFO(Core,
             "coop: test warp to {} (start {}): scene {} (type {}), start {} (type {}), "
             "position type {}, childhood {} {} (type {})",
             scene, start.empty() ? "-" : asked_start.empty() ? start + " (its first)" : start, banc_ok ? "set" : "NOT set",
             flags.find_type(banc).value_or(-1), start_ok ? "set" : "NOT set",
             start_type.value_or(-1), flags.find_type(position).value_or(-1),
             !child ? "-" : *child ? "child" : "adult", era_ok ? "set" : "NOT set",
             flags.find_type(childhood).value_or(-1));
    return true;
}

// wear: writes the String64 flag PlayerStatus.Equip<slot> straight into the
// game's table. Only the flag changes (the sampler sends it in PLAYER_EQUIP,
// so the other games' puppets wear it); this game's own Link is not changed.
void Wear(Core::System& system, const std::string& slot, const std::string& name) {
    const auto flag = WearFlag(slot);
    if (!flag) {
        return;
    }
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), g_state.main);
    // "none" empties the flag: the piece is taken off (a mask, boots).
    const bool ok = coop::host::GameFlags::set_string64_now(
        memory, coop::host::flag_hash(std::string("PlayerStatus.") + *flag),
        name == "none" ? std::string{} : name);
    LOG_INFO(Core, "coop: test wear {} {}: {}", slot, name, ok ? "set" : "NOT set");
}

// assign: puts ITEM on ZR through the game's own Enum queue, for both ages
// (only the one in play counts). Test only: the item must be owned to be
// used. The menu does the same when the player picks it.
void Assign(Core::System& system, const std::string& item) {
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), g_state.main);
    const std::uint32_t value = coop::host::flag_hash(item);
    bool all = true;
    for (const char* flag : {"PlayerStatus.AssignableItem.Child", "PlayerStatus.AssignableItem.Adult"}) {
        all = coop::host::GameFlags::set_enum(memory, coop::host::flag_hash(flag), value) && all;
    }
    LOG_INFO(Core, "coop: test assign {}: {}", item, all ? "set" : "NOT set");
}

namespace {
// A 0x name (0x and 1 to 8 hex digits, not 0) as its hash; else the flag_hash of the name.
std::uint32_t NameHash(std::string_view name) {
    if (name.size() > 2 && name.size() <= 10 && name[0] == '0' && (name[1] == 'x' || name[1] == 'X')) {
        std::uint32_t hash = 0;
        const char* end = name.data() + name.size();
        if (std::from_chars(name.data() + 2, end, hash, 16).ptr == end && hash != 0) return hash;
        return 0;
    }
    return coop::host::flag_hash(std::string(name));
}
}  // namespace

// setflag: this game's Int flag, or else its Bool flag, of that name to the
// value, through the game's own queue (issue 130: shop-buy empties the kit
// saves' Deku Shield and fills the wallet). A max-rule item lowered so stays
// in this game (FlagWatcher max_drops_kept). Test only.
void SetFlag(Core::System& system, const std::string& name, int value) {
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), g_state.main);
    // setflag key64:0xKEY 1: a placement's saved key (a silver rupee token, a counter), as the game's own taking
    // of it writes it (row 98(2) probe hs-event-result).
    if (name.starts_with("key64:0x") || name.starts_with("key64:0X")) {
        std::uint64_t key = 0;
        const char* end = name.data() + name.size();
        const bool parsed = std::from_chars(name.data() + 8, end, key, 16).ptr == end && key != 0;
        const bool ok = parsed && coop::host::GameFlags::set_key64(memory, key, value != 0);
        LOG_INFO(Core, "coop: test setflag {} (key64) {}: {}", name, value, ok ? "set" : "NOT set");
        return;
    }
    const std::uint32_t hash = NameHash(name);
    coop::host::GameFlags flags(memory);
    bool ok = false;
    const char* type = "unknown";
    if (flags.get_int(hash) && CoopCheatGive::LinkBacked(hash) != CoopCheatGive::LinkWord::none) {
        // PlayerStatus.Life/MaxLife/MP: the game keeps it in our Link's Life component (MP: its magic record) and writes
        // the flag from it every frame, so that is written first (else the next frame puts the old value back).
        type = CoopCheatGive::LinkBacked(hash) == CoopCheatGive::LinkWord::mp ? "int, our Link's magic record"
                                                                              : "int, our Link's Life component";
        CoopLinkLife::GameLinkLife link(system, g_state.main);
        const auto word = CoopCheatGive::LinkBacked(hash);
        const bool in = word == CoopCheatGive::LinkWord::max  ? link.set_max(value)
                        : word == CoopCheatGive::LinkWord::mp ? (link.set_mp(value) || true)   // (no record: the flag alone)
                                                              : link.set_life(value);
        ok = in && coop::host::GameFlags::set_int(memory, hash, value);
    } else if (flags.get_int(hash)) {
        type = "int";
        ok = coop::host::GameFlags::set_int(memory, hash, value);
    } else if (flags.get_bool(hash)) {
        type = "bool";
        ok = coop::host::GameFlags::set_bool(memory, hash, value != 0);
    }
    LOG_INFO(Core, "coop: test setflag {} ({}) {}: {}", name, type, value, ok ? "set" : "NOT set");
}

}  // namespace (SharedFlags and the flag reads are public: the play-test bridge's state and dump)

std::vector<std::pair<std::string, std::int32_t>> SharedFlags(Core::System& system) {
    std::lock_guard play_lock(g_play_mu);
    PlayerXZ(system);  // (finds main once a process runs)
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), g_state.main);
    coop::host::GameFlags flags(memory);
    std::vector<std::pair<std::string, std::int32_t>> out;
    for (const auto& f : CoopDungeon::Flags()) {
        if (f.is_int) {
            if (const auto v = flags.get_int(f.hash)) out.emplace_back(f.name, *v);
        } else if (const auto b = flags.get_bool(f.hash)) {
            out.emplace_back(f.name, *b ? 1 : 0);
        }
    }
    for (const auto& f : CoopStory::Flags()) {
        if (const auto v = flags.get_bool(f.hash)) out.emplace_back(f.name, *v ? 1 : 0);
    }
    return out;
}

std::optional<std::int32_t> FlagInt(Core::System& system, std::string_view name) {
    std::lock_guard play_lock(g_play_mu);
    PlayerXZ(system);
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), g_state.main);
    coop::host::GameFlags flags(memory);
    const auto hash = coop::host::flag_hash(std::string(name));
    if (const auto v = flags.get_int(hash)) return v;
    if (const auto b = flags.get_bool(hash)) return *b ? 1 : 0;
    return std::nullopt;
}

std::optional<std::string> FlagText(Core::System& system, std::string_view name) {
    std::lock_guard play_lock(g_play_mu);
    PlayerXZ(system);
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), g_state.main);
    return coop::host::GameFlags(memory).get_string64(coop::host::flag_hash(std::string(name)));
}

// The item on the button for an age ("Child" or "Adult"): PlayerStatus.AssignableItem.<age>, an Enum whose value is the
// flag_hash of the value's name (GameFlags::get_enum, the getter `assign` writes through), found again in the value list
// above. "Empty" for the Empty value; nothing when the flag is unreadable or holds a name not in the list.
std::optional<std::string> AssignedItem(Core::System& system, std::string_view age) {
    std::lock_guard play_lock(g_play_mu);
    PlayerXZ(system);
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), g_state.main);
    const auto value = coop::host::GameFlags(memory).get_enum(
        coop::host::flag_hash("PlayerStatus.AssignableItem." + std::string(age)));
    if (!value) return std::nullopt;
    std::size_t count = 0;
    const std::string_view* names = AssignableValues(count);
    for (std::size_t i = 0; i < count; ++i) {
        if (coop::host::flag_hash(std::string(names[i])) == *value) return std::string(names[i]);
    }
    return std::nullopt;
}

FlagReading ReadFlag(Core::System& system, std::string_view name) {
    std::lock_guard play_lock(g_play_mu);
    PlayerXZ(system);
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), g_state.main);
    coop::host::GameFlags flags(memory);
    FlagReading out;
    if (name.starts_with("key64:0x") || name.starts_with("key64:0X")) {
        std::uint64_t key = 0;
        const char* end = name.data() + name.size();
        if (std::from_chars(name.data() + 8, end, key, 16).ptr == end && key != 0) {
            if (const auto v = flags.get_key64(key)) {
                out.kind = "key64";
                out.number = *v ? 1 : 0;
            }
        }
        return out;
    }
    // Row 294: NAME[i] is element i of a String64Array (OwnedHorseList.ActorName[0]), as text.
    if (name.size() > 3 && name.back() == ']') {
        const auto open = name.rfind('[');
        std::uint32_t index = 0;
        const char* end = name.data() + name.size() - 1;
        if (open != std::string_view::npos && open > 0 &&
            std::from_chars(name.data() + open + 1, end, index, 10).ptr == end) {
            const std::uint32_t array = NameHash(name.substr(0, open));
            if (array == 0) return out;
            if (auto t = flags.get_string64_array(array, index)) {
                out.kind = "text";
                out.text = std::move(*t);
            }
        }
        return out;
    }
    const std::uint32_t hash = NameHash(name);
    if (hash == 0) return out;
    if (const auto v = flags.get_int(hash)) {
        out.kind = "int";
        out.number = *v;
        out.live = flags.get_int_live(hash);
    } else if (const auto b = flags.get_bool(hash)) {
        out.kind = "bool";
        out.number = *b ? 1 : 0;
    } else if (const auto e = flags.get_enum(hash)) {
        out.kind = "enum";
        out.hash = *e;
    } else if (const auto u = flags.get_uint(hash)) {
        out.kind = "uint";
        out.number = *u;
    } else if (auto t = flags.get_string64(hash)) {
        out.kind = "text";
        out.text = std::move(*t);
    }
    return out;
}

namespace {
// NAME[i]: the String64Array's hash and the element, or nothing.
std::optional<std::pair<std::uint32_t, std::uint32_t>> ArrayElement(std::string_view name) {
    if (name.size() <= 3 || name.back() != ']') return std::nullopt;
    const auto open = name.rfind('[');
    if (open == std::string_view::npos || open == 0) return std::nullopt;
    std::uint32_t index = 0;
    const char* end = name.data() + name.size() - 1;
    if (std::from_chars(name.data() + open + 1, end, index, 10).ptr != end) return std::nullopt;
    const std::uint32_t array = NameHash(name.substr(0, open));
    if (array == 0) return std::nullopt;
    return std::pair{array, index};
}
}  // namespace

bool SetStringArrayElement(Core::System& system, std::string_view name, std::string_view text) {
    std::lock_guard play_lock(g_play_mu);
    PlayerXZ(system);
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), g_state.main);
    const auto at = ArrayElement(name);
    const bool ok = at && coop::host::GameFlags::set_string64_array(memory, at->first, at->second, text);
    LOG_INFO(Core, "coop: test settext {} \"{}\": {}", name, text, ok ? "set" : "NOT set");
    return ok;
}

bool SetEnumHash(Core::System& system, std::string_view name, std::uint32_t value) {
    std::lock_guard play_lock(g_play_mu);
    PlayerXZ(system);
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), g_state.main);
    const std::uint32_t hash = NameHash(name);
    const bool ok = hash != 0 && value != 0 && coop::host::GameFlags::set_enum(memory, hash, value);
    LOG_INFO(Core, "coop: test setenum {} {:#010x}: {}", name, value, ok ? "set" : "NOT set");
    return ok;
}

namespace {

// dump TAG (play-test kit): the value in this game of every flag in the shared dungeon and story lists
// (CoopDungeon::Flags, CoopStory::Flags; not the live-only or autogen lists), as JSON next to the commands file,
// so tools/autotest/desync_check.py can compare two games' checkpoints of one tag.
void Dump(Core::System& system, const std::string& tag) {
    const std::filesystem::path commands = EnvPath();
    if (commands.empty()) {
        LOG_INFO(Core, "coop: test dump {}: no commands file to write next to", tag);
        return;
    }
    std::ostringstream out;
    out << "{\"tag\": \"" << tag << "\", \"flags\": {";
    bool first = true;
    std::size_t count = 0;
    for (const auto& [name, value] : SharedFlags(system)) {
        out << (first ? "" : ", ") << "\"" << name << "\": " << value;
        first = false;
        ++count;
    }
    out << "}}\n";
    std::filesystem::path path = commands;
    path += ".dump-" + tag + ".json";
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << out.str();
    LOG_INFO(Core, "coop: test dump {}: {} flags written{}", tag, count, file ? "" : " (NOT written)");
}

// setenum: this game's Enum flag (a name, or 0x and its hash) to the value of
// that name, through the game's own queue (issue 193: a Threads of Time
// quest's step). Test only. The value it had is logged too (as a hash), and
// the value "?" only reads it (issue 91: which unnamed Enum holds a worn mask).
void SetEnum(Core::System& system, const std::string& name, const std::string& value) {
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), g_state.main);
    std::uint32_t hash = 0;
    if (name.size() > 2 && name[0] == '0' && (name[1] == 'x' || name[1] == 'X')) {
        const char* end = name.data() + name.size();
        if (std::from_chars(name.data() + 2, end, hash, 16).ptr != end) hash = 0;
    } else {
        hash = coop::host::flag_hash(name);
    }
    const auto was = hash != 0 ? coop::host::GameFlags(memory).get_enum(hash) : std::nullopt;
    const bool known = was.has_value();
    if (value == "?") {
        LOG_INFO(Core, "coop: test setenum {} ?: {}", name,
                 known ? fmt::format("{:#010x}", *was) : std::string("unknown"));
        return;
    }
    const std::uint32_t step = coop::host::flag_hash(value);
    if (hash == CoopQuests::kDefeatGanon) {  // (before the write: the mend runs on another list)
        CoopBossBeaten::g_test_ganondorf_fight.store(step == CoopQuests::kGanondorfFight, std::memory_order_relaxed);
    }
    const bool ok = known && coop::host::GameFlags::set_enum(memory, hash, step);
    LOG_INFO(Core, "coop: test setenum {} {}: {} (was {})", name, value, ok ? "set" : known ? "NOT set" : "unknown",
             known ? fmt::format("{:#010x}", *was) : std::string("-"));
}

// give: bombs, bow and hookshot are the item flags of each; any other name is given as it is. Needs
// LICHII_COOP_CHEATS=1. The flags are written at once, into the game's own store (as setflag does), not queued for
// the co-op frame: the bridge's held call (and a script step) sees the new value as soon as this returns, and a game
// with no co-op session gets it too. What it did is logged and kept for LastGive.
std::mutex g_give_mu;
std::string g_last_give;

void Give(Core::System& system, const std::string& item) {
    std::string said;
    {
        std::lock_guard lock(g_give_mu);
        g_last_give.clear();  // so a give that never got to run cannot show the last one's text
    }
    if (!CoopCheats::On()) {
        said = item + ": NOT given (LICHII_COOP_CHEATS is off)";
        LOG_INFO(Core, "coop: test give {}", said);
    } else {
        CoopHook::EmulatorMemory memory(system.ApplicationMemory(), g_state.main);
        coop::host::GameFlagStore flags(memory);
        CoopLinkLife::GameLinkLife link(system, g_state.main);   // (PlayerStatus.MaxLife and Life: into our Link's component, the flag its mirror)
        CoopCheatGive::LinkBackedFlags store(flags, &link);
        for (const auto& name : CoopCheatGive::Names(item)) {
            const auto done = CoopCheatGive::Give(store, name);
            // "PARTLY given": the item is in but its IsGet or a grant failed (the bridge answers ok, with the text).
            const std::string line = done.ok ? (done.changed ? "" : "no change: ") + done.text
                                   : done.wrote ? "PARTLY given: " + done.text
                                                : "NOT given: " + done.text;
            LOG_INFO(Core, "coop: test give {}: {}", name, line);
            said += (said.empty() ? "" : "; ") + line;
        }
    }
    std::lock_guard lock(g_give_mu);
    g_last_give = said;
}

void StopRunning() {
#ifndef COOP_HOOKSHOT
    if (g_state.running && g_state.running->controller) {
        g_state.running->controller->SetInputInjector({});
    }
#endif
    g_state.running.reset();
}

#ifdef COOP_HOOKSHOT
// Hookshot: no pad here (the driver holds the buttons through the bridge);
// the steps are the driver's test commands, played from this frame.
void Begin(Core::System&, Script script) {
    StopRunning();
    Running r;
    r.runner = std::make_unique<Runner>(std::move(script));
    r.shared = std::make_shared<Shared>();
    r.start = Clock::now();
    LOG_INFO(Core, "coop: test commands started: {} steps", r.runner->StepCount());
    g_state.running = std::move(r);
}
#else
void Begin(Core::System& system, Script script) {
    StopRunning();
    auto* controller = PickController(system);
    if (controller == nullptr) {
        LOG_ERROR(Core, "coop: test script: no player 1 or handheld controller connected");
        return;
    }
    Running r;
    r.runner = std::make_unique<Runner>(std::move(script));
    // sync: one file per game in LICHII_COOP_TEST_SYNC_DIR (the test runner
    // gives every game of a run the same, empty folder).
    if (const char* dir = std::getenv("LICHII_COOP_TEST_SYNC_DIR"); dir != nullptr && *dir != '\0') {
        const std::filesystem::path folder(dir);
        const std::string me = std::to_string(static_cast<unsigned long long>(
            std::chrono::steady_clock::now().time_since_epoch().count()));
        r.runner->SetBarrier([folder, me](const std::string& name, std::uint32_t games) {
            std::error_code ec;
            std::filesystem::create_directories(folder, ec);
            const auto mine = folder / (name + "." + me);
            if (!std::filesystem::exists(mine, ec)) {
                std::ofstream(mine) << "here\n";
            }
            std::uint32_t seen = 0;
            // ++ with an error_code: a folder gone or denied mid-scan ends the scan instead of throwing.
            for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
                const auto& e = *it;
                if (e.path().filename().string().starts_with(name + ".")) ++seen;
            }
            return seen >= games;
        });
    }
    r.shared = std::make_shared<Shared>();
    r.start = Clock::now();
    r.controller = controller;
    controller->SetInputInjector(
        [shared = r.shared]() -> std::optional<Core::HID::InjectedInput> {
            Output out;
            {
                std::lock_guard lock(shared->mutex);
                out = shared->out;
            }
            Core::HID::InjectedInput in;
            in.buttons = static_cast<Core::HID::NpadButton>(out.buttons);
            if (out.left) {
                in.left = Core::HID::AnalogStickState{out.left->x, out.left->y};
            }
            if (out.right) {
                in.right = Core::HID::AnalogStickState{out.right->x, out.right->y};
            }
            return in;
        });
    LOG_INFO(Core, "coop: test script started: {} steps", r.runner->StepCount());
    g_state.running = std::move(r);
}
#endif

void CheckFile(Core::System& system) {
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(g_state.path, ec);
    if (ec) {
        return;
    }
    const auto size = std::filesystem::file_size(g_state.path, ec);
    if (ec || (g_state.seen && time == g_state.seen_time && size == g_state.seen_size)) {
        return;
    }
    g_state.seen = true;
    g_state.seen_time = time;
    g_state.seen_size = size;
    if (size == 0) {
        return;
    }
    std::stringstream text;
    {
        std::ifstream in(g_state.path, std::ios::binary);
        text << in.rdbuf();
    }
#ifdef COOP_HOOKSHOT
    // Taken: emptied, so the driver writes the next ones (an empty file is
    // not played).
    std::ofstream(g_state.path, std::ios::binary | std::ios::trunc);
#endif
    std::string error;
    auto script = Parse(text.str(), error);
    if (script) {
        error = SongNotWrittenOut(*script);   // (a bare song: refused, never skipped)
    }
    if (!script || !error.empty()) {
        LOG_ERROR(Core, "coop: test script {}: {}", g_state.path.string(), error);
        return;
    }
    Begin(system, std::move(*script));
}

// A step's number, already checked by Parse; never throws (Do runs on the game's threads, where an exception
// ends the game): 0 for anything that is not a whole int32.
int Whole(std::string_view text) {
    std::int32_t v = 0;
    const auto r = std::from_chars(text.data(), text.data() + text.size(), v);
    return r.ec == std::errc{} && r.ptr == text.data() + text.size() ? v : 0;
}

// The steps PlayNow does at once: the test-only ones that need no frames to pass (mark too).
bool NowKind(Kind k) {
    switch (k) {
    case Kind::mark: case Kind::give: case Kind::wear: case Kind::assign: case Kind::dress: case Kind::chat:
    case Kind::place: case Kind::face: case Kind::aim: case Kind::kill: case Kind::hurt: case Kind::hit:
    case Kind::stun: case Kind::drop: case Kind::verb: case Kind::bossphase: case Kind::bossvar: case Kind::setflag: case Kind::setenum: case Kind::menu: case Kind::dump:
    case Kind::event: case Kind::autosave: case Kind::settime: case Kind::trialkill:
        return true;
    default:
        return false;
    }
}

// The test warp's own clock (WarpWait), in seconds.
double WarpNow() {
    return static_cast<double>(CoopEvery::NowUs()) / 1e6;
}

// A warp is asked again every 0.5 s until Link is in that scene: the game takes the request only while an event runs
// (the one after a save is loaded, a talk), so a warp is best asked before the save is loaded.
void WarpFrame(Core::System& system, const std::optional<std::array<float, 2>>& player) {
    if (!g_state.warp || g_state.main == 0) return;
    State::PendingWarp& w = *g_state.warp;
    CoopHook::EmulatorMemory memory(system.ApplicationMemory(), g_state.main);
    coop::host::PlayerReader reader(memory);
    coop::host::GameFlags flags(memory);
    const auto scene = reader.read_scene();
    const bool loading = flags.get_bool(coop::host::flag_hash("Sequence_IsLoadingBanc")).value_or(false);
    const double now = WarpNow();
    switch (w.wait.Tick(scene, loading, now)) {
    case WarpWait::Act::none:
        break;
    case WarpWait::Act::done:
        LOG_INFO(Core, "coop: test warp done after {:.1f} s ({} asks), Link at {:.2f} {:.2f}", w.wait.Waited(now),
                 w.asks, player ? (*player)[0] : 0.0f, player ? (*player)[1] : 0.0f);
        g_state.warp.reset();
        break;
    case WarpWait::Act::give_up: {
        // Our request is taken back while it still stands, or a later talk would load it.
        const auto banc = coop::host::flag_hash("Sequence_ReservedNextBanc");
        const bool ours = !loading && flags.get_string64(banc) == std::optional<std::string>(w.scene);
        const bool emptied = ours && coop::host::GameFlags::set_string64_now(memory, banc, "");
        LOG_ERROR(Core, "{} after {} asks; its request {}", WarpGiveUpLine(w.scene, WarpWait::kGiveUpS, scene), w.asks,
                  emptied ? "is taken back" : ours ? "was NOT taken back" : "no longer stands");
        g_state.warp.reset();
        break;
    }
    case WarpWait::Act::again:
        // The request stays written until the game takes it, so a re-ask is silent: at the title (no save
        // loaded) it used to print its line twice a second for the whole 90 s.
        if (!scene && !w.said_waiting) {
            w.said_waiting = true;
            LOG_INFO(Core, "coop: test warp to {}: no save loaded yet, asking again every 0.5 s", w.scene);
        }
        Warp(system, w.scene, w.start, false);
        ++w.asks;
        break;
    }
}

// One test-only step the runner (or the play-test bridge's PlayNow) asked for, done now. `now`: the running
// script's clock (a warp's retries count from it); `player`: Link's x, z this frame. `bridge`: asked by the play-test
// bridge (PlayNow), not a commands file (trialkill is the bridge's only).
void Do(Core::System& system, const Runner::Request& request, double now,
        std::optional<std::array<float, 2>> player, bool bridge) {
    if (request.kind == Kind::trialkill) {
        if (bridge) {
            CoopRogueSpawn::QueueTestKill();  // logged where it is done ('rogue: test kill ...')
        }
        LOG_INFO(Core, "coop: test trialkill: {}", bridge ? "asked" : "refused (the play-test bridge only)");
    } else if (request.kind == Kind::warp) {
        if (Warp(system, request.name, request.start, true)) {
            g_state.warp = State::PendingWarp{request.name, request.start, WarpWait(request.name, WarpNow())};
        }
    } else if (request.kind == Kind::wear) {
        Wear(system, request.start, request.name);
    } else if (request.kind == Kind::assign) {
        Assign(system, request.name);
    } else if (request.kind == Kind::dress) {
        // The game's own equip call, from the flags `wear` wrote (docs/items.md, "The game's own equip"):
        // the svc caller makes it on the calc thread (CoopCallerOrders::kTestDress).
        const char* const slots[] = {"weapon", "shield", "head", "armor", "boots", "hand"};
        int asked = 0;
        for (const char* slot : slots) {
            if (request.start == "all" || request.start == slot) {
                DressAsk(*DressKind(slot));
                ++asked;
            }
        }
        LOG_INFO(Core, "coop: test dress {}: {} asked", request.start, asked);
    } else if (request.kind == Kind::setflag) {
        SetFlag(system, request.name, Whole(request.start));
    } else if (request.kind == Kind::setenum) {
        SetEnum(system, request.name, request.start);
    } else if (request.kind == Kind::dump) {
        Dump(system, request.name);
    } else if (request.kind == Kind::event) {
        // Asked when no event runs and our game is in a session with live events on (coop_hook.cpp); the
        // requester's own lines say when it was asked and whether the game took it.
        CoopBoss::WantEvent(request.name);
        LOG_INFO(Core, "coop: test event {}: handed to the live-event requester", request.name);
    } else if (request.kind == Kind::settime) {
        const int seconds = Whole(request.start);
        LOG_INFO(Core, "coop: test settime {:02}:{:02}:{:02}: {}", seconds / 3600, seconds / 60 % 60, seconds % 60,
                 seconds >= 0 && CoopTime::RequestSet(static_cast<std::uint32_t>(seconds)) ? "asked" : "NOT asked");
    } else if (request.kind == Kind::autosave) {
        // (the game's own gate may still refuse it: its autosave off, its cooldown, a state it does not save in; the
        // save itself shows as "fs: save: published" (a second one after the load's))
        LOG_INFO(Core, "coop: test autosave: {}", CoopSave::AskOwnAutoSave()
                                                      ? "our game is asked for its own autosave at its next step"
                                                      : "not asked (no file played, or no way to ask in this runtime)");
    } else if (request.kind == Kind::place && !request.name.empty()) {
        const auto on = CoopObjects::TestPlatformPlace(request.name);
        const bool ok = on && CoopBoss::MoveLink(system, g_state.main,
                                                 CoopBoss::Vec{(*on)[0], (*on)[1] + request.at[1], (*on)[2]});
        if (on) {
            LOG_INFO(Core, "coop: test place on {} at {:.2f} {:.2f} {:.2f} + {:.2f}: {}", request.name, (*on)[0],
                     (*on)[1], (*on)[2], request.at[1], ok ? "done" : "failed");
        } else {
            LOG_INFO(Core, "coop: test place on {}: failed (no such moving platform here)", request.name);
        }
    } else if (request.kind == Kind::place) {
        const bool ok = CoopBoss::MoveLink(system, g_state.main,
                                           CoopBoss::Vec{request.at[0], request.at[1], request.at[2]});
        LOG_INFO(Core, "coop: test place {:.2f} {:.2f} {:.2f}: {}", request.at[0], request.at[1],
                 request.at[2], ok ? "done" : "failed");
    } else if (request.kind == Kind::face && !request.name.empty()) {
        // guard ACTOR [TICKS]: the nearest actor of that name in the world list (the bridge's get_world); the ZL hold, if
        // any, is the script's next step
        const auto& store = CoopWorldSnapshot::TheStore();
        const auto snap = store.Get();
        const auto now_ms = static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                 std::chrono::steady_clock::now().time_since_epoch())
                                                 .count());
        const auto* target = snap ? CoopWorldSnapshot::Nearest(*snap, request.name, store.Frame(), now_ms) : nullptr;
        if (target) {
            const bool ok = CoopBoss::FaceLink(system, g_state.main, target->pos[0], target->pos[2]);
            LOG_INFO(Core, "coop: test guard {} at {:.2f} {:.2f} ({:.1f} m): {}", request.name, target->pos[0],
                     target->pos[2], target->dist, ok ? "turned" : "turn failed");
        } else {
            LOG_INFO(Core, "coop: test guard {}: not turned (none of that name in a current world list)", request.name);
        }
    } else if (request.kind == Kind::face) {
        const bool ok = CoopBoss::FaceLink(system, g_state.main, request.at[0], request.at[2]);
        if (!ok) {
            LOG_INFO(Core, "coop: test face {:.2f} {:.2f}: failed", request.at[0], request.at[2]);
        }  // done: logged where it is turned
    } else if (request.kind == Kind::aim) {
        // Row 173: our next arrow is watched and, when its flight already points at the target, nudged the last bit.
        // Link is not turned here: the tester aims with the sticks (kit_move.shoot).
        CoopObjects::QueueTestAim(request.at[0], request.at[1], request.at[2]);
    } else if (request.kind == Kind::kill) {
        CoopObjects::QueueTestKill(request.name, request.id);  // logged where it is done
    } else if (request.kind == Kind::hit) {
        const bool real = request.start.starts_with("real ");
        CoopObjects::QueueTestHit(request.name, Whole(std::string_view(request.start).substr(real ? 5 : 0)), request.id,
                                  real);  // logged where it is done
    } else if (request.kind == Kind::stun) {
        CoopObjects::QueueTestStun(request.name);  // logged where it is done
    } else if (request.kind == Kind::drop) {
        CoopObjects::QueueTestDrop(request.name, static_cast<float>(Whole(request.start)));  // logged there
    } else if (request.kind == Kind::verb) {
        CoopObjects::QueueTestVerb(request.name, Whole(request.start));  // logged there
    } else if (request.kind == Kind::bossphase) {
        CoopObjects::QueueTestPhase(request.name, Whole(request.start));  // logged where it is done
    } else if (request.kind == Kind::bossvar) {
        if (const auto var = ReadBossVar(request.start)) {
            const std::string why =
                CoopBrainState::TheTable().ForceVar(request.name, var->key, var->value, var->frames);
            // (taken: the table's own "test bossvar" lines say what was written and read back)
            LOG_INFO(Core, "coop: test bossvar {} {} {}: {}", request.name, var->key, var->value,
                     why.empty() ? std::string("asked of our boss") : why);
        }
    } else if (request.kind == Kind::hurt) {
        if (g_state.link) {
            const std::array<float, 3> at = *g_state.link;
            const std::array<float, 3> from{at[0] + 1.0f, at[1], at[2]};  // a hit from a metre east
            CoopObjects::HurtOurLink(Whole(request.name), at, from);
            LOG_INFO(Core, "coop: test hurt {}: asked", request.name);
        } else {
            LOG_INFO(Core, "coop: test hurt {}: no Link", request.name);
        }
    } else if (request.kind == Kind::menu) {
        const bool asked = g_menu_opener && g_menu_opener(request.name);
        LOG_INFO(Core, "coop: test menu {}: {}", request.name,
                 asked ? "asked" : "NOT asked (no menu in this build)");
    } else if (request.kind == Kind::chat) {
        // as the chat box: SendTypedChat (the module's /trial, /rogue pick and /rogue offer, then the hook's /rogue dev
        // commands, then SendChat; tooling-test-rogue-offer-0144), so a test line
        // reaches what a typed line reaches (ingame-proofs-0144-3: "/rogue cond 1" was "NOT sent" through SendChat alone)
        const bool sent = CoopHook::SendTypedChat(request.name);
        LOG_INFO(Core, "coop: test chat '{}': {}", request.name, sent ? "sent" : "NOT sent");
    } else {
        Give(system, request.name);
    }
}

} // namespace

std::string LastGive() {
    std::lock_guard lock(g_give_mu);
    return g_last_give;
}

void SetMenuOpener(MenuOpener opener) {
    g_menu_opener = std::move(opener);
}

bool PlayNow(Core::System& system, std::string_view lines, std::string& error, const std::vector<Kind>* allowed) {
    auto script = Parse(lines, error);
    if (!script) {
        return false;
    }
    error = SongNotWrittenOut(*script);
    if (!error.empty()) {
        return false;
    }
    if (allowed) {
        error = NotAllowed(*script, *allowed);
        if (!error.empty()) {
            return false;
        }
    }
    std::lock_guard play_lock(g_play_mu);
    const auto player = PlayerXZ(system);
    bool warp = false;
    for (const Step& s : script->steps) {
        if (s.kind == Kind::warp) {
            warp = true;
        } else if (!NowKind(s.kind)) {
            error = "line " + std::to_string(s.line) + ": not a step done at once (the bridge's input moves Link)";
            return false;
        }
    }
    if (warp) {
        // A warp is asked again until Link is in that scene, from the running script (OnFrame, as frames run).
        if (script->steps.size() != 1) {
            error = "a warp goes alone";
            return false;
        }
        Begin(system, std::move(*script));
        return true;
    }
    Runner runner(std::move(*script));
    std::vector<std::string> log;
    runner.Advance(0.0, player, log, std::nullopt);
    for (const auto& line : log) LOG_INFO(Core, "coop: test {}", line);
    for (const auto& request : runner.TakeRequests()) {
        Do(system, request, 0.0, player, true);
    }
    return true;
}

void OnFrame(Core::System& system) {
    std::lock_guard play_lock(g_play_mu);
    if (!g_state.checked_env) {
        g_state.checked_env = true;
        g_state.path = EnvPath();
        if (!g_state.path.empty()) {
#ifdef COOP_HOOKSHOT
            constexpr const char* kWhat = "commands";
#else
            constexpr const char* kWhat = "script";
#endif
            LOG_INFO(Core, "coop: test {} file {}", kWhat, g_state.path.string());
        }
    }
    if (g_state.warp) WarpFrame(system, PlayerXZ(system));  // (also after its script ended)
    if (g_state.path.empty() && !g_state.running) {
        return;  // (no commands file: only a script the play-test bridge began)
    }
    const bool quarter = g_state.check.Due(CoopEvery::NowUs());
    if (quarter && !g_state.path.empty()) {
        CheckFile(system);
    }
    if (!g_state.running) {
        return;
    }
    Running& r = *g_state.running;
    const double now = std::chrono::duration<double>(Clock::now() - r.start).count();
    std::vector<std::string> log;
    const auto player = PlayerXZ(system);
    const auto camera = CameraXZ();
    r.runner->Advance(now, player, log, camera);
    if (r.runner->Steering() && quarter) {
        const auto& out = r.runner->Current();
        LOG_INFO(Core,
                 "coop: test steer at {:.2f} {:.2f}, camera {:.2f} {:.2f}, heading {:.2f}, "
                 "mirror {}, stick {} {}",
                 player ? (*player)[0] : 0.0f, player ? (*player)[1] : 0.0f,
                 camera ? camera->forward_x : 0.0f, camera ? camera->forward_z : 0.0f,
                 r.runner->Heading().value_or(99.0), r.runner->Mirror(),
                 out.left ? out.left->x : 0, out.left ? out.left->y : 0);
    }
    for (const auto& line : log) {
        if (line.starts_with("mark ") && g_state.link) {
            // With the height, so a scenario can tell a rider fell off (deku-water-floor).
            LOG_INFO(Core, "coop: test {} (Link at {:.2f} {:.2f} {:.2f})", line, (*g_state.link)[0],
                     (*g_state.link)[1], (*g_state.link)[2]);
        } else {
            LOG_INFO(Core, "coop: test {}", line);
        }
    }
    for (const auto& request : r.runner->TakeRequests()) {
        Do(system, request, now, player, false);
    }
    Output out = r.runner->Current();
    {
        std::lock_guard lock(r.shared->mutex);
        r.shared->out = out;
    }
    if (r.runner->Done()) {
#ifdef COOP_HOOKSHOT
        LOG_INFO(Core, "coop: test commands done");  // the driver writes "test script done"
#else
        LOG_INFO(Core, "coop: test script done");
#endif
        StopRunning();
    }
}

} // namespace CoopTestInput

#endif // LICHII_COOP
