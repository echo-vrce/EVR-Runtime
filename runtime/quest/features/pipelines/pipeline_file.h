// Echo's own pipeline cache file, as CGRawInterfaceVK::LoadPipelineCache (libr15 0x1883a88) reads it:
//   <temp folder>/vkpipelinecache_0x%08llx_0x%016llx   (the driver's pipelineCacheUUID as two 64-bit words)
//   u32 0x5e6ade86, u32 size of the whole file, then vkGetPipelineCacheData's bytes.
// The game checks the size, vendor, device and UUID and ignores a file that does not fit. Pure logic.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace evr::pipelines {

constexpr std::uint32_t kMagic = 0x5e6ade86;
constexpr std::size_t kHead = 8, kMinData = 32, kMaxData = 48u << 20;

inline std::string FileName(const std::uint8_t uuid[16]) {
    unsigned long long w[2];
    std::memcpy(w, uuid, 16);
    char b[80];
    std::snprintf(b, sizeof b, "vkpipelinecache_0x%08llx_0x%016llx", w[0], w[1]);
    return b;
}

/// Whether `n` bytes of cache data are a Vulkan cache of this device: header size 32 or more, version 1, same ids.
inline bool DataFits(const std::uint8_t* d, std::size_t n, std::uint32_t vendor, std::uint32_t device, const std::uint8_t uuid[16]) {
    if (d == nullptr || n < kMinData || n > kMaxData) return false;
    std::uint32_t h[4];
    std::memcpy(h, d, 16);
    return h[0] >= 32 && h[0] <= n && h[1] == 1 && h[2] == vendor && h[3] == device && std::memcmp(d + 16, uuid, 16) == 0;
}

/// Fills the 8 bytes in front of the data; `total` is the whole file's size.
inline void WriteHead(std::uint8_t* at, std::size_t total) {
    const std::uint32_t h[2] = {kMagic, static_cast<std::uint32_t>(total)};
    std::memcpy(at, h, 8);
}

/// When to save: the cache grew since the last save, and it has been quiet for `quiet` looks, or has waited `most`.
struct SaveRule {
    std::size_t saved = 0, last = 0;
    int still = 0, waiting = 0;
    bool Look(std::size_t size, int quiet = 2, int most = 6) {
        still = size == last ? still + 1 : 0;
        last = size;
        if (size == saved) return waiting = 0, false;
        ++waiting;
        return size >= kMinData && (still >= quiet || waiting >= most);
    }
    void Saved(std::size_t size) { saved = size, waiting = 0; }
};

}  // namespace evr::pipelines
