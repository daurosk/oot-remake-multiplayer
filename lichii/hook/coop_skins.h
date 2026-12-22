// SPDX-License-Identifier: GPL-3.0-or-later
//
// Custom player models on the puppets (design-custom-models-0145; docs/puppet.md "Custom models"). A player installs
// model folders in <profile>\coop-models; the kit makes each a skin of THEIR OWN puppet pack (tools/puppet_pack
// coop_models.py / skin.py: CoopPuppet_<Age>_Skin_<id>) with the hash of the folder's files (coop_puppet.json
// "skins": [{"id", "sha256", "actors": {"Child", "Adult"}}]). The model a player wears goes to the others as MOD_DATA
// coop/skin (Encode: format, ages, the hash, the id); a viewer shows the skin of ITS OWN pack whose hash is that hash
// (ActorFor), else the puppet it would show anyway. Nothing is ever downloaded or opened by a sent name: the lookup is
// hash -> this pack's own list. A bad value (length, format, id) is dropped (Decode).
//
// Pure: no game, no network (the tests drive it). CoopPuppetConfig::Configure reads the pack and sends our own value;
// the puppet planner (CoopPuppet::Planner::ActorFor) asks ActorFor.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopSkins {

inline constexpr std::uint8_t kFormat = 1;
inline constexpr std::uint8_t kChild = 1;   // ages bits
inline constexpr std::uint8_t kAdult = 2;
inline constexpr std::size_t kHashBytes = 32;
inline constexpr std::size_t kMaxId = 20;
inline constexpr std::size_t kHead = 2 + kHashBytes + 1;   // format, ages, hash, id length
// Phase 3 (N2): distinct models shown at once (each its own model and textures in the heap); more wearers' models than
// this: the later players (by number) as without one. LICHII_COOP_SKINS_MAX sets it (1..kMaxShownCap).
inline constexpr std::size_t kShownCap = 4;
inline constexpr std::size_t kMaxShownCap = 8;
using Hash = std::array<std::uint8_t, kHashBytes>;

// MOD_DATA coop/skin: u8 format (1), u8 ages (bit 0 child, bit 1 adult), 32 bytes sha256, u8 id length (1-20), the id.
struct Value {
    std::uint8_t ages = 0;
    Hash hash{};
    std::string id;
    bool operator==(const Value&) const = default;
};

// One skin of this game's own pack (coop_puppet.json "skins").
struct PackSkin {
    std::string id;
    Hash hash{};
    std::string child;   // CoopPuppet_Child_Skin_<id>, "" when the model has no child
    std::string adult;
    // Phase 3: its gear copies ("gear": {item: <item>_Skin_<id>}), worn on its puppet in place of the item (DressInGear).
    std::vector<std::pair<std::string, std::string>> gear;
    // Phase 3 (N4): a pack-form model ("form": "pack") has a skeleton of its own and retargeted clips: its puppet takes
    // no pose copy (as a Character Select character's). A model-only one has Link's skeleton (K5): posed as Link.
    bool own_skeleton = false;
    // design-model-folder-weapons-0152: its swords ("gear": {item: [<item>_Skin_<id>_W1, ...]}): a copy a wearer in view
    // (CopySlots), as a sword's blade values live with its model resource, which two wearers must not share.
    std::vector<std::pair<std::string, std::vector<std::string>>> swords{};
    // design-model-folder-weapons-0152 phase 3 ("game_gear": {item: <item>_Game}): the pieces our own Link has in this
    // model through a file over the game's item, and the game's piece under a name of its own (KeepGameGear).
    std::vector<std::pair<std::string, std::string>> game_gear{};
    bool operator==(const PackSkin&) const = default;
};

inline bool IdOk(std::string_view id) {
    if (id.empty() || id.size() > kMaxId) return false;
    for (const char c : id) {
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false;
    }
    return true;
}

inline std::vector<std::uint8_t> Encode(const Value& v) {
    if ((v.ages & ~(kChild | kAdult)) != 0 || v.ages == 0 || !IdOk(v.id)) return {};
    std::vector<std::uint8_t> out;
    out.reserve(kHead + v.id.size());
    out.push_back(kFormat);
    out.push_back(v.ages);
    out.insert(out.end(), v.hash.begin(), v.hash.end());
    out.push_back(static_cast<std::uint8_t>(v.id.size()));
    out.insert(out.end(), v.id.begin(), v.id.end());
    return out;
}

inline std::optional<Value> Decode(std::span<const std::uint8_t> b) {
    if (b.size() < kHead + 1 || b[0] != kFormat) return std::nullopt;
    Value v;
    v.ages = b[1];
    if (v.ages == 0 || (v.ages & ~(kChild | kAdult)) != 0) return std::nullopt;
    for (std::size_t i = 0; i < kHashBytes; ++i) v.hash[i] = b[2 + i];
    const std::size_t n = b[kHead - 1];
    if (b.size() != kHead + n) return std::nullopt;
    v.id.assign(reinterpret_cast<const char*>(b.data() + kHead), n);
    if (!IdOk(v.id)) return std::nullopt;
    return v;
}

inline std::optional<Hash> HashFromHex(std::string_view hex) {
    if (hex.size() != 2 * kHashBytes) return std::nullopt;
    const auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    Hash h{};
    for (std::size_t i = 0; i < kHashBytes; ++i) {
        const int hi = nib(hex[2 * i]), lo = nib(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return std::nullopt;
        h[i] = static_cast<std::uint8_t>(hi << 4 | lo);
    }
    return h;
}

inline std::string HashHead(const Hash& h, std::size_t bytes = 6) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    for (std::size_t i = 0; i < bytes && i < h.size(); ++i) {
        out.push_back(kHex[h[i] >> 4]);
        out.push_back(kHex[h[i] & 15]);
    }
    return out;
}

namespace detail {
// A small reader for the JSON build.py writes (json.dumps): only what PackSkins needs. Each returns the index after
// what it read, npos when the text is not JSON there.
inline constexpr std::size_t npos = std::string_view::npos;
inline std::size_t Ws(std::string_view s, std::size_t i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
    return i;
}
inline std::size_t String(std::string_view s, std::size_t i, std::string* out) {
    if (i >= s.size() || s[i] != '"') return npos;
    for (++i; i < s.size(); ++i) {
        if (s[i] == '\\') {
            if (++i >= s.size()) return npos;
            if (out != nullptr) out->push_back(s[i] == 'n' ? '\n' : s[i]);   // (ids, hashes and actor names have none)
            continue;
        }
        if (s[i] == '"') return i + 1;
        if (out != nullptr) out->push_back(s[i]);
    }
    return npos;
}
inline std::size_t Value(std::string_view s, std::size_t i) {
    i = Ws(s, i);
    if (i >= s.size()) return npos;
    if (s[i] == '"') return String(s, i, nullptr);
    if (s[i] == '{' || s[i] == '[') {
        int depth = 0;
        for (; i < s.size(); ++i) {
            if (s[i] == '"') {
                i = String(s, i, nullptr);
                if (i == npos) return npos;
                --i;
            } else if (s[i] == '{' || s[i] == '[') {
                ++depth;
            } else if (s[i] == '}' || s[i] == ']') {
                if (--depth == 0) return i + 1;
            }
        }
        return npos;
    }
    while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']') ++i;
    return i;
}
// Calls fn(key, value text) for each member of the object at s[i] ('{'); false when it is not one.
template <class Fn>
bool Members(std::string_view s, std::size_t i, Fn&& fn) {
    i = Ws(s, i);
    if (i >= s.size() || s[i] != '{') return false;
    i = Ws(s, i + 1);
    if (i < s.size() && s[i] == '}') return true;
    while (i < s.size()) {
        std::string key;
        i = String(s, Ws(s, i), &key);
        if (i == npos) return false;
        i = Ws(s, i);
        if (i >= s.size() || s[i] != ':') return false;
        const std::size_t start = Ws(s, i + 1);
        const std::size_t end = Value(s, start);
        if (end == npos) return false;
        fn(key, s.substr(start, end - start));
        i = Ws(s, end);
        if (i < s.size() && s[i] == ',') { ++i; continue; }
        return i < s.size() && s[i] == '}';
    }
    return false;
}
template <class Fn>
bool Elements(std::string_view s, Fn&& fn) {
    std::size_t i = Ws(s, 0);
    if (i >= s.size() || s[i] != '[') return false;
    i = Ws(s, i + 1);
    if (i < s.size() && s[i] == ']') return true;
    while (i < s.size()) {
        const std::size_t start = Ws(s, i);
        const std::size_t end = Value(s, start);
        if (end == npos) return false;
        fn(s.substr(start, end - start));
        i = Ws(s, end);
        if (i < s.size() && s[i] == ',') { ++i; continue; }
        return i < s.size() && s[i] == ']';
    }
    return false;
}
inline std::string Text(std::string_view v) {
    std::string out;
    return String(v, 0, &out) == npos ? std::string() : out;
}
}  // namespace detail

// The skins of one pack's coop_puppet.json ("skins": [...]); an entry without a good id, hash or actor is left out.
inline std::vector<PackSkin> PackSkins(std::string_view manifest) {
    std::vector<PackSkin> out;
    detail::Members(manifest, 0, [&](const std::string& key, std::string_view value) {
        if (key != "skins") return;
        detail::Elements(value, [&](std::string_view entry) {
            PackSkin s;
            bool hash_ok = false;
            detail::Members(entry, 0, [&](const std::string& k, std::string_view v) {
                if (k == "id") {
                    s.id = detail::Text(v);
                } else if (k == "sha256") {
                    if (const auto h = HashFromHex(detail::Text(v))) { s.hash = *h; hash_ok = true; }
                } else if (k == "actors") {
                    detail::Members(v, 0, [&](const std::string& age, std::string_view name) {
                        if (age == "Child") s.child = detail::Text(name);
                        if (age == "Adult") s.adult = detail::Text(name);
                    });
                } else if (k == "gear") {
                    detail::Members(v, 0, [&](const std::string& item, std::string_view name) {
                        if (!item.empty() && name.starts_with('[')) {
                            std::vector<std::string> copies;
                            detail::Elements(name, [&](std::string_view one) {
                                if (auto actor = detail::Text(one); !actor.empty()) copies.push_back(std::move(actor));
                            });
                            if (!copies.empty()) s.swords.emplace_back(item, std::move(copies));
                            return;
                        }
                        std::string actor = detail::Text(name);
                        if (!item.empty() && !actor.empty()) s.gear.emplace_back(item, std::move(actor));
                    });
                } else if (k == "game_gear") {
                    detail::Members(v, 0, [&](const std::string& item, std::string_view name) {
                        std::string actor = detail::Text(name);
                        if (!item.empty() && !actor.empty()) s.game_gear.emplace_back(item, std::move(actor));
                    });
                } else if (k == "form") {
                    s.own_skeleton = detail::Text(v) == "pack";
                }
            });
            if (IdOk(s.id) && hash_ok && (!s.child.empty() || !s.adult.empty())) out.push_back(std::move(s));
        });
    });
    return out;
}

// Our own value for the model 'id' we wear (LICHII_COOP_SKIN, the kit's coop-model.txt): nothing when this pack has no
// skin of that id (left out at pack time, or none installed).
inline std::optional<Value> Own(const std::vector<PackSkin>& skins, std::string_view id) {
    const auto lower = [](std::string_view a) {
        std::string s(a);
        for (auto& c : s) c = static_cast<char>((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
        return s;
    };
    for (const auto& s : skins) {
        if (lower(s.id) != lower(id)) continue;
        Value v{static_cast<std::uint8_t>((s.child.empty() ? 0 : kChild) | (s.adult.empty() ? 0 : kAdult)), s.hash, s.id};
        return v;
    }
    return std::nullopt;
}

// This pack's skin with the hash 'value' names, when the wearer has that age and the skin has a puppet of it; else none.
inline const PackSkin* Find(const std::vector<PackSkin>& skins, const Value& value, bool adult) {
    if ((value.ages & (adult ? kAdult : kChild)) == 0) return nullptr;
    for (const auto& s : skins) {
        if (s.hash == value.hash) return (adult ? s.adult : s.child).empty() ? nullptr : &s;
    }
    return nullptr;
}

// The skin puppet this game shows for a player who sent 'value', at that age: the actor of this pack's skin with the
// same hash, when the wearer has that age (an age the model lacks: the usual puppet); "" when this pack has none.
inline std::string ActorFor(const std::vector<PackSkin>& skins, const Value& value, bool adult) {
    const PackSkin* s = Find(skins, value, adult);
    return s == nullptr ? std::string() : (adult ? s->adult : s->child);
}

// Phase 3 (N2): the models shown at once. 'wearers': each player's (number, value) in any order; the models this pack
// has are taken by the players' numbers, lowest first, up to 'cap' distinct ones. Returns the hashes shown (a player
// whose model is not among them is shown as without one: their puppet as before).
inline std::vector<Hash> Shown(const std::vector<PackSkin>& skins,
                               std::vector<std::pair<std::uint8_t, Value>> wearers, std::size_t cap) {
    std::sort(wearers.begin(), wearers.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<Hash> out;
    for (const auto& [number, value] : wearers) {
        (void)number;
        if (std::find(out.begin(), out.end(), value.hash) != out.end()) continue;
        if (Find(skins, value, true) == nullptr && Find(skins, value, false) == nullptr) continue;
        if (out.size() >= cap) continue;
        out.push_back(value.hash);
    }
    return out;
}

// The cap from LICHII_COOP_SKINS_MAX's text: 1..kMaxShownCap, else kShownCap.
inline std::size_t CapFrom(std::string_view text) {
    if (text.empty() || text.size() > 2) return kShownCap;
    std::size_t n = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return kShownCap;
        n = n * 10 + static_cast<std::size_t>(c - '0');
    }
    return n >= 1 && n <= kMaxShownCap ? n : kShownCap;
}

// Whether 'actor' is skin 'id''s puppet or one of its copies (quiet, _Pvp, no-lift and carry twins, its real Player
// copy CoopNative_<Age>_Skin_<id>): "_Skin_<id>" ending the name or followed by '_'.
inline bool IsActorOf(std::string_view actor, std::string_view id) {
    if (id.empty()) return false;
    for (std::size_t at = actor.find("_Skin_"); at != std::string_view::npos; at = actor.find("_Skin_", at + 1)) {
        const std::size_t end = at + 6 + id.size();
        if (actor.substr(at + 6, id.size()) == id && (end == actor.size() || actor[end] == '_')) return true;
    }
    return false;
}

// Phase 3: the pieces of 'gear' (optional item names) the skin has a copy of become that copy (<item>_Skin_<id>),
// before the colour copies (a model's own tunic is not recoloured: the colours paint Link's textures). 'nth' (1..): the
// wearer's place among the model's wearers in view (CopySlots): copy nth of its swords. Returns false when a sword of
// the model has no copy left for them (their piece is left: the game's sword, on their wearer copy).
template <class GearArray>
bool DressInGear(GearArray& gear, const PackSkin& skin, std::size_t nth = 1) {
    bool all = true;
    for (auto& piece : gear) {
        if (!piece) continue;
        for (const auto& [item, copies] : skin.swords) {
            if (*piece != item) continue;
            if (nth >= 1 && nth <= copies.size()) {
                piece = copies[nth - 1];
            } else {
                all = false;
            }
            break;
        }
        for (const auto& [item, copy] : skin.gear) {
            if (*piece == item) {
                piece = copy;
                break;
            }
        }
    }
    return all;
}

// design-model-folder-weapons-0152 phase 3: while we wear a model, the plain item in this game IS our model's piece (the
// kit's self file). A puppet's piece still the plain item after every copy step (texture overrides off, or no copy for
// them) becomes the game's own under its kept name. 'pairs': the worn model's PackSkin::game_gear; empty: nothing.
template <class GearArray>
void KeepGameGear(GearArray& gear, const std::vector<std::pair<std::string, std::string>>& pairs) {
    for (auto& piece : gear) {
        if (!piece) continue;
        for (const auto& [item, game] : pairs) {
            if (*piece == item) {
                piece = game;
                break;
            }
        }
    }
}

inline constexpr std::string_view kGameGearSuffix = "_Game";
inline constexpr bool IsGameGear(std::string_view name) {
    return name.size() > kGameGearSuffix.size() && name.ends_with(kGameGearSuffix);
}
// The item a kept piece is the game's own of; any other name as it is.
inline constexpr std::string_view GameGearItem(std::string_view name) {
    return IsGameGear(name) ? name.substr(0, name.size() - kGameGearSuffix.size()) : name;
}

// The most copies the model has of one of its swords (0: none).
inline std::size_t SwordCopies(const PackSkin& skin) {
    std::size_t n = 0;
    for (const auto& s : skin.swords) n = std::max(n, s.second.size());
    return n;
}

// Who holds which sword copy of each model (the planner's): the place stays a player's while they are in view, so no
// other player's coming or going changes the sword in their hand. A plan: Begin, Take per wearer, End.
class CopySlots {
public:
    void Begin() {
        for (auto& s : slots_) s.seen = false;
    }
    // The place (1..cap) of 'player' among 'model''s wearers: the one they have, else the lowest free; 0: none free.
    std::size_t Take(const Hash& model, std::uint8_t player, std::size_t cap) {
        std::vector<bool> held(cap + 1, false);
        for (auto& s : slots_) {
            if (s.model != model) continue;
            if (s.player == player) {
                s.seen = true;
                return s.place;
            }
            if (s.place <= cap) held[s.place] = true;
        }
        for (std::size_t k = 1; k <= cap; ++k) {
            if (held[k]) continue;
            slots_.push_back({model, player, k, true});
            return k;
        }
        return 0;
    }
    // The places of the players not seen in this plan are free again.
    void End() {
        std::erase_if(slots_, [](const Held& s) { return !s.seen; });
    }

private:
    struct Held {
        Hash model{};
        std::uint8_t player = 0;
        std::size_t place = 0;
        bool seen = false;
    };
    std::vector<Held> slots_;
};

// Phase 3 (N4): the puppets that take no pose copy (PackSkin::own_skeleton): each such skin's puppet and quiet copy per
// age; their twins start with one of these and '_' (OwnSkeleton).
inline std::vector<std::string> OwnSkeletonActors(const std::vector<PackSkin>& skins) {
    std::vector<std::string> out;
    for (const auto& s : skins) {
        if (!s.own_skeleton) continue;
        for (const std::string_view age : {std::string_view("Child"), std::string_view("Adult")}) {
            if ((age == "Child" ? s.child : s.adult).empty()) continue;
            out.push_back("CoopPuppet_" + std::string(age) + "_Skin_" + s.id);
            out.push_back("CoopPuppet_" + std::string(age) + "Quiet_Skin_" + s.id);
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

inline bool OwnSkeleton(const std::vector<std::string>& actors, std::string_view actor) {
    for (const auto& base : actors) {
        if (actor.substr(0, base.size()) == base && (actor.size() == base.size() || actor[base.size()] == '_')) {
            return true;
        }
    }
    return false;
}

}  // namespace CoopSkins
