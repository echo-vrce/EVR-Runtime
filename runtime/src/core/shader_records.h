// core/shader_records.h: three shaders of the Christmas lobby that read lighting records of the wrong size, put right.
//
// When a snowball breaks, three of its pieces are drawn with pixel shaders converted from the 2018 game's, which had
// 120-byte irradiance samples (SGIrradianceSample: nine colours, two shadow terms, a light number at 116). This game's
// are 64 bytes (four colours, the light number at 60), as the game's own shaders and the other pieces' shaders have it. So the
// light number was whatever lay at 116, and the shader used it, unchecked, as an index into two constant buffers. D3D12
// does not check the bounds of a root constant buffer: the read can land outside any memory, and a Radeon stops there
// (a page fault at an address nothing owns; 2026-12-21, RX 6950 XT, on a player breaking a snowball).
//
// 92ef2d78 was missed at first (0.11.1), and the hang stayed (2026-12-25): of the map's 211 shaders, these three are all
// that have a record size other than the game's. Any shader that is not here gets its light number limited instead
// (core/shader_uniform.h).
//
// The bytes below point those reads at the 64-byte record, nothing else. 95ba0237 becomes, instruction for instruction,
// the shader the map has for the same material (cf839b06); so does 92ef2d78 (fa33e6f7); a03ee976 has no such twin and gets the same edits. Only a shader
// with exactly this signature is touched. Pure logic (tests/core/test_shader_records.cpp); core/gpu_lost_pc.cpp uses it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include "core/shader_uniform.h"

namespace evr_gpu {

struct PatchedByte {
  std::uint32_t at;     // in the DXBC container
  std::uint8_t value;   // what it becomes
};

struct ShaderPatch {
  Digest signature;     // of the shader as the map has it
  std::size_t size;
  std::span<const PatchedByte> bytes;
};

inline constexpr PatchedByte kSnowball1[] = {
    {19071, 0x60}, {20999, 0x82}, {21000, 0x0f}, {25573, 0xb8}, {25574, 0x34}, {27627, 0xe8}, {27628, 0xee},
    {30667, 0xee}, {30668, 0x34}, {30733, 0x3e}, {30734, 0x0d}, {30798, 0x60}, {30799, 0x54}, {30864, 0x70},
    {30932, 0x81}, {30933, 0x8d}, {31001, 0x6e}, {31002, 0x34}, {31294, 0x40}, {31295, 0x5e}, {31360, 0xc0},
    {31361, 0xd7}, {31426, 0xfc}, {31491, 0x03}, {31492, 0x92}, {31557, 0x40}, {31558, 0x65}, {31623, 0x80},
    {31624, 0xd9}, {31689, 0x6c}, {31690, 0x36}, {31755, 0x9e}, {31820, 0x40}, {31821, 0x6c}, {31886, 0x40},
    {31887, 0xdb}, {31952, 0xdc}, {32017, 0x03}, {32018, 0xba}, {32084, 0x6f}, {32149, 0x00}, {32150, 0xdd},
    {32215, 0x4c}, {32216, 0x37}, {32281, 0xd6}, {32347, 0x76}, {32412, 0xc0}, {32413, 0xdd}, {32478, 0x7c},
    {32479, 0x37}, {32543, 0x03}, {32544, 0xf2}, {32609, 0x40}, {32610, 0x7d}, {36400, 0x40}, {36401, 0xf7},
    {38840, 0xfe},
};

inline constexpr PatchedByte kSnowball2[] = {
    {19119, 0x60}, {21047, 0x82}, {21048, 0x0f}, {25722, 0x03}, {25723, 0x9d}, {27777, 0x9d}, {27778, 0xde},
    {30833, 0x9c}, {30834, 0x6a}, {30899, 0xad}, {30964, 0xc1}, {30965, 0xac}, {31030, 0xe0}, {31031, 0x9f},
    {31098, 0x03}, {31099, 0x33}, {31167, 0xa0}, {31168, 0x69}, {31460, 0x81}, {31461, 0xc8}, {31526, 0x80},
    {31527, 0xb2}, {31592, 0xb8}, {31593, 0x6c}, {31658, 0x34}, {31723, 0x81}, {31724, 0xce}, {31789, 0x00},
    {31790, 0xb6}, {31855, 0x98}, {31856, 0x6d}, {31921, 0x6c}, {31922, 0x1b}, {31986, 0x81}, {31987, 0xdc},
    {32052, 0x80}, {32053, 0xb7}, {32118, 0xf8}, {32184, 0xa4}, {32249, 0x81}, {32250, 0xea}, {32315, 0x00},
    {32316, 0xbb}, {32381, 0xd8}, {32382, 0x6e}, {32447, 0xbc}, {32512, 0x81}, {32513, 0xf8}, {32578, 0x80},
    {32579, 0xbe}, {32644, 0xb8}, {32645, 0x6f}, {32710, 0xf4}, {32775, 0x81}, {32776, 0xfe}, {36566, 0x80},
    {36567, 0xf4}, {39006, 0x2c}, {39007, 0x2a},
};

inline constexpr PatchedByte kSnowball3[] = {
    {19071, 0x60}, {20999, 0x82}, {21000, 0x0f}, {25573, 0xb8}, {25574, 0x34}, {27627, 0xe8}, {27628, 0xee},
    {30667, 0xee}, {30668, 0x34}, {30733, 0x3e}, {30734, 0x0d}, {30798, 0x60}, {30799, 0x54}, {30864, 0x70},
    {30932, 0x81}, {30933, 0x8d}, {31001, 0x6e}, {31002, 0x34}, {31294, 0x40}, {31295, 0x5e}, {31360, 0xc0},
    {31361, 0xd7}, {31426, 0xfc}, {31491, 0x03}, {31492, 0x92}, {31557, 0x40}, {31558, 0x65}, {31623, 0x80},
    {31624, 0xd9}, {31689, 0x6c}, {31690, 0x36}, {31755, 0x9e}, {31820, 0x40}, {31821, 0x6c}, {31886, 0x40},
    {31887, 0xdb}, {31952, 0xdc}, {32017, 0x03}, {32018, 0xba}, {32084, 0x6f}, {32149, 0x00}, {32150, 0xdd},
    {32215, 0x4c}, {32216, 0x37}, {32281, 0xd6}, {32347, 0x76}, {32412, 0xc0}, {32413, 0xdd}, {32478, 0x7c},
    {32479, 0x37}, {32543, 0x03}, {32544, 0xf2}, {32609, 0x40}, {32610, 0x7d}, {36400, 0x40}, {36401, 0xf7},
    {38840, 0xfe},
};

inline constexpr ShaderPatch kRecordPatches[] = {
    {{0x95, 0xba, 0x02, 0x37, 0xca, 0x43, 0xad, 0x73, 0x6d, 0x5a, 0xb8, 0x3f, 0x69, 0xd6, 0x12, 0x3b}, 50940, kSnowball1},
    {{0xa0, 0x3e, 0xe9, 0x76, 0x7b, 0x8d, 0xea, 0x68, 0x32, 0x02, 0x5c, 0x57, 0x82, 0xd6, 0xe1, 0x6e}, 51108, kSnowball2},
    {{0x92, 0xef, 0x2d, 0x78, 0xe6, 0xe7, 0xee, 0x7c, 0x0d, 0xee, 0xe7, 0xf4, 0x9a, 0x73, 0xa6, 0xba}, 50940, kSnowball3},
};

/// `shader` with the patch made for it, signed again; empty when there is none for it.
inline std::vector<std::uint8_t> Patched(const void* shader, std::size_t size, std::span<const ShaderPatch> patches) {
  const auto* p = static_cast<const std::uint8_t*>(shader);
  if (p == nullptr || size < 36 || std::memcmp(p, "DXBC", 4) != 0) return {};
  for (const ShaderPatch& patch : patches) {
    if (patch.size != size || std::memcmp(p + 4, patch.signature.data(), 16) != 0) continue;
    if (ContainerDigest(p + 20, size - 20) != patch.signature) return {};  // the signature of something else
    std::vector<std::uint8_t> out(p, p + size);
    for (const PatchedByte& b : patch.bytes) {
      if (b.at < 20 || b.at >= size) return {};
      out[b.at] = b.value;
    }
    const Digest d = ContainerDigest(out.data() + 20, size - 20);
    std::memcpy(out.data() + 4, d.data(), d.size());
    return out;
  }
  return {};
}

/// `shader` reading irradiance samples of the game's size; empty when it is not one of the three that do not.
inline std::vector<std::uint8_t> WithGameRecords(const void* shader, std::size_t size) {
  return Patched(shader, size, kRecordPatches);
}

}  // namespace evr_gpu
