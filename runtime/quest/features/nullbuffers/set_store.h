// Descriptor sets the game gave back, kept to be handed out again: the driver takes long to free and make one.
// One pool and one layout; anything else is the driver's business. No Vulkan calls here. The caller holds the lock.
#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_set>
#include <vector>

namespace evr::quest::nullbuffers {

class SetStore {
public:
    /// A set of the layout that the driver made. Only such sets are ever kept.
    void Made(std::uint64_t set) { ours_.insert(set); }

    /// The game frees `n` sets. Keeps ours; what the driver must free goes to `rest`.
    void Give(const std::uint64_t* sets, std::size_t n, std::vector<std::uint64_t>* rest) {
        for (std::size_t i = 0; i < n; ++i) {
            if (sets[i] == 0) continue;
            if (ours_.erase(sets[i]) != 0) kept_.push_back(sets[i]);
            else rest->push_back(sets[i]);
        }
    }

    /// The driver frees them, ours or not: none is kept.
    void Forget(const std::uint64_t* sets, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) ours_.erase(sets[i]);
    }

    /// `n` kept sets, the ones given back last first; none unless there are enough.
    bool Take(std::uint64_t* sets, std::size_t n) {
        if (n == 0 || kept_.size() < n) return false;
        for (std::size_t i = 0; i < n; ++i) {
            sets[i] = kept_.back();
            kept_.pop_back();
            ours_.insert(sets[i]);
        }
        return true;
    }

    /// All kept sets, for the driver to free: the pool is full.
    std::vector<std::uint64_t> Drop() {
        std::vector<std::uint64_t> all;
        all.swap(kept_);
        return all;
    }

    std::size_t Kept() const { return kept_.size(); }

private:
    std::unordered_set<std::uint64_t> ours_;  // with the game now
    std::vector<std::uint64_t> kept_;
};

}  // namespace evr::quest::nullbuffers
