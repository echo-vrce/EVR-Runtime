#include <gtest/gtest.h>

#include <string>

#include "menu/build_line.h"

namespace bl = evr_build_line;

namespace {
std::string Line(const std::string& channel) {
  std::string line;
  const std::pair<std::uint64_t, const char*> stock[] = {
      {bl::kPublisher, "echovrce"}, {bl::kDate, "2023-04-04T17:47:47Z"}, {bl::kBuild, "631547"}};
  for (const auto& [item, text] : stock) line += std::string(bl::Text(item, text, "0.11.16", [&] { return channel; })) + "|";
  return line;
}
}  // namespace

TEST(BuildLine, SaysOurBuildAndChannel) {
  EXPECT_EQ(Line("beta"), "BETA|EVR-Runtime build|0.11.16|");
  EXPECT_EQ(Line("testing123"), "TESTING123|EVR-Runtime build|0.11.16|");
  EXPECT_EQ(Line("stable"), "RELEASE|EVR-Runtime build|0.11.16|");
  EXPECT_EQ(Line(""), "|EVR-Runtime build|0.11.16|");  // never a guess
}

TEST(BuildLine, OtherTextsStayAndTheChannelIsNotAskedFor) {
  const auto never = []() -> std::string { ADD_FAILURE(); return ""; };
  EXPECT_EQ(bl::Text(0xd51a85db5e5629edULL, "0 players in 0 matches", "0.11.16", never), nullptr);  // SERVER STATUS
  for (std::uint64_t item : {bl::kPublisher, bl::kDate, bl::kBuild}) {
    EXPECT_EQ(bl::Text(item, "", "0.11.16", never), nullptr);  // the script clears the line
    EXPECT_EQ(bl::Text(item, nullptr, "0.11.16", never), nullptr);
  }
}
