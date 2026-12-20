// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the run kit (coop_rogue_kit.h).
#include "coop_rogue_kit.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cstdio>
#include <set>
#include <utility>

#include "coop/host/flags.hpp"
#include "coop_rogue_arena.h"
#include "coop_teleport.h"

namespace CoopRogue {
namespace {

namespace save = coop::host::save;
using coop::host::ItemFlag;
using coop::host::ItemRule;
using coop::host::flag_hash;
using coop::protocol::FlagKind;

// The item's name without "IsGet." / "PouchData." and ".StockNum": the IsGet flag and the pouch count of one item
// have the same base.
std::string_view Base(std::string_view name) {
    for (const std::string_view head : {"IsGet.", "PouchData."}) {
        if (name.starts_with(head)) name.remove_prefix(head.size());
    }
    if (name.ends_with(".StockNum")) name.remove_suffix(std::string_view(".StockNum").size());
    return name;
}

// Bases whose pouch count is a mirror item (the trade sequences: handing one over takes it, game_items.cpp R::mirror).
const std::set<std::string_view>& MirrorBases() {
    static const std::set<std::string_view> bases = [] {
        std::set<std::string_view> out;
        for (const ItemFlag& f : coop::host::item_flags()) {
            if (f.rule == ItemRule::mirror) out.insert(Base(f.name));
        }
        return out;
    }();
    return bases;
}

bool Has(std::string_view s, std::string_view part) { return s.find(part) != std::string_view::npos; }

KitRow Row(const char* name, std::uint32_t value) { return {flag_hash(name), value}; }

std::uint32_t U32(std::span<const std::uint8_t> b, std::size_t at) {
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(b[at + i]) << (8 * i);
    return v;
}
void PutU32(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) {
    for (std::size_t i = 0; i < 4; ++i) b[at + i] = static_cast<std::uint8_t>(v >> (8 * i));
}

// Where a pool value of type 'type' sits in a progress.sav (save::save_value_at's table walk; for a non-inline type the
// record's word is the value's offset in the pool after the table), 'size' bytes of it inside the file; else nothing.
std::optional<std::size_t> PoolAt(std::span<const std::uint8_t> p, std::uint32_t type, std::uint32_t hash,
                                  std::size_t size) {
    constexpr std::uint32_t kSaveMagic = 0x01020304;
    constexpr std::size_t kTable = 0x20;
    constexpr std::uint32_t kEnd = 0x20;
    if (hash == 0 || p.size() < kTable || U32(p, 0) != kSaveMagic) return std::nullopt;
    const std::size_t pool = U32(p, 8);
    if (pool < kTable || pool > p.size()) return std::nullopt;
    std::optional<std::uint32_t> kind;
    for (std::size_t at = kTable; at + 8 <= pool; at += 8) {
        const std::uint32_t first = U32(p, at), second = U32(p, at + 4);
        if (first == 0) {
            if (second != (kind ? *kind + 1 : 0) || second == kEnd) return std::nullopt;
            kind = second;
        } else if (!kind) {
            return std::nullopt;
        } else if (first == hash && *kind == type) {
            if (second < pool || second > p.size() || p.size() - second < size) return std::nullopt;
            return second;
        }
    }
    return std::nullopt;
}

constexpr std::size_t kString64Bytes = 64;
constexpr std::size_t kVector3Bytes = 12;

// The rows both ages share: hearts, magic, clothes.
void Common(std::vector<KitRow>& rows) {
    rows.push_back(Row("PlayerStatus.MaxLife", 12));
    rows.push_back(Row("PlayerStatus.Life", 12));
    rows.push_back(Row("PlayerStatus.MPMax", 0));
    rows.push_back(Row("PlayerStatus.MP", 0));
    for (const char* item : {"Obj_Armor_Child_Normal", "Armor_Adult_Normal", "Item_NormalBoot"}) {
        rows.push_back(Row((std::string("IsGet.") + item).c_str(), 1));
        rows.push_back(Row((std::string("PouchData.") + item + ".StockNum").c_str(), 1));
    }
}

void Owned(std::vector<KitRow>& rows, const char* item) {
    rows.push_back(Row((std::string("IsGet.") + item).c_str(), 1));
    rows.push_back(Row((std::string("PouchData.") + item + ".StockNum").c_str(), 1));
}

}  // namespace

KitTable DefaultKit() {
    KitTable t;
    Owned(t.child, "Weapon_Sword_Kokiri");
    Owned(t.child, "Weapon_Shield_Deku");
    Common(t.child);
    Owned(t.adult, "Weapon_Sword_Master");
    Owned(t.adult, "Weapon_Shield_Hylian");
    Common(t.adult);
    return t;
}

bool KitScope(const ItemFlag& f) {
    const std::string_view n = f.name;
    if (n.starts_with("DungeonInfo.") || n.starts_with("MiniGame_")) return false;   // maps, keys, floors; prizes
    if (f.rule == ItemRule::bits || f.rule == ItemRule::count) return false;         // floors, keys, tokens, pieces
    for (const std::string_view story : {"Melody_", "Medal_", "Item_Stone_", "Token_", "Heart_Piece", "ZeldaLetter",
                                         "Bottle_Letter"}) {
        if (Has(n, story)) return false;
    }
    return MirrorBases().count(Base(n)) == 0;   // the trade and quest items
}

std::uint32_t NotOwned(const ItemFlag& f) {
    static const std::uint32_t empty = flag_hash("Empty");   // a bottle with nothing in it (save_transfer row328_start)
    if (f.kind == FlagKind::uint32 && f.name.ends_with(".BottleItem")) return empty;
    return 0;
}

std::vector<save::OwnValue> KitValues(Age age, const KitTable& table) {
    const auto& rows = table.of(age);
    std::vector<save::OwnValue> out;
    for (const ItemFlag& f : coop::host::item_flags()) {
        if (!KitScope(f)) continue;
        const auto row = std::find_if(rows.begin(), rows.end(), [&](const KitRow& r) { return r.hash == f.hash; });
        out.push_back({f.hash, row != rows.end() ? row->value : NotOwned(f)});
    }
    return out;
}

std::optional<Place> ArenaPlace(std::uint8_t arena, Age age) {
    const CoopRogueArena::Row& row = CoopRogueArena::RowOf(arena);
    const std::string scene(CoopRogueArena::SceneOf(row, age == Age::adult));
    if (row.Circle()) return Place{scene, row.land};
    const auto start = row.start.empty() ? CoopTeleport::DefaultStart(scene) : std::optional<std::string>(row.start);
    const auto at = start ? CoopTeleport::StartPlace(scene, *start) : std::nullopt;
    if (!at) return std::nullopt;
    return Place{scene, {at->x, at->y, at->z}};
}

std::optional<Place> ReadPlace(std::span<const std::uint8_t> progress) {
    const auto banc = PoolAt(progress, kSaveTypeString64, kSaveBanc, kString64Bytes);
    const auto pos = PoolAt(progress, kSaveTypeVector3, kSavePos, kVector3Bytes);
    if (!banc || !pos) return std::nullopt;
    Place p;
    for (std::size_t i = 0; i < kString64Bytes && progress[*banc + i] != 0; ++i) {
        p.banc.push_back(static_cast<char>(progress[*banc + i]));
    }
    for (std::size_t i = 0; i < 3; ++i) p.pos[i] = std::bit_cast<float>(U32(progress, *pos + 4 * i));
    return p;
}

int PutPlace(std::vector<std::uint8_t>& progress, const Place& place) {
    if (place.banc.empty() || place.banc.size() + 1 > kString64Bytes) return 0;
    const auto banc = PoolAt(progress, kSaveTypeString64, kSaveBanc, kString64Bytes);
    const auto pos = PoolAt(progress, kSaveTypeVector3, kSavePos, kVector3Bytes);
    if (!banc || !pos) return 0;
    for (std::size_t i = 0; i < kString64Bytes; ++i) {
        progress[*banc + i] = i < place.banc.size() ? static_cast<std::uint8_t>(place.banc[i]) : 0;
    }
    int n = 1;
    const auto put_pos = [&](std::size_t at) {
        for (std::size_t i = 0; i < 3; ++i) PutU32(progress, at + 4 * i, std::bit_cast<std::uint32_t>(place.pos[i]));
        ++n;
    };
    put_pos(*pos);
    for (const std::uint32_t twin : kSavePosTwins) {
        if (const auto at = PoolAt(progress, kSaveTypeVector3, twin, kVector3Bytes)) put_pos(*at);
    }
    return n;
}

Wear WearOf(Age age) {
    return age == Age::adult ? Wear{"Weapon_Sword_Master", "Weapon_Shield_Hylian"}
                             : Wear{"Weapon_Sword_Kokiri", "Weapon_Shield_Deku"};
}

int PutAge(std::vector<std::uint8_t>& progress, Age age) {
    static const std::uint32_t childhood = flag_hash("Sequence_IsChildhood");
    static const std::uint32_t weapon = flag_hash("PlayerStatus.EquipWeapon");
    static const std::uint32_t shield = flag_hash("PlayerStatus.EquipShield");
    int n = 0;
    if (const auto at = save::save_value_at(progress, childhood, save::kSaveTypeBool)) {
        PutU32(progress, at->offset, age == Age::child ? 1u : 0u);
        ++n;
    }
    const Wear wear = WearOf(age);
    for (const auto& [hash, name] : {std::pair{weapon, wear.weapon}, std::pair{shield, wear.shield}}) {
        const auto at = PoolAt(progress, kSaveTypeString64, hash, kString64Bytes);
        if (!at) continue;
        for (std::size_t i = 0; i < kString64Bytes; ++i) {
            progress[*at + i] = i < name.size() ? static_cast<std::uint8_t>(name[i]) : 0;
        }
        ++n;
    }
    return n;
}

std::vector<std::uint8_t> kit(std::span<const std::uint8_t> progress, Age age, const KitTable& table, int* written,
                              const std::optional<Place>& place) {
    std::vector<std::uint8_t> out(progress.begin(), progress.end());
    const auto values = KitValues(age, table);
    const int n = save::put_values(out, values);
    if (written != nullptr) *written = n;
    PutAge(out, age);   // (build-trial-child-start-0144: the run's Link is the kit's age)
    if (place) PutPlace(out, *place);
    return out;
}

std::optional<save::SaveSlot> KitSlot(const save::SaveSlot& slot, Age age, const KitTable& table, int* written,
                                      const std::optional<Place>& place) {
    save::SaveSlot out = slot;
    for (auto& f : out.files) {
        if (f.name != save::kSlotFiles[0]) continue;
        f.bytes = kit(f.bytes, age, table, written, place);
        return out;
    }
    return std::nullopt;
}

std::uint64_t Fnv1a64(std::string_view name, std::span<const std::uint8_t> bytes) {
    std::uint64_t h = 0xcbf29ce484222325ull;
    const auto step = [&h](std::uint8_t b) {
        h ^= b;
        h *= 0x100000001b3ull;
    };
    for (const char c : name) step(static_cast<std::uint8_t>(c));
    step(0);   // (the name and the bytes apart: "ab"+"c" is not "a"+"bc")
    for (const std::uint8_t b : bytes) step(b);
    return h;
}

std::vector<FileHash> FolderHash(const std::filesystem::path& slot_dir) {
    std::vector<FileHash> out;
    for (const std::string_view name : save::kSlotFiles) {
        const auto path = slot_dir / std::string(name);
        std::FILE* f = std::fopen(path.string().c_str(), "rb");
        if (f == nullptr) continue;
        std::vector<std::uint8_t> bytes;
        std::uint8_t buf[65536];
        std::size_t got = 0;
        while ((got = std::fread(buf, 1, sizeof buf, f)) > 0) bytes.insert(bytes.end(), buf, buf + got);
        std::fclose(f);
        out.push_back({std::string(name), Fnv1a64(name, bytes)});
    }
    return out;
}

std::string MarkerText(const Marker& m) {
    std::string out = "trial-run 1\nslot " + m.slot_dir.string() + "\n";
    for (const auto& f : m.files) {
        char hex[17] = {};
        std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(f.hash));
        out += "file " + f.name + " " + hex + "\n";
    }
    return out;
}

std::optional<Marker> ParseMarker(std::string_view text) {
    Marker m;
    bool head = false, slot = false;
    while (!text.empty()) {
        const auto nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty()) continue;
        if (!head) {
            if (line != "trial-run 1") return std::nullopt;
            head = true;
        } else if (line.starts_with("slot ")) {
            if (slot) return std::nullopt;
            m.slot_dir = std::filesystem::path(std::string(line.substr(5)));
            slot = !m.slot_dir.empty();
        } else if (line.starts_with("file ")) {
            line.remove_prefix(5);
            const auto sp = line.find(' ');
            if (sp == std::string_view::npos) return std::nullopt;
            const std::string_view name = line.substr(0, sp), hex = line.substr(sp + 1);
            if (!save::slot_file(name) || hex.size() != 16) return std::nullopt;
            std::uint64_t h = 0;
            const auto r = std::from_chars(hex.data(), hex.data() + hex.size(), h, 16);
            if (r.ec != std::errc() || r.ptr != hex.data() + hex.size()) return std::nullopt;
            m.files.push_back({std::string(name), h});
        } else {
            return std::nullopt;
        }
    }
    if (!head || !slot) return std::nullopt;
    return m;
}

std::filesystem::path MarkerPath(const std::filesystem::path& own_dir) {
    std::filesystem::path p = save::own_dir_of(own_dir);
    const std::string name = p.filename().string();
    return p.parent_path() / (name + "-trial-run.txt");
}

Restored Compare(const std::vector<FileHash>& before, const std::vector<FileHash>& now) {
    Restored r;
    r.files = static_cast<int>(before.size());
    for (const auto& b : before) {
        const auto it = std::find_if(now.begin(), now.end(), [&](const FileHash& n) { return n.name == b.name; });
        if (it == now.end() || it->hash != b.hash) ++r.differ;
    }
    for (const auto& n : now) {
        const auto it = std::find_if(before.begin(), before.end(), [&](const FileHash& b) { return b.name == n.name; });
        if (it == before.end()) ++r.differ;
    }
    return r;
}

}  // namespace CoopRogue
