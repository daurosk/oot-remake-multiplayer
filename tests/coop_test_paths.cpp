#include "coop_test_paths.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace coop_test {
namespace {

std::filesystem::path ProgramDir() {
#ifdef _WIN32
    std::vector<wchar_t> buf(32768);
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    return std::filesystem::path(std::wstring(buf.data(), n)).parent_path();
#elif defined(__APPLE__)
    std::vector<char> buf(4096);
    uint32_t size = static_cast<uint32_t>(buf.size());
    if (_NSGetExecutablePath(buf.data(), &size) != 0) return {};
    return std::filesystem::weakly_canonical(buf.data()).parent_path();
#else
    std::error_code ec;
    return std::filesystem::read_symlink("/proc/self/exe", ec).parent_path();
#endif
}

// Line 1 source dir, line 2 sample mod, line 3 sample mod.json. Missing file: a loud stop, not a wrong path.
const std::vector<std::string>& Lines() {
    static const std::vector<std::string> lines = [] {
        const auto path = ProgramDir() / "coop_test_paths.txt";
        std::ifstream in(path);
        std::vector<std::string> out;
        for (std::string l; std::getline(in, l);) {
            if (!l.empty() && l.back() == '\r') l.pop_back();
            out.push_back(l);
        }
        if (out.size() < 3) {
            std::fprintf(stderr, "coop_tests: %s is missing or short (CMake writes it beside the program)\n",
                         path.string().c_str());
            std::abort();
        }
        return out;
    }();
    return lines;
}

}  // namespace

const std::string& SourceDir() { return Lines()[0]; }
const std::string& SampleMod() { return Lines()[1]; }
const std::string& SampleModJson() { return Lines()[2]; }

}  // namespace coop_test
