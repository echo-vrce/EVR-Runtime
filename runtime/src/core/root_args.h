// core/root_args.h: which root parameters of a root signature are constant buffers, and which root signature each command
// list has. The game passes constant buffers as bare GPU addresses, and one it does not pass is undefined: an NVIDIA
// card reads zeros there, a Radeon can read whatever address was left, and hang. The Christmas lobby has two vertex shaders that
// read the reflection buffer (b5), which the game does not pass in the depth pass (2026-12-22, RX 6950 XT). So
// core/gpu_lost_pc.cpp points every one of them at zeros first. Pure logic (tests/core/test_root_args.cpp).
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace evr_gpu {

/// Bit i: root parameter i is a constant buffer given by address. `blob` is what CreateRootSignature gets: a DXBC
/// container with an RTS0 part. 0 for anything not as expected.
inline std::uint64_t RootConstantBuffers(const void* blob, std::size_t size) {
  const auto* p = static_cast<const std::uint8_t*>(blob);
  const auto u32 = [&](std::size_t at) {
    std::uint32_t v = 0;
    std::memcpy(&v, p + at, 4);
    return v;
  };
  if (p == nullptr || size < 36 || std::memcmp(p, "DXBC", 4) != 0) return 0;
  const std::uint32_t parts = u32(28);
  if (parts > (size - 32) / 4) return 0;
  for (std::uint32_t i = 0; i < parts; ++i) {
    const std::size_t at = u32(32 + 4 * std::size_t{i});
    if (at > size || size - at < 8 + 24 || std::memcmp(p + at, "RTS0", 4) != 0) continue;
    const std::size_t from = at + 8, length = u32(at + 4);
    if (length > size - from || length < 24) return 0;
    const std::uint32_t count = u32(from + 4), offset = u32(from + 8);  // version, parameters, where they are, ...
    if (count > 64 || offset > length || (length - offset) / 12 < count) return 0;
    std::uint64_t mask = 0;
    for (std::uint32_t k = 0; k < count; ++k)
      if (u32(from + offset + 12 * std::size_t{k}) == 2) mask |= std::uint64_t{1} << k;  // D3D12_ROOT_PARAMETER_TYPE_CBV
    return mask;
  }
  return 0;
}

/// A pointer to a value, for a few thousand pointers: no locks, nothing is ever taken out.
template <typename Value, std::size_t kSlots>
class PointerTable {
 public:
  /// The value of `key`, made if it is new; null when the table is full.
  std::atomic<Value>* At(const void* key) {
    std::size_t at = static_cast<std::size_t>((reinterpret_cast<std::uintptr_t>(key) >> 4) * 0x9E3779B97F4A7C15ull >> 32) % kSlots;
    for (std::size_t i = 0; i < kSlots; ++i, at = (at + 1) % kSlots) {
      const void* there = keys_[at].load(std::memory_order_acquire);
      if (there == nullptr && keys_[at].compare_exchange_strong(there, key, std::memory_order_acq_rel)) return &values_[at];
      if (there == key) return &values_[at];
    }
    return nullptr;
  }

 private:
  std::array<std::atomic<const void*>, kSlots> keys_{};
  std::array<std::atomic<Value>, kSlots> values_{};
};

/// The root signature each command list has. A new one makes every root parameter undefined; the same one again keeps
/// what was passed.
class RootSignatures {
 public:
  void Created(const void* signature, std::uint64_t constantBuffers) {
    if (auto* v = masks_.At(signature)) v->store(constantBuffers, std::memory_order_relaxed);
  }
  /// The list starts over (created or reset): no root signature.
  void Started(const void* list) {
    if (auto* v = lists_.At(list)) v->store(nullptr, std::memory_order_relaxed);
  }
  /// `signature` set on `list`: the constant buffers that are undefined now.
  std::uint64_t Set(const void* list, const void* signature) {
    auto* has = lists_.At(list);
    if (has == nullptr || has->exchange(signature, std::memory_order_relaxed) == signature || signature == nullptr) return 0;
    const auto* mask = masks_.At(signature);
    return mask != nullptr ? mask->load(std::memory_order_relaxed) : 0;
  }

 private:
  PointerTable<std::uint64_t, 1024> masks_;
  PointerTable<const void*, 4096> lists_;
};

}  // namespace evr_gpu
