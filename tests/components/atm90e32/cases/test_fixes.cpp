// Upstream bugs the copy fixes, each against the datasheet (Atmel-46003).

#include <gtest/gtest.h>

#include "common.h"

namespace esphome::atm90e32::testing {
namespace {

// Register list, p. 38: IrmsN, the calculated neutral current, is DCH. D8H is not in the map.
TEST(RegisterMap, TheNeutralCurrentIsAtDCH) { EXPECT_EQ(ATM90E32_REGISTER_IRMSN, 0xDC); }

}  // namespace
}  // namespace esphome::atm90e32::testing
