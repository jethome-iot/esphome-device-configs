// Upstream bugs the copy fixes, each against the datasheet (Atmel-46003).

#include <gtest/gtest.h>

#include "common.h"

namespace esphome::atm90e32::testing {
namespace {

// Register list, p. 38: IrmsN, the calculated neutral current, is DCH. D8H is not in the map.
TEST(RegisterMap, TheNeutralCurrentIsAtDCH) { EXPECT_EQ(ATM90E32_REGISTER_IRMSN, 0xDC); }

// MMode0, p. 56: 3P3W sets bit 8, and EnPB (bit 1) decides whether phase B counts into the
// all-phase sums. With two current transformers phase B has none, so it must not count.
TEST(Setup, TwoCurrentPhasesLeavePhaseBOutOfTheTotals) {
  Access access;
  access.component.set_line_freq(50);
  access.component.set_current_phases(2);

  access.configure_chip();

  const uint16_t mmode0 = access.chip.reg(ATM90E32_REGISTER_MMODE0);
  EXPECT_TRUE(mmode0 & (1 << 8)) << "3P3W";
  EXPECT_FALSE(mmode0 & (1 << 1)) << "EnPB";
  EXPECT_TRUE(mmode0 & (1 << 0)) << "EnPC";
  EXPECT_TRUE(mmode0 & (1 << 2)) << "EnPA";
}

TEST(Setup, ThreeCurrentPhasesCountEveryPhase) {
  Access access;
  access.component.set_line_freq(60);
  access.component.set_current_phases(3);

  access.configure_chip();

  EXPECT_EQ(access.chip.reg(ATM90E32_REGISTER_MMODE0), 0x1087);
}

}  // namespace
}  // namespace esphome::atm90e32::testing
