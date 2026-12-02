// Upstream bugs the copy fixes, each against the datasheet (Atmel-46003).

#include <gtest/gtest.h>

#include "common.h"

namespace esphome::atm90e32::testing {
namespace {

// Register list, p. 38: IrmsN, the calculated neutral current, is DCH. D8H is not in the map.
TEST(RegisterMap, TheNeutralCurrentIsAtDCH) { EXPECT_EQ(ATM90E32_REGISTER_IRMSN, 0xDC); }

// Register list, pp. 32-33: what 14H-2FH hold. Upstream named 14H-1DH after another chip's
// partial-measurement registers and left 1AH-2FH undefined.
TEST(RegisterMap, TheCompensationAndDcOffsetRegistersHaveTheDatasheetAddresses) {
  const struct {
    uint16_t constant;
    uint16_t address;
  } map[] = {
      {ATM90E32_REGISTER_IDCOFFSETA, 0x14},  {ATM90E32_REGISTER_IDCOFFSETB, 0x15},
      {ATM90E32_REGISTER_IDCOFFSETC, 0x16},  {ATM90E32_REGISTER_UDCOFFSETA, 0x17},
      {ATM90E32_REGISTER_UDCOFFSETB, 0x18},  {ATM90E32_REGISTER_UDCOFFSETC, 0x19},
      {ATM90E32_REGISTER_UGAINTAB, 0x1A},    {ATM90E32_REGISTER_UGAINTC, 0x1B},
      {ATM90E32_REGISTER_PHIFREQCOMP, 0x1C}, {ATM90E32_REGISTER_LOGIRMS0, 0x20},
      {ATM90E32_REGISTER_LOGIRMS1, 0x21},    {ATM90E32_REGISTER_F0, 0x22},
      {ATM90E32_REGISTER_T0, 0x23},          {ATM90E32_REGISTER_PHIAIRMS01, 0x24},
      {ATM90E32_REGISTER_PHIAIRMS2, 0x25},   {ATM90E32_REGISTER_GAINAIRMS01, 0x26},
      {ATM90E32_REGISTER_GAINAIRMS2, 0x27},  {ATM90E32_REGISTER_PHIBIRMS01, 0x28},
      {ATM90E32_REGISTER_PHIBIRMS2, 0x29},   {ATM90E32_REGISTER_GAINBIRMS01, 0x2A},
      {ATM90E32_REGISTER_GAINBIRMS2, 0x2B},  {ATM90E32_REGISTER_PHICIRMS01, 0x2C},
      {ATM90E32_REGISTER_PHICIRMS2, 0x2D},   {ATM90E32_REGISTER_GAINCIRMS01, 0x2E},
      {ATM90E32_REGISTER_GAINCIRMS2, 0x2F},
  };
  for (const auto &entry : map)
    EXPECT_EQ(entry.constant, entry.address);
}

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

// IPeakX, p. 71: peak = register * Igain / (1000 * 2^13), with the Igain in the chip. After a
// gain calibration that is not the YAML's gain_ct.
TEST(PeakCurrent, ScalesByTheCurrentGainInEffect) {
  Access access;
  access.component.set_ct_gain(0, 27961);    // YAML
  access.set_applied_gains(0, 7305, 48995);  // what a calibration restored and wrote
  access.chip.set(ATM90E32_REGISTER_IPEAKA, 1000);

  EXPECT_NEAR(access.peak_current(0), 1000.0f * 48995.0f / 8192000.0f, 1e-4);
}

}  // namespace
}  // namespace esphome::atm90e32::testing
