// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_pickups.h"
#include "coop_gold_mode.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <mutex>
#include <set>
#include <sstream>
#include <system_error>

namespace CoopPickups {

namespace {

constexpr std::size_t kMaxKeys = 4096;

struct Noted {
    std::mutex mutex;
    std::set<std::uint64_t> known;
    std::vector<std::uint64_t> order;
};

Noted& TheNoted() {
    static Noted noted;
    return noted;
}

// The list's lines are short; a longer file is not ours.
constexpr std::size_t kMaxOneTimeBytes = 4u << 20;

struct Listed {
    std::mutex mutex;
    std::set<std::uint64_t> all;
    std::set<std::uint64_t> holders;
};

Listed& TheListed() {
    static Listed listed;
    return listed;
}

bool Hex(std::string_view s, std::uint64_t& out) {
    if (s.empty() || s.size() > 16) {
        return false;
    }
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), out, 16);
    return ec == std::errc{} && end == s.data() + s.size();
}

std::filesystem::path PathOf(std::string_view utf8) {
    std::u8string u;
    u.reserve(utf8.size());
    for (const char c : utf8) {
        u.push_back(static_cast<char8_t>(c));
    }
    return std::filesystem::path(u);
}

std::optional<std::string> ReadBytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream text;
    text << in.rdbuf();
    if (in.bad()) {
        return std::nullopt;
    }
    return text.str();
}

} // namespace

bool IsPickup(std::string_view name) {
    if (name == "Enemy_Skulltula_Gold" || name == "Obj_Token_Gold" ||
        name == "Obj_Heart_Container" || name.starts_with("Obj_RupeeToken_")) {
        return true;
    }
    // Placed rupees and recovery hearts (breakables, issue 102): only placed
    // ones are noted (a drop has no placement hash). Every placement of them
    // has a 64-bit key that the game never resets (ResetTypeValue 24, read
    // from the romfs). The minigames' rupees are each player's own game.
    // Not the lying small keys: they have no 64-bit key at all; taking one
    // goes as a WORLD_BREAK (CoopWorld::IsLyingKey).
    if (name.starts_with("Obj_Rupee_") || name == "Obj_Heart" || name == "Obj_Heart_InWater") {
        return true;
    }
    // Obj_Heart_Piece, its digging-hole and minigame kinds, the Gerudo Valley one.
    return name.starts_with("Obj_") && name.find("Heart_Piece") != std::string_view::npos;
}

void Note(std::string_view name, std::uint64_t hash) {
    if (hash == 0 || hash == ~std::uint64_t{0} || !IsPickup(name)) {
        return;
    }
    if (CoopGoldMode::OwnSkulltulas() && (name == "Enemy_Skulltula_Gold" || name == "Obj_Token_Gold")) {
        return;  // row 63, Not shared: each game's Gold Skulltulas are its own
    }
    Noted& n = TheNoted();
    std::lock_guard lock(n.mutex);
    if (n.order.size() < kMaxKeys && n.known.insert(hash).second) {
        n.order.push_back(hash);
    }
}

std::vector<std::uint64_t> Since(std::size_t from) {
    Noted& n = TheNoted();
    std::lock_guard lock(n.mutex);
    if (from >= n.order.size()) {
        return {};
    }
    return {n.order.begin() + static_cast<std::ptrdiff_t>(from), n.order.end()};
}

void Reset() {
    {
        Noted& n = TheNoted();
        std::lock_guard lock(n.mutex);
        n.known.clear();
        n.order.clear();
    }
    SetOneTime({});
}

std::string Fnv64Hex(std::string_view bytes) {
    std::uint64_t h = 0xcbf29ce484222325ull;
    for (const char c : bytes) {
        h = (h ^ static_cast<unsigned char>(c)) * 0x100000001b3ull;
    }
    char out[17];
    constexpr char kDigits[] = "0123456789abcdef";
    for (int i = 15; i >= 0; --i) {
        out[i] = kDigits[h & 0xf];
        h >>= 4;
    }
    out[16] = '\0';
    return out;
}

std::optional<OneTime> ParseOneTime(std::string_view text, std::string* why) {
    const auto fail = [why](std::size_t line, std::string_view what) -> std::optional<OneTime> {
        if (why != nullptr) {
            *why = "line " + std::to_string(line) + ": " + std::string(what);
        }
        return std::nullopt;
    };
    OneTime out;
    bool head = false;
    bool served = false;
    std::size_t number = 0;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        ++number;
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (number == 1) {
            if (line != "coop-one-time-keys 1" && line != "coop-one-time-keys 2" && line != "coop-one-time-keys 3" &&
                line != "coop-one-time-keys 4" && line != "coop-one-time-keys 5") {
                return fail(number, "not a one-time list (coop-one-time-keys 1 to 5)");
            }
            head = true;
            continue;
        }
        if (line.empty() || line.starts_with("game ")) {
            continue;
        }
        if (line.starts_with("served ")) {
            // The path may hold spaces: the hash is the last word.
            const std::string_view rest = line.substr(7);
            const std::size_t space = rest.rfind(' ');
            if (space == std::string_view::npos || space == 0) {
                return fail(number, "a served line without a path and a hash");
            }
            const std::string_view path = rest.substr(0, space);
            const std::string_view fnv = rest.substr(space + 1);
            std::uint64_t ignored = 0;
            if (path == "-" && fnv == "-") {
                out.served.clear();
                out.served_fnv.clear();
            } else if (fnv.size() == 16 && Hex(fnv, ignored)) {
                out.served = std::string(path);
                out.served_fnv = std::string(fnv);
            } else {
                return fail(number, "a served line with a bad hash");
            }
            served = true;
            continue;
        }
        if (line.starts_with("flag ")) {
            // Row 471: a gold-twin spot's RandoBrk.* Bool hash (u32).
            const std::string_view hex = line.substr(5);
            std::uint64_t flag = 0;
            if (hex.empty() || hex.size() > 8 || !Hex(hex, flag) || flag == 0) {
                return fail(number, "a bad flag");
            }
            out.flags.push_back(static_cast<std::uint32_t>(flag));
            continue;
        }
        if (line.starts_with("chest ")) {
            // A chest the seed made: `chest <its opened Bool, 1-8 hex> <its placement>` (head 5).
            const std::string_view rest = line.substr(6);
            const std::size_t space = rest.find(' ');
            std::uint64_t flag = 0;
            std::uint64_t key = 0;
            if (space == std::string_view::npos || space == 0 || space > 8 || !Hex(rest.substr(0, space), flag) ||
                flag == 0 || !Hex(rest.substr(space + 1), key) || key == 0 || key == ~std::uint64_t{0}) {
                return fail(number, "a bad chest");
            }
            out.chests.push_back(OneTimeChest{static_cast<std::uint32_t>(flag), key});
            continue;
        }
        if (line.starts_with("heart ")) {
            // Rows 514/515: `heart <hex> piece|container` (the placement's actor, from the game's own Banc), or
            // `heart <8 hex> chest|reward` (a named Bool: a chest's opened flag, a reward's flag; head 4).
            const std::string_view rest = line.substr(6);
            const std::size_t space = rest.find(' ');
            if (space == std::string_view::npos) {
                return fail(number, "a heart line without its kind");
            }
            const std::string_view kind = rest.substr(space + 1);
            std::uint64_t key = 0;
            if (!Hex(rest.substr(0, space), key) || key == 0 || key == ~std::uint64_t{0}) {
                return fail(number, "a bad heart key");
            }
            HeartSource source = HeartSource::piece;
            if (kind == "container") {
                source = HeartSource::container;
            } else if (kind == "chest") {
                source = HeartSource::chest;
            } else if (kind == "reward") {
                source = HeartSource::reward;
            } else if (kind != "piece") {
                return fail(number, "a heart line that is not a piece, a container, a chest or a reward");
            }
            if ((source == HeartSource::chest || source == HeartSource::reward) && key > 0xffffffffu) {
                return fail(number, "a heart chest or reward line whose flag is not a 32-bit hash");
            }
            out.hearts.push_back(OneTimeHeart{key, source});
            continue;
        }
        const bool pickup = line.starts_with("pickup ");
        const bool twin = line.starts_with("twin ");
        if (!pickup && !twin && !line.starts_with("holder ")) {
            return fail(number, "not a pickup, holder, twin, flag or chest line");
        }
        std::uint64_t key = 0;
        if (!Hex(line.substr(twin ? 5 : 7), key) || key == 0 || key == ~std::uint64_t{0}) {
            return fail(number, "a bad key");
        }
        (pickup ? out.pickups : twin ? out.twins : out.holders).push_back(key);
    }
    if (!head) {
        return fail(1, "empty");
    }
    if (!served) {
        return fail(number, "no served line");
    }
    return out;
}

std::string MergeSaidOf(std::string_view text, std::string_view head, std::string_view needle, std::size_t most) {
    std::vector<std::string_view> lines;
    while (!text.empty()) {
        const std::size_t nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (!line.empty()) lines.push_back(line);
        if (nl == std::string_view::npos) break;
        text.remove_prefix(nl + 1);
    }
    // fix-start-merge-essentials-0142: the merge's why lines too (a size-table step that ended it, the game files
    // not read or not in place, a downloaded mod that wins a table), so the refusal line names why the list is missing.
    const auto why = [](std::string_view l) {
        return l.substr(0, 23) == "Size tables: not merged" || l.substr(0, 20) == "Game files: not read" ||
               l.substr(0, 25) == "Game files: another start" ||
               l.find("wins it") != std::string_view::npos;
    };
    std::string out;
    std::size_t taken = 0;
    std::size_t whys = 0;
    for (std::size_t i = 0; i + 1 < lines.size(); ++i) {
        const std::string_view l = lines[i];
        const bool own = l.substr(0, head.size()) == head &&
                         (needle.empty() || l.find(needle) != std::string_view::npos);
        if (own ? taken++ >= most : (!why(l) || whys++ >= most)) continue;
        out += (out.empty() ? "" : "; ") + std::string(l);
    }
    if (!lines.empty()) out += (out.empty() ? "the start merge's last word: " : "; the start merge's last word: ") +
                               std::string(lines.back());
    return out;
}

std::string StartMergeSaid(std::string_view head, std::string_view needle) {
    const char* env = std::getenv(kStartMergeOutEnv);
    if (env == nullptr || *env == '\0') return {};
    const auto text = ReadBytes(PathOf(env));
    if (!text) return std::string("the start merge left no ") + env;
    return MergeSaidOf(*text, head, needle);
}

std::string MergedFileNow(const std::filesystem::path& mods_dir, std::string_view said, std::string_view rel) {
    // The winner: the name before "'s <rel>" (or "'s Player_Child", the short verdict line) after "Actor packs: ".
    const std::string_view leaf = rel.substr(rel.rfind('/') == std::string_view::npos ? 0 : rel.rfind('/') + 1);
    const std::string_view actor = leaf.substr(0, leaf.find('.'));
    std::size_t at = said.find("'s " + std::string(rel));
    if (at == std::string_view::npos) at = said.find("'s " + std::string(actor));
    if (at == std::string_view::npos) return {};
    constexpr std::string_view kHead = "Actor packs: ";
    const std::size_t head = said.rfind(kHead, at);
    if (head == std::string_view::npos) return {};
    std::string_view name = said.substr(head + kHead.size(), at - head - kHead.size());
    constexpr std::string_view kReads = "the game reads ";
    if (name.substr(0, kReads.size()) == kReads) name.remove_prefix(kReads.size());
    if (name.empty() || name.find(';') != std::string_view::npos) return {};
    const std::string who(name);
    const auto stamp = ReadBytes(mods_dir / PathOf(who) / "_coop-archives" / PathOf(std::string(rel) + ".txt"));
    if (!stamp) return who + "'s has no merge stamp";
    std::string_view s = *stamp;
    while (!s.empty()) {
        const std::size_t nl = s.find('\n');
        std::string_view line = s.substr(0, nl);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        s = nl == std::string_view::npos ? std::string_view{} : s.substr(nl + 1);
        if (line.substr(0, 4) != "out ") continue;
        // 'out <path> <length> <fnv>': the path may hold spaces (a mod's folder name), so from the end
        const std::size_t f = line.rfind(' ');
        const std::size_t l = f == std::string_view::npos ? f : line.rfind(' ', f - 1);
        if (l == std::string_view::npos || l <= 4) break;
        const std::string_view path = line.substr(4, l - 4), length = line.substr(l + 1, f - l - 1),
                               fnv = line.substr(f + 1);
        const auto now = ReadBytes(mods_dir / PathOf(path));
        if (!now) return who + "'s is gone";
        if (std::to_string(now->size()) == length && Fnv64Hex(*now) == fnv) return "served " + who + "'s as merged";
        return who + "'s changed since the merge (" + std::to_string(now->size()) + " bytes, merged " +
               std::string(length) + ")";
    }
    return who + "'s has no merge stamp";
}

std::optional<OneTime> LoadOneTime(const std::string& file, std::string& note) {
    const std::filesystem::path path = PathOf(file);
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        note = "no " + file + " (written at the kit's start): one-time pickups are shared once seen in a game";
        return std::nullopt;
    }
    if (size > kMaxOneTimeBytes) {
        note = file + " is too large: not read";
        return std::nullopt;
    }
    const auto text = ReadBytes(path);
    std::string why;
    std::optional<OneTime> list = text ? ParseOneTime(*text, &why) : std::nullopt;
    if (!list) {
        note = file + (text ? " not read (" + why + ")" : std::string(" could not be read"));
        return std::nullopt;
    }
    note.clear();
    if (!list->holders.empty() || !list->twins.empty() || !list->flags.empty() || !list->chests.empty()) {
        const auto now = list->served.empty() ? std::nullopt : ReadBytes(path.parent_path() / PathOf(list->served));
        if (!now || Fnv64Hex(*now) != list->served_fnv) {
            // (Row 471: a gold twin's pickup and flag are the seed's own rows too: kept from another seed, they
            // would share keys and flags the served game does not have. The heart lines stay, as the pickups: they
            // are the game's own Banc's placements.)
            note = (list->chests.empty() ? std::string() : std::to_string(list->chests.size()) + " seed chests, ") +
                   std::to_string(list->holders.size()) + " one-time holders, " + std::to_string(list->twins.size()) +
                   " gold-twin pickups and " + std::to_string(list->flags.size()) + " gold-twin flags left out: " +
                   (list->served.empty() ? std::string("no served list") : list->served) +
                   " changed since the kit's start (start the game from the kit again)";
            list->holders.clear();
            list->twins.clear();
            list->flags.clear();
            list->chests.clear();
        }
    }
    return list;
}

void SetOneTime(const OneTime& list) {
    Listed& l = TheListed();
    std::lock_guard lock(l.mutex);
    l.all.clear();
    l.holders.clear();
    l.all.insert(list.pickups.begin(), list.pickups.end());
    l.all.insert(list.holders.begin(), list.holders.end());
    l.all.insert(list.twins.begin(), list.twins.end());  // (row 471: by key, like a pickup; not a holder)
    l.holders.insert(list.holders.begin(), list.holders.end());
}

bool IsOneTime(std::uint64_t hash) {
    Listed& l = TheListed();
    std::lock_guard lock(l.mutex);
    return l.all.contains(hash);
}

bool IsOneTimeHolder(std::uint64_t hash) {
    Listed& l = TheListed();
    std::lock_guard lock(l.mutex);
    return l.holders.contains(hash);
}

} // namespace CoopPickups
