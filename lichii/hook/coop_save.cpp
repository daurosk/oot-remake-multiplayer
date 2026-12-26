// The host's save for the guests (coop_save.h; issue 167).

#include "coop_save.h"
#include "coop_title_screen.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <fmt/format.h>

#include "common/fs/path_util.h"
#include "common/logging.h"

#include "coop/host/game_items.hpp"
#include "coop/host/map_drop_log.hpp"
#include "coop/host/save_transfer.hpp"
#include "coop/net/client.hpp"
#include "coop/protocol/messages.hpp"
#include "coop_boundary.h"
#include "coop_every.h"
#include "coop_gold_mode.h"
#include "coop_mod_share.h"
#include "coop_own_file.h"
#include "coop_own_record.h"
#include "coop_rogue_run.h"

namespace CoopSave {

namespace {

namespace fs = std::filesystem;
namespace save = coop::host::save;
namespace proto = coop::protocol;

// The co-op save decision is made once, before the game opens its save.
std::once_flag g_use_once;
bool g_use = false;

std::mutex g_mutex;  // everything below; the game's file service, its title and the emulator thread (held for file work)
fs::path g_dir;      // the folder the game opened for its account save
save::Planner g_planner;
bool g_save_requests = false;   // SetSaveRequests: Hookshot asks our game for its own autosave (TakeSaveRequest)
bool g_test_save_ask = false;   // AskOwnAutoSave (the test commands' `autosave`), taken by TakeSaveRequest
OwnAutoSave g_own_wait;          // build-trial-start-cooldown-0144: our own ask's answers (NoteOwnAutoSave)
std::atomic<bool> g_save_request_due{false};   // set under g_mutex when an ask opens a round; TakeSaveRequest's
                                               // lock-free check (the calc thread, every frame)
// Player report 120: the slot our game plays (patch 0025's opens, patch 0024's load windows), sent to the guests.
save::PlayedSlot g_played;
std::atomic<SlotOpenedFn> g_slot_opened{nullptr};   // SetSlotOpens (Hookshot's patch 0025)
struct SlotOpens {
    unsigned opens = 0;   // the count of opens so far (0: none)
    fs::path dir;         // the last one's slot folder
    bool write = false;
};
unsigned g_slot_opens_seen = 0;
bool g_title_seen = false;   // the title's menu was up in this run (PlayedSlot::new_game)
// Trial of Courage (SetTrial): a run holds the trial folder; HomeFrame leaves it then. g_trial_slot_in: the folder
// SetTrial mounted had a slot (read once at the mount, not at every pad poll).
bool g_trial = false;
bool g_trial_slot_in = false;
// trial-saves-trips-0144: a run's trip holds the save folder from its way to the title until the way home's file is
// loaded, as a file being played does: whatever the session does meanwhile (a role change, a reconnect, the host gone,
// the host's save coming in), nothing is mounted but by SetTrial, and the session's own switch waits for the next title.
// out: the story folder still mounted, on the way to the title; run: the trial folder mounted (g_trial); home: the story
// folder mounted again, its file not loaded yet. g_trial_from: the folder the trip left (its own, or the co-op one).
enum class TripHold : std::uint8_t { none, out, run, home };
TripHold g_trip = TripHold::none;
fs::path g_trial_from;
fs::path g_trial_slot;   // the slot of g_trial_from the run file was made from: what the guests get during a run
std::uint64_t g_trip_home_loads = 0;   // SaveLoadStarts when the way home mounted the story folder
CoopTitleScreen::Flag g_title_screen;  // NoteTitleScreen (the title's calc thread), NoteGameSaveLoad; any thread reads it
bool g_resync = false;        // RequestResync: taken by the next OnFrame
bool g_guest_live = false;    // a connected guest of this session (CanResync), set each OnFrame
// The title's own ask (save::title_resync_due): a guest of this session played a file (NoteInGame), and the title has
// come up since (NoteTitle); the next OnFrame decides, quietly (TitleResync). Both cleared with each new session.
bool g_guest_played = false;
bool g_title_ask = false;
// This session's guest save state (save::GuestSession): fresh for each session (decide_again).
save::GuestSession g_guest;
std::deque<proto::SavePart> g_outbox;       // the host's parts, a frame each
std::uint32_t g_next_id = 0;
bool g_said_own = false;
// Issue 106: on the clock, not presented frames (high refresh presents up to
// 2.75 times as many).
CoopEvery::Every g_folder_every{CoopEvery::kHalfSecondUs};
std::vector<std::string> g_notices;   // chat lines, oldest first (TakeNotice)
save::GuestNotices g_lines;           // the guest's lines about the host's save (the owner's wording)

void Say(std::string line) {
    if (!line.empty()) g_notices.push_back(std::move(line));
}
std::function<std::string()> g_root;                    // SetSwitch (Hookshot)
std::function<bool(const std::string&)> g_remount;
bool g_in_game = false;
bool g_decided = false;   // the run-time choice is made (for this session: save::decide_again)
// Hookshot, a guest: the co-op folder it moves to once the host's save is written there. Until then the game stays
// on its own folder, so the title never offers an empty or half-written co-op folder (that crashed the game).
fs::path g_pending;
bool g_title_up = false;   // the title's menu is up (NoteTitle, Hookshot's title module)
// The player picked a file on the title (CancelPendingSwitch): the switch waits while their file loads. It comes
// back when they return to the title without one (ResumePendingSwitch), and once Link is in the game (their file)
// the hold ends: a save that comes in during play is kept and switched to back on the title (PendingFrame).
bool g_suspended = false;
const void* g_decided_client = nullptr;   // the session's client it was made for
// Row 273: the role the choice was made for (the host: its own saves; a guest: the host's). A host migration or a
// reconnect to a restarted server can change it in the same client: that choice is over then (save::role_changed).
bool g_decided_host = false;
// Row 273: the own folder a switch back to failed for (save::home_due): not tried again every frame.
fs::path g_home_failed;
// Row 273: this game took over the host's role with other players staying, on the co-op folder (the group's game): it
// keeps playing that save for the session (save::keeps_group_save), never sent its own older save instead.
bool g_group_save = false;
// Row 378b: this session's choice was race mode's, a guest on its own saves: no host's save is asked or waited for
// (KeepsOwnSaves: the title, the join). Kept with the choice; an ask for the host's save ends it (AskAtTitle).
bool g_own_race = false;
bool g_race_now = false;   // the session is in race mode now (each OnFrame; CanResync)
// The session the choice was made for was seen over while a file was loaded (the choice is kept then: no switch under
// a game being played). A new session connected in that state chooses again (save::rejoined_in_game).
bool g_ended = false;
bool g_live = false;   // decided and the session not over (SessionLive)
bool g_over_now = false;   // SwitchFrame's last answer: the session the choice was made for is over (row 620's log)
// (Navi) Solo or multiplayer saves (ChooseSaveSet): the choice kept in coop-saves.ini, read once; put in force on the
// first title's menu.
bool g_mp_saves = false;
bool g_set_read = false;
bool g_set_applied = false;
// Player report 124: the save folder was switched (RemountLocked) and the game's own save list (its caption manager,
// which the title's Continue and Load read) still shows the old folder's saves. Taken by the title's step
// (TakeSaveListStale), which has the game re-read it.
bool g_list_stale = false;
// rejoin-host-273-2: the first title's slot fixes went into the folder the game mounted at boot (Longshot 3.1 plays
// its work copy): it is mounted again at the title's next idle step (RestageSaveFolder), so the game sees them.
bool g_restage_due = false;
// Row 63, Not shared: the co-op folder whose host's save was last written with our race (OwnGoldLocked); empty: none.
fs::path g_race_dir;
std::string g_race_dir_id;   // the race id that save was written with (a host's other playthrough has another)
// The host's playthroughs (coordinator #11): per slot of its own, and a new game's (CoopGoldMode::Playthroughs).
std::optional<CoopGoldMode::Playthroughs> g_playthroughs;
std::optional<fs::path> g_playthrough_slot;   // the slot the playthrough was last taken for
bool g_playthrough_new = false;               // a new game's playthrough taken
// design-progress-loss-0152 H9, the host: a newer save of the play it loaded (NewerSaveLocked). g_newer_due: look at
// the slot loaded (a session's start, a save load that decides); g_newer_line: said once Link is in the game;
// g_newer_told: the slots last told, not told twice for one load (a reconnect in the same game).
bool g_newer_due = false;
bool g_newer_connected = false;   // hosting at the last frame: a new connection looks again
std::string g_newer_line;
std::pair<fs::path, fs::path> g_newer_told;
// H10, the host: it plays a file and its slot is not known, since then (the save folder's clock); no guess is sent.
std::optional<fs::file_time_type> g_slot_unknown_since;
bool g_guess_logged = false;
// design-rehost-newer-save-0153 phase 1, a guest: its played-on co-op copies are kept (KeepGroupLocked).
// g_tagged_now: this session wrote the co-op folder's slots, so a copy kept from them needs no chat line. g_held_tag: a
// session joined with the co-op folder's file loaded: the tag is put back once the session says it plays that game
// (HeldTagLocked); in another game the slots saved from then on are not the tag's.
bool g_tagged_now = false;
bool g_gold_mixed_seen = false;   // GoldMixedLocked looked at this session's folder
std::optional<save::GroupTag> g_held_tag;
fs::path g_held_dir;
// fix-own-save-host-flags-0153: joined with a file loaded, and that file is not the session's until the title
// (CoopOwnFile): the co-op folder's slots keep their tag so long, whatever game this session plays (OwnWalkLocked).
bool g_own_walk = false;
// phase 2, the host: a kept copy of the game it plays that is newer than the save its load decided on (g_base) is offered
// on the Multiplayer tab (g_offers; OfferFrameLocked), nothing in solo. g_take: Take was answered: written into a free
// slot at the title's idle step (ImportNewerSave). g_listing: written, the game's list not read again yet (NoteSaveList).
// g_taken: that slot, until the game loads it: that load decides for the group (LoadedSlotSamePlay).
std::atomic<bool> g_offer_on{false};   // coop-options.ini group_save_offer (on by default; the module sets it at its start)
struct LoadStamp {
    fs::path slot;
    std::int64_t saved_ms = 0;
};
std::optional<LoadStamp> g_load_stamp;   // the last slot our game loaded, and when it was saved, as it loaded it
std::optional<save::PlayedBase> g_base;
std::string g_offer_game;                // the game id the rows are for
bool g_offer_connected = false;
bool g_offer_due = false;
std::string g_offer_line;                // said once Link is in the game, or on the title
int g_offer_lines = 0;                   // in this session (kMaxOfferLines)
constexpr int kMaxOfferLines = 3;
std::vector<save::GroupOffer> g_offers;
std::vector<std::string> g_offers_kept;  // Keep was answered, now or in an earlier session (GroupOffer::id; kept-older.txt)
std::vector<save::GroupOffer> g_offers_down;   // phase 4: those of them that would be rows now (AskNewerSaveAgain)
std::optional<save::GroupOffer> g_take;
std::optional<save::GroupOffer> g_listing;
struct TakenSlot {
    fs::path slot;
    std::uint32_t crc = 0;               // as written: a save of the game into it since is an ordinary save of its own
    save::KeptSave copy;
};
std::optional<TakenSlot> g_taken;
bool g_group_new_game = false;           // NewGameInGroupLocked did it for this new game
// phase 3, the host: the saves its guests offered (their rows are in g_offers too, GroupOffer::from), the names they had,
// the one Take was answered for while its parts come, the answers to send, and since when this game hosts (this clock).
save::OfferBook g_book;
std::map<std::uint8_t, std::string> g_book_names;
std::optional<save::GroupOffer> g_getting;
std::deque<proto::SaveOfferAnswer> g_answers;
std::optional<std::int64_t> g_hosting_ms;
std::vector<save::HostedSpan> g_hosted;   // the sessions hosted since our game's last load: a guest's save of then is no newer
// phase 3, a guest: what it offered this session's host, by the offer's number, the games it looked for, and the parts of
// the one that was taken (a frame each: never g_outbox, which is the host's).
struct OfferSent {
    std::uint32_t id = 0;
    save::KeptSave save;
};
std::vector<OfferSent> g_offer_sent;
std::set<std::string> g_offer_games;
std::uint8_t g_offer_host = 0;
std::uint32_t g_offer_id = 0;
std::deque<proto::SavePart> g_offer_outbox;
bool g_taken_loaded = false;             // the load that decides now is the taken save's: no older slot is "newer"
// The chat line for a kept copy (off: the log only, for a release without the offer to the host, phases 2 to 4).
constexpr bool kKeptSaveLine = true;

// An environment variable's text ("" when unset).
std::string EnvText(const char* name) {
#ifdef _MSC_VER
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return {};
    }
    const std::string v(value);
    std::free(value);
    return v;
#else
    const char* raw = std::getenv(name);
    return raw != nullptr ? std::string(raw) : std::string();
#endif
}

// Unset, or "1"/"0": the environment's LICHII_COOP_HOST_SAVE.
std::optional<bool> EnvChoice() {
    const std::string v = EnvText("LICHII_COOP_HOST_SAVE");
    if (v.empty()) {
        return std::nullopt;
    }
    return v != "0";
}

// LICHII_COOP_TEST_OWN_SAVE=1 (the autotests, tools/autotest): a guest on Hookshot keeps its own save folder and
// asks for no host's save, so each test game plays the save its scenario put in. Players never set it.
bool TestOwnSave() {
    const std::string v = EnvText("LICHII_COOP_TEST_OWN_SAVE");
    return !v.empty() && v != "0";
}

// Where the folder is fixed at the start (the emulator): the environment only (save::folder_choice).
void Decide() {
    const auto env = EnvChoice();
    g_use = save::folder_choice(env, false, false, false, false) == save::FolderChoice::coop;
    LOG_INFO(Core, "coop: save: {}", env ? (g_use ? "LICHII_COOP_HOST_SAVE=1 (a join): this game uses the co-op "
                                                   "save folder (the host's save)"
                                                 : "LICHII_COOP_HOST_SAVE=0 (a host): this game uses its own saves")
                                         : "this game uses its own saves (no LICHII_COOP_HOST_SAVE)");
}

void NoteSaveDirLocked(const fs::path& dir);
bool RemountLocked(const fs::path& dir);
int FixSlotsLocked(const fs::path& dir);
save::WriteResult WriteSlotTo(const fs::path& dir, const save::SaveSlot& slot, bool played_from = true);
void PendingFrame();
std::string ResyncHeldLocked();   // (below, by Resync: why the Resync row is held off)
bool SaveComingLocked();          // (below: a transfer of the host's save is on its way)
void AskAtTitle();
void OfferEndLocked(bool session = true);   // (below, by OfferFrameLocked: not a host of its own session any more)
void OfferRowsLocked();                     // (below: the guests' offers, as rows)
void OfferHeardLocked(const proto::SaveOffer& offer, bool race, const std::string& name, std::int64_t now_ms);
void OfferPartLocked(const proto::SavePart& part, std::uint64_t now_us);
void OfferAnsweredLocked(const proto::SaveOfferAnswer& answer, std::uint8_t host_number, const std::string& host_name);
void GettingFailedLocked();
void ForgetHeard();          // (below, by OnEvent: the queued messages go)
void HostEndLocked();        // (below, by OnFrame: not a connected host any more)
void OfferSentEndLocked();   // (below: no guest of that host any more)
std::int64_t WallMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
std::uint32_t NextTransferId() {
    if (g_next_id == 0) {
        g_next_id = static_cast<std::uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count()) | 1u;
    }
    return g_next_id++;
}
constexpr const char* kNotKept =
    "There is no room to keep your newer save of this game, so the host's save was not written over it. Free some disk "
    "space, then join again.";
bool KeepGroupLocked(const fs::path& dir, bool say = true, bool may_move = false);   // (below, by WriteSlotTo: a guest's co-op copy kept before it goes)
void HoldTagLocked(const fs::path& dir);
void OwnWalkLocked();
void HeldTagBackLocked();
void LedLocked();

// Under g_mutex: a Trial of Courage trip holds the save folder (TripHold).
bool TripHeldLocked() { return g_trip != TripHold::none; }
// Under g_mutex: nothing of the save folder may be touched: a file is played, or a run's trip holds the folder.
bool FolderBusyLocked() { return g_in_game || TripHeldLocked(); }
// Under g_mutex: the story folder: the one the run left while its trial folder is mounted, else the one mounted.
const fs::path& StoryDirLocked() { return g_trial && !g_trial_from.empty() ? g_trial_from : g_dir; }

// Another player in this game's session (not this game): with them, a new host keeps the group's save (row 273).
bool OthersIn(const coop::net::Client& client) {
    const auto& players = client.players();
    return std::any_of(players.begin(), players.end(), [](const auto& p) { return !p.self; });
}

// Under g_mutex: a session's choice with a file loaded (a Join from the pause menu, a rejoin during play): nothing
// of the folder is touched under the game being played. A guest asks for the host's save as on any join; it is
// written and switched to on the title's menu (AskAtTitle), and the chat says so.
void DecideInGame(coop::net::Client& client) {
    g_decided = true;
    g_decided_client = &client;
    g_decided_host = client.is_host();
    g_group_save = client.is_host() && save::keeps_group_save(save::is_coop_dir(StoryDirLocked()), OthersIn(client));
    g_ended = false;
    g_own_race = !client.is_host() && client.race();
    g_race_dir.clear();
    g_tagged_now = false;
    g_own_walk = false;
    g_gold_mixed_seen = false;
    if (g_group_save) LedLocked();
    if (client.is_host()) {
        g_use = false;
        g_guest = save::GuestSession{};   // (an earlier session's host's save, still waiting: not this game's)
        g_lines = save::GuestNotices{g_in_game};
        g_pending.clear();
        g_suspended = false;
        LOG_INFO(Core, "coop: save: the host (a file is loaded): this game keeps the saves it plays ({}){}",
                 g_dir.string(), g_group_save ? ", the group's save, for this session" : "");
        return;
    }
    if (TestOwnSave() || client.race()) {
        g_use = false;
        g_guest = save::GuestSession{};   // (as for the host: nothing of an earlier session's ask stays)
        g_lines = save::GuestNotices{g_in_game};
        g_pending.clear();
        g_suspended = false;
        LOG_INFO(Core, "coop: save: {}: this guest keeps its own saves",
                 client.race() ? "race mode" : "LICHII_COOP_TEST_OWN_SAVE (a test)");
        if (g_own_race) Say(std::string(save::GuestNotices::kRaceOwn));
        return;
    }
    // (the co-op folder's file loaded: the copy as it was is kept first. A new join shares nothing with that file until
    // the title: what is saved on the way there is still the tag's game. Else this host's state goes into the game now.)
    if (!KeepGroupLocked(StoryDirLocked())) {   // (the game plays from it: nothing can be moved or held)
        Say("There is no room to keep your newer save of this game. Free some disk space before you play on.");
    }
    g_own_walk = CoopOwnFile::TheHold().Waiting();
    if (!g_own_walk) HoldTagLocked(StoryDirLocked());
    AskAtTitle();
    LOG_INFO(Core, "coop: save: a guest that joined with a file loaded: asking the host for its save; it is written "
                   "to {} and switched to on the title's menu, the game played now keeps {}",
             g_pending.string(), g_dir.string());
    Say(std::string(save::GuestNotices::kJoinedPlaying));
}

// Under g_mutex (row 273): on the title with the co-op folder (the host's save) mounted, a game no live session holds
// there goes back to its own folder: the session ended (the Leave, the server gone: solo), or it hosts alone (a lone
// rejoiner, a host that took over during play with nobody staying). A live guest, and a new host whose group stayed
// (g_group_save), keep the group's save for the session. The title then offers its own saves, and what it plays next
// is saved there, never into the co-op folder that the next join empties.
void HomeFrame() {
    if (TripHeldLocked()) return;   // (trial-saves-trips-0144: the run's own way home, SetTrial(false))
    if (g_dir.empty() || g_dir == g_home_failed) return;
    if (!save::home_due(save::is_coop_dir(g_dir), g_title_up && !g_suspended, g_in_game,
                        g_decided && (g_use || g_group_save), save::is_trial_dir(g_dir), g_trial)) {
        return;
    }
    const fs::path own = save::own_dir_of(g_dir);
    if (RemountLocked(own)) {
        LOG_INFO(Core, "coop: save: on the title and no session holds the co-op save here: back on this game's own "
                       "saves");
    } else {
        g_home_failed = g_dir;
        LOG_WARNING(Core, "coop: save: could not switch the save folder back to {}: this game keeps {}", own.string(),
                    g_dir.string());
    }
}

// Under g_mutex: the session the choice was made for is over (its client idle, stopped or refused, a new client, a
// role change: SwitchFrame; or no session at all any more, the menu's Leave: SoloFrame). On the title the choice
// goes (the next session decides again) and HomeFrame takes the game back to its own saves. With a file loaded the
// choice is kept (g_ended) and nothing of the folder is touched under the game being played: its saves (the
// autosave, the save prompt, Game Over's) go on into the co-op folder it plays from, never into its own slots; the
// switch home comes on the title's menu (remount-leave, owner 2026-11-25: a joiner is back on its own saves as soon
// as it leaves).
void OverLocked() {
    HeldTagBackLocked();   // (before the led mark below, which goes into the tag)
    if (save::decide_again(g_decided, true, FolderBusyLocked())) {
        g_decided = false;   // the next session (the title menu's Host after a Join, a rejoin) decides again
        g_decided_client = nullptr;   // (its client may be gone: a new one at the same address is a new session)
        g_race_dir.clear();   // (row 63: a race save is one session's host's; the next host's race is not it)
        g_guest = save::GuestSession{};   // and asks for the host's save again: everything of the last one goes
        g_lines = save::GuestNotices{};
        g_pending.clear();
        g_suspended = false;
        g_ended = false;
        g_guest_played = false;   // (the title's ask is this session's)
        g_title_ask = false;
        g_group_save = false;
        g_own_race = false;
        LOG_INFO(Core, "coop: save: the session is over: the next one chooses the save folder again");
    } else if (g_decided) {
        if (!g_ended) LedLocked();   // (what the game saves in the co-op folder from now on is played on without the host)
        g_ended = true;   // (a file is loaded: the choice is kept for the title, or for a rejoin)
    }
}

// Under g_mutex, each frame where the folder can be switched (Hookshot): the folder as mounted, and the choice.
void SwitchFrame(coop::net::Client& client) {
    if (!g_root || !g_remount) return;
    if (g_dir.empty()) {
        if (const auto root = g_root(); !root.empty()) NoteSaveDirLocked(fs::path(root));
    }
    {
        const auto st = client.state();
        const bool connected = st == coop::net::State::connected && client.host_number() != 0;
        // (row 273: the same client, but this game hosts now where it was a guest, or the other way round)
        const bool role = &client == g_decided_client &&
                          save::role_changed(g_decided, connected, g_decided_host, connected && client.is_host());
        bool over = &client != g_decided_client || st == coop::net::State::idle ||
                    st == coop::net::State::stopped || st == coop::net::State::refused || role;
        if (role && (!g_in_game || !g_ended)) {
            LOG_INFO(Core, "coop: save: this game {} now (player {}, the host player {}): the save folder is chosen "
                           "again{}",
                     client.is_host() ? "hosts" : "is a guest", client.player_number(), client.host_number(),
                     g_in_game ? " for this session (a file is loaded: no switch under it)" : "");
        }
        if (over) OverLocked();
        if (!g_dir.empty() && save::rejoined_in_game(g_decided, g_ended, connected, FolderBusyLocked())) {
            LOG_INFO(Core, "coop: save: a new session with a file loaded: it chooses again");
            DecideInGame(client);
            over = false;
        }
        g_live = g_decided && !over;   // (decided below in this frame: on from the next one)
        g_over_now = over;
    }
    // Race mode (coop/protocol/race.hpp): each player plays their own save. The host's setting can come a moment
    // after the guest chose to wait for the host's save: that wait ends, and the game stays on its own folder.
    if (client.race() && g_use && !g_pending.empty()) {
        g_use = false;
        g_pending.clear();
        g_suspended = false;
        // (row 378b: whatever the ask brought is not waited for, and a load is never "too early")
        g_guest = save::GuestSession{};
        g_lines = save::GuestNotices{g_in_game};
        g_own_race = true;
        LOG_INFO(Core, "coop: save: race mode: this guest keeps its own saves (no host's save asked)");
        Say(std::string(save::GuestNotices::kRaceOwn));
    }
    if (!g_decided && !g_dir.empty()) {
        const bool connected = client.state() == coop::net::State::connected && client.host_number() != 0;
        auto choice = save::folder_choice(std::nullopt, true, connected, connected && client.is_host(), g_in_game);
        if (choice == save::FolderChoice::wait) {
            HomeFrame();   // (no session: the Leave, a server gone, solo)
            return;
        }
        // (a run's trip: either role is chosen as with a file loaded, the folder is not touched)
        if (choice == save::FolderChoice::coop_later || TripHeldLocked()) {
            DecideInGame(client);
            PendingFrame();
            return;
        }
        g_own_race = choice == save::FolderChoice::coop && client.race();
        if (choice == save::FolderChoice::coop && (TestOwnSave() || client.race())) {
            LOG_INFO(Core, "coop: save: {}: this guest keeps its own saves",
                     client.race() ? "race mode" : "LICHII_COOP_TEST_OWN_SAVE (a test)");
            choice = save::FolderChoice::own;
        }
        g_decided = true;
        g_decided_client = &client;
        g_decided_host = connected && client.is_host();
        g_group_save = g_decided_host && save::keeps_group_save(save::is_coop_dir(g_dir), OthersIn(client));
        g_tagged_now = false;
        g_held_tag.reset();
        g_own_walk = false;
        g_gold_mixed_seen = false;
        if (g_group_save) LedLocked();
        // Both sides start on the game's own folder: a guest moves to the co-op one only once the host's save is
        // whole in it (PendingFrame), never onto an empty one. A new host with others staying keeps the group's save.
        const fs::path own = save::own_dir_of(g_dir);   // (the co-op or the trial folder's own; else g_dir)
        if (own != g_dir && !g_group_save) {
            if (!RemountLocked(own)) {
                LOG_WARNING(Core, "coop: save: could not switch the save folder back to {}: this game keeps {}",
                            own.string(), g_dir.string());
                g_use = false;
                return;
            }
        }
        g_use = choice == save::FolderChoice::coop;
        if (g_use) {
            g_pending = save::coop_dir_of(own);
            const bool safe = KeepGroupLocked(g_pending, true, true);
            // Empty until the host's save comes: an older host's save there must not be the one loaded. (Not kept: it
            // stays, in a folder that is not played from; WriteSlotTo tries again and never writes over it.)
            if (const int n = safe ? save::clear_coop_slots(g_pending) : 0; n > 0) {
                LOG_INFO(Core, "coop: save: {} older slot(s) taken out of {}", n, g_pending.string());
            }
            LOG_INFO(Core, "coop: save: a guest: this game plays from the co-op save folder (the host's save) in {} "
                           "once the host's save is written there; until then it stays on {}",
                     g_pending.string(), g_dir.string());
        } else if (g_group_save) {
            LOG_INFO(Core, "coop: save: the host now, with other players staying: this game keeps the group's save "
                           "in {} for this session", g_dir.string());
        } else if (connected && client.is_host()) {
            LOG_INFO(Core, "coop: save: the host: this game uses its own saves");
        }
    }
    HomeFrame();
    PendingFrame();
}

// Under g_mutex, each frame (Hookshot): the host's save that came is written whole into the pending co-op folder,
// and only then does the game move to it. Link already in the game (the player chose their own file or a new game
// meanwhile): no switch, the save stays unused.
void PendingFrame() {
    if (g_pending.empty() || TripHeldLocked()) return;   // (a run's trip: the save waits for the next title)
    if (g_in_game && g_suspended) {
        g_suspended = false;   // (the player's own pick has loaded: back on the title's menu, the switch goes)
        LOG_INFO(Core, "coop: save: a file is loaded: the host's save is switched to when the title is back");
    }
    if (save::old_coop_first(true, g_title_up && !g_suspended, g_in_game, g_dir == g_pending)) {
        // (AskAtTitle while the game played an earlier host's save: that one must not be the one the title offers;
        // with the new save in, Longshot 3.1 copies the co-op folder only when it is mounted anew: RemountLocked)
        const fs::path own = save::own_dir_of(g_pending);
        if (!RemountLocked(own)) {
            LOG_WARNING(Core, "coop: save: could not switch the save folder back to {} before the host's save: the "
                              "title may offer an earlier host's save in {}", own.string(), g_dir.string());
            g_pending.clear();   // (no switch to it either: this game keeps the folder it has)
            g_use = false;
            return;
        }
        const bool safe = KeepGroupLocked(g_pending, true, true);
        if (const int n = safe ? save::clear_coop_slots(g_pending) : 0; n > 0) {
            LOG_INFO(Core, "coop: save: {} older slot(s) taken out of {}", n, g_pending.string());
        }
        if (g_guest.unwritten) {
            LOG_INFO(Core, "coop: save: on the title with the host's save in: back on {} first, so the co-op folder "
                           "is mounted anew with it", own.string());
        } else {
            LOG_INFO(Core, "coop: save: on the title before the host's save came: back on {} until it is in",
                     own.string());
        }
    }
    switch (save::pending_step(g_guest.unwritten.has_value(), g_title_up && !g_suspended, g_in_game)) {
    case save::PendingStep::keep:
        return;   // (also while a file is played: switched on the title's menu, after it)
    case save::PendingStep::go:
        break;
    }
    auto slot = std::move(*g_guest.unwritten);
    g_guest.unwritten.reset();
    const fs::path to = std::exchange(g_pending, {});
    if (WriteSlotTo(to, slot, false) != save::WriteResult::written) return;
    if (!RemountLocked(to)) {
        LOG_WARNING(Core, "coop: save: could not switch the save folder to {}: this game keeps {}", to.string(),
                    g_dir.string());
        save::note_write_failed(g_guest);
        g_lines.on_failed();
        g_use = false;   // keeps its own saves from now on: the title asks no more (review of #278)
        Say("The host's save came, but this game could not switch to it (see the log): play your own save.");
        return;
    }
    LOG_INFO(Core, "coop: save: now playing from the co-op save folder {}", to.string());
    // The host's save just written covers this return to the title (a join with a file loaded writes it on the
    // frame the title comes up): the title asks nothing more for it (review of #278).
    g_title_ask = false;
    g_guest_played = false;
    Say(g_lines.on_ready(g_in_game));
}

// Under g_mutex: THE one way a guest asks for the host's save without touching the folder it plays from (a join
// with a file loaded, Resync from host): its save session starts again, so the next OnFrame asks the host, the parts
// come, and the slot waits for the title's menu (PendingFrame), where it is written into the co-op folder and
// switched to. Its own saves are never touched.
void AskAtTitle() {
    const fs::path own = save::own_dir_of(g_dir);   // (the co-op or the trial folder's own; else g_dir)
    g_guest = save::GuestSession{};
    g_lines = save::GuestNotices{g_in_game};   // (the file played now was loaded before this ask: never "too early")
    g_lines.quiet_wait();   // (each caller says the save is coming: kJoinedPlaying, kTitleAsked, Resync's line)
    g_own_race = false;
    g_use = true;
    g_pending = save::coop_dir_of(own);
    g_suspended = false;
}

// Under g_mutex: THE one way this game's save folder is switched (Hookshot): every switch (back to its own folder for
// a new session, to the co-op folder once the host's save is in it, which Resync from host also ends in) goes through
// here. After a switch the game's save list is stale (player report 124): the title has the game re-read it
// (TakeSaveListStale). False: not switched, the game keeps its folder and its list.
// Longshot 3.1 stages a save (patch 0008): the mount copies the folder into its work copy, the game reads and writes
// only that copy, and its Commit publishes the copy's changed files back. So everything this module writes into a
// folder is written BEFORE it is mounted (rejoin-host-273-2): the slot fixes here, the host's save (PendingFrame); a
// file written into the folder after its mount is never seen by the game, and its next Commit of that file writes
// over it. A remount of the folder already mounted copies it again only when nothing is open or unpublished there
// (patch 0008, rejoin-host-273-2: RestageSaveFolder); else Longshot keeps the work copy and says so.
bool RemountLocked(const fs::path& dir) {
    FixSlotsLocked(dir);   // (rows 239/240/241: the folder switched to, before its list is offered; before its copy)
    if (!g_remount || !g_remount(dir.string())) return false;
    NoteSaveDirLocked(dir);
    g_list_stale = true;
    LOG_INFO(Core, "coop: save: the save folder is now {}: the game re-reads its save list on the title", dir.string());
    return true;
}

SaveFixFn g_save_fix;   // SetSaveFix (g_mutex)

// Rows 239/240/241: every slot of the folder the game plays from, each time the title comes up (the player's own saves,
// a save set switched to, a host's save written before this fix). Only a slot that changes is written, whole, through a
// temporary file.
int FixSlotsLocked(const fs::path& dir) {
    int fixed = 0;   // (the slots written: the caller re-mounts a folder already mounted, RestageSaveFolder)
    if (!g_save_fix || dir.empty()) return 0;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code dec;
        if (!it->is_directory(dec)) continue;
        const fs::path file = it->path() / "progress.sav";
        std::FILE* in = nullptr;
#ifdef _WIN32  // (a Windows path is wide with MSVC and llvm-mingw alike: _WIN32, as ReadSaveSetLocked)
        if (_wfopen_s(&in, file.c_str(), L"rb") != 0) in = nullptr;
#else
        in = std::fopen(file.c_str(), "rb");
#endif
        if (in == nullptr) continue;
        std::vector<std::uint8_t> bytes;
        std::uint8_t buf[65536];
        for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, in)) > 0;) bytes.insert(bytes.end(), buf, buf + n);
        std::fclose(in);
        const std::string line = g_save_fix(bytes);
        if (line.empty()) continue;
        // (the slot as it was, once: progress.sav.coop-pick-backup beside it, never written over by a later fix)
        const fs::path backup = it->path() / "progress.sav.coop-pick-backup";
        std::error_code bec;
        if (!fs::exists(backup, bec)) fs::copy_file(file, backup, bec);
        if (bec) {
            LOG_WARNING(Core, "coop: save: {}: no backup could be made ({}): left as it is",
                        it->path().filename().string(), bec.message());
            continue;
        }
        const fs::path tmp = it->path() / "progress.sav.coop-tmp";
        std::FILE* out = nullptr;
#ifdef _WIN32
        if (_wfopen_s(&out, tmp.c_str(), L"wb") != 0) out = nullptr;
#else
        out = std::fopen(tmp.c_str(), "wb");
#endif
        bool ok = out != nullptr && std::fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size();
        if (out != nullptr) ok = std::fclose(out) == 0 && ok;
        std::error_code rec;
        // (the slot keeps the time the game saved it: which save is the newest goes by it, newest_slot and
        // newer_slot_of_play; a time not read or set leaves the file's own, as before)
        std::error_code tec;
        const auto saved_at = fs::last_write_time(file, tec);
        if (ok && !tec) fs::last_write_time(tmp, saved_at, tec);
        if (ok) fs::rename(tmp, file, rec);
        if (!ok || rec) {
            fs::remove(tmp, rec);
            LOG_WARNING(Core, "coop: save: {}: {} (could not be written: the game may not show the world with it)",
                        it->path().filename().string(), line);
            continue;
        }
        LOG_INFO(Core, "coop: save: {}: {}", it->path().filename().string(), line);
        ++fixed;
    }
    return fixed;
}

// Row 63, Gold Skulltulas Not shared: the host's save keeps this game's own race with this host (at join and at
// Resync from host; review of f36a8852): CoopGoldMode::TheRace, kept per player and per host beside coop.ini. None: a
// race from 0 tokens. Never the host's tokens, never the player's own saves. `race_kept` says whether the slot holds
// our race (the hook then keeps the race from what the game shows: PlaysRaceSave).
save::SaveSlot OwnGoldLocked(const save::SaveSlot& slot_in, bool& race_kept) {
    save::SaveSlot slot = slot_in;
    race_kept = false;
    if (!CoopGoldMode::NotShared()) return slot;
    const CoopGoldMode::Race race = CoopGoldMode::TheRace();
    for (auto& f : slot.files) {
        if (f.name != "progress.sav") continue;
        const CoopGoldMode::GoldKept kept =
            CoopGoldMode::KeepRaceIn(f.bytes, &race, coop::host::gold_skulltula_keys(),
                                     coop::host::kGoldTokenCount, coop::host::kGoldTokenGet,
                                     coop::host::gold_race_flags());
        race_kept = kept.done;
        if (!kept.done) {
            LOG_WARNING(Core, "coop: save: Gold Skulltulas not shared: {}: the host's tokens are in this save",
                        kept.why);
        } else {
            LOG_INFO(Core, "coop: save: Gold Skulltulas not shared: the host's save keeps ours ({}): {} keys and "
                           "count {}, {} rewards and items as ours (the host's: {} keys, count {}){}",
                     race.empty() ? "none with this host: the race starts from 0" : "our race with this host",
                     kept.own_keys, kept.own_count, kept.flags, kept.host_keys, kept.host_count,
                     kept.keys_left ? "; our taken Skulltulas could not be kept (the save has no key set)" : "");
        }
    }
    return slot;
}

// Under g_mutex: the co-op copies' store, beside each player's races and own values.
fs::path GroupStoreLocked() {
    const fs::path race_dir = CoopGoldMode::RaceDir();
    return race_dir.empty() ? fs::path() : race_dir / "group-saves";
}

// The Gold Skulltula race a save slot on disk holds.
std::optional<CoopGoldMode::Race> RaceOfSlot(const fs::path& dir, std::string& why) {
    const auto slot = save::read_slot(dir);
    if (slot) {
        for (const auto& f : slot->files) {
            if (f.name != "progress.sav") continue;
            return CoopGoldMode::RaceInSave(f.bytes, coop::host::gold_skulltula_keys(), coop::host::kGoldTokenCount,
                                            coop::host::kGoldTokenGet, coop::host::gold_race_flags(), why);
        }
    }
    why = "the slot could not be read";
    return std::nullopt;
}

// Under g_mutex, phase 4: the race in a slot of our co-op copy of `game` joins our own race with that host.
void GrowFromSlotLocked(const fs::path& slot, const std::string& game) {
    std::string why;
    const auto race = RaceOfSlot(slot, why);
    if (!race) {
        LOG_WARNING(Core, "coop: save: Gold Skulltulas not shared: our race could not be read from our save: {}", why);
    } else if (CoopGoldMode::GrowRaceOf(game, *race)) {
        LOG_INFO(Core, "coop: save: Gold Skulltulas not shared: our race with this host grew by our save's ({} keys, "
                       "count {})", race->keys.size(), race->count);
    }
}

// Under g_mutex, in front of everything that takes the co-op folder's slots out or writes over them, and when a session
// begins with its file loaded: the copy our game saved into is kept (save::keep_group_save). A failure is logged and the
// join goes on. Said for a copy of an earlier session, or one saved while this game led the group.
// False: our newer save is only in `dir` (a full disk): its slots must stay. `may_move`: they are about to go, and the game
// does not play from them.
bool KeepGroupLocked(const fs::path& dir, bool say, bool may_move) {
    const auto kept = save::keep_group_save(dir, GroupStoreLocked(), may_move);
    switch (kept.what) {
    case save::KeepResult::What::nothing:
        return true;
    case save::KeepResult::What::already:
        LOG_INFO(Core, "coop: save: our newer save of this game is kept already");
        return true;
    case save::KeepResult::What::failed:
        LOG_WARNING(Core, "coop: save: our newer save of this game could not be kept: {}", kept.why);
        return !kept.held;
    case save::KeepResult::What::kept:
        break;
    }
    LOG_INFO(Core, "coop: save: our newer save of this game kept (saved {} min after the host's file{}{})",
             kept.after.count() / 60, kept.led ? ", without that host" : "",
             kept.moved ? "; moved, no room for a copy" : "");
    // Phase 4, Not shared: our Skulltulas taken after the session ended are in this copy only (the hook keeps the race
    // while a session is on), and the host's save about to come is written with the race kept.
    if (kept.save.tag.gold_own && !kept.save.tag.gold_mixed) GrowFromSlotLocked(kept.save.dir, kept.save.tag.game);
    if (say && kKeptSaveLine && (kept.led || !g_tagged_now)) Say(save::kept_save_line(kept));
    return true;
}

// Under g_mutex: this game goes on in the co-op folder without the host it came from (it hosts the group's save, or the
// session ended with a file loaded): what it saves there is the group's newest progress, kept before other copies.
void LedLocked() {
    if (save::mark_group_led(StoryDirLocked(), WallMs())) {
        LOG_INFO(Core, "coop: save: this game goes on with the group's save without its host");
    }
}

// Under g_mutex, each frame of a host: it hosts a session of its own from the co-op folder (its file was loaded) with Gold
// Skulltulas Shared: the others' come into that Not shared copy from now on. Ours so far join our race, later ones never do.
void GoldMixedLocked() {
    if (g_gold_mixed_seen || !CoopGoldMode::HostsOwn() || CoopGoldMode::NotShared()) return;
    g_gold_mixed_seen = true;
    const fs::path& dir = StoryDirLocked();
    if (!save::is_coop_dir(dir)) return;
    const auto tag = save::load_group_tag(dir);
    if (!tag || !tag->gold_own || tag->gold_mixed) return;
    if (const auto slot = save::newest_slot(dir)) GrowFromSlotLocked(*slot, tag->game);
    if (!save::mark_group_gold_mixed(dir)) {
        LOG_WARNING(Core, "coop: save: the co-op copy's tag could not be changed: others' Gold Skulltulas may count as ours");
    }
}

// Under g_mutex: a session joined with the co-op folder's file loaded: its game is not known yet, so the slots go
// without a tag until it is (HeldTagLocked). Led no more: from here the new host's state is in them.
void HoldTagLocked(const fs::path& dir) {
    g_held_tag.reset();
    if (!save::is_coop_dir(dir)) return;
    g_held_tag = save::load_group_tag(dir);
    if (!g_held_tag) return;
    g_held_tag->led_ms.reset();
    g_held_dir = dir;
    save::drop_group_tag(dir);
}

// Under g_mutex, each frame of a guest: the file it joined with counts as the session's from now on (the title, where the
// folder is left as a rule). Still on the co-op folder (it could not be switched): as a join that shares at once.
void OwnWalkLocked() {
    if (!g_own_walk || CoopOwnFile::TheHold().Waiting()) return;
    g_own_walk = false;
    if (g_own_race) return;   // (race mode: nothing is shared, the slots stay the tag's game)
    const fs::path& dir = StoryDirLocked();
    if (!KeepGroupLocked(dir)) return;   // (a full disk: the tag stays, so the next join tries again)
    HoldTagLocked(dir);
}

// Under g_mutex: the session is over and never said which game it plays (a join that dropped at once): the slots are
// still the tag's game, and what is saved in them from now on must be kept at the next join.
void HeldTagBackLocked() {
    if (!g_held_tag) return;
    const auto tag = *std::exchange(g_held_tag, std::nullopt);
    if (!save::put_group_tag(g_held_dir, tag)) {
        LOG_WARNING(Core, "coop: save: the co-op copy's tag could not be put back: it will not be kept");
    }
}

// Under g_mutex, each frame of a guest: the held tag goes back when the session plays its game, else it is gone.
void HeldTagLocked() {
    if (!g_held_tag) return;
    const std::string game = CoopGoldMode::RaceId();
    if (game.empty()) return;
    auto tag = *std::exchange(g_held_tag, std::nullopt);
    if (tag.game != game) return;
    tag.gold_own = tag.gold_own && CoopGoldMode::NotShared();   // (Shared now: the group's come into this file too)
    tag.gold_mixed = tag.gold_mixed && tag.gold_own;
    if (!save::put_group_tag(g_held_dir, tag)) {
        LOG_WARNING(Core, "coop: save: the co-op copy's tag could not be put back: it will not be kept");
    }
}

// The session's randomizer seeds as a tag has them ("?": not known yet).
std::string SeedsWord() {
    const auto seeds = CoopModShare::HelloSeeds();
    if (!seeds) return "?";
    std::string out;
    for (const auto& s : *seeds) {
        if (!out.empty()) out += ',';
        out += s.id + ":";
        for (const auto b : s.hash) out += fmt::format("{:02x}", b);
    }
    return save::tag_word(std::move(out));
}

// Under g_mutex: the slots just written into a co-op folder are the game `game_id`, from the host's file `host_slot`.
// `race_kept`: our own race is in it (OwnGoldLocked); without, Not shared, the host's tokens are.
void TagGroupLocked(const fs::path& dir, const save::SaveSlot& host_slot, const std::string& game_id, bool race_kept) {
    g_tagged_now = true;
    if (game_id.empty()) return;   // (an older host: which game this is is not known)
    save::GroupTag tag;
    tag.game = game_id;
    tag.base = save::crc32(save::pack(host_slot));
    tag.gold_own = CoopGoldMode::NotShared();
    tag.gold_mixed = tag.gold_own && !race_kept;
    tag.seeds = SeedsWord();
    if (!save::write_group_tag(dir, tag)) {
        LOG_WARNING(Core, "coop: save: the co-op copy could not be tagged: it will not be kept at the next join");
    }
}

// Under g_mutex: the host's slot written whole into the co-op folder `dir`.
// `played_from`: the game already plays from `dir` (else Success is said once it is switched to: PendingFrame).
save::WriteResult WriteSlotTo(const fs::path& dir, const save::SaveSlot& slot_in, bool played_from) {
    bool race_kept = false;
    // Rows 239-241: the save put right (FixSavePick) AFTER our own values are in (row 519 3.5(3): a kept pick with
    // no model here is still Link), inside write_coop_save.
    // design-join-host-items-0143: our own values for the game this save is (its id: the host's, sent before the
    // save), kept on our PC by the live game (CoopOwnRecord); none: a first join, the host's values.
    const std::string game_id = CoopGoldMode::RaceId();
    const fs::path race_dir = CoopGoldMode::RaceDir();
    const save::OwnSource source{race_dir.empty() ? fs::path() : race_dir / "own-values", game_id};
    save::OwnApplied applied;
    // (the emulator, and a join with a file of our own loaded, never emptied the folder before)
    if (!KeepGroupLocked(dir, true, dir != g_dir)) {
        LOG_ERROR(Core, "coop: save: the host's save not written: it would take the place of our newer save of this game");
        save::note_write_failed(g_guest);
        g_lines.on_failed();
        Say(kNotKept);
        return save::WriteResult::failed;
    }
    const save::SaveSlot slot = OwnGoldLocked(slot_in, race_kept);   // (after the keep, which may add to our race)
    const auto old_tag = save::load_group_tag(dir);
    const auto old_write = save::newest_write(dir);
    save::drop_group_tag(dir);
    g_held_tag.reset();
    g_own_walk = false;   // (the slots are this session's from here)
    const auto result = save::write_coop_save(dir, slot, save::own_dir_of(dir), source, &applied, [](std::vector<std::uint8_t>& bytes) {
        static bool said_inline = false;   // (row 519 3.5: once a run, how many of the list a real save holds inline)
        if (const auto extras = save::extra_own_values(); !extras.empty() && !std::exchange(said_inline, true)) {
            std::size_t inline_n = 0;
            for (const auto h : extras) {
                inline_n += save::save_value_at(bytes, h) || save::save_value_at(bytes, h, save::kSaveTypeBool);
            }
            LOG_INFO(Core, "coop: save: {} of Character Select's {} saved values are in the host's save as values of their own",
                     inline_n, extras.size());
        }
        if (!g_save_fix) return;
        if (const std::string line = g_save_fix(bytes); !line.empty()) LOG_INFO(Core, "coop: save: the host's save: {}", line);
    });
    g_race_dir.clear();
    // (a full disk: no slot was changed, so they are still the tag's game, and the next join tries to keep them again)
    if (result != save::WriteResult::written && old_tag && save::newest_write(dir) == old_write) {
        save::put_group_tag(dir, *old_tag);
    }
    switch (result) {
    case save::WriteResult::written:
        if (race_kept) {
            g_race_dir = dir;
            g_race_dir_id = CoopGoldMode::RaceId();
        }
        g_guest.ready = true;
        LOG_INFO(Core, "coop: save: the host's save written to {}", dir.string());
        TagGroupLocked(dir, slot_in, game_id, race_kept);
        CoopOwnRecord::OnWritten(dir.string(), game_id, source.records_dir);
        // (design-join-host-items-0143: never the id in a log line)
        if (applied.adopted) {
            LOG_INFO(Core, "coop: save: values kept by an older version taken as ours for this game");
        }
        if (applied.kept < 0) {
            LOG_INFO(Core, "coop: save: first join of this game: the host's values kept, {} values", applied.values);
        } else if (applied.filled > 0) {
            LOG_INFO(Core, "coop: save: our own {} values of this game put back, {} filled for a bigger bag",
                     applied.kept, applied.filled);
        } else {
            LOG_INFO(Core, "coop: save: our own {} values of this game put back", applied.kept);
        }
        if (played_from) Say(g_lines.on_ready(g_in_game));
        break;
    case save::WriteResult::not_coop:
        LOG_WARNING(Core, "coop: save: refused to write the host's save into {}", dir.string());
        save::note_write_failed(g_guest);
        g_lines.on_failed();
        break;
    case save::WriteResult::failed:
        LOG_ERROR(Core, "coop: save: could not write the host's save into {}", dir.string());
        save::note_write_failed(g_guest);
        g_lines.on_failed();
        Say("The host's save could not be written (see the log): play your own save.");
        break;
    }
    return result;
}

// Under g_mutex: the title screen or its menu is up (OnTitle): no file is played.
bool OnTitleLocked() { return g_title_up || g_title_screen.Lives(); }

// Under g_mutex: the host's slot for the folder the game has open (the emulator's fixed co-op folder).
void WriteSlot(const save::SaveSlot& slot) {
    if (!save::is_coop_dir(g_dir)) {
        if (!g_said_own) {
            g_said_own = true;
            LOG_INFO(Core, "coop: save: the host's save not written: this game uses its own saves ({})",
                     g_dir.string());
        }
        g_lines.on_kept_own();   // (the save is in: a load from now on is not "too early"; smoke-load-0130)
        return;
    }
    WriteSlotTo(g_dir, slot);
}

}  // namespace

bool UseCoopFolder() {
    std::call_once(g_use_once, Decide);
    return g_use;
}

void SetSwitch(std::function<std::string()> root, std::function<bool(const std::string&)> remount) {
    std::call_once(g_use_once, [] {});   // (the start-up decision is not used where the folder can be switched)
    std::lock_guard lock(g_mutex);
    g_root = std::move(root);
    g_remount = std::move(remount);
    g_use = false;
}

void NoteInGame(bool in_game) {
    std::lock_guard lock(g_mutex);
    // (the title screen lives: a Link read there is the title's own scene's, on Epona behind the menu, its movie or its
    // Options page, where the menu's step stops: no file is played. The movie comes again and again: counted, he made a
    // guest ask for the host's save anew each time, A303)
    const bool played = in_game && !OnTitleLocked();
    g_in_game = played;
    if (played && g_guest_live) g_guest_played = true;   // (the title's ask, TitleResync)
    Say(g_lines.on_in_game(played));
}

bool HostSaveReady() {
    std::lock_guard lock(g_mutex);
    return g_guest.ready;
}

void SetSaveRequests(bool on) {
    std::lock_guard lock(g_mutex);
    g_save_requests = on;
}

SaveRequest TakeSaveRequest() {
    // The calc thread asks every frame: no lock unless a guest's ask opened a round (the host's game never waits on
    // g_mutex while OnFrame packs a slot, except on the one frame that takes the request).
    if (!g_save_request_due.exchange(false, std::memory_order_acq_rel)) return SaveRequest::none;
    std::lock_guard lock(g_mutex);
    // (our own ask goes by the title, not g_in_game: only a session's frames set that one, so solo it is off, or left
    // over from the last session: trial-saves-trips-0144)
    const bool own = std::exchange(g_test_save_ask, false) && !OnTitleLocked();
    if (!g_in_game) return own ? SaveRequest::test : SaveRequest::none;   // (back on the title: no file to save; the limit sends)
    if (g_planner.take_save_request()) return SaveRequest::guests;   // (a test's ask in the same frame: this save)
    return own ? SaveRequest::test : SaveRequest::none;
}

bool AskOwnAutoSave() {
    std::lock_guard lock(g_mutex);
    if (!g_save_requests || OnTitleLocked()) return false;
    g_test_save_ask = true;
    g_own_wait = OwnAutoSave{};
    g_save_request_due.store(true, std::memory_order_release);
    return true;
}

void NoteOwnAutoSave(OwnAutoSave::Gate gate, std::optional<std::uint64_t> left_us) {
    std::lock_guard lock(g_mutex);
    g_own_wait = OwnAutoSave{gate, left_us};
}

OwnAutoSave OwnAutoSaveWait() {
    std::lock_guard lock(g_mutex);
    return g_own_wait;
}

void EndSaveRoundCooldown() {
    std::lock_guard lock(g_mutex);
    g_planner.end_round_cooldown(fs::file_time_type::clock::now());
}

void NoteSaveTaken() {
    std::lock_guard lock(g_mutex);
    g_planner.extend_round();
}

void NoteSaveOff() {
    std::lock_guard lock(g_mutex);
    g_planner.end_round_off();
}

bool HostSaveComing() {
    std::lock_guard lock(g_mutex);
    if (g_guest.unwritten) return true;   // (in: written and switched to on the title's menu)
    const auto& a = g_guest.assembler;
    return a.received() != 0 && a.received() < a.count() &&
           CoopEvery::NowUs() - g_guest.last_part_us < CoopEvery::kSaveStuckUs;
}

bool HostSaveAwaited() {
    std::lock_guard lock(g_mutex);
    save::AwaitedSave a;
    a.pending = !g_pending.empty();
    a.suspended = g_suspended;
    a.live = g_guest_live;
    a.in_game = FolderBusyLocked();   // (a file played, or a run's trip: its file loads by itself)
    a.save_in = g_guest.unwritten.has_value();
    a.no_save = g_guest.no_save;
    return save::host_save_awaited(a);
}

bool TitleListsHostSave() {
    std::lock_guard lock(g_mutex);
    return g_pending.empty() && save::is_coop_dir(g_dir);
}

bool HostHasNoSave() {
    std::lock_guard lock(g_mutex);
    return g_guest.no_save;
}

bool KeepsOwnSaves() {
    std::lock_guard lock(g_mutex);
    return g_own_race;
}

bool PlaysCoopSave() {
    std::lock_guard lock(g_mutex);
    // (the title's pages, Options too: a Link read there is its own scene's, no file played: OnTitleLocked)
    return g_remount && g_in_game && !OnTitleLocked() && !TripHeldLocked() && save::is_coop_dir(g_dir);
}

bool SessionLive() {
    std::lock_guard lock(g_mutex);
    return g_live;
}

bool HostsSession() {
    std::lock_guard lock(g_mutex);
    return g_live && g_decided_host;
}

void SoloFrame() {
    std::lock_guard lock(g_mutex);
    ForgetHeard();   // (no session: what no frame took of the last one is nobody's)
    OfferEndLocked();
    if (!g_root || !g_remount) return;
    if (g_dir.empty()) {
        if (const auto root = g_root(); !root.empty()) NoteSaveDirLocked(fs::path(root));
    }
    g_live = false;
    g_guest_live = false;
    OverLocked();   // (no session: the one that chose is over, whatever ended it)
    HomeFrame();    // (on the title's menu: back on this game's own saves)
}

bool SetTrial(bool want, const std::string& story_slot) {
    std::lock_guard lock(g_mutex);
    if (!g_root || !g_remount) return false;
    if (g_dir.empty()) {
        if (const auto root = g_root(); !root.empty()) NoteSaveDirLocked(fs::path(root));
    }
    if (g_dir.empty() || !g_title_up || g_in_game) {
        LOG_INFO(Core, "coop: save: trial folder {}: not now (the title's menu with no file loaded only)",
                 want ? "on" : "off");
        return false;
    }
    // trial-saves-trips-0144: home is exactly the folder the trip left (a guest's, or a host's on the group's save: the
    // co-op folder), whatever the session is now.
    const fs::path own = save::own_dir_of(g_dir);
    const fs::path from = !want ? fs::path() : g_trial && !g_trial_from.empty() ? g_trial_from
                          : save::is_trial_dir(g_dir) ? own : g_dir;
    const fs::path to = want ? save::trial_dir_of(own) : g_trial && !g_trial_from.empty() ? g_trial_from
                        : save::is_trial_dir(g_dir) ? own : g_dir;
    const TripHold was = g_trip;
    g_trip = want ? TripHold::run : TripHold::home;   // (before the mount: NoteSaveDirLocked writes nothing into it)
    if (to != g_dir && !RemountLocked(to)) {
        g_trip = was;
        LOG_WARNING(Core, "coop: save: could not switch the save folder to {}: it stays {}", to.string(), g_dir.string());
        return false;
    }
    if (want) {
        g_trial_from = from;
        g_trial_slot = story_slot;
    }
    g_trip_home_loads = SaveLoadStarts();
    g_trial = want;
    g_trial_slot_in = want && save::newest_slot(to).has_value();
    LOG_INFO(Core, "coop: save: trial folder {}: the game plays from {}{}", want ? "on" : "off", to.string(),
             want && !g_trial_slot_in ? " (no slot in it)" : "");
    return true;
}

bool TrialOn() {
    std::lock_guard lock(g_mutex);
    return g_trial;
}

bool HoldForTrip(const std::string& story_dir) {
    std::lock_guard lock(g_mutex);
    if (!g_root || !g_remount || g_trial || g_dir.empty() || g_dir != fs::path(story_dir)) return false;
    g_trip = TripHold::out;
    return true;
}

void DropTripHold() {
    std::lock_guard lock(g_mutex);
    if (g_trip == TripHold::out) g_trip = TripHold::none;
}

bool TrialFolderReady() {
    std::lock_guard lock(g_mutex);
    if (!g_title_up || g_in_game || g_dir.empty()) return false;
    return g_trial ? save::is_trial_dir(g_dir) && g_trial_slot_in : !save::is_trial_dir(g_dir);
}

std::string FolderNow() {
    std::lock_guard lock(g_mutex);
    if (g_dir.empty() && g_root) {
        if (const auto root = g_root(); !root.empty()) NoteSaveDirLocked(fs::path(root));
    }
    return g_dir.string();
}

std::string PlayedSlotDir() {
    // (fix-menu-step-stall-0152: the folder is read without g_mutex: the game's threads take it each frame, and a slow
    // disk held them all)
    fs::path dir;
    std::optional<fs::path> played;
    {
        std::lock_guard lock(g_mutex);
        dir = g_dir;
        played = g_played.slot();
    }
    if (dir.empty()) return {};
    const auto slot = save::slot_to_send(dir, played);
    return slot ? slot->string() : std::string();
}

bool PlaysRaceSave() {
    std::lock_guard lock(g_mutex);
    return !g_race_dir.empty() && g_dir == g_race_dir && g_race_dir_id == CoopGoldMode::RaceId();
}

namespace {
std::atomic<unsigned> g_load_starts{0};
std::atomic<std::uint64_t> g_load_starts_ever{0};   // (SaveLoadStarts: never taken back)
std::atomic<long long> g_load_start_ms{0};
std::atomic<unsigned> g_loads{0};
std::atomic<std::uint64_t> g_game_over_saves{0};  // GameOverSaves: never taken back
std::atomic<long long> g_game_over_ms{0};  // NoteGameOverSave; 0: none, or the title came since
std::atomic<bool> g_load_retry{false};     // the last save in came after a fresh Game Over mark
std::atomic<bool> g_keeper_load{false};
std::atomic<int> g_mend_load{0};  // 0: none, 1: a save load, 2: Game Over's Try Again
std::atomic<bool> g_native_loads{false};

long long NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

fs::path SaveSetFile() {
    return Common::FS::GetEdenPath(Common::FS::EdenPath::ConfigDir) / "coop-saves.ini";
}

// Under g_mutex: the kept choice, read once ("saves = multiplayer"; anything else: solo).
void ReadSaveSetLocked() {
    if (g_set_read) return;
    g_set_read = true;
    std::FILE* f = nullptr;
#ifdef _WIN32
    if (_wfopen_s(&f, SaveSetFile().c_str(), L"rb") != 0) f = nullptr;
#else
    f = std::fopen(SaveSetFile().c_str(), "rb");
#endif
    if (f == nullptr) return;
    char buf[256] = {};
    const std::size_t n = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    g_mp_saves = std::string_view(buf, n).find("saves = multiplayer") != std::string_view::npos;
}

void KeepSaveSetLocked() {
    std::FILE* f = nullptr;
#ifdef _WIN32
    if (_wfopen_s(&f, SaveSetFile().c_str(), L"wb") != 0) f = nullptr;
#else
    f = std::fopen(SaveSetFile().c_str(), "wb");
#endif
    if (f == nullptr) {
        LOG_WARNING(Core, "coop: save: could not write {}", SaveSetFile().string());
        return;
    }
    const std::string text = std::string("# Navi: the saves played, solo or multiplayer (Multiplayer tab, Settings, Saves)\n") +
                             "saves = " + (g_mp_saves ? "multiplayer" : "solo") + "\n";
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
}

// Under g_mutex: the solo folder of the folder mounted now (no -coop, no -mp).
fs::path SoloDirLocked(const fs::path& now) {
    fs::path p = save::own_dir_of(now);
    const std::string name = p.filename().string();
    if (name.size() > 3 && name.compare(name.size() - 3, 3, "-mp") == 0) {
        p = p.parent_path() / name.substr(0, name.size() - 3);
    }
    return p;
}

// Under g_mutex: the chosen set mounted, when that may be done now (the title's menu, no file, no session). The note.
std::string ApplySaveSetLocked() {
    if (!g_root || !g_remount) return "Saves can only be switched in this game's own menu.";
    if (TripHeldLocked()) return CoopRogue::kNotInRunLine;
    if (g_in_game || !g_title_up) return "Go back to the title screen first: the saves switch there.";
    if (g_decided || !g_pending.empty()) return "Leave the multiplayer game first: the saves switch with no session.";
    const auto root = g_root();
    if (root.empty()) return "The game has not opened its saves yet.";
    const fs::path now = fs::path(root).lexically_normal();
    const fs::path solo = SoloDirLocked(now);
    fs::path want = solo;
    if (g_mp_saves) want += "-mp";
    if (want == now) return g_mp_saves ? "Multiplayer saves." : "Solo saves.";
    std::error_code ec;
    if (g_mp_saves && !fs::exists(want, ec)) {   // (the first time: the solo saves as they are, to start from)
        // Copied to a temporary folder and renamed once whole: a failed copy leaves no half folder (review of PR 236).
        // The solo saves are only read.
        // Row 433: no solo folder (a player who never saved solo) starts an empty set; a failure logs both paths and why.
        std::string why;
        std::error_code code;
        const bool had_solo = fs::exists(solo, ec);
        const bool made = save::copy_dir_whole(solo, want, &why, &code);
        if (made) {
            LOG_INFO(Core, "coop: save: the multiplayer saves made {}: {}",
                     had_solo ? "as a copy of the solo saves " + solo.string() : std::string("empty (no solo saves yet)"),
                     want.string());
        } else {
            LOG_WARNING(Core, "coop: save: the multiplayer saves could not be made from {} to {}: {}", solo.string(),
                        want.string(), why);
            if (code == std::errc::no_space_on_device) return "The multiplayer saves could not be made: the disk is full.";
            if (code == std::errc::permission_denied || code == std::errc::read_only_file_system ||
                code == std::errc::operation_not_permitted) {
                return "The multiplayer saves could not be made: the folder is read-only.";
            }
            return "The multiplayer saves could not be made (see the log).";
        }
    }
    // (the one switch path: the title has the game re-read its save list, so the new set shows at once, report 124)
    if (!RemountLocked(want)) {
        LOG_WARNING(Core, "coop: save: could not switch the saves to {}", want.string());
        return "The saves could not be switched (see the log).";
    }
    LOG_INFO(Core, "coop: save: playing the {} saves: {}", g_mp_saves ? "multiplayer" : "solo", want.string());
    return g_mp_saves ? "Multiplayer saves: load a save to play them." : "Solo saves: load a save to play them.";
}

}  // namespace

void SetSaveFix(SaveFixFn fix) {
    std::lock_guard lock(g_mutex);
    g_save_fix = std::move(fix);
}

void NoteTitle(bool title_up) {
    if (title_up) {
        g_game_over_ms.store(0, std::memory_order_relaxed);  // Game Over's Quit Game: the next load is the player's pick
    }
    std::lock_guard lock(g_mutex);
    if (title_up && !g_title_up) {
        // (rows 239/240/241: before the player can load one of them; written into the folder the game already
        // mounted, so where it can be switched it is mounted again at the title's idle step: RestageSaveFolder)
        if (FixSlotsLocked(g_dir) > 0 && g_remount) g_restage_due = true;
        g_played.on_title();   // (a new pick follows: a file, or New Game)
        coop::host::map_drop_log().game_reset("the title");   // row 269: its flags are cleared there, not dropped in play
        if (g_playthroughs) g_playthroughs->OnTitle();
        CoopOwnRecord::OnTitle();   // (design-join-host-items-0143: the record binding ends at the title)
        g_playthrough_slot.reset();   // (the next load or save is a new pick, even of the same slot)
        g_newer_line.clear();
        g_newer_told = {};
        g_slot_unknown_since.reset();
        g_title_seen = true;
        if (std::exchange(g_guest_played, false)) g_title_ask = true;   // (decided by the next OnFrame: TitleResync)
    }
    // (trial-saves-trips-0144: the way home's file is loading, the title's menu gone: the trip is over. Without patch
    // 0024's load windows: the menu gone is all there is to see)
    if (!title_up && g_trip == TripHold::home && (!NativeSaveLoads() || SaveLoadStarts() != g_trip_home_loads)) {
        g_trip = TripHold::none;
        g_trial_from.clear();
    }
    g_title_up = title_up;
    if (title_up) g_in_game = false;   // (NoteInGame: the title's scene's Link is not a file played)
    if (title_up && !g_set_applied && !g_in_game && g_root) {   // (Navi) the kept choice, on the first title
        ReadSaveSetLocked();
        g_set_applied = true;
        if (g_mp_saves) ApplySaveSetLocked();
    }
}

std::string ChooseSaveSet(bool multiplayer) {
    std::lock_guard lock(g_mutex);
    ReadSaveSetLocked();
    const bool before = g_mp_saves;
    g_mp_saves = multiplayer;
    const std::string note = ApplySaveSetLocked();
    const std::string root = g_root ? g_root() : std::string();
    const bool done = !root.empty() && (fs::path(root).lexically_normal().filename().string().ends_with("-mp") ||
                                        save::own_dir_of(fs::path(root)).filename().string().ends_with("-mp")) == multiplayer;
    if (!done) {
        g_mp_saves = before;   // (not switched: the choice stays as it was)
        return note;
    }
    KeepSaveSetLocked();
    return note;
}

bool MultiplayerSaves() {
    std::lock_guard lock(g_mutex);
    ReadSaveSetLocked();
    return g_mp_saves;
}

void SetSlotOpens(SlotOpenedFn opened) {
    g_slot_opened.store(opened, std::memory_order_release);
}

namespace {
const char* SourceName(save::PlayedSlot::Source s) {
    switch (s) {
    case save::PlayedSlot::Source::write: return "the game saved into it";
    case save::PlayedSlot::Source::load_read: return "the game loaded it";
    case save::PlayedSlot::Source::last_read: return "the last one the game read before its load";
    case save::PlayedSlot::Source::none: break;
    }
    return "not known";
}

// Under g_mutex: a change of the played slot, logged once, in a session only (solo writes no co-op save lines).
void LogPlayed(const std::optional<fs::path>& before) {
    if (g_played.slot() == before || !g_live) return;
    if (g_played.slot()) {
        LOG_INFO(Core, "coop: save: our game plays {} ({})", g_played.slot()->filename().string(),
                 SourceName(g_played.source()));
    }
}

// Patch 0025's opens now as the exe copied them (no lock of ours: the exe's own lock, held for a copy). No heap: the
// present thread reads it every frame (save-crash-0118: a path built here each frame was the first co-op allocation
// to fail at the PC's commit limit); the folder becomes a path only when a caller needs it (SlotDir).
struct RawSlotOpens {
    unsigned opens = 0;
    bool write = false;
    char buf[1024] = {};
};
void ReadRawSlotOpens(RawSlotOpens& o) {
    if (const auto opened = g_slot_opened.load(std::memory_order_acquire)) {
        int w = 0;
        o.opens = opened(o.buf, sizeof o.buf, &w);
        o.write = w != 0;
    }
}
// The opens' slot folder as a path (empty: no open yet, or no ended folder in the buffer).
fs::path SlotDir(const RawSlotOpens& o) {
    if (o.opens == 0) return {};
    const auto text = CoopBoundary::EndedText(o.buf, sizeof o.buf);
    return text.empty() ? fs::path() : fs::path(text).lexically_normal();
}
SlotOpens ReadSlotOpens() {
    RawSlotOpens raw;
    ReadRawSlotOpens(raw);
    SlotOpens o;
    o.opens = raw.opens;
    o.write = raw.write;
    o.dir = SlotDir(raw);
    return o;
}

// The game thread's load-window marks (NoteGameSaveLoad), each with patch 0025's opens at that moment, for the next
// PollSlotOpens. Their own small lock: only a push or a swap under it, never g_mutex or disk work (the game's save
// load never waits on the host's save reads).
std::mutex g_window_mutex;
std::vector<std::pair<bool, SlotOpens>> g_windows;

void NoteLoadWindowMark(bool start) {
    auto opens = ReadSlotOpens();
    std::lock_guard lock(g_window_mutex);
    if (g_windows.size() < 64) g_windows.emplace_back(start, std::move(opens));
}
}  // namespace

void PollSlotOpens() {
    std::vector<std::pair<bool, SlotOpens>> windows;
    {
        std::lock_guard lock(g_window_mutex);
        windows.swap(g_windows);
    }
    RawSlotOpens now;
    ReadRawSlotOpens(now);
    std::lock_guard lock(g_mutex);
    // Nothing new (most frames): no lock work, no path, no heap (g_slot_opens_seen is this thread's, under g_mutex).
    if (windows.empty() && now.opens == g_slot_opens_seen) return;
    const auto before = g_played.slot();
    // The window marks first, each with the opens as they were at it: a load's read is never lost, nor a read from
    // before the load taken as inside it, whatever the frame's timing (save::PlayedSlot counts the opens).
    bool loaded = false;
    for (const auto& [start, at] : windows) {
        g_played.on_load_window(start, at.opens, at.dir, at.write);
        loaded = loaded || !start;
    }
    if (loaded) g_hosted.clear();   // (the loaded file counts from here)
    // (the slot as it was loaded: a player may host only after the game's next autosave into it)
    if (loaded && g_offer_on.load(std::memory_order_relaxed) && g_played.slot() &&
        g_played.source() == save::PlayedSlot::Source::load_read) {
        const auto at = save::slot_saved_ms(*g_played.slot());
        g_load_stamp = at ? std::optional(LoadStamp{*g_played.slot(), *at}) : std::nullopt;
    }
    if (now.opens != g_slot_opens_seen) {
        if (const fs::path dir = SlotDir(now); !dir.empty()) {
            g_slot_opens_seen = now.opens;   // (several opens in one frame: the last counts; one slot per load)
            g_played.on_open(dir, now.write, now.opens);
        }
    }
    LogPlayed(before);
}

std::optional<bool> LoadedSlotSamePlay() {
    PollSlotOpens();   // the load's own read (its window marks), before PlaythroughLocked takes the slot
    std::lock_guard lock(g_mutex);
    if (g_trial) return std::nullopt;   // (the run file's slot_00 is none of our playthroughs' slots)
    if (!g_playthroughs || g_playthroughs->Current().empty()) return std::nullopt;
    if (!g_played.slot() || g_played.source() != save::PlayedSlot::Source::load_read) return std::nullopt;
    // design-rehost-newer-save-0153: the first load of a save taken for the group decides, though it is of our playthrough.
    // The mark is over with it; a slot the game saved into since is an ordinary save (its files are not the ones written).
    if (g_taken && g_taken->slot == *g_played.slot()) {
        const TakenSlot taken = *std::exchange(g_taken, std::nullopt);
        if (save::slot_crc(taken.slot) == std::optional(taken.crc)) {
            LOG_INFO(Core, "coop: save: the save loaded ({}) is the newer one taken for the group: it decides",
                     taken.slot.filename().string());
            save::forget_group_save(taken.copy, save::coop_dir_of(taken.slot.parent_path()));
            g_taken_loaded = true;
            return false;
        }
    }
    const auto& slots = g_playthroughs->Slots();
    const auto it = slots.find(g_played.slot()->filename().string());
    // A slot with no id: not known (review-a105-2). Ids are recorded only while hosting, so an older save of the
    // same play written in solo play has none; the group check (FlagWatcher::decide_keep) decides then.
    if (it == slots.end() || it->second.empty()) return std::nullopt;
    const bool same = it->second == g_playthroughs->Current();
    LOG_INFO(Core, "coop: save: the save loaded ({}) is {} playthrough (row 360)", g_played.slot()->filename().string(),
             same ? "of our" : "another");
    return same;
}

bool RequestResync() {
    std::lock_guard lock(g_mutex);
    g_resync = true;   // (taken or not, the next OnFrame says how it goes in the chat)
    // (not taken while the save is already on its way: the chat says so, no "Asked the host" note)
    return ResyncHeldLocked().empty() && !SaveComingLocked();
}

bool CanResync() {
    std::lock_guard lock(g_mutex);
    return ResyncHeldLocked().empty();
}

std::string ResyncHeld() {
    std::lock_guard lock(g_mutex);
    return ResyncHeldLocked();
}

void NoteGameSaveLoad(bool start) {
    // fix-regress-lichii-0144: a save load from the title that ends is play: the title screen is gone, also when its
    // destructor's event (HOS_COOP_TITLE_GONE) never came (OnTitle would take all of play for the title).
    if (start) {
        g_title_screen.LoadStart();
    } else if (g_title_screen.LoadEnd()) {
        LOG_WARNING(Core, "coop: title: a save loaded from the title and the title screen's destructor was not seen: "
                          "the title is over (its load's end)");
    }
    NoteLoadWindowMark(start);   // player report 120: the slot the game loads (save::PlayedSlot)
    // Row 269: the game cleared its flag table for this load a moment ago: no map or compass dropped in play.
    coop::host::map_drop_log().game_reset(start ? "the game starts loading a save" : "the game loaded a save");
    const long long now = NowMs();
    if (start) {
        CoopOwnRecord::OnLoadStart();   // (design-join-host-items-0143: no record write inside a load)
        g_load_starts.fetch_add(1, std::memory_order_relaxed);
        g_load_starts_ever.fetch_add(1, std::memory_order_relaxed);
        g_load_start_ms.store(now, std::memory_order_relaxed);
        return;
    }
    const long long over = g_game_over_ms.exchange(0, std::memory_order_relaxed);
    g_load_retry.store(over != 0 && now - over <= kGameOverFreshMs, std::memory_order_relaxed);
    g_mend_load.store(g_load_retry.load(std::memory_order_relaxed) ? 2 : 1, std::memory_order_relaxed);
    g_loads.fetch_add(1, std::memory_order_relaxed);
    g_keeper_load.store(true, std::memory_order_relaxed);
    CoopOwnRecord::OnLoadEnd(FolderNow());   // (the co-op slot written with the game id is played from here on)
}

void NoteGameOverSave() {
    g_game_over_ms.store(NowMs(), std::memory_order_relaxed);
    g_game_over_saves.fetch_add(1, std::memory_order_relaxed);
}

std::uint64_t GameOverSaves() {
    return g_game_over_saves.load(std::memory_order_relaxed);
}

void SetNativeSaveLoads(bool on) {
    g_native_loads.store(on, std::memory_order_relaxed);
}

bool NativeSaveLoads() {
    return g_native_loads.load(std::memory_order_relaxed);
}

std::uint64_t SaveLoadStarts() {
    return g_load_starts_ever.load(std::memory_order_relaxed);
}

GameSaveLoads TakeGameSaveLoads() {
    GameSaveLoads out;
    out.starts = g_load_starts.exchange(0, std::memory_order_relaxed);
    if (out.starts != 0 && NowMs() - g_load_start_ms.load(std::memory_order_relaxed) > kGameSaveLoadFreshMs) {
        out.starts = 0;  // (the game's own start, before any session: no load of ours)
    }
    out.loads = g_loads.exchange(0, std::memory_order_relaxed);
    out.retry = out.loads != 0 && g_load_retry.load(std::memory_order_relaxed);
    return out;
}

bool TakeKeeperSaveLoad() {
    return g_keeper_load.exchange(false, std::memory_order_relaxed);
}

std::optional<bool> TakeMendSaveLoad() {
    const int load = g_mend_load.exchange(0, std::memory_order_relaxed);
    return load != 0 ? std::optional<bool>(load == 2) : std::nullopt;
}

namespace {
// Under g_mutex: a guest who offered a save, as it was called then; and all who have `offer` ("Zelda and Saria").
std::string NameLocked(std::uint8_t player) {
    const auto it = g_book_names.find(player);
    return it != g_book_names.end() && !it->second.empty() ? it->second : "Player " + std::to_string(player);
}
std::string WhoLocked(const save::GroupOffer& offer) {
    std::string out;
    for (std::size_t i = 0; i < offer.from.size(); ++i) {
        if (i != 0) out += i + 1 == offer.from.size() ? " and " : ", ";
        out += NameLocked(offer.from[i]);
    }
    return out;
}

// Under g_mutex: a save on this PC is taken: written at the title's next idle step (ImportNewerSave).
void TakeLocked(const save::GroupOffer& offer) {
    g_take = offer;
    if (!g_title_up) Say("Go back to the title: the newer save is put in your Load list there.");
}

bool TurnedDownLocked(const std::string& id) {
    return std::find(g_offers_kept.begin(), g_offers_kept.end(), id) != g_offers_kept.end();
}

void SaveTurnedDownLocked() {
    if (!save::save_kept_older(GroupStoreLocked(), g_offers_kept)) {
        LOG_WARNING(Core, "coop: save: the answer on the newer save could not be written: it holds until the game closes");
    }
}

// Under g_mutex, phase 4: our own Gold Skulltulas in the game this host plays, for a copy that holds another player's: those
// of the save loaded and of the one played last (its autosaves), and those we took as a guest of this game (TheRace, after
// a migration). A race only grows, so the parts are joined.
std::optional<CoopGoldMode::Race> OurRaceLocked(std::string& why) {
    auto race = RaceOfSlot(g_base->slot, why);
    if (!race) return std::nullopt;
    if (const auto& last = g_played.last(); last && *last != g_base->slot && last->parent_path() == g_dir) {
        const auto& slots = g_playthroughs->Slots();
        const auto it = slots.find(last->filename().string());
        std::string unread;
        if (it != slots.end() && !it->second.empty() && it->second == g_playthroughs->Current()) {
            if (const auto more = RaceOfSlot(*last, unread)) race->Join(*more);
        }
    }
    race->Join(CoopGoldMode::TheRace());
    if (SeedsWord() == "-") CoopGoldMode::CountTaken(*race, coop::host::gold_skulltula_keys());
    return race;
}

bool OurGoldIntoLocked(std::vector<std::uint8_t>& progress, std::string& why) {
    const auto race = OurRaceLocked(why);
    if (!race) return false;
    const auto put = CoopGoldMode::KeepRaceIn(progress, &*race, coop::host::gold_skulltula_keys(), coop::host::kGoldTokenCount,
                                              coop::host::kGoldTokenGet, coop::host::gold_race_flags());
    if (!put.done || put.keys_left) {
        why = put.done ? std::string("the save has no place for them") : put.why;
        return false;
    }
    LOG_INFO(Core, "coop: save: Gold Skulltulas not shared: the newer save gets ours: {} keys and count {} (it had {} keys, "
                   "count {})", put.own_keys, put.own_count, put.host_keys, put.host_count);
    return true;
}

constexpr const char* kTakenNextStart =
    "The newer save is in your save folder. Restart the game to see it in the Load list.";

// Under g_mutex: Take was answered and the save may be written now: on the title with none played, on our own folder, still
// hosting the game it was offered for.
bool ImportDueLocked() {
    return g_take && g_base && g_playthroughs && g_title_up && !FolderBusyLocked() && !g_trial && g_remount &&
           g_base->slot.parent_path() == g_dir && !save::is_coop_dir(g_dir) && !save::is_trial_dir(g_dir) &&
           CoopGoldMode::HostsOwn() && g_take->save.tag.game == CoopGoldMode::RaceId();
}
}  // namespace

bool RestageDue() {
    std::lock_guard lock(g_mutex);
    return (g_restage_due || ImportDueLocked()) && g_title_up && !g_in_game;
}

void SetGroupSaveOffer(bool on) {
    g_offer_on.store(on, std::memory_order_relaxed);
}

NewerSave NewerSaveOffer() {
    std::lock_guard lock(g_mutex);
    const bool down = !g_offers_down.empty();
    if (g_offers.empty()) return {{}, {}, {}, down};
    const save::GroupOffer& first = g_offers.front();
    return {first.id(), save::offer_help(first), first.from.empty() ? std::string() : NameLocked(first.from.front()), down};
}

void AnswerNewerSave(const std::string& id, bool take) {
    std::lock_guard lock(g_mutex);
    const auto it = std::find_if(g_offers.begin(), g_offers.end(), [&](const auto& o) { return o.id() == id; });
    if (it == g_offers.end()) return;   // (gone meanwhile: another save was loaded)
    const save::GroupOffer offer = *it;
    g_offers.erase(it);
    g_offer_line.clear();
    const bool here = offer.from.empty();
    LOG_INFO(Core, "coop: save: the newer save {}: {}", here ? "kept on this PC" : "of a guest",
             take ? "Take" : "Keep the one loaded");
    if (!take) {
        if (!TurnedDownLocked(id)) g_offers_kept.push_back(id);
        SaveTurnedDownLocked();
        g_offers_down.push_back(offer);
        for (const auto& a : g_book.keep(offer)) g_answers.push_back(a);
        Say("The group stays on the save you loaded. The newer one stays kept on " +
            (here ? std::string("this PC") : WhoLocked(offer) + "'s PC") + " (Game rules, Shared items: Ask again).");
        return;
    }
    // (one at a time: the last answer)
    if (g_take) g_offers.push_back(*std::exchange(g_take, std::nullopt));
    g_book.stop();
    g_getting.reset();
    if (here) {
        TakeLocked(offer);
    } else if (const auto answer = g_book.take(offer, CoopEvery::NowUs())) {
        g_getting = offer;
        g_getting->from = {answer->to_player};
        g_answers.push_back(*answer);
        Say("Getting " + NameLocked(answer->to_player) + "'s save...");
    }
    OfferRowsLocked();
}

void AskNewerSaveAgain() {
    std::lock_guard lock(g_mutex);
    if (g_offers_down.empty()) return;   // (gone meanwhile)
    LOG_INFO(Core, "coop: save: {} newer save(s) turned down before: asked about again", g_offers_down.size());
    for (const auto& o : std::exchange(g_offers_down, {})) {
        std::erase(g_offers_kept, o.id());
        if (o.from.empty()) g_offers.push_back(o);   // (the guests' are made anew below)
    }
    SaveTurnedDownLocked();
    OfferRowsLocked();
    if (!g_offers.empty()) Say("The newer save can be taken again: Multiplayer tab, Your game.");
}

bool ImportDue() {
    std::lock_guard lock(g_mutex);
    return ImportDueLocked();
}

void ImportNewerSave(SaveListPlaces places) {
    std::lock_guard lock(g_mutex);
    if (!ImportDueLocked()) return;
    const save::GroupOffer offer = *std::exchange(g_take, std::nullopt);
    const fs::path race_dir = CoopGoldMode::RaceDir();
    const save::OwnSource source{race_dir / "own-values", CoopGoldMode::RaceId()};
    const auto r = save::import_group_save(
        g_dir, offer.save, source, g_base->slot, {places.normal, places.master_quest},
        [](const std::string& slot) { return g_playthroughs->Adopt(slot); },
        [](std::vector<std::uint8_t>& bytes) {
            if (g_save_fix) g_save_fix(bytes);
        },
        OurGoldIntoLocked);
    switch (r.what) {
    case save::ImportResult::What::written:
        LOG_INFO(Core, "coop: save: the newer save written into {} (free; the game lists {} places, Master Quest {})",
                 r.slot.filename().string(), places.normal, places.master_quest);
        g_taken = TakenSlot{r.slot, r.crc, offer.save};
        g_listing = offer;
        g_restage_due = true;   // (mounted again in this same step: RestageSaveFolder)
        return;
    case save::ImportResult::What::no_place:
        LOG_WARNING(Core, "coop: save: the newer save was not taken: no free slot (the game lists {} places, Master Quest "
                          "{})", places.normal, places.master_quest);
        Say("There is no free save slot, so nothing was changed. The newer save stays kept on this PC.");
        break;
    case save::ImportResult::What::failed:
        LOG_WARNING(Core, "coop: save: the newer save was not taken: {}", r.why);
        Say("The newer save could not be added (see the log). Nothing was changed, and it stays kept on this PC.");
        break;
    }
    g_offers.insert(g_offers.begin(), offer);   // (the row is back)
}

bool SaveListAwaited() {
    std::lock_guard lock(g_mutex);
    return g_listing.has_value();
}

void NoteSaveList(const std::vector<std::string>& listed) {
    std::lock_guard lock(g_mutex);
    if (!g_listing) return;
    const save::GroupOffer offer = *std::exchange(g_listing, std::nullopt);
    const std::string name = g_taken ? g_taken->slot.filename().string() : std::string();
    if (std::find(listed.begin(), listed.end(), name) != listed.end()) {
        LOG_INFO(Core, "coop: save: the game lists {} now", name);
        Say(save::imported_line(offer));
        return;
    }
    // (the slot is one the game has a place for: Longshot kept its work copy, with files open there)
    LOG_WARNING(Core, "coop: save: the game does not list {} yet ({} saves listed): it does after a restart", name,
                listed.size());
    Say(kTakenNextStart);
}

void RestageSaveFolder() {
    std::lock_guard lock(g_mutex);
    if (!g_restage_due || !g_title_up || g_in_game || g_dir.empty()) return;   // (kept for the next title step)
    g_restage_due = false;
    if (RemountLocked(g_dir)) {
        LOG_INFO(Core, "coop: save: the slots fixed on the title are in the folder the game plays: mounted again, so the "
                       "game reads them (Longshot copies it again when nothing is open there, else it says it kept it)");
    } else {
        LOG_WARNING(Core, "coop: save: the slots fixed on the title: the folder {} could not be mounted again: the game "
                          "reads them from its next start", g_dir.string());
        if (std::exchange(g_listing, std::nullopt)) Say(kTakenNextStart);
    }
}

bool TakeSaveListStale() {
    std::lock_guard lock(g_mutex);
    return std::exchange(g_list_stale, false);
}

bool TitleUp() {
    std::lock_guard lock(g_mutex);
    return g_title_up;
}

namespace {
std::atomic<int> g_title_focus{-1};        // NoteTitleFocus
}  // namespace

void NoteTitleScreen(bool lives) {
    g_title_screen.Screen(lives);
}

bool TitleScreen() {
    return g_title_screen.Lives();
}

bool OnTitle() {
    return TitleScreen() || TitleUp();
}

void NoteTitleFocus(int button) {
    g_title_focus.store(button);
}

int TitleFocus() {
    return g_title_focus.load();
}

void CancelPendingSwitch(std::string_view why) {
    std::lock_guard lock(g_mutex);
    if (g_pending.empty() || g_suspended) return;
    g_suspended = true;
    LOG_INFO(Core, "coop: save: {}: no switch to the host's save while that file loads (back on the title without "
                   "it, the host's save is offered again)", why);
}

void ResumePendingSwitch() {
    std::lock_guard lock(g_mutex);
    if (g_pending.empty() || !g_suspended || g_in_game) return;
    g_suspended = false;
    LOG_INFO(Core, "coop: save: back on the title with no file loaded: the host's save is offered again");
}

std::string SaveDirectory(const std::string& path, bool account_save) {
    if (!account_save || !UseCoopFolder() || path.empty()) {
        return path;
    }
    std::string out = path;
    while (!out.empty() && (out.back() == '/' || out.back() == '\\')) {
        out.pop_back();
    }
    if (save::is_coop_dir(out)) {
        return out;
    }
    return out + std::string(save::kCoopSuffix);
}

void NoteSaveDir(const std::string& real_path) {
    std::lock_guard lock(g_mutex);
    NoteSaveDirLocked(fs::path(real_path));
}

namespace {
void NoteSaveDirLocked(const fs::path& real_path) {
    fs::path dir = real_path.lexically_normal();
    if (!dir.has_filename()) {
        dir = dir.parent_path();
    }
    if (dir == g_dir) {
        return;
    }
    g_dir = dir;
    LOG_INFO(Core, "coop: save: the game's save folder is {}", g_dir.string());
    // (a run's way home: the player's story is in that folder; the host's save waits for the next title, PendingFrame)
    if (g_guest.unwritten && save::is_coop_dir(g_dir) && !TripHeldLocked()) {
        WriteSlot(*g_guest.unwritten);
        g_guest.unwritten.reset();
    }
}
}  // namespace

namespace {
// fix-slow-handler-event5-0152: what the network thread heard for the save, taken by the next OnFrame. The title's slot
// fixes, a folder switch and a slot's write hold g_mutex for their file work; the network thread waited for it under
// the session's lock, for every message of any type. Their own small lock: only a push or a swap under it.
struct PlayerLeft {
    std::uint8_t player = 0;
};
// The connection dropped, or another player hosts now: what a frame between would have ended, in its place in the queue
// (the frames are left out while g_mutex is busy: a drop and the way back in can both fall in there).
struct RoleEnd {
    bool host = false;    // no host any more, or not now
    bool guest = false;   // no guest of that host any more
};
struct Heard {
    std::variant<PlayerLeft, RoleEnd, proto::SaveAsk, proto::SavePart, proto::SaveOffer, proto::SaveOfferAnswer> what{};
    const coop::net::Client* from = nullptr;   // (an earlier session's are dropped)
    bool is_host = false;                      // the client's, as it was when this came
    bool race = false;
    std::uint8_t host_number = 0;
    std::uint64_t at_us = 0;
    fs::file_time_type at_file{};              // the save folder's clock then: a save written after the ask is fresh
    std::int64_t at_wall_ms = 0;               // this PC's clock then: an offer's age counts from it
    std::string name{};                        // an offer: who offers it; an answer: the host (the number can be another's soon)
};
constexpr std::size_t kMaxHeard = save::kMaxOutboxParts;   // (no frame for long: the oldest parts go, they are asked again)
std::mutex g_heard_mutex;
std::deque<Heard> g_heard;

void TakeHeardLocked(const Heard& heard);

void ForgetHeard() {
    std::lock_guard lock(g_heard_mutex);
    g_heard.clear();
}
// A message of a session, not what ends something.
bool OfSession(const Heard& h) {
    return !std::holds_alternative<PlayerLeft>(h.what) && !std::holds_alternative<RoleEnd>(h.what);
}
std::string NameOf(const coop::net::Client& client, std::uint8_t player) {
    const auto* who = client.find_player(player);
    return who != nullptr ? who->nickname : std::string();
}
}  // namespace

void OnEvent(const coop::net::Event& event, coop::net::Client& client) {
    using coop::net::EventKind;
    Heard heard;
    if (event.kind == EventKind::welcomed) {
        // A new session: the last one's messages no frame took go (its client may have had this one's address), and it
        // ends here if no frame saw its end.
        std::lock_guard lock(g_heard_mutex);
        std::erase_if(g_heard, OfSession);
        heard.what = RoleEnd{.host = true, .guest = true};
        heard.from = &client;
        g_heard.push_back(std::move(heard));
        return;
    }
    if (event.kind == EventKind::player_left) {
        heard.what = PlayerLeft{event.player};
    } else if (event.kind == EventKind::disconnected) {
        heard.what = RoleEnd{.host = true, .guest = true};
    } else if (event.kind == EventKind::host_changed) {
        heard.what = RoleEnd{.host = !client.is_host(), .guest = client.is_host()};
    } else if (event.kind != EventKind::message) {
        return;
    } else if (const auto* ask = std::get_if<proto::SaveAsk>(&event.message)) {
        heard.what = *ask;
    } else if (const auto* part = std::get_if<proto::SavePart>(&event.message)) {
        heard.what = *part;
    } else if (const auto* offer = std::get_if<proto::SaveOffer>(&event.message)) {
        heard.what = *offer;
        heard.name = NameOf(client, offer->player_number);
    } else if (const auto* answer = std::get_if<proto::SaveOfferAnswer>(&event.message)) {
        heard.what = *answer;
        heard.name = NameOf(client, client.host_number());
    } else {
        return;
    }
    heard.from = &client;
    heard.is_host = client.is_host();
    heard.race = client.race();
    heard.host_number = client.host_number();
    heard.at_us = CoopEvery::NowUs();
    heard.at_file = fs::file_time_type::clock::now();
    heard.at_wall_ms = WallMs();
    std::lock_guard lock(g_heard_mutex);
    if (g_heard.size() >= kMaxHeard) {   // (an offer, an answer or a leave comes once)
        const auto part = std::find_if(g_heard.begin(), g_heard.end(), [](const Heard& h) {
            return std::holds_alternative<proto::SavePart>(h.what);
        });
        g_heard.erase(part != g_heard.end() ? part : g_heard.begin());
    }
    g_heard.push_back(std::move(heard));
}

namespace {
// Under g_mutex, from OnFrame.
void TakeHeardLocked(const Heard& heard) {
    if (const auto* left = std::get_if<PlayerLeft>(&heard.what)) {
        g_planner.forget(left->player);
        if (g_book.left(left->player) == save::OfferBook::Got::failed) GettingFailedLocked();
        OfferRowsLocked();
        return;
    }
    if (const auto* end = std::get_if<RoleEnd>(&heard.what)) {
        if (end->host) HostEndLocked();
        if (end->guest) OfferSentEndLocked();
        return;
    }
    if (const auto* ask = std::get_if<proto::SaveAsk>(&heard.what)) {
        if (heard.is_host) {
            // A file played (not the title, not a new game never saved) where the game can be asked for its own
            // autosave (Hookshot, SetSaveRequests): the ask waits for that save (save::Planner's round, case 1 of
            // the join's state: the file on disk is only as new as our last door).
            // (a run: our game's autosave would be the run file's; the story slot on disk goes at once)
            const bool fresh = g_save_requests && g_in_game && !g_trial && !g_played.new_game(g_in_game, g_title_seen);
            const bool open = g_planner.round_open();
            if (g_planner.on_ask(ask->player_number, heard.at_us,
                                 fresh ? std::optional(heard.at_file) : std::nullopt)) {
                if (fresh && !open) g_save_request_due.store(true, std::memory_order_release);   // (a new round)
                LOG_INFO(Core, "coop: save: player {} asked for our save{}", ask->player_number,
                         !fresh ? "" : open ? " (it waits for the save already asked of our game)"
                                            : " (our game is asked for its own autosave first)");
            } else {
                LOG_WARNING(Core, "coop: save: player {} asked for our save again within 10 s: ignored",
                            ask->player_number);
            }
        }
        return;
    }
    if (const auto* offer = std::get_if<proto::SaveOffer>(&heard.what)) {
        if (heard.is_host) OfferHeardLocked(*offer, heard.race, heard.name, heard.at_wall_ms);
        return;
    }
    if (const auto* answer = std::get_if<proto::SaveOfferAnswer>(&heard.what)) {
        if (!heard.is_host) OfferAnsweredLocked(*answer, heard.host_number, heard.name);
        return;
    }
    const auto* part = std::get_if<proto::SavePart>(&heard.what);
    if (part == nullptr) {
        return;
    }
    if (part->reason == proto::SaveReason::offered) {   // (a guest's save on its way to us: never our own transfer's)
        if (heard.is_host) OfferPartLocked(*part, heard.at_us);
        return;
    }
    if (g_own_race && heard.race) {
        return;   // (race mode, our own saves: a host's save that still comes is nothing to announce or keep)
    }
    save::note_part(g_guest, part->transfer_id, heard.at_us);   // (a new transfer: gave_up ends)
    if (part->player_number == heard.host_number && !heard.is_host) {
        Say(g_lines.on_part(part->transfer_id, part->count));
    }
    switch (g_guest.assembler.add(*part, heard.host_number)) {
    case save::Assembler::Result::partial:
        return;
    case save::Assembler::Result::refused:
        LOG_WARNING(Core, "coop: save: a save part refused (from player {}, transfer {}, part {} of {})",
                    part->player_number, part->transfer_id, part->index + 1, part->count);
        save::note_dropped(g_guest);   // (nothing kept: asked again as if nothing came, save::reask_due)
        return;
    case save::Assembler::Result::bad_crc:
        LOG_WARNING(Core, "coop: save: the host's save (transfer {}) came damaged (CRC); asking again in {} s",
                    part->transfer_id, save::kGuestReaskUs / 1'000'000);
        save::note_dropped(g_guest);   // (asked again, save::reask_due; the host's round sends after its next save)
        g_lines.on_failed();
        Say("The host's save came damaged; it is sent again after the host's next save.");
        return;
    case save::Assembler::Result::complete:
        break;
    }
    const auto packed = g_guest.assembler.take();
    if (save::is_no_save(packed)) {
        LOG_INFO(Core, "coop: save: the host has no save yet (a new game): this game keeps its own saves");
        g_guest.no_save = true;
        g_pending.clear();   // (nothing to switch to)
        g_lines.on_no_save();
        Say("The host has no save yet: New Game starts one, Continue plays your own.");
        return;
    }
    const auto slot = save::unpack(packed);
    if (!slot) {
        LOG_WARNING(Core, "coop: save: the host's save (transfer {}) is not a save slot", part->transfer_id);
        save::note_write_failed(g_guest);   // nothing is on its way now (else Resync says "already on its way")
        g_lines.on_failed();
        Say("The host's save could not be read (see the log): play your own save, or join again.");
        return;
    }
    LOG_INFO(Core, "coop: save: the host's save is in ({} bytes, {}, transfer {})", packed.size(),
             part->reason == proto::SaveReason::host_load ? "the host loaded a save" : "asked on joining",
             part->transfer_id);
    if (g_dir.empty() || !g_pending.empty()) {
        // Written when the game opens its save folder, or (Hookshot) into the co-op folder at the next frame and
        // only then switched to (PendingFrame).
        g_guest.unwritten = *slot;
        return;
    }
    if (g_root && g_remount && save::is_coop_dir(StoryDirLocked())) {
        // (rejoin-host-273-2) Hookshot, the game already on the co-op folder (the host loaded a save): never written
        // into the folder the game has mounted (Longshot 3.1 plays its work copy, and its next Commit writes over a
        // file put under it). It waits for the title's menu, where the game leaves the folder, the save is written,
        // and the folder is mounted anew with it (PendingFrame, save::old_coop_first): as on a join.
        g_guest.unwritten = *slot;
        g_pending = StoryDirLocked();
        LOG_INFO(Core, "coop: save: the host's next save is kept for the title's menu: written and switched to there "
                       "(never under the save folder the game has mounted)");
        return;
    }
    WriteSlot(*slot);
}

// Under g_mutex, from OnFrame: the Lobby tab's Resync from host (save::resync_check). The guest's save session starts
// again as on joining: the next OnFrame asks the host, the parts come, the slot waits for the title's menu
// (PendingFrame) and is then written into the co-op folder and switched to. Its own saves are never touched.
// Under g_mutex: the host's save is on its way (whole and waiting to be written, parts coming, or asked and not yet
// answered).
bool SaveComingLocked() {
    return save::save_coming(g_guest, CoopEvery::NowUs(), CoopEvery::kSaveStuckUs);
}

// Under g_mutex, from OnFrame: a guest back on the title after playing a file asks for the host's save again, the
// same ask as Resync from host (AskAtTitle), so the next load is the host's save. Quiet when it does not go (the
// button explains itself; this was never pressed): an ask already waiting or a save coming, no folder switch, a
// guest that keeps its own saves (g_use off: LICHII_COOP_TEST_OWN_SAVE, a failed switch), the session over.
void TitleResync(bool connected_guest) {
    save::TitleResync t;
    t.title_came = true;
    t.connected_guest = connected_guest;
    t.played_in_session = true;
    t.on = EnvText("LICHII_COOP_TITLE_RESYNC") != "0";
    t.can_switch = g_root && g_remount && !g_dir.empty();
    t.plays_hosts_save = g_use;
    t.ask_waiting = !g_pending.empty() || SaveComingLocked();
    if (!save::title_resync_due(t)) return;
    AskAtTitle();   // asks at once (OnFrame), as on joining; written and switched to on the title's menu
    LOG_INFO(Core, "coop: save: back on the title as a guest: asking for the host's save again, so the next load is "
                   "the host's");
    Say(std::string(save::GuestNotices::kTitleAsked));
}

// Under g_mutex: why the Resync row is held off now ("" it is not): the same lines the press says in the chat.
std::string ResyncHeldLocked() {
    if (!g_root || !g_remount || g_dir.empty()) {
        return "Resync from host: this game cannot switch its save folder (see the log).";
    }
    if (!g_guest_live) return "Resync from host: only a guest in a session can ask for the host's save.";
    if (g_own_race && g_race_now) return std::string(save::GuestNotices::kRaceOwn);
    return {};
}

void Resync(bool connected_guest, const coop::net::Client& client) {
    if (connected_guest && g_own_race && g_race_now) {   // (row 378b: the ask would be given up the next frame)
        LOG_INFO(Core, "coop: save: resync from host: refused (race mode: this guest keeps its own saves)");
        Say(std::string(save::GuestNotices::kRaceOwn));
        return;
    }
    switch (save::resync_check(connected_guest, g_root && g_remount && !g_dir.empty(), SaveComingLocked())) {
    case save::ResyncCheck::not_guest:
        // (row 620: the inputs, so a report names the case: a reconnect, a host migration, a choice not made yet)
        LOG_INFO(Core, "coop: save: resync from host: refused (not a guest in a session: state {}, player {}, host "
                       "player {}, hosts {}, live {}, decided {}, over {}, ended {}, in game {}, this client {})",
                 static_cast<int>(client.state()), client.player_number(), client.host_number(), client.is_host(),
                 g_live, g_decided, g_over_now, g_ended, g_in_game, &client == g_decided_client);
        Say("Resync from host: only a guest in a session can ask for the host's save.");
        return;
    case save::ResyncCheck::no_switch:
        LOG_INFO(Core, "coop: save: resync from host: refused (this game's save folder cannot switch)");
        Say("Resync from host: this game cannot switch its save folder (see the log).");
        return;
    case save::ResyncCheck::coming:
        LOG_INFO(Core, "coop: save: resync from host: the host's save is already on its way");
        Say("Resync from host: the host's save is already on its way.");
        return;
    case save::ResyncCheck::go:
        break;
    }
    AskAtTitle();   // asks again at once (OnFrame), as on joining
    LOG_INFO(Core, "coop: save: resync from host: asking the host for its save again ({}; switched to on the "
                   "title's menu)", g_in_game ? "a file is loaded" : "no file loaded");
    Say(g_in_game ? "Resync from host: the host's save is coming. Go back to the title and load it once the chat "
                    "says Success."
                  : "Resync from host: the host's save is coming. Load a save once the chat says Success.");
}
}  // namespace

namespace {
// Under g_mutex, the host: the playthrough its game plays (a slot of its own, or a new game), so each has its own race
// with each guest (row 63, CoopGoldMode::SetPlaythrough). The slot unknown: the last one stays.
void PlaythroughLocked(bool new_game) {
    if (!g_playthroughs) g_playthroughs.emplace(CoopGoldMode::RaceDir());
    std::string id;
    if (new_game && !g_playthrough_new) {
        g_playthrough_new = true;
        id = g_playthroughs->OnNewGame();
        g_playthrough_slot.reset();   // (its first save, even into the slot played before, takes the new game's id)
        if (CoopGoldMode::NotShared()) {
            LOG_INFO(Core, "coop: save: a new game: each guest's Gold Skulltula race with it starts from 0");
        }
    }
    if (!new_game) g_playthrough_new = false;
    if (g_played.slot() && g_played.slot() != g_playthrough_slot) {
        g_playthrough_slot = g_played.slot();
        id = g_playthroughs->OnSlot(g_played.slot()->filename().string(),
                                    g_played.source() == save::PlayedSlot::Source::write);
    }
    if (!id.empty()) CoopGoldMode::SetPlaythrough(std::move(id));
}

// Under g_mutex, the host, after PlaythroughLocked (the slot loaded has its id): the save the group follows is older
// than another one of the same play. One chat line; the save loaded stays the group's (an older one may be meant).
// `decided`: a save load of ours that decides for the group (FLAG_RESET). A slot the game saved into is the newest.
// Not a host after a migration (HostsOwn): it plays the group's values, not a save it picked for the group.
void NewerSaveLocked(bool decided) {
    if (!std::exchange(g_newer_connected, true) || decided) g_newer_due = true;
    if (decided && std::exchange(g_taken_loaded, false)) g_newer_due = false;   // (the one just taken, on purpose)
    if (g_newer_due && g_played.slot() && g_playthroughs && CoopGoldMode::HostsOwn()) {
        g_newer_due = false;
        // (never the co-op folder: its slots are copies of one save, written one after the other; never a slot known by
        // the game's write: that is the newest, but its file has the old time until the save is in it)
        if (g_played.source() != save::PlayedSlot::Source::write &&
            !save::is_coop_dir(g_played.slot()->parent_path())) {
            const auto newest = save::newest_slot(g_played.slot()->parent_path());
            const auto newer = save::newer_slot_of_play(*g_played.slot(), g_playthroughs->Slots());
            const std::string name = g_played.slot()->filename().string();
            if (newer) {
                LOG_INFO(Core, "coop: save: we play {}, and {} of the same playthrough was saved {} s after it: the "
                               "group follows {}",
                         name, newer->slot.filename().string(), newer->after.count(), name);
                if (std::pair told{*g_played.slot(), newer->slot}; told != g_newer_told) {
                    g_newer_told = std::move(told);
                    g_newer_line = save::newer_save_line(*newer);
                }
            } else if (newest && newest->filename() != g_played.slot()->filename()) {
                LOG_INFO(Core, "coop: save: we play {}; the newest save on disk is {}, of another playthrough or not "
                               "known to be of this one",
                         name, newest->filename().string());
            }
        }
    }
    if (g_in_game && !g_newer_line.empty()) Say(std::exchange(g_newer_line, {}));
}

// Under g_mutex: nothing is offered any more (no session, not its host, another game). A save already written stays.
// `session` false: only another game of this host's: what the guests offered is known on, should it load this one again.
void OfferEndLocked(bool session) {
    if (g_take || g_getting) {
        LOG_INFO(Core, "coop: save: the newer save was not taken: this game does not host that game any more");
        Say(std::string("The newer save was not taken: you do not host that game any more.") +
            (g_take ? " It stays kept on this PC." : ""));
    }
    g_getting.reset();
    g_book.stop();
    if (session) {
        g_book.clear();
        g_book_names.clear();
        g_answers.clear();
        if (g_hosting_ms) g_hosted.push_back({*g_hosting_ms, WallMs()});
        g_hosting_ms.reset();
    }
    CoopGoldMode::SetGroupSave(false);
    g_take.reset();
    g_offers.clear();
    g_offers_down.clear();
    g_offer_line.clear();
    g_offer_game.clear();
    g_base.reset();
    g_offer_connected = g_offer_due = false;
    g_offer_lines = 0;
}

// Under g_mutex: the chat line for a row, said once Link is in the game or on the title.
void OfferLineLocked(const save::GroupOffer& offer) {
    if (g_offer_lines >= kMaxOfferLines) return;
    ++g_offer_lines;
    g_offer_line = save::offer_line(offer, WhoLocked(offer));
}

// Under g_mutex, phase 3: the rows of the guests' offers made anew against the save the group follows: an offer came or
// went, or another save was loaded. A save that is on this PC too is one row, this PC's.
void OfferRowsLocked() {
    std::erase_if(g_offers, [](const auto& o) { return !o.from.empty(); });
    std::erase_if(g_offers_down, [](const auto& o) { return !o.from.empty(); });
    const fs::path store = GroupStoreLocked();
    if (!g_base || !g_hosting_ms || store.empty() || g_offer_game.empty() ||
        save::is_coop_dir(g_base->slot.parent_path())) {
        return;
    }
    for (auto& o : g_book.rows(store, g_offer_game, *g_base, SeedsWord(), *g_hosting_ms, g_hosted)) {
        const std::string id = o.id();
        const auto here = [&](const auto& l) { return l.from.empty() && l.id() == id; };
        if ((g_take && g_take->id() == id) || (g_getting && g_getting->id() == id) ||
            (g_taken && g_taken->copy.dir.filename().string() == id) ||   // (in the Load list already)
            std::any_of(g_offers.begin(), g_offers.end(), here) ||
            std::any_of(g_offers_down.begin(), g_offers_down.end(), here)) {
            continue;
        }
        (TurnedDownLocked(id) ? g_offers_down : g_offers).push_back(std::move(o));
    }
    std::stable_sort(g_offers.begin(), g_offers.end(), [](const auto& a, const auto& b) {
        return a.save.tag.saved_ms > b.save.tag.saved_ms;
    });
}

// Under g_mutex, the host: a guest has a save of a game of ours. A row (and a line) only if it is newer than the save the
// group follows, now or after a later load of ours.
void OfferHeardLocked(const proto::SaveOffer& offer, bool race, const std::string& name, std::int64_t now_ms) {
    if (!g_offer_on.load(std::memory_order_relaxed) || race) return;
    g_book_names[offer.player_number] = name;
    if (!g_book.hear(offer, now_ms)) {
        OfferRowsLocked();
        return;
    }
    const auto before = g_offers;
    OfferRowsLocked();
    const auto row = std::find_if(g_offers.begin(), g_offers.end(), [&](const auto& o) {
        return !o.from.empty() && std::none_of(before.begin(), before.end(), [&](const auto& b) { return b.id() == o.id(); });
    });
    LOG_INFO(Core, "coop: save: player {} offers its kept save of this game ({} bytes, {} min old{}): {}", offer.player_number,
             offer.total_size, offer.age_s / 60, offer.led ? ", saved without this host" : "",
             row != g_offers.end() ? "newer than the one the group follows" : "no new row (not newer, or known already)");
    if (row != g_offers.end() && save::offer_line_due(*row)) OfferLineLocked(*row);
}

// Under g_mutex: the save Take was answered for does not come: nothing was written anywhere.
void GettingFailedLocked() {
    if (!g_getting) return;
    const save::GroupOffer offer = *std::exchange(g_getting, std::nullopt);
    LOG_WARNING(Core, "coop: save: the newer save of player {} did not arrive", offer.from.front());
    Say(WhoLocked(offer) + "'s save did not arrive. Nothing was changed.");
}

// Under g_mutex: what became of the save we are getting (its parts, or the wait for them).
void GettingLocked(save::OfferBook::Got got, const proto::SaveOfferAnswer& answer) {
    using Got = save::OfferBook::Got;
    if (got == Got::nothing) return;
    if (got == Got::again) {
        LOG_WARNING(Core, "coop: save: the newer save of player {} came damaged or stopped: asked for once more",
                    answer.to_player);
        g_answers.push_back(answer);
        return;
    }
    if (got == Got::failed) {
        GettingFailedLocked();
        OfferRowsLocked();
        return;
    }
    const auto bytes = g_book.bytes();
    if (!g_getting) return;
    save::GroupOffer offer = *std::exchange(g_getting, std::nullopt);
    std::string why;
    if (!save::store_offered(offer, bytes, why)) {
        LOG_WARNING(Core, "coop: save: the newer save of player {} could not be kept here: {}", offer.from.front(), why);
        Say(WhoLocked(offer) + "'s save could not be written on this PC (see the log). Nothing was changed.");
        return;
    }
    LOG_INFO(Core, "coop: save: the newer save of player {} is in ({} bytes)", offer.from.front(), bytes.size());
    offer.from.clear();   // (a kept copy of this PC now, until the game loaded it)
    TakeLocked(offer);
}

void OfferPartLocked(const proto::SavePart& part, std::uint64_t now_us) {
    proto::SaveOfferAnswer answer;
    const auto got = g_book.part(part, now_us, answer);
    GettingLocked(got, answer);
}

// Under g_mutex, each frame of a host, after OfferFrameLocked.
void OfferSendLocked(coop::net::Client& client) {
    proto::SaveOfferAnswer answer;
    const auto got = g_book.wait(CoopEvery::NowUs(), answer);
    GettingLocked(got, answer);
    while (!g_answers.empty() && client.send(proto::Message{g_answers.front()})) g_answers.pop_front();
}

// Under g_mutex: this game is no connected host now: what it had for its guests goes (hosting again: NewerSaveLocked looks
// again, H10's wait starts anew).
void HostEndLocked() {
    g_newer_connected = false;
    g_newer_line.clear();
    g_slot_unknown_since.reset();
    g_outbox.clear();
    OfferEndLocked();
}

// Under g_mutex: this game is no guest of that host any more.
void OfferSentEndLocked() {
    g_offer_sent.clear();
    g_offer_games.clear();
    g_offer_outbox.clear();
    g_offer_host = 0;
}

// Under g_mutex, each frame of a guest: once per game the session plays, our kept copies of it are offered to a host that
// takes them (what they are, not the files); then the parts of the one it took, a frame each.
void OfferGuestFrameLocked(coop::net::Client& client) {
    if (g_offer_host != client.host_number()) OfferSentEndLocked();
    g_offer_host = client.host_number();
    if (!g_offer_outbox.empty()) {
        if (client.send(proto::Message{g_offer_outbox.front()})) g_offer_outbox.pop_front();
        if (g_offer_outbox.empty()) {
            LOG_INFO(Core, "coop: save: our newer save of this game was sent to the host");
            const auto* host = client.find_player(client.host_number());
            Say((host != nullptr ? host->nickname : std::string("The host")) + " took your newer save of this game.");
        }
        return;
    }
    if (!g_offer_on.load(std::memory_order_relaxed) || !g_remount || client.race() || !CoopGoldMode::HostTakesGroupSave()) {
        return;
    }
    const std::string game = CoopGoldMode::RaceId();
    const std::string seeds = SeedsWord();
    if (game.empty() || seeds == "?" || g_offer_games.count(game) != 0) return;
    // (joined with a file of our own loaded: the co-op folder's copy is not kept yet)
    if (!g_tagged_now && !g_dir.empty()) KeepGroupLocked(save::coop_dir_of(save::own_dir_of(g_dir)));
    for (auto& kept : save::saves_to_offer(GroupStoreLocked(), game, seeds)) {
        if (g_offer_sent.size() >= save::kMaxOffersSent) break;
        const std::uint32_t id = g_offer_id + 1;
        const auto offer = save::make_offer(kept, id, WallMs());
        if (!offer || std::any_of(g_offer_sent.begin(), g_offer_sent.end(),
                                  [&](const OfferSent& s) { return s.save.dir == kept.dir; })) {
            continue;
        }
        if (!client.send(proto::Message{*offer})) return;   // (the next frame goes on)
        g_offer_id = id;
        LOG_INFO(Core, "coop: save: our kept save of this game offered to the host ({} min old{})", offer->age_s / 60,
                 offer->led ? ", saved without it" : "");
        g_offer_sent.push_back({id, std::move(kept)});
    }
    g_offer_games.insert(game);
}

// Under g_mutex, a guest: the host's player answered.
void OfferAnsweredLocked(const proto::SaveOfferAnswer& answer, std::uint8_t host_number, const std::string& host_name) {
    const auto it = std::find_if(g_offer_sent.begin(), g_offer_sent.end(),
                                 [&](const OfferSent& s) { return s.id == answer.offer_id; });
    if (it == g_offer_sent.end()) return;
    if (answer.answer == proto::SaveAnswer::keep) {
        LOG_INFO(Core, "coop: save: the host keeps the save it loaded: ours stays kept on this PC");
        Say((!host_name.empty() ? host_name : std::string("The host")) +
            " keeps the older save. Yours stays kept on this PC.");
        return;
    }
    const auto parts = save::split(save::packed_kept(it->save), NextTransferId(), proto::SaveReason::offered,
                                   host_number);
    g_offer_outbox.assign(parts.begin(), parts.end());   // (asked once more: from the start)
    if (parts.empty()) {
        LOG_WARNING(Core, "coop: save: the host takes our kept save, but it cannot be read any more");
        return;
    }
    LOG_INFO(Core, "coop: save: the host takes our kept save: sending it ({} parts)", parts.size());
}

// Under g_mutex, the host of its own session: the kept copies of its game that are newer than `base`, the save the group
// follows. The co-op folder of this PC is a copy too (this game was a guest of its own game after a migration).
void OfferLookLocked(save::PlayedBase base) {
    g_offers.clear();
    g_offers_down.clear();
    g_offer_line.clear();
    g_base = std::move(base);
    const fs::path store = GroupStoreLocked();
    if (store.empty() || g_offer_game.empty() || save::is_coop_dir(g_base->slot.parent_path())) return;
    if (!save::is_coop_dir(g_dir)) KeepGroupLocked(save::coop_dir_of(g_dir), false);
    int left_out = 0;
    g_offers = save::offers_here(store, g_offer_game, *g_base, SeedsWord(), &left_out);
    if (left_out != 0) {
        LOG_INFO(Core, "coop: save: {} newer save(s) of this game kept on this PC not offered: another seed", left_out);
    }
    for (auto& id : save::load_kept_older(store)) {   // (Keep in an earlier session)
        if (!TurnedDownLocked(id)) g_offers_kept.push_back(std::move(id));
    }
    std::erase_if(g_offers, [](const auto& o) {
        if (g_take && g_take->id() == o.id()) return true;
        if (!TurnedDownLocked(o.id())) return false;
        g_offers_down.push_back(o);
        return true;
    });
    OfferRowsLocked();
    if (!g_offers_down.empty()) {
        LOG_INFO(Core, "coop: save: {} newer save(s) of this game turned down before (Keep): no row", g_offers_down.size());
    }
    for (const auto& o : g_offers) {
        LOG_INFO(Core, "coop: save: a newer save of this game is kept on {}: saved {} s after {}{}{}",
                 o.from.empty() ? "this PC" : "a guest's PC", o.after.count(), g_base->slot.filename().string(),
                 o.continues ? ", played on from it" : "", o.save.tag.led() ? ", without its host" : "");
    }
    const auto said = std::find_if(g_offers.begin(), g_offers.end(), save::offer_line_due);
    if (said != g_offers.end()) OfferLineLocked(*said);
}

// Under g_mutex, each frame of a host (not in race mode, not in a run), after PlaythroughLocked: looks once when the
// session starts and at each load of ours that decides, against the slot as that load read it.
void OfferFrameLocked(bool decided) {
    if (!g_offer_on.load(std::memory_order_relaxed) || !g_remount || !CoopGoldMode::HostsOwn()) return;
    if (!std::exchange(g_offer_connected, true) || decided) g_offer_due = true;
    if (!g_hosting_ms) g_hosting_ms = WallMs();
    if (const std::string game = CoopGoldMode::RaceId(); game != g_offer_game) {
        if (!g_offer_game.empty()) OfferEndLocked(false);   // (another play was loaded: its own look follows)
        g_offer_connected = g_offer_due = true;
        g_offer_game = game;
    }
    if (g_offer_due && g_played.slot()) {
        g_offer_due = false;
        std::optional<save::PlayedBase> base;
        if (g_played.source() != save::PlayedSlot::Source::write) {
            base = save::played_base(*g_played.slot());
        } else if (g_load_stamp && g_load_stamp->slot.parent_path() == g_played.slot()->parent_path()) {
            base = save::PlayedBase{g_load_stamp->slot, g_load_stamp->saved_ms, std::nullopt};
        }
        if (base) OfferLookLocked(std::move(*base));
    }
    // (a guest's offer can be judged, and taken: the settings say so, and guests offer theirs)
    CoopGoldMode::SetGroupSave(g_base && !save::is_coop_dir(g_base->slot.parent_path()) && !GroupStoreLocked().empty());
    if ((g_in_game || OnTitleLocked()) && !g_offer_line.empty()) Say(std::exchange(g_offer_line, {}));
}

// Under g_mutex, a session: New Game was picked on the co-op folder: what it saves there is no save of the group's, so the
// group's copy is kept as it is now and the slots lose their tag.
void NewGameInGroupLocked() {
    const fs::path& dir = StoryDirLocked();
    if (g_trial || !save::is_coop_dir(dir) || !g_played.new_game(g_in_game, g_title_seen)) {
        g_group_new_game = false;
        return;
    }
    if (std::exchange(g_group_new_game, true)) return;
    if (!KeepGroupLocked(dir)) {   // (a full disk: the tag stays, so the next join tries to keep the newer save again)
        Say("There is no room to keep your newer save of this game. Free some disk space before you play on.");
        return;
    }
    save::drop_group_tag(dir);
    g_held_tag.reset();
}
}  // namespace

void OnFrame(coop::net::Client& client, bool host_reset, bool host_kept) {
    // (this thread only, under the session's lock) g_mutex busy with another thread's file work: the next frame does
    // it, with what this one was told, so the session's lock is not held for that work.
    static bool reset_kept = false;
    static bool kept_kept = false;
    static const coop::net::Client* kept_for = nullptr;
    if (kept_for != &client) reset_kept = kept_kept = false;
    kept_for = &client;
    host_reset = std::exchange(reset_kept, false) || host_reset;
    host_kept = std::exchange(kept_kept, false) || host_kept;
    std::unique_lock lock(g_mutex, std::try_to_lock);
    if (!lock.owns_lock()) {
        reset_kept = host_reset;
        kept_kept = host_kept;
        return;
    }
    std::deque<Heard> heard;
    {
        std::lock_guard in(g_heard_mutex);
        heard.swap(g_heard);
    }
    for (const Heard& h : heard) {
        if (h.from == &client) TakeHeardLocked(h);
    }
    // rca-trial-bystander-0144 fix 5.1: a game that plays its run file is in the run's world (coop/protocol/
    // scene_world.hpp). It flips on the title (the trial folder mounts there), where no scene is sent.
    if (client.run_world() != g_trial) {
        client.set_run_world(g_trial);
        LOG_INFO(Core, "coop: save: our scenes on the wire: {}", g_trial ? "the run's world (T~ + name; the story's read ~ + name)"
                                                                           : "the story's world (a run's read ~ + name)");
    }
    SwitchFrame(client);
    const bool connected = client.state() == coop::net::State::connected && client.host_number() != 0;
    g_race_now = client.race();
    g_guest_live = connected && !client.is_host() && g_live;
    if (std::exchange(g_resync, false)) Resync(g_guest_live, client);
    if (std::exchange(g_title_ask, false)) {
        // design-rogue-core P1d: a Trial of Courage run's trips to the title are not a guest's own load: no ask (the
        // host's save would be written and switched to over the run file, or over the story trip home).
        if (CoopRogue::RunOn() || CoopRogue::FlagsLocal() || g_trial) {
            LOG_INFO(Core, "coop: save: on the title in a Trial of Courage run: no ask for the host's save");
        } else {
            TitleResync(g_guest_live);
        }
    }
    if (!connected || !client.is_host()) HostEndLocked();
    if (!connected || client.is_host()) OfferSentEndLocked();
    if (connected) NewGameInGroupLocked();
    if (!connected) return;
    if (!client.is_host()) {
        OwnWalkLocked();
        HeldTagLocked();
        OfferGuestFrameLocked(client);
        // A transfer that stopped part way (a part lost): said once; the guest
        // asks again (save::reask_due), and the host's next send starts again.
        if (!g_guest.said_stuck && g_guest.assembler.received() != 0 &&
            g_guest.assembler.received() < g_guest.assembler.count() &&
            CoopEvery::NowUs() - g_guest.last_part_us > CoopEvery::kSaveStuckUs) {
            g_guest.said_stuck = true;
            LOG_WARNING(Core, "coop: save: the host's save (transfer {}) stopped at part {} of {} "
                              "for 10 s; asking again soon",
                        g_guest.assembler.transfer_id(), g_guest.assembler.received(), g_guest.assembler.count());
        }
        // (Hookshot: only while the switch to the host's save is still wanted.)
        const bool want = g_root ? g_use && !g_pending.empty() : UseCoopFolder();
        const std::uint64_t now = CoopEvery::NowUs();
        if (want && (!g_guest.asked || save::reask_due(g_guest, now))) {
            const bool again = g_guest.asked;
            const bool stalled = g_guest.assembler.received() != 0;
            const bool dropped = again && g_guest.dropped;
            if (client.send(proto::Message{proto::SaveAsk{}})) {
                g_guest.asked = true;
                g_guest.asked_us = now;
                g_guest.dropped = false;   // (said below; a later drop is noted again)
                g_lines.on_asked(now);   // (the first ask starts kWaiting's clock)
                ++g_guest.asks;
                if (dropped) {
                    LOG_INFO(Core, "coop: save: asked again after a damaged transfer (transfer {}; ask {} of {})",
                             g_guest.transfer, g_guest.asks, save::kGuestMaxAsks);
                } else {
                    LOG_INFO(Core, "coop: save: asked the host (player {}) for its save{}", client.host_number(),
                             again ? fmt::format(" again ({} in {} s; ask {} of {})",
                                                 stalled ? "the transfer stopped: no part" : "nothing came",
                                                 save::kGuestReaskUs / 1'000'000, g_guest.asks, save::kGuestMaxAsks)
                                   : std::string());
                }
            }
        } else if (want && save::give_up_due(g_guest, now)) {
            // The last ask got nothing whole either: stop waiting, so a later own load is not "too early".
            g_guest.gave_up = true;
            Say(g_lines.on_gave_up());
            LOG_WARNING(Core, "coop: save: the host's save did not come after {} asks; playing on without it",
                        g_guest.asks);
        }
        // row 600/620: once, the host's round may wait on its game's own save (a talk or a cutscene)
        if (want && g_guest.asked && !g_guest.gave_up) Say(g_lines.on_wait(now));
        return;
    }
    if ((host_reset || host_kept) && g_trial) {
        // design-rogue-core P1d: our folder is the trial folder (the run file): the guests never get it as our save.
        LOG_INFO(Core, "coop: save: a save load in the trial folder: not sent to the guests (Trial of Courage run)");
    } else if (host_reset || host_kept) {
        const auto before = g_played.slot();
        g_played.on_load_seen();
        LogPlayed(before);
        const bool known = g_played.slot().has_value();
        // Row 360: after a kept load the file on disk is older than our game (the group's progress went back in):
        // every guest gets the game's next save instead (a door or a save point), as for a slot not known.
        g_planner.on_host_load(fs::file_time_type::clock::now(), known && !host_kept);
        if (host_kept) {
            LOG_INFO(Core, "coop: save: we loaded a save behind the group: every guest gets our game's next save "
                           "(the group's progress in it), not that file (row 360)");
        } else if (known) {
            LOG_INFO(Core, "coop: save: we loaded {}: every guest gets it now", g_played.slot()->filename().string());
        } else {
            LOG_INFO(Core, "coop: save: we loaded a save (which slot is not known here): every guest gets it "
                           "after the game's next save (a door or a save point)");
        }
    }
    // A new game not saved yet: the guests hear "no save yet", never another slot of ours (player report 120).
    // trial-saves-trips-0144: during a run our save is the story slot the run file was made from (the newest of the
    // folder the trip left), never the trial folder; and the run file's slot_00 is no playthrough of ours, so the game id
    // stays (the guests' own values are kept by it).
    const bool new_game = !g_trial && g_played.new_game(g_in_game, g_title_seen);
    if (!g_trial) {
        PlaythroughLocked(new_game);
        if (!client.race()) {   // (race mode: every player's own saves, no group's)
            GoldMixedLocked();
            NewerSaveLocked(host_reset);
        }
        // (race mode: no saves cross. A server with no hosting game, the official public game: its first player only holds
        // the save, has no host's page to answer on, and strangers' saves are no business of it.) No entry in our settings then.
        if (!client.race() && !client.no_host()) {
            OfferFrameLocked(host_reset);
            OfferSendLocked(client);
        } else {
            OfferEndLocked();
        }
    }
    // design-progress-loss-0152 H10: a file played whose slot is not known (the emulator, a load whose read was not
    // seen). On the title nothing is played yet: the save sent there is followed by the one the host then loads.
    const auto unknown_before = g_slot_unknown_since;
    g_slot_unknown_since = save::slot_unknown_since(unknown_before, g_played, g_trial || new_game, g_in_game,
                                                    host_reset || host_kept, fs::file_time_type::clock::now());
    if (g_slot_unknown_since != unknown_before) g_guess_logged = false;
    const fs::path& story = StoryDirLocked();
    // Twice a second: what the host owes (it reads the folder's file times).
    if (!story.empty() && !g_planner.idle() && g_folder_every.Due(CoopEvery::NowUs())) {
        const auto newest = new_game ? std::nullopt : save::newest_write(story);
        const bool round = g_planner.round_open();
        if (g_planner.guess_held(newest, g_slot_unknown_since, CoopEvery::NowUs()) && !std::exchange(g_guess_logged, true)) {
            LOG_INFO(Core, "coop: save: which slot our game plays is not known here: the guests that asked wait for "
                           "our game's next save (a door or a save point), at most {} s, before the newest on disk, "
                           "which may be another save",
                     save::Planner::kFreshSaveCapUs / 1'000'000);
        }
        const auto sends = g_planner.due(newest, CoopEvery::NowUs(), g_slot_unknown_since);
        if (round && !g_planner.round_open() && !sends.empty() && !sends.front().no_save &&
            sends.front().reason == proto::SaveReason::join) {
            const auto waited_s = g_planner.last_round_waited_us() / 1'000'000;
            switch (g_planner.last_round_ended()) {
            case save::Planner::RoundEnd::cooled:
                // row 583: the game's cooldown after its own save outlasts the wait: that save is (nearly) the game now
                if (sends.front().fresh) {
                    LOG_INFO(Core, "coop: save: our game is in its cooldown after its own save (at most {} s ago): "
                                   "the guests get that save at once, the game as it is now",
                             save::Planner::kRecentSaveUs / 1'000'000);
                } else {
                    LOG_WARNING(Core, "coop: save: our game is in its autosave cooldown for longer than the wait and "
                                      "its last save is more than {} s old: sending our last save on disk at once, "
                                      "not the game as it is now",
                                save::Planner::kRecentSaveUs / 1'000'000);
                }
                break;
            case save::Planner::RoundEnd::saved:
                LOG_INFO(Core, "coop: save: our game saved after the ask ({} s): the guests get the game as it is now",
                         waited_s);
                break;
            case save::Planner::RoundEnd::off:
                LOG_WARNING(Core, "coop: save: our game's autosave is off (its own setting): sending our last save on "
                                  "disk at once, not the game as it is now");
                break;
            case save::Planner::RoundEnd::cap:
                // row 600/620: the game took the ask, or only its player state refused (a talk or a cutscene)
                LOG_WARNING(Core, "coop: save: our game did not save within {} s of the ask (it took the ask or was in "
                                  "a talk or a cutscene the whole wait): sending our last save on disk, not the game "
                                  "as it is now",
                            save::Planner::kFreshSaveCapUs / 1'000'000);
                break;
            case save::Planner::RoundEnd::limit:
                LOG_WARNING(Core, "coop: save: our game did not save within {} s of the ask (it refused: a boss room, "
                                  "just saved at a door, or its own off bits): sending our last save on disk, not the "
                                  "game as it is now",
                            save::Planner::kFreshSaveUs / 1'000'000);
                break;
            }
        }
        for (const auto& send : sends) {
            bool played = send.fresh;   // (a save written after the ask: the newest slot is the game now)
            const auto slot_dir = send.no_save ? std::nullopt
                                  : g_trial    ? save::slot_to_send(story, g_trial_slot)
                                  : send.fresh ? save::newest_slot(story)
                                  : send.guess ? save::newest_slot(story)   // (not a slot just opened for a write)
                                               : save::slot_to_send(story, g_played.slot() || g_in_game ? g_played.slot()
                                                                                             : g_played.last(),
                                                                     &played);
            const auto slot = slot_dir ? save::read_slot(*slot_dir) : std::nullopt;
            if (slot && send.guess) {
                LOG_WARNING(Core, "coop: save: which slot our game plays is still not known and our game did not save "
                                  "in time: player {} gets the newest on disk, {}, which may be another save than the "
                                  "one we play", send.to_player, slot_dir->filename().string());
            }
            if (slot && !played && !g_trial) {
                // Row 63: the slot played is not known (the title): the guests' race is the playthrough of the slot
                // they get. Its id goes out before the save (RaceSendDue), and the host's load of that slot keeps it.
                // A known played slot that could not be sent: OnSend leaves the host's own playthrough in force.
                if (!g_playthroughs) g_playthroughs.emplace(CoopGoldMode::RaceDir());
                const std::string id = g_playthroughs->OnSend(
                    slot_dir->filename().string(), g_played.slot() ? g_played.slot()->filename().string() : std::string());
                if (!id.empty()) CoopGoldMode::SetPlaythrough(id);
                // (hosting on the title, nothing loaded yet: the save the guests get is the one the group follows)
                if (!g_base && g_offer_connected) {
                    g_offer_game = CoopGoldMode::RaceId();
                    if (auto base = save::played_base(*slot_dir)) OfferLookLocked(std::move(*base));
                }
            }
            const auto packed =
                send.no_save ? save::pack_no_save() : (slot ? save::pack(*slot) : std::vector<std::uint8_t>{});
            if (packed.empty()) {
                LOG_WARNING(Core, "coop: save: could not read our newest save in {}", story.string());
                continue;
            }
            auto parts = save::split(packed, NextTransferId(), send.reason, send.to_player);
            if (g_outbox.size() + parts.size() > save::kMaxOutboxParts) {
                LOG_WARNING(Core, "coop: save: {} parts already waiting: this send goes at a later look",
                            g_outbox.size());
                g_planner.retry(send);
                continue;
            }
            LOG_INFO(Core, "coop: save: sending {} ({}; {} bytes, {} parts) to {}",
                     send.no_save ? std::string("'no save yet'") : slot_dir->filename().string(),
                     send.no_save ? (new_game ? "a new game, not saved yet" : "nothing on disk")
                                  : g_trial ? "our story save: a Trial of Courage run is on"
                                  : send.fresh ? "saved by our game after the ask: the game now"
                                  : (played ? "the slot our game plays"
                                            : "the newest on disk: the slot played is not known"),
                     packed.size(),
                     parts.size(),
                     send.to_player == 0 ? std::string("every guest")
                                         : fmt::format("player {}", send.to_player));
            for (auto& p : parts) {
                g_outbox.push_back(std::move(p));
            }
        }
    }
    // The save waits until the guests have the game id of the playthrough it is (CoopGoldMode::GameIdSendDue, every
    // mode: design-join-host-items-0143; Not shared, the same id is the race's).
    if (!g_outbox.empty() && !CoopGoldMode::GameIdSendDue()) {
        if (client.send(proto::Message{g_outbox.front()})) {
            g_outbox.pop_front();
        }
    }
}

std::string TakeNotice() {
    std::lock_guard lock(g_mutex);
    if (g_notices.empty()) return {};
    std::string line = std::move(g_notices.front());
    g_notices.erase(g_notices.begin());
    return line;
}

}  // namespace CoopSave
