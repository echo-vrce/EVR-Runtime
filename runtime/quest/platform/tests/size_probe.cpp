// Size probe: one exported function that reaches every platform function, so the linker keeps all of them.
// Compared with size_empty.cpp (same shape, no platform calls) it measures what the layer adds to a shared library.
#include "platform/platform.h"

extern "C" __attribute__((visibility("default"))) long EvrSizeProbe(const char* url) {
  evr::SetDataDir(url);
  const evr::HttpReply r = evr::Http("GET", url, "", "");
  const std::uint8_t z[64] = {};
  evr::Log(evr::LogLevel::Info, "%s", evr::Sha256Hex(r.body).c_str());
  evr::MakeDirs(evr::DataDir());
  return static_cast<long>(evr::WriteFileAtomic(evr::ReadFile(url), r.body)) + evr::Ed25519(z, z, r.body) +
         static_cast<long>(evr::PluginsDir().size() + evr::CdnDir().size() + evr::ContentDir().size());
}
