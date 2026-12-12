// test-owner-fix-revert-proof-0141: the owner8 minimap rule held through SystemActorAt (the wrap's decision, moved out
// of coop_event_run_module.cpp unchanged). Red when the system actors' pause is taken out.
#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <string>

#include "coop_event_run.h"

using namespace CoopEventRun;

TEST_CASE("owner fix revert proof: fix-owner8-minimap-3, a system actor's event keeps the game's pause, others not") {
    const std::uint64_t ui = 0x1000, npc = 0x2000, text_ui = 0x9000, text_npc = 0xa000;
    const ReadFn read = [&](std::uint64_t a, void* out, std::size_t n) {
        const auto put = [&](const char* s) {
            std::memset(out, 0, n);
            std::memcpy(out, s, std::strlen(s));
            return true;
        };
        if (a == ui + addr::kActorNameText && n == 8) return std::memcpy(out, &text_ui, 8), true;
        if (a == npc + addr::kActorNameText && n == 8) return std::memcpy(out, &text_npc, 8), true;
        if (a == text_ui) return put("UISystemActor");
        if (a == text_npc) return put("Npc_Kokiri_005");
        return false;
    };
    std::string name;
    CHECK(SystemActorAt(read, ui, &name));
    CHECK(name == "UISystemActor");
    CHECK_FALSE(SystemActorAt(read, npc, &name));
    CHECK_FALSE(SystemActorAt(read, 0x3000, &name));  // (name not read: refused as before)
    CHECK_FALSE(SystemActorAt(read, 0, &name));
}
