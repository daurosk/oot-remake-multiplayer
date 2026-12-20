// rca-server-silent-exit-0144: the words of coop_server's last line (exit_line.hpp).
#include <doctest/doctest.h>

#include <stdexcept>

#include "exit_line.hpp"

using namespace coop::server;

TEST_CASE("exit line: every stop reason has its own words") {
  CHECK(std::string(stop_reason_text(StopReason::kRunFor)) == "--run-for-ms ran out");
  CHECK(std::string(stop_reason_text(StopReason::kSigint)) == "SIGINT (Ctrl+C)");
  CHECK(std::string(stop_reason_text(StopReason::kSigterm)) == "SIGTERM");
  CHECK(std::string(stop_reason_text(StopReason::kSigbreak)) == "SIGBREAK (Ctrl+Break)");
  CHECK(std::string(stop_reason_text(StopReason::kWindowClosed)) == "the window was closed");
  CHECK(std::string(stop_reason_text(StopReason::kLogoff)) == "Windows logoff");
  CHECK(std::string(stop_reason_text(StopReason::kShutdown)) == "Windows shutdown");
  CHECK(std::string(stop_reason_text(StopReason::kNone)) == "asked to stop");
}

TEST_CASE("exit line: the terminate handler names the error in flight") {
  CHECK(unhandled_error_line(std::make_exception_ptr(std::runtime_error("bad state"))) ==
        "coop_server: ended: unhandled error: bad state");
  CHECK(unhandled_error_line(std::make_exception_ptr(42)) ==
        "coop_server: ended: unhandled error: an exception that is not a std::exception");
  CHECK(unhandled_error_line(nullptr) == "coop_server: ended: unhandled error: std::terminate with no exception");
}
