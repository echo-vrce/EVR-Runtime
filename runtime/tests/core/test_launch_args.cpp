#include <gtest/gtest.h>

#include "evr/launch_args.h"

TEST(LaunchArgs, FindsAWholeArgumentInAnyCase) {
  const wchar_t* line = L"\"C:\\Echo VR\\echovr.exe\" -server -Headless -noovr -timestep \"120-180\"";
  EXPECT_TRUE(evr::HasArg(line, L"-server"));
  EXPECT_TRUE(evr::HasArg(line, L"-headless"));
  EXPECT_FALSE(evr::HasArg(line, L"-serv"));
  EXPECT_FALSE(evr::HasArg(line, L"-autoupdate"));
}

TEST(LaunchArgs, TheProgramItselfIsNoSwitch) {
  EXPECT_FALSE(evr::HasArg(L"-server", L"-server"));
  EXPECT_FALSE(evr::HasArg(L"C:\\-server\\echovr.exe -serverregion eu", L"-server"));
}
