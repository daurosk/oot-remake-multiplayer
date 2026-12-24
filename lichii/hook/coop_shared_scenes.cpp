// SPDX-License-Identifier: GPL-3.0-or-later
// Shared story cutscenes: who joins another player's cutscene (coop_shared_scenes.h).
#include "coop_shared_scenes.h"

#include "coop/protocol/codec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace CoopSharedScenes {

namespace {

// Event/EventFlow file names (romfs, build e0f3ccfaf50065ae), sorted, as the
// header says which are left out.
constexpr std::string_view kNames[] = {

    "Dm_DeathMtCrater_0000", "Dm_DeathMtCrater_0010", "Dm_DeathMtTrail_0000", "Dm_DeathMtTrail_0005",
    "Dm_DeathMtTrail_0006", "Dm_DeathMtTrail_0007", "Dm_DeathMtTrail_0010", "Dm_DeathMtTrail_0020",
    "Dm_DeathMtTrail_0025", "Dm_DeathMtTrail_0027", "Dm_DeathMtTrail_0030", "Dm_DeathMtTrail_0035",
    "Dm_DeathMtTrail_0040", "Dm_DeathMtTrail_0050", "Dm_Deku_0000", "Dm_Deku_0003",
    "Dm_Deku_0010", "Dm_DesertColossus_0000", "Dm_DesertColossus_0020", "Dm_DesertColossus_0025",
    "Dm_DesertColossus_0030", "Dm_DesertColossus_0040", "Dm_DodongoCave_0000",
    "Dm_DodongoCave_0020", "Dm_DodongoCave_0030", "Dm_FairyFountain_Courage", "Dm_FairyFountain_Din",
    "Dm_FairyFountain_Frore", "Dm_FairyFountain_Nayru", "Dm_FairyFountain_Power", "Dm_FairyFountain_Wisdom",
    "Dm_FinalBattle_0000", "Dm_FinalBattle_0002", "Dm_FinalBattle_0005", "Dm_FinalBattle_0010",
    "Dm_FinalBattle_0030", "Dm_FireTemple_0000", "Dm_FireTemple_0010", "Dm_FireTemple_0020",
    "Dm_FireTemple_0025", "Dm_FireTemple_0026", "Dm_FireTemple_0030",
    "Dm_ForestTemple_0000", "Dm_ForestTemple_0005", "Dm_ForestTemple_0007", "Dm_ForestTemple_0010",
    "Dm_ForestTemple_0011", "Dm_ForestTemple_0012", "Dm_ForestTemple_0013",
    "Dm_ForestTemple_0015", "Dm_ForestTemple_0016", "Dm_ForestTemple_0017", "Dm_ForestTemple_0020",
    "Dm_ForestTemple_0021", "Dm_ForestTemple_0022", "Dm_ForestTemple_0031", "Dm_ForestTemple_0032",
    "Dm_GanonCastle_0000", "Dm_GerudoValley_0000", "Dm_GerudoValley_0010", "Dm_GerudoValley_0020",
    "Dm_Gerudo_0000", "Dm_Gerudo_0025",  // (not 0010, 0020: player report 200, coop_shared_scenes.h)
    "Dm_Gerudo_0030", "Dm_Goron_0000", "Dm_Goron_0010", "Dm_Goron_0020",
    "Dm_Goron_0025", "Dm_Goron_0028", "Dm_Goron_0030", "Dm_Goron_0040",
    "Dm_Goron_0045", "Dm_Graveyard_0000", "Dm_Graveyard_0010", "Dm_Graveyard_0030",
    "Dm_HrlCastle_0000", "Dm_HrlCastle_0005", "Dm_HrlCastle_0020", "Dm_HrlCastle_0030",
    "Dm_HrlCastle_0035", "Dm_HrlCastle_0045", "Dm_HrlCastle_0050", "Dm_HrlCastle_0060",
    "Dm_HrlCastle_0070", "Dm_HrlField_0000", "Dm_HrlField_0005", "Dm_HrlField_0010",
    "Dm_HrlField_0020", "Dm_HrlField_0030", "Dm_HrlField_0040", "Dm_HrlField_0050",
    "Dm_HrlField_0060", "Dm_HrlField_0070", "Dm_HrlField_0071", "Dm_HrlField_0072",
    "Dm_HrlField_0073", "Dm_HrlField_0080", "Dm_InsideGanonCastle_0000", "Dm_InsideGanonCastle_0003",
    "Dm_InsideGanonCastle_0005", "Dm_InsideGanonCastle_0006", "Dm_InsideGanonCastle_0007", "Dm_InsideGanonCastle_0010",
    "Dm_InsideGanonCastle_0015", "Dm_InsideGanonCastle_0020", "Dm_InsideGanonCastle_0025", "Dm_InsideGanonCastle_0030",
    "Dm_InsideGanonCastle_0032", "Dm_InsideGanonCastle_0040", "Dm_InsideGanonCastle_0050",
    "Dm_InsideGanonCastle_0055", "Dm_InsideGanonCastle_0060", "Dm_InsideGanonCastle_0070", "Dm_InsideGanonCastle_0075",
    "Dm_InsideGanonCastle_0080", "Dm_InsideGanonCastle_0085", "Dm_InsideGanonCastle_0090", "Dm_InsideGanonCastle_0100",
    "Dm_InsideGanonCastle_0110", "Dm_InsideGanonCastle_0150", "Dm_InsideGanonCastle_0160", "Dm_InsideGanonCastle_0170",
    "Dm_InsideGanonCastle_0180", "Dm_InsideGanonCastle_0190", "Dm_InsideJabu_Jabu_0000", "Dm_InsideJabu_Jabu_0010",
    "Dm_InsideJabu_Jabu_0020", "Dm_InsideJabu_Jabu_0030", "Dm_InsideJabu_Jabu_0050", "Dm_InsideJabu_Jabu_0060",
    "Dm_Kakariko_0000", "Dm_Kakariko_0010", "Dm_Kakariko_0025", "Dm_Kakariko_0030",
    "Dm_Kakariko_0040", "Dm_Kakariko_0050", "Dm_Kakariko_0060", "Dm_Kokiri_0030",
    "Dm_Kokiri_0045", "Dm_Kokiri_0050", "Dm_Kokiri_0060", "Dm_Kokiri_0063",
    "Dm_Kokiri_0070", "Dm_Kokiri_0075", "Dm_Kokiri_0080", "Dm_Kokiri_0090",
    "Dm_Kokiri_0095", "Dm_Kokiri_0130", "Dm_Kokiri_0140", "Dm_Kokiri_0145",
    "Dm_Kokiri_0150", "Dm_Kokiri_0155", "Dm_Kokiri_0158", "Dm_Kokiri_0160",
    "Dm_Kokiri_0162", "Dm_Kokiri_0170", "Dm_Kokiri_0175", "Dm_LakeHrl_0000",
    "Dm_LakeHrl_0003", "Dm_LakeHrl_0005", "Dm_LakeHrl_0010", "Dm_LakeHrl_0011",
    "Dm_LakeHrl_0020", "Dm_LakeHrl_0030", "Dm_LakeHrl_0035", "Dm_LonLon_0010",
    "Dm_LonLon_0020", "Dm_LonLon_0030", "Dm_LonLon_0040", "Dm_LostWood_0000",
    "Dm_LostWood_0010", "Dm_LostWood_0015", "Dm_LostWood_0021", "Dm_LostWood_0025",
    "Dm_LostWood_0030", "Dm_LostWood_0040", "Dm_SacredForest_0000", "Dm_ShadowTemple_0000",
    "Dm_ShadowTemple_0010", "Dm_ShadowTemple_0015", "Dm_ShadowTemple_0020", "Dm_SpiritTemple_0000",
    "Dm_SpiritTemple_0010", "Dm_SpiritTemple_0020", "Dm_SpiritTemple_0030", "Dm_SpiritTemple_0040",
    "Dm_WaterTemple_0000", "Dm_WaterTemple_0010", "Dm_WaterTemple_0015", "Dm_WaterTemple_0020",
    "Dm_WaterTemple_0021", "Dm_WaterTemple_0022", "Dm_WaterTemple_0040", "Dm_ZoraFountain_0000",
    "Dm_ZoraFountain_0010", "Dm_ZoraFountain_0020", "Dm_ZoraFountain_0030", "Dm_ZoraFountain_0040",
    "Dm_ZoraRiver_0000", "Dm_ZoraRiver_0005", "Dm_ZoraRiver_0010", "Dm_Zora_0000",
    "Dm_Zora_0010", "Dm_Zora_0020", "Get_StoneOfFire", "Get_StoneOfForest",
    "Get_StoneOfWater", "Meet_DekuTree", "Meet_GreatFairy",
};

} // namespace

std::span<const std::string_view> Names() {
    return kNames;
}

bool IsShared(std::string_view name) {
    return std::binary_search(std::begin(kNames), std::end(kNames), name);
}

namespace {
#include "coop_story_requests.inc"
}  // namespace

std::span<const StorySetting> StorySettings() {
    return kStorySettings;
}

std::optional<std::string_view> StoryOfRequest(std::string_view request) {
    if (const auto it = std::lower_bound(std::begin(kNames), std::end(kNames), request);
        it != std::end(kNames) && *it == request) {
        return *it;
    }
    for (const StorySetting& r : kStorySettings) {
        if (r.request == request) {
            return r.flow;
        }
    }
    return std::nullopt;
}

bool IsStorySetting(std::string_view name) {
    for (const StorySetting& r : kStorySettings) {
        if (r.request == name) {
            return true;
        }
    }
    return false;
}

bool IsStory(std::string_view name) {
    return IsShared(name) || IsStorySetting(name);
}

std::vector<std::string_view> RequestNames() {
    std::vector<std::string_view> out(std::begin(kNames), std::end(kNames));
    for (const StorySetting& r : kStorySettings) {
        out.push_back(r.request);
    }
    return out;
}

namespace {
// Rows 195/204 (docs/items.md "Saria's gift spent"): the parts of Saria's bridge scene. The setting
// KokiriForest_ArriveLostWood plays Dm_Kokiri_0150 (timeline, no item) and then Dm_Kokiri_0155 (the Fairy Ocarina's
// only get). A game asked for 0150 alone played the timeline and spent the gift there without it (the bridge zone and
// Saria are deleted once HavePlayedEvent.Dm_Kokiri_0150 is 1); asked for 0155 alone it would play the get with no
// Saria. Each game plays its own bridge scene; its played flags wait for the shared ocarina (CoopStory::GiftHolds).
constexpr std::string_view kGiftParts[] = {"Dm_Kokiri_0150", "Dm_Kokiri_0155"};
}  // namespace

namespace {
#include "coop_story_fights.inc"
}  // namespace

std::span<const StoryFight> StoryFights() {
    return kStoryFights;
}

const StoryFight* FightOf(std::string_view name) {
    const auto it = std::find_if(std::begin(kStoryFights), std::end(kStoryFights),
                                 [&](const StoryFight& f) { return f.name == name; });
    return it != std::end(kStoryFights) ? it : nullptr;
}

bool EndNotProven(std::string_view name) {
    return std::find(std::begin(kEndNotProven), std::end(kEndNotProven), name) != std::end(kEndNotProven);
}

std::string_view NotShared(std::string_view name) {
    if (std::find(std::begin(kGiftParts), std::end(kGiftParts), name) != std::end(kGiftParts)) {
        return "a part of a gift scene (its setting gives the gift): joined alone it spends the gift here without it";
    }
    if (std::find(std::begin(kNoSetting), std::end(kNoSetting), name) != std::end(kNoSetting)) {
        return "the game has no event setting of that name";
    }
    for (const StoryOwn& o : kOwnStory) {
        if (o.name == name) {
            return "it changes the player's own things";
        }
    }
    for (const StoryOwn& o : kRoomStory) {
        if (o.name == name) {
            return "it turns a room of each game's own (the held flags bring it)";
        }
    }
    return {};
}

bool Askable(std::string_view name) {
    return NotShared(name).empty();
}

void Joiner::Visit(const std::string& scene) {
    if (scene.empty() || scene == scene_) {
        return;  // a load keeps what waits; its scene decides next frame
    }
    scene_ = scene;
    done_.clear();
    joined_.clear();
    passed_.clear();
    std::erase_if(pending_, [&](const Pending& p) { return p.scene != scene; });
}

void Joiner::Started(std::uint8_t player, const std::string& name, const std::string& scene,
                     std::optional<Vec3> starter, std::uint64_t now_us, std::optional<int> room) {
    if (const std::string_view why = NotShared(name); !why.empty()) {
        notes_.push_back("player " + std::to_string(player) + " started the story cutscene " + name +
                         ": not played here (" + std::string(why) + ")");
        return;
    }
    if (Waits(name, scene)) {
        for (Pending& p : pending_) {
            if (p.player == player && p.name == name && p.scene == scene) {
                p.ended = false;  // started once more: that one runs now
            }
        }
        return;  // two players started it: one is enough
    }
    passed_.erase(name);  // a new start is judged anew
    pending_.push_back(Pending{player, name, scene, starter, now_us, room});
}

bool Joiner::Waits(const std::string& name, const std::string& scene) const {
    return std::any_of(pending_.begin(), pending_.end(),
                       [&](const Pending& p) { return p.name == name && p.scene == scene; });
}

void Joiner::Heard(std::uint8_t player, const std::string& name, const std::string& scene, const Vec3& place,
                   std::uint64_t now_us, std::optional<int> room) {
    for (Pending& p : pending_) {
        if (p.player == player && p.name == name && p.scene == scene) {
            p.said_us = now_us;
        } else if (p.name == name && p.scene == scene && FightOf(name) != nullptr) {
            p.player = player;  // a fight goes on without its starter: who says it now keeps it held (StarterStays)
            p.said_us = now_us;
        }
    }
    if (!IsStory(name) || !Askable(name) || Waits(name, scene)) {
        return;
    }
    // (What we did or passed counts for the scene we are in: the word may be of the one we are loading into.)
    if (scene == scene_ && (done_.contains(name) || passed_.contains(name))) {
        return;
    }
    Pending p{player, name, scene, place, now_us, room};
    p.late = true;
    p.said_us = now_us;
    pending_.push_back(std::move(p));
    notes_.push_back("player " + std::to_string(player) + "'s story cutscene " + name +
                     " told again: it started before we came in");
}

void Joiner::Ended(std::uint8_t player, std::uint32_t hash) {
    for (Pending& p : pending_) {
        if (p.player == player && EndHash(p.name) == hash) {
            p.ended = true;
        }
    }
}

bool Joiner::StarterStays(const Pending& p, const Here& here) {
    if (!p.held) {
        return false;  // only a start already held for us (it was in reach of the hold)
    }
    if (here.scene.empty()) {
        return true;  // a load: its scene decides next frame (Visit drops it on a change)
    }
    return p.scene == here.scene &&
           std::find(here.in_scene.begin(), here.in_scene.end(), p.player) != here.in_scene.end();
}

bool StackedScene(std::string_view scene) {
    return scene.starts_with("GerudoFortress");
}

bool NotNearYet(std::string_view why) {
    return why == "we are in another scene" || why.starts_with("too far") ||
           why == "they are in another room of this dungeon" || why.starts_with("their room in this dungeon");
}

bool Joiner::Ours(const std::string& name, const std::string& scene) {
    Visit(scene);
    std::optional<std::uint8_t> held_by;
    for (const Pending& p : pending_) {
        if (p.name == name && (p.held || p.late) && p.scene == scene) {
            held_by = p.player;
        }
    }
    std::erase_if(pending_, [&](const Pending& p) { return p.name == name; });
    if (joined_.contains(name) || done_.contains(name)) {
        return false;  // we only joined it, or sent it already
    }
    if (held_by) {
        // Row 176: player N's start of it was held for us (we were not near); our game started it as we came
        // in. It is theirs, late here: not sent (it would come back to them as a second start).
        done_.insert(name);
        joined_.insert_or_assign(name, *held_by);
        notes_.push_back("our game started the story cutscene " + name + ", which player " +
                         std::to_string(*held_by) + " started here earlier (held for us): theirs, not sent");
        return false;
    }
    done_.insert(name);
    return true;
}

std::string Joiner::Why(const Pending& p, const Here& here, bool played) const {
    if (!here.scene.empty() && p.scene != here.scene) {
        return "we are in another scene";
    }
    if (done_.contains(p.name)) {
        return "it played here already this visit";
    }
    if (played) {
        return "this save has it played already";
    }
    if (!p.starter) {
        return "where they are is not known";
    }
    if (here.link) {
        const float dx = (*here.link)[0] - (*p.starter)[0];
        const float dy = (*here.link)[1] - (*p.starter)[1];
        const float dz = (*here.link)[2] - (*p.starter)[2];
        const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d > kRoomM) {
            char text[64];
            std::snprintf(text, sizeof text, "too far: %.0f m from them", d);
            return text;
        }
        if (!here.dungeon && StackedScene(here.scene) && std::fabs(dy) > kJoinRiseM) {
            // Report 200: on another level of the fortress (a floor between us): its warp would move our Link
            // through it.
            char text[64];
            std::snprintf(text, sizeof text, "too far: %.0f m %s them", std::fabs(dy), dy > 0 ? "above" : "below");
            return text;
        }
        if (here.dungeon) {
            // Never from another room of a dungeon: it is not loaded here.
            if (p.room && here.room) {
                if (*p.room != *here.room) {
                    return "they are in another room of this dungeon";
                }
            } else if (d > kNoRoomM) {
                return "their room in this dungeon is not known (no room table: make the puppet pack again)";
            }
        }
    }
    if (!here.can_start || !here.link || here.scene.empty()) {
        const std::uint64_t from = p.near_us != 0 ? p.near_us : p.at_us;
        return here.now_us >= from + kJoinUs ? "our game was busy for 3 s" : "wait";
    }
    return "";
}

std::vector<std::string> Joiner::TakeNotes() {
    std::vector<std::string> out;
    out.swap(notes_);
    return out;
}

std::span<const Need> Needs(std::string_view name) {
    // Saria's gift: after the Deku Tree's last scene, or once the Kokiri at
    // the forest exit has stepped aside (a randomizer's open forest).
    static constexpr Need kSariaGift[] = {
        {0xebaec07fu, true, "HavePlayedEvent.Dm_Kokiri_0140"},
        {0xe5dc5674u, false, "KokiriForest_Npc_Kokiri_007_Child_Blocker_00"},
    };
    if (name == "Dm_Kokiri_0150") {
        return kSariaGift;
    }
    return {};
}

std::uint32_t EndHash(std::string_view name) {
    return coop::protocol::flag_hash(name);
}

void SkipTogether::Visit(const std::string& scene) {
    if (scene.empty() || scene == scene_) {
        return;
    }
    scene_ = scene;
    own_.reset();
    joins_.clear();
}

void SkipTogether::Sent(const std::string& name, std::uint64_t now_us) {
    own_ = Own{name, EndHash(name), now_us, false};
}

void SkipTogether::Joined(std::uint8_t player, const std::string& name, std::uint64_t now_us) {
    const std::uint32_t hash = EndHash(name);
    std::erase_if(joins_, [&](const Join& j) { return j.hash == hash; });
    Join j;
    j.player = player;
    j.name = name;
    j.hash = hash;
    j.at_us = now_us;
    joins_.push_back(std::move(j));
}

void SkipTogether::Ended(std::uint8_t player, std::uint32_t hash, std::uint8_t bits, std::uint64_t now_us) {
    for (Join& j : joins_) {
        if (j.player == player && j.hash == hash && j.end_us == 0) {
            j.end_us = now_us;
            notes_.push_back("player " + std::to_string(player) + "'s " + j.name + " ended in their game" +
                             ((bits & 1) != 0 ? " (skipped)" : "") + ": ours is skipped while it runs");
            return;
        }
    }
    // Not joined from that player (our own start of it, another name, a scene change): nothing to skip.
}

std::vector<std::string> SkipTogether::TakeNotes() {
    return std::exchange(notes_, {});
}

void Sayer::Visit(const std::string& scene) {
    if (scene.empty() || scene == scene_) {
        return;
    }
    scene_ = scene;
    starts_.clear();
}

void Sayer::Sent(const std::string& name, std::optional<Vec3> place, std::uint64_t now_us) {
    // Our game runs one event at a time: the others are over, and only a fight goes on after its event.
    std::erase_if(starts_, [&](const Start& s) { return s.name == name || FightOf(s.name) == nullptr; });
    Start s;
    s.name = name;
    s.place = place;
    s.at_us = now_us;
    s.say_at = now_us + kRepeatUs;  // (the DUNGEON_EVENT was the first word)
    Add(std::move(s));
}

void Sayer::Joined(const std::string& name, std::uint8_t from, std::optional<Vec3> place, std::uint64_t now_us) {
    if (FightOf(name) == nullptr ||
        std::any_of(starts_.begin(), starts_.end(), [&](const Start& s) { return s.name == name; })) {
        return;  // over with its event; or kept already
    }
    Start s;
    s.name = name;
    s.place = place;
    s.at_us = now_us;
    s.from = from;
    s.silent = true;
    s.heard_us = now_us;
    Add(std::move(s));
}

void Sayer::Heard(const std::string& name, const std::string& scene, std::uint64_t now_us) {
    if (scene != scene_) {
        return;
    }
    for (Start& s : starts_) {
        if (s.name == name && s.from != 0) {
            s.silent = true;
            s.heard_us = now_us;
        }
    }
}

void Sayer::Add(Start s) {
    for (Start& other : starts_) {
        other.running = false;
    }
    if (starts_.size() >= kSaidMax) {
        notes_.push_back("our " + starts_.front().name + " is not said again any more (" + std::to_string(kSaidMax) +
                         " newer starts in this scene)");
        starts_.erase(starts_.begin());
    }
    starts_.push_back(std::move(s));
}

std::optional<Sayer::Say> Sayer::Tick(std::optional<bool> running, std::optional<Vec3> link, bool others,
                                      std::uint64_t now_us,
                                      const std::function<std::optional<bool>(std::uint32_t)>& flag) {
    if (starts_.empty() || !running) {
        return std::nullopt;
    }
    if (Start& s = starts_.back(); s.running) {
        if (*running) {
            s.ran = true;
        } else if (s.ran) {
            s.running = false;
        } else if (now_us - s.at_us > kRunWaitUs) {
            starts_.pop_back();  // it never ran here
        }
    }
    std::erase_if(starts_, [&](Start& s) {
        const StoryFight* fight = FightOf(s.name);
        if (fight == nullptr) {
            return !s.running;  // over with its event
        }
        const std::optional<bool> over = flag(fight->end);
        s.known = over.has_value();
        return over.value_or(false);
    });
    Start* due = nullptr;
    for (Start& s : starts_) {
        if (!s.place) {
            s.place = link;
        }
        if (s.silent) {
            if (now_us < s.heard_us + kTakeOverUs + self_ * kTakeOverRankUs) {
                continue;
            }
            s.silent = false;
            s.say_at = now_us;
            notes_.push_back("nobody says player " + std::to_string(s.from) + "'s " + s.name +
                             " any more: our game says it on");
        }
        if (s.place && (s.running || s.known) && now_us >= s.say_at && (due == nullptr || s.say_at < due->say_at)) {
            due = &s;
        }
    }
    if (due == nullptr || !others) {
        return std::nullopt;
    }
    due->say_at = now_us + (due->running ? kRepeatUs : kStayUs);
    ++due->count;
    return Say{due->name, *due->place, due->running, due->count};
}

std::vector<std::string> Sayer::TakeNotes() {
    return std::exchange(notes_, {});
}

bool OnFromEnv(std::string_view text) {
    return text != "0";
}

} // namespace CoopSharedScenes
