// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage: the pots (lichii/hook/coop_rogue_pots.h) as a feature of the run (coop_rogue_feature_list.cpp).
#pragma once

#include "coop_rogue_features.h"

namespace CoopRoguePotsGame {

CoopRogueFeatures::Feature Line();
// How many of this run's pots our player broke (the module's thread, as every call of a feature).
unsigned BrokenByMe();
// How many powers of a pot he set off.
unsigned PowerTaken();

}  // namespace CoopRoguePotsGame
