// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_boss_beaten.h"

#include <algorithm>
#include <atomic>
#include <array>
#include <utility>
#include <variant>

#include "coop_boss.h"
#include "coop_quests.h"
#include "coop/protocol/codec.hpp"

namespace CoopBossBeaten {

namespace {

#include "coop_boss_beaten.inc"

bool Has(std::span<const std::uint8_t> rooms, std::uint8_t room) {
    return std::find(rooms.begin(), rooms.end(), room) != rooms.end();
}

bool StartsWith(std::string_view s, std::string_view prefix) {
    return s.substr(0, prefix.size()) == prefix;
}

bool EndsWith(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

// Row 138 (4): the alive value of a set's Bool for a quest at `quest_step` (a step in the set's `below`), or nothing
// when it is left alone (see Apply::HostReset).
std::optional<bool> AliveValue(const BeatenSet& set, const BeatenBool& b, std::uint32_t quest_step) {
    const std::string_view name(b.name);
    if (b.value) {
        if (EndsWith(name, "_BossIn")) {
            return std::nullopt;  // the intro: a save from after it, before the kill, has it
        }
        return false;
    }
    // `<quest>_IsBefore_<Step>`: true while the quest is before that step.
    const std::string prefix = std::string(set.quest_name) + "_IsBefore_";
    if (!StartsWith(name, prefix)) {
        return std::nullopt;
    }
    const CoopQuests::Quest* quest = CoopQuests::Find(set.quest);
    if (quest == nullptr) {
        return std::nullopt;
    }
    const std::optional<std::int32_t> now = CoopQuests::Rank(*quest, quest_step);
    const std::optional<std::int32_t> at =
        CoopQuests::Rank(*quest, coop::protocol::flag_hash(name.substr(prefix.size())));
    if (!now || !at) {
        return std::nullopt;
    }
    return *now < *at;
}

// The last set of `set`'s quest (Ganon for Ganondorf: the one whose `below` holds the other's step), or `set`.
const BeatenSet& LastOfQuest(const BeatenSet& set) {
    const BeatenSet* last = &set;
    for (const BeatenSet& s : kSets) {
        if (s.quest == set.quest && std::find(s.below.begin(), s.below.end(), last->step) != s.below.end()) {
            last = &s;
        }
    }
    return *last;
}

// Row 159: our quest holds `set`'s boss just beaten: its step, or a later one up to the quest's last boss's.
bool InBeatenRange(const BeatenSet& set, std::uint32_t step) {
    if (std::find(set.below.begin(), set.below.end(), step) != set.below.end()) {
        return false;  // alive
    }
    const BeatenSet& last = LastOfQuest(set);
    return step == set.step || step == last.step ||
           std::find(last.below.begin(), last.below.end(), step) != last.below.end();
}

// Boss Shuffle: the flags of a death a moved boss's room no longer writes, as they are its home dungeon's
// (boss_shuffle/arena.rs HOME). The set's other Bools are the room's own: a real moved kill writes them.
bool IsHomeFlag(const BeatenBool& b) {
    const std::string_view name(b.name);
    return name == "Gohma_DefeatBoss" || name == "HavePlayedEvent.Dm_DodongoCave_BossOut" ||
           name == "SageOfForest_IsBefore_Step08" || name == "WaterTemple_Room23_Cleared";
}

// `set`'s beaten values our game lacks, added to `out`.
void AddSet(const BeatenSet& set, const std::function<std::optional<std::uint32_t>(std::uint32_t)>& read,
            std::vector<Write>& out) {
    if (const MovedBoss* moved = Moved(set.room, read)) {  // Boss Shuffle: never the home dungeon's quest or flags
        for (const BeatenBool& b : set.bools) {
            const std::optional<std::uint32_t> now = read(b.hash);
            if (!IsHomeFlag(b) && now && (*now != 0) != b.value) {
                out.push_back(Write{set.room, b.hash, false, b.value ? 1u : 0u, b.name});
            }
        }
        if (read(moved->dead_hash) == std::optional<std::uint32_t>(0)) {
            out.push_back(Write{set.room, moved->dead_hash, false, 1u, moved->dead_name});
        }
        return;
    }
    for (const BeatenBool& b : set.bools) {
        const std::optional<std::uint32_t> now = read(b.hash);
        if (now && (*now != 0) != b.value) {
            out.push_back(Write{set.room, b.hash, false, b.value ? 1u : 0u, b.name});
        }
    }
    const std::optional<std::uint32_t> step = read(set.quest);
    if (step && std::find(set.below.begin(), set.below.end(), *step) != set.below.end()) {
        // Two sets of one quest (Ganondorf's Step06, Ganon's Complete), both read before either is written: one
        // write, the furthest step (the one the other's step is below), whatever order the record holds them in.
        const auto same = std::find_if(out.begin(), out.end(),
                                       [&](const Write& w) { return w.is_enum && w.hash == set.quest; });
        if (same == out.end()) {
            out.push_back(Write{set.room, set.quest, true, set.step, set.quest_name});
        } else if (std::find(set.below.begin(), set.below.end(), same->value) != set.below.end()) {
            *same = Write{set.room, set.quest, true, set.step, set.quest_name};
        }
    }
}

} // namespace

const MovedBoss* Moved(std::uint8_t room, const std::function<std::optional<std::uint32_t>(std::uint32_t)>& read) {
    static const auto kMoved = [] {
        std::array<MovedBoss, 8> m{{{"OOTRR_BossGohma_Dead", 0, "OOTRR_BossGohma_Done", 0},
                                    {"OOTRR_BossDodongo_Dead", 0, "OOTRR_BossDodongo_Done", 0},
                                    {"OOTRR_BossBarinade_Dead", 0, "OOTRR_BossBarinade_Done", 0},
                                    {"OOTRR_BossPhantomGanon_Dead", 0, "OOTRR_BossPhantomGanon_Done", 0},
                                    {"OOTRR_BossVolvagia_Dead", 0, "OOTRR_BossVolvagia_Done", 0},
                                    {"OOTRR_BossMorpha_Dead", 0, "OOTRR_BossMorpha_Done", 0},
                                    {"OOTRR_BossBongoBongo_Dead", 0, "OOTRR_BossBongoBongo_Done", 0},
                                    {"OOTRR_BossTwinrova_Dead", 0, "OOTRR_BossTwinrova_Done", 0}}};
        for (MovedBoss& b : m) {
            b.dead_hash = coop::protocol::flag_hash(b.dead_name);
            b.done_hash = coop::protocol::flag_hash(b.done_name);
        }
        return m;
    }();
    return room < kMoved.size() && read(kMoved[room].dead_hash) ? &kMoved[room] : nullptr;
}

std::vector<Write> GiveNow(std::uint8_t room, const std::function<std::optional<std::uint32_t>(std::uint32_t)>& read) {
    std::vector<Write> out;
    if (const BeatenSet* set = ForRoom(room)) {
        AddSet(*set, read, out);
    }
    return out;
}

std::span<const BeatenSet> Sets() {
    return kSets;
}

const BeatenSet* ForRoom(std::uint8_t room) {
    for (const BeatenSet& s : kSets) {
        if (s.room == room) {
            return &s;
        }
    }
    return nullptr;
}

std::optional<std::string_view> DeathScene(std::uint8_t room) {
    if (ForRoom(room) == nullptr) {
        return std::nullopt;
    }
    if (const CoopBoss::Room* where = CoopBoss::RoomByIndex(room)) {
        return std::string_view(where->scene);
    }
    switch (room) {
    case 8:
        return std::string_view("InsideGanonCastle");  // Ganondorf's room (Room_26, Create_Ganondorf)
    case 9:
        return std::string_view("FinalBattleField");  // Ganon (FinalBattleField_* logic, Banc GanonCastle/)
    default:
        return std::nullopt;
    }
}

bool KeptScene(std::uint8_t room, std::string_view scene) {
    const std::optional<std::string_view> death = DeathScene(room);
    if (!death) {
        return true;  // no set: never given anywhere
    }
    if (room == 8 || room == 9) {
        return scene == "InsideGanonCastle" || scene == "CrumblingGanonCastle" || scene == "FinalBattleField";
    }
    return scene == *death;
}

bool Record::Add(std::uint8_t room) {
    if (ForRoom(room) == nullptr) {
        return false;
    }
    std::lock_guard lock(mutex_);
    if (room < 16) {
        seen_ |= static_cast<std::uint16_t>(1u << room);
    }
    if (marked_ && !Has(after_, room)) {
        after_.push_back(room);
    }
    if (Has(rooms_, room)) {
        return false;
    }
    rooms_.push_back(room);
    return true;
}

void Record::Remove(std::uint16_t mask) {
    std::lock_guard lock(mutex_);
    std::erase_if(rooms_, [&](std::uint8_t room) { return room < 16 && ((mask >> room) & 1u) != 0; });
}

void Record::Clear(bool keep_after_reset) {
    std::lock_guard lock(mutex_);
    rooms_ = marked_ && keep_after_reset ? std::move(after_) : std::vector<std::uint8_t>{};
    after_.clear();
    marked_ = false;
}

void Record::MarkReset() {
    std::lock_guard lock(mutex_);
    marked_ = true;
    after_.clear();
}

void Record::ForgetSession() {
    std::lock_guard lock(mutex_);
    rooms_.clear();
    after_.clear();
    marked_ = false;
    seen_ = 0;
}

std::uint16_t Record::SeenMask() const {
    std::lock_guard lock(mutex_);
    return seen_;
}

std::vector<std::uint8_t> Record::Rooms() const {
    std::lock_guard lock(mutex_);
    return rooms_;
}

std::optional<std::uint8_t> ProvenDeath(const coop::protocol::Message& m) {
    namespace proto = coop::protocol;
    const auto in_its_dungeon = [](std::uint8_t room, const std::string& scene) -> std::optional<std::uint8_t> {
        const std::optional<std::string_view> where = DeathScene(room);
        if (!where || *where != scene) {
            return std::nullopt;
        }
        return room;
    };
    const auto* s = std::get_if<proto::BossScene>(&m);
    if (s == nullptr ||
        (s->kind != proto::BossSceneKind::outro_start && s->kind != proto::BossSceneKind::outro_end)) {
        return std::nullopt;  // never BOSS_ROOM defeated: a game also sends it on a guess
    }
    return in_its_dungeon(s->boss, s->scene);
}

Record& TheRecord() {
    static Record record;
    return record;
}

bool InDungeon(std::uint8_t room, std::string_view scene) {
    if (CoopBoss::RoomByIndex(room) == nullptr) {
        return false;
    }
    const std::optional<std::string_view> death = DeathScene(room);
    return death && *death == scene;
}

std::vector<Write> Apply::Check(const std::optional<std::string>& scene, bool place_known,
                                std::span<const std::uint8_t> beaten,
                                const std::function<std::optional<std::uint32_t>(std::uint32_t)>& read,
                                const std::function<bool(std::uint8_t)>& near,
                                const std::function<bool(std::uint8_t)>& death_here, std::uint64_t now_us,
                                const std::function<WaitWhy(std::uint8_t)>& why) {
    if (!scene) {
        scene_.reset();  // loading: the scene after it (the same one too) checks again
        loaded_.clear();
        checked_.clear();
        waits_.clear();
        return {};
    }
    if (!scene_ || *scene_ != *scene) {
        scene_ = scene;
        loaded_.assign(beaten.begin(), beaten.end());  // a later record change waits for the next load
        checked_.clear();
        waits_.clear();
    }
    if (!place_known) {
        return {};
    }
    // Elsewhere: the rooms the record held when this scene loaded. In a dungeon boss's own scene: live, the record
    // as it is now (rows 136/137).
    std::vector<std::uint8_t> due = loaded_;
    for (const std::uint8_t room : beaten) {
        if (InDungeon(room, *scene) && !Has(due, room)) {
            due.push_back(room);
        }
    }
    std::vector<Write> out;
    // Row 138 (4): the host's older save, a boss alive in it: its Bools back (HostReset).
    for (auto it = reverts_.begin(); it != reverts_.end();) {
        const std::uint8_t room = *it;
        const BeatenSet* set = ForRoom(room);
        if (set == nullptr || Has(beaten, room)) {
            if (set != nullptr) {
                Note(room, 200, std::string(set->boss) + ": the put-back after the host's save load ends: beaten "
                                                         "again since (the record has it)");
            }
            it = reverts_.erase(it);  // beaten again since the reset: Apply gives the set below
            continue;
        }
        if (Moved(room, read) != nullptr) {
            it = reverts_.erase(it);  // Boss Shuffle: the quest is another boss's; HostAlive puts this one back
            continue;
        }
        if (InDungeon(room, *scene) && near(room) && (!death_here || death_here(room)) &&
            !WaitedOut(room, 13, std::string(set->boss) + ": the put-back after the host's save load", now_us, why)) {
            // In (or before) the boss room while our own death of it may run (its event writes the set itself):
            // after it. Row 159: not until we walk out. The shared quest has the host's step at once, so the room's
            // logic shows the boss again live while our warp stays up (a mix); the Bools go back there too.
            Note(room, 1, std::string(set->boss) + ": the put-back after the host's save load waits: our own death "
                                                   "of it may run here (in its area)");
            ++it;
            continue;
        }
        Unwait(room);
        const std::optional<std::uint32_t> step = read(set->quest);
        if (!step) {
            Note(room, 2, std::string(set->boss) + ": the put-back after the host's save load waits: its quest is "
                                                   "not read");
            ++it;  // unread: the next frame
            continue;
        }
        if (std::find(set->below.begin(), set->below.end(), *step) == set->below.end()) {
            // The host's save has the boss beaten (or the quest past it): ours stays. Row 159 (run 034533): kept,
            // not dropped: the host's step reaches our quest through the flag watcher's store, maybe a frame
            // after the reset is seen; a drop at that first read left the guest's warp up while the shared quest,
            // set a moment later, made the boss again. Only a later reset or the boss beaten again ends it.
            Note(room, 3, std::string(set->boss) + ": after the host's save load its quest reads beaten: our "
                                                   "flags stay (until it reads alive)");
            ++it;
            continue;
        }
        it = reverts_.erase(it);
        for (const BeatenBool& b : set->bools) {
            const std::optional<bool> alive = AliveValue(*set, b, *step);
            const std::optional<std::uint32_t> now = read(b.hash);
            if (alive && now && (*now != 0) != *alive) {
                out.push_back(Write{room, b.hash, false, *alive ? 1u : 0u, b.name, true});
            }
        }
        for (const std::uint32_t flag : TrapFlagsToClear(set->quest, *step, read)) {
            out.push_back(Write{room, flag, false, 0u, "ShutIn", true});  // A256: her door trap ready again
        }
    }
    // Row 159: a boss alive in the host's save whose quest is each game's own: quest and Bools back together.
    for (auto it = rewinds_.begin(); it != rewinds_.end();) {
        const std::uint8_t room = *it;
        const BeatenSet* set = ForRoom(room);
        if (set == nullptr || Has(beaten, room)) {
            it = rewinds_.erase(it);  // beaten again since (a proven death): Apply gives the set below
            continue;
        }
        if (Has(moved_only_, room) && Moved(room, read) == nullptr) {
            if (read(set->quest)) {
                it = rewinds_.erase(it);  // not moved, and its quest is shared: HostReset's put-back
            } else {
                ++it;  // flags not read yet: a moved boss reads the same as none
            }
            continue;
        }
        if (room == 8 || room == 9) {
            if (KeptScene(room, *scene)) {
                ++it;  // Ganondorf's and Ganon's end sequence reads Defeat_Ganon live: the next scene
                continue;
            }
        } else if (InDungeon(room, *scene) && near(room) && (!death_here || death_here(room)) &&
                   !WaitedOut(room, 15, std::string(set->boss) + ": the put-back to the host's alive boss", now_us,
                              why)) {
            ++it;  // our own death of it may run there: after it
            continue;
        }
        Unwait(room);
        if (const MovedBoss* moved = Moved(room, read)) {
            it = rewinds_.erase(it);
            if (read(moved->dead_hash).value_or(0) == 0 && read(moved->done_hash).value_or(0) == 0) {
                continue;  // alive in ours too
            }
            for (const BeatenBool& b : set->bools) {
                // (no quest step to ask: the one kind of Bool that needs it is a home flag)
                const std::optional<bool> alive = IsHomeFlag(b) ? std::nullopt : AliveValue(*set, b, 0);
                const std::optional<std::uint32_t> now = read(b.hash);
                if (alive && now && (*now != 0) != *alive) {
                    out.push_back(Write{room, b.hash, false, *alive ? 1u : 0u, b.name, true});
                }
            }
            // Not _Met: with it set and _Dead clear, the randomizer's door undoes the rest of the old fight.
            for (const auto& [name, hash] : {std::pair{moved->dead_name, moved->dead_hash},
                                             std::pair{moved->done_name, moved->done_hash}}) {
                if (read(hash).value_or(0) != 0) {
                    out.push_back(Write{room, hash, false, 0u, name, true});
                }
            }
            continue;
        }
        const std::optional<std::uint32_t> step = read(set->quest);
        if (!step) {
            ++it;
            continue;
        }
        it = rewinds_.erase(it);
        if (!InBeatenRange(*set, *step)) {
            continue;  // alive in ours too, or our quest went on past it (we took the warp on): ours stays
        }
        // Row 1949: the step a save made before the fight holds, not the fight's own (Get_StoneOfForest MeetBoss,
        // not DefeatBoss): a fight step outside the boss room arms the game's NoEscape box ("Cannot exit right
        // now." and a warp into the boss room); the boss's own appear event sets it when the fight starts again.
        const std::uint32_t back = CoopQuests::OutOfFight(set->quest, set->below.back());
        for (const BeatenBool& b : set->bools) {
            const std::optional<bool> alive_value = AliveValue(*set, b, back);
            const std::optional<std::uint32_t> now = read(b.hash);
            if (alive_value && now && (*now != 0) != *alive_value) {
                out.push_back(Write{room, b.hash, false, *alive_value ? 1u : 0u, b.name, true});
            }
        }
        for (const std::uint32_t flag : TrapFlagsToClear(set->quest, back, read)) {
            out.push_back(Write{room, flag, false, 0u, "ShutIn", true});  // A256: her door trap ready again
        }
        // Two bosses of one quest (Ganondorf and Ganon, both alive in the host's save): one write, the earlier step.
        const auto same = std::find_if(out.begin(), out.end(),
                                       [&](const Write& w) { return w.is_enum && w.hash == set->quest; });
        if (same == out.end()) {
            out.push_back(Write{room, set->quest, true, back, set->quest_name, true});
        } else {
            const BeatenSet& last = LastOfQuest(*set);
            const auto pos = [&](std::uint32_t v) {
                return std::find(last.below.begin(), last.below.end(), v) - last.below.begin();
            };
            if (pos(back) < pos(same->value)) {
                *same = Write{room, set->quest, true, back, set->quest_name, true};
            }
        }
    }
    for (const std::uint8_t room : due) {
        if (!Has(beaten, room)) {
            continue;  // the record was cleared since (the host loaded a save): that boss fights again
        }
        const BeatenSet* set = ForRoom(room);
        if (set == nullptr || Has(checked_, room)) {
            continue;
        }
        const bool in_area = InDungeon(room, *scene) && near(room);
        if (in_area && (!death_here || death_here(room))) {
            // In (or before) the boss room while our own death of it may run (D9): after it. U14 (Discord 532: a
            // player could not take the warp after a temple): some of those holds have no end of their own, so the
            // wait is named after kWaitNoteUs and ends at its limit (WaitedOut).
            if (!WaitedOut(room, 20, std::string(set->boss) + ": beaten by the group; in its area the beaten set (its "
                                                              "warp)",
                           now_us, why)) {
                continue;
            }
        } else if (!InDungeon(room, *scene) && KeptScene(room, *scene)) {
            continue;  // Ganondorf's and Ganon's end sequence: the next scene gives it
        }
        checked_.push_back(room);
        const std::size_t before = out.size();
        AddSet(*set, read, out);
        Unwait(room);
        if (in_area && out.size() > before) {
            // U14: the warp came from co-op here: the flags the room's logic makes it from.
            Note(room, 11, std::string(set->boss) + ": beaten by the group; in its area no death of ours can run: " +
                               std::to_string(out.size() - before) +
                               " flag writes given here, the room's logic makes the warp from them (U14)");
        }
    }
    return out;
}

AliveBits AliveInSave(const std::function<std::optional<std::uint32_t>(std::uint32_t)>& read) {
    AliveBits bits;
    for (const BeatenSet& s : kSets) {
        if (s.room >= 16) {
            continue;
        }
        const auto bit = static_cast<std::uint16_t>(1u << s.room);
        if (const MovedBoss* moved = Moved(s.room, read)) {
            bits.known |= bit;
            if (read(moved->dead_hash).value_or(0) == 0 && read(moved->done_hash).value_or(0) == 0) {
                bits.alive |= bit;
            }
            continue;
        }
        const std::optional<std::uint32_t> step = read(s.quest);
        if (!step) {
            continue;
        }
        bits.known |= bit;
        if (std::find(s.below.begin(), s.below.end(), *step) != s.below.end()) {
            bits.alive |= bit;
        }
    }
    bits.known &= coop::protocol::kBossAliveMask;
    bits.alive &= bits.known;
    return bits;
}

std::optional<bool> BeatenInGame(std::uint8_t room,
                                 const std::function<std::optional<std::uint32_t>(std::uint32_t)>& read_enum) {
    const BeatenSet* set = ForRoom(room);
    const std::optional<std::uint32_t> step = set != nullptr ? read_enum(set->quest) : std::nullopt;
    if (!step) {
        return std::nullopt;
    }
    if (std::find(set->below.begin(), set->below.end(), *step) != set->below.end()) {
        return false;
    }
    const CoopQuests::Quest* quest = CoopQuests::Find(set->quest);
    return quest != nullptr && CoopQuests::Rank(*quest, *step) ? std::optional<bool>(true) : std::nullopt;
}

void HostAliveBox::Put(const coop::protocol::BossAlive& m) {
    std::lock_guard lock(mutex_);
    pending_ = m;
}

std::optional<coop::protocol::BossAlive> HostAliveBox::Take() {
    std::lock_guard lock(mutex_);
    return std::exchange(pending_, std::nullopt);
}

void HostAliveBox::Clear() {
    std::lock_guard lock(mutex_);
    pending_.reset();
}

HostAliveBox& TheHostAlive() {
    static HostAliveBox box;
    return box;
}

void Apply::HostAlive(std::uint16_t known, std::uint16_t alive, bool quests_shared) {
    rewinds_.clear();
    moved_only_.clear();
    for (const BeatenSet& s : kSets) {
        if (s.room >= 16 || ((known >> s.room) & 1u) == 0 || ((alive >> s.room) & 1u) == 0) {
            continue;
        }
        if (quests_shared && CoopQuests::Find(s.quest) != nullptr) {
            moved_only_.push_back(s.room);  // the host's FLAG_RESET set our quest: HostReset's put-back
        }
        rewinds_.push_back(s.room);
    }
}

bool Apply::WaitedOut(std::uint8_t room, std::uint8_t key, const std::string& what, std::uint64_t now_us,
                      const std::function<WaitWhy(std::uint8_t)>& why) {
    if (now_us == 0) {
        return false;
    }
    const WaitWhy w = why ? why(room) : WaitWhy{"our own death of it may run here", true};
    auto it = std::find_if(waits_.begin(), waits_.end(), [&](const Wait& x) { return x.room == room; });
    if (it == waits_.end()) {
        waits_.push_back(Wait{room, now_us, now_us, std::string(w.hold), w.ends_itself});
        return false;
    }
    if (it->hold != w.hold || it->ends_itself != w.ends_itself) {
        // review r2: another hold (an event ended, the director's state of this tick or of a next part, a new
        // event): its own clock from now, so this frame never gives
        it->since = now_us;
        it->hold = std::string(w.hold);
        it->ends_itself = w.ends_itself;
        return false;
    }
    const std::uint64_t held = now_us >= it->since ? now_us - it->since : 0;
    const std::uint64_t total = now_us >= it->began ? now_us - it->began : 0;
    const std::uint64_t limit = w.ends_itself ? kEventGiveUpUs : kHoldGiveUpUs;
    if (held < limit) {
        if (held >= kWaitNoteUs) {
            Note(room, key, what + " has waited " + std::to_string(held / 1'000'000) + " s in its area on: " + it->hold +
                                " (ends by itself; given at " + std::to_string(limit / 1'000'000) + " s) (U14)");
        }
        return false;
    }
    Note(room, static_cast<std::uint8_t>(key + 1),
         what + " waited " + std::to_string(held / 1'000'000) + " s in its area on: " + it->hold +
             (w.ends_itself ? "" : " (no end of its own)") + " (" + std::to_string(total / 1'000'000) +
             " s in all): given now, as when no death of ours can run (U14)");
    waits_.erase(it);
    return true;
}

void Apply::Unwait(std::uint8_t room) {
    std::erase_if(waits_, [&](const Wait& w) { return w.room == room; });
}

void Apply::Note(std::uint8_t room, std::uint8_t reason, std::string line) {
    const auto key = static_cast<std::uint16_t>(room << 8 | reason);
    if (std::find(noted_.begin(), noted_.end(), key) == noted_.end()) {
        noted_.push_back(key);
        notes_.push_back(std::move(line));
    }
}

std::vector<std::string> Apply::TakeNotes() {
    return std::exchange(notes_, {});
}

void Apply::HostReset(bool quests_shared) {
    reverts_.clear();
    noted_.clear();
    if (!quests_shared) {
        return;  // LICHII_COOP_QUESTS=0: no quest follows the host, each game's boss stays its own
    }
    for (const BeatenSet& s : kSets) {
        if (CoopQuests::Find(s.quest) != nullptr) {
            reverts_.push_back(s.room);
        }
    }
}

void Apply::Reset() {
    waits_.clear();
    reverts_.clear();
    rewinds_.clear();
    moved_only_.clear();
    scene_.reset();
    loaded_.clear();
    checked_.clear();
}

bool OwnLoadClears(bool hosting, bool save_load, bool retry) {
    return hosting && save_load && !retry;
}

std::optional<std::uint32_t> Read(const GameIo& io, std::uint32_t hash) {
    if (io.read_bool) {
        if (const auto b = io.read_bool(hash)) {
            return b;
        }
    }
    return io.read_enum ? io.read_enum(hash) : std::nullopt;
}

std::optional<std::uint32_t> SavedFightStep(std::uint32_t quest,
                                            const std::function<std::optional<std::uint32_t>(std::uint32_t)>& read) {
    const std::optional<std::uint32_t> step = read(quest);
    if (!step) return std::nullopt;
    const std::uint32_t out = CoopQuests::OutOfFight(quest, *step);
    if (out == *step) return std::nullopt;  // not one of the quest's own (fight) steps
    for (const BeatenSet& s : kSets) {
        if (s.quest != quest || std::find(s.below.begin(), s.below.end(), *step) == s.below.end() || Moved(s.room, read)) continue;
        for (const BeatenBool& b : s.bools) {
            const std::string_view name(b.name);
            if (!b.value || !StartsWith(name, "HavePlayedEvent.") || EndsWith(name, "_BossIn")) continue;
            const std::optional<std::uint32_t> v = read(b.hash);
            if (v && *v != 0) return s.step;  // its death or outro played here: the step the death sets
        }
    }
    return out;
}

std::vector<std::uint32_t> TrapFlagsToClear(std::uint32_t quest, std::uint32_t step,
                                            const std::function<std::optional<std::uint32_t>(std::uint32_t)>& read) {
    std::vector<std::uint32_t> out;
    for (const BeatenSet& s : kSets) {
        if (s.quest != quest || std::find(s.below.begin(), s.below.end(), step) == s.below.end()) continue;
        const CoopBoss::Room* room = CoopBoss::RoomByIndex(s.room);
        const std::string_view flag = room != nullptr ? CoopBoss::ShutInFlag(*room) : std::string_view();
        if (flag.empty()) continue;
        for (const std::uint32_t hash : {coop::protocol::flag_hash(flag),
                                         coop::protocol::flag_hash("HavePlayedEvent." + std::string(flag))}) {
            const std::optional<std::uint32_t> now = read(hash);
            if (now && *now != 0) out.push_back(hash);
        }
    }
    return out;
}

std::optional<std::uint32_t> KeptFightStep(std::uint32_t quest, std::optional<std::uint32_t> saved,
                                           std::optional<std::uint32_t> live) {
    if (!saved || !live || *saved == *live) return std::nullopt;
    if (CoopQuests::OutOfFight(quest, *live) == *live) return std::nullopt;    // the manager is in no fight
    if (CoopQuests::OutOfFight(quest, *saved) != *saved) return std::nullopt;  // the save holds a fight: SavedFightStep
    const CoopQuests::Quest* q = CoopQuests::Find(quest);
    if (q == nullptr || !CoopQuests::Rank(*q, *saved)) return std::nullopt;    // a value read in the middle of a load
    return saved;
}

namespace {
std::atomic<std::uint64_t> g_load_check_until{0};  // 0: no check open
}

void ArmLoadCheck(std::uint64_t now_us) {
    g_load_check_until.store(now_us + kLoadCheckUs, std::memory_order_relaxed);
}

void EndLoadCheck() {
    g_load_check_until.store(0, std::memory_order_relaxed);
}

bool LoadCheckOpen(std::uint64_t now_us) {
    const std::uint64_t until = g_load_check_until.load(std::memory_order_relaxed);
    return until != 0 && now_us < until;
}

bool RefuseNoEscape(std::string_view event, std::uint64_t now_us) {
    return event == "OutOfNoEscapeArea" && LoadCheckOpen(now_us);
}

bool EventEndsCheck(bool still, std::uint64_t now_us) {
    return !(still && LoadCheckOpen(now_us));
}

bool WriteTo(const GameIo& io, const Write& w) {
    if (w.is_enum) {
        return io.write_enum && io.write_enum(w.hash, w.value);
    }
    return w.value <= 1 && io.write_bool && io.write_bool(w.hash, w.value != 0);
}

} // namespace CoopBossBeaten
