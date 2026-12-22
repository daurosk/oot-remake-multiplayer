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
#include "coop_own_record.h"
#include "coop_pause_tab.h"
#include "coop_race_mode.h"
#include "coop_rogue_arena.h"
#include "coop_rogue_director.h"
#include "coop_rogue_elite.h"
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
    void Step() {
        client->service(0);
        while (auto e = client->next_event()) {
            if (e->kind != net::EventKind::message) continue;
            if (const auto* ask = std::get_if<proto::SaveAsk>(&e->message); ask != nullptr && client->is_host()) {
                SendSave(proto::SaveReason::join, ask->player_number);
            }
            if (const auto* part = std::get_if<proto::SavePart>(&e->message)) {
                if (assembler.add(*part, client->host_number()) == save::Assembler::Result::complete) {
                    const auto slot = save::unpack(assembler.take());
                    got.push_back(slot ? MarkOf(slot->files.front().bytes) : 0);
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
            g_race_dir.clear(), g_playthroughs.reset(), g_playthrough_slot.reset(), g_playthrough_new = false;
            ResetTrip();
            NoteTitleScreen(false);
        }
        {
            using namespace CoopRogueModule;
            g_state = State{}, g_run = CoopRogue::Run{}, g_in_arena = false, g_said_state = RS::idle;
            g_busy = false, g_base = Base{}, g_problem_at = 0, g_done_run_id = 0, g_me_set = false, g_poll_at = 0;
            g_view_on = false, g_view.reset(), g_local_frames = 0, g_local_since = 0;
            g_other_host = false, g_other_host_at = 0, g_run_host = 0;
            g_waiting = false, g_arrived_wave = 0, g_ours_run_id = 0, g_late_run_id = 0, g_late_said = 0, g_late_wave = 0;
        }
        CoopRogue::SetRunOn(false, false);
        CoopRogue::SetFlagsLocal(false);
        CoopRogue::SetTripSafe(false);
        CoopRogue::SetReviveAll(false);
        CoopModData::Frame(nullptr, 0);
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
    void StartServer() {
        coop::server::ServerOptions o;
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
bool CoopObjects::AskRoguePullBack() { return false; }
bool CoopPauseTab::GameMenuUp() noexcept { return g_game->menu; }
void CoopPauseTab::ToTitle() noexcept {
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
    late.SetValue("trial_me", CoopRogue::PackMe(me));
    w.Frames(60);
    CHECK(Banners(g, "late joined the run.") == 1);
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
