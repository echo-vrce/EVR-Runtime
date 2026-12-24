// A game with loaded spaces and their actors, laid out as libr15's (offsets: actors_quest.h). For tests.
#pragma once

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <utility>
#include <vector>

#include "features/actors/actors_quest.h"

namespace fake {
namespace a = evr::quest::actors;
using u64 = std::uint64_t;

template <typename T>
inline void Put(std::vector<std::uint8_t>* b, std::size_t at, T v) { std::memcpy(b->data() + at, &v, sizeof v); }
template <typename T>
inline u64 At(const T& v) { return reinterpret_cast<u64>(v.data()); }

struct Space {
    std::vector<u64> names;
    std::vector<std::uint8_t> table = std::vector<std::uint8_t>(0x200), space = std::vector<std::uint8_t>(0x1000);
    explicit Space(std::vector<u64> n, u64 id) : names(std::move(n)) {
        Put(&table, a::kNames, At(names));
        Put(&table, a::kCount - 8, u64{9999});  // the capacity, not the count
        Put(&table, a::kCount, u64{names.size()});
        Put(&space, a::kActorTable, At(table));
        Put(&space, a::kSpaceId, id);
    }
    u64 at() const { return At(space); }
};
struct Game {
    std::vector<u64> list;
    std::vector<std::uint8_t> game = std::vector<std::uint8_t>(0x2000);
    explicit Game(std::initializer_list<const Space*> spaces) {
        for (const Space* s : spaces) list.insert(list.end(), {7, s->at()});
        Put(&game, a::kSpaces, At(list));
        Put(&game, a::kSpaceCount, u64{spaces.size()});
    }
};

}  // namespace fake
