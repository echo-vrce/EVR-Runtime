// evr/log_writer.h: log lines (PC and Quest) go into a fixed piece of memory; one thread of its own writes them out. Whoever logs never
// waits for the disk: a write that took 12 s on a busy drive held the game's main thread, and the game's watchdog ends a
// game that stands still for 10 s (2026-12-24).
#pragma once

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#include <semaphore.h>
#include <time.h>
#include <unistd.h>
#endif

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace evr {

// What the writer needs of the system. Nothing here is ever destroyed: other threads log until the process is gone.
#ifdef _WIN32
class LogThread {
 public:
  bool Start(void (*body)(void*), void* arg) {
    body_ = body, arg_ = arg;
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (wake_ == nullptr) return false;
    thread_ = CreateThread(nullptr, 0, &LogThread::Main, this, 0, &id_);
    return thread_ != nullptr;
  }
  void Wake() { SetEvent(wake_); }
  void Sleep() { WaitForSingleObject(wake_, INFINITE); }
  bool Running() const { return thread_ != nullptr; }
  bool IsCaller() const { return GetCurrentThreadId() == id_; }
  /// Waits a millisecond. True: the thread is gone (Windows ends it before the process).
  bool Ended(unsigned ms) const { return WaitForSingleObject(thread_, ms) == WAIT_OBJECT_0; }
  static std::uint64_t NowMs() { return GetTickCount64(); }
  void Lock() { AcquireSRWLockExclusive(&lock_); }
  void Unlock() { ReleaseSRWLockExclusive(&lock_); }

 private:
  static DWORD WINAPI Main(void* self) {
    auto* t = static_cast<LogThread*>(self);
    t->body_(t->arg_);
    return 0;
  }
  void (*body_)(void*) = nullptr;
  void* arg_ = nullptr;
  HANDLE wake_ = nullptr, thread_ = nullptr;
  DWORD id_ = 0;
  SRWLOCK lock_ = SRWLOCK_INIT;
};
#else
class LogThread {
 public:
  bool Start(void (*body)(void*), void* arg) {
    body_ = body, arg_ = arg;
    if (sem_init(&wake_, 0, 0) != 0) return false;
    pthread_t t;
    if (pthread_create(&t, nullptr, &LogThread::Main, this) != 0) return false;
    pthread_detach(t);
    running_.store(true);
    return true;
  }
  void Wake() {  // sem_post may be used in a signal handler
    if (!woken_.exchange(true)) sem_post(&wake_);
  }
  void Sleep() {
    while (sem_wait(&wake_) != 0) {
    }
    woken_.store(false);
  }
  bool Running() const { return running_.load(); }
  bool IsCaller() const { return id_.load() == gettid(); }
  bool Ended(unsigned ms) const {
    const timespec t{0, static_cast<long>(ms) * 1000000};
    nanosleep(&t, nullptr);
    return false;
  }
  static std::uint64_t NowMs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<std::uint64_t>(t.tv_sec) * 1000 + static_cast<std::uint64_t>(t.tv_nsec) / 1000000;
  }
  void Lock() { pthread_mutex_lock(&lock_); }
  void Unlock() { pthread_mutex_unlock(&lock_); }

 private:
  static void* Main(void* self) {
    auto* t = static_cast<LogThread*>(self);
    t->id_.store(gettid());
    pthread_setname_np(pthread_self(), "evr-log");
    t->body_(t->arg_);
    return nullptr;
  }
  void (*body_)(void*) = nullptr;
  void* arg_ = nullptr;
  sem_t wake_{};
  std::atomic<bool> woken_{false}, running_{false};
  std::atomic<pid_t> id_{0};
  pthread_mutex_t lock_ = PTHREAD_MUTEX_INITIALIZER;
};
#endif

class LogWriter {
 public:
  static constexpr std::size_t kSize = std::size_t{1} << 20;  // a power of two; about 8,000 lines
#ifdef _WIN32
  static constexpr const char* kLineEnd = "\r\n";
#else
  static constexpr const char* kLineEnd = "\n";
#endif
  /// Writes bytes to the log; only ever called by one thread at a time.
  using Sink = void (*)(const char* bytes, std::size_t size, void* user);

  /// False: there is no thread, and the caller has to write by itself.
  bool Start(Sink sink, void* user) {
    sink_ = sink;
    user_ = user;
    return thread_.Start(&LogWriter::Main, this);
  }

  /// Never waits for the disk. A line that does not fit is counted, and the count is written later.
  void Push(const char* line, std::size_t size) {
    thread_.Lock();
    const std::uint64_t head = head_.load(std::memory_order_relaxed);
    if (size > kSize - static_cast<std::size_t>(head - tail_.load(std::memory_order_acquire))) {
      dropped_.fetch_add(1);
    } else {
      const std::size_t at = static_cast<std::size_t>(head) & (kSize - 1), first = size < kSize - at ? size : kSize - at;
      std::memcpy(ring_ + at, line, first);
      std::memcpy(ring_, line + first, size - first);
      head_.store(head + size, std::memory_order_release);
    }
    thread_.Unlock();
    thread_.Wake();
  }

  /// Waits until everything pushed so far is written, `ms` at most. Takes no lock and no memory: for crash handlers too.
  bool Flush(unsigned ms) {
    if (!thread_.Running()) return true;
    if (thread_.IsCaller()) return false;  // the crash is in the writer itself
    const std::uint64_t want = head_.load(std::memory_order_acquire), until = LogThread::NowMs() + ms;
    thread_.Wake();
    while (tail_.load(std::memory_order_acquire) < want) {
      if (LogThread::NowMs() >= until || thread_.Ended(1)) return false;
    }
    return true;
  }

  /// For the end of the process, when Windows has already ended the writer's thread: writes the rest from here.
  void Finish() {
    if (thread_.Running() && thread_.Ended(0)) Drain();
  }

 private:
  static void Main(void* self) {
    auto* w = static_cast<LogWriter*>(self);
    for (;;) {
      w->thread_.Sleep();
      w->Drain();
    }
  }

  void Drain() {
    for (;;) {
      const std::uint64_t head = head_.load(std::memory_order_acquire), tail = tail_.load(std::memory_order_relaxed);
      if (head == tail) break;
      const std::size_t at = static_cast<std::size_t>(tail) & (kSize - 1), waiting = static_cast<std::size_t>(head - tail);
      const std::size_t n = waiting < kSize - at ? waiting : kSize - at;
      sink_(ring_ + at, n, user_);
      tail_.store(tail + n, std::memory_order_release);
    }
    if (const unsigned lost = dropped_.exchange(0)) {
      char line[96];
      const int n = std::snprintf(line, sizeof line, "W [EVR] %u log lines left out: the drive was too slow%s", lost, kLineEnd);
      if (n > 0) sink_(line, static_cast<std::size_t>(n), user_);
    }
  }

  Sink sink_ = nullptr;
  void* user_ = nullptr;
  LogThread thread_;
  std::atomic<std::uint64_t> head_{0}, tail_{0};
  std::atomic<unsigned> dropped_{0};
  char ring_[kSize] = {};
};

}  // namespace evr
