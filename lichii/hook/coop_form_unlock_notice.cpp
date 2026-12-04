// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_form_unlock_notice.h"

#include <algorithm>
#include <mutex>

#include "coop_enemy_forms_kinds.h"

namespace CoopFormUnlockNotice {

namespace {

const CoopEnemyForms::Kind* KindOfEnemy(std::string_view enemy) {
    for (const auto& k : CoopEnemyForms::kKinds) {
        if (k.enemy == enemy) {
            return &k;
        }
    }
    return nullptr;
}

struct NoticeShared {
    std::mutex mutex;
    Notice notice;
};

NoticeShared& The() {
    static NoticeShared s;
    return s;
}

}  // namespace

std::string Line(std::string_view name, bool fits_age) {
    return std::string(name) + std::string(fits_age ? kTail : kTailChild);
}

std::vector<std::string> Notice::Frame(const std::vector<std::string>& newly, bool title, bool free,
                                       std::optional<bool> adult, std::uint64_t now_ms) {
    std::vector<std::string> lines;
    adult_ = adult.value_or(false);
    if (title) {
        if (!waiting_.empty()) {
            lines.push_back("form unlock notice: the title: " + std::to_string(waiting_.size()) +
                            " waiting notice(s) dropped");
        }
        waiting_.clear();
        announced_.clear();
    }
    for (const auto& kind : newly) {
        if (announced_.count(kind) != 0 || std::find(waiting_.begin(), waiting_.end(), kind) != waiting_.end()) {
            continue;  // (once per form until the title)
        }
        if (waiting_.size() >= kMaxWaiting) {
            lines.push_back("form unlock notice: too many waiting, " + waiting_.front() + " dropped");
            waiting_.pop_front();
        }
        waiting_.push_back(kind);
        lines.push_back("form unlock notice: " + kind + " earned, waits for free play");
    }
    if (!free) {
        free_since_.reset();
    } else if (!free_since_) {
        free_since_ = now_ms;
    }
    settled_ = free_since_ && now_ms >= *free_since_ + kSettleMs;
    return lines;
}

std::optional<Ready> Notice::Take() {
    if (!settled_ || waiting_.empty()) {
        return std::nullopt;
    }
    Ready r;
    r.enemy = waiting_.front();
    waiting_.pop_front();
    announced_.insert(r.enemy);  // (taken = shown or not in the pack: never asked again this session)
    if (const auto* k = KindOfEnemy(r.enemy)) {
        r.actor = std::string(k->actor);
        r.fits_age = CoopEnemyForms::AgeFits(*k, !adult_);
    }
    return r;
}

std::vector<std::string> Frame(const std::vector<std::string>& newly, bool title, bool free, std::optional<bool> adult,
                               std::uint64_t now_ms) {
    auto& s = The();
    std::lock_guard lock(s.mutex);
    return s.notice.Frame(newly, title, free, adult, now_ms);
}

std::optional<Ready> Take() {
    auto& s = The();
    std::lock_guard lock(s.mutex);
    return s.notice.Take();
}

}  // namespace CoopFormUnlockNotice
