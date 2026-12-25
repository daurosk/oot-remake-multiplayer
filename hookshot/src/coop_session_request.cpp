// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_session_request.h"

#include <charconv>
#include <fstream>
#include <system_error>
#include <utility>

#include "coop_title_menu.h"

namespace CoopSessionRequest {

Read Check(std::string_view text, std::int64_t now_s) {
    Read out;
    if (text.size() > kMaxBytes) {
        out.why = "the file is too large";
        return out;
    }
    // (IniGet takes a hand-saved file's mark too: coop::protocol::ini_text)
    if (CoopTitleMenu::IniGet(text, "request").value_or("") != "1") {
        out.why = "not a request this version knows";
        return out;
    }
    const std::string made = CoopTitleMenu::IniGet(text, "made").value_or("");
    std::int64_t at = 0;
    const auto [end, ec] = std::from_chars(made.data(), made.data() + made.size(), at);
    if (made.empty() || ec != std::errc{} || end != made.data() + made.size() || at <= 0) {
        out.why = "no time it was made";
        return out;
    }
    if (at > now_s) {
        out.why = "made in the future";
        return out;
    }
    if (now_s - at > kMaxAgeS) {
        out.why = "too old";
        return out;
    }
    const std::string action = CoopTitleMenu::IniGet(text, "action").value_or("");
    if (action == "host") {
        out.action = Action::host;
        const std::string mode = CoopTitleMenu::IniGet(text, "mode").value_or("");
        out.trial_page = mode == "trial";
        out.mode_unknown = !mode.empty() && !out.trial_page;
    } else if (action == "join") {
        out.action = Action::join;
    } else if (action == "trial") {
        out.action = Action::trial;
    } else {
        out.why = "an action this version does not know";
        return out;
    }
    out.age_s = now_s - at;
    return out;
}

std::optional<Read> Take(const std::filesystem::path& file, std::int64_t now_s, const Remove& remove) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) return std::nullopt;
    std::string text;
    bool read = false;
    {   // (closed before the delete: Windows deletes no file this game has open)
        std::ifstream f(file, std::ios::binary);
        if (f) {
            text.resize(kMaxBytes + 1);   // (one more than allowed: a huge file is seen as too large, never read whole)
            f.read(text.data(), static_cast<std::streamsize>(text.size()));
            text.resize(static_cast<std::size_t>(f.gcount()));
            read = !f.bad();
        }
    }
    const bool gone = remove ? remove(file) : std::filesystem::remove(file, ec);
    Read out;
    if (!gone) {
        out.why = "the file could not be deleted";
        return out;
    }
    if (!read) {
        out.why = "the file could not be read";
        return out;
    }
    return Check(text, now_s);
}

std::string Start::Look(const std::filesystem::path& file, std::int64_t now_s, std::uint64_t now_ms, bool local_game,
                        const Remove& remove) {
    if (looked_) return "";
    looked_ = true;
    looked_ms_ = now_ms;
    std::optional<Read> got = Take(file, now_s, remove);
    if (!got) return "";
    if (got->action && local_game) {
        say_local_ = *got->action == Action::trial;
        got->action.reset();
        got->why = "this is a game of this PC's local co-op";
    }
    if (!got->action) return std::string("not done: ") + got->why;
    action_ = got->action;
    trial_page_ = got->trial_page;
    trial_ = trial_page_ || *action_ == Action::trial;
    std::string line = *action_ == Action::host ? "host" : *action_ == Action::join ? "join" : "trial";
    if (trial_page_) line += " with the Trial page";
    line += ", made " + std::to_string(got->age_s) + " s ago";
    if (got->mode_unknown) line += "; a mode this version does not know: hosted without it";
    return line;
}

std::optional<Action> Start::Step(std::uint64_t now_ms, bool session_on, bool trial_ready) {
    if (!action_) return std::nullopt;
    if (session_on) {
        action_.reset();
        return std::nullopt;
    }
    if (now_ms - looked_ms_ < kStartDelayMs) return std::nullopt;
    if (*action_ == Action::trial && now_ms - looked_ms_ >= kTrialWaitMs) {
        action_.reset();
        trial_late_ = true;
        return std::nullopt;
    }
    if (*action_ == Action::trial && !trial_ready) return std::nullopt;
    return std::exchange(action_, std::nullopt);
}

bool Start::SayLocalTrial(std::uint64_t now_ms, bool trial_ready) {
    if (!say_local_ || !trial_ready || now_ms - looked_ms_ < kStartDelayMs) return false;
    say_local_ = false;
    return true;
}

bool PageAfterHost::Step(const Facts& f) {
    if (!waits_) return false;
    if (f.failed || f.session != session_) {
        waits_ = false;
        return false;
    }
    if (!f.hosting || !f.ready) return false;
    waits_ = false;
    return true;
}

void Outcome::Asked(const Facts& before, std::uint64_t now_ms) {
    waits_ = true;
    asked_ms_ = now_ms;
    page_gen_ = before.page_gen;
    session_ = before.session;
}

Outcome::Say Outcome::Step(const Facts& f, std::uint64_t now_ms) {
    if (!waits_) return Say::nothing;
    Say say = Say::nothing;
    if (f.page_gen != page_gen_) {
        say = Say::page;
    } else if (f.failed && f.session != session_) {
        say = Say::failed;
    }
    if (say != Say::nothing || f.in || now_ms - asked_ms_ >= kOutcomeMs) waits_ = false;
    return say;
}

}  // namespace CoopSessionRequest
