// Copy context (reports/design-copy-context-0142.md, phase 1: log only; hos_coop_copy_ctx.h, Hookshot patch 0089).
// While another player's actor (a remote copy, a local co-op seat's Link, an actor named Coop...) is updated by the
// game, Hookshot opens a note for the guest context (Ctx) that runs the update: "this actor, these kind bits". A save
// setter called while a note is open on its context is that actor's write: logged once per (setter kind, hash, caller,
// kind) and counted. The per-site guards of patches 0078 / 0080 / 0085 count their "other" hits against the note
// (N8: in context with the same kind, or outside): phase 3 removes a site only on that table.
//
// Notes are kept per guest context, not per host thread (a guest fiber may resume on another host thread); a nest is
// told apart by the guest SP of the wrapped call (the same at its return). A note whose update never returned (a
// longjmp out of it) is closed at the next enter / leave on the same context below it on the stack (SP), or marked
// stale by the frame step after kStaleFrames frames and dropped by its context's next touch (never read meanwhile).
//
// Threads: Enter / Leave / Write / Site run on the game's threads and fibers, each touching only its own context's
// slot (the slot's word and depth are atomic for the frame step's look); counters are relaxed atomics; nothing locks.
// LICHII_COOP_COPY_CTX=0 turns it off (Hookshot then calls nothing; the per-site guards keep their answers).
//
// Phase 2 (refuse; default on since design-native-copies-default-0144 P2, LICHII_COOP_COPY_CTX_REFUSE=0 off): a write made in a
// note is refused by giving the setter hash 0 (each wrapped setter's own "nothing" path: `cbz w3` / `cbz w2` /
// `cbz w1`): a listed copy's every write (minus kCopyAllow), a seat's writes of the PlayerStatus members the per-site
// guards refuse today (kSeatRefused); a seat's other writes pass (it plays at this PC on the shared save) and so does
// an actor that is only named Coop... (our own form, a shot: never refused by name alone).
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop_copy_feel.h"
#include "hos_coop_copy_ctx.h"

namespace CoopCopyCtx {

inline constexpr std::uint32_t kCopy = 1;   // = HOS_COOP_KIND_COPY
inline constexpr std::uint32_t kSeat = 2;   // = HOS_COOP_KIND_SEAT
inline constexpr std::uint32_t kNamed = 4;  // = HOS_COOP_KIND_NAMED
inline constexpr std::uint32_t kWrapSetW3 = 50, kWrapSetW2 = 51, kWrapSetW1 = 52;  // = HOS_COOP_WRAP_SAVE_SET_*
inline constexpr std::size_t kContexts = 64;     // guest contexts with a note at once (more: counted, not noted)
inline constexpr std::size_t kDepth = 8;         // nested notes on one context (more: counted, not noted)
inline constexpr std::size_t kKeys = 1024;       // distinct (setter kind, hash, caller, kind) logged (more: counted)
inline constexpr std::uint32_t kStaleFrames = 120;
inline constexpr std::size_t kSites = 15;        // = HOS_COOP_SITE_COUNT (ids 1..14)
inline constexpr std::uint64_t kLineEveryMs = 60000;

// Which counter a kind goes to: a listed copy first, then a seat, then a name only (our own form, a shot: phase 2
// must not refuse those by name alone).
enum Kind : std::uint8_t { copy = 0, seat = 1, named = 2 };
inline constexpr std::size_t kKinds = 3;
Kind KindOf(std::uint32_t bits);
std::string_view KindName(Kind k);
// "copy", "seat", "named", "copy+named", ... (the bits as the log says them)
std::string BitsName(std::uint32_t bits);
// The hash register a setter wrap id names (w3 / w2 / w1); 0 for an unknown id.
std::uint32_t HashOf(std::uint32_t id, const std::uint64_t* x);
std::string_view SetterName(std::uint32_t id);
// The per-site guard's name for a site id ("0078 CurrentPos", "0085 S3", ...); "?" when unknown.
std::string SiteName(std::uint32_t site);
// The register index of a setter wrap id's hash (3 / 2 / 1); 0 for an unknown id (never written).
std::uint32_t RegOf(std::uint32_t id);

// Phase 2's lists. kSeatRefused: the PlayerStatus members patches 0078 / 0080 / 0085 refuse a seat today (CurrentPos,
// CurrentDir, NayruTime, 0x56390f26, 0xf1b4a5cc, 0x53ce72f8, 0x239a10a3). kCopyAllow: the keys a copy keeps (N5:
// empty until a play's "refused" line names a key a copy needs; each one added with its design Changes line).
inline constexpr std::array<std::uint32_t, 7> kSeatRefused{0xbf031fb5u, 0xadf50650u, 0xd59b0d24u, 0x56390f26u,
                                                           0xf1b4a5ccu, 0x53ce72f8u, 0x239a10a3u};
inline constexpr std::array<std::uint32_t, 0> kCopyAllow{};
// Whether a write of member / flag `hash` in a note of kind bits `kind` is refused (hash 0: nothing to refuse).
bool Refuses(std::uint32_t kind, std::uint32_t hash);

struct Note {
    std::uint32_t kind = 0;
    std::uint64_t actor = 0;
};

// A save write in a note, the first time its key is seen: what the log line names.
struct NewKey {
    std::uint32_t id = 0;       // the setter's wrap id
    std::uint32_t hash = 0;     // the member / flag hash
    std::uint64_t caller = 0;   // the return address (x30) at the setter's entry
    std::uint32_t kind = 0;     // the note's kind bits
    std::uint64_t actor = 0;    // the note's actor
    bool refused = false;       // phase 2: the setter was given hash 0
};

class Table {
public:
    Table();
    void SetOn(bool on) { Word(words_.on).store(on ? 1u : 0u, std::memory_order_relaxed); }
    bool On() { return Word(words_.on).load(std::memory_order_relaxed) != 0; }
    // Phase 2's switch (LICHII_COOP_COPY_CTX_REFUSE, on unless 0): off = log only, as phase 1.
    void SetRefuse(bool on) { refuse_.store(on, std::memory_order_relaxed); }
    bool Refusing() const { return refuse_.load(std::memory_order_relaxed); }

    // The update of `actor` (kind bits != 0) starts on context `ctx` at guest SP `sp`.
    void Enter(std::uint32_t kind, std::uint64_t actor, const void* ctx, std::uint64_t sp);
    // An update returns on `ctx` at `sp`: the note opened at `sp` closes (notes deeper than `sp` are leaks).
    void Leave(const void* ctx, std::uint64_t sp);
    // The innermost open note of `ctx`, if any.
    std::optional<Note> Now(const void* ctx);
    // A save setter (wrap id, registers) on `ctx`: counted when in a note; a key not seen before comes back once.
    // Refusing (phase 2) and Refuses(note kind, hash): the hash register is set to 0 in `x` (the setter writes nothing).
    std::optional<NewKey> Write(std::uint32_t id, std::uint64_t* x, const void* ctx);
    // A feel request (wrap id of hos_coop_copy_feel.h, registers) on `ctx` (design-copy-feel-guards-0142 phase 1):
    // counted when in a note; a caller not seen before (for this request and kind) comes back once. Phase 2: Refusing()
    // and a COPY's note (its row's refuse on): x0 (x1) get the function's "nothing" answer and *skip is set (the filter
    // then skips the game's function).
    std::optional<CoopCopyFeel::NewCaller> Feel(std::uint32_t id, std::uint64_t* x, const void* ctx,
                                                bool* skip = nullptr);
    // A per-site guard said "another player's" (kind bits) for `actor` on `ctx` (N8).
    void Site(std::uint32_t site, std::uint32_t kind, std::uint64_t actor, const void* ctx);
    // Once a frame (the calc thread): marks notes untouched for kStaleFrames frames stale; the per-60 s lines when
    // `now_ms` reached the next one and anything happened (none otherwise; the feel line when its totals changed).
    std::vector<std::string> OnFrame(std::uint64_t now_ms);

    std::uint32_t Open() { return Word(words_.open).load(std::memory_order_relaxed); }
    // The words Hookshot reads and adds to (hos_coop_copy_ctx.h: on, open, updates; plain words, written here only
    // through std::atomic_ref). The export fills the function pointers once.
    HosCoopCopyCtx& Words() { return words_; }
    static std::atomic_ref<std::uint32_t> Word(std::uint32_t& w) { return std::atomic_ref<std::uint32_t>(w); }

    struct Counts {
        std::array<std::uint64_t, kKinds> notes{}, writes{}, refused{};
        std::uint64_t keys = 0, keys_full = 0, leaks = 0, stale = 0, full = 0, deep = 0, updates = 0;
        // [site][kind][0 = in a note with that kind and actor, 1 = outside]
        std::array<std::array<std::array<std::uint64_t, 2>, kKinds>, kSites> sites{};
    };
    // Totals since the start (the per-60 s lines say the last 60 s' share; the site table says totals).
    Counts Totals();
    CoopCopyFeel::Totals FeelTotals() const { return feel_.Now(); }

private:
    struct Entry {
        std::uint64_t sp = 0;
        std::uint64_t actor = 0;
        std::uint32_t kind = 0;
    };
    struct Slot {
        std::atomic<const void*> ctx{nullptr};
        std::atomic<std::uint32_t> depth{0};
        std::atomic<std::uint32_t> touched{0};   // the frame of the last enter / leave / write
        std::atomic<std::uint32_t> stale{0};     // set by the frame step: dropped at the context's next touch
        std::array<Entry, kDepth> e{};
    };
    Slot* Find(const void* ctx);
    // The innermost open note of `ctx` for a call made in it (touches the slot; frees a slot whose stale notes the
    // touch dropped, as Leave does, or "open" never falls).
    std::optional<Entry> Inner(const void* ctx);
    Slot* Claim(const void* ctx);
    void Touch(Slot& s);       // drops a stale slot's notes (counted)
    void Release(Slot& s);     // depth 0: the slot is free again
    static std::size_t Start(const void* ctx);

    HosCoopCopyCtx words_{};
    std::atomic<std::uint32_t> frame_{0};
    std::uint32_t updates_last_ = 0;   // the updates word at the last line (OnFrame's thread only)
    std::array<Slot, kContexts> slots_{};
    std::array<std::atomic<std::uint64_t>, kKeys> keys_{};
    std::array<std::atomic<std::uint64_t>, kKinds> notes_{}, writes_{}, refused_{};
    std::atomic<bool> refuse_{false};
    std::atomic<std::uint64_t> keys_n_{0}, keys_full_{0}, leaks_{0}, stale_n_{0}, full_{0}, deep_{0}, updates_n_{0};
    std::array<std::array<std::array<std::atomic<std::uint64_t>, 2>, kKinds>, kSites> sites_{};
    Counts last_{};             // totals at the last line (OnFrame's thread only)
    CoopCopyFeel::Counters feel_;
    CoopCopyFeel::Totals feel_last_{};   // feel totals at the last feel line (OnFrame's thread only)
    std::uint64_t next_line_ms_ = 0;
};

// The module's one table (the export's).
Table& TheTable();
// The kill switch's text: on unless "0".
bool Switch(const char* env);

}  // namespace CoopCopyCtx
