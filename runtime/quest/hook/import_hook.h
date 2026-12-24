// Import hooks: replace what one loaded module calls for one imported symbol by rewriting its GOT slot(s).
// Only that module's calls change; the function itself and every other module are untouched, so no instruction is
// patched and no relocation is needed. Slots are found from the module's dynamic section (dl_iterate_phdr):
// DT_JMPREL/.rela.plt (R_AARCH64_JUMP_SLOT) and DT_RELA/.rela.dyn (R_AARCH64_GLOB_DAT, R_AARCH64_ABS64), matched by
// symbol name through DT_SYMTAB/DT_STRTAB. RELRO pages are made writable for the store and restored.
//
// Limits: a module that resolved the symbol some other way (dlsym, a direct call inside the same module, a symbol
// bound with -Bsymbolic to itself) is not affected; DT_REL (no addend) and packed relocations (DT_ANDROID_RELA /
// DT_RELR) are not read. AArch64 uses RELA; .rela.plt (every JUMP_SLOT) is never packed, but a GLOB_DAT inside an
// Android-packed .rela.dyn is missed (GLOB_DAT = code that takes the function's address).
#pragma once

#include "hook/hook.h"

namespace evr::quest::hook {

// `module` is matched like module::Find (last path component, or a path suffix if it contains '/').
// *original receives the value the first matching slot held (the resolved function).
Result HookImport(const char* module, const char* symbol, void* replacement, void** original);
// As HookImport, also where the import is hooked already: `replacement` then runs first and *original is the hook before it.
// Only for hooks that stay: UnhookImport puts back what stood there before the first of them.
Result ChainImport(const char* module, const char* symbol, void* replacement, void** original);
// Puts back every slot HookImport changed for (module, symbol).
Result UnhookImport(const char* module, const char* symbol);

}  // namespace evr::quest::hook
