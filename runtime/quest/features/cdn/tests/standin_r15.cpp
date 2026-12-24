// A library named libr15.so with the few functions the CDN feature works on, called the way the game calls them:
// through its own import slots. A second build of the same file is named libvrapi.so.
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

#define SET_TEXT "_ZN10NRadEngine11CCanvasUICS7SetTextENS_18SCompactPoolHandleENS_9CSymbol64EPKc"

extern "C" {
int in_open(const char* path) { return open(path, O_RDONLY); }
int in_open_write(const char* path) { return open(path, O_WRONLY | O_CREAT, 0600); }
long in_stat(const char* path) {
    struct stat s {};
    return stat(path, &s) == 0 ? static_cast<long>(s.st_size) : -1;
}
int in_access(const char* path) { return access(path, F_OK); }
int in_fopen(const char* path) {
    FILE* f = fopen(path, "rb");
    if (f == nullptr) return 0;
    fclose(f);
    return 1;
}

char g_text[256];
int g_texts, g_sends;
std::uint64_t g_sent[8];
__attribute__((noinline)) void SetText(std::uint64_t, std::uint64_t, std::uint64_t, const char* t) __asm__(SET_TEXT);
void SetText(std::uint64_t, std::uint64_t, std::uint64_t, const char* t) {
    ++g_texts;
    std::snprintf(g_text, sizeof g_text, "%s", t);
}
void in_text(std::uint64_t cs, std::uint64_t h, std::uint64_t item, const char* t) { SetText(cs, h, item, t); }
__attribute__((noinline)) std::uint64_t in_status(std::uint64_t, std::uint8_t* out) {
    std::memset(out, 0, 8);
    out[2] = 1;
    return 77;
}
int g_finds;
__attribute__((noinline)) void in_find(std::uint64_t, std::uint64_t) { ++g_finds; }
void in_send(std::uint64_t, const std::uint64_t* ev, std::uint32_t) { g_sent[g_sends++ & 7] = ev[0]; }
}
