// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_ganon_endure.h"

#include <cmath>
#include <optional>
#include <utility>

#include "coop_ganon_sword.h"
#include "coop_pivot.h"

namespace CoopGanonEndure {
namespace {
template <typename T>
std::optional<T> Get(const Read& read, std::uint64_t at) {
    T v{};
    return at != 0 && read(at, &v, sizeof v) ? std::optional<T>(v) : std::nullopt;
}
}  // namespace

bool Keeper::Ours(const Read& read) const {
    return at_ != 0 && Get<std::uint64_t>(read, object_) == vtable_ && Get<float>(read, at_) == wrote_;
}

Keeper::Did Keeper::Set(std::uint64_t ganon, std::uint64_t main, float to, std::uint64_t now_ms, const Read& read,
                        const Write& write) {
    using CoopBossPieces::FloatPlace;
    if (ganon == 0 || (Ours(read) && wrote_ == to)) {
        return Did::nothing;
    }
    if (missed_ != ganon) {
        missed_ = ganon;
        missed_ms_ = now_ms;
        said_ = false;
    } else if (looked_ms_ != 0 && now_ms - looked_ms_ < kRetryMs) {
        return Did::nothing;
    }
    looked_ms_ = now_ms;
    std::string why = "no board of his brain names it";
    for (const CoopPivot::AiGraph& g : CoopPivot::AiGraphsOf(read, ganon)) {
        const FloatPlace place = CoopBossPieces::FindFloat(read, g.board, CoopGanonSword::kCounter);
        if (place.where == FloatPlace::Where::unknown) {
            continue;
        }
        if (place.where != FloatPlace::Where::outside) {
            why = place.where == FloatPlace::Where::own ? "it is the board's own number" : "it is taken from another board";
            continue;
        }
        const std::uint64_t object = place.at - kParamTime;
        const auto vtable = Get<std::uint64_t>(read, object);
        if (main == 0 || vtable != main + kParamVtable) {
            why = "it is kept in an object of another kind";
            continue;
        }
        const auto was = Get<float>(read, place.at);
        if (!was || !std::isfinite(*was) || *was <= 0.0f) {
            why = "its number there makes no sense";
            continue;
        }
        if (!write(place.at, to)) {
            why = "it could not be written";
            continue;
        }
        if (at_ != place.at || *was != wrote_) {  // (ours already: another body of his, the same parameters)
            was_ = *was;
        }
        at_ = place.at;
        object_ = object;
        vtable_ = *vtable;
        wrote_ = to;
        const FloatPlace again = CoopBossPieces::FindFloat(read, g.board, CoopGanonSword::kCounter);
        now_ = Get<float>(read, again.at).value_or(-1.0f);
        looked_ms_ = 0;
        missed_ = 0;
        return Did::set;
    }
    why_ = std::move(why);
    return now_ms - missed_ms_ >= kSayMs && !std::exchange(said_, true) ? Did::not_found : Did::nothing;
}

bool Keeper::Restore(const Read& read, const Write& write) {
    const bool back = Ours(read) && write(at_, was_);
    at_ = object_ = vtable_ = 0;
    looked_ms_ = missed_ = 0;
    return back;
}

}  // namespace CoopGanonEndure
