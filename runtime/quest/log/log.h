// Quest runtime logging: one function. Android: the system log, tag "EVR", priority INFO. Elsewhere: stderr.
// Every line starts with "[EVR] " on both, so a filter on the tag or on the text finds it.
#pragma once

namespace evr::quest::log {

void Log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// Waits until the log file has what was logged so far, `ms` at most. Safe in a signal handler.
void Flush(unsigned ms);

}  // namespace evr::quest::log
