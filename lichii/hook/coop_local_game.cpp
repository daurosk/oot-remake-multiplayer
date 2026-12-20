// SPDX-License-Identifier: GPL-3.0-or-later
// Local co-op's game side (coop_local_game.h).
#include "coop_local_game.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <utility>

#include "coop_native_player.h"
#include "coop_player_input.h"
#include "coop_seen.h"

namespace CoopLocalGame {

bool Game::Supported() const {
    return deps_.pads && deps_.take && deps_.slots && deps_.read && deps_.wraps && deps_.wraps();
}

std::vector<CoopLocal::Device> Game::Devices() const {
    std::vector<CoopLocal::Device> out;
    out.push_back({kKeyboardSlot, "Keyboard and mouse", true});
    if (deps_.pads)
        for (const Pad& pad : deps_.pads()) out.push_back({pad.slot, pad.name.empty() ? "Controller" : pad.name, false});
    return out;
}

bool Game::InPlay() const { return facts_.game && facts_.position.has_value(); }

std::optional<Pad> Game::FindPad(int slot) const {
    if (!deps_.pads) return std::nullopt;
    for (const Pad& pad : deps_.pads())
        if (pad.slot == slot) return pad;
    return std::nullopt;
}

bool Game::TakePad(int player, int slot) {
    Extra& e = extra_[Index(player)];
    const std::optional<Pad> pad = FindPad(slot);
    if (!pad || !deps_.take(pad->slot, pad->serial, NpadFor(player))) {
        Say("player " + std::to_string(player + 1) + ": controller " + std::to_string(slot) + " could not be taken");
        return false;
    }
    e.device = slot;
    e.serial = pad->serial;
    e.pad = pad->name;
    e.lost = false;
    pad_proof_[Index(player)].Pick();   // (a new pick: its proof line again)
    pad_redirected_[Index(player)].store(false, std::memory_order_relaxed);
    e.known.clear();
    for (const Pad& p : deps_.pads()) e.known.push_back(p.serial);
    Say("player " + std::to_string(player + 1) + " plays with \"" + pad->name + "\" (Npad No." +
        std::to_string(NpadFor(player) + 1) + ")");
    return true;
}

void Game::GivePad(int player) {
    Extra& e = extra_[Index(player)];
    if (e.device >= 0 && e.device != kKeyboardSlot) deps_.take(e.device, e.serial, 0);
    e.device = -1;
    e.serial = 0;
    e.pad.clear();
    e.lost = false;
}

bool Game::Add(int player, const CoopLocal::Seat& seat) {
    if (player < 1 || player > CoopLocalInput::kMostExtra || !Supported()) return false;
    if (seat.device == kKeyboardSlot) {
        Say("player " + std::to_string(player + 1) + " needs a controller: the keyboard stays player 1's");
        return false;
    }
    if (!TakePad(player, seat.device)) return false;
    Extra& e = extra_[Index(player)];
    e.wanted = true;
    e.asked = seat.device;
    e.name = seat.name.empty() ? "Player " + std::to_string(player + 1) : seat.name;
    e.color = seat.color;
    return true;
}

std::uint64_t Game::ActorOf(int player) const {
    const std::uint8_t number = LocalNumber(player);
    for (const auto& slot : deps_.slots())
        if (slot.number == number && slot.phase == CoopPuppet::Phase::live) return slot.actor;
    return 0;
}

CoopLocal::Game::Made Game::Added(int player) {
    if (player < 1 || player > CoopLocalInput::kMostExtra || !extra_[Index(player)].wanted) return Made::No;
    const std::uint64_t actor = ActorOf(player);
    players_.Set(player, actor);
    if (actor == 0) return Made::Pending;
    Say("player " + std::to_string(player + 1) + " is the game's own Player at " + std::to_string(actor));
    return Made::Yes;
}

bool Game::Remove(int player) {
    if (player < 1 || player > CoopLocalInput::kMostExtra) return true;
    Extra& e = extra_[Index(player)];
    if (e.wanted) {
        e.wanted = false;
        GivePad(player);
        players_.Set(player, 0);
    }
    // Gone once the Director has deleted it (its target is no longer planned).
    const std::uint8_t number = LocalNumber(player);
    for (const auto& slot : deps_.slots())
        if (slot.number == number && (slot.phase == CoopPuppet::Phase::creating || slot.phase == CoopPuppet::Phase::live ||
                                      slot.phase == CoopPuppet::Phase::deleting))
            return false;
    return true;
}

void Game::Apply(const CoopLocal::Status& status) {
    for (int k = 1; k <= CoopLocalInput::kMostExtra; k++) {
        Extra& e = extra_[Index(k)];
        if (k >= status.players || !e.wanted) continue;
        const CoopLocal::Seat& seat = status.seat[static_cast<std::size_t>(k)];
        e.color = seat.color;
        // Only a new pick takes a pad: e.device follows the pad's place, which moves when an earlier pad leaves.
        if (seat.device != e.asked && seat.device != kKeyboardSlot) {
            e.asked = seat.device;
            GivePad(k);
            TakePad(k, seat.device);
        }
    }
    // The views follow the players and the split (step 3a: player 1's view; status.scale is for the views' render size).
    want_.players = status.state == CoopLocal::State::On ? status.players : 0;
    want_.split = status.split;
}

bool Game::HasSeats() const {
    for (const Extra& e : extra_) {
        if (e.wanted) return true;
    }
    return false;
}

std::vector<SeatNow> Game::Seats() const {
    std::vector<SeatNow> out;
    for (int k = 1; k <= CoopLocalInput::kMostExtra; k++) {
        const Extra& e = extra_[Index(k)];
        if (e.wanted) out.push_back({k, ActorOf(k), e.name, e.color});
    }
    return out;
}

// A seat keeps its pad by the pad's opening (serial), never by its place in SDL's list: the place moves when an
// earlier pad leaves, and a pad that comes back is a new opening at whatever place is free. So: its serial at any
// place = its pad (the place is followed, nothing taken). Its serial gone = lost; then only an opening never seen
// while it had its pad, with the same name and in nobody's Npad, is taken: its own pad back, never a pad that was
// already there (player 1's, which Hookshot keeps in its merged pad).
void Game::Follow(int k, const std::vector<Pad>& pads) {
    Extra& e = extra_[Index(k)];
    if (!e.wanted || e.device < 0 || e.device == kKeyboardSlot) return;
    const std::string who = "player " + std::to_string(k + 1) + "'s controller";
    for (const Pad& pad : pads) {
        if (pad.serial == 0 || pad.serial != e.serial) continue;
        e.device = pad.slot;
        e.lost = false;
        e.known.clear();
        for (const Pad& p : pads) e.known.push_back(p.serial);
        if (pad.npad == NpadFor(k)) {
            e.retake_failed = false;
            return;
        }
        // (Hookshot let it go: take it back, said once while it fails)
        const bool ok = deps_.take(pad.slot, pad.serial, NpadFor(k));
        if (ok) Say(who + " was given back to player 1: taken again");
        else if (!e.retake_failed) Say(who + " could not be taken again; trying each frame");
        e.retake_failed = !ok;
        return;
    }
    if (!e.lost) {
        e.lost = true;
        Say(who + " (\"" + e.pad + "\") is gone: waiting for it to come back");
    }
    for (const Pad& pad : pads) {
        const bool fresh = std::find(e.known.begin(), e.known.end(), pad.serial) == e.known.end();
        if (pad.serial == 0 || !fresh || pad.npad != 0 || pad.name != e.pad) continue;
        if (deps_.take(pad.slot, pad.serial, NpadFor(k))) {
            e.device = pad.slot;
            e.serial = pad.serial;
            e.lost = false;
            e.known.clear();
            for (const Pad& p : pads) e.known.push_back(p.serial);
            e.retake_failed = false;
            Say(who + " came back: taken again");
        } else if (!e.retake_failed) {
            e.retake_failed = true;
            Say(who + " came back but could not be taken; trying each frame");
        }
        return;
    }
}

void Game::See(const Facts& facts) {
    facts_ = facts;
    const std::vector<Pad> pads = deps_.pads ? deps_.pads() : std::vector<Pad>{};
    for (int k = 1; k <= CoopLocalInput::kMostExtra; k++) Follow(k, pads);
    {
        std::lock_guard lock(split_mutex_);
        if (split_pending_) {
            split_views_ = split_pending_->first;
            others_.Use(std::move(split_pending_->second));
            split_pending_.reset();
        }
    }
    // Split screen with a layer per player: split always (the title and loads too), so no extra layer ever draws over
    // player 1's whole picture.
    if (deps_.write && (facts.game || others_.Any())) {
        CoopLocalView::Want want = want_;
        if (CoopLocalLayout::ValidCount(forced_views_) && forced_views_ >= 2) want.players = forced_views_;
        if (others_.Any()) want.players = split_views_;
        views_.Step(want);
        if (others_.Any() && views_.Whole()) {
            std::vector<std::optional<CoopLocalView::Body>> bodies;
            for (std::size_t i = 0; i < others_.Count(); i++) {
                const int k = static_cast<int>(i) + 1;
                const std::uint64_t actor =
                    k <= CoopLocalInput::kMostExtra && extra_[Index(k)].wanted && facts.game ? ActorOf(k) : 0;
                CoopLocalView::Body b;
                namespace pa = CoopPuppet::addr;
                if (actor && deps_.read(actor + pa::kActorPosition, b.at.data(), sizeof b.at) &&
                    deps_.read(actor + pa::kActorRotation, b.rotation.data(), sizeof b.rotation))
                    bodies.push_back(b);
                else
                    bodies.push_back(std::nullopt);
            }
            others_.Step(split_views_, want.split, *views_.Whole(), bodies);
        }
    }
    // A scene change deletes and makes the Players again: the wraps follow the new actor.
    for (int k = 1; k <= CoopLocalInput::kMostExtra; k++) {
        const std::uint64_t actor = extra_[Index(k)].wanted ? ActorOf(k) : 0;
        players_.Set(k, actor);
        // The proof that pad k drives player k (no seats: nothing read, nothing said).
        PadProof& proof = pad_proof_[Index(k)];
        if (proof.Actor(facts.game ? actor : 0)) pad_redirected_[Index(k)].store(false, std::memory_order_relaxed);
        if (actor == 0 || !facts.game) continue;
        CoopPuppet::Vec3 at{};
        const bool read = deps_.read(actor + CoopPuppet::addr::kActorPosition, at.data(), sizeof at);
        if (proof.Saw(read ? std::optional<CoopPuppet::Vec3>(at) : std::nullopt,
                      pad_redirected_[Index(k)].load(std::memory_order_relaxed)) &&
            deps_.log)
            deps_.log(CoopSeen::LocalPad(k + 1, static_cast<int>(CoopLocalInput::ControllerFor(k))));
    }
}

void Game::AddTargets(CoopPuppet::Input& input) const {
    if (!facts_.position) return;
    for (int k = 1; k <= CoopLocalInput::kMostExtra; k++) {
        const Extra& e = extra_[Index(k)];
        if (!e.wanted) continue;
        CoopPuppet::Target t;
        t.number = LocalNumber(k);
        t.actor = CoopNativePlayer::ActorFor(facts_.adult);
        const CoopPuppet::Vec3& beside = kBeside[Index(k)];
        // Only where it is made: after that the game's player code moves it.
        t.position = {(*facts_.position)[0] + beside[0], (*facts_.position)[1] + beside[1],
                      (*facts_.position)[2] + beside[2]};
        t.color = e.color ? e.color : coop::protocol::slot_color(t.number);
        t.why = "local player";
        input.targets.push_back(std::move(t));
    }
}

std::uint64_t Game::ReadingActor(std::uint64_t node) const {
    // An AI node's Player: [[[node+8]+8]+0x1f0] (the node in the caller's x19).
    namespace a = CoopPlayerInput::addr;
    std::uint64_t owner = 0, holder = 0, actor = 0;
    if (deps_.read(node + a::kNodeOwner, &owner, 8) && owner && deps_.read(owner + a::kOwnerHolder, &holder, 8) &&
        holder && deps_.read(holder + a::kHolderActor, &actor, 8))
        return actor;
    return 0;
}

bool Game::HasController(std::uint64_t manager, std::uint32_t index) const {
    std::uint64_t controller = 0;
    return manager != 0 && deps_.read(manager + CoopLocalInput::ControllerSlot(index), &controller, 8) &&
           controller != 0;
}

void Game::SayNoController(int player) const {
    if (!no_controller_said_[Index(player)].exchange(true))
        Say("player " + std::to_string(player + 1) + ": the game has no controller " +
            std::to_string(CoopLocalInput::ControllerFor(player)) + ", so that Link gets no input");
}

void Game::PadRead(int player) const {
    if (player < 1 || player > CoopLocalInput::kMostExtra) return;
    std::atomic<bool>& redirected = pad_redirected_[Index(player)];
    if (redirected.load(std::memory_order_relaxed) || !deps_.main_base) return;   // (once: then no reads)
    std::uint64_t manager = 0;
    deps_.read(deps_.main_base() + CoopLocalInput::addr::kControllerManager, &manager, 8);
    // (the pad site gives a missing controller's Player a still pad: that is not its pad)
    if (HasController(manager, CoopLocalInput::ControllerFor(player))) redirected.store(true, std::memory_order_relaxed);
}

std::uint64_t Game::HeldButtons(int player) const {
    if (player < 1 || player > CoopLocalInput::kMostExtra || !deps_.main_base || !deps_.read) return 0;
    std::uint64_t manager = 0, controller = 0;
    std::uint32_t held = 0;
    if (!deps_.read(deps_.main_base() + CoopLocalInput::addr::kControllerManager, &manager, 8) || manager == 0 ||
        !deps_.read(manager + CoopLocalInput::ControllerSlot(CoopLocalInput::ControllerFor(player)), &controller, 8) ||
        controller == 0 || !deps_.read(controller + CoopPlayerInput::addr::kPadHeld, &held, sizeof held))
        return 0;
    return NpadOfHeld(held);
}

void Game::SetStill(int player, bool still) {
    if (player < 1 || player > CoopLocalInput::kMostExtra) return;
    if (still_[Index(player)].exchange(still, std::memory_order_relaxed) != still)
        Say("player " + std::to_string(player + 1) + (still ? ": down in the run: its Link gets no input until it is up"
                                                             : ": up: its pad drives its Link again"));
}

int Game::Wrap(std::uint32_t id, int phase, std::uint64_t* x) const {
    thread_local CoopLocalInput::Thread thread;
    thread_local bool held_off = false;   // (wrap 18: this call was answered "input off")
    if (id == CoopPlayerInput::kWrapInputOff) {
        // Whether the Player's input is off; both callers skip their read when it is. An extra player's Player
        // whose controller the game does not have is off: it never reads player 1's pad.
        if (phase == 1) {
            if (std::exchange(held_off, false)) x[0] = 1;
            return 0;
        }
        const int player = players_.Any() ? players_.Of(ReadingActor(x[19])) : 0;
        if (player == 0) return 0;
        if (still_[Index(player)].load(std::memory_order_relaxed)) {
            held_off = true;   // (design-trial-seats-0145 S1: downed in a run: its Link stays where it lies)
            return 1;
        }
        if (!deps_.main_base) return 0;
        std::uint64_t manager = 0;
        deps_.read(deps_.main_base() + CoopLocalInput::addr::kControllerManager, &manager, 8);
        if (HasController(manager, CoopLocalInput::ControllerFor(player))) return 0;
        SayNoController(player);
        held_off = true;
        return 1;   // (the game's check is not run; phase 1 answers 1)
    }
    if (id == CoopPlayerInput::kWrapButtons || id == CoopPlayerInput::kWrapSticks) {
        thread.Read(phase, phase == 0 && players_.Any() ? players_.Of(ReadingActor(x[19])) : 0);
        return 0;
    }
    if (id != CoopPlayerInput::kWrapControllerGet || phase != 0 || thread.Reading() == 0) return 0;
    const std::uint64_t manager = x[0];
    const auto has = [&](std::uint32_t index) { return HasController(manager, index); };
    if (const auto index = thread.ControllerGet(static_cast<std::uint32_t>(x[1]), has)) {
        x[1] = (x[1] & ~0xffffffffull) | *index;
        pad_redirected_[Index(thread.Reading())].store(true, std::memory_order_relaxed);   // (the pad proof)
    } else if (static_cast<std::uint32_t>(x[1]) == 0) {
        SayNoController(thread.Reading());   // (wrap 18 keeps such a Player's reads from running)
    }
    return 0;
}

namespace {
struct Installation {
    explicit Installation(Deps deps) : game(std::move(deps)), core(game) {}
    Game game;
    CoopLocal::Core core;
};
std::unique_ptr<Installation> g_installation;
std::atomic<Game*> g_game{nullptr};
int g_auto_slot = -1;   // (calc thread, after Install)
int g_split_players = 0;   // (SplitStart: until local co-op has started)
int g_split_tries = 0;
std::mutex g_split_early_mutex;   // (UseSplit before Install)
std::optional<std::pair<int, std::vector<std::uint64_t>>> g_split_early;
}  // namespace

std::vector<CoopLocal::Seat> SplitSeats(int players, const std::vector<CoopLocal::Device>& devices) {
    std::vector<int> pads;
    for (const CoopLocal::Device& d : devices)
        if (!d.keyboard) pads.push_back(d.slot);
    if (players < 2 || pads.empty()) return {};
    // One controller for every player: the first stays with player 1 (in its merged pad, with the keyboard).
    const std::size_t skip = pads.size() >= static_cast<std::size_t>(players) ? 1 : 0;
    std::vector<CoopLocal::Seat> seats{{kKeyboardSlot, "", std::nullopt}};
    for (std::size_t i = skip; i < pads.size() && seats.size() < static_cast<std::size_t>(players); i++)
        seats.push_back({pads[i], "", std::nullopt});
    return seats;
}

void Game::UseSplit(int views, std::vector<std::uint64_t> layers) {
    std::lock_guard lock(split_mutex_);
    split_pending_ = std::make_pair(views, std::move(layers));
}

namespace {
// The calc thread, each frame after Install while a split start is asked for.
void SplitStartStep(Installation& in) {
    // (only once the game's scene has a view per player: with one view the kit plays in windows instead)
    if (g_split_players < 2 || in.game.SplitViews() < 2 || !in.game.InPlay()) return;
    if (in.core.Get().state != CoopLocal::State::Off) {   // (started, here or from the menu)
        g_split_players = 0;
        return;
    }
    if (g_split_tries++ % 60 != 0) return;   // (once a second)
    const std::vector<CoopLocal::Seat> seats = SplitSeats(g_split_players, in.game.Devices());
    if (seats.empty()) {
        if (g_split_tries == 1) in.game.Note("split screen: waiting for a controller for player 2");
        return;
    }
    CoopLocal::Config config;
    config.seats = seats;
    const CoopLocal::Why why = in.core.Start(config);
    if (why == CoopLocal::Why::Ok || g_split_tries <= 1 || g_split_tries % 3600 == 1)
        in.game.Note("split screen: start with " + std::to_string(seats.size()) + " players: " +
                     std::string(CoopLocal::Text(why)));
    if (why == CoopLocal::Why::Ok) g_split_players = 0;
}
}  // namespace

void Install(Deps deps) {
    if (g_installation) return;   // once, at module start
    g_installation = std::make_unique<Installation>(std::move(deps));
    g_game.store(&g_installation->game);
    {
        std::lock_guard lock(g_split_early_mutex);
        if (g_split_early) g_installation->game.UseSplit(g_split_early->first, std::move(g_split_early->second));
        g_split_early.reset();
    }
    CoopLocal::Install(&g_installation->core);
}

Game* Installed() { return g_game.load(); }

void Frame(const Facts& facts) {
    if (!g_installation) return;
    g_installation->game.See(facts);
    if (g_auto_slot >= 0 && g_installation->game.InPlay()) {
        CoopLocal::Config config;
        config.seats = {{kKeyboardSlot, "", std::nullopt}, {g_auto_slot, "", std::nullopt}};
        const CoopLocal::Why why = g_installation->core.Start(config);
        g_installation->game.Note("LICHII_COOP_LOCAL: start with controller " + std::to_string(g_auto_slot) + ": " +
                                  std::string(CoopLocal::Text(why)));
        g_auto_slot = -1;
    }
    SplitStartStep(*g_installation);
    g_installation->core.Frame();
}

void AddTargets(CoopPuppet::Input& input) {
    if (Game* game = Installed()) game->AddTargets(input);
}

int Wrap(std::uint32_t id, int phase, std::uint64_t* x) {
    Game* game = Installed();
    return game ? game->Wrap(id, phase, x) : 0;
}

int PadOf(std::uint64_t actor) {
    Game* game = Installed();
    const int player = game ? game->Players().Of(actor) : 0;
    if (player > 0) game->PadRead(player);
    return player > 0 ? static_cast<int>(CoopLocalInput::ControllerFor(player)) : 0;
}

void AutoStart(int slot) { g_auto_slot = slot; }

std::optional<CoopPuppet::Vec3> FirstLink() {
    Game* game = Installed();
    return game ? game->FirstLink() : std::nullopt;
}

void ForceViews(int players) {
    if (Game* game = Installed()) game->ForceViews(players);
}

void SplitStart(int players) { g_split_players = players >= 2 && players <= CoopLocal::kMostPlayers ? players : 0; }

void UseSplit(int views, std::vector<std::uint64_t> layers) {
    std::lock_guard lock(g_split_early_mutex);
    if (Game* game = Installed()) return game->UseSplit(views, std::move(layers));
    g_split_early = std::make_pair(views, std::move(layers));   // (Install hands it over)
}

std::vector<SeatNow> Seats() {
    Game* game = Installed();
    return game ? game->Seats() : std::vector<SeatNow>{};
}

bool HasSeats() {
    Game* game = Installed();
    return game != nullptr && game->HasSeats();
}

void SetStill(int player, bool still) {
    if (Game* game = Installed()) game->SetStill(player, still);
}

std::uint64_t HeldButtons(int player) {
    const Game* game = Installed();
    return game ? game->HeldButtons(player) : 0;
}

}  // namespace CoopLocalGame
