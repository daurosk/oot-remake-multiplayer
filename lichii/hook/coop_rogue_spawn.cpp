// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage P0: spots, the made list and the dev command (coop_rogue_spawn.h).
#include "coop_rogue_spawn.h"

#include <algorithm>
#include <iterator>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <mutex>

namespace CoopRogueSpawn {

namespace {

float Flat(const Point& a, const Point& b) {
    const float dx = a[0] - b[0];
    const float dz = a[2] - b[2];
    return std::sqrt(dx * dx + dz * dz);
}

float Full(const Point& a, const Point& b) {
    const float dy = a[1] - b[1];
    const float f = Flat(a, b);
    return std::sqrt(f * f + dy * dy);
}

bool InCone(const Player& p, const Point& at) {
    if (p.fx == 0.0f && p.fz == 0.0f) {
        return false;
    }
    const float d = Flat(p.at, at);
    if (d > kConeM || d <= 1e-3f) {
        return false;
    }
    return ((at[0] - p.at[0]) * p.fx + (at[2] - p.at[2]) * p.fz) / d >= kConeCos;
}

std::string Lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::vector<std::string_view> Words(std::string_view text) {
    std::vector<std::string_view> out;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) {
            ++i;
        }
        const std::size_t start = i;
        while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i]))) {
            ++i;
        }
        if (i > start) {
            out.push_back(text.substr(start, i - start));
        }
    }
    return out;
}

std::string_view Short(const CoopRogueWaves::KindRow& row) {
    constexpr std::string_view kBossPrefix = "Enemy_MiddleBoss_";
    constexpr std::string_view kDungeonBossPrefix = "Enemy_DungeonBoss_";
    constexpr std::string_view kPrefix = "Enemy_";
    if (row.actor.starts_with(kBossPrefix)) return row.actor.substr(kBossPrefix.size());
    if (row.actor.starts_with(kDungeonBossPrefix)) return row.actor.substr(kDungeonBossPrefix.size());
    return row.actor.starts_with(kPrefix) ? row.actor.substr(kPrefix.size()) : row.actor;
}

std::string Ms(const std::optional<double>& v) {
    if (!v) {
        return "-";
    }
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f", *v);
    return text;
}

struct Inbox {
    std::mutex mutex;
    std::vector<Command> commands;
    std::atomic<bool> waiting{false};
};

Inbox& TheInbox() {
    static Inbox inbox;
    return inbox;
}

}  // namespace

std::string RefusalText(const Refusals& why, std::span<const std::uint64_t> apart_ids) {
    std::string out = "near " + std::to_string(why.near) + ", floor " + std::to_string(why.floor) + ", facing " +
                      std::to_string(why.facing) + ", held " + std::to_string(why.held);
    if (!why.holders.empty()) {
        out += " (";
        for (std::size_t i = 0; i < why.holders.size() && i < 4; ++i) {
            const std::size_t h = why.holders[i];
            char id[24];
            std::snprintf(id, sizeof(id), "0x%llx",
                          static_cast<unsigned long long>(h < apart_ids.size() ? apart_ids[h] : 0));
            out += (i ? " " : "") + std::string(id);
        }
        out += why.holders.size() > 4 ? " ...)" : ")";
    }
    return out + ", far " + std::to_string(why.far);
}

std::optional<Point> PickSpot(std::span<const Marker> candidates, std::span<const Player> players,
                              const std::vector<Point>& apart, float apart_m, const SpotRules& rules,
                              Refusals* why) {
    std::vector<const Player*> standing;
    for (const Player& p : players) {
        if (!p.down) {
            standing.push_back(&p);
        }
    }
    if (standing.empty()) {
        return std::nullopt;
    }
    // Rung 0: the dev command's rules (today's); a run: rungs 1-3 (build-trial-spots-0144, SpotRules).
    struct Rung {
        float near_m;
        bool far;
        bool nearest_first;
    };
    static constexpr Rung kToday{kNearM, false, false};
    static constexpr Rung kRun[] = {{kNearM, true, false}, {kNearLastM, true, true}, {kNearLastM, false, true}};
    const std::span<const Rung> rungs = rules.run ? std::span<const Rung>(kRun) : std::span<const Rung>(&kToday, 1);
    // The best spot of a rung, for each standing player it is nearest to (SpotRules::each_player; else one for all).
    struct Best {
        const Point* out = nullptr;  // outside every cone: nearest player closest to kAimM (nearest first: closest)
        float out_score = 0.0f;
        const Point* in = nullptr;  // in a cone: the farthest from every player
        float in_score = 0.0f;
    };
    const bool each = rules.run && rules.each_player && standing.size() > 1;
    const auto nearest_to = [&standing](const Point& c) {
        std::size_t who = 0;
        for (std::size_t i = 1; i < standing.size(); ++i) {
            who = Flat(standing[i]->at, c) < Flat(standing[who]->at, c) ? i : who;
        }
        return who;
    };
    std::vector<std::size_t> has(each ? standing.size() : 1, 0);  // the enemies (and spots taken) nearest to each
    if (each) {
        for (const Point& t : apart) {
            ++has[nearest_to(t)];
        }
    }
    for (const Rung& rung : rungs) {
        const bool nearest_first = rung.nearest_first || (rules.run && rules.buried);
        Refusals refused;
        std::vector<Best> bests(has.size());
        for (std::size_t i = 0; i < candidates.size(); ++i) {
            const Marker& m = candidates[i];
            const Point& c = m.at;
            const bool table = rules.run && i < rules.table;
            if ((m.fx != 0.0f || m.fz != 0.0f) && !table) {
                // A door's landing faces into its own room: only with a standing player in front of it (FindSpot's rule).
                const bool in_front = std::any_of(standing.begin(), standing.end(), [&](const Player* p) {
                    return (p->at[0] - c[0]) * m.fx + (p->at[2] - c[2]) * m.fz > 0.0f;
                });
                if (!in_front) {
                    ++refused.facing;
                    continue;
                }
            }
            if (rules.run && rules.r_m > 0.0f && std::hypot(c[0] - rules.centre_x, c[2] - rules.centre_z) > rules.r_m) {
                ++refused.far;  // (outside the circle arena's edge: never relaxed)
                continue;
            }
            float nearest = 0.0f;
            bool first = true;
            bool too_near = false;
            bool same_floor = rules.run && rules.circle;  // (an open hill: one floor)
            bool cone = false;
            for (const Player* p : standing) {
                const float d = Flat(p->at, c);
                too_near = too_near || d < rung.near_m;
                same_floor = same_floor || std::fabs(c[1] - p->at[1]) <= kStepM;
                cone = cone || InCone(*p, c);
                if (first || d < nearest) {
                    nearest = d;
                    first = false;
                }
            }
            if (rung.far && nearest > kFarM) {
                ++refused.far;
                continue;
            }
            if (too_near) {
                ++refused.near;
                continue;
            }
            if (!same_floor) {
                ++refused.floor;
                continue;
            }
            const auto holder = std::find_if(apart.begin(), apart.end(),
                                             [&](const Point& t) { return Flat(c, t) < apart_m - 1e-3f; });
            if (holder != apart.end()) {
                ++refused.held;
                const std::size_t h = static_cast<std::size_t>(holder - apart.begin());
                if (std::find(refused.holders.begin(), refused.holders.end(), h) == refused.holders.end()) {
                    refused.holders.push_back(h);
                }
                continue;
            }
            Best& best = bests[each ? nearest_to(c) : 0];
            if (nearest_first) {
                if (best.out == nullptr || nearest < best.out_score) {
                    best.out = &c;
                    best.out_score = nearest;
                }
            } else if (!cone) {
                const float score = std::fabs(nearest - kAimM);
                if (best.out == nullptr || score < best.out_score) {
                    best.out = &c;
                    best.out_score = score;
                }
            } else if (best.in == nullptr || nearest > best.in_score) {
                best.in = &c;
                best.in_score = nearest;
            }
        }
        const Point* pick = nullptr;
        std::size_t fewest = 0;
        for (std::size_t i = 0; i < bests.size(); ++i) {
            const Point* mine = bests[i].out != nullptr ? bests[i].out : bests[i].in;
            if (mine != nullptr && (pick == nullptr || has[i] < fewest)) {
                pick = mine;
                fewest = has[i];
            }
        }
        if (pick != nullptr) {
            return *pick;
        }
        if (why != nullptr) {
            *why = std::move(refused);
        }
    }
    return std::nullopt;
}

namespace {
// A body the scene has not placed yet stands still at 0 0 0 (our Link's while an arena loads), or at a place that is no
// number of this world: no floor. fix-trial-powers-0152: a body whose height read 2.5e20 "held" it, so it was learned as
// a floor point, and as the farthest one from everyone it got the shrine: its torch was never there.
constexpr float kWorldMostM = 10'000.0f;  // CHOICE: beyond any scene's own places
bool Unplaced(const Point& at) {
    for (const float v : at) {
        if (!(std::fabs(v) < kWorldMostM)) return true;  // (not a number too)
    }
    return std::fabs(at[0]) < 0.01f && std::fabs(at[1]) < 0.01f && std::fabs(at[2]) < 0.01f;
}
}  // namespace

void Spots::Scene(std::string_view scene) {
    if (scene != scene_) {
        learned_.clear();
        tracks_.clear();
        scene_ = std::string(scene);
    }
}

void Spots::Learn(std::string_view scene, const Point& grounded) {
    Scene(scene);
    if (Unplaced(grounded)) {
        return;
    }
    // fix-trial-spawns-powers-0152: a place learned before is the newest again, never a second time. (Only the newest was
    // looked at: a still Link beside a moving teammate was learned again after each point of theirs, and half of the
    // full table was his one place: rc4 "6, 8, 10 ... 64 learned", their own places pushed out.)
    const auto known = std::find_if(learned_.begin(), learned_.end(),
                                    [&](const Point& p) { return Full(p, grounded) < kLearnEveryM; });
    if (known != learned_.end()) {
        std::rotate(known, known + 1, learned_.end());
        return;
    }
    learned_.push_back(grounded);
    while (learned_.size() > kLearnedMost) {
        learned_.pop_front();
    }
}

bool Spots::Watch(std::string_view scene, std::uint64_t id, const Point& at, std::uint64_t now_ms,
                  const std::optional<Point>& from) {
    Scene(scene);
    std::erase_if(tracks_, [&](const auto& t) { return now_ms - t.second.seen_ms > kForgetMs; });
    if (Unplaced(at)) {
        tracks_.erase(id);
        return false;
    }
    auto [it, fresh] = tracks_.try_emplace(id);
    Track& t = it->second;
    if (fresh || std::fabs(at[1] - t.y) > kSteadyDyM) {
        t.y = at[1];
        t.steady_ms = now_ms;
    }
    t.seen_ms = now_ms;
    if (now_ms - t.steady_ms < kSteadyMs || (from && Flat(at, *from) < kLearnEveryM) ||
        std::any_of(learned_.begin(), learned_.end(), [&](const Point& p) { return Full(p, at) < kLearnEveryM; })) {
        return false;
    }
    learned_.push_back(at);
    while (learned_.size() > kLearnedMost) {
        learned_.pop_front();
    }
    return true;
}

namespace {
#include "coop_rogue_spots.inc"
}  // namespace

std::span<const Marker> ArenaSpots(std::string_view scene) {
    for (const RogueArenaSpots& a : kRogueArenaSpots) {
        if (a.scene == scene && a.end > a.begin && a.end <= std::size(kRogueSpots)) {
            return std::span<const Marker>(kRogueSpots).subspan(a.begin, a.end - a.begin);
        }
    }
    return {};
}

std::vector<RogueFieldExit> FieldExits() {
    std::vector<RogueFieldExit> out;
    for (const RogueFieldExit& e : kRogueFieldExits) {
        if (!e.scene.empty()) out.push_back(e);
    }
    return out;
}

std::vector<Marker> Spots::Candidates(std::span<const Marker> table) const {
    std::vector<Marker> out(table.begin(), table.end());
    for (const Point& p : learned_) {
        out.emplace_back(p);
    }
    return out;
}

void Spots::Reset() {
    scene_.clear();
    learned_.clear();
    tracks_.clear();
}

void FrameMeter::Note(std::uint64_t now_ms) {
    if (last_ms_ != 0 && now_ms > last_ms_ && now_ms - last_ms_ <= kNoFrameMs) {
        steps_.emplace_back(now_ms, now_ms - last_ms_);
    }
    last_ms_ = now_ms;
    while (!steps_.empty() && steps_.front().first + kKeepMs < now_ms) {
        steps_.pop_front();
    }
}

std::optional<double> FrameMeter::Mean(std::uint64_t from_ms, std::uint64_t to_ms) const {
    std::uint64_t sum = 0;
    std::size_t n = 0;
    for (const auto& [end, length] : steps_) {
        if (end >= from_ms && end <= to_ms) {
            sum += length;
            ++n;
        }
    }
    if (n == 0) {
        return std::nullopt;
    }
    return static_cast<double>(sum) / static_cast<double>(n);
}

std::string Usage() {
    std::string kinds;
    for (const auto& k : CoopRogueWaves::kKinds) {
        kinds += (kinds.empty() ? "" : ", ") + std::string(Short(k));
    }
    std::string bosses;
    for (const auto& b : CoopRogueWaves::kBossKinds) {
        bosses += (bosses.empty() ? "" : ", ") + std::string(Short(b.kind));
    }
    return "rogue: /rogue make <1-" + std::to_string(kMostPerCommand) + "> <kind> (" + kinds + "), /rogue boss <kind> (" +
           bosses + "), /rogue clear";
}

std::optional<Command> Parse(std::string_view text) {
    const auto words = Words(text);
    if (words.size() < 2 || Lower(words[0]) != "/rogue") {
        return std::nullopt;
    }
    const std::string verb = Lower(words[1]);
    Command c;
    if (verb == "clear") {
        if (words.size() != 2) {
            c.error = Usage();
            return c;
        }
        c.kind = Command::Kind::clear;
        return c;
    }
    if (verb == "boss") {
        // design-rogue-bosses B0: one mini-boss by name (the proof of B-N1..N4).
        if (words.size() != 3) {
            c.error = Usage();
            return c;
        }
        const auto* boss = CoopRogueWaves::FindBoss(words[2]);
        if (boss == nullptr) {
            c.error = "rogue: no boss '" + std::string(words[2]) + "'; " + Usage();
            return c;
        }
        c.kind = Command::Kind::boss;
        c.count = 1;
        c.row = &boss->kind;
        return c;
    }
    if (verb != "make") {
        return std::nullopt;  // another /rogue line (the Effect Runner's)
    }
    if (words.size() != 4) {
        c.error = Usage();
        return c;
    }
    unsigned n = 0;
    for (const char ch : words[2]) {
        if (!std::isdigit(static_cast<unsigned char>(ch)) || n > kMostPerCommand) {
            n = 0;
            break;
        }
        n = n * 10 + static_cast<unsigned>(ch - '0');
    }
    if (n < 1 || n > kMostPerCommand) {
        c.error = Usage();
        return c;
    }
    const auto* row = CoopRogueWaves::FindKind(words[3]);
    if (row == nullptr) {
        c.error = "rogue: no kind '" + std::string(words[3]) + "'; " + Usage();
        return c;
    }
    c.kind = Command::Kind::make;
    c.count = n;
    c.row = row;
    return c;
}

std::optional<std::string> OnChat(std::string_view text) {
    auto command = Parse(text);
    if (!command) {
        return std::nullopt;
    }
    std::string answer;
    switch (command->kind) {
    case Command::Kind::bad:
        return command->error;
    case Command::Kind::make:
        answer = "rogue: making " + std::to_string(command->count) + " " + std::string(Short(*command->row));
        break;
    case Command::Kind::clear:
        answer = "rogue: clearing";
        break;
    case Command::Kind::boss:
        answer = "rogue: making boss " + std::string(Short(*command->row));
        break;
    case Command::Kind::test_kill:
        return std::nullopt;  // (never parsed: the play-test bridge's step only, QueueTestKill)
    }
    Inbox& inbox = TheInbox();
    std::lock_guard lock(inbox.mutex);
    inbox.commands.push_back(std::move(*command));
    inbox.waiting.store(true, std::memory_order_release);
    return answer;
}

void QueueTestKill() {
    Command c;
    c.kind = Command::Kind::test_kill;
    Inbox& inbox = TheInbox();
    std::lock_guard lock(inbox.mutex);
    inbox.commands.push_back(std::move(c));
    inbox.waiting.store(true, std::memory_order_release);
}

std::vector<Command> TakeCommands() {
    Inbox& inbox = TheInbox();
    if (!inbox.waiting.load(std::memory_order_acquire)) {
        return {};
    }
    std::lock_guard lock(inbox.mutex);
    inbox.waiting.store(false, std::memory_order_release);
    return std::exchange(inbox.commands, {});
}

bool CommandsWaiting() {
    return TheInbox().waiting.load(std::memory_order_acquire);
}

void Spawner::Add(std::string_view scene, const CoopRogueWaves::KindRow& row, unsigned count, std::uint64_t now_ms,
                  std::optional<double> frame_before_ms) {
    if (scene != scene_) {
        Reset();
        scene_ = std::string(scene);
    }
    Batch b;
    b.row = &row;
    b.count = count;
    b.waiting = count;
    b.command_ms = now_ms;
    b.before_ms = frame_before_ms;
    batches_.push_back(b);
}

void Spawner::AddRun(std::string_view scene, const CoopRogueWaves::KindRow& row, std::uint64_t tag,
                     std::uint64_t now_ms) {
    if (scene != scene_) {
        Reset();
        scene_ = std::string(scene);
    }
    Batch b;
    b.row = &row;
    b.count = 1;
    b.waiting = 1;
    b.command_ms = now_ms;
    b.run = true;
    b.tag = tag;
    batches_.push_back(b);
}

std::vector<std::pair<std::uint64_t, std::uint64_t>> Spawner::RunBound() const {
    std::vector<std::pair<std::uint64_t, std::uint64_t>> out;
    for (const Made& m : made_) {
        if (!m.gone && m.address != 0 && batches_[m.batch].run) {
            out.emplace_back(m.address, batches_[m.batch].tag);
        }
    }
    return out;
}

std::size_t Spawner::Scene(std::string_view scene, std::uint64_t now_ms) {
    if (scene == scene_) {
        return 0;
    }
    const std::size_t live = Live(now_ms);
    Reset();
    scene_ = std::string(scene);
    return live;
}

std::size_t Spawner::Pulse(std::uint64_t now_ms, std::span<const Marker> candidates, std::span<const Player> players,
                           std::vector<Point> apart, const SpotRules& rules, std::vector<std::uint64_t> apart_ids) {
    if (pulse_ms_ != 0 && now_ms - pulse_ms_ < kPulseMs) {
        return 0;
    }
    if (held_) {
        return 0;  // fix-rogue-lost-kinds-0152: the world is held (WorldHeld): the enemies wait, none is asked
    }
    pulse_ms_ = now_ms;
    // Our asks the director has not made yet stand nowhere in the walk: their spots are kept apart from too (a bound
    // one's place is the walk's, among the enemies).
    apart_ids.resize(apart.size(), 0);
    for (const Made& m : made_) {
        if (!m.gone && m.address == 0) {
            apart.push_back(m.position);
            apart_ids.push_back(0);
        }
    }
    std::size_t asked = 0;
    const std::size_t most = MostLive();
    while (asked < kPerPulse && Live(now_ms) < most) {
        const auto b = std::find_if(batches_.begin(), batches_.end(), [](const Batch& x) { return x.waiting > 0; });
        if (b == batches_.end()) {
            break;
        }
        const unsigned joints = CoopJoints::JointCost(b->row->actor);
        // The physics joints' budget: it waits until bodies are gone. With none of ours live one is asked all the same: a
        // wave never stands still for bodies that do not leave (one body, inside the reserve above kJointBudget).
        if (joints > 0 && Live(now_ms) > 0 && Joints(now_ms) + joints > joint_room_) {
            refusals_ = "the physics joints are full (" + std::to_string(Joints(now_ms)) + " + " +
                        std::to_string(joints) + " of " + std::to_string(joint_room_) + ")";
            break;
        }
        Refusals why;
        SpotRules kind_rules = rules;
        kind_rules.buried = b->row->buried;
        const auto spot = PickSpot(candidates, players, apart, b->row->apart_m, kind_rules, &why);
        if (!spot) {
            refusals_ = RefusalText(why, apart_ids);
            break;  // the ask waits for the next pulse
        }
        refusals_.clear();
        Made m;
        m.key = next_key_++;
        m.name = std::string(b->row->actor);
        m.position = *spot;
        m.asked_ms = now_ms;
        m.joints = joints;
        m.batch = static_cast<std::size_t>(b - batches_.begin());
        made_.push_back(std::move(m));
        --b->waiting;
        apart.push_back(*spot);
        apart_ids.push_back(0);
        ++asked;
    }
    RingFill ring;
    ring.asked = asked;
    ring.made = std::exchange(bound_since_pulse_, 0u);
    for (const Batch& b : batches_) {
        ring.waited += b.waiting;
    }
    ring_ = ring;
    return asked;
}

std::size_t Spawner::MostLive() const { return IsFieldScene(scene_) ? kMostLiveField : kMostLive; }

std::vector<std::pair<std::uint64_t, std::string>> Spawner::Bind(const std::map<std::uint64_t, std::uint64_t>& live,
                                                                 std::uint64_t now_ms) {
    std::vector<std::pair<std::uint64_t, std::string>> bound;
    for (Made& m : made_) {
        if (m.gone || m.address != 0) {
            continue;
        }
        const auto it = live.find(m.key);
        if (it == live.end() || it->second == 0) {
            continue;
        }
        m.address = it->second;
        for (Made& old : made_) {  // (the game gave a gone one's memory to this one: that body is gone, never counted twice)
            old.lying = old.lying && old.address != m.address;
        }
        ++bound_since_pulse_;
        Batch& b = batches_[m.batch];
        ++b.made;
        b.last_ms = now_ms;
        if (b.first_bind_ms == 0) {
            b.first_bind_ms = now_ms;
        }
        bound.emplace_back(m.address, m.name);
        if (b.run) {
            run_events_.push_back({RunEvent::Kind::bound, b.tag, m.address});
        }
    }
    return bound;
}

void Spawner::Keep(const std::vector<std::uint64_t>& actors, const std::set<std::uint64_t>& dead,
                   std::uint64_t now_ms) {
    const std::set<std::uint64_t> here(actors.begin(), actors.end());
    for (Made& m : made_) {
        if (m.gone) {
            m.lying = m.lying && here.contains(m.address);
            continue;
        }
        Batch& b = batches_[m.batch];
        if (m.address != 0) {
            const bool there = here.contains(m.address);
            m.seen = m.seen || there;
            if (!there && !m.seen && held_ && !dead.contains(m.address)) {
                continue;  // fix-rogue-lost-kinds-0152: made under the hold, not listed yet: it never left our walk
            }
            if (!there || dead.contains(m.address)) {
                m.gone = true;
                m.lying = there;
                m.died = dead.contains(m.address);
                if (b.run) {
                    run_events_.push_back(
                        {m.died ? RunEvent::Kind::died : RunEvent::Kind::lost, b.tag, m.address});
                }
            }
        } else if (now_ms - m.asked_ms >= kBindWaitMs) {
            m.gone = true;
            m.given_up = true;
            ++b.given_up;
            b.last_ms = now_ms;
            if (b.run) {
                run_events_.push_back({RunEvent::Kind::given_up, b.tag, 0});
            }
        }
    }
}

bool Spawner::Holds(std::string_view name, std::uint64_t now_ms) const {
    return std::any_of(made_.begin(), made_.end(), [&](const Made& m) {
        return !m.gone && m.address == 0 && m.name == name && now_ms - m.asked_ms < kBindWaitMs;
    });
}

bool Spawner::Ours(std::uint64_t address) const {
    return address != 0 &&
           std::any_of(made_.begin(), made_.end(), [&](const Made& m) { return !m.gone && m.address == address; });
}

std::size_t Spawner::Live(std::uint64_t now_ms) const {
    return static_cast<std::size_t>(std::count_if(made_.begin(), made_.end(), [&](const Made& m) {
        return !m.gone && (m.address != 0 || now_ms - m.asked_ms < kBindWaitMs);
    }));
}

std::size_t Spawner::Unbound(std::uint64_t now_ms) const {
    return static_cast<std::size_t>(std::count_if(made_.begin(), made_.end(), [&](const Made& m) {
        return !m.gone && m.address == 0 && now_ms - m.asked_ms < kBindWaitMs;
    }));
}

std::size_t Spawner::Waiting() const {
    std::size_t n = 0;
    for (const Batch& b : batches_) {
        n += b.run ? b.waiting : 0;
    }
    return n;
}

bool Spawner::Holding(std::uint64_t address) const {
    return address != 0 && std::any_of(made_.begin(), made_.end(), [&](const Made& m) {
        return m.address == address && (!m.gone || m.lying);
    });
}

unsigned Spawner::Joints(std::uint64_t now_ms) const {
    unsigned sum = 0;
    for (const Made& m : made_) {
        if (m.lying || (!m.gone && (m.address != 0 || now_ms - m.asked_ms < kBindWaitMs))) {
            sum += m.joints;
        }
    }
    return sum;
}

unsigned JointRoom(std::string_view scene, const SpotRules& rules, unsigned others) {
    unsigned taken = others;
    if (const auto area = CoopDifficulty::AreaNamed(scene)) {
        if (rules.circle && rules.r_m > 0.0f) {
            const float reach = CoopJoints::kJointReachM + rules.r_m;
            for (const CoopDifficulty::AreaEnemy& e : area->enemies) {
                const float dx = e.at[0] - rules.centre_x, dz = e.at[2] - rules.centre_z;
                taken += dx * dx + dz * dz <= reach * reach ? CoopJoints::JointCost(e.name) : 0u;
            }
        } else {
            taken += CoopDifficulty::PlacedJoints(*area);
        }
    }
    return taken < CoopJoints::kJointBudget ? CoopJoints::kJointBudget - taken : 0u;
}

std::optional<std::uint64_t> Spawner::Recycle(std::uint64_t address) {
    if (address == 0) {
        return std::nullopt;
    }
    for (Made& m : made_) {
        if (m.gone || m.address != address || !batches_[m.batch].run) {
            continue;
        }
        m.gone = true;   // (no run event: the director re-queues it by its tag)
        m.lying = true;  // (its joints are held until its delete is done: Keep)
        return batches_[m.batch].tag;
    }
    return std::nullopt;
}

std::vector<std::uint64_t> Spawner::Clear() {
    std::vector<std::uint64_t> out;
    for (const Made& m : made_) {
        if (!m.gone && m.address != 0) {
            out.push_back(m.address);
        }
    }
    Reset();
    return out;
}

std::vector<std::string> Spawner::Says(std::uint64_t now_ms, const FrameMeter& meter) {
    std::vector<std::string> lines;
    for (std::size_t i = 0; i < batches_.size(); ++i) {
        Batch& b = batches_[i];
        if (b.run) {
            continue;  // (a run's entry: the director's lines)
        }
        const std::string kind(Short(*b.row));
        if (!b.said_made && b.waiting == 0 && b.made + b.given_up == b.count && b.last_ms != 0 &&
            now_ms - b.last_ms >= kSayMadeMs) {
            b.said_made = true;
            lines.push_back("rogue: made " + std::to_string(b.made) + " of " + std::to_string(b.count) + " kind " +
                            kind + ", frame ms before " + Ms(b.before_ms) + " after " +
                            Ms(meter.Mean(b.last_ms, now_ms)));
        }
        if (b.said_made && !b.said_alive && b.made > 0 && now_ms - b.first_bind_ms >= kAliveCheckMs) {
            b.said_alive = true;
            const auto alive = std::count_if(made_.begin(), made_.end(), [&](const Made& m) {
                return m.batch == i && m.address != 0 && !m.gone;
            });
            lines.push_back("rogue: kind " + kind + " alive " + std::to_string(alive) + " of " + std::to_string(b.made) +
                            " after 60 s");
        }
    }
    return lines;
}

bool Spawner::Active() const {
    return std::any_of(made_.begin(), made_.end(), [](const Made& m) { return !m.gone; }) ||
           std::any_of(batches_.begin(), batches_.end(), [](const Batch& b) {
               return b.waiting > 0 || (!b.run && (!b.said_made || (b.made > 0 && !b.said_alive)));
           });
}

void Spawner::Reset() {
    made_.clear();
    batches_.clear();
    run_events_.clear();
    pulse_ms_ = 0;
    bound_since_pulse_ = 0;
    ring_.reset();  // (next_key_ goes on: a key the director may still hold is never asked again)
    refusals_.clear();
}

// ---- design-rogue-field-arena F0 ----

bool IsFieldScene(std::string_view scene) { return scene.starts_with("HyruleField"); }

std::optional<unsigned> ParseHour(std::string_view text) {
    const auto words = Words(text);
    if (words.size() != 1 || words[0].empty() || words[0].size() > 2) {
        return std::nullopt;
    }
    unsigned h = 0;
    for (const char c : words[0]) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        h = h * 10 + static_cast<unsigned>(c - '0');
    }
    if (h > 23) {
        return std::nullopt;
    }
    return h;
}

std::string CentreLine(std::string_view scene, const Point& at) {
    char text[96];
    std::snprintf(text, sizeof(text), " %.1f %.1f %.1f", at[0], at[1], at[2]);
    return "rogue: field centre " + std::string(scene) + text;
}

std::string RingLine(const Spawner::RingFill& r) {
    return "rogue: ring fill asked " + std::to_string(r.asked) + " made " + std::to_string(r.made) + " waited " +
           std::to_string(r.waited);
}

std::optional<std::string> FieldWatch::Step(std::uint64_t now_ms, std::size_t live, const FrameMeter& meter,
                                            std::uint64_t samples_total) {
    if (live == 0) {
        start_ms_ = 0;
        return std::nullopt;
    }
    if (start_ms_ == 0 || samples_total < start_samples_) {
        start_ms_ = now_ms == 0 ? 1 : now_ms;
        start_samples_ = samples_total;
        return std::nullopt;
    }
    if (now_ms < start_ms_ + kEveryMs) {
        return std::nullopt;
    }
    const double seconds = static_cast<double>(now_ms - start_ms_) / 1000.0;
    const std::uint64_t sent = samples_total - start_samples_;
    const double limit = kServerSamplesPerS * seconds;
    const std::uint64_t dropped =
        static_cast<double>(sent) > limit ? static_cast<std::uint64_t>(static_cast<double>(sent) - limit) : 0;
    char rate[32];
    std::snprintf(rate, sizeof(rate), "%.1f", static_cast<double>(sent) / seconds);
    std::string line = "rogue: field live " + std::to_string(live) + " frame ms " + Ms(meter.Mean(start_ms_, now_ms)) +
                       " samples/s " + rate + " dropped " + std::to_string(dropped);
    start_ms_ = now_ms;
    start_samples_ = samples_total;
    return line;
}

std::string SamplesInLine(double all_per_s, double rogue_per_s) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "rogue: samples in/s %.1f (rogue %.1f)", all_per_s, rogue_per_s);
    return buf;
}

std::optional<std::string> InWatch::Step(std::uint64_t now_ms, std::uint64_t all_total, std::uint64_t rogue_total) {
    if (start_ms_ == 0 || all_total < start_all_ || rogue_total < start_rogue_) {
        start_ms_ = now_ms == 0 ? 1 : now_ms;
        start_all_ = all_total;
        start_rogue_ = rogue_total;
        return std::nullopt;
    }
    if (now_ms < start_ms_ + kEveryMs) {
        return std::nullopt;
    }
    const double seconds = static_cast<double>(now_ms - start_ms_) / 1000.0;
    std::string line = SamplesInLine(static_cast<double>(all_total - start_all_) / seconds,
                                     static_cast<double>(rogue_total - start_rogue_) / seconds);
    start_ms_ = now_ms;
    start_all_ = all_total;
    start_rogue_ = rogue_total;
    return line;
}

FarCount CountFar(const std::vector<Spawner::Made>& made, const std::map<std::uint64_t, std::uint32_t>& states,
                  std::uint32_t asleep_state) {
    FarCount c;
    for (const Spawner::Made& m : made) {
        if (m.address == 0 || m.given_up || m.died) {
            continue;  // (never made, or killed: neither far nor deleted)
        }
        if (m.gone) {
            ++c.gone;
        } else if (const auto it = states.find(m.address); it != states.end() && it->second == asleep_state) {
            ++c.asleep;
        } else {
            ++c.awake;
        }
    }
    return c;
}

std::string FarLine(const FarCount& c) {
    return "rogue: far check awake " + std::to_string(c.awake) + " asleep " + std::to_string(c.asleep) + " gone " +
           std::to_string(c.gone);
}

void FarCheck::Arm(const Point& at) {
    if (!origin_) {
        origin_ = at;
        started_ms_ = 0;
        next_ms_ = 0;
    }
}

bool FarCheck::Due(const Point& link, std::uint64_t now_ms) {
    if (!origin_) {
        return false;
    }
    if (started_ms_ == 0) {
        if (Flat(*origin_, link) < kOffM) {
            return false;
        }
        started_ms_ = now_ms == 0 ? 1 : now_ms;
        next_ms_ = started_ms_ + kEveryMs;
        return false;
    }
    if (now_ms < next_ms_) {
        return false;
    }
    next_ms_ += kEveryMs;
    if (next_ms_ > started_ms_ + kForMs) {
        Reset();  // (the last line, at kForMs: done)
    }
    return true;
}

void FarCheck::Reset() {
    origin_.reset();
    started_ms_ = 0;
    next_ms_ = 0;
}

std::optional<Point> PullCheck::Target(const Spots& spots, const Point& at) {
    const auto& points = spots.Points();
    if (points.empty()) {
        return std::nullopt;
    }
    for (auto it = points.rbegin(); it != points.rend(); ++it) {
        if (Flat(*it, at) >= kAwayM) {
            return *it;
        }
    }
    return points.back();
}

void PullCheck::Asked(const Point& to, std::uint64_t now_ms) {
    to_ = to;
    asked_ms_ = now_ms;
}

std::optional<std::string> PullCheck::Step(const std::optional<Point>& link, std::uint64_t now_ms,
                                           std::string_view player) {
    if (!to_) {
        return std::nullopt;
    }
    const std::string head = "rogue: edge pull-back " + std::string(player);
    if (link && Full(*link, *to_) <= kNearM) {
        to_.reset();
        return head + " ok";
    }
    if (now_ms - asked_ms_ < kWaitMs) {
        return std::nullopt;
    }
    char text[96];
    if (link) {
        std::snprintf(text, sizeof(text), " failed (Link at %.1f %.1f %.1f, %.1f m off the target)", (*link)[0],
                      (*link)[1], (*link)[2], Full(*link, *to_));
    } else {
        std::snprintf(text, sizeof(text), " failed (our Link not read)");
    }
    to_.reset();
    return head + text;
}

}  // namespace CoopRogueSpawn
