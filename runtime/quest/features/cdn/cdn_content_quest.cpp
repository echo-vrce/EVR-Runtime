// See cdn_content_quest.h.
#include "features/cdn/cdn_content_quest.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <set>

#include <dirent.h>

#include "cdn/cdn_catalog.h"
#include "cdn/quest_manifest.h"
#include "cosmetics/cosmetics_items.h"
#include "features/cdn/cdn_net.h"
#include "features/cdn/cdn_sight.h"
#include "features/maps/lobby_swap.h"
#include "platform/platform.h"

namespace evr::quest::cdn {
namespace {

using evr::Log;
using evr::LogLevel;
namespace fp = nevr_friends_package;

std::string Set(const std::string& dir, const std::string& hash) { return dir + "/manifests/" + hash; }

/// The installed manifests the packs change, each read once.
class Base {
public:
    explicit Base(std::string dataDir) : dir_(std::move(dataDir)) {}
    /// The set as laid so far; null (with why) when it is not installed or not readable.
    const evr_cdn::Layered* Get(const std::string& hash, std::string* why) {
        const auto it = sets_.find(hash);
        if (it != sets_.end()) return &it->second;
        evr_cdn::Bytes m;
        evr_cdn::Layered l;
        const std::string file = Set(dir_, hash);
        if (!IsFile(file)) return *why = "manifest " + hash + " is not installed", nullptr;
        if (!evr_cdn::OpenManifestFile(evr::ReadFile(file), &m) || !evr_cdn::StartFrom(m, &l))
            return *why = "the installed manifest " + hash + " cannot be read", nullptr;
        return &(sets_[hash] = std::move(l));
    }
    void Put(const std::string& hash, evr_cdn::Layered l) { sets_[hash] = std::move(l); }
    std::string Sha(const std::string& hash) { return HashFile(Set(dir_, hash)); }
    const std::map<std::string, evr_cdn::Layered>& sets() const { return sets_; }
    void Drop(const std::string& hash) { sets_.erase(hash); }

private:
    std::string dir_;
    std::map<std::string, evr_cdn::Layered> sets_;
};

/// A set on disk: its manifest and its package files, all there with the size the manifest gives.
bool ReadSet(const std::string& dir, const std::string& hash, const std::map<std::uint32_t, std::string>& members,
             evr_cdn::Bytes* manifest, std::map<std::uint32_t, std::string>* files, std::string* why) {
    if (!evr_cdn::OpenManifestFile(evr::ReadFile(dir + "/" + evr_cdn::kAndroidData + "manifests/" + hash), manifest))
        return *why = "its manifest " + hash + " cannot be read", false;
    for (const auto& [n, member] : members) {
        std::uint64_t want = 0, have = 0;
        const std::string file = dir + "/" + member;
        if (!evr_cdn::PackageSize(*manifest, n, &want) || !IsFile(file, &have) || have != want)
            return *why = member + " is missing or not whole", false;
        (*files)[n] = file;
    }
    return true;
}

std::vector<std::string> SetMembers(const std::string& dir) {
    std::vector<std::string> out;
    for (const char* sub : {"manifests/", "packages/"}) {
        const std::string rel = std::string(evr_cdn::kAndroidData) + sub;
        if (DIR* d = ::opendir((dir + "/" + rel).c_str())) {
            while (const dirent* e = ::readdir(d))
                if (evr_cdn::IsPackMember(rel + e->d_name)) out.push_back(rel + e->d_name);
            ::closedir(d);
        }
    }
    return out;
}

/// The model sets of a cosmetics pack, each a whole set of its own, over the stock set. True: the release chassis are among them.
bool AddModels(const Pack& p, Base* base) {
    bool chassis = false;
    for (const auto& [hash, members] : evr_cdn::PackagesOf(SetMembers(p.dir))) {
        std::string why;
        evr_cdn::Bytes manifest;
        std::map<std::uint32_t, std::string> files;
        const evr_cdn::Layered* stock = base->Get(kStockSet, &why);
        evr_cdn::Layered next;
        const bool ok = stock != nullptr && ReadSet(p.dir, hash, members, &manifest, &files, &why) &&
                        (next = *stock, evr_cdn::LayOver(&next, manifest, files, &why));
        if (ok) base->Put(kStockSet, std::move(next));
        Log(ok ? LogLevel::Info : LogLevel::Warning, "[EVR.CDN] %s: model set %s %s%s", p.path.c_str(), hash.c_str(),
            ok ? "in use" : "left off: ", why.c_str());
        chassis |= ok && std::strtoull(hash.c_str(), nullptr, 16) == evr_cosmetics::kChassisSet;
    }
    return chassis;
}

/// The texture names of the posters and cosmetics packs that the game's data does not list, plus evr_lobby_poster: a
/// set of placeholders under them, so the game can ask for them (cdn_catalog.h "The names set"). A name the game
/// already has stays its own: the resource registry serves the CDN's bytes for it.
void AddNames(const std::vector<Pack>& packs, const std::string& servedDir, Base* base, InUse* u) {
    evr_cdn::Index idx;
    for (const Pack& p : packs) {
        if (!p.content.empty()) continue;
        const nlohmann::json j = nlohmann::json::parse(evr::ReadFile(p.dir + "/" + evr_cdn::kPackIndex), nullptr, false);
        evr_cdn::Index one;
        std::string error;
        if (j.is_object() && evr_cdn::ParseEntries(j, &one, &error))
            idx.entries.insert(idx.entries.end(), one.entries.begin(), one.entries.end());
    }
    std::string why;
    const evr_cdn::Layered* stock = base->Get(kStockSet, &why);
    fp::PackageSet set;
    if (stock != nullptr) {
        std::set<std::uint64_t> has;
        evr_combat::RawManifest r;
        if (evr_combat::ReadRawManifest(stock->repacked, &r))
            for (std::size_t i = 0; i < r.resources; ++i)
                if (evr_combat::merge_detail::Get<std::uint64_t>(r.res + 32 * i) == fp::kAndroid.descriptor_type)
                    has.insert(evr_combat::merge_detail::Get<std::uint64_t>(r.res + 32 * i + 8));
        for (std::uint64_t n : evr_cdn::TextureNames(idx, fp::kAndroid, "quest"))
            if (has.count(n) == 0) u->names.push_back(n);
        if (u->names.empty()) return;
        const std::string file = servedDir + "/names_0";
        evr_cdn::Bytes manifest;
        evr_cdn::Layered next = *stock;
        why = "it cannot be built or written";
        if (evr_cdn::BuildNamesSet(u->names, fp::kAndroid, &set) &&
            evr_cdn::OpenManifestFile(std::string(set.manifest.begin(), set.manifest.end()), &manifest) &&
            evr::WriteFileAtomic(file, std::string(set.package.begin(), set.package.end())) &&
            evr_cdn::LayOver(&next, manifest, {{0, file}}, &why)) {
            base->Put(kStockSet, std::move(next));
            Log(LogLevel::Info, "[EVR.CDN] names: %zu new textures (evr_lobby_poster included)", u->names.size());
            return;
        }
        u->names.clear();
    }
    Log(LogLevel::Warning, "[EVR.CDN] names of new textures left off: %s", why.c_str());
}

/// The FRIENDS panel's pictures: one placeholder texture per avatar slot, made here (friends_package.h).
bool AddFriendsPictures(const std::string& servedDir, Base* base) {
    std::string why;
    const evr_cdn::Layered* stock = base->Get(kStockSet, &why);
    if (stock != nullptr) {
        fp::PackageSet set;
        evr_cdn::Bytes manifest;
        evr_cdn::Layered next = *stock;
        const std::string file = servedDir + "/friends_0";
        why = "they cannot be built or written";
        if (fp::BuildFriendsPictures(fp::kAndroid, nevr_friends_canvas::kPictureRows, nevr_friends_canvas::kSlots, &set) &&
            evr_cdn::OpenManifestFile(std::string(set.manifest.begin(), set.manifest.end()), &manifest) &&
            evr::WriteFileAtomic(file, std::string(set.package.begin(), set.package.end())) &&
            evr_cdn::LayOver(&next, manifest, {{0, file}}, &why)) {
            base->Put(kStockSet, std::move(next));
            return true;
        }
    }
    Log(LogLevel::Warning, "[EVR.CDN] the friends panel's pictures left off: %s", why.c_str());
    return false;
}

/// A pack that is right and in season: its pack.json, every file there with its size.
bool CheckContent(const Pack& p, int month, int day, evr_cdn::Content* out, std::string* why) {
    evr_cdn::Content c;
    if (!evr_cdn::ParseContent(evr::ReadFile(p.dir + "/" + evr_cdn::kContentIndex), &c, why) || c.id != p.content)
        return *why = "pack.json: " + *why, false;
    if (!evr_cdn::InSeason(c.season, month, day)) return *why = "out of season", false;
    for (const auto& [name, f] : c.files) {
        std::uint64_t size = 0;
        if (!IsFile(p.dir + "/" + name, &size) || size != f.size) return *why = name + " is missing or not whole", false;
    }
    *out = std::move(c);
    return true;
}

/// `used`: the ids of every content pack that is in use, for "with".
bool AddContent(const Pack& p, const evr_cdn::Content& c, const std::set<std::string>& used, Base* base, InUse* u,
                std::string* why) {
    std::vector<std::string> members;
    for (const auto& [name, f] : c.files) members.push_back(name);
    std::map<std::string, evr_cdn::Layered> next;
    std::map<std::string, std::string> whole;
    const auto sets = evr_cdn::PackagesOf(members);
    const auto lay = [&](const std::string& onto, const std::string& hash, const std::map<std::uint32_t, std::string>& packages) {
        evr_cdn::Bytes manifest;
        std::map<std::uint32_t, std::string> files;
        const auto so_far = next.find(onto);
        const evr_cdn::Layered* under = so_far != next.end() ? &so_far->second : base->Get(onto, why);
        if (under == nullptr || !ReadSet(p.dir, hash, packages, &manifest, &files, why)) return false;
        const bool lobbyStays = p.part == Part::kNoLobby && onto == kStockSet;  // its walls, its collision, no openings
        if ((p.part == Part::kEffects || lobbyStays) &&
            !evr_cdn::KeepOnlyNew(under->repacked, &manifest, lobbyStays ? &maps::kLobbyLowspec : nullptr)) return *why = "its manifest has an unknown layout", false;
        evr_cdn::Layered l = *under;
        const std::size_t added = l.added, replaced = l.replaced;
        if (!evr_cdn::LayOver(&l, manifest, files, why)) return false;
        const auto built = c.base.find(hash);
        Log(LogLevel::Info, "[EVR.CDN] %s: %s: %zu resources added, %zu replaced, %zu packages%s", p.path.c_str(), hash.c_str(),
            l.added - added, l.replaced - replaced, files.size(),
            built == c.base.end() || base->Sha(hash) == built->second ? "" : " (over installed data that is not the one it was built on)");
        next[onto] = std::move(l);
        return true;
    };
    for (const auto& [hash, packages] : sets) {
        if (c.Conditional(hash)) continue;
        if (c.base.count(hash) != 0) {
            if (!lay(hash, hash, packages)) return false;
            continue;
        }
        evr_cdn::Bytes manifest;
        std::map<std::uint32_t, std::string> files;
        if (!ReadSet(p.dir, hash, packages, &manifest, &files, why)) return false;
        // A set of its own: as it is, so the md5s Ducky's season table holds still match.
        whole["manifests/" + hash] = p.dir + "/" + evr_cdn::kAndroidData + "manifests/" + hash;
        for (const auto& [n, file] : files) whole["packages/" + hash + "_" + std::to_string(n)] = file;
    }
    for (const auto& [other, hashes] : c.with)
        for (const std::string& hash : hashes)
            if (used.count(other) != 0 && !lay(kStockSet, hash, sets.at(hash))) return false;
    for (auto& [hash, l] : next) base->Put(hash, std::move(l));
    for (auto& [key, file] : whole) u->data[key] = file;
    for (const auto& [name, f] : c.files) {
        if (name.rfind("afk/", 0) != 0) continue;
        if (name != std::string("afk/season.") + kChristmasId) {
            u->side[name.substr(4)] = p.dir + "/" + name;
            continue;
        }
        // The marker would make the combat layer mount a Christmas package of its own, on every server. The words it
        // stands for only allow effects that the Christmas lobby's data asks for and no other level does (afk_pfx).
        for (const char* word : {"xmassnow.on", "xmasfx.on", "xmasfx29.on", "xmasfx29c.on"}) u->side[word] = p.dir + "/" + name;
    }
    return true;
}

std::string Day(int d) {  // 1201 -> "12-01"; 0 (always) -> ""
    char b[16] = {};
    if (d != 0) std::snprintf(b, sizeof b, "%02d-%02d", d / 100 % 100, d % 100);
    return b;
}

/// Lays the Christmas pack `p` over everything else, dormant. False: `base` and `u` are as they were.
bool AddChristmas(const Pack& p, const evr_cdn::Content& c, const std::set<std::string>& used, Base* base, InUse* u,
                  evr_cdn::Bytes* dormant, std::string* why) {
    const evr_cdn::Layered* below = base->Get(kStockSet, why);
    if (below == nullptr) return false;
    const evr_cdn::Layered was = *below;
    Base trial = *base;
    InUse next = *u;
    if (!AddContent(p, c, used, &trial, &next, why)) return false;
    for (const auto& [hash, l] : trial.sets())
        if (hash != kStockSet && base->sets().count(hash) == 0) return *why = "it changes another set than the game's own", false;
    evr_cdn::Bytes without, with;
    maps::Plan plan;
    const evr_cdn::Layered& now = trial.sets().at(kStockSet);
    if (!evr_cdn::ToQuest(was.repacked, was.ends, &without) || !evr_cdn::ToQuest(now.repacked, now.ends, &with) ||
        !maps::PlanLobby(without, with, dormant, &plan, why))
        return *why = "no lobby to switch: " + *why, false;
    next.christmas = {maps::PlanBytes(plan), p.sha256, Day(c.season.from), Day(c.season.to)};
    *base = std::move(trial);
    *u = std::move(next);
    Log(LogLevel::Info, "[EVR.CDN] %s: %zu entries wait for a server that hosts the Christmas lobby", p.path.c_str(), plan.size());
    return true;
}

/// Which of the Christmas lobby's pieces can be seen from where (features/fullview) depends on combat's rooms, whose walls are
/// there only with all of combat's content. Its tables for that take the place of the others, each by itself.
void UseCombatSight(std::map<std::string, std::string>* side) {
    int n = 0;
    for (const char* rest : {".bin", "_movers.bin", "_blocks.bin", "_pieces.bin"}) {
        const auto it = side->find(std::string("evr_sight_combat") + rest);
        if (it != side->end()) (*side)[std::string("evr_sight") + rest] = it->second, ++n;
    }
    if (n != 0) Log(LogLevel::Info, "[EVR.CDN] the Christmas lobby as seen with combat's rooms: %d of 4 tables", n);
}

}  // namespace

InUse BuildInUse(const std::vector<Pack>& packs, const std::string& dataDir, const std::string& servedDir, int month, int day,
                 bool friends) {
    InUse u;
    Base base(dataDir);
    if (!MakeFolders(servedDir)) Log(LogLevel::Warning, "[EVR.CDN] no folder for the merged manifest");
    AddNames(packs, servedDir, &base, &u);
    if (friends) u.friends = AddFriendsPictures(servedDir, &base);
    for (const Pack& p : packs) {
        if (!p.content.empty()) continue;
        u.chassis |= AddModels(p, &base);
        u.packs.push_back({p.path, {}, p.sha256, p.dir});
        Log(LogLevel::Info, "[EVR.CDN] pack %s in use", p.path.c_str());
    }
    std::vector<std::pair<Pack, evr_cdn::Content>> content;
    std::set<std::string> used;
    for (const Pack& p : packs) {
        if (p.content.empty()) continue;
        std::string why;
        evr_cdn::Content c;
        if (CheckContent(p, month, day, &c, &why)) {
            if (p.part == Part::kAll) used.insert(c.id);  // the Christmas lobby's wall to the combat wing stays closed
            content.emplace_back(p, std::move(c));
        } else {
            Log(why == "out of season" ? LogLevel::Info : LogLevel::Warning, "[EVR.CDN] content pack %s left off: %s", p.path.c_str(),
                why.c_str());
        }
    }
    std::stable_sort(content.begin(), content.end(), [](const auto& a, const auto& b) {
        const bool last = a.first.content == kChristmasId, other = b.first.content == kChristmasId;
        return last != other ? other : a.second.order < b.second.order;
    });
    evr_cdn::Bytes dormant;
    for (const auto& [p, c] : content) {
        std::string why;
        const bool ok = p.content == kChristmasId ? AddChristmas(p, c, used, &base, &u, &dormant, &why)
                                                 : AddContent(p, c, used, &base, &u, &why);
        if (ok) u.packs.push_back({p.path, p.content, p.sha256, p.dir});
        else used.erase(c.id);
        Log(ok ? LogLevel::Info : LogLevel::Warning, "[EVR.CDN] content pack %s %s%s", p.path.c_str(),
            !ok ? "left off: " : p.part == Part::kEffects ? "in use for the Christmas lobby's snow only (EchoCombat is off)"
                : p.part == Part::kNoLobby ? "in use, without the lobby's Combat section" : "in use",
            why.c_str());
    }
    if (used.count("combat") != 0) {
        UseCombatSight(&u.side);
        const auto has = [&u](const char* id, const char* sha) {
            return std::any_of(u.packs.begin(), u.packs.end(), [&](const UsedPack& p) { return p.id == id && p.sha256 == sha; });
        };
        u.ownSight = has("combat", kSightCombat) && has(kChristmasId, kSightChristmas);
        if (u.ownSight) Log(LogLevel::Info, "[EVR.CDN] what can be seen of the Christmas lobby: the runtime's own tables");
    }
    for (const auto& [hash, l] : base.sets()) {
        if (l.files.empty()) continue;
        evr_cdn::Bytes m;
        const std::string file = Set(servedDir, hash);
        const bool waits = hash == kStockSet && !dormant.empty();
        if (waits) m = dormant;
        if ((!waits && !evr_cdn::ToQuest(l.repacked, l.ends, &m)) || !MakeFolders(servedDir + "/manifests") ||
            !evr::WriteFileAtomic(file, evr_cdn::MakeManifestFile(m))) {
            // Half a set is worse than none: scripts and side files go with the data they were made for.
            Log(LogLevel::Warning, "[EVR.CDN] the merged manifest %s cannot be written: no pack's data is used", hash.c_str());
            return InUse{};
        }
        u.data["manifests/" + hash] = file;
        for (const auto& [n, from] : l.files) u.data["packages/" + hash + "_" + std::to_string(n)] = from;
    }
    return u;
}

}  // namespace evr::quest::cdn
