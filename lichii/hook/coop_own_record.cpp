// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_own_record.h"

#include <utility>

namespace CoopOwnRecord {

namespace save = coop::host::save;

namespace {
bool Same(const save::OwnRecord& a, const save::OwnRecord& b) {
    return a.values == b.values && a.caps == b.caps && a.trusted == b.trusted;
}
}  // namespace

void Writer::OnWritten(std::string dir, std::string id, std::filesystem::path records) {
    written_ = Binding{std::move(dir), std::move(id), std::move(records)};
}

void Writer::OnLoadStart() {
    loading_ = true;
}

void Writer::OnLoadEnd(const std::string& dir_now) {
    loading_ = false;
    // The game plays the slot last written with an id only when it loaded from that folder after the write; any
    // other load (the player's own save, another folder) binds nothing.
    if (written_ && !written_->dir.empty() && written_->dir == dir_now) {
        active_ = written_;
    } else {
        active_.reset();
    }
    if (std::exchange(from_title_, false) && active_) {
        come_back_ = active_;
    }
}

void Writer::OnTitle() {
    active_.reset();
    loading_ = false;
    from_title_ = true;
    come_back_.reset();
}

std::optional<Binding> Writer::Guest() const {
    if (loading_ || !active_ || active_->dir.empty() || active_->records.empty() ||
        !save::valid_game_id(active_->id)) {
        return std::nullopt;
    }
    return active_;
}

std::optional<Binding> Writer::TakeComeBack() {
    return std::exchange(come_back_, std::nullopt);
}

std::optional<Binding> Writer::Due(const Input& in) const {
    if (loading_ || !in.in_game || in.formed || in.hall || in.race_mode) return std::nullopt;
    std::optional<Binding> b;
    if (in.host_own) {
        if (!in.host_id.empty()) b = Binding{std::string(), in.host_id, in.records};
    } else if (active_) {
        b = active_;
    }
    if (!b || b->records.empty() || !save::valid_game_id(b->id)) return std::nullopt;
    if (read_once_ && in.now_ms - last_ms_ < kEveryMs && last_bound_ && last_bound_->id == b->id &&
        last_bound_->records == b->records) {
        return std::nullopt;
    }
    return b;
}

std::string Writer::Frame(const Input& in, const save::OwnReader& read) {
    const auto b = Due(in);
    if (!b) return {};
    const bool rebound = !last_bound_ || last_bound_->id != b->id || last_bound_->records != b->records;
    read_once_ = true;
    last_ms_ = in.now_ms;
    if (rebound) {
        last_bound_ = b;
        last_.reset();
        said_fail_ = false;
    }
    const auto record = save::record_of(read);
    if (!record) return {};   // (Life 0 or unread: the last alive record stands)
    if (last_ && Same(*last_, *record)) return {};
    if (!save::save_own_record(b->records, b->id, *record)) {
        if (std::exchange(said_fail_, true)) return {};
        return "save: our own values of this game could not be kept (the record could not be written)";
    }
    const bool first = !last_;
    last_ = record;
    said_fail_ = false;
    if (!first) return {};
    return "save: our own values of this game are kept as we play (" + std::to_string(record->values.size()) +
           " values; the next join here puts them back)";
}

namespace {
std::mutex g_mutex;
Writer g_writer;
}  // namespace

void OnWritten(std::string dir, std::string id, std::filesystem::path records) {
    std::lock_guard lock(g_mutex);
    g_writer.OnWritten(std::move(dir), std::move(id), std::move(records));
}

void OnLoadStart() {
    std::lock_guard lock(g_mutex);
    g_writer.OnLoadStart();
}

void OnLoadEnd(const std::string& dir_now) {
    std::lock_guard lock(g_mutex);
    g_writer.OnLoadEnd(dir_now);
}

void OnTitle() {
    std::lock_guard lock(g_mutex);
    g_writer.OnTitle();
}

std::string Frame(const Input& in, const save::OwnReader& read) {
    std::lock_guard lock(g_mutex);
    return g_writer.Frame(in, read);
}

std::optional<Binding> Guest() {
    std::lock_guard lock(g_mutex);
    return g_writer.Guest();
}

std::optional<Binding> TakeComeBack() {
    std::lock_guard lock(g_mutex);
    return g_writer.TakeComeBack();
}

}  // namespace CoopOwnRecord
