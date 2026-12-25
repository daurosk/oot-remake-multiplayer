// SPDX-License-Identifier: GPL-3.0-or-later
// The Squadala window's link to the module (protocol "squadala-ui", version 1; design-longshot4-ui section 1).
//
// On Longshot v4 the co-op tabs that lived in Hookshot's Insert menu (hos_coop_menu.h) are drawn by a script system mod
// of our build (mods/squadala-ui, embedded as system/squadala). The mod talks to the module over one local endpoint
// (a named pipe on Windows, a unix socket elsewhere) with length-framed JSON, and is a renderer only: every rule stays
// in the module. The messages are the hos_coop_menu exports, message for message: `page` is hos_coop_menu_page,
// `input` is hos_coop_menu_input, `want` is hos_coop_menu_wanted, `text` is the window's text field.
//
// This file is the part with no OS in it: the frame codec, the JSON the messages are made of, the bounded outbox and
// the session (what each message from the mod does, what the module sends while a tab shows). The server thread that
// owns the endpoint is coop_ui_ipc_os.cpp; the menu functions it calls are given to the session as a Menu, so the
// tests run it against a fake.
//
// Framing: u32 little-endian length N, then N bytes of UTF-8 JSON (one object), N <= kMaxFrame. Bytes arrive in pieces
// of any size: FrameReader gathers them. A frame over kMaxFrame, or a frame that is not a JSON object, closes the
// connection (the mod reconnects). Unknown `t` and unknown fields are ignored (forward compatible).
#ifndef COOP_UI_IPC_CODEC_H
#define COOP_UI_IPC_CODEC_H

#include <cstddef>
#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop_mods_edits.h"
#include "coop_player_report.h"
#include "hos_coop_menu.h"
#include "hos_coop_menu_picture.h"

namespace CoopUiIpc {

inline constexpr int kVersion = 1;
inline constexpr std::size_t kMaxFrame = 60000;   // (ipc sends at most 65,536 bytes a send: ipc.md limits)
inline constexpr std::size_t kMaxOutbox = 256;    // frames waiting to be written
inline constexpr int kTickMs = 33;                // the server's wait: page checks at most 30 a second
inline constexpr std::uint64_t kPictureMs = 100;  // a changed `picture` at most 10 a second (design 1.2 budgets)

// ---- framing ----

// The frame for one JSON text: its length (u32 LE) then the text. Empty when the text is over kMaxFrame.
std::string Frame(std::string_view json);

// Gathers the bytes as they come and gives whole frames. Once failed (a frame over kMaxFrame), it stays failed.
class FrameReader {
public:
    // false: the stream is broken (an oversize frame); the connection is closed.
    bool Feed(const char* data, std::size_t n);
    // The next whole frame's text, if one is there.
    std::optional<std::string> Next();
    bool failed() const { return failed_; }
    void Reset() {
        buf_.clear();
        at_ = 0;
        failed_ = false;
    }

private:
    std::string buf_;
    std::size_t at_ = 0;   // where the next frame starts in buf_
    bool failed_ = false;
};

// ---- text ----

// The code points of a UTF-8 text; a byte that starts no valid sequence (or an overlong, a surrogate, past U+10FFFF)
// is skipped, so a broken text types what it can.
std::vector<std::uint32_t> DecodeUtf8(std::string_view text);
// A JSON string literal (quotes included) for a UTF-8 text; control characters escaped; nullptr-safe callers pass "".
std::string JsonString(std::string_view text);

// ---- endpoint ----

// The endpoint's name for a game process: "squadala-ui-<pid >> 16>-<pid & 65535>" (a manifest range is 0-65535 and a
// Windows pid can be larger). Windows: \\.\pipe\<name>; elsewhere <dir>/<name>.
std::string EndpointName(std::uint32_t pid);
// The unix socket's folders in the order the mod tries them: $XDG_RUNTIME_DIR, $TMPDIR, /tmp (set and absolute only).
std::vector<std::string> SocketDirs(const char* xdg_runtime_dir, const char* tmpdir);

// ---- messages ----

// hos_coop_menu_input's event for an `input` message's `ev`; nullopt for an unknown word (the frame is ignored).
std::optional<int> InputEvent(std::string_view ev);

// design-menu-ux 3.4 (G6): what the v4 window's `page` carries beyond hos_coop_menu.h's page (that v3 export is not
// edited; a v3 build shows no tint). Asked right after the page on the same thread, so it is the same page's.
struct PageExtra {
    std::vector<std::uint8_t> tint;              // each row's colour (coop_menu_tint.h); a row past the end: 0
    std::array<std::uint32_t, 16> player_rgb{};  // tint 1..16's colour, 0xRRGGBB (the player's name colour)
    bool end = false;                            // open at the rows' end and follow it (the chat)
    // The typing row's whole text (CoopPauseMenu::View::field): the page's `field`. nullopt: the row's value less
    // its "_" cursor.
    std::optional<std::string> field;
};
// A page with `end` over this many bytes loses its OLDEST history first (design-menu-ux 3.3): its leading HEADING and
// NOTE rows, a message at a time (a name row and the untinted text rows under it), never a row that can be selected.
inline constexpr std::size_t kPageBudget = 50000;
// The window's text field takes a value of at most this many bytes (Longshot v4's ui caps, TEXT_BYTES) and refuses the
// whole update over it. A longer `field` goes as "": the row's value is its hint, what is typed or pasted replaces the
// text, Enter alone keeps it. What the field sends back is not limited by it.
inline constexpr std::size_t kFieldMax = 4096;

// The `page` message for a tab's page (strings copied at once, as hos_coop_menu.h asks). Rows carry `tint` when it is
// not 0; the page carries `end` 1, and `tint_rgb` (16 "#rrggbb") when a row has a player's tint, and `cut` (the
// rows dropped at the front: the window's row numbers are the module's minus cut) when the budget cut any.
std::string PageJson(int tab, std::uint64_t rev, const HosCoopMenuPage& page, const PageExtra* extra = nullptr);

// The `picture` message's body for a tab's picture (hos_coop_menu_picture.h): `live` and its shapes, each
// [rgba, outline, x0, y0, x1, y1, ...]; at most HOS_COOP_MENU_MAX_SHAPES, 3 to HOS_COOP_MENU_SHAPE_POINTS points each
// (a shape with fewer points is left out). `filled` false: no picture (the mod hides its square).
std::string PictureBody(int tab, bool filled, const HosCoopMenuPicture& picture);

// What the window asks before the module's own restart (row 0072, `want restart`).
struct RestartAsk {
    // true: the module restarts through the kit's start file (hos_coop_restart.h KIT_SPAWN / KIT_EXIT) on `restart yes`;
    // false: this game is not the kit's (started by hand, local co-op on one PC): Longshot's own restart, which the mod
    // asks of Longshot Builder (modsHost.restartToApply), as v3's Hookshot restarted such a game itself.
    bool kit = false;
    std::string text;   // the question, in the player's language ("Restart the game now?")
};

// The frames waiting to be written, oldest first. Full: the oldest `page` (or `picture`) is dropped, never an answer.
class Outbox {
public:
    enum class Kind { kAnswer, kPage };
    void Push(Kind kind, std::string frame);
    bool Empty() const { return frames_.empty(); }
    std::size_t Size() const { return frames_.size(); }
    std::string Pop();
    void Clear() { frames_.clear(); }
    std::size_t dropped() const { return dropped_; }

private:
    struct Item {
        Kind kind;
        std::string frame;
    };
    std::deque<Item> frames_;
    std::size_t dropped_ = 0;
};

// The module's side as the session calls it: the hos_coop_menu exports, and the window's text field.
struct MenuCalls {
    std::function<int()> tabs;
    std::function<const char*(int tab)> tab_name;
    std::function<int(int tab, HosCoopMenuPage* out)> page;
    // design-menu-ux G6: the same page's tints and `end` (PageExtra), asked right after `page` on the same thread.
    // Unset or false: none (no tint, no end).
    std::function<bool(int tab, PageExtra* out)> page_extra;
    std::function<int(int tab, int event, int arg, int arg2)> input;
    std::function<int()> wanted;   // once: each call says the next thing (hos_coop_menu_wanted)
    // The window's text field: the typed row's whole text (code points). false: that row is not being typed into.
    std::function<bool(int tab, int row, const std::vector<std::uint32_t>& text)> set_text;
    // The Mods page's edits on v4 (coop_mods_edits.h, design-longshot4-p4 2.9 P-A): sent at each tick as answers (never
    // dropped), mods_r / mods_changed handed back. Unset: no edits go out. now_ms: a steady clock (the 5 s answer limit).
    CoopModsEdits::Edits* mods = nullptr;
    std::function<std::uint64_t()> now_ms;
    // hos_coop_menu_picture (patch 0019): the tab's picture beside its page, `window`/`aspect` set from the window's
    // last `rect` (all 0 while it sent none or its picture's place is not open: the flat picture). 1: filled.
    std::function<int(int tab, HosCoopMenuPicture* out)> picture;
    // `want restart`'s words and kind (row 0072), asked when the module wants it.
    std::function<RestartAsk()> restart_ask;
    // The window's answer to `want restart`: true = restart now (the module through the kit's start file).
    std::function<void(bool yes)> restart;
    // design-ingame-bug-report-0153: the window's `report` (its Report a problem key was pressed in play): the picture
    // Longshot saved, nothing when none could be taken.
    std::function<void(std::optional<std::string> picture)> report;
    // The small picture beside the tab's page (the Report a problem page's), nullptr none: sent as `preview` when its
    // rev changes, and once with w 0 when it goes.
    std::function<std::shared_ptr<const CoopPlayerReport::Preview>(int tab)> preview;
};

// The live picture's place as the window said it last (`rect`): fractions of the game's picture (y down) and its
// width over its height.
struct Rect {
    int tab = -1;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    float aspect = 0;
    bool open = false;
};

// One connection's state: built when the mod connects, dropped (Close) when it goes.
class Session {
public:
    Session(MenuCalls menu, std::string module_version) : menu_(std::move(menu)), module_(std::move(module_version)) {}

    // A frame from the mod. false: it is not a JSON object (the connection is closed).
    bool Receive(std::string_view json);
    // The server's tick (every kTickMs while connected): the shown tab's page when it changed, tab names when they
    // changed, and what the module wants of the window. Nothing before `hello`.
    void Tick();
    // The same at a given time (ms, any steady clock): the picture's 10-a-second budget counts by it (tests).
    void Tick(std::uint64_t now_ms);
    // The connection went: the shown tab is hidden as the menu closing did (HOS_COOP_MENU_HIDE).
    void Close();

    Outbox& out() { return out_; }
    int shown() const { return shown_; }
    bool greeted() const { return greeted_; }
    int version() const { return version_; }
    bool caps_mods() const { return caps_mods_; }   // the window's hello had caps "mods": it can edit the mods list
    const Rect& rect() const { return rect_; }

private:
    void SendTabs(bool force, const char* type);
    void SendPage(int tab, bool force);
    void SendPicture(int tab, std::uint64_t now_ms);
    void SendPreview(int tab);
    void Show(int tab);
    void Hide(int tab);

    MenuCalls menu_;
    std::string module_;
    Outbox out_;
    bool greeted_ = false;
    int version_ = 0;
    bool caps_mods_ = false;
    int shown_ = -1;
    std::vector<std::string> tabs_;
    std::string last_page_;   // the last page sent for shown_ (its JSON without rev)
    int row_cut_ = 0;         // rows the last page sent dropped at its front (kPageBudget): added to the window's rows
    std::uint64_t rev_ = 0;
    Rect rect_;
    std::string last_picture_;   // the last picture sent for shown_ (its body without rev; "": none sent)
    std::uint64_t picture_ms_ = 0;
    bool picture_sent_ = false;   // (picture_ms_ holds a time)
    std::uint64_t picture_rev_ = 0;
    std::uint64_t preview_rev_ = 0;   // the preview the window has (0 none)
};

}  // namespace CoopUiIpc

#endif
