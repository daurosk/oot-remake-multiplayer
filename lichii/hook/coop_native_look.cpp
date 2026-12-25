// SPDX-License-Identifier: GPL-3.0-or-later
// Row 11 looks: the real Player wears its player's puppet's textures (coop_native_look.h).
#include "coop_native_look.h"

#include <algorithm>
#include <array>
#include <optional>

namespace CoopNativeLook {
namespace {

class Copier {
public:
    Copier(const CoopCharColours::Game& g, std::uint64_t cell, std::size_t max_calls, Result& r)
        : g_(g), cell_(cell), max_(max_calls), r_(r) {}

    std::uint64_t R64(std::uint64_t a) const {
        std::uint64_t v = 0;
        return a != 0 && g_.read(a, &v, sizeof v) ? v : 0;
    }
    std::uint8_t R8(std::uint64_t a) const {
        std::uint8_t v = 0;
        return a != 0 && g_.read(a, &v, sizeof v) ? v : 0;
    }
    bool Stopped() const { return r_.failed || r_.cut || r_.body_mismatch; }

    std::optional<std::uint64_t> Call(std::uint64_t f, const std::array<std::uint64_t, 8>& x) {
        if (Stopped() || f == 0) return std::nullopt;
        if (r_.calls >= max_) {
            r_.cut = true;
            return std::nullopt;
        }
        r_.calls++;
        auto v = g_.call(f, x);
        if (!v) r_.failed = true;
        return v;
    }

    // The model's units (component table +8, the model +0x18: count +0x20, list +0x28), as CoopCharColours reads
    // them. A unit pointer that changed starts its look-up anew. False: no model yet.
    bool Units(Model& m, std::uint64_t actor) {
        if (m.actor != actor) m = Model{actor, {}};
        const std::uint64_t component = R64(R64(actor + CoopCharColours::kActorComponents) + 8);
        const std::uint64_t model = R64(component + 0x18);
        std::int32_t count = 0;
        if (component == 0 || model == 0 || !g_.read(model + 0x20, &count, sizeof count)) return false;
        const std::uint64_t list = R64(model + 0x28);
        if (list == 0 || count <= 0 || count > static_cast<std::int32_t>(kMaxUnits)) return false;
        m.units.resize(static_cast<std::size_t>(count));
        for (std::size_t i = 0; i < m.units.size(); i++) {
            const std::uint64_t p = R64(list + 8 * i);
            const std::uint64_t unit = p != 0 ? R64(p) : 0;
            if (m.units[i].unit != unit) m.units[i] = Model::Unit{unit, -1};
            if (unit == 0 || R64(unit) == 0) return false;   // (a unit being made: next frame)
        }
        return true;
    }

    // The unit's material count, asked once (its +0xc8 virtual).
    bool Materials(Model::Unit& u) {
        if (u.materials >= 0) return true;
        const auto v = Call(CoopCharColours::Method(g_, u.unit, CoopCharColours::kUnitMaterialCount), {u.unit});
        if (!v) return false;
        u.materials = static_cast<std::int64_t>(static_cast<std::int32_t>(*v & 0xFFFFFFFFu));
        if (u.materials < 0 || u.materials > static_cast<std::int64_t>(kMaxMaterials)) u.materials = 0;
        return true;
    }

    // coop_char_colours.cpp MaterialObject: [unit + 0x110][i], else unit + 0x108 + 0x80 * i.
    std::uint64_t Object(std::uint64_t unit, std::int64_t i) const {
        const std::uint64_t ptrs = R64(unit + 0x110);
        if (ptrs != 0) return R64(ptrs + 8 * static_cast<std::uint64_t>(i));
        const std::uint64_t base = R64(unit + 0x108);
        return base != 0 ? base + 0x80 * static_cast<std::uint64_t>(i) : 0;
    }

    // `handle`: the gear piece's equipment handle (design-look-mismatch: only that piece is left undressed).
    void Mismatch(bool gear, const std::string& why, std::uint32_t handle = 32) {
        (gear ? r_.gear_mismatch : r_.body_mismatch) = true;
        if (gear && handle < 32) r_.undressed |= 1u << handle;
        if (r_.why.empty()) r_.why = why;
    }
    void Mismatch(bool gear, std::uint32_t handle, const std::string& why) { Mismatch(gear, why, handle); }
    std::uint32_t gear_handle = 32;   // the handle of the piece Model2 walks (gear)

    // Every drawn place (< the material's samplers) of the target's material objects gets the donor's texture.
    void Model2(Model& donor, Model& target, std::uint64_t donor_actor, std::uint64_t target_actor, bool gear,
                const std::string& what) {
        // (either one being deleted: left alone, looked at again next frame)
        if (!CoopCharColours::ActorUsable(g_, donor_actor) || !CoopCharColours::ActorUsable(g_, target_actor)) {
            r_.cut = true;
            return;
        }
        const bool d = Units(donor, donor_actor), t = Units(target, target_actor);
        if (!d || !t) {
            r_.waiting = true;
            return;
        }
        if (donor.units.size() != target.units.size()) {
            Mismatch(gear, gear_handle, what + ": " + std::to_string(target.units.size()) + " model unit(s), the puppet's " +
                               std::to_string(donor.units.size()));
            return;
        }
        for (std::size_t u = 0; u < target.units.size() && !Stopped(); u++) {
            Model::Unit &du = donor.units[u], &tu = target.units[u];
            bool asked = du.materials < 0 && tu.materials < 0;   // the counts are this frame's
            if (!Materials(du) || !Materials(tu)) return;
            if (du.materials != tu.materials) {
                Mismatch(gear, gear_handle, what + ": unit " + std::to_string(u) + " has " + std::to_string(tu.materials) +
                                   " material(s), the puppet's " + std::to_string(du.materials));
                return;
            }
            for (std::int64_t m = 0; m < tu.materials && !Stopped(); m++) {
                const std::uint64_t dobj = Object(du.unit, m), tobj = Object(tu.unit, m);
                const std::uint64_t dres = R64(dobj), tres = R64(tobj);
                if (dobj == 0 || tobj == 0 || dres == 0 || tres == 0) {
                    r_.waiting = true;
                    continue;
                }
                const std::uint8_t samplers = R8(tres + kResSamplers);
                if (R8(dres + kResSamplers) != samplers) {
                    Mismatch(gear, gear_handle, what + ": unit " + std::to_string(u) + " material " + std::to_string(m) +
                                       " samples " + std::to_string(samplers) + " texture(s), the puppet's " +
                                       std::to_string(R8(dres + kResSamplers)));
                    return;
                }
                // (palette entries past the samplers, Character Select's, are never drawn: left alone)
                const std::uint64_t dtex = R64(dobj + kObjTextures), dslot = R64(dobj + kObjSlots);
                const std::uint64_t ttex = R64(tobj + kObjTextures), tslot = R64(tobj + kObjSlots);
                if (dtex == 0 || dslot == 0 || ttex == 0 || tslot == 0) {
                    r_.waiting = true;
                    continue;
                }
                for (std::uint8_t p = 0; p < samplers && !Stopped(); p++) {
                    const std::array<std::uint64_t, 2> want{R64(dtex + 8u * p), R64(dslot + 8u * p)};
                    if (want[0] == 0) {
                        r_.waiting = true;   // the puppet's texture not bound yet
                        continue;
                    }
                    if (R64(ttex + 8u * p) == want[0] && R64(tslot + 8u * p) == want[1]) {
                        r_.same++;
                        continue;
                    }
                    // A unit made again at the same address may have fewer materials, and past them lies other
                    // memory: the counts asked again before a set, and only a material object is given one.
                    if (!asked) {
                        const std::int64_t dn = du.materials, tn = tu.materials;
                        du.materials = tu.materials = -1;
                        if (!Materials(du) || !Materials(tu)) return;
                        asked = true;
                        if (du.materials != dn || tu.materials != tn) {
                            r_.cut = true;   // (walked anew next frame)
                            return;
                        }
                    }
                    if (!CoopCharColours::TextureCallable(g_, tobj)) {
                        r_.cut = true;
                        return;
                    }
                    if (!g_.write(cell_, want.data(), sizeof want)) {
                        r_.failed = true;
                        return;
                    }
                    if (Call(g_.main_base + kSetTexture, {tobj, p, cell_})) r_.set++;
                }
            }
        }
    }

private:
    const CoopCharColours::Game& g_;
    std::uint64_t cell_;
    std::size_t max_;
    Result& r_;
};

bool Usable(const CoopCharColours::Game& game, std::uint64_t cell) {
    return cell != 0 && game.read && game.write && game.call && game.main_base != 0;
}

}  // namespace

Result CopyModel(const CoopCharColours::Game& game, std::uint64_t cell, Model& donor, Model& target,
                 std::size_t max_calls) {
    Result r;
    if (!Usable(game, cell) || donor.actor == 0 || target.actor == 0) {
        r.failed = true;
        return r;
    }
    Copier c(game, cell, max_calls, r);
    c.Model2(donor, target, donor.actor, target.actor, false, "the model");
    return r;
}

Result Copy(const CoopCharColours::Game& game, State& state, std::uint64_t donor, std::uint64_t target,
            std::size_t max_calls, std::uint32_t idle_handles) {
    Result r;
    if (!Usable(game, state.cell) || donor == 0 || target == 0) {
        r.failed = true;
        return r;
    }
    if (state.body_donor.actor != donor || state.body.actor != target) state.pieces.clear();
    Copier c(game, state.cell, max_calls, r);
    c.Model2(state.body_donor, state.body, donor, target, false, "the body");
    if (c.Stopped()) return r;
    // The gear: piece by handle. One side wearing a piece the other does not is a gear mismatch (the real Player
    // shows your save's item there, or none). Not at a handle their player wears nothing in (idle_handles): the
    // piece left on one side there is put away and never taken off, and a copy made later does not have it.
    const auto idle = [&](std::uint32_t handle) { return handle < 32 && ((idle_handles >> handle) & 1u) != 0; };
    const auto dw = CoopCharColours::Worn(game, donor), tw = CoopCharColours::Worn(game, target);
    std::vector<State::Piece> kept;
    for (const auto& t : tw) {
        const auto d = std::find_if(dw.begin(), dw.end(), [&](const auto& w) { return w.handle == t.handle; });
        if (d == dw.end()) {
            if (idle(t.handle)) continue;
            c.Mismatch(true, "gear handle " + std::to_string(t.handle) + ": worn by the real Player, not the puppet",
                       t.handle);
            continue;
        }
        auto old = std::find_if(state.pieces.begin(), state.pieces.end(),
                                [&](const State::Piece& p) { return p.handle == t.handle; });
        State::Piece piece = old != state.pieces.end() ? *old : State::Piece{t.handle, {}, {}};
        if (!c.Stopped()) {
            c.gear_handle = t.handle;
            c.Model2(piece.donor, piece.target, d->piece.piece, t.piece.piece, true,
                     "gear handle " + std::to_string(t.handle));
        }
        kept.push_back(std::move(piece));
    }
    for (const auto& d : dw) {
        if (!idle(d.handle) && std::none_of(tw.begin(), tw.end(), [&](const auto& w) { return w.handle == d.handle; })) {
            c.Mismatch(true, "gear handle " + std::to_string(d.handle) + ": worn by the puppet, not the real Player",
                       d.handle);
        }
    }
    state.pieces = std::move(kept);
    return r;
}

}  // namespace CoopNativeLook

namespace CoopNativeLook {

std::size_t Dresser::Frame(const CoopCharColours::Game& game, const std::vector<Wearer>& wearers,
                           std::uint64_t now_ms, const Fail& fail, const Say& say) {
    // Kept only for this frame's wearers; a new real Player or another donor actor starts anew.
    std::vector<Kept> kept;
    kept.reserve(wearers.size());
    for (const auto& w : wearers) {
        Kept k;
        for (auto& old : kept_) {
            if (old.number == w.number && old.actor == w.actor && old.donor_name == w.donor_name) {
                k = std::move(old);
                break;
            }
        }
        if (k.actor == 0) {
            k.number = w.number;
            k.actor = w.actor;
            k.donor_name = w.donor_name;
            k.since_ms = now_ms;
        }
        k.state.cell = w.cell;
        kept.push_back(std::move(k));
    }
    kept_ = std::move(kept);
    std::size_t calls = 0;
    const std::size_t n = wearers.size();
    if (n == 0) return 0;
    first_ = (first_ + 1) % n;
    for (std::size_t j = 0; j < n && calls < kCallsPerFrame; ++j) {
        const std::size_t i = (first_ + j) % n;
        const Wearer& w = wearers[i];
        Kept& k = kept_[i];
        const std::string p = "P" + std::to_string(w.number);
        if (k.refused) continue;
        const auto refuse = [&](const std::string& why, bool transient) {
            k.refused = true;
            if (say) {
                say("native look: " + p + " " + why + ": the plain copy instead" +
                    (transient ? " (tried again when there is room, or after the next scene load)" : ""));
            }
            if (fail) fail(w.number, w.look_key, why, transient);
        };
        if (w.donor == 0) {
            if (k.had_donor) {   // (gone: the real Player waits undressed, not refused at once for its age)
                Kept fresh;
                fresh.number = k.number;
                fresh.actor = k.actor;
                fresh.donor_name = k.donor_name;
                fresh.state.cell = w.cell;
                fresh.since_ms = now_ms;
                k = std::move(fresh);
            }
            if (w.room_wait) {
                k.since_ms = now_ms;
                continue;
            }
            if (now_ms - k.since_ms >= kWaitMs) {
                refuse("no look donor (" + w.donor_name + ") made in " + std::to_string(kWaitMs / 1000) + " s", true);
            }
            continue;
        }
        k.had_donor = true;
        const Result r = Copy(game, k.state, w.donor, w.actor, std::min(kCallsPerWearer, kCallsPerFrame - calls),
                              w.idle_handles);
        calls += r.calls;
        if (r.body_mismatch) {   // (the model itself: this real Player cannot show their look)
            if (k.mismatch_ms == 0) k.mismatch_ms = now_ms;
            if (now_ms - k.mismatch_ms >= kMismatchMs) refuse(r.why, false);
            continue;
        }
        k.mismatch_ms = 0;
        if (r.failed) {
            if (!k.said_failed && say) say("native look: " + p + ": a read or call failed (trying again)");
            k.said_failed = true;
            continue;
        }
        if (r.waiting) {
            if (now_ms - k.since_ms >= kWaitMs) {
                refuse("its model was not there in " + std::to_string(kWaitMs / 1000) + " s", true);
            }
            continue;
        }
        if (r.cut) continue;   // (the rest next frame: the pieces not walked yet are not known)
        // design-look-mismatch: a gear difference never ends the real Player (its Lifter is the only way this
        // screen lifts that player). The body and every matching piece wear their look; the differing piece is
        // left as it is (CoopPuppet::NativeUndressed: the Director wears it again when it can). A difference
        // counts once it lasted kMismatchMs (a donor still putting its gear on, a piece being made).
        if (r.undressed == 0) {
            k.gear_ms = 0;
            if (k.undressed != 0 && say) say("native look: " + p + " gear matches again");
            k.undressed = 0;
        } else {
            if (k.gear_ms == 0) k.gear_ms = std::max<std::uint64_t>(now_ms, 1);
            if (now_ms - k.gear_ms < kMismatchMs) {
                if (!k.dressed) continue;
            } else if (k.undressed != r.undressed) {
                k.undressed = r.undressed;
                if (say) {
                    say("native look: " + p + " " + r.why + ": that piece is left as it is, the real Player stays");
                }
            }
        }
        if (!k.dressed) {
            k.dressed = true;
            if (say) {
                say("native look: " + p + " wears its player's look (" + w.donor_name + ", " + std::to_string(r.set + r.same) +
                    " textures, " + std::to_string(k.state.pieces.size()) + " gear pieces" +
                    (r.undressed != 0 ? ", one or more left as they are" : "") + ")");
            }
        }
    }
    return calls;
}

}  // namespace CoopNativeLook
