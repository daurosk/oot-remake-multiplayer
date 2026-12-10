// SPDX-License-Identifier: GPL-3.0-or-later
// CoopHvMode: the host's Heroes vs Villains settings, in force at once while it hosts, the host's for a guest.
#include <doctest/doctest.h>

#include "coop_hv_mode.h"
#include "coop_race_mode.h"

TEST_CASE("heroes villains mode: off outside a session, the host's choice at once, guests follow the host") {
    namespace m = CoopHvMode;
    namespace proto = coop::protocol;
    proto::HvSettings mine;
    mine.on = true;
    mine.villains = 3;
    m::SetChoice(mine);
    CHECK_FALSE(m::InForce().on);  // no session
    m::OnWelcomed(true);
    CHECK(m::InForce() == mine);
    mine.rounds = true;
    m::SetChoice(mine);  // a change while hosting counts at once
    CHECK(m::InForce().rounds);
    CHECK(proto::hv_settings_of(m::AsSettings()) == mine);
    m::OnLeft();
    m::OnWelcomed(false);  // a guest, not told yet: off
    CHECK_FALSE(m::InForce().on);
    proto::HvSettings host;
    host.on = true;
    host.friendly_fire = true;
    m::OnHostSettings(proto::hv_setting_entries(host));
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
    CoopRaceMode::SetChoice(true);  // a host with both chosen races: the mode stays off
    CoopRaceMode::OnWelcomed(true);
    m::SetChoice(mine);
    m::OnWelcomed(true);
    CHECK_FALSE(m::InForce().on);
    CoopRaceMode::OnWelcomed(false);  // (the other tests see no race)
    CoopRaceMode::SetChoice(false);
    m::OnLeft();
}
