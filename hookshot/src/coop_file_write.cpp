// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_file_write.h"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <system_error>
#include <thread>
#include <utility>

namespace CoopFileWrite {

namespace fs = std::filesystem;

namespace {

std::string Ascii(const std::string& s) {
    std::string out;
    for (const char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u == '\r' || u == '\n') continue;
        out += u < 0x80 ? c : '?';
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// A refusal another program's open handle (or a scanner's) causes, which goes away by itself.
bool Passing(const std::error_code& ec) {
#ifdef _WIN32
    if (ec.category() == std::system_category()) {
        const int v = ec.value();
        return v == 5 || v == 32 || v == 33;   // ERROR_ACCESS_DENIED, ERROR_SHARING_VIOLATION, ERROR_LOCK_VIOLATION
    }
#endif
    return ec == std::errc::permission_denied || ec == std::errc::device_or_resource_busy ||
           ec == std::errc::text_file_busy;
}

bool Fail(Failure* why, const fs::path& p, const char* step, const std::error_code& ec) {
    if (why != nullptr) {
        const std::u8string name = p.filename().u8string();
        why->file.assign(name.begin(), name.end());
        why->step = step;
        why->code = ec.value();
        why->message = Ascii(ec.message());
    }
    return false;
}

std::function<void()>& TestWait() {
    static std::function<void()> wait;
    return wait;
}

void Wait() {
    if (TestWait()) {
        TestWait()();
        return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(kWaitMs));
}

// A file of ours made writable (a read-only one cannot be replaced or moved over on Windows).
void Writable(const fs::path& p) {
    std::error_code ec;
    const fs::file_status s = fs::status(p, ec);
    if (!ec && fs::exists(s) && (s.permissions() & fs::perms::owner_write) == fs::perms::none) {
        fs::permissions(p, fs::perms::owner_write, fs::perm_options::add, ec);
    }
}

std::FILE* OpenNew(const fs::path& tmp, std::error_code& ec) {
    errno = 0;
#ifdef _WIN32
    std::FILE* f = _wfopen(tmp.c_str(), L"wb");
#else
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
#endif
    if (f == nullptr) ec = std::error_code(errno != 0 ? errno : EIO, std::generic_category());
    return f;
}

}  // namespace

std::string Failure::Text() const {
    return file + " (" + step + ": error " + std::to_string(code) + (message.empty() ? "" : ", " + message) + ")";
}

void SetWaitForTest(std::function<void()> wait) { TestWait() = std::move(wait); }

bool WriteWhole(const fs::path& p, const std::string& text, Failure* why) {
    fs::path tmp = p;   // (never p.string(): the narrow form names another file for a folder outside the PC's code page)
    tmp += ".new";
    std::error_code ec;
    // A leftover .new of an earlier failure: replaced (a read-only one made writable first).
    Writable(tmp);
    std::FILE* f = nullptr;
    for (int t = 0; t < kTries; ++t) {
        ec.clear();
        f = OpenNew(tmp, ec);
        if (f != nullptr || !Passing(ec)) break;
        Wait();
    }
    if (f == nullptr) return Fail(why, p, "open", ec);
    errno = 0;
    bool done = text.empty() || std::fwrite(text.data(), 1, text.size(), f) == text.size();
    done = done && std::fflush(f) == 0;
    int werr = errno;
    if (std::fclose(f) != 0 && done) {
        done = false;
        werr = errno;
    }
    if (!done) {
        const std::error_code wec(werr != 0 ? werr : EIO, std::generic_category());
        std::error_code rm;
        fs::remove(tmp, rm);
        return Fail(why, p, "write", wec);
    }
    Writable(p);
    for (int t = 0; t < kTries; ++t) {
        ec.clear();
        fs::rename(tmp, p, ec);
        if (!ec || !Passing(ec)) break;
        Wait();
    }
    if (ec) {
        std::error_code rm;
        fs::remove(tmp, rm);
        return Fail(why, p, "move", ec);
    }
    return true;
}

}  // namespace CoopFileWrite
