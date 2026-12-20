#ifndef CRASH_LOG_H
#define CRASH_LOG_H

#include <string>

// Keeps the call addresses of the last panic in RTC memory, which survives the restart.
namespace CrashLog {
// JSON object members (without braces) describing the last restart
std::string GetJsonFields();
}  // namespace CrashLog

#endif  // CRASH_LOG_H
