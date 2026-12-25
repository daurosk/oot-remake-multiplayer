// SPDX-License-Identifier: GPL-3.0-or-later
//
// Shared drops (coop_drops.h, docs/objects.md "Drops"). Sync and Remover need
// no emulator code and are tested in tests/lichii/drops_test.cpp; the hook
// glue at the end is built into the emulator only (LICHII_COOP).

#include "coop_drops.h"
#include "coop_caller_orders.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <variant>

namespace CoopDrops {

namespace proto = coop::protocol;

namespace {

// Every pick-up pack of build e0f3ccfaf50065ae that a kill or a break can
// leave. Not here: fairies (they fly off and heal one player), heart pieces
// and containers, tokens (one-time pickups: flags, docs/items.md).
constexpr std::array<std::string_view, 21> kDrops{{
    "Obj_Rupee_Green",
    "Obj_Rupee_Blue",
    "Obj_Rupee_Red",
    "Obj_Rupee_Purple",
    "Obj_Rupee_Silver",
    "Obj_Rupee_Gold",
    "Obj_Heart",
    "Obj_Heart_InWater",  // packs of their own (romfs); only unplaced ones count
    "Obj_Heart_Shootable",
    "Obj_MagicJar_Small",
    "Obj_MagicJar_Large",
    "Obj_ArrowBundle_Small",
    "Obj_ArrowBundle_Medium",
    "Obj_ArrowBundle_Large",
    "Obj_Bomb",
    "Obj_Bombchu",
    "Obj_DekuNut",
    "Obj_DekuSeed",
    "Obj_DekuStick",
    "Obj_Arrow_Fire",
    "Obj_Fairy",  // from a pot, grass, a stone or an enemy (placed ones are not drops)
}};

float Distance(const Vec3& a, const Vec3& b) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

bool Finite(const Vec3& v) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

std::uint64_t Apart(std::uint64_t a, std::uint64_t b) {
    return a > b ? a - b : b - a;
}

std::string Hex(std::uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%#llx", static_cast<unsigned long long>(v));
    return buf;
}

std::string Tag(const proto::ObjectId& id) {
    return "P" + std::to_string(id.maker) + "#" + Hex(id.value);
}

// Main offsets (build e0f3ccfaf50065ae): docs/objects.md.
constexpr std::uint64_t kActorName = 0x260;
constexpr std::uint64_t kActorNode = 0x538;
constexpr std::uint64_t kNodeOwner = 0x10;
constexpr std::uint32_t kStateAlive = 4;

} // namespace

bool IsDrop(std::string_view name) {
    return std::find(kDrops.begin(), kDrops.end(), name) != kDrops.end();
}

bool SharesPlacedPickup(std::string_view name) {
    // A placed silver rupee is a one-time pickup with its own path (dungeon
    // keys, RemovedWhenTaken; docs/items.md), never a bush's or grass loot.
    return IsDrop(name) && name != "Obj_Rupee_Silver";
}

bool OwnerRollOn() {
    // design-drop-owner-roll-0142 P1 kill switch (until phase 2): LICHII_COOP_DROPS_OWNER_ROLL=0.
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_DROPS_OWNER_ROLL");
        return v == nullptr || std::string_view(v) != "0";
    }();
    return on;
}

bool IsSupply(std::string_view name) {
    // The kinds DropGlobalParam's lottery picks from the player's own stock (its DekuStickActor,
    // DekuNutActor, DekuSeedActor, ArrowActor, BombActor, BombchuActor and the heart and magic
    // refills it weighs by what the player is missing). Rupees and fairies are the same roll for all.
    constexpr std::string_view kPrefixes[] = {"Obj_Heart", "Obj_MagicJar_", "Obj_ArrowBundle_", "Obj_Arrow_Fire",
                                              "Obj_Bomb",  "Obj_DekuNut",   "Obj_DekuSeed",     "Obj_DekuStick"};
    if (!IsDrop(name)) {
        return false;
    }
    for (const std::string_view p : kPrefixes) {
        if (name.starts_with(p)) {
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------- Sync

void Sync::Receive(const proto::Message& message) {
    if (std::holds_alternative<proto::DropSpawn>(message) ||
        std::holds_alternative<proto::DropTake>(message) ||
        std::holds_alternative<proto::DropAsk>(message)) {
        std::lock_guard lock(inbox_mutex_);
        if (inbox_.size() < 1024) {
            inbox_.push_back(message);
        }
    }
}

void Sync::Reset() {
    // fix-boss-end-black-0153: the next session's server clock starts at 0 again (as CoopBossScenes::Director::Reset).
    last_now_ = 0;
    rolls_.clear();  // stamped with the old clock
    ForgetScene();
}

void Sync::ForgetScene() {
    scene_.clear();
    first_walk_ = true;
    old_.clear();
    own_.clear();
    drops_.clear();
    bound_.clear();
    deleting_.clear();
    ghosts_.clear();
    gone_unknown_.clear();
    unloaded_.clear();
    waiting_.clear();
    tell_at_ = 0;
    outbox_.clear();
    held_.clear();
    picked_.clear();
    placed_.clear();
    placed_taken_.clear();
    placed_deleting_.clear();
    std::lock_guard lock(inbox_mutex_);
    inbox_.clear();
}

std::size_t Sync::Live() const {
    return static_cast<std::size_t>(
        std::count_if(drops_.begin(), drops_.end(),
                      [](const auto& e) { return e.second.state == State::live; }));
}

std::optional<proto::ObjectId> Sync::IdOf(std::uint64_t address) const {
    const auto it = bound_.find(address);
    return it == bound_.end() ? std::nullopt : std::optional(it->second);
}

void Sync::Note(std::string text) {
    if (notes_.size() < 64) {
        notes_.push_back(std::move(text));
    }
}

void Sync::Queue(proto::Message message) {
    if (outbox_.size() < 256) {
        outbox_.push_back(std::move(message));
    }
}

void Sync::Bind(Drop& d, std::uint64_t address) {
    d.address = address;
    d.missed = 0;
    d.seen_us = last_now_;  // (bound in the walk that saw it: Tick's now)
    bound_[address] = d.id;
}

void Sync::Delete(std::uint64_t address, const std::string& name, std::uint64_t now_us,
                  std::vector<Remove>& removes) {
    if (deleting_.emplace(address, std::make_pair(name, now_us)).second) {
        removes.push_back({address, name});
    }
}

void Sync::Lose(Drop& d, Drop* winner, State state, std::uint64_t now_us,
                std::vector<Remove>& removes) {
    const std::uint64_t address = d.address;
    d.state = state;
    d.done_us = now_us;
    if (address != 0) {
        bound_.erase(address);
        d.address = 0;
    }
    if (address != 0 && winner != nullptr && winner->state == State::live &&
        winner->address == 0 && winner->name == d.name && (d.key == 0 || winner->key == 0)) {
        // The same kind of drop for the same thing: our actor is the winner's.
        Bind(*winner, address);
        winner->position = d.position;
        if (d.key != 0) {  // the director's slot goes with the actor
            winner->key = d.key;
            winner->made = d.made;
        }
        Note(Tag(d.id) + " " + d.name + " lost to " + Tag(winner->id) + ", actor kept");
    } else if (address != 0) {
        if (d.key != 0) {
            // The director still holds it: no longer listed, it deletes it.
            deleting_.emplace(address, std::make_pair(d.name, now_us));
        } else {
            Delete(address, d.name, now_us, removes);
        }
        Note(Tag(d.id) + " " + d.name + (state == State::taken ? " taken" : " lost") +
             ", actor deleted");
    } else if (d.key != 0) {
        // A create on its way: the director deletes it once made. Until then
        // it must not be taken for a roll of ours.
        ghosts_.push_back({d.name, d.position, now_us});
    }
    d.key = 0;
    d.made = false;
}

// fix-regress-lichii-0144: v0.14.3's pairing, for rolls with no source (Sync::Matches in coop_drops.h).
bool Sync::Matches(const Drop& a, const Drop& b) {
    return a.id.maker != b.id.maker && (!a.source || !b.source) && Apart(a.time_us, b.time_us) < kMatchUs &&
           Distance(a.origin, b.origin) < kMatchM;
}

bool Sync::Beats(const Drop& a, const Drop& b) {
    if (a.source.has_value() != b.source.has_value()) {
        return a.source.has_value();  // the roller's sourced roll is certain: it stays
    }
    if (a.owned != b.owned) {
        return a.owned;
    }
    return a.id.maker < b.id.maker;
}

bool Sync::Beaten(const Drop& d) const {
    for (const auto& [id, other] : drops_) {
        if (id != d.id && other.state != State::lost && !other.personal && Matches(other, d) && Beats(other, d)) {
            return true;
        }
    }
    return false;
}

bool Sync::Clash(const Drop& a, const Drop& b) {
    return Matches(a, b) && a.name != b.name && (IsSupply(a.name) || IsSupply(b.name));
}

void Sync::Personal(Drop& d, std::uint64_t now_us, std::vector<Remove>& removes) {
    if (d.personal) {
        return;
    }
    if (self_ != 0 && d.id.maker == self_ && d.address != 0 && d.key == 0) {
        // Ours: the game rolled it from our player's own stock. Left lying in our game alone.
        own_.insert(d.address);
        bound_.erase(d.address);
        d.address = 0;
        d.state = State::lost;
        d.done_us = now_us;
        ++kept_own_;
        Note(Tag(d.id) + " " + d.name + ": our player's own supply roll (another game rolled another kind), kept here only");
    } else {
        // Another game's (or ours already gone): never shown here; a copy on its way or made goes.
        if (d.state == State::live) {
            Lose(d, nullptr, State::lost, now_us, removes);
        }
        Note(Tag(d.id) + " " + d.name + ": its player's own supply roll (another kind rolled here or elsewhere), not made here");
    }
    d.personal = true;
}

void Sync::Sort(Drop& x, std::uint64_t now_us, std::vector<Remove>& removes) {
    for (auto& [id, other] : drops_) {
        if (id == x.id || other.personal || !Clash(x, other)) {
            continue;
        }
        if (IsSupply(other.name)) {
            Personal(other, now_us, removes);
        }
        if (IsSupply(x.name)) {
            Personal(x, now_us, removes);
        }
    }
}

void Sync::Unsourced(const Seen& s, std::uint64_t now_us, std::vector<Remove>& removes) {
    Drop mine;
    mine.id = {proto::ObjectKind::made, self_, 0};
    mine.name = s.name;
    mine.origin = mine.position = s.position;
    mine.time_us = now_us;
    mine.got_us = now_us;
    // Another game's drop for the same thing that beats ours, not shown here yet: our actor is it.
    Drop* fits = nullptr;
    float best = kMatchM;
    for (auto& [id, d] : drops_) {
        if (d.state != State::live || d.address != 0 || d.key != 0 || d.name != s.name || !Matches(d, mine) ||
            Beats(mine, d)) {
            continue;
        }
        if (const float apart = Distance(d.position, s.position); apart < best) {
            fits = &d;
            best = apart;
        }
    }
    if (fits != nullptr) {
        fits->personal = false;  // (a roller's supply drop of our kind: our actor is that drop, its pickup shared)
        Bind(*fits, s.address);
        fits->position = s.position;
        ++adopted_;
        Note("own " + s.name + " (no maker found at its create) kept as " + Tag(fits->id));
        return;
    }
    // Row 168: a roll of another kind for the same thing is known (both directions, one a supply kind).
    bool keep_own = false;
    for (auto& [id, other] : drops_) {
        if (other.personal || !Clash(mine, other)) {
            continue;
        }
        if (IsSupply(other.name)) {
            Personal(other, now_us, removes);  // their supply roll: never made here, ours is not beaten by it
        }
        keep_own = keep_own || IsSupply(mine.name);
    }
    if (keep_own) {
        own_.insert(s.address);
        ++kept_own_;
        Note("own " + s.name + " kept: our player's own supply roll (another game rolled another kind)");
        return;
    }
    if (Beaten(mine)) {
        Delete(s.address, s.name, now_us, removes);
        ++refused_;
        Note("own " + s.name + " (no maker found at its create) deleted: another game's roll for it stays");
        return;
    }
    if (drops_.size() >= kMaxDrops) {
        return;
    }
    if (counter_ == 0) {
        counter_ = now_us;  // ids stay unique across reconnects
    }
    mine.id.value = ++counter_;
    Drop& d = drops_.emplace(mine.id, mine).first->second;
    Bind(d, s.address);
    proto::DropSpawn out;
    out.id = d.id;
    out.scene = scene_;
    out.actor = d.name;
    out.position = d.position;
    out.time_us = d.time_us;
    out.flags = 0;
    Queue(std::move(out));
    ++paired_;
    Note("own " + s.name + ": no maker found at its create: told with no source, paired by place and time (v0.14.3)");
    for (auto& [id, other] : drops_) {
        if (other.state == State::live && id != d.id && !other.personal && Matches(d, other) && Beats(d, other)) {
            Lose(other, &d, State::lost, now_us, removes);
        }
    }
}

void Sync::AddRolls(std::vector<RollSource> rolls) {
    for (RollSource& r : rolls) {
        if (rolls_.size() >= Makers::kMaxRolls) rolls_.erase(rolls_.begin());
        rolls_.emplace_back(std::move(r), last_now_);
    }
}

std::optional<RollSource> Sync::TakeSource(const std::string& name, const Vec3& at) {
    std::erase_if(rolls_, [this](const auto& r) { return last_now_ > r.second + kRollKeepUs; });
    auto best = rolls_.end();
    float best_m = kRollAtM;
    for (auto it = rolls_.begin(); it != rolls_.end(); ++it) {
        if (const float m = Distance(it->first.at, at); it->first.name == name && m < best_m) {
            best = it;
            best_m = m;
        }
    }
    if (best == rolls_.end()) {
        return std::nullopt;
    }
    RollSource roll = std::move(best->first);
    rolls_.erase(best);
    return roll;
}

void Sync::Learn(const proto::DropSpawn& spawn, std::uint64_t now_us,
                 std::vector<Remove>& removes) {
    Drop d;
    d.id = spawn.id;
    d.name = spawn.actor;
    d.origin = d.position = spawn.position;
    d.time_us = spawn.time_us;
    d.owned = (spawn.flags & proto::drop_spawn::owned) != 0;
    d.got_us = now_us;
    // design-drop-owner-roll-0142 phase 2: no roll here is paired with it by place or time any more, so nothing waits
    // to be adopted: a common drop is made at once (our copy's own roll was stopped at the create).
    d.wait_us = 0;
    if ((spawn.flags & proto::drop_spawn::sourced) != 0) {
        d.source = spawn.source;
    }
    Drop& x = drops_.emplace(spawn.id, std::move(d)).first->second;
    if (!x.source) {
        // fix-regress-lichii-0144: a roll its game's create wrap found no maker for (or the drops switch is off there):
        // v0.14.3's pairing. It waits kAdoptWaitUs for our own roll of the same thing to be kept as it.
        x.wait_us = (spawn.flags & proto::drop_spawn::again) != 0 ? 0 : kAdoptWaitUs;
        Sort(x, now_us, removes);
        if (x.personal) {
            return;  // another game's supply roll of another kind than a roll here or elsewhere: never made here
        }
        if (Beaten(x)) {
            x.state = State::lost;  // a better roll for the same thing is known: this one never shows
            x.done_us = now_us;
            return;
        }
        for (auto& [id, other] : drops_) {
            if (other.state == State::live && !other.personal && id != x.id && Matches(x, other) && Beats(x, other)) {
                if (other.id.maker == self_) {
                    x.wait_us = 0;  // our own roll was there: nothing to wait for
                }
                Lose(other, &x, State::lost, now_us, removes);
            }
        }
        return;
    }
    // fix-regress-lichii-0144: an unsourced roll of the same thing (a game whose create wrap missed the maker) loses to
    // the roller's sourced drop: our actor of it becomes the roller's drop when the kind is the same, else it goes.
    const auto lose_unsourced = [&] {
        if (x.state != State::live) {
            return;  // (row 168 made it its player's own: it beats nothing here)
        }
        for (auto& [id, other] : drops_) {
            if (other.state == State::live && !other.personal && id != x.id && Matches(x, other) && Beats(x, other) &&
                !Clash(x, other)) {
                Lose(other, &x, State::lost, now_us, removes);
            }
        }
    };
    Sort(x, now_us, removes);  // (row 168: an unsourced roll of another kind, one of the two a supply kind)
    // fix-drops-own-number-rejoin-0153: a drop we made, told by a game that kept it while we were away.
    const bool returned = x.id.maker == self_;
    if (!IsSupply(x.name)) {
        // Our own sourced roll for the same source (two kills inside one round trip) goes: the server relayed theirs
        // first. (Never for one of ours come back: a thing can leave several, all of its one roller.)
        for (auto& [id, other] : drops_) {
            if (!returned && id != x.id && other.state == State::live && other.source == x.source &&
                other.id.maker == self_) {
                Lose(other, &x, State::lost, now_us, removes);
                Note(Tag(other.id) + " " + other.name + ": the roller's drop for its source came first: ours goes");
            }
        }
        lose_unsourced();
        return;
    }
    // A supply roll is its player's own (its stock): never made here. Our own roll for the same source of the same
    // kind, waiting, is that drop (one actor, its pickup shared); another kind stays ours alone.
    // (One we rolled ourselves is our own player's: made here again.)
    x.personal = !returned;
    const auto w = std::find_if(waiting_.begin(), waiting_.end(), [&](const Waiting& v) {
        return v.source == *x.source && v.name == x.name;
    });
    if (w != waiting_.end()) {
        x.personal = false;
        Bind(x, w->address);
        ++adopted_;
        Note("own " + x.name + " kept as " + Tag(x.id) + ": the roller's supply drop for " + Tag(*x.source));
        waiting_.erase(w);
    }
    // fix-regress-lichii-0144: an unsourced roll of the same thing (a create wrap that missed the maker) goes; one of
    // this kind lying here is kept as this drop (then it is shown here, no longer personal).
    lose_unsourced();
    if (x.address != 0) {
        x.personal = false;
    }
}

void Sync::TickPlaced(const std::vector<Seen>& seen, const std::optional<Vec3>& player,
                      std::uint64_t now_us, std::vector<Remove>& removes) {
    std::set<std::uint64_t> listed;
    std::set<std::uint64_t> addresses;
    for (const Seen& s : seen) {
        listed.insert(s.hash);
        addresses.insert(s.address);
        if (placed_taken_.count(s.hash) != 0) {
            // Taken somewhere: ours goes (asked again if it never went).
            placed_.erase(s.hash);
            auto [it, fresh] = placed_deleting_.emplace(s.address, now_us);
            if (fresh || now_us - it->second > kDeleteWaitUs) {
                it->second = now_us;
                removes.push_back({s.address, s.name});
                if (fresh) {
                    Note("placed " + Hex(s.hash) + " " + s.name + " taken elsewhere, deleted here");
                }
            }
            continue;
        }
        if (placed_.size() >= kMaxDrops && placed_.count(s.hash) == 0) {
            continue;
        }
        PlacedDrop& p = placed_[s.hash];
        p.address = s.address;
        p.name = s.name;
        if (Finite(s.position)) {
            p.position = s.position;
        }
        p.missed = 0;
        p.seen_us = now_us;
    }
    std::erase_if(placed_deleting_, [&](const auto& e) { return addresses.count(e.first) == 0; });
    for (auto it = placed_.begin(); it != placed_.end();) {
        PlacedDrop& p = it->second;
        if (listed.count(it->first) != 0 || ++p.missed < kGoneWalks) {
            ++it;
            continue;
        }
        // Left the list. Only Link standing on it is a pickup: a placed
        // drop never blinks out, and further away it was unloaded.
        if (player && Distance(*player, p.position) < kTakeM && placed_taken_.size() < kMaxDrops) {
            placed_taken_.insert(it->first);
            held_.push_back({proto::DropTake{0, {proto::ObjectKind::placed, 0, it->first},
                                             proto::DropTakeReason::picked_up},
                             now_us, Picked{p.name, p.seen_us}});
            Note("placed " + Hex(it->first) + " " + p.name + " picked up here");
        }
        it = placed_.erase(it);
    }
}

void Sync::Apply(std::uint8_t self, std::uint64_t now_us, std::vector<Remove>& removes) {
    std::vector<proto::Message> inbox;
    {
        std::lock_guard lock(inbox_mutex_);
        inbox.swap(inbox_);
    }
    for (const auto& m : inbox) {
        if (const auto* s = std::get_if<proto::DropSpawn>(&m)) {
            if (s->scene != scene_ || s->player_number == self || drops_.count(s->id) != 0 ||
                gone_unknown_.count(s->id) != 0 || !IsDrop(s->actor) || !Finite(s->position) ||
                drops_.size() >= kMaxDrops) {
                continue;
            }
            Learn(*s, now_us, removes);
        } else if (const auto* t = std::get_if<proto::DropTake>(&m);
                   t != nullptr && t->id.kind == proto::ObjectKind::placed) {
            // A bush's or a grass tuft's loot taken in another game: ours
            // goes in the placed step of this walk.
            if (t->player_number != self && placed_taken_.size() < kMaxDrops &&
                placed_taken_.insert(t->id.value).second) {
                Note("placed " + Hex(t->id.value) + " taken in another game");
            }
        } else if (const auto* t = std::get_if<proto::DropTake>(&m)) {
            const auto it = drops_.find(t->id);
            if (it == drops_.end()) {
                if (gone_unknown_.size() < kMaxDrops) {
                    gone_unknown_[t->id] = now_us;
                }
            } else if (it->second.state == State::live || it->second.state == State::away) {
                Lose(it->second, nullptr, State::taken, now_us, removes);
            }
        } else if (const auto* a = std::get_if<proto::DropAsk>(&m)) {
            if (a->scene == scene_ && a->player_number != self && tell_at_ == 0) {
                tell_at_ = now_us + kTellAfterUs;
            }
        }
    }
}

void Sync::Tick(const std::string& scene, std::uint8_t self, std::uint64_t now_us,
                const std::vector<Seen>& listed, const std::optional<Vec3>& player,
                const std::map<std::uint64_t, std::uint64_t>& made,
                std::vector<proto::Message>& send, std::vector<Create>& creates,
                std::vector<Remove>& removes) {
    // The server time estimate can step back when the clock offset is
    // measured again; every wait here subtracts times, so keep it monotonic.
    now_us = std::max(now_us, last_now_);
    last_now_ = now_us;
    if (scene != scene_) {
        ForgetScene();
        scene_ = scene;
        tokens_ = kSendsPerSecond;
        tokens_at_ = now_us;
        Queue(proto::DropAsk{0, scene});
    }
    self_ = self;

    // Placed drops (a hash) only share their pickup; the rest are rolls.
    std::vector<Seen> seen;
    std::vector<Seen> placed;
    seen.reserve(listed.size());
    for (const Seen& s : listed) {
        (s.hash != 0 ? placed : seen).push_back(s);
    }

    // Before the messages: a copy the director let go of since the last walk
    // must not look held by it when a take for it is applied now.
    // What the director made.
    for (auto& [id, d] : drops_) {
        if (d.key == 0) {
            continue;
        }
        const auto it = made.find(d.key);
        if (it == made.end() || it->second == 0) {
            if (d.made) {  // let go of, as asked (or its actor went)
                d.key = 0;
                d.made = false;
            }
            continue;
        }
        d.made = true;
        if (d.address == 0) {
            Bind(d, it->second);
        } else if (d.address != it->second) {
            // We kept another actor as this drop meanwhile: the director's
            // one is not listed any more, and it deletes it.
            deleting_.emplace(it->second, std::make_pair(d.name, now_us));
            d.key = 0;
            d.made = false;
        }
    }

    Apply(self, now_us, removes);
    TickPlaced(placed, player, now_us, removes);

    std::map<std::uint64_t, const Seen*> on_list;
    for (const Seen& s : seen) {
        on_list.emplace(s.address, &s);
    }
    if (first_walk_) {
        for (const auto& [address, s] : on_list) {
            old_.insert(address);  // lay there when we came: nobody's roll now
        }
        first_walk_ = false;
    }

    // Our actors: where they are, and the ones that left the list.
    std::vector<proto::ObjectId> left;
    for (auto& [id, d] : drops_) {
        if (d.address == 0) {
            continue;
        }
        if (const auto it = on_list.find(d.address); it != on_list.end()) {
            if (Finite(it->second->position)) {
                d.position = it->second->position;
            }
            d.missed = 0;
            d.seen_us = now_us;
        } else if (++d.missed >= kGoneWalks) {
            left.push_back(id);
        }
    }
    const bool unloaded = !player || left.size() >= kUnloadCount;
    for (const auto& id : left) {
        Drop& d = drops_.at(id);
        const std::uint64_t address = d.address;
        bound_.erase(d.address);
        d.address = 0;
        d.key = 0;
        d.made = false;
        d.done_us = now_us;
        const float away = unloaded ? std::numeric_limits<float>::max() : Distance(*player, d.position);
        if (away < kTakeM || away < near_m_) {
            const auto reason =
                away < kTakeM ? proto::DropTakeReason::picked_up : proto::DropTakeReason::gone;
            d.state = State::taken;
            held_.push_back({proto::DropTake{0, id, reason}, now_us,
                             reason == proto::DropTakeReason::picked_up ? Picked{d.name, d.seen_us} : Picked{}});
            Note(Tag(id) + " " + d.name +
                 (reason == proto::DropTakeReason::picked_up ? " picked up here" : " blinked out here"));
        } else {
            d.state = State::away;
            if (unloaded_.size() < kMaxUnloaded || unloaded_.count(address) != 0) {
                unloaded_[address] = {id, d.name, d.position};
            }
            Note(Tag(id) + " " + d.name + " unloaded here");
        }
    }
    // Several gone within the hold, or Link gone: an unload, not pickups.
    // A placed drop's take is only held when Link stood on it, so only
    // Link gone calls it off (running through a row of a bush's hearts
    // takes three at once).
    const auto rolled = static_cast<std::size_t>(std::count_if(held_.begin(), held_.end(), [](const HeldTake& h) {
        return h.take.id.kind == proto::ObjectKind::made;
    }));
    if (!held_.empty() && (!player || rolled >= kUnloadCount)) {
        std::erase_if(held_, [&](const HeldTake& h) {
            if (h.take.id.kind == proto::ObjectKind::placed) {
                if (player) {
                    return false;
                }
                placed_taken_.erase(h.take.id.value);
                Note("placed " + Hex(h.take.id.value) + " unloaded here, not taken");
                return true;
            }
            if (const auto it = drops_.find(h.take.id); it != drops_.end()) {
                it->second.state = State::away;
                Note(Tag(h.take.id) + " " + it->second.name + " unloaded here, not taken");
            }
            return true;
        });
    }
    std::erase_if(held_, [&](const HeldTake& h) {
        if (now_us - h.since_us < kTakeHoldUs) {
            return false;
        }
        Queue(h.take);
        if (!h.picked.name.empty() && picked_.size() < kMaxDrops) {
            picked_.push_back(h.picked);
        }
        return true;
    });
    std::erase_if(old_, [&](std::uint64_t a) { return on_list.count(a) == 0; });
    std::erase_if(own_, [&](std::uint64_t a) { return on_list.count(a) == 0; });
    // design-drop-owner-roll-0142 phase 2: our non-roller supply rolls waiting for the roller's drop of the same source.
    std::erase_if(waiting_, [&](const Waiting& w) {
        if (on_list.count(w.address) == 0) {
            return true;
        }
        if (now_us - w.since_us < kAdoptWaitUs) {
            return false;
        }
        own_.insert(w.address);  // none of that kind came: our player's own, never told
        ++kept_own_;
        Note("own " + w.name + " kept: our player's own supply roll for " + Tag(w.source));
        return true;
    });
    // A delete that never came true (the director had let go of the copy
    // the moment we left it to it): the remover is asked. The actor stays
    // here so it is never taken for a roll of ours.
    for (auto it = deleting_.begin(); it != deleting_.end();) {
        if (on_list.count(it->first) == 0) {
            it = deleting_.erase(it);
            continue;
        }
        if (now_us - it->second.second > kDeleteWaitUs) {
            removes.push_back({it->first, it->second.first});
            it->second.second = now_us;
        }
        ++it;
    }
    std::erase_if(ghosts_, [&](const Ghost& g) { return now_us - g.since_us > kCreateWaitUs; });

    // Actors that are new on the list.
    for (const Seen& s : seen) {
        if (old_.count(s.address) != 0 || own_.count(s.address) != 0 || bound_.count(s.address) != 0 ||
            deleting_.count(s.address) != 0 || !Finite(s.position) ||
            std::any_of(waiting_.begin(), waiting_.end(), [&](const Waiting& w) { return w.address == s.address; })) {
            continue;
        }
        // A pickup made for our own player alone. One not known by its actor yet is looked at again next walk.
        const auto local = std::find_if(local_pickups_.begin(), local_pickups_.end(), [&](const LocalPickup& p) {
            return p.name == s.name && (p.address != 0 ? p.address == s.address
                                                       : Distance(p.position, s.position) < kLocalPickupM);
        });
        if (local != local_pickups_.end()) {
            if (local->address != 0) {
                own_.insert(s.address);
                Note("own " + s.name + " kept: made for our player alone");
            }
            continue;
        }
        // A drop of ours that was unloaded here and is listed again: the same drop, not a new roll.
        if (const auto u = unloaded_.find(s.address); u != unloaded_.end()) {
            const Unloaded was = u->second;
            if (was.name == s.name && Distance(was.position, s.position) < kMatchM) {
                const auto it = drops_.find(was.id);
                if (it == drops_.end()) {
                    // Forgotten here (and by the others) meanwhile: left alone while listed, never told again;
                    // its entry stays for the next time it comes back.
                    old_.insert(s.address);
                    Note(Tag(was.id) + " " + s.name + " listed again after it was forgotten: left alone");
                    continue;
                }
                unloaded_.erase(u);
                if (it->second.state == State::away) {
                    Drop& d = it->second;
                    d.state = State::live;
                    d.done_us = 0;
                    d.position = s.position;
                    Bind(d, s.address);
                    Note(Tag(was.id) + " " + s.name + " listed again: the same drop, not a new roll");
                } else {
                    Delete(s.address, s.name, now_us, removes);
                    Note(Tag(was.id) + " " + s.name + " listed again but taken or lost meanwhile: deleted");
                }
                continue;
            }
            unloaded_.erase(u);  // another actor at that address now
        }
        // A create that was called off: the director deletes it.
        const auto ghost = std::find_if(ghosts_.begin(), ghosts_.end(), [&](const Ghost& g) {
            return g.name == s.name && Distance(g.position, s.position) < kMatchM;
        });
        if (ghost != ghosts_.end()) {
            deleting_.emplace(s.address, std::make_pair(s.name, now_us));
            ghosts_.erase(ghost);
            continue;
        }
        // A copy the director is making for a drop told to us.
        Drop* fits = nullptr;
        float best = kMatchM;
        for (auto& [id, d] : drops_) {
            if (d.state != State::live || d.address != 0 || d.key == 0 || d.name != s.name) {
                continue;
            }
            if (const float apart = Distance(d.position, s.position); apart < best) {
                fits = &d;
                best = apart;
            }
        }
        if (fits != nullptr) {
            Bind(*fits, s.address);
            fits->position = s.position;
            continue;
        }
        if (self == 0) {
            continue;
        }
        // design-drop-owner-roll-0142: our game's own roll. The create wrap named its maker and verdict (RollSource).
        const std::optional<RollSource> roll = TakeSource(s.name, s.position);
        if (!roll) {
            // fix-regress-lichii-0144: no source from the create wrap: an unshared maker, a maker the frame read did
            // not find (a guess until the dropprobe lines are read), or the drops switch off. The copy's roll was not
            // stopped in the other games either, so this roll is paired by place and time as in v0.14.3: one drop
            // shown everywhere, never one per game.
            Unsourced(s, now_us, removes);
            continue;
        }
        if (!roll->roller) {
            // Phase 2: our supply roll for a thing another game rolls (a common one was stopped at the create). The
            // roller's drop of the same kind for that source, told already or within kAdoptWaitUs, is this actor.
            const auto theirs = std::find_if(drops_.begin(), drops_.end(), [&](const auto& e) {
                const Drop& d = e.second;
                return d.state == State::live && d.address == 0 && d.key == 0 && d.source == roll->source &&
                       d.name == s.name && d.id.maker != self;
            });
            if (theirs != drops_.end()) {
                theirs->second.personal = false;
                Bind(theirs->second, s.address);
                ++adopted_;
                Note("own " + s.name + " kept as " + Tag(theirs->first) + ": the roller's supply drop for " +
                     Tag(roll->source));
            } else if (waiting_.size() < kMaxDrops) {
                waiting_.push_back({s.address, s.name, roll->source, now_us});
            }
            continue;
        }
        // Our game is its roller: announced with its source, never paired by place. The roller's drop for the same
        // source from another game came first (a race, two kills inside one round trip): ours goes, theirs is made.
        const auto theirs = std::find_if(drops_.begin(), drops_.end(), [&](const auto& e) {
            return e.second.state == State::live && e.second.source == roll->source && e.second.id.maker != self &&
                   !e.second.personal;
        });
        if (theirs != drops_.end()) {
            if (theirs->second.address == 0 && theirs->second.key == 0 && theirs->second.name == s.name) {
                Bind(theirs->second, s.address);  // the same kind: ours is shown as theirs
            } else {
                Delete(s.address, s.name, now_us, removes);
                ++refused_;
            }
            Note("own " + s.name + " rolled by " + Tag(roll->source) + ": the roller's drop for it came first");
            continue;
        }
        if (drops_.size() >= kMaxDrops) {
            continue;
        }
        if (counter_ == 0) {
            counter_ = now_us;  // ids stay unique across reconnects
        }
        Drop mine;
        mine.id = {proto::ObjectKind::made, self, ++counter_};
        mine.name = s.name;
        mine.origin = mine.position = s.position;
        mine.time_us = now_us;
        mine.got_us = now_us;
        mine.owned = roll->owned;
        mine.source = roll->source;
        Drop& d = drops_.emplace(mine.id, mine).first->second;
        Bind(d, s.address);
        proto::DropSpawn out;
        out.id = d.id;
        out.scene = scene_;
        out.actor = d.name;
        out.position = d.position;
        out.time_us = d.time_us;
        out.flags = static_cast<std::uint8_t>(proto::drop_spawn::sourced | (d.owned ? proto::drop_spawn::owned : 0));
        out.source = roll->source;
        Queue(std::move(out));
        ++sourced_;
        Note("own " + s.name + " rolled by " + Tag(roll->source) + ": announced as its roller's drop");
    }

    // A player came into the scene: the drops we still show, again.
    if (tell_at_ != 0 && now_us >= tell_at_) {
        tell_at_ = 0;
        for (const std::uint64_t hash : placed_taken_) {
            Queue(proto::DropTake{0, {proto::ObjectKind::placed, 0, hash},
                                  proto::DropTakeReason::picked_up});
        }
        for (const auto& [id, d] : drops_) {
            if (d.state != State::live || d.address == 0) {
                continue;
            }
            proto::DropSpawn out;
            out.id = id;
            out.scene = scene_;
            out.actor = d.name;
            out.position = d.position;
            out.time_us = d.time_us;
            out.flags = static_cast<std::uint8_t>(proto::drop_spawn::again |
                                                  (d.owned ? proto::drop_spawn::owned : 0));
            if (d.source) {  // design-drop-owner-roll-0142
                out.flags = static_cast<std::uint8_t>(out.flags | proto::drop_spawn::sourced);
                out.source = *d.source;
            }
            Queue(std::move(out));
        }
    }

    // Copies for the director.
    for (auto& [id, d] : drops_) {
        if (d.state != State::live || d.personal) {  // another player's supply roll is never made here
            continue;
        }
        if (d.address == 0 && d.key == 0) {
            const auto lying = std::find_if(seen.begin(), seen.end(), [&](const Seen& s) {
                return old_.count(s.address) != 0 && bound_.count(s.address) == 0 &&
                       deleting_.count(s.address) == 0 && s.name == d.name &&
                       Distance(s.position, d.position) < kMatchM;
            });
            if (lying != seen.end()) {
                Bind(d, lying->address);
                d.position = lying->position;
                old_.erase(lying->address);
                Note(Tag(id) + " " + d.name + " already lying here: kept as it");
                continue;
            }
            // Row 583: not asked while our Link is not in the world (a load): asked once it is.
            // fix-drops-own-number-rejoin-0153: one with our own number too: we made it, left and came back, and
            // another game still shows it (Learn). One of ours never told so has its actor from the start.
            if (now_us < d.got_us + d.wait_us || !player) {
                continue;
            }
            d.key = next_key_++;
        }
        if (d.key == 0) {
            continue;
        }
        // design-copy-giveup-retry-0141 phase 2: the director owns the create (it waits on a loading request and
        // asks again after a failed one); away here only once it gave the copy up.
        if (d.address == 0 && given_up_.contains(d.key)) {
            ghosts_.push_back({d.name, d.position, now_us});
            d.key = 0;
            d.state = State::away;
            d.done_us = now_us;
            Note(Tag(id) + " " + d.name + " could not be made here: the director gave its create up (its create "
                 "lines say why)");
            continue;
        }
        creates.push_back({d.key, d.name, d.position, d.address != 0 && d.made});
    }

    // Old news.
    std::erase_if(drops_, [&](const auto& e) {
        return e.second.state != State::live && now_us - e.second.done_us > kKeepUs;
    });
    std::erase_if(gone_unknown_, [&](const auto& e) { return now_us - e.second > kKeepUs; });

    // At most kSendsPerSecond messages a second, so a field of cut grass
    // cannot use up the server's limit for this player.
    tokens_ = std::min<double>(kSendsPerSecond,
                               tokens_ + double(now_us - tokens_at_) / 1e6 * kSendsPerSecond);
    tokens_at_ = now_us;
    while (!outbox_.empty() && tokens_ >= 1.0) {
        send.push_back(std::move(outbox_.front()));
        outbox_.pop_front();
        tokens_ -= 1.0;
    }
}

// ---------------------------------------------------------------- Remover

void Remover::Want(std::uint64_t main_base, std::vector<Remove> removes) {
    std::lock_guard lock(mutex_);
    base_ = main_base;
    removes_ = std::move(removes);
}

std::size_t Remover::TakeCount() {
    std::lock_guard lock(mutex_);
    return std::exchange(count_, 0);
}

bool Remover::Alive(CoopPuppet::Guest& guest, const Remove& r) const {
    std::uint32_t state = 0;
    std::uint64_t owner = 0, text = 0;
    std::array<char, 65> name{};
    if (r.address == 0 || r.name.empty() || r.name.size() >= name.size() ||
        !guest.Read(r.address + CoopPuppet::addr::kActorState, &state, 4) || state != kStateAlive ||
        !guest.Read(r.address + kActorNode + kNodeOwner, &owner, 8) || owner != r.address ||
        !guest.Read(r.address + kActorName, &text, 8) || text == 0 ||
        !guest.Read(text, name.data(), r.name.size() + 1)) {
        return false;
    }
    return name[r.name.size()] == '\0' && r.name == name.data();
}

std::optional<CoopPuppet::Call> Remover::Step(CoopPuppet::Guest& guest, bool after_call,
                                              std::uint64_t /*result*/, std::uint64_t /*now_ms*/) {
    if (!after_call) {
        {
            std::lock_guard lock(mutex_);
            work_ = removes_;
            work_base_ = base_;
        }
        next_ = 0;
        calls_ = 0;
        std::erase_if(asked_, [&](std::uint64_t a) {
            return std::none_of(work_.begin(), work_.end(),
                                [&](const Remove& r) { return r.address == a; });
        });
    }
    if (work_base_ == 0) {
        return std::nullopt;
    }
    while (next_ < work_.size() && calls_ < kMaxCallsPerFrame) {
        const Remove& r = work_[next_++];
        if (asked_.count(r.address) != 0 || !Alive(guest, r)) {
            continue;  // not alive yet: looked at again next frame
        }
        asked_.insert(r.address);
        ++calls_;
        {
            std::lock_guard lock(mutex_);
            ++count_;
        }
        CoopPuppet::Call c;
        c.function = work_base_ + CoopPuppet::addr::kRequestDelete;
        c.x[0] = r.address;
        c.x[1] = 0;
        return c;
    }
    return std::nullopt;
}

} // namespace CoopDrops

#ifdef LICHII_COOP  // the hook, built into the emulator

#include <cstdlib>
#include <unordered_map>

#include "common/logging.h"
#include "core/arm/debug.h"
#include "core/core.h"
#include "core/hle/kernel/k_process.h"
#include "core/loader/loader.h"
#include "core/memory.h"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop_every.h"
#include "coop_objects.h"
#include "coop_spawn.h"
#include "coop_core_switches.h"
#include "coop_svc.h"

namespace CoopDrops {
namespace {

constexpr u64 kOcarinaProgramId = 0x0400486024DEC000ULL;
constexpr std::array<u8, 8> kGameBuildId{0xe0, 0xf3, 0xcc, 0xfa, 0xf5, 0x00, 0x65, 0xae};
// The live actor list, as coop_objects.cpp walks it (docs/objects.md).
constexpr u64 kManagerLists = 0x118;
constexpr u64 kListHead = 0x670;
constexpr u64 kListCount = 0x10;
constexpr u64 kActorPlacement = 0x3d8;
constexpr u64 kPlacementHash = 0x88;
constexpr std::size_t kMaxWalk = 8192;
constexpr u64 kDropKey = u64{1} << 62;  // the director's keys for drops
constexpr int kCallerOrder = CoopCallerOrders::kDrops;        // after the mover (30)

std::string Env(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return {};
    }
    std::string out(value);
    std::free(value);
    return out;
#else
    const char* v = std::getenv(name);
    return v != nullptr ? std::string(v) : std::string();
#endif
}

bool EnvOn(const char* name) {
    const std::string v = Env(name);
    return !v.empty() && v != "0";
}

// On unless LICHII_COOP_DROPS=0; needs the cave (coop_svc.cpp patches it for
// these switches) to create and delete.
bool On() {
    static const bool on = Env("LICHII_COOP_DROPS") != "0" &&
                           (CoopCoreSwitches::Puppets() || EnvOn("LICHII_COOP_DEBUG_PUPPET") ||
                            CoopCoreSwitches::Spawn());
    return on;
}

std::mutex& LocalPickupsMutex() {
    static std::mutex mutex;
    return mutex;
}
std::vector<LocalPickup>& LocalPickupsHeld() {
    static std::vector<LocalPickup> held;
    return held;
}
std::vector<LocalPickup> LocalPickups() {
    std::lock_guard lock(LocalPickupsMutex());
    return LocalPickupsHeld();
}

Remover& TheRemover() {
    static Remover remover;
    return remover;
}

class Glue {
public:
    Glue() {
        if (const std::string near = Env("LICHII_COOP_DROPS_NEAR"); !near.empty()) {
            sync_.SetNear(std::strtof(near.c_str(), nullptr));
        }
        placed_ = EnvOn("LICHII_COOP_DROPS_PLACED");
    }

    void Frame(Core::System& system, coop::host::Session* session,
               const std::optional<std::string>& scene, u64 now_us) {
        if (session == nullptr || !scene || scene->empty() || now_us == 0 || !Ready(system)) {
            if (active_) {
                sync_.Reset();
                picked_.clear();
                CoopSpawn::TheDirector().SetDrops(0, {});
                TheRemover().Want(0, {});
                active_ = false;
            }
            return;
        }
        if (!scan_.Due(CoopEvery::NowUs())) {
            return;
        }
        auto& memory = system.ApplicationMemory();
        std::vector<Seen> seen;
        std::optional<Vec3> player;
        if (!Walk(memory, seen, player)) {
            return;  // the list changed under us
        }
        // Before the first clock offset the server time is our own clock:
        // times told to the others would not match theirs.
        const auto [self, timed] = session->with_client([](coop::net::Client& c) {
            return std::make_pair(c.player_number(), c.clock_offset_us().has_value());
        });
        if (self == 0 || !timed) {
            return;
        }
        if (!active_) {
            LOG_INFO(Core, "coop: drops: on");
        }
        active_ = true;
        std::map<std::uint64_t, std::uint64_t> made;
        for (const auto& [key, actor] : CoopSpawn::TheDirector().Live()) {
            if ((key & kDropKey) != 0) {
                made[key & ~kDropKey] = actor;
            }
        }
        {
            std::set<std::uint64_t> given_up;  // design-copy-giveup-retry-0141 phase 2
            for (const auto& [key, making] : CoopSpawn::TheDirector().CreateStates()) {
                if ((key & kDropKey) != 0 && making == CoopSpawn::Director::Making::given_up) {
                    given_up.insert(key & ~kDropKey);
                }
            }
            sync_.SetGivenUp(std::move(given_up));
        }
        std::vector<coop::protocol::Message> send;
        std::vector<Create> creates;
        std::vector<Remove> removes;
        sync_.SetLocalPickups(LocalPickups());
        sync_.AddRolls(TheMakers().TakeRolls(SteadyMs()));  // design-drop-owner-roll-0142 P1: our rolls' sources
        sync_.Tick(*scene, self, now_us, seen, player, made, send, creates, removes);
        if (sync_.Sourced() != sourced_logged_) {
            sourced_logged_ = sync_.Sourced();
            LOG_INFO(Core, "coop: drops: {} own common rolls announced as their roller's (design-drop-owner-roll P1)",
                     sourced_logged_);
        }
        for (auto& p : sync_.TakePicked()) {  // design-shared-pickups-0143 P2 (CoopDrops::TakePicked)
            if (picked_.size() < Sync::kMaxDrops) picked_.push_back(std::move(p));
        }

        std::vector<CoopSpawn::Copy> copies;
        for (const Create& c : creates) {
            CoopSpawn::Copy copy;
            copy.key = c.key | kDropKey;
            copy.actor = c.name;
            copy.position = c.position;
            copy.act = c.release ? CoopSpawn::Act::release : CoopSpawn::Act::show;
            copy.place = false;  // it falls and lies by itself
            copies.push_back(std::move(copy));
        }
        CoopSpawn::TheDirector().SetDrops(main_, std::move(copies));

        // A delete is asked until the actor has left the list (or 3 s).
        for (const Remove& r : removes) {
            removing_.push_back(r);
        }
        std::erase_if(removing_, [&](const Remove& r) { return !listed_.contains(r.address); });
        if (removing_.size() > 256) {
            removing_.erase(removing_.begin(), removing_.end() - 256);
        }
        TheRemover().Want(main_, removing_);

        for (const auto& note : sync_.TakeNotes()) {
            LOG_INFO(Core, "coop: drops: {}", note);
        }
        if (!send.empty()) {
            session->with_client([&](coop::net::Client& c) {
                for (const auto& m : send) {
                    const bool sent = c.send(m);
                    if (const auto* s = std::get_if<coop::protocol::DropSpawn>(&m)) {
                        LOG_INFO(Core, "coop: drops: sent {} #{:#x} at {:.2f} {:.2f} {:.2f} flags {}{}",
                                 s->actor, s->id.value, s->position[0], s->position[1],
                                 s->position[2], s->flags, sent ? "" : " (not sent)");
                    } else if (const auto* t = std::get_if<coop::protocol::DropTake>(&m)) {
                        LOG_INFO(Core, "coop: drops: sent take P{}#{:#x} reason {}{}", t->id.maker,
                                 t->id.value, static_cast<int>(t->reason),
                                 sent ? "" : " (not sent)");
                    } else if (std::holds_alternative<coop::protocol::DropAsk>(m)) {
                        LOG_INFO(Core, "coop: drops: asked for the drops of {}{}", *scene,
                                 sent ? "" : " (not sent)");
                    }
                }
            });
        }
        const std::size_t deleted = TheRemover().TakeCount();
        if (sync_.Live() != live_logged_ || sync_.Refused() != refused_logged_ ||
            sync_.Adopted() != adopted_logged_ || deleted != 0) {
            live_logged_ = sync_.Live();
            refused_logged_ = sync_.Refused();
            adopted_logged_ = sync_.Adopted();
            LOG_INFO(Core, "coop: drops: {} lying, {} own rolls deleted, {} kept as another's, {} deletes asked now",
                     live_logged_, refused_logged_, adopted_logged_, deleted);
        }
    }

    void Receive(const coop::protocol::Message& m) {
        if (const auto* s = std::get_if<coop::protocol::DropSpawn>(&m)) {
            LOG_INFO(Core, "coop: drops: got {} P{}#{:#x} from P{} in {} flags {}", s->actor,
                     s->id.maker, s->id.value, s->player_number, s->scene, s->flags);
        } else if (const auto* t = std::get_if<coop::protocol::DropTake>(&m)) {
            LOG_INFO(Core, "coop: drops: got take P{}#{:#x} from P{} reason {}", t->id.maker,
                     t->id.value, t->player_number, static_cast<int>(t->reason));
        }
        sync_.Receive(m);
    }

    std::vector<Sync::Picked> TakePicked() { return std::exchange(picked_, {}); }

private:
    bool Ready(Core::System& system) {
        auto* process = system.ApplicationProcess();
        if (process == nullptr || system.GetApplicationProcessProgramID() != kOcarinaProgramId) {
            return false;
        }
        const auto& build = system.GetApplicationProcessBuildID();
        if (std::memcmp(build.data(), kGameBuildId.data(), kGameBuildId.size()) != 0) {
            return false;
        }
        if (process != process_) {
            process_ = process;
            main_ = FindMain(system, process);
            known_.clear();
            listed_.clear();
            removing_.clear();
            sync_.Reset();
        }
        return main_ != 0;
    }

    static u64 FindMain(Core::System& system, Kernel::KProcess* process) {
        Loader::AppLoader::Modules modules;
        if (system.GetAppLoader().ReadNSOModules(modules) != Loader::ResultStatus::Success ||
            modules.empty()) {
            modules = Core::FindModules(process);
        }
        for (const auto& [address, name] : modules) {
            if (name == "main" || name.starts_with("main.")) {
                return address;
            }
        }
        return GetInteger(Core::FindMainModuleEntrypoint(process));
    }

    template <typename T>
    static std::optional<T> Get(Core::Memory::Memory& memory, u64 address) {
        if (address < 0x1000 || !memory.IsValidVirtualAddressRange(address, sizeof(T))) {
            return std::nullopt;
        }
        T value{};
        memory.ReadBlockUnsafe(address, &value, sizeof(T));
        return value;
    }

    static std::string Name(Core::Memory::Memory& memory, u64 actor) {
        const auto p = Get<u64>(memory, actor + kActorName);
        std::array<char, 64> buf{};
        if (!p || !memory.IsValidVirtualAddressRange(*p, buf.size())) {
            return "?";
        }
        memory.ReadBlockUnsafe(*p, buf.data(), buf.size() - 1);
        return std::string(buf.data(), strnlen(buf.data(), buf.size()));
    }

    static Vec3 Place(Core::Memory::Memory& memory, u64 actor) {
        Vec3 at{};
        for (std::size_t i = 0; i < 3; ++i) {
            at[i] = Get<float>(memory, actor + CoopPuppet::addr::kActorPosition + 4 * i)
                        .value_or(std::numeric_limits<float>::quiet_NaN());
        }
        return at;
    }

    enum class What : u8 { other, drop, player };
    struct Entry {
        What what = What::other;
        std::string name;
        u64 hash = 0;  // a placed drop's (bush and grass loot)
    };

    // The drop actors on the list and our Link. False when the list changed under us.
    bool Walk(Core::Memory::Memory& memory, std::vector<Seen>& out, std::optional<Vec3>& player) {
        const auto manager = Get<u64>(memory, main_ + CoopPuppet::addr::kActorManagerPtr);
        const auto lists =
            manager && *manager != 0 ? Get<u64>(memory, *manager + kManagerLists) : std::nullopt;
        if (!lists || *lists == 0) {
            return false;
        }
        const u64 head = *lists + kListHead;
        const auto count = Get<u32>(memory, head + kListCount);
        if (!count) {
            return false;
        }
        std::unordered_map<u64, Entry> known;
        std::size_t walked = 0;
        auto node = Get<u64>(memory, head);
        while (node && *node != 0 && *node != head && walked < kMaxWalk) {
            ++walked;
            const auto owner = Get<u64>(memory, *node + kNodeOwner);
            if (owner && *owner + kActorNode == *node) {
                const u64 a = *owner;
                Entry entry;
                bool cached = false;
                if (const auto it = known_.find(a); it != known_.end()) {
                    entry = it->second;
                    cached = entry.what != What::drop || Name(memory, a) == entry.name;
                }
                if (!cached) {
                    entry = {};
                    std::string name = Name(memory, a);
                    if (name == "Player_Child" || name == "Player_Adult") {
                        entry.what = What::player;
                    } else if (IsDrop(name)) {
                        const auto placement = Get<u64>(memory, a + kActorPlacement);
                        const u64 hash = placement && *placement != 0
                                             ? Get<u64>(memory, *placement + kPlacementHash).value_or(0)
                                             : 0;
                        const bool has_hash = hash != 0 && hash != ~u64{0} && !placed_;
                        if (has_hash && !SharesPlacedPickup(name)) {
                            // A placed silver rupee: the dungeon key path's.
                            if (!first_) {
                                LOG_INFO(Core, "coop: drops: {} {:#x} is placed (hash {:#x}): not shared",
                                         name, a, hash);
                            }
                        } else {
                            entry.what = What::drop;
                            if (has_hash) {
                                // Bush and grass loot (#102): every game has
                                // its own with this hash; only pickups are shared.
                                entry.hash = hash;
                                if (!first_ && placed_logged_ < 256) {
                                    ++placed_logged_;
                                    const Vec3 at = Place(memory, a);
                                    LOG_INFO(Core,
                                             "coop: drops: {} {:#x} is placed (hash {:#x}) at {:.1f} "
                                             "{:.1f} {:.1f}: pickup shared",
                                             name, a, hash, at[0], at[1], at[2]);
                                }
                            }
                            entry.name = std::move(name);
                        }
                    }
                }
                if (entry.what == What::drop) {
                    out.push_back({a, entry.name, Place(memory, a), entry.hash});
                } else if (entry.what == What::player) {
                    player = Place(memory, a);
                }
                known.emplace(a, std::move(entry));
            }
            node = Get<u64>(memory, *node);
        }
        if (!node || walked != *count) {
            out.clear();
            player.reset();
            return false;
        }
        known_ = std::move(known);
        first_ = false;
        listed_.clear();
        for (const auto& [a, entry] : known_) {
            listed_.insert(a);
        }
        return true;
    }

    Sync sync_;
    std::vector<Sync::Picked> picked_;  // TakePicked
    bool active_ = false;
    bool placed_ = false;
    bool first_ = true;
    CoopEvery::Every scan_{CoopEvery::kTwoFramesUs};
    Kernel::KProcess* process_ = nullptr;
    u64 main_ = 0;
    std::unordered_map<u64, Entry> known_;
    std::size_t placed_logged_ = 0;
    std::set<u64> listed_;
    std::vector<Remove> removing_;
    std::size_t live_logged_ = 0;
    std::size_t refused_logged_ = 0;
    std::size_t adopted_logged_ = 0;
    std::size_t sourced_logged_ = 0;
};

Glue& TheGlue() {
    static Glue glue;
    return glue;
}

} // namespace

void Frame(Core::System& system, coop::host::Session* session,
           const std::optional<std::string>& scene, std::uint64_t server_now_us) {
    if (!On()) {
        return;
    }
    static const bool registered = [] {
        CoopSpawn::UseDirector();
        CoopSvc::AddCaller(kCallerOrder, [](CoopPuppet::Guest& guest, bool after_call,
                                            std::uint64_t result, std::uint64_t now_ms) {
            return TheRemover().Step(guest, after_call, result, now_ms);
        });
        return true;
    }();
    (void)registered;
    TheGlue().Frame(system, session, scene, server_now_us);
}

void SetLocalPickups(std::vector<LocalPickup> pickups) {
    std::lock_guard lock(LocalPickupsMutex());
    LocalPickupsHeld() = std::move(pickups);
}

std::vector<Sync::Picked> TakePicked() {
    return On() ? TheGlue().TakePicked() : std::vector<Sync::Picked>{};
}

void OnEvent(const coop::net::Event& event) {
    if (On() && event.kind == coop::net::EventKind::message) {
        TheGlue().Receive(event.message);
    }
}

} // namespace CoopDrops

#endif  // LICHII_COOP
