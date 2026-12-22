// Files, folders and the log for Android: CONTRACT.md § Files, § Paths, § Log.
#include <algorithm>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <string>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#if defined(__ANDROID__)
#include <android/log.h>
#endif

#include "log/tap.h"
#include "platform/platform.h"

namespace evr {
namespace {
std::mutex g_dirMutex;
std::string g_dataDir;  // under g_dirMutex
std::mutex g_logMutex;
std::mutex g_tmpMutex;
unsigned g_tmpCounter = 0;  // under g_tmpMutex

bool WriteAll(int fd, const char* p, std::size_t n) {
  while (n > 0) {
    const ssize_t w = ::write(fd, p, n);
    if (w < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    p += w;
    n -= static_cast<std::size_t>(w);
  }
  return true;
}

// The open log file. It stays open (opening it for every line cost the game thread two file-system calls a line) and is
// opened again when the folder changed or the file was deleted. Past kLogMax the old file moves to evr-runtime.1.log,
// but only at the first line of a process: the crash handler keeps its own descriptor on the file afterwards.
constexpr off_t kLogMax = 8 * 1024 * 1024;
int g_logFd = -1;        // under g_logMutex, as are the next two
std::string g_logPath;
bool g_logFull = false;

int LogFile(const std::string& path) {
  struct stat st {};
  if (g_logFd >= 0 && path == g_logPath && ::fstat(g_logFd, &st) == 0 && st.st_nlink > 0) {
    if (st.st_size < 4 * kLogMax) return g_logFd;
    if (!g_logFull) {
      static const char kFull[] = "(this log is full: later lines go to the Android log only)\n";
      WriteAll(g_logFd, kFull, sizeof(kFull) - 1);
    }
    g_logFull = true;
    return -1;
  }
  if (g_logFd >= 0) ::close(g_logFd);
  if (path != g_logPath && ::stat(path.c_str(), &st) == 0 && st.st_size > kLogMax)
    ::rename(path.c_str(), (path.substr(0, path.size() - 4) + ".1.log").c_str());
  g_logFd = ::open(path.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
  g_logPath = path;
  g_logFull = false;
  return g_logFd;
}
}  // namespace

void SetDataDir(const std::string& dir) {
  std::string d = dir;
  while (d.size() > 1 && d.back() == '/') d.pop_back();
  std::lock_guard<std::mutex> lock(g_dirMutex);
  g_dataDir = d;
}

std::string DataDir() {
  std::lock_guard<std::mutex> lock(g_dirMutex);
  return g_dataDir;
}

// core.h's paths. On PC they hang off the folder of echovr.exe; on Quest everything the runtime writes lives under the
// data folder. GameDir() is deliberately not defined here: the game's own files are inside its APK (CONTRACT.md).
std::string PluginsDir() { return DataDir(); }
std::string CdnDir() { return DataDir() + "/CDN"; }
std::string ContentDir() { return DataDir() + "/content"; }

std::string ReadFile(const std::string& path) {
  std::string text;
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return text;
  char buf[65536];
  for (;;) {
    const ssize_t n = ::read(fd, buf, sizeof(buf));
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    text.append(buf, static_cast<std::size_t>(n));
  }
  ::close(fd);
  return text;
}

bool WriteFileAtomic(const std::string& path, const std::string& bytes) {
  unsigned n;
  {
    std::lock_guard<std::mutex> lock(g_tmpMutex);
    n = ++g_tmpCounter;
  }
  // Unique per process and call, so two writers of one path never share a temporary file.
  const std::string tmp = path + ".tmp." + std::to_string(::getpid()) + "." + std::to_string(n);
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0660);
  if (fd < 0) return false;
  bool ok = WriteAll(fd, bytes.data(), bytes.size());
  ok = ::fsync(fd) == 0 && ok;
  ok = ::close(fd) == 0 && ok;
  ok = ok && ::rename(tmp.c_str(), path.c_str()) == 0;
  if (!ok) ::unlink(tmp.c_str());
  return ok;
}

bool MakeDirs(const std::string& path) {
  if (path.empty()) return false;
  for (std::size_t i = 1; i <= path.size(); ++i) {
    if (i == path.size() || path[i] == '/') {
      const std::string part = path.substr(0, i);
      if (::mkdir(part.c_str(), 0770) != 0 && errno != EEXIST) return false;
    }
  }
  struct stat st {};
  return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// evr::Log (core.h): Android's log with tag "EVR" (what lanes read through their EVR filter), plus the PC's file,
// <data>/evr-runtime.log, once the data folder is set. Off Android (the container tests) it writes to stderr.
void Log(LogLevel level, const char* format, ...) {
  char line[2048];
  va_list args;
  va_start(args, format);
  std::vsnprintf(line, sizeof(line), format, args);
  va_end(args);
  const char* tag = level == LogLevel::Info ? "I" : level == LogLevel::Warning ? "W" : "E";
#if defined(__ANDROID__)
  __android_log_print(level == LogLevel::Info      ? ANDROID_LOG_INFO
                      : level == LogLevel::Warning ? ANDROID_LOG_WARN
                                                   : ANDROID_LOG_ERROR,
                      "EVR", "%s", line);
  static const bool toStderr = std::getenv("EVR_LOG_STDERR") != nullptr;  // test programs run from adb shell
  if (toStderr) std::fprintf(stderr, "EVR %s %s\n", tag, line);
#else
  std::fprintf(stderr, "EVR %s %s\n", tag, line);
#endif
  if (const auto tap = quest::log::g_tap.load(std::memory_order_acquire)) tap(tag, line);
  const std::string dir = DataDir();
  if (dir.empty()) return;
  timeval tv {};
  ::gettimeofday(&tv, nullptr);
  tm t {};
  ::localtime_r(&tv.tv_sec, &t);
  char out[2200];
  const int n = std::snprintf(out, sizeof(out), "%02d:%02d:%02d.%03d %s %s\n", t.tm_hour, t.tm_min, t.tm_sec,
                              static_cast<int>(tv.tv_usec / 1000), tag, line);
  std::lock_guard<std::mutex> lock(g_logMutex);
  const int fd = LogFile(dir + "/evr-runtime.log");
  if (fd >= 0 && n > 0) WriteAll(fd, out, std::min(static_cast<std::size_t>(n), sizeof(out) - 1));
}

}  // namespace evr
