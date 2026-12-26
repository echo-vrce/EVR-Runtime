// features/profiler/draw_census.h: what one frame draws, by model. One frame every two seconds is written down: which meshes the
// game hands to its renderer and how long each of its draw calls takes the thread that makes it. Between two such frames each
// call costs one load. The lines are W and w in frames.log (README.md).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace evr::quest::profiler::census {

/// A stretch of memory with the draw data of one mesh. A mesh has several.
struct Range {
    std::uint64_t from = 0, to = 0;  // [from, to)
    std::uint64_t mesh = 0;
    std::uint64_t scene = 0;         // the scene it is drawn for, 0: one of many copies (an instanced model)
    std::uint64_t name = 0;          // the scene's resource; of a copy: the first word of the mesh's data
    std::uint32_t index = 0;         // the mesh's number in its scene
    char kind = '?';                 // L level, A a model that moves, I copies
    float at[3] = {};                // the mesh's middle, as its data has it (L: in the level)
};
struct Draw {
    std::uint64_t data = 0;
    std::uint32_t ns = 0;
};

struct Sum {
    std::uint32_t draws = 0;
    std::uint64_t ns = 0;
    std::set<std::uint64_t> scenes, meshes;
    const Range* first = nullptr;
};

inline std::string Report(double at, std::vector<Range> ranges, const std::vector<Draw>& draws, unsigned lost, std::size_t most = 64) {
    if (draws.empty()) return {};
    std::sort(ranges.begin(), ranges.end(), [](const Range& a, const Range& b) { return a.from < b.from; });
    std::map<std::pair<char, std::uint64_t>, Sum> models;
    std::map<std::uint64_t, Sum> level;  // the level is one model: its meshes one by one
    Sum all, none;
    const auto add = [](Sum* s, const Draw& d, const Range* r) {
        ++s->draws, s->ns += d.ns;
        if (r == nullptr) return;
        if (s->first == nullptr) s->first = r;
        s->scenes.insert(r->scene), s->meshes.insert(r->mesh);
    };
    for (const Draw& d : draws) {
        auto it = std::upper_bound(ranges.begin(), ranges.end(), d.data, [](std::uint64_t v, const Range& r) { return v < r.from; });
        const Range* r = it != ranges.begin() && d.data < std::prev(it)->to ? &*std::prev(it) : nullptr;
        add(&all, d, r);
        if (r == nullptr) { add(&none, d, nullptr); continue; }
        add(&models[{r->kind, r->name}], d, r);
        if (r->kind == 'L') add(&level[r->mesh], d, r);
    }
    std::string out;
    char b[224];
    const auto us = [](const Sum& s) { return static_cast<unsigned long long>(s.ns / 1000); };
    std::snprintf(b, sizeof b, "W t=%.1f draws=%u us=%llu meshes=%zu unknown=%u unknownus=%llu lost=%u\n", at, all.draws, us(all), all.meshes.size(),
                  none.draws, us(none), lost);
    out += b;
    const auto top = [&](const auto& m, const auto& say) {
        std::vector<const Sum*> v;
        for (const auto& [key, s] : m) v.push_back(&s);
        std::sort(v.begin(), v.end(), [](const Sum* a, const Sum* b) { return a->ns > b->ns; });
        for (std::size_t i = 0; i < v.size() && i < most; ++i) say(*v[i]), out += b;
    };
    top(models, [&](const Sum& s) {
        std::snprintf(b, sizeof b, "w %c %016llx draws=%u us=%llu meshes=%zu copies=%zu\n", s.first->kind, static_cast<unsigned long long>(s.first->name), s.draws,
                      us(s), s.meshes.size(), s.scenes.size());
    });
    top(level, [&](const Sum& s) {
        std::snprintf(b, sizeof b, "w l %u draws=%u us=%llu at=%.1f,%.1f,%.1f\n", s.first->index, s.draws, us(s), static_cast<double>(s.first->at[0]),
                      static_cast<double>(s.first->at[1]), static_cast<double>(s.first->at[2]));
    });
    return out;
}

/// Hooks the calls the game makes through its import table; off, with a line in the log, when one is missing.
void Install(void* libr15);
/// The game thread, at the start of each pass.
void OnPass(std::uint64_t nowNs);
/// The profiler's thread: the lines of the frame written down last, once; "" if there is none.
std::string Take(double at);

}  // namespace evr::quest::profiler::census
