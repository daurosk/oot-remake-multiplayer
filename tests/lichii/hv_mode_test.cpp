// SPDX-License-Identifier: GPL-3.0-or-later
// CoopHvMode: the host's Heroes vs Villains settings, the host's for a guest; design-hv-setup-menu-0144: "on" stages the
// mode, it is in force only once the server says the host's Start went through (HV_SETUP, started).
#include <doctest/doctest.h>

#include "coop_hv_mode.h"
#include "coop_race_mode.h"

TEST_CASE("heroes villains mode: off outside a session, staged until started, guests follow the host") {
    namespace m = CoopHvMode;
    namespace proto = coop::protocol;
    const auto started = [](std::uint32_t n) { m::OnSetup(proto::HvSetup{proto::HvStage::started, n, 0, {}, {}}); };
    proto::HvSettings mine;
    mine.on = true;
    mine.villains = 3;
    m::SetChoice(mine);
    CHECK_FALSE(m::InForce().on);  // no session
    started(1);  // (outside a session: not taken)
    CHECK(m::Stage() == proto::HvStage::off);
    m::OnWelcomed(true);
    CHECK(m::Wanted() == mine);  // staged: what the host sends
    proto::HvSettings in_force = mine;
    in_force.on = false;
    CHECK(m::InForce() == in_force);  // the values, the mode not in force
    CHECK(proto::hv_settings_of(m::AsSettings()) == mine);  // the wish goes to the server: on
    CHECK(m::SidesOpen());  // staged: sides are picked before the Start (it needs a Villain)
    started(1);
    CHECK(m::Stage() == proto::HvStage::started);
    CHECK(m::SetupNumber() == 1);
    CHECK(m::InForce() == mine);
    mine.rounds = true;
    m::SetChoice(mine);  // a change while hosting counts at once
    CHECK(m::InForce().rounds);
    m::OnSetup(proto::HvSetup{proto::HvStage::staged, 1, 0, {}, {}});  // the host's Stop
    CHECK_FALSE(m::InForce().on);
    CHECK(m::Wanted().on);
    m::OnLeft();
    CHECK(m::Stage() == proto::HvStage::off);
    m::OnWelcomed(false);  // a guest, not told yet: off
    CHECK_FALSE(m::InForce().on);
    proto::HvSettings host;
    host.on = true;
    host.friendly_fire = true;
    CHECK_FALSE(m::SidesOpen());  // a guest, not told yet
    m::OnHostSettings(proto::hv_setting_entries(host));
    CHECK(m::Wanted() == host);
    CHECK_FALSE(m::InForce().on);
    CHECK(m::SidesOpen());  // a guest in a staged setup (told no stage): picks its side too
    started(4);
    CHECK(m::InForce() == host);
    // A rejoin (CoopModShare: disconnected -> OnLeft, reconnected -> OnWelcomed): the admit's HV_SETUP and the host's
    // MOD_SETTINGS come again and are taken, so the mode runs for the rejoiner as for the rest.
    m::OnLeft();
    CHECK_FALSE(m::InForce().on);
    m::OnWelcomed(false);
    started(4);
    m::OnHostSettings(proto::hv_setting_entries(host));
    CHECK(m::Stage() == proto::HvStage::started);
    CHECK(m::InForce() == host);
    m::OnHosting();  // the host left: we keep what the session had until we change it
    CHECK(m::InForce() == host);
    CHECK(m::Choice() == host);
    CHECK(m::OwnKey({"coop", "hv_villains", "2"}));
    CHECK(m::OwnKey({"coop", "heroes_villains", "on"}));
    CHECK_FALSE(m::OwnKey({"coop", "race", "on"}));
    CHECK_FALSE(m::OwnKey({"mymod", "hv_villains", "2"}));
    m::OnLeft();
    CHECK_FALSE(m::InForce().on);
    CHECK(m::Choice() == mine);  // alone again: our own choice, not the old host's (Trial of Courage's Start reads it)
    m::OnWelcomed(true, true);   // the link was only lost: the session's values go on
    CHECK(m::Wanted() == host);
    m::OnLeft();
    m::OnWelcomed(true);  // a new session of ours: our own choice
    CHECK(m::Wanted() == mine);
    m::OnLeft();
    CoopRaceMode::SetChoice(true);  // a host with both chosen races: the mode stays off
    CoopRaceMode::OnWelcomed(true);
    m::SetChoice(mine);
    m::OnWelcomed(true);
    started(5);
    CHECK_FALSE(m::InForce().on);
    CHECK_FALSE(m::Wanted().on);
    CHECK_FALSE(m::SidesOpen());  // a race: no sides
    CoopRaceMode::OnWelcomed(false);  // (the other tests see no race)
    CoopRaceMode::SetChoice(false);
    m::OnLeft();
}

// audit-solo-works-0152: a race session that ends (Leave, the host closed) leaves no race in force: solo has no session.
TEST_CASE("race mode: off once the session is over, back on a reconnect") {
    namespace r = CoopRaceMode;
    r::SetChoice(false);
    r::OnWelcomed(false);
    r::OnHostSettings({{"coop", "race", "on"}});   // a guest of a race
    CHECK(r::InForce());
    r::OnLeft();   // the host closed
    CHECK_FALSE(r::InForce());
    r::OnRejoined();   // the same session again
    CHECK(r::InForce());
    r::OnLeft();
    r::SetChoice(true);
    r::OnWelcomed(true);   // our own race, hosted
    CHECK(r::InForce());
    r::OnLeft();   // Leave: solo again, the choice kept for the next Host
    CHECK_FALSE(r::InForce());
    CHECK(r::Choice());
    r::SetChoice(false);   // (the other tests see no race)
}
