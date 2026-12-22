// SPDX-License-Identifier: GPL-3.0-or-later
// The other player's Link reads its own input (lichii/hook/coop_player_input.h): the wraps of the
// game's pad reads, the frames between two games that run at different rates, and the bytes sent.
#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>

#include "coop_player_input.h"
#include "coop_aim_stick.h"

namespace {

using CoopPlayerInput::Frame;
using CoopPlayerInput::Queue;
using CoopPlayerInput::Wraps;
namespace addr = CoopPlayerInput::addr;

constexpr std::uint64_t kBase = 0x80020000;

struct Memory {
    std::map<std::uint64_t, std::uint8_t> bytes;
    CoopPlayerInput::Guest Guest() {
        return {[this](std::uint64_t a, void* out, std::size_t n) {
                    for (std::size_t i = 0; i < n; ++i) {
                        const auto it = bytes.find(a + i);
                        if (it == bytes.end()) return false;
                        static_cast<std::uint8_t*>(out)[i] = it->second;
                    }
                    return true;
                },
                [this](std::uint64_t a, const void* in, std::size_t n) {
                    for (std::size_t i = 0; i < n; ++i) bytes[a + i] = static_cast<const std::uint8_t*>(in)[i];
                    return true;
                }};
    }
    template <typename T>
    void Set(std::uint64_t a, const T& v) {
        Guest().write(a, &v, sizeof(T));
    }
    template <typename T>
    T Get(std::uint64_t a) {
        T v{};
        REQUIRE(Guest().read(a, &v, sizeof(T)));
        return v;
    }
    // An AI node whose actor is `actor`.
    void Node(std::uint64_t node, std::uint64_t actor) {
        Set(node + addr::kNodeOwner, node + 0x100);
        Set(node + 0x100 + addr::kOwnerHolder, node + 0x200);
        Set(node + 0x200 + addr::kHolderActor, actor);
    }
    void Zero(std::uint64_t a, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) bytes[a + i] = 0;
    }
};

constexpr std::uint64_t kLocalNode = 0x1000, kRemoteNode = 0x2000, kLocal = 0xa000, kRemote = 0xb000, kOut = 0x9000;

// One call of a wrapped read as Hookshot's wrapper makes it: phase 0, the game's function unless
// taken, phase 1. `game` is what the game's own function would do; it returns the x0 it leaves.
template <typename Game>
int Call(Wraps& w, Memory& m, std::uint32_t id, std::uint64_t node, std::uint64_t x30, Game game) {
    std::uint64_t x[32] = {};
    x[0] = kOut;
    x[19] = node;
    x[30] = x30;
    const auto guest = m.Guest();
    const int taken = w.Wrap(id, 0, x, guest);
    if (!taken) {
        x[0] = game();
    }
    CHECK(w.Wrap(id, 1, x, guest) == 0);
    return taken;
}

std::uint64_t On() {
    return 0;  // input is not off
}
std::uint64_t Off() {
    return 1;
}

}  // namespace

TEST_CASE("player input: the local Link's reads run as the game's and are kept, one frame a buttons read") {
    Memory m;
    Wraps w;
    w.SetMainBase(kBase);
    m.Node(kLocalNode, kLocal);
    m.Zero(kOut, 0x20);
    const auto sticks = [&] {
        m.Set(kOut + 0, std::array<float, 4>{0.5f, -1.0f, 0.25f, 0.0f});
        return std::uint64_t{0x1234};  // x0 is not the out block any more
    };
    const auto buttons = [&] {
        m.Set(kOut + addr::kOutHeld, std::uint16_t{0x0005});
        m.Set(kOut + addr::kOutPressed, std::uint16_t{0x0002});
        m.Set(kOut + addr::kOutReleased, std::uint8_t{0x80});
        return std::uint64_t{0x1234};
    };
    const std::uint64_t from_sticks = kBase + 0x279e244, from_buttons = kBase + addr::kButtonsOffReturn;
    CHECK(Call(w, m, CoopPlayerInput::kWrapInputOff, kLocalNode, from_sticks, On) == 0);
    CHECK(Call(w, m, CoopPlayerInput::kWrapSticks, kLocalNode, 0, sticks) == 0);
    CHECK(Call(w, m, CoopPlayerInput::kWrapInputOff, kLocalNode, from_buttons, On) == 0);
    CHECK(Call(w, m, CoopPlayerInput::kWrapButtons, kLocalNode, 0, buttons) == 0);
    auto frames = w.TakeLocal();
    REQUIRE(frames.size() == 1);
    CHECK(frames[0].held == 0x0005);
    CHECK(frames[0].pressed == 0x0002);
    CHECK(frames[0].released == 0x80);
    CHECK((frames[0].sticks == std::array<float, 4>{0.5f, -1.0f, 0.25f, 0.0f}));
    CHECK(w.TakeLocal().empty());

    // Input off (the pause menu): both nodes skip their read; one neutral frame, sticks at rest.
    CHECK(Call(w, m, CoopPlayerInput::kWrapInputOff, kLocalNode, from_sticks, Off) == 0);
    CHECK(Call(w, m, CoopPlayerInput::kWrapInputOff, kLocalNode, from_buttons, Off) == 0);
    frames = w.TakeLocal();
    REQUIRE(frames.size() == 1);
    CHECK(frames[0] == Frame{});

    // A node whose actor cannot be read: the game's own read, nothing kept.
    CHECK(Call(w, m, CoopPlayerInput::kWrapButtons, 0x7777, 0, buttons) == 0);
    CHECK(w.TakeLocal().empty());
    // Another wrap id is not ours.
    std::uint64_t x[32] = {};
    CHECK(w.Wrap(CoopPlayerInput::kWrapControllerGet, 0, x, m.Guest()) == 0);
    CHECK(w.Wrap(3, 0, x, m.Guest()) == 0);
}

TEST_CASE("player input: another player's Link gets that player's frames in place of the pad") {
    Memory m;
    Wraps w;
    w.SetMainBase(kBase);
    m.Node(kLocalNode, kLocal);
    m.Node(kRemoteNode, kRemote);
    w.SetRemote(2, kRemote);
    Frame a;
    a.held = 0x0101;
    a.pressed = 0x0100;
    a.released = 0x01;
    a.sticks = {0.0f, 1.0f, 0.0f, 0.0f};
    w.Receive(2, {a});

    const auto never = []() -> std::uint64_t {
        FAIL("the game's read ran for another player's Link");
        return 0;
    };
    // The local game's menu does not stop it.
    std::uint64_t x[32] = {};
    x[0] = 0xdead;
    x[19] = kRemoteNode;
    CHECK(w.Wrap(CoopPlayerInput::kWrapInputOff, 0, x, m.Guest()) == 1);
    CHECK(x[0] == 0);

    // Its buttons never reach it (MovementOnly in Receive, B #187): the out block gets 0, the game's read is skipped.
    m.Zero(kOut, 0x20);
    m.Set<std::uint16_t>(kOut + addr::kOutHeld, 0xffff);  // whatever was there is overwritten
    CHECK(Call(w, m, CoopPlayerInput::kWrapButtons, kRemoteNode, 0, never) == 1);
    CHECK(m.Get<std::uint16_t>(kOut + addr::kOutHeld) == 0);
    CHECK(m.Get<std::uint16_t>(kOut + addr::kOutPressed) == 0);
    CHECK(m.Get<std::uint8_t>(kOut + addr::kOutReleased) == 0);
    CHECK(Call(w, m, CoopPlayerInput::kWrapSticks, kRemoteNode, 0, never) == 1);
    CHECK((m.Get<std::array<float, 4>>(kOut) == a.sticks));

    // Nothing new arrived (their game is slower): the last frame stays, nothing is pressed again.
    m.Zero(kOut, 0x20);
    CHECK(Call(w, m, CoopPlayerInput::kWrapButtons, kRemoteNode, 0, never) == 1);
    CHECK(m.Get<std::uint16_t>(kOut + addr::kOutHeld) == 0);
    CHECK(m.Get<std::uint16_t>(kOut + addr::kOutPressed) == 0);
    CHECK(m.Get<std::uint8_t>(kOut + addr::kOutReleased) == 0);
    CHECK(w.QueueOf(2).repeated() == 1);

    // Nothing of it is sent on as our own input.
    CHECK(w.TakeLocal().empty());

    // The actor is gone (a scene change) and made again: it starts with an empty queue.
    w.Receive(2, {a});
    w.SetRemote(2, 0);
    w.SetRemote(2, kRemote);
    CHECK(w.QueueOf(2).Waiting() == 0);
    // Numbers outside 1..16 are ignored.
    w.SetRemote(0, kLocal);
    w.SetRemote(17, kLocal);
    w.Receive(0, {a});
    w.Receive(200, {a});
    CHECK(Call(w, m, CoopPlayerInput::kWrapButtons, kLocalNode, 0, On) == 0);
}

// Row 11 animations: a parked real Player (their puppet shows a sword swing) stands still under the floor.
TEST_CASE("player input: a parked Link gets a still pad, its frames dropped, and theirs again when shown") {
    Memory m;
    Wraps w;
    w.SetMainBase(kBase);
    m.Node(kRemoteNode, kRemote);
    w.SetRemote(2, kRemote);
    Frame a;
    a.held = 0x0101;
    a.pressed = 0x0100;
    a.sticks = {0.0f, 1.0f, 0.0f, 0.0f};
    const auto never = []() -> std::uint64_t {
        FAIL("the game's read ran for another player's Link");
        return 0;
    };
    w.SetParked(2, true);
    w.Receive(2, {a});
    m.Zero(kOut, 0x20);
    m.Set<std::uint16_t>(kOut + addr::kOutHeld, 0xffff);
    CHECK(Call(w, m, CoopPlayerInput::kWrapButtons, kRemoteNode, 0, never) == 1);   // never the local pad
    CHECK(m.Get<std::uint16_t>(kOut + addr::kOutHeld) == 0);
    CHECK(m.Get<std::uint16_t>(kOut + addr::kOutPressed) == 0);
    CHECK(Call(w, m, CoopPlayerInput::kWrapSticks, kRemoteNode, 0, never) == 1);
    CHECK((m.Get<std::array<float, 4>>(kOut) == std::array<float, 4>{}));
    CHECK(w.QueueOf(2).Waiting() == 0);   // dropped: not replayed when shown
    CHECK(w.TakeLocal().empty());

    w.SetParked(2, false);
    w.Receive(2, {a});
    m.Zero(kOut, 0x20);
    CHECK(Call(w, m, CoopPlayerInput::kWrapButtons, kRemoteNode, 0, never) == 1);
    CHECK(m.Get<std::uint16_t>(kOut + addr::kOutHeld) == 0);   // (shown again: delivered, but MovementOnly drops every button, B #187)
    CHECK(m.Get<std::uint16_t>(kOut + addr::kOutPressed) == 0);
}

// Row 11 first run: a real Player the wraps know as no player's Link (a stray still being deleted) gets a still
// pad, never the game's own read of our pad, and its reads are never sent as the local Link's frames.
TEST_CASE("player input: a still copy never reads the local pad and is never the local Link's frames") {
    Memory m;
    Wraps w;
    w.SetMainBase(kBase);
    m.Node(kRemoteNode, kRemote);
    m.Node(kLocalNode, kLocal);
    const auto never = []() -> std::uint64_t {
        FAIL("the game's read ran for a still copy");
        return 0;
    };
    w.SetStill({kRemote});
    m.Zero(kOut, 0x20);
    m.Set<std::uint16_t>(kOut + addr::kOutHeld, 0xffff);
    m.Set<std::uint16_t>(kOut + addr::kOutPressed, 0xffff);
    CHECK(Call(w, m, CoopPlayerInput::kWrapButtons, kRemoteNode, 0, never) == 1);
    CHECK(m.Get<std::uint16_t>(kOut + addr::kOutHeld) == 0);
    CHECK(m.Get<std::uint16_t>(kOut + addr::kOutPressed) == 0);
    m.Set(kOut + 0, std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f});
    CHECK(Call(w, m, CoopPlayerInput::kWrapSticks, kRemoteNode, 0, never) == 1);
    CHECK((m.Get<std::array<float, 4>>(kOut) == std::array<float, 4>{}));
    CHECK(Call(w, m, CoopPlayerInput::kWrapInputOff, kRemoteNode, 0, Off) == 0);
    CHECK(w.TakeLocal().empty());  // nothing of it goes out as our Link's input
    // The local Link still reads its own pad and is kept.
    CHECK(Call(w, m, CoopPlayerInput::kWrapButtons, kLocalNode, 0, On) == 0);
    CHECK(w.TakeLocal().size() == 1);
    // Cleared (gone): an unknown actor is the game's own read again.
    w.SetStill({});
    CHECK(Call(w, m, CoopPlayerInput::kWrapButtons, kRemoteNode, 0, On) == 0);
}

// B #187 (row 11): no button input ever reaches another player's copy, whatever is handed to Receive: each bit
// alone as pressed, held and released, and the camera stick, through Receive -> the buttons' and sticks' wraps.
TEST_CASE("player input: no button and no camera stick reach a copy, whatever Receive is given") {
    for (int bit = 0; bit < 16; ++bit) {
        INFO("bit " << bit);
        Memory m;
        Wraps w;
        w.SetMainBase(kBase);
        m.Node(kRemoteNode, kRemote);
        w.SetRemote(3, kRemote);
        Frame f;
        f.pressed = static_cast<std::uint16_t>(1u << bit);
        f.held = static_cast<std::uint16_t>(1u << bit);
        f.released = bit < 8 ? static_cast<std::uint8_t>(1u << bit) : 0;
        f.sticks = {0.5f, -0.5f, 1.0f, -1.0f};
        w.Receive(3, {f, f});
        const auto never = []() -> std::uint64_t {
            FAIL("the game's read ran for another player's Link");
            return 0;
        };
        for (int frame = 0; frame < 3; ++frame) {
            m.Zero(kOut, 0x20);
            CHECK(Call(w, m, CoopPlayerInput::kWrapButtons, kRemoteNode, 0, never) == 1);
            CHECK(m.Get<std::uint16_t>(kOut + addr::kOutPressed) == 0);
            CHECK(m.Get<std::uint16_t>(kOut + addr::kOutHeld) == 0);
            CHECK(m.Get<std::uint8_t>(kOut + addr::kOutReleased) == 0);
            CHECK(Call(w, m, CoopPlayerInput::kWrapSticks, kRemoteNode, 0, never) == 1);
            CHECK((m.Get<std::array<float, 4>>(kOut) == std::array<float, 4>{0.5f, -0.5f, 0.0f, 0.0f}));
        }
    }
}

// rc3 smoke (0.13.0): the wraps' verdict comes from Hookshot's world hello, never from the empty mask before it.
TEST_CASE("player input: the wraps are known from the hello's mask, and the verdict is logged once per change") {
    CHECK(CoopPlayerInput::WrapsIn(0x7ff0f07feull));  // the rc3 smoke's hello (game-out-A.txt:736)
    CHECK_FALSE(CoopPlayerInput::WrapsIn(0));         // the mask before any hello
    CHECK_FALSE(CoopPlayerInput::WrapsIn((1ull << 16) | (1ull << 17)));  // input-off wrap missing
    CHECK_FALSE(CoopPlayerInput::WrapsIn((1ull << 17) | (1ull << 18)));
    CHECK(CoopPlayerInput::WrapsIn((1ull << 16) | (1ull << 17) | (1ull << 18)));

    CoopPlayerInput::WrapsVerdict v;
    CHECK_FALSE(v.Known());
    CHECK_FALSE(v.Present());  // no hello yet: off, and nothing logged
    CHECK(v.Set(CoopPlayerInput::WrapsIn(0x7ff0f07feull)));  // the hello: changed -> one log line
    CHECK(v.Known());
    CHECK(v.Present());
    CHECK_FALSE(v.Set(true));  // a second hello with the same mask: no second line
    CHECK(v.Set(false));       // a hello without them
    CHECK_FALSE(v.Present());
    CHECK_FALSE(v.Set(false));
}

TEST_CASE("player input: a faster sender's frames are merged, and no press is lost") {
    Queue q;
    for (int i = 0; i < 10; ++i) {
        Frame f;
        f.held = static_cast<std::uint16_t>(i);
        f.released = i == 2 ? 0x04 : 0;  // one press, early
        f.pressed = i == 3 ? 0x10 : 0;
        q.Push(f);
    }
    CHECK(q.Waiting() == Queue::kMaxWaiting);
    CHECK(q.merged() == 6);
    const Frame first = q.Next();
    CHECK(first.held == 6);       // the oldest kept frame's level
    CHECK(first.released == 0x04);  // with every edge that was merged into it
    CHECK(first.pressed == 0x10);
    CHECK(q.Next().released == 0);
    CHECK(q.Current().held == 7);
}

TEST_CASE("player input: frames survive the wire, and runs of a level frame are one entry") {
    std::vector<Frame> frames;
    Frame run;
    run.held = 0x2001;
    run.sticks = {0.25f, -0.75f, 1.0f, -1.0f};
    for (int i = 0; i < 40; ++i) frames.push_back(run);
    Frame press = run;
    press.released = 0x02;
    frames.push_back(press);
    frames.push_back(press);  // an edge frame is never folded into a run
    frames.push_back(run);
    const auto bytes = CoopPlayerInput::EncodeBatch(frames);
    CHECK(bytes.size() == 1 + 4 * (1 + CoopPlayerInput::kFrameBytes));
    const auto back = CoopPlayerInput::DecodeBatch(bytes.data(), bytes.size());
    REQUIRE(back);
    CHECK(*back == frames);
    // An empty batch, a cut one, a run of 0.
    const auto none = CoopPlayerInput::EncodeBatch({});
    REQUIRE(CoopPlayerInput::DecodeBatch(none.data(), none.size()));
    CHECK(CoopPlayerInput::DecodeBatch(none.data(), none.size())->empty());
    CHECK_FALSE(CoopPlayerInput::DecodeBatch(bytes.data(), bytes.size() - 1));
    CHECK_FALSE(CoopPlayerInput::DecodeBatch(bytes.data(), 0));
    auto bad = bytes;
    bad[1] = 0;
    CHECK_FALSE(CoopPlayerInput::DecodeBatch(bad.data(), bad.size()));
    // A stick value that is not a number, or out of range, never reaches the game.
    Frame wild = run;
    wild.sticks = {std::nanf(""), 5.0f, -7.0f, 0.5f};
    std::uint8_t one[CoopPlayerInput::kFrameBytes];
    CoopPlayerInput::Encode(wild, one);
    CHECK((CoopPlayerInput::Decode(one).sticks == std::array<float, 4>{0.0f, 1.0f, -1.0f, 0.5f}));
}

TEST_CASE("player input: the move stick is turned from their camera to ours") {
    Frame f;
    f.sticks = {0.0f, 1.0f, 0.3f, 0.4f};  // forward on their screen
    CoopPlayerInput::TurnMoveStick(f, 1.57079632679f);  // their camera a quarter turn from ours
    CHECK(f.sticks[0] == doctest::Approx(-1.0f));
    CHECK(std::fabs(f.sticks[1]) < 0.001f);
    CHECK(f.sticks[2] == 0.3f);  // the other stick is theirs alone
    CHECK(f.sticks[3] == 0.4f);
}

// Rows 368/369 (owner rc15): a copy's own nodes ask getController (wrap 19) for the pad besides the two wrapped
// reads (main+0x2882380 reads the move stick at +0x120, others the buttons: the copy walked with our Link and fired
// its slingshot from our buttons). Its ask gets the game's still controller (manager+0xd0, else +0xd8); every other
// ask, ours included, the game's own answer.
TEST_CASE("player input: a copy's controller asks get the game's still controller, never our pad (rows 368/369)") {
    constexpr std::uint64_t kManager = 0x5000, kPad = 0x6000, kStill = 0x7000, kStillOff = 0x7800,
                            kMenu = 0x3000, kStrayNode = 0x4000, kStray = 0xc000;
    Memory m;
    Wraps w;
    w.SetMainBase(kBase);
    m.Node(kRemoteNode, kRemote);
    m.Node(kLocalNode, kLocal);
    m.Node(kStrayNode, kStray);
    m.Zero(kMenu, 0x10);  // a reader that is no node (a menu): no actor
    m.Set(kManager + addr::kStillController, kStill);
    m.Set(kManager + addr::kStillControllerOff, kStillOff);
    m.Zero(kStill, 0x140);
    w.SetRemote(2, kRemote);
    w.SetStill({kStray});
    // getController as Hookshot wraps it: phase 0, the game's answer (our pad), phase 1; returns the x0 left.
    const auto ask = [&](std::uint64_t node) {
        std::uint64_t x[32] = {};
        x[0] = kManager;
        x[19] = node;
        x[30] = kBase + 0x28823e8;
        const auto guest = m.Guest();
        CHECK(w.Wrap(CoopPlayerInput::kWrapControllerGet, 0, x, guest) == 0);  // the game's function always runs
        x[0] = kPad;
        CHECK(w.Wrap(CoopPlayerInput::kWrapControllerGet, 1, x, guest) == 0);
        return x[0];
    };
    CHECK(ask(kRemoteNode) == kStill);
    CHECK(ask(kStrayNode) == kStill);    // a stray being deleted: still too
    CHECK(ask(kLocalNode) == kPad);      // our Link: our pad
    CHECK(ask(kMenu) == kPad);           // a menu, the Ocarina: the game's own answer
    CHECK(ask(0) == kPad);
    auto c = w.Asks();
    CHECK(c.copy_asks == 2);
    CHECK(c.other_asks == 3);
    CHECK(c.still == kStill);
    CHECK(c.last_copy_caller == 0x28823e8);
    CHECK(c.not_still == 0);
    CHECK(c.no_still == 0);
    // No +0xd0: the game's other one (+0xd8).
    m.Set<std::uint64_t>(kManager + addr::kStillController, 0);
    m.Zero(kStillOff, 0x140);
    CHECK(ask(kRemoteNode) == kStillOff);
    // Neither: our pad stays the game's answer only as far as the wrap goes; the miss is counted (Frame fails the
    // session, every copy becomes the usual puppet).
    m.Set<std::uint64_t>(kManager + addr::kStillControllerOff, 0);
    ask(kRemoteNode);
    CHECK(w.Asks().no_still == 1);
    // A "still" controller with a word or a stick set is counted as not still (Frame fails the session).
    m.Set(kManager + addr::kStillController, kStill);
    m.Set<std::uint32_t>(kStill + addr::kPadHeld, 0x10);
    CHECK(ask(kRemoteNode) == kStill);
    CHECK(w.Asks().not_still == 1);
    m.Set<std::uint32_t>(kStill + addr::kPadHeld, 0);
    m.Set(kStill + addr::kPadSticks, std::array<float, 4>{0.5f, 0.0f, 0.0f, 0.0f});
    ask(kRemoteNode);
    CHECK(w.Asks().not_still == 2);
    // The copy gone (SetRemote 0): its node's ask is the game's own again.
    w.SetRemote(2, 0);
    CHECK(ask(kRemoteNode) == kPad);
}

// Rows 368/369: the Player's REAL pad read (main+0x574ab0, patch 0017 r2's sites 20-23). The registers as the game
// left them at each site: x19 the reading Player component (its actor at +0x18), w10/w9/w8 the pressed/held/released
// words, s0/s1 the move stick and s12/s11 the camera stick, x9 the input-off set.
namespace pad {
constexpr std::uint64_t kLocalComp = 0x3000, kRemoteComp = 0x4000, kOtherComp = 0x5000, kOther = 0xc000;
struct Regs {
    std::array<std::uint64_t, 32> x{};
    std::uint64_t v[32][2]{};
};
// One read of the pad by `comp`, with OUR pad's state (pressed/held/released, move and camera stick): what the game
// read there, then the four sites in the function's order. Returns the registers after the sites.
Regs Read(Wraps& w, Memory& m, std::uint64_t comp, std::uint32_t pressed, std::uint32_t held, std::uint32_t released,
          std::array<float, 4> sticks, std::uint64_t off_set = 0) {
    Regs r;
    r.x[19] = comp;
    const auto g = m.Guest();
    r.x[9] = off_set;
    w.PadSite(CoopPlayerInput::kPadOffButtons, r.x.data(), r.v, g);
    if (r.x[9] != 0) return r;  // (the game's input-off path: no read)
    r.x[10] = pressed, r.x[9] = held, r.x[8] = released;
    w.PadSite(CoopPlayerInput::kPadButtons, r.x.data(), r.v, g);
    const std::uint64_t b10 = r.x[10], b9 = r.x[9], b8 = r.x[8];
    r.x[9] = off_set;
    w.PadSite(CoopPlayerInput::kPadOffSticks, r.x.data(), r.v, g);
    if (r.x[9] != 0) return r;
    r.x[10] = b10, r.x[8] = b8;
    r.x[9] = b9;
    CoopPlayerInput::SetSReg(r.v, 0, sticks[0]);
    CoopPlayerInput::SetSReg(r.v, 1, sticks[1]);
    CoopPlayerInput::SetSReg(r.v, 12, sticks[2]);
    CoopPlayerInput::SetSReg(r.v, 11, sticks[3]);
    w.PadSite(CoopPlayerInput::kPadSticks, r.x.data(), r.v, g);
    return r;
}
std::array<float, 4> Sticks(const Regs& r) {
    return {CoopPlayerInput::SReg(r.v, 0), CoopPlayerInput::SReg(r.v, 1), CoopPlayerInput::SReg(r.v, 12),
            CoopPlayerInput::SReg(r.v, 11)};
}
}  // namespace pad

TEST_CASE("player input: aim with the left stick (design-n64-aim-stick-0152): the frame kept carries the swapped sticks") {
    using namespace pad;
    Memory m;
    Wraps w;
    m.Set(kLocalComp + addr::kComponentActor, kLocal);
    w.SetLocal(kLocal);
    // The game's read, then the swap the hookshot site makes before PadSite (AimStickSite), then site 21.
    Regs r;
    r.x[19] = kLocalComp;
    std::array<float, 4> s{0.5f, -0.25f, 0.0f, 0.0f};
    CoopAimStick::Swap(s, CoopAimStick::Mode::kOn);
    for (int i = 0; i < 4; ++i) CoopPlayerInput::SetSReg(r.v, i == 0 ? 0 : i == 1 ? 1 : i == 2 ? 12 : 11, s[i]);
    w.PadSite(CoopPlayerInput::kPadButtons, r.x.data(), r.v, m.Guest());
    w.PadSite(CoopPlayerInput::kPadSticks, r.x.data(), r.v, m.Guest());
    CHECK((Sticks(r) == std::array<float, 4>{0.0f, 0.0f, 0.5f, -0.25f}));   // (left as the swap made them)
    auto local = w.TakeLocal();
    REQUIRE(local.size() == 1);
    CHECK((local[0].sticks == std::array<float, 4>{0.0f, 0.0f, 0.5f, -0.25f}));   // the others' copy stands
}

TEST_CASE("player input: aim with the left stick, seat 2 on and aiming, seat 1 off: only seat 2's sticks change") {
    using namespace pad;
    Memory m;
    Wraps w;
    constexpr std::uint64_t kPad2 = 0x8000;
    m.Set(kLocalComp + addr::kComponentActor, kLocal);
    m.Set(kOtherComp + addr::kComponentActor, kOther);
    w.SetLocal(kLocal);
    w.SetLocalPads(+[](std::uint64_t a) { return a == kOther ? 1 : 0; });
    m.Set<std::uint32_t>(kPad2 + addr::kPadPressed, 0x0);
    m.Set<std::uint32_t>(kPad2 + addr::kPadReleased, 0x0);
    m.Set<std::uint32_t>(kPad2 + addr::kPadHeld, 0x0);
    m.Set(kPad2 + addr::kPadSticks, std::array<float, 4>{0.25f, 0.5f, 0.0f, 0.0f});
    const auto controller = [&](int k) -> std::uint64_t { return k == 1 ? kPad2 : 0; };
    const CoopAimStick::Modes modes = CoopAimStick::FromKey("off,on");
    // One seat's read as the hookshot site runs it: the first Link's swap before PadSite, an extra player's after it.
    const auto read = [&](int seat, std::uint64_t component, std::int32_t verb) {
        Regs r;
        r.x[19] = component;
        CoopPlayerInput::SetSReg(r.v, 0, 0.75f), CoopPlayerInput::SetSReg(r.v, 1, -0.5f);   // (player 1's pad)
        CoopPlayerInput::SetSReg(r.v, 12, 0.125f), CoopPlayerInput::SetSReg(r.v, 11, 0.0f);
        const auto swap = [&] {
            const CoopAimStick::Mode mode = modes[static_cast<std::size_t>(seat)];
            if (!CoopAimStick::Applies(mode, verb)) return;
            std::array<float, 4> s = Sticks(r);
            CoopAimStick::Swap(s, mode);
            for (int i = 0; i < 4; ++i) CoopPlayerInput::SetSReg(r.v, i == 0 ? 0 : i == 1 ? 1 : i == 2 ? 12 : 11, s[i]);
        };
        if (seat == 0) swap();
        w.PadSite(CoopPlayerInput::kPadSticks, r.x.data(), r.v, m.Guest(), controller);
        if (seat != 0) swap();
        return Sticks(r);
    };
    CHECK((read(0, kLocalComp, 121) == std::array<float, 4>{0.75f, -0.5f, 0.125f, 0.0f}));   // seat 1: as it was
    CHECK((read(1, kOtherComp, 121) == std::array<float, 4>{0.0f, 0.0f, 0.25f, 0.5f}));      // seat 2: its own pad, aiming
    CHECK((read(1, kOtherComp, 40) == std::array<float, 4>{0.25f, 0.5f, 0.0f, 0.0f}));       // seat 2 walks again
    // Split screen with no session (our Link's actor is never set there): the same, seat 2 never reads player 1's pad.
    w.SetLocal(0);
    CHECK((read(0, kLocalComp, 121) == std::array<float, 4>{0.75f, -0.5f, 0.125f, 0.0f}));
    CHECK((read(1, kOtherComp, 121) == std::array<float, 4>{0.0f, 0.0f, 0.25f, 0.5f}));
    CHECK((read(1, kOtherComp, 40) == std::array<float, 4>{0.25f, 0.5f, 0.0f, 0.0f}));
}

TEST_CASE("player input: at the real pad read a copy never gets our pad, only its player's move stick (rows 368/369)") {
    using namespace pad;
    Memory m;
    Wraps w;
    m.Set(kLocalComp + addr::kComponentActor, kLocal);
    m.Set(kRemoteComp + addr::kComponentActor, kRemote);
    m.Set(kOtherComp + addr::kComponentActor, kOther);
    w.SetLocal(kLocal);
    w.SetRemote(2, kRemote);
    CHECK_FALSE(w.PadSeen());

    // Our Link: the game's read is left as it is and goes out as one frame.
    Regs r = Read(w, m, kLocalComp, 0x1, 0x11, 0x0, {0.5f, -0.25f, 0.75f, 0.1f});
    CHECK(r.x[10] == 0x1);
    CHECK(r.x[9] == 0x11);
    CHECK((Sticks(r) == std::array<float, 4>{0.5f, -0.25f, 0.75f, 0.1f}));
    CHECK(w.PadSeen());
    auto local = w.TakeLocal();
    REQUIRE(local.size() == 1);
    CHECK(local[0].held == 0x11);
    CHECK((local[0].sticks == std::array<float, 4>{0.5f, -0.25f, 0.75f, 0.1f}));

    // P2's copy, with nothing of P2's yet: OUR pad held down (A, slingshot, stick, camera) gives it nothing at all.
    r = Read(w, m, kRemoteComp, 0xffffffff, 0xffffffff, 0xffffffff, {1.0f, 1.0f, 1.0f, 1.0f});
    CHECK(r.x[10] == 0);
    CHECK(r.x[9] == 0);
    CHECK(r.x[8] == 0);
    CHECK((Sticks(r) == std::array<float, 4>{}));
    CHECK(w.TakeLocal().empty());  // and none of it goes out as our Link's

    // P2 walks (their stick, and a press: never a button here): the copy gets that move stick, our pad still ignored.
    Frame walk;
    walk.pressed = 0x1;
    walk.held = 0x1;
    walk.sticks = {0.0f, 1.0f, 0.5f, 0.5f};
    w.Receive(2, {walk});
    r = Read(w, m, kRemoteComp, 0x1, 0x1, 0, {-1.0f, 0.0f, 1.0f, 0.0f});
    CHECK(r.x[10] == 0);
    CHECK(r.x[9] == 0);
    CHECK((Sticks(r) == std::array<float, 4>{0.0f, 1.0f, 0.0f, 0.0f}));
    CHECK(w.Pads().remote_moves == 1);

    // Our menu (the input-off set): our Link takes the game's path, a copy reads on (the set read as empty).
    r = Read(w, m, kLocalComp, 0x1, 0x1, 0, {1.0f, 0.0f, 0.0f, 0.0f}, 0x7000);
    CHECK(r.x[9] == 0x7000);
    r = Read(w, m, kRemoteComp, 0x1, 0x1, 0, {1.0f, 0.0f, 0.0f, 0.0f}, 0x7000);
    CHECK((Sticks(r) == std::array<float, 4>{0.0f, 1.0f, 0.0f, 0.0f}));  // (P2's level stick kept)

    // A Player that is neither ours nor a known copy (a copy before the Director listed it): a still pad.
    r = Read(w, m, kOtherComp, 0x1, 0x1, 0x1, {1.0f, 1.0f, 1.0f, 1.0f});
    CHECK(r.x[10] == 0);
    CHECK((Sticks(r) == std::array<float, 4>{}));

    // Parked: nothing, and P2's frames meanwhile dropped.
    w.SetParked(2, true);
    w.Receive(2, {walk});
    r = Read(w, m, kRemoteComp, 0x1, 0x1, 0, {1.0f, 1.0f, 0.0f, 0.0f});
    CHECK((Sticks(r) == std::array<float, 4>{}));
    CHECK(w.QueueOf(2).Waiting() == 0);
    const auto c = w.Pads();
    CHECK(c.calls[0] == 6);
    CHECK(c.copies[0] == 5);
}

TEST_CASE("player input: after a session ended our next Link reads our pad, and its copies still never do") {
    using namespace pad;
    Memory m;
    Wraps w;
    constexpr std::uint64_t kNewComp = 0x6000, kNew = 0xd000;
    m.Set(kRemoteComp + addr::kComponentActor, kRemote);
    m.Set(kOtherComp + addr::kComponentActor, kOther);  // a copy no slot lists (a late create)
    m.Set(kNewComp + addr::kComponentActor, kNew);      // our Link after a save load or an age change
    w.SetLocal(kLocal);
    w.SetRemote(2, kRemote);
    const auto held = [&](std::uint64_t comp) {
        const Regs r = Read(w, m, comp, 0x1, 0x11, 0x0, {0.5f, -0.25f, 0.75f, 0.1f});
        const bool all = r.x[9] == 0x11 && Sticks(r) == std::array<float, 4>{0.5f, -0.25f, 0.75f, 0.1f};
        const bool none = r.x[9] == 0 && Sticks(r) == std::array<float, 4>{};
        return all ? 1 : none ? 0 : -1;
    };
    CHECK(held(kNewComp) == 0);  // the cause: the session's last Link kept, the new one is nobody's
    // Left, the copies not deleted yet: the new Link has our pad, they have nothing.
    w.SetParked(2, true);
    w.SetLocalSolo(true, kNew);
    CHECK(held(kNewComp) == 1);
    CHECK(held(kRemoteComp) == 0);
    CHECK(held(kOtherComp) == 0);
    // All gone: any Link of the game's, also one made where a copy was.
    w.SetRemote(2, 0);
    w.SetParked(2, false);
    w.SetLocalSolo(false, 0);
    CHECK(held(kNewComp) == 1);
    CHECK(held(kRemoteComp) == 1);
    // Split screen with no session: the extra player still reads its own controller, never ours.
    w.SetLocalPads(+[](std::uint64_t a) { return a == kOther ? 1 : 0; });
    CHECK(held(kOtherComp) == 0);
    CHECK(held(kNewComp) == 1);
}

TEST_CASE("player input: our read stopping (a menu) sends one still frame, so their copy of us stops") {
    using namespace pad;
    Memory m;
    Wraps w;
    m.Set(kLocalComp + addr::kComponentActor, kLocal);
    w.SetLocal(kLocal);
    CHECK_FALSE(w.Tick(1000));  // (no site seen yet: nothing)
    CHECK_FALSE(w.Tick(2000));
    Read(w, m, kLocalComp, 0, 0, 0, {0.0f, 1.0f, 0.0f, 0.0f});
    CHECK_FALSE(w.Tick(2010));
    CHECK(w.TakeLocal().size() == 1);
    CHECK_FALSE(w.Tick(2020));  // the module's frame looks more often than the game reads: nothing
    CHECK_FALSE(w.Tick(2100));
    CHECK(w.Tick(2170));        // no read for 150 ms: one still frame
    auto f = w.TakeLocal();
    REQUIRE(f.size() == 1);
    CHECK((f[0].sticks == std::array<float, 4>{}));
    CHECK_FALSE(w.Tick(3000));  // only one
    CHECK(w.TakeLocal().empty());
    Read(w, m, kLocalComp, 0, 0, 0, {0.0f, 1.0f, 0.0f, 0.0f});  // reading again
    CHECK_FALSE(w.Tick(3010));
    CHECK(w.TakeLocal().size() == 1);
}

TEST_CASE("player input: an extra local co-op player's Player reads its own controller at the real pad read") {
    using namespace pad;
    Memory m;
    Wraps w;
    constexpr std::uint64_t kPad2 = 0x8000;
    m.Set(kLocalComp + addr::kComponentActor, kLocal);
    m.Set(kOtherComp + addr::kComponentActor, kOther);
    w.SetLocal(kLocal);
    static std::uint64_t other = kOther;
    w.SetLocalPads(+[](std::uint64_t a) { return a == other ? 1 : 0; });
    m.Set<std::uint32_t>(kPad2 + addr::kPadPressed, 0x4);
    m.Set<std::uint32_t>(kPad2 + addr::kPadReleased, 0x0);
    m.Set<std::uint32_t>(kPad2 + addr::kPadHeld, 0x4);
    m.Set(kPad2 + addr::kPadSticks, std::array<float, 4>{0.25f, 0.5f, 0.0f, -0.5f});
    Regs r;
    r.x[19] = kOtherComp;
    r.x[10] = 0x1, r.x[9] = 0x1;  // player 1's pad
    const auto controller = [&](int k) -> std::uint64_t { return k == 1 ? kPad2 : 0; };
    w.PadSite(CoopPlayerInput::kPadButtons, r.x.data(), r.v, m.Guest(), controller);
    CHECK(r.x[10] == 0x4);
    CHECK(r.x[9] == 0x4);
    w.PadSite(CoopPlayerInput::kPadSticks, r.x.data(), r.v, m.Guest(), controller);
    CHECK((Sticks(r) == std::array<float, 4>{0.25f, 0.5f, 0.0f, -0.5f}));
    CHECK(w.TakeLocal().empty());
}


// design-native-copies-uses-0144 U1: the gate (SetGive) is the one way a button reaches a copy, at the real pad read
// and at the wrapped read; never the camera stick, never to a parked copy; unset: no button, as before.
TEST_CASE("player input: U1 a copy's buttons come only through its gate (SetGive)") {
    using namespace pad;
    Memory m;
    Wraps w;
    m.Set(kLocalComp + addr::kComponentActor, kLocal);
    m.Set(kRemoteComp + addr::kComponentActor, kRemote);
    w.SetLocal(kLocal);
    w.SetRemote(2, kRemote);
    Frame f;
    f.pressed = 0x5;
    f.held = 0x5;
    f.released = 0x2;
    f.sticks = {0.5f, 0.0f, 1.0f, 1.0f};
    w.Receive(2, {f});
    Regs r = Read(w, m, kRemoteComp, 0xff, 0xff, 0xff, {0.0f, 0.0f, 1.0f, 1.0f});
    CHECK(r.x[10] == 0);   // no gate: no button
    CHECK(r.x[9] == 0);
    CHECK(r.x[8] == 0);
    w.SetGive(+[](std::uint8_t number, const Frame& raw) {
        Frame g = raw;     // (a gate that confirmed bit 0 of player 2)
        g.pressed = number == 2 ? raw.pressed & 0x1 : 0;
        g.held = number == 2 ? raw.held & 0x1 : 0;
        g.released = 0;
        g.sticks[2] = 1.0f;  // (even a gate's camera stick never reaches the copy)
        return g;
    });
    w.Receive(2, {f});
    r = Read(w, m, kRemoteComp, 0xff, 0xff, 0xff, {0.0f, 0.0f, 1.0f, 1.0f});
    CHECK(r.x[10] == 0x1);
    CHECK(r.x[9] == 0x1);
    CHECK(r.x[8] == 0);
    CHECK((Sticks(r) == std::array<float, 4>{0.5f, 0.0f, 0.0f, 0.0f}));
    // Parked: a still pad, gate or not.
    w.SetParked(2, true);
    w.Receive(2, {f});
    r = Read(w, m, kRemoteComp, 0xff, 0xff, 0xff, {0.0f, 0.0f, 1.0f, 1.0f});
    CHECK(r.x[10] == 0);
    CHECK(r.x[9] == 0);
    w.SetParked(2, false);
    // Our Link: the game's own read, kept as it was.
    r = Read(w, m, kLocalComp, 0x7, 0x7, 0x1, {0.1f, 0.2f, 0.3f, 0.4f});
    CHECK(r.x[10] == 0x7);
    CHECK(r.x[9] == 0x7);
    // The wrapped read (ids 16/17) passes the same gate.
    m.Node(kRemoteNode, kRemote);
    w.Receive(2, {f});
    const auto never = []() -> std::uint64_t { return 0; };
    m.Zero(kOut, 0x20);
    CHECK(Call(w, m, CoopPlayerInput::kWrapButtons, kRemoteNode, 0, never) == 1);
    CHECK(m.Get<std::uint16_t>(kOut + addr::kOutPressed) == 0x1);
    CHECK(m.Get<std::uint16_t>(kOut + addr::kOutHeld) == 0x1);
    CHECK(m.Get<std::uint8_t>(kOut + addr::kOutReleased) == 0);
    CHECK(Call(w, m, CoopPlayerInput::kWrapSticks, kRemoteNode, 0, never) == 1);
    CHECK((m.Get<std::array<float, 4>>(kOut) == std::array<float, 4>{0.5f, 0.0f, 0.0f, 0.0f}));
    w.SetGive(nullptr);
}
