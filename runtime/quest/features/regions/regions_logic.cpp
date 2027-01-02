// Platform-free part of the regions feature (regions_logic.h). Port of regions_pc.cpp's AskAtlas and Worker logic.
#include "features/regions/regions_logic.h"

#include <algorithm>
#include <cctype>

#include <nlohmann/json.hpp>

namespace evr::quest::regions {

std::string Squash(const std::string& s) {
    std::string out;
    for (char c : s)
        if (std::isalnum(static_cast<unsigned char>(c)))
            out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool ReadRegions(const std::string& body, Live* live) {
    const nlohmann::json rows = nlohmann::json::parse(body, nullptr, false);
    if (!rows.is_array()) return false;
    struct Row {
        std::string code, label;
        int ping;
    };
    std::vector<Row> found;
    for (const auto& row : rows) {
        if (!row.is_object()) continue;
        try {
            const std::string code = row.value("code", "");
            const int total = row.value("total", 0);
            if (code.empty() || code == "default" || total <= 0) continue;
            const std::string label = evr_regions::RegionLabel(code, row.value("location", ""));
            if (!label.empty()) found.push_back(Row{code, label, row.value("ping_min_ms", 0)});
        } catch (const nlohmann::json::exception&) {
        }
    }
    std::stable_sort(found.begin(), found.end(), [](const Row& a, const Row& b) { return a.ping < b.ping; });
    Live next;
    for (const Row& row : found) {
        if (next.codes.count(Squash(row.label)) != 0) continue;  // two codes, one name: the closer one
        next.labels.push_back(row.label);
        next.codes[Squash(row.label)] = row.code;
    }
    next.labels.push_back(evr_regions::kAutoLabel);
    next.codes[Squash(evr_regions::kAutoLabel)] = "default";
    *live = std::move(next);
    return true;
}

std::string RegionsRequest(const std::string& guild) {
    nlohmann::json req{{"experience", "social"}};
    if (!guild.empty()) req["group_id"] = guild;
    return req.dump();
}

bool EditTable(const std::uint8_t* table, std::size_t size, const Live& live, std::vector<std::uint8_t>* out,
               std::vector<std::string>* written, std::map<std::string, std::string>* codes) {
    out->clear();
    if (table == nullptr || live.labels.empty()) return false;
    const evr_regions::Layout l = evr_regions::Parse(table, size);
    if (!l.ok || l.size != size) return false;
    const std::vector<evr_regions::Slot> slots = evr_regions::StockSlots(table, l);
    if (slots.empty()) return false;
    std::vector<std::uint8_t> next(table, table + size);
    const std::vector<std::string> w = evr_regions::Apply(next.data(), l, slots, live.labels);
    if (w.empty()) return false;
    std::map<std::string, std::string> c;
    for (const std::string& s : w)
        for (const std::string& label : live.labels)
            if (label.compare(0, s.size(), s) == 0) {
                const auto it = live.codes.find(Squash(label));
                if (it != live.codes.end()) c[Squash(s)] = it->second;
                break;
            }
    *out = std::move(next);
    *written = w;
    *codes = std::move(c);
    return true;
}

}  // namespace evr::quest::regions
