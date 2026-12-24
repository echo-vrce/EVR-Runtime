#include "hook/import_hook.h"

#include <elf.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>

namespace evr::quest::hook {
namespace {

struct Slot {
    uint64_t addr;
    uint64_t old;
};

std::mutex g_mu;
std::map<std::string, std::vector<Slot>> g_saved;  // key: module '\n' symbol

struct Ctx {
    const char* name;
    bool found = false;
    uint64_t bias = 0, lo = 0, hi = 0;
    const ElfW(Phdr)* phdr = nullptr;
    int phnum = 0;
};

bool NameMatches(const char* path, const char* name) {
    if (!path || !*path) return false;
    const size_t lp = std::strlen(path), ln = std::strlen(name);
    if (std::strchr(name, '/')) return lp >= ln && std::strcmp(path + lp - ln, name) == 0;
    const char* last = std::strrchr(path, '/');
    return std::strcmp(last ? last + 1 : path, name) == 0;
}

int Cb(dl_phdr_info* info, size_t, void* v) {
    auto* c = static_cast<Ctx*>(v);
    if (!NameMatches(info->dlpi_name, c->name)) return 0;
    c->bias = info->dlpi_addr;
    c->phdr = info->dlpi_phdr;
    c->phnum = info->dlpi_phnum;
    c->lo = UINT64_MAX;
    for (int i = 0; i < info->dlpi_phnum; ++i)
        if (info->dlpi_phdr[i].p_type == PT_LOAD) {
            c->lo = std::min<uint64_t>(c->lo, info->dlpi_phdr[i].p_vaddr);
            c->hi = std::max<uint64_t>(c->hi, info->dlpi_phdr[i].p_vaddr + info->dlpi_phdr[i].p_memsz);
        }
    c->found = true;
    return 1;
}

int ProtOf(uint64_t a) {
    int prot = PROT_READ;
    if (FILE* f = std::fopen("/proc/self/maps", "r")) {
        char line[640];
        while (std::fgets(line, sizeof line, f)) {
            unsigned long long s = 0, e = 0;
            char p[8] = {0};
            if (std::sscanf(line, "%llx-%llx %7s", &s, &e, p) == 3 && a >= s && a < e) {
                prot = (p[0] == 'r' ? PROT_READ : 0) | (p[1] == 'w' ? PROT_WRITE : 0) | (p[2] == 'x' ? PROT_EXEC : 0);
                break;
            }
        }
        std::fclose(f);
    }
    return prot;
}

bool StoreSlot(uint64_t slot, uint64_t value) {
    const uint64_t ps = static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
    const uint64_t page = slot & ~(ps - 1);
    const int prot = ProtOf(slot);
    if (!(prot & PROT_WRITE) && mprotect(reinterpret_cast<void*>(page), ps, prot | PROT_WRITE) != 0) return false;
    __atomic_store_n(reinterpret_cast<uint64_t*>(slot), value, __ATOMIC_RELEASE);
    if (!(prot & PROT_WRITE)) mprotect(reinterpret_cast<void*>(page), ps, prot);
    return true;
}

// Every GOT slot of `module` that a JUMP_SLOT, GLOB_DAT or ABS64 relocation against `symbol` fills.
bool FindSlots(const char* module, const char* symbol, std::vector<uint64_t>* slots, std::string* why) {
    Ctx c;
    c.name = module;
    dl_iterate_phdr(Cb, &c);
    if (!c.found) {
        *why = std::string("module not loaded: ") + module;
        return false;
    }
    const ElfW(Dyn)* dyn = nullptr;
    for (int i = 0; i < c.phnum; ++i)
        if (c.phdr[i].p_type == PT_DYNAMIC) dyn = reinterpret_cast<const ElfW(Dyn)*>(c.bias + c.phdr[i].p_vaddr);
    if (!dyn) {
        *why = "module has no dynamic section";
        return false;
    }
    // glibc rewrites some d_ptr values to absolute addresses in place; bionic leaves them relative to the bias.
    auto abs = [&](uint64_t v) { return (v >= c.bias + c.lo && v < c.bias + c.hi) ? v : v + c.bias; };
    uint64_t symtab = 0, strtab = 0, jmprel = 0, pltrelsz = 0, rela = 0, relasz = 0;
    for (const ElfW(Dyn)* d = dyn; d->d_tag != DT_NULL; ++d) {
        switch (d->d_tag) {
            case DT_SYMTAB: symtab = abs(d->d_un.d_ptr); break;
            case DT_STRTAB: strtab = abs(d->d_un.d_ptr); break;
            case DT_JMPREL: jmprel = abs(d->d_un.d_ptr); break;
            case DT_PLTRELSZ: pltrelsz = d->d_un.d_val; break;
            case DT_RELA: rela = abs(d->d_un.d_ptr); break;
            case DT_RELASZ: relasz = d->d_un.d_val; break;
            default: break;
        }
    }
    if (!symtab || !strtab) {
        *why = "module has no DT_SYMTAB/DT_STRTAB";
        return false;
    }
    const auto* syms = reinterpret_cast<const ElfW(Sym)*>(symtab);
    const char* strs = reinterpret_cast<const char*>(strtab);
    auto walk = [&](uint64_t table, uint64_t bytes) {
        const auto* r = reinterpret_cast<const ElfW(Rela)*>(table);
        for (uint64_t k = 0; table && k < bytes / sizeof(ElfW(Rela)); ++k) {
            const uint32_t type = ELF64_R_TYPE(r[k].r_info), si = ELF64_R_SYM(r[k].r_info);
            if (type != R_AARCH64_JUMP_SLOT && type != R_AARCH64_GLOB_DAT && type != R_AARCH64_ABS64) continue;
            if (si && std::strcmp(strs + syms[si].st_name, symbol) == 0) slots->push_back(c.bias + r[k].r_offset);
        }
    };
    walk(jmprel, pltrelsz);
    walk(rela, relasz);
    if (slots->empty()) {
        *why = std::string("no GOT slot for ") + symbol + " in " + module;
        return false;
    }
    return true;
}

}  // namespace

static Result Replace(const char* module, const char* symbol, void* replacement, void** original, bool chain) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!module || !symbol || !replacement || !original) return Result{false, "null argument"};
    const std::string key = std::string(module) + "\n" + symbol;
    if (!chain && g_saved.count(key)) return Result{false, "import is already hooked"};
    std::vector<uint64_t> slots;
    std::string why;
    if (!FindSlots(module, symbol, &slots, &why)) return Result{false, why};
    std::vector<Slot> saved;
    for (uint64_t s : slots) saved.push_back({s, __atomic_load_n(reinterpret_cast<uint64_t*>(s), __ATOMIC_ACQUIRE)});
    for (const Slot& s : saved) {
        if (!StoreSlot(s.addr, reinterpret_cast<uint64_t>(replacement))) {
            for (const Slot& u : saved) StoreSlot(u.addr, u.old);
            return Result{false, "cannot make the GOT page writable"};
        }
    }
    *original = reinterpret_cast<void*>(saved[0].old);
    g_saved.emplace(key, saved);  // the first hook's stay
    return Result{true, ""};
}

Result HookImport(const char* module, const char* symbol, void* replacement, void** original) {
    return Replace(module, symbol, replacement, original, false);
}
Result ChainImport(const char* module, const char* symbol, void* replacement, void** original) {
    return Replace(module, symbol, replacement, original, true);
}

Result UnhookImport(const char* module, const char* symbol) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_saved.find(std::string(module) + "\n" + symbol);
    if (it == g_saved.end()) return Result{false, "import is not hooked"};
    for (const Slot& s : it->second)
        if (!StoreSlot(s.addr, s.old)) return Result{false, "cannot make the GOT page writable"};
    g_saved.erase(it);
    return Result{true, ""};
}

}  // namespace evr::quest::hook
