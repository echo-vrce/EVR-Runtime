// AArch64 relocator. Encodings: Arm ARM (DDI 0487) section C4 "A64 instruction set encoding"; every encoding emitted
// here is checked against GNU as + ld output by runtime/quest/tests/gen_vectors.sh.
#include "hook/arm64_reloc.h"

namespace evr::quest::arm64 {
namespace {

int64_t SignExtend(uint64_t v, unsigned bits) {
    const uint64_t m = 1ull << (bits - 1);
    v &= (1ull << bits) - 1;
    return static_cast<int64_t>((v ^ m) - m);
}

bool Fits(int64_t off, unsigned bits, unsigned shift) {
    if (off & ((1ll << shift) - 1)) return false;
    const int64_t lim = 1ll << (bits - 1 + shift);
    return off >= -lim && off < lim;
}

int64_t Delta(uint64_t from, uint64_t to) { return static_cast<int64_t>(to - from); }

uint32_t Imm19(int64_t off) { return (static_cast<uint32_t>(off >> 2) & 0x7FFFFu) << 5; }
uint32_t Imm14(int64_t off) { return (static_cast<uint32_t>(off >> 2) & 0x3FFFu) << 5; }

uint32_t EncodeAdr(bool page, unsigned rd, int64_t imm) {
    const uint32_t u = static_cast<uint32_t>(imm) & 0x1FFFFFu;
    return (page ? 0x90000000u : 0x10000000u) | ((u & 3u) << 29) | ((u >> 2) << 5) | rd;
}

void Fail(std::string* why, const std::string& s) {
    if (why) *why = s;
}

// Conditional far form: inverted branch over an absolute jump (5 words, so the inverted branch skips +20).
void EmitCondFar(Code& out, uint32_t inverted_with_plus20, uint64_t dest) {
    out.Put(inverted_with_plus20);
    EmitAbsJump(out, dest);
}

}  // namespace

Kind Classify(uint32_t i, std::string* why) {
    if ((i & 0x7C000000u) == 0x14000000u) return (i >> 31) ? Kind::BL : Kind::B;
    if ((i & 0xFF000010u) == 0x54000000u) return Kind::BCond;
    if ((i & 0xFF000010u) == 0x54000010u) {
        Fail(why, "BC.cond (FEAT_HBC) is PC-relative and not handled");
        return Kind::Refuse;
    }
    if ((i & 0x7E000000u) == 0x34000000u) return Kind::CB;
    if ((i & 0x7E000000u) == 0x36000000u) return Kind::TB;
    if ((i & 0x1F000000u) == 0x10000000u) return (i >> 31) ? Kind::Adrp : Kind::Adr;
    if ((i & 0x3B000000u) == 0x18000000u) {
        const unsigned opc = i >> 30, v = (i >> 26) & 1u;
        if (!v) return opc == 3 ? Kind::PrfmLit : Kind::LdrLit;
        if (opc == 3) {
            Fail(why, "unallocated SIMD load (literal) encoding");
            return Kind::Refuse;
        }
        return Kind::LdrLitSimd;
    }
    const unsigned op0 = (i >> 25) & 0xFu;
    if (op0 == 0x8 || op0 == 0x9) return Kind::Plain;  // data processing (immediate); ADR/ADRP handled above
    if (op0 == 0xA || op0 == 0xB) {                    // branches, exception generation, system
        if ((i & 0xFE000000u) == 0xD6000000u) return Kind::Plain;  // BR/BLR/RET and PAC forms (register)
        if ((i & 0xFFC00000u) == 0xD5000000u) return Kind::Plain;  // system: hints (NOP, BTI, PACIASP), barriers, MRS
        if ((i & 0xFF000000u) == 0xD4000000u) return Kind::Plain;  // SVC, HVC, BRK, ...
        Fail(why, "unrecognised encoding in the branch/system class (possibly PC-relative)");
        return Kind::Refuse;
    }
    if ((op0 & 0x5u) == 0x4u) return Kind::Plain;  // loads and stores; the only PC-relative ones (literal) are above
    if ((op0 & 0x7u) == 0x5u) return Kind::Plain;  // data processing (register)
    if ((op0 & 0x7u) == 0x7u) return Kind::Plain;  // data processing (SIMD and FP)
    Fail(why, "encoding in a reserved, SME, SVE or unallocated class: not relocated");
    return Kind::Refuse;
}

uint64_t TargetOf(uint32_t i, uint64_t pc) {
    switch (Classify(i)) {
        case Kind::B:
        case Kind::BL: return pc + SignExtend(i, 26) * 4;
        case Kind::BCond:
        case Kind::CB:
        case Kind::LdrLit:
        case Kind::LdrLitSimd:
        case Kind::PrfmLit: return pc + SignExtend(i >> 5, 19) * 4;
        case Kind::TB: return pc + SignExtend(i >> 5, 14) * 4;
        case Kind::Adr: return pc + SignExtend(((i >> 5) & 0x7FFFFu) << 2 | ((i >> 29) & 3u), 21);
        case Kind::Adrp:
            return (pc & ~0xFFFull) + (SignExtend(((i >> 5) & 0x7FFFFu) << 2 | ((i >> 29) & 3u), 21) << 12);
        default: return 0;
    }
}

bool MentionsX17(uint32_t i) {
    return (i & 31u) == 17 || ((i >> 5) & 31u) == 17 || ((i >> 10) & 31u) == 17 || ((i >> 16) & 31u) == 17;
}

uint32_t EncodeB(uint64_t from, uint64_t to) {
    const int64_t d = Delta(from, to);
    if (!Fits(d, 26, 2)) return 0;
    return 0x14000000u | (static_cast<uint32_t>(d >> 2) & 0x3FFFFFFu);
}

void EmitAbsJump(Code& out, uint64_t dest) {
    out.Put(kLdrX17Plus8);
    out.Put(kRetX17);
    out.Quad(dest);
    out.clobbers_x17 = true;
}

void EmitJump(Code& out, uint64_t dest) {
    if (const uint32_t b = EncodeB(out.pc(), dest)) {
        out.Put(b);
        return;
    }
    EmitAbsJump(out, dest);
}

bool RelocateOne(uint32_t i, uint64_t src_pc, Code& out, std::string* why) {
    std::string reason;
    const Kind k = Classify(i, &reason);
    if (k == Kind::Refuse) {
        Fail(why, reason);
        return false;
    }
    if (k == Kind::Plain) {
        out.Put(i);
        return true;
    }
    const uint64_t t = TargetOf(i, src_pc);
    const int64_t d = Delta(out.pc(), t);
    const unsigned rt = i & 31u;
    switch (k) {
        case Kind::B:
            if (Fits(d, 26, 2)) out.Put((i & 0xFC000000u) | (static_cast<uint32_t>(d >> 2) & 0x3FFFFFFu));
            else EmitAbsJump(out, t);
            return true;
        case Kind::BL:
            if (Fits(d, 26, 2)) {
                out.Put((i & 0xFC000000u) | (static_cast<uint32_t>(d >> 2) & 0x3FFFFFFu));
            } else {  // LDR X17, #12; ADR X30, #16; RET X17; .quad t  (returns to the word after the literal)
                // Not BLR X17: a callee reached only by direct BL may have no landing pad, and BLR into a guarded
                // page would then fault. RET sets BTYPE to 00, so it needs none.
                out.Put(0x58000071u);
                out.Put(0x1000009Eu);
                out.Put(kRetX17);
                out.Quad(t);
                out.clobbers_x17 = true;
            }
            return true;
        case Kind::BCond: {
            const unsigned cond = i & 15u;
            if (Fits(d, 19, 2)) out.Put((i & 0xFF00001Fu) | Imm19(d));
            else if (cond >= 14) EmitAbsJump(out, t);  // AL / NV both mean "always"; NV has no inverse
            else EmitCondFar(out, 0x54000000u | Imm19(20) | (cond ^ 1u), t);
            return true;
        }
        case Kind::CB:
            if (Fits(d, 19, 2)) out.Put((i & 0xFF00001Fu) | Imm19(d));
            else EmitCondFar(out, ((i ^ 0x01000000u) & 0xFF00001Fu) | Imm19(20), t);
            return true;
        case Kind::TB:
            if (Fits(d, 14, 2)) out.Put((i & 0xFFF8001Fu) | Imm14(d));
            else EmitCondFar(out, ((i ^ 0x01000000u) & 0xFFF8001Fu) | Imm14(20), t);
            return true;
        case Kind::Adr:
        case Kind::Adrp: {
            if (rt == 31) {  // destination XZR: no architectural effect
                out.Put(kNop);
                return true;
            }
            if (k == Kind::Adr && Fits(d, 21, 0)) {
                out.Put(EncodeAdr(false, rt, d));
            } else if (k == Kind::Adrp && Fits(Delta(out.pc() & ~0xFFFull, t), 21, 12)) {
                out.Put(EncodeAdr(true, rt, Delta(out.pc() & ~0xFFFull, t) >> 12));
            } else {  // LDR Xd, #8; B #12; .quad t
                out.Put(0x58000040u | rt);
                out.Put(0x14000003u);
                out.Quad(t);
            }
            return true;
        }
        case Kind::LdrLit:
        case Kind::LdrLitSimd:
        case Kind::PrfmLit: {
            if (Fits(d, 19, 2)) {
                out.Put((i & 0xFF00001Fu) | Imm19(d));
                return true;
            }
            if (k == Kind::PrfmLit) {  // a prefetch hint has no architectural effect
                out.Put(kNop);
                return true;
            }
            const unsigned opc = i >> 30;
            const bool simd = k == Kind::LdrLitSimd;
            const unsigned addr = (simd || rt == 31) ? 17u : rt;  // Xt itself holds the address when it can
            out.Put(0x58000040u | addr);                         // LDR Xaddr, #8
            out.Put(0x14000003u);                                // B #12
            out.Quad(t);
            if (addr == 17) out.clobbers_x17 = true;
            uint32_t ld;
            if (!simd) ld = opc == 0 ? 0xB9400000u : opc == 1 ? 0xF9400000u : 0xB9800000u;  // LDR W / LDR X / LDRSW
            else ld = opc == 0 ? 0xBD400000u : opc == 1 ? 0xFD400000u : 0x3DC00000u;       // LDR S / D / Q
            out.Put(ld | (addr << 5) | rt);
            return true;
        }
        default: break;
    }
    Fail(why, "internal: unhandled kind");
    return false;
}

bool RelocateBlock(const uint32_t* insns, size_t n, uint64_t src_pc, Code& out, std::string* why) {
    const uint64_t lo = src_pc, hi = src_pc + 4 * n;
    bool mentions17 = false;
    for (size_t k = 0; k < n; ++k) {
        const Kind kind = Classify(insns[k]);
        if (kind == Kind::B || kind == Kind::BL || kind == Kind::BCond || kind == Kind::CB || kind == Kind::TB) {
            const uint64_t t = TargetOf(insns[k], src_pc + 4 * k);
            if (t > lo && t < hi) {
                Fail(why, "instruction " + std::to_string(k) + " branches into the overwritten range");
                return false;
            }
        }
        // Register use: B/BL/B.cond/PRFM/SIMD LDR name no general register; CB/TB/ADR/ADRP/LDR name only Rt; the
        // rest are checked field by field (over-approximate).
        if (kind == Kind::Plain || kind == Kind::Refuse) {
            if (MentionsX17(insns[k])) mentions17 = true;
        } else if (kind == Kind::CB || kind == Kind::TB || kind == Kind::Adr || kind == Kind::Adrp ||
                   kind == Kind::LdrLit) {
            if ((insns[k] & 31u) == 17) mentions17 = true;
        }
    }
    const size_t start = out.words.size();
    const bool was = out.clobbers_x17;
    out.clobbers_x17 = false;
    for (size_t k = 0; k < n; ++k) {
        std::string r;
        if (!RelocateOne(insns[k], src_pc + 4 * k, out, &r)) {
            Fail(why, "instruction " + std::to_string(k) + ": " + r);
            out.words.resize(start);
            out.clobbers_x17 = was;
            return false;
        }
    }
    EmitJump(out, hi);
    if (mentions17 && out.clobbers_x17) {
        Fail(why, "the overwritten instructions use X17, which the trampoline needs as scratch");
        out.words.resize(start);
        out.clobbers_x17 = was;
        return false;
    }
    out.clobbers_x17 = out.clobbers_x17 || was;
    return true;
}

}  // namespace evr::quest::arm64
