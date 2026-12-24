// The FRIENDS panel on the Quest (lane P2, stage 3): entry point and the calls the integrator adds.
//
// Stage A (by default): two pass-through observers on CR15DynLoadTextureBehavior (Initialize, LoadAndApplyTexture),
// which log what the PC's picture code relies on (README, check list). Nothing of the game changes.
// Stage B (only with the file `evr-on-friends` in the EVR folder): the roster worker. It calls a SERVER, so it also
// needs the file `evr-friends-service` holding the service's address; without it no request is made, even with the
// switch file present, and that is logged once. No token source exists on Quest yet: without one, no request either.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace evr::quest::friends {

struct InstallResult {
    int observers = 0;     // hooks installed (0..2)
    bool stageB = false;   // the switch file was present
    bool worker = false;   // the roster worker started (switch + address)
};

/// `root` the loader's EVR folder; `libr15Bias` the module's load bias (module::Module::bias) after game.cpp has
/// identified libr15 (md5 + build id). Call once, from the base runtime's work thread, after its own hooks.
InstallResult Install(const std::string& root, uint64_t libr15Bias);

/// The player's token for the community service, read per request. None exists on Quest yet (README, "waits");
/// a later lane sets it. Unset or returning "": no request.
void SetTokenSource(std::function<std::string()> source);

/// The service base when `evr-friends-service` is absent (lane B14: features/social ServiceBase, as on PC). Read once
/// at Install, so set it before Install. Unset or "": no request.
void SetBaseSource(std::function<std::string()> source);

/// Whether evr_lobby_poster has a picture (features/cdn): then the lobby's news board shows it. Set before Install.
void SetPosterSource(bool (*has)());

/// What a picture element loads instead of a texture (features/updates PictureFor). Set before Install.
void SetPictureSource(uint64_t (*pictureFor)(uint64_t element, uint64_t texture));

/// Game-loop thread, once per frame (the integrator calls it from the frame-tick detour, x1 == 0 pass): adopts the
/// newest fetched roster into evr_social::Friends().
void OnFrame();

}  // namespace evr::quest::friends
