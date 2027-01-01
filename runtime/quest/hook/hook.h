// Inline function hooks for AArch64 Linux/Android (the Quest runtime's replacement for MinHook, which is x86 only).
//
// Install(target, detour, &original) overwrites the first instruction(s) of `target` with a jump to `detour` and
// returns in `original` a trampoline that runs the overwritten instructions (relocated, arm64_reloc.h) and continues
// in `target`. Remove(target) puts the original bytes back.
//
// The patch:
//   * near (default when possible): one 4-byte `B` to a trampoline page allocated within +-128 MiB of the target.
//     That page starts with a thunk `LDR X17, #8; RET X17; .quad detour`.
//   * far (fallback): 16 bytes at the target, `LDR X17, #8; RET X17; .quad detour`, and four instructions relocated.
//   Clobbered register: X17 (IP1), in the patch/thunk and in the trampoline's jumps. AAPCS64 reserves X16/X17 as
//   intra-procedure-call scratch registers that a linker veneer or PLT stub may overwrite between a call and the
//   callee's first instruction, so no caller can rely on X17 at a function entry. That only holds AT A FUNCTION
//   ENTRY: hook function entries only. Inside the trampoline the relocator refuses if the overwritten instructions
//   themselves use X17 while the emitted code needs it.
//
// BTI and PAC: if the target page is BTI-guarded (smaps VmFlags "bt") an indirect call (BLR, PLT) must land on a
//   landing pad. When the target begins with BTI the BTI stays in place and the patch goes after it; when it begins
//   with PACIASP/PACIBSP (an implicit landing pad) that word becomes `BTI jc` (accepts every branch type) and the
//   PACIxSP moves to the head of the trampoline, so the detour is entered with an unsigned LR and the original still
//   signs it before its own AUTIxSP. On an unguarded page the first word is relocated like any other.
//
// Concurrency (what is guaranteed): each patch word is written with one aligned 32-bit store, so no thread ever
//   executes half of an instruction; the near patch is ONE word, so a thread entering the function sees either the
//   whole old instruction or the whole new branch. Not guaranteed: with the far 16-byte patch (and the BTI/PAC
//   two-word layouts), a thread that is executing inside the first 16-20 bytes at the moment of Install or Remove can
//   run a mix of old and new words. Trampoline pages are never unmapped (a thread may still be inside one).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace evr::quest::hook {

struct Result {
    bool ok = false;
    std::string reason;  // empty when ok
    explicit operator bool() const { return ok; }
};

Result Install(void* target, void* detour, void** original);
Result Remove(void* target);
/// Inside a function: the one instruction at `at` becomes a B to `code`, which goes on with the instruction after it.
/// `code` keeps every register it uses. Never undone.
Result Replace(void* at, const std::vector<uint32_t>& code);

struct Info {
    bool near = false;           // 4-byte B patch
    uint64_t patch_at = 0;       // address of the patch (target, or target + 4 for the BTI/PAC layouts)
    size_t patch_bytes = 0;      // 4 or 16
    uint64_t trampoline = 0;     // the `original` handed out
    bool used_proc_mem = false;  // the write went through /proc/self/mem (mprotect was refused or forced)
};
bool GetInfo(void* target, Info* out);

// Test knobs (defaults are the production behaviour).
struct Options {
    bool allow_near = true;         // false: never allocate within B range, always the 16-byte patch
    bool far_hint = false;          // with allow_near=false: put the trampoline more than 4 GiB away (all far forms)
    bool force_proc_mem = false;    // write through /proc/self/mem instead of mprotect
    bool force_bti_layout = false;  // treat every target page as BTI-guarded
};
void SetOptions(const Options& o);

}  // namespace evr::quest::hook
