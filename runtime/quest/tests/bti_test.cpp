// BTI/PAC test with real enforcement: guards the page of bti_funcs.S with PROT_BTI, proves the guard is live (an
// indirect call to a function without a landing pad dies with SIGILL in a child process), then hooks a function that
// starts with BTI c and one that starts with PACIASP, calls them indirectly before/during/after, and repeats the
// control after Remove (the guard must survive the engine's mprotect calls). Build with -mbranch-protection=standard.
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "hook/hook.h"

extern "C" {
int64_t evr_bti_call(void* fn, int64_t x);
void g_bti(), g_pac(), g_nopad();
extern char evr_bti_page[];
}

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

void* g_orig_bti = nullptr;
void* g_orig_pac = nullptr;
int64_t DetBti(int64_t x) { return evr_bti_call(g_orig_bti, x) + 1000; }
int64_t DetPac(int64_t x) { return evr_bti_call(g_orig_pac, x) + 1000; }

// 0 = returned normally, else the signal that killed the child.
int ChildCall(void (*fn)()) {
    const pid_t p = fork();
    if (p == 0) {
        evr_bti_call(reinterpret_cast<void*>(fn), 1);
        _exit(0);
    }
    int st = 0;
    waitpid(p, &st, 0);
    return WIFSIGNALED(st) ? WTERMSIG(st) : 0;
}

bool SmapsBt(uint64_t a) {
    FILE* f = std::fopen("/proc/self/smaps", "r");
    char line[640];
    bool in = false, bt = false;
    while (f && std::fgets(line, sizeof line, f)) {
        unsigned long long s, e;
        char c;
        if (std::sscanf(line, "%llx-%llx %c", &s, &e, &c) == 3 && std::strchr(line, '-') < std::strchr(line, ' ')) {
            in = a >= s && a < e;
        } else if (in && !std::strncmp(line, "VmFlags:", 8)) {
            bt = std::strstr(line, " bt") != nullptr;
            break;
        }
    }
    if (f) std::fclose(f);
    return bt;
}

}  // namespace

int main() {
    const uint64_t page = reinterpret_cast<uint64_t>(evr_bti_page);
    const int pr = mprotect(evr_bti_page, 1 << 16, PROT_READ | PROT_EXEC | 0x10 /*PROT_BTI*/);
    const bool bt = SmapsBt(page);
    std::printf("mprotect PROT_BTI rc=%d, smaps bt=%d\n", pr, bt ? 1 : 0);
    if (pr != 0) {  // the kernel refuses PROT_BTI when the CPU has no BTI: nothing to enforce, nothing measured
        std::printf("bti_test: SKIP (PROT_BTI refused: this CPU/kernel has no BTI)\n");
        return 0;
    }
    Check(pr == 0 && bt, "page is BTI-guarded");
    const int sig0 = ChildCall(g_nopad);
    std::printf("control: indirect call to a function without a landing pad -> signal %d (SIGILL=%d)\n", sig0, SIGILL);
    Check(sig0 == SIGILL, "guard enforced (control)");
    Check(evr_bti_call(reinterpret_cast<void*>(g_bti), 5) == 10 && evr_bti_call(reinterpret_cast<void*>(g_pac), 5) == 12,
          "before");

    for (int far = 0; far < 2; ++far) {
        hook::Options o;
        o.allow_near = !far;
        hook::SetOptions(o);
        const std::string tag = far ? "far " : "near ";
        hook::Result r1 = hook::Install(reinterpret_cast<void*>(g_bti), reinterpret_cast<void*>(&DetBti), &g_orig_bti);
        hook::Result r2 = hook::Install(reinterpret_cast<void*>(g_pac), reinterpret_cast<void*>(&DetPac), &g_orig_pac);
        Check(r1.ok && r2.ok, tag + "install " + r1.reason + r2.reason);
        hook::Info i1, i2;
        hook::GetInfo(reinterpret_cast<void*>(g_bti), &i1);
        hook::GetInfo(reinterpret_cast<void*>(g_pac), &i2);
        Check(i1.patch_at == reinterpret_cast<uint64_t>(g_bti) + 4 && i2.patch_at == reinterpret_cast<uint64_t>(g_pac) + 4,
              tag + "patch placed after the landing pad");
        Check(*reinterpret_cast<uint32_t*>(g_pac) == 0xD50324DFu, tag + "PACIASP replaced by BTI jc");
        Check(SmapsBt(page), tag + "guard kept while hooked");
        Check(evr_bti_call(reinterpret_cast<void*>(g_bti), 5) == 1010, tag + "bti hooked, indirect call");
        Check(evr_bti_call(reinterpret_cast<void*>(g_pac), 5) == 1012, tag + "pac hooked, indirect call");
        Check(evr_bti_call(g_orig_bti, 5) == 10 && evr_bti_call(g_orig_pac, 5) == 12, tag + "trampolines alone");
        Check(hook::Remove(reinterpret_cast<void*>(g_bti)).ok && hook::Remove(reinterpret_cast<void*>(g_pac)).ok,
              tag + "remove");
        Check(evr_bti_call(reinterpret_cast<void*>(g_bti), 5) == 10 && evr_bti_call(reinterpret_cast<void*>(g_pac), 5) == 12,
              tag + "after");
    }
    const int sig1 = ChildCall(g_nopad);
    Check(SmapsBt(page) && sig1 == SIGILL, "guard still enforced after the engine's writes");
    std::printf("control after hooks: signal %d, smaps bt=%d\n", sig1, SmapsBt(page) ? 1 : 0);
    std::printf("bti_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
