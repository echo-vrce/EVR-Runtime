// core/gpu_lost_pc.cpp: see gpu_lost.h. Hooks d3d12.dll's D3D12CreateDevice for the game's device, then the device's
// GetDeviceRemovedReason, which the game asks once its device stops answering: the first failure is reported. MinGW's
// d3d12.h has no DRED, so its two interfaces are called through their vtables, with D3D12's own layouts below.
#include "core/gpu_lost.h"

#include <windows.h>
#include <unknwn.h>
#include <dxgi.h>
#include <d3d12.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <string>
#include <vector>

#include "core/gpu_memory.h"
#include "core/gpu_report.h"
#include "core/root_args.h"
#include "core/shader_records.h"
#include "core/shader_uniform.h"
#include "evr/core.h"
#include "maps/lobby_ask.h"

namespace evr_gpu {
namespace {

// d3d12.h (Windows SDK 10.0.19041)
struct AutoBreadcrumbNode {
  const char* listNameA;
  const wchar_t* listNameW;
  const char* queueNameA;
  const wchar_t* queueNameW;
  void* list;
  void* queue;
  UINT32 count;
  const UINT32* lastValue;
  const UINT32* history;  // D3D12_AUTO_BREADCRUMB_OP
  const AutoBreadcrumbNode* next;
};
struct AllocationNode {
  const char* nameA;
  const wchar_t* nameW;
  UINT32 type;  // D3D12_DRED_ALLOCATION_TYPE
  const AllocationNode* next;
};
struct PageFaultOutput {
  UINT64 va;
  const AllocationNode* existing;
  const AllocationNode* freed;
};
constexpr GUID kIidDred = {0x98931d33, 0x5ae8, 0x4791, {0xaa, 0x3c, 0x1a, 0x73, 0xa2, 0x93, 0x4e, 0x71}};
constexpr GUID kIidDevice5 = {0x8b4f173b, 0x2fea, 0x4b80, {0x8f, 0x58, 0x43, 0x07, 0x19, 0x1a, 0xb9, 0x5d}};
constexpr GUID kIidDredSettings = {0x82bc481c, 0x6b9b, 0x4030, {0xae, 0xdb, 0x7e, 0xe3, 0xd1, 0xdf, 0x1e, 0x63}};
constexpr int kSetAutoBreadcrumbsSlot = 3, kSetPageFaultSlot = 4;  // ID3D12DeviceRemovedExtendedDataSettings
constexpr int kDredForcedOn = 2;                                   // D3D12_DRED_ENABLEMENT_FORCED_ON
constexpr UINT kVendorAmd = 0x1002;
constexpr int kCreateGraphicsPipelineSlot = 10, kCreateCommandListSlot = 12, kGetDeviceRemovedReasonSlot = 37;  // ID3D12Device
constexpr int kCreateRootSignatureSlot = 16, kCreateCommittedResourceSlot = 27, kCreateHeapSlot = 28,
              kCreatePlacedResourceSlot = 29;                                                   // ID3D12Device
constexpr int kGetGpuAddressSlot = 11;                                                          // ID3D12Resource
constexpr int kResetSlot = 10, kDrawIndexedInstancedSlot = 13, kSetGraphicsRootSignatureSlot = 30,
              kSetGraphicsRootConstantBufferSlot = 38;                                          // ID3D12GraphicsCommandList
constexpr int kDirectList = 0;                 // D3D12_COMMAND_LIST_TYPE_DIRECT
constexpr int kRemoveDeviceSlot = 58;            // ID3D12Device5
constexpr int kGetAutoBreadcrumbsSlot = 3, kGetPageFaultSlot = 4;  // ID3D12DeviceRemovedExtendedData

using CreateDeviceFn = HRESULT(WINAPI*)(IUnknown*, int, REFIID, void**);
using RemovedReasonFn = HRESULT(STDMETHODCALLTYPE*)(void*);
CreateDeviceFn g_createDevice = nullptr;
RemovedReasonFn g_removedReason = nullptr;
using CreateListFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT, int, void*, void*, REFIID, void**);
using DrawIndexedFn = void(STDMETHODCALLTYPE*)(void*, UINT, UINT, UINT, INT, UINT);
CreateListFn g_createList = nullptr;
DrawIndexedFn g_drawIndexed = nullptr;
using CreatePipelineFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_GRAPHICS_PIPELINE_STATE_DESC*, REFIID, void**);
CreatePipelineFn g_createPipeline = nullptr;
std::atomic<int> g_pipelinesChanged{0}, g_marksOff{0};
std::atomic<bool> g_pipelineRefused{false}, g_limitsSaid{false};
std::atomic<unsigned> g_recordsSaid{0};  // a bit per snowball shader: they are created again at every break
using CreateRootSignatureFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT, const void*, SIZE_T, REFIID, void**);
using ResetFn = HRESULT(STDMETHODCALLTYPE*)(void*, void*, void*);
using SetRootSignatureFn = void(STDMETHODCALLTYPE*)(void*, void*);
using SetRootConstantBufferFn = void(STDMETHODCALLTYPE*)(void*, UINT, UINT64);
CreateRootSignatureFn g_createRootSignature = nullptr;
ResetFn g_reset = nullptr;
SetRootSignatureFn g_setRootSignature = nullptr;
RootSignatures g_signatures;
using CreateHeapFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_HEAP_DESC*, REFIID, void**);
using CreateCommittedFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_HEAP_PROPERTIES*, int, const D3D12_RESOURCE_DESC*, int,
                                                      const void*, REFIID, void**);
using CreatePlacedFn = HRESULT(STDMETHODCALLTYPE*)(void*, void*, UINT64, const D3D12_RESOURCE_DESC*, int, const void*, REFIID, void**);
CreateHeapFn g_createHeap = nullptr;
CreateCommittedFn g_createCommitted = nullptr;
CreatePlacedFn g_createPlaced = nullptr;
GpuMemory g_memory;
std::atomic<bool> g_heapSaid{false}, g_heapEndSaid{false};
std::atomic<UINT64> g_zeros{0};  // the GPU address of a buffer of zeros
std::atomic<bool> g_zerosUsed{false};
std::atomic<bool> g_drawHooked{false};
std::atomic<bool> g_emptySeen{false};
std::atomic<void*> g_device{nullptr};
std::atomic<bool> g_reported{false};
bool g_dev = false;
bool g_breadcrumbsEverywhere = false;

template <typename Fn>
Fn Slot(void* object, int slot) {
  return reinterpret_cast<Fn>((*reinterpret_cast<void***>(object))[slot]);
}

std::string Narrow(const char* a, const wchar_t* w) {
  if (a != nullptr) return a;
  if (w == nullptr) return {};
  std::string out;
  for (; *w != 0 && out.size() < 200; ++w) out += *w < 128 ? static_cast<char>(*w) : '?';
  return out;
}

const char* ReasonName(HRESULT hr) {
  switch (static_cast<std::uint32_t>(hr)) {
    case 0x887A0006: return "DXGI_ERROR_DEVICE_HUNG";
    case 0x887A0005: return "DXGI_ERROR_DEVICE_REMOVED";
    case 0x887A0007: return "DXGI_ERROR_DEVICE_RESET";
    case 0x887A0020: return "DXGI_ERROR_DRIVER_INTERNAL_ERROR";
    case 0x887A0001: return "DXGI_ERROR_INVALID_CALL";
    default: return "an error";
  }
}

void ReportDred(void* device) {
  IUnknown* unknown = static_cast<IUnknown*>(device);
  void* dred = nullptr;
  if (FAILED(unknown->QueryInterface(kIidDred, &dred)) || dred == nullptr) {
    evr::Log(evr::LogLevel::Warning, "[EVR.GPU] no DRED on this device: what the GPU was doing is not known");
    return;
  }
  const AutoBreadcrumbNode* head = nullptr;
  if (SUCCEEDED(Slot<HRESULT(STDMETHODCALLTYPE*)(void*, const AutoBreadcrumbNode**)>(dred, kGetAutoBreadcrumbsSlot)(dred, &head))) {
    std::vector<Breadcrumbs> lists;
    int nodes = 0;
    for (const AutoBreadcrumbNode* n = head; n != nullptr && nodes < 256; n = n->next, ++nodes) {
      Breadcrumbs b;
      b.list = Narrow(n->listNameA, n->listNameW);
      b.queue = Narrow(n->queueNameA, n->queueNameW);
      if (n->history != nullptr) b.ops.assign(n->history, n->history + std::min<UINT32>(n->count, 1u << 16));
      b.done = n->lastValue != nullptr ? *n->lastValue : 0;
      lists.push_back(std::move(b));
    }
    const auto lines = Unfinished(lists);
    evr::Log(evr::LogLevel::Warning, "[EVR.GPU] DRED: %d command lists followed, %zu not finished", nodes, lines.size());
    for (std::size_t i = 0; i < lines.size() && i < 16; ++i)
      evr::Log(evr::LogLevel::Warning, "[EVR.GPU]   %s", lines[i].c_str());
  } else {
    evr::Log(evr::LogLevel::Warning, "[EVR.GPU] DRED: no breadcrumbs (the game did not turn them on)");
  }
  PageFaultOutput fault{};
  if (SUCCEEDED(Slot<HRESULT(STDMETHODCALLTYPE*)(void*, PageFaultOutput*)>(dred, kGetPageFaultSlot)(dred, &fault)) &&
      fault.va != 0) {
    evr::Log(evr::LogLevel::Warning, "[EVR.GPU] DRED: page fault at GPU address 0x%llx", static_cast<unsigned long long>(fault.va));
    evr::Log(evr::LogLevel::Warning, "[EVR.GPU]   that is %s", g_memory.Around(fault.va).c_str());
    int shown = 0;
    for (const AllocationNode* a = fault.existing; a != nullptr && shown < 16; a = a->next, ++shown)
      evr::Log(evr::LogLevel::Warning, "[EVR.GPU]   there: %s (type %u)", Narrow(a->nameA, a->nameW).c_str(), a->type);
    for (const AllocationNode* a = fault.freed; a != nullptr && shown < 32; a = a->next, ++shown)
      evr::Log(evr::LogLevel::Warning, "[EVR.GPU]   freed just before: %s (type %u)", Narrow(a->nameA, a->nameW).c_str(), a->type);
  } else {
    evr::Log(evr::LogLevel::Warning, "[EVR.GPU] DRED: no page fault recorded");
  }
  static_cast<IUnknown*>(dred)->Release();
}

HRESULT STDMETHODCALLTYPE RemovedReasonDetour(void* device) {
  const HRESULT hr = g_removedReason(device);
  if (FAILED(hr) && !g_reported.exchange(true)) {
    evr::Log(evr::LogLevel::Warning, "[EVR.GPU] the graphics device was lost: %s (0x%08lx)", ReasonName(hr),
             static_cast<unsigned long>(hr));
    ReportDred(device);
    evr_maps::OnGpuLost(ReasonName(hr));
  }
  return hr;
}

// dev: plugins\evr-gpu-lose.now removes the device, as a GPU hang would, to test the report and the guard.
DWORD WINAPI DevTrigger(void*) {
  const std::string path = evr::PluginsDir() + "\\evr-gpu-lose.now";
  for (;;) {
    Sleep(1000);
    if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
    DeleteFileA(path.c_str());
    void* device5 = nullptr;
    if (void* device = g_device.load();
        device != nullptr && SUCCEEDED(static_cast<IUnknown*>(device)->QueryInterface(kIidDevice5, &device5))) {
      evr::Log(evr::LogLevel::Warning, "[EVR.GPU] dev: removing the graphics device (evr-gpu-lose.now)");
      Slot<void(STDMETHODCALLTYPE*)(void*)>(device5, kRemoveDeviceSlot)(device5);
      static_cast<IUnknown*>(device5)->Release();
      return 0;
    }
  }
}

// A draw with nothing in it paints nothing, but the Christmas lobby's first map had four in the pass where a Radeon
// hung (2026-12-21; the stock game has none): they never reach the driver. Any render thread, tens of thousands a second.
void STDMETHODCALLTYPE DrawIndexedDetour(void* list, UINT indices, UINT instances, UINT first, INT base, UINT firstInstance) {
  if (EmptyDraw(indices, instances)) {
    if (!g_emptySeen.load(std::memory_order_relaxed) && !g_emptySeen.exchange(true))
      evr::Log(evr::LogLevel::Warning, "[EVR.GPU] empty draws skipped (%u indices, %u instances): they can hang a Radeon", indices, instances);
    return;
  }
  g_drawIndexed(list, indices, instances, first, base, firstInstance);
}

// Constant buffers the game does not pass read as zeros (core/root_args.h), as they do on an NVIDIA card. Any render
// thread; the game changes root signature a few hundred times a frame at most.
HRESULT STDMETHODCALLTYPE CreateRootSignatureDetour(void* device, UINT node, const void* blob, SIZE_T size, REFIID riid, void** out) {
  const HRESULT hr = g_createRootSignature(device, node, blob, size, riid, out);
  if (SUCCEEDED(hr) && out != nullptr && *out != nullptr) g_signatures.Created(*out, RootConstantBuffers(blob, size));
  return hr;
}

HRESULT STDMETHODCALLTYPE ResetDetour(void* list, void* allocator, void* state) {
  g_signatures.Started(list);
  return g_reset(list, allocator, state);
}

void STDMETHODCALLTYPE SetRootSignatureDetour(void* list, void* signature) {
  g_setRootSignature(list, signature);
  const UINT64 zeros = g_zeros.load(std::memory_order_relaxed);
  std::uint64_t undefined = g_signatures.Set(list, signature);
  if (zeros == 0 || undefined == 0) return;
  const auto set = Slot<SetRootConstantBufferFn>(list, kSetGraphicsRootConstantBufferSlot);
  for (UINT i = 0; undefined != 0; ++i, undefined >>= 1)
    if ((undefined & 1) != 0) set(list, i, zeros);
  if (!g_zerosUsed.load(std::memory_order_relaxed) && !g_zerosUsed.exchange(true))
    evr::Log(evr::LogLevel::Info, "[EVR.GPU] constant buffers the game does not pass read as zeros");
}

/// A buffer of zeros as large as a constant buffer can be, kept for as long as the game runs. Its address, or 0.
UINT64 MakeZeros(void* device) {
  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = D3D12_HEAP_TYPE_UPLOAD;  // new memory from D3D12 is zeroed
  D3D12_RESOURCE_DESC desc{};
  desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  desc.Width = 64 * 1024;
  desc.Height = 1;
  desc.DepthOrArraySize = 1;
  desc.MipLevels = 1;
  desc.SampleDesc.Count = 1;
  desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  using CreateFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_HEAP_PROPERTIES*, int, const D3D12_RESOURCE_DESC*, int, const void*, REFIID, void**);
  constexpr GUID kIidResource = {0x696442be, 0xa72e, 0x4059, {0xbc, 0x79, 0x5b, 0x5c, 0x98, 0x04, 0x0f, 0xad}};
  void* buffer = nullptr;
  const HRESULT hr = Slot<CreateFn>(device, kCreateCommittedResourceSlot)(device, &heap, 0, &desc, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                                          nullptr, kIidResource, &buffer);
  if (FAILED(hr) || buffer == nullptr) {
    evr::Log(evr::LogLevel::Warning, "[EVR.GPU] no buffer of zeros (0x%08lx): constant buffers the game does not pass stay undefined",
             static_cast<unsigned long>(hr));
    return 0;
  }
  return Slot<UINT64(STDMETHODCALLTYPE*)(void*)>(buffer, kGetGpuAddressSlot)(buffer);
}

// Upload heaps get spare memory at their end (core/gpu_memory.h). The game does not know it is there.
HRESULT STDMETHODCALLTYPE CreateHeapDetour(void* device, const D3D12_HEAP_DESC* desc, REFIID riid, void** out) {
  if (desc == nullptr) return g_createHeap(device, desc, riid, out);
  D3D12_HEAP_DESC larger = *desc;
  larger.SizeInBytes = HeapSize(static_cast<int>(desc->Properties.Type), desc->SizeInBytes);
  HRESULT hr = g_createHeap(device, &larger, riid, out);
  if (FAILED(hr) && larger.SizeInBytes != desc->SizeInBytes) {
    evr::Log(evr::LogLevel::Warning, "[EVR.GPU] no spare memory after an upload heap (0x%08lx)", static_cast<unsigned long>(hr));
    larger.SizeInBytes = desc->SizeInBytes;
    hr = g_createHeap(device, &larger, riid, out);
  }
  if (FAILED(hr) || out == nullptr || *out == nullptr) return hr;
  try {
    g_memory.Heap(*out, static_cast<int>(desc->Properties.Type), desc->SizeInBytes);
  } catch (const std::exception&) {  // out of memory: only the report of a page fault knows less
  }
  if (larger.SizeInBytes != desc->SizeInBytes && !g_heapSaid.exchange(true))
    evr::Log(evr::LogLevel::Info, "[EVR.GPU] upload heaps get %llu MB of spare memory at their end",
             static_cast<unsigned long long>(kUploadRoom / kMegabyte));
  return hr;
}

/// A buffer the game made, for the report of a page fault.
void Remember(const D3D12_RESOURCE_DESC* desc, void* resource, const void* heap, UINT64 offset) {
  if (desc == nullptr || desc->Dimension != D3D12_RESOURCE_DIMENSION_BUFFER) return;
  const UINT64 address = Slot<UINT64(STDMETHODCALLTYPE*)(void*)>(resource, kGetGpuAddressSlot)(resource);
  try {
    if (g_memory.Buffer(address, desc->Width, heap, offset) && !g_heapEndSaid.exchange(true))
      evr::Log(evr::LogLevel::Info, "[EVR.GPU] constants near the end of an upload heap: the spare memory is needed from now on");
  } catch (const std::exception&) {  // as above
  }
}

HRESULT STDMETHODCALLTYPE CreateCommittedDetour(void* device, const D3D12_HEAP_PROPERTIES* heap, int flags, const D3D12_RESOURCE_DESC* desc,
                                                int state, const void* clear, REFIID riid, void** out) {
  const HRESULT hr = g_createCommitted(device, heap, flags, desc, state, clear, riid, out);
  if (SUCCEEDED(hr) && out != nullptr && *out != nullptr) Remember(desc, *out, nullptr, 0);
  return hr;
}

HRESULT STDMETHODCALLTYPE CreatePlacedDetour(void* device, void* heap, UINT64 offset, const D3D12_RESOURCE_DESC* desc, int state,
                                             const void* clear, REFIID riid, void** out) {
  const HRESULT hr = g_createPlaced(device, heap, offset, desc, state, clear, riid, out);
  if (SUCCEEDED(hr) && out != nullptr && *out != nullptr) Remember(desc, *out, heap, offset);
  return hr;
}

// The list calls are hooked where the game's first direct command list has them.
HRESULT STDMETHODCALLTYPE CreateListDetour(void* device, UINT node, int type, void* allocator, void* state, REFIID riid, void** out) {
  const HRESULT hr = g_createList(device, node, type, allocator, state, riid, out);
  if (SUCCEEDED(hr) && out != nullptr && *out != nullptr) g_signatures.Started(*out);
  if (SUCCEEDED(hr) && type == kDirectList && out != nullptr && *out != nullptr && !g_drawHooked.load() && !g_drawHooked.exchange(true)) {
    evr::Hook((*reinterpret_cast<void***>(*out))[kDrawIndexedInstancedSlot], reinterpret_cast<void*>(&DrawIndexedDetour),
              reinterpret_cast<void**>(&g_drawIndexed), "DrawIndexedInstanced (empty draws)");
    // Reset first: a list whose start is not seen would keep last time's root signature.
    if (evr::Hook((*reinterpret_cast<void***>(*out))[kResetSlot], reinterpret_cast<void*>(&ResetDetour),
                  reinterpret_cast<void**>(&g_reset), "command list Reset (constant buffers)"))
      evr::Hook((*reinterpret_cast<void***>(*out))[kSetGraphicsRootSignatureSlot], reinterpret_cast<void*>(&SetRootSignatureDetour),
                reinterpret_cast<void**>(&g_setRootSignature), "SetGraphicsRootSignature (constant buffers)");
  }
  return hr;
}

/// `shader` without its needless non-uniform marks and with its light numbers limited, kept in `copy`; how many marks
/// were taken off.
int TakeMarksOff(D3D12_SHADER_BYTECODE& shader, std::vector<std::uint8_t>& copy, int& limits) {
  int marks = 0, limited = 0;
  copy = WithoutNeedlessNonUniform(shader.pShaderBytecode, shader.BytecodeLength, &marks, &limited);
  limits += limited;
  if (!copy.empty()) shader.pShaderBytecode = copy.data();
  return marks;
}

// The Christmas lobby's shaders mark about 91 lookups each as non-uniform, which an AMD driver turns into loops
// (core/shader_uniform.h). They are created without the marks that say nothing; the game's own shaders have none.
// Three of them also read lighting records of the wrong size (core/shader_records.h), which is put right first, and a
// light number that no light has reads as "no light" in every shader.
// D3D12 copies the shaders, so the copies only live for the call. Loading threads, a few hundred calls a level.
HRESULT STDMETHODCALLTYPE CreatePipelineDetour(void* device, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, REFIID riid, void** out) {
  if (desc != nullptr) {
    try {
      D3D12_GRAPHICS_PIPELINE_STATE_DESC changed = *desc;
      std::vector<std::uint8_t> vs, ps;
      const std::vector<std::uint8_t> records = WithGameRecords(changed.PS.pShaderBytecode, changed.PS.BytecodeLength);
      if (!records.empty()) changed.PS.pShaderBytecode = records.data();
      int limits = 0;
      const int marks = TakeMarksOff(changed.VS, vs, limits) + TakeMarksOff(changed.PS, ps, limits);
      if (marks > 0 || limits > 0 || !records.empty()) {
        changed.CachedPSO = {};  // made from the shaders as they were
        const HRESULT hr = g_createPipeline(device, &changed, riid, out);
        if (SUCCEEDED(hr)) {
          if (!records.empty()) {
            const auto* was = static_cast<const std::uint8_t*>(desc->PS.pShaderBytecode) + 4;  // the map's signature
            const unsigned bit = 1u << (was[0] & 31);  // 92, 95 and a0: three bits
            if ((g_recordsSaid.fetch_or(bit) & bit) == 0)
              evr::Log(evr::LogLevel::Info, "[EVR.GPU] a snowball shader reads lighting records of the game's size (%02x%02x%02x%02x)",
                       was[0], was[1], was[2], was[3]);
          }
          if (limits > 0 && !g_limitsSaid.exchange(true))
            evr::Log(evr::LogLevel::Info, "[EVR.GPU] light numbers in shaders are limited to the lights there are");
          if (marks == 0) return hr;
          const int total = g_marksOff += marks, pipelines = ++g_pipelinesChanged;
          if (pipelines == 1 || pipelines % 100 == 0)
            evr::Log(evr::LogLevel::Info, "[EVR.GPU] needless non-uniform lookups taken out of shaders: %d in %d pipelines so far", total, pipelines);
          return hr;
        }
        if (!g_pipelineRefused.exchange(true))
          evr::Log(evr::LogLevel::Warning, "[EVR.GPU] a changed shader was refused (0x%08lx): used as it was",
                   static_cast<unsigned long>(hr));
      }
    } catch (const std::exception&) {  // out of memory: the shaders as they are
    }
  }
  return g_createPipeline(device, desc, riid, out);
}

UINT AdapterVendor(IUnknown* adapter) {
  IDXGIAdapter* dxgi = nullptr;
  if (adapter == nullptr || FAILED(adapter->QueryInterface(__uuidof(IDXGIAdapter), reinterpret_cast<void**>(&dxgi)))) return 0;
  DXGI_ADAPTER_DESC desc{};
  const UINT vendor = SUCCEEDED(dxgi->GetDesc(&desc)) ? desc.VendorId : 0;
  dxgi->Release();
  return vendor;
}

// AMD cards are the ones that hang; config.json "gpu_breadcrumbs" turns the same on for any card, to test it.
bool OnThisCard(UINT vendor) { return vendor == kVendorAmd || g_breadcrumbsEverywhere; }

// DRED's breadcrumbs (which command the GPU stopped at) cost a little on every command list, and the game does not
// turn them on: on for AMD, whose cards are the ones that hang, and where config.json "gpu_breadcrumbs" asks.
void BreadcrumbsOn(IUnknown* adapter) {
  const UINT vendor = AdapterVendor(adapter);
  if (!OnThisCard(vendor)) return;
  using GetDebugInterfaceFn = HRESULT(WINAPI*)(REFIID, void**);
  const auto get = reinterpret_cast<GetDebugInterfaceFn>(GetProcAddress(GetModuleHandleW(L"d3d12.dll"), "D3D12GetDebugInterface"));
  void* settings = nullptr;
  if (get == nullptr || FAILED(get(kIidDredSettings, &settings)) || settings == nullptr) {
    evr::Log(evr::LogLevel::Warning, "[EVR.GPU] DRED settings not available: no breadcrumbs");
    return;
  }
  Slot<void(STDMETHODCALLTYPE*)(void*, int)>(settings, kSetAutoBreadcrumbsSlot)(settings, kDredForcedOn);
  Slot<void(STDMETHODCALLTYPE*)(void*, int)>(settings, kSetPageFaultSlot)(settings, kDredForcedOn);
  static_cast<IUnknown*>(settings)->Release();
  evr::Log(evr::LogLevel::Info, "[EVR.GPU] DRED breadcrumbs on (%s)", vendor == kVendorAmd ? "an AMD card" : "config.json gpu_breadcrumbs");
}

HRESULT WINAPI CreateDeviceDetour(IUnknown* adapter, int level, REFIID riid, void** out) {
  if (g_device.load() == nullptr) BreadcrumbsOn(adapter);
  const HRESULT hr = g_createDevice(adapter, level, riid, out);
  if (SUCCEEDED(hr) && out != nullptr && *out != nullptr && g_device.load() == nullptr) {
    void* device = *out;
    g_device = device;
    void* target = (*reinterpret_cast<void***>(device))[kGetDeviceRemovedReasonSlot];
    evr::Hook(target, reinterpret_cast<void*>(&RemovedReasonDetour), reinterpret_cast<void**>(&g_removedReason),
              "graphics device lost report");
    if (OnThisCard(AdapterVendor(adapter))) {
      g_zeros = MakeZeros(device);
      evr::Hook((*reinterpret_cast<void***>(device))[kCreateHeapSlot], reinterpret_cast<void*>(&CreateHeapDetour),
                reinterpret_cast<void**>(&g_createHeap), "CreateHeap (spare memory)");
      evr::Hook((*reinterpret_cast<void***>(device))[kCreateCommittedResourceSlot], reinterpret_cast<void*>(&CreateCommittedDetour),
                reinterpret_cast<void**>(&g_createCommitted), "CreateCommittedResource (page fault report)");
      evr::Hook((*reinterpret_cast<void***>(device))[kCreatePlacedResourceSlot], reinterpret_cast<void*>(&CreatePlacedDetour),
                reinterpret_cast<void**>(&g_createPlaced), "CreatePlacedResource (page fault report)");
      evr::Hook((*reinterpret_cast<void***>(device))[kCreateRootSignatureSlot], reinterpret_cast<void*>(&CreateRootSignatureDetour),
                reinterpret_cast<void**>(&g_createRootSignature), "CreateRootSignature (constant buffers)");
      evr::Hook((*reinterpret_cast<void***>(device))[kCreateGraphicsPipelineSlot], reinterpret_cast<void*>(&CreatePipelineDetour),
                reinterpret_cast<void**>(&g_createPipeline), "CreateGraphicsPipelineState (shaders)");
      evr::Hook((*reinterpret_cast<void***>(device))[kCreateCommandListSlot], reinterpret_cast<void*>(&CreateListDetour),
                reinterpret_cast<void**>(&g_createList), "CreateCommandList (empty draws)");
    }
    if (g_dev) CloseHandle(CreateThread(nullptr, 0, &DevTrigger, nullptr, 0, nullptr));
  }
  return hr;
}

}  // namespace

void InstallGpuLost(bool dev, bool breadcrumbsEverywhere) {
  g_dev = dev;
  g_breadcrumbsEverywhere = breadcrumbsEverywhere;
  HMODULE d3d12 = LoadLibraryW(L"d3d12.dll");  // the game loads it later; the same module
  void* create = d3d12 != nullptr ? reinterpret_cast<void*>(GetProcAddress(d3d12, "D3D12CreateDevice")) : nullptr;
  if (create == nullptr) {
    evr::Log(evr::LogLevel::Warning, "[EVR.GPU] d3d12.dll has no D3D12CreateDevice: a lost device is not reported");
    return;
  }
  evr::Hook(create, reinterpret_cast<void*>(&CreateDeviceDetour), reinterpret_cast<void**>(&g_createDevice),
            "D3D12CreateDevice (graphics device lost report)");
}

}  // namespace evr_gpu
