// Stub Quest runtime (lane B1 proof of life). The loader (crates/evr-loader-quest) dlopens evr-runtime.so and calls
// EvrRuntimeStart; this stub only proves that path: it finds libr15.so in the process with dl_iterate_phdr, hashes the
// file with MD5 and logs one line under the Android log tag EVR:
//   [EVR] runtime <version> started pkg=<package> libr15 base=0x<addr> size=<n> md5=<32 hex>
// The real runtime (runtime/quest/, lane B2) replaces this file. Build: quest/build.sh.
#define _GNU_SOURCE
#include <android/log.h>
#include <link.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define STUB_VERSION "0.10.3-stub"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "EVR", __VA_ARGS__)

// ---- MD5 (RFC 1321) ----
typedef struct { uint32_t s[4]; uint64_t n; uint8_t b[64]; } md5_t;
static const uint32_t K[64] = {
    0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,0x698098d8,0x8b44f7af,
    0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,
    0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,
    0x676f02d9,0x8d2a4c8a,0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,
    0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,0xf4292244,0x432aff97,
    0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,
    0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391};
static const uint8_t R[64] = {7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,
    4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21};
static void md5_block(md5_t *m, const uint8_t *p) {
    uint32_t w[16], a = m->s[0], b = m->s[1], c = m->s[2], d = m->s[3];
    for (int i = 0; i < 16; i++) w[i] = p[i*4] | p[i*4+1] << 8 | p[i*4+2] << 16 | (uint32_t)p[i*4+3] << 24;
    for (int i = 0; i < 64; i++) {
        uint32_t f; int g;
        if (i < 16) { f = (b & c) | (~b & d); g = i; }
        else if (i < 32) { f = (d & b) | (~d & c); g = (5*i + 1) % 16; }
        else if (i < 48) { f = b ^ c ^ d; g = (3*i + 5) % 16; }
        else { f = c ^ (b | ~d); g = (7*i) % 16; }
        uint32_t t = d; d = c; c = b;
        uint32_t x = a + f + K[i] + w[g];
        b = b + (x << R[i] | x >> (32 - R[i])); a = t;
    }
    m->s[0] += a; m->s[1] += b; m->s[2] += c; m->s[3] += d;
}
static void md5_init(md5_t *m) { m->s[0]=0x67452301; m->s[1]=0xefcdab89; m->s[2]=0x98badcfe; m->s[3]=0x10325476; m->n=0; }
static void md5_add(md5_t *m, const uint8_t *p, size_t len) {
    while (len--) { m->b[m->n++ % 64] = *p++; if (m->n % 64 == 0) md5_block(m, m->b); }
}
static void md5_hex(md5_t *m, char out[33]) {
    uint64_t bits = m->n * 8; uint8_t one = 0x80, zero = 0, L[8];
    md5_add(m, &one, 1);
    while (m->n % 64 != 56) md5_add(m, &zero, 1);
    for (int i = 0; i < 8; i++) L[i] = (uint8_t)(bits >> (8*i));
    md5_add(m, L, 8);
    for (int i = 0; i < 16; i++) sprintf(out + 2*i, "%02x", (m->s[i/4] >> (8*(i%4))) & 0xff);
}
static int md5_file(const char *path, char out[33]) {
    FILE *f = fopen(path, "rb"); if (!f) return -1;
    md5_t m; md5_init(&m); uint8_t buf[65536]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) md5_add(&m, buf, n);
    fclose(f); md5_hex(&m, out); return 0;
}

// ---- find libr15.so ----
typedef struct { uintptr_t base; size_t size; char path[512]; int found; } lib_t;
static int on_lib(struct dl_phdr_info *i, size_t sz, void *data) {
    (void)sz; lib_t *l = data;
    const char *n = i->dlpi_name ? i->dlpi_name : "";
    size_t len = strlen(n);
    if (len < 9 || strcmp(n + len - 9, "libr15.so") != 0) return 0;
    uintptr_t lo = UINTPTR_MAX, hi = 0;
    for (int k = 0; k < i->dlpi_phnum; k++) {
        const ElfW(Phdr) *p = &i->dlpi_phdr[k];
        if (p->p_type != PT_LOAD) continue;
        if (p->p_vaddr < lo) lo = p->p_vaddr;
        if (p->p_vaddr + p->p_memsz > hi) hi = p->p_vaddr + p->p_memsz;
    }
    l->base = i->dlpi_addr + (lo == UINTPTR_MAX ? 0 : lo);
    l->size = hi > lo ? hi - lo : 0;
    snprintf(l->path, sizeof l->path, "%s", n);
    l->found = 1;
    return 1;
}
static void package(char *out, size_t cap) {
    out[0] = 0; FILE *f = fopen("/proc/self/cmdline", "rb"); if (!f) return;
    size_t n = fread(out, 1, cap - 1, f); fclose(f); out[n] = 0;
    char *c = strchr(out, ':'); if (c) *c = 0;
}

static char g_ver[64] = STUB_VERSION;
static int report(void) {
    lib_t l = {0};
    dl_iterate_phdr(on_lib, &l);
    if (!l.found) return 0;
    char pkg[256], md5[33] = "unreadable";
    package(pkg, sizeof pkg);
    if (md5_file(l.path, md5) != 0) snprintf(md5, sizeof md5, "unreadable");
    LOGI("[EVR] runtime %s started pkg=%s libr15 base=0x%lx size=%zu md5=%s", g_ver, pkg, (unsigned long)l.base, l.size, md5);
    LOGI("[EVR] runtime libr15 path=%s", l.path);
    return 1;
}
static void *wait_for_libr15(void *arg) {
    (void)arg;
    for (int i = 0; i < 600; i++) { if (report()) return NULL; usleep(100000); }
    LOGI("[EVR] runtime %s: libr15.so not seen in 60 s", g_ver);
    return NULL;
}

// Called by the loader with the installed version (NUL-terminated; "dev" for a loose drop). Returns 0.
__attribute__((visibility("default"))) int EvrRuntimeStart(const char *installed) {
    if (installed && *installed && strcmp(installed, "dev") != 0) snprintf(g_ver, sizeof g_ver, "%s", installed);
    if (report()) return 0;
    LOGI("[EVR] runtime %s: libr15.so not loaded yet, waiting on a thread", g_ver);
    pthread_t t;
    if (pthread_create(&t, NULL, wait_for_libr15, NULL) == 0) pthread_detach(t);
    return 0;
}
