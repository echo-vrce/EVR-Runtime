// Test library for module_test: imports strlen (JUMP_SLOT through the PLT, and GLOB_DAT for its address).
// Built with -fno-builtin so the call is a real import, and with -z relro -z now so the GOT is read-only.
// The NDK builds with _FORTIFY_SOURCE=2, under which bionic turns strlen(s) into __strlen_chk(s, -1) (measured on the
// first headset run: the PLT slot was __strlen_chk). Undefined here so the call really imports strlen.
#undef _FORTIFY_SOURCE
#include <cstddef>
#include <cstring>

extern "C" size_t evrt_len(const char* s) { return strlen(s); }
extern "C" void* evrt_strlen_addr() { return reinterpret_cast<void*>(&strlen); }
