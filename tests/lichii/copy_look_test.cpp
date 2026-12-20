// SPDX-License-Identifier: GPL-3.0-or-later
// rca-copy-hidden-torchslug-0144: the look line of a held copy (lichii/hook/coop_copy_look.h).
#include <doctest/doctest.h>

#include <string>

#include "coop_copy_look.h"

using namespace CoopCopyLook;

TEST_CASE("rca-copy-hidden-torchslug-0144: a held TorchSlug copy with bit 17 says its LOD tier, slots and distances") {
    Look l;
    l.name = "Enemy_TorchSlug";
    l.owner = 2;
    l.state = 4;
    l.requests = 0x28000;
    l.lod = 0x0140;
    l.flags4a8 = 0x00800000;
    l.slot_count = 2;
    l.slot_flags = {0x0a, 0x08};
    l.link = Vec3{0.0f, 0.0f, 0.0f};
    l.owner_place = Vec3{38.0f, 0.0f, 0.0f};
    l.place = Vec3{38.0f, 0.0f, 0.1f};
    l.spectate_offset = Vec3{35.0f, 0.0f, 0.0f};
    l.in_view = true;
    const std::string t = Text(l);
    CHECK(t == "coop: awake: look 'Enemy_TorchSlug' of player 2: requests 0x28000 (LOD tier bit 17), lod 0x0140, "
               "anim slots 2 [0a 08], state 4, 4a8 0x00800000, 38.0 m from our Link, 3.0 m from the watched player "
               "(spectating), ours 0.1 m from the owner's, in view");
}

TEST_CASE("rca-copy-hidden-torchslug-0144: nothing read says so, no LOD tier word without bit 17") {
    Look l;
    l.name = "Enemy_Moblin";
    l.owner = 3;
    l.requests = 0x8000;
    const std::string t = Text(l);
    CHECK(t.find("requests 0x8000, lod not read, no anim player, state 0") != std::string::npos);
    CHECK(t.find("our Link not read") != std::string::npos);
    CHECK(t.find("LOD tier") == std::string::npos);
    CHECK(t.ends_with("out of view"));
}

TEST_CASE("rca-copy-hidden-torchslug-0144: the gate: spectating or bit 17, once per copy per 3 s, 40 a scene") {
    Gate g;
    // Standing, no bit 17: never (a held Moblin while we play says nothing).
    CHECK_FALSE(g.Want(0x10, false, 0x8000u, "Trial", 0));
    CHECK_FALSE(g.Want(0x10, false, std::nullopt, "Trial", 0));
    // Bit 17 standing: yes, then not again before kEveryUs.
    CHECK(g.Want(0x20, false, 0x28000u, "Trial", 0));
    CHECK_FALSE(g.Want(0x20, false, 0x28000u, "Trial", kEveryUs - 1));
    CHECK(g.Want(0x20, false, 0x28000u, "Trial", kEveryUs));
    // Spectating: any held copy.
    CHECK(g.Want(0x30, true, 0x0u, "Trial", 0));
    // The scene cap.
    int said = 3;
    for (std::uint64_t a = 0x100; a < 0x100 + 2 * kPerScene; ++a) {
        said += g.Want(a, true, std::nullopt, "Trial", 10 * kEveryUs) ? 1 : 0;
    }
    CHECK(said == kPerScene);
    // A new scene starts over.
    CHECK(g.Want(0x100, true, std::nullopt, "Field", 10 * kEveryUs));
}
