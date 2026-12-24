// The resources feature's install in the game: resolve the pins (resources_pins.h) from libr15 the way game.cpp
// does (dlsym by name must equal bias + vaddr), fill a Target and hand it to the mechanism (resources_core.cpp).
#include "features/resources/resources_quest.h"

#include <dlfcn.h>
#include <dirent.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <vector>

#include <string>

#include "features/resources/resources_pins.h"
#include "log/log.h"
#include "game/libr15_builds.h"
#include "game/switches.h"

namespace evr::quest::resources {
namespace {

using ull = unsigned long long;

bool FileExists(const std::string& p) { return access(p.c_str(), F_OK) == 0; }

// ---- lane B7: local replacement files, the same-bytes test, the watch list ----
// The Quest texture file types (C2 FORMATS.md, friends_package.h kAndroid): descriptor = buffer 0, payload = buffer 1.
constexpr uint64_t kQuestDescriptorType = 0xe2efe7289d5985b8ULL;
constexpr uint64_t kQuestPayloadType = 0x489bb35d53ca50e9ULL;
constexpr uint64_t kCommonWhite = 0x4ae6b4f073d88ae9ULL;  // common_white (echo-symbols; attached at boot, lane B6)
constexpr uint64_t kLobbyPoster = 0x85c8a8ec5d6c774aULL;  // evr_lobby_poster (C2 README)
constexpr size_t kLocalFileMax = 16u << 20;

struct Blob {
    std::vector<uint8_t> bytes;
};
bool ServeBlob(const void*, uint64_t, const void** out, uint64_t* outSize, void* user) {
    const Blob* b = static_cast<const Blob*>(user);
    *out = b->bytes.data();
    *outSize = b->bytes.size();
    return true;
}
// The same bytes as the stock buffer, from a copy (so the handler really serves them).
bool SameBytes(const void* in, uint64_t n, const void** out, uint64_t* outSize, void*) {
    thread_local std::vector<uint8_t> copy;
    copy.assign(static_cast<const uint8_t*>(in), static_cast<const uint8_t*>(in) + n);
    *out = copy.data();
    *outSize = n;
    return true;
}

bool ParseHex16(const char* s, uint64_t* v) {
    uint64_t x = 0;
    for (int i = 0; i < 16; ++i) {
        const char c = s[i];
        const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (d < 0) return false;
        x = x << 4 | static_cast<uint64_t>(d);
    }
    *v = x;
    return true;
}

// Files `res-<type 16 hex>-<name 16 hex>.bin` in the EVR folder, type = the Quest descriptor or payload type. Each is
// registered as a Quest-keyed transform (name + buffer index). Returns the names registered (for the watch list).
std::vector<uint64_t> LoadLocalFiles(const std::string& root) {
    std::vector<uint64_t> names;
    DIR* d = opendir(root.c_str());
    if (!d) return names;
    while (dirent* e = readdir(d)) {
        const char* f = e->d_name;
        uint64_t type = 0, name = 0;
        if (std::strlen(f) != 4 + 16 + 1 + 16 + 4 || std::strncmp(f, "res-", 4) != 0 || f[20] != '-' ||
            std::strcmp(f + 37, ".bin") != 0 || !ParseHex16(f + 4, &type) || !ParseHex16(f + 21, &name))
            continue;
        const int index = type == kQuestDescriptorType ? 0 : type == kQuestPayloadType ? 1 : -1;
        if (index < 0) {
            log::Log("res local file %s: type is neither the Quest descriptor nor payload type; not used", f);
            continue;
        }
        FILE* fp = std::fopen((root + "/" + f).c_str(), "rb");
        if (!fp) continue;
        auto* b = new Blob();  // lives for the process (the handler may serve it on any later load)
        uint8_t buf[65536];
        size_t k;
        while ((k = std::fread(buf, 1, sizeof buf, fp)) > 0 && b->bytes.size() <= kLocalFileMax)
            b->bytes.insert(b->bytes.end(), buf, buf + k);
        std::fclose(fp);
        if (b->bytes.empty() || b->bytes.size() > kLocalFileMax) {
            log::Log("res local file %s: empty or over %zu bytes; not used", f, kLocalFileMax);
            delete b;
            continue;
        }
        RegisterQuestTransform(type, name, static_cast<uint32_t>(index), ServeBlob, b, "local-file");
        log::Log("res local file registered: type=0x%016llx name=0x%016llx idx=%d size=%zu", static_cast<ull>(type),
                 static_cast<ull>(name), index, b->bytes.size());
        names.push_back(name);
    }
    closedir(d);
    return names;
}

void* Resolve(void* h, uint64_t bias, const Pin& p) {
    dlerror();
    void* a = dlsym(h, p.mangled);
    if (!a) {
        const char* e = dlerror();
        log::Log("res: symbol %s NOT FOUND (%s)", p.label, e ? e : "?");
        return nullptr;
    }
    if (reinterpret_cast<uint64_t>(a) != bias + p.vaddr) {
        log::Log("res: symbol %s at 0x%llx but the table says +0x%llx: pin not used", p.label,
                 static_cast<ull>(reinterpret_cast<uint64_t>(a)), static_cast<ull>(p.vaddr));
        return nullptr;
    }
    return a;
}

}  // namespace

std::vector<uint64_t> ConfigureServeLevel(const std::string& root) {
    std::vector<uint64_t> watch = {kCommonWhite, kLobbyPoster};
    if (FileExists(root + "/evr-test-res-same")) {
        RegisterQuestTransform(kQuestDescriptorType, kCommonWhite, 0, SameBytes, nullptr, "test-same");
        RegisterQuestTransform(kQuestPayloadType, kCommonWhite, 1, SameBytes, nullptr, "test-same");
        log::Log("res test: common_white served with its own bytes (evr-test-res-same)");
    }
    if (FileExists(root + "/evr-test-res-alloc")) {
        SetForceAllocator(true);
        log::Log("res test: every replacement through the allocator path (evr-test-res-alloc)");
    }
    for (uint64_t n : LoadLocalFiles(root))
        if (n != kCommonWhite && n != kLobbyPoster) watch.push_back(n);
    return watch;
}

int Install(void* libr15, uint64_t bias, const std::string& root, const std::string& libr15_md5) {
    if (FileExists(root + "/evr-off-resources")) {
        log::Log("res: off by file (evr-off-resources)");
        return -1;
    }
    // Serve (level 2) by default since 2026-12-21 (game/switches.h); evr-observe-resources asks for level 1 instead
    // of the default; evr-on-resources is still accepted and wins over it.
    const evr::quest::switches::Decision sw = evr::quest::switches::Decide(root, "resources");
    Level level = Level::kCheck;
    if (sw.why == evr::quest::switches::Why::kOnFile) level = Level::kServe;
    else if (FileExists(root + "/evr-observe-resources")) level = Level::kObserve;
    else if (sw.stageB) level = Level::kServe;

    void* cb = libr15 ? Resolve(libr15, bias, kCallback) : nullptr;
    void* mc = libr15 ? Resolve(libr15, bias, kMemoryContext) : nullptr;
    if (!cb || !mc) {
        log::Log("res install refused: a pin did not resolve; nothing written");
        return -1;
    }
    Target t;
    t.libr15_bias = bias;
    t.libr15_md5 = libr15_md5;
    const evr::quest::game::Libr15Build* const known = evr::quest::game::FindLibr15(libr15_md5);
    t.want_md5 = known ? known->md5 : nullptr;  // null: refused
    t.stub = reinterpret_cast<const uint32_t*>(bias + kStubVaddr);
    for (int i = 0; i < 4; ++i) t.stub_want[i] = kStubWords[i];
    t.callback = static_cast<const uint32_t*>(cb);
    t.callback_want = kCallback.first;
    t.slot = reinterpret_cast<uint64_t*>(bias + kSlotVaddr);
    t.memory_context = static_cast<void* const*>(mc);
    t.patch_path = kPatchPath;
    t.patch_soname = kPatchSoname;
    t.patch_symbol = kPatchSymbol;
    // The reason follows game/switches.h's Decide (an off or look file is named, never called "default").
    const std::string levelWhy = level == Level::kObserve ? std::string("evr-observe-resources")
                                                     : evr::quest::switches::StageText("resources", sw);
    log::Log("res: level %d requested (%s)", static_cast<int>(level), levelWhy.c_str());
    // One mechanism on the callback (lane B7): the slot chain. Its switch keeps the inline hooks' name.
    if (level != Level::kCheck && FileExists(root + "/evr-nohook-AsyncResourceIOCallback")) {
        log::Log("res: evr-nohook-AsyncResourceIOCallback present: the slot is not chained (checks only)");
        level = Level::kCheck;
    }
    std::vector<uint64_t> watch = level == Level::kServe ? ConfigureServeLevel(root)
                                                         : std::vector<uint64_t>{kCommonWhite, kLobbyPoster};
    SetWatch(watch.data(), static_cast<int>(watch.size()));
    std::string why;
    if (!Install(t, level, &why)) return -1;
    return static_cast<int>(level);
}

}  // namespace evr::quest::resources
