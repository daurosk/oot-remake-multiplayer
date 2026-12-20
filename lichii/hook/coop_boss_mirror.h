// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// design-150-darklink-mirror-0141 (row #150): Dark Link mirrors the Link of the game he runs in. Every game's copy
// runs its own AI, body, animation and place for the whole fight (CoopBossNative::Table: Entry::mirror), so each
// player meets their own Dark Link copying THEM; the object owner stays the one judge of his life (held life, hits
// sent whole) and his death releases every copy's held life (one death, one IsDeathEventPlay). Kill switch:
// LICHII_COOP_DARKLINK_MIRROR=0 (read once) = the code before: every copy plays the owner's mirror.
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace CoopBossMirror {

inline constexpr std::string_view kBoss = "Enemy_MiddleBoss_DarkLink";

// The mirror boss's body or one of its parts (Enemy_MiddleBoss_DarkLink_EffectLocater).
constexpr bool MirrorsOwnLink(std::string_view name) {
    return name == kBoss || (name.size() > kBoss.size() && name.substr(0, kBoss.size()) == kBoss &&
                             name[kBoss.size()] == '_');
}

// LICHII_COOP_DARKLINK_MIRROR's text: on unless "0".
constexpr bool MirrorSwitch(std::string_view value) { return value != "0"; }

// design-150-darklink-mirror-0141 phase 2 (build-boss-rooms-0144): an unfit Link's own Dark Link (our Link downed,
// or played as an enemy form). Guess (owner 12-08 rule): his AI copies our Link from its Player* keys, which the
// downed Link's "unseen" does not hide, so he goes on attacking a Link who can not fight back. While our Link is unfit
// his slot 0 is held in what it plays by the copy gate (CoopCopyGate, nothing passes): his own swings do not play;
// nothing of the owner's is put in (no snap, issue 238), and he takes up his own AI from his own body when we are fit
// again. LICHII_COOP_DARKLINK_UNFIT_GATE=0: never held (only the log). The log answers the guess either way:
// "dark link mirror: our Link unfit (<why>): copy attacks? yes" (the gate is needed) or "... no" at fit again.
constexpr bool UnfitGateSwitch(std::string_view value) { return value != "0"; }

class UnfitWatch {
public:
    // One step of one mirror copy: `why` our Link's unfitness ("" fit, "downed", "form"), `attacking` its current
    // action verb's Attack attribute in our game (nothing: not read). Returns the lines to log (without "coop: ").
    std::vector<std::string> Step(std::string_view why, std::optional<bool> attacking, bool gate_on) {
        std::vector<std::string> out;
        if (why.empty()) {
            if (!why_.empty()) {
                if (!attack_said_) {
                    out.push_back("dark link mirror: our Link unfit (" + why_ + "): copy attacks? no");
                }
                if (gated_) {
                    out.push_back("dark link mirror: our Link fit again: own AI");
                }
            }
            why_.clear();
            gated_ = false;
            attack_said_ = false;
            return out;
        }
        if (why_ != why) {
            why_ = std::string(why);
            attack_said_ = false;
            if (!guess_said_) {
                guess_said_ = true;  // (the owner's 12-08 guess rule: one line, once per fight)
                out.push_back("dark link mirror guess: his AI swings at an unfit Link (it copies the Player* keys, which "
                              "the downed Link's unseen does not hide): confirmed by '... copy attacks? yes', "
                              "overturned by '... copy attacks? no' (then LICHII_COOP_DARKLINK_UNFIT_GATE=0)");
            }
            if (gate_on && !gated_) {
                gated_ = true;
                out.push_back("dark link mirror: our Link unfit (" + why_ + "): gated idle");
            }
        }
        if (attacking == true && !attack_said_) {
            attack_said_ = true;
            out.push_back("dark link mirror: our Link unfit (" + why_ + "): copy attacks? yes");
        }
        return out;
    }
    bool Gated() const { return gated_; }

private:
    std::string why_;
    bool gated_ = false;
    bool attack_said_ = false;
    bool guess_said_ = false;
};

} // namespace CoopBossMirror
