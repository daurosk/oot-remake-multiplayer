// Trial of Courage, the trips and the saves (trial-saves-trips-0144): the real coop_rogue_module.cpp and coop_save.cpp on
// real save folders, with a fake game (it saves, goes to its title and loads) and, in a session, the real server and
// clients. What must hold: no new save = no trip; the run file comes from the newest slot; the story folder is never
// mounted while a run is on; the way home is the folder the trip left; a joiner never gets the run file.
//
// Both files are compiled into this program (their state is reset between the cases; their clock is the fake game's).
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include <enet/enet.h>
#ifdef _WIN32
// windows.h, through enet.h, makes these words macros; the hook headers below use them as names.
#undef near
#undef far
#undef small
#undef Yield
#endif

#include "../test_temp.h"
#include "common/fs/path_util.h"
#include "common/logging.h"
#include "coop/host/flags.hpp"
#include "coop/host/game_items.hpp"
#include "coop/host/map_drop_log.hpp"
#include "coop/host/save_transfer.hpp"
#include "coop/net/client.hpp"
#include "coop/protocol/messages.hpp"
#include "coop_background_scan.h"   // (its <condition_variable> before the clock below takes steady_clock's name)
#include "coop_boss.h"
#include "coop_boundary.h"
#include "coop_core_switches.h"
#include "coop_enemy_forms_game.h"
#include "coop_every.h"
#include "coop_gold_mode.h"
#include "coop_hook.h"
#include "coop_hv_mode.h"
#include "coop_lobby_game.h"
#include "coop_local_game.h"
#include "coop_mod_data.h"
#include "coop_objects.h"
#include "coop_own_file.h"
#include "coop_own_record.h"
#include "coop_pause_tab.h"
#include "coop_race_mode.h"
#include "coop_rogue_arena.h"
#include "coop_rogue_director.h"
#include "coop_rogue_effects_game.h"
#include "coop_rogue_elite.h"
#include "coop_rogue_feats.h"
#include "coop_rogue_feats_game.h"
#include "coop_rogue_kit.h"
#include "coop_rogue_module.h"
#include "coop_rogue_records.h"
#include "coop_rogue_run.h"
#include "coop_rogue_spawn.h"
#include "coop_save.h"
#include "coop_teleport_game.h"
#include "coop_testinput.h"
#include "coop_time.h"
#include "coop_title.h"
#include "coop_title_screen.h"
#include "enet_server.hpp"

// The two files' clock: the fake game's, so their waits take no real time.
namespace {
std::atomic<std::int64_t> g_fake_ms{1'000'000};
// rca-trial-guest-nosave-0144 fault 3: the clock also moves by this much on each read (0: only World::Frame moves it)
std::atomic<std::int64_t> g_tick_ms{0};
}
namespace std::chrono {
struct coop_trial_clock {
    static time_point<steady_clock> now() { return time_point<steady_clock>(milliseconds(g_fake_ms += g_tick_ms)); }
};
}  // namespace std::chrono
#define steady_clock coop_trial_clock
#include "../../lichii/hook/coop_save.cpp"
#include "../../hookshot/src/coop_rogue_module.cpp"
#undef steady_clock

// The run's features here: one that says what it is told (the game's own list, coop_rogue_feature_list.cpp, needs the
// features' game code). Its value is empty, so no other test sends one.
namespace {
std::vector<std::uint8_t> g_feature_body;
std::vector<std::string> g_feature_calls;
}  // namespace
namespace CoopRogueFeatures {
std::span<const Feature> List() {
    static const std::array<Feature, 1> list{Feature{
        .name = "test", .key = CoopRogueWire::kChestKey, .prop = true, .least = 1,
        .pack = [](const Now&) { return g_feature_body; },
        .on_value = [](const Now&, std::uint8_t player, std::span<const std::uint8_t> body) {
            g_feature_calls.push_back("value " + std::to_string(player) + " " + std::to_string(body.size()));
        },
        .on_wave_start = [](const Now& n) { g_feature_calls.push_back("wave " + std::to_string(n.run.wave)); },
        .on_run_end = [](const Now&) { g_feature_calls.push_back("end"); },
        .on_take_over = [](const Now&) { g_feature_calls.push_back("ours"); }}};
    return list;
}
}  // namespace CoopRogueFeatures

namespace {

namespace save = coop::host::save;
namespace proto = coop::protocol;
namespace net = coop::net;
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;
using coop::host::flag_hash;
using Step = CoopRogueModule::Step;
using RS = CoopRogue::RunState;

std::uint32_t H(const char* name) { return flag_hash(name); }

constexpr std::uint32_t kStoryBool = 0x5eed0b01;   // not an item flag: never touched
constexpr std::uint32_t kStoryInt = 0x5eed0b02;

// The fake story save's values, by type: Bool (0), Int (2), UInt (20).
struct Story {
    std::map<std::uint32_t, std::uint32_t> bools, ints, uints;
};

Story FullStory() {
    Story s;
    for (const char* b : {"IsGet.Weapon_Sword_Kokiri", "IsGet.Weapon_Sword_Master", "IsGet.Weapon_Sword_Biggoron",
                          "IsGet.Weapon_Shield_Deku", "IsGet.Weapon_Shield_Hylian", "IsGet.Weapon_Shield_Mirror",
                          "IsGet.Item_Hookshot", "IsGet.Item_Melody_ZeldaLullaby", "IsGet.Item_Medal_Forest",
                          "IsGet.Item_Stone_Forest", "IsGet.Item_PocketEgg", "IsGet.Item_ZeldaLetter",
                          "IsGet.Armor_Adult_Goron", "PlayerStatus.AssignableItem.BottleInfo.BottleA.IsValid",
                          "PlayerStatus.IsDefenseUP", "DungeonInfo.FireTemple.IsGetBossKey"}) {
        s.bools[H(b)] = 1;
    }
    s.bools[kStoryBool] = 1;
    s.ints[H("PouchData.Weapon_Sword_Kokiri.StockNum")] = 1;
    s.ints[H("PouchData.Weapon_Sword_Master.StockNum")] = 1;
    s.ints[H("PouchData.Weapon_Sword_Biggoron.StockNum")] = 1;
    s.ints[H("PouchData.Weapon_Shield_Deku.StockNum")] = 1;
    s.ints[H("PouchData.Weapon_Shield_Hylian.StockNum")] = 1;
    s.ints[H("PouchData.Item_Hookshot.StockNum")] = 1;
    s.ints[H("PouchData.Item_PocketEgg.StockNum")] = 1;
    s.ints[H("PouchData.Item_Bomb.StockNum")] = 30;
    s.ints[H("PouchData.BottleA.StockNum")] = 1;
    s.ints[H("PouchData.Obj_Heart_Piece.StockNum")] = 3;
    s.ints[H("DungeonInfo.FireTemple.SmallKeyNum")] = 2;
    s.ints[H("PlayerStatus.CurrentRupee")] = 250;
    s.ints[H("PlayerStatus.MaxLife")] = 64;
    s.ints[H("PlayerStatus.Life")] = 40;
    s.ints[H("PlayerStatus.MPMax")] = 96;
    s.ints[H("PlayerStatus.MP")] = 50;
    s.ints[H("PouchData.Armor_Adult_Normal.StockNum")] = 1;
    s.ints[kStoryInt] = 77;
    s.uints[H("PlayerStatus.AssignableItem.BottleInfo.BottleA.BottleItem")] = 0x1234;
    s.uints[H("DungeonInfo.FireTemple.EnteredFloorBit")] = 0x5;
    return s;
}

// A saved game in tools/autotest/save_flags.py's layout (as tests/host/own_values_test.cpp's FakeSave).
Bytes FakeSave(const Story& s) {
    Bytes d(0x20, 0);
    const auto put = [&](std::size_t at, std::uint32_t x) {
        for (std::size_t i = 0; i < 4; ++i) d.at(at + i) = static_cast<std::uint8_t>(x >> (8 * i));
    };
    const auto add = [&](std::uint32_t x) {
        for (std::size_t i = 0; i < 4; ++i) d.push_back(static_cast<std::uint8_t>(x >> (8 * i)));
    };
    put(0, 0x01020304);
    for (std::uint32_t type = 0; type < 0x20; ++type) {
        add(0), add(type);
        const std::map<std::uint32_t, std::uint32_t>* m = type == 0 ? &s.bools : type == 2 ? &s.ints
                                                         : type == 20 ? &s.uints : nullptr;
        if (m != nullptr) {
            for (const auto& [h, v] : *m) add(h), add(v);
        }
    }
    add(0), add(0x20);
    put(8, static_cast<std::uint32_t>(d.size()));
    for (int i = 0; i < 16; ++i) d.push_back(static_cast<std::uint8_t>(0xa0 + i));   // the pool
    return d;
}

void WriteFile(const fs::path& p, const Bytes& b) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

// Every file under a folder, by relative path and bytes (the whole own folder, not only its slots).
std::map<std::string, Bytes> Tree(const fs::path& root) {
    std::map<std::string, Bytes> out;
    for (const auto& e : fs::recursive_directory_iterator(root)) {
        if (!e.is_regular_file()) continue;
        std::ifstream in(e.path(), std::ios::binary);
        out[fs::relative(e.path(), root).generic_string()] =
            Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    return out;
}


Bytes SaveWith(std::uint32_t mark) {   // a story save told apart by its kStoryInt
    Story s = FullStory();
    s.ints[kStoryInt] = mark;
    return FakeSave(s);
}
std::uint32_t MarkOf(const Bytes& progress) {
    const auto at = save::save_value_at(progress, kStoryInt);
    if (!at) return 0;
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(progress[at->offset + i]) << (8 * i);
    return v;
}
std::uint32_t MarkOfSlot(const fs::path& dir) {
    const auto slot = save::read_slot(dir);
    return slot ? MarkOf(slot->files.front().bytes) : 0;
}

// The emulator's count of the slots the game opened (patch 0025), told only while a test sets it (OfferOn).
struct Opens {
    unsigned n = 0;
    std::string dir;
    bool write = false;
    void Note(const fs::path& slot, bool w) { ++n, dir = slot.string(), write = w; }
};
Opens g_opens;

// The game as the module sees it: a save folder mounted, a title, a pause menu, its own autosaves (6, by turns).
struct Game {
    fs::path root, own, mounted;
    std::vector<fs::path> mounts;      // every folder mounted, in order
    bool autosave_on = true;
    bool menu = false;                 // the pause menu: nothing is written under it
    bool title = false;
    bool remount_ok = true;
    int to_title = 0, saving = 0, link_in = 0;
    int refuse = 0;                    // rca-trial-guest-again-0144: frames the menu trip to the title gives up at once
    // build-trial-again-reask-0144: the pause tab's drive to the title, the real rules (CoopPauseTab::ToTitleDrive):
    // the menu walked to System's Title Screen while nothing runs, the question answered 2 frames after its A, then
    // the game's own trip, trip_frames long. An event holds it on the title, in a load and on the game's own trip.
    CoopPauseTab::ToTitleDrive drive;
    int trip_frames = 4, answer_in = 0;
    bool menu_never = false;           // fix-trial-title-answered-stuck-0144: the pause menu cannot open (held in phase 1)
    bool refused = false;              // the last ask refused (refuse): the menu trip gave up
    int dropped = 0;                   // drives dropped by the trial (CancelToTitle)
    bool auto_load = false;
    bool no_press = false;             // Continue is not pressed yet: the title stays up
    // build-trial-start-cooldown-0144: the gate as Hookshot's RequestHostAutoSave answers our own ask (hook_gate):
    // its cooldown after a save (1 a frame, not under the pause menu), the autosave-off Bool, the ask's window
    bool hook_gate = false;
    float cooldown = 0.0f;
    bool off_bool = false;
    int ask_left = 0;                  // our own ask open at the hook's step: frames of its window left (30 s)
    int gate_asks = 0;
    // rca-trial-form-start-0144: our Player as an enemy form. While formed the game takes an autosave ask but saves
    // nothing (the fault); the forms' leave (EndForm) ends the form leave_frames later (never, with form_ends false).
    bool formed = false, form_ends = true, never_write = false;
    int leave_frames = 0, end_forms = 0, asks_formed = 0;
    int title_asks = 0, loads = 0;
    bool fell = false;                 // design-trial-feats-0153: our Link was down in this run's waves
    unsigned next_slot = 1;
    std::uint32_t mark = 100;          // the story as it is played now (what its next save holds)
    std::uint32_t loaded_mark = 0;
    fs::path loaded_from;
    std::string scene = "Story";
    std::string asked_scene;
    std::vector<std::string> notices;
    fs::file_time_type stamp = fs::file_time_type::clock::now();

    bool Said(std::string_view part) const {
        return std::any_of(notices.begin(), notices.end(),
                           [&](const std::string& n) { return n.find(part) != std::string::npos; });
    }
    void WriteSlotIn(const fs::path& dir, const std::string& name, std::uint32_t m) {
        stamp += std::chrono::seconds(10);
        WriteFile(dir / name / "progress.sav", SaveWith(m));
        WriteFile(dir / name / "caption.sav", Bytes(300, static_cast<std::uint8_t>(m)));
        fs::last_write_time(dir / name / "progress.sav", stamp);
        fs::last_write_time(dir / name / "caption.sav", stamp);
    }
    void Autosave() {
        char name[16];
        std::snprintf(name, sizeof name, "slot_%02u", next_slot);
        next_slot = next_slot % 6 + 1;
        WriteSlotIn(mounted, name, mark);
        g_opens.Note(mounted / name, true);
    }
    void GoTitle() {
        title = true;
        menu = false;
        to_title = 0;
        link_in = 0;
        CoopSave::NoteTitleScreen(true);
        CoopSave::NoteTitle(true);
    }
    void Load() {   // Continue: the newest slot of the folder mounted
        const auto slot = save::newest_slot(mounted);
        REQUIRE(slot);
        CoopSave::NoteGameSaveLoad(true);
        title = false;
        CoopSave::NoteTitle(false);
        CoopSave::NoteTitleScreen(false);
        loaded_from = *slot;
        g_opens.Note(*slot, false);
        loaded_mark = MarkOfSlot(*slot);
        CoopSave::NoteGameSaveLoad(false);
        mark = loaded_mark;
        scene = save::is_trial_dir(mounted) ? "RunFile" : "Story";
        link_in = 3;
        ++loads;
        auto_load = false;
    }
    void Gate() {
        using G = CoopSave::OwnAutoSave::Gate;
        if (--ask_left == 0) return CoopSave::NoteOwnAutoSave(G::ended);
        if (off_bool) {
            ask_left = 0;
            return CoopSave::NoteOwnAutoSave(G::off);
        }
        if (cooldown > 0.0f) {   // (measured only while it falls: not under the menu)
            std::optional<std::uint64_t> left;
            if (!menu) left = static_cast<std::uint64_t>(cooldown) * 50'000;
            return CoopSave::NoteOwnAutoSave(G::cooldown, left);
        }
        ask_left = 0;
        saving = 3;
        CoopSave::NoteOwnAutoSave(G::taken);
    }
    void DriveStep() {
        if (answer_in > 0 && --answer_in == 0 && drive.Phase() == 2) {   // (the question's Title Screen chosen)
            drive.Answered(static_cast<std::uint64_t>(g_fake_ms.load()), true);
            to_title = trip_frames;
        }
        if (drive.Phase() == 0) return;
        CoopPauseTab::ToTitleDrive::In in;
        in.now = static_cast<std::uint64_t>(g_fake_ms.load());
        in.title = title;
        // (the title's event, a load, the game's own trip; menu_never: an event that keeps the menu shut)
        const bool busy = title || link_in > 0 || to_title > 0 || menu_never;
        in.event = busy;
        in.underway = link_in > 0;
        in.seen = in.open = in.on_system = in.on_title_button = !busy;
        const auto out = drive.Step(in);
        if (out.tap == CoopPauseTab::ToTitleDrive::Tap::a) answer_in = 2;
        if (out.tap == CoopPauseTab::ToTitleDrive::Tap::plus || out.tap == CoopPauseTab::ToTitleDrive::Tap::a) ++presses;
    }
    int presses = 0;                   // the drive's + and A pressed
    void Frame() {
        if (CoopSave::TakeSaveRequest() != CoopSave::SaveRequest::none) {
            if (formed) ++asks_formed;
            if (hook_gate) {
                ask_left = 600;
                ++gate_asks;
            } else if (autosave_on) {
                saving = 3;
            }
        }
        if (ask_left > 0) Gate();
        if (cooldown > 0.0f && !menu && !title) cooldown = std::max(0.0f, cooldown - 1.0f);
        if (saving > 0 && !menu && !title && !formed && --saving == 0 && !never_write) Autosave();
        if (leave_frames > 0 && --leave_frames == 0) formed = false;
        DriveStep();
        if (to_title > 0 && --to_title == 0) GoTitle();
        if (refuse > 0) --refuse;
        CoopSave::NoteTitle(title);
        if (link_in > 0) --link_in;
        if (!asked_scene.empty() && !title) scene = std::exchange(asked_scene, {});
        if (auto_load && !no_press && title && CoopSave::TrialFolderReady()) Load();
    }
};
Game* g_game = nullptr;

// The other games of a session: plain clients on the same server.
struct Peer {
    std::unique_ptr<net::Client> client;
    std::uint32_t save_mark = 0;         // as the host: what its save holds
    save::Assembler assembler;
    std::vector<std::uint32_t> got;      // as a guest: the host's saves that came, by mark
    std::vector<proto::SaveOffer> offers;            // as the host (design-rehost-newer-save-0153 phase 3) ...
    std::vector<std::uint32_t> offered_got;          // ... the marks of the offered saves that came
    std::vector<proto::SaveOfferAnswer> answers;     // as a guest: the host's answers
    void Step() {
        client->service(0);
        while (auto e = client->next_event()) {
            if (e->kind != net::EventKind::message) continue;
            if (const auto* ask = std::get_if<proto::SaveAsk>(&e->message); ask != nullptr && client->is_host()) {
                SendSave(proto::SaveReason::join, ask->player_number);
            }
            if (const auto* o = std::get_if<proto::SaveOffer>(&e->message)) offers.push_back(*o);
            if (const auto* a = std::get_if<proto::SaveOfferAnswer>(&e->message)) answers.push_back(*a);
            if (const auto* part = std::get_if<proto::SavePart>(&e->message)) {
                const bool offered = part->reason == proto::SaveReason::offered;
                if (assembler.add(*part, offered ? part->player_number : client->host_number()) ==
                    save::Assembler::Result::complete) {
                    const auto slot = save::unpack(assembler.take());
                    (offered ? offered_got : got).push_back(slot ? MarkOf(slot->files.front().bytes) : 0);
                }
            }
        }
    }
    void SendSave(proto::SaveReason reason, std::uint8_t to) {
        static std::uint32_t id = 77;
        const save::SaveSlot slot{{{"progress.sav", SaveWith(save_mark)}, {"caption.sav", Bytes(300, 1)}}};
        for (auto& p : save::split(save::pack(slot), id++, reason, to)) REQUIRE(client->send(proto::Message{p}));
    }
    void SetValue(const char* key, std::vector<std::uint8_t> value) {
        proto::ModData d;
        d.mod_id = "coop";
        d.key = key;
        d.value = std::move(value);
        REQUIRE(client->send(proto::Message{d}));
    }
    void SendRun(RS state, std::uint32_t id, std::uint16_t wave = 1) {
        CoopRogue::RunInfo r;
        r.state = state;
        r.run_id = id;
        r.seed = 5;
        r.wave = state == RS::waves ? wave : 0;
        r.state_left_ms = 5000;
        SetValue("trial_run", CoopRogue::PackRun(r));
    }
    void SendMe() { SetValue("trial_me", CoopRogue::PackMe({})); }
};

struct World {
    fs::path dir;
    Game game;
    struct Enet {
        Enet() { REQUIRE(enet_initialize() == 0); }
        ~Enet() { enet_deinitialize(); }
    } enet;
    std::unique_ptr<coop::server::EnetServer> server;
    std::unique_ptr<net::Client> us;
    std::vector<std::unique_ptr<Peer>> peers;

    explicit World(const char* name) : dir(ModTestDir(name)) {
        static const bool once = [] {
#ifdef _WIN32
            _putenv_s("LICHII_COOP_TRIAL", "1");
#else
            setenv("LICHII_COOP_TRIAL", "1", 1);
#endif
            return true;
        }();
        (void)once;
        fs::remove_all(dir);
        g_game = &game;
        game.root = dir;
        game.own = dir / "save" / "0400486024DEC000";
        game.mounted = game.own;
        game.WriteSlotIn(game.own, "slot_00", 1);       // an old save by hand
        game.WriteSlotIn(game.own, "slot_06", 50);      // the last autosave: the slot played
        WriteFile(game.own / "option.sav", Bytes(10, 1));
        WriteFile(game.own / "account.sav", Bytes(12, 2));
        Reset();
        CoopSave::SetSaveRequests(true);
        CoopSave::SetNativeSaveLoads(true);
        CoopSave::SetSwitch([this] { return game.mounted.string(); },
                            [this](const std::string& to) {
                                if (!game.remount_ok) return false;
                                fs::create_directories(to);
                                game.mounted = to;
                                game.mounts.emplace_back(to);
                                return true;
                            });
        CoopSave::NoteSaveDir(game.own.string());
    }
    ~World() {
        us.reset();
        peers.clear();
        server.reset();
        Reset();
        g_game = nullptr;
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    World(const World&) = delete;

    // Both files' state as at the game's start.
    void Reset() {
        {
            using namespace CoopSave;
            g_dir.clear(), g_planner = save::Planner{}, g_test_save_ask = false, g_save_request_due = false;
            g_own_wait = OwnAutoSave{};
            g_played = save::PlayedSlot{}, g_title_seen = false, g_trial = false, g_trial_slot_in = false;
            g_resync = g_guest_live = g_guest_played = g_title_ask = false;
            g_guest = save::GuestSession{}, g_outbox.clear(), g_notices.clear(), g_lines = save::GuestNotices{};
            g_root = nullptr, g_remount = nullptr, g_in_game = g_decided = false, g_pending.clear();
            g_title_up = g_suspended = false, g_decided_client = nullptr, g_decided_host = false, g_home_failed.clear();
            g_group_save = g_own_race = g_race_now = g_ended = g_live = g_over_now = g_use = false;
            g_set_read = g_set_applied = true, g_mp_saves = false, g_list_stale = g_restage_due = false;
            g_heard.clear();
            g_race_dir.clear(), g_playthroughs.reset(), g_playthrough_slot.reset(), g_playthrough_new = false;
            g_tagged_now = false, g_held_tag.reset(), g_held_dir.clear(), g_own_walk = false;
            CoopOwnFile::TheHold().Hosting();
            ResetTrip();
            NoteTitleScreen(false);
        }
        {
            using namespace CoopRogueModule;
            while (!StoryLooks().Idle()) std::this_thread::yield();   // (the menu's look at this world's folder)
            g_state = State{}, g_run = CoopRogue::Run{}, g_in_arena = false, g_said_state = RS::idle;
            g_busy = false, g_base = Base{}, g_run_kit = 0, g_run_kit_run = 0, g_problem_at = 0, g_done_run_id = 0, g_me_set = false, g_poll_at = 0;
            g_view_on = false, g_view.reset(), g_local_frames = 0, g_local_since = 0;
            g_other_host = false, g_other_host_at = 0, g_run_host = 0;
            g_waiting = false, g_arrived_wave = 0, g_ours_run_id = 0, g_late_run_id = 0, g_late_said = 0, g_late_wave = 0;
        }
        CoopRogueKits::SetChoice("");
        CoopRogueFeatures::SetMyKit(0);
        CoopRogueFeatsGame::Reset();
        CoopRogue::SetRunOn(false, false);
        CoopRogue::SetFlagsLocal(false);
        CoopRogue::SetTripSafe(false);
        CoopRogue::SetReviveAll(false);
        CoopModData::Frame(nullptr, 0);
        CoopModData::Frame(nullptr, 0);  // (the first may be older than a welcome: it clears nothing)
        CoopGoldMode::SetRaceDir(dir / "gold-race");
        CoopGoldMode::SetOwnKey({1, 2, 3});
    }
    static void ResetTrip();

    static net::ClientConfig Config(std::uint16_t port, const std::string& name) {
        net::ClientConfig c;
        c.host = "127.0.0.1";
        c.port = port;
        c.hello.build_id = "coop-tests 0";
        c.hello.game_build_id = "e0f3ccfaf50065ae";
        c.hello.game_version = "1.1.1";
        c.hello.nickname = name;
        c.join_password = "test-pass";
        c.retry_first_ms = 50;
        c.retry_max_ms = 400;
        return c;
    }
    void StartServer(bool dedicated = false) {
        coop::server::ServerOptions o;
        o.session.dedicated = dedicated;
        o.port = 0;
        o.bind = 0x7F000001u;
        o.session.join_password = "test-pass";
        o.session.seed_gate = false;
        server = std::make_unique<coop::server::EnetServer>(o);
        REQUIRE(server->start());
    }
    Peer& AddPeer(const std::string& name) {
        auto p = std::make_unique<Peer>();
        p->client = std::make_unique<net::Client>(Config(server->port(), name));
        REQUIRE(p->client->start());
        peers.push_back(std::move(p));
        Peer& out = *peers.back();
        REQUIRE(Until([&] { return out.client->state() == net::State::connected && out.client->host_number() != 0; }));
        return out;
    }
    void Join() {
        us = std::make_unique<net::Client>(Config(server->port(), "us"));
        REQUIRE(us->start());
        REQUIRE(Until([&] { return us->state() == net::State::connected && CoopSave::SessionLive(); }));
    }
    bool WeHost() const { return us && us->is_host(); }

    void Frame() {
        g_fake_ms += 50;
        if (server) server->service(1);
        for (auto& p : peers) p->Step();
        if (us) {
            us->service(0);
            while (auto e = us->next_event()) {
                if (e->kind == net::EventKind::welcomed) CoopGoldMode::OnWelcomed(us->is_host());
                CoopSave::OnEvent(*e, *us);
                CoopModData::OnEvent(*e, *us);
            }
            if (!game.title) CoopSave::NoteInGame(game.link_in == 0);
            CoopGoldMode::MarkRaceSent(CoopGoldMode::RaceId());
            CoopSave::PollSlotOpens();
            CoopSave::OnFrame(*us, false, false);
        } else {
            CoopSave::SoloFrame();
        }
        CoopRogueModule::Frame();
        game.Frame();
        // The rule of the whole mode: from the run file's mount to the way home nothing but the trial folder is mounted.
        if (CoopSave::TrialOn()) REQUIRE(save::is_trial_dir(game.mounted));
    }
    bool Until(const std::function<bool()>& done, int frames = 4000) {
        for (int i = 0; i < frames; ++i) {
            if (done()) return true;
            Frame();
        }
        return done();
    }
    void Frames(int n) {
        for (int i = 0; i < n; ++i) Frame();
    }
    static Step Now() { return CoopRogueModule::g_state.step; }
    static RS Run() { return CoopRogueModule::g_run.State(); }
    static bool InArena() { return CoopRogueModule::g_in_arena && Now() == Step::idle; }
    bool Home() const { return Run() == RS::idle && Now() == Step::idle && !game.title && game.link_in == 0; }
};

void World::ResetTrip() {
    CoopSave::g_trip = CoopSave::TripHold::none;
    CoopSave::g_trial_from.clear();
}

}  // namespace

// ---- the game's side that the two files call ----
std::filesystem::path CoopFiles::PlayerDir() { return g_game != nullptr ? g_game->root : fs::path("."); }
std::filesystem::path CoopRuntime::GameDir() { return CoopFiles::PlayerDir(); }
namespace {
std::vector<std::string> g_log_lines;   // (rca-trial-stale-run-rejoin-0144: the module's lines, read by the tests)
bool Logged(std::string_view part) {
    for (const auto& l : g_log_lines) {
        if (l.find(part) != std::string::npos) return true;
    }
    return false;
}
// fix-trial-host-cancel-wait-0145: the module's lines from line 'from' on that hold 'part'.
std::size_t CountSince(std::size_t from, std::string_view part) {
    std::size_t n = 0;
    for (std::size_t i = from; i < g_log_lines.size(); ++i) {
        if (g_log_lines[i].find(part) != std::string::npos) ++n;
    }
    return n;
}
}  // namespace
void CoopRuntime::Log(const std::string& line) {
    static const bool say = std::getenv("COOP_TRIAL_TEST_LOG") != nullptr;
    if (say) std::printf("%s\n", line.c_str());
    g_log_lines.push_back(line);
}
bool CoopHook::CurrentMapView(MapView& out) {
    if (g_game == nullptr || g_game->title || g_game->link_in != 0) return false;
    out.scene = g_game->scene;
    out.adult = false;
    out.event = false;
    out.link = true;
    return true;
}
void CoopHook::LocalNotice(std::string line) {
    if (g_game != nullptr) g_game->notices.push_back(std::move(line));
}
std::optional<std::int32_t> CoopObjects::OurLinkLife() { return 12; }
bool CoopRogueEffectsGame::LinkFell(std::uint32_t) { return g_game != nullptr && g_game->fell; }
bool CoopObjects::AskRoguePullBack() { return false; }
bool CoopPauseTab::GameMenuUp() noexcept { return g_game->menu; }
void CoopPauseTab::ToTitle(const char*) noexcept {
    ++g_game->title_asks;
    if (g_game->refuse > 0) {   // (the menu trip gave up: the cursor never got there)
        g_game->refused = true;
        return;
    }
    if (g_game->drive.Ask(static_cast<std::uint64_t>(g_fake_ms.load()))) g_game->refused = false;
}
bool CoopPauseTab::GoingToTitle() noexcept { return g_game->drive.Phase() != 0; }
int CoopPauseTab::ToTitlePhase() noexcept { return g_game->drive.Phase(); }
CoopPauseTab::ToTitleEnd CoopPauseTab::LastToTitleEnd() noexcept {
    return g_game->refused ? ToTitleEnd::gave_up : g_game->drive.End();
}
void CoopPauseTab::CancelToTitle(const char*) noexcept {
    if (g_game->drive.Cancel()) ++g_game->dropped;
}
bool CoopTeleport::MapChange(std::string scene, std::string) {
    g_game->asked_scene = std::move(scene);
    return true;
}
CoopTeleport::MapAsk::Phase CoopTeleport::MapChangePhase(std::string_view) { return MapAsk::Phase::taken; }
void CoopTeleport::DropMapChange(std::string_view) {}
std::optional<std::filesystem::path> CoopTitle::KitOptionsFile() { return std::nullopt; }
void CoopTitle::LoadHostSaveOnTitle(bool, bool) { g_game->auto_load = true; }
bool CoopTime::RequestSet(std::uint32_t) { return true; }
bool CoopBoss::Fighting() { return false; }
bool CoopEnemyFormsGame::OurFormStarted() noexcept { return g_game != nullptr && g_game->formed; }
bool CoopEnemyFormsGame::OurFormOn() noexcept { return g_game != nullptr && g_game->formed; }
void CoopEnemyFormsGame::EndForm() noexcept {
    if (g_game == nullptr) return;
    ++g_game->end_forms;
    if (g_game->formed && g_game->form_ends && g_game->leave_frames == 0) g_game->leave_frames = 8;
}
namespace {
World* g_world = nullptr;
}
CoopLobby::Seen CoopLobby::Now() {
    Seen s;
    if (g_world == nullptr || !g_world->us || g_world->us->state() != net::State::connected) return s;
    s.connected = true;
    s.self = g_world->us->player_number();
    s.host = g_world->us->host_number();
    return s;
}

namespace {
struct Here {   // (the Lobby's stand-in reads this world)
    explicit Here(World& w) { g_world = &w; }
    ~Here() { g_world = nullptr; }
};
}  // namespace

TEST_CASE("trial trips: solo with co-op off, the rotated autosave is the story the run starts from and comes home to") {
    World w("coop_trial_trips_solo");
    Here here(w);
    Game& g = w.game;
    g.mark = 101;   // played since the last save
    w.Frames(3);
    const auto before = Tree(g.own);
    CoopRogueModule::MenuStart();
    CHECK(World::Run() == RS::idle);   // (nothing begins before the save is in)
    REQUIRE(w.Until([&] { return World::InArena(); }));
    // the save made at Start went into another slot than the one played, and the run file is made from it
    CHECK(MarkOfSlot(g.own / "slot_01") == 101);
    CHECK(CoopRogueModule::g_base.slot_dir == (g.own / "slot_01").string());
    CHECK(g.loaded_mark == 101);
    CHECK(g.scene == "BarinadeStage");
    const auto marker = CoopRogue::MarkerPath(g.own);
    std::ifstream in(marker, std::ios::binary);
    const auto m = CoopRogue::ParseMarker(std::string(std::istreambuf_iterator<char>(in), {}));
    in.close();
    REQUIRE(m);
    CHECK(m->slot_dir == g.own / "slot_01");
    // the run's own saves go into the trial folder only
    const auto story = Tree(g.own);
    g.mark = 999;
    g.Autosave();
    w.Frames(20);
    CHECK(Tree(g.own) == story);
    CoopRogueModule::MenuEnd();
    REQUIRE(w.Until([&] { return w.Home(); }));
    CHECK(g.mounted == g.own);
    CHECK(g.loaded_from == g.own / "slot_01");
    CHECK(g.loaded_mark == 101);
    CHECK(Tree(g.own) == story);
    for (const auto& [name, bytes] : before) CHECK(story.at(name) == bytes);   // every older save as it was
    CHECK(g.mounts == std::vector<fs::path>{save::trial_dir_of(g.own), g.own});
}

namespace {
std::string TextOf(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}
CoopRogueModule::MenuTrial::Feat FeatNow(std::uint8_t id) {
    for (const auto& f : CoopRogueModule::MenuState().feats) {
        if (f.id == id) return f;
    }
    FAIL("no such feat");
    return {};
}
}  // namespace

TEST_CASE("design-trial-feats-0153: solo: a feat is said and written when it is done, kept after a restart") {
    World w("coop_trial_trips_feats");
    Here here(w);
    Game& g = w.game;
    const fs::path file = g.own.parent_path() / "coop-trial-records.txt";
    const std::string old = "v2 a line of another version\nfeat1 5 40 -\n";
    WriteFile(file, Bytes(old.begin(), old.end()));
    w.Frames(3);
    CHECK(FeatNow(5).have == 40);   // (before any run, with no session)
    CHECK_FALSE(FeatNow(1).done);
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::Run() == RS::waves; }));
    w.Frames(10);
    CHECK_FALSE(g.Said("Feat done"));
    g.fell = true;
    CoopRogueModule::g_run.SetWave(5);
    REQUIRE(w.Until([&] { return g.Said("Feat done: Reach wave 5."); }, 40));
    CHECK(TextOf(file).find("v2 a line of another version\n") == 0);
    CHECK(TextOf(file).find("feat1 1 5 20") != std::string::npos);   // (at once, not at the run's end)
    CHECK(TextOf(file).find("feat1 7 1 -") != std::string::npos);    // (wave 1 before the fall, never 5)
    CHECK(CoopRogueFeats::Opened(1));   // (told to what asks for it, at once)
    CHECK_FALSE(CoopRogueFeats::Opened(2));
    const auto run_id = CoopRogueModule::RunNow()->info.run_id;
    CHECK(CoopRogueFeatsGame::DoneIn(run_id) == std::vector<std::uint8_t>{1});   // (the result card's line)
    CHECK(CoopRogueFeatsGame::DoneIn(run_id + 1).empty());
    CoopRogueModule::g_run.SetWave(6);
    w.Frames(20);
    CHECK(TextOf(file).find("feat1 2 6 -") == std::string::npos);
    CoopRogueModule::MenuEnd();
    REQUIRE(w.Until([&] { return w.Home(); }));
    CHECK(TextOf(file).find("feat1 2 6 -") != std::string::npos);    // (the rest when the run ends, whichever way)
    CHECK(TextOf(file).find("feat1 5 40 -") != std::string::npos);
    CHECK(std::count_if(g.notices.begin(), g.notices.end(),
                        [](const std::string& n) { return n.find("Feat done") != std::string::npos; }) == 1);
    CoopRogueFeatsGame::Reset();   // the game closed and opened again
    CHECK(FeatNow(1).done);
    CHECK(FeatNow(2).have == 6);
    CHECK_FALSE(fs::exists(file.string() + ".new"));
}

namespace {
std::uint32_t MagicOf(const Game& g) {   // the run file's MPMax, as mounted (the fake story has the value)
    const auto slot = save::read_slot(g.mounted / "slot_00");
    REQUIRE(slot);
    const Bytes& p = slot->files.front().bytes;
    const auto at = save::save_value_at(p, H("PlayerStatus.MPMax"));
    REQUIRE(at);
    return p[at->offset] | static_cast<std::uint32_t>(p[at->offset + 1]) << 8;
}
}  // namespace

TEST_CASE("design-trial-hero-kits-0153: solo: the run file holds the kit picked, the next run the kit picked then") {
    World w("coop_trial_trips_kit");
    Here here(w);
    Game& g = w.game;
    w.Frames(3);
    CoopRogueKits::SetChoice("magic");
    CHECK(CoopRogueModule::MenuState().kit == 5);
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::InArena(); }));
    CHECK(MagicOf(g) == 240);
    CHECK(CoopRogueModule::MeNow().kit == 5);
    REQUIRE(CoopRogueModule::RunNow());
    CHECK(CoopRogueModule::RunNow()->kit == std::optional<std::uint8_t>{5});   // (the levels' first pick and bonus)
    CoopRogueKits::SetChoice("bombs");   // (a file edited by hand: this run's kit stays)
    CHECK(CoopRogueModule::MenuState().kit == 5);
    CoopRogueModule::MenuEnd();
    REQUIRE(w.Until([&] { return w.Home(); }));
    CoopRogueKits::SetChoice("");
    CHECK(CoopRogueModule::MenuState().kit == 0);
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::InArena(); }));
    CHECK(MagicOf(g) == 0);
    CHECK(CoopRogueModule::MeNow().kit == 0);
    CoopRogueModule::MenuEnd();
    REQUIRE(w.Until([&] { return w.Home(); }));
}

TEST_CASE("trial trips: the objects' side sees in_arena only once our trip is in, not during the run file's load") {
    // build-trial-edge-gate-0144: RogueEdge ran in the run file's load (its Link not movable): 55 failed lines a minute.
    World w("coop_trial_trips_edge_gate");
    Here here(w);
    Game& g = w.game;
    g.mark = 101;
    w.Frames(3);
    CHECK_FALSE(CoopRogueDirector::Current().in_arena);
    CoopRogueModule::MenuStart();
    int on_not_in = 0;
    bool agree = true;
    REQUIRE(w.Until([&] {
        const auto v = CoopRogueDirector::Current();
        if (v.on && !v.in_arena) ++on_not_in;
        if (v.in_arena && !CoopRogueModule::g_in_arena) agree = false;
        return World::InArena();
    }));
    CHECK(on_not_in > 0);   // the run on while the trip loads: the edge rule must not run there
    CHECK(agree);
    w.Frames(1);
    CHECK(CoopRogueDirector::Current().on);
    CHECK(CoopRogueDirector::Current().in_arena);
    CoopRogueModule::MenuEnd();
    REQUIRE(w.Until([&] { return w.Home(); }));
    CHECK_FALSE(CoopRogueDirector::Current().in_arena);
}

TEST_CASE("trial trips: a save dated ahead (the PC's clock set back) does not hide the save made at Start") {
    World w("coop_trial_trips_clock");
    Here here(w);
    Game& g = w.game;
    g.stamp -= std::chrono::hours(48);
    g.mark = 120;
    w.Frames(3);
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::InArena(); }));
    CHECK(g.loaded_mark == 120);
    CHECK(CoopRogueModule::g_base.slot_dir == (g.own / "slot_01").string());
}

TEST_CASE("trial trips: no new save on disk, no trip: the game's autosave off") {
    World w("coop_trial_trips_off");
    Here here(w);
    Game& g = w.game;
    g.autosave_on = false;
    w.Frames(3);
    const auto before = Tree(g.own);
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::Now() == Step::idle; }));
    w.Frames(50);
    CHECK(g.Said("your game did not save just now"));
    CHECK(World::Run() == RS::idle);
    CHECK(g.title_asks == 0);
    CHECK(g.loads == 0);
    CHECK(g.mounts.empty());
    CHECK(Tree(g.own) == before);
    CHECK_FALSE(CoopRogue::FlagsLocal());
    // and it can be started again once the game saves
    g.autosave_on = true;
    CoopRogueModule::MenuStart();
    CHECK(w.Until([&] { return World::InArena(); }));
}

TEST_CASE("trial trips: Start from the pause menu waits for the menu to close, and a menu kept open is refused") {
    World w("coop_trial_trips_menu");
    Here here(w);
    Game& g = w.game;
    g.menu = true;
    w.Frames(3);
    CoopRogueModule::MenuStart();
    w.Frames(600);   // 30 s under the menu
    CHECK(World::Now() == Step::kit_saving);
    CHECK(g.title_asks == 0);
    CHECK(g.Said("close the menu"));
    SUBCASE("closed") {
        g.menu = false;
        REQUIRE(w.Until([&] { return World::InArena(); }));
        CHECK(g.loaded_mark == 100);
    }
    SUBCASE("closed after 70 s (rca-trial-levelup-crash-0144 fault 10: menu time is not part of the 60 s cap)") {
        w.Frames(800);   // (70 s under the menu in all)
        CHECK(World::Now() == Step::kit_saving);
        g.menu = false;
        REQUIRE(w.Until([&] { return World::InArena(); }));
    }
    SUBCASE("never closed") {
        REQUIRE(w.Until([&] { return World::Now() == Step::idle; }));
        CHECK(g.Said("the menu stayed open"));
        CHECK(g.title_asks == 0);
        CHECK(g.mounts.empty());
    }
}

// build-trial-start-cooldown-0144 (rca-trial-no-enemies-0144 fault 2): Start soon after a load. The game's gate refuses
// for its cooldown after a save (~15.5 s of play, not counted under the pause menu); the 10 s wait gave "no run".
TEST_CASE("trial trips: Start in the gate's cooldown after a load waits for it, says how long, and starts") {
    World w("coop_trial_trips_cooldown");
    Here here(w);
    Game& g = w.game;
    g.hook_gate = true;
    g.mark = 130;
    w.Frames(3);
    SUBCASE("shut menu: 15.5 s of cooldown, past the 10 s") {
        g.cooldown = 310.0f;
        CoopRogueModule::MenuStart();
        REQUIRE(w.Until([&] { return World::InArena(); }));
        CHECK(g.Said("your game saved a moment ago: the run starts in about 16 s, keep the menu closed."));
        CHECK(g.gate_asks == 1);
    }
    SUBCASE("Start under the menu: the cooldown stands still there, and counts once it is shut") {
        g.cooldown = 300.0f;
        g.menu = true;
        CoopRogueModule::MenuStart();
        w.Frames(600);   // 30 s under the menu: the ask's window ends refused, the cooldown as it was
        CHECK(World::Now() == Step::kit_saving);
        CHECK(g.cooldown == 300.0f);
        CHECK_FALSE(g.Said("your game saved a moment ago"));
        g.menu = false;
        REQUIRE(w.Until([&] { return World::InArena(); }));
        CHECK(g.Said("the run starts in about 15 s"));
        CHECK(g.gate_asks == 2);   // (asked again as the menu shut)
    }
    SUBCASE("a cooldown past the ask's 30 s window: asked again, still waited for") {
        g.cooldown = 800.0f;   // 40 s
        CoopRogueModule::MenuStart();
        REQUIRE(w.Until([&] { return World::InArena(); }));
        CHECK(g.gate_asks == 2);
    }
    CHECK(g.loaded_mark == 130);
    CHECK_FALSE(g.Said("your game did not save just now"));
}

TEST_CASE("trial trips: the gate's cooldown that never ends, or the autosave-off setting: no run, no trip") {
    World w("coop_trial_trips_cooldown_cap");
    Here here(w);
    Game& g = w.game;
    g.hook_gate = true;
    w.Frames(3);
    const auto before = Tree(g.own);
    SUBCASE("cooldown past the cap") {
        g.cooldown = 1e9f;
        CoopRogueModule::MenuStart();
        w.Frames(1700);   // 85 s: still waited for
        CHECK(World::Now() == Step::kit_saving);
        REQUIRE(w.Until([&] { return World::Now() == Step::idle; }, 200));   // 90 s of shut menu
        CHECK(g.Said("your game did not save just now"));
    }
    SUBCASE("autosave-off Bool (gate step 2): said at once") {
        g.off_bool = true;
        CoopRogueModule::MenuStart();
        REQUIRE(w.Until([&] { return World::Now() == Step::idle; }, 20));   // 1 s, not 10
        CHECK(g.Said("the game's autosave is off"));
        CHECK_FALSE(g.Said("your game did not save just now"));
    }
    SUBCASE("End run during the wait (review-0144-gf): left at once, the story as it was") {
        g.cooldown = 1e9f;
        CoopRogueModule::MenuStart();
        w.Frames(100);   // 5 s into the wait
        CHECK(World::Now() == Step::kit_saving);
        CHECK(CoopRogueModule::MenuState().state == static_cast<int>(RS::gather));   // (End run offered)
        CoopRogueModule::MenuEnd();
        CHECK(World::Now() == Step::idle);
        CHECK(g.Said("Start cancelled: there is no run and your story goes on."));
        CHECK(CoopRogueModule::MenuState().state == 0);
    }
    CHECK(World::Run() == RS::idle);
    CHECK(g.title_asks == 0);
    CHECK(g.mounts.empty());
    CHECK(Tree(g.own) == before);
}

TEST_CASE("trial trips: on the title by hand while the save is waited for: no trip") {
    World w("coop_trial_trips_quit");
    Here here(w);
    Game& g = w.game;
    g.autosave_on = false;
    w.Frames(3);
    CoopRogueModule::MenuStart();
    w.Frames(5);
    g.GoTitle();
    w.Frames(200);
    CHECK(World::Now() == Step::idle);
    CHECK(World::Run() == RS::idle);
    CHECK(g.mounts.empty());
    CHECK_FALSE(g.auto_load);
}

TEST_CASE("trial trips: solo after an earlier session, and solo after a session that ended on the title") {
    World w("coop_trial_trips_after");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    w.Join();
    w.Frames(5);
    SUBCASE("left in the game") {}
    SUBCASE("left on the title") {
        g.GoTitle();
        w.Frames(3);
        g.Load();
    }
    w.us.reset();   // Leave
    w.server.reset();
    w.Frames(10);
    g.mark = 140;
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::InArena(); }));
    CHECK(g.loaded_mark == 140);
}

// NEXT293: the title plays its movie again and again. Each time its menu is gone for a moment while its screen lives, and
// the title's own Link (on Epona) reads as in the game. Counted as a file played, he made a guest ask for the host's save
// again and put it back on its own folder, seconds after "save is in" (A303).
TEST_CASE("save folder: the title's own Link behind its movie is no file played (A303)") {
    World w("coop_title_movie_link");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    const auto movie = [&] {
        CoopSave::NoteTitle(false);
        CoopSave::NoteInGame(true);
        w.Frame();
        CoopSave::NoteTitle(true);
        w.Frame();
    };
    g.GoTitle();
    w.Join();
    REQUIRE(w.Until([&] { return save::is_coop_dir(g.mounted); }));
    const std::size_t joined = g.mounts.size();
    movie();
    w.Frames(10);
    CHECK(g.mounts.size() == joined);   // (asked nothing: still on the host's save)
    CHECK(save::is_coop_dir(g.mounted));
    // a file really played: the title asks once, and the movie asks no more
    g.Load();
    w.Frames(10);
    g.GoTitle();
    w.Frame();
    CHECK_FALSE(CoopSave::g_pending.empty());
    SUBCASE("the save comes") {
        REQUIRE(w.Until([&] { return CoopSave::g_pending.empty() && save::is_coop_dir(g.mounted); }));
        const std::size_t back = g.mounts.size();
        movie();
        movie();
        w.Frames(10);
        CHECK(g.mounts.size() == back);
        CHECK(save::is_coop_dir(g.mounted));
    }
    SUBCASE("the player's own pick waits on its question: the movie does not count as that file loaded") {
        CoopSave::CancelPendingSwitch("a test's pick");
        REQUIRE(CoopSave::g_suspended);
        movie();
        CHECK(CoopSave::g_suspended);
    }
}

// fix-left-guest-save-words-0153: what the menu asks when co-op ends, for the "still in your friend's save" line.
TEST_CASE("save folder: a guest left with a file loaded plays the co-op save until the title, never its own saves") {
    World w("coop_left_guest_save");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    SUBCASE("a guest from the title") {
        Peer& host = w.AddPeer("host");
        host.save_mark = 300;
        g.GoTitle();
        w.Join();
        REQUIRE(w.Until([&] { return save::is_coop_dir(g.mounted); }));
        CHECK_FALSE(CoopSave::PlaysCoopSave());   // (on the title: no file played)
        CoopSave::NoteTitle(false);   // (its Options page: the menu hidden, the title's own scene has a Link)
        CoopSave::NoteInGame(true);
        CHECK_FALSE(CoopSave::PlaysCoopSave());
        CoopSave::NoteTitle(true);
        g.Load();
        w.Frames(10);
        CHECK(CoopSave::PlaysCoopSave());   // (as Leave asks it: the session is not gone yet)
        SUBCASE("left, then the title") {
            w.us.reset();
            w.Frames(10);
            CHECK(CoopSave::PlaysCoopSave());
            g.GoTitle();
            CHECK_FALSE(CoopSave::PlaysCoopSave());
            w.Frames(10);
            CHECK(g.mounted == g.own);
        }
        SUBCASE("in a run of the Trial of Courage: that has its own way home") {
            host.SendRun(RS::gather, 7);
            REQUIRE(w.Until([&] { return World::InArena(); }));
            CHECK_FALSE(CoopSave::PlaysCoopSave());
        }
    }
    SUBCASE("a guest that joined with its own file loaded") {
        Peer& host = w.AddPeer("host");
        host.save_mark = 300;
        w.Join();
        w.Frames(10);
        CHECK_FALSE(CoopSave::PlaysCoopSave());
        w.us.reset();
        w.Frames(10);
        CHECK_FALSE(CoopSave::PlaysCoopSave());
    }
    SUBCASE("the host") {
        w.Join();
        REQUIRE(w.WeHost());
        w.Frames(10);
        CHECK_FALSE(CoopSave::PlaysCoopSave());
        w.us.reset();
        w.Frames(10);
        CHECK_FALSE(CoopSave::PlaysCoopSave());
    }
}

TEST_CASE("fix-slow-handler-event5-0152: the network thread and the frame never wait for the save lock's file work") {
    World w("coop_save_lock_busy");
    Here here(w);
    w.StartServer();
    w.Join();
    w.Frames(3);
    REQUIRE(w.WeHost());
    CoopSave::g_heard.clear();
    net::Event pose;
    pose.kind = net::EventKind::message;
    pose.message = coop::protocol::PlayerPose{};
    net::Event ask;
    ask.kind = net::EventKind::message;
    ask.message = coop::protocol::SaveAsk{.player_number = 2};
    std::atomic<bool> through{false};
    std::unique_lock held(CoopSave::g_mutex);   // (the title fixes the slots on disk, a folder is switched)
    std::thread network([&] {
        CoopSave::OnEvent(pose, *w.us);
        CoopSave::OnEvent(ask, *w.us);
        CoopSave::OnFrame(*w.us, false, false);
        through = true;
    });
    for (int i = 0; i < 1000 && !through; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const bool went_through = through;
    const std::size_t kept = CoopSave::g_heard.size();
    held.unlock();
    network.join();
    CHECK(went_through);
    CHECK(kept == 1);   // the ask alone, still there: the frame came while the lock was busy
    CHECK(CoopSave::g_planner.idle());
    CoopSave::OnFrame(*w.us, false, false);
    CHECK(CoopSave::g_heard.empty());

    // An ask and a part no frame took before the session ended are not the next session's, also with a client at the
    // same address; a leave stays.
    net::Event part;
    part.kind = net::EventKind::message;
    part.message = coop::protocol::SavePart{};
    net::Event left;
    left.kind = net::EventKind::player_left;
    left.player = 2;
    CoopSave::OnEvent(ask, *w.us);
    CoopSave::OnEvent(part, *w.us);
    CoopSave::OnEvent(left, *w.us);
    REQUIRE(CoopSave::g_heard.size() == 3);
    net::Event welcomed;
    welcomed.kind = net::EventKind::welcomed;
    CoopSave::OnEvent(welcomed, *w.us);
    REQUIRE(CoopSave::g_heard.size() == 2);
    CHECK(std::holds_alternative<CoopSave::PlayerLeft>(CoopSave::g_heard.front().what));
    CHECK(std::holds_alternative<CoopSave::RoleEnd>(CoopSave::g_heard.back().what));   // (the last session's end)
    CoopSave::g_heard.clear();
}

TEST_CASE("trial trips: the run file cannot be mounted: the story is loaded again, nothing of it lost") {
    World w("coop_trial_trips_mount");
    Here here(w);
    Game& g = w.game;
    w.Frames(3);
    g.mark = 150;
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::Now() == Step::kit_to_title; }));
    g.remount_ok = false;
    REQUIRE(w.Until([&] { return g.loads == 1; }));
    w.Frames(10);
    CHECK(w.Home());
    CHECK(g.mounted == g.own);
    CHECK(g.loaded_mark == 150);
}

TEST_CASE("trial trips: the title cannot be reached at the end: tried again, never left idle in the run file") {
    World w("coop_trial_trips_stuck");
    Here here(w);
    Game& g = w.game;
    w.Frames(3);
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::InArena(); }));
    CoopRogueModule::MenuEnd();
    // 50 s: the game never gets there (the menu trip gives up; an answered title that never comes is title_stuck:
    // fix-trial-title-answered-stuck-0144's tests)
    g.refuse = 1000;
    for (int i = 0; i < 1000; ++i) w.Frame();
    CHECK(World::Now() == Step::back_to_title);
    CHECK(World::Run() == RS::leaving);
    REQUIRE(w.Until([&] { return w.Home(); }));
    CHECK(g.mounted == g.own);
}

TEST_CASE("trial trips: the title is not reached at Start: the trip stops and the save folder is free again") {
    World w("coop_trial_trips_notitle");
    Here here(w);
    Game& g = w.game;
    w.Frames(3);
    g.mark = 160;
    // the game never gets there (the menu trip gives up; an answered title that never comes is title_stuck:
    // fix-trial-title-answered-stuck-0144's tests)
    g.refuse = 1000;
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::Now() == Step::kit_to_title; }));
    for (int i = 0; i < 1000 && World::Now() != Step::idle; ++i) w.Frame();
    REQUIRE(World::Now() == Step::idle);
    g.refuse = 0;
    CHECK(World::Run() == RS::idle);
    CHECK(g.mounts.empty());
    CHECK_FALSE(g.title);
    // (no hold left on the folder: a save set, a Host or a Join on the next title switch it as ever)
    CHECK(CoopSave::ChooseSaveSet(true) != CoopRogue::kNotInRunLine);
    CoopRogueModule::MenuStart();   // and a new Start goes all the way
    REQUIRE(w.Until([&] { return World::InArena(); }));
    CHECK(g.loaded_mark == 160);
}

TEST_CASE("trial trips: the multiplayer saves are not switched to under a run") {
    World w("coop_trial_trips_set");
    Here here(w);
    Game& g = w.game;
    w.Frames(3);
    g.no_press = true;
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::Now() == Step::kit_loading; }));
    REQUIRE(g.title);
    CHECK(CoopSave::ChooseSaveSet(true) == CoopRogue::kNotInRunLine);
    CHECK_FALSE(CoopSave::MultiplayerSaves());
    CHECK(save::is_trial_dir(g.mounted));
}

TEST_CASE("trial trips: a join during the host's run gets the story slot, never the run file, and the game id stays") {
    World w("coop_trial_trips_join");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    w.Join();
    REQUIRE(w.WeHost());
    g.mark = 160;
    w.Frames(5);
    CoopGoldMode::SetPlaythrough("0123456789abcdef");
    const std::string id = CoopGoldMode::RaceId();
    REQUIRE_FALSE(id.empty());
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::InArena(); }));
    g.mark = 999;
    g.Autosave();   // the run's own autosave: the newest file there is
    // (as patch 0025 reports it: our game wrote the trial folder's slot)
    CoopSave::g_played.on_open(g.mounted / "slot_00", true, 1);
    Peer& guest = w.AddPeer("late");
    REQUIRE(guest.client->send(proto::Message{proto::SaveAsk{}}));
    REQUIRE(w.Until([&] { return !guest.got.empty(); }));
    CHECK(guest.got == std::vector<std::uint32_t>{160});
    CHECK(CoopGoldMode::RaceId() == id);
    CHECK(World::InArena());
}

TEST_CASE("trial trips: a normal guest takes part from its co-op folder and comes home to it") {
    World w("coop_trial_trips_guest");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    g.GoTitle();   // joined from the title: the host's save is written and switched to
    w.Join();
    const fs::path coop = save::coop_dir_of(g.own);
    REQUIRE(w.Until([&] { return g.mounted == coop; }));
    g.Load();
    w.Frames(5);
    const auto own_before = Tree(g.own);
    g.mark = 301;   // played since, in the host's world
    host.SendRun(RS::gather, 7);
    REQUIRE(w.Until([&] { return World::InArena(); }));
    CHECK(g.loaded_mark == 301);
    CHECK(Tree(g.own) == own_before);
    const auto coop_before = Tree(coop);

    SUBCASE("the host ends the run") {
        // the host's next save comes in meanwhile: kept for a later title, not written over the story on the way home
        host.save_mark = 399;
        host.SendSave(proto::SaveReason::host_load, 0);
        w.Frames(20);
        host.SendRun(RS::idle, 0);
        REQUIRE(w.Until([&] { return w.Home(); }));
        CHECK(g.mounted == coop);
        CHECK(g.loaded_mark == 301);
        CHECK(Tree(coop) == coop_before);
        CHECK(Tree(g.own) == own_before);
    }
    SUBCASE("a hand quit: not pulled into the same run again") {
        host.SendRun(RS::waves, 7);
        w.Frames(20);
        g.GoTitle();   // a hand quit: our own run ends, the host's goes on
        REQUIRE(w.Until([&] { return w.Home(); }));
        const int loads = g.loads;
        w.Frames(400);
        CHECK(World::Run() == RS::idle);
        CHECK(g.loads == loads);
        CHECK(g.mounted == coop);
    }
    SUBCASE("the host leaves with a player staying: we host, and come home to the group's save") {
        w.AddPeer("third").SendMe();
        w.peers.front()->client.reset();
        w.peers.erase(w.peers.begin());
        REQUIRE(w.Until([&] { return w.WeHost() && CoopRogueModule::g_run.Owner(); }, 20000));
        CHECK(World::InArena());
        w.Frames(20);
        CoopRogueModule::MenuEnd();
        REQUIRE(w.Until([&] { return w.Home(); }));
        CHECK(g.mounted == coop);
        CHECK(g.loaded_mark == 301);
        CHECK(Tree(g.own) == own_before);
        g.GoTitle();   // the group's save is this session's: kept at the next title too
        w.Frames(20);
        CHECK(g.mounted == coop);
        g.Load();
        w.Frames(5);
        // and that host's next run goes out from there and comes back there
        g.mark = 302;
        CoopRogueModule::g_problem_at = 0;
        CoopRogueModule::MenuStart();
        REQUIRE(w.Until([&] { return World::InArena(); }));
        CHECK(g.loaded_mark == 302);
        CoopRogueModule::MenuEnd();
        REQUIRE(w.Until([&] { return w.Home(); }));
        CHECK(g.mounted == coop);
        CHECK(g.loaded_mark == 302);
    }
    SUBCASE("the host leaves and nobody stays: we host alone, home to the folder left all the same") {
        w.peers.clear();
        REQUIRE(w.Until([&] { return w.WeHost() && CoopRogueModule::g_run.Owner(); }, 20000));
        g.no_press = true;
        CoopRogueModule::MenuEnd();
        REQUIRE(w.Until([&] { return g.title && !CoopSave::TrialOn(); }));
        w.Frames(50);
        CHECK(g.mounted == coop);
        g.no_press = false;
        REQUIRE(w.Until([&] { return w.Home(); }));
        CHECK(g.loaded_mark == 301);
    }
    SUBCASE("our connection is gone: home to the folder left, then the next title is our own saves again") {
        g.no_press = true;   // (a slow title: the folder waits there for the file to load)
        w.us.reset();
        REQUIRE(w.Until([&] { return g.title && !CoopSave::TrialOn(); }));
        w.Frames(50);
        CHECK(g.mounted == coop);
        g.no_press = false;
        REQUIRE(w.Until([&] { return w.Home(); }));
        CHECK(g.mounted == coop);
        CHECK(g.loaded_mark == 301);
        g.GoTitle();
        w.Frames(5);
        CHECK(g.mounted == g.own);
        CHECK(Tree(g.own) == own_before);
    }
}

TEST_CASE("trial trips: the host leaves while we wait on the title with the run file: the story is not mounted") {
    World w("coop_trial_trips_role");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    g.GoTitle();
    w.Join();
    const fs::path coop = save::coop_dir_of(g.own);
    REQUIRE(w.Until([&] { return g.mounted == coop; }));
    g.Load();
    w.Frames(5);
    w.AddPeer("third").SendMe();
    g.mark = 301;
    g.no_press = true;
    host.SendRun(RS::gather, 7);
    REQUIRE(w.Until([&] { return World::Now() == Step::kit_loading; }));
    REQUIRE(g.title);
    const auto own_before = Tree(g.own), coop_before = Tree(coop);
    w.peers.front()->client.reset();
    w.peers.erase(w.peers.begin());
    REQUIRE(w.Until([&] { return w.WeHost() && CoopRogueModule::g_run.Owner(); }, 20000));
    w.Frames(50);   // (Frame checks the mount each time)
    CHECK(save::is_trial_dir(g.mounted));
    CHECK(World::Run() != RS::idle);
    CHECK(Tree(g.own) == own_before);
    CHECK(Tree(coop) == coop_before);
    CHECK(g.title);
    g.no_press = false;
    REQUIRE(w.Until([&] { return World::InArena(); }));
    CoopRogueModule::MenuEnd();
    REQUIRE(w.Until([&] { return w.Home(); }));
    CHECK(g.mounted == coop);
    CHECK(g.loaded_mark == 301);
}

TEST_CASE("trial trips: solo on the title with the run file, a session starts: the story is not mounted") {
    World w("coop_trial_trips_host");
    Here here(w);
    Game& g = w.game;
    w.Frames(3);
    g.mark = 170;
    g.no_press = true;
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::Now() == Step::kit_loading; }));
    REQUIRE(g.title);
    w.StartServer();
    bool guest = false;
    SUBCASE("we host") {}
    SUBCASE("we join") { guest = true; }
    if (guest) w.AddPeer("host").save_mark = 300;
    w.Join();
    w.Frames(100);
    CHECK(save::is_trial_dir(g.mounted));
    CHECK(w.WeHost() == !guest);
    CHECK(g.title);
    g.no_press = false;
    REQUIRE(w.Until([&] { return World::InArena(); }));
    CoopRogueModule::MenuEnd();
    REQUIRE(w.Until([&] { return w.Home(); }));
    CHECK(g.mounted == g.own);
    CHECK(g.loaded_mark == 170);
}

TEST_CASE("trial trips: a guest whose game did not save is refused once, not pulled in again and again") {
    World w("coop_trial_trips_refused");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    g.GoTitle();
    w.Join();
    REQUIRE(w.Until([&] { return save::is_coop_dir(g.mounted); }));
    g.Load();
    w.Frames(5);
    g.autosave_on = false;
    host.SendRun(RS::gather, 7);
    REQUIRE(w.Until([&] { return g.Said("your game did not save just now"); }));
    g.notices.clear();
    g.autosave_on = true;
    w.Frames(600);
    CHECK(World::Run() == RS::idle);
    CHECK(World::Now() == Step::idle);
    CHECK(g.title_asks == 0);
    CHECK(g.notices.empty());
    // build-trial-edge-gate-0144: our trial_me tells the host we are out of its run 7 (it does not wait for us)
    CHECK(CoopRogueModule::MeNow().out_run == CoopRogue::OutTag(7));
    const auto mine = CoopModData::Get(CoopModData::MyNumber(), CoopModData::kCoopModId, "trial_me");
    REQUIRE(mine);
    REQUIRE(CoopRogue::UnpackMe(*mine));
    CHECK(CoopRogue::UnpackMe(*mine)->out_run == CoopRogue::OutTag(7));
    host.SendRun(RS::gather, 8);   // the host's next run: taken
    CHECK(w.Until([&] { return World::InArena(); }));
    CHECK(CoopRogueModule::MeNow().out_run == 0);
}

TEST_CASE("trial trips: the host does not wait the whole gather for a guest whose trip was cancelled") {
    World w("coop_trial_trips_out");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    w.Join();
    REQUIRE(w.WeHost());
    Peer& guest = w.AddPeer("guest");
    guest.SendMe();
    g.mark = 170;
    w.Frames(5);
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::InArena(); }));
    REQUIRE(World::Run() == RS::gather);
    CHECK(CoopRogueModule::PartyNow().players == 2);   // the guest is waited for ...
    w.Frames(40);
    CHECK(World::Run() == RS::gather);
    const std::uint32_t id = CoopRogueModule::g_run.Now(0).run_id;
    CoopRogue::MeInfo out;
    out.out_run = CoopRogue::OutTag(id + 1);           // (another run's tag: still waited for)
    guest.SetValue("trial_me", CoopRogue::PackMe(out));
    w.Frames(20);
    CHECK(CoopRogueModule::PartyNow().players == 2);
    CHECK(World::Run() == RS::gather);
    out.out_run = CoopRogue::OutTag(id);               // ... until its trial_me says it is out of this run
    guest.SetValue("trial_me", CoopRogue::PackMe(out));
    REQUIRE(w.Until([&] { return World::Run() != RS::gather; }, 100));   // (5 s at most, not the 90 s gather)
    CHECK(CoopRogueModule::PartyNow().players == 1);
    CHECK(World::Run() == RS::countdown);
}

// rca-trial-guest-nosave-0144 fault 3: a guest's Kit ran inside the frame step and stamped its wait with a later clock
// read than the frame's own now: 'waited += now - last' wrapped and every guest was refused in its first frame.
struct Ticking {   // the clock moves between two reads of one frame
    Ticking() { g_tick_ms = 1; }
    ~Ticking() { g_tick_ms = 0; }
};

TEST_CASE("trial trips: a guest's trip starts when the clock moves between two reads of a frame") {
    World w("coop_trial_trips_guest_tick");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    g.GoTitle();
    w.Join();
    const fs::path coop = save::coop_dir_of(g.own);
    REQUIRE(w.Until([&] { return g.mounted == coop; }));
    g.Load();
    w.Frames(5);
    g.mark = 301;
    Ticking tick;
    host.SendRun(RS::gather, 7);
    REQUIRE(w.Until([&] { return World::InArena(); }));
    CHECK_FALSE(g.Said("your game did not save just now"));
    CHECK(g.loaded_mark == 301);
    host.SendRun(RS::idle, 0);
    REQUIRE(w.Until([&] { return w.Home(); }));
    CHECK(g.mounted == coop);
}

TEST_CASE("trial trips: a guest whose game does not save, the clock moving inside a frame: refused after the 10 s") {
    World w("coop_trial_trips_refused_tick");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    g.GoTitle();
    w.Join();
    REQUIRE(w.Until([&] { return save::is_coop_dir(g.mounted); }));
    g.Load();
    w.Frames(5);
    g.autosave_on = false;
    Ticking tick;
    const std::int64_t sent = g_fake_ms.load();
    host.SendRun(RS::gather, 7);
    REQUIRE(w.Until([&] { return g.Said("your game did not save just now"); }));
    CHECK(g_fake_ms.load() - sent >= 10000);
    CHECK(g.title_asks == 0);
}

TEST_CASE("trial trips: a slow guest still on its way home does not lose the host's next run") {
    World w("coop_trial_trips_slow");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    g.GoTitle();
    w.Join();
    REQUIRE(w.Until([&] { return save::is_coop_dir(g.mounted); }));
    g.Load();
    w.Frames(5);
    host.SendRun(RS::gather, 7);
    REQUIRE(w.Until([&] { return World::InArena(); }));
    host.SendRun(RS::leaving, 7);
    REQUIRE(w.Until([&] { return World::Now() == Step::back_to_title; }));
    host.SendRun(RS::gather, 8);
    for (int i = 0; i < 100; ++i) {   // 5 s more to the title than the host
        g.to_title = 4;
        w.Frame();
    }
    CHECK(World::Now() == Step::back_to_title);
    REQUIRE(w.Until([&] { return World::InArena() && CoopRogueModule::g_run.Now(0).run_id == 8; }));
    CHECK(save::is_trial_dir(g.mounted));
}

namespace {
// We join a host whose run 7 is on (in the state and wave last sent) and play its story.
void JoinLate(World& w, Peer& host) {
    host.save_mark = 300;
    w.game.GoTitle();
    w.Join();
    REQUIRE(w.Until([&] { return save::is_coop_dir(w.game.mounted); }));
    w.game.Load();
    w.Frames(40);
}
std::size_t Banners(const Game& g, std::string_view part) {
    std::size_t n = 0;
    for (const auto& l : g.notices) n += l.find(part) != std::string::npos ? 1 : 0;
    return n;
}
CoopRogue::MeInfo SentMe() {
    const auto b = CoopModData::Get(CoopModData::MyNumber(), CoopModData::kCoopModId, "trial_me");
    REQUIRE(b);
    const auto m = CoopRogue::UnpackMe(*b);
    REQUIRE(m);
    return *m;
}
}  // namespace

TEST_CASE("design-trial-midrun-players-0152 P2: a run on when we came: a banner, our story goes on until Join run") {
    World w("coop_trial_trips_late");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.SendRun(RS::waves, 7, 4);
    JoinLate(w, host);
    CHECK(World::Run() == RS::idle);
    CHECK(World::Now() == Step::idle);
    CHECK(g.title_asks == 0);
    CHECK(SentMe().out_run == CoopRogue::OutTag(7));   // (nobody waits for us)
    CHECK(SentMe().phase == CoopRogue::Phase::idle);
    CHECK(Banners(g, "host's Trial of Courage run is on (wave 4). Join it:") == 1);
    auto t = CoopRogueModule::MenuState();
    CHECK(t.never_in);
    CHECK(t.host_state == static_cast<int>(RS::waves));
    // the banner again at its next two waves, then no more
    for (const std::uint16_t wave : {5, 6, 7}) {
        host.SendRun(RS::waves, 7, wave);
        w.Frames(40);
    }
    CHECK(Banners(g, "run is on (wave") == 3);
    CHECK(Banners(g, "(wave 7)") == 0);
    CHECK(World::Run() == RS::idle);

    SUBCASE("Join run: shielded and not in yet until the next wave starts") {
        CoopRogueModule::MenuRejoin();
        REQUIRE(w.Until([&] {
            host.SendRun(RS::waves, 7, 7);   // (the host's value each second, as it sends it)
            w.Frames(10);
            return CoopRogueModule::g_waiting;
        }, 400));
        CHECK(World::Now() == Step::idle);
        CHECK(save::is_trial_dir(g.mounted));
        CHECK(g.Said("you join at the next wave."));
        w.Frames(40);
        CHECK_FALSE(CoopRogueModule::g_in_arena);
        CHECK(CoopRogue::TripSafe());
        CHECK(SentMe().phase == CoopRogue::Phase::travelling);
        CHECK(SentMe().out_run == 0);
        CHECK(CoopRogueDirector::Current().in_arena);   // (the arena's edge holds us in it all the same)
        SUBCASE("the wave starts") {
            host.SendRun(RS::waves, 7, 8);
            w.Frames(40);
            CHECK(World::InArena());
            CHECK_FALSE(CoopRogue::TripSafe());
            CHECK(SentMe().phase == CoopRogue::Phase::in_arena);
            CHECK(Logged("in the arena from wave 8 (came in wave 7)"));
            // left now: "Rejoin run", not "Join run"
            CoopRogueModule::MenuLeave();
            REQUIRE(w.Until([&] { return w.Home(); }));
            t = CoopRogueModule::MenuState();
            CHECK(t.host_state == static_cast<int>(RS::waves));
            CHECK_FALSE(t.never_in);
        }
        SUBCASE("the run ends first: its result with the others, then Again takes us as everyone") {
            host.SendRun(RS::result, 7);
            w.Frames(20);
            CHECK(World::Run() == RS::result);
            CHECK_FALSE(CoopRogueModule::g_in_arena);
            host.SendRun(RS::gather, 8);
            REQUIRE(w.Until([&] { return World::InArena() && CoopRogueModule::g_run.Now(0).run_id == 8; }));
        }
        SUBCASE("we leave while waiting") {
            CoopRogueModule::MenuLeave();
            REQUIRE(w.Until([&] { return w.Home(); }));
            CHECK_FALSE(CoopRogueModule::g_waiting);
            CHECK(g.mounted == save::coop_dir_of(g.own));
        }
        SUBCASE("the host goes and we host the run: in at once") {
            w.AddPeer("third").SendMe();
            w.peers.front()->client.reset();
            w.peers.erase(w.peers.begin());
            REQUIRE(w.Until([&] { return w.WeHost() && CoopRogueModule::g_run.Owner(); }, 20000));
            w.Frames(2);
            CHECK(World::InArena());
        }
    }
    SUBCASE("not joined: the host's next run takes us from its gather, unasked") {
        host.SendRun(RS::gather, 8);
        REQUIRE(w.Until([&] { return World::InArena(); }));
        CHECK_FALSE(CoopRogue::TripSafe());
        CHECK(CoopRogueModule::g_run.Now(0).run_id == 8);
    }
}

TEST_CASE("design-trial-hero-kits-0153: a guest's own kit, Rejoin run brings the kit it left with, the next run the new one") {
    World w("coop_trial_trips_kit_guest");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.SendRun(RS::waves, 7, 4);
    JoinLate(w, host);
    CoopRogueKits::SetChoice("magic");
    const auto in = [&](std::uint16_t wave) {
        CoopRogueModule::MenuRejoin();
        REQUIRE(w.Until([&] {
            host.SendRun(RS::waves, 7, wave);
            w.Frames(10);
            return CoopRogueModule::g_waiting;
        }, 400));
        host.SendRun(RS::waves, 7, static_cast<std::uint16_t>(wave + 1));
        w.Frames(40);
        REQUIRE(World::InArena());
    };
    in(5);
    CHECK(MagicOf(g) == 240);
    CHECK(SentMe().kit == 5);
    CoopRogueModule::MenuLeave();
    REQUIRE(w.Until([&] { return w.Home(); }));
    CoopRogueKits::SetChoice("");
    CHECK(CoopRogueModule::MenuState().kit == 5);   // (the fixed row's: the run it may rejoin)
    in(6);
    CHECK(MagicOf(g) == 240);
    host.SendRun(RS::result, 7);
    w.Frames(20);
    host.SendRun(RS::gather, 8);
    REQUIRE(w.Until([&] { return World::InArena() && CoopRogueModule::g_run.Now(0).run_id == 8; }));
    CHECK(MagicOf(g) == 0);
}

TEST_CASE("design-trial-midrun-players-0152 P2: a guest there for the gather is never asked, also when it was still on its way home") {
    World w("coop_trial_trips_late_home");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    JoinLate(w, host);
    host.SendRun(RS::gather, 7);
    REQUIRE(w.Until([&] { return World::InArena(); }));
    host.SendRun(RS::leaving, 7);
    REQUIRE(w.Until([&] { return World::Now() == Step::back_to_title; }));
    host.SendRun(RS::gather, 8);
    for (int i = 0; i < 40; ++i) {
        g.to_title = 4;
        w.Frame();
    }
    CHECK(World::Now() == Step::back_to_title);
    host.SendRun(RS::waves, 8, 1);   // (the run began without us)
    REQUIRE(w.Until([&] {
        host.SendRun(RS::waves, 8, 1);
        w.Frames(10);
        return CoopRogueModule::g_waiting;
    }, 400));
    CHECK(CoopRogueModule::g_run.Now(0).run_id == 8);
    CHECK(Banners(g, "run is on") == 0);
}

TEST_CASE("design-trial-midrun-players-0152 P2: the players in the run hear a late joiner come in once, never that he left") {
    World w("coop_trial_trips_late_seen");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    w.Join();
    REQUIRE(w.WeHost());
    w.Frames(5);
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::Run() == RS::waves; }));
    Peer& late = w.AddPeer("late");
    const std::uint32_t id = CoopRogueModule::g_run.Now(0).run_id;
    CoopRogue::MeInfo me;
    me.out_run = CoopRogue::OutTag(id);
    late.SetValue("trial_me", CoopRogue::PackMe(me));   // (a run on when he came)
    w.Frames(60);
    CHECK_FALSE(g.Said("late left the run."));
    CHECK(CoopRogueModule::PartyNow().in_arena == 1);
    me = CoopRogue::MeInfo{CoopRogue::Phase::travelling};
    late.SetValue("trial_me", CoopRogue::PackMe(me));
    w.Frames(60);
    CHECK_FALSE(g.Said("late joined the run."));
    CHECK(CoopRogueModule::PartyNow().in_arena == 1);
    me.phase = CoopRogue::Phase::in_arena;
    me.kit = 3;
    late.SetValue("trial_me", CoopRogue::PackMe(me));
    w.Frames(60);
    CHECK(Banners(g, "late joined the run (Bombs).") == 1);
    CHECK(Logged("coop: trial: P" + std::to_string(late.client->player_number()) + " joined the run at wave "));
    CHECK(CoopRogueModule::PartyNow().in_arena == 2);
}

TEST_CASE("trial trips: a slow guest on its way home is not dropped as a disconnect when the host is home first") {
    // rca-guest-home-10s-0144: on the way home nothing is mirrored (the 10 s clock stands still) and the host's clean
    // clear arrives as an erased key (no value): that is not a lost host.
    World w("coop_trial_trips_slow_home");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    g.GoTitle();
    w.Join();
    REQUIRE(w.Until([&] { return save::is_coop_dir(g.mounted); }));
    g.Load();
    w.Frames(5);
    host.SendRun(RS::gather, 7);
    REQUIRE(w.Until([&] { return World::InArena(); }));
    host.SendRun(RS::leaving, 7);
    REQUIRE(w.Until([&] { return World::Now() == Step::back_to_title; }));
    for (int i = 0; i < 220; ++i) {   // 11 s on the way to the title
        g.to_title = 4;
        w.Frame();
    }
    CHECK(World::Now() == Step::back_to_title);
    host.SetValue("trial_run", {});   // the host home first: its value cleared (an erased key)
    for (int i = 0; i < 5; ++i) {
        g.to_title = 4;
        w.Frame();
    }
    CHECK(World::Now() == Step::back_to_title);
    CHECK_FALSE(CoopRogueModule::g_run.Owner());   // (no Drop: not a disconnect)
    CHECK(World::Run() == RS::leaving);
    REQUIRE(w.Until([&] { return w.Home(); }));
    CHECK(save::is_coop_dir(g.mounted));
}

// fix-trial-host-cancel-wait-0145: a host that cancels its run (Abort: its start trip failed) and stays in the session
// clears trial_run (an erased key): the guest's run ends at once under the host's cancel, not after the 10 s rule as a
// disconnect; the way home and the kit's restore happen once.
TEST_CASE("fix-trial-host-cancel-wait-0145: the host cancels while we gather in the arena: our run ends at once, home once") {
    World w("coop_trial_trips_host_cancel");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    g.GoTitle();
    w.Join();
    REQUIRE(w.Until([&] { return save::is_coop_dir(g.mounted); }));
    g.Load();
    w.Frames(5);
    host.SendRun(RS::gather, 7);
    REQUIRE(w.Until([&] { return World::InArena(); }));
    w.Frames(5);
    const std::size_t from = g_log_lines.size();
    host.SetValue("trial_run", {});   // the host's cancel: its value cleared, the host still in the session
    w.Frames(10);                     // half a second: far less than the 10 s rule
    CHECK(World::Run() != RS::gather);
    CHECK(CountSince(from, "the host cancelled its run") == 1);
    CHECK(CountSince(from, "a disconnect") == 0);
    REQUIRE(w.Until([&] { return w.Home(); }));
    CHECK(save::is_coop_dir(g.mounted));
    CHECK(CountSince(from, "kit restored") == 1);
    w.Frames(250);   // past 10 s: nothing more happens
    CHECK(w.Home());
    CHECK(CountSince(from, "kit restored") == 1);
    CHECK(CountSince(from, "no host value for 10 s") == 0);
}

TEST_CASE("fix-trial-host-cancel-wait-0145: the host cancels while we wait on the title with the run file: home at once") {
    World w("coop_trial_trips_host_cancel_title");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    g.GoTitle();
    w.Join();
    const fs::path coop = save::coop_dir_of(g.own);
    REQUIRE(w.Until([&] { return g.mounted == coop; }));
    g.Load();
    w.Frames(5);
    g.mark = 301;
    g.no_press = true;
    host.SendRun(RS::gather, 7);
    REQUIRE(w.Until([&] { return World::Now() == Step::kit_loading; }));
    const std::size_t from = g_log_lines.size();
    host.SetValue("trial_run", {});
    w.Frames(10);
    CHECK(World::Run() != RS::gather);
    CHECK(CountSince(from, "the host cancelled its run") == 1);
    CHECK(CountSince(from, "a disconnect") == 0);
    g.no_press = false;
    REQUIRE(w.Until([&] { return w.Home(); }));
    CHECK(g.mounted == coop);
    CHECK(g.loaded_mark == 301);
    CHECK(CountSince(from, "kit restored") == 1);
    w.Frames(250);
    CHECK(w.Home());
    CHECK(CountSince(from, "kit restored") == 1);
}

// review-0144-ig: a player that cleared a run of its own earlier and is named host by a migration has not cancelled
// the run we play: its old clear on record is not the host's cancel (the 10 s rule and its take-over as before).
TEST_CASE("fix-trial-host-cancel-wait-0145: a new host whose old clear is on record does not cancel the run we play") {
    World w("coop_trial_trips_host_cancel_migrate");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    Peer& next = w.AddPeer("next");   // (before us: the server names it host when the host leaves)
    g.GoTitle();
    w.Join();
    REQUIRE(w.Until([&] { return save::is_coop_dir(g.mounted); }));
    g.Load();
    w.Frames(5);
    next.SendRun(RS::over, 3);        // an old run of its own on the wire, then its clear
    w.Frames(10);
    next.SetValue("trial_run", {});
    w.Frames(10);
    REQUIRE(CoopModData::Cleared(next.client->player_number(), CoopModData::kCoopModId, "trial_run"));
    host.SendRun(RS::gather, 7);
    REQUIRE(w.Until([&] { return World::InArena(); }));
    const std::size_t from = g_log_lines.size();
    w.peers.front()->client.reset();   // the host is gone: the server names 'next'
    w.peers.erase(w.peers.begin());
    REQUIRE(w.Until([&] { return CoopLobby::Now().host == next.client->player_number(); }, 20000));
    w.Frames(20);
    CHECK(World::Run() == RS::gather);
    CHECK(CountSince(from, "the host cancelled its run") == 0);
    next.SendRun(RS::gather, 7);       // its take-over goes out: we play on
    w.Frames(10);
    CHECK(World::Run() == RS::gather);
    CHECK(CountSince(from, "a disconnect") == 0);
}

namespace {
// A guest in the host's run 7, at its result (rca-trial-guest-again-0144).
void GuestAtResult(World& w, Peer& host) {
    Game& g = w.game;
    host.save_mark = 300;
    g.GoTitle();
    w.Join();
    REQUIRE(w.Until([&] { return save::is_coop_dir(g.mounted); }));
    g.Load();
    w.Frames(5);
    host.SendRun(RS::gather, 7);
    REQUIRE(w.Until([&] { return World::InArena(); }));
    CHECK_FALSE(CoopRogue::TripSafe());   // (the run's rules in the arena)
    host.SendRun(RS::result, 7);
    REQUIRE(w.Until([&] { return World::Run() == RS::result; }));
    CHECK(CoopRogue::TripSafe());
    CHECK(CoopRogue::ReviveAll());
}
}  // namespace

namespace {
// A guest in the arena in wave 3 of the host's run 7, a third game in the session that the server names host next (it
// was there before us) and that has no run: when the host goes, nobody carries the run on.
Peer& GuestInWaves(World& w) {
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    Peer& next = w.AddPeer("next");
    next.save_mark = 300;
    w.game.GoTitle();
    w.Join();
    REQUIRE(w.Until([&] { return save::is_coop_dir(w.game.mounted); }));
    w.game.Load();
    w.Frames(5);
    host.SendRun(RS::gather, 7);
    REQUIRE(w.Until([&] { return World::InArena(); }));
    host.SendRun(RS::waves, 7, 3);
    REQUIRE(w.Until([&] { return World::Run() == RS::waves; }));
    w.Frames(20);
    return next;
}
void HostGoes(World& w) {
    w.peers.front()->client.reset();
    w.peers.erase(w.peers.begin());
}
}  // namespace

TEST_CASE("design-trial-midrun-players-0152 P3: the host is gone and nobody hosts the run: its result, then home") {
    World w("coop_trial_trips_orphan");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& next = GuestInWaves(w);
    HostGoes(w);
    REQUIRE(w.Until([&] { return World::Run() != RS::waves; }, 20000));
    CHECK(World::Run() == RS::result);   // (not straight home)
    CHECK(World::Now() == Step::idle);
    CHECK_FALSE(g.title);
    CHECK(g.Said("the host left the game. Back to your story file in 20 seconds."));
    CHECK(g.Said("Trial of Courage: Wave 3"));
    CHECK_FALSE(g.Said("the host chooses Again or Back"));
    CHECK(CoopRogue::TripSafe());
    CHECK(CoopRogue::ReviveAll());
    auto t = CoopRogueModule::MenuState();
    CHECK(t.orphan == "The host left the game.");
    CHECK(t.state == static_cast<int>(RS::result));
    CHECK_FALSE(t.own);
    w.Frames(30);
    CHECK(SentMe().phase == CoopRogue::Phase::result_seen);

    SUBCASE("20 s later home by itself") {
        w.Frames(340);   // 17 s, 18.5 in all
        CHECK(World::Run() == RS::result);
        REQUIRE(w.Until([&] { return World::Run() == RS::leaving; }, 60));
        REQUIRE(w.Until([&] { return w.Home(); }));
        CHECK(save::is_coop_dir(g.mounted));
        CHECK(CoopRogueModule::MenuState().orphan.empty());
        CHECK(Banners(g, "Trial of Courage: Wave 3") == 1);   // (one result)
    }
    SUBCASE("Back: home at once") {
        CoopRogueModule::MenuLeave();
        REQUIRE(w.Until([&] { return w.Home(); }, 200));
        CHECK(save::is_coop_dir(g.mounted));
    }
    SUBCASE("the new host starts a run meanwhile: home, then into it as everyone") {
        next.SendRun(RS::gather, 8);
        REQUIRE(w.Until([&] { return World::InArena() && CoopRogueModule::g_run.Now(0).run_id == 8; }, 390));
    }
    SUBCASE("the old run heard again changes nothing here, and at home it is the run we left") {
        next.SendRun(RS::waves, 7, 4);
        w.Frames(40);
        CHECK(World::Run() == RS::result);
        CoopRogueModule::MenuLeave();
        REQUIRE(w.Until([&] { return w.Home(); }));
        w.Frames(40);
        CHECK(w.Home());
        t = CoopRogueModule::MenuState();
        CHECK(t.host_state == static_cast<int>(RS::waves));
        CHECK_FALSE(t.never_in);   // (Rejoin run)
    }
}

TEST_CASE("design-trial-midrun-players-0152 P3: our connection is gone in the arena: the result, then home") {
    World w("coop_trial_trips_orphan_link");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    GuestInWaves(w);
    SUBCASE("in the waves") {
        w.us.reset();
        w.Frames(3);
        CHECK(World::Run() == RS::result);
        CHECK(g.Said("the connection to the host is gone. Back to your story file in 20 seconds."));
        CHECK(CoopRogueModule::MenuState().orphan == "The connection to the host is gone.");
        SUBCASE("20 s") {
            w.Frames(380);
            CHECK(World::Run() == RS::result);
            REQUIRE(w.Until([&] { return w.Home(); }, 400));
        }
        SUBCASE("Back") {
            CoopRogueModule::MenuLeave();
            REQUIRE(w.Until([&] { return w.Home(); }, 200));
        }
    }
    SUBCASE("in the countdown: no wave was fought, no record") {
        w.peers.front()->SendRun(RS::countdown, 7);
        REQUIRE(w.Until([&] { return World::Run() == RS::countdown; }));
        w.us.reset();
        w.Frames(3);
        CHECK(World::Run() == RS::result);
        CHECK(Logged("no wave was fought: no record"));
        CHECK_FALSE(g.Said("A new record!"));
        REQUIRE(w.Until([&] { return w.Home(); }));
    }
    SUBCASE("at the result: it stays its 20 s, said once") {
        w.peers.front()->SendRun(RS::result, 7);
        REQUIRE(w.Until([&] { return World::Run() == RS::result; }));
        CHECK(CoopRogueModule::MenuState().orphan.empty());
        const auto said = Banners(g, " kills");
        w.us.reset();
        w.Frames(300);
        CHECK(World::Run() == RS::result);
        CHECK_FALSE(CoopRogueModule::MenuState().orphan.empty());
        CHECK(Banners(g, " kills") == said);
        REQUIRE(w.Until([&] { return w.Home(); }));
    }
    CHECK(save::is_coop_dir(g.mounted));
}

TEST_CASE("rca-trial-guest-again-0144 T1/T3: a guest's Again whose menu trip gives up is asked again, safe, into the run") {
    World w("coop_trial_trips_guest_again_retry");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    GuestAtResult(w, host);
    g.refuse = 200;   // 10 s: the menu trip to the title gives up (the cursor never got there)
    host.SendRun(RS::gather, 8);
    REQUIRE(w.Until([&] { return World::Now() == Step::again_to_title; }));
    w.Frames(2);
    CHECK(World::Run() == RS::gather);
    CHECK(CoopRogue::TripSafe());   // T3: the run in gather, our trip on: every Link up and ours shielded
    CHECK(CoopRogue::ReviveAll());
    const int asks = g.title_asks;
    // well inside Again's 35 s (700 frames): the title asked again once the menu trip can go
    REQUIRE(w.Until([&] { return World::InArena() && CoopRogueModule::g_run.Now(0).run_id == 8; }, 600));
    CHECK(g.title_asks > asks);
    CHECK(save::is_trial_dir(g.mounted));
    CHECK_FALSE(CoopRogue::TripSafe());   // (the new run's arena: its rules again)
    CHECK_FALSE(g.Said("you missed the start"));
}

TEST_CASE("rca-trial-guest-again-0144 T2: a guest's Again that never reaches the title: home, kept home, joined late") {
    World w("coop_trial_trips_guest_again_fail");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    GuestAtResult(w, host);
    g.refuse = 760;   // 38 s: past Again's 35 s
    host.SendRun(RS::gather, 8);
    REQUIRE(w.Until([&] { return World::Now() == Step::back_to_title; }, 900));
    for (int i = 0; i < 20; ++i) {   // F2: the host's gather (the same new id) is not put over our way home
        w.Frame();
        REQUIRE(World::Now() == Step::back_to_title);
        CHECK(World::Run() == RS::leaving);
        CHECK(CoopRogue::TripSafe());
    }
    REQUIRE(w.Until([&] { return World::InArena() && CoopRogueModule::g_run.Now(0).run_id == 8; }, 3000));
    CHECK(g.Said("you missed the start: joining the run now."));
    CHECK(save::is_trial_dir(g.mounted));
}

// build-trial-again-reask-0144 (fault 15b): the game's own trip to the title takes 10 s after the question's answer (a
// PC under load), and an event holds the drive on the title and in the loads. One ask per trip; nothing of it lives on
// in the run or at home: no title the trial did not ask for.
namespace {
bool StaysInRun(World& w, int frames) {
    for (int i = 0; i < frames; ++i) {
        w.Frame();
        if (!World::InArena() || w.game.title) return false;
    }
    return true;
}
}  // namespace

TEST_CASE("build-trial-again-reask-0144 T5: Again with a slow title, then a fresh Start run: both runs live on") {
    World w("coop_trial_trips_again_reask");
    Here here(w);
    Game& g = w.game;
    w.Frames(3);
    g.mark = 190;
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::Run() == RS::waves; }));
    CoopRogue::NoteAllDown();
    REQUIRE(w.Until([&] { return World::Run() == RS::result; }));
    g.trip_frames = 200;   // 10 s from the answer to the title
    const int asks = g.title_asks;
    CoopRogueModule::MenuAgain();
    REQUIRE(w.Until([&] { return World::InArena(); }, 1400));
    CHECK(g.title_asks == asks + 1);   // (the Again trip: one ask, never asked again)
    CHECK(StaysInRun(w, 400));         // 20 s in the new run: no second title trip
    CHECK(World::Run() != RS::idle);
    CHECK(g.drive.Phase() == 0);
    // End, then a fresh Start from the story: no ask of the Again trip is left to fire in it
    CoopRogueModule::MenuEnd();
    REQUIRE(w.Until([&] { return w.Home(); }, 1400));
    const int presses = g.presses;
    for (int i = 0; i < 200; ++i) {   // 10 s home
        w.Frame();
        REQUIRE_FALSE(g.title);
    }
    CHECK(g.presses == presses);
    const int asks2 = g.title_asks;
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::InArena(); }, 1400));
    CHECK(g.title_asks == asks2 + 1);
    CHECK(StaysInRun(w, 400));
    CHECK(World::Run() != RS::idle);
}

TEST_CASE("build-trial-again-reask-0144 T6: Start with a slow title: the run lives on, one ask") {
    World w("coop_trial_trips_start_reask");
    Here here(w);
    Game& g = w.game;
    w.Frames(3);
    g.mark = 191;
    g.trip_frames = 200;
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::InArena(); }, 1400));
    CHECK(g.title_asks == 1);
    CHECK(StaysInRun(w, 400));
    CHECK(World::Run() != RS::idle);
    CHECK(g.loaded_mark == 191);
}

TEST_CASE("build-trial-again-reask-0144 T7: End with a slow title: home in the story, no title after it") {
    World w("coop_trial_trips_back_reask");
    Here here(w);
    Game& g = w.game;
    w.Frames(3);
    g.mark = 192;
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::InArena(); }));
    g.trip_frames = 200;
    const int asks = g.title_asks;
    CoopRogueModule::MenuEnd();
    REQUIRE(w.Until([&] { return w.Home(); }, 1400));
    CHECK(g.title_asks == asks + 1);
    const int presses = g.presses;
    bool title = false;
    for (int i = 0; i < 600; ++i) {   // 30 s in the story
        w.Frame();
        title = title || g.title;
    }
    CHECK_FALSE(title);
    CHECK(g.presses == presses);
    CHECK(g.drive.Phase() == 0);
    CHECK(g.mounted == g.own);
}

TEST_CASE("trial trips: Again makes the run file anew from the same story slot and comes home to it") {
    World w("coop_trial_trips_again");
    Here here(w);
    Game& g = w.game;
    w.Frames(3);
    g.mark = 180;
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::Run() == RS::waves; }));
    g.mark = 999;
    g.Autosave();
    CoopRogue::NoteAllDown();
    REQUIRE(w.Until([&] { return World::Run() == RS::result; }));
    CoopRogueModule::MenuAgain();
    REQUIRE(w.Until([&] { return World::InArena(); }));
    CHECK(g.loaded_mark == 180);
    CoopRogueModule::MenuEnd();
    REQUIRE(w.Until([&] { return w.Home(); }));
    CHECK(g.mounted == g.own);
    CHECK(g.loaded_mark == 180);
}

TEST_CASE("trial trips: a crash in the middle of a run: the next start plays the story folder, with the save made at Start") {
    World w("coop_trial_trips_crash");
    Here here(w);
    Game& g = w.game;
    w.Frames(3);
    g.mark = 190;
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::InArena(); }));
    // the next start: the module knows nothing, Longshot mounts the account's own folder; the trial folder and the
    // marker are still there
    w.Reset();
    CoopSave::SetSaveRequests(true);
    g.mounted = g.own;
    g.mounts.clear();
    CoopSave::SetSwitch([&] { return g.mounted.string(); },
                        [&](const std::string& to) {
                            g.mounted = to;
                            g.mounts.emplace_back(to);
                            return true;
                        });
    g.GoTitle();
    w.Frames(20);
    CHECK(g.mounted == g.own);
    CHECK(g.mounts.empty());
    g.Load();
    CHECK(g.loaded_mark == 190);
    w.Frames(5);
    CoopRogueModule::MenuStart();   // and a new run goes as ever
    REQUIRE(w.Until([&] { return World::InArena(); }));
    CHECK(g.loaded_mark == 190);
}

TEST_CASE("rca-trial-levelup-crash-0144 fault 10: Start run with the pause menu left open: the wait's give-up") {
    namespace m = CoopRogueModule;
    using W = m::SaveWait;
    CHECK(m::KitSaveWait(61000, 0, 0, 61000) == W::wait);       // (menu up 61 s: the old cap refused here)
    CHECK(m::KitSaveWait(70000, 0, 0, 70000) == W::wait);
    CHECK(m::KitSaveWait(91000, 0, 0, 91000) == W::menu);       // (past kSaveMenuCapMs: the menu's own line)
    CHECK(m::KitSaveWait(11000, 11000, 0, 0) == W::refused);    // (menu shut 11 s, no save)
    CHECK(m::KitSaveWait(95000, 5000, 20000, 69000) == W::wait);   // (shut 26 s in all, of it 20 s cooling)
    CHECK(m::KitSaveWait(70000, 5000, 0, 4000) == W::refused);  // (61 s neither menu nor cooldown)
    CHECK(m::KitSaveWait(90000, 2000, 89000, 0) == W::refused); // (kSaveCoolCapMs)
}

// rca-trial-form-start-0144 (RC fault 14): Start run as an enemy form. The game took our autosave ask and saved nothing
// while our Link was the form's hidden Link: 'your game did not save just now', no run; a guest became an outsider.
TEST_CASE("rca-trial-form-start-0144 T1: Start as a form: the form ends first, then our save, then the run as Link") {
    World w("coop_trial_trips_form_start");
    Here here(w);
    Game& g = w.game;
    g.mark = 210;
    w.Frames(3);
    g.formed = true;
    SUBCASE("menu shut") {
        CoopRogueModule::MenuStart();
        REQUIRE(w.Until([&] { return World::InArena(); }));
        CHECK(g.end_forms == 1);
    }
    SUBCASE("Start under the menu: no leave under it, the form ends once it is shut") {
        g.menu = true;
        CoopRogueModule::MenuStart();
        w.Frames(100);
        CHECK(World::Now() == Step::kit_saving);
        CHECK(g.end_forms == 0);
        CHECK(g.formed);
        CHECK(g.Said("close the menu"));
        g.menu = false;
        REQUIRE(w.Until([&] { return World::InArena(); }));
        CHECK(g.end_forms == 1);
    }
    SUBCASE("formed again before the save (a strip pick): the form ends again, then the save") {
        g.hook_gate = true;
        g.cooldown = 100.0f;   // (5 s: the save waits)
        CoopRogueModule::MenuStart();
        REQUIRE(w.Until([&] { return g.gate_asks == 1; }));
        CHECK_FALSE(g.formed);
        g.formed = true;
        REQUIRE(w.Until([&] { return World::InArena(); }));
        CHECK(g.end_forms == 2);
    }
    CHECK(g.asks_formed == 0);   // never an ask while formed
    CHECK(g.Said("you go in as Link: your form ends, then your game saves."));
    CHECK_FALSE(g.Said("your game did not save just now"));
    CHECK(g.loaded_mark == 210);
    CoopRogueModule::MenuEnd();
    REQUIRE(w.Until([&] { return w.Home(); }));
    CHECK(g.loaded_mark == 210);
}

TEST_CASE("rca-trial-form-start-0144 T2: a guest in a form when the host starts takes part, never cancelled") {
    World w("coop_trial_trips_form_guest");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    g.GoTitle();
    w.Join();
    const fs::path coop = save::coop_dir_of(g.own);
    REQUIRE(w.Until([&] { return g.mounted == coop; }));
    g.Load();
    w.Frames(5);
    g.mark = 301;
    g.formed = true;
    host.SendRun(RS::gather, 7);
    REQUIRE(w.Until([&] { return World::InArena(); }));
    CHECK(g.end_forms == 1);
    CHECK(g.asks_formed == 0);
    CHECK(g.loaded_mark == 301);
    CHECK_FALSE(g.Said("the run is cancelled"));
    CHECK(CoopRogueModule::MeNow().out_run == 0);
    host.SendRun(RS::idle, 0);
    REQUIRE(w.Until([&] { return w.Home(); }));
    CHECK(g.mounted == coop);
}

TEST_CASE("rca-trial-form-start-0144 T3: a form that never ends: its own line at 10 s, no run, no trip") {
    World w("coop_trial_trips_form_cap");
    Here here(w);
    Game& g = w.game;
    w.Frames(3);
    const auto before = Tree(g.own);
    g.formed = true;
    g.form_ends = false;
    const std::int64_t sent = g_fake_ms.load();
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::Now() == Step::idle; }));
    CHECK(g_fake_ms.load() - sent >= 10000);
    CHECK(g.Said("your enemy form did not end, so there is no run and your story goes on."));
    CHECK_FALSE(g.Said("your game did not save just now"));
    CHECK(g.end_forms >= 10);    // (once a second, not each frame)
    CHECK(g.end_forms <= 12);
    CHECK(g.asks_formed == 0);
    CHECK(World::Run() == RS::idle);
    CHECK(g.title_asks == 0);
    CHECK(g.mounts.empty());
    CHECK(Tree(g.own) == before);
}

TEST_CASE("rca-trial-form-start-0144 T4: not formed: the forms are never touched, the lines of today") {
    World w("coop_trial_trips_form_none");
    Here here(w);
    Game& g = w.game;
    g.mark = 220;
    w.Frames(3);
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::InArena(); }));
    CHECK(g.end_forms == 0);
    CHECK_FALSE(g.Said("you go in as Link"));
    CHECK(g.loaded_mark == 220);
    CHECK(CoopRogueModule::g_base.slot_dir == (g.own / "slot_01").string());
}

TEST_CASE("rca-trial-form-start-0144 T5: a save the game writes in the form's leave frames is not the kit's save") {
    World w("coop_trial_trips_form_leave_save");
    Here here(w);
    Game& g = w.game;
    g.mark = 230;
    w.Frames(3);
    g.formed = true;
    g.saving = 3;   // (an earlier ask the game held while formed: it saves the moment the form ends)
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::InArena(); }));
    CHECK(g.end_forms == 1);
    // slot_01 came from the leave frames, before the settle; the kit's own ask after it wrote slot_02
    CHECK(fs::exists(g.own / "slot_01" / "progress.sav"));
    CHECK(CoopRogueModule::g_base.slot_dir == (g.own / "slot_02").string());
}

TEST_CASE("rca-trial-form-start-0144 T6: the gate took our ask and no save came: the held-back line") {
    World w("coop_trial_trips_form_held");
    Here here(w);
    Game& g = w.game;
    g.hook_gate = true;
    g.never_write = true;
    w.Frames(3);
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::Now() == Step::idle; }));
    CHECK(g.Said("your game held its save back, so there is no run and your story goes on."));
    CHECK_FALSE(g.Said("(Is the game's autosave on?)"));
    CHECK(World::Run() == RS::idle);
    CHECK(g.title_asks == 0);
}

TEST_CASE("rca-trial-form-start-0144: FormLeaveStep") {
    namespace m = CoopRogueModule;
    using F = m::FormLeave;
    CHECK(m::FormLeaveStep(true, true, 0, 0, 5000, 0) == F::wait);          // (menu up: no leave under it)
    CHECK(m::FormLeaveStep(true, false, 0, 900, 5000, 0) == F::wait);       // (nor the ask)
    CHECK(m::FormLeaveStep(true, true, 0, 0, 0, 91000) == F::menu);         // (kSaveMenuCapMs)
    CHECK(m::FormLeaveStep(false, true, 0, 0, 1000, 0) == F::end_form);     // (first leave)
    CHECK(m::FormLeaveStep(false, true, 500, 0, 500, 0) == F::wait);        // (at most once a second)
    CHECK(m::FormLeaveStep(false, true, 9000, 0, 1000, 0) == F::end_form);
    CHECK(m::FormLeaveStep(false, true, 10001, 0, 1000, 0) == F::cap);      // (kFormLeaveCapMs)
    CHECK(m::FormLeaveStep(false, false, 10001, 450, 0, 0) == F::wait);     // (plain, not settled yet)
    CHECK(m::FormLeaveStep(false, false, 3000, 500, 0, 0) == F::ask);       // (kFormSettleMs in a row)
}

namespace {
// rca-trial-stale-run-rejoin-0144: our game hosts the session (its first player) and owns a run in its waves.
std::uint32_t OwnRunInWaves(World& w) {
    g_log_lines.clear();
    w.StartServer();
    w.Join();
    REQUIRE(w.WeHost());
    w.game.mark = 160;
    w.Frames(5);
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::InArena(); }));
    REQUIRE(w.Until([&] { return World::Run() == RS::waves; }));
    REQUIRE(CoopRogueModule::g_run.Owner());
    return CoopRogueModule::g_run.Now(0).run_id;
}
// Our link lost (the server sees us leave): 'two' is named host; our run goes on alone meanwhile, no trip.
void LoseLink(World& w, Peer& two) {
    w.us.reset();
    REQUIRE(w.Until([&] { return two.client->is_host(); }, 20000));
    w.Frames(200);
    CHECK(CoopRogueModule::g_run.Owner());
    CHECK(World::Run() == RS::waves);
    CHECK(World::Now() == Step::idle);
    CHECK(CoopSave::TrialOn());
}
bool HomeFromRun(const World& w) {
    return World::Run() == RS::idle && World::Now() == Step::idle && !CoopSave::TrialOn() &&
           !save::is_trial_dir(w.game.mounted);
}
}  // namespace

TEST_CASE("rca-trial-stale-run-rejoin-0144 T1: an owner back as a guest under a host with no run: its run ends, home") {
    World w("coop_trial_stale_rejoin_t1");
    Here here(w);
    OwnRunInWaves(w);
    Peer& two = w.AddPeer("two");
    two.save_mark = 300;
    LoseLink(w, two);
    w.Join();   // welcomed again, a guest now: player 2 hosts, with no trial_run
    REQUIRE_FALSE(w.WeHost());
    // within kOtherHostMs (3 s = 60 frames) our run ends; then the trip home (title, story folder, 'kit restored')
    CHECK(w.Until([&] { return World::Run() == RS::leaving; }, 100));
    CHECK(Logged("run: our session changed"));
    REQUIRE(w.Until([&] { return HomeFromRun(w); }));
    CHECK(Logged("kit restored"));
}

TEST_CASE("rca-trial-stale-run-rejoin-0144 T2: the new host took our run over: we follow it, its clear takes us home") {
    World w("coop_trial_stale_rejoin_t2");
    Here here(w);
    const std::uint32_t id = OwnRunInWaves(w);
    Peer& two = w.AddPeer("two");
    two.save_mark = 300;
    LoseLink(w, two);
    two.SendRun(RS::waves, id);   // (it ran our run on as its own while we were gone)
    w.Frames(5);
    w.Join();
    REQUIRE_FALSE(w.WeHost());
    CHECK(w.Until([&] { return !CoopRogueModule::g_run.Owner(); }, 100));
    CHECK(Logged("hosts our run now: we follow it"));
    CHECK(World::Run() == RS::waves);
    CHECK(World::Now() == Step::idle);   // (no second trip: we are in its arena already)
    CHECK_FALSE(Logged("run: our session changed"));
    two.SendRun(RS::idle, 0);   // the host ends it: the guest's way home
    REQUIRE(w.Until([&] { return HomeFromRun(w); }));
    CHECK(Logged("kit restored"));
}

TEST_CASE("rca-trial-stale-run-rejoin-0144 T3: a short link loss, back as the host: the run goes on, nothing ends") {
    World w("coop_trial_stale_rejoin_t3");
    Here here(w);
    OwnRunInWaves(w);
    w.us.reset();
    w.Frames(200);   // (alone meanwhile: the run goes on, as designed)
    CHECK(CoopRogueModule::g_run.Owner());
    CHECK(World::Run() == RS::waves);
    w.Join();
    REQUIRE(w.WeHost());
    w.Frames(200);   // (past kOtherHostMs)
    CHECK(CoopRogueModule::g_run.Owner());
    CHECK(World::Run() == RS::waves);
    CHECK(World::Now() == Step::idle);
    CHECK(CoopSave::TrialOn());
    CHECK_FALSE(Logged("run: our session changed"));
    CHECK_FALSE(Logged("we follow it"));
}


// fix-trial-title-answered-stuck-0144: Start run on the save's load spot (ip28): the game takes the title question's
// answer, shuts its menu, puts up its own load screen and never changes the scene. The drive ends left_no_title.
namespace {
// Start run whose answered title never comes: until the trip step leaves kit_to_title.
void StartStuck(World& w) {
    Game& g = w.game;
    g.trip_frames = 1000000;   // (the game's own way to the title never ends)
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::Now() == Step::kit_to_title; }));
    REQUIRE(w.Until([&] { return g.drive.Phase() == 3; }, 200));
    REQUIRE(w.Until([&] { return World::Now() != Step::kit_to_title; }, 600));   // (kAnsweredMaxMs: 400 frames)
}
int SaidCount(const Game& g, std::string_view part) {
    return static_cast<int>(std::count_if(g.notices.begin(), g.notices.end(),
                                          [&](const std::string& n) { return n.find(part) != std::string::npos; }));
}
}  // namespace

TEST_CASE("fix-trial-title-answered-stuck-0144: kit_to_title: answered, no title: no second ask") {
    World w("coop_trial_trips_stuck_noask");
    Here here(w);
    Game& g = w.game;
    w.Frames(3);
    const std::size_t from = g_log_lines.size();
    StartStuck(w);
    CHECK(g.drive.End() == CoopPauseTab::ToTitleEnd::left_no_title);
    const int presses = g.presses;
    w.Frames(1000);   // 50 s: past the step's own 35 s
    CHECK(g.title_asks == 1);
    CHECK(g.presses == presses);
    CHECK(CountSince(from, "the title asked again") == 0);
    CHECK_FALSE(g.Said("no run file made"));
    CHECK_FALSE(g.Said("your story goes on"));
}

TEST_CASE("fix-trial-title-answered-stuck-0144: answered, no title: run cancelled for the session, local step title_stuck, one notice") {
    World w("coop_trial_trips_stuck_cancel");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    w.Join();
    REQUIRE(w.WeHost());
    Peer& guest = w.AddPeer("guest");
    guest.SendMe();
    w.Frames(5);
    g.trip_frames = 1000000;
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return g.drive.Phase() == 3; }));
    REQUIRE(CoopModData::Get(CoopModData::MyNumber(), CoopModData::kCoopModId, "trial_run"));   // (the guests see it)
    REQUIRE(w.Until([&] { return World::Now() != Step::kit_to_title; }, 600));
    CHECK(World::Now() == Step::title_stuck);
    CHECK(World::Run() == RS::idle);
    w.Frames(10);
    CHECK_FALSE(CoopModData::Get(CoopModData::MyNumber(), CoopModData::kCoopModId, "trial_run"));   // cleared: they leave
    CHECK_FALSE(CoopRogue::TripSafe());
    CHECK_FALSE(CoopRogue::ReviveAll());
    CHECK(SaidCount(g, "did not reach the title") == 1);
    CHECK_FALSE(g.Said("your story goes on"));
    CHECK_FALSE(g.Said("the run is cancelled"));
    w.Frames(600);   // 30 s: nothing more said, nothing asked
    CHECK(SaidCount(g, "did not reach the title") == 1);
    CHECK(g.title_asks == 1);
    CoopRogueModule::MenuStart();   // no new Start from this game: the same notice
    CHECK(World::Now() == Step::title_stuck);
    CHECK(SaidCount(g, "did not reach the title") == 2);
    CHECK(g.title_asks == 1);
    CHECK(World::Run() == RS::idle);
}

TEST_CASE("fix-trial-title-answered-stuck-0144: title_stuck: the title comes late: story folder, no trial folder") {
    World w("coop_trial_trips_stuck_late");
    Here here(w);
    Game& g = w.game;
    w.Frames(3);
    g.mark = 180;
    StartStuck(w);
    REQUIRE(World::Now() == Step::title_stuck);
    w.Frames(100);
    CHECK(World::Now() == Step::title_stuck);
    const int loads = g.loads;
    g.to_title = 0;
    g.GoTitle();   // the game's own way ends after all
    REQUIRE(w.Until([&] { return w.Home(); }));
    CHECK(std::none_of(g.mounts.begin(), g.mounts.end(), [](const fs::path& p) { return save::is_trial_dir(p); }));
    CHECK(g.mounted == g.own);
    CHECK(g.loads == loads + 1);
    CHECK(g.loaded_mark == 180);
    CHECK_FALSE(CoopSave::TrialOn());
    g.trip_frames = 4;   // and a new Start goes all the way
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::InArena(); }));
    CHECK(g.loaded_mark == 180);
}

TEST_CASE("fix-trial-title-answered-stuck-0144: guest in phase 1-2 at the host's cancel: dropped, playable") {
    World w("coop_trial_trips_stuck_guest");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    g.GoTitle();
    w.Join();
    REQUIRE(w.Until([&] { return save::is_coop_dir(g.mounted); }));
    g.Load();
    w.Frames(5);
    g.menu_never = true;   // (the pause menu cannot open: our drive waits on the way to the question)
    host.SendRun(RS::gather, 7);
    REQUIRE(w.Until([&] { return World::Now() == Step::kit_to_title; }));
    w.Frames(20);
    REQUIRE(g.drive.Phase() == 1);
    const std::size_t from = g_log_lines.size();
    host.SetValue("trial_run", {});   // the host's cancel (its title_stuck): its value cleared
    REQUIRE(w.Until([&] { return World::Now() == Step::idle; }, 40));
    w.Frames(2);
    CHECK(g.drive.Phase() == 0);
    CHECK(g.drive.End() == CoopPauseTab::ToTitleEnd::dropped);
    CHECK(g.dropped == 1);
    CHECK(World::Run() == RS::idle);
    CHECK(CountSince(from, "the host cancelled its run") == 1);
    g.menu_never = false;
    const int presses = g.presses;
    w.Frames(400);   // 20 s: playable, no title, nothing pressed for us
    CHECK(w.Home());
    CHECK_FALSE(g.title);
    CHECK(g.presses == presses);
    CHECK(save::is_coop_dir(g.mounted));
    CHECK_FALSE(g.Said("did not reach the title"));
}

// design-rehost-newer-save-0153 phase 1: a guest's played-on co-op copy is kept before a join takes it out.
namespace {
constexpr const char* kGroupGame = "0123456789abcdef";
void HostTells(const char* id) {   // (the host's game id, sent before its save)
    CoopGoldMode::OnHostSettings({proto::ModSetting{std::string(CoopGoldMode::kModId), std::string(CoopGoldMode::kGameKey), id}});
}
bool SaidKept() {
    bool said = false;
    for (std::string l = CoopSave::TakeNotice(); !l.empty(); l = CoopSave::TakeNotice()) {
        said = said || l.find("is kept on this PC") != std::string::npos;
    }
    return said;
}
// A guest of the host's game, its file loaded in the co-op folder.
void PlayAsGuest(World& w) {
    w.StartServer();
    w.AddPeer("host").save_mark = 300;
    w.game.GoTitle();
    w.Join();
    HostTells(kGroupGame);
    REQUIRE(w.Until([&] { return w.game.mounted == save::coop_dir_of(w.game.own); }));
    w.game.Load();
    REQUIRE(w.game.loaded_mark == 300);
    w.Frames(5);
}
void HostGone(World& w) {
    w.us.reset();
    w.peers.clear();
    w.server.reset();
    w.Frames(5);
}
}  // namespace

TEST_CASE("rehost-newer-save p1: a guest's played-on copy is kept at the next join, once, and said") {
    World w("coop_group_saves_guest");
    Here here(w);
    Game& g = w.game;
    const fs::path store = w.dir / "gold-race" / "group-saves";
    PlayAsGuest(w);
    const auto own_before = Tree(g.own);
    CHECK(save::load_group_tag(g.mounted)->game == kGroupGame);
    CHECK_FALSE(fs::exists(store));   // (the first join found nothing to keep)

    SUBCASE("played on: kept at the next join") {
        g.mark = 301;
        g.Autosave();
        // (the game was closed there: a new start on its own folder, nothing of the session left)
        HostGone(w);
        g.GoTitle();
        w.Frames(3);
        CHECK(g.mounted == g.own);
        SaidKept();
        w.StartServer();
        w.AddPeer("host").save_mark = 300;
        w.Join();
        HostTells(kGroupGame);
        REQUIRE(w.Until([&] { return g.mounted == save::coop_dir_of(g.own); }));
        const auto kept = save::kept_saves(store, kGroupGame);
        REQUIRE(kept.size() == 1);
        CHECK(MarkOfSlot(kept[0].dir) == 301);
        CHECK(MarkOfSlot(g.mounted / "slot_00") == 300);   // (the join goes on as before)
        CHECK(SaidKept());
    }
    SUBCASE("not played on: nothing kept, nothing said") {
        HostGone(w);
        g.GoTitle();
        w.StartServer();
        w.AddPeer("host").save_mark = 300;
        w.Join();
        HostTells(kGroupGame);
        REQUIRE(w.Until([&] { return g.mounted == save::coop_dir_of(g.own); }));
        CHECK_FALSE(fs::exists(store));
        CHECK_FALSE(SaidKept());
    }
    SUBCASE("back on the title in the session (its own Resync): kept, not said") {
        g.mark = 301;
        g.Autosave();
        SaidKept();
        g.GoTitle();
        REQUIRE(w.Until([&] { return !save::kept_saves(store, kGroupGame).empty(); }));
        w.Frames(10);
        CHECK(MarkOfSlot(save::kept_saves(store, kGroupGame)[0].dir) == 301);
        CHECK_FALSE(save::kept_saves(store, kGroupGame)[0].tag.led());
        CHECK_FALSE(SaidKept());
    }
    CHECK(Tree(g.own) == own_before);
}

TEST_CASE("rehost-newer-save p1: played on without the host, then a join with that file loaded") {
    World w("coop_group_saves_led");
    Here here(w);
    Game& g = w.game;
    const fs::path store = w.dir / "gold-race" / "group-saves";
    PlayAsGuest(w);
    const fs::path coop = g.mounted;
    HostGone(w);
    REQUIRE(save::load_group_tag(coop));
    CHECK(save::load_group_tag(coop)->led_ms.has_value());
    g.mark = 350;
    g.Autosave();
    SaidKept();
    w.StartServer();
    w.AddPeer("host").save_mark = 300;
    w.Join();
    // Kept at once: the host's older state goes into the game now, and its next autosave would be the newest slot.
    auto kept = save::kept_saves(store, kGroupGame);
    REQUIRE(kept.size() == 1);
    CHECK(kept[0].tag.led());
    CHECK(MarkOfSlot(kept[0].dir) == 350);
    CHECK(SaidKept());
    CHECK_FALSE(save::load_group_tag(coop));   // (which game this session plays is not known yet)

    SUBCASE("the same game: later copies are the group's, never in the led one's place") {
        HostTells(kGroupGame);
        w.Frames(3);
        REQUIRE(save::load_group_tag(coop));
        CHECK_FALSE(save::load_group_tag(coop)->led_ms.has_value());
        g.mark = 310;
        g.Autosave();
        g.GoTitle();
        REQUIRE(w.Until([&] { return MarkOfSlot(coop / "slot_00") == 300 && g.mounted == coop && CoopSave::HostSaveReady(); }));
        kept = save::kept_saves(store, kGroupGame);
        REQUIRE(kept.size() == 2);
        CHECK(MarkOfSlot(kept[0].dir) == 310);
        CHECK_FALSE(kept[0].tag.led());
        CHECK(MarkOfSlot(kept[1].dir) == 350);
    }
    SUBCASE("the session gone before it said its game: played on without a host again, and kept") {
        HostGone(w);
        REQUIRE(save::load_group_tag(coop));
        CHECK(save::load_group_tag(coop)->led_ms.has_value());
        g.mark = 360;
        g.Autosave();
        w.StartServer();
        w.AddPeer("host").save_mark = 300;
        w.Join();
        kept = save::kept_saves(store, kGroupGame);
        REQUIRE(kept.size() == 2);
        CHECK(MarkOfSlot(kept[0].dir) == 360);
        CHECK(kept[0].tag.led());
    }
    SUBCASE("the host's save could not be written: the slots left as they were keep their tag") {
        HostTells(kGroupGame);
        w.Frames(3);
        const auto before = save::load_group_tag(coop);
        REQUIRE(before);
        auto slot = save::read_slot(coop / "slot_00");
        REQUIRE(slot);
        slot->files.push_back({"no-such-file.sav", {1}});   // (refused at the first slot, before it is swapped in)
        CHECK(CoopSave::WriteSlotTo(coop, *slot) == save::WriteResult::failed);
        CHECK(MarkOfSlot(*save::newest_slot(coop)) == 350);
        CHECK(save::load_group_tag(coop) == before);
    }
    SUBCASE("another game: what is saved from now on is not this game's") {
        HostTells("fedcba9876543210");
        w.Frames(3);
        CHECK_FALSE(save::load_group_tag(coop));
        g.mark = 310;
        g.Autosave();
        g.GoTitle();
        REQUIRE(w.Until([&] { return MarkOfSlot(coop / "slot_00") == 300 && g.mounted == coop && CoopSave::HostSaveReady(); }));
        CHECK(save::kept_saves(store, kGroupGame).size() == 1);
        CHECK(save::kept_saves(store, "fedcba9876543210").empty());
        CHECK(save::load_group_tag(coop)->game == "fedcba9876543210");
    }
}

// With fix-own-save-host-flags-0153: a new join shares nothing with the file loaded until the title, so what is saved on
// the way there is still the kept game's, whatever game the session plays.
TEST_CASE("rehost-newer-save: joined with the co-op file loaded, played on until the title: all of it is kept") {
    World w("coop_group_saves_walk");
    Here here(w);
    Game& g = w.game;
    const fs::path store = w.dir / "gold-race" / "group-saves";
    PlayAsGuest(w);
    const fs::path coop = g.mounted;
    HostGone(w);
    g.mark = 350;
    g.Autosave();
    const auto hold = [&] {   // (as the hook asks it, each session frame)
        return CoopOwnFile::TheHold().Frame({.connected = true, .on_title = g.title});
    };
    CoopOwnFile::TheHold().NewJoin();   // (CoopPause::Join)
    w.StartServer();
    w.AddPeer("host").save_mark = 300;
    w.Join();
    CHECK(hold());
    REQUIRE(save::kept_saves(store, kGroupGame).size() == 1);
    const char* game = kGroupGame;
    SUBCASE("the same game") {}
    SUBCASE("another game") { game = "fedcba9876543210"; }
    HostTells(game);
    w.Frames(3);
    REQUIRE(save::load_group_tag(coop));
    CHECK(save::load_group_tag(coop)->game == kGroupGame);
    CHECK(save::load_group_tag(coop)->led_ms.has_value());
    g.mark = 360;
    g.Autosave();
    SUBCASE("the title: kept, then the host's save") {
        g.GoTitle();
        CHECK_FALSE(hold());
        REQUIRE(w.Until([&] { return MarkOfSlot(coop / "slot_00") == 300 && g.mounted == coop && CoopSave::HostSaveReady(); }));
        const auto kept = save::kept_saves(store, kGroupGame);
        REQUIRE(kept.size() == 2);
        CHECK(MarkOfSlot(kept[0].dir) == 360);
        CHECK(kept[0].tag.led());
        w.Frames(5);
        REQUIRE(save::load_group_tag(coop));
        CHECK(save::load_group_tag(coop)->game == game);
        CHECK_FALSE(save::load_group_tag(coop)->led_ms.has_value());
    }
    SUBCASE("the folder cannot be switched at the title: kept, and later saves are not the group's without its host") {
        g.remount_ok = false;
        g.GoTitle();
        CHECK_FALSE(hold());
        w.Frames(5);
        const auto kept = save::kept_saves(store, kGroupGame);
        REQUIRE(kept.size() == 2);
        CHECK(MarkOfSlot(kept[0].dir) == 360);
        const auto tag = save::load_group_tag(coop);
        CHECK(tag.has_value() == (std::string_view(game) == kGroupGame));
        if (tag) CHECK_FALSE(tag->led_ms.has_value());
    }
    SUBCASE("the link lost on the way: still the kept game's") {
        HostGone(w);
        REQUIRE(save::load_group_tag(coop));
        CHECK(save::load_group_tag(coop)->led_ms.has_value());
        CoopOwnFile::TheHold().NewJoin();   // (made again: a new join, CoopAutoRejoin::KeepsGame)
        g.mark = 370;
        g.Autosave();
        w.StartServer();
        w.AddPeer("host").save_mark = 300;
        w.Join();
        CHECK(hold());
        HostTells(game);
        w.Frames(3);
        REQUIRE(save::load_group_tag(coop));
        CHECK(save::load_group_tag(coop)->game == kGroupGame);
        const auto kept = save::kept_saves(store, kGroupGame);
        REQUIRE_FALSE(kept.empty());
        CHECK(MarkOfSlot(kept[0].dir) == 370);
        CHECK(kept[0].tag.led());
    }
}

TEST_CASE("rehost-newer-save p1: solo and a host of its own saves never touch the store") {
    World w("coop_group_saves_solo");
    Here here(w);
    Game& g = w.game;
    w.Frames(5);
    g.GoTitle();
    w.Frames(5);
    g.Load();
    w.Frames(5);
    g.Autosave();
    w.StartServer();
    w.Join();
    REQUIRE(w.WeHost());
    w.Frames(5);
    HostGone(w);
    g.GoTitle();
    w.Frames(5);
    CHECK_FALSE(fs::exists(w.dir / "gold-race" / "group-saves"));
    CHECK_FALSE(fs::exists(g.own / std::string(save::kGroupTagFile)));
    CHECK_FALSE(fs::exists(save::coop_dir_of(g.own)));
}

// design-rehost-newer-save-0153 phase 2: the host's own newer copy, offered against the save its load decided on.
namespace {
std::vector<std::string> SaidNow() {
    std::vector<std::string> out;
    for (std::string l = CoopSave::TakeNotice(); !l.empty(); l = CoopSave::TakeNotice()) out.push_back(l);
    return out;
}
bool Has(const std::vector<std::string>& lines, std::string_view part) {
    return std::any_of(lines.begin(), lines.end(), [&](const auto& l) { return l.find(part) != std::string::npos; });
}
// The offer on, for one test (and none of it left for the next).
struct OfferOn {
    static void Clean() {
        using namespace CoopSave;
        OfferEndLocked();
        g_hosted.clear();
        g_notices.clear(), g_offers_kept.clear(), g_offers_down.clear(), g_listing.reset(), g_taken.reset(), g_taken_loaded = false;
        g_load_stamp.reset(), g_group_new_game = false;
        g_slot_opens_seen = g_opens.n;
    }
    explicit OfferOn(bool on = true) {
        Clean();
        CoopSave::SetGroupSaveOffer(on);
        CoopSave::g_slot_opened = +[](char* buf, decltype(sizeof 0) n, int* write) -> unsigned {
            std::snprintf(buf, static_cast<std::size_t>(n), "%s", g_opens.dir.c_str());
            *write = g_opens.write ? 1 : 0;
            return g_opens.n;
        };
    }
    ~OfferOn() {
        CoopSave::g_slot_opened = nullptr;
        Clean();
        CoopSave::SetGroupSaveOffer(false);
    }
};
// The game's list on the title, as coop_title.cpp's step runs it; `listed`: it shows the new slot.
void TitleStep(World& w, CoopSave::SaveListPlaces places, bool listed = true) {
    REQUIRE(CoopSave::RestageDue());
    if (CoopSave::ImportDue()) CoopSave::ImportNewerSave(places);
    CoopSave::RestageSaveFolder();
    if (!CoopSave::SaveListAwaited()) return;
    std::vector<std::string> names;
    for (const auto& e : fs::directory_iterator(w.game.own)) names.push_back(e.path().filename().string());
    CoopSave::NoteSaveList(listed ? names : std::vector<std::string>{"slot_00"});
}
// A copy kept for the game this host plays, `after` the save it loads. The mark is its story.
save::KeptSave KeepFor(World& w, const std::string& game, std::uint32_t mark, std::chrono::minutes after) {
    const save::SaveSlot slot{{{"progress.sav", SaveWith(mark)}, {"caption.sav", Bytes(300, 9)}}};
    char name[9];
    std::snprintf(name, sizeof name, "%08x", static_cast<unsigned>(save::crc32(save::pack(slot))));
    save::KeptSave k;
    k.dir = w.dir / "gold-race" / "group-saves" / game / name;
    for (const auto& f : slot.files) WriteFile(k.dir / f.name, f.bytes);
    k.tag.game = game;
    k.tag.base = 1;
    k.tag.seeds = CoopSave::SeedsWord();
    k.tag.saved_ms = *save::slot_saved_ms(w.game.own / "slot_06") + std::chrono::milliseconds(after).count();
    const std::string text = save::group_tag_text(k.tag);
    WriteFile(k.dir / std::string(save::kGroupTagFile), Bytes(text.begin(), text.end()));
    REQUIRE(save::kept_saves(w.dir / "gold-race" / "group-saves", game).size() > 0);
    return k;
}
// Hosting, its file loaded; the id of the game it plays.
std::string HostAndLoad(World& w) {
    w.StartServer();
    w.game.GoTitle();
    w.Join();
    REQUIRE(w.WeHost());
    w.game.Load();
    w.Frames(10);
    REQUIRE(CoopGoldMode::HostsOwn());
    REQUIRE_FALSE(CoopGoldMode::RaceId().empty());
    return CoopGoldMode::RaceId();
}
}  // namespace

TEST_CASE("rehost-newer-save p2: Take puts the newer copy into a free slot, and its first load decides") {
    World w("coop_group_take");
    Here here(w);
    OfferOn on;
    Game& g = w.game;
    const std::string game = HostAndLoad(w);
    CHECK(CoopSave::NewerSaveOffer().id.empty());
    const auto kept = KeepFor(w, game, 700, std::chrono::minutes(30));
    // (looked for at a load that decides: the same file loaded again after the title)
    g.GoTitle();
    w.us.reset();
    w.Frames(5);
    SaidNow();
    w.Join();
    g.Load();
    w.Frames(10);
    REQUIRE(CoopSave::NewerSaveOffer().id == kept.dir.filename().string());
    CHECK(Has(SaidNow(), "A newer save of this game is kept on this PC"));

    const auto before = Tree(g.own);
    SUBCASE("Keep: the row goes and nothing is written") {
        CoopSave::AnswerNewerSave(CoopSave::NewerSaveOffer().id, false);
        CHECK(CoopSave::NewerSaveOffer().id.empty());
        g.GoTitle();
        w.Frames(5);
        CHECK_FALSE(CoopSave::ImportDue());
        CHECK(Tree(g.own) == before);
        CHECK(fs::exists(kept.dir));
        g.Load();
        w.Frames(10);
        CHECK(CoopSave::NewerSaveOffer().id.empty());   // (not asked again in this run)
    }
    SUBCASE("Take") {
        CoopSave::AnswerNewerSave(CoopSave::NewerSaveOffer().id, true);
        CHECK_FALSE(CoopSave::ImportDue());   // (Link is in the game)
        w.Frames(5);
        CHECK(Tree(g.own) == before);
        g.GoTitle();
        SaidNow();
        SUBCASE("written, listed, loaded") {
            TitleStep(w, {50, 50});
            REQUIRE(MarkOfSlot(g.own / "slot_07") == 700);   // (slot_06 is Master Quest's: the next of that quest)
            CHECK(Has(SaidNow(), "Load it, and the group follows"));
            CHECK(MarkOfSlot(g.own / "slot_06") == 50);
            CHECK(fs::exists(kept.dir));   // (until it is loaded)
            g.Load();   // (saved last: the newest)
            REQUIRE(g.loaded_mark == 700);
            CoopSave::PollSlotOpens();
            CHECK(CoopSave::LoadedSlotSamePlay() == std::optional(false));
            CHECK(CoopSave::LoadedSlotSamePlay() == std::optional(true));   // (once)
            CHECK_FALSE(fs::exists(kept.dir));
            w.Frames(10);
            CHECK(CoopGoldMode::RaceId() == game);   // (the same game, its records with it)
            CHECK(CoopSave::NewerSaveOffer().id.empty());
        }
        SUBCASE("saved over by the game before it was loaded: an ordinary save") {
            TitleStep(w, {50, 50});
            g.WriteSlotIn(g.own, "slot_07", 51);
            g.Load();
            REQUIRE(g.loaded_mark == 51);
            CoopSave::PollSlotOpens();
            CHECK(CoopSave::LoadedSlotSamePlay() == std::optional(true));
            CHECK(fs::exists(kept.dir));
        }
        SUBCASE("the game does not list it yet: said, and it stays") {
            TitleStep(w, {50, 50}, false);
            CHECK(MarkOfSlot(g.own / "slot_07") == 700);
            CHECK(Has(SaidNow(), "Restart the game"));
        }
        SUBCASE("no free slot: nothing written, the row is back") {
            TitleStep(w, {50, 1});
            CHECK(Tree(g.own) == before);
            CHECK(Has(SaidNow(), "no free save slot"));
            CHECK(CoopSave::NewerSaveOffer().id == kept.dir.filename().string());
        }
        SUBCASE("the session is over first: not taken, the copy stays") {
            HostGone(w);
            CHECK_FALSE(CoopSave::ImportDue());
            CHECK(Has(SaidNow(), "was not taken"));
            CHECK(Tree(g.own) == before);
            CHECK(fs::exists(kept.dir));
        }
    }
}

TEST_CASE("rehost-newer-save p2: no offer with the option off, in solo, or for a copy older than the save loaded") {
    World w("coop_group_no_offer");
    Here here(w);
    std::optional<OfferOn> on(std::in_place, false);
    Game& g = w.game;
    const auto again = [&] {
        g.GoTitle();
        w.us.reset();
        w.Frames(5);
        w.Join();
        g.Load();
        w.Frames(10);
    };
    const std::string game = HostAndLoad(w);
    const auto old = KeepFor(w, game, 600, std::chrono::minutes(-30));
    again();
    on.reset();
    on.emplace(true);
    again();
    CHECK(CoopSave::NewerSaveOffer().id.empty());   // (older)
    on.reset();
    on.emplace(false);
    KeepFor(w, game, 700, std::chrono::minutes(30));
    again();
    CHECK(CoopSave::NewerSaveOffer().id.empty());   // (off)
    on.reset();
    on.emplace(true);
    HostGone(w);
    g.GoTitle();
    w.Frames(5);
    g.Load();
    w.Frames(10);
    CHECK(CoopSave::NewerSaveOffer().id.empty());   // (solo)
    CHECK_FALSE(CoopSave::RestageDue());
}

TEST_CASE("rehost-newer-save p2: hosting after an autosave: judged against the save as it was loaded") {
    World w("coop_group_host_midgame");
    Here here(w);
    OfferOn on;
    Game& g = w.game;
    const std::string game = HostAndLoad(w);
    g.Autosave();   // (slot_01 is of this playthrough)
    w.Frames(5);
    HostGone(w);
    g.GoTitle();
    w.Frames(5);
    const auto kept = KeepFor(w, game, 700, std::chrono::minutes(30));
    g.Load();       // solo
    CoopSave::PollSlotOpens();
    w.Frames(5);
    g.next_slot = 1;
    g.stamp += std::chrono::hours(2);
    g.Autosave();   // (newer than the kept copy now)
    CoopSave::PollSlotOpens();
    w.StartServer();
    w.Join();
    REQUIRE(w.WeHost());
    w.Frames(10);
    REQUIRE(CoopGoldMode::RaceId() == game);
    CHECK(CoopSave::NewerSaveOffer().id == kept.dir.filename().string());
}

// Phase 4: Gold Skulltulas Not shared. A save told apart by its mark that holds a race: the taken Skulltulas (each key and
// its twin) and the token count.
namespace {
Bytes GoldSave(std::uint32_t mark, std::uint32_t count, const std::vector<std::size_t>& taken) {
    Story s = FullStory();
    s.ints[kStoryInt] = mark;
    s.ints[coop::host::kGoldTokenCount] = count;
    s.bools[coop::host::kGoldTokenGet] = count != 0;
    Bytes d = FakeSave(s);
    const auto put = [&](std::size_t at, std::uint32_t x) {
        for (std::size_t i = 0; i < 4; ++i) d.at(at + i) = static_cast<std::uint8_t>(x >> (8 * i));
    };
    d.resize(d.size() - 16);   // (FakeSave's pool: here the end record's pair, no pool, then the key set)
    const std::size_t pair = d.size();
    d.resize(pair + 8, 0);
    put(8, static_cast<std::uint32_t>(d.size()));
    put(pair + 4, static_cast<std::uint32_t>(d.size()));
    std::set<std::uint64_t> keys;
    for (const std::size_t i : taken) {
        const std::uint64_t k = coop::host::gold_skulltula_keys()[i];
        keys.insert(k), keys.insert(coop::host::gold_skulltula_twin(k));
    }
    for (const std::uint64_t k : keys) {
        for (int i = 0; i < 8; ++i) d.push_back(static_cast<std::uint8_t>(k >> (8 * i)));
    }
    d.insert(d.end(), 8, 0);
    return d;
}
CoopGoldMode::Race RaceIn(const fs::path& slot) {
    std::string why;
    const auto race = CoopSave::RaceOfSlot(slot, why);
    REQUIRE_MESSAGE(race.has_value(), why);
    return *race;
}
bool Took(const CoopGoldMode::Race& race, std::size_t i) {
    return race.keys.count(coop::host::gold_skulltula_keys()[i]) != 0;
}
// The slot's file changed, its time not.
void PutProgress(const fs::path& slot, const Bytes& progress) {
    const auto at = fs::last_write_time(slot / "progress.sav");
    WriteFile(slot / "progress.sav", progress);
    fs::last_write_time(slot / "progress.sav", at);
}
}  // namespace

TEST_CASE("rehost-newer-save p4: Not shared: the save taken has the host's own Skulltulas, never the other player's") {
    World w("coop_group_gold_own");
    Here here(w);
    OfferOn on;
    Game& g = w.game;
    PutProgress(g.own / "slot_06", GoldSave(50, 1, {0}));
    const std::string game = HostAndLoad(w);
    // (it also took one as a guest of its own game, after a migration)
    CoopGoldMode::Race guest;
    guest.count = 1;
    guest.keys = {coop::host::gold_skulltula_keys()[1], coop::host::gold_skulltula_twin(coop::host::gold_skulltula_keys()[1])};
    REQUIRE(CoopGoldMode::GrowRaceOf(game, guest));
    const auto keep = [&](bool own) {
        const save::SaveSlot slot{{{"progress.sav", GoldSave(700, 3, {2, 3, 4})}, {"caption.sav", Bytes(300, 9)}}};
        char name[9];
        std::snprintf(name, sizeof name, "%08x", static_cast<unsigned>(save::crc32(save::pack(slot))));
        save::GroupTag tag;
        tag.game = game;
        tag.base = 1;
        tag.seeds = CoopSave::SeedsWord();
        tag.gold_own = own;
        tag.saved_ms = *save::slot_saved_ms(g.own / "slot_06") + 1'800'000;
        const fs::path dir = w.dir / "gold-race" / "group-saves" / game / name;
        for (const auto& f : slot.files) WriteFile(dir / f.name, f.bytes);
        const std::string text = save::group_tag_text(tag);
        WriteFile(dir / std::string(save::kGroupTagFile), Bytes(text.begin(), text.end()));
    };
    const auto take = [&] {
        g.GoTitle();
        w.us.reset();
        w.Frames(5);
        w.Join();
        g.Load();
        w.Frames(10);
        REQUIRE_FALSE(CoopSave::NewerSaveOffer().id.empty());
        CoopSave::AnswerNewerSave(CoopSave::NewerSaveOffer().id, true);
        g.GoTitle();
        TitleStep(w, {50, 50});
        REQUIRE(MarkOfSlot(g.own / "slot_07") == 700);
        return RaceIn(g.own / "slot_07");
    };
    SUBCASE("Not shared: ours") {
        keep(true);
        const auto race = take();
        CHECK(race.count == 2);
        for (const std::size_t i : {0u, 1u}) CHECK(Took(race, i));
        for (const std::size_t i : {2u, 3u, 4u}) CHECK_FALSE(Took(race, i));
    }
    SUBCASE("Shared: the group's, as they are in the file") {
        keep(false);
        const auto race = take();
        CHECK(race.count == 3);
        for (const std::size_t i : {2u, 3u, 4u}) CHECK(Took(race, i));
        CHECK_FALSE(Took(race, 0));
    }
    CHECK(RaceIn(g.own / "slot_06").count == 1);
}

TEST_CASE("rehost-newer-save p4: Not shared: what a guest took after the session ended stays its own at the next join") {
    World w("coop_group_gold_alone");
    Here here(w);
    Game& g = w.game;
    PlayAsGuest(w);
    const fs::path coop = g.mounted;
    auto tag = save::load_group_tag(coop);
    REQUIRE(tag);
    bool own = true;
    SUBCASE("Not shared") {}
    SUBCASE("Shared: no race is kept") { own = false; }
    tag->gold_own = own;
    REQUIRE(save::put_group_tag(coop, *tag));
    HostGone(w);
    g.mark = 301;
    g.Autosave();
    PutProgress(*save::newest_slot(coop), GoldSave(301, 1, {5}));
    g.GoTitle();
    w.Frames(3);
    w.StartServer();
    w.AddPeer("host").save_mark = 300;
    w.Join();
    HostTells(kGroupGame);
    REQUIRE(w.Until([&] { return !save::kept_saves(w.dir / "gold-race" / "group-saves", kGroupGame).empty(); }));
    const auto race = CoopGoldMode::LoadRace(w.dir / "gold-race", kGroupGame);
    REQUIRE(race.has_value() == own);
    if (own) {
        CHECK(race->count == 1);
        CHECK(Took(*race, 5));
    }
}

TEST_CASE("rehost-newer-save p4: Not shared: a session hosted from that copy with them Shared adds nothing to our race") {
    World w("coop_group_gold_mixed");
    Here here(w);
    Game& g = w.game;
    PlayAsGuest(w);
    const fs::path coop = g.mounted;
    auto tag = save::load_group_tag(coop);
    REQUIRE(tag);
    tag->gold_own = true;
    REQUIRE(save::put_group_tag(coop, *tag));
    HostGone(w);
    g.mark = 301;
    g.Autosave();
    PutProgress(*save::newest_slot(coop), GoldSave(301, 1, {5}));   // (taken alone: ours)
    bool shared = true;
    SUBCASE("hosted Shared") {}
    SUBCASE("hosted Not shared: all of it is ours") { shared = false; }
    CoopGoldMode::SetChoice(shared ? CoopGoldMode::Mode::shared : CoopGoldMode::Mode::own);
    w.StartServer();
    w.Join();
    REQUIRE(w.WeHost());
    w.Frames(5);
    CHECK(g.mounted == coop);
    tag = save::load_group_tag(coop);
    REQUIRE(tag);
    CHECK(tag->gold_own);   // (at a Take still another player's)
    CHECK(tag->gold_mixed == shared);
    g.mark = 302;
    g.Autosave();
    PutProgress(*save::newest_slot(coop), GoldSave(302, 2, {5, 6}));   // (6: another player's, when Shared)
    HostGone(w);
    CoopGoldMode::SetChoice(CoopGoldMode::Mode::shared);
    g.GoTitle();
    w.Frames(3);
    w.StartServer();
    w.AddPeer("host").save_mark = 300;
    w.Join();
    HostTells(kGroupGame);
    const fs::path store = w.dir / "gold-race" / "group-saves";
    REQUIRE(w.Until([&] { return !save::kept_saves(store, kGroupGame).empty(); }));
    CHECK(save::kept_saves(store, kGroupGame)[0].tag.gold_mixed == shared);
    const auto race = CoopGoldMode::LoadRace(w.dir / "gold-race", kGroupGame);
    REQUIRE(race);
    CHECK(Took(*race, 5));
    CHECK(Took(*race, 6) != shared);
    CHECK(race->count == (shared ? 1 : 2));
}

TEST_CASE("rehost-newer-save p4: Keep holds in later sessions, and Ask again brings the row back") {
    World w("coop_group_keep_remembered");
    Here here(w);
    std::optional<OfferOn> on(std::in_place);
    Game& g = w.game;
    const std::string game = HostAndLoad(w);
    const auto kept = KeepFor(w, game, 700, std::chrono::minutes(30));
    const auto again = [&] {
        g.GoTitle();
        w.us.reset();
        w.Frames(5);
        SaidNow();
        w.Join();
        g.Load();
        w.Frames(10);
    };
    again();
    CHECK_FALSE(CoopSave::NewerSaveOffer().turned_down);
    CoopSave::AnswerNewerSave(CoopSave::NewerSaveOffer().id, false);
    CHECK(CoopSave::NewerSaveOffer().id.empty());
    CHECK(CoopSave::NewerSaveOffer().turned_down);
    on.reset();
    on.emplace();   // (the game was closed: only the file knows)
    again();
    CHECK(CoopSave::NewerSaveOffer().id.empty());
    CHECK(CoopSave::NewerSaveOffer().turned_down);
    CHECK_FALSE(Has(SaidNow(), "newer save"));
    CoopSave::AskNewerSaveAgain();
    CHECK(CoopSave::NewerSaveOffer().id == kept.dir.filename().string());
    CHECK_FALSE(CoopSave::NewerSaveOffer().turned_down);
    CHECK(save::load_kept_older(w.dir / "gold-race" / "group-saves").empty());
    // A newer copy than the one turned down is its own question.
    CoopSave::AnswerNewerSave(CoopSave::NewerSaveOffer().id, false);
    const auto newer = KeepFor(w, game, 701, std::chrono::minutes(40));
    again();
    CHECK(CoopSave::NewerSaveOffer().id == newer.dir.filename().string());
    CHECK(CoopSave::NewerSaveOffer().turned_down);
    HostGone(w);
    CHECK_FALSE(CoopSave::NewerSaveOffer().turned_down);   // (solo: nothing)
}

TEST_CASE("rehost-newer-save p4: nothing is offered on a server with no hosting game (the official public game)") {
    World w("coop_group_dedicated");
    Here here(w);
    OfferOn on;
    Game& g = w.game;
    const std::string game = HostAndLoad(w);
    KeepFor(w, game, 700, std::chrono::minutes(30));
    bool dedicated = true;
    SUBCASE("--dedicated") {}
    SUBCASE("another server: as a host's own") { dedicated = false; }
    HostGone(w);
    g.GoTitle();
    w.Frames(5);
    SaidNow();
    w.StartServer(dedicated);
    w.Join();
    REQUIRE(w.WeHost());
    g.Load();
    w.Frames(10);
    CHECK(w.us->no_host() == dedicated);
    CHECK(CoopSave::NewerSaveOffer().id.empty() == dedicated);
    CHECK(Has(SaidNow(), "newer save") != dedicated);
    CHECK(CoopGoldMode::GroupSaveSetting().has_value() != dedicated);
}

TEST_CASE("rehost-newer-save p4: a copy of another randomizer seed is not offered") {
    World w("coop_group_other_seed");
    Here here(w);
    OfferOn on;
    Game& g = w.game;
    const std::string game = HostAndLoad(w);
    const auto kept = KeepFor(w, game, 700, std::chrono::minutes(30));
    auto tag = *save::load_group_tag(kept.dir);
    tag.seeds = "randomizer-1:00ff";
    const std::string text = save::group_tag_text(tag);
    WriteFile(kept.dir / std::string(save::kGroupTagFile), Bytes(text.begin(), text.end()));
    g.GoTitle();
    w.us.reset();
    w.Frames(5);
    w.Join();
    g.Load();
    w.Frames(10);
    CHECK(CoopSave::NewerSaveOffer().id.empty());
    CHECK(fs::exists(kept.dir));
}

TEST_CASE("rehost-newer-save p2: a New Game on the co-op folder is not filed as the group's") {
    World w("coop_group_new_game");
    Here here(w);
    OfferOn on(false);
    PlayAsGuest(w);
    const fs::path coop = w.game.mounted;
    REQUIRE(save::load_group_tag(coop));
    w.game.GoTitle();
    REQUIRE(w.Until([&] { return CoopSave::HostSaveReady() && save::load_group_tag(coop).has_value(); }));
    w.Frames(5);
    // (New Game: Link is in the game and no slot was read)
    w.game.title = false;
    CoopSave::NoteTitle(false);
    CoopSave::NoteTitleScreen(false);
    w.game.link_in = 0;
    w.Frames(5);
    CHECK_FALSE(save::load_group_tag(coop));
    w.game.mark = 5;
    w.game.Autosave();
    CHECK(save::keep_group_save(coop, w.dir / "gold-race" / "group-saves").what == save::KeepResult::What::nothing);
}

TEST_CASE("rehost-newer-save p2: a full disk at the join never costs the played-on copy") {
    World w("coop_group_full_disk");
    Here here(w);
    Game& g = w.game;
    const fs::path store = w.dir / "gold-race" / "group-saves";
    PlayAsGuest(w);
    const fs::path coop = g.mounted;
    g.mark = 301;
    g.Autosave();
    HostGone(w);
    g.GoTitle();
    w.Frames(3);
    REQUIRE(g.mounted == g.own);
    SaidNow();
    const auto join = [&] {
        w.StartServer();
        w.AddPeer("host").save_mark = 300;
        w.Join();
        HostTells(kGroupGame);
    };
    SUBCASE("no room for a copy: moved, and the join goes on") {
        struct NoRoom {
            NoRoom() { save::fail_store_copies_for_test(true); }
            ~NoRoom() { save::fail_store_copies_for_test(false); }
        } no_room;
        join();
        REQUIRE(w.Until([&] { return g.mounted == coop; }));
        const auto kept = save::kept_saves(store, kGroupGame);
        REQUIRE(kept.size() == 1);
        CHECK(MarkOfSlot(kept[0].dir) == 301);
        CHECK(MarkOfSlot(coop / "slot_00") == 300);
    }
    SUBCASE("nor moved: it stays, the host's save is not written over it, and the player is told") {
        WriteFile(store, Bytes(1, 1));   // (a file where the store's folder goes)
        const auto before = Tree(coop);
        join();
        std::vector<std::string> said;
        REQUIRE(w.Until([&] {
            for (auto& l : SaidNow()) said.push_back(l);
            return Has(said, "Free some disk space");
        }));
        w.Frames(20);
        CHECK(Tree(coop) == before);
        CHECK(MarkOfSlot(*save::newest_slot(coop)) == 301);
        CHECK(g.mounted == g.own);
    }
}

// design-rehost-newer-save-0153 phase 3: the newer copy is on a guest's PC.
namespace {
void HostTakesSaves(const char* id) {   // (its settings: the game id, and that it takes offers)
    CoopGoldMode::OnHostSettings({proto::ModSetting{std::string(CoopGoldMode::kModId), std::string(CoopGoldMode::kGameKey), id},
                                  proto::ModSetting{std::string(CoopGoldMode::kModId), std::string(CoopGoldMode::kGroupSaveKey), "1"}});
}
save::SaveSlot OfferedSlot(std::uint32_t mark) { return {{{"progress.sav", SaveWith(mark)}, {"caption.sav", Bytes(300, 9)}}}; }
std::uint32_t Offer(Peer& p, std::uint32_t mark, std::uint32_t age_s, bool led, const std::string& game = CoopGoldMode::RaceId()) {
    static std::uint32_t id = 40;
    const auto bytes = save::pack(OfferedSlot(mark));
    proto::SaveOffer o;
    o.offer_id = ++id;
    o.game_id = save::game_number(game);
    o.age_s = age_s;
    o.total_size = static_cast<std::uint32_t>(bytes.size());
    o.crc32 = save::crc32(bytes);
    o.base_crc32 = 1;
    o.led = led;
    REQUIRE(p.client->send(proto::Message{o}));
    return o.offer_id;
}
void SendOffered(Peer& p, std::uint32_t mark, bool damaged = false) {
    static std::uint32_t transfer = 900;
    for (auto& part : save::split(save::pack(OfferedSlot(mark)), ++transfer, proto::SaveReason::offered, p.client->host_number())) {
        if (damaged) part.data.front() ^= 1;
        REQUIRE(p.client->send(proto::Message{part}));
    }
}
}  // namespace

TEST_CASE("rehost-newer-save p3: a guest's newer save: Take gets it, and it is taken as one of this PC") {
    World w("coop_group_from_guest");
    Here here(w);
    OfferOn on;
    Game& g = w.game;
    g.stamp -= std::chrono::hours(3);   // (our save is an old one)
    g.WriteSlotIn(g.own, "slot_00", 1);
    g.WriteSlotIn(g.own, "slot_06", 50);
    const std::string game = HostAndLoad(w);
    CHECK(CoopGoldMode::GroupSaveSetting().has_value());
    Peer& zelda = w.AddPeer("Zelda");
    w.Frames(5);
    SaidNow();
    const auto before = Tree(g.own);

    Offer(zelda, 700, 3600, true);
    REQUIRE(w.Until([&] { return !CoopSave::NewerSaveOffer().id.empty(); }));
    const auto row = CoopSave::NewerSaveOffer();
    CHECK(row.from == "Zelda");
    CHECK(row.id.size() == 8);
    w.Frames(2);
    CHECK(Has(SaidNow(), "Zelda has a newer save of this game (saved"));

    SUBCASE("Keep: the guest is told, nothing is written, and the same save is not asked about again") {
        CoopSave::AnswerNewerSave(row.id, false);
        REQUIRE(w.Until([&] { return !zelda.answers.empty(); }));
        CHECK(zelda.answers[0].answer == proto::SaveAnswer::keep);
        Offer(zelda, 700, 3600, true);
        w.Frames(10);
        CHECK(CoopSave::NewerSaveOffer().id.empty());
        CHECK(Tree(g.own) == before);
        // Phase 4: asked for again, it can still be taken.
        CHECK(CoopSave::NewerSaveOffer().turned_down);
        CoopSave::AskNewerSaveAgain();
        REQUIRE(CoopSave::NewerSaveOffer().id == row.id);
        CoopSave::AnswerNewerSave(row.id, true);
        REQUIRE(w.Until([&] { return zelda.answers.size() == 2; }));
        CHECK(zelda.answers[1].answer == proto::SaveAnswer::take);
    }
    SUBCASE("Take") {
        CoopSave::AnswerNewerSave(row.id, true);
        CHECK(Has(SaidNow(), "Getting Zelda's save"));
        CHECK(CoopSave::NewerSaveOffer().id.empty());
        REQUIRE(w.Until([&] { return !zelda.answers.empty(); }));
        CHECK(zelda.answers[0].answer == proto::SaveAnswer::take);
        const auto kept = [&] { return save::kept_saves(w.dir / "gold-race" / "group-saves", game); };
        SUBCASE("it comes: kept, then written on the title, and its load decides") {
            SendOffered(zelda, 700);
            REQUIRE(w.Until([&] { return !kept().empty(); }));
            CHECK(Has(SaidNow(), "Go back to the title"));
            CHECK(kept()[0].tag.led());
            CHECK(Tree(g.own) == before);
            CHECK(CoopSave::NewerSaveOffer().id.empty());
            g.GoTitle();
            TitleStep(w, {50, 50});
            REQUIRE(MarkOfSlot(g.own / "slot_07") == 700);
            CHECK(MarkOfSlot(g.own / "slot_06") == 50);
            Offer(zelda, 700, 3600, true);   // (its game came back in: the save is in the Load list already)
            w.Frames(10);
            CHECK(CoopSave::NewerSaveOffer().id.empty());
            g.Load();
            REQUIRE(g.loaded_mark == 700);
            CoopSave::PollSlotOpens();
            CHECK(CoopSave::LoadedSlotSamePlay() == std::optional(false));
            CHECK(kept().empty());
            CHECK(CoopGoldMode::RaceId() == game);
        }
        SUBCASE("damaged twice: asked once more, then said, nothing written") {
            SendOffered(zelda, 700, true);
            REQUIRE(w.Until([&] { return zelda.answers.size() == 2; }));
            SendOffered(zelda, 700, true);
            std::vector<std::string> said;
            REQUIRE(w.Until([&] {
                for (auto& l : SaidNow()) said.push_back(l);
                return Has(said, "Zelda's save did not arrive");
            }));
            CHECK(kept().empty());
            CHECK(Tree(g.own) == before);
            CHECK(CoopSave::NewerSaveOffer().id.empty());
        }
        SUBCASE("the guest leaves first") {
            w.peers.clear();
            std::vector<std::string> said;
            REQUIRE(w.Until([&] {
                for (auto& l : SaidNow()) said.push_back(l);
                return Has(said, "Zelda's save did not arrive");
            }));
            CHECK(kept().empty());
        }
    }
    SUBCASE("the guest leaves before the answer: the row goes") {
        w.peers.clear();
        REQUIRE(w.Until([&] { return CoopSave::NewerSaveOffer().id.empty(); }));
        CoopSave::AnswerNewerSave(row.id, true);
        CHECK_FALSE(CoopSave::ImportDue());
    }
}

TEST_CASE("rehost-newer-save p3: no row for an older save, another game's, or one saved while we host") {
    World w("coop_group_from_guest_no");
    Here here(w);
    OfferOn on;
    Game& g = w.game;
    g.stamp -= std::chrono::hours(3);
    g.WriteSlotIn(g.own, "slot_00", 1);
    g.WriteSlotIn(g.own, "slot_06", 50);
    HostAndLoad(w);
    Peer& zelda = w.AddPeer("Zelda");
    Peer& saria = w.AddPeer("Saria");
    w.Frames(5);
    SaidNow();
    Offer(zelda, 700, 5 * 3600, true);
    Offer(zelda, 701, 3600, true, "fedcba9876543210");
    Offer(saria, 702, 0, true);
    w.Frames(20);
    CHECK(CoopSave::NewerSaveOffer().id.empty());
    CHECK_FALSE(Has(SaidNow(), "newer save"));
    CHECK(w.server->session().stats().save_offers == 3);
}

TEST_CASE("rehost-newer-save p3: hosting again with the same file played: a guest's save of the session before is no newer") {
    World w("coop_group_host_again");
    Here here(w);
    OfferOn on;
    Game& g = w.game;
    g.stamp -= std::chrono::hours(3);
    g.WriteSlotIn(g.own, "slot_00", 1);
    g.WriteSlotIn(g.own, "slot_06", 50);
    HostAndLoad(w);
    CoopSave::g_hosting_ms = CoopSave::WallMs() - 2 * 3600'000;   // (that session ran for two hours)
    bool row = false;
    SUBCASE("the game goes on: no row") {}
    SUBCASE("the old file is loaded again: it is newer than that") { row = true; }
    if (row) g.GoTitle();
    w.us.reset();
    w.Frames(5);
    w.Join();
    REQUIRE(w.WeHost());
    if (row) g.Load();
    w.Frames(10);
    Peer& zelda = w.AddPeer("Zelda");
    SaidNow();
    Offer(zelda, 700, 1800, true);
    w.Frames(20);
    CHECK(w.server->session().stats().save_offers == 1);
    CHECK(CoopSave::NewerSaveOffer().id.empty() == !row);
    CHECK(Has(SaidNow(), "newer save") == row);
}

TEST_CASE("rehost-newer-save: a guest still on its own file offers its kept copy, and sends it when taken") {
    World w("coop_group_guest_offers_walk");
    Here here(w);
    OfferOn on;
    KeepFor(w, kGroupGame, 700, std::chrono::minutes(-30));
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    CoopOwnFile::TheHold().NewJoin();
    w.Join();
    REQUIRE(CoopOwnFile::TheHold().Frame({.connected = true}));
    w.us->set_own_file(true);   // (as the hook does while the hold is on)
    HostTakesSaves(kGroupGame);
    REQUIRE(w.Until([&] { return !host.offers.empty(); }));
    const auto& o = host.offers[0];
    REQUIRE(host.client->send(proto::Message{proto::SaveOfferAnswer{o.player_number, o.offer_id, proto::SaveAnswer::take}}));
    REQUIRE(w.Until([&] { return !host.offered_got.empty(); }));
    CHECK(host.offered_got == std::vector<std::uint32_t>{700});
    CHECK(w.game.mounted == w.game.own);
}

TEST_CASE("rehost-newer-save p3: a guest offers its kept copy to a host that takes it, and sends it when taken") {
    World w("coop_group_guest_offers");
    Here here(w);
    OfferOn on;
    Game& g = w.game;
    KeepFor(w, kGroupGame, 700, std::chrono::minutes(-30));
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    g.GoTitle();
    w.Join();
    SUBCASE("a host that does not say it takes offers gets none") {
        HostTells(kGroupGame);
        w.Frames(30);
        CHECK(host.offers.empty());
    }
    SUBCASE("another game: none") {
        HostTakesSaves("fedcba9876543210");
        w.Frames(30);
        CHECK(host.offers.empty());
    }
    SUBCASE("offered once") {
        HostTakesSaves(kGroupGame);
        REQUIRE(w.Until([&] { return !host.offers.empty(); }));
        w.Frames(20);
        REQUIRE(host.offers.size() == 1);
        const auto offer = host.offers[0];
        CHECK(offer.player_number == w.us->player_number());
        CHECK(offer.game_id == save::game_number(kGroupGame));
        CHECK(offer.crc32 == save::crc32(save::pack(OfferedSlot(700))));
        SaidNow();
        const auto answer = [&](proto::SaveAnswer a) {
            REQUIRE(host.client->send(proto::Message{proto::SaveOfferAnswer{offer.player_number, offer.offer_id, a}}));
        };
        std::vector<std::string> said;
        const auto until_said = [&](const char* line) {
            return w.Until([&] {
                for (auto& l : SaidNow()) said.push_back(l);
                return Has(said, line);
            });
        };
        SUBCASE("taken: it goes whole, and our copy stays") {
            answer(proto::SaveAnswer::take);
            REQUIRE(until_said("host took your newer save"));
            REQUIRE(w.Until([&] { return !host.offered_got.empty(); }));
            CHECK(host.offered_got == std::vector<std::uint32_t>{700});
            CHECK(save::kept_saves(w.dir / "gold-race" / "group-saves", kGroupGame).size() == 1);
        }
        SUBCASE("kept: said") {
            answer(proto::SaveAnswer::keep);
            REQUIRE(until_said("host keeps the older save"));
            CHECK(host.offered_got.empty());
        }
    }
}

// port-save-queue-rc4-0152: the newer save's messages wait in the queue too, while a save is written.
namespace {
struct SaveLockHeld {   // (by another thread, as the title's file work holds it)
    std::atomic<bool> held{false};
    std::atomic<bool> done{false};
    std::thread thread;
    SaveLockHeld() : thread([this] {
        std::lock_guard lock(CoopSave::g_mutex);
        held = true;
        while (!done) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }) {
        while (!held) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ~SaveLockHeld() { Release(); }
    void Release() {
        done = true;
        if (thread.joinable()) thread.join();
    }
};
// The session's part of a frame: all that goes on while the lock is held.
void BusyFrame(World& w) {
    w.server->service(1);
    for (auto& p : w.peers) p->Step();
    w.us->service(0);
    while (auto e = w.us->next_event()) CoopSave::OnEvent(*e, *w.us);
    CoopSave::OnFrame(*w.us, false, false);
}
void BusyUntil(World& w, const std::function<bool()>& done) {
    for (int i = 0; i < 4000 && !done(); ++i) BusyFrame(w);
    REQUIRE(done());
}
template <typename T>
std::size_t Queued() {
    return static_cast<std::size_t>(std::count_if(CoopSave::g_heard.begin(), CoopSave::g_heard.end(), [](const auto& h) {
        return std::holds_alternative<T>(h.what);
    }));
}
void Tell(World& w, net::EventKind kind) {
    net::Event e;
    e.kind = kind;
    CoopSave::OnEvent(e, *w.us);
}
}  // namespace

TEST_CASE("port-save-queue-rc4-0152: the host: a guest's newer save while another save is written, and the session's end") {
    World w("coop_queue_offer_host");
    Here here(w);
    OfferOn on;
    Game& g = w.game;
    g.stamp -= std::chrono::hours(3);
    g.WriteSlotIn(g.own, "slot_00", 1);
    g.WriteSlotIn(g.own, "slot_06", 50);
    const std::string game = HostAndLoad(w);
    Peer& zelda = w.AddPeer("Zelda");
    w.Frames(5);
    SaidNow();
    const auto before = Tree(g.own);
    const auto kept = [&] { return save::kept_saves(w.dir / "gold-race" / "group-saves", game); };
    SaveLockHeld busy;
    Offer(zelda, 700, 3600, true);
    BusyUntil(w, [&] { return Queued<proto::SaveOffer>() == 1; });

    SUBCASE("the offer is a row at the next free frame, its age counted from when it came") {
        const std::int64_t came = CoopSave::g_heard.back().at_wall_ms;
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        busy.Release();
        w.Frame();
        CHECK(CoopSave::NewerSaveOffer().from == "Zelda");
        REQUIRE(CoopSave::g_offers.size() == 1);
        CHECK(CoopSave::g_offers[0].save.tag.saved_ms == came - 3600'000);
    }
    SUBCASE("its player left meanwhile: no row") {
        w.peers.clear();
        BusyUntil(w, [&] { return Queued<CoopSave::PlayerLeft>() == 1; });
        busy.Release();
        w.Frame();
        CHECK(CoopSave::NewerSaveOffer().id.empty());
        CHECK(CoopSave::g_book.rows({}, game, {}, "", 0).empty());
    }
    SUBCASE("the session ended before a frame: nothing of it is left for the next one") {
        Tell(w, net::EventKind::disconnected);
        SUBCASE("the same client is back in") { Tell(w, net::EventKind::reconnected); }
        SUBCASE("a new session at the same address") { Tell(w, net::EventKind::welcomed); }
        busy.Release();
        w.Frame();
        CHECK(CoopSave::NewerSaveOffer().id.empty());
    }
    SUBCASE("left, no session: the queue is empty") {
        busy.Release();
        w.us.reset();
        w.Frame();
        CHECK(CoopSave::g_heard.empty());
        CHECK(CoopSave::NewerSaveOffer().id.empty());
    }
    SUBCASE("a queue that is full loses parts, never the offer") {
        net::Event part;
        part.kind = net::EventKind::message;
        part.message = proto::SavePart{};
        for (std::size_t i = 0; i < CoopSave::kMaxHeard + 5; ++i) CoopSave::OnEvent(part, *w.us);
        CHECK(CoopSave::g_heard.size() == CoopSave::kMaxHeard);
        CHECK(Queued<proto::SaveOffer>() == 1);
        CoopSave::g_heard.clear();
    }
    SUBCASE("taken") {
        busy.Release();
        w.Frame();
        CoopSave::AnswerNewerSave(CoopSave::NewerSaveOffer().id, true);
        REQUIRE(w.Until([&] { return !zelda.answers.empty(); }));
        SaidNow();
        SaveLockHeld again;
        SendOffered(zelda, 700);
        const auto parts = save::split(save::pack(OfferedSlot(700)), 1, proto::SaveReason::offered, 1).size();
        BusyUntil(w, [&] { return Queued<proto::SavePart>() == parts; });
        CHECK(kept().empty());
        SUBCASE("its parts are whole at the next free frame, and it is written on the title into a free slot") {
            again.Release();
            w.Frame();
            REQUIRE(kept().size() == 1);
            CHECK(Tree(g.own) == before);
            g.GoTitle();
            TitleStep(w, {50, 50});
            CHECK(MarkOfSlot(g.own / "slot_07") == 700);
            CHECK(MarkOfSlot(g.own / "slot_06") == 50);
            CHECK(MarkOfSlot(g.own / "slot_00") == 1);
        }
        SUBCASE("we do not host any more when it is in: kept on this PC, not taken, no save of ours touched") {
            Tell(w, net::EventKind::disconnected);
            again.Release();
            w.Frame();
            CHECK(kept().size() == 1);
            CHECK_FALSE(CoopSave::g_take);
            CHECK_FALSE(CoopSave::ImportDue());
            CHECK(Has(SaidNow(), "The newer save was not taken"));
            CHECK(Tree(g.own) == before);
        }
        SUBCASE("left before a frame took them: nothing kept, nothing written, said") {
            again.Release();
            w.us.reset();
            w.Frame();
            CHECK(kept().empty());
            CHECK(CoopSave::g_heard.empty());
            CHECK(Has(SaidNow(), "The newer save was not taken"));
            CHECK(Tree(g.own) == before);
            w.server.reset();
            w.StartServer();
            w.Join();
            w.Frames(5);
            CHECK(kept().empty());
            CHECK_FALSE(CoopSave::g_book.getting());
            CHECK(Tree(g.own) == before);
        }
    }
}

TEST_CASE("port-save-queue-rc4-0152: a guest: the host takes its newer save while a save is written, and a host change") {
    World w("coop_queue_offer_guest");
    Here here(w);
    OfferOn on;
    KeepFor(w, kGroupGame, 700, std::chrono::minutes(-30));
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    w.game.GoTitle();
    w.Join();
    HostTakesSaves(kGroupGame);
    REQUIRE(w.Until([&] { return !host.offers.empty(); }));
    const auto offer = host.offers[0];
    SaveLockHeld busy;
    REQUIRE(host.client->send(proto::Message{proto::SaveOfferAnswer{offer.player_number, offer.offer_id, proto::SaveAnswer::take}}));
    BusyUntil(w, [&] { return Queued<proto::SaveOfferAnswer>() == 1; });
    SUBCASE("sent once the lock is free") {
        busy.Release();
        REQUIRE(w.Until([&] { return !host.offered_got.empty(); }));
        CHECK(host.offered_got == std::vector<std::uint32_t>{700});
    }
    SUBCASE("our connection dropped and came back before a frame: that answer was the old one's, it is offered again") {
        Tell(w, net::EventKind::disconnected);
        Tell(w, net::EventKind::reconnected);
        busy.Release();
        REQUIRE(w.Until([&] { return host.offers.size() == 2; }));
        w.Frames(10);
        CHECK(host.offered_got.empty());
    }
    SUBCASE("the host left and we host now: nothing is sent, our copy stays") {
        w.peers.clear();
        BusyUntil(w, [&] { return w.us->is_host(); });
        busy.Release();
        w.Frame();
        CHECK(CoopSave::g_offer_outbox.empty());
        CHECK(CoopSave::g_offer_sent.empty());
        CHECK(save::kept_saves(w.dir / "gold-race" / "group-saves", kGroupGame).size() == 1);
    }
}

TEST_CASE("port-save-queue-rc4-0152: a guest: the host's next save comes while the save lock is busy: written once, or never") {
    World w("coop_queue_host_save");
    Here here(w);
    Game& g = w.game;
    const auto own_before = Tree(g.own);
    w.StartServer();
    Peer& host = w.AddPeer("host");
    host.save_mark = 300;
    g.GoTitle();
    w.Join();
    REQUIRE(w.Until([&] { return save::is_coop_dir(g.mounted); }));
    const fs::path coop = g.mounted;
    const auto mark = [&] {
        const auto slot = save::newest_slot(coop);
        return slot ? MarkOfSlot(*slot) : 0u;
    };
    REQUIRE(mark() == 300);
    const auto coop_before = Tree(coop);
    const auto coop_mounts = [&] { return std::count(g.mounts.begin(), g.mounts.end(), coop); };
    const auto mounts = coop_mounts();
    host.save_mark = 301;
    const save::SaveSlot next{{{"progress.sav", SaveWith(301)}, {"caption.sav", Bytes(300, 1)}}};
    const auto parts = save::split(save::pack(next), 1, proto::SaveReason::host_load, 0).size();
    SaveLockHeld busy;
    host.SendSave(proto::SaveReason::host_load, w.us->player_number());
    BusyUntil(w, [&] { return Queued<proto::SavePart>() == parts; });
    CHECK(Tree(coop) == coop_before);
    SUBCASE("written and mounted once when the lock is free") {
        busy.Release();
        w.Frames(20);
        CHECK(mark() == 301);
        CHECK(g.mounted == coop);
        CHECK(coop_mounts() == mounts + 1);
    }
    SUBCASE("a new session began before a frame: the last one's save is not written into it") {
        Tell(w, net::EventKind::disconnected);
        Tell(w, net::EventKind::welcomed);
        busy.Release();
        w.Frames(20);
        CHECK(Tree(coop) == coop_before);
        CHECK(coop_mounts() == mounts);
    }
    SUBCASE("we left before a frame: not written, back on our own saves") {
        busy.Release();
        w.us.reset();
        w.Frames(20);
        CHECK(Tree(coop) == coop_before);
        CHECK(g.mounted == g.own);
    }
    CHECK(Tree(g.own) == own_before);
}

TEST_CASE("design-trial-six-merge-0153: solo, a feature hears the first wave and the run's end, and nothing is sent") {
    World w("coop_trial_trips_features_solo");
    Here here(w);
    w.Frames(3);
    g_feature_calls.clear();
    g_feature_body = {1, 2};
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::Run() == RS::waves; }));
    w.Frames(3);
    CHECK(g_feature_calls == std::vector<std::string>{"wave 1"});
    CHECK_FALSE(CoopModData::Get(0, CoopRogueWire::kModId, CoopRogueWire::kChestKey));
    CoopRogueModule::MenuEnd();
    REQUIRE(w.Until([&] { return w.Home(); }, 1400));
    w.Frames(3);
    CHECK(g_feature_calls.back() == "end");
    CHECK(std::count(g_feature_calls.begin(), g_feature_calls.end(), "end") == 1);
    g_feature_body.clear();
}

TEST_CASE("design-trial-six-merge-0153: the host's feature value is in the session for the run, away while an older game is in it") {
    World w("coop_trial_trips_features_host");
    Here here(w);
    Game& g = w.game;
    w.StartServer();
    w.Join();
    REQUIRE(w.WeHost());
    w.Frames(5);
    g_feature_calls.clear();
    g_feature_body = {1, 2};
    const auto value = [] { return CoopModData::Get(0, CoopRogueWire::kModId, CoopRogueWire::kChestKey); };
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::Run() == RS::waves; }));
    w.Frames(5);
    REQUIRE(value());
    CHECK(*value() == CoopRogueWire::Pack(CoopRogueModule::g_run.Now(0).run_id, g_feature_body));
    // 0.15.1's trial_me: 8 bytes, version 1. On its way (and waiting in the arena, where it says so too): no props.
    Peer& old = w.AddPeer("old");
    old.SetValue("trial_me", {1, static_cast<std::uint8_t>(CoopRogue::Phase::travelling), 0, 0, 0, 0, 0, 0});
    w.Frames(60);
    CHECK_FALSE(value());
    CHECK(Logged("run: no shrine, chest or pot while an older game is in the run (old)"));
    old.SetValue("trial_me", {1, static_cast<std::uint8_t>(CoopRogue::Phase::idle), 0, 0, 0, 0, 0, 0});
    w.Frames(60);
    CHECK(value());
    CoopRogueModule::MenuEnd();
    REQUIRE(w.Until([&] { return w.Home(); }, 1400));
    w.Frames(5);
    CHECK_FALSE(value());   // (cleared with trial_run)
    CHECK(g_feature_calls.back() == "end");
    // ... and Start is grey while he is here.
    w.Frames(400);
    CHECK(CoopRogueModule::MenuState().problem == "old needs the update.");
    old.SetValue("trial_me", CoopRogue::PackMe({}));
    w.Frames(400);
    CHECK(CoopRogueModule::MenuState().problem.empty());
    CHECK_FALSE(g.title);
    g_feature_body.clear();
}

TEST_CASE("fix-menu-step-stall-0152: the menu's Start row learns of a folder with no save from the worker's look") {
    World w("coop_trial_trips_menu_look");
    const auto problem = [] {   // (the page's refreshes: one asks, a later one has the answer)
        for (int i = 0; i < 2; ++i) {
            CoopRogueModule::g_problem_at = 0;
            CoopRogueModule::MenuState();
            while (!CoopRogueModule::StoryLooks().Idle()) std::this_thread::yield();
        }
        CoopRogueModule::g_problem_at = 0;
        return CoopRogueModule::MenuState().problem;
    };
    const std::string with_file = problem();
    fs::remove_all(w.game.own / "slot_00");
    fs::remove_all(w.game.own / "slot_06");
    const std::string none = problem();
    CHECK(none != with_file);
    CHECK_FALSE(none.empty());
}

TEST_CASE("design-trial-feats-0153: solo: the run's own kills by kind, its elites and its boss wave count") {
    World w("coop_trial_trips_feat_kills");
    Here here(w);
    Game& g = w.game;
    const fs::path file = g.own.parent_path() / "coop-trial-records.txt";
    w.Frames(3);
    CoopRogueModule::MenuStart();
    REQUIRE(w.Until([&] { return World::Run() == RS::waves; }));
    w.Frames(10);
    const auto wave = static_cast<std::uint16_t>(CoopRogueModule::RunNow()->info.wave);
    CoopRogueDirector::PostKill({0, false, wave, 1});   // (Stalchildren)
    CoopRogueDirector::PostKill({0, true, wave, 1});
    CoopRogueDirector::PostKill({static_cast<std::uint8_t>(CoopRogueWaves::kBossIndex0 + 1), false, wave, 1});
    w.Frames(40);
    CHECK(FeatNow(12).have == 2);
    CHECK(FeatNow(14).have == 1);
    CHECK(FeatNow(15).have == 1);
    CHECK(FeatNow(5).have == 3);
    CoopRogueModule::MenuEnd();
    REQUIRE(w.Until([&] { return w.Home(); }));
    CHECK(TextOf(file).find("feat1 12 2 -") != std::string::npos);
    CHECK(TextOf(file).find("feat1 15 1 -") != std::string::npos);
}
