#pragma once

// Why coop_server stops or ends (rca-server-silent-exit-0144). The server writes one line on every
// way out it can see: 'coop_server: stopping: <why>' when it is asked to stop (a signal, a closed
// window, --run-for-ms), 'coop_server: ended: <why>' when it ends otherwise (an unhandled error, a
// crash, exit() without a stop). A kill from outside (TerminateProcess, a closed job object,
// SIGKILL, power) cannot write anything: a log whose last line is neither was killed from outside.

#include <exception>
#include <string>

namespace coop::server {

enum class StopReason : int { kNone = 0, kRunFor, kSigint, kSigterm, kSigbreak, kWindowClosed, kLogoff, kShutdown };

inline const char* stop_reason_text(StopReason why) {
  switch (why) {
    case StopReason::kRunFor: return "--run-for-ms ran out";
    case StopReason::kSigint: return "SIGINT (Ctrl+C)";
    case StopReason::kSigterm: return "SIGTERM";
    case StopReason::kSigbreak: return "SIGBREAK (Ctrl+Break)";
    case StopReason::kWindowClosed: return "the window was closed";
    case StopReason::kLogoff: return "Windows logoff";
    case StopReason::kShutdown: return "Windows shutdown";
    case StopReason::kNone: break;
  }
  return "asked to stop";
}

// The line std::terminate writes for `error` (the exception in flight; null: none).
inline std::string unhandled_error_line(std::exception_ptr error) {
  std::string what = "std::terminate with no exception";
  if (error) {
    try {
      std::rethrow_exception(error);
    } catch (const std::exception& e) {
      what = e.what();
    } catch (...) {
      what = "an exception that is not a std::exception";
    }
  }
  return "coop_server: ended: unhandled error: " + what;
}

}  // namespace coop::server
