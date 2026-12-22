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
#include <string>
#include <vector>

#include "core/gpu_report.h"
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
constexpr int kDrawIndexedInstancedSlot = 13;  // ID3D12GraphicsCommandList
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
std::atomic<bool> g_pipelineRefused{false};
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

// The draw call is hooked where the game's first direct command list has it.
HRESULT STDMETHODCALLTYPE CreateListDetour(void* device, UINT node, int type, void* allocator, void* state, REFIID riid, void** out) {
  const HRESULT hr = g_createList(device, node, type, allocator, state, riid, out);
  if (SUCCEEDED(hr) && type == kDirectList && out != nullptr && *out != nullptr && !g_drawHooked.load() && !g_drawHooked.exchange(true)) {
    evr::Hook((*reinterpret_cast<void***>(*out))[kDrawIndexedInstancedSlot], reinterpret_cast<void*>(&DrawIndexedDetour),
              reinterpret_cast<void**>(&g_drawIndexed), "DrawIndexedInstanced (empty draws)");
  }
  return hr;
}

/// `shader` without its needless non-uniform marks, kept in `copy`; how many were taken off.
int TakeMarksOff(D3D12_SHADER_BYTECODE& shader, std::vector<std::uint8_t>& copy) {
  int marks = 0;
  copy = WithoutNeedlessNonUniform(shader.pShaderBytecode, shader.BytecodeLength, &marks);
  if (!copy.empty()) shader.pShaderBytecode = copy.data();
  return marks;
}

// The Christmas lobby's shaders mark about 91 lookups each as non-uniform, which an AMD driver turns into loops
// (core/shader_uniform.h). They are created without the marks that say nothing; the game's own shaders have none.
// D3D12 copies the shaders, so the copies only live for the call. Loading threads, a few hundred calls a level.
HRESULT STDMETHODCALLTYPE CreatePipelineDetour(void* device, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, REFIID riid, void** out) {
  if (desc != nullptr) {
    try {
      D3D12_GRAPHICS_PIPELINE_STATE_DESC changed = *desc;
      std::vector<std::uint8_t> vs, ps;
      const int marks = TakeMarksOff(changed.VS, vs) + TakeMarksOff(changed.PS, ps);
      if (marks > 0) {
        changed.CachedPSO = {};  // made from the shaders as they were
        const HRESULT hr = g_createPipeline(device, &changed, riid, out);
        if (SUCCEEDED(hr)) {
          const int total = g_marksOff += marks, pipelines = ++g_pipelinesChanged;
          if (pipelines == 1 || pipelines % 100 == 0)
            evr::Log(evr::LogLevel::Info, "[EVR.GPU] needless non-uniform lookups taken out of shaders: %d in %d pipelines so far", total, pipelines);
          return hr;
        }
        if (!g_pipelineRefused.exchange(true))
          evr::Log(evr::LogLevel::Warning, "[EVR.GPU] a shader without its non-uniform marks was refused (0x%08lx): used as it was",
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
      evr::Hook((*reinterpret_cast<void***>(device))[kCreateGraphicsPipelineSlot], reinterpret_cast<void*>(&CreatePipelineDetour),
                reinterpret_cast<void**>(&g_createPipeline), "CreateGraphicsPipelineState (non-uniform lookups)");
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
