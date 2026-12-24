// One log function in evr-runtime.so: evr::Log (runtime/include/evr/core.h, implemented for Android in
// platform/files_quest.cpp). This file keeps the short printf-style log::Log the hook engine and game/ call, formats
// the line and hands it to evr::Log with the "[EVR] " prefix, so every line goes through one place: the Android log
// (tag EVR) and <data>/evr-runtime.log once the data folder is set.
//
// Why evr::Log is the one kept: it is the PC runtime's own interface (core.h), which the shared code to be ported
// (cdn, resources, ...) already calls, and it also writes the PC's log file. log::Log is only a formatter in front.
//
// The test programs (reloc_test, e2e_test, module_test, bti_test) link the hook engine without the platform layer:
// evr::Log is declared weak here, and when it is not linked in this falls back to printing the line itself.
#include "log/log.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>

#if defined(__ANDROID__)
#include <android/log.h>
#endif

// The declarations of runtime/include/evr/core.h, repeated token for token (not included: the container tests mount
// runtime/quest alone), with evr::Log made a weak reference.
namespace evr {
enum class LogLevel { Info, Warning, Error };
void Log(LogLevel level, const char* format, ...) __attribute__((weak));
void FlushLog(unsigned ms) __attribute__((weak));
}  // namespace evr

namespace evr::quest::log {

void Flush(unsigned ms) {
    if (&evr::FlushLog != nullptr) evr::FlushLog(ms);
}

void Log(const char* fmt, ...) {
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    if (&evr::Log != nullptr) {
        evr::Log(evr::LogLevel::Info, "[EVR] %s", msg);
        return;
    }
#if defined(__ANDROID__)
    __android_log_print(ANDROID_LOG_INFO, "EVR", "[EVR] %s", msg);
    if (std::getenv("EVR_LOG_STDERR")) std::fprintf(stderr, "[EVR] %s\n", msg);  // test programs from adb shell
#else
    std::fprintf(stderr, "[EVR] %s\n", msg);
#endif
}

}  // namespace evr::quest::log
