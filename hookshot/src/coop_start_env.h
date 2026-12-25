// SPDX-License-Identifier: GPL-3.0-or-later
// The switches this game made variables of itself (fix-solo-sweep-rest-0152).
//
// On Longshot 4 the kit's start exports no coop-options.ini switch: the module makes them variables of its own process
// (CoopTitle::ApplyKitOptions, CoopFiles::SetCoopEnvironment). Restart from the game's menu starts the kit's start file
// with this process's environment, and a variable that is set wins over coop-options.ini: a setting changed since (the
// controller always; the others while in a co-op game) came back with its old value. So the restart leaves them out and
// the new game reads the file, as at a double-click. A variable that was set before (the player's, a launcher's) stays.
#ifndef COOP_START_ENV_H
#define COOP_START_ENV_H

#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>

namespace CoopStartEnv {

using Value = std::optional<std::string>;   // (nothing: not set)

class Own {
public:
    // Before a switch is set, the first time: whether it was set already (then it is not ours).
    void Note(const std::string& name, bool was_set) {
        const std::lock_guard lock(mutex_);
        if (seen_.insert(name).second && !was_set) ours_.insert(name);
    }

    // The player changed this switch in the game and saved it: it is ours from now on, so the file's value counts, also
    // after a restart, whatever a launcher gave it at the start.
    void Take(const std::string& name) {
        const std::lock_guard lock(mutex_);
        seen_.insert(name);
        ours_.insert(name);
        given_.erase(name);
    }

    // The same with no options file to keep it: `value` ("": the default) counts for this run, as a launcher's.
    void Keep(const std::string& name, const std::string& value) {
        const std::lock_guard lock(mutex_);
        seen_.insert(name);
        ours_.erase(name);
        given_[name] = value;
    }

    // The value a launcher (or a test) gave this switch before the game started; nothing when it is one we set. Kept as
    // first read (ReadOptions at the module's start): Host and Save then set the variable from the menu, where a default
    // is no variable at all, so a launcher's LICHII_COOP_CHEATS=0 was gone and the file's 1 came back.
    template <class Get>
    Value Launched(const std::string& name, Get get) {
        const std::lock_guard lock(mutex_);
        if (ours_.count(name) != 0) return Value{};
        if (const auto it = given_.find(name); it != given_.end()) return it->second;
        const Value v = get(name);
        if (v && !v->empty()) given_[name] = *v;
        return v;
    }

    // take() with none of our switches set and a launcher's as it gave them; then each as it was (the game goes on when
    // the restart fails).
    template <class Get, class Set, class Take>
    auto Without(Get get, Set set, Take take) {
        const std::lock_guard lock(mutex_);
        std::map<std::string, Value> now;
        for (const auto& name : ours_) {
            now[name] = get(name);
            set(name, Value{});
        }
        for (const auto& [name, value] : given_) {
            now[name] = get(name);
            set(name, value.empty() ? Value{} : Value{value});
        }
        auto out = take();
        for (const auto& [name, value] : now) set(name, value);
        return out;
    }

private:
    std::mutex mutex_;
    std::set<std::string> seen_, ours_;
    std::map<std::string, std::string> given_;   // (never one of ours_)
};

inline Own& TheOwn() {
    static Own own;
    return own;
}

}  // namespace CoopStartEnv

#endif
