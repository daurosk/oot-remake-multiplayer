// SPDX-License-Identifier: GPL-3.0-or-later
//
// Row 307 (a character's puppet runs like a fast walk): where the game keeps Link's AS variables.
//
// The player's AS root (AS/Player_Child.root.asb, AS/Player_Adult.root.asb) chooses and blends its clips by AS
// variables. Its variable table (header word 14, u32 name offsets into the string pool) names them in groups: s32
// from 14 (CutComboPattern) to 57 (BGMLastPlayNote), f32 from 58 (LeftStickLength) to 157 (BGMPlayRate), bool from
// 158 (WeaponBurn) to 234, triggers 235 to 251, LinearVel 252 (read from the game's own file with
// tools/puppet_pack/asb_carry.py's pool reader, 2026-11-27). The 'Move' command's walk/run blend reads the stick and
// speed ones (LeftStickLength 58, LinearVelXZ 66, XZSpeed 112, IsDash 173). The player's own code writes them every
// frame; a puppet has no player code, so nothing writes them there. A Link puppet hides that under the pose copy
// (CoopPose); a Character Select character's puppet takes no pose copy and plays 'Move' at the sender's rate with the
// walk clip's weight: a walk played fast.
//
// Where those values sit in the AS controller was not found by reading `main` (no code reaches the names: the AS
// looks them up by index). This probe finds it in a run. It only reads, and is off unless
// LICHII_COOP_AS_VARS_PROBE=1. Every 100 ms it reads our own Link's AS controller ([[[[actor + 0x270] + 0x40] +
// 0x18] + 0x18], docs/puppet.md "Animation") and every block one or two pointers away from it, as floats, together
// with our Link's measured speed over the ground (its place, actor + 0x31c, between two reads). Every 5 s it logs the
// float words that follow the speed best (Pearson r over all reads so far), each by its path from the controller, so
// the same path can be read on a puppet; then each puppet's value at the best paths (a character's puppet should read
// 0 there while its player runs, if this is the cause). Log: `as-vars probe: ...`.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "coop/protocol/messages/player.hpp"

namespace CoopAsVars {

// A float word's place: from the controller, follow the pointer at hops[0] (and then at hops[1]), then + offset.
struct Spot {
    std::uint8_t depth = 0;  // 0: in the controller itself, 1 or 2: pointers followed
    std::array<std::uint16_t, 2> hops{};
    std::uint16_t offset = 0;
    bool operator==(const Spot&) const = default;
};

inline std::string SpotText(const Spot& s) {
    char buf[64];
    if (s.depth == 0) {
        std::snprintf(buf, sizeof(buf), "ctl:+0x%x", s.offset);
    } else if (s.depth == 1) {
        std::snprintf(buf, sizeof(buf), "ctl+0x%x>:+0x%x", s.hops[0], s.offset);
    } else {
        std::snprintf(buf, sizeof(buf), "ctl+0x%x>+0x%x>:+0x%x", s.hops[0], s.hops[1], s.offset);
    }
    return buf;
}

class Probe {
public:
    // Reads `size` bytes of guest memory at `address`; false when it is not mapped.
    using Read = std::function<bool(std::uint64_t address, void* out, std::size_t size)>;

    static constexpr std::size_t kControllerBytes = 0x800;
    static constexpr std::size_t kRegionBytes = 0x400;
    static constexpr std::size_t kHopScanBytes = 0x100;  // pointers taken from the first part of a depth-1 block
    static constexpr std::size_t kMaxRegions = 200;
    static constexpr std::uint64_t kEveryMs = 100;
    static constexpr std::uint64_t kReportMs = 5000;
    static constexpr std::size_t kTop = 12;
    static constexpr std::size_t kPuppetSpots = 6;
    static constexpr int kMaxLines = 400;
    static constexpr std::size_t kMinReads = 30;

    // Once a frame with our own Link's AS controller (0 when none) and place; `puppets` are (label, AS controller)
    // of the live puppets. Returns log lines (without the "as-vars probe: " head).
    std::vector<std::string> Look(const Read& read, std::uint64_t controller, const std::array<float, 3>& place,
                                  std::uint64_t now_ms,
                                  const std::vector<std::pair<std::string, std::uint64_t>>& puppets) {
        std::vector<std::string> out;
        if (controller == 0 || lines_ >= kMaxLines || (last_ms_ != 0 && now_ms - last_ms_ < kEveryMs)) {
            return out;
        }
        if (controller != controller_) {
            controller_ = controller;
            Map(read);
            stats_.assign(regions_.size() * kFloats, Stat{});
            have_place_ = false;
            Say(out, "our controller 0x" + Hex(controller) + ": " + std::to_string(regions_.size()) +
                         " blocks to read");
        }
        const std::uint64_t dt = last_ms_ == 0 ? 0 : now_ms - last_ms_;
        last_ms_ = now_ms;
        const bool moved = have_place_ && dt > 0 && dt < 1000;
        const float speed = moved ? std::hypot(place[0] - place_[0], place[2] - place_[2]) * 1000.0f /
                                        static_cast<float>(dt)
                                  : 0.0f;
        place_ = place;
        have_place_ = true;
        if (!moved || !std::isfinite(speed)) {
            return out;
        }
        ++reads_;
        speed_min_ = reads_ == 1 ? speed : std::min(speed_min_, speed);
        speed_max_ = reads_ == 1 ? speed : std::max(speed_max_, speed);
        speed_now_ = speed;
        std::array<float, kFloats> block{};
        for (std::size_t r = 0; r < regions_.size(); ++r) {
            const auto at = Resolve(read, controller, regions_[r]);
            if (!at || !read(*at, block.data(), kRegionBytes)) continue;
            for (std::size_t i = 0; i < kFloats; ++i) {
                const float x = block[i];
                if (!std::isfinite(x) || std::fabs(x) > 1e5f) continue;
                Stat& s = stats_[r * kFloats + i];
                const double dx = x;
                const double dy = speed;
                if (s.n == 0) s.min = s.max = x;
                s.min = std::min(s.min, x);
                s.max = std::max(s.max, x);
                s.now = x;
                ++s.n;
                s.sx += dx;
                s.sy += dy;
                s.sxx += dx * dx;
                s.syy += dy * dy;
                s.sxy += dx * dy;
            }
        }
        if (reads_ >= kMinReads && now_ms - report_ms_ >= kReportMs && speed_max_ - speed_min_ > 0.5f) {
            report_ms_ = now_ms;
            Report(read, out, puppets);
        }
        return out;
    }

    // For tests: the best spots of the last report.
    const std::vector<Spot>& Best() const { return best_; }

private:
    static constexpr std::size_t kFloats = kRegionBytes / 4;
    struct Stat {
        std::size_t n = 0;
        double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
        float min = 0, max = 0, now = 0;
    };

    static std::string Hex(std::uint64_t v) {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%llx", static_cast<unsigned long long>(v));
        return buf;
    }

    void Say(std::vector<std::string>& out, std::string line) {
        if (lines_ < kMaxLines) {
            ++lines_;
            out.push_back(std::move(line));
        }
    }

    static bool Pointer(const Read& read, std::uint64_t w) {
        std::uint64_t probe = 0;
        return w % 8 == 0 && w >= 0x10000000ull && read(w, &probe, sizeof(probe));
    }

    static std::optional<std::uint64_t> Resolve(const Read& read, std::uint64_t controller, const Spot& s) {
        std::uint64_t at = controller;
        for (std::uint8_t d = 0; d < s.depth; ++d) {
            std::uint64_t next = 0;
            if (!read(at + s.hops[d], &next, sizeof(next)) || !Pointer(read, next)) return std::nullopt;
            at = next;
        }
        return at;
    }

    void Map(const Read& read) {
        regions_.clear();
        regions_.push_back(Spot{});  // the controller's own first kRegionBytes
        std::vector<std::uint64_t> words(kControllerBytes / 8);
        if (!read(controller_, words.data(), kControllerBytes)) return;
        std::vector<Spot> first;
        for (std::size_t i = 0; i < words.size() && regions_.size() < kMaxRegions; ++i) {
            if (!Pointer(read, words[i])) continue;
            Spot s;
            s.depth = 1;
            s.hops[0] = static_cast<std::uint16_t>(i * 8);
            regions_.push_back(s);
            first.push_back(s);
        }
        for (const Spot& f : first) {
            const auto at = Resolve(read, controller_, f);
            std::vector<std::uint64_t> inner(kHopScanBytes / 8);
            if (!at || !read(*at, inner.data(), kHopScanBytes)) continue;
            for (std::size_t i = 0; i < inner.size() && regions_.size() < kMaxRegions; ++i) {
                if (!Pointer(read, inner[i])) continue;
                Spot s = f;
                s.depth = 2;
                s.hops[1] = static_cast<std::uint16_t>(i * 8);
                regions_.push_back(s);
            }
        }
    }

    void Report(const Read& read, std::vector<std::string>& out,
                const std::vector<std::pair<std::string, std::uint64_t>>& puppets) {
        struct Hit {
            double r;
            std::size_t at;
        };
        std::vector<Hit> hits;
        for (std::size_t k = 0; k < stats_.size(); ++k) {
            const Stat& s = stats_[k];
            if (s.n < kMinReads || s.max - s.min < 1e-3f) continue;
            const double n = static_cast<double>(s.n);
            const double vx = s.sxx - s.sx * s.sx / n;
            const double vy = s.syy - s.sy * s.sy / n;
            if (vx <= 1e-9 || vy <= 1e-9) continue;
            const double r = (s.sxy - s.sx * s.sy / n) / std::sqrt(vx * vy);
            if (std::fabs(r) >= 0.6) hits.push_back({r, k});
        }
        std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return std::fabs(a.r) > std::fabs(b.r); });
        char buf[200];
        std::snprintf(buf, sizeof(buf), "%zu reads, our speed now %.2f (%.2f to %.2f), %zu words with |r| >= 0.6",
                      reads_, speed_now_, speed_min_, speed_max_, hits.size());
        Say(out, buf);
        best_.clear();
        for (std::size_t j = 0; j < hits.size() && j < kTop; ++j) {
            const Stat& s = stats_[hits[j].at];
            Spot spot = regions_[hits[j].at / kFloats];
            spot.offset = static_cast<std::uint16_t>((hits[j].at % kFloats) * 4);
            best_.push_back(spot);
            std::snprintf(buf, sizeof(buf), "r=%.3f %s now %.3f (%.3f to %.3f)", hits[j].r, SpotText(spot).c_str(),
                          s.now, s.min, s.max);
            Say(out, buf);
        }
        for (const auto& [label, controller] : puppets) {
            if (controller == 0) continue;
            std::string line = label + ":";
            for (std::size_t j = 0; j < best_.size() && j < kPuppetSpots; ++j) {
                Spot base = best_[j];
                const std::uint16_t offset = base.offset;
                base.offset = 0;
                const auto at = Resolve(read, controller, base);
                float v = 0.0f;
                if (at && read(*at + offset, &v, sizeof(v))) {
                    std::snprintf(buf, sizeof(buf), " %s %.3f", SpotText(best_[j]).c_str(), v);
                } else {
                    std::snprintf(buf, sizeof(buf), " %s unread", SpotText(best_[j]).c_str());
                }
                line += buf;
            }
            Say(out, line);
        }
    }

    std::uint64_t controller_ = 0;
    std::vector<Spot> regions_;
    std::vector<Stat> stats_;
    std::vector<Spot> best_;
    std::array<float, 3> place_{};
    bool have_place_ = false;
    std::uint64_t last_ms_ = 0;
    std::uint64_t report_ms_ = 0;
    std::size_t reads_ = 0;
    float speed_min_ = 0, speed_max_ = 0, speed_now_ = 0;
    int lines_ = 0;
};


// The fix (the receiver's side). For a live Character Select character's puppet: the received AsVars (PLAYER_SAMPLE
// component 8) are written into the puppet's own AS with the game's own calls, as the player's code does for our
// Link (the AS instance: controller + 0x40; vtable main+0x4c29818, reports/puppet-run-307-5.md):
//   handle = AS->vt[0x2f8] (f32) / vt[0x300] (bool) (AS, &{const char* name})   once per name per AS (0x2e72e20)
//   AS->vt[0x80] (AS, handle, s0 value) / vt[0x88] (AS, handle, w2 bit)          a value that changed (0x2e7584c,
//                                                                                 0x2e763b0)
// A handle below 0 (the character's AS has no such name) is skipped. One call per step: the frame's call budget
// (Director kMaxCallsPerFrame) is shared.
inline constexpr std::uint64_t kControllerAs = 0x40;
inline constexpr std::uint64_t kVtF32Set = 0x80;
inline constexpr std::uint64_t kVtBoolSet = 0x88;
inline constexpr std::uint64_t kVtF32Handle = 0x2f8;
inline constexpr std::uint64_t kVtBoolHandle = 0x300;
// Row 324: the s32 ones (coop/host/as_vars.hpp as_addr: vt+0x70 set w1 handle w2 value, vt+0x2e8 name lookup).
// hold-c: these were vt+0x78 / vt+0x2f0, the slots of a variable kind the Player's AS has no names of, so every
// lookup gave -1 ('LiftableType handle -1 (not in this AS: skipped)') and a carrier's carry values were never written.
inline constexpr std::uint64_t kVtS32Set = 0x70;
inline constexpr std::uint64_t kVtS32Handle = 0x2e8;
// Variable i: the floats first, then the bools, then the s32 ones (row 324), then Move's other floats and bools
// (row 380) (coop::protocol::kAsVarFloatNames, kAsVarBools, kAsVarIntNames, kAsVarMoveFloatNames and
// kAsVarMoveBools, the one table).
inline constexpr std::size_t kFloatVars = coop::protocol::kAsVarFloatNames.size();
inline constexpr std::size_t kBoolVars = coop::protocol::kAsVarBools.size();
inline constexpr std::size_t kIntVars = coop::protocol::kAsVarIntNames.size();
inline constexpr std::size_t kMoveFloatVars = coop::protocol::kAsVarMoveFloatNames.size();
inline constexpr std::size_t kMoveBoolVars = coop::protocol::kAsVarMoveBools.size();
inline constexpr std::size_t kIntsAt = kFloatVars + kBoolVars;
inline constexpr std::size_t kMoveFloatsAt = kIntsAt + kIntVars;
inline constexpr std::size_t kMoveBoolsAt = kMoveFloatsAt + kMoveFloatVars;
inline constexpr std::size_t kVars = kMoveBoolsAt + kMoveBoolVars;
inline constexpr bool IsInt(std::size_t i) { return i >= kIntsAt && i < kMoveFloatsAt; }
inline constexpr bool IsMove(std::size_t i) { return i >= kMoveFloatsAt; }
// carry-walk-fable-4: LiftableType and UsingItem, the two variables written on a real Player that holds a thing for
// its player (Writer::Next carry_only), always as SAMPLED on its player's own game, never a value of ours: every
// 'Wait' path to a carry pose passes a UsingItem switch and a LiftableType switch (coord reports/asb-walk/lt.out.txt).
// Row 501 (design-fix-501 F4): WeaponType and EquipShield are the other two switches of the 'CommonUpper' tree on
// the way to Pose_<Type> (WeaponType at its default case, EquipShield FALSE): left as the real Player's own, a sword or
// shield of its own that counts as out sends the left arm to the weapon branch ("the bomb in the right hand"). Both
// are carry variables now, as sampled. EquipShield only ever inside a carry (IsCarryOnlyVar: review-0140-o R1).
inline constexpr std::size_t kLiftableTypeVar = kIntsAt + 1;
inline constexpr std::size_t kUsingItemVar = kIntsAt + 2;
inline constexpr std::size_t kWeaponTypeVar = kIntsAt + 3;
inline constexpr std::size_t kEquipShieldVar = kMoveBoolsAt + 7;
// LiftableType's 'nothing held' value (the AS file's own case 8: coord reports/carry-walk-fable-4.md; owner d73f8dbf1
// B 31600: what its player's game samples once a carry is over).
inline constexpr std::int32_t kLiftableNothing = 8;
inline constexpr bool IsCarryVar(std::size_t i) {
    return i == kLiftableTypeVar || i == kUsingItemVar || i == kWeaponTypeVar || i == kEquipShieldVar;
}
// Row 501 (review-0140-o R1): written only while a real Player holds a thing for its player, never by the general
// writer (a character's puppet) nor after the carry: the wire bit has no 'unsent' (an older sender's 0 = false), and
// false outside a carry would put away every copy's shield.
inline constexpr bool IsCarryOnlyVar(std::size_t i) { return i == kEquipShieldVar; }
inline constexpr bool IsBool(std::size_t i) {
    return (i >= kFloatVars && i < kIntsAt) || (i >= kMoveBoolsAt && i < kVars);
}
inline constexpr std::string_view NameOf(std::size_t i) {
    return i >= kMoveBoolsAt    ? coop::protocol::kAsVarMoveBools[i - kMoveBoolsAt]
           : i >= kMoveFloatsAt ? coop::protocol::kAsVarMoveFloatNames[i - kMoveFloatsAt]
           : IsInt(i)           ? coop::protocol::kAsVarIntNames[i - kIntsAt]
           : IsBool(i)          ? coop::protocol::kAsVarBools[i - kFloatVars].name
                                : coop::protocol::kAsVarFloatNames[i];
}
static_assert(NameOf(kLiftableTypeVar) == "LiftableType" && NameOf(kUsingItemVar) == "UsingItem");
static_assert(NameOf(kWeaponTypeVar) == "WeaponType" && NameOf(kEquipShieldVar) == "EquipShield" &&
              kEquipShieldVar + 1 == kVars && IsBool(kEquipShieldVar));
inline constexpr std::uint64_t HandleSlot(std::size_t i) {
    return IsInt(i) ? kVtS32Handle : IsBool(i) ? kVtBoolHandle : kVtF32Handle;
}
inline constexpr std::uint64_t SetSlot(std::size_t i) { return IsInt(i) ? kVtS32Set : IsBool(i) ? kVtBoolSet : kVtF32Set; }
// Room in the puppet's block (CoopPuppet::block, 0x180 to 0x1a8 is free: after kNameText, before kPlayRequest).
namespace block {
inline constexpr std::uint64_t kNameText = 0x180;  // 0x20 bytes: the name being looked up
inline constexpr std::uint64_t kNameTextCapacity = 0x20;
inline constexpr std::uint64_t kNamePtr = 0x1a0;   // 8 bytes: its address (the call's x1 points here)
}  // namespace block
// Every name fits the block's name text with its NUL (Writer::Next writes it there for the lookup).
inline constexpr bool NamesFit() {
    for (std::size_t i = 0; i < kVars; ++i) {
        if (NameOf(i).size() >= block::kNameTextCapacity) return false;
    }
    return true;
}
static_assert(NamesFit(), "an AS variable name is longer than the puppet block's name text");

// One game call to make (Director turns it into a Call).
struct Ask {
    std::uint64_t function = 0;
    std::uint64_t x0 = 0, x1 = 0, x2 = 0;
    float s0 = 0.0f;
};

class Writer {
public:
    using Read = Probe::Read;
    using Write = std::function<bool(std::uint64_t address, const void* in, std::size_t size)>;
    static constexpr std::int32_t kUnknown = -2;
    static constexpr int kPerFrame = 2;  // calls a puppet's variables may take in one game frame

    // The puppet's AS (actor + 0x270 > +0x40 > +0x18 > +0x18 > +0x40, as our Link's); 0 when a step reads nothing.
    static std::uint64_t AsOf(const Read& read, std::uint64_t actor) {
        std::uint64_t p = actor;
        constexpr std::array<std::uint64_t, 5> kWalk{0x270, 0x40, 0x18, 0x18, kControllerAs};
        for (const std::uint64_t off : kWalk) {
            std::uint64_t next = 0;
            if (p == 0 || !read(p + off, &next, sizeof next)) return 0;
            p = next;
        }
        return p;
    }

    // The next call for this puppet, or nothing. `wanted`: the newest received values (nothing: an older sender).
    // `frame`: the game frame's number (or time); at most kPerFrame calls are given in one.
    std::optional<Ask> Next(const Read& read, const Write& write, std::uint64_t actor, std::uint64_t block_at,
                            const std::optional<coop::protocol::AsVars>& wanted, std::uint64_t frame,
                            bool carry_only = false, bool in_carry = false) {
        asking_ = -1;
        setting_ = -1;
        if (frame != frame_) {
            frame_ = frame;
            calls_ = 0;
        }
        if (calls_ >= kPerFrame || !wanted || actor == 0 || block_at == 0) return std::nullopt;
        const std::uint64_t as = AsOf(read, actor);
        std::uint64_t vt = 0;
        if (as == 0 || !read(as, &vt, sizeof vt) || vt == 0) return std::nullopt;
        if (as != as_) {  // a new AS (a new actor, a swap): its names are looked up again, every value written
            as_ = as;
            handle_.fill(kUnknown);
            written_.fill(false);
        }
        for (std::size_t i = 0; i < kVars; ++i) {
            if (handle_[i] != kUnknown || (carry_only && !IsCarryVar(i))) continue;
            if (!carry_only && IsCarryOnlyVar(i)) continue;  // row 501 R1: never a character puppet's
            std::uint64_t fn = 0;
            if (!read(vt + HandleSlot(i), &fn, sizeof fn) || fn == 0) return std::nullopt;
            std::array<char, block::kNameTextCapacity> text{};
            const std::string_view name = NameOf(i);
            static_assert(sizeof("IsLeftStickInput") <= block::kNameTextCapacity);
            if (name.size() >= text.size()) return std::nullopt;
            std::memcpy(text.data(), name.data(), name.size());
            const std::uint64_t text_at = block_at + block::kNameText;
            if (!write(text_at, text.data(), text.size()) || !write(block_at + block::kNamePtr, &text_at, 8)) {
                return std::nullopt;
            }
            asking_ = static_cast<int>(i);
            ++calls_;
            return Ask{fn, as, block_at + block::kNamePtr, 0, 0.0f};
        }
        for (std::size_t k = 0; k < kVars; ++k) {
            const std::size_t i = (next_ + k) % kVars;
            if (handle_[i] < 0 || !Has(*wanted, i)) continue;  // row 324: an older sender sends no s32 ones
            if (carry_only && !IsCarryVar(i)) continue;
            if (IsCarryOnlyVar(i) && !(carry_only && in_carry)) continue;  // row 501 R1
            const float v = Value(*wanted, i);
            if (written_[i] && value_[i] == v) continue;
            std::uint64_t fn = 0;
            if (!read(vt + SetSlot(i), &fn, sizeof fn) || fn == 0) return std::nullopt;
            next_ = (i + 1) % kVars;
            setting_ = static_cast<int>(i);
            setting_value_ = v;
            ++calls_;
            const auto h = static_cast<std::uint64_t>(static_cast<std::uint32_t>(handle_[i]));
            if (IsInt(i)) {
                return Ask{fn, as, h, static_cast<std::uint32_t>(static_cast<std::int32_t>(v)), 0.0f};
            }
            if (IsBool(i)) return Ask{fn, as, h, v != 0.0f ? 1u : 0u, 0.0f};
            return Ask{fn, as, h, 0, v};
        }
        return std::nullopt;
    }

    // The call Next gave has run; `result` its x0 (w0: the handle of a lookup). A line to log, or "".
    std::string Finish(std::uint64_t result) {
        std::string line;
        if (asking_ >= 0) {
            const auto h = static_cast<std::int32_t>(static_cast<std::uint32_t>(result));
            const auto i = static_cast<std::size_t>(asking_);
            handle_[i] = h < 0 ? -1 : h;
            line = std::string("AS variable '") + std::string(NameOf(i)) + "' handle " + std::to_string(h) +
                   (h < 0 ? " (not in this AS: skipped)" : "");
        } else if (setting_ >= 0) {
            written_[static_cast<std::size_t>(setting_)] = true;
            value_[static_cast<std::size_t>(setting_)] = setting_value_;
        }
        asking_ = -1;
        setting_ = -1;
        return line;
    }

    std::int32_t Handle(std::size_t i) const { return handle_[i]; }
    // carry-walk-fable-4 (review carry-design-a): the carry variables count as not written, so the next Next writes
    // them again though the wanted value did not change (a real Player's own code may have put its own back).
    void ReassertCarry() {
        for (std::size_t i = 0; i < kVars; ++i) {
            if (IsCarryVar(i)) written_[i] = false;
        }
    }
    // carry-leftovers-0131: every carry variable this AS has is written with `wanted`'s value (nothing left for Next).
    // (Row 501: after the carry, so not EquipShield: it is never written then.)
    bool CarryWritten(const coop::protocol::AsVars& wanted) const {
        for (std::size_t i = 0; i < kVars; ++i) {
            if (!IsCarryVar(i) || IsCarryOnlyVar(i) || !Has(wanted, i)) continue;
            if (handle_[i] == kUnknown) return false;
            if (handle_[i] >= 0 && (!written_[i] || value_[i] != Value(wanted, i))) return false;
        }
        return true;
    }

    static std::array<std::int32_t, kVars> Unknown() {
        std::array<std::int32_t, kVars> a{};
        a.fill(kUnknown);
        return a;
    }

    // Row 324: the s32 ones only when the sender sent them; row 380: Move's others the same.
    static bool Has(const coop::protocol::AsVars& v, std::size_t i) {
        if (IsInt(i)) return v.ints.has_value() && (*v.ints)[i - kIntsAt] != coop::protocol::kAsVarIntUnsent;
        return !IsMove(i) || v.move.has_value();
    }

    static float Value(const coop::protocol::AsVars& v, std::size_t i) {
        if (i >= kMoveBoolsAt) {
            return v.move && (v.move->bits & (1u << (i - kMoveBoolsAt))) != 0 ? 1.0f : 0.0f;
        }
        if (i >= kMoveFloatsAt) {
            return v.move ? v.move->f[i - kMoveFloatsAt] : 0.0f;
        }
        if (IsInt(i)) {
            return v.ints ? static_cast<float>((*v.ints)[i - kIntsAt]) : 0.0f;
        }
        switch (i) {
        case 0: return v.left_stick_length;
        case 1: return v.linear_vel_xz;
        case 2: return v.xz_speed;
        default: return (v.bits & coop::protocol::kAsVarBools[i - kFloatVars].bit) != 0 ? 1.0f : 0.0f;
        }
    }

private:
    std::uint64_t as_ = 0;
    std::array<std::int32_t, kVars> handle_ = Unknown();
    std::array<bool, kVars> written_{};
    std::array<float, kVars> value_{};
    std::size_t next_ = 0;
    int asking_ = -1;
    int setting_ = -1;
    float setting_value_ = 0.0f;
    std::uint64_t frame_ = ~0ull;
    int calls_ = 0;
};

}  // namespace CoopAsVars
