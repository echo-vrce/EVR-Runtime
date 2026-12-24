// What the game's images and buffers take, by kind: the profiler says what fills the GPU's memory. Pure, no Vulkan.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace evr::profile {

class GpuMemory {
public:
    void Add(std::uint64_t handle, const std::string& kind, std::uint64_t bytes) {
        Remove(handle);
        live_[handle] = {kind, bytes};
        Kind& k = kinds_[kind];
        k.bytes += bytes, ++k.count, total_ += bytes;
    }
    void Remove(std::uint64_t handle) {
        const auto it = live_.find(handle);
        if (it == live_.end()) return;
        const auto k = kinds_.find(it->second.first);
        k->second.bytes -= it->second.second, total_ -= it->second.second;
        if (--k->second.count == 0) kinds_.erase(k);
        live_.erase(it);
    }
    std::uint64_t Total() const { return total_; }

    /// The largest kinds first, one line each.
    std::string Report(std::size_t lines) const {
        std::vector<std::pair<std::string, Kind>> v(kinds_.begin(), kinds_.end());
        std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second.bytes > b.second.bytes; });
        std::string out;
        char s[200];
        for (std::size_t i = 0; i < v.size() && i < lines; ++i) {
            std::snprintf(s, sizeof s, "G %.1f MB in %u: %s\n", double(v[i].second.bytes) / 1e6, v[i].second.count, v[i].first.c_str());
            out += s;
        }
        return out;
    }

private:
    struct Kind {
        std::uint64_t bytes = 0;
        std::uint32_t count = 0;
    };
    std::unordered_map<std::uint64_t, std::pair<std::string, std::uint64_t>> live_;
    std::map<std::string, Kind> kinds_;
    std::uint64_t total_ = 0;
};

}  // namespace evr::profile
