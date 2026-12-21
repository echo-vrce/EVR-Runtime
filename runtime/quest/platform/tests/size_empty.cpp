// Baseline for size_probe.cpp: the same exported function shape with the platform calls left out.
#include <string>

extern "C" __attribute__((visibility("default"))) long EvrSizeProbe(const char* url) {
  const std::string s(url);
  return static_cast<long>(s.size());
}
