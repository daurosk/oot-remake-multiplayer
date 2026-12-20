// fix-regress-lichii-0144: whether the game's UITitleScreen lives (CoopSave::TitleScreen), with a second sure sign of
// its end besides its deleting destructor (HOS_COOP_TITLE_GONE).
//
// A file picked on the title (Continue, Load, New Game, a host's save) unloads the screen as its load starts
// (CloseTitle.module) and the game's own load nodes say so (patch 0024: CoopSave::NoteGameSaveLoad). A save load that
// starts while the screen lives and ends is therefore a file loaded into play: the screen is gone even if its
// destructor's event never came. Before, the only fallback ran on the pad path (CoopTitle OnPadRun) and play could count
// as the title (no samples sent, race not in game, NG+ taken as on the title).
// Any thread (atomics): the title's calc thread sets it, the game thread's load nodes end it, any thread reads it.
#pragma once

#include <atomic>

namespace CoopTitleScreen {

class Flag {
public:
    // The screen's set-up (true) or its deleting destructor (false). Either forgets a load seen meanwhile.
    void Screen(bool lives) {
        lives_.store(lives);
        load_.store(false);
    }
    // The game starts loading a save: from the title when the screen lives now.
    void LoadStart() { load_.store(lives_.load()); }
    // The save is in. True when this ended the screen (a load from the title whose destructor event was missed).
    bool LoadEnd() {
        if (!load_.exchange(false)) return false;
        return lives_.exchange(false);
    }
    bool Lives() const { return lives_.load(); }

private:
    std::atomic<bool> lives_{false};
    std::atomic<bool> load_{false};
};

}  // namespace CoopTitleScreen
