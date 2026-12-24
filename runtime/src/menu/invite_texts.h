// What the CREATE GAME pages show once Atlas answered: the code, its expiry and the SHARE CODE page. Shared by PC
// (invite_pc.cpp) and Quest (features/invite). The Quest's menu level holds the same actors and its canvases the same
// items (checked in both games' data, 2026-12-21).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "menu/invite.h"

namespace evr_invite {

struct PageText {
  std::uint64_t actor, item;
  std::string text;
};

// The wizard's code fields: the "-----" text item of the INVITE CODE row (canvas 0a8654ced24a070b, on two actors) and of
// the CURRENT INVITE CODE panel (canvas 49e9b1982a63fcd1); the EXPIRES line (canvas 7f603e5c8d5b4798).
inline constexpr std::uint64_t kCodeItem = 0x35e290123dfa9c72;
inline constexpr std::uint64_t kCodeActors[] = {0xa9bd0cb4e6f2004c, 0xe28a9b96434eeff4, 0xfab58d7fa959be3b};
inline constexpr std::uint64_t kExpiresActor = 0x0ec8e16986ef88c8, kExpiresItem = 0xd38c12d22d3552eb;
// The INVITE LINK button (98be8277516da28c, ui_mnu_button) and the page it opens (actor c3f9f167b2a06043, canvas
// 8df8f57b922442b1). The stock page points at a dead graph.echo.games link; we make it the SHARE CODE page.
inline constexpr std::uint64_t kLinkButton = 0x98be8277516da28c, kButtonText = 0xc8c33e482e7606a4;  // "text"
inline constexpr std::uint64_t kLinkPage = 0xc3f9f167b2a06043;
inline constexpr std::uint64_t kLinkTitle = 0xa8452de53657bd6e, kLinkBody = 0xf9a947a0638c030d,
                               kLinkText = 0x3657cd7405999810, kLinkNote = 0xf9a947a0638c030e;

/// The texts for `r`, none unless it is a create's answer. `expires`: local time, "" when unknown; `copied`: the code is
/// on the clipboard (PC).
inline std::vector<PageText> CreateTexts(const Result& r, const std::string& expires, bool copied) {
  std::vector<PageText> out;
  if (r.kind != Kind::Create) return out;
  for (std::uint64_t actor : kCodeActors) out.push_back({actor, kCodeItem, r.ok ? r.code : "ERROR: " + r.error});
  if (!r.ok) return out;
  if (!expires.empty()) out.push_back({kExpiresActor, kExpiresItem, "EXPIRES: " + expires});
  out.push_back({kLinkButton, kButtonText, "SHARE CODE"});
  out.push_back({kLinkPage, kLinkTitle, "SHARE CODE"});
  out.push_back({kLinkPage, kLinkBody, "Players pick JOIN VIA CODE on the main menu and type this code."});
  out.push_back({kLinkPage, kLinkText, r.code});
  std::string note = copied ? "Copied to your clipboard." : "";
  if (!expires.empty()) note += (note.empty() ? "Expires " : " Expires ") + expires + ".";
  out.push_back({kLinkPage, kLinkNote, note});
  return out;
}

}  // namespace evr_invite
