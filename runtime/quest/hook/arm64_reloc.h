// AArch64 instruction relocator for the Quest hook engine. Pure functions over 32-bit encodings: nothing here touches
// memory protection or executes code, so every case is testable on any host (runtime/quest/tests/reloc_test.cpp).
//
// Relocating an instruction means re-emitting it at a new address (the trampoline) so it does exactly what it did at
// its original address. PC-relative instructions are re-encoded when the new address is within the encoding's range
// ("near" form) and otherwise expanded to an absolute sequence ("far" form). Anything not known to be safe to copy is
// REFUSED with a reason: a wrong relocation crashes the game, a refusal only means one hook is not installed.
//
// Scratch register: far forms of B, BL, B.cond, CBZ/CBNZ, TBZ/TBNZ, SIMD LDR (literal), integer LDR (literal) into
// XZR/WZR, and the absolute jump back out of a trampoline use X17 (IP1). See hook.h for why that is safe at a
// function entry and RelocateBlock for the check that refuses when the overwritten code itself mentions X17.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace evr::quest::arm64 {

// Fixed encodings used by the engine.
constexpr uint32_t kNop = 0xD503201Fu;
constexpr uint32_t kLdrX17Plus8 = 0x58000051u;  // LDR X17, #8
// Absolute jumps end in RET X17, not BR X17: BR sets PSTATE.BTYPE and must land on a landing pad when the
// destination page is BTI-guarded (the jump back into the middle of a hooked function never does); RET sets BTYPE to
// 00 and needs none. Measured: BR X17 back into a PROT_BTI page dies with SIGILL (tests/bti_test.cpp).
constexpr uint32_t kRetX17 = 0xD65F0220u;       // RET X17
constexpr uint32_t kBtiC = 0xD503245Fu;         // HINT #34
constexpr uint32_t kBtiJc = 0xD50324DFu;        // HINT #38: accepts every BTYPE, so it can stand in for any pad
constexpr uint32_t kPaciasp = 0xD503233Fu;      // HINT #25
constexpr uint32_t kPacibsp = 0xD503237Fu;      // HINT #27

enum class Kind {
    Plain,       // not PC-relative: copied as is
    B,           // B imm26
    BL,          // BL imm26
    BCond,       // B.cond imm19
    CB,          // CBZ / CBNZ imm19
    TB,          // TBZ / TBNZ imm14
    Adr,         // ADR imm21
    Adrp,        // ADRP imm21 (4 KiB pages)
    LdrLit,      // LDR Wt / LDR Xt / LDRSW Xt (literal)
    LdrLitSimd,  // LDR St / Dt / Qt (literal)
    PrfmLit,     // PRFM (literal)
    Refuse,      // PC-relative we do not handle, or an encoding we do not recognise
};

// Classifies one encoding. On Kind::Refuse, *why (if given) says what it is.
Kind Classify(uint32_t insn, std::string* why = nullptr);

// For PC-relative kinds: the absolute address the instruction refers to when it sits at `pc`.
uint64_t TargetOf(uint32_t insn, uint64_t pc);

// True when any 5-bit register field position of `insn` ([4:0], [9:5], [14:10], [20:16]) holds 17. Over-approximates
// "reads or writes X17/W17" on purpose (an immediate that happens to hold 17 also counts): a false positive only
// refuses a hook.
bool MentionsX17(uint32_t insn);

// Code being emitted at a known address: words[0] lives at `base`.
struct Code {
    explicit Code(uint64_t b = 0) : base(b) {}
    uint64_t base = 0;
    std::vector<uint32_t> words;
    bool clobbers_x17 = false;
    uint64_t pc() const { return base + 4 * static_cast<uint64_t>(words.size()); }
    void Put(uint32_t w) { words.push_back(w); }
    void Quad(uint64_t v) {
        words.push_back(static_cast<uint32_t>(v));
        words.push_back(static_cast<uint32_t>(v >> 32));
    }
};

// Re-emits `insn` (originally at `src_pc`) at out.pc(). Returns false with *why on refusal; nothing is appended then.
bool RelocateOne(uint32_t insn, uint64_t src_pc, Code& out, std::string* why);

// Unconditional jump from out.pc() to `dest`: a direct B when in range, else LDR X17,#8; RET X17; .quad dest.
void EmitJump(Code& out, uint64_t dest);
// Always the 16-byte absolute form (used for the patch at a target when no near trampoline page exists).
void EmitAbsJump(Code& out, uint64_t dest);
// B from `from` to `to`, or 0 if out of range / misaligned.
uint32_t EncodeB(uint64_t from, uint64_t to);

// Relocates the `n` instructions that start at `src_pc` into `out`, then jumps back to src_pc + 4*n. Refuses when:
// one of them is refused by RelocateOne; a branch among them targets another of them (its copy would jump into the
// patch); or any of them mentions X17 while the emitted code clobbers X17.
bool RelocateBlock(const uint32_t* insns, size_t n, uint64_t src_pc, Code& out, std::string* why);

}  // namespace evr::quest::arm64
