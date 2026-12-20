// coop_mod_plugins.h: each mod gets its own table; the table's calls find the
// mod from `self`; every call into a mod goes through Guarded.
#include "coop_mod_plugins.h"

#include "coop_mod_screens.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <string_view>
#include <type_traits>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace CoopModPlugins {

namespace {

template <typename Fn>
struct Callback {
    Fn fn;
    void* user;
};

}  // namespace

struct Host::Slot {
    // The table a mod gets, with the way back to its slot. Standard layout, so `self` is the Table.
    struct Table {
        CoopModApi api;
        Slot* slot;
    };

    Table table{};
    CoopMods::Loader* loader = nullptr;
    const Game* game = nullptr;
    std::string name;  // the mod's folder name (the Loader's key)
    std::string id;
    std::string folder;
    void* handle = nullptr;
    coop_mod_stop_fn stop = nullptr;
    std::atomic<bool> on{false};
    bool starting = false;  // registration is allowed (only inside coop_mod_start)
    std::vector<Callback<coop_mod_frame_fn>> frame;
    std::vector<Callback<coop_mod_overlay_fn>> overlay;
    std::vector<Callback<coop_mod_key_fn>> key;
    std::vector<Callback<coop_mod_setting_fn>> setting;
    std::vector<std::pair<std::uint32_t, Callback<coop_mod_hook_fn>>> hook;
    std::vector<Callback<coop_mod_screen_fn>> screen;  // (API v2)
    std::vector<Callback<coop_mod_data_fn>> data;      // (API v4)
    std::mutex said_mutex;                             // (API v4) the data_set refusals logged, once each
    std::set<std::string> said;
    bool file_select = false;                          // (its mod.json's "file_select")
    std::atomic<std::uint64_t> hold{0};                // (API v2) the buttons it holds from the game
    // (API v2) The screen the hold was set on (object and kind) and when that screen last updated: the hold ends when
    // that screen stops updating (closed: the HUD's updates do not keep it) or the object updates as another kind.
    std::atomic<std::uint64_t> hold_screen{0};
    std::atomic<std::uint32_t> hold_kind{0};
    std::atomic<std::uint64_t> hold_seen_ms{0};
    std::atomic<bool> said_outside{false};             // (API v2) a v2 call outside on_screen was logged
    std::atomic<bool> said_bad_sound{false};           // (API v2) a play_sound with a bad name was logged
    // (API v5) Its labels, under the host's labels_mutex_ (one lock for every mod: Labels' snapshot is whole).
    std::size_t index = 0;                             // its place in the load order
    std::mutex* labels_mutex = nullptr;
    std::vector<LabelGone>* labels_gone = nullptr;     // the host's list of labels taken away since the last Labels
    std::array<std::optional<Label>, COOP_MOD_LABEL_SLOTS> labels;

    static Slot* Of(const CoopModApi* self) {
        return self == nullptr ? nullptr : reinterpret_cast<const Table*>(self)->slot;
    }
    void Say(const std::string& line) const {
        if (game->log) {
            game->log("mod " + id + ": " + line);
        }
    }
    // A call into the mod crashed: off for this run, and the tab says so.
    void Crashed(const char* where) {
        if (on.exchange(false)) {
            const std::string problem = std::string("crashed in its ") + where + ": switched off until the next start";
            Say(problem);
            loader->NoteCode(name, problem);
        }
    }
};

namespace {

using Slot = Host::Slot;
static_assert(std::is_standard_layout_v<Slot::Table>);
// Review fix 1 (design-mod-balloon-text-api): the loader refuses a too-new mod by its own kApiVersion, so it must be
// the table's version.
static_assert(CoopMods::kApiVersion == static_cast<int>(COOP_MOD_API_VERSION));

// (API v2) The screen update this thread is in, and the mod being called: the v2 calls work only for that mod.
thread_local const ScreenUpdate* t_update = nullptr;
thread_local Slot* t_slot = nullptr;

// ---- the calls into a mod, each through Guarded ----

struct FrameCall {
    coop_mod_frame_fn fn;
    void* user;
};
void RunFrame(void* p) {
    auto* c = static_cast<FrameCall*>(p);
    c->fn(c->user);
}

struct OverlayCall {
    coop_mod_overlay_fn fn;
    void* user;
    const CoopModDraw* draw;
};
void RunOverlay(void* p) {
    auto* c = static_cast<OverlayCall*>(p);
    c->fn(c->user, c->draw);
}

struct KeyCall {
    coop_mod_key_fn fn;
    void* user;
    std::uint32_t vk;
    int down, repeat, taken;
};
void RunKey(void* p) {
    auto* c = static_cast<KeyCall*>(p);
    c->taken = c->fn(c->user, c->vk, c->down, c->repeat);
}

struct SettingCall {
    coop_mod_setting_fn fn;
    void* user;
    const char* key;
    const char* value;
};
void RunSetting(void* p) {
    auto* c = static_cast<SettingCall*>(p);
    c->fn(c->user, c->key, c->value);
}

struct HookCall {
    coop_mod_hook_fn fn;
    void* user;
    std::uint32_t hook;
    int phase;
    std::uint64_t* x;
    int result;
};
void RunHook(void* p) {
    auto* c = static_cast<HookCall*>(p);
    c->result = c->fn(c->user, c->hook, c->phase, c->x);
}

struct ScreenCall {
    coop_mod_screen_fn fn;
    void* user;
    const CoopModScreen* screen;
};
void RunScreen(void* p) {
    auto* c = static_cast<ScreenCall*>(p);
    c->fn(c->user, c->screen);
}

struct StartCall {
    coop_mod_start_fn fn;
    const CoopModApi* api;
    int result;
};
void RunStart(void* p) {
    auto* c = static_cast<StartCall*>(p);
    c->result = c->fn(c->api);
}

struct OpenCall {  // the library's own start (DllMain, static constructors) runs in it
    const Library* library;
    const std::filesystem::path* file;
    std::string* problem;
    void* handle;
};
void RunOpen(void* p) {
    auto* c = static_cast<OpenCall*>(p);
    c->handle = c->library->open(*c->file, c->problem);
}

struct StopCall {
    coop_mod_stop_fn fn;
};
void RunStop(void* p) {
    static_cast<StopCall*>(p)->fn();
}

// ---- the table's calls ----

void ApiLog(const CoopModApi* self, const char* line) {
    if (Slot* s = Slot::Of(self); s != nullptr && line != nullptr) {
        s->Say(line);
    }
}

const Game* g_game_for_memory = nullptr;  // read/write/main_base/has_hook take no `self`: the running host's game

std::uint64_t ApiMainBase() {
    const Game* g = g_game_for_memory;
    return g != nullptr && g->main_base ? g->main_base() : 0;
}
int ApiRead(std::uint64_t address, void* out, std::size_t size) {
    const Game* g = g_game_for_memory;
    return g != nullptr && g->read && out != nullptr && g->read(address, out, size) ? 1 : 0;
}
int ApiWrite(std::uint64_t address, const void* in, std::size_t size) {
    const Game* g = g_game_for_memory;
    return g != nullptr && g->write && in != nullptr && g->write(address, in, size) ? 1 : 0;
}
int ApiHasHook(std::uint32_t hook) {
    const Game* g = g_game_for_memory;
    return g != nullptr && g->has_hook && g->has_hook(hook) ? 1 : 0;
}

int ApiSetting(const CoopModApi* self, const char* key, char* out, std::size_t cap) {
    Slot* s = Slot::Of(self);
    if (s == nullptr || key == nullptr) {
        return -1;
    }
    for (const CoopMods::SettingRow& row : s->loader->Settings(s->name)) {
        if (row.setting.key == key) {
            if (out != nullptr && cap > 0) {
                const std::size_t n = row.value.size() < cap - 1 ? row.value.size() : cap - 1;
                std::memcpy(out, row.value.data(), n);
                out[n] = 0;
            }
            return static_cast<int>(row.value.size());
        }
    }
    return -1;
}

// Registration: only inside the mod's own coop_mod_start.
Slot* Registering(const CoopModApi* self, const void* fn, const char* what) {
    Slot* s = Slot::Of(self);
    if (s == nullptr || fn == nullptr) {
        return nullptr;
    }
    if (!s->starting) {
        s->Say(std::string("asked for a ") + what + " callback outside coop_mod_start: refused");
        return nullptr;
    }
    return s;
}

int ApiOnFrame(const CoopModApi* self, coop_mod_frame_fn fn, void* user) {
    Slot* s = Registering(self, reinterpret_cast<const void*>(fn), "frame");
    return s != nullptr ? (s->frame.push_back({fn, user}), 1) : 0;
}
int ApiOnOverlay(const CoopModApi* self, coop_mod_overlay_fn fn, void* user) {
    Slot* s = Registering(self, reinterpret_cast<const void*>(fn), "overlay");
    return s != nullptr ? (s->overlay.push_back({fn, user}), 1) : 0;
}
int ApiOnKey(const CoopModApi* self, coop_mod_key_fn fn, void* user) {
    Slot* s = Registering(self, reinterpret_cast<const void*>(fn), "key");
    return s != nullptr ? (s->key.push_back({fn, user}), 1) : 0;
}
int ApiOnSetting(const CoopModApi* self, coop_mod_setting_fn fn, void* user) {
    Slot* s = Registering(self, reinterpret_cast<const void*>(fn), "setting");
    return s != nullptr ? (s->setting.push_back({fn, user}), 1) : 0;
}
int ApiHook(const CoopModApi* self, std::uint32_t hook, coop_mod_hook_fn fn, void* user) {
    Slot* s = Registering(self, reinterpret_cast<const void*>(fn), "hook");
    if (s == nullptr) {
        return 0;
    }
    if (!ApiHasHook(hook)) {
        s->Say("asked for hook " + std::to_string(hook) + ", which this game build does not have");
        return 0;
    }
    s->hook.push_back({hook, {fn, user}});
    return 1;
}

int ApiOnScreen(const CoopModApi* self, coop_mod_screen_fn fn, void* user) {
    Slot* s = Registering(self, reinterpret_cast<const void*>(fn), "screen");
    return s != nullptr ? (s->screen.push_back({fn, user}), 1) : 0;
}

// (API v2) The mod inside its own on_screen call, or nullptr (logged once per mod).
Slot* InScreen(const CoopModApi* self, const char* what) {
    Slot* s = Slot::Of(self);
    if (s == nullptr) {
        return nullptr;
    }
    if (t_slot != s || t_update == nullptr) {
        if (!s->said_outside.exchange(true)) {
            s->Say(std::string("called ") + what + " outside its on_screen call: nothing done (said once)");
        }
        return nullptr;
    }
    return s;
}

const char* KindName(std::uint32_t kind) {
    switch (kind) {
    case COOP_MOD_SCREEN_TITLE: return "the title";
    case COOP_MOD_SCREEN_LOAD_LIST: return "the load list";
    case COOP_MOD_SCREEN_LOAD_QUESTION: return "the load question";
    default: return "a menu screen";
    }
}

int ApiChooseFocused(const CoopModApi* self) {
    Slot* s = InScreen(self, "choose_focused");
    if (s == nullptr || t_update->focused.empty() || !s->game->choose_focused) {
        return 0;
    }
    if (!s->game->choose_focused(t_update->ctx, t_update->screen)) {
        return 0;
    }
    s->Say("chose " + t_update->focused + " on " + KindName(t_update->kind));
    return 1;
}

int ApiReloadSaveList(const CoopModApi* self) {
    Slot* s = InScreen(self, "reload_save_list");
    if (s == nullptr || !s->game->reload_save_list || !s->game->reload_save_list()) {
        return 0;
    }
    s->Say("asked the game to read its save list again");
    return 1;
}

std::string HoldWords(std::uint64_t buttons) {
    if (buttons == COOP_MOD_HOLD_ALL) {
        return "all of the game's input";
    }
    char b[48];
    std::snprintf(b, sizeof b, "the game's buttons %#llx", static_cast<unsigned long long>(buttons));
    return b;
}

int ApiHoldInput(const CoopModApi* self, std::uint64_t buttons) {
    Slot* s = InScreen(self, "hold_input");
    if (s == nullptr) {
        return 0;
    }
    s->hold_screen = t_update->screen;   // (each call ties the hold to the screen it was made on)
    s->hold_kind = t_update->kind;
    s->hold_seen_ms = s->game->now_ms ? s->game->now_ms() : 0;
    if (const std::uint64_t was = s->hold.exchange(buttons); was != buttons) {
        s->Say(buttons != 0 ? "holds " + HoldWords(buttons) : "gave the game's input back");
    }
    return 1;
}

int ApiPlaySound(const CoopModApi* self, const char* name) {
    Slot* s = InScreen(self, "play_sound");
    if (s == nullptr || !s->game->play_sound) {
        return 0;
    }
    if (!CoopModScreens::SoundName(name)) {
        if (!s->said_bad_sound.exchange(true)) s->Say("play_sound takes a sound's name: letters, digits and _, at most 63 (said once)");
        return 0;
    }
    return s->game->play_sound(t_update->ctx, t_update->screen, name) ? 1 : 0;
}

void ApiRestartNeeded(const CoopModApi* self, const char* reason) {
    if (Slot* s = Slot::Of(self); s != nullptr) {
        s->loader->NoteChanged(s->name, reason != nullptr && *reason ? reason : s->id + " changed its files");
    }
}

// ---- (API v4) the data channel ----

// Co-op's own values go under this id; a mod that calls itself so gets no data channel.
constexpr std::string_view kCoopId = "coop";

struct DataCall {
    coop_mod_data_fn fn;
    void* user;
    std::uint8_t player;
    const char* key;
    const void* value;
    std::size_t len;
};
void RunData(void* p) {
    auto* c = static_cast<DataCall*>(p);
    c->fn(c->user, c->player, c->key, c->value, c->len);
}

int DataSet(Slot* s, const char* key, const void* value, std::size_t len) {
    if (s == nullptr || key == nullptr || (value == nullptr && len != 0)) {
        return 0;
    }
    std::string problem;
    if (s->id == kCoopId) {
        problem = "the mod id \"coop\" is co-op's own";
    } else if (len > COOP_MOD_DATA_MAX_BYTES) {
        problem = "longer than 64 bytes";
    } else if (!s->game->data_set) {
        problem = "this runtime has no data channel";
    } else {
        const auto* bytes = static_cast<const std::uint8_t*>(value);
        problem = s->game->data_set(s->id, key, std::vector<std::uint8_t>(bytes, bytes + len));
    }
    if (problem.empty()) {
        return 1;
    }
    bool first = false;
    {
        std::lock_guard lock(s->said_mutex);
        first = s->said.insert(problem).second;
    }
    if (first) {
        s->Say(std::string("data_set(\"") + key + "\") refused: " + problem + " (said once)");
    }
    return 0;
}

std::optional<std::vector<std::uint8_t>> DataGet(Slot* s, std::uint8_t player, const char* key) {
    if (s == nullptr || key == nullptr || s->id == kCoopId || !s->game->data_get) {
        return std::nullopt;
    }
    return s->game->data_get(player, s->id, key);
}

int ApiDataSet(const CoopModApi* self, const char* key, const void* value, std::size_t len) {
    return DataSet(Slot::Of(self), key, value, len);
}

int ApiDataGet(const CoopModApi* self, std::uint8_t player, const char* key, void* out, std::size_t cap) {
    const auto value = DataGet(Slot::Of(self), player, key);
    if (!value) {
        return -1;
    }
    if (out != nullptr && cap > 0 && !value->empty()) {
        std::memcpy(out, value->data(), value->size() < cap ? value->size() : cap);
    }
    return static_cast<int>(value->size());
}

int ApiOnData(const CoopModApi* self, coop_mod_data_fn fn, void* user) {
    Slot* s = Registering(self, reinterpret_cast<const void*>(fn), "data");
    return s != nullptr ? (s->data.push_back({fn, user}), 1) : 0;
}

int ApiPlayers(const CoopModApi* self, CoopModPlayer* out, int cap) {
    Slot* s = Slot::Of(self);
    if (s == nullptr || !s->game->players) {
        return 0;
    }
    const auto players = s->game->players();
    for (int i = 0; out != nullptr && i < cap && i < static_cast<int>(players.size()); ++i) {
        const auto& p = players[static_cast<std::size_t>(i)];
        CoopModPlayer& o = out[i];
        o = CoopModPlayer{};
        o.number = p.number;
        o.self = p.self ? 1 : 0;
        const std::size_t n = p.name.size() < sizeof o.name - 1 ? p.name.size() : sizeof o.name - 1;
        std::memcpy(o.name, p.name.data(), n);
        o.name[n] = 0;
    }
    return static_cast<int>(players.size());
}

int ApiMyNumber(const CoopModApi* self) {
    Slot* s = Slot::Of(self);
    return s != nullptr && s->game->my_number ? s->game->my_number() : 0;
}

int ApiDataSetText(const CoopModApi* self, const char* key, const char* text) {
    if (text == nullptr) {
        return 0;
    }
    return DataSet(Slot::Of(self), key, text, std::strlen(text));
}

// (API v5) A refusal of label_set / label_clear, logged once per reason (as data_set's).
void LabelRefused(Slot* s, const std::string& problem) {
    bool first = false;
    {
        std::lock_guard lock(s->said_mutex);
        first = s->said.insert("label: " + problem).second;
    }
    if (first) {
        s->Say("label_set refused: " + problem + " (said once)");
    }
}

// (API v6) Each label_set / label_set_actor gets a new number: a slot set again is a new label (an actor label's kept
// actor id starts again).
std::atomic<std::uint64_t> g_label_serial{0};

int ApiLabelSet(const CoopModApi* self, std::uint32_t slot, const char* text, std::uint32_t rgb, float x, float y,
                float z) {
    Slot* s = Slot::Of(self);
    if (s == nullptr || !s->on || s->labels_mutex == nullptr) {
        return 0;
    }
    std::string problem;
    if (slot >= COOP_MOD_LABEL_SLOTS) {
        problem = "a slot is 0 to 7";
    } else if (problem = LabelTextProblem(text); problem.empty() &&
               (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))) {
        problem = "the point is not finite";
    }
    if (!problem.empty()) {
        LabelRefused(s, problem);
        return 0;
    }
    Label l;
    l.mod = s->index;
    l.mod_id = s->id;
    l.slot = slot;
    l.text = text;
    l.rgb = rgb & 0xFFFFFFu;
    l.at = {x, y, z};
    l.serial = ++g_label_serial;
    std::lock_guard lock(*s->labels_mutex);
    s->labels[slot] = std::move(l);
    return 1;
}

// (API v6) A label over an actor. Reads nothing: NativeTags checks the actor at its next step (coop_mod_labels.h Follow).
int ApiLabelSetActor(const CoopModApi* self, std::uint32_t slot, const char* text, std::uint32_t rgb,
                     std::uint64_t actor, float height) {
    Slot* s = Slot::Of(self);
    if (s == nullptr || !s->on || s->labels_mutex == nullptr) {
        return 0;
    }
    std::string problem;
    if (slot >= COOP_MOD_LABEL_SLOTS) {
        problem = "a slot is 0 to 7";
    } else if (problem = LabelTextProblem(text); problem.empty()) {
        if (actor == 0) {
            problem = "no actor";
        } else if (!std::isfinite(height)) {
            problem = "the height is not finite";
        }
    }
    if (!problem.empty()) {
        LabelRefused(s, problem);
        return 0;
    }
    Label l;
    l.mod = s->index;
    l.mod_id = s->id;
    l.slot = slot;
    l.text = text;
    l.rgb = rgb & 0xFFFFFFu;
    l.actor = actor;
    l.height = height;
    l.serial = ++g_label_serial;
    std::lock_guard lock(*s->labels_mutex);
    s->labels[slot] = std::move(l);
    return 1;
}

int ApiLabelClear(const CoopModApi* self, std::uint32_t slot) {
    Slot* s = Slot::Of(self);
    if (s == nullptr || s->labels_mutex == nullptr || slot >= COOP_MOD_LABEL_SLOTS) {
        return 0;
    }
    std::lock_guard lock(*s->labels_mutex);
    if (!s->labels[slot]) {
        return 0;
    }
    s->labels[slot].reset();
    s->labels_gone->push_back({s->index, s->id, slot, "cleared"});
    return 1;
}

int ApiDataGetText(const CoopModApi* self, std::uint8_t player, const char* key, char* out, std::size_t cap) {
    const auto value = DataGet(Slot::Of(self), player, key);
    if (!value) {
        if (out != nullptr && cap > 0) out[0] = 0;
        return -1;
    }
    if (out != nullptr && cap > 0) {
        const std::size_t n = value->size() < cap - 1 ? value->size() : cap - 1;
        if (n > 0) std::memcpy(out, value->data(), n);
        out[n] = 0;
    }
    return static_cast<int>(value->size());
}

}  // namespace

// ---- the system's libraries ----

std::string LabelTextProblem(const char* text) {
    if (text == nullptr) {
        return "no text";
    }
    std::size_t n = 0;
    bool kept = false;
    for (; text[n] != '\0' && n <= COOP_MOD_LABEL_MAX_BYTES; ++n) {
        const auto b = static_cast<unsigned char>(text[n]);
        kept = kept || (b >= 0x20 && b != 0x7F);
    }
    if (n > COOP_MOD_LABEL_MAX_BYTES) {
        return "longer than 48 bytes";
    }
    return kept ? std::string() : std::string("the text is empty");
}

Library SystemLibrary() {
    Library lib;
#ifdef _WIN32
    lib.open = [](const std::filesystem::path& file, std::string* problem) -> void* {
        // The mod's folder is searched for the libraries it needs itself.
        HMODULE h = LoadLibraryExW(file.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (h == nullptr && problem != nullptr) {
            *problem = "Windows could not load it (error " + std::to_string(GetLastError()) +
                       "; 126 or 193: a library it needs is missing, or it is not a 64-bit Windows library)";
        }
        return h;
    };
    lib.symbol = [](void* handle, const char* name) -> void* {
        return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(handle), name));
    };
#else
    lib.open = [](const std::filesystem::path& file, std::string* problem) -> void* {
        void* h = dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (h == nullptr && problem != nullptr) {
            const char* e = dlerror();
            *problem = std::string("could not load it: ") + (e != nullptr ? e : "unknown error");
        }
        return h;
    };
    lib.symbol = [](void* handle, const char* name) -> void* { return dlsym(handle, name); };
#endif
    return lib;
}

// ---- the host ----

Host::Host(CoopMods::Loader& loader, Library library, Game game)
    : loader_(loader), library_(std::move(library)), game_(std::move(game)) {}

Host::~Host() {
    Stop();
    if (g_game_for_memory == &game_) {
        g_game_for_memory = nullptr;
    }
}

void Host::Start() {
    if (started_.exchange(true)) {
        return;
    }
    g_game_for_memory = &game_;
    loader_.OnSetting([this](const std::string& id, const std::string& key, const std::string& value) {
        if (stopped_) {
            return;
        }
        for (auto& s : slots_) {
            if (s->id != id || !s->on) {
                continue;
            }
            for (const auto& cb : s->setting) {
                SettingCall c{cb.fn, cb.user, key.c_str(), value.c_str()};
                if (!Guarded(RunSetting, &c)) {
                    s->Crashed("setting callback");
                    break;
                }
            }
        }
    });
    bool open_crashed = false;
    for (const CoopMods::Mod& m : loader_.CodeToLoad()) {
        if (open_crashed) {
            // The system's loader may still be locked after a crash in a library's own start: no more libraries.
            const std::string problem = "not loaded: another mod crashed while its code was loaded; start the game again";
            if (game_.log) {
                game_.log("mod " + m.manifest.id + ": " + problem);
            }
            loader_.NoteCode(m.name, problem);
            continue;
        }
        auto s = std::make_unique<Slot>();
        s->loader = &loader_;
        s->game = &game_;
        s->name = m.name;
        s->id = m.manifest.id;
        s->file_select = m.manifest.file_select;
        s->folder = CoopMods::ToUtf8(m.folder);
        s->index = slots_.size();
        s->labels_mutex = &labels_mutex_;
        s->labels_gone = &labels_gone_;
        // From before its library opens to the end of its start: a crash the guard cannot catch (a stack overflow,
        // a fast fail, its own thread) or a hang leaves coop-mods.starting behind, and the next start skips it.
        loader_.CodeStarting(m.name);
        if (Begin(*s, m)) {
            loader_.CodeStarted();
        } else {
            open_crashed = true;  // coop-mods.starting stays: the next start switches this mod off
        }
        slots_.push_back(std::move(s));  // a library that opened stays: its code may have started a thread
    }
}

bool Host::Begin(Slot& s, const CoopMods::Mod& m) {
    std::string problem;
    if (library_.open) {
        OpenCall open{&library_, &m.code, &problem, nullptr};
        if (!Guarded(RunOpen, &open)) {
            problem = "crashed while its code was loaded: no other code mod is loaded until the game starts again";
            s.Say(problem);
            loader_.NoteCode(m.name, problem);
            return false;
        }
        s.handle = open.handle;
    }
    const auto start = s.handle == nullptr
                           ? nullptr
                           : reinterpret_cast<coop_mod_start_fn>(library_.symbol(s.handle, COOP_MOD_START_EXPORT));
    if (s.handle == nullptr || start == nullptr) {
        if (s.handle == nullptr && problem.empty()) {
            problem = "its code could not be loaded";
        } else if (s.handle != nullptr) {
            problem = "its code has no " COOP_MOD_START_EXPORT;
        }
        s.Say(problem);
        loader_.NoteCode(m.name, problem);
        return true;
    }
    s.stop = reinterpret_cast<coop_mod_stop_fn>(library_.symbol(s.handle, COOP_MOD_STOP_EXPORT));
    CoopModApi& api = s.table.api;
    s.table.slot = &s;
    api.size = sizeof(CoopModApi);
    api.version = COOP_MOD_API_VERSION;
    api.mod_id = s.id.c_str();
    api.mod_folder = s.folder.c_str();
    api.runtime = game_.runtime.c_str();
    api.log = ApiLog;
    api.main_base = ApiMainBase;
    api.read = ApiRead;
    api.write = ApiWrite;
    api.setting = ApiSetting;
    api.on_frame = ApiOnFrame;
    api.on_overlay = ApiOnOverlay;
    api.on_key = ApiOnKey;
    api.on_setting = ApiOnSetting;
    api.hook = ApiHook;
    api.has_hook = ApiHasHook;
    api.restart_needed = ApiRestartNeeded;
    api.on_screen = ApiOnScreen;
    api.choose_focused = ApiChooseFocused;
    api.reload_save_list = ApiReloadSaveList;
    api.hold_input = ApiHoldInput;
    api.play_sound = ApiPlaySound;
    api.data_set = ApiDataSet;
    api.data_get = ApiDataGet;
    api.on_data = ApiOnData;
    api.players = ApiPlayers;
    api.my_number = ApiMyNumber;
    api.data_set_text = ApiDataSetText;
    api.data_get_text = ApiDataGetText;
    api.label_set = ApiLabelSet;
    api.label_clear = ApiLabelClear;
    api.label_set_actor = ApiLabelSetActor;

    s.starting = true;
    s.on = true;
    StartCall c{start, &api, 0};
    const bool ran = Guarded(RunStart, &c);
    s.starting = false;
    if (!ran || c.result != 1) {
        problem = ran ? "its " COOP_MOD_START_EXPORT " said no (its own line above says why)"
                      : "crashed in its " COOP_MOD_START_EXPORT;
        s.on = false;
        s.frame.clear();
        s.overlay.clear();
        s.key.clear();
        s.setting.clear();
        s.hook.clear();
        s.screen.clear();
        s.data.clear();
        s.stop = nullptr;
        s.Say(problem);
        loader_.NoteCode(m.name, problem);
        return true;
    }
    s.Say("started (" +
          std::to_string(s.frame.size() + s.overlay.size() + s.key.size() + s.setting.size() + s.hook.size() +
                         s.screen.size() + s.data.size()) +
          " callbacks)");
    loader_.NoteCode(m.name, "");
    return true;
}

void Host::Stop() {
    if (!started_ || stopped_.exchange(true)) {
        return;
    }
    {   // (API v5) no label outlives its mod
        std::lock_guard lock(labels_mutex_);
        for (auto& s : slots_) {
            for (auto& l : s->labels) l.reset();
        }
        labels_gone_.clear();
    }
    for (auto it = slots_.rbegin(); it != slots_.rend(); ++it) {
        Slot& s = **it;
        if (s.on.exchange(false) && s.stop != nullptr) {
            StopCall c{s.stop};
            if (!Guarded(RunStop, &c)) {
                s.Say("crashed in its " COOP_MOD_STOP_EXPORT);
            }
        }
    }
}

void Host::Frame() {
    if (!started_ || stopped_) {
        return;
    }
    // (API v4) The others' changed values, each to the mod of its id.
    if (game_.take_data) {
        for (const Game::DataChange& change : game_.take_data()) {
            for (auto& s : slots_) {
                if (s->id != change.mod_id) {
                    continue;
                }
                for (const auto& cb : s->data) {
                    if (!s->on) {
                        break;
                    }
                    DataCall c{cb.fn, cb.user, change.player, change.key.c_str(),
                               change.value.empty() ? nullptr : change.value.data(), change.value.size()};
                    if (!Guarded(RunData, &c)) {
                        s->Crashed("data callback");
                    }
                }
            }
        }
    }
    for (auto& s : slots_) {
        for (const auto& cb : s->frame) {
            if (!s->on) {
                break;
            }
            FrameCall c{cb.fn, cb.user};
            if (!Guarded(RunFrame, &c)) {
                s->Crashed("frame callback");
            }
        }
    }
}

bool Host::WantsOverlay() const {
    if (!started_ || stopped_) {
        return false;
    }
    for (const auto& s : slots_) {
        if (s->on && !s->overlay.empty()) {
            return true;
        }
    }
    return false;
}

void Host::Overlay(const CoopModDraw& draw) {
    if (!started_ || stopped_) {
        return;
    }
    for (auto& s : slots_) {
        for (const auto& cb : s->overlay) {
            if (!s->on) {
                break;
            }
            OverlayCall c{cb.fn, cb.user, &draw};
            if (!Guarded(RunOverlay, &c)) {
                s->Crashed("overlay callback");
            }
        }
    }
}

bool Host::Key(std::uint32_t vk, bool down, bool repeat) {
    if (!started_ || stopped_) {
        return false;
    }
    for (auto& s : slots_) {
        for (const auto& cb : s->key) {
            if (!s->on) {
                break;
            }
            KeyCall c{cb.fn, cb.user, vk, down ? 1 : 0, repeat ? 1 : 0, 0};
            if (!Guarded(RunKey, &c)) {
                s->Crashed("key callback");
            } else if (c.taken == 1) {
                return true;
            }
        }
    }
    return false;
}

int Host::Hook(std::uint32_t hook, int phase, std::uint64_t* x) {
    if (!started_ || stopped_ || x == nullptr) {
        return 0;
    }
    int done = 0;
    for (auto& s : slots_) {
        for (const auto& [id, cb] : s->hook) {
            if (!s->on) {
                break;
            }
            if (id != hook) {
                continue;
            }
            HookCall c{cb.fn, cb.user, hook, phase, x, 0};
            if (!Guarded(RunHook, &c)) {
                s->Crashed("hook");
            } else if (phase == 0 && c.result == 1) {
                done = 1;  // the later mods still see phase 0: they may watch the call
            }
        }
    }
    return done;
}

bool Host::Hooks(std::uint32_t hook) const {
    for (const auto& s : slots_) {
        if (!s->on) {
            continue;
        }
        for (const auto& [id, cb] : s->hook) {
            if (id == hook) {
                return true;
            }
        }
    }
    return false;
}

bool Host::WantsScreens() const {
    if (!started_ || stopped_) {
        return false;
    }
    for (const auto& s : slots_) {
        if (s->on && !s->screen.empty()) {
            return true;
        }
    }
    return false;
}

bool Host::FileSelectRuns() const {
    if (!started_ || stopped_) {
        return false;
    }
    for (const auto& s : slots_) {
        if (s->on && s->file_select && !s->screen.empty()) {
            return true;
        }
    }
    return false;
}

void Host::Screen(const ScreenUpdate& update) {
    if (!started_ || stopped_) {
        return;
    }
    if (t_update != nullptr) {
        // (a screen update run on this thread from inside a mod's own call, e.g. the game's Button::Decide under
        // choose_focused: the mods are already in one, and try_to_lock by the mutex's owner is undefined)
        return;
    }
    // The holds set on this screen: it is still up (also when another thread's screen is with the mods now), unless
    // the object now updates as another kind of screen: then the hold ends here, before the mods are called.
    const std::uint64_t now = game_.now_ms ? game_.now_ms() : 0;
    for (auto& s : slots_) {
        if (s->hold.load() == 0 || s->hold_screen.load() != update.screen) {
            continue;
        }
        if (s->hold_kind.load() != update.kind) {
            if (s->hold.exchange(0) != 0) {
                s->Say("its hold on the game's input ended (the screen it was set on changed)");
            }
            continue;
        }
        s->hold_seen_ms = now;
    }
    std::unique_lock lock(screen_mutex_, std::try_to_lock);
    if (!lock.owns_lock()) {
        return;  // (another thread's screen is with the mods)
    }
    CoopModScreen view{};
    view.size = sizeof view;
    view.kind = update.kind;
    view.focused = update.focused.c_str();
    view.save_list_ready = update.save_list_ready ? 1 : 0;
    view.buttons = update.buttons;
    view.focused_ready = update.focused_ready ? 1 : 0;
    t_update = &update;
    for (auto& s : slots_) {
        t_slot = s.get();
        for (const auto& cb : s->screen) {
            if (!s->on) {
                break;
            }
            ScreenCall c{cb.fn, cb.user, &view};
            if (!Guarded(RunScreen, &c)) {
                s->Crashed("screen callback");
            }
        }
    }
    t_slot = nullptr;
    t_update = nullptr;
}

std::uint64_t Host::HeldButtons() {
    if (!started_) {
        return 0;
    }
    const std::uint64_t now = game_.now_ms ? game_.now_ms() : 0;
    std::uint64_t held = 0;
    for (auto& s : slots_) {
        const std::uint64_t mine = s->hold.load();
        if (mine == 0) {
            continue;
        }
        // (the screen it was set on has not updated for kHoldLapseMs: closed, or behind our page; no clock: no hold)
        // (seen after our clock read, by another thread: not lapsed)
        const std::uint64_t seen = s->hold_seen_ms.load();
        const bool lapsed = !game_.now_ms || (now > seen && now - seen >= kHoldLapseMs);
        if (stopped_ || !s->on || lapsed) {
            if (s->hold.exchange(0) != 0) {
                s->Say(!s->on || stopped_ ? "its hold on the game's input ended (the mod is off)"
                                          : "its hold on the game's input ended (the screen it was set on is gone)");
            }
            continue;
        }
        held |= mine;
    }
    return held;
}

LabelSnapshot Host::Labels() {
    LabelSnapshot out;
    if (!started_) {
        return out;
    }
    std::lock_guard lock(labels_mutex_);
    for (auto& s : slots_) {
        const bool on = s->on && !stopped_;
        for (auto& l : s->labels) {
            if (!l) {
                continue;
            }
            if (on) {
                out.labels.push_back(*l);
            } else {   // (a crash switched it off: its labels go at once, and the log says so)
                labels_gone_.push_back({s->index, s->id, l->slot, "mod off"});
                l.reset();
            }
        }
    }
    out.gone = std::move(labels_gone_);
    labels_gone_.clear();
    return out;
}

void Host::DropLabels(const std::string& why) {
    std::lock_guard lock(labels_mutex_);
    for (auto& s : slots_) {
        for (auto& l : s->labels) {
            if (l) {
                labels_gone_.push_back({s->index, s->id, l->slot, why});
                l.reset();
            }
        }
    }
}

void Host::DropLabel(std::size_t mod, std::uint32_t slot, const std::string& why, std::uint64_t serial) {
    std::lock_guard lock(labels_mutex_);
    if (mod >= slots_.size() || slot >= COOP_MOD_LABEL_SLOTS || !slots_[mod]->labels[slot] ||
        (serial != 0 && slots_[mod]->labels[slot]->serial != serial)) {
        return;
    }
    slots_[mod]->labels[slot].reset();
    labels_gone_.push_back({mod, slots_[mod]->id, slot, why});
}

std::vector<std::string> Host::Running() const {
    std::vector<std::string> out;
    for (const auto& s : slots_) {
        if (s->on) {
            out.push_back(s->id);
        }
    }
    return out;
}

}  // namespace CoopModPlugins
