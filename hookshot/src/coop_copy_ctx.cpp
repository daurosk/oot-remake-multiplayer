// Copy context (reports/design-copy-context-0142.md phase 1; coop_copy_ctx.h).
#include "coop_copy_ctx.h"

#include <cstdio>
#include <cstdlib>

namespace CoopCopyCtx {

static_assert(CoopCopyFeel::kKinds == kKinds);

Kind KindOf(std::uint32_t bits) {
    if (bits & kCopy) return Kind::copy;
    if (bits & kSeat) return Kind::seat;
    return Kind::named;
}

std::string_view KindName(Kind k) {
    switch (k) {
    case Kind::copy: return "copy";
    case Kind::seat: return "seat";
    default: return "named";
    }
}

std::string BitsName(std::uint32_t bits) {
    std::string s;
    const auto add = [&](std::uint32_t bit, const char* name) {
        if (!(bits & bit)) return;
        if (!s.empty()) s += '+';
        s += name;
    };
    add(kCopy, "copy");
    add(kSeat, "seat");
    add(kNamed, "named");
    return s.empty() ? std::string("none") : s;
}

std::uint32_t HashOf(std::uint32_t id, const std::uint64_t* x) {
    switch (id) {
    case kWrapSetW3: return static_cast<std::uint32_t>(x[3]);
    case kWrapSetW2: return static_cast<std::uint32_t>(x[2]);
    case kWrapSetW1: return static_cast<std::uint32_t>(x[1]);
    default: return 0;
    }
}

std::uint32_t RegOf(std::uint32_t id) {
    switch (id) {
    case kWrapSetW3: return 3;
    case kWrapSetW2: return 2;
    case kWrapSetW1: return 1;
    default: return 0;
    }
}

bool Refuses(std::uint32_t kind, std::uint32_t hash) {
    if (hash == 0) return false;
    if (kind & kCopy) {
        for (std::uint32_t a : kCopyAllow)
            if (a == hash) return false;
        return true;
    }
    if (kind & kSeat) {
        for (std::uint32_t s : kSeatRefused)
            if (s == hash) return true;
    }
    return false;   // named only: our own form, a shot
}

std::string_view SetterName(std::uint32_t id) {
    switch (id) {
    case kWrapSetW3: return "set(w3)";
    case kWrapSetW2: return "set(w2)";
    case kWrapSetW1: return "set(w1)";
    default: return "set(?)";
    }
}

std::string SiteName(std::uint32_t site) {
    switch (site) {
    case 1: return "0078 CurrentPos";
    case 2: return "0080 CurrentDir";
    case 3: return "0080 SavedPlace";
    default: break;
    }
    if (site >= 4 && site < kSites) return "0085 S" + std::to_string(site - 3);
    return "?";
}

Table::Table() {
    words_.on = 1;
}

std::size_t Table::Start(const void* ctx) {
    const auto p = reinterpret_cast<std::uintptr_t>(ctx);
    return static_cast<std::size_t>((p >> 4) ^ (p >> 12)) % kContexts;
}

Table::Slot* Table::Find(const void* ctx) {
    if (ctx == nullptr) return nullptr;
    const std::size_t start = Start(ctx);
    for (std::size_t i = 0; i < kContexts; ++i) {
        Slot& s = slots_[(start + i) % kContexts];
        if (s.ctx.load(std::memory_order_acquire) == ctx) return &s;
    }
    return nullptr;
}

Table::Slot* Table::Claim(const void* ctx) {
    const std::size_t start = Start(ctx);
    for (std::size_t i = 0; i < kContexts; ++i) {
        Slot& s = slots_[(start + i) % kContexts];
        const void* expected = nullptr;
        if (s.ctx.compare_exchange_strong(expected, ctx, std::memory_order_acq_rel)) {
            s.depth.store(0, std::memory_order_relaxed);
            s.stale.store(0, std::memory_order_relaxed);
            Word(words_.open).fetch_add(1, std::memory_order_relaxed);
            return &s;
        }
    }
    full_.fetch_add(1, std::memory_order_relaxed);
    return nullptr;
}

void Table::Release(Slot& s) {
    s.depth.store(0, std::memory_order_relaxed);
    s.stale.store(0, std::memory_order_relaxed);
    s.ctx.store(nullptr, std::memory_order_release);
    Word(words_.open).fetch_sub(1, std::memory_order_relaxed);
}

void Table::Touch(Slot& s) {
    s.touched.store(frame_.load(std::memory_order_relaxed), std::memory_order_relaxed);
    if (s.stale.exchange(0, std::memory_order_relaxed) != 0) {
        leaks_.fetch_add(s.depth.load(std::memory_order_relaxed), std::memory_order_relaxed);
        s.depth.store(0, std::memory_order_relaxed);
    }
}

void Table::Enter(std::uint32_t kind, std::uint64_t actor, const void* ctx, std::uint64_t sp) {
    if (kind == 0 || ctx == nullptr || !On()) return;
    Slot* s = Find(ctx);
    if (s == nullptr) s = Claim(ctx);
    if (s == nullptr) return;
    Touch(*s);
    std::uint32_t d = s->depth.load(std::memory_order_relaxed);
    // A note at this SP or below it is a frame that is gone (its update never returned here): a leak, closed.
    while (d > 0 && s->e[d - 1].sp <= sp) {
        --d;
        leaks_.fetch_add(1, std::memory_order_relaxed);
    }
    if (d >= kDepth) {
        deep_.fetch_add(1, std::memory_order_relaxed);
    } else {
        s->e[d] = Entry{sp, actor, kind};
        ++d;
        notes_[KindOf(kind)].fetch_add(1, std::memory_order_relaxed);
    }
    s->depth.store(d, std::memory_order_relaxed);
    if (d == 0) Release(*s);
}

void Table::Leave(const void* ctx, std::uint64_t sp) {
    Slot* s = Find(ctx);
    if (s == nullptr) return;
    Touch(*s);
    std::uint32_t d = s->depth.load(std::memory_order_relaxed);
    while (d > 0 && s->e[d - 1].sp < sp) {   // deeper notes whose update never returned
        --d;
        leaks_.fetch_add(1, std::memory_order_relaxed);
    }
    if (d > 0 && s->e[d - 1].sp == sp) --d;   // (another SP: an update that opened no note, or a nest too deep)
    s->depth.store(d, std::memory_order_relaxed);
    if (d == 0) Release(*s);
}

std::optional<Note> Table::Now(const void* ctx) {
    Slot* s = Find(ctx);
    if (s == nullptr || s->stale.load(std::memory_order_relaxed) != 0) return std::nullopt;
    const std::uint32_t d = s->depth.load(std::memory_order_relaxed);
    if (d == 0) return std::nullopt;
    return Note{s->e[d - 1].kind, s->e[d - 1].actor};
}

std::optional<Table::Entry> Table::Inner(const void* ctx) {
    Slot* s = Find(ctx);
    if (s == nullptr) return std::nullopt;
    Touch(*s);
    const std::uint32_t d = s->depth.load(std::memory_order_relaxed);
    if (d == 0) {   // (a stale slot whose notes Touch just dropped: free it, as Leave does, or "open" never falls)
        Release(*s);
        return std::nullopt;
    }
    return s->e[d - 1];
}

std::optional<NewKey> Table::Write(std::uint32_t id, std::uint64_t* x, const void* ctx) {
    if (x == nullptr) return std::nullopt;
    const auto in = Inner(ctx);
    if (!in) return std::nullopt;
    const Entry& e = *in;
    const Kind k = KindOf(e.kind);
    writes_[k].fetch_add(1, std::memory_order_relaxed);
    NewKey nk{id, HashOf(id, x), x[30], e.kind, e.actor};
    // Phase 2: the setter's own "nothing" path (hash 0); the key is still noted with its real hash.
    if (Refusing() && RegOf(id) != 0 && Refuses(e.kind, nk.hash)) {
        x[RegOf(id)] = 0;
        nk.refused = true;
        refused_[k].fetch_add(1, std::memory_order_relaxed);
    }
    // The key: setter kind, hash, caller, kind (never 0: a 0 word is a free one).
    std::uint64_t key = (static_cast<std::uint64_t>(nk.hash) << 32) ^ (nk.caller * 0x9e3779b97f4a7c15ull) ^
                        (static_cast<std::uint64_t>(id) << 8) ^ static_cast<std::uint64_t>(k);
    key ^= key >> 29;
    if (key == 0) key = 1;
    const std::size_t start = static_cast<std::size_t>(key % kKeys);
    for (std::size_t i = 0; i < kKeys; ++i) {
        auto& w = keys_[(start + i) % kKeys];
        std::uint64_t have = w.load(std::memory_order_relaxed);
        if (have == key) return std::nullopt;
        if (have == 0) {
            if (w.compare_exchange_strong(have, key, std::memory_order_relaxed)) {
                keys_n_.fetch_add(1, std::memory_order_relaxed);
                return nk;
            }
            if (have == key) return std::nullopt;
        }
    }
    keys_full_.fetch_add(1, std::memory_order_relaxed);
    return std::nullopt;
}

std::optional<CoopCopyFeel::NewCaller> Table::Feel(std::uint32_t id, std::uint64_t* x, const void* ctx, bool* skip) {
    if (skip != nullptr) *skip = false;
    const auto row = CoopCopyFeel::RowOf(id);
    if (x == nullptr || !row) return std::nullopt;
    const auto in = Inner(ctx);
    if (!in) return std::nullopt;
    auto said = feel_.Count(*row, KindOf(in->kind), in->kind, in->actor, x[30]);
    // Phase 2: a copy's request only (a seat plays at this PC: its pad and camera are its own; a name alone is ours).
    const CoopCopyFeel::Row& r = CoopCopyFeel::kRows[*row];
    if (Refusing() && r.refuse && (in->kind & kCopy) != 0) {
        if (!r.keep_x0) {
            x[0] = r.x0;
            if (r.two_regs) x[1] = 0;
        }
        feel_.Refuse(*row);
        if (skip != nullptr) *skip = true;
        if (said) said->refused = true;
    }
    return said;
}

void Table::Site(std::uint32_t site, std::uint32_t kind, std::uint64_t actor, const void* ctx) {
    if (site == 0 || site >= kSites || kind == 0) return;
    const auto note = Now(ctx);
    const bool in = note && (note->kind & kind) != 0 && note->actor == actor;
    sites_[site][KindOf(kind)][in ? 0 : 1].fetch_add(1, std::memory_order_relaxed);
}

Table::Counts Table::Totals() {
    Counts c;
    for (std::size_t k = 0; k < kKinds; ++k) {
        c.notes[k] = notes_[k].load(std::memory_order_relaxed);
        c.writes[k] = writes_[k].load(std::memory_order_relaxed);
        c.refused[k] = refused_[k].load(std::memory_order_relaxed);
    }
    c.keys = keys_n_.load(std::memory_order_relaxed);
    c.keys_full = keys_full_.load(std::memory_order_relaxed);
    c.leaks = leaks_.load(std::memory_order_relaxed);
    c.stale = stale_n_.load(std::memory_order_relaxed);
    c.full = full_.load(std::memory_order_relaxed);
    c.deep = deep_.load(std::memory_order_relaxed);
    c.updates = updates_n_.load(std::memory_order_relaxed);
    for (std::size_t s = 0; s < kSites; ++s)
        for (std::size_t k = 0; k < kKinds; ++k)
            for (std::size_t i = 0; i < 2; ++i) c.sites[s][k][i] = sites_[s][k][i].load(std::memory_order_relaxed);
    return c;
}

std::vector<std::string> Table::OnFrame(std::uint64_t now_ms) {
    const std::uint32_t frame = frame_.fetch_add(1, std::memory_order_relaxed) + 1;
    // The updates word (Hookshot's count, 32-bit: wraps): its share since the last frame into the 64-bit total.
    const std::uint32_t u = Word(words_.updates).load(std::memory_order_relaxed);
    updates_n_.fetch_add(static_cast<std::uint32_t>(u - updates_last_), std::memory_order_relaxed);
    updates_last_ = u;
    for (Slot& s : slots_) {
        if (s.ctx.load(std::memory_order_acquire) == nullptr || s.depth.load(std::memory_order_relaxed) == 0) continue;
        if (frame - s.touched.load(std::memory_order_relaxed) > kStaleFrames &&
            s.stale.exchange(1, std::memory_order_relaxed) == 0)
            stale_n_.fetch_add(1, std::memory_order_relaxed);
    }
    std::vector<std::string> lines;
    if (next_line_ms_ == 0) next_line_ms_ = now_ms + kLineEveryMs;
    if (now_ms < next_line_ms_) return lines;
    next_line_ms_ = now_ms + kLineEveryMs;
    const Counts t = Totals();
    const Counts& l = last_;
    const auto d = [](std::uint64_t a, std::uint64_t b) { return static_cast<unsigned long long>(a - b); };
    bool any = false;
    for (std::size_t k = 0; k < kKinds; ++k)
        any = any || t.notes[k] != l.notes[k] || t.writes[k] != l.writes[k] || t.refused[k] != l.refused[k];
    any = any || t.keys != l.keys || t.leaks != l.leaks || t.stale != l.stale || t.full != l.full || t.deep != l.deep;
    bool any_site = false;
    for (std::size_t s = 0; s < kSites; ++s)
        for (std::size_t k = 0; k < kKinds; ++k) any_site = any_site || t.sites[s][k] != l.sites[s][k];
    if (any) {
        char buf[640];
        std::snprintf(buf, sizeof buf,
                      "copy ctx: 60 s: actor updates %llu; notes copy %llu seat %llu named %llu; writes in a note copy "
                      "%llu seat %llu named %llu; refused copy %llu seat %llu%s; new keys %llu (total %llu%s); "
                      "leaks %llu, stale %llu, full %llu, deep %llu; open now %u",
                      d(t.updates, l.updates), d(t.notes[0], l.notes[0]), d(t.notes[1], l.notes[1]),
                      d(t.notes[2], l.notes[2]), d(t.writes[0], l.writes[0]), d(t.writes[1], l.writes[1]),
                      d(t.writes[2], l.writes[2]), d(t.refused[0], l.refused[0]), d(t.refused[1], l.refused[1]),
                      Refusing() ? "" : " (refuse off)", d(t.keys, l.keys), static_cast<unsigned long long>(t.keys),
                      t.keys_full ? ", key list full" : "", d(t.leaks, l.leaks), d(t.stale, l.stale),
                      d(t.full, l.full), d(t.deep, l.deep), Open());
        lines.emplace_back(buf);
    }
    if (any_site) {
        // N8: totals since the start, each site that had an "other" hit: kind in/out (in = in a note of that kind
        // for the same actor). Phase 3 removes a site only with 0 out for copy and seat.
        std::string s = "copy ctx: N8 site hits in/out (totals):";
        for (std::size_t site = 1; site < kSites; ++site) {
            std::string part;
            for (std::size_t k = 0; k < kKinds; ++k) {
                const auto& h = t.sites[site][k];
                if (h[0] == 0 && h[1] == 0) continue;
                part += " " + std::string(KindName(static_cast<Kind>(k))) + " " + std::to_string(h[0]) + "/" +
                        std::to_string(h[1]);
            }
            if (!part.empty()) s += " [" + SiteName(static_cast<std::uint32_t>(site)) + ":" + part + "]";
        }
        lines.push_back(std::move(s));
    }
    // design-copy-feel-guards-0142 phase 1: the feel requests counted in a note (totals), when they changed.
    const CoopCopyFeel::Totals f = feel_.Now();
    if (f != feel_last_) {
        lines.push_back(CoopCopyFeel::Line(f, feel_.Callers(), feel_.CallersFull(), feel_.RefusedNow()));
        feel_last_ = f;
    }
    last_ = t;
    return lines;
}

Table& TheTable() {
    static Table t;
    return t;
}

bool Switch(const char* env) {
    return env == nullptr || std::string_view(env) != "0";
}

}  // namespace CoopCopyCtx
