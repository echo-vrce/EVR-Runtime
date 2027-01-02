// logs/log_trim.h: evr-runtime.log keeps the last 3 days and never more than 10 MB (log_pick.h: KeepFrom). At a run's first line the
// old days go; a log that grows past the limit while the game runs is cut to its newest 5 MB. PC and Quest, only on the log's own
// thread, so the game never waits. Tests: tests/logs/test_logs.cpp.
#pragma once

#include <sys/stat.h>

#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>

#include "log_pick.h"

namespace evr_logs {

/// Seconds since 1970 of the clock on the wall.
inline std::int64_t WallClock(std::int64_t utc) {
  const auto t = static_cast<std::time_t>(utc);
  std::tm l{};
#ifdef _WIN32
  localtime_s(&l, &t);
#else
  localtime_r(&t, &l);
#endif
  return DayNumber(l.tm_year + 1900, l.tm_mon + 1, l.tm_mday) * kDay + l.tm_hour * 3600 + l.tm_min * 60 + l.tm_sec;
}

struct Tail {
  std::string text;
  bool there = false;
  bool cut = false;          // the file is larger
  std::int64_t changed = 0;  // seconds since 1970, UTC
};
/// A file's last `most` bytes.
inline Tail ReadTail(const std::string& path, std::size_t most) {
  Tail t;
#ifdef _WIN32
  struct _stat64 st {};
  if (_stat64(path.c_str(), &st) != 0) return t;
#else
  struct stat st {};
  if (::stat(path.c_str(), &st) != 0) return t;
#endif
  FILE* const f = std::fopen(path.c_str(), "rb");
  if (f == nullptr) return t;
  const auto size = static_cast<std::uint64_t>(st.st_size);
  const std::uint64_t from = size > most ? size - most : 0;
#ifdef _WIN32
  t.there = _fseeki64(f, static_cast<long long>(from), SEEK_SET) == 0;
#else
  t.there = fseeko(f, static_cast<off_t>(from), SEEK_SET) == 0;
#endif
  if (t.there) {
    t.text.resize(static_cast<std::size_t>(size - from));
    t.text.resize(std::fread(t.text.data(), 1, t.text.size(), f));  // it may have grown: the rest is for next time
    t.cut = from != 0;
    t.changed = static_cast<std::int64_t>(st.st_mtime);
  }
  std::fclose(f);
  return t;
}

/// What is left of the log at `path`, of `size` bytes. False: nothing to cut off, or it cannot be read.
inline bool Trimmed(const std::string& path, std::uint64_t size, std::string* kept) {
  Tail t = ReadTail(path, size > kLogMost ? kLogKeep : kLogMost);
  if (!t.there) return false;
  const std::size_t from = KeepFrom(t.text, t.cut, WallClock(t.changed), WallClock(static_cast<std::int64_t>(std::time(nullptr))));
  if (from == 0 && !t.cut) return false;
  t.text.erase(0, from);
  *kept = std::move(t.text);
  return true;
}

}  // namespace evr_logs
