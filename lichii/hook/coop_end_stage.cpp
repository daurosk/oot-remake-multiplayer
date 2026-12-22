// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_end_stage.h"

#include <algorithm>

namespace CoopEndStage {

Stage Follow(std::string_view scene, bool ganondorf_dead, bool ganon_dead, bool party_on_field) {
    const bool past_him = scene == kEscape || (scene == kCastle && ganondorf_dead);
    if (!past_him || ganon_dead) return Stage::none;
    // fix/final-follow-off-0152: the follow onto the last field is off. Its scene change skips the last gate's own
    // event, the only setter of the escape's quest to Complete (coop_end_stage.h); until a follower arrives with that
    // result, everyone finishes their own escape, as before 0.15.2.
    (void)party_on_field;
    return scene == kCastle ? Stage::escape : Stage::none;
}

std::string_view Follower::NewVisit() {
    const std::string_view asked = asked_scene_;
    Reset();
    return asked;
}

Follower::Step Follower::Tick(const Local& local, std::uint64_t now_us) {
    Step out;
    if (!local.scene) {
        out.drop = NewVisit();  // loading: the scene after it is a new visit
        return out;
    }
    if (scene_ != *local.scene) {
        out.drop = NewVisit();
        scene_ = *local.scene;
        ran_before_ = local.death_ran;
    }
    ran_before_ = ran_before_ && local.death_ran;  // a new fight began since: its death is this visit's
    const Stage stage = Follow(scene_, local.ganondorf_dead, local.ganon_dead, local.party_on_field);
    if (stage == Stage::none) {
        // The host loaded a save (he is alive again), or the player on the last field left it: nothing to follow.
        out.drop = asked_scene_.empty() ? out.drop : asked_scene_;
        since_ = free_since_ = asked_ = 0;
        asked_scene_ = {};
        said_ = false;
        return out;
    }
    const std::string_view target = stage == Stage::field ? kField : kEscape;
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
        } else if (stage == Stage::escape && local.hitter_watching && now - since_ < kDeathSceneUs) {
            wait = "the final hitter's death scene plays";
        } else if (stage == Stage::field && now - free_since_ < kSettleUs) {
            return out;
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
    asked_scene_ = target;
    out.ask = true;
    out.give_set = scene_ == kCastle;
    out.scene = target;
    out.start = stage == Stage::field ? kFieldStart : kEscapeStart;
    out.log = "end stage: following the party to " + std::string(target) +
              (stage == Stage::field ? " (a party member stands there)" : " (Ganondorf was beaten by the group)");
    return out;
}

} // namespace CoopEndStage
