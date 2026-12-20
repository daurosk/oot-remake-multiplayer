// SPDX-License-Identifier: GPL-3.0-or-later
// The chat box on Hookshot (hookshot/src/coop_chatbox.h): keys and
// characters as Hookshot's window hands them over.
#include <doctest/doctest.h>

#include <optional>
#include <string>

#include "coop_chatbox.h"

using CoopChatBox::Box;
using CoopChatBox::kKeyBack;
using CoopChatBox::kKeyEscape;
using CoopChatBox::kKeyOpen;
using CoopChatBox::kKeyReturn;

namespace {

void Type(Box& b, const std::string& s) {
    for (const char c : s) {
        CHECK(b.Key(static_cast<unsigned char>(c), false));  // the key press (taken while open)
        CHECK(b.Char(static_cast<unsigned char>(c)));        // then its character
    }
}

}  // namespace

TEST_CASE("chat box: T opens it, its own t is not typed, other keys pass while closed") {
    Box b;
    CHECK_FALSE(b.Key('W', false));  // the game's key: not taken
    CHECK_FALSE(b.Char('w'));
    CHECK_FALSE(b.KeysTaken(false));
    CHECK_FALSE(b.Key(kKeyOpen, true));  // an auto-repeat does not open it
    CHECK(b.Key(kKeyOpen, false));
    CHECK(b.open());
    CHECK(b.KeysTaken(false));  // the game reads no keys now
    CHECK(b.Char('t'));         // the T's own character
    CHECK(b.text().empty());
    Type(b, "hi there");
    CHECK(b.text() == "hi there");
}

TEST_CASE("chat box: Enter sends the trimmed text once, a refused send keeps it open") {
    Box b;
    b.Key(kKeyOpen, false);
    b.Char('t');
    Type(b, "  hello  ");
    CHECK(b.Key(kKeyReturn, false));
    const auto sent = b.TakeSend();
    REQUIRE(sent);
    CHECK(*sent == "hello");
    CHECK_FALSE(b.TakeSend());
    b.Sent(false);  // not connected
    CHECK(b.open());
    CHECK(b.failed());
    CHECK(b.Char('!'));  // the text changes: no longer marked
    CHECK_FALSE(b.failed());
    b.Key(kKeyReturn, false);
    REQUIRE(b.TakeSend());
    b.Sent(true);
    CHECK_FALSE(b.open());
    CHECK(b.text().empty());
    // Enter is still held as the box closes: the game must not see it (Plus).
    CHECK(b.KeysTaken(true));
    CHECK_FALSE(b.KeysTaken(false));
    CHECK_FALSE(b.KeysTaken(true));  // a later Enter is the game's again
    CHECK_FALSE(b.Char('\r'));        // its character after the box closed: Hookshot's
}

TEST_CASE("chat box: Enter on nothing and Esc close it, Backspace removes whole characters") {
    Box b;
    b.Key(kKeyOpen, false);
    b.Key(kKeyReturn, false);
    CHECK_FALSE(b.open());
    CHECK_FALSE(b.TakeSend());
    b.Key(kKeyOpen, false);
    b.Char('T');
    b.Char('a');
    b.Char(0xE9);   // e acute: 2 bytes
    b.Char(0x1F600);  // 4 bytes
    CHECK(b.text() == std::string("a\xC3\xA9\xF0\x9F\x98\x80"));
    b.Key(kKeyBack, false);
    CHECK(b.text() == std::string("a\xC3\xA9"));
    b.Key(kKeyBack, false);
    CHECK(b.text() == "a");
    CHECK(b.Char(0x08));  // Backspace's character: dropped
    CHECK(b.Char(0x1B));
    CHECK(b.text() == "a");
    CHECK(b.Key(kKeyEscape, false));
    CHECK_FALSE(b.open());
    CHECK(b.KeysTaken(true));  // Esc still held: not Hookshot's menu
    CHECK_FALSE(b.KeysTaken(false));
}

TEST_CASE("chat box: at most 200 characters") {
    Box b;
    b.Key(kKeyOpen, false);
    b.Char('t');
    for (int i = 0; i < 250; ++i) {
        b.Char(0xE9);
    }
    CHECK(b.text().size() == 400);  // 200 characters of 2 bytes
}

TEST_CASE("chat box: UTF-8") {
    CHECK(CoopChatBox::Utf8('a') == "a");
    CHECK(CoopChatBox::Utf8(0xE9) == "\xC3\xA9");
    CHECK(CoopChatBox::Utf8(0x20AC) == "\xE2\x82\xAC");
    CHECK(CoopChatBox::Utf8(0xD800).empty());
    CHECK(CoopChatBox::Utf8(0x110000).empty());
}

TEST_CASE("chat box: LICHII_COOP_CHAT_KEY picks the key that opens it (T may be a game button)") {
    using CoopChatBox::ParseOpenKey;
    CHECK(ParseOpenKey("y") == std::optional<std::uint32_t>('Y'));
    CHECK(ParseOpenKey(" 7 ") == std::optional<std::uint32_t>('7'));
    CHECK(ParseOpenKey("f9") == std::optional<std::uint32_t>(0x78));
    CHECK(ParseOpenKey("F12") == std::optional<std::uint32_t>(0x7B));
    CHECK(ParseOpenKey("Off") == std::optional<std::uint32_t>(0));
    CHECK_FALSE(ParseOpenKey("F13"));
    CHECK_FALSE(ParseOpenKey("ctrl+t"));
    CHECK_FALSE(ParseOpenKey(""));
    CoopChatBox::Box box;
    CHECK(box.open_key() == 'T');
    box.SetOpenKey('Y');
    CHECK_FALSE(box.Key('T', false));  // T is the game's again
    CHECK(box.Key('Y', false));
    CHECK(box.open());
    CHECK(box.Char('y'));  // the Y's own character: not typed
    CHECK(box.text().empty());
    CHECK(box.Char('t'));
    CHECK(box.text() == "t");
    box.Key(0x1B, false);
    box.SetOpenKey(0x78);  // F9 types nothing: the next character is typed
    CHECK(box.Key(0x78, false));
    CHECK(box.Char('a'));
    CHECK(box.text() == "a");
    box.Key(0x1B, false);
    box.SetOpenKey(0);  // off
    CHECK_FALSE(box.Key('T', false));
    CHECK_FALSE(box.Key(0, false));
    CHECK_FALSE(box.open());
}

TEST_CASE("chat box: T then its own character, then 'typing': all of 'typing' kept (row 356)") {
    // rc8 15-typing-box-join: the bridge's `key T` sent the press alone; the opening T's character never came, so
    // the box dropped the first typed 't' ("you: yping_"). A real press (and now the bridge's, KeyChar) brings it.
    CHECK(CoopChatBox::KeyChar('T') == 't');
    CHECK(CoopChatBox::KeyChar('7') == '7');
    CHECK(CoopChatBox::KeyChar(0x20) == ' ');
    CHECK(CoopChatBox::KeyChar(0x0D) == 0);
    CHECK(CoopChatBox::KeyChar(0x78) == 0);   // F9 types nothing
    CoopChatBox::Box box;
    CHECK(box.Key('T', false));
    CHECK(box.Char(CoopChatBox::KeyChar('T')));   // the opening key's own character: not typed
    for (const char c : std::string("typing")) CHECK(box.Char(static_cast<unsigned char>(c)));
    CHECK(box.text() == "typing");
}

TEST_CASE("chat box: hidden (a game menu in front, ui-known-0130): T is the game's, an open box closes") {
    Box b;
    CHECK_FALSE(b.SetHidden(true));        // nothing open: nothing closed
    CHECK_FALSE(b.Key(kKeyOpen, false));   // T under the - menu: the game's key, no box behind the menu
    CHECK_FALSE(b.open());
    CHECK_FALSE(b.Char('t'));              // its character is the game's too
    CHECK_FALSE(b.KeysTaken(false));       // the menu keeps its keys
    CHECK_FALSE(b.SetHidden(false));       // the menu went
    CHECK(b.Key(kKeyOpen, false));         // T opens it again
    CHECK(b.Char('t'));
    Type(b, "hello");
    CHECK(b.SetHidden(true));              // the pad's - opened the menu while the box was open: closed, as Esc
    CHECK_FALSE(b.open());
    CHECK(b.text().empty());
    CHECK_FALSE(b.TakeSend());             // nothing is sent
    CHECK_FALSE(b.KeysTaken(false));       // Esc / Enter not held: the menu's keys are its own
    CHECK_FALSE(b.SetHidden(true));        // again while hidden: nothing more
    b.SetHidden(false);
    CHECK(b.Key(kKeyOpen, false));
}

// design-chat-global-private-0143 P3 -------------------------------------------------------------------------------

TEST_CASE("chat box P3: FLAG OFF (no channels) Tab / Up / Down change nothing: 0.14.2's box") {
    Box b;
    b.SetTargets({2, 3});
    REQUIRE(b.Key(kKeyOpen, false));
    CHECK(b.Key(CoopChatBox::kKeyTab, false));   // (taken while open, as every key)
    CHECK(b.Key(CoopChatBox::kKeyUp, false));
    CHECK(b.peer() == 0);
    CHECK_FALSE(b.whisper());
    CHECK(b.scroll() == 0);
    b.Key(kKeyEscape, false);
    CHECK_FALSE(b.Key(CoopChatBox::kKeyTab, false));   // (closed: the game's Plus)
}

TEST_CASE("chat box P3: Tab walks All, then each player by number, round, joins and leaves follow") {
    Box b;
    b.SetChannels(true);
    b.SetTargets({4, 2});   // (any order: by number)
    REQUIRE(b.Key(kKeyOpen, false));
    CHECK(b.peer() == 0);
    b.Key(CoopChatBox::kKeyTab, false);
    CHECK(b.peer() == 2);
    CHECK(b.whisper());
    b.Key(CoopChatBox::kKeyTab, true);   // (a held Tab's repeat: no step)
    CHECK(b.peer() == 2);
    b.Key(CoopChatBox::kKeyTab, false);
    CHECK(b.peer() == 4);
    b.Key(CoopChatBox::kKeyTab, false);
    CHECK(b.peer() == 0);   // (round: All again)
    b.SetTargets({3});      // (2 and 4 left, 3 joined)
    b.Key(CoopChatBox::kKeyTab, false);
    CHECK(b.peer() == 3);
    b.SetTargets({});       // (3 left while chosen: the caller drops it)
    CHECK(b.DropPeer());
    CHECK(b.peer() == 0);
    CHECK_FALSE(b.DropPeer());
    b.Key(CoopChatBox::kKeyTab, false);   // (nobody to write to: All stays)
    CHECK(b.peer() == 0);
}

TEST_CASE("chat box P3: Tab types nothing, the typing mark only to All, T opens on All at the newest") {
    Box b;
    b.SetChannels(true);
    b.SetTargets({2});
    REQUIRE(b.Key(kKeyOpen, false));
    CHECK(b.Char('t'));   // (the opening T's own character)
    Type(b, "hi");
    CHECK(b.TypingToAll());
    b.Key(CoopChatBox::kKeyTab, false);
    CHECK(b.Char('\t'));   // (a Tab character, if the window sends one: a control character, dropped)
    CHECK(b.text() == "hi");
    CHECK_FALSE(b.TypingToAll());   // (a private line: no typing mark for the room)
    b.Key(CoopChatBox::kKeyUp, false);
    b.Key(CoopChatBox::kKeyUp, true);   // (again on each repeat while held)
    CHECK(b.scroll() == 2);
    b.Key(CoopChatBox::kKeyDown, false);
    b.Key(CoopChatBox::kKeyDown, false);
    b.Key(CoopChatBox::kKeyDown, false);
    CHECK(b.scroll() == 0);   // (never below the newest)
    b.Key(CoopChatBox::kKeyUp, false);
    b.Key(kKeyReturn, false);
    REQUIRE(b.TakeSend() == std::optional<std::string>("hi"));
    b.Sent(true);
    CHECK(b.scroll() == 0);   // (a send jumps to the newest)
    CHECK_FALSE(b.open());
    b.KeysTaken(false);
    REQUIRE(b.Key(kKeyOpen, false));
    CHECK(b.peer() == 0);   // (opens on All)
    CHECK(b.scroll() == 0);
}

TEST_CASE("chat box fix-chat-scroll-0144: PageUp / PageDown a page, the wheel 3 rows a notch, the write-back") {
    Box b;
    b.SetChannels(true);
    REQUIRE(b.Key(kKeyOpen, false));
    b.Char('t');
    CHECK(b.Key(CoopChatBox::kKeyPageUp, false));
    CHECK(b.scroll() == CoopChatBox::kScrollPage);
    b.Key(CoopChatBox::kKeyPageUp, true);   // (again on each repeat while held)
    CHECK(b.scroll() == 14);
    b.Key(CoopChatBox::kKeyPageDown, false);
    CHECK(b.scroll() == 7);
    b.Key(CoopChatBox::kKeyPageDown, false);
    b.Key(CoopChatBox::kKeyPageDown, true);
    CHECK(b.scroll() == 0);   // (never below the newest)
    CHECK(b.text().empty());  // (types nothing)
    CHECK(b.Wheel(1));
    CHECK(b.scroll() == 3);
    CHECK(b.Wheel(2));
    CHECK(b.scroll() == 9);
    CHECK(b.Wheel(-1));
    CHECK(b.scroll() == 6);
    CHECK(b.Wheel(-5));
    CHECK(b.scroll() == 0);
    // The write-back: the clamp's move, a key since the glue read keeps its step on top.
    b.Wheel(4);   // 12
    b.HoldScroll(12, 4);
    CHECK(b.scroll() == 4);
    b.Wheel(4);   // 16, read by the glue
    b.Key(CoopChatBox::kKeyDown, false);   // 15: a key after the read
    b.HoldScroll(16, 4);   // (clamped to 4: the Down kept, one row newer)
    CHECK(b.scroll() == 3);
    b.HoldScroll(3, 4);   // (back to 4 for the rest of the case)
    CHECK(b.scroll() == 4);
    b.Key(kKeyEscape, false);
    CHECK_FALSE(b.open());
    CHECK_FALSE(b.Wheel(1));   // (closed: not taken, the host's wheel)
    b.HoldScroll(4, 0);
    CHECK(b.scroll() == 4);   // (closed: untouched; the next open starts at 0)
}

TEST_CASE("chat box fix-chat-scroll-0144: the log off (Solo, 0.14.2's box): Page keys and the wheel change nothing") {
    Box b;
    REQUIRE(b.Key(kKeyOpen, false));
    b.Char('t');
    CHECK(b.Key(CoopChatBox::kKeyPageUp, false));   // (taken, as every key while the box is open)
    CHECK(b.scroll() == 0);
    CHECK_FALSE(b.Wheel(1));
    CHECK(b.scroll() == 0);
    CHECK(b.text().empty());
    CHECK_FALSE(Box().Wheel(1));   // (closed)
}

TEST_CASE("chat box P3: a refused private line keeps the box, its recipient and its text") {
    Box b;
    b.SetChannels(true);
    b.SetTargets({5});
    REQUIRE(b.Key(kKeyOpen, false));
    b.Char('t');
    b.Key(CoopChatBox::kKeyTab, false);
    Type(b, "yo");
    b.Key(kKeyReturn, false);
    REQUIRE(b.TakeSend());
    b.Sent(false);
    CHECK(b.open());
    CHECK(b.failed());
    CHECK(b.peer() == 5);
    CHECK(b.text() == "yo");
}
