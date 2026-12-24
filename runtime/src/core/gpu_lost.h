// core/gpu_lost.h: when the game's graphics device is lost (a GPU hang, a driver reset), says in evr-runtime.log what the
// GPU was doing (D3D12 DRED: the command lists it had not finished, and for a page fault the resources at that
// address) and tells the Christmas lobby guard (maps/gpu_guard_rules.h). PC only.
#pragma once

namespace evr_gpu {

/// Before the game makes its D3D12 device. `dev`: plugins\evr-gpu-lose.now removes the device on purpose, to test this.
/// DRED breadcrumbs are turned on, and draws with no indices or no instances skipped and needless non-uniform
/// lookups taken out of shaders (core/shader_uniform.h), and constant buffers the game does not pass read as zeros
/// (core/root_args.h; without that they can hang a Radeon), and two snowball shaders read lighting records of the
/// game's size (core/shader_records.h), and upload heaps get spare memory at their end (core/gpu_memory.h), for AMD
/// cards, and for every card with `breadcrumbsEverywhere`.
void InstallGpuLost(bool dev, bool breadcrumbsEverywhere);

}  // namespace evr_gpu
