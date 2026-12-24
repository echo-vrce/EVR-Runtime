#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "evr/log_writer.h"

namespace {

void Rest(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

struct Disk {
  std::atomic<bool> stuck{false};
  std::string text;  // read after Flush() only
};

void Write(const char* bytes, std::size_t size, void* user) {
  auto* d = static_cast<Disk*>(user);
  while (d->stuck) Rest(1);
  d->text.append(bytes, size);
}

// The writer's thread runs until the process ends, so both live as long.
struct Log {
  Disk* disk = new Disk;
  evr::LogWriter* writer = new evr::LogWriter;
  Log() { EXPECT_TRUE(writer->Start(&Write, disk)); }
  void Push(const std::string& s) { writer->Push(s.data(), s.size()); }
};

TEST(LogWriter, ADriveThatStandsStillHoldsNobody) {
  Log log;
  log.disk->stuck = true;
  const auto t = evr::LogThread::NowMs();
  std::string want;
  for (int i = 0; i < 2000; ++i) {
    const std::string line = "line " + std::to_string(i) + "\r\n";
    want += line;
    log.Push(line);
  }
  EXPECT_LT(evr::LogThread::NowMs() - t, 1000u);
  EXPECT_FALSE(log.writer->Flush(50));  // gives up, does not hang
  log.disk->stuck = false;
  EXPECT_TRUE(log.writer->Flush(5000));
  EXPECT_EQ(log.disk->text, want);
}

TEST(LogWriter, WhatDoesNotFitIsCounted) {
  Log log;
  log.disk->stuck = true;
  const std::string line(1024, 'x');
  for (int i = 0; i < 1024 + 7; ++i) log.Push(line);
  log.disk->stuck = false;
  EXPECT_TRUE(log.writer->Flush(5000));
  for (int i = 0; i < 1000 && log.disk->text.size() <= evr::LogWriter::kSize; ++i) Rest(1);
  Rest(20);
  EXPECT_NE(log.disk->text.find("7 log lines left out"), std::string::npos);
}

TEST(LogWriter, LinesOfManyThreadsStayWhole) {
  Log log;
  std::vector<std::thread> threads;
  for (int t = 0; t < 4; ++t)
    threads.emplace_back([&log, t] {
      for (int i = 0; i < 20000; ++i) {
        log.Push(std::string(40, static_cast<char>('a' + t)) + "\n");
        if (i % 500 == 0) log.writer->Flush(5000);
      }
    });
  for (auto& t : threads) t.join();
  ASSERT_TRUE(log.writer->Flush(5000));
  ASSERT_EQ(log.disk->text.size(), 4u * 20000 * 41);  // more than twice round the buffer
  for (std::size_t i = 0; i < log.disk->text.size(); i += 41) {
    ASSERT_EQ(log.disk->text.substr(i, 40), std::string(40, log.disk->text[i]));
    ASSERT_EQ(log.disk->text[i + 40], '\n');
  }
}

}  // namespace
