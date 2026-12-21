// The resources feature's pins: libr15 addresses for serving a replacement resource buffer on Quest.
//
// Every number is from lane F2's static read of libr15.so md5 2b58d424ad2be76fb2cc1b9a50004a77 (the identity
// game/pins.h checks first): briefs FOUND-F2-resource-serving.md and FOUND-F2.tsv (README.md "Sources").
// Code pins use game/pins.h's Pin format (dlsym by mangled name, required to equal load bias + vaddr). Data pins and
// the stub inside Ducky's patch have no symbol: they are load bias + vaddr, and the code words below are checked in
// memory before anything is written.
#pragma once

#include <cstdint>

#include "game/pins.h"

namespace evr::quest::resources {

using Pin = evr::quest::game::Pin;

// How sure we are of a pin (as in cosmetics_pins.h). The slot chain acts only through kNameSignature code pins and
// data pins whose every access was read in the disassembly (F2 sec. 1: the only two references to the slot).
enum class Confidence { kNameSignature, kName, kReadCode, kReadData };

// CResourceManager::AsyncResourceIOCallback(SIORequestCallbackData&): first word `b 0x1a84a10` (Ducky's patch).
constexpr Pin kCallback = {"AsyncResourceIOCallback",
                           "_ZN10NRadEngine16CResourceManager23AsyncResourceIOCallbackERNS_22SIORequestCallbackDataE",
                           0x02543448, 484, 0x17d50572u, true};
constexpr Confidence kCallbackConfidence = Confidence::kNameSignature;

// Ducky's stub (no symbol): stp x0,x30,[sp,#-16]!; adrp x9,0x37d2000; add x9,x9,#0x560; ldr x10,[x9]
constexpr uint64_t kStubVaddr = 0x01a84a10;
constexpr uint32_t kStubWords[4] = {0xa9bf7be0u, 0xd000ea69u, 0x91158129u, 0xf940012au};

// The slot the stub calls through: 0 = not resolved yet, 1 = load failed, else void(*)(SIORequestCallbackData*).
constexpr uint64_t kSlotVaddr = 0x037d2560;

// How the stub resolves the slot when it holds 0 (strings MEASURED by F2 in libr15 at 0x1a84aa0..0x1a84b01).
constexpr const char* kPatchPath = "/data/data/com.readyatdawn.r15/libassetpatch.so";
constexpr const char* kPatchSoname = "libassetpatch.so";
constexpr const char* kPatchSymbol = "assetpatch_on_io";

// NRadEngine::CMemoryContext::context: exported OBJECT, a pointer to the memory context data; +0x10 the allocator
// of resource buffer 0, +0x18 that of buffer 1 (FreeResourceMemory frees through them).
constexpr Pin kMemoryContext = {"MemoryContext", "_ZN10NRadEngine14CMemoryContext7contextE", 0x037688c0, 8};
constexpr uint64_t kCtxAlloc0 = 0x10, kCtxAlloc1 = 0x18;

// The request the callback receives (SIORequestCallbackData, = streaming request + 0x478).
constexpr uint64_t kReqStatus = 0x00;    // u32, 4 = read ok
constexpr uint64_t kReqResource = 0x08;  // CResource*
constexpr uint64_t kReqIndex = 0x10;     // u32, buffer index 0 or 1
constexpr uint64_t kReqData = 0x18;      // void*
constexpr uint64_t kReqSize = 0x20;      // u64
constexpr uint64_t kReqAlloc = 0x28;     // CAllocator* that allocated data
constexpr uint64_t kReqAlign = 0x30;     // u64 alignment data was allocated with
constexpr uint32_t kStatusReadOk = 4;

// The resource: runtime type symbol and name symbol (positive controls: CResource::SetName, InitializeResource).
constexpr uint64_t kResType = 0x28, kResName = 0x38;

// CAllocator virtual slots (offset from the vtable's address point).
constexpr uint64_t kVAllocAligned = 0x30;  // void* (this, uint64 align, uint64 size)
constexpr uint64_t kVFreeAligned = 0x40;   // void (this, const void* ptr)

// ---- the package side (packages_quest.h): observer only ----
constexpr Pin kAddPackage = {"AddPackage", "_ZN10NRadEngine16CResourceManager10AddPackageENS_9CSymbol64EPKc",
                             0x02543238, 60};
constexpr uint64_t kManagerGlobalVaddr = 0x0376ed60;     // CResourceManager* (no symbol; CEngine::InitGlobals+0x1d0)
constexpr uint64_t kLastStockAddPackageRet = 0x02aa9040;  // return address of the last stock AddPackage (locale set)

}  // namespace evr::quest::resources
