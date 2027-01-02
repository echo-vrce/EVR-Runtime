// friends_edits.h: the menu edits that make the FRIENDS panel (two canvases, five level tables) and put SEND LOGS (logs/) in the menu, the same on PC and
// on the Quest: only the menu's level differs (friends_level.h kLevel, kQuestLevel). Serve answers a read of one of them.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <exception>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "evr/symbol.h"
#include "friends/friends_canvas.h"
#include "friends/friends_level.h"
#include "friends/friends_panel_platform.h"
#include "friends/ui_canvas.h"
#include "logs/logs.h"
#include "logs/logs_button.h"
#include "logs/logs_page.h"

namespace nevr_friends_edits {

using Bytes = std::vector<std::uint8_t>;
using EditFn = bool (*)(const Bytes& in, Bytes* out, std::string* why);

struct Edit {
  const char* label;
  std::uint64_t type;
  std::uint64_t name;
  EditFn apply;
  std::mutex mutex;
  // Every answer served stays alive for the rest of the process (the game keeps reading it); the newest answers a
  // reload of the same stock bytes.
  std::deque<std::pair<std::uint64_t, Bytes>> served;
  bool logged = false;
};

inline bool BuildPanel(const Bytes& in, Bytes* out, std::string* why) {
  nevr_ui_canvas::Canvas season, panel;
  if (!nevr_ui_canvas::Decode(in.data(), in.size(), &season, why)) return false;
  if (!nevr_friends_canvas::BuildFriendsPanel(season, nevr_friends_canvas::StandardPictures(), &panel, why)) return false;
  *out = nevr_ui_canvas::Encode(panel);
  return true;
}

inline bool BuildProfile(const Bytes& in, Bytes* out, std::string* why) {
  nevr_ui_canvas::Canvas popup, profile;
  if (!nevr_ui_canvas::Decode(in.data(), in.size(), &popup, why)) return false;
  if (!nevr_friends_canvas::BuildFriendProfile(popup, nevr_friends_canvas::StandardPictures(), &profile, why)) return false;
  if (!evr_logs::AddToPopup(&profile, why)) return false;
  *out = nevr_ui_canvas::Encode(profile);
  return true;
}

/// The menu's transforms: the panel's edit and SEND LOGS's place (the menu cards are placed by their own transform, menu_cards).
inline bool EditTransforms(const Bytes& in, Bytes* out, std::string* why) {
  Bytes panel;
  if (!nevr_friends_level::EditTransforms(in, &panel, why)) return false;
  return evr_logs::Offered() ? evr_logs::PlaceInTransforms(panel, out, why) : (*out = std::move(panel), true);
}

inline bool EditActorData(const Bytes& in, Bytes* out, std::string* why) {
  Bytes panel;
  if (!nevr_friends_level::EditActorData(in, &panel, why)) return false;
  return evr_logs::Offered() ? evr_logs::PlaceInActorData(panel, out, why) : (*out = std::move(panel), true);
}

inline bool EditPageElements(const Bytes& in, Bytes* out, std::string* why) {
  Bytes panel;
  if (!nevr_friends_level::EditPageElements(in, &panel, why)) return false;
  return evr_logs::Offered() ? evr_logs::NamePageElement(panel, out, why) : (*out = std::move(panel), true);
}

inline bool EditPages(const Bytes& in, Bytes* out, std::string* why) {
  return evr_logs::Offered() ? evr_logs::PutOnPages(in, out, why) : (*out = in, true);
}

inline bool EditScripts(const Bytes& in, Bytes* out, std::string* why) {
  Bytes panel;
  if (!nevr_friends_level::EditScripts(in, &panel, why)) return false;
  return evr_logs::Offered() ? evr_logs::NameInScripts(panel, out, why) : (*out = std::move(panel), true);
}

inline constexpr std::uint64_t kCanvasType = evr::Symbol64("CUICanvasResource");
static_assert(evr::Symbol64("Win10", kCanvasType) == 0x59A9BD6E4525ECC4ULL, "the canvases' on-disk type");

struct Edits {
  std::array<Edit, 8> list;
  explicit Edits(std::uint64_t level)
      : list{{
            {"friends panel canvas", kCanvasType, nevr_friends_canvas::kSeasonCanvas, &BuildPanel, {}, {}, false},
            {"friend profile canvas", kCanvasType, nevr_friends_canvas::kPopupCanvas, &BuildProfile, {}, {}, false},
            {"friends panel pointer meshes", nevr_friends_level::kPointerMeshType, level, &nevr_friends_level::EditPointerMeshes, {}, {}, false},
            {"friends panel transforms", nevr_friends_level::kTransformType, level, &EditTransforms, {}, {}, false},
            {"friends panel actor data", nevr_friends_level::kActorDataType, level, &EditActorData, {}, {}, false},
            {"friends panel page elements", nevr_friends_level::kPageElementType, level, &EditPageElements, {}, {}, false},
            {"friends panel scripts", nevr_friends_level::kScriptType, level, &EditScripts, {}, {}, false},
            {"SEND LOGS pages", evr::Symbol64("CR15UIPage2CR"), level, &EditPages, {}, {}, false},
        }} {}
};

inline std::uint64_t Digest(const void* data, std::uint64_t size) {
  std::uint64_t h = 0xCBF29CE484222325ULL;  // FNV-1a
  const auto* p = static_cast<const std::uint8_t*>(data);
  for (std::uint64_t i = 0; i < size; ++i) h = (h ^ p[i]) * 0x100000001B3ULL;
  return h ^ size;
}

/// An evr::ResourceTransform; `user` is the Edit. False (the stock bytes) when the edit does not fit them.
inline bool Serve(const void* original, std::uint64_t size, const void** out, std::uint64_t* out_size, void* user) {
  using nevr_friends_platform::Level;
  using nevr_friends_platform::Log;
  auto* e = static_cast<Edit*>(user);
  try {
    const std::uint64_t digest = Digest(original, size);
    std::lock_guard<std::mutex> lock(e->mutex);
    for (auto it = e->served.rbegin(); it != e->served.rend(); ++it) {
      if (it->first != digest) continue;
      *out = it->second.data();
      *out_size = it->second.size();
      return true;
    }
    const auto* p = static_cast<const std::uint8_t*>(original);
    const Bytes in(p, p + size);
    Bytes built;
    std::string why;
    const bool ok = e->apply(in, &built, &why);
    if (!e->logged) {
      e->logged = true;
      if (ok) {
        Log(Level::Info, "[NEVR.MENU] %s built from the delivered resource bytes=%llu new_bytes=%zu", e->label,
            static_cast<unsigned long long>(size), built.size());
      } else {
        Log(Level::Warning, "[NEVR.MENU] %s left stock reason=%s bytes=%llu (the friends panel does not show as built)",
            e->label, why.c_str(), static_cast<unsigned long long>(size));
      }
    }
    if (!ok) return false;
    e->served.emplace_back(digest, std::move(built));
    *out = e->served.back().second.data();
    *out_size = e->served.back().second.size();
    return true;
  } catch (const std::exception& error) {
    Log(Level::Warning, "[NEVR.MENU] %s failed reason=%s (stock bytes served)", e->label, error.what());
    return false;
  }
}

}  // namespace nevr_friends_edits
