#include <gtest/gtest.h>
#include <string>
#include "esphome/components/automations/quoted.h"

namespace esphome::automations::testing {

static const std::string ELLIPSIS = "…";

TEST(Quoted, AShortTextIsQuotedWhole) {
  EXPECT_EQ(quoted("attic"), "\"attic\"");
  EXPECT_EQ(quoted(""), "\"\"");
  EXPECT_EQ(quoted(std::string(64, 'a')), "\"" + std::string(64, 'a') + "\"");
}

TEST(Quoted, ALongerTextIsCutAndSaysSo) {
  EXPECT_EQ(quoted(std::string(65, 'a')), "\"" + std::string(64, 'a') + ELLIPSIS + "\"");
  EXPECT_EQ(quoted(std::string(16000, 'a')), "\"" + std::string(64, 'a') + ELLIPSIS + "\"");
}

// A cut never lands inside a character: the one it would split is left out whole.
TEST(Quoted, ACutKeepsWholeCharacters) {
  const std::string text = std::string(63, 'a') + "ж" + "bbb";  // ж: two bytes at 63 and 64
  EXPECT_EQ(quoted(text), "\"" + std::string(63, 'a') + ELLIPSIS + "\"");
  const std::string four = std::string(62, 'a') + "\U0001F600" + "b";  // four bytes from 62
  EXPECT_EQ(quoted(four), "\"" + std::string(62, 'a') + ELLIPSIS + "\"");
}

}  // namespace esphome::automations::testing
