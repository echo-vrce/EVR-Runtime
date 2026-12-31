// party/tablet_friend.h: ADD FRIEND on the PC's tablet (LOBBY, a player's panel). The panel has the button on both
// platforms, but its script switches it on for the Quest headset only (R15HeadsetTypeExpression.quest). The answer of
// that one question is set to yes; the press then goes where the Quest's goes (party_pc.cpp OpenFriendHook).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace evr_party {

inline constexpr const char* kFriendPanelLibrary = "a9bf5a844a019d97.dll";
inline constexpr std::size_t kHeadsetNode = 0x9670;  // RVA

// The node asks which headset it is, then picks one of two next steps: CMOVNE RAX,RCX (rcx: yes).
inline constexpr std::uint8_t kHeadsetHead[] = {
    0x48, 0x81, 0xEC, 0x38, 0x03, 0x00, 0x00, 0x4C, 0x8D, 0x0D, 0xB2, 0xA7, 0xFF, 0xFF, 0x4C, 0x8D, 0x44, 0x24, 0x20, 0x48, 0x8D,
    0x54, 0x24, 0x30, 0x48, 0x89, 0x4C, 0x24, 0x20, 0xFF, 0x15, 0xF5, 0xE9, 0x00, 0x00, 0x8B, 0x15, 0x23, 0xEA, 0x00, 0x00, 0x4C,
    0x8D, 0x44, 0x24, 0x2A, 0x48, 0x8D, 0x4C, 0x24, 0x30, 0xFF, 0x15, 0x7F, 0xEA, 0x00, 0x00, 0x80, 0x7C, 0x24, 0x2A, 0x00, 0x48,
    0xB8, 0x39, 0xAA, 0x68, 0xC9, 0x83, 0x99, 0xDC, 0x54, 0x48, 0xB9, 0x3B, 0x9D, 0xA5, 0x99, 0xBD, 0xD1, 0xCC, 0x56};
inline constexpr std::uint8_t kHeadsetAsks[] = {0x48, 0x0F, 0x45, 0xC1};
inline constexpr std::uint8_t kHeadsetYes[] = {0x48, 0x89, 0xC8, 0x90};  // MOV RAX,RCX; NOP
inline constexpr std::uint8_t kHeadsetTail[] = {0x48, 0x81, 0xC4, 0x38, 0x03, 0x00, 0x00, 0xC3};
inline constexpr std::size_t kHeadsetPick = sizeof(kHeadsetHead);
inline constexpr std::size_t kHeadsetSize = kHeadsetPick + sizeof(kHeadsetAsks) + sizeof(kHeadsetTail);

enum class HeadsetNode { kStock, kOurs, kUnknown };
/// What stands at the node (kHeadsetSize readable bytes).
inline HeadsetNode ReadHeadsetNode(const std::uint8_t* node) {
  const std::uint8_t* const pick = node + kHeadsetPick;
  if (std::memcmp(node, kHeadsetHead, sizeof(kHeadsetHead)) != 0 ||
      std::memcmp(pick + sizeof(kHeadsetAsks), kHeadsetTail, sizeof(kHeadsetTail)) != 0)
    return HeadsetNode::kUnknown;
  if (std::memcmp(pick, kHeadsetAsks, sizeof(kHeadsetAsks)) == 0) return HeadsetNode::kStock;
  return std::memcmp(pick, kHeadsetYes, sizeof(kHeadsetYes)) == 0 ? HeadsetNode::kOurs : HeadsetNode::kUnknown;
}

/// Once per frame on the game loop (evr::OnFrame): the library comes and goes with the tablet's level.
void TabletFriendFrame();

}  // namespace evr_party
