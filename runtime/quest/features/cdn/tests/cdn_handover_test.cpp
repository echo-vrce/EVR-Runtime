// Lane Q2: the CDN client hands its verified files to the resources registry (features/resources). Driven as lane
// R1's tests drive the registry: the registry is installed on a stand-in slot and fed stand-in requests with the
// game's request layout (resources_pins.h kReq*/kRes*), handed to the function the slot holds (resources::Handler).
// The servers, keys and guild ids are lane Q1's stand-ins (cdn_quest_test.cpp, included; run this binary with
// --gtest_filter='Handover*' so Q1's cases are counted once, in their own binary). Cases (a)-(g) are Q2's brief.
#include "cdn_quest_test.cpp"

#include <memory>

#include "evr/resources.h"
#include "features/resources/resources_core.h"
#include "features/resources/resources_quest.h"

// Start() lives in cdn_install.cpp, linked here; its Install needs the observers, which need the hook engine. The
// test calls Start only, so the observers are a stand-in that must never run.
namespace evr::quest::cdn {
void InstallObservers(const std::string&, void*, std::uint64_t) { std::abort(); }
}  // namespace evr::quest::cdn

namespace {

namespace res = evr::quest::resources;

// ---- the registry on a stand-in slot (the checks of resources_core.cpp Install, satisfied by our own words) ----
std::uint32_t g_stub[4] = {0xa9bf7be0u, 0x11111111u, 0x22222222u, 0xf940012au};
std::uint32_t g_callback = 0x17d50572u;
alignas(8) std::uint64_t g_slot = 1;  // 1 = "no previous function", as the stub stores when assetpatch is absent
void* g_ctx = nullptr;

void InstallRegistry() {
    res::ResetForTest();
    g_slot = 1;
    res::Target t;
    t.libr15_md5 = "standin";
    t.want_md5 = "standin";
    t.stub = g_stub;
    for (int i = 0; i < 4; ++i) t.stub_want[i] = g_stub[i];
    t.callback = &g_callback;
    t.callback_want = g_callback;
    t.slot = &g_slot;
    t.memory_context = &g_ctx;
    t.patch_path = "/nonexistent/libassetpatch.so";
    t.patch_soname = "libassetpatch_absent.so";
    t.patch_symbol = "assetpatch_on_io";
    std::string why;
    ASSERT_TRUE(res::Install(t, res::Level::kServe, &why)) << why;
    ASSERT_EQ(g_slot, reinterpret_cast<std::uint64_t>(&res::Handler));
}

// ---- a stand-in of the game's read-finished request (resources_pins.h offsets) ----
struct Load {
    alignas(16) std::uint8_t req[0x40] = {};
    alignas(16) std::uint8_t resource[0x60] = {};
    std::string buf;  // the stock buffer
    std::string data() const {
        return std::string(*reinterpret_cast<char* const*>(req + 0x18), *reinterpret_cast<const std::uint64_t*>(req + 0x20));
    }
};
// One load of (type at res+0x28, name) buffer `index`; the stock buffer is `stockSize` bytes of `fill`. Returns what
// the game would read afterwards.
std::string Request(std::uint64_t type, std::uint64_t name, std::uint32_t index, std::size_t stockSize, char fill = 'z') {
    Load l;
    l.buf.assign(stockSize, fill);
    *reinterpret_cast<std::uint32_t*>(l.req + 0x00) = 4;  // read ok
    *reinterpret_cast<std::uint8_t**>(l.req + 0x08) = l.resource;
    *reinterpret_cast<std::uint32_t*>(l.req + 0x10) = index;
    *reinterpret_cast<char**>(l.req + 0x18) = &l.buf[0];
    *reinterpret_cast<std::uint64_t*>(l.req + 0x20) = stockSize;
    *reinterpret_cast<std::uint64_t*>(l.resource + 0x28) = type;
    *reinterpret_cast<std::uint64_t*>(l.resource + 0x38) = name;
    reinterpret_cast<void (*)(void*)>(g_slot)(l.req);  // what the stub calls
    return l.data();
}
std::string Stock(std::size_t n, char fill = 'z') { return std::string(n, fill); }

class Handover : public Cdn {
protected:
    void SetUp() override {
        Cdn::SetUp();
        InstallRegistry();
        f5 = {"single-d", "poster", "quest", fp::kAndroid.descriptor_type, 0x2222000022220000ULL, Bytes(200, 5)};
    }
    void TearDown() override { res::ResetForTest(); }
    cdn::Settings H(const std::string& base, const std::string& root = "") {
        cdn::Settings s = S(base);
        s.hand_over = true;
        s.root = root;
        return s;
    }
    // Every client of a case lives until the case ends (its registrations point at it).
    cdn::Client* NewClient(cdn::Settings s) {
        clients.push_back(std::make_unique<cdn::Client>(std::move(s)));
        return clients.back().get();
    }
    std::uint64_t D = fp::kAndroid.descriptor_type, P = fp::kAndroid.payload_type;
    File f5;
    std::vector<std::unique_ptr<cdn::Client>> clients;
};

// (a) a good list: a load of a listed (type, name) reads the cached bytes, descriptor and payload both; an unlisted
// name and a spec read stock; the stock-name / new-name counts.
TEST_F(Handover, A_GoodListServedBothBuffers) {
    Server a("127.0.0.1");
    Publish(a, {f1, f2, f3, f4, f5}, 7, "guild-made-up-1");
    cdn::Client* c = NewClient(H(a.url));
    ASSERT_TRUE(c->Refresh());
    EXPECT_EQ(Request(D, f1.name, 0, 300), f1.bytes);    // descriptor (248 B into a 300 B stock buffer)
    EXPECT_EQ(Request(P, f1.name, 1, 80000), f2.bytes);  // payload (70000 B into 80000)
    EXPECT_EQ(Request(D, f5.name, 0, 256), f5.bytes);    // the single descriptor: a stock-name override
    EXPECT_EQ(Request(D, 0x7777ULL, 0, 64), Stock(64));  // not listed: stock
    EXPECT_EQ(Request(f4.type, f4.name, 0, 64), Stock(64));  // a cosmetic spec is not a game resource
    const cdn::HandOver h = c->LastHandOver();
    EXPECT_EQ(h.registered, 3u);
    EXPECT_EQ(h.served, 3u);
    EXPECT_EQ(h.new_names, 2u);    // f1/f2: a descriptor AND payload under one name (cdn_catalog.h TextureNames)
    EXPECT_EQ(h.stock_names, 1u);  // f5
    EXPECT_EQ(res::GetStats().served, 3u);
    std::printf("MEASURE Qa: registered=%zu served=%zu stock_names=%zu new_names=%zu registry_served=%llu\n",
                h.registered, h.served, h.stock_names, h.new_names,
                static_cast<unsigned long long>(res::GetStats().served));
}

// (b) a file that failed its hash (same size, one byte changed) is never served: its loads read stock.
TEST_F(Handover, B_FailedHashNeverServed) {
    Server a("127.0.0.1");
    Publish(a, {f1, f2}, 7, "guild-made-up-1");
    Resp bad;
    bad.body = f2.bytes;
    bad.body[4321] ^= 0x33;
    a.Set(kFiles + f2.sha(), bad);
    cdn::Client* c = NewClient(H(a.url));
    ASSERT_TRUE(c->Refresh());
    EXPECT_TRUE(a.Saw(kFiles + f2.sha()));
    EXPECT_EQ(Request(P, f2.name, 1, 80000), Stock(80000));
    EXPECT_EQ(Request(D, f1.name, 0, 300), f1.bytes);
    EXPECT_EQ(c->LastHandOver().served, 1u);
}

// (c) a newer list that changes an entry: the next load reads the new bytes; the old buffer is released.
TEST_F(Handover, C_NewerListChangesEntry) {
    Server a("127.0.0.1");
    Publish(a, {f1, f2}, 7, "guild-made-up-1");
    cdn::Client* c = NewClient(H(a.url));
    ASSERT_TRUE(c->Refresh());
    EXPECT_EQ(Request(D, f1.name, 0, 300), f1.bytes);
    std::weak_ptr<const std::string> old = c->Lookup(D, f1.name);
    ASSERT_FALSE(old.expired());
    File f1b = f1;
    f1b.bytes = Bytes(260, 11);
    Publish(a, {f1b, f2}, 8, "guild-made-up-1");
    ASSERT_TRUE(c->Refresh());
    EXPECT_EQ(Request(D, f1.name, 0, 300), f1b.bytes);
    EXPECT_TRUE(old.expired());  // nothing holds the serial-7 descriptor any more
    EXPECT_EQ(c->LastHandOver().registered, 2u);  // the same two transforms: no second registration per key
    EXPECT_EQ(c->LastHandOver().released, 2u);
    std::printf("MEASURE Qc: new bytes served=%d old buffer released=%d\n",
                Request(D, f1.name, 0, 300) == f1b.bytes ? 1 : 0, old.expired() ? 1 : 0);
}

// (d) a newer list that drops an entry: the stock bytes pass through again; the kept entry is still served.
TEST_F(Handover, D_NewerListDropsEntry) {
    Server a("127.0.0.1");
    Publish(a, {f1, f2}, 7, "guild-made-up-1");
    cdn::Client* c = NewClient(H(a.url));
    ASSERT_TRUE(c->Refresh());
    EXPECT_EQ(Request(P, f2.name, 1, 80000), f2.bytes);
    std::weak_ptr<const std::string> old = c->Lookup(P, f2.name);
    Publish(a, {f1}, 8, "guild-made-up-1");
    ASSERT_TRUE(c->Refresh());
    EXPECT_EQ(Request(P, f2.name, 1, 80000), Stock(80000));
    EXPECT_EQ(Request(D, f1.name, 0, 300), f1.bytes);
    EXPECT_TRUE(old.expired());
}

// (e) each of the three switches missing: Start registers nothing and sends no request; ReadAllSwitches names it.
TEST_F(Handover, E_EachSwitchMissing) {
    Server a("127.0.0.1");
    Publish(a, {f1, f2}, 7, "guild-made-up-1");
    const std::string root = dir + "/EVR";
    ASSERT_TRUE(evr::MakeDirs(root));
    evr::SetDataDir(dir + "/data");
    const std::string cfg = R"({"cdn_base": ")" + a.url + R"("})";
    struct Case {
        bool on, base, resources;
    } cases[] = {{false, true, true}, {true, false, true}, {true, true, false}, {false, false, false}};
    for (const Case& k : cases) {
        std::remove((root + "/evr-on-cdn").c_str());
        std::remove((root + "/evr-cdn.json").c_str());
        std::remove((root + "/evr-on-resources").c_str());
        std::remove((root + "/evr-look-resources").c_str());
        if (k.on) { ASSERT_TRUE(evr::WriteFileAtomic(root + "/evr-on-cdn", "")); }
        if (k.base) { ASSERT_TRUE(evr::WriteFileAtomic(root + "/evr-cdn.json", cfg)); }
        // since 2026-12-21 the default is stage B (game/switches.h): this test SAYS stage A (evr-look-resources) for the missing case
        if (k.resources) { ASSERT_TRUE(evr::WriteFileAtomic(root + "/evr-on-resources", "")); }
        else { ASSERT_TRUE(evr::WriteFileAtomic(root + "/evr-look-resources", "")); }
        std::string base, why;
        EXPECT_FALSE(cdn::ReadAllSwitches(root, &base, &why));
        std::printf("MEASURE Qe on=%d base=%d resources=%d: %s\n", k.on, k.base, k.resources, why.c_str());
        if (!k.on) { EXPECT_NE(why.find("evr-on-cdn"), std::string::npos); }
        if (!k.base) { EXPECT_NE(why.find("cdn_base"), std::string::npos); }
        if (!k.resources) { EXPECT_NE(why.find("evr-look-resources"), std::string::npos); }
        cdn::Start(root);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    EXPECT_EQ(a.Reqs().size(), 0u);
    EXPECT_EQ(Request(D, f1.name, 0, 300), Stock(300));
    EXPECT_EQ(Request(P, f1.name, 1, 80000), Stock(80000));
    EXPECT_EQ(res::GetStats().served, 0u);
    // the resources switch is off also with evr-off-resources or the nohook file next to evr-on-resources
    std::string why;
    std::remove((root + "/evr-look-resources").c_str());
    std::remove((root + "/evr-on-resources").c_str());
    EXPECT_TRUE(cdn::ReadResourcesSwitch(root, &why)) << "no file: resources serves by default";
    ASSERT_TRUE(evr::WriteFileAtomic(root + "/evr-on-resources", ""));
    EXPECT_TRUE(cdn::ReadResourcesSwitch(root, &why));
    ASSERT_TRUE(evr::WriteFileAtomic(root + "/evr-nohook-AsyncResourceIOCallback", ""));
    EXPECT_FALSE(cdn::ReadResourcesSwitch(root, &why));
    std::remove((root + "/evr-nohook-AsyncResourceIOCallback").c_str());
    ASSERT_TRUE(evr::WriteFileAtomic(root + "/evr-off-resources", ""));
    EXPECT_FALSE(cdn::ReadResourcesSwitch(root, &why));
    std::printf("MEASURE Qe: requests=%zu registry_served=%llu\n", a.Reqs().size(),
                static_cast<unsigned long long>(res::GetStats().served));
}

// (f) a restart (a fresh registry) with a warm cache and no server: served from the cache after re-verification,
// zero requests; a damaged cached file is not served.
TEST_F(Handover, F_RestartWarmCacheNoServer) {
    {
        Server a("127.0.0.1");
        Publish(a, {f1, f2, f5}, 7, "guild-made-up-1");
        cdn::Client* c = NewClient(H(a.url));
        ASSERT_TRUE(c->Refresh());
    }  // the server is gone
    InstallRegistry();  // a new process: an empty registry
    std::string bad = f5.bytes;  // f5's cached copy damaged on disk, same size
    bad[3] ^= 1;
    ASSERT_TRUE(evr::WriteFileAtomic(dir + "/cdn/files/" + f5.sha(), bad));
    Server dead("127.0.0.1");  // answers 404 to everything and counts
    cdn::Client* c2 = NewClient(H(""));
    c2->Boot();
    EXPECT_FALSE(c2->Refresh());  // no address: nothing sent
    EXPECT_EQ(dead.Reqs().size(), 0u);
    EXPECT_EQ(Request(D, f1.name, 0, 300), f1.bytes);
    EXPECT_EQ(Request(P, f2.name, 1, 80000), f2.bytes);
    EXPECT_EQ(Request(D, f5.name, 0, 256), Stock(256));
    EXPECT_EQ(c2->LastHandOver().served, 2u);
    std::printf("MEASURE Qf: requests=%zu served_from_cache=%zu damaged_served=0\n", dead.Reqs().size(),
                c2->LastHandOver().served);
}

// (g) collisions. Local file: the file wins whichever registered first. Another feature's edit (a transform that
// changes its input): registration order is the chain order; the CDN's transform replaces its input, so an edit
// registered AFTER it (game.cpp's boot order: cdn, then resources local files, then updates/createjoin) edits the CDN
// bytes, and an edit registered BEFORE it (a key first served by a later refresh) is replaced by them.
bool Xor1(const void* in, std::uint64_t n, const void** out, std::uint64_t* outSize, void*) {
    thread_local std::string s;
    s.assign(static_cast<const char*>(in), n);
    if (!s.empty()) s[0] = static_cast<char>(s[0] ^ 0x40);
    *out = s.data();
    *outSize = s.size();
    return true;
}
TEST_F(Handover, G_CollisionRules) {
    Server a("127.0.0.1");
    const std::string root = dir + "/EVR";
    ASSERT_TRUE(evr::MakeDirs(root));
    const std::string localBytes = Bytes(240, 21);
    ASSERT_TRUE(evr::WriteFileAtomic(root + "/res-" + Hex16(D) + "-" + Hex16(f1.name) + ".bin", localBytes));
    // 1. boot order: CDN first, then the local files (resources::Install -> ConfigureServeLevel), then an edit.
    Publish(a, {f1, f2}, 7, "guild-made-up-1");
    cdn::Client* c = NewClient(H(a.url, root));
    ASSERT_TRUE(c->Refresh());
    res::ConfigureServeLevel(root);
    ASSERT_TRUE(res::RegisterQuestTransform(P, f2.name, 1, &Xor1, nullptr, "edit after"));
    EXPECT_EQ(Request(D, f1.name, 0, 300), localBytes);  // the local file
    std::string edited = f2.bytes;
    edited[0] = static_cast<char>(edited[0] ^ 0x40);
    EXPECT_EQ(Request(P, f2.name, 1, 80000), edited);  // the edit on top of the CDN bytes
    EXPECT_EQ(c->LastHandOver().local_file, 1u);
    // 2. the other order: local file and an edit first, the CDN's keys arrive by a later list.
    InstallRegistry();
    res::ConfigureServeLevel(root);
    ASSERT_TRUE(res::RegisterQuestTransform(P, f5.name, 1, &Xor1, nullptr, "edit before"));
    File f5p{"single-p", "poster", "quest", P, f5.name, Bytes(300, 6)};
    Publish(a, {f1, f5p}, 9, "guild-made-up-1");
    cdn::Client* c2 = NewClient(H(a.url, root));
    ASSERT_TRUE(c2->Refresh());
    EXPECT_EQ(Request(D, f1.name, 0, 300), localBytes);    // still the local file
    EXPECT_EQ(Request(P, f5.name, 1, 400), f5p.bytes);     // the CDN replaced the earlier edit's output
    std::printf("MEASURE Qg: local file wins (both orders)=1, edit after CDN applies on CDN bytes=1, edit before "
                "CDN replaced=1\n");
}

}  // namespace
