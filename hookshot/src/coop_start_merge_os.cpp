// SPDX-License-Identifier: GPL-3.0-or-later
// The OS calls of the start (coop_start_merge.h): v4's profile edit lock and in-place write (launcher-profile edit.rs,
// file.rs write_in_place), and the kit's merge run hidden with a time limit (v3 patch 0011's coop_merge_spawn, moved
// here as it was).
#include "coop_start_merge.h"
#include "coop_start_merge_os.h"
#include "coop_child_env.h"

#include <chrono>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace CoopStartMerge {

namespace fs = std::filesystem;

namespace {

#ifdef _WIN32
std::string LastError() {
    return "error " + std::to_string(GetLastError());
}

// The whole of `text` to a file opened with `how` (CREATE_ALWAYS: the .bak; OPEN_ALWAYS: in place, then cut).
bool WriteFileAll(const fs::path& p, const std::string& text, DWORD how, std::string* error, bool* opened) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, how,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        *error = LastError();
        *opened = false;
        return false;
    }
    *opened = true;
    DWORD done = 0;
    bool ok = WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &done, nullptr) && done == text.size() &&
              SetEndOfFile(h) && FlushFileBuffers(h);
    if (!ok) *error = LastError();
    CloseHandle(h);
    return ok;
}

class WinIo final : public Io {
public:
    ~WinIo() override { ReleaseLock(); }
    Lock TakeLock(const fs::path& profile, std::string* error) override {
        h_ = CreateFileW((profile / kEditLock).c_str(), GENERIC_READ | GENERIC_WRITE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h_ == INVALID_HANDLE_VALUE) {
            *error = LastError();
            return Lock::kDenied;
        }
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(kLockWaitMs);
        for (;;) {
            OVERLAPPED o{};
            if (LockFileEx(h_, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, MAXDWORD, MAXDWORD, &o)) {
                locked_ = true;
                return Lock::kOk;
            }
            const DWORD e = GetLastError();
            if (e != ERROR_LOCK_VIOLATION && e != ERROR_IO_PENDING) {
                *error = "error " + std::to_string(e);
                ReleaseLock();
                return Lock::kDenied;
            }
            if (std::chrono::steady_clock::now() >= end) {
                ReleaseLock();
                return Lock::kBusy;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    void ReleaseLock() override {
        if (h_ == INVALID_HANDLE_VALUE) return;
        if (locked_) {
            OVERLAPPED o{};
            UnlockFileEx(h_, 0, MAXDWORD, MAXDWORD, &o);
            locked_ = false;
        }
        CloseHandle(h_);
        h_ = INVALID_HANDLE_VALUE;
    }
    Write WriteInPlace(const fs::path& file, const std::string& text, std::string* error) override {
        fs::path bak = file;
        bak += ".bak";
        bool opened = false;
        if (!WriteFileAll(bak, text, CREATE_ALWAYS, error, &opened)) {
            if (!opened) return Write::kDenied;   // (nothing changed)
            DeleteFileW(bak.c_str());
            return Write::kDenied;
        }
        if (!WriteFileAll(file, text, OPEN_ALWAYS, error, &opened)) return Write::kFailed;   // (the .bak kept)
        DeleteFileW(bak.c_str());
        return Write::kOk;
    }

private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
    bool locked_ = false;
};
#else
bool WriteFd(const fs::path& p, const std::string& text, int flags, std::string* error, bool* opened) {
    const int fd = open(p.c_str(), flags | O_WRONLY | O_CLOEXEC, 0644);
    if (fd < 0) {
        *error = std::strerror(errno);
        *opened = false;
        return false;
    }
    *opened = true;
    std::size_t done = 0;
    while (done < text.size()) {
        const ssize_t n = write(fd, text.data() + done, text.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        done += static_cast<std::size_t>(n);
    }
    const bool ok = done == text.size() && ftruncate(fd, static_cast<off_t>(text.size())) == 0 && fsync(fd) == 0;
    if (!ok) *error = std::strerror(errno);
    close(fd);
    return ok;
}

class PosixIo final : public Io {
public:
    ~PosixIo() override { ReleaseLock(); }
    Lock TakeLock(const fs::path& profile, std::string* error) override {
        fd_ = open((profile / kEditLock).c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (fd_ < 0) {
            *error = std::strerror(errno);
            return Lock::kDenied;
        }
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(kLockWaitMs);
        for (;;) {
            if (flock(fd_, LOCK_EX | LOCK_NB) == 0) return Lock::kOk;
            if (errno != EWOULDBLOCK && errno != EINTR) {
                *error = std::strerror(errno);
                ReleaseLock();
                return Lock::kDenied;
            }
            if (std::chrono::steady_clock::now() >= end) {
                ReleaseLock();
                return Lock::kBusy;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    void ReleaseLock() override {
        if (fd_ < 0) return;
        close(fd_);   // (frees the flock)
        fd_ = -1;
    }
    Write WriteInPlace(const fs::path& file, const std::string& text, std::string* error) override {
        fs::path bak = file;
        bak += ".bak";
        bool opened = false;
        if (!WriteFd(bak, text, O_CREAT | O_TRUNC, error, &opened)) {
            if (opened) unlink(bak.c_str());
            return Write::kDenied;
        }
        if (!WriteFd(file, text, O_CREAT, error, &opened)) return Write::kFailed;
        unlink(bak.c_str());
        return Write::kOk;
    }

private:
    int fd_ = -1;
};
#endif

}  // namespace

std::unique_ptr<Io> RealIo() {
#ifdef _WIN32
    return std::make_unique<WinIo>();
#else
    return std::make_unique<PosixIo>();
#endif
}

int Spawn(const std::string& python, const std::vector<std::string>& args, const fs::path& out_path,
          unsigned long limit_ms, unsigned long* code) {
#ifdef _WIN32
    const auto widen = [](const std::string& s) {
        std::wstring w(static_cast<std::size_t>(MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                                                                    nullptr, 0)),
                       L'\0');
        if (!w.empty()) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(),
                                            static_cast<int>(w.size()));
        return w;
    };
    std::wstring cmd = L"\"" + widen(python) + L"\"";
    for (const std::string& a : args) {
        cmd += (a.rfind("--", 0) == 0 || a == "-I" || a == "-B") ? L" " + widen(a) : L" \"" + widen(a) + L"\"";
    }
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE;
    HANDLE out = CreateFileW(out_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                             nullptr);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    PROCESS_INFORMATION pi{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul;
    si.hStdOutput = si.hStdError = out;
    const std::wstring exe = widen(python);
    const BOOL ok = out != INVALID_HANDLE_VALUE &&
                    CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr,
                                   &si, &pi);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) return 0;
    int done = 1;
    if (WaitForSingleObject(pi.hProcess, static_cast<DWORD>(limit_ms)) != WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
        done = -1;
    }
    DWORD c = 1;
    GetExitCodeProcess(pi.hProcess, &c);
    *code = c;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return done;
#else
    // (argv and the helper's environment made before the fork: no allocation in the child. fix-linux-child-env-steam-0152:
    // the Python gets no Steam LD_PRELOAD / runtime LD_LIBRARY_PATH / PYTHON*, coop_child_env.h)
    std::vector<char*> argv;
    argv.push_back(const_cast<char*>(python.c_str()));
    for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    std::vector<std::string> env = CoopChildEnv::FromEnviron();
    std::vector<char*> envp;
    for (std::string& e : env) envp.push_back(e.data());
    envp.push_back(nullptr);
    const pid_t pid = fork();
    if (pid < 0) return 0;
    if (pid == 0) {
        const int fd = open(out_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644), nul = open("/dev/null", O_RDONLY);
        if (fd >= 0) dup2(fd, 1), dup2(fd, 2);
        if (nul >= 0) dup2(nul, 0);
        execve(python.c_str(), argv.data(), envp.data());
        _exit(127);
    }
    int status = 0, done = 0;
    for (unsigned long waited = 0; !done; waited += 50) {
        const pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid || r < 0) {
            done = 1;
        } else if (waited >= limit_ms) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            done = -1;
        } else {
            usleep(50000);
        }
    }
    *code = WIFEXITED(status) ? static_cast<unsigned long>(WEXITSTATUS(status)) : 1;
    if (done == 1 && *code == 127) return 0;   // (the exec failed)
    return done;
#endif
}

}  // namespace CoopStartMerge
