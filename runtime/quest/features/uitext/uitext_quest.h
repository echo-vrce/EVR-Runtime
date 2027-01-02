// evr::PostUiText (evr/ui_text.h) on the Quest: text into the menu's canvases, from any thread, written on the game loop.
// PC: runtime/src/core/ui_text_pc.cpp. The canvas is looked up again for every write, the way the game's own SetText
// script node does it (CSetText2Node::Enter, libr15+0x2731588): a handle is never kept, so a closed page costs nothing.
#pragma once

#include <cstdint>

namespace evr::quest::uitext {

/// The three game functions. Returns whether posting works (all pins matched). `libr15` a dlopen handle, `bias` its load
/// bias. Nothing is hooked.
bool Install(void* libr15, std::uint64_t bias);

/// CR15Game::Update with x1 == 0: `game` is its x0. Writes what waits; a page that is not loaded is tried again twice a
/// second for ten minutes.
void OnFrame(void* game);

/// A canvas instance: its CCanvasUICS and compact pool handle. Valid for this call only: look it up again every time.
struct CanvasRef {
    void* canvas = nullptr;  // null: the actor has none now
    std::uint32_t pool = 0;
};
/// The canvas that `actor` draws, in whichever loaded space has it. Game loop only, after OnFrame's first call.
CanvasRef FindCanvas(std::uint64_t actor);

/// The same in `space` (CncaGameSpaceMT) alone, from a component system's own update there.
CanvasRef FindCanvasIn(void* space, std::uint64_t actor);
/// Writes at once. Where the canvas was just found.
void SetCanvasText(const CanvasRef& at, std::uint64_t item, const char* text);

/// From the SetText hook, any thread: the game sets `text`. Keeps the places evr::FollowUiText asked for.
void SawText(std::uint64_t system, std::uint64_t handle, std::uint64_t item, const char* text);

/// Tests: the game's functions as stand-ins.
struct Targets {
    void* (*space)(const void* game, std::uint64_t index) = nullptr;
    void (*find)(void* handle, void* space, std::uint64_t actor, std::uint64_t component) = nullptr;
    std::uint32_t (*setText)(void* canvas, std::uint64_t handle, std::uint64_t item, const char* text) = nullptr;
    std::uint32_t (*setPosition)(void* canvas, std::uint64_t handle, std::uint64_t item, const float* xy, int space) = nullptr;
};
void InstallAt(const Targets& t);

}  // namespace evr::quest::uitext
