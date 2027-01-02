// CGDrawData::Render without the tables it fills on the stack and never reads: less CPU work for each draw, the same picture. README.md.
#pragma once

#include <cstdint>
#include <string>

namespace evr::quest::leandraw {

/// Before features/fullview, whose hook on the same function then runs first.
void Install(void* lib, std::uint64_t bias, const std::string& root);

/// Echo's function, done again: for its test. SetForTest must have been called or Install must have worked.
void Render(void* draw, void* context, std::uint32_t view, std::uint32_t uniforms);
bool SetForTest(std::uint64_t bias);  // false: the code at `bias` is not the one this was read from

}  // namespace evr::quest::leandraw
