// coop_mods_tab.h: the list page and a mod's page, built fresh from the
// Loader at every view; the module's glue at the end.
#include "coop_mods_tab.h"

#include "coop_forms_switch.h"
#include "coop_mods_rando_editor.h"
#include "coop_rando.h"
#include "coop_i18n.h"
#include "coop_text_fit.h"
#include "coop_pause_tab.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string_view>
#include <tuple>
#include <utility>


namespace CoopModsTab {

namespace {

using CoopPauseMenu::Row;
using CoopPauseMenu::RowKind;

std::string NumberText(double v) {
    if (v == std::floor(v) && std::fabs(v) < 1e15) {
        return std::to_string(static_cast<long long>(v));
    }
    char buf[32];
    std::snprintf(buf, sizeof buf, "%g", v);
    return buf;
}

void AppendUtf8(std::string& s, std::uint32_t cp) {
    if (cp < 0x80) {
        s += static_cast<char>(cp);
    } else if (cp < 0x800) {
        s += static_cast<char>(0xC0 | (cp >> 6));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        s += static_cast<char>(0xE0 | (cp >> 12));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        s += static_cast<char>(0xF0 | (cp >> 18));
        s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

void EraseUtf8(std::string& s) {
    while (!s.empty()) {
        const unsigned char c = static_cast<unsigned char>(s.back());
        s.pop_back();
        if ((c & 0xC0) != 0x80) return;
    }
}

// Text from the clipboard made fit for one setting: valid UTF-8 only (a broken byte is dropped), no control
// characters (a pasted line break or tab is dropped, so a string copied over two lines joins), no spaces at
// either end. It stops on a character's edge, never inside one, once it passes `room` bytes (`cut` says so).
std::string CleanPaste(std::string_view in, std::size_t room, bool* cut) {
    std::string out;
    std::size_t i = 0;
    while (i < in.size()) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        const std::size_t n = c < 0x80 ? 1 : (c >= 0xC2 && c < 0xE0) ? 2 : (c >= 0xE0 && c < 0xF0) ? 3
                              : (c >= 0xF0 && c < 0xF5) ? 4 : 0;
        bool ok = n != 0 && i + n <= in.size();
        for (std::size_t k = 1; ok && k < n; ++k) ok = (static_cast<unsigned char>(in[i + k]) & 0xC0) == 0x80;
        if (ok && n >= 3) {   // no overlong forms, no surrogates, nothing past U+10FFFF
            const unsigned char d = static_cast<unsigned char>(in[i + 1]);
            if (n == 3) ok = !(c == 0xE0 && d < 0xA0) && !(c == 0xED && d >= 0xA0);
            else ok = !(c == 0xF0 && d < 0x90) && !(c == 0xF4 && d >= 0x90);
        }
        if (!ok || (n == 1 && (c < 0x20 || c == 0x7F))) {
            ++i;
            continue;
        }
        if (out.size() + n > room) {
            if (cut != nullptr) *cut = true;
            break;
        }
        out.append(in.substr(i, n));
        i += n;
    }
    std::size_t b = 0, e = out.size();
    while (b < e && out[b] == ' ') ++b;
    while (e > b && out[e - 1] == ' ') --e;
    return out.substr(b, e - b);
}

// The text's characters (code points) as start offsets, for cutting a long value on a character's edge.
std::vector<std::size_t> CharStarts(const std::string& s) {
    std::vector<std::size_t> at;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) at.push_back(i);
    }
    return at;
}

constexpr std::size_t kShownChars = 40;   // a long value shows this many characters, not the whole of it

// While typing: the END of the text (that is where the next character goes), "..." before it when cut.
std::string TailShown(const std::string& s) {
    const std::vector<std::size_t> at = CharStarts(s);
    if (at.size() <= kShownChars) return s;
    return "..." + s.substr(at[at.size() - (kShownChars - 3)]);
}

// Not typing: a long value shows its start and its end, so one pasted string can be told from another.
std::string EndsShown(const std::string& s) {
    const std::vector<std::size_t> at = CharStarts(s);
    if (at.size() <= kShownChars) return s;
    const std::size_t part = (kShownChars - 3) / 2;
    return s.substr(0, at[part]) + "..." + s.substr(at[at.size() - part]);
}

Row Make(std::string name, std::string value, RowKind kind) {
    Row r;
    r.name = std::move(name);
    r.value = std::move(value);
    r.kind = kind;
    return r;
}

// A glyph and what it means for a break: its bytes, the cells it takes (a Chinese
// character is two), and whether a line may end after it.
struct Piece {
    std::string bytes;
    int cells = 1;
    bool space = false;
    bool stops = false;
    bool ends = false;   // a sentence's end (. ! ? and the Chinese ones): HelpPages' page break of choice
};

bool Ends(std::uint32_t cp) {
    return cp == '.' || cp == '!' || cp == '?' || cp == 0x3002 || cp == 0xFF01 || cp == 0xFF1F;
}


bool Stops(std::uint32_t cp) {
    switch (cp) {
    case ',':
    case '.':
    case ';':
    case ':':
    case '!':
    case '?':
    case 0x3001:   // 、
    case 0x3002:   // 。
    case 0xFF0C:   // ，
    case 0xFF1B:   // ；
    case 0xFF1A:   // ：
    case 0xFF01:   // ！
    case 0xFF1F:   // ？
    case 0x300D:   // 」
    case 0x300F:   // 』
    case 0x3011:   // 】
    case 0xFF09:   // ）
    case 0xFF3D:   // ］
        return true;
    default:
        return false;
    }
}

std::vector<Piece> Pieces(const std::string& text) {
    std::vector<Piece> out;
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char b = static_cast<unsigned char>(text[i]);
        std::uint32_t cp = b;
        std::size_t n = 1;
        if ((b & 0xE0) == 0xC0 && i + 1 < text.size()) {
            cp = b & 0x1Fu;
            n = 2;
        } else if ((b & 0xF0) == 0xE0 && i + 2 < text.size()) {
            cp = b & 0x0Fu;
            n = 3;
        } else if ((b & 0xF8) == 0xF0 && i + 3 < text.size()) {
            cp = b & 0x07u;
            n = 4;
        }
        for (std::size_t k = 1; k < n; ++k) {
            cp = (cp << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3Fu);
        }
        Piece p;
        p.bytes = text.substr(i, n);
        p.cells = CoopTextFit::Half(cp);   // (half-letters: the native list's own measure, coop_text_fit.h)
        p.space = cp == ' ';
        p.stops = Stops(cp);
        p.ends = Ends(cp);
        out.push_back(std::move(p));
        i += n;
    }
    return out;
}

// A note's line is a line of the - page's list with no value (row 139, ui-fit-139-2): CoopPauseTab cuts it to
// kNoteLetters letters of width and bytes (CoopTextFit::Fit), so a line is broken here within both, never cut there.
// (0.11.10 broke at 76 cells, the Insert menu's ImGui row, and the native list then cut each line at 30 letters.)

}  // namespace

std::vector<std::string> NoteLines(const std::string& text, std::size_t letters) {
    const std::size_t most_cells = 2 * letters;   // half-letters
    std::vector<std::string> out;
    std::size_t start = 0;
    for (;;) {
        const std::size_t nl = text.find('\n', start);
        std::vector<Piece> left = Pieces(text.substr(start, nl == std::string::npos ? std::string::npos : nl - start));
        while (!left.empty()) {
            std::size_t cells = 0;
            std::size_t bytes = 0;
            std::size_t stop = 0;
            std::size_t space = 0;
            std::size_t take = 0;
            for (; take < left.size(); ++take) {
                if ((cells + static_cast<std::size_t>(left[take].cells) > most_cells ||
                     bytes + left[take].bytes.size() > letters) &&
                    take > 0) {
                    break;
                }
                cells += static_cast<std::size_t>(left[take].cells);
                bytes += left[take].bytes.size();
                if (left[take].stops) stop = take + 1;
                if (left[take].space) space = take + 1;
            }
            std::size_t cut = take;
            if (take < left.size()) {
                // A break that reads: after a full stop or a comma near the end, else at a space.
                if (stop > 0 && stop * 2 >= take) {
                    cut = stop;
                } else if (space > 0 && space * 2 >= take) {
                    cut = space;
                }
            }
            if (cut == 0) {
                cut = 1;
            }
            std::string line;
            for (std::size_t i = 0; i < cut; ++i) {
                line += left[i].bytes;
            }
            while (!line.empty() && line.back() == ' ') {
                line.pop_back();
            }
            if (!line.empty()) {
                out.push_back(std::move(line));
            }
            left.erase(left.begin(), left.begin() + static_cast<std::ptrdiff_t>(cut));
            while (!left.empty() && left.front().space) {
                left.erase(left.begin());
            }
        }
        if (nl == std::string::npos) {
            break;
        }
        start = nl + 1;
    }
    return out;
}

namespace {
// native-tabs P4 (D7): a setting the co-op host sets, on a guest's page (the same words as the guest's Game rules note)
const char* const kHostSetsThis = "The host sets this";

// Does the text fit the help box whole (no cut, no "...")? A fifth line would show as a cut.
bool FitsHelp(const std::string& text) {
    const std::string shown = CoopPauseTab::HelpText(text, CoopPauseTab::kHelpWidth, CoopPauseTab::kHelpLines + 1);
    return std::count(shown.begin(), shown.end(), '\n') + 1 <= static_cast<std::ptrdiff_t>(CoopPauseTab::kHelpLines);
}

// The mod's about text: the note first (what to do: build it, rename the folder), then the description, each put in
// the player's language by itself for the kit's own mod (the pair is no line of the table); a mod's own words as they are.
std::string AboutText(const CoopMods::Row& m, bool kit) {
    const auto say = [&](const std::string& t) { return kit ? CoopI18n::Tr(t) : t; };
    std::string out;
    if (!m.note.empty()) out = say(m.note);
    if (!m.description.empty()) out += (out.empty() ? "" : "\n") + say(m.description);
    return out;
}
}  // namespace

std::vector<std::string> HelpPages(const std::string& text, std::size_t lead) {
    std::vector<std::string> pages;
    const std::vector<Piece> pieces = Pieces(text);
    std::size_t i = 0, before = 0;   // (before: the bytes on the pages made so far)
    while (i < pieces.size()) {
        if (pieces[i].space) {
            before += pieces[i].bytes.size();
            ++i;
            continue;
        }
        std::string cur;
        std::size_t took = 0;
        while (i + took < pieces.size() && FitsHelp(cur + pieces[i + took].bytes)) cur += pieces[i + took++].bytes;
        if (i + took < pieces.size()) {
            // The best place to end the page: a sentence's end in its second half, else a comma, colon or the like
            // there, else an earlier sentence's end (not in the first quarter: "1.", "e.g."), else a word's end in the
            // second half. No end inside the lead counts when a fair part of what follows it fits: the callers that
            // show the first page alone put a notice in front, and a page of only that said nothing about the row.
            const std::size_t skip = before + cur.size() > lead && (before + cur.size() - lead) * 4 >= cur.size() ? lead : 0;
            std::size_t word = 0, end = 0, clause = 0, at = before;
            for (std::size_t n = 1; n <= took; ++n) {
                const Piece& p = pieces[i + n - 1];
                at += p.bytes.size();
                if (at <= skip) continue;
                if (p.space || p.stops || p.bytes == "\n") word = n;
                // (a stop with a space, a line end or nothing after it, or a Chinese one; "1.1.1" is none)
                const bool next_breaks = i + n >= pieces.size() || pieces[i + n].space || pieces[i + n].bytes == "\n";
                const bool breaks = next_breaks || p.bytes.size() > 1;
                if ((p.ends && breaks) || p.bytes == "\n") end = n;
                if (p.stops && breaks) clause = n;
            }
            const std::size_t brk = end * 2 >= took      ? end
                                    : clause * 2 >= took ? clause
                                    : end * 4 >= took    ? end
                                    : word * 2 >= took   ? word
                                                         : 0;
            if (brk > 0) {
                cur.clear();
                for (std::size_t k = 0; k < brk; ++k) cur += pieces[i + k].bytes;
                took = brk;
            }
        }
        if (took == 0) {
            took = 1;
            cur = pieces[i].bytes;
        }
        before += cur.size();
        while (!cur.empty() && (cur.back() == ' ' || cur.back() == '\n')) cur.pop_back();
        if (!cur.empty()) pages.push_back(std::move(cur));
        i += took;
    }
    return pages;
}

const std::vector<std::string>& Tab::AboutPages(const std::string& text) const {
    if (text != pages_for_) {
        pages_ = HelpPages(text);
        pages_for_ = text;
    }
    return pages_;
}

Tab::Tab(Sources sources) : src_(std::move(sources)), editor_(src_.rando_tool) {}

void Tab::Say(std::string line) {
    note_ = std::move(line);
}

void Tab::Poll() {
    if (src_.loader == nullptr) return;
    std::string said;
    for (const std::string& line : src_.loader->PollEdits()) said += (said.empty() ? "" : "\n") + line;
    if (!said.empty()) Say(std::move(said));
    if (editor_.open()) {  // (OOTRR's answers: the schema, a decode, Apply's string)
        // (co-op joined or left with the page open: the settings shown are the host's now, or ours again. The changes made
        // were to the others, so it opens anew; the same for a host's new settings on a guest's page)
        if (RandoEditor::Context now = EditorContext();
            now.locked != editor_.context().locked ||
            (now.locked && (now.settings != editor_.context().settings || now.preset != editor_.context().preset))) {
            editor_.Open(std::move(now));
        }
        editor_.Poll();
        FollowEditor();
    }
}

void Tab::Show() {
    if (src_.loader != nullptr) src_.loader->Refresh();
    note_.clear();
    asking_ = false;
    Clamp();   // (row 355 (d): the row picked where it is now; the rows may have changed while hidden)
}

const std::string* Tab::PendingFor(const CoopMods::SettingRow& s) const {
    if (pending_key_.empty() || pending_mod_ != mod_ || pending_key_ != s.setting.key || s.locked ||
        pending_base_ != s.value) {
        return nullptr;  // (the stored value changed meanwhile, as by the host's: the browse is over)
    }
    return &pending_value_;
}

void Tab::Hide() {
    DropPending();
    editor_.Close();   // (design 4.2: the draft is dropped when the tab is left or the menu closes)
    editor_was_open_ = false;
    asking_ = false;
    typing_ = false;
    typed_.clear();
    paste_wanted_ = false;
    paste_for_.clear();
}

std::vector<Tab::Line> Tab::Lines() const {
    std::vector<Line> out;
    if (src_.loader == nullptr) return out;
    const std::vector<CoopMods::Row> rows = src_.loader->Rows();
    // (`own`: a mod's own words, or text already in the player's language: shown as they are, never looked up. The kit's
    // own mod, the randomizer, is the one whose words are in the table.)
    const auto note = [&](std::string text, bool own = false) {
        Line l;
        l.row = Make(std::move(text), "", RowKind::kNote);
        l.row.own_name = own;
        l.act = Act::kNote;
        out.push_back(std::move(l));
    };
    if (asking_) {   // native-tabs P4 (N11, A13): the question page, as co-op's menu's (No, stay first; B is No)
        Line title;
        title.row = Make("Reset the game?", "", RowKind::kHeading);
        out.push_back(title);
        const std::string help = "Closes the game, lets Squadala bring it up to date with your mods and randomizer, and "
                                 "starts it again. Save first.";
        Line no;
        no.row = Make("No, stay", "", RowKind::kAction);
        no.act = Act::kNo;
        no.help = help;
        out.push_back(no);
        Line yes;
        yes.row = Make("Yes", "", RowKind::kAction);
        yes.act = Act::kYes;
        yes.help = help;
        out.push_back(yes);
        return out;
    }
    if (editor_.open() && !mod_.empty()) {   // design-rando-settings-menu-0143 phase 2: the Customize settings pages
        for (RandoEditor::Line& e : editor_.Lines()) {
            if (e.row.kind == RowKind::kNote) {   // (a long note is broken into the rows a note is)
                for (const std::string& line : NoteLines(e.row.name)) note(line, e.row.own_name);
                continue;
            }
            Line l;
            l.act = e.row.kind == RowKind::kHeading ? Act::kNone : Act::kEdit;
            l.row = std::move(e.row);
            l.name = std::move(e.key);
            l.help = std::move(e.help);
            l.own_help = e.own_help;
            out.push_back(std::move(l));
        }
        return out;
    }
    if (mod_.empty()) {
        // fix-rc-mods-tab-0141 (owner 12-11 on the 0.14.1 rc: "it's flooded with incoherent messages. It should only
        // have the mods"): the list is the mods alone. What needs a restart and co-op's word on the mods were note rows
        // here, each sentence broken into rows over the list (7 of them pushed the mods to page 2 of 3); they are one
        // short line at the top of the help box now (ListNotice, view()), never rows.
        if (rows.empty()) {
            for (const std::string& line : NoteLines("No mods in " + CoopMods::ToUtf8(src_.loader->Root()) +
                                                     ". Put each mod in its own folder there.")) {
                note(line);
            }
        }
        for (const CoopMods::Row& m : rows) {
            Line l;
            bool rando_locked = false;   // (the randomizer's row bound to a host-locked "on": a guest's)
            // (the others' title, version and text are the mod author's own; the kit's own two have table lines)
            const bool kit = m.id == CoopRando::kId || m.id == CoopFormsSwitch::kId;
            if (m.id == CoopRando::kId || m.id == CoopFormsSwitch::kId) {
                // The randomizer's row is its name and a Settings button: its own switch ("Randomizer") is on its
                // page, so an Off / On here (the mod's) would read as the randomizer's. The same for Enemy forms
                // (forms-default-off-0140: its own "Enemy forms" toggle is the switch, the row is always on;
                // design-form-kill-gate-on-0143, owner 12-13 Q3: the same row rule as the randomizer's, below, A opens
                // its page with "Enemy forms" and "Unlock forms").
                l.row = Make(m.title, "Settings", RowKind::kAction);
                l.row.own_name = false;  // (the kit's: its name has table lines)
                // native-tabs P4 (B9: every mod row is an On/Off box): the randomizer's row is its own switch, its
                // setting "on" (Left / Right flip it; in co-op the host's: a press says so), A opens its page. Enemy
                // forms' row the same (its setting "on", CoopFormsSwitch::kKey).
                for (const CoopMods::SettingRow& s : src_.loader->Settings(m.name)) {
                    if (s.setting.key != "on" ||
                        s.setting.type != CoopMods::SettingType::Toggle) {
                        continue;
                    }
                    l.row = Make(m.title, "", RowKind::kToggle);
                    l.row.own_name = false;
                    l.row.on = s.value == "1";
                    // (a guest's: the host's switch, locked; the row looks fixed and says so, as Enemy forms' row)
                    l.row.fixed = s.locked;
                    rando_locked = s.locked;
                    l.key = s.setting.key;
                    l.mod = m.name;
                }
            } else {
                l.row = Make(m.title + (m.version.empty() || m.version == "0" ? "" : " " + m.version), "",
                             RowKind::kToggle);
                l.row.own_name = !kit;
                l.row.on = m.on;
                l.row.fixed = !m.can_switch;
            }
            l.act = Act::kMod;
            l.name = m.name;
            // (what to do first, then what the mod is, whole: the help box pages a long one, CoopPauseTab::HelpPager;
            // its first page alone, handed over here, stopped in the middle of the mod's description)
            l.help = AboutText(m, kit);
            if (!kit && m.note.empty() && !m.coop_note.empty()) {   // (the list only: the mod's page needs no row for it)
                l.help = m.coop_note + (l.help.empty() ? "" : "\n") + l.help;
            }
            if (l.help.empty()) l.help = CoopI18n::Tr("This mod came without a description.");
            l.own_help = true;   // (already in the player's language where it is the table's)
            if (rando_locked) l.help = CoopI18n::Tr(kHostSetsThis);   // (A still opens its page, with its About)
            out.push_back(std::move(l));
        }
        if (restart_) {   // (rows 472 + 473: last, below every mod; pressed twice, as Longshot's Gameplay Restart)
            Line r;
            r.row = Make("Reset game", "", RowKind::kAction);
            r.act = Act::kReset;
            r.help = "Closes the game, lets Squadala bring it up to date with your mods and randomizer, and starts it "
                     "again. Save first.";
            out.push_back(std::move(r));
        }
        return out;
    }
    const auto it = std::find_if(rows.begin(), rows.end(), [&](const CoopMods::Row& r) { return r.name == mod_; });
    if (it == rows.end()) {
        note("This mod is gone from the folder.");
        return out;
    }
    const CoopMods::Row& m = *it;
    // (only the kit's own mod, the randomizer, has its words in the table; every other mod's title, description, author,
    // note and settings are its author's own text, shown as they are: a mod called "Swords" is not 剑)
    const bool kit = m.id == CoopRando::kId || m.id == CoopFormsSwitch::kId;  // (Enemy forms: also the kit's own)
    // native-tabs P4 (review 1: a mod's page fits the sheet's 7 slots): the mod's name is the page's title in the left
    // column (view(): PageTitle), not a heading row, and its By line goes first in its About (the help), not a note row.
    std::string by;
    if (!m.author.empty()) {
        // The table's words around the author and the version, and the author's own
        // text through it too (the kit's randomizer writes a sentence there, which
        // the table has; a mod's own name is not in it and stays as it is).
        // (the words around the author are in the player's language, the author's are its own)
        by = CoopI18n::Tr("By") + " " + (kit ? CoopI18n::Tr(m.author) : m.author);
        if (!m.version.empty()) {
            by += CoopI18n::Tr(", version") + " " + m.version;
        }
    }
    // fix-mods-rando-page-fit-0141: the randomizer's status ("seed ... is built now") is no note row above the page
    // (with it, About and the six settings the page was 8 rows, past the sheet's 7): it is the first line of the help of
    // its switch row, "Randomizer", below (a guest's: after "The host sets this").
    std::string rando_status;
    if (m.id == CoopRando::kId && src_.rando) rando_status = src_.rando();
    // owner6 (2026-12-09, "buttons that don't do anything"): an About of one page is no row (A on it did nothing);
    // its text is the help of the page's rows with none of their own, and goes before the On row's.
    std::string about_once;
    const std::size_t about_at = out.size();   // (where the About row stands; its text as notes here when no row takes it)
    {   // About: the note, then the description, a page of the help box at a time (A or Left / Right turns the page)
        const std::string text = AboutText(m, kit);
        const std::vector<std::string>& pages = AboutPages(by.empty() ? text : text.empty() ? by : by + "\n" + text);
        if (pages.size() == 1) about_once = pages.front();
        if (pages.size() > 1) {
            const std::size_t at = std::min(about_page_, pages.size() - 1);
            Line a;
            a.row = Make("About", pages.size() > 1 ? std::to_string(at + 1) + "/" + std::to_string(pages.size()) : "",
                         RowKind::kAction);
            a.act = Act::kAbout;
            a.help = pages[at];
            a.own_help = true;   // (a mod's own words, or already in the player's language)
            a.pages = pages.size();
            out.push_back(std::move(a));
        }
    }
    // owner6 (2026-12-09): no row here that does nothing. The kit's own mods (the randomizer, Enemy forms) are pinned
    // on: their switch is their own setting below, so a mod On row (fixed) was a second, dead control. No Move up /
    // Move down either ("they don't do anything": the Squadala window's list is the order a v4 game plays).
    // owner6: a mod that cannot be switched has no On row (A on it did nothing): its state shows on its list row
    if (!kit && m.can_switch) {
        Line on;
        on.row = Make("On", "", RowKind::kToggle);
        on.row.on = m.on;
        on.act = Act::kOn;
        on.help = "Off: the game leaves this mod out from its next start.";
        out.push_back(on);
    }
    // (native-tabs P4: no "Settings" heading row: it took one of the sheet's 7 slots and named nothing to pick; the
    // settings follow the On row, as on co-op's own pages)
    const std::vector<CoopMods::SettingRow> settings = src_.loader->Settings(mod_);
    // (r3 R2-1: a valid settings string is set: the Settings row reads "Custom", its browse starts from there)
    const bool rando_custom = m.id == CoopRando::kId && HasSettingsString(settings);
    for (const CoopMods::SettingRow& s : settings) {
        Line l;
        l.act = Act::kSetting;
        l.name = s.setting.key;
        const std::string caption = s.setting.name.empty() ? s.setting.key : s.setting.name;
        const std::string* pending = PendingFor(s);   // (row 359: browsed, not set yet)
        const std::string& value = pending != nullptr ? *pending : s.value;
        switch (s.setting.type) {
        case CoopMods::SettingType::Toggle:
            l.row = Make(caption, "", RowKind::kToggle);
            l.row.on = s.value == "1";
            break;
        case CoopMods::SettingType::Choice: {
            std::string shown = value;
            std::size_t at = 0;
            for (std::size_t i = 0; i < s.setting.choices.size(); ++i) {
                if (s.setting.choices[i].first == value) {
                    shown = s.setting.choices[i].second.empty() ? value : s.setting.choices[i].second;
                    at = i;
                }
            }
            l.row = Make(caption, shown, RowKind::kChoice);
            l.row.left = at > 0;
            l.row.right = at + 1 < s.setting.choices.size();
            if (rando_custom && s.setting.key == "preset" && pending == nullptr) {
                l.row.value = "Custom";   // (a line of ours: looked up as the row's other words)
                l.row.left = l.row.right = !s.setting.choices.empty();
            }
            break;
        }
        case CoopMods::SettingType::Number: {
            l.row = Make(caption, value, RowKind::kChoice);
            const double v = std::atof(value.c_str());
            l.row.left = v > s.setting.min;
            l.row.right = v < s.setting.max;
            break;
        }
        case CoopMods::SettingType::Text:
            l.row = Make(caption, s.value.empty() ? CoopI18n::Tr("(empty)") : EndsShown(s.value), RowKind::kAction);
            break;
        }
        l.row.fixed = s.locked;
        // (a setting of another mod: its caption, choice words and text are its author's own, shown as they are)
        l.row.own_name = !kit;
        l.row.own_value = !kit || s.setting.type == CoopMods::SettingType::Text;
        // The setting's own help and the restart note are two lines of the table,
        // put together here: the joined paragraph ("... (for it). Counts after a
        // restart.") is not a line of any table, so it would stay English.
        l.help = s.locked ? CoopI18n::Tr(kHostSetsThis) : s.setting.help;
        l.own_help = !kit && !s.locked;
        if (s.setting.restart) {
            l.help += (l.help.empty() ? "" : " ") + CoopI18n::Tr("Counts after a restart.");
        }
        if (m.id == CoopFormsSwitch::kId && s.setting.key == CoopFormsSwitch::kButtonKey && !s.locked) {
            // design-form-buttons-0143 phase 4: the controls as the game has them now (patch 0093 / v4 0054); an older
            // game has none and keeps the fixed help above (in the player's language)
            if (std::string live = CoopFormsSwitch::ButtonHelpNow(); !live.empty()) {
                l.help = std::move(live);
                l.own_help = true;
            }
        }
        if (m.id == CoopRando::kId && s.setting.key == "settings" && src_.rando_settings && pending == nullptr) {
            // design-rando-settings-menu-0143 phase 1: a pasted string's help says what it changes, in OOTRR's own
            // English words (Q2: shown as OOTRR words them in every language), then the row's own help.
            if (const std::string valid = CoopRando::SettingsString(s.value); !valid.empty()) {
                if (const std::string words = src_.rando_settings(valid); !words.empty()) {
                    // (whole: the help box pages it)
                    l.help = words + (words.back() == '.' ? " " : ". ") + (l.own_help ? l.help : CoopI18n::Tr(l.help));
                    l.own_help = true;
                }
            }
        }
        if (pending != nullptr) {
            // (row 359: A sets it; the line is already in the player's language, shown as it is)
            l.help = CoopI18n::Tr("Press again to confirm");
            l.own_help = true;
        } else if (!rando_status.empty() && s.setting.key == "on") {
            // (the randomizer's status, a line of the table by itself: "Randomizer: {}"; a guest's row says first
            // that the host sets it)
            const std::string own = l.own_help ? l.help : CoopI18n::Tr(l.help);
            const std::string status = CoopI18n::Tr("Randomizer: " + rando_status);
            l.help = own.empty() ? status : s.locked ? own + "\n" + status : status + "\n" + own;
            l.own_help = true;
        }
        const bool customize_after = m.id == CoopRando::kId && s.setting.key == "preset" && static_cast<bool>(src_.rando_tool);
        out.push_back(std::move(l));
        if (customize_after) {
            // design-rando-settings-menu-0143 phase 2: every setting of OOTRR's website, on its pages (4.2); its value
            // what the settings are now ("Default", a preset's name, "3 changed"). A guest's opens read only (phase 3).
            Line c;
            c.act = Act::kCustomize;
            c.name = "customize";
            c.row = Make("Customize settings", CustomizeValue(settings), RowKind::kAction);
            c.row.own_value = true;
            c.help = s.locked ? std::string(kHostSetsThis) + ": A shows the host's settings."
                              : "Every setting of OOTRR's website, page by page. Apply there builds a seed with them.";
            out.push_back(std::move(c));
        }
    }
    if (!about_once.empty()) {
        bool taken = false;
        for (Line& l : out) {
            if (!Selectable(l)) continue;
            if (l.help.empty()) {
                l.help = about_once, l.own_help = true, taken = true;
            } else if (l.act == Act::kOn) {   // (its own line is the table's: put in the player's language first)
                l.help = about_once + " " + (l.own_help ? l.help : CoopI18n::Tr(l.help)), l.own_help = true, taken = true;
            }
        }
        // (owner6 review: no row took it: a mod that cannot be switched and has no settings, or whose rows all have
        // their own help, as the randomizer's. Its note (why it is fixed) and description then stand on the page as
        // notes where the About row was, so the page never loses them and is never only its title.)
        if (!taken) {
            std::vector<Line> notes;
            for (const std::string& line : NoteLines(about_once)) {
                Line n;
                n.row = Make(line, "", RowKind::kNote);
                n.row.own_name = true;   // (a mod's own words, or already in the player's language)
                n.act = Act::kNote;
                notes.push_back(std::move(n));
            }
            out.insert(out.begin() + static_cast<std::ptrdiff_t>(about_at), notes.begin(), notes.end());
        }
    }
    return out;
}

bool Tab::Selectable(const Line& l) {
    return l.row.kind != RowKind::kHeading && l.row.kind != RowKind::kNote;
}

namespace {
// The row that can be picked nearest `from` in `lines` (at it, else the first after it, else the last before it).
template <class L, class Pick>
std::size_t NearestPickable(const std::vector<L>& lines, std::size_t from, Pick pick) {
    if (lines.empty()) return 0;
    from = std::min(from, lines.size() - 1);
    if (pick(lines[from])) return from;
    for (std::size_t i = from; i < lines.size(); ++i) {
        if (pick(lines[i])) return i;
    }
    for (std::size_t i = from; i-- > 0;) {
        if (pick(lines[i])) return i;
    }
    return from;
}
}  // namespace

std::size_t Tab::Resolve(const std::vector<Line>& lines) const {
    if (picked_known_) {
        for (std::size_t i = 0; i < lines.size(); ++i) {
            const Line& l = lines[i];
            if (Selectable(l) && l.act == picked_act_ && l.name == picked_name_ && l.row.name == picked_caption_) return i;
        }
    }
    return NearestPickable(lines, selected_, &Tab::Selectable);
}

void Tab::Remember(const std::vector<Line>& lines) {
    picked_known_ = selected_ < lines.size() && Selectable(lines[selected_]);
    if (!picked_known_) return;
    const Line& l = lines[selected_];
    picked_act_ = l.act, picked_name_ = l.name, picked_caption_ = l.row.name;
}

void Tab::Clamp() {
    // (row 355 (d): by the row's identity first: a press may itself add or take away a note line above it, e.g. a
    // mod switched on the list brings the "Restart needed" note; by place only for a row that is gone)
    const std::vector<Line> lines = Lines();
    selected_ = Resolve(lines);
    Remember(lines);
}

void Tab::Move(int step) {
    DropPending();   // (row 359: a browsed value not confirmed is dropped)
    const std::vector<Line> lines = Lines();
    const auto n = static_cast<std::ptrdiff_t>(lines.size());
    for (std::ptrdiff_t i = static_cast<std::ptrdiff_t>(selected_) + step; i >= 0 && i < n; i += step) {
        if (Selectable(lines[static_cast<std::size_t>(i)])) {
            selected_ = static_cast<std::size_t>(i);
            Remember(lines);   // (row 355 (d): the row moved to, by identity)
            return;
        }
    }
}

void Tab::Change(const Line& l, int step) {
    CoopMods::Loader& loader = *src_.loader;
    std::string problem;
    bool ok = true;
    switch (l.act) {
    case Act::kMod:
    case Act::kOn: {
        // native-tabs P4 (D4, N10): an On/Off box flips on Left and on Right alike (both ways always work)
        if (l.row.kind != RowKind::kToggle) break;
        if (!l.key.empty()) {   // (the randomizer's row: its own switch setting)
            FlipSetting(l.mod, l.key, l.row.on);
            return;
        }
        const std::string name = l.act == Act::kMod ? l.name : mod_;
        ok = loader.SetOn(name, !l.row.on, &problem);
        break;
    }
    case Act::kAbout:
        if (l.pages > 1) about_page_ = (about_page_ + l.pages + static_cast<std::size_t>(step > 0 ? 1 : l.pages - 1)) % l.pages;
        break;
    case Act::kEdit:
        editor_.Change(l.name, step);
        FollowEditor();
        return;
    case Act::kSetting: {
        const std::string mod = l.mod.empty() ? mod_ : l.mod;   // (Enemy forms' row on the list: its own mod)
        for (const CoopMods::SettingRow& s : loader.Settings(mod)) {
            if (s.setting.key != l.name) continue;
            if (s.locked) {
                ok = false;
                problem = kHostSetsThis;
                break;
            }
            // Row 359: a "restart" choice or number is browsed (pending_*), set by A (Decide) only.
            const bool browse = s.setting.restart && (s.setting.type == CoopMods::SettingType::Choice ||
                                                      s.setting.type == CoopMods::SettingType::Number);
            const std::string* pending = PendingFor(s);
            const std::string from = pending != nullptr ? *pending : s.value;
            std::string value = from;
            // (r3 R2-1: the randomizer's Settings row on "Custom": the first press shows the stored preset, kept as the
            // browsed value, so A on it leaves Custom for the saved preset)
            const bool custom = browse && s.setting.key == "preset" && mod == CoopRando::kFolder &&
                                HasSettingsString(loader.Settings(mod));
            if (s.setting.type == CoopMods::SettingType::Toggle) {
                value = l.row.on ? "0" : "1";   // (native-tabs P4, D4: Left and Right both flip it)
            } else if (custom && pending == nullptr) {
                value = s.value;
            } else if (s.setting.type == CoopMods::SettingType::Choice) {
                const auto& c = s.setting.choices;
                auto at = std::find_if(c.begin(), c.end(), [&](const auto& p) { return p.first == from; });
                const std::ptrdiff_t i = at == c.end() ? 0 : (at - c.begin()) + step;
                if (i < 0 || i >= static_cast<std::ptrdiff_t>(c.size())) break;
                value = c[static_cast<std::size_t>(i)].first;
            } else if (s.setting.type == CoopMods::SettingType::Number) {
                const double v = std::clamp(std::atof(from.c_str()) + step * s.setting.step, s.setting.min,
                                            s.setting.max);
                value = NumberText(v);
            } else {
                break;
            }
            if (browse) {
                if (value == s.value && !custom) {
                    DropPending();   // back on the value set: nothing to confirm
                } else {
                    pending_mod_ = mod, pending_key_ = l.name, pending_value_ = value, pending_base_ = s.value;
                }
            } else if (value != s.value) {
                ok = loader.Set(mod, l.name, value, &problem);
            }
        }
        break;
    }
    default:
        break;
    }
    if (!ok) Say(problem);
}

void Tab::Decide(const Line& l) {
    std::string problem;
    switch (l.act) {
    case Act::kMod:
        list_selected_ = selected_;
        mod_ = l.name;
        about_page_ = 0;
        selected_ = 0;
        picked_known_ = false;   // (row 355 (d): the page's first row that can be picked)
        Clamp();
        return;
    case Act::kOn:
        Change(l, l.row.on ? -1 : 1);
        return;
    case Act::kAbout:
        Change(l, 1);
        return;
    case Act::kReset:   // (native-tabs P4: asks first, on its question page; No, stay under the cursor)
        DropPending();
        asking_ = true;
        selected_ = 1;
        picked_known_ = false;
        Clamp();
        return;
    case Act::kNo:
        Answer(false);
        return;
    case Act::kYes:
        Answer(true);
        return;
    case Act::kCustomize:
        OpenEditor();
        return;
    case Act::kEdit:
        editor_.Decide(l.name);
        FollowEditor();
        return;
    case Act::kSetting:
        if (l.row.fixed) {
            Say(kHostSetsThis);
            return;
        }
        if (l.row.kind == RowKind::kToggle) {
            Change(l, l.row.on ? -1 : 1);
        } else if (!pending_key_.empty() && pending_mod_ == mod_ && pending_key_ == l.name) {
            // Row 359: the browsed value is set now (the one Set: the randomizer builds and shares only this one).
            for (const CoopMods::SettingRow& s : src_.loader->Settings(mod_)) {
                if (const std::string* pending = PendingFor(s)) {
                    const std::string value = *pending;
                    DropPending();
                    // (r2 F5: a preset picked over a settings string: the preset FIRST (the string still wins, so this
                    // Set plans no build), THEN the string cleared: the one change, one build of the preset)
                    const bool clear = l.name == "preset" && mod_ == CoopRando::kFolder &&
                                       HasSettingsString(src_.loader->Settings(mod_));
                    if (!src_.loader->Set(mod_, l.name, value, &problem) ||
                        (clear && !src_.loader->Set(mod_, "settings", "", &problem))) {
                        Say(problem);
                    }
                    return;
                }
            }
            DropPending();   // (its stored value changed meanwhile: nothing set)
        } else if (l.row.kind == RowKind::kAction) {  // text: type it
            for (const CoopMods::SettingRow& s : src_.loader->Settings(mod_)) {
                if (s.setting.key == l.name) typed_ = s.value;
            }
            typing_ = true;
        } else {
            Change(l, 1);
        }
        return;
    default:
        return;
    }
}

bool Tab::HasSettingsString(const std::vector<CoopMods::SettingRow>& settings) {
    for (const CoopMods::SettingRow& s : settings) {
        if (s.setting.key == "settings") return !CoopRando::SettingsString(s.value).empty();
    }
    return false;
}

std::string Tab::CustomizeValue(const std::vector<CoopMods::SettingRow>& settings) const {
    std::string string, preset;
    for (const CoopMods::SettingRow& s : settings) {
        if (s.setting.key == "settings") string = CoopRando::SettingsString(s.value);
        if (s.setting.key != "preset") continue;
        preset = s.value;
        for (const auto& [id, name] : s.setting.choices) {
            if (id == s.value) preset = name.empty() ? id : name;
        }
    }
    if (string.empty()) return preset;   // (a preset: its name, "Default" too)
    // (a string: its words from OOTRR's decode, "Custom: 3 changed: ..." -> "3 changed"; a preset's name; "Default")
    std::string words = src_.rando_settings ? src_.rando_settings(string) : std::string();
    if (const std::size_t at = words.find(". OOTRR:"); at != std::string::npos) words.resize(at);
    if (words.rfind("Custom: ", 0) == 0) {
        words = words.substr(8);
        if (const std::size_t at = words.find(':'); at != std::string::npos) words.resize(at);
        return words;
    }
    // (a preset's name or "Default" is short; OOTRR's reason it could not read the string is not: then "Custom")
    return words.empty() || words.size() > 32 || words.find("OOTRR") != std::string::npos ? "Custom" : words;
}

RandoEditor::Context Tab::EditorContext() const {
    RandoEditor::Context c;
    for (const CoopMods::SettingRow& s : src_.loader->Settings(mod_)) {
        if (s.setting.key == "settings") {
            c.settings = CoopRando::SettingsString(s.value);
            c.locked = c.locked || s.locked;
        } else if (s.setting.key == "preset") {
            c.preset = s.value;
            c.locked = c.locked || s.locked;
            for (const auto& [id, name] : s.setting.choices) c.offered.push_back({id, name.empty() ? id : name});
        }
    }
    c.session = src_.coop_on;
    c.set = [loader = src_.loader, mod = mod_](const std::string& key, const std::string& value, std::string* problem) {
        return loader->Set(mod, key, value, problem);
    };
    return c;
}

void Tab::OpenEditor() {
    if (src_.loader == nullptr || !src_.rando_tool) return;
    DropPending();
    editor_.Open(EditorContext());
    editor_was_open_ = true;
    FollowEditor();
}

void Tab::FollowEditor() {
    if (std::string said = editor_.TakeNote(); !said.empty()) Say(std::move(said));
    std::optional<std::string> focus = editor_.TakeFocus();
    if (editor_was_open_ && !editor_.open()) focus = std::string("customize");   // (closed: back on its row)
    editor_was_open_ = editor_.open();
    if (!focus) return;
    const std::vector<Line> lines = Lines();
    selected_ = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (!focus->empty() && lines[i].name == *focus && Selectable(lines[i])) {
            selected_ = i;
            break;
        }
    }
    picked_known_ = false;
    Clamp();
}

void Tab::Answer(bool yes) {
    asking_ = false;
    // (back on the Reset game row, wherever the list has it now)
    const std::vector<Line> list = Lines();
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (list[i].act == Act::kReset) selected_ = i;
    }
    picked_known_ = false;
    Remember(list);
    if (yes) {
        Say("Resetting the game...");
        if (restart_) restart_();
    }
}

bool Tab::FlipSetting(const std::string& mod, const std::string& key, bool on) {
    for (const CoopMods::SettingRow& s : src_.loader->Settings(mod)) {
        if (s.setting.key != key) continue;
        if (s.locked) {
            Say(kHostSetsThis);
            return false;
        }
        std::string problem;
        if (!src_.loader->Set(mod, key, on ? "0" : "1", &problem)) {
            Say(problem);
            return false;
        }
        return true;
    }
    return false;
}

bool Tab::Press(Input input) {
    if (src_.loader == nullptr) return false;
    const std::vector<Line> lines = Lines();
    Sync(lines);   // (row 355 (d): the press is for the row the player sees picked)
    if (editor_.typing()) {   // (Excluded locations' search)
        if (input == Input::kErase) {
            EraseUtf8(editor_.typed());
        } else if (input == Input::kDecide || input == Input::kBack) {
            editor_.EndTyping(input == Input::kDecide);
            FollowEditor();
        }
        return true;
    }
    if (typing_) {
        if (input == Input::kErase) {
            EraseUtf8(typed_);
        } else if (input == Input::kDecide && selected_ < lines.size()) {
            if (const std::string why = Refused(lines[selected_].name, typed_); !why.empty()) {
                Say(why);   // (still typing: the player mends it, or B leaves the value as it was)
                return true;
            }
            std::string problem;
            if (!src_.loader->Set(mod_, lines[selected_].name, typed_, &problem)) Say(problem);
            typing_ = false;
        } else if (input == Input::kBack) {
            typing_ = false;
        }
        return true;
    }
    note_.clear();
    if (asking_ && input == Input::kBack) {   // (the question page: B is No, stay)
        Answer(false);
        return true;
    }
    switch (input) {
    case Input::kUp: Move(-1); break;
    case Input::kDown: Move(1); break;
    case Input::kLeft:
    case Input::kRight:
        if (selected_ < lines.size()) {
            if (IsText(lines[selected_])) {   // a text row has no sides: Left / Right is Paste (the pad's way)
                AskPaste(lines[selected_]);
            } else {
                Change(lines[selected_], input == Input::kRight ? 1 : -1);
            }
        }
        break;
    case Input::kDecide:
        if (selected_ < lines.size()) Decide(lines[selected_]);
        break;
    case Input::kBack:
        if (mod_.empty()) return false;
        DropPending();
        if (editor_.open()) {   // (back one page; on its first page with a change: its question first)
            editor_.Back();
            FollowEditor();
            return true;
        }
        {
            const std::string was = mod_;
            mod_.clear();
            about_page_ = 0;
            selected_ = list_selected_;
            picked_known_ = false;
            // (row 355 (d): back on the row of the mod whose page it was, wherever the list has it now)
            const std::vector<Line> list = Lines();
            for (std::size_t i = 0; i < list.size(); ++i) {
                if (list[i].act == Act::kMod && list[i].name == was) selected_ = i;
            }
            Remember(list);
        }
        break;
    case Input::kErase: break;
    }
    Clamp();
    return true;
}

void Tab::Select(std::size_t row) {
    if (typing_) return;
    const std::vector<Line> lines = Lines();
    if (row < lines.size() && Selectable(lines[row])) {
        if (row != selected_) DropPending();
        selected_ = row, Remember(lines);
    }
}

void Tab::Click(std::size_t row, int side) {
    Select(row);
    const std::vector<Line> lines = Lines();
    if (typing_ || row != selected_ || row >= lines.size()) return;
    note_.clear();
    if (side != 0 && (lines[row].row.kind == RowKind::kToggle || lines[row].row.kind == RowKind::kChoice)) {
        Change(lines[row], side);
    } else if (side != 0 && IsText(lines[row])) {
        AskPaste(lines[row]);
    } else {
        Decide(lines[row]);
    }
    Clamp();
}

bool Tab::IsText(const Line& l) {
    return l.act == Act::kSetting && l.row.kind == RowKind::kAction;
}

// owner-rando-settings-string-too-long-0152: the randomizer's Settings string is stored only when it is one (CoopRando::
// SettingsString), so a mangled or half string is never kept, shared with the guests, or built from: the player is
// told what is wrong with it. Empty: clearing it (the preset is used) or another setting.
std::string Tab::Refused(const std::string& key, const std::string& text) const {
    if (mod_ != CoopRando::kFolder || key != "settings") return {};
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos || !CoopRando::SettingsString(text).empty()) return {};
    const std::string_view s = std::string_view(text).substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
    if (s.substr(0, 5) != "OOTRR") {
        return "That is not a settings string: one starts with OOTRR. Copy it whole from OOTRR, then paste it here.";
    }
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) {
            return "That is not a settings string: character " + std::to_string(i + 1) + " of " +
                   std::to_string(s.size()) + " is not a letter, a digit, '-' or '_'. Copy it whole from OOTRR, then "
                   "paste it here.";
        }
    }
    return "That is not a settings string: it is too short. Copy it whole from OOTRR, then paste it here.";
}

std::size_t Tab::MaxLength(const std::string& key) const {
    if (src_.loader != nullptr) {
        for (const CoopMods::SettingRow& s : src_.loader->Settings(mod_)) {
            if (s.setting.key == key) return std::min(s.setting.max_length, CoopMods::kMaxSettingValue);
        }
    }
    return CoopMods::kMaxSettingValue;
}

void Tab::AskPaste(const Line& l) {
    if (l.row.fixed) {
        Say(kHostSetsThis);
        return;
    }
    paste_wanted_ = true;
    paste_for_ = mod_ + "\n" + l.name;
}

void Tab::Copied(bool ok) {
    Say(ok ? "Copied the settings string: paste it on OOTRR's website or send it to a friend."
           : "The settings string could not be copied: the clipboard is busy. Try again.");
}

void Tab::OpenMod(const std::string& id) {
    if (src_.loader == nullptr || id.empty()) return;
    editor_.Close();
    editor_was_open_ = false;
    DropPending();
    asking_ = false;
    typing_ = false;
    typed_.clear();
    if (mod_ != id) {
        if (mod_.empty()) list_selected_ = selected_;
        mod_ = id;
        about_page_ = 0;
        selected_ = 0;
        picked_known_ = false;
    }
    Clamp();
}

bool Tab::TakePasteRequest() {
    return std::exchange(paste_wanted_, false);
}

void Tab::Paste(const std::optional<std::string>& clip, bool into_typing) {
    if (src_.loader == nullptr) return;
    const std::vector<Line> lines = Lines();
    Sync(lines);   // (row 355 (d))
    if (selected_ >= lines.size() || !IsText(lines[selected_])) return;
    const Line& l = lines[selected_];
    if (into_typing ? !typing_ : (typing_ || paste_for_ != mod_ + "\n" + l.name)) {
        return;   // the player left the field (or the row, or the page) while the text came: it is not for this one
    }
    if (!clip) {
        Say("The clipboard could not be read: copy the text again, then Paste.");
        return;
    }
    const std::size_t max = MaxLength(l.name);
    const std::size_t room = into_typing ? max - std::min(typed_.size(), max) : max;
    bool cut = false;
    const std::string text = CleanPaste(*clip, room, &cut);
    if (text.empty()) {
        Say(cut ? "No room left in this field."
                : clip->empty() ? "The clipboard has no text." : "The clipboard has no text this setting can take.");
        return;
    }
    if (into_typing) {   // Ctrl+V while typing: after what is typed, as a text field does
        typed_ += text;
        if (cut) Say("The text was longer than this setting takes (" + std::to_string(max) + "): the end was left out.");
        return;
    }
    if (cut) {   // not half a settings string: a cut one would be taken for the real thing
        Say("That text is longer than this setting takes (" + std::to_string(max) + "): nothing was changed.");
        return;
    }
    if (const std::string why = Refused(l.name, text); !why.empty()) {
        Say(why);
        return;
    }
    std::string problem;
    if (src_.loader->Set(mod_, l.name, text, &problem)) {
        Say("Pasted: " + std::to_string(CharStarts(text).size()) + " characters.");
    } else {
        Say(problem);
    }
}

bool Tab::SetTyped(const std::vector<std::uint32_t>& text) {
    if (!typing_ && !editor_.typing()) return false;
    typed_.clear();
    if (editor_.typing()) editor_.typed().clear();
    for (const std::uint32_t cp : text) Char(cp);
    return true;
}

bool Tab::Char(std::uint32_t cp) {
    if (!typing_ && !editor_.typing()) return false;
    if (cp < 0x20 || cp == 0x7F || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) return true;
    if (editor_.typing()) {   // (a search: a location's name is short)
        std::string one;
        AppendUtf8(one, cp);
        if (editor_.typed().size() + one.size() <= 64) editor_.typed() += one;
        return true;
    }
    const std::vector<Line> lines = Lines();
    Sync(lines);   // (row 355 (d))
    const std::size_t max = selected_ < lines.size() ? MaxLength(lines[selected_].name) : CoopMods::kMaxSettingValue;
    std::string one;
    AppendUtf8(one, cp);
    if (typed_.size() + one.size() <= max) typed_ += one;   // (the setting's own max_length, not only kMaxSettingValue)
    return true;
}

std::string Tab::PageTitle() const {
    if (src_.loader == nullptr || mod_.empty() || asking_) return {};
    if (editor_.open()) {   // (its page's or setting's label: OOTRR's words; "Customize settings": ours)
        bool own = false;
        const std::string title = editor_.Title(&own);
        return own ? title : CoopI18n::Tr(title);
    }
    for (const CoopMods::Row& m : src_.loader->Rows()) {
        if (m.name != mod_) continue;
        // (the kit's own mods' names have table lines; every other mod's is its author's own, shown as it is)
        const bool kit = m.id == CoopRando::kId || m.id == CoopFormsSwitch::kId;
        return kit ? CoopI18n::Tr(m.title) : m.title;
    }
    return {};
}

std::string Tab::ListNotice() const {
    if (src_.loader == nullptr || !mod_.empty() || asking_) return {};
    // (one line: the restart first, as Reset game is the answer; the reasons stay in the log and on the mod's page)
    if (src_.loader->RestartNeeded().needed) return CoopI18n::Tr("Reset the game to use the changes.");
    if (src_.coop) {
        for (const std::string& line : src_.coop()) {
            if (!line.empty()) return CoopI18n::Tr(line);
        }
    }
    return {};
}

CoopPauseMenu::View Tab::view() const {
    CoopPauseMenu::View v;
    const std::vector<Line> lines = Lines();
    for (const Line& l : lines) v.rows.push_back(l.row);
    // (row 355 (d): the row picked where it is now, not the place it had: a note above it may have come or gone)
    const std::size_t selected = Resolve(lines);
    if (selected < lines.size() && Selectable(lines[selected])) {
        v.selected = static_cast<int>(selected);
        const Line& l = lines[selected];
        // (a mod's title, caption and help are its author's own text: not looked up in the table)
        v.help_title = l.row.own_name ? l.row.name : CoopI18n::Tr(l.row.name);
        v.help = l.own_help ? l.help : CoopI18n::Tr(l.help);
        if (editor_.typing()) {
            v.rows[selected].value = TailShown(editor_.typed()) + "_";
            v.typing = true;
            v.field = editor_.typed();
            v.help = CoopI18n::Tr("Type or Ctrl+V, then Enter. Esc: as it was.");
        } else if (typing_) {
            v.rows[selected].value = TailShown(typed_) + "_";   // (the end: where the next character goes)
            v.typing = true;
            v.field = typed_;   // (the window's text field: the whole text, never the drawn end)
            v.help = CoopI18n::Tr("Type or Ctrl+V, then Enter. Esc: as it was.");   // (a line of the table: keep it whole)
            // (the module's split shape reads "12 characters (34 of 64 bytes)" whole)
            v.hint = CoopI18n::Tr(std::to_string(CharStarts(typed_).size()) + " characters (" +
                                  std::to_string(typed_.size()) + " of " + std::to_string(MaxLength(l.name)) +
                                  " bytes)");
        }
    }
    if (!typing()) {
        // (fix-rc-mods-tab-0141: the list's notice heads the help box, the row's own help after it; the box pages both)
        if (const std::string notice = ListNotice(); !notice.empty()) {
            v.help = v.help.empty() ? notice : notice + "\n" + v.help;
        }
    }
    if (!note_.empty()) {
        v.gold = note_;
    } else if (src_.loader != nullptr && src_.loader->RestartNeeded().needed) {
        v.gold = CoopI18n::Tr("Reset the game to use the changes.");
    }
    const bool on_text = !typing_ && selected < lines.size() && IsText(lines[selected]) && !lines[selected].row.fixed;
    // (the question page: Left / Right do nothing there, so no Switch prompt)
    v.change = typing() || asking_ ? "" : CoopI18n::Tr(on_text ? "Paste" : "Switch");
    v.title = PageTitle();
    const bool on_reset = !typing() && selected < lines.size() && lines[selected].act == Act::kReset;
    v.confirm = typing() ? CoopI18n::Tr("Done")
                        : CoopI18n::Tr(on_reset ? "Reset" : mod_.empty() && !asking_ ? "Open" : "Choose");
    v.back = CoopI18n::Tr(mod_.empty() && !typing() && !asking_ ? "Close" : "Back");
    return v;
}

}  // namespace CoopModsTab
