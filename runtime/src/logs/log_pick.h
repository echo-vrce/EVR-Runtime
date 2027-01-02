// logs/log_pick.h: which lines of our two logs go into an upload, and what is taken out of them. The log server refuses a whole
// upload for one line that does not look like a log line (it has the same rules), so only such lines go in.
//
// Lines of evr-runtime.log have a time but no date. A run writes its date at its start (DateLine); before the first of those, the
// file's last change dates the newest line and a line with a later time than the one after it is a day older.
//
// Pure logic, header only: PC and Quest. Tests: tests/logs/test_logs.cpp.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "../../quest/log/redact.h"

namespace evr_logs {

inline constexpr const char* kRuntimeLog = "evr-runtime.log";
inline constexpr const char* kLoaderLog = "evr-loader.log";
inline constexpr std::size_t kRuntimeMost = 3u << 20, kLoaderMost = 512u << 10;  // of an upload; the server takes 4 MB
inline constexpr std::size_t kLineMost = 2000;
inline constexpr int kExtraMost = 200;  // indented lines under one line (a crash's registers and calls)
inline constexpr std::int64_t kDay = 86400;

/// Days since 1970 of a date.
inline std::int64_t DayNumber(int y, int m, int d) {
  y -= m <= 2;
  const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
  const std::int64_t yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

inline constexpr const char* kDateMark = "[EVR.LOGS] date ";
/// The line a run writes at its start.
inline std::string DateLine(int y, int m, int d) {
  char b[64];
  std::snprintf(b, sizeof b, "%s%04d-%02d-%02d", kDateMark, y, m, d);
  return b;
}

namespace detail {

inline int Number(std::string_view s, std::size_t at, std::size_t digits) {
  if (at + digits > s.size()) return -1;
  int v = 0;
  for (std::size_t i = at; i < at + digits; ++i) {
    if (s[i] < '0' || s[i] > '9') return -1;
    v = v * 10 + (s[i] - '0');
  }
  return v;
}

/// Seconds of the day of "03:39:54.123 I text", -1 for any other line.
inline int RuntimeTime(std::string_view l) {
  if (l.size() < 16 || l[2] != ':' || l[5] != ':' || l[8] != '.' || l[12] != ' ' || l[14] != ' ' || l[15] == ' ') return -1;
  if (l[13] != 'I' && l[13] != 'W' && l[13] != 'E') return -1;
  const int h = Number(l, 0, 2), m = Number(l, 3, 2), s = Number(l, 6, 2);
  if (h < 0 || h > 23 || m < 0 || m > 59 || s < 0 || s > 59 || Number(l, 9, 3) < 0) return -1;
  return h * 3600 + m * 60 + s;
}

/// The time of "1798429190 text", -1 for any other line.
inline std::int64_t LoaderTime(std::string_view l) {
  if (l.size() < 12 || l[0] != '1' || l[10] != ' ' || l[11] == ' ') return -1;
  const int high = Number(l, 0, 5), low = Number(l, 5, 5);
  return high < 0 || low < 0 ? -1 : std::int64_t{high} * 100000 + low;
}

/// Printable, not too long, nothing private; `head` bytes at the start (the time) stay as they are.
inline std::string Clean(std::string_view l, std::size_t head) {
  std::string rest = evr::log::Redact(std::string(l.substr(head)));
  std::string out(l.substr(0, head));
  for (const char c : rest) {
    if (out.size() >= kLineMost) break;
    const auto u = static_cast<unsigned char>(c);
    out += u >= 0x20 && u <= 0x7E ? c : c == '\t' ? ' ' : '?';
  }
  while (out.size() > head && out.back() == ' ') out.pop_back();
  return out;
}

inline bool Extra(std::string_view l) {
  return l.size() > 2 && l[0] == ' ' && l[1] == ' ' && l.find_first_not_of(" \t") != std::string_view::npos;
}

/// The lines of `text` without their ends; a first one that may be cut off (`cut`) is left out.
inline std::vector<std::string_view> Lines(std::string_view text, bool cut) {
  std::vector<std::string_view> out;
  if (cut) {
    const std::size_t e = text.find('\n');
    if (e == std::string_view::npos) return out;
    text.remove_prefix(e + 1);
  }
  while (!text.empty()) {
    const std::size_t e = text.find('\n');
    std::string_view l = text.substr(0, e);
    if (!l.empty() && l.back() == '\r') l.remove_suffix(1);
    out.push_back(l);
    if (e == std::string_view::npos) break;
    text.remove_prefix(e + 1);
  }
  return out;
}

/// Lines that say little and come by the thousand: they go first when there is too much.
inline bool Noise(std::string_view l) {
  return l.find("[EVR.PERF]") == 15 || l.find("[EVR.EVENT] seen") == 15 || l.find("[EVR.ACTOR]") == 15;
}

/// The picked lines, newest `most` bytes, never starting with an indented one. From the end back: cleaning a line is slow, and of a
/// large log most lines do not go in.
inline std::string Join(const std::vector<std::string_view>& lines, const std::vector<std::size_t>& heads, std::size_t from,
                        std::size_t most) {
  std::size_t raw = 0;
  for (std::size_t i = from; i < lines.size(); ++i) raw += lines[i].size() + 1;
  const bool tooMuch = raw > most;
  std::vector<std::string> out;  // the newest first
  std::size_t bytes = 0, end = lines.size();
  for (std::size_t i = lines.size(); i-- > from;) {
    if (heads[i] == 0) continue;
    const std::size_t next = end;
    end = i;
    if (tooMuch && Noise(lines[i])) continue;
    std::vector<std::string> group{Clean(lines[i], heads[i])};
    if (group[0].size() <= heads[i] || group[0][heads[i]] == ' ') continue;
    std::size_t size = group[0].size() + 1;
    int extra = 0;
    for (std::size_t k = i + 1; k < next && extra < kExtraMost; ++k) {
      if (!Extra(lines[k])) continue;
      ++extra;
      std::string l = Clean(lines[k], 2);
      if (l.size() <= 2) continue;
      size += l.size() + 1;
      group.push_back(std::move(l));
    }
    if (bytes + size > most) break;
    bytes += size;
    for (std::size_t k = group.size(); k-- > 0;) out.push_back(std::move(group[k]));
  }
  std::string text;
  text.reserve(bytes);
  for (std::size_t i = out.size(); i-- > 0;) text += out[i], text += '\n';
  return text;
}

/// Which lines of evr-runtime.log are of the last `days` days: `heads` gets 15 for each that begins with a time. The first one's index.
inline std::size_t Recent(const std::vector<std::string_view>& lines, std::int64_t changed, std::int64_t now, int days,
                          std::vector<std::size_t>* heads) {
  const std::int64_t oldest = now - days * kDay;
  // Threads write a little out of order; a clock set back by an hour in autumn is no new day either.
  constexpr int kSlack = 3700;
  std::vector<int> times(lines.size());
  std::vector<std::int64_t> days_of(lines.size(), 0);
  // From a run's date on, days go forward.
  std::size_t dated = lines.size();
  std::int64_t day = 0;
  int last = 0;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const int t = times[i] = RuntimeTime(lines[i]);
    if (t < 0) continue;
    const std::size_t mark = lines[i].find(kDateMark);
    int y = -1, m = -1, d = -1;
    if (mark == 15) {
      const std::size_t at = mark + std::strlen(kDateMark);
      y = Number(lines[i], at, 4), m = Number(lines[i], at + 5, 2), d = Number(lines[i], at + 8, 2);
    }
    if (y > 2000 && m >= 1 && m <= 12 && d >= 1 && d <= 31) {
      day = DayNumber(y, m, d);
      if (dated == lines.size()) dated = i;
    } else if (dated != lines.size() && t + kSlack < last) {
      ++day;
    }
    last = t;
    days_of[i] = day;
  }
  // Before the first date (a log of an older version) they go back, from there or from the file's last change.
  day = dated == lines.size() ? changed / kDay : days_of[dated];
  last = dated == lines.size() ? static_cast<int>(changed % kDay) : times[dated];
  for (std::size_t i = dated; i-- > 0;) {
    if (times[i] < 0) continue;
    if (times[i] > last + kSlack) --day;
    last = times[i];
    days_of[i] = day;
  }
  std::size_t from = lines.size();
  for (std::size_t i = lines.size(); i-- > 0;) {
    if (times[i] < 0) continue;
    if (days_of[i] * kDay + times[i] < oldest) break;
    (*heads)[i] = 15;
    from = i;
  }
  return from;
}

}  // namespace detail

/// evr-runtime.log's lines of the last `days` days. `now` and `changed` (the file's last change) are seconds since 1970 in local
/// time; `cut`: `text` is the end of a larger file.
inline std::string PickRuntime(std::string_view text, bool cut, std::int64_t changed, std::int64_t now, int days,
                               std::size_t most = kRuntimeMost) {
  using namespace detail;
  const std::vector<std::string_view> lines = Lines(text, cut);
  std::vector<std::size_t> heads(lines.size(), 0);
  const std::size_t from = Recent(lines, changed, now, days, &heads);
  return Join(lines, heads, from, most);
}

// ---- the log keeps itself small ----

inline constexpr std::size_t kLogMost = 10u << 20;  // larger than this and it is cut
inline constexpr std::size_t kLogKeep = 5u << 20;   // to its newest part
inline constexpr int kLogDays = 3;

/// Where the part of evr-runtime.log to keep begins: a whole line of the last kLogDays days. text.size(): nothing of it.
inline std::size_t KeepFrom(std::string_view text, bool cut, std::int64_t changed, std::int64_t now) {
  const std::vector<std::string_view> lines = detail::Lines(text, cut);
  std::vector<std::size_t> heads(lines.size(), 0);
  const std::size_t from = detail::Recent(lines, changed, now, kLogDays, &heads);
  return from == lines.size() ? text.size() : static_cast<std::size_t>(lines[from].data() - text.data());
}

/// evr-loader.log's lines of the last `days` days; its times are seconds since 1970 (`nowUtc`).
inline std::string PickLoader(std::string_view text, bool cut, std::int64_t nowUtc, int days, std::size_t most = kLoaderMost) {
  using namespace detail;
  const std::vector<std::string_view> lines = Lines(text, cut);
  std::vector<std::size_t> heads(lines.size(), 0);
  std::size_t from = lines.size();
  for (std::size_t i = lines.size(); i-- > 0;) {
    const std::int64_t t = LoaderTime(lines[i]);
    if (t < 0) continue;
    if (t < nowUtc - days * kDay) break;
    heads[i] = 11;
    from = i;
  }
  return Join(lines, heads, from, most);
}

}  // namespace evr_logs
