// coop_rando_tool.h: the installed OOTRR asked about its settings, on one worker thread.
#include "coop_rando_tool.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>
#include <utility>

#include "coop_mod_json.h"
#include "coop_mods.h"
#include "coop_rando.h"

namespace CoopRandoTool {

namespace fs = std::filesystem;
using CoopRandoSchema::Json;

namespace {

std::string ReadAll(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool WriteAll(const fs::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
    return static_cast<bool>(out.flush());
}

std::string Trim(std::string_view t) {
    const auto a = t.find_first_not_of(" \t\r\n");
    if (a == std::string_view::npos) return {};
    const auto b = t.find_last_not_of(" \t\r\n");
    return std::string(t.substr(a, b - a + 1));
}

// The last line with something on it (OOTRR's "error: ..." line), without its "error: ".
std::string LastLine(std::string_view text) {
    std::string last;
    std::size_t from = 0;
    while (from <= text.size()) {
        std::size_t end = text.find('\n', from);
        if (end == std::string_view::npos) end = text.size();
        if (const std::string l = Trim(text.substr(from, end - from)); !l.empty()) last = l;
        from = end + 1;
    }
    if (last.rfind("error: ", 0) == 0) last.erase(0, 7);
    return last;
}

std::string FirstLine(std::string_view text) {
    std::size_t from = 0;
    while (from < text.size()) {
        std::size_t end = text.find('\n', from);
        if (end == std::string_view::npos) end = text.size();
        if (std::string l = Trim(text.substr(from, end - from)); !l.empty()) return l;
        from = end + 1;
    }
    return {};
}

// The JSON object in a program's output (a line of stderr may come before or after it).
std::string_view JsonPart(std::string_view text) {
    const auto a = text.find('{');
    const auto b = text.rfind('}');
    if (a == std::string_view::npos || b == std::string_view::npos || b < a) return {};
    return text.substr(a, b - a + 1);
}

std::vector<std::string> Warnings(const Json& o) {
    std::vector<std::string> out;
    if (const Json* w = o.Get("warnings"); w != nullptr && w->kind == Json::Kind::Array) {
        for (const Json& x : w->array) {
            if (x.kind == Json::Kind::String) out.push_back(x.string);
        }
    }
    return out;
}

std::uint64_t Mix(std::uint64_t x) {  // (splitmix64's finalizer: every bit of the entropy reaches every letter)
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

}  // namespace

std::string Token(const std::function<std::uint64_t()>& entropy) {
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    std::string out;
    std::uint64_t state = 0x2545F4914F6CDD1Dull;
    while (out.size() < kTokenLength) {
        state = Mix(state ^ (entropy ? entropy() : 0));
        std::uint64_t bits = state;
        for (int i = 0; i < 10 && out.size() < kTokenLength; ++i, bits >>= 6) out += kAlphabet[(bits & 63) % 62];
    }
    return out;
}

std::string Request(std::string_view path, std::string_view body, std::string_view token) {
    std::string out;
    out += "POST ";
    out += path;
    out += " HTTP/1.1\r\n";
    out += "Host: 127.0.0.1:1\r\n";
    out += "Origin: http://127.0.0.1:1\r\n";
    out += "X-OOTRR-Token: ";
    out += token;
    out += "\r\n";
    out += "Content-Type: application/json\r\n";
    out += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    out += "\r\n";
    out += body;
    return out;
}

std::string EncodeBody(const Values& values) {
    Json body;
    body.kind = Json::Kind::Object;
    body.object.emplace_back("settings", CoopRandoSchema::ObjectOf(values));
    return CoopRandoSchema::Compact(body);
}

Answer ReadAnswer(std::string_view output, std::string_view token) {
    Answer a;
    const auto at = output.find(kHello);
    if (at == std::string_view::npos) {
        const std::string said = FirstLine(output);
        a.error = said.empty() ? "OOTRR gave no answer" : "OOTRR gave no answer: " + said;
        return a;
    }
    const auto eol = output.find("\r\n", at);
    if (eol == std::string_view::npos || output.substr(at + kHello.size(), eol - at - kHello.size()) != token) {
        a.error = "OOTRR answered with another token";
        return a;
    }
    std::string_view rest = output.substr(eol + 2);
    constexpr std::string_view kHttp = "HTTP/1.1 ";
    if (rest.substr(0, kHttp.size()) != kHttp || rest.size() < kHttp.size() + 3 ||
        !std::isdigit(static_cast<unsigned char>(rest[kHttp.size()]))) {
        a.error = "OOTRR's answer has no HTTP status line";
        return a;
    }
    a.status = std::atoi(std::string(rest.substr(kHttp.size(), 3)).c_str());
    const auto head_end = rest.find("\r\n\r\n");
    if (head_end == std::string_view::npos) return a;
    const std::string_view head = rest.substr(0, head_end);
    std::string_view body = rest.substr(head_end + 4);
    // Content-Length (any case): the body is that long; what follows is stderr.
    std::string low(head);
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (const auto cl = low.find("\r\ncontent-length:"); cl != std::string::npos) {
        const long long n = std::atoll(low.c_str() + cl + 17);
        if (n >= 0 && static_cast<unsigned long long>(n) <= body.size()) body = body.substr(0, static_cast<std::size_t>(n));
    }
    a.body = std::string(body);
    return a;
}

Settings ReadEncoded(const Answer& answer) {
    Settings s;
    if (answer.status == 0) {
        s.error = answer.error;
        return s;
    }
    std::string why;
    const std::optional<Json> body = CoopModJson::Parse(answer.body, &why);
    if (answer.status != 200) {
        const std::string said = body ? body->Text("error").value_or(std::string()) : std::string();
        s.error = !said.empty() ? said : !Trim(answer.body).empty() ? Trim(answer.body)
                                                                    : "OOTRR answered " + std::to_string(answer.status);
        return s;
    }
    if (!body || body->kind != Json::Kind::Object) {
        s.error = "OOTRR's answer is not JSON" + (why.empty() ? std::string() : ": " + why);
        return s;
    }
    s.string = body->Text("settings_string").value_or(std::string());
    if (const Json* v = body->Get("settings")) s.settings = CoopRandoSchema::ValuesOf(*v);
    s.warnings = Warnings(*body);
    s.ok = !s.string.empty();
    if (!s.ok) s.error = "OOTRR's answer has no settings string";
    return s;
}

Settings ReadDecoded(std::string_view output, int code) {
    Settings s;
    if (code != 0) {
        const std::string said = LastLine(output);
        s.error = !said.empty() ? said : CoopRando::ExitText(code, kCallLimit);
        return s;
    }
    std::string why;
    const std::optional<Json> body = CoopModJson::Parse(JsonPart(output), &why);
    if (!body || body->kind != Json::Kind::Object || body->Get("settings") == nullptr) {
        s.error = "OOTRR's settings are not JSON" + (why.empty() ? std::string() : ": " + why);
        return s;
    }
    s.settings = CoopRandoSchema::ValuesOf(*body->Get("settings"));
    s.warnings = Warnings(*body);
    s.ok = true;
    return s;
}

std::string ReleaseOf(const fs::path& ootrr) {
    const std::string first = FirstLine(ReadAll(ootrr.parent_path() / "coop-ootrr.txt"));
    const std::string word = first.substr(0, first.find(' '));
    return word.size() > 1 && word[0] == 'v' && std::isdigit(static_cast<unsigned char>(word[1])) ? word : std::string();
}

Tool::Tool(Hooks hooks) : hooks_(std::move(hooks)) {
    worker_ = std::thread([this] { Work(); });
}

Tool::~Tool() {
    Stop();
}

void Tool::Stop() {
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

void Tool::Log(const std::string& line) const {
    if (hooks_.log) hooks_.log(line);
}

fs::path Tool::Stage() const {
    return hooks_.control / kStage;
}

void Tool::Queue(Job job) {
    {
        const std::lock_guard lock(mutex_);
        if (stop_) return;
        const auto same = std::find_if(queue_.begin(), queue_.end(), [&](const Job& j) { return j.what == job.what; });
        if (same != queue_.end()) {
            *same = std::move(job);  // (the newer one: the older one's answer would be stale)
        } else {
            queue_.push_back(std::move(job));
        }
    }
    cv_.notify_all();
}

void Tool::LoadSchema() {
    Queue({Job::What::kSchema, 0, {}, {}});
}

std::shared_ptr<const CoopRandoSchema::Schema> Tool::Schema() const {
    const std::lock_guard lock(mutex_);
    return schema_;
}

std::string Tool::Problem() const {
    const std::lock_guard lock(mutex_);
    return problem_;
}

void Tool::Decode(std::string settings_string, std::uint64_t generation) {
    Queue({Job::What::kDecode, generation, std::move(settings_string), {}});
}

void Tool::Encode(Values values, std::uint64_t generation) {
    Queue({Job::What::kEncode, generation, {}, std::move(values)});
}

std::optional<Tool::Result> Tool::Take(std::uint64_t generation) {
    const std::lock_guard lock(mutex_);
    if (!result_) return std::nullopt;
    std::optional<Result> out;
    if (result_->generation == generation) out = std::move(result_);
    result_.reset();  // (another generation's: stale, dropped)
    return out;
}

std::optional<Values> Tool::ValuesOf(const std::string& settings_string) const {
    const std::lock_guard lock(mutex_);
    const auto at = decoded_.find(settings_string);
    return at == decoded_.end() ? std::nullopt : std::optional<Values>(at->second);
}

std::string Tool::SummaryOf(const std::string& settings_string) {
    {
        const std::lock_guard lock(mutex_);
        if (const auto at = summaries_.find(settings_string); at != summaries_.end()) return at->second;
        if (summary_asked_ == settings_string || stop_) return {};
        summary_asked_ = settings_string;
    }
    Queue({Job::What::kSummary, 0, settings_string, {}});
    return {};
}

bool Tool::Busy() const {
    const std::lock_guard lock(mutex_);
    return running_ || !queue_.empty();
}

void Tool::Wait() {
    std::unique_lock lock(mutex_);
    idle_.wait(lock, [&] { return stop_ || (!running_ && queue_.empty()); });
}

void Tool::Work() {
    for (;;) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            cv_.wait(lock, [&] { return stop_ || !queue_.empty(); });
            if (stop_) break;
            job = std::move(queue_.front());
            queue_.erase(queue_.begin());
            running_ = true;
        }
        switch (job.what) {
            case Job::What::kSchema: DoSchema(); break;
            case Job::What::kDecode:
            case Job::What::kEncode: {
                const auto ootrr = hooks_.ootrr ? hooks_.ootrr() : std::nullopt;
                Settings s;
                if (!ootrr) {
                    s.error = "no OOTRR program";
                } else {
                    s = job.what == Job::What::kDecode ? DoDecode(*ootrr, job.text) : DoEncode(*ootrr, job.values);
                }
                if (stop_) break;  // (the game closes: nobody reads it)
                const std::lock_guard lock(mutex_);
                result_ = Result{job.what == Job::What::kDecode ? Kind::kDecode : Kind::kEncode, job.generation, std::move(s)};
                break;
            }
            case Job::What::kOptions: {   // (phase 4: the website's location list, {"settings": ...} as its page sends)
                const auto ootrr = hooks_.ootrr ? hooks_.ootrr() : std::nullopt;
                std::vector<std::string> names;
                if (ootrr) {
                    int code = 0;
                    const Answer a = Serve(*ootrr, "/api/plando/options", EncodeBody(job.values), &code);
                    if (stop_) break;
                    std::optional<Json> body = a.status == 200 ? CoopModJson::Parse(a.body) : std::nullopt;
                    if (const Json* l = body ? body->Get("locations") : nullptr; l != nullptr && l->kind == Json::Kind::Array) {
                        for (const Json& x : l->array) {
                            if (x.kind == Json::Kind::String) names.push_back(x.string);
                        }
                    }
                    Log("randomizer: OOTRR's plando options: " + std::to_string(names.size()) + " locations" +
                        (a.status == 200 ? std::string() : " (" + (a.error.empty() ? "status " + std::to_string(a.status) : a.error) + ")"));
                }
                const std::lock_guard lock(mutex_);
                locations_ = std::move(names);
                break;
            }
            case Job::What::kSummary: {
                if (!Schema()) DoSchema();
                const auto schema = Schema();
                const auto ootrr = hooks_.ootrr ? hooks_.ootrr() : std::nullopt;
                std::string words;  // (no OOTRR or no schema: nothing said, the row keeps its own help)
                std::optional<Values> decoded;
                std::string logic;  // (rando-log-full-settings-0153: for the log, whatever else is changed)
                if (ootrr && schema) {
                    const Settings s = DoDecode(*ootrr, job.text);
                    if (stop_) break;
                    if (s.ok) {
                        decoded = s.settings;
                        logic = CoopRandoSchema::Labelled(*schema, s.settings, "logic_rules");
                        words = CoopRandoSchema::Summary(*schema, s.settings, 2);
                        // (OOTRR's warnings as sentences after it, on the same line: the row's help shows its first page alone and
                        // a line end would end that page, leaving the warnings unseen; the log line stays one line)
                        for (const std::string& w : s.warnings) words += (words.back() == '.' ? " OOTRR: " : ". OOTRR: ") + w;
                    } else {
                        words = "OOTRR cannot read this string: " + s.error;
                    }
                    Log("randomizer: settings string " + job.text.substr(0, 16) + "...: " + words +
                        (logic.empty() ? std::string() : " [" + logic + "]"));
                }
                const std::lock_guard lock(mutex_);
                if (summaries_.size() >= 32) {
                    summaries_.clear();
                    decoded_.clear();
                }
                summaries_[job.text] = words;
                if (decoded) decoded_[job.text] = std::move(*decoded);
                if (summary_asked_ == job.text) summary_asked_.clear();
                break;
            }
        }
        {
            const std::lock_guard lock(mutex_);
            running_ = false;
        }
        idle_.notify_all();
    }
    {
        const std::lock_guard lock(mutex_);
        running_ = false;
        queue_.clear();
    }
    idle_.notify_all();
}

void Tool::DoSchema() {
    const auto ootrr = hooks_.ootrr ? hooks_.ootrr() : std::nullopt;
    const auto fail = [&](const std::string& why) {
        Log("randomizer: OOTRR's settings: " + why);
        const std::lock_guard lock(mutex_);
        schema_.reset();
        schema_key_.clear();
        problem_ = why;
    };
    if (!ootrr) return fail("no OOTRR program");
    const std::string key = CoopRando::OotrrKey(*ootrr);
    {
        const std::lock_guard lock(mutex_);
        if (schema_ && !key.empty() && schema_key_ == key) return;
    }
    std::error_code ec;
    const fs::path cache = hooks_.control / (std::string(kSchemaPrefix) + key + ".json");
    std::string why;
    std::optional<CoopRandoSchema::Schema> schema;
    if (!key.empty()) {
        if (const std::string text = ReadAll(cache); !text.empty()) schema = CoopRandoSchema::Parse(text, &why);
    }
    if (!schema) {
        fs::create_directories(Stage(), ec);
        const fs::path out = Stage() / ("dump-" + std::to_string(++calls_) + ".txt");
        fs::remove(out, ec);
        const int code = hooks_.run(*ootrr, {"settings-dump", "--compact"}, out, {}, {},
                                    std::chrono::duration_cast<std::chrono::milliseconds>(kDumpLimit), &stop_);
        const std::string text = ReadAll(out);
        fs::remove(out, ec);
        if (code == CoopRando::kStopped || stop_) return;
        if (code != 0) {
            const std::string said = LastLine(text);
            return fail("settings-dump " + CoopRando::ExitText(code, kDumpLimit) + (said.empty() ? "" : ": " + said));
        }
        const std::string_view json = JsonPart(text);
        schema = CoopRandoSchema::Parse(json, &why);
        if (!schema) return fail(why);
        if (!key.empty()) {
            // Kept for this OOTRR; the files of OOTRRs before it go (design N6).
            fs::create_directories(hooks_.control, ec);
            for (fs::directory_iterator it(hooks_.control, ec), end; !ec && it != end; it.increment(ec)) {
                const std::string name = CoopMods::ToUtf8(it->path().filename());
                if (name.rfind(kSchemaPrefix, 0) == 0 && it->path() != cache) {
                    std::error_code rm;
                    fs::remove(it->path(), rm);
                }
            }
            WriteAll(cache, std::string(json));
        }
    }
    const std::string release = ReleaseOf(*ootrr);
    Log("randomizer: OOTRR" + (release.empty() ? std::string() : " " + release) + " has " +
        CoopRandoSchema::CountLine(*schema));
    const std::lock_guard lock(mutex_);
    schema_ = std::make_shared<const CoopRandoSchema::Schema>(std::move(*schema));
    schema_key_ = key;
    problem_.clear();
}

Settings Tool::DoDecode(const fs::path& ootrr, const std::string& text) {
    std::error_code ec;
    fs::create_directories(Stage(), ec);
    const fs::path out = Stage() / ("decode-" + std::to_string(++calls_) + ".txt");
    fs::remove(out, ec);
    const int code = hooks_.run(ootrr, {"settings-dump", "--decode", text}, out, {}, {},
                                std::chrono::duration_cast<std::chrono::milliseconds>(kCallLimit), &stop_);
    const std::string said = ReadAll(out);
    fs::remove(out, ec);
    return ReadDecoded(said, code);
}

Answer Tool::Serve(const fs::path& ootrr, std::string_view path, const std::string& body, int* code) {
    std::error_code ec;
    fs::create_directories(Stage(), ec);
    const std::string n = std::to_string(++calls_);
    const fs::path in = Stage() / ("encode-" + n + ".req");
    const fs::path out = Stage() / ("encode-" + n + ".txt");
    fs::remove(in, ec);
    fs::remove(out, ec);
    const std::string token = Token(hooks_.entropy);
    *code = 0;
    if (!WriteAll(in, Request(path, body, token))) {
        Answer a;
        a.error = "the request file could not be written";
        return a;
    }
    *code = hooks_.run(ootrr, {"serve", "--stdio", "--no-update-check"}, out, in, {std::string(kTokenEnv) + "=" + token},
                       std::chrono::duration_cast<std::chrono::milliseconds>(kCallLimit), &stop_);
    const std::string said = ReadAll(out);
    fs::remove(in, ec);
    fs::remove(out, ec);
    return ReadAnswer(said, token);
}

Settings Tool::DoEncode(const fs::path& ootrr, const Values& values) {
    int code = 0;
    const Answer a = Serve(ootrr, "/api/settings/encode", EncodeBody(values), &code);
    Settings s;
    if (a.status == 0 && code != 0) {
        s.error = a.error + " (" + CoopRando::ExitText(code, kCallLimit) + ")";
        return s;
    }
    return ReadEncoded(a);
}

std::vector<std::string> Tool::Locations(const Values& values) {
    {
        const std::lock_guard lock(mutex_);
        if (locations_asked_ || stop_) return locations_;
        locations_asked_ = true;
    }
    Queue({Job::What::kOptions, 0, {}, values});
    return {};
}

}  // namespace CoopRandoTool
