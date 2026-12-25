// SPDX-License-Identifier: GPL-3.0-or-later
// The Squadala window's protocol, the part with no OS in it (coop_ui_ipc_codec.h).
#include "coop_ui_ipc_codec.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <utility>

#include "coop_mod_json.h"

namespace CoopUiIpc {

namespace {

constexpr int kWantLongshot = -3;   // coop_pause.h kWantLongshotMenu (patch 0037)
constexpr int kWantRestart = -4;    // coop_pause.h kWantRestart (patch 0072)

void PutU32(std::string& s, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) s.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}

std::uint32_t GetU32(const std::string& s, std::size_t at) {
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(static_cast<unsigned char>(s[at + i])) << (8 * i);
    return v;
}

std::string Str(const char* s) {
    return JsonString(s != nullptr ? std::string_view(s) : std::string_view());
}

std::optional<int> Int(const CoopModJson::Value& v, std::string_view key) {
    const auto n = v.Number(key);
    if (!n || !std::isfinite(*n) || *n < -2147483648.0 || *n > 2147483647.0) return std::nullopt;
    return static_cast<int>(*n);
}

// A fraction or ratio of `rect` (finite, else 0: the module's Window::Valid then refuses the place).
float Float(const CoopModJson::Value& v, std::string_view key) {
    const auto n = v.Number(key);
    return n && std::isfinite(*n) && *n > -1e6 && *n < 1e6 ? static_cast<float>(*n) : 0.0f;
}

// A number of a shape, short: 4 significant digits are a tenth of a pixel on a 4K square.
std::string Short(float f) {
    if (!std::isfinite(f)) f = 0;
    char b[32];
    std::snprintf(b, sizeof b, "%.4g", static_cast<double>(f));
    return b;
}

}  // namespace

std::string Frame(std::string_view json) {
    if (json.size() > kMaxFrame) return {};
    std::string f;
    f.reserve(4 + json.size());
    PutU32(f, static_cast<std::uint32_t>(json.size()));
    f.append(json);
    return f;
}

bool FrameReader::Feed(const char* data, std::size_t n) {
    if (failed_) return false;
    if (at_ > 0 && at_ >= buf_.size() / 2) {   // (drop what was read, now and then: no unbounded growth)
        buf_.erase(0, at_);
        at_ = 0;
    }
    buf_.append(data, n);
    if (buf_.size() - at_ >= 4 && GetU32(buf_, at_) > kMaxFrame) failed_ = true;
    return !failed_;
}

std::optional<std::string> FrameReader::Next() {
    if (failed_ || buf_.size() - at_ < 4) return std::nullopt;
    const std::uint32_t n = GetU32(buf_, at_);
    if (n > kMaxFrame) {
        failed_ = true;
        return std::nullopt;
    }
    if (buf_.size() - at_ - 4 < n) return std::nullopt;
    std::string text = buf_.substr(at_ + 4, n);
    at_ += 4 + n;
    if (buf_.size() - at_ >= 4 && GetU32(buf_, at_) > kMaxFrame) failed_ = true;   // (the next one's length is known)
    return text;
}

std::vector<std::uint32_t> DecodeUtf8(std::string_view text) {
    std::vector<std::uint32_t> out;
    std::size_t i = 0;
    while (i < text.size()) {
        const auto b = static_cast<unsigned char>(text[i]);
        int len = 0;
        std::uint32_t cp = 0;
        if (b < 0x80) {
            len = 1, cp = b;
        } else if ((b & 0xE0) == 0xC0) {
            len = 2, cp = b & 0x1F;
        } else if ((b & 0xF0) == 0xE0) {
            len = 3, cp = b & 0x0F;
        } else if ((b & 0xF8) == 0xF0) {
            len = 4, cp = b & 0x07;
        } else {
            ++i;   // (a continuation or invalid lead byte alone)
            continue;
        }
        if (i + static_cast<std::size_t>(len) > text.size()) break;
        bool ok = true;
        for (int k = 1; k < len; ++k) {
            const auto c = static_cast<unsigned char>(text[i + k]);
            if ((c & 0xC0) != 0x80) {
                ok = false;
                break;
            }
            cp = (cp << 6) | (c & 0x3F);
        }
        static constexpr std::uint32_t kMin[] = {0, 0, 0x80, 0x800, 0x10000};
        if (!ok || cp < kMin[len] || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) {
            ++i;
            continue;
        }
        out.push_back(cp);
        i += static_cast<std::size_t>(len);
    }
    return out;
}

// The length of the valid UTF-8 sequence at text[i] (1-4), 0 when it is not one (DecodeUtf8's rules).
static int ValidAt(std::string_view text, std::size_t i) {
    const auto b = static_cast<unsigned char>(text[i]);
    const int len = b < 0x80 ? 1 : (b & 0xE0) == 0xC0 ? 2 : (b & 0xF0) == 0xE0 ? 3 : (b & 0xF8) == 0xF0 ? 4 : 0;
    if (len <= 1) return len;
    return i + static_cast<std::size_t>(len) <= text.size() && DecodeUtf8(text.substr(i, static_cast<std::size_t>(len))).size() == 1
               ? len : 0;
}

std::string JsonString(std::string_view text) {
    std::string s;
    s.reserve(text.size() + 2);
    s.push_back('"');
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        const auto c = static_cast<unsigned char>(ch);
        if (c >= 0x80) {   // (only valid UTF-8 goes out, whatever the source: a broken sequence is U+FFFD)
            const int len = ValidAt(text, i);
            if (len == 0) {
                s += "\xEF\xBF\xBD";   // U+FFFD
            } else {
                s.append(text.substr(i, static_cast<std::size_t>(len)));
                i += static_cast<std::size_t>(len) - 1;
            }
            continue;
        }
        switch (c) {
        case '"': s += "\\\""; break;
        case '\\': s += "\\\\"; break;
        case '\n': s += "\\n"; break;
        case '\r': s += "\\r"; break;
        case '\t': s += "\\t"; break;
        default:
            if (c < 0x20 || c == 0x7F) {
                char u[8];
                std::snprintf(u, sizeof u, "\\u%04x", c);
                s += u;
            } else {
                s.push_back(ch);
            }
        }
    }
    s.push_back('"');
    return s;
}

std::string EndpointName(std::uint32_t pid) {
    return "squadala-ui-" + std::to_string(pid >> 16) + "-" + std::to_string(pid & 0xFFFFu);
}

std::vector<std::string> SocketDirs(const char* xdg_runtime_dir, const char* tmpdir) {
    std::vector<std::string> dirs;
    for (const char* d : {xdg_runtime_dir, tmpdir}) {
        if (d != nullptr && d[0] == '/') {
            std::string s(d);
            while (s.size() > 1 && s.back() == '/') s.pop_back();
            dirs.push_back(s);
        }
    }
    dirs.emplace_back("/tmp");
    return dirs;
}

std::optional<int> InputEvent(std::string_view ev) {
    static constexpr std::pair<std::string_view, int> kWords[] = {
        {"up", HOS_COOP_MENU_UP},           {"down", HOS_COOP_MENU_DOWN},     {"left", HOS_COOP_MENU_LEFT},
        {"right", HOS_COOP_MENU_RIGHT},     {"confirm", HOS_COOP_MENU_CONFIRM}, {"back", HOS_COOP_MENU_BACK},
        {"select", HOS_COOP_MENU_SELECT},   {"click", HOS_COOP_MENU_CLICK},
    };
    for (const auto& [word, event] : kWords) {
        if (word == ev) return event;
    }
    return std::nullopt;
}

static std::string RowJson(const HosCoopMenuRow& r, std::uint8_t tint) {
    std::string s = "{\"name\":" + Str(r.name) + ",\"value\":" + Str(r.value) + ",\"kind\":" + std::to_string(r.kind) +
                    ",\"on\":" + std::to_string(r.on) + ",\"left\":" + std::to_string(r.left) +
                    ",\"right\":" + std::to_string(r.right) + ",\"fixed\":" + std::to_string(r.fixed);
    if (tint != 0) s += ",\"tint\":" + std::to_string(tint);
    return s + "}";
}

// (a row the player cannot select: history on an `end` page, which the budget may drop)
static bool TextRow(const HosCoopMenuRow& r) {
    return r.kind == HOS_COOP_MENU_HEADING || r.kind == HOS_COOP_MENU_NOTE;
}

// cut: the rows dropped at the front (kPageBudget).
static std::string PageBody(int tab, const HosCoopMenuPage& p, const PageExtra* x, int* cut) {
    const int n = p.rows != nullptr && p.rows_n > 0 ? p.rows_n : 0;
    const auto tint_of = [x](int i) -> std::uint8_t {
        return x != nullptr && static_cast<std::size_t>(i) < x->tint.size() ? x->tint[static_cast<std::size_t>(i)] : 0;
    };
    std::vector<std::string> rows;
    rows.reserve(static_cast<std::size_t>(n));
    std::size_t bytes = 0;
    bool player_tint = false;
    for (int i = 0; i < n; ++i) {
        const std::uint8_t t = tint_of(i);
        player_tint = player_tint || (t >= 1 && t <= 16);
        rows.push_back(RowJson(p.rows[i], t));
        bytes += rows.back().size() + 1;
    }
    // design-menu-ux 3.3: an `end` page (the chat) over the budget drops its oldest messages: a row, then the untinted
    // NOTE rows under it (the text of the message whose name row went), until it fits or a selectable row is first.
    int first = 0;
    const bool end = x != nullptr && x->end;
    while (end && bytes > kPageBudget && first < n && TextRow(p.rows[first])) {
        do {
            bytes -= rows[static_cast<std::size_t>(first)].size() + 1;
            ++first;
        } while (first < n && p.rows[first].kind == HOS_COOP_MENU_NOTE && tint_of(first) == 0);
    }
    if (cut != nullptr) *cut = first;
    std::string s = "\"tab\":" + std::to_string(tab) + ",\"rows\":[";
    for (int i = first; i < n; ++i) {
        if (i > first) s.push_back(',');
        s += rows[static_cast<std::size_t>(i)];
    }
    const int selected = p.selected >= first ? p.selected - first : p.selected < 0 ? p.selected : -1;
    s += "],\"selected\":" + std::to_string(selected) + ",\"typing\":" + std::to_string(p.typing ? 1 : 0) +
         ",\"help_title\":" + Str(p.help_title) + ",\"help\":" + Str(p.help) + ",\"hint\":" + Str(p.hint) +
         ",\"gold\":" + Str(p.gold) + ",\"change\":" + Str(p.change) + ",\"confirm\":" + Str(p.confirm) +
         ",\"back\":" + Str(p.back);
    if (end) s += ",\"end\":1";
    // The typing row's whole text for the window's text field (owner-rando-settings-string-too-long-0152): the row's
    // value is the native list's drawing of it (a long text's end with "..." before it, a "_" cursor), and the field
    // sends back all it holds, so a field filled from the value made a long settings string "...<its end>_".
    if (p.typing && selected >= 0 && p.selected < n) {
        std::string field;
        if (x != nullptr && x->field) {
            field = *x->field;
        } else {
            field = p.rows[p.selected].value != nullptr ? p.rows[p.selected].value : "";
            if (!field.empty() && field.back() == '_') field.pop_back();   // (the cursor the native list draws)
        }
        if (field.size() > kFieldMax) field.clear();
        s += ",\"field\":" + Str(field.c_str());
    }
    if (first > 0) s += ",\"cut\":" + std::to_string(first);
    if (player_tint) {
        s += ",\"tint_rgb\":[";
        for (std::size_t k = 0; k < x->player_rgb.size(); ++k) {
            char hex[8];
            std::snprintf(hex, sizeof hex, "#%06x", static_cast<unsigned>(x->player_rgb[k] & 0xFFFFFFu));
            if (k > 0) s.push_back(',');
            s += "\"" + std::string(hex) + "\"";
        }
        s += "]";
    }
    return s;
}

std::string PageJson(int tab, std::uint64_t rev, const HosCoopMenuPage& page, const PageExtra* extra) {
    return "{\"t\":\"page\",\"rev\":" + std::to_string(rev) + "," + PageBody(tab, page, extra, nullptr) + "}";
}

std::string PictureBody(int tab, bool filled, const HosCoopMenuPicture& picture) {
    std::string s = "\"tab\":" + std::to_string(tab) + ",\"live\":" + std::to_string(filled && picture.live ? 1 : 0) +
                    ",\"shapes\":[";
    const int n = filled && picture.shapes != nullptr && picture.shapes_n > 0
                      ? (picture.shapes_n < HOS_COOP_MENU_MAX_SHAPES ? picture.shapes_n : HOS_COOP_MENU_MAX_SHAPES)
                      : 0;
    bool first = true;
    for (int i = 0; i < n; ++i) {
        const HosCoopMenuShape& p = picture.shapes[i];
        if (p.n < 3 || p.n > HOS_COOP_MENU_SHAPE_POINTS) continue;
        if (!first) s.push_back(',');
        first = false;
        s += "[" + std::to_string(p.rgba) + "," + std::to_string(p.outline ? 1 : 0);
        for (int k = 0; k < 2 * p.n; ++k) s += "," + Short(p.xy[k]);
        s.push_back(']');
    }
    s.push_back(']');
    return s;
}

void Outbox::Push(Kind kind, std::string frame) {
    if (frame.empty()) return;
    if (frames_.size() >= kMaxOutbox) {
        for (auto it = frames_.begin(); it != frames_.end(); ++it) {
            if (it->kind == Kind::kPage) {
                frames_.erase(it);
                ++dropped_;
                break;
            }
        }
        if (frames_.size() >= kMaxOutbox) {   // (all answers: the mod reads nothing; the newest page goes instead)
            if (kind == Kind::kPage) {
                ++dropped_;
                return;
            }
        }
    }
    frames_.push_back(Item{kind, std::move(frame)});
}

std::string Outbox::Pop() {
    if (frames_.empty()) return {};
    std::string f = std::move(frames_.front().frame);
    frames_.pop_front();
    return f;
}

bool Session::Receive(std::string_view json) {
    const auto v = CoopModJson::Parse(json);
    if (!v || v->kind != CoopModJson::Value::Kind::Object) return false;
    const std::string t = v->Text("t").value_or("");
    if (t == "hello") {
        const int theirs = Int(*v, "v").value_or(1);
        version_ = theirs < kVersion ? theirs : kVersion;
        greeted_ = true;
        caps_mods_ = false;
        if (const auto* caps = v->Get("caps"); caps != nullptr && caps->kind == CoopModJson::Value::Kind::Array) {
            for (const auto& c : caps->array) {
                if (c.kind == CoopModJson::Value::Kind::String && c.string == "mods") caps_mods_ = true;
            }
        }
        if (menu_.mods) menu_.mods->SetCaps(caps_mods_);
        SendTabs(true, "hello_r");
        if (shown_ >= 0) SendPage(shown_, true);   // (a reconnect: the window still open)
        return true;
    }
    if (!greeted_) return true;   // (nothing before hello)
    const int tab = Int(*v, "tab").value_or(-1);
    if (t == "show") {
        if (tab >= 0 && tab < menu_.tabs()) Show(tab);
    } else if (t == "hide") {
        if (tab >= 0 && tab == shown_) Hide(tab);
    } else if (t == "input") {
        const int seq = Int(*v, "seq").value_or(0);
        const auto ev = InputEvent(v->Text("ev").value_or(""));
        int taken = 0;
        if (ev && tab >= 0 && tab < menu_.tabs()) {
            if (tab != shown_) Show(tab);   // (a press on a tab is on the tab the window shows)
            int arg = Int(*v, "arg").value_or(0);
            if ((*ev == HOS_COOP_MENU_SELECT || *ev == HOS_COOP_MENU_CLICK) && tab == shown_ && arg >= 0) {
                arg += row_cut_;   // (the window's row numbers start after the rows the budget cut)
            }
            taken = menu_.input(tab, *ev, arg, Int(*v, "arg2").value_or(0)) != 0 ? 1 : 0;
        }
        out_.Push(Outbox::Kind::kAnswer, Frame("{\"t\":\"input_r\",\"seq\":" + std::to_string(seq) +
                                                ",\"taken\":" + std::to_string(taken) + "}"));
        if (ev && *ev == HOS_COOP_MENU_BACK && taken == 0 && shown_ == tab) {
            Hide(tab);   // (Back with nowhere to go: the window closes, as Hookshot closed its menu)
        }
    } else if (t == "text") {
        const int row = Int(*v, "row").value_or(-1);
        if (tab >= 0 && tab < menu_.tabs() && row >= 0 && menu_.set_text) {
            menu_.set_text(tab, tab == shown_ ? row + row_cut_ : row, DecodeUtf8(v->Text("value").value_or("")));
        }
    } else if (t == "mods_r") {
        if (menu_.mods) {
            const auto seq = v->Number("seq");
            std::vector<std::string> skipped;
            if (const auto* sk = v->Get("skipped"); sk != nullptr && sk->kind == CoopModJson::Value::Kind::Array) {
                for (const auto& id : sk->array) {
                    if (id.kind == CoopModJson::Value::Kind::String) skipped.push_back(id.string);
                }
            }
            if (seq && *seq >= 1) {
                menu_.mods->Answer(static_cast<std::uint64_t>(*seq), v->Bool("ok").value_or(false),
                                   v->Text("why").value_or(""), std::move(skipped));
            }
        }
    } else if (t == "mods_changed") {
        if (menu_.mods) menu_.mods->Changed();
    } else if (t == "rect") {
        // The live picture's place (row 0019): the game's picture beside the window, as fractions of it. Kept for the
        // next picture asked (the module frames its camera in it); `open` false: the window shows no picture place.
        rect_.tab = tab;
        rect_.x0 = Float(*v, "x0");
        rect_.y0 = Float(*v, "y0");
        rect_.x1 = Float(*v, "x1");
        rect_.y1 = Float(*v, "y1");
        rect_.aspect = Float(*v, "aspect");
        rect_.open = v->Bool("open").value_or(false);
    } else if (t == "restart") {
        // The window's answer to `want restart` (row 0072): only "yes" restarts.
        if (menu_.restart) menu_.restart(v->Text("answer").value_or("") == "yes");
    } else if (t == "report") {   // design-ingame-bug-report-0153
        const std::string picture = v->Text("picture").value_or("");
        if (menu_.report) menu_.report(picture.empty() ? std::nullopt : std::optional<std::string>(picture));
    } else if (t == "ping") {
        out_.Push(Outbox::Kind::kAnswer,
                  Frame("{\"t\":\"pong\",\"n\":" + std::to_string(Int(*v, "n").value_or(0)) + "}"));
    }
    // (unknown types, a newer mod's: ignored)
    return true;
}

void Session::Tick() {
    Tick(static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now().time_since_epoch())
                                        .count()));
}

void Session::Tick(std::uint64_t now_ms) {
    if (menu_.mods) {
        // (also before hello and between connections: a request with no window to send it to waits, then "no answer")
        const std::uint64_t now = menu_.now_ms ? menu_.now_ms() : now_ms;
        if (greeted_) {
            for (auto& json : menu_.mods->TakeJson(caps_mods_, now)) out_.Push(Outbox::Kind::kAnswer, Frame(json));
        }
        menu_.mods->Expire(now);
    }
    if (!greeted_) return;
    SendTabs(false, "tabs");
    if (shown_ >= 0) {
        if (shown_ >= static_cast<int>(tabs_.size())) {
            Hide(shown_);   // (the tab went: the Mods tab with no mods)
        } else {
            SendPage(shown_, false);
            SendPicture(shown_, now_ms);
            SendPreview(shown_);
        }
    }
    const int want = menu_.wanted ? menu_.wanted() : HOS_COOP_MENU_WANT_NOTHING;
    if (want == HOS_COOP_MENU_WANT_NOTHING) return;
    std::string w;
    if (want >= 0) {
        w = "{\"t\":\"want\",\"what\":\"open\",\"tab\":" + std::to_string(want) + "}";
    } else if (want == HOS_COOP_MENU_WANT_CLOSE) {
        w = "{\"t\":\"want\",\"what\":\"close\"}";
    } else if (want == kWantLongshot) {
        w = "{\"t\":\"want\",\"what\":\"longshot\"}";
    } else if (want == kWantRestart) {
        const RestartAsk ask = menu_.restart_ask ? menu_.restart_ask() : RestartAsk{};
        w = std::string("{\"t\":\"want\",\"what\":\"restart\",\"how\":\"") + (ask.kit ? "kit" : "longshot") +
            "\",\"text\":" + JsonString(ask.text) + "}";
    }
    if (!w.empty()) out_.Push(Outbox::Kind::kAnswer, Frame(w));
}

void Session::Close() {
    if (shown_ >= 0) Hide(shown_);
    greeted_ = false;
    caps_mods_ = false;
    if (menu_.mods) menu_.mods->SetCaps(false);
    rect_ = Rect{};   // (the next window says its place again)
    picture_sent_ = false;
    preview_rev_ = 0;
    out_.Clear();
}

// design-ingame-bug-report-0153: the report's small picture, about 21 KB of base64, sent once. As an answer: the outbox
// drops the oldest page first, and this one comes only once.
void Session::SendPreview(int tab) {
    if (!menu_.preview) return;
    const std::shared_ptr<const CoopPlayerReport::Preview> p = menu_.preview(tab);
    const std::uint64_t rev = p != nullptr ? p->rev : 0;
    if (rev == preview_rev_) return;
    preview_rev_ = rev;
    const int w = p != nullptr ? p->width : 0, h = p != nullptr ? p->height : 0;
    out_.Push(Outbox::Kind::kAnswer,
              Frame("{\"t\":\"preview\",\"tab\":" + std::to_string(tab) + ",\"w\":" + std::to_string(w) + ",\"h\":" +
                    std::to_string(h) + ",\"rgb\":" + JsonString(p != nullptr ? std::string_view(p->rgb) : std::string_view()) +
                    "}"));
}

void Session::SendTabs(bool force, const char* type) {
    std::vector<std::string> now;
    const int n = menu_.tabs ? menu_.tabs() : 0;
    for (int i = 0; i < n; ++i) {
        const char* name = menu_.tab_name(i);
        now.emplace_back(name != nullptr ? name : "");
    }
    if (!force && now == tabs_) return;
    tabs_ = std::move(now);
    std::string s = std::string("{\"t\":\"") + type + "\"";
    if (force) {
        s += ",\"v\":" + std::to_string(version_) + ",\"module\":" + JsonString(module_) + ",\"title\":\"Squadala\"";
    }
    s += ",\"tabs\":[";
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        if (i > 0) s.push_back(',');
        s += JsonString(tabs_[i]);
    }
    s += "]}";
    out_.Push(Outbox::Kind::kAnswer, Frame(s));
}

void Session::SendPage(int tab, bool force) {
    HosCoopMenuPage p{};
    p.size = sizeof(HosCoopMenuPage);
    p.selected = -1;
    if (menu_.page(tab, &p) == 0) return;
    PageExtra extra;
    const bool has_extra = menu_.page_extra && menu_.page_extra(tab, &extra);
    int cut = 0;
    std::string body = PageBody(tab, p, has_extra ? &extra : nullptr, &cut);   // (copied at once: the strings hold until the next call)
    if (!force && body == last_page_) return;
    last_page_ = std::move(body);
    row_cut_ = cut;
    std::string json = "{\"t\":\"page\",\"rev\":" + std::to_string(++rev_) + "," + last_page_ + "}";
    std::string frame = Frame(json);
    if (frame.empty()) {   // (over 60000 bytes: the rows' help cut; never seen with the module's pages)
        frame = Frame("{\"t\":\"page\",\"rev\":" + std::to_string(rev_) + ",\"tab\":" + std::to_string(tab) +
                      ",\"rows\":[],\"selected\":-1,\"typing\":0,\"help\":\"(page too large)\"}");
    }
    out_.Push(Outbox::Kind::kPage, std::move(frame));
}

// The shown tab's picture, asked every tick while it shows (the live picture's camera holds only while it is asked:
// coop_look_view.h kHoldMs), sent when it changed and at most every kPictureMs. A tab with no picture sends none, and
// one whose picture went sends one empty picture (the mod hides its square).
void Session::SendPicture(int tab, std::uint64_t now_ms) {
    if (!menu_.picture) return;
    HosCoopMenuPicture p{};
    p.size = sizeof(HosCoopMenuPicture);
    if (rect_.open && rect_.tab == tab) {
        p.window[0] = rect_.x0;
        p.window[1] = rect_.y0;
        p.window[2] = rect_.x1;
        p.window[3] = rect_.y1;
        p.aspect = rect_.aspect;
    }
    const bool filled = menu_.picture(tab, &p) != 0;
    if (!filled && last_picture_.empty()) return;   // (no picture, and none shown)
    std::string body = PictureBody(tab, filled, p);   // (copied at once: the shapes hold until the next call)
    if (body == last_picture_) return;
    if (picture_sent_ && now_ms - picture_ms_ < kPictureMs) return;   // (the next tick sends it, still changed)
    std::string frame = Frame("{\"t\":\"picture\",\"rev\":" + std::to_string(picture_rev_ + 1) + "," + body + "}");
    if (frame.empty()) return;   // (over 60000 bytes: 256 shapes of 8 points are ~45 KB, so never)
    ++picture_rev_;
    last_picture_ = filled ? std::move(body) : std::string();
    picture_ms_ = now_ms;
    picture_sent_ = true;
    out_.Push(Outbox::Kind::kPage, std::move(frame));
}

void Session::Show(int tab) {
    if (shown_ == tab) {
        SendPage(tab, true);
        return;
    }
    if (shown_ >= 0) Hide(shown_);
    shown_ = tab;
    last_page_.clear();
    last_picture_.clear();
    menu_.input(tab, HOS_COOP_MENU_SHOW, 0, 0);
    SendPage(tab, true);
}

void Session::Hide(int tab) {
    menu_.input(tab, HOS_COOP_MENU_HIDE, 0, 0);
    if (shown_ == tab) {
        shown_ = -1;
        last_page_.clear();
        last_picture_.clear();
    }
}

}  // namespace CoopUiIpc
