// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_pickup_share.h"

#include <algorithm>
#include <atomic>

#include "coop_hv_mode.h"
#include "coop_race_mode.h"
#include "coop/protocol/os_random.hpp"

namespace CoopPickupShare {
namespace {
namespace proto = coop::protocol;
using coop::protocol::FlagEntry;
using coop::protocol::FlagKey;
using coop::protocol::FlagKind;

std::atomic<bool> g_choice{false};
std::atomic<bool> g_in_force{false};
std::atomic<bool> g_told{false};

constexpr std::string_view kShared = "shared";
constexpr std::string_view kOwn = "own";

// The generated table (tools/puppet_pack/pickup_share_table.py, from the romfs): actor name, kind, amount.
struct Row {
    std::string_view actor;
    Kind kind;
    std::uint16_t amount;
};
constexpr Row kTable[] = {
#include "coop_pickup_share_table.inc"
};

}  // namespace

// --- The rule ---

void SetChoice(bool shared) { g_choice.store(shared); }
bool Choice() { return g_choice.load(); }

void OnWelcomed(bool hosting) {
    g_told.store(false);
    g_in_force.store(false);  // (an older host sends nothing: own)
    if (hosting) OnHosting();
}

void OnHosting() {
    // A host after a migration keeps the setting its old host told it.
    if (!g_told.exchange(true)) g_in_force.store(g_choice.load());
}

void OnHostSettings(const std::vector<proto::ModSetting>& settings) {
    if (const auto shared = Of(settings)) {
        g_in_force.store(*shared);
        g_told.store(true);
    }
}

bool Setting() { return g_in_force.load(std::memory_order_relaxed); }

bool InForce() { return Setting() && !CoopRaceMode::InForce() && !CoopHvMode::InForce().on; }

proto::ModSetting AsSetting() {
    return proto::ModSetting{std::string(kModId), std::string(kKey), std::string(Setting() ? kShared : kOwn)};
}

std::optional<bool> Of(const std::vector<proto::ModSetting>& settings) {
    for (const auto& s : settings) {
        if (s.mod_id == kModId && s.key == kKey) return s.value == kShared;
    }
    return std::nullopt;
}

std::string ModeLine() {
    if (!Setting()) return "coop: pickups: Not shared (host)";
    if (CoopRaceMode::InForce()) return "coop: pickups: Not shared (race mode)";
    if (CoopHvMode::InForce().on) return "coop: pickups: Not shared (Heroes vs Villains)";
    return "coop: pickups: Shared (host)";
}

// --- What a pickup is ---

std::string_view Name(Kind kind) {
    switch (kind) {
    case Kind::rupee: return "rupee";
    case Kind::life: return "life";
    case Kind::magic: return "magic";
    case Kind::arrow: return "arrow";
    case Kind::seed: return "seed";
    case Kind::stick: return "stick";
    case Kind::nut: return "nut";
    case Kind::bomb: return "bomb";
    case Kind::bombchu: return "bombchu";
    }
    return "?";
}

std::optional<Kind> KindOf(std::uint8_t wire) {
    static_assert(kKinds == proto::kPickupShareKinds);
    if (wire >= kKinds) return std::nullopt;
    return static_cast<Kind>(wire);
}

std::optional<Pickup> Lookup(std::string_view actor) {
    for (const Row& r : kTable) {
        if (r.actor == actor) return Pickup{r.kind, r.amount};
    }
    return std::nullopt;
}

const KindFlags& FlagsOf(Kind kind) {
    // The per-player counts (coop/host/src/game_items.cpp rows, all R::per_player) and their caps: the Int struct
    // 0xf80f8077's members (docs/items.md "Ammo capacity"; save_transfer.cpp own_limits, the same pairs), MaxLife and
    // MPMax. Bombchu: its pack's PouchContentParam (Item_Bombchu, in Pack/Actor/Obj_Bombchu.pack.zs) has
    // MaxNumGameData "Bomb", so its cap is the bomb bag's; and only for a player who has had them (docs/items.md:52).
    using coop::host::flag_hash;
    static const std::array<KindFlags, kKinds> flags{{
        {flag_hash("PlayerStatus.CurrentRupee"), 0xe0010a50, 0},             // .Rupee (the wallet)
        {flag_hash("PlayerStatus.Life"), flag_hash("PlayerStatus.MaxLife"), 0},  // quarter hearts
        {flag_hash("PlayerStatus.MP"), flag_hash("PlayerStatus.MPMax"), 0},
        {flag_hash("PouchData.Item_Arrow_Normal.StockNum"), 0x418db791, 0},  // .Arrow (the quiver)
        {flag_hash("PouchData.Item_DekuSeed.StockNum"), 0xae8cc742, 0},      // .DekuSeed (the bullet bag)
        {flag_hash("PouchData.Item_DekuStick.StockNum"), 0x457616b0, 0},     // .DekuStick
        {flag_hash("PouchData.Item_DekuNut.StockNum"), 0x735b00f7, 0},       // .DekuNut
        {flag_hash("PouchData.Item_Bomb.StockNum"), 0xe753508b, 0},          // .Bomb (the bomb bag)
        {flag_hash("PouchData.Item_Bombchu.StockNum"), 0xe753508b, flag_hash("IsGet.Item_Bombchu")},
    }};
    return flags[Index(kind)];
}

namespace {

std::optional<std::int32_t> ReadInt(coop::host::FlagStore& store, std::uint32_t hash) {
    const auto e = store.read(FlagKey(hash, 0));
    if (!e || e->kind != FlagKind::int32) return std::nullopt;
    return static_cast<std::int32_t>(e->value);
}

}  // namespace

Counts Read(coop::host::FlagStore& store) {
    Counts out{};
    for (std::size_t i = 0; i < kKinds; ++i) {
        const KindFlags& f = FlagsOf(static_cast<Kind>(i));
        const auto value = ReadInt(store, f.value);
        const auto cap = ReadInt(store, f.cap);
        if (!value || !cap) continue;
        Count c{*value, std::max(*cap, 0)};
        if (f.needs != 0) {
            const auto got = store.read(FlagKey(f.needs, 0));
            if (!got || got->value == 0) c.cap = 0;  // never had any: no room (IsGet untouched)
        }
        out[i] = c;
    }
    return out;
}

// --- The taker ---

void Confirm::Sample(std::uint64_t now_us, const Counts& counts) {
    samples_.push_back({now_us, counts});
    while (samples_.size() > 1 && samples_.front().at_us + kKeepUs < now_us) samples_.pop_front();
}

std::optional<std::int32_t> Confirm::GainSince(Kind kind, std::uint64_t since_us) const {
    if (samples_.empty()) return std::nullopt;
    const auto& now = samples_.back().counts[Index(kind)];
    if (!now) return std::nullopt;
    const Sample_* base = &samples_.front();
    for (const Sample_& s : samples_) {
        if (s.at_us > since_us) break;
        base = &s;
    }
    const auto& then = base->counts[Index(kind)];
    if (!then) return std::nullopt;
    return now->value - then->value;
}

std::optional<std::uint64_t> Confirm::SampleUs(std::uint64_t since_us) const {
    if (samples_.empty()) return std::nullopt;
    std::uint64_t at = samples_.front().at_us;
    for (const Sample_& s : samples_) {
        if (s.at_us > since_us) break;
        at = s.at_us;
    }
    return at;
}

std::optional<Counts> Confirm::At(std::uint64_t since_us) const {
    if (samples_.empty()) return std::nullopt;
    const Sample_* base = &samples_.front();
    for (const Sample_& s : samples_) {
        if (s.at_us > since_us) break;
        base = &s;
    }
    return base->counts;
}

bool Confirm::AtCap(Kind kind) const {
    if (samples_.empty()) return false;
    const auto& now = samples_.back().counts[Index(kind)];
    return now && now->cap > 0 && now->value >= now->cap;
}

bool Confirm::Confirmed(Kind kind, std::uint64_t since_us) const {
    const auto gain = GainSince(kind, since_us);
    return (gain && *gain > 0) || AtCap(kind);
}

void Outbox::Reset(std::uint32_t epoch) {
    epoch_ = epoch;
    seq_ = 0;
    slots_ = {};
}

void Outbox::Add(Kind kind, std::uint16_t amount, std::int32_t gave) {
    Slot& s = slots_[Index(kind)];
    s.amount += amount;
    s.gave += std::max(gave, 0);
}

std::vector<Outbox::Sent> Outbox::Due(std::uint64_t now_us) {
    std::vector<Sent> out;
    for (std::size_t i = 0; i < kKinds; ++i) {
        Slot& s = slots_[i];
        if (s.amount == 0 || (s.last_us && now_us < *s.last_us + kGapUs)) continue;
        const auto amount = static_cast<std::uint16_t>(std::min<std::uint32_t>(s.amount, proto::kMaxPickupShareAmount));
        Sent sent;
        sent.message = proto::PickupShare{proto::kPlayerSelf, epoch_, seq_++, static_cast<std::uint8_t>(i), amount};
        sent.gave = s.gave;
        s.amount -= amount;  // (more than one message's worth: the rest goes next time)
        s.gave = 0;
        s.last_us = now_us;
        out.push_back(sent);
    }
    return out;
}

std::string SentLine(const Outbox::Sent& sent) {
    const auto kind = KindOf(sent.message.kind);
    return "coop: pickup share: sent " + std::string(kind ? Name(*kind) : "?") + " x" +
           std::to_string(sent.message.amount) + " seq " + std::to_string(sent.message.seq) + " (table " +
           std::to_string(sent.message.amount) + ", game gave " + std::to_string(sent.gave) + ")";
}

std::uint32_t NewEpoch() {
    std::uint32_t e = 0;
    while (e == 0) e = coop::protocol::os_random_u32();
    return e;
}

// --- The others ---

bool Inbox::Receive(const proto::PickupShare& m, std::uint8_t our_number, bool in_force, std::uint64_t now_us) {
    if (!in_force) return false;
    const auto kind = KindOf(m.kind);
    if (!kind || m.amount == 0 || m.amount > proto::kMaxPickupShareAmount || m.epoch == 0) return false;
    if (m.player_number == proto::kPlayerSelf || m.player_number == our_number) return false;
    std::lock_guard lock(mutex_);
    auto [it, fresh] = seen_.try_emplace(m.player_number);
    Seen& seen = it->second;
    if (fresh || seen.epoch != m.epoch) {
        seen = Seen{m.epoch, m.seq};  // a new connection of the sender: its seq starts again
    } else if (m.seq <= seen.seq) {
        return false;  // a resend of one already taken: one pickup, one gain
    } else {
        seen.seq = m.seq;
    }
    held_.push_back({m.player_number, *kind, m.amount, now_us});
    return true;
}

std::vector<Given> Inbox::Apply(coop::host::FlagStore& store, const Own& own, std::uint64_t now_us) {
    std::vector<Held> work;
    {
        std::lock_guard lock(mutex_);
        work.swap(held_);
    }
    std::vector<Given> out;
    std::vector<Held> keep;
    // Dead (no life left, whatever DBNO says): as downed, no life or magic (a heart never revives).
    const auto life_now = ReadInt(store, FlagsOf(Kind::life).value);
    const bool up = own.up && !(life_now && *life_now <= 0);
    for (const Held& h : work) {
        Given g;
        g.from = h.from;
        g.kind = h.kind;
        g.amount = h.amount;
        if (!own.link) {
            // Loading, the title, a save load: a write now could be undone by the load. Held, at most 30 s.
            if (now_us - h.at_us >= kNoLinkUs) {
                g.capped = 0;
                g.dropped = "no Link for 30 s";
                out.push_back(g);
            } else {
                keep.push_back(h);
            }
            continue;
        }
        const bool body = h.kind == Kind::life || h.kind == Kind::magic;
        if (body && !up) {
            g.dropped = "we are down";  // no revive: DBNO untouched
            out.push_back(g);
            continue;
        }
        if (h.kind == Kind::life && own.formed) {
            g.dropped = "we are in a form";  // the form's HP is the enemy's own
            out.push_back(g);
            continue;
        }
        const KindFlags& f = FlagsOf(h.kind);
        const auto value = ReadInt(store, f.value);
        auto cap = ReadInt(store, f.cap);
        if (cap && f.needs != 0) {
            const auto got = store.read(FlagKey(f.needs, 0));
            if (!got || got->value == 0) cap = 0;
        }
        if (!value || !cap) {
            g.dropped = "no such count in this game";
            out.push_back(g);
            continue;
        }
        const std::int32_t room = std::max(*cap - *value, 0);
        g.given = std::min<std::int32_t>(h.amount, room);
        g.capped = h.amount - g.given;
        if (g.given > 0 &&
            !store.write(FlagEntry(FlagKey(f.value, 0), FlagKind::int32, static_cast<std::uint32_t>(*value + g.given)))) {
            // No Link to write Life into (LinkBackedFlags): try again next frame, within the 30 s.
            if (now_us - h.at_us >= kNoLinkUs) {
                g.given = 0;
                g.capped = 0;
                g.dropped = "no Link for 30 s";
                out.push_back(g);
            } else {
                keep.push_back(h);
            }
            continue;
        }
        out.push_back(g);
    }
    if (!keep.empty()) {
        std::lock_guard lock(mutex_);
        held_.insert(held_.begin(), keep.begin(), keep.end());
    }
    return out;
}

void Inbox::Reset() {
    std::lock_guard lock(mutex_);
    held_.clear();
    seen_.clear();
}

std::size_t Inbox::held() const {
    std::lock_guard lock(mutex_);
    return held_.size();
}

void GivenLog::Add(const Given& g) {
    if (!g.dropped.empty()) return;  // (DroppedLine, at once)
    Sum& s = sums_[{g.kind, g.from}];
    s.amount += g.amount;
    s.given += g.given;
    s.capped += g.capped;
}

std::vector<std::string> GivenLog::Due(std::uint64_t now_us) {
    std::vector<std::string> out;
    for (auto& [key, s] : sums_) {
        if (s.amount == 0 || (s.logged && now_us < s.last_us + kEveryUs)) continue;
        out.push_back("coop: pickup share: " + std::string(Name(key.first)) + " x" + std::to_string(s.amount) +
                      " from player " + std::to_string(key.second) + ": given " + std::to_string(s.given) +
                      ", capped " + std::to_string(s.capped));
        s.amount = s.given = s.capped = 0;
        s.last_us = now_us;
        s.logged = true;
    }
    return out;
}

void Share::Reset() {
    inbox_.Reset();
    reset_.store(true);
}

bool Share::Receive(const proto::PickupShare& m, std::uint8_t our_number, bool in_force, std::uint64_t now_us) {
    return inbox_.Receive(m, our_number, in_force, now_us);
}

void Share::Off() {
    if (inbox_.held() != 0) inbox_.Reset();
    chest_.reset();
    chest_asked_.reset();
    not_chest_.clear();
}

void Share::ChestOpened(std::uint64_t now_us) { chest_asked_ = now_us; }

void Share::ChestFrame(const Own& own, std::uint64_t now_us, Out& out) {
    if (chest_asked_) {
        const std::uint64_t asked = std::min(*chest_asked_, now_us);
        chest_asked_.reset();
        if (!chest_) {
            const std::uint64_t before = asked > kChestBeforeUs ? asked - kChestBeforeUs : 0;
            const auto base = confirm_.At(before);
            const auto base_us = confirm_.SampleUs(before);
            if (base && base_us) {
                chest_ = ChestWindow{asked, false, *base, *base_us};
            }
        }
    }
    if (!chest_) return;
    if (!own.link) {
        chest_.reset();  // a load: its counts are no chest's
        return;
    }
    ChestWindow& w = *chest_;
    w.event_seen = w.event_seen || own.event;
    const std::uint64_t age = now_us - w.since_us;
    if (!w.event_seen) {
        if (age < kChestNoEventUs) return;
        out.log.push_back("coop: pickup share: a chest opened here with no get scene of ours: not our opening, "
                          "nothing sent");
        chest_.reset();
        return;
    }
    if (own.event && age < kChestUs) return;
    // Its get scene ended (or 5 s): what it gave us.
    const auto now = confirm_.At(now_us);
    const auto now_sample_us = confirm_.SampleUs(now_us);
    std::array<std::int32_t, kKinds> not_chest{};  // in the base sample's to the end sample's counts
    for (const NotChest_& g : not_chest_) {
        if (now_sample_us && g.at_us >= w.base_us && g.at_us < *now_sample_us) not_chest[g.kind] += g.amount;
    }
    for (std::size_t i = 0; now && i < kKinds; ++i) {
        const auto kind = static_cast<Kind>(i);
        if (kind == Kind::life || kind == Kind::magic) continue;  // (counts only, design N4)
        const auto& was = w.base[i];
        const auto& is = (*now)[i];
        if (!was || !is || was->cap <= 0 || was->cap != is->cap) continue;  // no bag, or a new one: the flag share's
        const std::int32_t gain = is->value - was->value - not_chest[i];
        if (gain <= 0) continue;
        const auto amount = static_cast<std::uint16_t>(std::min<std::int32_t>(gain, proto::kMaxPickupShareAmount));
        outbox_.Add(kind, amount, gain);
        out.log.push_back("coop: pickup share: our chest gave " + std::string(Name(kind)) + " x" +
                          std::to_string(gain) + ": shared");
    }
    chest_.reset();
}

Share::Out Share::Frame(coop::host::FlagStore& game, coop::host::FlagStore& give, const std::vector<Taken>& taken,
                        const Own& own, std::uint64_t now_us,
                        const std::function<std::optional<std::int32_t>()>& rupees_live) {
    Out out;
    if (reset_.exchange(false)) {
        outbox_.Reset(NewEpoch());
        confirm_.Reset();
        given_log_ = GivenLog{};
        last_us_ = 0;
        rupee_expect_.reset();
        rupee_checked_ = false;
        chest_.reset();
        chest_asked_.reset();
        not_chest_.clear();
    }
    now_us = std::max(now_us, last_us_);  // (the server time can step back; the waits subtract times)
    last_us_ = now_us;

    // The taker: our own pickups, each confirmed by our own count (design 4.4 "Confirm rule").
    confirm_.Sample(now_us, Read(game));
    while (!not_chest_.empty() && (not_chest_.size() > 1024 ||
                                   not_chest_.front().at_us + kChestUs + kChestBeforeUs + Confirm::kKeepUs < now_us)) {
        not_chest_.pop_front();
    }
    for (const Taken& t : taken) {
        const auto pickup = Lookup(t.name);
        if (!pickup) continue;  // not a shared kind (a fairy, the silver rupee, ...)
        if (!confirm_.Confirmed(pickup->kind, t.seen_us)) {
            out.log.push_back("coop: pickup share: " + t.name + " picked up here not confirmed (our " +
                              std::string(Name(pickup->kind)) + " count did not rise): not shared");
            continue;
        }
        const std::int32_t gained = confirm_.GainSince(pickup->kind, t.seen_us).value_or(0);
        outbox_.Add(pickup->kind, pickup->amount, gained);
        if (gained > 0) not_chest_.push_back({t.seen_us, Index(pickup->kind), gained});
    }
    for (const Outbox::Sent& sent : outbox_.Due(now_us)) {
        out.send.push_back(sent.message);
        out.log.push_back(SentLine(sent));
    }

    // The others' pickups: given up to our own bags.
    const auto rupees_before = ReadInt(game, FlagsOf(Kind::rupee).value);
    std::int32_t rupees_given = 0;
    for (const Given& g : inbox_.Apply(give, own, now_us)) {
        if (!g.dropped.empty()) {
            out.log.push_back(DroppedLine(g));
            continue;
        }
        given_log_.Add(g);
        if (g.kind == Kind::rupee) rupees_given += g.given;
        if (g.given > 0) not_chest_.push_back({now_us, Index(g.kind), g.given});
    }
    ChestFrame(own, now_us, out);
    for (auto& line : given_log_.Due(now_us)) out.log.push_back(std::move(line));

    // N2: a live write of our wallet holds (it is not put back by the game as MP's flag was).
    if (rupee_expect_ && --rupee_frames_ <= 0) {
        const auto live = rupees_live ? rupees_live() : std::nullopt;
        out.log.push_back(live && *live >= *rupee_expect_
                              ? "coop: pickup share: rupees held (" + std::to_string(*live) + ")"
                              : "coop: pickup share: rupees did NOT hold (wrote " + std::to_string(*rupee_expect_) +
                                    ", the game has " + (live ? std::to_string(*live) : std::string("none")) + ")");
        rupee_expect_.reset();
        rupee_checked_ = true;
    }
    if (rupees_given > 0 && rupees_before && !rupee_checked_ && !rupee_expect_) {
        rupee_expect_ = *rupees_before + rupees_given;
        rupee_frames_ = kRupeeCheckFrames;
    }
    return out;
}

std::string DroppedLine(const Given& g) {
    return "coop: pickup share: " + std::string(Name(g.kind)) + " x" + std::to_string(g.amount) + " from player " +
           std::to_string(g.from) + " dropped (" + std::string(g.dropped) + ")";
}

}  // namespace CoopPickupShare
