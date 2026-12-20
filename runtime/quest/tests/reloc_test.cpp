// Relocator unit test: pure functions over encodings. The vectors in reloc_vectors.inc come from GNU as + ld
// (gen_vectors.sh over reloc_cases.txt); the hand-written cases below cover refusals and the block rules.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "hook/arm64_reloc.h"

using namespace evr::quest::arm64;

namespace {

struct Vec {
    const char* name;
    uint64_t a, t, o;
    uint32_t in;
    std::vector<uint32_t> expect;
};

const Vec kVecs[] = {
#include "reloc_vectors.inc"
};

int g_pass = 0, g_fail = 0;

void Check(bool ok, const std::string& name, const std::string& detail = "") {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        std::printf("FAIL %s %s\n", name.c_str(), detail.c_str());
    }
}

std::string Hex(const std::vector<uint32_t>& w) {
    std::string s;
    char b[16];
    for (uint32_t x : w) {
        std::snprintf(b, sizeof b, "%08x ", x);
        s += b;
    }
    return s;
}

void RefuseOne(const char* name, uint32_t insn) {
    Code c{0x40000000};
    std::string why;
    const bool ok = RelocateOne(insn, 0x40000000, c, &why);
    Check(!ok && c.words.empty() && !why.empty(), name, ok ? "accepted" : "");
    if (!ok) std::printf("  refused %-22s %08x: %s\n", name, insn, why.c_str());
}

}  // namespace

int main() {
    for (const Vec& v : kVecs) {
        const Kind k = Classify(v.in);
        Check(k != Kind::Refuse, std::string(v.name) + " classify");
        if (k != Kind::Plain) {
            const uint64_t want = k == Kind::Adrp ? (v.t & ~0xFFFull) : v.t;
            Check(TargetOf(v.in, v.a) == want, std::string(v.name) + " target");
        }
        Code c{v.o};
        std::string why;
        const bool ok = RelocateOne(v.in, v.a, c, &why);
        Check(ok && c.words == v.expect, v.name, "got " + Hex(c.words) + " want " + Hex(v.expect) + " " + why);
    }
    std::printf("vectors: %zu\n", sizeof kVecs / sizeof kVecs[0]);

    // Refusals: PC-relative or unknown encodings must never be copied.
    RefuseOne("bc.eq (FEAT_HBC)", 0x54000010u);
    RefuseOne("bc.ne (FEAT_HBC)", 0x54000011u);
    RefuseOne("cb<cc> class (CMPBR)", 0x74000000u);
    RefuseOne("udf #0", 0x00000000u);
    RefuseOne("unallocated op0=0001", 0x02000000u);
    RefuseOne("unallocated op0=0011", 0x06000000u);
    RefuseOne("sve class", 0x04A00000u);
    RefuseOne("simd ldr literal opc=3", 0xDC000000u);

    // ADR / ADRP into XZR have no effect: NOP.
    {
        Code c{0x50000000};
        Check(RelocateOne(0x1000001Fu, 0x40000000, c, nullptr) && c.words == std::vector<uint32_t>{kNop}, "adr xzr");
    }
    // Block: a typical prologue moved far away ends in an absolute jump back to src+16.
    {
        const uint32_t pro[4] = {0xA9BF7BFDu /*stp x29,x30,[sp,#-16]!*/, 0x910003FDu /*mov x29,sp*/,
                                 0x90000000u /*adrp x0,.*/, 0x58000081u /*ldr x1,.+16*/};
        Code c{0x7000000000ull};
        std::string why;
        const bool ok = RelocateBlock(pro, 4, 0x40000000, c, &why);
        const size_t n = c.words.size();
        Check(ok && n == 2 + 4 + 5 + 4 && c.words[0] == pro[0] && c.words[1] == pro[1] &&
                  c.words[n - 4] == kLdrX17Plus8 && c.words[n - 3] == kRetX17 && c.words[n - 2] == 0x40000010u &&
                  c.words[n - 1] == 0,
              "block far prologue", Hex(c.words) + why);
    }
    // Block: near trampoline returns with one B.
    {
        const uint32_t pro[1] = {0xA9BF7BFDu};
        Code c{0x40100000};
        const bool ok = RelocateBlock(pro, 1, 0x40000000, c, nullptr);
        Check(ok && c.words.size() == 2 && c.words[1] == EncodeB(0x40100004, 0x40000004) && !c.clobbers_x17,
              "block near B back");
    }
    // Block: a branch into the overwritten range is refused.
    {
        const uint32_t code[4] = {0xB4000040u /*cbz x0,.+8*/, kNop, kNop, kNop};
        Code c{0x50000000};
        std::string why;
        Check(!RelocateBlock(code, 4, 0x40000000, c, &why) && c.words.empty(), "block internal branch", why);
        std::printf("  refused block internal branch: %s\n", why.c_str());
    }
    // Block: X17 used by the overwritten code is refused when the trampoline needs X17, allowed when it does not.
    {
        const uint32_t code[4] = {0xAA0003F1u /*mov x17,x0*/, kNop, kNop, kNop};
        Code far{0x7000000000ull};
        std::string why;
        Check(!RelocateBlock(code, 4, 0x40000000, far, &why) && far.words.empty(), "block x17 far refused", why);
        std::printf("  refused block x17: %s\n", why.c_str());
        Code near{0x40001000};
        Check(RelocateBlock(code, 4, 0x40000000, near, &why), "block x17 near allowed", why);
    }
    // Block: a refused instruction anywhere refuses the whole block and leaves the output untouched.
    {
        const uint32_t code[4] = {kNop, kNop, 0x54000010u, kNop};
        Code c{0x50000000};
        std::string why;
        Check(!RelocateBlock(code, 4, 0x40000000, c, &why) && c.words.empty(), "block with bc.cond", why);
    }
    std::printf("reloc_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
