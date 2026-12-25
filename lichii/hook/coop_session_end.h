#pragma once
// What CoopHook::OnFrame runs each frame, and the ended session's one last frame (coop_hook.cpp). Header only, so
// the unit tests hold it.
#include <cstdint>
#include <optional>
#include <utility>

namespace CoopSessionEnd {

// The frame's path: a session's frame; solo (LocalFrameOff, the game's own state mended); or, with a code mod
// (issue 136), solo reading only (the Customize picture), nothing written to the game.
enum class Path { session, solo, read_only };
constexpr Path PathOf(bool session, bool refused) {
    return refused ? Path::read_only : session ? Path::session : Path::solo;
}

// A menu leave (End, on the menu's thread) clears the session first and keeps the stopped one a moment later. Every
// part forgets the session on a frame that is not connected, as on a drop, so the ended session gets one such frame,
// once it is kept (its client stopped). Never with a code mod (that frame writes to the game). The frame's thread.
template <class Session>
class LastFrame {
public:
    struct Change {
        bool started = false;
        bool ended = false;
    };
    // This frame's session (none: no session).
    Change Note(Session* now) {
        Change c;
        if (now != nullptr) {
            seen_ = now;
            due_ = nullptr;
        }
        if ((now != nullptr) != had_) {
            had_ = now != nullptr;
            (had_ ? c.started : c.ended) = true;
            if (!had_) {
                due_ = seen_;
            }
        }
        return c;
    }
    // The session to give its last frame now, or none: `kept` is the last one End kept.
    Session* Take(Session* kept, bool refused) {
        if (due_ != nullptr && !refused && kept == due_) {
            return std::exchange(due_, nullptr);
        }
        return nullptr;
    }

private:
    bool had_ = false;
    Session* seen_ = nullptr;
    Session* due_ = nullptr;
};

// After the ended session's last frame: what co-op still holds on our Link (down, watching, the shield after a revive,
// an enemy form, a possession) takes more than one frame to let go. Solo steps those parts until all of it has been
// clean for kCleanMs. Never on without a session before it. The frame's thread.
class CleanUp {
public:
    static constexpr std::uint64_t kCleanMs = 1000;
    void Start() { on_ = true, clean_since_.reset(); }
    void Stop() { on_ = false; }
    bool On() const { return on_; }
    void Step(bool clean, std::uint64_t now_ms) {
        if (!clean) {
            clean_since_.reset();
        } else if (!clean_since_) {
            clean_since_ = now_ms;
        } else if (now_ms - *clean_since_ >= kCleanMs) {
            on_ = false;
        }
    }

private:
    bool on_ = false;
    std::optional<std::uint64_t> clean_since_;
};

// rca-mp-tab-after-host-left-0144: the parts are told `disconnected` exactly once for every way a welcomed session
// ends. The client tells a lost link itself; a REFUSED after the welcome (the host ended it, kicked, banned) and an
// own Leave are told by the network thread's end (Run), which used to tell them only while still connected, so after a
// REFUSED nothing was told (the pause-world and Heroes vs Villains modes stayed in force in solo). Network thread only.
class LeaveTold {
public:
    enum class Seen { welcomed, refused, disconnected, other };   // (reconnected is welcomed)
    void Note(Seen s) {
        if (s == Seen::welcomed) {
            owed_ = true, refused_ = false;
        } else if (s == Seen::disconnected) {
            owed_ = false;
        } else if (s == Seen::refused) {
            refused_ = true;
        }
    }
    struct End {
        bool tell = false;            // tell the parts `disconnected` now
        bool after_refused = false;   // after a REFUSED: the Lobby keeps the refusal it was told (the menu's note)
    };
    // The session's end (Run's end, after the client's last events): once.
    End Take() {
        End e{owed_, owed_ && refused_};
        owed_ = refused_ = false;
        return e;
    }

private:
    bool owed_ = false;     // welcomed, and no `disconnected` told since
    bool refused_ = false;  // a REFUSED came since the welcome
};

}  // namespace CoopSessionEnd
