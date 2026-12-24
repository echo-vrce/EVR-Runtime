// module/ + hook/import_hook + log/ test. argv[1] = md5 of libevrt.so, argv[2] = its GNU build id (from md5sum and
// readelf -n, outside the program), so the identity is checked against independent tools.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "hook/import_hook.h"
#include "log/log.h"
#include "module/module.h"

extern "C" size_t evrt_len(const char* s);
extern "C" void* evrt_strlen_addr();

using namespace evr::quest;

namespace {

int g_pass = 0, g_fail = 0;
void Check(bool ok, const std::string& what) {
    if (ok) ++g_pass;
    else {
        ++g_fail;
        std::printf("FAIL %s\n", what.c_str());
    }
}

size_t MyStrlen(const char*) { return 4242; }
size_t MyStrlen2(const char*) { return 4343; }

}  // namespace

int main(int argc, char** argv) {
    // md5 against RFC 1321 appendix A.5 vectors.
    Check(module::Md5Hex("", 0) == "d41d8cd98f00b204e9800998ecf8427e", "md5 empty");
    Check(module::Md5Hex("abc", 3) == "900150983cd24fb0d6963f7d28e17f72", "md5 abc");
    Check(module::Md5Hex("message digest", 14) == "f96b697d7cb7938d525a2f31aaf161d0", "md5 message digest");
    const char* r80 = "12345678901234567890123456789012345678901234567890123456789012345678901234567890";
    Check(module::Md5Hex(r80, 80) == "57edf4a22be3c955ac49da2e2107b67a", "md5 80 digits");

    module::Module m;
    Check(module::Find("libevrt.so", &m), "find libevrt.so");
    module::Module absent;
    Check(!module::Find("libnot-loaded-evr.so", &absent), "absent module not found");
    std::printf("libevrt.so base=0x%llx size=%llu exec_segments=%zu path=%s\n", (unsigned long long)m.base,
                (unsigned long long)m.size, m.exec.size(), m.path.c_str());
    Check(m.base && m.size && !m.exec.empty(), "module layout");
    const uint64_t fn = reinterpret_cast<uint64_t>(&evrt_len);
    Check(fn >= m.base && fn < m.base + m.size, "evrt_len inside the module");

    module::Identity id;
    std::string why;
    Check(module::Identify(m, &id, &why), "identify " + why);
    std::printf("identity md5=%s build_id=%s size=%llu\n", id.md5.c_str(), id.build_id.c_str(),
                (unsigned long long)id.file_size);
    if (argc > 2) {
        Check(id.md5 == argv[1], std::string("md5 matches md5sum ") + argv[1]);
        Check(id.build_id == argv[2], std::string("build id matches readelf ") + argv[2]);
    }

    // Pattern from evrt_len's first 8 bytes with byte 2 wildcarded: exactly one match, at evrt_len.
    char pat[64];
    const uint8_t* b = reinterpret_cast<const uint8_t*>(fn);
    std::snprintf(pat, sizeof pat, "%02X %02X ?? %02X %02X %02X %02X %02X", b[0], b[1], b[3], b[4], b[5], b[6], b[7]);
    module::Pattern p;
    Check(module::ParsePattern(pat, &p, &why), "parse " + std::string(pat));
    uint64_t hit = 0;
    Check(module::ScanUnique(m, p, &hit, &why) && hit == fn, std::string("unique scan ") + pat + " " + why);
    // RET occurs in every function: more than one match must be reported, never one picked.
    Check(module::ParsePattern("C0 03 5F D6", &p, &why), "parse ret");
    const size_t rets = module::Scan(m, p).size();
    Check(rets >= 2 && !module::ScanUnique(m, p, &hit, &why), "multiple matches refused");
    std::printf("RET pattern: %zu matches; ScanUnique says: %s\n", rets, why.c_str());
    Check(module::ParsePattern("DE AD BE EF 11 22 33 44 55", &p, &why) && !module::ScanUnique(m, p, &hit, &why) &&
              why == "no match",
          "no match reported");
    Check(!module::ParsePattern("F4 4G", &p, &why), "bad pattern refused");
    Check(!module::ParsePattern("?? F4", &p, &why), "leading wildcard refused");

    // Import hook: only libevrt.so's strlen changes.
    Check(evrt_len("abc") == 3, "import before");
    void* orig = nullptr;
    hook::Result r = hook::HookImport("libevrt.so", "strlen", reinterpret_cast<void*>(&MyStrlen), &orig);
    Check(r.ok, "hook import " + r.reason);
    Check(evrt_len("abc") == 4242, "import hooked (PLT call)");
    Check(evrt_strlen_addr() == reinterpret_cast<void*>(&MyStrlen), "import hooked (address taken, GLOB_DAT)");
    Check(orig && reinterpret_cast<size_t (*)(const char*)>(orig)("abcd") == 4, "original strlen returned");
    size_t (*volatile own)(const char*) = &strlen;
    Check(own("abcde") == 5, "other modules unaffected");
    Check(!hook::HookImport("libevrt.so", "strlen", reinterpret_cast<void*>(&MyStrlen), &orig).ok, "double hook refused");
    void* first = nullptr;
    r = hook::ChainImport("libevrt.so", "strlen", reinterpret_cast<void*>(&MyStrlen2), &first);
    Check(r.ok && first == reinterpret_cast<void*>(&MyStrlen) && evrt_len("abc") == 4343, "hook on a hook " + r.reason);
    r = hook::UnhookImport("libevrt.so", "strlen");
    Check(r.ok && evrt_len("abc") == 3, "import restored " + r.reason);
    r = hook::HookImport("libevrt.so", "no_such_symbol_evr", reinterpret_cast<void*>(&MyStrlen), &orig);
    Check(!r.ok, "absent symbol refused");
    std::printf("absent symbol: %s\n", r.reason.c_str());

    log::Log("module_test log line %d", 1);
    std::printf("module_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
