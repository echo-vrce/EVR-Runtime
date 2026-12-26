// What can be seen from where in the Christmas lobby with combat's rooms beside it (features/fullview README, 9), in the
// runtime itself: the released Christmas pack has only tables made without what pieces hide of each other.
#pragma once

#include <string>

namespace evr::quest::cdn {

/// The packs the tables were made with. With any other their numbers would mean other pieces.
inline constexpr const char* kSightChristmas = "9ccf463c4a2c53cd501c0c485f886fe4c5ef54ded30bbbec6b527e1db7d702b6";
inline constexpr const char* kSightCombat = "925b788c80eee776900873740741ce751579b6b819fffcdc8f4d2fea4314dba7";

/// The table `name` ("evr_sight.bin", "evr_sight_pieces.bin", "_movers", "_blocks"), unpacked; empty for any other name or a damaged one.
std::string OwnSight(const std::string& name);

}  // namespace evr::quest::cdn
