// SPDX-License-Identifier: GPL-3.0-or-later
// A problem report the player sends from the game (design-ingame-bug-report-0153): the Report a problem page
// (coop_pause_menu.h Page::kReport) holds what they picked and typed; Send writes one request into Longshot's bug-reports
// folder, coop-player/<id>/ (picture.png, then report.json last), and one marker line into the log. The kit's own process
// beside the game masks it, zips it with the last co-op lines of the log and uploads it (docs/problem-reports.md "A report
// from the game"), then writes result.txt there, which the page shows. Nothing is written or sent without a Send press,
// and no player name, address, code or password is ever put in the request by the game itself.
//
// The rules are functions of their own; Desk does the slow work (the picture, the files) on a thread of its own, started
// at the first press, so a game nobody reports from pays nothing.
#pragma once

#include <array>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace CoopPlayerReport {

// What a report is about: report.json's word and the page's (translated there).
struct Kind {
    const char* word;
    const char* label;
};
inline constexpr std::array<Kind, 8> kKinds{{{"enemy", "Enemy"},
                                             {"door", "Door or switch"},
                                             {"item", "Item or chest"},
                                             {"player", "Another player"},
                                             {"boss", "Boss"},
                                             {"menu", "Menu or text"},
                                             {"crash", "Crash or freeze"},
                                             {"other", "Other"}}};
inline constexpr std::size_t kMaxChars = 500;   // the player's words, in characters
inline constexpr std::size_t kMinChars = 10;    // enough words to send with nothing picked

struct Report {
    std::string id{};        // NewId
    std::int64_t made_s = 0;   // seconds since 1970, UTC
    int kind = -1;           // kKinds' place; -1 not picked: "other"
    std::string text{};
    bool picture = false;
    std::string module{};    // ModuleVersion
    int protocol = 0;
    std::string role = "solo";   // solo, host, guest
    int players = 1;
    int slot = 1;
    // Where the player was when the report's key was pressed. No file played: scene "title", room -1.
    std::string scene = "title";
    int room = -1;           // -1: not known (Desk asks Hooks::room)
    std::array<float, 3> pos{};
    bool adult = false;
    std::string form = "none";
    bool seed = false;
    bool paused = false;
    std::string about{};     // phase 2A: the id of another player's report this one goes beside ("" none)
};

// 32 lower-case hex digits, from the system's random source.
std::string NewId();
bool IdOk(std::string_view id);
// An id as REPORT_OFFER carries it, and back; nothing for one that is not IdOk.
using IdBytes = std::array<std::uint8_t, 16>;
std::optional<IdBytes> ToBytes(std::string_view id);
std::string ToId(const IdBytes& bytes);
// "2026-12-24T00:31:03Z"
std::string Utc(std::int64_t s);
// The words as they are sent: one line, no control characters, kMaxChars characters at most.
std::string Words(std::string_view text);
// Something was picked, or enough was typed.
bool CanSend(int kind, std::string_view text);
// report.json (format version 1), one object on one line.
std::string Json(const Report& r);
// The log line the kit cuts the log at.
std::string Marker(std::string_view id);

// One report every 2 minutes and 3 an hour. sent.txt: the times sent, a number a line.
inline constexpr std::int64_t kApartS = 120, kHourS = 3600;
inline constexpr std::size_t kPerHour = 3;
struct Wait {
    int minutes = 0;     // 0: it can be sent now
    bool hour = false;   // the hour's three are used (else: one was just sent)
};
Wait WaitFor(std::string_view sent, std::int64_t now_s);
// sent.txt after a report at now_s (the last hour's times only).
std::string SentAfter(std::string_view sent, std::int64_t now_s);

// How the last Send stands.
enum class State { kNone, kSending, kSent, kOffline, kKept, kDev, kLimit, kHeld, kTooSoon, kHourFull, kFailed };
struct Status {
    State state = State::kNone;
    int number = 0;   // kSent: the report's number (0: none said); kTooSoon, kHourFull: the minutes to wait
    bool operator==(const Status&) const = default;
};
// result.txt's line; nothing for a line that is none of its own.
std::optional<Status> ReadResult(std::string_view line);
// The page's words for it, in English ("" kNone); the Send row's cell; and the line in play, which stands on its own and
// fits one page of the game's banner (coop_native_ui.h kBannerWidth; "" while it goes, or not sent at all yet).
std::string Said(const Status& s);
std::string Brief(const Status& s);
std::string Told(const Status& s);
// The draft is still the page's: sent too soon, or not written.
bool Refused(const Status& s);
// The two lines in play for another player's report: who sent one (around their name), and where ours is added.
inline constexpr const char* kOfferSent = " sent a problem report.";
inline constexpr const char* kOfferWhere = "- menu > Multiplayer > Settings > Add your report";
// The version a report names: what this module was built as (coop::version_text(), the log's "coop: build" line), without
// its v; a build that names no release (a bare commit, "unknown"): the kit's release around it, when there is one.
std::string ModuleVersion(std::string_view built, std::string_view kit_release);

// Another player's report went to the team (REPORT_OFFER, phase 2A): ours can go beside it. The newest is kept, half an
// hour long. One the page shows is not swapped under the player's hands: a newer one waits until the page is shut.
struct Offer {
    std::string id{};
    std::string name{};       // who sent it, as the chat names them
    std::uint64_t at_ms = 0;
};
class Offers {
public:
    static constexpr std::uint64_t kKeepMs = 30 * 60 * 1000;
    void Take(Offer offer) { next_ = std::move(offer); }
    // Each look: `page` the Report page shows.
    void Step(bool page, std::uint64_t now_ms) {
        if (page) return;
        if (next_) open_ = std::exchange(next_, std::nullopt);
        if (open_ && now_ms > open_->at_ms + kKeepMs) open_.reset();
    }
    const std::optional<Offer>& Open() const { return open_; }
    // Ours for `id` was written: that offer is done with.
    void Done(std::string_view id) {
        if (open_ && open_->id == id) open_.reset();
        if (next_ && next_->id == id) next_.reset();
    }

private:
    std::optional<Offer> open_{}, next_{};
};

// The request written under reports/coop-player/<id>: the picture ("" none), then report.json whole. `marker` runs right
// before report.json is there to be read, so the marker is in the log before the kit looks. False with *why; nothing is
// left behind then.
bool WriteRequest(const std::filesystem::path& reports, Report r, const std::string& picture,
                  const std::function<void()>& marker, std::string* why);

// Longshot's picture of the frame, ours to read and delete: only screenshots/system/squadala/report.png, wherever the
// player's folder is. Any other path the window's link hands over is refused.
bool OurShot(const std::filesystem::path& shot);

// The small picture the Squadala window shows.
struct Preview {
    std::uint64_t rev = 0;
    int width = 0;
    int height = 0;
    std::string rgb{};   // width * height * 3 bytes, base64
};

class Desk {
public:
    struct Hooks {
        std::function<void(const std::string&)> log{};
        // The room of a place (the pack's room table, read on the desk's thread); nothing when not known.
        std::function<std::optional<int>(const std::string& scene, const std::array<float, 3>& at)> room{};
        std::function<std::int64_t()> now_s{};   // seconds since 1970, UTC (unset: the system's clock)
        int step_ms = 1000;      // how often result.txt is looked for
        int kept_ms = 20000;     // no result for this long: said as kept
        int look_ms = 600000;    // and looked for this long (a report kept offline can still go)
    };
    enum class Picture { kNone, kMaking, kReady };
    struct Seen {
        Picture picture = Picture::kNone;
        Status status{};
        std::string written{};   // the id of the last report written: its draft is done with
        std::shared_ptr<const Preview> preview{};
    };

    explicit Desk(Hooks hooks) : hooks_(std::move(hooks)) {}
    ~Desk() { Stop(); }
    Desk(const Desk&) = delete;
    Desk& operator=(const Desk&) = delete;

    // Longshot's new picture: made small and kept in place of the last one; the file is deleted.
    void Take(std::filesystem::path shot);
    // A picture not wanted (taken over a menu): its file deleted.
    void Discard(std::filesystem::path shot);
    // The kept picture forgotten.
    void Drop();
    // The report written, with the kept picture when `r.picture`, unless one was sent too short a time ago.
    void Send(std::filesystem::path reports, Report r);
    // The last Send's line forgotten (the page opened again); one still on its way is kept.
    void Clear();
    Seen Look() const;
    // The thread ended (idempotent); what waited is dropped.
    void Stop();

private:
    using Job = std::function<void()>;
    void Add(Job job);
    void Run();
    void Say(Status status);
    void Log(const std::string& line) const;
    std::int64_t Now() const;
    void TakeNow(const std::filesystem::path& shot, std::uint64_t turn);
    void SendNow(const std::filesystem::path& reports, Report r);
    void LookNow();   // result.txt

    Hooks hooks_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::thread thread_;
    bool stop_ = false;
    Seen seen_;
    std::uint64_t turn_ = 0;     // the picture asked for last: an older one that ends later is not kept
    // The desk's thread only:
    std::string png_;            // the kept picture as it is sent
    std::uint64_t png_turn_ = 0;
    std::filesystem::path waiting_;   // the request whose result is looked for (empty: none)
    std::int64_t waited_ms_ = 0;
    Status told_{};              // its answer said last
};

}  // namespace CoopPlayerReport
