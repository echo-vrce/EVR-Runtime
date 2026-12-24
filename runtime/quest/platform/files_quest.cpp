// Files, folders and the log for Android: CONTRACT.md § Files, § Paths, § Log.
#include <algorithm>
#include <atomic>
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

#include "evr/log_writer.h"
#include "log/tap.h"
#include "platform/platform.h"

namespace evr {
namespace {
// Never destroyed: at exit() other threads still log, and Android ends a process that locks a destroyed mutex.
struct Kept {
  std::mutex dirMutex, tmpMutex;
  std::string dataDir;  // under dirMutex
  std::string logPath;  // the log's own thread only
};
Kept& K() {
  static Kept* const kept = new Kept;
  return *kept;
}
LogWriter g_logWriter;
std::atomic<bool> g_ending{false};  // exit() has begun: the process may be gone any moment
unsigned g_tmpCounter = 0;  // under tmpMutex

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

// The open log file. It stays open (opening it for every line cost two file-system calls a line) and is
// opened again when the folder changed or the file was deleted. Past kLogMax the old file moves to evr-runtime.1.log,
// but only at the first line of a process: the crash handler keeps its own descriptor on the file afterwards.
constexpr off_t kLogMax = 8 * 1024 * 1024;
int g_logFd = -1;        // the log's own thread only, as are the next two
bool g_logFull = false;

int LogFile(const std::string& path) {
  struct stat st {};
  if (g_logFd >= 0 && path == K().logPath && ::fstat(g_logFd, &st) == 0 && st.st_nlink > 0) {
    if (st.st_size < 4 * kLogMax) return g_logFd;
    if (!g_logFull) {
      static const char kFull[] = "(this log is full: later lines go to the Android log only)\n";
      WriteAll(g_logFd, kFull, sizeof(kFull) - 1);
    }
    g_logFull = true;
    return -1;
  }
  if (g_logFd >= 0) ::close(g_logFd);
  if (path != K().logPath && ::stat(path.c_str(), &st) == 0 && st.st_size > kLogMax)
    ::rename(path.c_str(), (path.substr(0, path.size() - 4) + ".1.log").c_str());
  g_logFd = ::open(path.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
  K().logPath = path;
  g_logFull = false;
  return g_logFd;
}

void WriteLog(const char* bytes, std::size_t size, void*) {
  const std::string dir = DataDir();
  const int fd = dir.empty() ? -1 : LogFile(dir + "/evr-runtime.log");
  if (fd >= 0) WriteAll(fd, bytes, size);
}
}  // namespace

void SetDataDir(const std::string& dir) {
  std::string d = dir;
  while (d.size() > 1 && d.back() == '/') d.pop_back();
  std::lock_guard<std::mutex> lock(K().dirMutex);
  K().dataDir = d;
}

std::string DataDir() {
  std::lock_guard<std::mutex> lock(K().dirMutex);
  return K().dataDir;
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
    std::lock_guard<std::mutex> lock(K().tmpMutex);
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
  if (DataDir().empty()) return;
  timeval tv {};
  ::gettimeofday(&tv, nullptr);
  tm t {};
  ::localtime_r(&tv.tv_sec, &t);
  char out[2200];
  const int n = std::snprintf(out, sizeof(out), "%02d:%02d:%02d.%03d %s %s\n", t.tm_hour, t.tm_min, t.tm_sec,
                              static_cast<int>(tv.tv_usec / 1000), tag, line);
  if (n <= 0) return;
  const std::size_t size = std::min(static_cast<std::size_t>(n), sizeof(out) - 1);
  // The file is written by a thread of its own: a slow write here would hold the game's frame (evr/log_writer.h).
  static const bool threaded = [] {
    const bool ok = g_logWriter.Start(&WriteLog, nullptr);
    if (ok) std::atexit([] { g_ending.store(true), FlushLog(500); });
    return ok;
  }();
  if (threaded) {
    g_logWriter.Push(out, size);
    if (g_ending.load(std::memory_order_relaxed)) FlushLog(200);
  } else {
    static std::mutex one;
    std::lock_guard<std::mutex> lock(one);
    WriteLog(out, size, nullptr);
  }
}

void FlushLog(unsigned ms) { g_logWriter.Flush(ms); }

}  // namespace evr
