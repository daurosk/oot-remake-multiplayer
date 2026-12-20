// SPDX-License-Identifier: GPL-3.0-or-later
// coop_seed_gate.h: the offer for a join refused for the randomizer seed.
#include "coop_seed_gate.h"

#include <algorithm>
#include <cctype>

#include "coop/protocol/mod_world.hpp"
#include "coop_rando.h"

namespace CoopSeedGate {

namespace {

namespace proto = coop::protocol;

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

const proto::ModSetting* Value(const proto::JoinWorld& w, const char* key) {
    for (const proto::ModSetting& s : w.rando) {
        if (s.mod_id == proto::kRandoModId && s.key == key) return &s;
    }
    return nullptr;
}

std::string ValueOr(const proto::JoinWorld& w, const char* key, std::string fallback = {}) {
    const proto::ModSetting* s = Value(w, key);
    return s != nullptr ? s->value : fallback;
}

// "<name> <rest>", the name cut with "..." when the line would not fit (a nickname: up to 16 letters of up to 4 bytes).
std::string Named(const std::string& name, const std::string& rest) {
    const std::string tail = " " + rest;
    if (name.size() + tail.size() <= kLineBytes) return name + tail;
    return FitLine(name, kLineBytes > tail.size() ? kLineBytes - tail.size() : 0) + tail;
}

}  // namespace

Offer Plan(const proto::JoinWorld& world, const std::vector<proto::ModEntry>& mine, const std::string& own_release,
           const std::vector<std::string>& by_hand) {
    (void)mine;
    // A seed folder of OOTRR's own put in by hand (OOTRR-JS5B4LSQ beside the host's randomizer-JS5B4LSQ-...): co-op never
    // counts it, so it is said plainly, in the place of the blank line before Yes (the title's buttons are few).
    const auto hand_lines = [&](std::vector<std::string>& lines) {
        if (by_hand.empty()) return;
        if (!lines.empty() && lines.back().empty()) lines.pop_back();
        lines.insert(lines.begin() + 2, {FitLine("Your " + by_hand.front() + " (put in by hand)"),
                                         "does not count: Yes turns it off."});
    };
    Offer o;
    o.host_name = world.host_name.empty() ? std::string("the host") : world.host_name;
    const std::string host = o.host_name;
    const bool other_kit = !world.host_release.empty() && !own_release.empty() && world.host_release != own_release;

    // The host plays the base game: this game turns its randomizer and its seeds off.
    if (world.host_seeds.empty()) {
        o.action = Action::kTurnOff;
        o.title = host + " plays without the randomizer";
        o.lines = {Named(host, "is not using a randomizer."), "You'll need to turn yours off to join.",
                   "Then Squadala will need to restart.", "Is this okay?", ""};
        o.yes = "Yes";
        hand_lines(o.lines);
        return o;
    }

    const proto::ModEntry& seed = world.host_seeds.front();
    const std::string word = proto::seed_word_of(seed.id);
    const std::string hand = ValueOr(world, CoopRando::kHandSeedKey);
    std::string hand_hash, hand_folder;
    const bool hand_named = !hand.empty() && CoopRando::ParseHandSeed(hand, &hand_hash, &hand_folder) &&
                            Lower(hand_folder) == Lower(seed.id);
    const bool on = ValueOr(world, "on") == "1";

    o.seed = ValueOr(world, "seed");
    o.preset = ValueOr(world, "preset", "default");
    if (o.preset.empty()) o.preset = "default";
    o.settings = ValueOr(world, "settings");
    const std::string settings_string = CoopRando::SettingsString(o.settings);
    const std::string effective = settings_string.empty() ? o.preset : settings_string;
    o.folder = o.seed.empty() ? std::string() : CoopRando::FolderFor(o.seed, effective);
    const bool from_tab = on && !o.folder.empty() && Lower(o.folder) == Lower(seed.id);

    // A seed folder put in by hand on the host's PC (built outside the Mods tab): nothing here can build it.
    if (!from_tab && hand_named) {
        o.action = Action::kNone;
        o.title = host + " plays a seed made outside the game";
        o.lines = {Named(host, "is playing a hand-made seed."), "Ask the host for its seed folder, put it",
                   "in your mods folder, then restart.", ""};
        return o;
    }

    // Row 470: the host's game plays a seed, its randomizer is switched off (turned off since its start, or an older kit
    // whose Mods tab row was off): it sends no seed to build. The host turns it on or restarts.
    if (!from_tab && !on) {
        o.action = Action::kNone;
        o.title = host + "'s randomizer is switched off";
        o.lines = {"The host's game still plays a seed,", "but its Randomizer is off.",
                   "Ask the host to turn it on or restart,", "then join again.", ""};
        return o;
    }

        // The same folder with other files: built by another OOTRR (another kit), or a copy that changed.
    if (world.mismatch == proto::WorldMismatch::other_files) {
        o.action = Action::kNone;
        o.title = "Your copy of seed " + word + " is not the host's";
        o.lines = {"Your copy of the host's seed differs.", "Update to the host's Squadala version,"};
        o.lines.push_back(other_kit ? FitLine("(" + world.host_release + "), then join again.") : "then join again.");
        o.lines.push_back("");
        return o;
    }

    // The host's settings now make another seed than the one its game plays (changed after its start, before its
    // restart): building them would make a seed the host does not play.
    if (!from_tab) {
        o.action = Action::kNone;
        o.title = host + "'s randomizer settings changed";
        o.lines = {"The host's randomizer settings changed.", "Ask the host to restart Squadala,", "then join again.",
                   ""};
        return o;
    }

    o.action = Action::kBuild;
    o.title = host + " plays randomizer seed " + word;
    o.lines = {Named(host, "is playing a randomizer."), "You'll need to build the seed to join.",
               "This will take a minute or two.", "Then Squadala will need to restart.", "Is this okay?", ""};
    o.yes = "Yes";
    hand_lines(o.lines);
    return o;
}

std::string FitLine(const std::string& text, std::size_t n) {
    if (text.size() <= n) return text;
    std::size_t cut = n > 3 ? n - 3 : 0;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;   // (a whole letter)
    return text.substr(0, cut) + "...";
}

void FillSummary(Offer& offer, const CoopRandoSchema::Schema& schema, const CoopRandoSchema::Values& values) {
    const std::vector<const CoopRandoSchema::Setting*> changed = CoopRandoSchema::Changed(schema, values);
    if (const CoopRandoSchema::Preset* p = schema.FindPreset(CoopRandoSchema::MatchPreset(schema, values))) {
        offer.summary = p->name.empty() ? p->id : p->name;
    } else {
        offer.summary = changed.empty() ? std::string("Default") : "Custom (" + std::to_string(changed.size()) + " changed)";
    }
    offer.changed.clear();
    const CoopRandoSchema::Values now = CoopRandoSchema::Effective(schema, values);
    for (const CoopRandoSchema::Setting* s : changed) {
        offer.changed.push_back(s->label + ": " + CoopRandoSchema::ValueLabel(*s, now.at(s->id)));
    }
}

std::vector<std::string> WorkingLines(const Offer& offer) {
    // (phase 3: the string's words once this game's OOTRR read them; the string itself, cut, until then)
    const std::string settings = !offer.summary.empty() ? offer.summary
                                 : CoopRando::SettingsString(offer.settings).empty()
                                     ? offer.preset
                                     : CoopRando::SettingsString(offer.settings);
    return {FitLine("Seed: " + CoopRando::SeedWord(offer.seed)), FitLine("Settings: " + settings), ""};
}

std::vector<std::string> DoneLines(Action action) {
    return {action == Action::kTurnOff ? "Your randomizer has been turned off." : "The randomizer seed has been built.",
            "Squadala will now close.", "Relaunch 'Start Squadala.bat'", "Then attempt to join this server again.", ""};
}

std::string YesValue(Action action) {
    return action == Action::kTurnOff ? "Turn Randomizer Off" : action == Action::kBuild ? "Build the Seed" : "";
}

std::string AskHelp(Action action) {
    if (action == Action::kTurnOff) return "This will turn your randomizer off. Squadala will then need to restart.";
    if (action == Action::kBuild) {
        return "This will begin the seed building process. Please stay on this screen for a minute or two.";
    }
    return {};
}

std::string DoneHelp(const Offer& offer) {
    if (offer.action == Action::kTurnOff) {
        return "Your randomizer has been turned off. Squadala must now be relaunched for this change to take effect.";
    }
    const std::string before = "The seed ", after = " has been built, and will be active the next time you launch Squadala.";
    const std::size_t room = kHelpLetters - before.size() - after.size();
    return before + FitLine(CoopRando::SeedWord(offer.seed), room) + after;
}

std::vector<std::string> FailedLines(Action action) {
    return {action == Action::kTurnOff ? "Your randomizer could not be turned off." : "The seed could not be built.",
            "Squadala stays open: see the line below.", ""};
}

}  // namespace CoopSeedGate
