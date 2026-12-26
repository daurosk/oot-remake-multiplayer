// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op's chat as the game's own UI (docs/native-ui.md): no overlay, nothing drawn.
//
// Everything is the game's banner (SimpleInfo_00: its W_Bg_00 frame, its T_Text_00 line in the game's font, its own
// in and out animation): the chat lines ("Saria: hi", in the speaker's colour, a long line in pages), the room notices
// ("Ruto joined"), the line being typed (the chat box, T: "you: hello_") and the held line of down but not out.
//
// Not the game's MessageInGame_00: that screen is the game's voice SUBTITLE line (docs/game-ui.md, "The message
// window"): no frame pane at all, its name plate shown only while the player's option "Subtitle Speaker-Name Display"
// is on and the whole line only while "Subtitle Display" is on. Chat there was a bare word at the bottom, no name
// (proof-01112-c run 3), and nothing at all with subtitles off.
//
// How: a game text pane shows its text from a message reference {const char* utf8, u32 bytes, i64 -1} and keeps the
// pointer, so our texts live in one block of guest memory from the game's malloc (TextRing), and the reference goes
// to the game's own pane setter (f_8045b970). The game's functions and fields are in addr, as main+ offsets of build
// e0f3ccfaf50065ae (game 1.1.1, the only one co-op supports), each checked on that build's main (docs/game-ui.md).
//
// Split for tests: the pure parts (Clean, SplitSpeaker, Columns, Width, Wrap, ChatFeed, TypingLine) and the game steps
// (TextTint, Banner), which go through the Game interface (the module's guest memory and its game call), so
// tests/hookshot/native_ui_test.cpp runs them on a pretend game.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "coop_text_slots.h"

namespace CoopNativeUi {

// ---------------------------------------------------------------- the game
// main+ offsets (main at 0x80020000 on Longshot and Hookshot). Each checked on the 1.1.1 main with tools/game_scan
// (docs/game-ui.md, "The banner", "Text colour").
namespace addr {
// The banner (UISimpleInfoScreen; what its constructor at 0x8069c778 stores in the object).
inline constexpr std::uint64_t kInfoVtable = 0x4bed7c8;       // 0x84c0d7c8
inline constexpr std::uint64_t kInfoOpenMode = 2;             // slot 5's mode (the game's f_83419b10: 2 or 3)
inline constexpr std::uint64_t kInfoOpenDirect = 3;           // slot 5's mode 3: 'open_Direct', up at once, no 'open' played
inline constexpr std::uint8_t kStateClosing = 3;              // +0x1a6 while its 'close' plays
// revive-bar-0131-2: the game's banner queue (main 1.1.1, read by disassembly; the manager's +0x520 POINTS to it).
// Game code posts its info lines with
// f_804d4180(queue, kind, text) (8 slots of 0x58 at +0x8, their count at +0x4); f_833ce070, run each frame by the menu
// manager's step (0x8342a8a0), shows them on SimpleInfo_00. While nothing is posted and the banner is open (state 2, no
// close asked) it adds the frame's delta (the object at main+0x4e94b20, +0x10) to +0x2c8 and, past 180 (about 3 s;
// the owner's rc1 pages: every one shut 2-4 s after it opened, none by us), CLOSES THE BANNER (slot 6, -1), whoever's
// it is: the held line blinked out each ~3 s. The game keeps one of its own up longer by posting it again (f_804d4180
// writes 0 to +0x2c8). A posted line while another banner is up: the queue closes it with request -4, then opens its
// own (f_83419b10).
inline constexpr std::uint64_t kMenuManagerAt = 0x4e7cfa8;    // main+: the global holding the menu manager (*0x84e9cfa8)
inline constexpr std::uint64_t kInfoQueue = 0x520;            // the menu manager's pointer to its banner queue
inline constexpr std::uint64_t kInfoQueueCount = 0x4;         // s32: lines posted, not shown yet
inline constexpr std::uint64_t kInfoQueueIdle = 0x2c8;        // f32: the open banner's time; closed past 180
inline constexpr int kCloseForQueued = -4;                    // +0x1a5 when the queue closes the banner for its own line
inline constexpr std::uint64_t kInfoType = 0x2b0;             // its "Type" animation (slot 93 f_80de2490 finds it)
inline constexpr std::uint64_t kAnimFirstFrame = 0x2d0fe0;    // f_802f0fe0 (animation): at its first frame, stopped
// A screen's request and state.
inline constexpr std::uint64_t kScreenRequest = 0x1a5;        // s8: open raises it, close lowers it
inline constexpr std::uint64_t kScreenState = 0x1a6;          // u8: 2 open (slot 72)
inline constexpr std::uint8_t kStateOpen = 2;
// Every screen: its layout; the UI manager's screens.
inline constexpr std::uint64_t kScreenLayout = 0x28;
inline constexpr std::uint64_t kUiManagerGot = 0x4c7e098;     // **this: the UI manager
inline constexpr std::uint64_t kUiCount = 0x8;                // u32
inline constexpr std::uint64_t kUiScreens = 0x10;             // the screens' pointers
inline constexpr int kSlotOpen = 5;                           // vtable slot: open (screen, mode), f_804d6100
inline constexpr int kSlotClose = 6;                          // vtable slot: close (screen, -1), f_802f6990
// Text panes.
inline constexpr std::uint64_t kSetPaneText = 0x43b970;       // f_8045b970 (layout, "Pane", &ref, 1, 0): @ alias too
inline constexpr std::uint64_t kPaneByName = 0x76e2b0;        // f_8078e2b0 (layout, "Pane") -> the pane, or 0
inline constexpr std::uint64_t kPaneFlags = 0xa8;             // u32: bits 22..25 the kind, 2 a text pane
inline constexpr std::uint64_t kPaneSizeDirty = 0x152b260;    // f_8154b260 (pane): its size marked changed. The end of
                                                              // the game's SetSize, f_8154b220 (pane, s0 w, s1 h), whose
                                                              // s1 our call cannot give (docs/game-ui.md)
inline constexpr std::uint64_t kPaneSizeAt = 0x58;            // f32 x2: a pane's own width, height (CoopPauseTab)
inline constexpr std::uint64_t kSetColour0 = 0x150c740;       // f_8152c740 (text box, float rgba[4]): +0x1d4
inline constexpr std::uint64_t kSetColour1 = 0x150c810;       // f_8152c810 (text box, float rgba[4]): +0x1e4
inline constexpr std::uint64_t kBoxColour0 = 0x1d4;           // the two colours as the text box keeps them
inline constexpr std::uint64_t kBoxColour1 = 0x1e4;
inline constexpr std::uint64_t kBoxText = 0xf0;               // the text box's text pointer (f_80459680 keeps it there)
// Pane names the game has in its read-only data.
inline constexpr std::uint64_t kNameT_Text_00 = 0x3dc2306;    // "T_Text_00"
inline constexpr std::uint64_t kNameT_Message_00 = 0x3d2fef3; // "T_Message_00" (0x83d4fef3, checked on 1.1.1's main)
inline constexpr std::uint64_t kNameT_Name_00 = 0x3cf41c6;    // "T_Name_00" (0x83d141c6, checked)
// The game's malloc (CoopPuppet::addr::kMalloc).
inline constexpr std::uint64_t kMalloc = 0x14c6c90;
}  // namespace addr

// The module's view of the game: guest memory, calls on the game's thread, and where main is.
class Game {
public:
    virtual ~Game() = default;
    virtual bool Read(std::uint64_t address, void* out, std::size_t size) = 0;
    virtual bool Write(std::uint64_t address, const void* in, std::size_t size) = 0;
    // x0..x4; nothing when there is no function there.
    virtual std::optional<std::uint64_t> Call(std::uint64_t function, const std::array<std::uint64_t, 5>& x) = 0;
    // x0..x7, for the game's calls with more than five arguments (CoopNativeIcon::Make); nothing when not given.
    virtual std::optional<std::uint64_t> CallWide(std::uint64_t function, const std::array<std::uint64_t, 8>& x) {
        (void)function;
        (void)x;
        return std::nullopt;
    }
    // x0 and s0 (e.g. an animation stopped at a frame); nothing when this game makes no float calls (the default).
    virtual std::optional<std::uint64_t> CallFloat(std::uint64_t /*function*/, std::uint64_t /*x0*/, float /*s0*/) {
        return std::nullopt;
    }
    virtual std::uint64_t Main() const = 0;
    std::uint64_t At(std::uint64_t main_offset) const { return Main() + main_offset; }
};

// ---------------------------------------------------------------- text
// The game's message text is UTF-8 with tags (byte 0x0E, then u16 group, u16 type, u16 size, the parameters). Text
// from other players must never carry one: Clean drops every byte below 0x20 (0x0E too) and DEL (a tab or a line
// break becomes a space; with `keep_breaks` a '\n' stays, Wrap's own), turns a bad UTF-8 sequence into '?', and cuts
// at a whole character within `max_bytes`.
std::string Clean(std::string_view utf8, std::size_t max_bytes, bool keep_breaks = false);

// A chat line as the hook keeps it ("Saria: hello", "you: hi") split into the speaker and what was said. A line with
// no ": " has no speaker.
struct Said {
    std::string speaker;
    std::string text;
};
Said SplitSpeaker(std::string_view line);

// How many characters a text is, in columns: a Latin letter 1, a Chinese, Japanese or Korean one (and full-width
// forms) 2. Only for how long a page shows (ChatFeed::Seconds): how WIDE it shows is Width.
std::size_t Columns(std::string_view utf8);

// How wide a text shows on the game's text panes, in hundredths of an em (the font's size), each character by its
// advance in the game's own font once SetFontWidths has it, else by kGuess*: never less than the widest of the
// game's Latin fonts (Cetra Display Pro Regular and Medium, Clarimo UD PE Regular and DemiBold, read for this; "W"
// is 1.10 em, "i" 0.28), so a guessed line is never wider than it measures. A Chinese, Japanese or Korean character
// (and full-width forms) is 1 em: those fonts' own full-width advance.
std::size_t Width(std::string_view utf8);
inline constexpr std::size_t kGuessSpace = 30, kGuessNarrow = 40, kGuessSlim = 50, kGuessLower = 66,
                             kGuessUpper = 82, kGuessBroad = 100, kGuessWidest = 112, kWideWidth = 100;
// The game's own font file (an OpenType or TrueType font: the HUD pack's font-medium.otf, the Latin font of the
// game's Normal font set, coop_hud) read for each character's advance (its cmap and hmtx tables). False, and the
// guesses stay, when the bytes are not such a font. From any thread; once is enough.
bool SetFontWidths(const std::vector<std::uint8_t>& font);
// The advances read from a font (SetFontWidths' parse), by code point, in hundredths of an em; empty when the bytes
// are not a font it can read (the cmap needs format 4 or 12). For tests.
std::vector<std::pair<std::uint32_t, std::uint16_t>> FontWidths(const std::vector<std::uint8_t>& font);
void ResetFontWidths();   // the guesses again (tests)

// The text in pages of at most `lines` lines of at most `width` (Width) each (lines joined by '\n', which the game's
// text panes break at), broken at spaces where it can, inside a word only when the word alone is too long. Never
// empty for a text with something in it.
std::vector<std::string> Wrap(std::string_view clean, std::size_t width, std::size_t lines);

// What fits on the banner's line (SimpleInfo_00's T_Text_00 is 2100 x 86 at 0.8 in the 3840x2160 layout, inside its
// W_Bg_00 frame of 1880 x 136: one line). The bar is the game's own: its widest banner text in any language
// (LayoutMsg/SimpleInfo_00, read from the 1.1.1 romfs for this: German, French, Italian, Spanish and Polish lines of
// 57 to 62 letters, 27.3 em in Cetra Display Pro Medium, the font the pack carries; English's widest is 22.0 em) fits
// that pane on one line, so 26 em of ours does, whatever the window size (the layout scales as one). A page is never
// wider; NOT seen on screen yet (the LANE1 screenshot list in reports/menu-chat-01113.md).
inline constexpr std::size_t kBannerWidth = 2600, kBannerLines = 1;
// owner-top-text-cut-short-0152 (owner, v0.15.1 shot: "Wolf got the Deku Nuts, the ..."; "The text should go across
// the screen"): kBannerWidth is the game's own pane (about half the picture), so a notice of ours was paged at 26 em
// and its first page ended " ..." far from the screen's edge. While a line of ours is up, Banner widens the game's own
// T_Text_00 and its frame W_Bg_00 as the game's SetSize does (f_8154b220; their sizes given back for the game's own lines),
// so our line has kBannerWideWidth: 40 em, T_Text_00 2100 -> about 3230 of the 3840 picture, the frame grown as much.
// Only when the strip the line is drawn on (C_Capture_00, P_Capture_00) has the room: the pack stores both wide.
inline constexpr std::size_t kBannerWideWidth = 4000;
// The room a line of ours has on the banner now: kBannerWideWidth once the banner's two panes were found with their
// sizes (Banner, this session) and no widen failed, else kBannerWidth. Any thread.
std::size_t BannerWidth();
void ResetBannerWidth();   // kBannerWidth again (tests)
inline constexpr std::size_t kNameWidth = 900;   // a speaker's name at most (the rest of the line is said)
// A line too long for one banner page as the banner shows it (hud-fit-0120): pages of about the same width (the
// narrowest Wrap that still needs no more pages), each but the last ending " ..." and each but the first starting
// "... ", every page at most `width`. Before, the greedy Wrap filled each page and left the rest alone: the host's
// "A loaded a save - the group follows it (26 items, ... 5 other things changed)" (58 em) ended on a page of only
// "things changed)" (gate-hud shot of 2f734963a, B), which read as a cut line. One page: Wrap's, as it is.
// A number stays on the page of its word ("life 112%", "2 players"; NEXT294: "Difficulty: Easy, 2 players: life ..."),
// unless the two are wider than a page.
std::vector<std::string> BannerPages(std::string_view clean, std::size_t width);
inline constexpr const char* kMoreMark = "...";

// ---------------------------------------------------------------- chat
inline constexpr std::size_t kSpeakerBytes = 48;
inline constexpr std::size_t kTextBytes = 240;  // the protocol's chat limit is below this

struct ChatIn {            // CoopHook::ChatLine, without the hook (a notice already in the player's language)
    std::string text;
    bool notice = false;
    std::uint64_t age_ms = 0;
    std::uint32_t colour = 0;  // the speaker's colour, 0xRRGGBB; 0: the game's own
    // design-chat-global-private-0143 P3: a private line (CoopChat::Channel::whisper), and one we wrote ("you -> ...")
    bool whisper = false;
    bool mine = false;
    bool held = false;   // CoopDbno::BannerUse::held: the held line says it, so it is no page (Update's `take`)
};

struct Shown {
    std::string speaker;  // "" for a notice
    std::string text;     // one page: what fits the banner's line after "speaker: "
    bool notice = false;
    bool first = true;          // the line's first page (a later page is never dropped as stale: its line has begun)
    float seconds = 0.0f;       // how long the banner shows it
    std::uint64_t came_ms = 0;  // when it came (ChatFeed)
    std::uint32_t colour = 0;   // the speaker's, 0xRRGGBB; 0: the game's own
};

// The page as the banner's line: "speaker: text", or the text alone.
std::string BannerText(const Shown& page);

// New chat lines in, one page at a time out, as fast as the banner shows them. A line is new once: lines are told
// apart by text and the time they came (now - age, in steps of kSameMs). A long line is several pages, in turn, each
// "speaker: " and what fits after it. While one shows the rest wait; at most kWaiting pages wait (the oldest goes); a
// line older than kStaleMs when its turn comes is dropped, every page of it (a line already begun shows to its end),
// so a burst from 16 players never lags.
class ChatFeed {
public:
    static constexpr std::size_t kWaiting = 16;
    static constexpr std::uint64_t kSameMs = 500;
    static constexpr std::uint64_t kStaleMs = 20000;
    // A line that came longer ago than this is never taken as new (its seen mark is forgotten; the hook still serves
    // its last lines at any age).
    static constexpr std::uint64_t kForgetMs = 10 * kStaleMs;

    ChatFeed() = default;
    // chat-box-340: `talk`: pages for the chat window (TalkPages: the speaker on its own plate; TalkSeconds).
    explicit ChatFeed(bool talk) : talk_(talk) {}
    // Which new lines this feed queues (none given: all). Every line, taken or not, is seen once by every feed that
    // is updated with it, so a line goes to one feed only, decided when it first comes.
    using Take = std::function<bool(const ChatIn&)>;
    void Update(const std::vector<ChatIn>& lines, std::uint64_t now_ms, const Take& take = {});
    // The next page to show once the banner is free at `now_ms`; it is then busy for that page's seconds.
    std::optional<Shown> Next(std::uint64_t now_ms);
    // chat-box-340 (H): these lines again from `now_ms`, in place of what waits, whether seen or not (the last few
    // of the history, asked for).
    void Again(const std::vector<ChatIn>& lines, std::uint64_t now_ms);
    // A page Next gave that could not be shown yet: first again, and the banner not busy.
    void PutBack(Shown line);
    bool Busy(std::uint64_t now_ms) const { return now_ms < busy_until_; }
    std::size_t waiting() const { return waiting_.size(); }
    // Others' chat lines dropped since the last call (too many waiting, or stale when their turn came): never shown,
    // history only. Our own ("you") and notices are not counted (msg-notice-0131).
    std::size_t TakeDropped() { return std::exchange(dropped_, 0); }

    // How long a page shows: 3 s and 60 ms a column, at most 6 s.
    static float Seconds(std::size_t columns);

private:
    void Queue(const ChatIn& line, std::uint64_t came);   // its pages at the end of what waits
    std::set<std::pair<std::string, std::uint64_t>> seen_;
    std::deque<Shown> waiting_;
    std::uint64_t busy_until_ = 0;
    bool primed_ = false;  // the lines there before the first Update are not shown again
    bool talk_ = false;
    std::size_t dropped_ = 0;
};

// The line being typed as the banner shows it: the speaker, then the end of the typed text that fits the line after
// "speaker: " ("..." before it when it does not all fit), a caret, and "(not sent)" after a send that failed. A
// failed line is in kFailedColour (the text box's own colours, as a speaker's): it is plain at a glance that it did not
// go, the line kept for another Enter; the caller gives a line that did not fail the speaker's colour.
inline constexpr std::uint32_t kFailedColour = 0xFF5A4A;
inline constexpr float kTypingSeconds = 60.0f;  // kept up while typing (shown again before it runs out)
Shown TypingLine(std::string_view speaker, std::string_view typed, bool failed, std::string_view not_sent = "(not sent)");

// ---------------------------------------------------------------- guest text
// A message reference as the game reads it.
struct Ref {
    std::uint64_t text = 0;
    std::uint32_t bytes = 0;
    std::uint32_t pad = 0;
    std::int64_t end = -1;
};
static_assert(sizeof(Ref) == 24);

// Texts in one guest block, in turn: slot i holds a Ref, then up to kSlotText bytes of text and its 0. A slot is used
// again only after kSlots others, long after its line has left the screen. The block's last kScratchBytes are scratch
// for a call's arguments (a colour).
class TextRing {
public:
    static constexpr std::size_t kSlotBytes = 512;
    static constexpr std::size_t kSlotText = kSlotBytes - sizeof(Ref) - 1;
    static constexpr std::size_t kSlots = 48;
    static constexpr std::size_t kScratchBytes = 64;
    // Slots after the ring for the held banner line, used in turn (banner-steady-0121): a new text goes into one the
    // text box does not show, so the game never reads a text of ours while we rewrite it. give-revive-0130: the text
    // box keeps only the pointer (game-ui.md Text, +0xf0) and the picture is drawn 1 to 3 frames after the game's step,
    // so a slot the box showed a frame ago may still be read: with two slots and the revive's share changing every
    // frame ("Saria is reviving you  0:45  NN%"), each slot was rewritten one frame after it left the box and the line
    // blinked while a player was helped up. Eight slots, each written again only kFixedReuseMs after the box stopped
    // showing it (Banner::Step: three frames at 30 fps and more), whatever the frame rate.
    // Row 411: 150 ms was under rc9's own stalls in play (150 to 225 ms): now CoopTextSlots' rule as every text box
    // of ours (4 steps AND 250 ms), with 12 slots so a line changing every frame at 30 fps is still set each frame.
    static constexpr std::size_t kFixed = 12;
    static constexpr std::uint64_t kFixedReuseMs = CoopTextSlots::kReuseMs;
    static constexpr std::size_t kBlockBytes = kSlotBytes * (kSlots + kFixed) + kScratchBytes;

    void SetBlock(std::uint64_t base) { base_ = base; }
    bool HasBlock() const { return base_ != 0; }
    // Whether a guest address is in the block (a text of ours).
    bool Owns(std::uint64_t address) const { return base_ != 0 && address >= base_ && address < base_ + kBlockBytes; }
    // Writes the text (cleaned again, cut to kSlotText at a character; '\n' kept) and its Ref; the Ref's guest
    // address, or 0 when it could not be written.
    std::uint64_t Put(Game& game, std::string_view text);
    // Fixed slot `index` (< kFixed) written with the text: its Ref's address, or 0. Fixed slots never walk round the
    // ring (a line re-set every second, the held line's clock); the caller writes one the text box does not show.
    std::uint64_t PutFixed(Game& game, std::size_t index, std::string_view text);
    std::uint64_t Scratch() const { return base_ == 0 ? 0 : base_ + kSlotBytes * (kSlots + kFixed); }

private:
    std::uint64_t base_ = 0;
    std::size_t next_ = 0;
};

// ---------------------------------------------------------------- game steps
// Which listed screen is live: one the module may hand out and call into (party-hud-crash-c126).
//
// A screen in the UI manager's list is not yet (or no longer) a running screen: the status screen with the hearts is
// listed from the title on, with the same screen and layout addresses (and the layout's vtable) as in play, but it
// first runs at the first play frame; called into before that (Hud::Find, MakeLive) its layout's parts walked into
// the scene loader's memory and both games crashed (runs row-53-tot-probe-c126 06:58, party-hud-crash-c126-05b2d8c7
// 08:25). The probe of 967cac67d (reports/party-hud-crash-c126-4.md) read the fields on both games: the window is the
// save's load, from the title to the first play frame; in it the status screen's update has not run (patch 0018) and
// patch 0018's HUD screen has not run yet; from the first play frame on the HUD screen runs.
//
// So a screen is live when no scene loads (Sequence_IsLoadingBanc: on through the boot, the whole title and every
// load; SetSceneLoading) and either
//  - its own update ran in the last 100 ms (patch 0018's running screens, Menu::Runs), or
//  - patch 0018's HUD screen has run since the last scene load ended (the game's play UI is up: its listed screens are
//    built; the banner runs only while open, so chat opens a shut banner by this one).
// Nothing is live with an exe whose patch 0018 does not say the running screens and the HUD's (fail closed: the native
// UI waits). The frame site sets both each frame before any screen work (coop_hookshot.cpp). Every path that calls
// into a screen outside that screen's own update goes through ScreenLive: ScreenByVtable (here and CoopNativeTags'),
// ScreenLayout (so PaneTextBox, the banner, CoopPartyHud::Hud and BarePart) and CoopPauseTab's strip-to-pages calls
// (g_pages_layout). CoopMapPage::SearchStatus asks Menu::Runs itself; a screen's own update (CoopPauseTab::OnScreen,
// CoopTitle in the title screen's hook, CoopModsRuntime) is live by definition. Any thread.
void SetSceneLoading(bool on);
bool SceneLoading();
// party-hud-crash-c126-6: the title's menu is up (CoopTitle::Up, set at the frame site with SetSceneLoading). The game's
// Sequence_IsLoadingBanc is on through the boot's title but NOT through a title reached from play (the pause menu's
// Title Screen: play -> title with no scene load), where every play screen co-op knew is freed. So the title counts as
// no play scene too: no screen is live (ScreenLive), the play UI is down (GameUiUp) until the HUD runs after it.
void SetTitleUp(bool up);
// No play scene: a scene loads (SceneLoading) or the title's menu is up (SetTitleUp). Nothing is live then.
bool PlayUiDown();
// review-b212-2: how many times the play UI went down (PlayUiDown from false to true). Every play screen is freed then
// and made again after it, perhaps at an old one's address: a screen is the same one only at the same address AND the
// same generation. Any thread.
std::uint64_t PlayUiGeneration();
// Patch 0018's word this frame: the screens that ran in the last 100 ms, and whether its HUD screen ran (nullopt: this
// exe's patch 0018 does not say them). A load (SetSceneLoading(true)) forgets that the HUD ran.
void SetRunningScreens(std::optional<std::vector<std::uint64_t>> screens, std::optional<bool> hud_runs);
bool ScreenLive(std::uint64_t screen);
// Patch 0018's HUD screen has run since the last scene load ended, and no load runs now.
bool GameUiUp();
// A screen the UI manager has, by its vtable (a main+ offset), that is live (ScreenLive); 0 when none.
std::uint64_t ScreenByVtable(Game& game, std::uint64_t vtable_offset);
// The same, whose layout also has the pane named by the game's string at main+`pane_name` (f_8078e2b0): two screens
// of one class told apart by their layouts.
std::uint64_t ScreenByVtable(Game& game, std::uint64_t vtable_offset, std::uint64_t pane_name);
// The same with the pane's name at a guest address of ours (a name the game's own code has no string of: a pane only
// a pack layout of ours has; Trial of Courage's screens, coop_rogue_screens.h).
std::uint64_t ScreenByVtableName(Game& game, std::uint64_t vtable_offset, std::uint64_t guest_name);
// chat-box-340: the pack adds CoopTalk_00 (tools/puppet_pack/coop_talk.py), a second screen of the banner's class
// UISimpleInfoScreen on the talk window's layout. The banner is the one whose layout has T_Text_00 (SimpleInfo_00's
// text; the talk layout and its parts have none), the chat window the one whose layout has T_Message_00 (SimpleInfo_00
// has none). Read from the 1.1.1 layouts (reports/chat-box-340.md). Every banner path goes through BannerScreen.
std::uint64_t BannerScreen(Game& game);
// The banner's frame, W_Bg_00: where the banner is on the picture. NOT its text pane: T_Text_00 is drawn into a capture
// (C_Capture_00) that lies at the middle of the layout, and shown by P_Capture_00 inside the frame. 0: none.
std::uint64_t BannerFrame(Game& game, std::uint64_t screen);
std::uint64_t TalkScreen(Game& game);   // 0: none (a pack without it: chat stays on the banner)
// design-chat-global-private-0143 P1: the pack's CoopChat_00 (tools/puppet_pack/coop_chat.py) is one more screen of
// the banner's class (a 0.14.3 pack's on the talk window's layout, so with T_Message_00 too). It is told apart by a pane only
// it has, kChatLogMark, whose name the module writes into guest memory (the game's strings have no name of ours) and
// gives here once (SetChatLogMark, the texts' block, flag on or off). TalkScreen skips a screen whose layout has it;
// ChatLogScreen is that screen (0: none, or no mark given yet). Each screen's answer is kept while its layout stays.
inline constexpr const char* kChatLogMark = "Pa_CoopChatText_0";
void SetChatLogMark(std::uint64_t guest_name);
std::uint64_t ChatLogScreen(Game& game);
// A screen's open (vtable slot 5 with `mode`), close (slot 6, -1) and its state and request (+0x1a6, +0x1a5; -1, 0
// when unreadable), as the banner and the chat window use them: for CoopChatLog.
bool OpenScreen(Game& game, std::uint64_t screen, std::uint64_t mode);
void ShutScreen(Game& game, std::uint64_t screen);
std::pair<int, int> ScreenLook(Game& game, std::uint64_t screen);
// The layout of a live `screen` (screen+kScreenLayout) to call into; 0 when none or not live. Every call into a
// screen's layout in coop_native_ui / coop_party_hud reads it through this.
std::uint64_t ScreenLayout(Game& game, std::uint64_t screen);
// What a screen holds now.
enum class Holds { kNothing, kOurs, kGames };
// The text box of a text pane of the screen's layout, by the game's name string at main+`pane_name`: *(*(pane+8)+8)
// for a pane of kind 2 (text); 0 when there is none.
std::uint64_t PaneTextBox(Game& game, std::uint64_t screen, std::uint64_t pane_name);

// A text pane in a player's colour (the text box's own two colours: the game's colour tag has only 6), and the
// game's own colours back. The game's colours are read once, before the first change.
class TextTint {
public:
    bool Set(Game& game, const TextRing& ring, std::uint64_t screen, std::uint64_t pane_name, std::uint32_t rgb);
    bool Restore(Game& game, const TextRing& ring);
    bool tinted() const { return tinted_; }

private:
    bool Colours(Game& game, const TextRing& ring, const float (&rgba)[8]);
    std::uint64_t box_ = 0;     // the pane's text box
    bool saved_ = false, tinted_ = false;
    float game_[8] = {};        // its two colours as the game had them
    std::uint32_t now_ = 0;
};

// ---------------------------------------------------------------- a held banner
// A line that stays on the game's banner while it is held (down but not out: "You are down  0:32"); chat and notices
// wait meanwhile. From any thread: the module's frame step (Banner::Step, the game's thread) shows it.
void HoldBanner(std::string_view text);   // held, or its text changed
void EndBanner();                         // let go: the banner closes, chat goes on
std::optional<std::string> HeldBanner();  // the held text, if any
// trial-hud-look: a timed line (a run's countdown, a wave's start, its result) takes the banner at once, ahead of the
// pages that wait, and lets go by itself at `until_ms` of the game's clock (CoopGameClock::NowMs: a held game's
// countdown waits, and so does its line). As notices they waited out each other's 3 to 6 s, and the Trial's "3, 2, 1"
// showed into wave 1. A new one replaces it. From any thread.
void CueBanner(std::string_view text, std::uint64_t until_ms);
void EndCue();
std::optional<std::string> CuedBanner(std::uint64_t now_ms);   // the timed line, while its time is not over
// design-host-approval-unanswered P2: which line holds the banner this frame. Down but not out first (when its
// BannerHold wants it), then a timed line (seconds long: a knock waits for it), then a knock (a player asks to join
// this host), then the enemy-forms strip; none: let go.
enum class HeldSource { kNone, kDbno, kKnock, kStrip, kCue };
constexpr HeldSource PickHeld(bool dbno_wants, bool knock, bool strip, bool cue = false) {
    return dbno_wants ? HeldSource::kDbno
           : cue      ? HeldSource::kCue
           : knock    ? HeldSource::kKnock
           : strip    ? HeldSource::kStrip
                      : HeldSource::kNone;
}
// fix-form-swap-screen-0144: the open forms strip's line is held on the banner (top of the screen) only when the native
// swap screen (coop_form_swap_screen.h, which names the slot under the cursor at the bottom) cannot show: a pack
// without CoopFormSwap_00, or its open failed. PickHeld's 'strip'.
constexpr bool StripOnBanner(bool strip_open, bool screen_can_show) { return strip_open && !screen_can_show; }
// A knock waits up to 10 min (the server's approve_wait_us): its line is held kKnockHoldMs, then the banner is let go
// kKnockFreeMs so chat and notices that waited (dropped after 20 s, kStaleMs) still show; then held again. `since_ms`:
// when the knock line was first wanted.
inline constexpr std::uint64_t kKnockHoldMs = 24000, kKnockFreeMs = 6000;
constexpr bool KnockHoldOn(std::uint64_t since_ms, std::uint64_t now_ms) {
    return now_ms < since_ms || (now_ms - since_ms) % (kKnockHoldMs + kKnockFreeMs) < kKnockHoldMs;
}

// typing-blink-0121: what our banner did, for the play-test bridge's state ("banner") and the log. The game's open
// (slot 5) with mode 2 plays the banner's "open" animation from its start EVEN WHEN IT IS UP ALREADY (its update
// f_802f1380 calls slot 70 f_80795d20 -> f_802f62e0 for every request of 2: "open" animation, state 1): an open of
// ours on a banner that shows would be the banner going out and coming in again: Banner never does it (it only sets
// the text then), and `reopens` counts the times it was asked; `shut_by_game`
// counts a banner of ours (a page or the held line) found shut without our close; `taken_by_game` one found showing a
// text that is not ours.
struct BannerStats {
    std::uint64_t opens = 0;          // our open calls (the banner was shut, or closing)
    std::uint64_t reopens = 0;        // opens asked on a banner already up or opening: kept up, not opened again
    std::uint64_t shut_by_game = 0;   // ours, then shut without our close
    std::uint64_t taken_by_game = 0;  // ours, then showing a text that is not ours
    std::uint64_t sets = 0;           // texts set
    std::uint64_t type_resets = 0;    // the Type animation put back at its first frame (only when it is put up)
    std::uint64_t put_back = 0;       // revive-bar-0131: the held line the game closed, put back up at once (open_Direct)
    int state = -1, request = 0;      // the screen's +0x1a6 and +0x1a5 at the last step (-1: no banner)
    Holds holds = Holds::kNothing;    // at the last step
    bool page = false, held = false;  // a page of ours is up; the held line is up
};
BannerStats Stats();
std::string StatsJson(const BannerStats& s);
// The banner's changes since the last call, as log lines ("coop: native ui: banner: ..."): each change of whose it is
// (shut / ours / the game's) with the screen's state and request, and each open of ours on a banner already up. The
// first 300 a run, then every 100th (the game's thread logs them: coop_hookshot.cpp NativeStep).
std::vector<std::string> TakeBannerLines();

// The game's banner (SimpleInfo_00), every write of ours to it. It is never taken from the game: while it is up with
// a text that is not ours (its T_Text_00 text box's pointer is not in our block and not the last one we set), a page
// waits and so does the held line; closing touches only a banner of ours. Each text goes up as the game's own
// f_83419b10 puts one: the ordinary look (its Type animation at its first frame), T_Text_00, then open.
class Banner {
public:
    // What the banner holds now (kNothing: shut, no open asked).
    Holds Holding(Game& game, const TextRing& ring);
    // A page (a chat line's page, a notice, the typed line) for its seconds from `now_ms`, in the speaker's colour
    // (a notice: the game's). Up with ours already: only the text (and colour) change, no opening again. False when
    // there is no banner, it shows the game's own, or the held line has it: the page waits.
    bool Show(Game& game, TextRing& ring, const Shown& page, std::uint64_t now_ms);
    // Our page ends now (the chat box closed): the banner closes if it is ours.
    void End(Game& game, const TextRing& ring);
    // Each frame on the game's thread with the held text: opens the banner when it is shut, sets T_Text_00 (a fixed
    // slot, in place) only when the text changed, closes it once let go; closes a page of ours whose time is over;
    // gives the game's own colour back once the banner is not ours. True while a held line is up or waits for the
    // game's own banner to end (pages wait).
    bool Step(Game& game, TextRing& ring, const std::optional<std::string>& held, std::uint64_t now_ms);
    bool up() const { return up_; }              // the held line is up
    bool showing() const { return page_; }       // a page of ours is up
    // Any text on the banner: a page, the held line (down, watching, a knock, the forms strip) or the game's own line,
    // as of the last Step. Name tags keep clear of it (coop_hookshot.cpp ChatBoxesNow).
    bool any_text() const { return page_ || up_ || noted_ != Holds::kNothing; }

private:
    // Our text on T_Text_00. `opening`: the banner is put up now (shut, or the game's before), so its Type animation is
    // put back at its first frame first, as the game's f_83419b10 does before an open; never on a banner of ours that
    // is up (revive-flicker-0121: replayed on every text change of the held line, the revive's share each frame, the
    // banner blinked).
    bool Set(Game& game, std::uint64_t screen, std::uint64_t ref, bool opening);
    void Close(Game& game, std::uint64_t screen);
    bool Raise(Game& game, std::uint64_t screen);   // our open call (counted; see BannerStats)
    // revive-bar-0131: a line of ours that should stay up (the held line; a page, the typed line too, in its time) and
    // a close not ours and not for a game line (revive-bar-0131-2: the queue's idle close no longer comes, see
    // HoldIdle; this guards any other): put back up at once with the game's own open_Direct (slot 5 mode 3), its text
    // and Type as they are: nothing replayed. `what`: for the log.
    bool KeepUp(Game& game, std::uint64_t screen, int state, int request, const char* what);
    // True when the banner shows or is about to (state 1/2 with no close of ours pending, or an open asked): then it is
    // neither opened again nor its Type reset, only its text set (counted as `reopens`; typing-blink-0121).
    bool KeptUp(Game& game, std::uint64_t screen);
    void Note(Game& game, std::uint64_t screen, Holds holds);   // each step's look (BannerStats, the log)
    // owner-top-text-cut-short-0152: T_Text_00 and W_Bg_00 of `screen` found (once per screen) with their own sizes.
    bool FindWide(Game& game, std::uint64_t screen);
    // Both panes at their wide size (kBannerWideWidth / kBannerWidth of the text pane, the frame grown as much); set
    // again whenever the game puts its own size back. A set the game does not keep: both back, never tried again.
    void Widen(Game& game, std::uint64_t screen);
    void Narrow(Game& game);   // their own sizes back (the game's own line, our banner shut)
    struct WidePane {
        std::uint64_t pane = 0;
        float w = 0.0f, h = 0.0f;   // its own size (+0x58, +0x5c)
    };
    std::array<WidePane, 2> wide_{};     // T_Text_00, W_Bg_00
    std::uint64_t wide_screen_ = 0;      // the screen they were looked for on (0: not yet)
    // Kept across screens (review on top): the sizes the game gave them first, and the wide sizes we set. A banner
    // found again (after a load: no screen, then the same object back) still at our wide size takes its own size from
    // here, never the wide one, so it is not widened twice and the game's own line gets its real size back.
    std::array<float, 2> own_w_{}, set_w_{};
    bool wide_found_ = false, widened_ = false, wide_failed_ = false;
    bool up_ = false, page_ = false;
    bool closed_ = false;      // our close asked since the last open (a shut after it is ours, not the game's)
    Holds noted_ = Holds::kNothing;
    std::uint64_t until_ = 0;  // the page's time
    std::string shown_;
    std::uint64_t ours_ = 0;   // the text box's pointer after our last set (the game may copy the text)
    // Row 411: which fixed slot the box shows and when each was left (CoopTextSlots: 4 Steps AND kFixedReuseMs).
    CoopTextSlots::Rotation<TextRing::kFixed> fixed_;
    std::uint64_t steps_ = 0;
    TextTint tint_;
};

// ---------------------------------------------------------------- the chat window (chat-box-340)
// Chat in the game's talk window layout (the pack's CoopTalk_00: MessageDialog_00's frame, T_Name_00 plate and
// T_Message_00 text on a UISimpleInfoScreen, which reads no input; tools/puppet_pack/coop_talk.py). The speaker's
// name on the plate in their colour, what they said below it, a page of up to kTalkLines lines.
// Sizes read from 1.1.1's MessageDialog_00.buil (pane record: +0x10 scale, +0x2c / +0x30 size): T_Message_00 is
// 2150 x 300 at 0.8, the banner's T_Text_00 2100 x 86 at 0.8 (one line of kBannerWidth): so a talk line is at most
// kBannerWidth too, three of them. T_Name_00 is 1250 at 1.0 (12 em of the banner's), so a kNameWidth name fits.
// NOT seen on screen yet (the owner's rc check).
inline constexpr std::size_t kTalkWidth = kBannerWidth, kTalkLines = 3;
// How long a talk page shows: 3 s and 60 ms a column, at most 8 s.
float TalkSeconds(std::size_t columns);
// A chat line's pages for the talk window: kTalkLines lines of kTalkWidth each (the speaker is on its own plate).
std::vector<std::string> TalkPages(std::string_view clean);
// The line being typed in the talk window: my name on the plate; the last kTalkLines lines of what is typed, the caret
// at its end, "(not sent)" after a send that failed (the text in kFailedColour then).
Shown TalkTypingPage(std::string_view speaker, std::string_view typed, bool failed,
                     std::string_view not_sent = "(not sent)");

// The game's own screens that must never have our window over or under them: its talk window (MessageDialogScreen,
// the 1.1.1 vtable as coop_pause_tab.h's blockers) and its game over (UIGameOverScreen).
inline constexpr std::uint64_t kGameTalkVtable = 0x4be91f8;
inline constexpr std::uint64_t kGameOverVtable = 0x4be7068;
// Whether a live screen of that class is opening, open or closing (state != 0, or an open asked). False when none.
bool ScreenShows(Game& game, std::uint64_t vtable_offset);

// The chat window: every write of ours to CoopTalk_00. As the banner: never covers a text not ours, closes only ours.
class TalkWindow {
public:
    Holds Holding(Game& game, const TextRing& ring);
    // A page (a chat line's page, or the typed line) for its seconds from `now_ms`: the speaker on T_Name_00 in their
    // colour, the text on T_Message_00, then open; up with ours already: only the texts change. False when there is
    // no window or it shows a text not ours.
    bool Show(Game& game, TextRing& ring, const Shown& page, std::uint64_t now_ms);
    // Our page ends now: the window closes if it is ours.
    void End(Game& game, const TextRing& ring);
    // Each frame: closes a page of ours whose time is over; forgets one the game shut. True while ours is up.
    bool Step(Game& game, TextRing& ring, std::uint64_t now_ms);
    bool showing() const { return page_; }
    std::uint64_t since() const { return since_; }   // when the page now up went up
    std::uint64_t until() const { return until_; }

private:
    bool page_ = false;
    std::uint64_t ours_ = 0;   // T_Message_00's text pointer after our last set
    std::uint64_t since_ = 0, until_ = 0;
    TextTint tint_;            // the name plate's colour
};

}  // namespace CoopNativeUi
