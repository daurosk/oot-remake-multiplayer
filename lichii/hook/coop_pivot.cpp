// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_pivot.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>


namespace CoopPivot {

namespace {

float Wrap(float deg) {
    float w = std::fmod(deg + 180.0f, 360.0f);
    if (w < 0.0f) {
        w += 360.0f;
    }
    return w - 180.0f;
}

} // namespace

float YawOfDir(int dir) {
    return Wrap(kStepDeg * static_cast<float>(dir % 8));
}

float Short(float a, float b) {
    return Wrap(b - a);
}

float Turn::At(std::uint64_t now_ms) const {
    if (ms == 0 || now_ms >= start_ms + ms) {
        return to;
    }
    const float t = now_ms <= start_ms ? 0.0f : static_cast<float>(now_ms - start_ms) / static_cast<float>(ms);
    return Wrap(from + Short(from, to) * t);
}

std::optional<Turn> Follower::Look(std::uint64_t now_ms, float yaw, std::optional<int> dir) {
    if (!std::isfinite(yaw)) {
        return std::nullopt;
    }
    if (driving_) {
        last_yaw_ = yaw;
        if (!driving_->Done(now_ms)) {
            return std::nullopt;  // ours moving it
        }
        driving_.reset();  // our writes stop here; still from now on
        still_ms_ = now_ms;
        return std::nullopt;
    }
    if (!last_yaw_ || std::fabs(Short(*last_yaw_, yaw)) > kStillDeg) {
        still_ms_ = 0;  // moving (our player's push, however slowly it starts), or not seen before
    } else if (still_ms_ == 0) {
        still_ms_ = now_ms;
    }
    last_yaw_ = yaw;
    if (!dir || still_ms_ == 0 || now_ms - still_ms_ < kOwnQuietMs) {
        return std::nullopt;
    }
    // Only from a resting place (a multiple of 45 degrees): a floor stopped part way is our player's own hold.
    const float rest = std::round(yaw / 45.0f) * 45.0f;
    if (std::fabs(Short(rest, yaw)) >= kSameDeg) {
        return std::nullopt;
    }
    const float to = YawOfDir(*dir);
    const float apart = std::fabs(Short(yaw, to));
    if (apart < kSameDeg) {
        return std::nullopt;
    }
    Turn t;
    t.from = yaw;
    t.to = to;
    t.start_ms = now_ms;
    t.ms = std::max<std::uint64_t>(300, static_cast<std::uint64_t>(static_cast<float>(kStepMs) * apart / 45.0f));
    driving_ = t;
    return t;
}

int DirOf(int dir) {
    return ((dir % kPushPerLap) + kPushPerLap) % kPushPerLap;
}

namespace {

template <typename T>
std::optional<T> Get(const ReadFn& read, std::uint64_t at) {
    T v{};
    if (at == 0 || !read(at, &v, sizeof v)) {
        return std::nullopt;
    }
    return v;
}

// The graph whose nodes a runner's state lists (its first node's graph); 0 when none.
std::uint64_t GraphOfState(const ReadFn& read, std::uint64_t state) {
    const auto count = Get<std::int32_t>(read, state + ai::kStateCount);
    const auto nodes = Get<std::uint64_t>(read, state + ai::kStateNodes);
    if (state == 0 || !count || !nodes || *count <= 0 || *count > ai::kMaxStateNodes || *nodes == 0) {
        return 0;
    }
    for (std::int32_t i = 0; i < *count; ++i) {
        const auto node = Get<std::uint64_t>(read, *nodes + ai::kStateNodeSize * static_cast<std::uint64_t>(i));
        if (!node) {
            return 0;
        }
        if (*node != 0) {
            return Get<std::uint64_t>(read, *node + ai::kNodeGraph).value_or(0);
        }
    }
    return 0;
}

// A NUL-ended name at `at` (at most 96 bytes); empty when a read fails.
std::string NameAt(const ReadFn& read, std::uint64_t at) {
    std::string s;
    for (std::size_t i = 0; i < 96; ++i) {
        char c = 0;
        if (!read(at + i, &c, 1)) {
            return {};
        }
        if (c == '\0') {
            return s;
        }
        s.push_back(c);
    }
    return {};
}

// The string pool of an AINB file's bytes; 0 when a read fails.
std::uint64_t StringsOf(const ReadFn& read, std::uint64_t file) {
    const auto bytes = Get<std::uint64_t>(read, file + ai::kFileBytes);
    const auto pool = bytes ? Get<std::int32_t>(read, *bytes + ai::kBytesStrings) : std::nullopt;
    return bytes && *bytes != 0 && pool ? *bytes + static_cast<std::uint64_t>(static_cast<std::int64_t>(*pool)) : 0;
}

}  // namespace

std::vector<AiGraph> AiGraphsOf(const ReadFn& read, std::uint64_t actor) {
    std::vector<AiGraph> out;
    const auto table = actor != 0 ? Get<std::uint64_t>(read, actor + ai::kActorComponents) : std::nullopt;
    if (!table || *table == 0) {
        return out;
    }
    std::vector<std::uint64_t> graphs;
    const auto add = [&graphs](std::uint64_t g) {
        if (g != 0 && graphs.size() < ai::kMaxGraphs && std::find(graphs.begin(), graphs.end(), g) == graphs.end()) {
            graphs.push_back(g);
        }
    };
    // Both AI components the actor's update runs (coop_pivot.h ai): an object's (the floor's), then the BSA's.
    for (const auto& [slot, list] : {std::pair{ai::kComponentObjAi, ai::kObjAiRunners},
                                    std::pair{ai::kComponentAi, ai::kAiRunners}}) {
        const auto comp = Get<std::uint64_t>(read, *table + slot);
        const auto runners = comp && *comp != 0 ? Get<std::uint64_t>(read, *comp + list) : std::nullopt;
        const auto count = runners && *runners != 0 ? Get<std::uint32_t>(read, *runners) : std::nullopt;
        const auto entries = runners && *runners != 0 ? Get<std::uint64_t>(read, *runners + ai::kRunnersEntries)
                                                      : std::nullopt;
        if (!count || !entries || *entries == 0) {
            continue;
        }
        for (std::uint32_t k = 0; k < *count && k < ai::kMaxRunners; ++k) {
            const auto entry = Get<std::uint64_t>(read, *entries + 8ull * k);
            const auto runner = entry && *entry != 0 ? Get<std::uint64_t>(read, *entry + ai::kEntryRunner) : std::nullopt;
            const auto state_at =
                runner && *runner != 0 ? Get<std::uint64_t>(read, *runner + ai::kRunnerState) : std::nullopt;
            const auto state = state_at && *state_at != 0 ? Get<std::uint64_t>(read, *state_at) : std::nullopt;
            if (state) {
                add(GraphOfState(read, *state));
            }
        }
    }
    // Each graph's module calls, breadth first: a node whose +0x28 is a state whose graph names that node its caller.
    for (std::size_t i = 0; i < graphs.size(); ++i) {
        const std::uint64_t g = graphs[i];
        const auto n = Get<std::uint32_t>(read, g + ai::kGraphNodeCount);
        const auto nodes = Get<std::uint64_t>(read, g + ai::kGraphNodes);
        if (!n || !nodes || *nodes == 0 || *n == 0 || *n > ai::kMaxNodes) {
            continue;
        }
        std::vector<std::uint64_t> list(*n);
        if (!read(*nodes, list.data(), list.size() * sizeof(std::uint64_t))) {
            continue;
        }
        for (const std::uint64_t node : list) {
            const auto state = node != 0 ? Get<std::uint64_t>(read, node + ai::kNodeModuleState) : std::nullopt;
            const std::uint64_t child = state && *state != 0 ? GraphOfState(read, *state) : 0;
            if (child != 0 && child != g && Get<std::uint64_t>(read, child + ai::kGraphCaller) == node) {
                add(child);
            }
        }
    }
    for (const std::uint64_t g : graphs) {
        AiGraph a;
        a.graph = g;
        a.board = Get<std::uint64_t>(read, g + ai::kGraphBoard).value_or(0);
        const auto file = Get<std::uint64_t>(read, g + ai::kGraphFile);
        const auto bytes = file ? Get<std::uint64_t>(read, *file + ai::kFileBytes) : std::nullopt;
        const auto name = bytes ? Get<std::uint32_t>(read, *bytes + ai::kBytesName) : std::nullopt;
        const std::uint64_t pool = file ? StringsOf(read, *file) : 0;
        a.file = pool != 0 && name ? NameAt(read, pool + *name) : std::string();
        if (a.board != 0) {
            out.push_back(std::move(a));
        }
    }
    return out;
}

std::optional<std::int32_t> BoardIndex(const ReadFn& read, std::uint64_t board, std::string_view name, bool is_s32) {
    const auto file = Get<std::uint64_t>(read, board + ai::kBoardFile);
    const auto names = file ? Get<std::uint64_t>(read, *file + ai::kFileNames) : std::nullopt;
    const std::uint64_t group = names ? *names + (is_s32 ? ai::kNamesS32 : ai::kNamesBool) : 0;
    const auto count = names ? Get<std::uint16_t>(read, group) : std::nullopt;
    const auto first = names ? Get<std::uint16_t>(read, group + 2) : std::nullopt;
    const std::uint64_t pool = file ? StringsOf(read, *file) : 0;
    if (board == 0 || name.empty() || !count || !first || pool == 0 || *names == 0) {
        return std::nullopt;
    }
    std::string text(name.size() + 1, '\1');
    for (std::uint32_t i = 0; i < *count; ++i) {
        const auto entry = Get<std::uint32_t>(read, *names + ai::kNamesEntries + 8ull * (*first + i));
        // The name and its end, so a longer key that starts the same is not taken for it (the game's strcmp).
        if (entry && read(pool + (*entry & ai::kNameMask), text.data(), text.size()) &&
            std::string_view(text.data(), name.size()) == name && text.back() == '\0') {
            return static_cast<std::int32_t>(i);
        }
    }
    return std::nullopt;
}

std::optional<std::int32_t> BoardValue(const ReadFn& read, std::uint64_t board, std::int32_t index, bool is_s32) {
    const auto binds = Get<std::uint64_t>(read, board + (is_s32 ? ai::kBoardS32Binds : ai::kBoardBoolBinds));
    const auto bind_count = Get<std::uint32_t>(read, board + (is_s32 ? ai::kBoardS32BindCount : ai::kBoardBoolBindCount));
    const auto shared = Get<std::uint64_t>(read, board + ai::kBoardShared);
    const auto values = Get<std::uint64_t>(read, board + (is_s32 ? ai::kBoardS32Values : ai::kBoardBoolValues));
    const auto count = Get<std::uint32_t>(read, board + (is_s32 ? ai::kBoardS32Count : ai::kBoardBoolCount));
    if (board == 0 || index < 0 || !binds || !bind_count || !shared || !values || !count || *shared != 0 ||
        *values == 0 || static_cast<std::uint32_t>(index) >= *count) {
        return std::nullopt;
    }
    if (*binds != 0 && static_cast<std::uint32_t>(index) < *bind_count) {
        const std::uint64_t at = *binds + ai::kBoardBindSize * static_cast<std::uint64_t>(index);
        const auto to_slot = Get<std::int8_t>(read, at);
        const auto to_graph = Get<std::int16_t>(read, at + 2);
        if (!to_slot || !to_graph || *to_slot >= 0 || *to_graph >= 0) {
            return std::nullopt;  // bound to another board: the game's setter forwards it there
        }
    }
    if (is_s32) {
        return Get<std::int32_t>(read, *values + 4ull * static_cast<std::uint64_t>(index));
    }
    const auto b = Get<std::uint8_t>(read, *values + static_cast<std::uint64_t>(index));
    return b ? std::optional<std::int32_t>(*b & 1) : std::nullopt;
}

std::optional<AiKey> FindAiKey(const ReadFn& read, std::uint64_t actor, std::string_view name, bool is_s32) {
    for (const AiGraph& g : AiGraphsOf(read, actor)) {
        if (const auto i = BoardIndex(read, g.board, name, is_s32)) {
            return AiKey{g.board, *i, g.file};
        }
    }
    return std::nullopt;
}

std::string GraphFiles(const std::vector<AiGraph>& graphs) {
    std::string s;
    for (const AiGraph& g : graphs) {
        s += (s.empty() ? "" : ", ") + (g.file.empty() ? std::string("?") : g.file);
    }
    return s.empty() ? std::string("none") : s;
}

std::string_view ActionName(std::int64_t type) {
    // The attention ActionType enum's names in their order in main (coop_enemy_forms.h).
    static constexpr std::array<std::string_view, 29> kNames{
        "None",       "Talk",          "Awake",          "Lift",       "OpenDoor",       "OpenShutter",
        "OpenTreasureBox", "PickUp",   "Take",           "Sleep",      "Check",          "Buy",
        "Ride",       "PullOut",       "Crawl",          "Grab",       "BringAlong",     "UseBeansHole",
        "Catch",      "PutIn",         "OpenForEvent",   "Rematch",    "Touch",          "GrabSword",
        "OpenChainLock", "BlueFireTarget", "FatalBlow",  "BlueFishTarget", "DiggingHoleTour"};
    return type >= 0 && type < static_cast<std::int64_t>(kNames.size()) ? kNames[static_cast<std::size_t>(type)]
                                                                         : std::string_view("?");
}

int GrabPick(const std::vector<std::int64_t>& types, std::optional<std::uint32_t> action) {
    if (std::find(types.begin(), types.end(), kActionGrab) == types.end()) {
        return kNoGrabNear;
    }
    return action ? static_cast<int>(*action) : -1;
}

void Follower::Reset() {
    last_yaw_.reset();
    still_ms_ = 0;
    driving_.reset();
}

} // namespace CoopPivot
