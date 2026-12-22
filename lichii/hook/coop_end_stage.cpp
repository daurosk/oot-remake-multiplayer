// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_end_stage.h"

#include <algorithm>

namespace CoopEndStage {

Stage Follow(std::string_view scene, bool ganondorf_dead, bool ganon_dead) {
    return scene == kCastle && ganondorf_dead && !ganon_dead ? Stage::escape : Stage::none;
}

Follower::Step Follower::Tick(const Local& local, std::uint64_t now_us) {
    Step out;
    if (!local.scene) {
        Reset();  // loading: the scene after it is a new visit
        return out;
    }
    if (scene_ != *local.scene) {
        Reset();
        scene_ = *local.scene;
        ran_before_ = local.death_ran;
    }
    ran_before_ = ran_before_ && local.death_ran;  // a new fight began since: its death is this visit's
    if (Follow(scene_, local.ganondorf_dead, local.ganon_dead) == Stage::none) {
        since_ = free_since_ = asked_ = 0;  // (the host loaded a save: he is alive again)
        said_ = false;
        return out;
    }
    const std::uint64_t now = std::max<std::uint64_t>(now_us, 1);
    if (since_ == 0) since_ = now;

    const char* wait = nullptr;
    if (!local.free || local.death_may_run) {
        free_since_ = 0;
        wait = local.death_may_run ? "our own death event of him may run" : "an event, a menu or a downed Link";
    } else {
        if (free_since_ == 0) free_since_ = now;
        const bool own_way = local.boss_here || (local.death_ran && !ran_before_);
        if (own_way && now - free_since_ < kOwnWayUs) {
            wait = "our own Ganondorf's death takes us there";
        } else if (local.hitter_watching && now - since_ < kDeathSceneUs) {
            wait = "the final hitter's death scene plays";
        } else if (local.asking || (asked_ != 0 && now - asked_ < kAgainUs)) {
            return out;  // asked: the map change holds and tries by itself
        }
    }
    if (wait != nullptr) {
        if (!said_ && now - since_ >= kSayUs) {
            said_ = true;
            out.log = std::string("end stage: waiting (") + wait + ")";
        }
        return out;
    }
    asked_ = now;
    out.ask = true;
    out.log = "end stage: following the party to " + std::string(kEscape) + " (Ganondorf was beaten by the group)";
    return out;
}

} // namespace CoopEndStage
