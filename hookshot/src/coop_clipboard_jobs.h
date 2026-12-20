// SPDX-License-Identifier: GPL-3.0-or-later
// The clipboard's own thread, on Windows and Linux (row 565, row 236's rule): a copy or a paste never runs on the
// game's thread or under the Multiplayer tab's lock (coop_pause.cpp g_mutex). On Windows OpenClipboard fails while
// another program holds the clipboard (the chat program the code was just copied in, a clipboard manager), and the
// read's retries held the menu's lock ~200 ms in NativeInput ("the menu's lock held 202 ms"); on Linux the tools
// (wl-paste, xclip, xsel) take up to 2 s. Jobs run one at a time, in the order given; the result is taken later with
// Take(ticket) (coop_pause.cpp Delivered, on Tick), and the page that asked checks it is still the one shown.
#pragma once

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>

namespace CoopClipboard {

// A job's result. Copy: `ok`. Paste: `text` (nothing: no clipboard could be read), `ok` when there is text.
struct Done {
    bool ok = false;
    std::optional<std::string> text;
    // A Linux copy: the way that took it, for the log ("SDL's clipboard", "a clipboard tool"); "" none (and Windows).
    const char* way = "";
    // A Linux copy none took: why, each way's answer, for the log ("no clipboard tool (wl-copy, xclip, xsel); SDL
    // refused: <SDL_GetError>"); "" when it was taken (and Windows). Fixed words and SDL's own text: never the copied text.
    std::string why;
};

class Jobs {
public:
    Jobs() = default;
    Jobs(const Jobs&) = delete;
    Jobs& operator=(const Jobs&) = delete;

    // Queues `job` on the clipboard's thread (started with the first job) and returns at once. `keep` false: nobody
    // asks, the result is not kept. A job that throws gives Done{} (a failed copy, an unread clipboard).
    std::uint64_t Add(std::function<Done()> job, bool keep = true) {
        std::lock_guard lock(state_->mutex);
        const std::uint64_t ticket = ++state_->last;
        state_->jobs.push_back(Job{ticket, keep, std::move(job)});
        if (!thread_.joinable()) {
            try {
                thread_ = std::thread([state = state_] { Work(*state); });
            } catch (...) {   // (no thread: every queued job fails, never a wait on the caller's thread)
                for (const Job& j : state_->jobs) {
                    if (j.keep) state_->done[j.ticket] = Done{};
                }
                state_->jobs.clear();
            }
        }
        state_->wake.notify_one();
        return ticket;
    }

    // A job's result once it is done (and then forgotten); nothing while it is queued or runs.
    std::optional<Done> Take(std::uint64_t ticket) {
        std::lock_guard lock(state_->mutex);
        const auto it = state_->done.find(ticket);
        if (it == state_->done.end()) {
            return std::nullopt;
        }
        Done d = std::move(it->second);
        state_->done.erase(it);
        return d;
    }

    // Nobody will take this job's result (an SDL copy answered for it, coop_clipboard_posix.cpp Take): a stored one
    // goes now, a job still queued or running stores none when it ends. A ticket already done and taken: nothing.
    void Forget(std::uint64_t ticket) {
        std::lock_guard lock(state_->mutex);
        if (state_->done.erase(ticket) != 0) {
            return;
        }
        const bool queued = std::any_of(state_->jobs.begin(), state_->jobs.end(),
                                        [ticket](const Job& j) { return j.ticket == ticket; });
        if (queued || state_->running == ticket) {
            state_->forgotten.insert(ticket);
        }
    }

    // Results stored and not taken yet (tests: a forgotten job leaves none).
    std::size_t Stored() const {
        std::lock_guard lock(state_->mutex);
        return state_->done.size();
    }

    // At unload the thread is told to stop (queued jobs are dropped). Linux waits for a job still running (at most
    // one tool's 2 s). Windows lets go of it (coop_exit_thread.h: ExitProcess has ended it already, and a join under
    // the loader lock could hang); the thread holds the state itself, so nothing it touches is gone.
    ~Jobs() {
        {
            std::lock_guard lock(state_->mutex);
            state_->stop = true;
        }
        state_->wake.notify_one();
        if (thread_.joinable()) {
#ifdef _WIN32
            thread_.detach();
#else
            thread_.join();
#endif
        }
    }

private:
    struct Job {
        std::uint64_t ticket = 0;
        bool keep = false;
        std::function<Done()> run;
    };
    struct State {
        std::mutex mutex;
        std::condition_variable wake;
        std::deque<Job> jobs;
        std::map<std::uint64_t, Done> done;
        std::set<std::uint64_t> forgotten;   // Forget: queued or running, its result is not stored
        std::uint64_t running = 0;           // the job running now (0: none)
        std::uint64_t last = 0;
        bool stop = false;
    };

    static void Work(State& s) {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(s.mutex);
                s.wake.wait(lock, [&s] { return s.stop || !s.jobs.empty(); });
                if (s.stop) {
                    return;
                }
                job = std::move(s.jobs.front());
                s.jobs.pop_front();
                s.running = job.ticket;
            }
            Done d;
            try {
                d = job.run();
            } catch (...) {
                d = Done{};
            }
            std::lock_guard lock(s.mutex);
            s.running = 0;
            if (s.forgotten.erase(job.ticket) == 0 && job.keep) {
                s.done[job.ticket] = std::move(d);
            }
        }
    }

    std::shared_ptr<State> state_ = std::make_shared<State>();
    std::thread thread_;
};

}  // namespace CoopClipboard
