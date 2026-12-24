// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_player_report.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <random>
#include <system_error>
#include <utility>

#include "coop_png.h"
#include "coop_report_picture.h"
#include "coop_ui_ipc_codec.h"   // JsonString, DecodeUtf8

namespace CoopPlayerReport {
namespace fs = std::filesystem;
namespace {

std::string ReadSmall(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    std::string s(4096, '\0');
    in.read(s.data(), static_cast<std::streamsize>(s.size()));
    s.resize(static_cast<std::size_t>(in.gcount()));
    return s;
}

bool WriteAll(const fs::path& p, const std::string& bytes) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out.flush());
}

std::vector<std::int64_t> Times(std::string_view sent, std::int64_t now_s) {   // the last hour's, oldest first
    std::vector<std::int64_t> out;
    for (std::size_t at = 0; at < sent.size();) {
        const std::size_t end = std::min(sent.find('\n', at), sent.size());
        std::int64_t v = 0;
        const auto r = std::from_chars(sent.data() + at, sent.data() + end, v);
        // (a time ahead of the clock, set back since: not counted, so a wrong clock never blocks for days)
        if (r.ec == std::errc{} && v <= now_s && now_s - v < kHourS) out.push_back(v);
        at = end + 1;
    }
    std::sort(out.begin(), out.end());
    return out;
}

void AppendUtf8(std::string& s, std::uint32_t c) {
    if (c < 0x80) {
        s.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        s.push_back(static_cast<char>(0xC0 | (c >> 6)));
        s.push_back(static_cast<char>(0x80 | (c & 63)));
    } else if (c < 0x10000) {
        s.push_back(static_cast<char>(0xE0 | (c >> 12)));
        s.push_back(static_cast<char>(0x80 | ((c >> 6) & 63)));
        s.push_back(static_cast<char>(0x80 | (c & 63)));
    } else {
        s.push_back(static_cast<char>(0xF0 | (c >> 18)));
        s.push_back(static_cast<char>(0x80 | ((c >> 12) & 63)));
        s.push_back(static_cast<char>(0x80 | ((c >> 6) & 63)));
        s.push_back(static_cast<char>(0x80 | (c & 63)));
    }
}

std::int64_t Whole(float v) {
    return std::isfinite(v) ? static_cast<std::int64_t>(std::llround(std::clamp(v, -1.0e7f, 1.0e7f))) : 0;
}

}  // namespace

std::string NewId() {
    std::random_device random;
    std::string id;
    for (int i = 0; i < 4; ++i) {
        char part[9];
        std::snprintf(part, sizeof part, "%08x", static_cast<unsigned>(random() & 0xFFFFFFFFu));
        id += part;
    }
    return id;
}

bool IdOk(std::string_view id) {
    return id.size() == 32 && std::all_of(id.begin(), id.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

std::string Utc(std::int64_t s) {
    const std::chrono::sys_seconds t{std::chrono::seconds(s)};
    const auto day = std::chrono::floor<std::chrono::days>(t);
    const std::chrono::year_month_day d(day);
    const std::chrono::hh_mm_ss h(t - day);
    char out[40];
    std::snprintf(out, sizeof out, "%04d-%02u-%02uT%02d:%02d:%02dZ", static_cast<int>(d.year()),
                  static_cast<unsigned>(d.month()), static_cast<unsigned>(d.day()), static_cast<int>(h.hours().count()),
                  static_cast<int>(h.minutes().count()), static_cast<int>(h.seconds().count()));
    return out;
}

std::string Words(std::string_view text) {
    std::string out;
    std::size_t n = 0;
    for (std::uint32_t c : CoopUiIpc::DecodeUtf8(text)) {
        if (n == kMaxChars) break;
        if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        if (c < 0x20 || (c >= 0x7F && c < 0xA0)) continue;
        if (c == ' ' && out.empty()) continue;
        AppendUtf8(out, c);
        ++n;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool CanSend(int kind, std::string_view text) {
    return (kind >= 0 && kind < static_cast<int>(kKinds.size())) ||
           CoopUiIpc::DecodeUtf8(Words(text)).size() >= kMinChars;
}

std::string Json(const Report& r) {
    using CoopUiIpc::JsonString;
    const auto yes = [](bool b) { return std::string(b ? "true" : "false"); };
    const std::size_t kind = r.kind >= 0 && r.kind < static_cast<int>(kKinds.size()) ? static_cast<std::size_t>(r.kind)
                                                                                      : kKinds.size() - 1;
    return "{\"v\":1,\"id\":" + JsonString(r.id) + ",\"made\":" + JsonString(Utc(r.made_s)) +
           ",\"kind\":" + JsonString(kKinds[kind].word) + ",\"text\":" + JsonString(Words(r.text)) +
           ",\"picture\":" + yes(r.picture) + ",\"module\":" + JsonString(r.module) +
           ",\"protocol\":" + std::to_string(r.protocol) + ",\"role\":" + JsonString(r.role) +
           ",\"players\":" + std::to_string(r.players) + ",\"slot\":" + std::to_string(r.slot) +
           ",\"scene\":" + JsonString(r.scene) + ",\"room\":" + std::to_string(r.room) + ",\"pos\":[" +
           std::to_string(Whole(r.pos[0])) + "," + std::to_string(Whole(r.pos[1])) + "," + std::to_string(Whole(r.pos[2])) +
           "],\"age\":" + JsonString(r.adult ? "adult" : "child") + ",\"form\":" + JsonString(r.form) +
           ",\"seed\":" + yes(r.seed) + ",\"paused\":" + yes(r.paused) +
           ",\"about\":" + JsonString(IdOk(r.about) ? r.about : "") + "}\n";
}

std::optional<IdBytes> ToBytes(std::string_view id) {
    if (!IdOk(id)) return std::nullopt;
    const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    IdBytes out{};
    for (std::size_t i = 0; i < out.size(); ++i) out[i] = static_cast<std::uint8_t>(digit(id[2 * i]) * 16 + digit(id[2 * i + 1]));
    return out;
}

std::string ToId(const IdBytes& bytes) {
    constexpr const char* kHex = "0123456789abcdef";
    std::string out;
    for (const std::uint8_t b : bytes) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 15]);
    }
    return out;
}

std::string Marker(std::string_view id) {
    return "coop: player report " + std::string(id) + " sent to the kit";
}

Wait WaitFor(std::string_view sent, std::int64_t now_s) {
    const std::vector<std::int64_t> times = Times(sent, now_s);
    const auto minutes = [](std::int64_t s) { return static_cast<int>((s + 59) / 60); };
    if (times.size() >= kPerHour) return {minutes(times[times.size() - kPerHour] + kHourS - now_s), true};
    if (!times.empty() && now_s - times.back() < kApartS) return {minutes(times.back() + kApartS - now_s), false};
    return {};
}

std::string SentAfter(std::string_view sent, std::int64_t now_s) {
    std::string out;
    for (const std::int64_t t : Times(sent, now_s)) out += std::to_string(t) + "\n";
    return out + std::to_string(now_s) + "\n";
}

std::optional<Status> ReadResult(std::string_view line) {
    line = line.substr(0, line.find_first_of("\r\n"));
    while (!line.empty() && line.back() == ' ') line.remove_suffix(1);
    if (line == "sent") return Status{State::kSent, 0};
    if (line.substr(0, 5) == "sent ") {
        int n = 0;
        const auto r = std::from_chars(line.data() + 5, line.data() + line.size(), n);
        return Status{State::kSent, r.ec == std::errc{} && n > 0 ? n : 0};
    }
    if (line == "kept offline") return Status{State::kOffline, 0};
    if (line == "kept dev") return Status{State::kDev, 0};
    if (line == "limit") return Status{State::kLimit, 0};
    if (line.substr(0, 4) == "held") return Status{State::kHeld, 0};
    return std::nullopt;
}

std::string Said(const Status& s) {
    switch (s.state) {
    case State::kNone: return {};
    case State::kSending: return "Sending...";
    case State::kSent:
        return s.number > 0 ? "Sent (report #" + std::to_string(s.number) + "). Thank you!" : "Sent. Thank you!";
    case State::kOffline: return "No internet: kept on this PC, sent later.";
    case State::kKept: return "Kept on this PC: sent at the next start with Squadala.";
    case State::kDev: return "A test build: kept on this PC, not sent.";
    case State::kLimit: return "Too many reports from this PC: try again later.";
    case State::kHeld: return "Not sent. Please use collect-logs and /bugreport on Discord.";
    case State::kTooSoon: return "You just sent one: try again in " + std::to_string(s.number) + " min.";
    case State::kHourFull: return "3 reports this hour: try again in " + std::to_string(s.number) + " min.";
    case State::kFailed: return "The report could not be written on this PC.";
    }
    return {};
}

std::string Brief(const Status& s) {
    switch (s.state) {
    case State::kNone: return {};
    case State::kSending: return "Sending...";
    case State::kSent: return "Sent";
    case State::kOffline:
    case State::kKept:
    case State::kDev: return "Kept";
    case State::kLimit:
    case State::kHeld:
    case State::kTooSoon:
    case State::kHourFull:
    case State::kFailed: return "Not sent";
    }
    return {};
}

std::string Told(const Status& s) {
    switch (s.state) {
    case State::kSent:
        return s.number > 0 ? "Problem report #" + std::to_string(s.number) + " sent. Thank you!"
                            : "Problem report sent. Thank you!";
    case State::kOffline: return "No internet: report kept on this PC.";
    case State::kKept: return "Problem report kept on this PC.";
    case State::kDev: return "Test build: report kept on this PC.";
    case State::kLimit: return "Report not sent: try again later.";
    case State::kHeld: return "Report not sent: use /bugreport.";
    case State::kFailed: return "The report could not be written.";
    case State::kNone:
    case State::kSending:
    case State::kTooSoon:
    case State::kHourFull: return {};   // (the page says these: it is open then)
    }
    return {};
}

bool Refused(const Status& s) {
    return s.state == State::kTooSoon || s.state == State::kHourFull || s.state == State::kFailed;
}

std::string ModuleVersion(std::string_view built, std::string_view kit_release) {
    const auto release = [](std::string_view v) { return v.size() > 1 && v[0] == 'v' && v[1] >= '0' && v[1] <= '9'; };
    if (built == "unknown") built = {};
    std::string_view v = release(built) || kit_release.empty() ? built : kit_release;
    if (release(v)) v.remove_prefix(1);
    return std::string(v);
}

bool WriteRequest(const fs::path& reports, Report r, const std::string& picture, const std::function<void()>& marker,
                  std::string* why) {
    const auto say = [why](std::string w) {
        if (why != nullptr) *why = std::move(w);
        return false;
    };
    if (reports.empty()) return say("no bug-reports folder known");
    if (!IdOk(r.id)) return say("no report id");
    const fs::path dir = reports / "coop-player" / r.id;
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return say("its folder could not be made: " + ec.message());
    const auto fail = [&](std::string w) {
        std::error_code gone;
        fs::remove_all(dir, gone);   // (the folder just made for this report)
        return say(std::move(w));
    };
    r.picture = r.picture && !picture.empty();
    if (r.picture && !WriteAll(dir / "picture.png", picture)) return fail("its picture could not be written (a full disk?)");
    if (!WriteAll(dir / "report.tmp", Json(r))) return fail("report.tmp could not be written (a full disk?)");
    if (marker) marker();
    fs::rename(dir / "report.tmp", dir / "report.json", ec);
    if (ec) return fail("report.json could not be named: " + ec.message());
    return true;
}

bool OurShot(const fs::path& shot) {
    const fs::path mod = shot.parent_path();
    return shot.filename() == "report.png" && mod.filename() == "squadala" &&
           mod.parent_path().filename() == "system" && mod.parent_path().parent_path().filename() == "screenshots";
}

// ---- Desk ----

void Desk::Log(const std::string& line) const {
    if (hooks_.log) hooks_.log(line);
}

std::int64_t Desk::Now() const {
    if (hooks_.now_s) return hooks_.now_s();
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

void Desk::Add(Job job) {   // (mutex_ held)
    if (stop_) return;
    jobs_.push_back(std::move(job));
    if (!thread_.joinable()) thread_ = std::thread([this] { Run(); });
    wake_.notify_all();
}

void Desk::Run() {
    std::unique_lock lock(mutex_);
    while (!stop_) {
        if (!jobs_.empty()) {
            const Job job = std::move(jobs_.front());
            jobs_.pop_front();
            lock.unlock();
            try {
                job();
            } catch (const std::exception& e) {   // (a disk's or memory's error: never the game's end)
                Log(std::string("coop: player report: ") + e.what());
                std::lock_guard failed(mutex_);
                if (seen_.status.state == State::kSending) seen_.status = {State::kFailed, 0};
                if (seen_.picture == Picture::kMaking) seen_.picture = Picture::kNone;
            }
            lock.lock();
            continue;
        }
        if (waiting_.empty()) {
            wake_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
            continue;
        }
        if (wake_.wait_for(lock, std::chrono::milliseconds(hooks_.step_ms), [this] { return stop_ || !jobs_.empty(); })) {
            continue;
        }
        lock.unlock();
        LookNow();
        lock.lock();
    }
}

void Desk::Say(Status status) {
    std::lock_guard lock(mutex_);
    seen_.status = status;
}

void Desk::Take(fs::path shot) {
    std::lock_guard lock(mutex_);
    const std::uint64_t turn = ++turn_;
    seen_.picture = Picture::kMaking;
    seen_.preview.reset();
    Add([this, shot = std::move(shot), turn] { TakeNow(shot, turn); });
}

void Desk::TakeNow(const fs::path& shot, std::uint64_t turn) {
    std::optional<CoopPng::Image> image;
    if (OurShot(shot)) {
        image = CoopPng::Load(shot);
        std::error_code ec;
        fs::remove(shot, ec);
    }
    const CoopReportPicture::Rgb small =
        image ? CoopReportPicture::Fit(*image, CoopReportPicture::kMaxWidth, CoopReportPicture::kMaxHeight)
              : CoopReportPicture::Rgb{};
    std::string png = CoopReportPicture::Png(small);
    std::shared_ptr<Preview> preview;
    if (!png.empty()) {
        const CoopReportPicture::Rgb tiny =
            CoopReportPicture::Fit(small, CoopReportPicture::kPreviewWidth, CoopReportPicture::kPreviewHeight);
        preview = std::make_shared<Preview>();
        preview->rev = turn;
        preview->width = tiny.width;
        preview->height = tiny.height;
        preview->rgb = CoopReportPicture::Base64(tiny.rgb.data(), tiny.rgb.size());
        Log("coop: player report: picture " + std::to_string(image->width) + "x" + std::to_string(image->height) + " made " +
            std::to_string(small.width) + "x" + std::to_string(small.height));
    } else {
        Log(image ? "coop: player report: the picture is empty"
                  : "coop: player report: the picture could not be read (not an 8-bit PNG, or not there)");
    }
    std::lock_guard lock(mutex_);
    if (turn != turn_) return;   // (a newer one is on its way, or it was dropped)
    png_ = std::move(png);
    png_turn_ = turn;
    seen_.picture = preview ? Picture::kReady : Picture::kNone;
    seen_.preview = std::move(preview);
}

void Desk::Discard(fs::path shot) {
    if (!OurShot(shot)) return;
    std::lock_guard lock(mutex_);
    Add([shot = std::move(shot)] {
        std::error_code ec;
        fs::remove(shot, ec);
    });
}

void Desk::Drop() {
    std::lock_guard lock(mutex_);
    ++turn_;
    seen_.picture = Picture::kNone;
    seen_.preview.reset();
}

void Desk::Clear() {
    std::lock_guard lock(mutex_);
    if (seen_.status.state != State::kSending) seen_.status = {};
}

void Desk::Send(fs::path reports, Report r) {
    std::lock_guard lock(mutex_);
    if (seen_.status.state == State::kSending) return;
    seen_.status = {State::kSending, 0};
    const std::uint64_t turn = turn_;
    r.picture = r.picture && seen_.picture != Picture::kNone;
    Add([this, reports = std::move(reports), r = std::move(r), turn]() mutable {
        // (the picture asked for before Send is made by now: the jobs run in order)
        r.picture = r.picture && png_turn_ == turn;
        SendNow(reports, std::move(r));
    });
}

void Desk::SendNow(const fs::path& reports, Report r) {
    const fs::path sent_file = reports / "coop-player" / "sent.txt";
    const std::string sent = ReadSmall(sent_file);
    const std::int64_t now = Now();
    if (const Wait wait = WaitFor(sent, now); wait.minutes > 0) {
        Say({wait.hour ? State::kHourFull : State::kTooSoon, wait.minutes});
        return;
    }
    r.made_s = now;
    if (r.room < 0 && hooks_.room && r.scene != "title") r.room = hooks_.room(r.scene, r.pos).value_or(-1);
    std::string why;
    const std::string id = r.id;
    if (!WriteRequest(reports, std::move(r), png_, [&] { Log(Marker(id)); }, &why)) {
        Log("coop: player report: not written: " + why);
        Say({State::kFailed, 0});
        return;
    }
    if (!WriteAll(sent_file, SentAfter(sent, now))) Log("coop: player report: sent.txt could not be written");
    waiting_ = reports / "coop-player" / id;
    waited_ms_ = 0;
    told_ = {};
    std::lock_guard lock(mutex_);
    seen_.written = id;
}

void Desk::LookNow() {
    waited_ms_ += hooks_.step_ms;
    if (const auto result = ReadResult(ReadSmall(waiting_ / "result.txt"))) {
        // (each answer once: a kept one stays in the file, and the page may have been opened again since, or a new Send refused)
        if (*result != told_) Say(told_ = *result);
        // (kept while there was no internet: it can still go, and the kit then writes the line again)
        if (result->state != State::kOffline) waiting_.clear();
    } else if (waited_ms_ >= hooks_.kept_ms && Look().status.state == State::kSending) {
        Say({State::kKept, 0});
    }
    if (waited_ms_ >= hooks_.look_ms) waiting_.clear();
}

Desk::Seen Desk::Look() const {
    std::lock_guard lock(mutex_);
    return seen_;
}

void Desk::Stop() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
        jobs_.clear();
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

}  // namespace CoopPlayerReport
