// voice/frames.h: which voice packets of one speaker came, to know a lost one from one that is still on its way. Pure logic.
//
// Packets are numbered 0 to 1022 and round again; 1023 is no number. The game waits 120 ms for a missing one, then has the
// decoder make up 120 ms, though 20 were lost. The transport drops whatever comes after a newer frame, so a packet that two
// newer ones have overtaken does not come any more (two, for a server that sends each packet twice).
#pragma once

#include <bitset>
#include <cstdint>

namespace evr_voice {

constexpr unsigned kNumbers = 1023;
constexpr unsigned kNone = 1023;
constexpr unsigned kOvertaken = 2;

constexpr unsigned Number(std::uint16_t field) { return field & 0x3FFU; }
constexpr unsigned After(unsigned number, unsigned other) { return (number + kNumbers - other) % kNumbers; }
constexpr bool IsLate(unsigned number, unsigned next) { return After(number, next) > kNumbers / 2; }

class Frames {
 public:
  void Clear() {
    here_.reset();
    newest_ = kNone;
  }
  // Newer than everything that came, though its time is over: the speaker's game stood still and now sends what was said.
  // The gap was made up and nothing after it was played, so play goes on from here.
  bool Resumes(unsigned number, unsigned next) const {
    return number < kNumbers && next < kNumbers && newest_ != kNone && IsLate(number, next) && number != newest_ && !IsLate(number, newest_);
  }
  // The game took a packet; `before` and `next` are the number it plays next, before and after it.
  void Came(unsigned number, unsigned before, unsigned next) {
    if (number >= kNumbers || next >= kNumbers) return;
    if (before != next) Clear();  // the time was set anew
    if (IsLate(number, next)) return;
    here_.set(number);
    if (newest_ == kNone || !IsLate(number, newest_)) newest_ = number;
  }
  // The game played up to `next`.
  void Played(unsigned from, unsigned next) {
    if (next >= kNumbers) return Clear();
    for (unsigned n = from; n < kNumbers && n != next && After(next, n) <= kNumbers / 2; n = (n + 1) % kNumbers) here_.reset(n);
  }
  // `next` is missing and speech after it is here.
  bool IsGap(unsigned next) const { return Ahead(next) > 0 && !here_.test(next); }
  bool IsLost(unsigned next) const { return Ahead(next) >= kOvertaken && !here_.test(next); }

 private:
  unsigned Ahead(unsigned next) const {
    return next >= kNumbers || newest_ == kNone || IsLate(newest_, next) ? 0 : After(newest_, next);
  }
  std::bitset<kNumbers> here_;
  unsigned newest_ = kNone;
};

}  // namespace evr_voice
