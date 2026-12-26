#include "features/cdn/cdn_sight.h"

#include <zstd.h>

extern "C" {
#define EVR_TABLE(n) extern const char evr_sight_##n[], evr_sight_##n##_end[]
EVR_TABLE(wall);
EVR_TABLE(pieces);
EVR_TABLE(movers);
EVR_TABLE(blocks);
#undef EVR_TABLE
}

namespace evr::quest::cdn {

std::string OwnSight(const std::string& name) {
    const struct {
        const char *name, *from, *to;
    } tables[] = {{"evr_sight.bin", evr_sight_wall, evr_sight_wall_end},
                  {"evr_sight_pieces.bin", evr_sight_pieces, evr_sight_pieces_end},
                  {"evr_sight_movers.bin", evr_sight_movers, evr_sight_movers_end},
                  {"evr_sight_blocks.bin", evr_sight_blocks, evr_sight_blocks_end}};
    for (const auto& t : tables) {
        if (name != t.name) continue;
        const std::size_t packed = static_cast<std::size_t>(t.to - t.from);
        const unsigned long long size = ZSTD_getFrameContentSize(t.from, packed);
        if (size == ZSTD_CONTENTSIZE_ERROR || size == ZSTD_CONTENTSIZE_UNKNOWN || size > (64u << 20)) return {};
        std::string out(static_cast<std::size_t>(size), '\0');
        const std::size_t n = ZSTD_decompress(&out[0], out.size(), t.from, packed);
        return ZSTD_isError(n) || n != out.size() ? std::string() : out;
    }
    return {};
}

}  // namespace evr::quest::cdn
