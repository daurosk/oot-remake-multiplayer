// tests: the hook's LOG_* macros for trial_trips_test.cpp, with std::format in fmt's place (the tests build no fmt).
#pragma once
#include <fmt/format.h>

#include <string>
#include <utility>

#include "coop_runtime.h"

namespace CoopTestLog {
template <typename... Args>
void Line(const char* level, std::format_string<Args...> format, Args&&... args) {
    CoopRuntime::Log(std::string(level) + std::format(format, std::forward<Args>(args)...));
}
}  // namespace CoopTestLog

#define LOG_INFO(category, ...) ::CoopTestLog::Line("", __VA_ARGS__)
#define LOG_WARNING(category, ...) ::CoopTestLog::Line("warning: ", __VA_ARGS__)
#define LOG_ERROR(category, ...) ::CoopTestLog::Line("error: ", __VA_ARGS__)
