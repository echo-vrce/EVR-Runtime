// Loaded-module tools for the Quest runtime: find a module, scan its executable segments for a masked byte pattern,
// and identify it (md5 of the file, GNU build id). Later lanes pin game functions through these, so a scan never
// picks one of several matches: ScanUnique fails and says how many there were.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace evr::quest::module {

struct Segment {
    uint64_t start = 0;  // absolute address
    uint64_t size = 0;
};

struct Module {
    std::string path;              // as the dynamic linker reports it (may be "base.apk!/lib/arm64-v8a/x.so")
    uint64_t base = 0;             // load bias + lowest PT_LOAD vaddr (where the ELF header is mapped)
    uint64_t bias = 0;             // dlpi_addr
    uint64_t size = 0;             // span of all PT_LOAD segments
    std::vector<Segment> exec;     // PT_LOAD segments with PF_X
    std::vector<Segment> notes;    // PT_NOTE segments
};

// `name` matches the path's last component ("libr15.so") or, if it contains '/', a suffix of the path.
bool Find(const char* name, Module* out);

// "F4 4F BE A9 ?? ?? 00 91": hex bytes, "??" (or "?") matches any byte.
struct Pattern {
    std::vector<uint8_t> bytes;
    std::vector<uint8_t> mask;  // 0xFF = must match, 0x00 = any
};
bool ParsePattern(const char* text, Pattern* out, std::string* why);

// Every match in the executable segments, up to `limit` (the result has limit+1 entries if there were more).
std::vector<uint64_t> Scan(const Module& m, const Pattern& p, size_t limit = 16);
// Exactly one match, or false with *why = "no match" / "N matches (pattern is not unique)".
bool ScanUnique(const Module& m, const Pattern& p, uint64_t* out, std::string* why);

struct Identity {
    std::string md5;       // 32 lowercase hex of the module's ELF file bytes
    std::string build_id;  // lowercase hex of NT_GNU_BUILD_ID, empty when the module has none
    uint64_t file_size = 0;
};
// For a module mapped straight out of an APK ("x.apk!/lib/..."), the md5 covers the ELF's bytes inside the APK
// (stored entries only), located through /proc/self/maps.
bool Identify(const Module& m, Identity* out, std::string* why);

// md5 (RFC 1321) of a byte range, and of a range of a file.
std::string Md5Hex(const void* data, size_t n);
bool Md5File(const std::string& path, uint64_t offset, uint64_t length, std::string* hex, std::string* why);

}  // namespace evr::quest::module
