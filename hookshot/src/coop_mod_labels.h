// SPDX-License-Identifier: GPL-3.0-or-later
// The code mods' labels (mod API v5, coop_mod_api.h label_set; design-mod-balloon-text-api): from the mods' labels
// (CoopModPlugins::Host::Labels) and their world points placed by the camera (CoopHook::PlaceNow), the spots the one
// Balloons::Step shows after the players' tags (CoopNativeTags::PlanParts), what became of each label and why, and
// the log lines. Pure: no game access (tests/hookshot/mod_labels_test.cpp). NativeTags (coop_hookshot.cpp) runs it on
// the game's calc thread.
#pragma once

#include "coop_mod_plugins.h"
#include "coop_native_tags.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace CoopPuppet {
class Guest;
}

namespace CoopModLabels {

// Why a label is not shown (the log's words, "hidden (<why>)"). Hidden, not dropped: it shows again by itself.
inline constexpr const char* kOffPicture = "off the picture";
inline constexpr const char* kBehind = "behind the camera";
inline constexpr const char* kMenu = "menu";
inline constexpr const char* kEvent = "event";
inline constexpr const char* kGameOver = "game over";
inline constexpr const char* kNoCamera = "no camera";
inline constexpr const char* kTitleOrLoad = "title or load";
inline constexpr const char* kOverCap = "over the cap";
inline constexpr const char* kInHud = "in the HUD";
// Dropped (Host::DropLabels / the gone list): the mod sets it again when it wants it.
inline constexpr const char* kSceneChange = "scene change";
inline constexpr const char* kActorGone = "actor gone";   // (API v6) its actor left the game

// (API v6, label_set_actor) The labels that follow an actor. Once a step with at least one: ONE walk of the game's live
// actor list (CoopFairy::WalkActors); a label's actor must be on it, present (state 4) and, from the first step it was
// found, keep the actor id read then (actor + 0x18, the id the game's own ActorLink compares). Only then is its place
// read (actor + 0x31c) and the label put at place + height on y. Any check failing (or never on the list): the label
// is gone. An actor's memory is never read unless this step's walk found it. The calc thread (or a test).
class Follow {
public:
    // Puts each actor label of `labels` at its actor's place; the labels whose actor is gone are taken out of
    // `labels` and returned (the caller drops them, kActorGone). Labels with no actor are left as they are.
    std::vector<CoopModPlugins::Label> Step(CoopPuppet::Guest& guest, std::uint64_t main_base,
                                            std::vector<CoopModPlugins::Label>& labels);
    std::size_t kept() const { return kept_.size(); }   // (tests) the actor ids kept

private:
    struct Kept {
        std::uint64_t serial = 0;   // the label it was read for (a slot set again starts again)
        std::uint32_t id = 0;
    };
    std::map<std::pair<std::size_t, std::uint32_t>, Kept> kept_;
};

// One label's state: "" shown, else why it is hidden.
using State = std::string;

struct Plan {
    std::vector<CoopNativeTags::Spot> spots;   // for Balloons::Step, nearest first
    std::vector<std::size_t> label_of;         // spots[i] is labels[label_of[i]]
    std::vector<State> state;                  // one per label: "" = handed to the step (its fate decides)
};
// `hide`: a reason that hides every label this step (in the order title or load, menu, event, no camera), else
// nullptr. `placed`: one per label, {x, y, depth} in the picture's pixels or nothing (behind the camera). Ties in
// depth keep the labels' order (load order, then slot).
Plan PlanLabels(const std::vector<CoopModPlugins::Label>& labels,
                const std::vector<std::optional<std::array<float, 3>>>& placed, const char* hide);
// What the step did with the spots (Balloons::label_fates, one per spot; empty: no balloon screen, "title or load").
void TakeFates(Plan& plan, const std::vector<CoopNativeTags::LabelFate>& fates);

// The log: "mod <id>: label <slot> shown" / "... hidden (<why>)" on each change, at most one line a second per label
// (its newest state); "labels: N shown, M over the cap" when either number changes, at most once a second. The
// caller adds "coop: ".
class Log {
public:
    static constexpr std::uint64_t kEveryMs = 1000;
    // `gone` (taken away since the last call) first, then the labels now and their states (one each).
    std::vector<std::string> Update(const std::vector<CoopModPlugins::LabelGone>& gone,
                                    const std::vector<CoopModPlugins::Label>& labels,
                                    const std::vector<State>& state, std::uint64_t now_ms);
    // Nothing left to say: every label logged as gone and the counts said as 0.
    bool Idle() const { return entries_.empty() && said_shown_ == 0 && said_over_ == 0; }

private:
    struct Entry {
        std::string mod_id;
        std::optional<State> said;   // the state the log last gave (none yet)
        State want;
        bool gone = false;
        std::uint64_t said_ms = 0;
    };
    std::map<std::pair<std::size_t, std::uint32_t>, Entry> entries_;
    std::size_t said_shown_ = 0, said_over_ = 0;
    std::optional<std::uint64_t> summary_ms_;
};

}  // namespace CoopModLabels
