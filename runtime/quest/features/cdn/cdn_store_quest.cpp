// See cdn_store_quest.h. Names follow runtime/src/cdn/cdn_store_pc.cpp.
#include "features/cdn/cdn_store_quest.h"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <exception>
#include <algorithm>
#include <mutex>
#include <set>
#include <thread>

#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <nlohmann/json.hpp>

#include "cdn/cdn_room.h"
#include "cdn/cdn_sig.h"
#include "cdn/zip_read.h"
#include "cdn_pinned_keys.h"
#include "features/cdn/cdn_net.h"
#include "platform/platform.h"

namespace evr::quest::cdn {
namespace {

using evr::Log;
using evr::LogLevel;
using evr_cdn::Phase;
using evr_cdn::Progress;
using evr_cdn::QuestFile;
using evr_cdn::Got;
using ull = unsigned long long;

std::string PackPath(const std::string& dir, const std::string& sha) { return dir + "/packs/" + sha; }
std::string PackSigPath(const std::string& dir, const std::string& sha) { return PackPath(dir, sha) + "/pack.sig"; }
std::string PrivateSigPath(const Settings& s, const std::string& sha) { return s.privateDir + "/sigs/" + sha + ".sig"; }
std::string PartPath(const std::string& dir, const std::string& sha) { return dir + "/" + sha + ".part"; }
std::string StatePath(const std::string& dir) { return dir + "/cdn.json"; }

const std::vector<evr_cdn::PinnedKey>& ActiveKeys(const Settings& s) {
    if (!s.pinnedKeys.empty()) return s.pinnedKeys;
    static const std::vector<evr_cdn::PinnedKey> kBuiltIn = evr_cdn::ParsePinned(evr_cdn::kCdnPackagesPinnedText);
    return kBuiltIn;
}

std::uint64_t NowMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}
void SleepMs(std::uint64_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

std::vector<std::string> Names(const std::string& dir) {
    std::vector<std::string> names;
    if (DIR* d = ::opendir(dir.c_str())) {
        while (const dirent* e = ::readdir(d)) {
            const std::string n = e->d_name;
            if (n != "." && n != "..") names.push_back(n);
        }
        ::closedir(d);
    }
    return names;
}

std::map<std::string, std::string> Strings(const nlohmann::json& j, const char* key) {
    std::map<std::string, std::string> out;
    if (j.contains(key) && j[key].is_object())
        for (const auto& [k, v] : j[key].items())
            if (v.is_string()) out[k] = v.get<std::string>();
    return out;
}

constexpr const char* kNoLobbyPart = "no_lobby";  // cdn.json; the loader reads "only"
constexpr const char* kLibraries = "lib/arm64-v8a/";
// The lobby's script. EchoCombat's copy loads the Combat section (mpl_lobby_b_combat) on Quest too; the game's own does not.
// Nothing else loads it. The scripts that let the terminals queue for Combat are others.
constexpr const char* kLobbyScript = "libf808c072bb49da47.so";

/// The libraries of a pack that `part` uses.
std::vector<std::string> Libraries(const evr_cdn::Content& c, Part part) {
    if (part == Part::kEffects) return {"libvrapi.so"};
    std::vector<std::string> out;
    const std::string folder = kLibraries;
    if (part == Part::kNoLobby)
        for (const auto& [name, f] : c.files)
            if (name.rfind(folder, 0) == 0 && name.substr(folder.size()) != kLobbyScript) out.push_back(name.substr(folder.size()));
    return out;
}

void SaveState(const std::string& dir, const State& s) {
    nlohmann::json list = nlohmann::json::array();
    for (const Listed& l : s.inUse) {
        nlohmann::json one{{"sha256", l.sha256}, {"pack_json_sha256", l.packJson}};
        if (l.part != Part::kAll) one["only"] = l.only;
        if (l.part == Part::kNoLobby) one["part"] = kNoLobbyPart;
        list.push_back(std::move(one));
    }
    const nlohmann::json j{{"manifest_serial", s.manifestSerial}, {"wanted", s.wanted}, {"packs", s.packs}, {"in_use", list},
                           {"seen", evr_cdn::SeenJson(s.memory)}, {"parts", evr_cdn::PartsJson(s.memory)}};
    if (!evr::WriteFileAtomic(StatePath(dir), j.dump(1))) Log(LogLevel::Warning, "[EVR.CDN] cdn.json not written");
}

void CollectDataFiles(const std::string& packRoot, const std::string& relDir, std::vector<std::string>* out) {
    const std::string fullDir = packRoot + "/" + relDir;
    for (const std::string& name : Names(fullDir)) {
        const std::string rel = relDir + "/" + name;
        const std::string full = fullDir + "/" + name;
        if (IsDir(full)) CollectDataFiles(packRoot, rel, out);
        else out->push_back(rel);
    }
}

std::vector<std::string> ListDataFiles(const std::string& packDir) {
    std::vector<std::string> out;
    if (IsDir(packDir + "/data/rad15")) CollectDataFiles(packDir, "data/rad15", &out);
    return out;
}

bool VerifyUnpackedOnDisk(const std::string& packDir, bool isContent, const evr_cdn::PackageSig& pkg, std::string* error) {
    const std::string reqIdx = isContent ? evr_cdn::kContentIndex : evr_cdn::kPackIndex;
    const std::vector<std::string> diskData = isContent ? std::vector<std::string>{} : ListDataFiles(packDir);
    auto hasher = [&](const std::string& rel) { return HashFile(packDir + "/" + rel); };
    return evr_cdn::VerifyUnpackedPack(pkg, reqIdx, diskData, hasher, error);
}

bool WritePackSig(const Settings& s, const std::string& sha, const std::string& sigJson) {
    const bool okShared = evr::WriteFileAtomic(PackSigPath(s.dir, sha), sigJson);
    if (MakeFolders(s.privateDir + "/sigs")) evr::WriteFileAtomic(PrivateSigPath(s, sha), sigJson);
    return okShared;
}

/// Verifies a pack directory on disk against its saved `pack.sig`.
/// Under Option 4A (`kAllowLegacyUnsignedLocal`), if `pack.sig` is absent and `manifestSerial == 0`
/// (first upgrade launch before the first signed sync completes), allows the pre-existing pack once.
bool CheckLocalPackSig(const Settings& s, const std::string& path, const std::string& sha, bool isContent,
                       std::uint64_t manifestSerial, std::string* error) {
    const std::string sigFile = PackSigPath(s.dir, sha);
    std::string sigText = evr::ReadFile(sigFile);
    if (sigText.empty()) sigText = evr::ReadFile(PrivateSigPath(s, sha));
    if (sigText.empty()) {
        if (evr_cdn::kAllowLegacyUnsignedLocal && manifestSerial == 0) return true;
        if (error != nullptr) *error = "missing pack.sig";
        return false;
    }
    evr_cdn::PackageSig pkg;
    if (!evr_cdn::VerifyPackageSig(sigText, path, sha, ActiveKeys(s), 1, &evr::Ed25519, &pkg, error)) return false;
    return VerifyUnpackedOnDisk(PackPath(s.dir, sha), isContent, pkg, error);
}

/// Fetches `<w.path>.sig` from the CDN (failing over to backup if needed) and verifies it against pinned keys.
bool FetchPackageSig(const Settings& s, evr_cdn::Servers* servers, const QuestFile& w, std::string* outSigJson,
                     evr_cdn::PackageSig* outPkg, std::string* error) {
    const auto tryUrl = [&](const std::string& url) {
        const evr::HttpReply r = evr::Http("GET", evr_cdn::SigUrl(url), "", "", 64u << 10);
        if (!r.ok || r.status != 200) {
            if (error != nullptr) *error = "HTTP " + std::to_string(r.status);
            return false;
        }
        if (!evr_cdn::VerifyPackageSig(r.body, w.path, w.sha256, ActiveKeys(s), 1, &evr::Ed25519, outPkg, error))
            return false;
        *outSigJson = r.body;
        return true;
    };
    if (tryUrl(servers->Url(w.path))) return true;
    if (!servers->backup.empty()) {
        const std::string alt = (servers->onBackup ? servers->main : servers->backup) + w.path;
        if (tryUrl(alt)) return true;
    }
    return false;
}

/// "xmas.zip" of "quest/dev/xmas.zip".
std::string BelowChannel(const std::string& path) {
    const std::size_t a = path.find('/'), b = a == std::string::npos ? a : path.find('/', a + 1);
    return b == std::string::npos ? std::string() : path.substr(b + 1);
}

/// How many starts in a row have not got through (BeginStart).
int BadStarts(const Settings& s) {
    const std::string text = evr::ReadFile(s.privateDir + "/starting");
    return text.size() == 1 && text[0] >= '0' && text[0] <= '9' ? text[0] - '0' : 0;
}

std::mutex g_stateMutex;  // cdn.json's writers: the worker, Prepare, StartIsGood

std::mutex g_wantedMutex;
std::map<std::string, bool> g_wantedNow;  // SetWanted

bool Unwanted(const Settings& s, const std::string& id) {
    std::lock_guard<std::mutex> lock(g_wantedMutex);
    const auto it = g_wantedNow.find(id);
    return it == g_wantedNow.end() ? s.unwanted.count(id) != 0 : !it->second;
}

/// "in_use" for the content packs of `packs` (CDN path -> sha256) that are on disk and in season today.
/// Empty while a second start in a row is under way: if this one fails too, the next runs without packs, and the
/// loader must know that before this runtime does.
std::vector<Listed> ListInUse(const Settings& s, const std::map<std::string, std::string>& packs,
                              std::uint64_t manifestSerial) {
    if (BadStarts(s) >= kBadStarts) return {};
    const std::string& dir = s.dir;
    std::map<std::pair<int, std::string>, Listed> all;
    bool christmas = false;
    const std::time_t now = std::time(nullptr);
    std::tm day{};
    ::localtime_r(&now, &day);
    for (const auto& [path, sha] : packs) {
        const std::string index = PackPath(dir, sha) + "/" + evr_cdn::kContentIndex;
        evr_cdn::Content c;
        std::string error;
        const std::string id = evr_cdn::ContentId(BelowChannel(path));
        const Part part = id != "combat" ? Part::kAll : Unwanted(s, id) ? Part::kEffects : Unwanted(s, kCombatLobby) ? Part::kNoLobby : Part::kAll;
        if (id.empty() || (Unwanted(s, id) && part != Part::kEffects) || !evr_cdn::ParseContent(evr::ReadFile(index), &c, &error) ||
            !evr_cdn::InSeason(c.season, day.tm_mon + 1, day.tm_mday))
            continue;
        std::string sigErr;
        if (!CheckLocalPackSig(s, path, sha, true, manifestSerial, &sigErr)) {
            Log(LogLevel::Warning, "[EVR.CDN] %s not listed for loader: %s", path.c_str(), sigErr.c_str());
            continue;
        }
        // The Christmas pack lies over every other one, as its data does (cdn_content_quest.cpp).
        christmas = christmas || c.id == "xmas";
        all[{c.id == "xmas" ? 1 << 30 : c.order, path}] = {sha, HashFile(index), part, Libraries(c, part)};
    }
    if (!christmas)
        for (auto it = all.begin(); it != all.end();) it = it->second.part == Part::kEffects ? all.erase(it) : std::next(it);
    std::vector<Listed> out;
    for (auto it = all.rbegin(); it != all.rend(); ++it) out.push_back(it->second);
    return out;
}

/// The packs of the next start: what the manifest lists, and until such a file is here and checked, the one used so far.
std::map<std::string, std::string> ForNextStart(const Settings& s, const State& st) {
    std::map<std::string, std::string> out;
    for (const auto& [path, sha] : st.wanted) {
        const auto old = st.packs.find(path);
        if (old == st.packs.end() || IsDir(PackPath(s.dir, sha))) out[path] = sha;
        else out[path] = old->second;
    }
    return out;
}

int g_owner = -1;  // the lock's descriptor, held for the whole process

bool Own(const Settings& s) {
    if (g_owner >= 0) return true;
    if (!MakeFolders(s.privateDir)) return false;
    const int fd = ::open((s.privateDir + "/lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        ::close(fd);
        return false;
    }
    g_owner = fd;
    return true;
}

// ---- progress (cdn_progress.h): what the lobby terminals show ----

std::mutex g_progressMutex;
Progress g_progress;                 // under g_progressMutex, as the rest here
std::vector<std::uint64_t> g_sizes;  // this pass's file sizes, 0 = not known yet
std::uint64_t g_passBase = 0;        // bytes of the pass's files before the current one
std::uint64_t g_passGot = 0;         // bytes received in this pass (not resumed ones)
std::uint64_t g_passStart = 0;

void Recount() {
    g_progress.total = 0;
    for (std::uint64_t n : g_sizes) g_progress.total += n;
    const std::uint64_t spent = NowMs() - g_passStart;
    g_progress.rate = spent >= 1000 ? g_passGot * 1000 / spent : 0;
}

void StartPass(const std::vector<std::uint64_t>& sizes) {
    std::lock_guard<std::mutex> lock(g_progressMutex);
    g_sizes = sizes;
    g_passBase = g_passGot = 0;
    g_passStart = NowMs();
    g_progress = {};
    g_progress.phase = Phase::Downloading;
    g_progress.files = static_cast<int>(sizes.size());
    Recount();
}

void StartFile(std::size_t index) {
    std::lock_guard<std::mutex> lock(g_progressMutex);
    g_passBase = 0;
    for (std::size_t i = 0; i < index && i < g_sizes.size(); ++i) g_passBase += g_sizes[i];
    g_progress.phase = Phase::Downloading;
    g_progress.file = static_cast<int>(index) + 1;
    g_progress.done = g_passBase;
    Recount();
}

void FileMoved(std::uint64_t onDisk, std::uint64_t size, std::uint64_t got) {
    std::lock_guard<std::mutex> lock(g_progressMutex);
    const std::size_t i = static_cast<std::size_t>(g_progress.file - 1);
    if (size > 0 && i < g_sizes.size()) g_sizes[i] = size;
    g_passGot += got;
    g_progress.done = g_passBase + onDisk;
    Recount();
}

void SetPhase(Phase phase) {
    std::lock_guard<std::mutex> lock(g_progressMutex);
    g_progress.phase = phase;
}

/// Nothing is worked on: matchmaking goes, and the terminals say so when the storage is `shortBytes` too full.
void GoIdle(std::uint64_t shortBytes) {
    std::lock_guard<std::mutex> lock(g_progressMutex);
    g_progress.phase = Phase::Idle;
    g_progress.shortBytes = shortBytes;
}

// ---- the worker ----

/// Free bytes where the packs go; all there is when Android does not say.
std::uint64_t Room(const Settings& s) {
    std::uint64_t n = 0;
    if (s.freeBytes) return s.freeBytes(&n) ? n : ~std::uint64_t{0};
    struct statvfs v {};
    if (::statvfs(s.dir.c_str(), &v) != 0) return ~std::uint64_t{0};
    return static_cast<std::uint64_t>(v.f_bavail) * v.f_frsize;
}

std::uint64_t FileSize(const std::string& path) {
    std::uint64_t n = 0;
    return IsFile(path, &n) ? n : 0;
}

bool OutOfRoom(int error) { return error == ENOSPC || error == EDQUOT; }

void LogFull(const std::string& name, std::uint64_t room, std::uint64_t needed) {
    Log(LogLevel::Warning, "[EVR.CDN] %s: not enough free storage (%llu MB free, %llu MB needed): downloaded once there is",
        name.c_str(), static_cast<ull>(room >> 20), static_cast<ull>(needed >> 20));
}

/// GET url into `part`, going on where an earlier try stopped. `name` is what the log calls it.
Got Download(const Settings& s, const std::string& url, const std::string& part, const std::string& name) {
    std::FILE* f = std::fopen(part.c_str(), "ab");
    if (f == nullptr) return Got::Later;
    ::fseeko(f, 0, SEEK_END);
    std::uint64_t have = static_cast<std::uint64_t>(::ftello(f)), got = 0, size = 0;
    Got result = Got::Later;
    bool answered = false, refused = false;
    const std::uint64_t start = NowMs();
    const auto head = [&](long status, std::int64_t length) {
        answered = true;
        const std::uint64_t coming = length > 0 ? static_cast<std::uint64_t>(length) : 0;
        if (status == 416) {
            result = Got::Yes;  // nothing after what we have; the hash decides
            return false;
        }
        if (status != 200 && status != 206) {
            Log(LogLevel::Warning, "[EVR.CDN] %s: HTTP %ld", name.c_str(), status);
            result = status >= 500 || status == 429 || status == 408 ? Got::Later : Got::Never;
            refused = result == Got::Never;
            return false;
        }
        const std::uint64_t kept = status == 206 ? have : 0, room = Room(s);
        if (const std::uint64_t needed = evr_cdn::RoomNeeded(kept + coming, kept, s.spare); room < needed) {
            LogFull(name, room, needed);
            result = Got::Full;
            return false;
        }
        if (status == 200 && have > 0) {  // no resume there: from the start
            have = 0;
            std::fclose(f);
            f = std::fopen(part.c_str(), "wb");
            if (f == nullptr) return false;
        }
        size = length >= 0 ? have + coming : 0;
        FileMoved(have, size, 0);
        return true;
    };
    const auto data = [&](const std::uint8_t* p, std::size_t n) {
        if (std::fwrite(p, 1, n, f) != n) {
            const int error = errno;
            if (OutOfRoom(error)) result = Got::Full;
            Log(LogLevel::Warning, "[EVR.CDN] %s: not written (errno %d)", name.c_str(), error);
            return false;
        }
        got += n;
        FileMoved(have + got, size, n);
        const std::uint64_t due = got * 1000 / s.bytesPerSecond, spent = NowMs() - start;
        if (due > spent) SleepMs(due - spent);
        return true;
    };
    const Transfer t = Stream(url, have, head, data);
    if (t == Transfer::Done) result = Got::Yes;
    if (t == Transfer::Failed)
        Log(LogLevel::Warning, "[EVR.CDN] %s: %s after %llu bytes; kept, goes on later", name.c_str(),
            answered ? "the connection dropped" : "no answer", static_cast<ull>(have + got));
    if (f != nullptr && std::fclose(f) != 0 && result != Got::Full) result = OutOfRoom(errno) ? Got::Full : Got::Later;
    if (refused && have == 0) ::unlink(part.c_str());  // not on the CDN: no empty file left behind
    return result;
}

bool Extract(evr_cdn::ZipFile* zip, const evr_cdn::ZipMember& m, const std::string& to) {
    if (!MakeFolders(to.substr(0, to.rfind('/')))) return false;
    std::FILE* f = std::fopen(to.c_str(), "wb");
    if (f == nullptr) return false;
    bool ok = zip->Read(m, [&](const void* p, std::size_t n) { return std::fwrite(p, 1, n, f) == n; });
    ok = std::fflush(f) == 0 && ::fsync(::fileno(f)) == 0 && ok;  // before the folder gets its name: a headset can lose power
    return std::fclose(f) == 0 && ok;
}

/// Unpacks a checked zip to packs/<sha256>. False: not a pack of its kind (*full: or the storage ran out).
bool UnpackPack(const std::string& dir, const std::string& file, const QuestFile& w, bool* full) {
    const std::string to = PackPath(dir, w.sha256), tmp = to + ".tmp";
    RemoveTree(tmp);
    evr_cdn::ZipFile zip(file);
    const char* index = w.content.empty() ? evr_cdn::kPackIndex : evr_cdn::kContentIndex;
    const evr_cdn::ZipMember* im = zip.ok() ? zip.Find(index) : nullptr;
    std::string text, error;
    if (im == nullptr || im->size > (16u << 20) || !zip.ReadAll(*im, &text)) return false;
    evr_cdn::Content c;
    if (!w.content.empty()) {
        if (!evr_cdn::ParseContent(text, &c, &error)) {
            Log(LogLevel::Warning, "[EVR.CDN] %s: pack.json: %s", w.path.c_str(), error.c_str());
            return false;
        }
        if (c.id != w.content || zip.members().size() != c.files.size() + 1) {
            Log(LogLevel::Warning, "[EVR.CDN] %s: pack.json is for another pack, or does not list what is in it", w.path.c_str());
            return false;
        }
    }
    for (const evr_cdn::ZipMember& m : zip.members()) {
        const auto want = c.files.find(m.name);
        const bool known = w.content.empty() ? evr_cdn::IsPackMember(m.name)
                                             : m.name == index || (want != c.files.end() && want->second.size == m.size);
        if (!known) {
            Log(LogLevel::Warning, "[EVR.CDN] %s refused: member %.80s", w.path.c_str(), m.name.c_str());
            return false;
        }
        const std::string at = tmp + "/" + m.name;
        errno = 0;
        if (!Extract(&zip, m, at)) {
            *full = OutOfRoom(errno);
            return false;
        }
        if (want != c.files.end() && HashFile(at) != want->second.sha256) {
            Log(LogLevel::Warning, "[EVR.CDN] %s refused: %.80s is not the file pack.json lists", w.path.c_str(), m.name.c_str());
            return false;
        }
    }
    *full = ::rename(tmp.c_str(), to.c_str()) != 0;
    return !*full;
}

Got Fetch(const Settings& s, evr_cdn::Servers* servers, const QuestFile& w, const evr_cdn::PackageSig& pkgSig,
          const std::string& sigJson, State* st, const std::function<void()>& save) {
    const std::string part = PartPath(s.dir, w.sha256);
    evr_cdn::FetchOps ops;
    ops.ask = AskAbout;
    ops.download = [&](const std::string& url) {
        SetPhase(Phase::Downloading);
        Log(LogLevel::Info, "[EVR.CDN] %s: downloading", w.path.c_str());
        return Download(s, url, part, w.path);
    };
    ops.partSize = [&] { return FileSize(part); };
    ops.dropPart = [&] { ::unlink(part.c_str()); };
    ops.hashPart = [&] {
        SetPhase(Phase::Installing);  // the hash and the unpacking: the bar stays full meanwhile
        return HashFile(part);
    };
    ops.save = save;
    ops.warn = [&](const std::string& what) { Log(LogLevel::Warning, "[EVR.CDN] %s: %s", w.path.c_str(), what.c_str()); };
    if (const Got g = evr_cdn::FetchChecked(servers, &st->memory, w.path, w.sha256, ops); g != Got::Yes) return g;
    if (pkgSig.size > 0 && FileSize(part) != pkgSig.size) {
        Log(LogLevel::Warning, "[EVR.CDN] %s refused: size %llu does not match signed size %llu", w.path.c_str(),
            static_cast<ull>(FileSize(part)), static_cast<ull>(pkgSig.size));
        ::unlink(part.c_str());
        return Got::Never;
    }
    bool full = false;
    const bool ok = UnpackPack(s.dir, part, w, &full);
    RemoveTree(PackPath(s.dir, w.sha256) + ".tmp");
    if (full) {  // whole and right, but no room to unpack: the next try does not download it again
        Log(LogLevel::Warning, "[EVR.CDN] %s not unpacked: the storage is full; tried again once there is room", w.path.c_str());
        st->memory.parts[w.sha256] = {"", "", FileSize(part)};
        save();
        return Got::Full;
    }
    ::unlink(part.c_str());
    if (!ok) {
        Log(LogLevel::Warning, "[EVR.CDN] %s refused: not a pack", w.path.c_str());
        return Got::Never;
    }
    std::string vErr;
    if (!VerifyUnpackedOnDisk(PackPath(s.dir, w.sha256), !w.content.empty(), pkgSig, &vErr) ||
        !WritePackSig(s, w.sha256, sigJson)) {
        Log(LogLevel::Warning, "[EVR.CDN] %s refused after unpack: %s", w.path.c_str(), vErr.c_str());
        RemoveTree(PackPath(s.dir, w.sha256));
        return Got::Never;
    }
    Log(LogLevel::Info, "[EVR.CDN] %s: downloaded, verified and signed, in use from the next start", w.path.c_str());
    return Got::Yes;
}

/// Removes what no path wants and nothing uses.
void Clean(const Settings& s, const State& st) {
    std::set<std::string> keep;
    for (const auto& [path, sha] : st.wanted) keep.insert(sha);
    for (const auto& [path, sha] : st.packs) keep.insert(sha);  // the previous one, still in use this session
    for (const std::string& n : Names(s.dir))
        if (n.size() == 69 && n.compare(64, 5, ".part") == 0 && keep.count(n.substr(0, 64)) == 0) ::unlink((s.dir + "/" + n).c_str());
    for (const std::string& n : Names(s.privateDir + "/sigs"))
        if (keep.count(n.substr(0, 64)) == 0) ::unlink((s.privateDir + "/sigs/" + n).c_str());
    for (const std::string& n : Names(s.dir + "/packs"))
        if (keep.count(n) == 0) {
            RemoveTree(s.dir + "/packs/" + n);
            Log(LogLevel::Info, "[EVR.CDN] packs/%s removed: the CDN no longer lists it", n.c_str());
        }
    // The cache of the Atlas CDN, which this replaced.
    for (const char* old : {"/files", "/index.signed.json", "/state.json"}) RemoveTree(s.privateDir + old);
}

}  // namespace

bool IsDir(const std::string& path) {
    struct stat st {};
    return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool IsFile(const std::string& path, std::uint64_t* size) {
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
    if (size != nullptr) *size = static_cast<std::uint64_t>(st.st_size);
    return true;
}

void RemoveTree(const std::string& path) {
    struct stat st {};
    if (::lstat(path.c_str(), &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) {
        ::unlink(path.c_str());
        return;
    }
    for (const std::string& n : Names(path)) RemoveTree(path + "/" + n);
    ::rmdir(path.c_str());
}

bool MakeFolders(const std::string& path) {
    if (path.empty() || IsDir(path)) return !path.empty();
    const std::size_t slash = path.rfind('/');
    if (slash != std::string::npos && slash > 0 && !MakeFolders(path.substr(0, slash))) return false;
    return ::mkdir(path.c_str(), 0770) == 0 || IsDir(path);
}

Settings ReadSettings(const std::string& root, const std::string& dataDir) {
    Settings s;
    s.dir = root + "/cdn";
    s.privateDir = dataDir + "/cdn";
    s.manifest = evr_cdn::kManifestUrl;
    s.url = evr_cdn::kCdnUrl;
    s.backup = evr_cdn::kBackupCdnUrl;
    const nlohmann::json j = nlohmann::json::parse(evr::ReadFile(root + "/config.json"), nullptr, false);
    if (!j.is_object()) return s;
    if (j.contains("cdn") && j["cdn"].is_boolean()) s.on = j["cdn"].get<bool>();
    s.channel = evr_cdn::Text(j, "cdn_channel");
    if (const std::string m = evr_cdn::Text(j, "cdn_manifest"); !m.empty()) s.manifest = m;
    if (const std::string u = evr_cdn::Text(j, "cdn_url"); !u.empty()) s.url = u.back() == '/' ? u : u + "/", s.backup.clear();
    if (j.contains("cdn_kbps") && j["cdn_kbps"].is_number_unsigned() && j["cdn_kbps"].get<std::uint64_t>() > 0 &&
        j["cdn_kbps"].get<std::uint64_t>() < (1ull << 30))
        s.bytesPerSecond = j["cdn_kbps"].get<std::uint64_t>() << 10;
    if (j.contains("cdn_free_mb") && j["cdn_free_mb"].is_number_unsigned())
        s.freeBytes = [n = j["cdn_free_mb"].get<std::uint64_t>() << 20](std::uint64_t* out) { return *out = n, true; };
    return s;
}

State LoadState(const std::string& dir) {
    State s;
    const nlohmann::json j = nlohmann::json::parse(evr::ReadFile(StatePath(dir)), nullptr, false);
    if (!j.is_object()) return s;
    if (j.contains("manifest_serial") && j["manifest_serial"].is_number_unsigned())
        s.manifestSerial = j["manifest_serial"].get<std::uint64_t>();
    s.wanted = Strings(j, "wanted");
    s.packs = Strings(j, "packs");
    s.memory = evr_cdn::ReadFetchMemory(j);
    if (j.contains("in_use") && j["in_use"].is_array())
        for (const auto& l : j["in_use"])
            if (l.is_object()) {
                Listed one;
                one.sha256 = evr_cdn::Text(l, "sha256"), one.packJson = evr_cdn::Text(l, "pack_json_sha256");
                if (l.contains("only")) {
                    one.part = evr_cdn::Text(l, "part") == kNoLobbyPart ? Part::kNoLobby : Part::kEffects;
                    if (l["only"].is_array())
                        for (const auto& n : l["only"])
                            if (n.is_string()) one.only.push_back(n.get<std::string>());
                }
                s.inUse.push_back(std::move(one));
            }
    // The file is on shared storage, where anything may write: a value that is no hash never becomes a folder name.
    for (auto* m : {&s.wanted, &s.packs})
        for (auto it = m->begin(); it != m->end();)
            it = evr_cdn::IsSha256Hex(it->second) && evr_cdn::SafePath(it->first) ? std::next(it) : m->erase(it);
    return s;
}

bool BeginStart(const Settings& s) {
    const int bad = BadStarts(s);
    if (bad >= kBadStarts) {
        Log(LogLevel::Warning, "[EVR.CDN] the last %d starts with packs never reached the menu: this one runs without them", bad);
        ::unlink((s.privateDir + "/starting").c_str());
        return false;
    }
    MakeFolders(s.privateDir);
    evr::WriteFileAtomic(s.privateDir + "/starting", std::string(1, static_cast<char>('0' + bad + 1)));
    return true;
}

void StartIsGood(const Settings& s) {
    ::unlink((s.privateDir + "/starting").c_str());
    if (!Owner()) return;
    std::lock_guard<std::mutex> lock(g_stateMutex);
    State st = LoadState(s.dir);
    std::vector<Listed> list = ListInUse(s, ForNextStart(s, st), st.manifestSerial);
    if (list == st.inUse) return;
    st.inUse = std::move(list);
    SaveState(s.dir, st);
}

void SetWanted(const std::string& id, bool wanted) {
    std::lock_guard<std::mutex> lock(g_wantedMutex);
    g_wantedNow[id] = wanted;
}

bool Unlist(const Settings& s) {
    State st = LoadState(s.dir);
    if (st.inUse.empty()) return false;
    st.inUse.clear();
    if (Own(s)) SaveState(s.dir, st);
    return true;
}

std::vector<Pack> Prepare(const Settings& s) {
    std::vector<Pack> out;
    if (!s.on) return out;
    State st = LoadState(s.dir);
    const std::vector<Listed> listed = st.inUse;  // what the loader read a moment ago
    if (Own(s)) {
        const State before = st;
        for (auto it = st.packs.begin(); it != st.packs.end();) {
            if (st.wanted.count(it->first) != 0) {
                ++it;
                continue;
            }
            Log(LogLevel::Info, "[EVR.CDN] pack %s taken out: the CDN no longer lists it", it->first.c_str());
            it = st.packs.erase(it);
        }
        for (const auto& [path, sha] : st.wanted) {
            if (!IsDir(PackPath(s.dir, sha))) continue;
            const bool isContent = !evr_cdn::ContentId(BelowChannel(path)).empty();
            std::string sigErr;
            if (!CheckLocalPackSig(s, path, sha, isContent, st.manifestSerial, &sigErr)) {
                Log(LogLevel::Warning, "[EVR.CDN] pack %s refused: %s", path.c_str(), sigErr.c_str());
                continue;
            }
            st.packs[path] = sha;
        }
        st.inUse = ListInUse(s, st.packs, st.manifestSerial);
        if (before.packs != st.packs || !(before.inUse == st.inUse)) SaveState(s.dir, st);
    }
    for (const auto& [path, sha] : st.packs) {
        Pack p{path, sha, PackPath(s.dir, sha), evr_cdn::ContentId(BelowChannel(path))};
        if (!IsDir(p.dir)) continue;
        std::string sigErr;
        if (!CheckLocalPackSig(s, path, sha, !p.content.empty(), st.manifestSerial, &sigErr)) {
            Log(LogLevel::Warning, "[EVR.CDN] pack %s not mounted: %s", path.c_str(), sigErr.c_str());
            continue;
        }
        // The data goes with the scripts the loader gives out in this start, so with what it had listed. A change made since
        // (the settings, a runtime that knows more parts) counts from the next start.
        const auto line = std::find_if(listed.begin(), listed.end(), [&p](const Listed& l) { return l.sha256 == p.sha256; });
        if (line != listed.end()) p.part = line->part;
        if (s.unwanted.count(p.content) != 0 && p.part != Part::kEffects) continue;
        const bool known = p.content.empty() || !IsDir(p.dir + "/lib") || line != listed.end();
        if (known) out.push_back(p);
        else Log(LogLevel::Info, "[EVR.CDN] %s has scripts the loader has not seen yet: in use from the next start", path.c_str());
    }
    return out;
}

bool Owner() { return g_owner >= 0; }

Progress CurrentProgress() {
    std::lock_guard<std::mutex> lock(g_progressMutex);
    return g_progress;
}

void Work(const Settings& s, int passes) {
    std::string channel = s.channel;
    for (const std::uint64_t start = NowMs(); channel.empty(); SleepMs(500)) {
        if (s.loaderChannel) channel = s.loaderChannel();
        if (!channel.empty()) break;
        if (NowMs() - start >= s.channelWaitMs) {
            Log(LogLevel::Warning, "[EVR.CDN] the update channel is not known: nothing checked this time");
            return;
        }
    }
    const std::string folder = evr_cdn::ChannelFolder("quest", channel);
    State st = LoadState(s.dir);
    std::vector<QuestFile> files;
    std::vector<std::string> ignored;
    evr_cdn::ManifestSig msig;
    // Each wait twice the last, up to 16 times: a request that fails costs about 100 ms of CPU, and on a Quest 3 frames of
    // 115 and 121 ms came with it, every minute (2026-12-22).
    for (int tries = 1;; ++tries, SleepMs(s.retryMs << std::min(tries - 2, 4))) {
        const evr::HttpReply r = evr::Http("GET", s.manifest, "", "", 8u << 20);
        const evr::HttpReply rsig =
            r.ok && r.status == 200 ? evr::Http("GET", evr_cdn::SigUrl(s.manifest), "", "", 64u << 10) : evr::HttpReply{};
        std::string sigErr;
        const bool sigOk = r.ok && r.status == 200 && rsig.ok && rsig.status == 200 &&
                           evr_cdn::VerifyManifestSig(evr::Sha256Hex(r.body), rsig.body, ActiveKeys(s), 1, st.manifestSerial,
                                                      &evr::Ed25519, &msig, &sigErr);
        if (sigOk && evr_cdn::ParseQuestManifest(r.body, folder, &files, &ignored)) break;
        Log(LogLevel::Warning, "[EVR.CDN] signed manifest rejected (HTTP %ld/%ld, sig=%s): again later", r.status, rsig.status,
            sigErr.empty() ? "http/parse" : sigErr.c_str());
        if (passes > 0 && tries >= passes) return;
    }
    for (const std::string& path : ignored) Log(LogLevel::Info, "[EVR.CDN] %s ignored: not a name this build knows", path.c_str());
    if (!MakeFolders(s.dir + "/packs")) {
        Log(LogLevel::Warning, "[EVR.CDN] its folder cannot be made (errno %d): nothing downloaded", errno);
        return;
    }
    // quest/prod/ is empty until the first stable Quest release. A folder without files never takes packs away.
    if (files.empty()) {
        Log(LogLevel::Info, "[EVR.CDN] %s lists no files: the %zu packs here stay", folder.c_str(), st.wanted.size());
        return;
    }
    if (msig.serial > st.manifestSerial) st.manifestSerial = msig.serial;
    st.wanted.clear();
    for (const QuestFile& w : files) st.wanted[w.path] = w.sha256;
    evr_cdn::Forget(&st.memory, st.wanted);
    Clean(s, st);

    // Zero-redownload in-place migration + pre-download signature check:
    evr_cdn::Servers sigServers{s.url, s.backup};
    std::map<std::string, std::pair<evr_cdn::PackageSig, std::string>> verifiedSigs;
    std::vector<QuestFile> missing;
    for (const QuestFile& w : files) {
        const std::string localSig = PackSigPath(s.dir, w.sha256);
        evr_cdn::PackageSig pkgSig;
        std::string sigJson = evr::ReadFile(localSig), sigErr;
        bool haveSig = !sigJson.empty() &&
                       evr_cdn::VerifyPackageSig(sigJson, w.path, w.sha256, ActiveKeys(s), 1, &evr::Ed25519, &pkgSig, &sigErr);
        if (!haveSig) haveSig = FetchPackageSig(s, &sigServers, w, &sigJson, &pkgSig, &sigErr);
        if (!haveSig) {
            Log(LogLevel::Warning, "[EVR.CDN] %s: valid package signature not available (%s): will retry", w.path.c_str(), sigErr.c_str());
            missing.push_back(w);
            continue;
        }
        verifiedSigs[w.path] = {pkgSig, sigJson};

        if (!IsDir(PackPath(s.dir, w.sha256))) {
            missing.push_back(w);
            continue;
        }
        std::string vErr;
        if (VerifyUnpackedOnDisk(PackPath(s.dir, w.sha256), !w.content.empty(), pkgSig, &vErr)) {
            if (evr::ReadFile(localSig) != sigJson) {
                WritePackSig(s, w.sha256, sigJson);
                Log(LogLevel::Info, "[EVR.CDN] %s: existing pack verified in place (0 bytes redownloaded)", w.path.c_str());
            }
        } else {
            Log(LogLevel::Warning, "[EVR.CDN] %s: local pack failed signed verification (%s): redownloading", w.path.c_str(), vErr.c_str());
            RemoveTree(PackPath(s.dir, w.sha256));
            missing.push_back(w);
        }
    }

    const auto list = [&] {  // for the loader, at the next start: what will be in use then
        std::lock_guard<std::mutex> lock(g_stateMutex);
        st.inUse = ListInUse(s, ForNextStart(s, st), st.manifestSerial);
        SaveState(s.dir, st);
    };
    list();
    Log(LogLevel::Info, "[EVR.CDN] %s (serial %llu): %zu files, %zu to download", folder.c_str(),
        static_cast<ull>(st.manifestSerial), files.size(), missing.size());
    std::set<std::string> told;
    evr_cdn::Shortage shortage;  // cdn_room.h
    unsigned waits = 0;
    for (int pass = 1; !missing.empty(); ++pass) {
        evr_cdn::Servers servers{s.url, s.backup};  // each pass asks the main one first
        std::vector<QuestFile> later, ready;
        std::vector<std::uint64_t> sizes;
        const auto old = [&](const QuestFile& w) {
            later.push_back(w);
            if (told.insert(w.path).second)
                Log(LogLevel::Warning, "[EVR.CDN] %s: the server has another file than the manifest lists: not downloaded, asked "
                    "again later; what is here stays in use", w.path.c_str());
        };
        const std::uint64_t room = Room(s);
        for (const QuestFile& w : missing) {
            if (verifiedSigs.count(w.path) == 0) {
                evr_cdn::PackageSig pkgSig;
                std::string sigJson, sigErr;
                if (!FetchPackageSig(s, &servers, w, &sigJson, &pkgSig, &sigErr)) {
                    later.push_back(w);
                    continue;
                }
                verifiedSigs[w.path] = {pkgSig, sigJson};
            }
            if (shortage.Still(w.sha256, room)) {
                later.push_back(w);
                continue;
            }
            const evr_cdn::Source from = evr_cdn::Pick(&servers, st.memory, w.path, w.sha256, AskAbout);
            const std::uint64_t have =
                evr_cdn::MayGoOn(st.memory, w.sha256, from.url, from.remote) ? FileSize(PartPath(s.dir, w.sha256)) : 0;
            const std::uint64_t needed = from.remote.size == 0 ? 0 : evr_cdn::RoomNeeded(from.remote.size, have, s.spare);
            if (from.wrong) old(w);
            else if (!shortage.Fits(w.sha256, needed, room)) LogFull(w.path, room, needed), later.push_back(w);
            else ready.push_back(w), sizes.push_back(from.remote.size);
        }
        if (servers.onBackup) Log(LogLevel::Warning, "[EVR.CDN] the main server does not answer: this pass uses the backup");
        if (!ready.empty()) {
            StartPass(sizes);  // matchmaking waits from here (cdn_progress.h)
            const std::uint64_t start = NowMs();
            int got = 0, refused = 0;
            for (std::size_t i = 0; i < ready.size(); ++i) {
                StartFile(i);
                const auto& [pkgSig, sigJson] = verifiedSigs.at(ready[i].path);
                const Got g = Fetch(s, &servers, ready[i], pkgSig, sigJson, &st, list);
                if (g == Got::Later) later.push_back(ready[i]);
                if (g == Got::Old) old(ready[i]);
                if (g == Got::Yes) list(), ++got;
                if (g == Got::Never) ++refused;
                if (g == Got::Full) {
                    const std::string& sha = ready[i].sha256;
                    shortage.RanFull(sha, evr_cdn::RoomNeeded(sizes[i], FileSize(PartPath(s.dir, sha)), s.spare), Room(s), sizes[i]);
                    later.push_back(ready[i]), ++refused;
                }
            }
            const Progress end = CurrentProgress();
            GoIdle(shortage.Bytes(Room(s)));  // matchmaking goes again, also when something failed
            Log(later.empty() && refused == 0 ? LogLevel::Info : LogLevel::Warning,
                "[EVR.CDN] pass done in %llu s: %d of %zu files downloaded and checked, %d refused, %zu to try again "
                "(%llu of %llu bytes)",
                static_cast<ull>((NowMs() - start) / 1000), got, ready.size(), refused, later.size(),
                static_cast<ull>(end.done), static_cast<ull>(end.total));
        }
        // Only files the servers do not have yet: each wait twice the last, up to 16 times.
        const std::uint64_t tooFull = shortage.Bytes(Room(s));
        GoIdle(tooFull);
        waits = ready.empty() && tooFull == 0 ? std::min(waits + 1, 4u) : 0;
        missing = std::move(later);
        if (passes > 0 && pass >= passes) return;
        if (!missing.empty()) SleepMs(static_cast<std::uint64_t>(s.retryMs) << waits);
    }
}

void StartDownloads(const Settings& s) {
    if (!s.on || !Owner()) {
        Log(LogLevel::Info, "[EVR.CDN] no downloads: %s", s.on ? "another game process has the folder" : "config.json \"cdn\": false");
        return;
    }
    std::thread([s] {
        ::setpriority(PRIO_PROCESS, static_cast<id_t>(::syscall(SYS_gettid)), 10);  // after the game
        try {
            Work(s);
        } catch (const std::exception& e) {
            SetPhase(Phase::Idle);
            Log(LogLevel::Warning, "[EVR.CDN] downloads stopped: out of memory or a bad file");
            (void)e;
        }
    }).detach();
}

void ReleaseForTests() {
    if (g_owner >= 0) ::close(g_owner);
    g_owner = -1;
    std::lock_guard<std::mutex> lock(g_wantedMutex);
    g_wantedNow.clear();
}

void SetProgressForTests(const Progress& p) {
    std::lock_guard<std::mutex> lock(g_progressMutex);
    g_progress = p;
}

}  // namespace evr::quest::cdn
