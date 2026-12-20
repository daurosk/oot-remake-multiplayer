// SPDX-License-Identifier: GPL-3.0-or-later
// fix-charsel-black-screen-0144: each step of a Character Select swap in the log, and a line while his field swap
// waits for our new Link (owner 12-15: a black screen after a pick, the log naming no step).
//
// OoT Character Select (snaildev99, MIT) swaps the player's character in two ways. Inside the - menu, the page makes
// the player again as it closes. Or, with CharacterMenu_FieldSwapPending set, at the menu's close (his
// Sequence/MinusMenuToMain.module.ainb): his CharacterFade_00 screen fades to black, a SceneTransition pause, the
// game's SceneRequestCreateResidentActors (IsWaitBaseProcRequestEmpty) and WaitCreateActor, the pause let go, the fade
// out. While that waits, the screen is black. This watches his four values, the pick and whether the game has a Link of
// ours, and says each change; with the field swap set and no Link of ours for kWaitMs, one line, then every kAgainMs.
//
// Logic only: the hook (coop_hook.cpp) gives the reads; tests/lichii/charsel_swap_watch_test.cpp drives it.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace CoopCharselSwapWatch {

struct Values {
    // His values (nothing: no such flag, no mod).
    std::optional<std::int32_t> field_swap, page_open, keep_camera, pick;
    bool link = false;   // the game has a Link of ours this frame
};

inline constexpr std::uint64_t kWaitMs = 10000;
inline constexpr std::uint64_t kAgainMs = 30000;

class Watch {
public:
    std::vector<std::string> Frame(const Values& v, std::uint64_t now_ms) {
        std::vector<std::string> out;
        if (!v.field_swap) {   // no mod: nothing
            last_.reset();
            wait_since_ms_ = 0;
            return out;
        }
        const auto key = std::make_tuple(v.field_swap, v.page_open, v.keep_camera, v.pick, v.link);
        if (!last_ || *last_ != key) {
            if (last_) out.push_back("characters: swap step: " + Text(v));
            last_ = key;
        }
        const bool waiting = *v.field_swap != 0 && !v.link;
        if (!waiting) {
            if (wait_since_ms_ != 0 && said_ms_ != 0) {
                out.push_back("characters: Character Select's field swap: our Link is there again after " +
                              std::to_string((now_ms - wait_since_ms_) / 1000) + " s");
            }
            wait_since_ms_ = said_ms_ = 0;
            return out;
        }
        if (wait_since_ms_ == 0) wait_since_ms_ = now_ms == 0 ? 1 : now_ms;
        const std::uint64_t waited = now_ms - wait_since_ms_;
        if (waited >= kWaitMs && (said_ms_ == 0 || now_ms - said_ms_ >= kAgainMs)) {
            said_ms_ = now_ms;
            out.push_back("characters: Character Select's field swap has waited " + std::to_string(waited / 1000) +
                          " s for the game to make our Link (" + Text(v) +
                          "): the screen stays black until it does");
        }
        return out;
    }

    static std::string Text(const Values& v) {
        const auto n = [](const std::optional<std::int32_t>& x) { return x ? std::to_string(*x) : std::string("?"); };
        return "FieldSwapPending " + n(v.field_swap) + ", IsPageOpen " + n(v.page_open) + ", KeepUICamera " +
               n(v.keep_camera) + ", pick " + n(v.pick) + ", our Link " + (v.link ? "yes" : "no");
    }

private:
    using Key = std::tuple<std::optional<std::int32_t>, std::optional<std::int32_t>, std::optional<std::int32_t>,
                           std::optional<std::int32_t>, bool>;
    std::optional<Key> last_;
    std::uint64_t wait_since_ms_ = 0;
    std::uint64_t said_ms_ = 0;
};

} // namespace CoopCharselSwapWatch
