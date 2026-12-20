// coop_rando_tool.h: the installed OOTRR asked about its settings (design-rando-settings-menu-0143 section 3, phase 1).
// Three calls, each one OOTRR run on ONE worker thread, one run at a time, never on the game's thread:
//   - the schema: `ootrr settings-dump --compact` (once per OOTRR: kept as <control>/schema-<OotrrKey>.json);
//   - decode: `ootrr settings-dump --decode <string>` -> the string's values and OOTRR's warnings;
//   - encode: `ootrr serve --stdio` answering one HTTP-shaped POST /api/settings/encode, read from a request FILE
//     given as the child's stdin (never a pipe: a pipe end inherited by a seed build started meanwhile would keep
//     serve waiting for the end of input). OOTRR's guard wants Host, Origin and Content-Type as below and the token
//     of OOTRR_STDIO_TOKEN, which is given in the CHILD's environment only (the game's own is never written).
// Each run writes into its own fresh output file in a '_' stage of the control mod (Longshot never loads it), deleted
// before and after. Closing the game stops a run that goes on (Stop) and joins the thread. Callers poll: nothing waits.
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "coop_rando_schema.h"

namespace CoopRandoTool {

using CoopRandoSchema::Values;

inline constexpr std::string_view kHello = "OOTRR stdio ";  // serve --stdio's first line: this, the token, CRLF
inline constexpr const char* kTokenEnv = "OOTRR_STDIO_TOKEN";
inline constexpr std::size_t kTokenLength = 32;              // OOTRR wants at least 16 letters and digits
inline constexpr std::chrono::seconds kCallLimit{10};        // an encode or decode (measured 0.03-0.05 s)
inline constexpr std::chrono::seconds kDumpLimit{60};        // the schema dump, once per OOTRR
inline constexpr const char* kStage = "_settings-tool";      // in the control mod's folder
inline constexpr const char* kSchemaPrefix = "schema-";      // + OotrrKey + ".json", in the control mod's folder

// kTokenLength letters and digits from `entropy`.
std::string Token(const std::function<std::uint64_t()>& entropy);
// The request serve --stdio reads, byte for byte (CRLF line ends; tests/data/ootrr-encode-request.txt is one).
std::string Request(std::string_view path, std::string_view body, std::string_view token);
// {"settings":{...}} for /api/settings/encode.
std::string EncodeBody(const Values& values);

// serve --stdio's answer read from its output file (stderr mixed in): `status` 0 when there was none (`error` says
// why: no hello line, another token, no HTTP status line), else the HTTP status and its body.
struct Answer {
    int status = 0;
    std::string body;
    std::string error;
};
Answer ReadAnswer(std::string_view output, std::string_view token);

// What OOTRR said about a set of settings: ok, the string (encode), the normalized values and its warnings; else
// `error` in OOTRR's own words ("setting enemy_health: 9999 is outside 50..=500").
struct Settings {
    bool ok = false;
    std::string string;
    Values settings;
    std::vector<std::string> warnings;
    std::string error;
};
Settings ReadEncoded(const Answer& answer);
// `ootrr settings-dump --decode`'s output and exit code.
Settings ReadDecoded(std::string_view output, int code);
// The OOTRR release beside the program (the kit's coop-ootrr.txt "v0.9.1 <sha>"), "" when unknown.
std::string ReleaseOf(const std::filesystem::path& ootrr);

class Tool {
public:
    // Runs `program` to its end, stdout and stderr into `out`; `in` (when not empty) as its stdin; `env` lines
    // ("NAME=value") added to the child's environment only. CoopRando::RunProgram in the game, a fake in tests.
    using Run = std::function<int(const std::filesystem::path& program, const std::vector<std::string>& args,
                                  const std::filesystem::path& out, const std::filesystem::path& in,
                                  const std::vector<std::string>& env, std::chrono::milliseconds limit,
                                  const std::atomic<bool>* stop)>;
    struct Hooks {
        std::function<void(const std::string&)> log;
        Run run;
        // Where OOTRR is now (FindOotrr with the "ootrr" setting), asked on the worker; none: no OOTRR.
        std::function<std::optional<std::filesystem::path>()> ootrr;
        std::filesystem::path control;  // the control mod's folder (mods/oot-remake-randomizer)
        std::function<std::uint64_t()> entropy;
    };
    explicit Tool(Hooks hooks);
    ~Tool();  // Stop()
    Tool(const Tool&) = delete;
    Tool& operator=(const Tool&) = delete;

    // The game closes: a run going on is ended, the worker joined; nothing more is started.
    void Stop();

    // Reads the schema of the OOTRR there is now (from the cache, else a dump), off this thread.
    void LoadSchema();
    // The schema once read (null until then, or when it could not be: Problem says why).
    std::shared_ptr<const CoopRandoSchema::Schema> Schema() const;
    std::string Problem() const;

    // A decode / encode for the editor's draft `generation`; a newer request of the same kind not yet started
    // replaces it. Take gives its result once: only for that generation (a stale answer is dropped).
    enum class Kind { kDecode, kEncode };
    void Decode(std::string settings_string, std::uint64_t generation);
    void Encode(Values values, std::uint64_t generation);
    struct Result {
        Kind kind = Kind::kDecode;
        std::uint64_t generation = 0;
        Settings settings;
    };
    std::optional<Result> Take(std::uint64_t generation);

    // What a settings string holds in words (CoopRandoSchema::Summary, OOTRR's warnings after it; or why OOTRR could
    // not read it); "" until known (the first call asks OOTRR). Cheap: called every frame.
    std::string SummaryOf(const std::string& settings_string);
    // The values of a settings string SummaryOf has had decoded (phase 3: the seed gate's View settings); none until then
    // or when OOTRR could not read it.
    std::optional<Values> ValuesOf(const std::string& settings_string) const;

    // Phase 4: the location names OOTRR's plando options give (POST /api/plando/options, the website's Excluded locations
    // list) for these settings; asked once (the first call queues it), empty until known or when OOTRR could not say.
    std::vector<std::string> Locations(const Values& values);

    bool Busy() const;
    void Wait();  // until nothing is queued or running (tests)

private:
    struct Job {
        enum class What { kSchema, kDecode, kEncode, kSummary, kOptions } what = What::kSchema;
        std::uint64_t generation = 0;
        std::string text;
        Values values;
    };
    void Queue(Job job);
    void Work();
    void DoSchema();
    Settings DoDecode(const std::filesystem::path& ootrr, const std::string& text);
    Settings DoEncode(const std::filesystem::path& ootrr, const Values& values);
    // One serve --stdio request (the request file as stdin, the token in the child's environment): its answer and
    // the program's exit code.
    Answer Serve(const std::filesystem::path& ootrr, std::string_view path, const std::string& body, int* code);
    std::filesystem::path Stage() const;
    void Log(const std::string& line) const;

    const Hooks hooks_;
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::condition_variable idle_;
    std::thread worker_;
    std::vector<Job> queue_;  // at most one of each kind (mutex_)
    bool running_ = false;    // a job is being done (mutex_)
    std::shared_ptr<const CoopRandoSchema::Schema> schema_;  // mutex_
    std::string schema_key_;  // the OotrrKey schema_ is of (mutex_)
    std::string problem_;     // mutex_
    std::optional<Result> result_;  // mutex_
    std::map<std::string, std::string> summaries_;  // settings string -> words (mutex_)
    std::map<std::string, Values> decoded_;         // settings string -> its values, when OOTRR read it (mutex_)
    std::string summary_asked_;  // the string a summary job is queued or running for (mutex_)
    std::uint64_t calls_ = 0;    // file names (worker only)
    std::vector<std::string> locations_;  // phase 4 (mutex_)
    bool locations_asked_ = false;        // (mutex_)
};

}  // namespace CoopRandoTool
