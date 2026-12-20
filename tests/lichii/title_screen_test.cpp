// Tests for the title screen flag (lichii/hook/coop_title_screen.h, fix-regress-lichii-0144): play never stays the
// title when the screen's destructor event is missed.
#include <doctest/doctest.h>

#include "coop_title_screen.h"

TEST_CASE("title screen: a load from the title that ends is play, even with the destructor's event missed (fix-regress-lichii-0144)") {
    CoopTitleScreen::Flag f;
    f.Screen(true);
    CHECK(f.Lives());
    // A page of the title (Options) only hides it: no load, still the title.
    CHECK_FALSE(f.LoadEnd());
    CHECK(f.Lives());
    // Continue: the load starts, the destructor's event never comes; the load's end ends the title.
    // (Before the fix: the flag stayed true into play.)
    f.LoadStart();
    CHECK(f.Lives());  // (inside the load: still the title's until the save is in)
    CHECK(f.LoadEnd());
    CHECK_FALSE(f.Lives());
    CHECK_FALSE(f.LoadEnd());  // once
}

TEST_CASE("title screen: the destructor's event first, or a load from play, changes nothing more (fix-regress-lichii-0144)") {
    CoopTitleScreen::Flag f;
    f.Screen(true);
    f.LoadStart();
    f.Screen(false);  // the destructor's event as the load starts
    CHECK_FALSE(f.LoadEnd());
    CHECK_FALSE(f.Lives());
    // A load in play (the System menu's Load, Game Over's Try Again): not the title before, nothing to end.
    f.LoadStart();
    CHECK_FALSE(f.LoadEnd());
    CHECK_FALSE(f.Lives());
    // Back to the title: a new screen forgets an older load's mark.
    f.LoadStart();
    f.Screen(true);
    CHECK_FALSE(f.LoadEnd());
    CHECK(f.Lives());
}
