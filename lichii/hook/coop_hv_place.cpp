// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_hv_place.h"

namespace CoopHvPlace {

namespace proto = coop::protocol;

std::string FloorsFlag(std::size_t row) {
    if (row >= proto::kHvPlaces.size()) return {};
    return "DungeonInfo." + std::string(proto::kHvPlaces[row].scene) + ".EnteredFloorBit";
}

std::string GiveUpLine(std::string_view name, bool host) {
    return "Heroes vs Villains: could not move you to " + std::string(name) +
           (host ? ": go there yourself; the others are sent there" : ": /teleport to the host");
}

std::string RoundOutsideLine(std::string_view place, std::string_view scene, std::string_view name) {
    if (place.empty() || scene.empty() || scene == place) return {};
    return "round: this setup's rounds are played in " + std::string(name) + ": go there first";
}

void Mover::Setup(const proto::HvSetup& s, bool host) {
    if (s.stage != proto::HvStage::started || s.scene.empty() || !proto::hv_place_row(s.scene)) {
        target_.reset();
        return;
    }
    if (done_ && *done_ == s.number) return;                         // moved (or given up) for this setup already
    if (target_ && target_->number == s.number) return;               // (the same setup told again)
    target_ = Target{s.number, s.scene, s.start, host};
    tries_ = 0;
    asked_ = taken_ = false;
    settled_since_.reset();
}

void Mover::NewSession() {
    target_.reset();
    done_.reset();
}

void Mover::Drop() {
    target_.reset();
    asked_ = taken_ = false;
    settled_since_.reset();
}

void Mover::Finish() {
    if (target_) done_ = target_->number;
    target_.reset();
    asked_ = taken_ = false;
    settled_since_.reset();
}

Mover::Step Mover::Frame(const Facts& f) {
    Step out;
    if (!target_) return out;
    const std::string n = "#" + std::to_string(target_->number);
    if (!f.in_play) {
        settled_since_.reset();
        if (asked_ && !taken_) {
            taken_ = true;
            out.log.push_back("hv place: " + n + " taken (loading)");
        }
        return out;
    }
    if (f.scene == target_->scene) {
        out.log.push_back("hv place: " + n + (asked_ || taken_ ? " arrived in " : " already in ") + target_->scene);
        Finish();
        return out;
    }
    if (f.busy || !f.link) {
        settled_since_.reset();
        if (!asked_) return out;
    } else if (!settled_since_) {
        settled_since_ = f.now_ms;
    }
    if (asked_) {
        if (f.now_ms - asked_ms_ < kWaitMs) return out;
        asked_ = taken_ = false;   // not there in time: once settled, again (or give up)
        if (tries_ >= kTries) {
            const auto row = proto::hv_place_row(target_->scene);
            const std::string name = row ? std::string(proto::kHvPlaces[*row].name) : target_->scene;
            out.log.push_back("hv place: " + n + " not moved to " + target_->scene + " after " +
                              std::to_string(tries_) + " tries (in " + (f.scene.empty() ? "?" : f.scene) + ")");
            out.chat = GiveUpLine(name, target_->host);
            Finish();
        }
        return out;
    }
    if (!settled_since_ || f.now_ms - *settled_since_ < kSettleMs) return out;
    ++tries_;
    asked_ = true;
    asked_ms_ = f.now_ms;
    out.ask = true;
    out.scene = target_->scene;
    out.start = target_->start;
    out.log.push_back("hv place: " + n + " asked " + target_->scene + " at " + target_->start + " (try " +
                      std::to_string(tries_) + " of " + std::to_string(kTries) + ", from " + f.scene + ")");
    return out;
}

Mover::Step Mover::Refused(std::string_view why) {
    Step out;
    if (!target_) return out;
    const auto row = proto::hv_place_row(target_->scene);
    const std::string name = row ? std::string(proto::kHvPlaces[*row].name) : target_->scene;
    out.log.push_back("hv place: #" + std::to_string(target_->number) + " not asked: " + std::string(why));
    out.chat = GiveUpLine(name, target_->host);
    Finish();
    return out;
}

}  // namespace CoopHvPlace
