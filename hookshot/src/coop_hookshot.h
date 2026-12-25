// SPDX-License-Identifier: GPL-3.0-or-later
// hookshot_coop.dll's exports (hos_coop_api.h) and what is behind them.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "coop_draw.h"
#include "coop_game_build.h"
#include "coop_host_menu.h"
#include "hos_coop_api.h"

#if defined(_WIN32)
#define COOP_HOOKSHOT_EXPORT __declspec(dllexport)
#else
#define COOP_HOOKSHOT_EXPORT __attribute__((visibility("default")))
#endif

#include "coop/host/key_item_tally.hpp"

namespace CoopHookshot {

// hos_coop_start: checks the table and the game build, reads the settings and
// starts lichii/hook's co-op (CoopHook::Start). False: co-op stays off (the
// bridge then calls nothing more).
bool Start(const HosCoopApi* api);
// hos_coop_frame: the game's calc thread, at a frame hook.
void Frame(void* ctx, int site);
// hos_coop_hold: a BSA component's calc bits (the emulator's hold cave's rule).
std::uint32_t Hold(std::uint64_t component, std::uint32_t bits);
// The world hooks (hos_coop_world.h, patch 0005): an event from the game's C, on whichever game thread ran it.
// 1 when taken; HOS_COOP_WORLD_HELLO: 1 once the module is on. Nothing while off.
int World(std::uint32_t event, std::uint64_t a, std::uint64_t b);
// What Hookshot's world hooks have, from its hello (a, b): the first patch 0005 sent 0, 0 and had the flag applier's
// wrap. 0 until Hookshot said hello: a Hookshot without patch 0005 never does.
struct WorldLevel {
    std::uint32_t version = 0;
    std::uint64_t wraps = 0;  // a bit for each wrap id
};
constexpr WorldLevel HelloLevel(std::uint64_t a, std::uint64_t b) {
    return a == 0 ? WorldLevel{1, 1ull << 1} : WorldLevel{static_cast<std::uint32_t>(a), b};
}
WorldLevel WorldHooks();
// True when Hookshot's hooks have this wrap (hos_coop_world.h's ids).
bool HasWrap(std::uint32_t id);

// Row 223: the key items the game holds now, counted by group (coop/host/key_item_tally.hpp). Read only: plain
// guest-memory reads of the flag tables through GameFlags::get_bool (no game call, no write, no patch), so any thread
// may ask. The result is kept for half a second under a lock of its own, so a menu frame costs one copy. False
// before a game is loaded (no flag manager yet): nothing then.
bool KeyItemTallyNow(coop::host::KeyItemTally& out);
// Owner8 minimap probe: one game Bool's LIVE value (GameFlags::get_bool, read only); -1 when not readable (no manager).
int GameBoolNow(std::uint32_t hash);
// A wrapped game function (hos_coop_world.h): phase 0 before it (1: do not run it), 1 after; x = its registers.
int Wrap(std::uint32_t id, int phase, std::uint64_t* x, void* ctx);
// The Steam helper beside this game's join ended (nothing without one): before CoopHook::End, as the menu's own Leave.
void StopSteamWay();
// hos_coop_stop: CoopHook::Shutdown.
void Stop();

// Host and Join from the game's title menu (hos_coop_host.h): the module's one
// CoopHostMenu::Menu, which also answers the hos_coop_host_* exports. Stop
// leaves it first, so our own server goes after our own client.
CoopHostMenu::Menu& HostMenu();

// Row 341 (coop_talk_marks.h): a player's typing / talking / muted marks now (CoopLobby::Now()'s player: its
// PLAYER_STATUS typing bit and mutes; the voice engine's Speaking, ours Talking), one hold per player for every
// surface; and the text after their name, a letter where the pack's font list has it, else `talking_word` /
// `muted_word` (the HUD's " (talking)" / " (muted)" of before; "" none). Any thread.
std::uint8_t TalkMarks(std::uint8_t number, bool self, std::uint8_t status, std::uint8_t host_mutes,
                       std::uint8_t own_mutes);
std::string TalkSuffix(std::uint8_t marks, const std::string& talking_word = {}, const std::string& muted_word = {});

// The table's size in the first version, before pad_buttons: a Hookshot
// built from an older patch gives this much, and co-op still runs on it.
inline constexpr std::size_t kFirstApiSize = offsetof(HosCoopApi, pad_buttons);

// The game's camera block from Hookshot (hos_coop_camera: a scene draw's vertex-stage uniform buffer 3, 0x130 bytes):
// the block the emulator's renderer reads for the markers (lichii/hook/coop_camera_track.h): the draw's target size at
// 0x120, a perspective projection's w row ending (-1, 0) at 0xa8. Then the world-to-clip matrix is the 16 floats at
// 0x30 (kCameraMatrix), row-major.
inline constexpr std::size_t kCameraMatrix = 0x30 / sizeof(float);
inline bool CameraBlockOk(const float* block, float width, float height) {
    return block != nullptr && width > 0 && height > 0 && block[0x120 / 4] == width && block[0x124 / 4] == height &&
           block[0xa8 / 4] == -1.0f && block[0xac / 4] == 0.0f;
}

// The table has key_down (keys held, read on Linux: F6, F7 and the closing
// keys' release; Windows asks its own GetAsyncKeyState).
inline bool HasKeyDown(const HosCoopApi* api) {
    return api != nullptr && api->size >= offsetof(HosCoopApi, key_down) + sizeof(api->key_down) &&
           api->key_down != nullptr;
}

// The table has pad_buttons (player 1's buttons word, Ocarina notes sent).
inline bool HasPadButtons(const HosCoopApi* api) {
    return api != nullptr &&
           api->size >= offsetof(HosCoopApi, pad_buttons) + sizeof(api->pad_buttons) &&
           api->pad_buttons != nullptr;
}

// The title's Multiplayer menu can keep the module loaded with no server in
// coop.ini: the table has patch 0004's scratch (its title hooks and pad are
// there too) and LICHII_COOP_TITLE_MENU is not 0.
inline bool TitleMenuPossible(const HosCoopApi* api, const std::string& env) {
    return api != nullptr && api->size >= offsetof(HosCoopApi, scratch) + sizeof(api->scratch) &&
           api->scratch != nullptr && env != "0";
}

// What a call of hos_coop_frame does. CoopHook::OnFrame runs once per
// present, as the emulator runs it at the guest's present (loads and pause
// included); a Hookshot built from an older patch never calls the present
// site, so until one is seen it runs at the every-frame site. The callers'
// game calls need the game's context: the every-frame site only.
struct FrameWork {
    bool on_frame = false;
    bool calls = false;
};
inline FrameWork WorkAt(int site, bool present_seen) {
    FrameWork w;
    if (site == HOS_COOP_SITE_PRESENT) {
        w.on_frame = true;
    } else if (site == HOS_COOP_SITE_FRAME) {
        w.on_frame = !present_seen;
        w.calls = true;
    }
    return w;
}

// One CoopHook::OnFrame at a time. Until the first present it runs at the every-frame site (sead::MainThread), then
// at the present site (Presentation Thread): present_seen is read when a call starts, so a frame-site call still in
// its slow first run (the packs read, every part's first frame) goes on while the presents' calls begin. rc17 smoke 1
// (crash-age-0130, game B pid 99420): both threads in OnFrame at once (the enemy forms' first frame logged by both),
// two threads filling one FrameSide's pack set, and Windows' heap corruption stop (0xC0000374) a moment later.
// OnFrame's parts are written for one thread. The second caller skips that call (never waits: the present thread must
// not wait on a game frame that may wait on a present); the next present runs it.
class OnFrameGate {
public:
    bool TryEnter() noexcept { return !busy_.exchange(true, std::memory_order_acq_rel); }
    void Leave() noexcept { busy_.store(false, std::memory_order_release); }

private:
    std::atomic<bool> busy_{false};
};

// What hos_coop_draw shows now (chat, name tags; the player list while F6
// is held, the panel after F7 or with LICHII_COOP_DEBUG_PANEL=1).
CoopDraw::Scene DrawScene();

// hud-stepped-0121 (the proof of hud-fresh-0121): the last party HUD step and the last name-tag step that ran a second
// or more after the one before (a game stepped by the play-test bridge, a slow PC, a hitch), and what each showed then:
// `count` such steps so far (0 none yet), `gap_ms` that step's gap, `shown` the other players' blocks on the game's HUD
// (0 when the HUD hid them or was not there) or the name tags on the game's balloons. The bridge's state carries them
// ("slow_steps"); before hud-fresh-0121 such a step showed 0 blocks and 0 tags (testkit-0120 kit-in-play). Any thread.
struct SlowStep {
    std::uint64_t count = 0, gap_ms = 0;
    int shown = 0;
};
SlowStep PartySlow();
SlowStep TagsSlow();

// nametags-300: the name tags as the game holds them after the last step (CoopNativeTags::Balloons::Seen): our tags
// on its balloons, how many of those parts it holds open, whether the balloon screen's root pane is shown. A tag is
// seen only when its part is open and the screen root is shown. The bridge's state carries it ("name_tags"). Any thread.
struct TagsNow {
    int shown = 0, open = 0;
    bool screen_root = false;
};
TagsNow TagsSeen();

// The players on the map (Multiplayer > Settings: "Show players on map",
// "Names on map"; LICHII_COOP_MAP, LICHII_COOP_MAP_NAMES at start): count
// from the next present. Any thread.
void SetMapOptions(bool players, bool names);
// design-enemy-health-display P3: Settings > Map > Enemy hearts (LICHII_COOP_ENEMY_HEARTS), counting at once.
void SetEnemyHearts(bool on);
// Settings > Map > Party health (LICHII_COOP_PARTY_BAR): the other players' health as a bar instead of hearts, counting
// at once.
void SetPartyBar(bool on);

// hos_coop_draw2: the scene drawn, in the game look when the HUD pack's font
// and heart pictures load through the table's calls (the first call loads
// them; coop_draw.h, "The game look"). NoGameLook: hos_coop_draw was called
// instead (an older Hookshot), so the plain look for good.
void DrawWithLook(const HosCoopDraw& d);
void NoGameLook();
// The picture's size at this draw (the mouse's fractions are of it).
void NoteDrawn(const HosCoopDraw& d);

// The mouse (hos_coop_mouse): the cheats panel's rows. fx, fy: the cursor as
// a fraction of the window; event: HOS_COOP_MOUSE_*. True when taken.
bool Mouse(float fx, float fy, int event);

// Typing (hos_coop_key / hos_coop_char / hos_coop_keys_taken): the chat box.
bool TypeKey(std::uint32_t vk, bool repeat);
// chat-box-340: the history key (H, LICHII_COOP_HISTORY_KEY) asks for the last chat lines again in the chat window.
// Never takes the key: it goes on to the game too.
void HistoryKeyPress(std::uint32_t vk, bool repeat);
bool TypeChar(std::uint32_t byte);
bool KeysTaken();
// The play-test bridge's `key` (docs/playtest.md): hos_coop_key's steps (vk, no repeat), as the window's WM_KEYDOWN
// gives it (ls32-src/host/display.c), without its SDL-thread mark (the bridge's thread is not the window's). True: co-op took it (F1: its route logged as "coop: F1: ..."); false: the key is Longshot's.
bool BridgeKey(std::uint32_t vk);
// The bridge's typed characters (typing-blink-0121): hos_coop_char's steps for each byte; how many co-op took.
std::size_t BridgeChars(std::string_view text);
// The chat box or the cheats panel is open (it has the keyboard).
bool ChatOpen();
// The key that opens the chat box from now on (the Multiplayer tab's Settings
// row): LICHII_COOP_CHAT_KEY's words ("T", "F2", "off"). Takes no lock (the
// next key press picks it up), so it may be called under CoopPause's mutex.
void SetChatKey(const std::string& key);

// Whether co-op knows the game whose main has this build id (hex, 16 or more
// digits; Hookshot gives 32).
inline bool BuildSupported(const std::string& build_id_hex) {
    return build_id_hex.size() >= 16 && CoopGameBuild::Find(build_id_hex.substr(0, 16)) != nullptr;
}

// Hookshot crashes when the game makes a second Link model (any
// CoopPuppet_<Age>[_<Colour>], plain or coloured; the emulator does not).
// A co-op puppet is a stripped copy of Link. In its create, main+0x4b8240
// (the hair's setup) reads [[actor+0x270]+0x50]+0x20: component slot 10,
// which the puppet does not have, and more such null reads follow in its
// update. The emulator reads them as 0; Hookshot crashed ("CRASH ... guest
// 0x20" in BaseProcCreateAndDeleteThread, reports/hs-puppets-b.md). Our
// Hookshot patch 0002 (nx2/coop_puppet_guard.py, host/coop_null_page.c) makes
// them read 0 there too. AllowLinkPuppets: LICHII_COOP_HOOKSHOT_LINK_PUPPETS=1
// / 0 force it; unset, Link puppets are made when the guard is in this
// longshot.exe (always on Linux, where the guest window is readable whole).
inline bool AllowLinkPuppets(const std::string& env, bool guard_in_exe) {
    if (!env.empty()) {
        return env != "0";
    }
    return guard_in_exe;
}

// Refused while not allowed: other players then show as their Navi only.
inline bool RefuseCreate(const std::string& actor, bool allow) {
    return !allow && actor.rfind("CoopPuppet_", 0) == 0;
}

// The actors whose create or update reads through null (coop_null_page.h): our Link puppets (CoopPuppet_) and
// the enemy forms (CoopForm_, CoopFormCopy_, CoopFormFoe_: row 480). Not CoopNative_ (the game's own complete
// Player). The null page is armed before the first of them is made.
inline bool NeedsNullPage(const std::string& actor) {
    return actor.rfind("CoopPuppet_", 0) == 0 || actor.rfind("CoopForm", 0) == 0;
}

// Refused because the null page could not be armed (coop_null_page.h Arm
// false: the guest's first MB is not where it should be, or could not be
// committed). A held bow or slingshot reads the wearer's Player component in
// the game's bow update (f_82deee60, guest 0x7d8: the host crash of player
// report 131 when a guest joined holding the slingshot; patch 0038 guards that
// one read, a game built without it still makes it), the worn gear and
// the puppet's own update read its other missing components: with null reads
// faulting no Link puppet is safe, so none is made and other players show as
// their Navi. HOS_COOP_NULL_READS=0 is the test switch that wants the faults
// (as shipped): puppets are still made there.
// Row 480 (reports/design-crash-480.md): a form of the Lizalfos family (CoopForm_ / CoopFormCopy_ / CoopFormFoe_
// x Dinolfos, MiddleBoss_Lizalfos) reads through null too, in the game's AI build of its create: its action root
// binds RotateEndAngle to the movement-control sequence the form pack strips. So forms are refused here alike.
inline bool RefuseUnarmed(const std::string& actor, bool armed, const std::string& null_reads_env) {
    return !armed && null_reads_env != "0" && NeedsNullPage(actor);
}

}  // namespace CoopHookshot

// Row 229 (coop_voice_hookshot.cpp): Longshot's Insert-menu microphone for the voice's Default (CoopVoice::SetGameMic),
// read on the game frame with no lock of ours held, at most every 3 s while voice is on.
namespace CoopVoiceGameMic {
void Poll();
}  // namespace CoopVoiceGameMic
