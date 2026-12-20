// A stand-in for Ducky's libassetpatch.so (built as libassetpatch.so in its own folder): assetpatch_on_io behaves
// as FOUND-F2 sec. 1 reads it: needs status 4 and a resource; matches the name at res+0x38; replaces IN PLACE only
// (a patch larger than the stock size is skipped); never allocates, never writes +0x18.
#include <cstdint>
#include <cstring>

extern "C" void standin_order_push(char c);  // libstandin_r15.so

static uint64_t g_name = 0;
static const void* g_bytes = nullptr;
static uint64_t g_len = 0;
static int g_calls = 0;

extern "C" __attribute__((visibility("default"))) void assetpatch_set(uint64_t name, const void* bytes, uint64_t len) {
    g_name = name;
    g_bytes = bytes;
    g_len = len;
}
extern "C" __attribute__((visibility("default"))) int assetpatch_calls() { return g_calls; }

extern "C" __attribute__((visibility("default"))) void assetpatch_on_io(uint8_t* req) {
    __atomic_add_fetch(&g_calls, 1, __ATOMIC_RELAXED);
    standin_order_push('D');
    const uint32_t status = __atomic_load_n(reinterpret_cast<uint32_t*>(req), __ATOMIC_ACQUIRE);
    uint8_t* res = *reinterpret_cast<uint8_t**>(req + 8);
    if (status != 4 || res == nullptr || g_bytes == nullptr) return;
    if (*reinterpret_cast<uint64_t*>(res + 0x38) != g_name) return;
    uint64_t& size = *reinterpret_cast<uint64_t*>(req + 0x20);
    if (g_len > size) return;  // "patch too large"
    std::memcpy(*reinterpret_cast<void**>(req + 0x18), g_bytes, g_len);
    size = g_len;
}
