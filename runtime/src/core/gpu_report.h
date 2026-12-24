// core/gpu_report.h: what the GPU was doing when the graphics device was lost, from D3D12's DRED (Device Removed
// Extended Data, which the game turns on). Pure logic (tests/core/test_gpu_report.cpp): the D3D12 calls are in
// core/gpu_lost_pc.cpp, which copies DRED's lists into these.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace evr_gpu {

/// D3D12_AUTO_BREADCRUMB_OP, by value.
inline const char* OpName(std::uint32_t op) {
  static const char* const kNames[] = {
      "SetMarker", "BeginEvent", "EndEvent", "DrawInstanced", "DrawIndexedInstanced", "ExecuteIndirect", "Dispatch",
      "CopyBufferRegion", "CopyTextureRegion", "CopyResource", "CopyTiles", "ResolveSubresource",
      "ClearRenderTargetView", "ClearUnorderedAccessView", "ClearDepthStencilView", "ResourceBarrier", "ExecuteBundle",
      "Present", "ResolveQueryData", "BeginSubmission", "EndSubmission", "DecodeFrame", "ProcessFrames",
      "AtomicCopyBufferUint", "AtomicCopyBufferUint64", "ResolveSubresourceRegion", "WriteBufferImmediate",
      "DecodeFrame1", "SetProtectedResourceSession", "DecodeFrame2", "ProcessFrames1",
      "BuildRaytracingAccelerationStructure", "EmitRaytracingAccelerationStructurePostbuildInfo",
      "CopyRaytracingAccelerationStructure", "DispatchRays", "InitializeMetaCommand", "ExecuteMetaCommand",
      "EstimateMotion", "ResolveMotionVectorHeap", "SetPipelineState1", "InitializeExtensionCommand",
      "ExecuteExtensionCommand", "DispatchMesh"};
  return op < sizeof kNames / sizeof kNames[0] ? kNames[op] : "?";
}

/// A draw that paints nothing: no indices or no instances.
inline bool EmptyDraw(std::uint32_t indices, std::uint32_t instances) { return indices == 0 || instances == 0; }

/// One command list DRED followed.
struct Breadcrumbs {
  std::string list, queue;            // their debug names, when the game gave them
  std::vector<std::uint32_t> ops;     // what was recorded
  std::uint32_t done = 0;             // how many of them the GPU finished
};

/// The lists the GPU had not finished, with the op it stopped at and a few on each side:
/// "list <name> on <queue>: 123 of 456 done, stopped at DrawIndexedInstanced (... Dispatch, [DrawIndexedInstanced], ...)".
inline std::vector<std::string> Unfinished(const std::vector<Breadcrumbs>& lists, std::size_t around = 4) {
  std::vector<std::string> out;
  for (const Breadcrumbs& b : lists) {
    if (b.done >= b.ops.size()) continue;
    std::string line = "list " + (b.list.empty() ? std::string("(no name)") : b.list) + " on " +
                       (b.queue.empty() ? std::string("(no name)") : b.queue) + ": " + std::to_string(b.done) + " of " +
                       std::to_string(b.ops.size()) + " done, stopped at " + OpName(b.ops[b.done]) + " (";
    const std::size_t from = b.done > around ? b.done - around : 0;
    const std::size_t to = std::min(b.ops.size(), static_cast<std::size_t>(b.done) + around + 1);
    for (std::size_t i = from; i < to; ++i) {
      if (i != from) line += ", ";
      line += i == b.done ? std::string("[") + OpName(b.ops[i]) + "]" : OpName(b.ops[i]);
    }
    out.push_back(line + ")");
  }
  return out;
}

}  // namespace evr_gpu
