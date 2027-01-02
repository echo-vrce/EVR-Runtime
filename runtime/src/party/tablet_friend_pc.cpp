#include "party/tablet_friend.h"

#include "core/script_library.h"
#include "evr/core.h"

namespace evr_party {

void TabletFriendFrame() {
  static HMODULE done = nullptr;
  HMODULE const lib = evr::CachedLibrary(kFriendPanelLibrary);
  if (lib == done) return;
  done = lib;
  if (lib == nullptr) return;
  auto* const node = reinterpret_cast<std::uint8_t*>(lib) + kHeadsetNode;
  const HeadsetNode now = evr::IsReadable(node, kHeadsetSize) ? ReadHeadsetNode(node) : HeadsetNode::kUnknown;
  const bool on = now == HeadsetNode::kOurs ||
                  (now == HeadsetNode::kStock && evr::WriteCode(node + kHeadsetPick, kHeadsetYes, sizeof(kHeadsetYes)));
  if (on)
    evr::Log(evr::LogLevel::Info, "[EVR.PARTY] tablet: ADD FRIEND is on");
  else
    evr::Log(evr::LogLevel::Warning, "[EVR.PARTY] tablet: no ADD FRIEND: the player panel's script differs");
}

}  // namespace evr_party
