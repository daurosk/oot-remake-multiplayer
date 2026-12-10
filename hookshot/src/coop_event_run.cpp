// design-pause-run-v2 phase 1: the pure parts of the event run (coop_event_run.h).
#include "coop_event_run.h"

namespace CoopEventRun {

bool IsMember(const ReadFn& read, std::uint64_t actor) {
    if (actor == 0 || !read) return true;
    std::uint64_t components = 0, event = 0, table = 0;
    if (!read(actor + addr::kComponents, &components, sizeof components)) return true;
    if (components == 0) return false;  // (no components: in no event, as the game's walk reads it)
    if (!read(components + addr::kEventComponent, &event, sizeof event)) return true;
    if (event == 0) return false;
    if (!read(event + addr::kEventTable, &table, sizeof table)) return true;
    if (table == 0) return false;
    for (const std::uint64_t slot : addr::kEventSlots) {
        std::uint64_t e = 0;
        if (!read(table + slot, &e, sizeof e)) return true;
        if (e != 0) return true;
    }
    return false;
}

bool SystemActorName(std::string_view actor_name) {
    constexpr std::string_view kSuffix = "SystemActor";
    return actor_name.size() >= kSuffix.size() &&
           actor_name.substr(actor_name.size() - kSuffix.size()) == kSuffix;
}

bool ReadActorName(const ReadFn& read, std::uint64_t actor, std::string* name) {
    std::uint64_t text = 0;
    char buf[64] = {};
    if (actor == 0 || !read || !read(actor + addr::kActorNameText, &text, sizeof text) || text == 0 ||
        !read(text, buf, sizeof buf - 1)) {
        return false;
    }
    if (name != nullptr) name->assign(buf);
    return true;
}

const std::array<std::string_view, kKeptCount>& KeptNames() {
    // reports/design-pause-run-v2-appendix.md A: the event names (RSDB EventSetting __RowId) of every row whose list
    // keeps the game's pause. The request wrap carries the event NAME (the arg's name at +0x1a90, as the game's
    // OneShotEventMemberRequestEventByEventName asks; event_owner.hpp free_ocarina_event matches the same column).
    static constexpr std::array<std::string_view, kKeptCount> kKept = {
        "DmF_SY_GameOver",                    // GameOver
        "DreamWorld_GameOver",                // GameOverNeedWaitStableAroundOnRestore (9 rows)
        "MiniGame_BombchuBowling_GameOver",
        "MiniGame_DampeRace_GameOver",
        "MiniGame_Diving_GameOver",
        "MiniGame_Fishing_GameOver",
        "MiniGame_Fishing_GameOver_Adult",
        "MiniGame_Fishing_GameOver_Child",
        "MiniGame_HitTarget_GameOver",
        "Minigame_FindOutCucco_GameOver",
        "MiniGame_ChoiceTreasure_GameOver",   // MiniGame_ChoiceTreasure_GameOver
        "FaroreWind",                         // FaroreWind
        "FaroreWindArrive",                   // FaroreWindArrive
        "Opening_LoadingKokiriForest",        // ChangeBancInEvent
        // fix-minimap-0140-3: a save's Continue boot event (the New Game's is Opening_LoadingKokiriForest above). Its
        // pauses refused left the HUD's minimap hidden all session (owner 0140-14: 2457/4885 refused, no minimap; New
        // Game, v3 and solo with the game's pause: shown). Kept for its own length, as the stock game does.
        "DefaultBootEvent",
        "TitleEventBase",                     // Dm_Title
        "Title_Background",
        "Dm_Title_0005",                      // Dm_Title_00x5
        "Dm_Title_0045",
        "Dm_Title_0055",
        "Dm_Title_0065",
        "Dm_Title_0075",
        "Dm_Title_0095",
        "Dm_StaffCredit_0000",                // Dm_StaffCredit_000x
        "Dm_StaffCredit_0005",
    };
    return kKept;
}

bool KeptName(std::string_view event_name) {
    for (const std::string_view k : KeptNames()) {
        if (event_name == k) return true;  // (exact, never a prefix: appendix A)
    }
    return false;
}

}  // namespace CoopEventRun
