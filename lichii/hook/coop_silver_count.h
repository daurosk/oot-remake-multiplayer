// SPDX-License-Identifier: GPL-3.0-or-later
//
// A seed's shuffled silver rupees (OOTRR shuffle_silver_rupees, v0.9.1 slice/silver.rs; docs/items.md "Silver rupee
// items"). A room's five items lie in five chests anywhere in the world. Each chest's own flow, in this order: asks
// whether the room is solved; if not, adds 1 to the room's number (a SmallKeyTotalNum of a dungeon with no small keys,
// shown in the pause menu); sets the first of the room's four spare Bools still 0; with all four set, sets the room's
// solved flags, which open it. The chests' opened flags are shared, so each item is found once for the group.
//
// The spare Bools are a count with no chest's name in it, so sharing them (audit-rando-coop-locations-0152) lost an
// item when two chests of one room were opened in two games within one round trip: both set the same Bool, and the
// room stayed shut for good (fix-rando-silver-same-moment-0152). The room's number is shared instead, by the items'
// count rule (coop/host game_items.cpp, as small keys): each game's own +1 is added, whatever the moment. The Bools
// and the solved flags are then set here from that number, in every game. The Bools themselves cross no more: one
// that came while our own chest's flow ran made it set the next one, a rupee nobody found.
//
// Nothing in the base game writes any of these numbers or Bools, so without such a seed nothing is ever written.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/host/flags.hpp"

namespace CoopSilverCount {

inline constexpr std::int32_t kItems = 5;  // silver rupee items a room

struct Room {
    std::string_view what;                   // for the log
    std::string_view number;                 // silver.rs COUNTS
    std::array<std::string_view, 4> spare;   // silver.rs ROOMS spare, in the flow's order
    std::array<std::string_view, 2> solved;  // silver.rs ROOMS solved (the flow asks the first; the second may be "")
};
inline constexpr std::array<Room, 5> kRooms{{
    {"the Ganon's Castle Forest Trial",
     "DungeonInfo.InsideTheDekuTree.SmallKeyTotalNum",
     {"HavePlayedEvent.Dm_StaffCredit_0021",
      "HavePlayedEvent.Test_Npc_Hylia_063_D_N",
      "HavePlayedEvent.Test_Npc_Zora_Ruto_Adult_003_D_T",
      "HavePlayedEvent.Test_Npc_Zora_Ruto_Adult_003_D_N"},
     {"InsideGanonCastle_Dungeon_Room03_SilverRupee", ""}},
    {"the Ganon's Castle Light Trial",
     "DungeonInfo.DodongoCavern.SmallKeyTotalNum",
     {"HavePlayedEvent.Test_Npc_Hylia_049_Adult_D_T",
      "HavePlayedEvent.Test_DofCheck",
      "HavePlayedEvent.Test_DofCheck2",
      "HavePlayedEvent.Test_GhostPicture"},
     {"InsideGanonCastle_Dungeon_Room14_SilverRupee", ""}},
    {"the Ice Cavern push block room",
     "DungeonInfo.InsideJabuJabuBelly.SmallKeyTotalNum",
     {"HavePlayedEvent.Test_Weather",
      "HavePlayedEvent.Test_PlayOcarinaSequence",
      "HavePlayedEvent.Test_PhantomGanonEvent",
      "HavePlayedEvent.Test_Dm_FinalBattle_0000"},
     {"IceCavern_Room06_SilverRupeeGet", "IceCavern_Room06_Unlocked"}},
    {"the Bottom of the Well basement",
     "DungeonInfo.IceCavern.SmallKeyTotalNum",
     {"HavePlayedEvent.Test_HidingHoleCoverDisappearStrom_Disappear",
      "HavePlayedEvent.CuccoTest",
      "HavePlayedEvent.EventAddTest",
      "HavePlayedEvent.EventWarpTest"},
     {"BottomOfTheWell_Level_Room_09_A_SilverRupee_GetAll", "BottomOfTheWell_Level_Room_09_A_Clear"}},
    {"the Gerudo Training Ground slopes",
     "DungeonInfo.FinalBattleField.SmallKeyTotalNum",
     {"HavePlayedEvent.FlowchartTest",
      "HavePlayedEvent.MovieTest",
      "HavePlayedEvent.WellEventAdd",
      "HavePlayedEvent.Test_Npc_Hylia_063_D_T"},
     {"GerudoTrainingGround_Dungeon_Room02_SilverRupee", ""}},
}};

class Counter {
public:
    static constexpr std::uint64_t kPollUs = 500'000;
    // How long a room must stay out of step, with our Link in no event: our own chest's flow counts its item itself.
    static constexpr std::uint64_t kSettleUs = 1'000'000;

    // Once a frame in a session that shares the items. ready: the save is in and our Link is in no event.
    // Returns log lines.
    std::vector<std::string> Frame(coop::host::FlagStore& game, bool ready, std::uint64_t now_us) {
        std::vector<std::string> notes;
        if (!ready) {
            since_us_ = {};
            return notes;
        }
        if (now_us < next_us_) return notes;
        next_us_ = now_us + kPollUs;
        for (std::size_t r = 0; r < kRooms.size(); ++r) Look(game, r, now_us, notes);
        return notes;
    }

private:
    using Entry = coop::protocol::FlagEntry;

    static std::optional<Entry> Read(coop::host::FlagStore& game, std::string_view name) {
        return game.read(coop::protocol::FlagKey(coop::host::flag_hash(std::string(name)), std::uint16_t{0}));
    }

    void Look(coop::host::FlagStore& game, std::size_t r, std::uint64_t now_us, std::vector<std::string>& notes) {
        const Room& room = kRooms[r];
        const auto number = Read(game, room.number);
        const auto solved = Read(game, room.solved[0]);
        if (!number || !solved || solved->value != 0) {  // not readable now, or open: the flow counts no more
            since_us_[r] = 0;
            return;
        }
        const std::int32_t found = std::clamp(static_cast<std::int32_t>(number->value), 0, kItems);
        std::vector<Entry> writes;
        for (std::size_t i = 0; i < room.spare.size(); ++i) {
            // Down too: a joiner takes the host's number, and a Bool left from its own save would open the room early.
            const std::uint32_t want = static_cast<std::int32_t>(i) < found ? 1 : 0;
            if (auto v = Read(game, room.spare[i]); v && (v->value != 0 ? 1u : 0u) != want) {
                v->value = want;
                writes.push_back(*v);
            }
        }
        if (found == kItems) {
            for (const std::string_view s : room.solved) {
                if (s.empty()) continue;
                if (auto v = Read(game, s); v && v->value == 0) {
                    v->value = 1;
                    writes.push_back(*v);
                }
            }
        }
        if (writes.empty()) {
            since_us_[r] = 0;
            return;
        }
        if (since_us_[r] == 0) {
            since_us_[r] = now_us;
            return;
        }
        if (now_us - since_us_[r] < kSettleUs) return;
        since_us_[r] = 0;  // looked at again: a write the game refused is made again
        for (const Entry& e : writes) game.write(e);
        notes.push_back("randomizer: silver rupee items of " + std::string(room.what) + ": the group has " +
                        std::to_string(found) + " of 5" + (found == kItems ? ": the room opens here" : ""));
    }

    std::array<std::uint64_t, kRooms.size()> since_us_{};  // 0: in step
    std::uint64_t next_us_ = 0;
};

} // namespace CoopSilverCount
