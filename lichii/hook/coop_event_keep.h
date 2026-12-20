// Starts that must not be lost (fix-event-start-lost-0143): a gimmick event or shared story cutscene our game
// starts while the client is not connected (a short reconnect) is kept and sent once we are back, if it still runs;
// and the network thread's queues of other players' starts keep the newest per name, counting what they drop.
// Pure, no emulator code (tests/lichii/event_keep_test.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopEventKeep {

// A kept start older than this is never sent: a gimmick cutscene (the Deku Tree's platform, Jabu-Jabu's water)
// lasts a few seconds and the other side joins a start only while it runs, so 20 s covers a short reconnect
// (the rejoin token, a few seconds) and nothing stale goes out after a long one.
inline constexpr std::uint64_t kMaxAgeUs = 20'000'000;
inline constexpr std::size_t kMaxKept = 4;  // scenes; one start each (the newest)

struct Kept {
    std::string scene;
    std::string name;
    std::uint64_t at_us = 0;
    bool ran = false;  // our game was seen running an event since the start
};

enum class Drop { over, too_old, scene_left };

inline const char* DropText(Drop why) {
    switch (why) {
    case Drop::over: return "its event is over";
    case Drop::too_old: return "older than 20 s";
    case Drop::scene_left: return "we left its scene";
    }
    return "";
}

// fix-event-start-not-kept-0144: where our session is when a start of ours is not sent. joining: Host/Join still
// connecting before this session's first WELCOME; reconnecting: welcomed once and connecting again; out: no session
// (co-op idle, stopped, refused).
enum class Link { connected, joining, reconnecting, out };
// Why the client said no (coop::net::SendRefusal, same order; the hook maps it).
enum class Refusal { none, not_connected, check, switched_off, over_budget, link };

struct Verdict {
    bool keep = false;  // kept and sent once it can (Keeper rules)
    bool warn = false;  // a refusal only a bug of ours makes: logged as a warning
    std::string reason;  // why, for any "not sent" line: "joining", "not in a room: stopped", ...
    std::string text;    // the start's line: "not sent (<reason>)" plus what happens to it
};

// A start of ours that send() refused: kept only for a passing reason (a join or reconnect under way, a link error or
// the send cap while connected); never with no session, nor when our own check or its sync switch refused it.
inline Verdict NotSent(Link link, Refusal why, std::string_view state, std::string_view check_error) {
    Verdict v;
    switch (link) {
    case Link::reconnecting:
        v.keep = true;
        v.reason = "reconnecting";
        v.text = "not sent (reconnecting): kept until we are back";  // fix-event-start-lost-0143's line, unchanged
        return v;
    case Link::joining:
        v.keep = true;
        v.reason = "joining";
        v.text = "not sent (joining: kept until we are in)";
        return v;
    case Link::out:
        v.reason = "not in a room: " + std::string(state);
        break;
    case Link::connected:
        switch (why) {
        case Refusal::check:
            v.warn = true;
            v.reason = "our own check refused it: " + std::string(check_error);
            break;
        case Refusal::switched_off:
            v.reason = "its sync switch is off";
            break;
        case Refusal::over_budget:
            v.keep = true;
            v.reason = "over the send cap";
            break;
        default:  // link (or a state change between the send and this read): passing
            v.keep = true;
            v.reason = "link error";
            break;
        }
        break;
    }
    v.text = "not sent (" + v.reason + ")" + (v.keep ? ": kept" : "");
    return v;
}

// Starts our game made that could not be sent (not connected). Game frame only.
class Keeper {
public:
    // The newest start per scene, at most kMaxKept scenes (the oldest goes).
    void Keep(std::string scene, std::string name, std::uint64_t now_us, bool running) {
        std::erase_if(kept_, [&](const Kept& k) { return k.scene == scene; });
        if (kept_.size() >= kMaxKept) {
            kept_.erase(kept_.begin());
        }
        kept_.push_back(Kept{std::move(scene), std::move(name), now_us, running});
    }
    // Once a frame: "scene" ours now ("" while loading: nothing is dropped for it), "running" our game runs an event.
    // A kept start that is over (its event ran and ended), too old or of another scene goes to dropped(kept, why);
    // one still running in our scene is offered to send(kept), which says whether it went out (false: still not
    // connected, kept for a later frame).
    template <typename Send, typename Dropped>
    void Frame(const std::string& scene, bool running, std::uint64_t now_us, Send&& send, Dropped&& dropped) {
        for (auto it = kept_.begin(); it != kept_.end();) {
            it->ran = it->ran || running;
            const bool old = now_us > it->at_us && now_us - it->at_us > kMaxAgeUs;
            if (!scene.empty() && it->scene != scene) {
                dropped(*it, Drop::scene_left);
            } else if (it->ran && !running) {
                dropped(*it, Drop::over);
            } else if (old) {
                dropped(*it, Drop::too_old);
            } else if (!(running && it->scene == scene && send(*it))) {
                ++it;  // not running yet, a load, or still not connected
                continue;
            }
            it = kept_.erase(it);
        }
    }
    void Clear() { kept_.clear(); }
    bool Empty() const { return kept_.empty(); }
    std::size_t Size() const { return kept_.size(); }

private:
    std::vector<Kept> kept_;
};

// The drops of one bounded queue, logged once per burst: Dropped() is true on a burst's first drop; Drained() (the
// frame took the queue) gives the burst's count and starts a new burst.
class BurstDrops {
public:
    bool Dropped() { return ++count_ == 1; }
    std::uint64_t Drained() { return std::exchange(count_, 0); }

private:
    std::uint64_t count_ = 0;
};

// Push "item" onto "queue" (at most "cap" entries): an older entry same(old, item) is replaced (its newer start
// supersedes it: not a loss); a full queue loses its oldest entry. True when an entry was lost.
template <typename T, typename Same>
bool PushNewest(std::vector<T>& queue, T item, std::size_t cap, Same&& same) {
    std::erase_if(queue, [&](const T& old) { return same(old, item); });
    queue.push_back(std::move(item));
    if (queue.size() > cap) {
        queue.erase(queue.begin());
        return true;
    }
    return false;
}

}  // namespace CoopEventKeep
