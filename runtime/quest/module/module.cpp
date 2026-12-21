#include "module/module.h"

#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace evr::quest::module {
namespace {

// MD5, RFC 1321 section 3. K[i] = floor(|sin(i + 1)| * 2^32), computed once (exact in double precision).
class Md5 {
public:
    Md5() {
        for (int i = 0; i < 64; ++i) k_[i] = static_cast<uint32_t>(std::floor(std::fabs(std::sin(i + 1.0)) * 4294967296.0));
    }
    void Update(const uint8_t* p, size_t n) {
        len_ += n;
        while (n) {
            const size_t take = std::min(n, sizeof buf_ - fill_);
            std::memcpy(buf_ + fill_, p, take);
            fill_ += take, p += take, n -= take;
            if (fill_ == 64) Block(buf_), fill_ = 0;
        }
    }
    std::string Final() {
        const uint64_t bits = len_ * 8;
        const uint8_t one = 0x80, zero = 0;
        Update(&one, 1);
        while (fill_ != 56) Update(&zero, 1);
        uint8_t l[8];
        for (int i = 0; i < 8; ++i) l[i] = static_cast<uint8_t>(bits >> (8 * i));
        Update(l, 8);
        static const char* hx = "0123456789abcdef";
        std::string s;
        for (uint32_t v : h_)
            for (int i = 0; i < 4; ++i) {
                const uint8_t b = static_cast<uint8_t>(v >> (8 * i));
                s += hx[b >> 4];
                s += hx[b & 15];
            }
        return s;
    }

private:
    static uint32_t Rotl(uint32_t x, int c) { return (x << c) | (x >> (32 - c)); }
    void Block(const uint8_t* p) {
        static const int s[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                  5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                  4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                  6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
        uint32_t m[16];
        for (int i = 0; i < 16; ++i)
            m[i] = p[4 * i] | (p[4 * i + 1] << 8) | (p[4 * i + 2] << 16) | (static_cast<uint32_t>(p[4 * i + 3]) << 24);
        uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3];
        for (int i = 0; i < 64; ++i) {
            uint32_t f;
            int g;
            if (i < 16) f = (b & c) | (~b & d), g = i;
            else if (i < 32) f = (d & b) | (~d & c), g = (5 * i + 1) % 16;
            else if (i < 48) f = b ^ c ^ d, g = (3 * i + 5) % 16;
            else f = c ^ (b | ~d), g = (7 * i) % 16;
            f += a + k_[i] + m[g];
            a = d, d = c, c = b;
            b += Rotl(f, s[i]);
        }
        h_[0] += a, h_[1] += b, h_[2] += c, h_[3] += d;
    }
    uint32_t k_[64];
    uint32_t h_[4] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};
    uint8_t buf_[64];
    size_t fill_ = 0;
    uint64_t len_ = 0;
};

struct FindCtx {
    const char* name;
    Module* out;
    bool found;
};

bool NameMatches(const char* path, const char* name) {
    if (!path || !*path) return false;
    const size_t lp = std::strlen(path), ln = std::strlen(name);
    if (std::strchr(name, '/')) return lp >= ln && std::strcmp(path + lp - ln, name) == 0;
    const char* last = std::strrchr(path, '/');
    return std::strcmp(last ? last + 1 : path, name) == 0;
}

int FindCb(dl_phdr_info* info, size_t, void* vctx) {
    auto* ctx = static_cast<FindCtx*>(vctx);
    if (!NameMatches(info->dlpi_name, ctx->name)) return 0;
    Module m;
    m.path = info->dlpi_name;
    m.bias = info->dlpi_addr;
    uint64_t lo = UINT64_MAX, hi = 0;
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr)& ph = info->dlpi_phdr[i];
        if (ph.p_type == PT_LOAD) {
            lo = std::min<uint64_t>(lo, ph.p_vaddr);
            hi = std::max<uint64_t>(hi, ph.p_vaddr + ph.p_memsz);
            if (ph.p_flags & PF_X) m.exec.push_back({info->dlpi_addr + ph.p_vaddr, ph.p_memsz});
        } else if (ph.p_type == PT_NOTE) {
            m.notes.push_back({info->dlpi_addr + ph.p_vaddr, ph.p_memsz});
        }
    }
    if (lo == UINT64_MAX) return 0;
    m.base = info->dlpi_addr + lo;
    m.size = hi - lo;
    *ctx->out = m;
    ctx->found = true;
    return 1;
}

void Fail(std::string* why, const std::string& s) {
    if (why) *why = s;
}

}  // namespace

bool Find(const char* name, Module* out) {
    FindCtx ctx{name, out, false};
    dl_iterate_phdr(FindCb, &ctx);
    return ctx.found;
}

bool ParsePattern(const char* text, Pattern* out, std::string* why) {
    out->bytes.clear();
    out->mask.clear();
    for (const char* p = text; *p;) {
        if (*p == ' ') {
            ++p;
            continue;
        }
        if (*p == '?') {
            out->bytes.push_back(0);
            out->mask.push_back(0);
            p += (p[1] == '?') ? 2 : 1;
            continue;
        }
        unsigned v = 0;
        int nd = 0;
        while (nd < 2 && std::isxdigit(static_cast<unsigned char>(*p))) {
            v = v * 16 + (std::isdigit(static_cast<unsigned char>(*p)) ? *p - '0' : (std::tolower(*p) - 'a' + 10));
            ++p, ++nd;
        }
        if (nd != 2) {
            Fail(why, std::string("bad pattern token at \"") + p + "\"");
            return false;
        }
        out->bytes.push_back(static_cast<uint8_t>(v));
        out->mask.push_back(0xFF);
    }
    if (out->bytes.empty() || out->mask[0] == 0) {
        Fail(why, "pattern is empty or starts with a wildcard");
        return false;
    }
    return true;
}

std::vector<uint64_t> Scan(const Module& m, const Pattern& p, size_t limit) {
    std::vector<uint64_t> hits;
    const size_t n = p.bytes.size();
    for (const Segment& s : m.exec) {
        const uint8_t* d = reinterpret_cast<const uint8_t*>(s.start);
        if (s.size < n) continue;
        for (uint64_t i = 0; i + n <= s.size; ++i) {
            if (d[i] != p.bytes[0]) continue;
            size_t k = 1;
            while (k < n && (d[i + k] & p.mask[k]) == p.bytes[k]) ++k;
            if (k == n) {
                hits.push_back(s.start + i);
                if (hits.size() > limit) return hits;
            }
        }
    }
    return hits;
}

bool ScanUnique(const Module& m, const Pattern& p, uint64_t* out, std::string* why) {
    const std::vector<uint64_t> hits = Scan(m, p, 16);
    if (hits.size() == 1) {
        *out = hits[0];
        return true;
    }
    Fail(why, hits.empty() ? "no match"
                           : (hits.size() > 16 ? std::string("more than 16") : std::to_string(hits.size())) +
                                 " matches (pattern is not unique)");
    return false;
}

std::string Md5Hex(const void* data, size_t n) {
    Md5 md;
    md.Update(static_cast<const uint8_t*>(data), n);
    return md.Final();
}

bool Md5File(const std::string& path, uint64_t offset, uint64_t length, std::string* hex, std::string* why) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        Fail(why, "cannot open " + path);
        return false;
    }
    Md5 md;
    uint8_t buf[65536];
    uint64_t done = 0;
    while (done < length) {
        const ssize_t r = pread(fd, buf, static_cast<size_t>(std::min<uint64_t>(sizeof buf, length - done)),
                                static_cast<off_t>(offset + done));
        if (r <= 0) break;
        md.Update(buf, static_cast<size_t>(r));
        done += static_cast<uint64_t>(r);
    }
    close(fd);
    if (done != length) {
        Fail(why, "short read of " + path);
        return false;
    }
    *hex = md.Final();
    return true;
}

bool Identify(const Module& m, Identity* out, std::string* why) {
    out->build_id.clear();
    for (const Segment& s : m.notes) {  // Elf64_Nhdr records, name and desc each padded to 4 bytes
        const uint8_t* p = reinterpret_cast<const uint8_t*>(s.start);
        const uint8_t* end = p + s.size;
        while (p + sizeof(ElfW(Nhdr)) <= end) {
            const auto* nh = reinterpret_cast<const ElfW(Nhdr)*>(p);
            const uint8_t* name = p + sizeof(ElfW(Nhdr));
            const uint8_t* desc = name + ((nh->n_namesz + 3) & ~3u);
            if (desc + nh->n_descsz > end) break;
            if (nh->n_type == NT_GNU_BUILD_ID && nh->n_namesz == 4 && std::memcmp(name, "GNU", 4) == 0) {
                static const char* hx = "0123456789abcdef";
                for (uint32_t i = 0; i < nh->n_descsz; ++i) {
                    out->build_id += hx[desc[i] >> 4];
                    out->build_id += hx[desc[i] & 15];
                }
                break;
            }
            p = desc + ((nh->n_descsz + 3) & ~3u);
        }
        if (!out->build_id.empty()) break;
    }
    const size_t bang = m.path.find("!/");
    if (bang == std::string::npos) {
        struct stat st;
        if (stat(m.path.c_str(), &st) != 0) {
            Fail(why, "cannot stat " + m.path);
            return false;
        }
        out->file_size = static_cast<uint64_t>(st.st_size);
        return Md5File(m.path, 0, out->file_size, &out->md5, why);
    }
    // Mapped from inside an APK: the mapping that starts at the ELF header gives the ELF's offset in the APK; its
    // length is the end of the section headers or of the last segment's file bytes, whichever is later.
    const std::string apk = m.path.substr(0, bang);
    uint64_t offset = UINT64_MAX;
    if (FILE* f = std::fopen("/proc/self/maps", "r")) {
        char line[1024];
        while (std::fgets(line, sizeof line, f)) {
            unsigned long long s = 0, e = 0, off = 0;
            char perms[8];
            int pos = 0;
            if (std::sscanf(line, "%llx-%llx %7s %llx %*s %*s %n", &s, &e, perms, &off, &pos) < 4) continue;
            std::string file = line + pos;
            while (!file.empty() && (file.back() == '\n' || file.back() == ' ')) file.pop_back();
            if (s == (m.base & ~0xFFFull) && file == apk) {
                offset = off + (m.base & 0xFFFull);
                break;
            }
        }
        std::fclose(f);
    }
    if (offset == UINT64_MAX) {
        Fail(why, "no mapping of " + apk + " at the module base");
        return false;
    }
    const auto* eh = reinterpret_cast<const ElfW(Ehdr)*>(m.base);
    uint64_t len = eh->e_shoff + static_cast<uint64_t>(eh->e_shnum) * eh->e_shentsize;
    const auto* ph = reinterpret_cast<const ElfW(Phdr)*>(m.base + eh->e_phoff);
    for (int i = 0; i < eh->e_phnum; ++i) len = std::max<uint64_t>(len, ph[i].p_offset + ph[i].p_filesz);
    out->file_size = len;
    return Md5File(apk, offset, len, &out->md5, why);
}

}  // namespace evr::quest::module
