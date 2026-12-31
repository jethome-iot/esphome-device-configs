// The field helpers: bounded-string extraction and MAC formatting.

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <string>

#include "jeefs_vectors.h"

namespace esphome::jethome_board_info::testing {
namespace {

const char *field_at(const std::array<uint8_t, 256> &raw, size_t off) {
  return reinterpret_cast<const char *>(raw.data() + off);
}

TEST(JeefsFields, FieldToStringStopsAtTheTerminator) {
  EXPECT_EQ(field_to_string(field_at(V4_HEADER_MINIMAL, HDR_OFF_BOARDNAME), 32), "JetHub-D2");
  EXPECT_EQ(field_to_string(field_at(V4_HEADER_MINIMAL, HDR_OFF_BOARDVERSION), 32), "2.1");
  EXPECT_EQ(field_to_string(field_at(V4_HEADER_MINIMAL, HDR_OFF_BOARD_SERIAL), 32), "BS-2026-00001");
  EXPECT_EQ(field_to_string(field_at(DEVID_RECORD_V1, REC_OFF_DEVICE_SERIAL), 32), "DSN-2026-000042");
  EXPECT_EQ(field_to_string(field_at(DEVID_RECORD_V1, REC_OFF_HW_REVISION), 16), "1.2a");
}

// A bounded string may fill its field with no NUL, which is why the length is capped, not searched.
TEST(JeefsFields, FieldToStringReadsAFullFieldWithNoTerminator) {
  const std::string board_serial = field_to_string(field_at(V4_HEADER_MAXLEN, HDR_OFF_BOARD_SERIAL), 32);
  EXPECT_EQ(board_serial, "BSERIAL-901234567890123456789012");
  EXPECT_EQ(board_serial.size(), 32u);
  EXPECT_EQ(field_to_string(field_at(V4_HEADER_MAXLEN, HDR_OFF_USID), 32), "USID-678901234567890123456789012");
  EXPECT_EQ(field_to_string(field_at(V4_HEADER_MAXLEN, HDR_OFF_CPUID), 32), "CPUID-78901234567890123456789012");
  EXPECT_EQ(field_to_string(field_at(V4_HEADER_MAXLEN, HDR_OFF_BOARDNAME), 32).size(), 31u);
}

TEST(JeefsFields, FieldToStringOnAnEmptyFieldIsAnEmptyString) {
  const std::array<char, 32> zeros{};
  EXPECT_EQ(field_to_string(zeros.data(), zeros.size()), "");
  EXPECT_EQ(field_to_string(field_at(V4_HEADER_MINIMAL, HDR_OFF_SIGNATURE), 64), "");
}

TEST(JeefsFields, FieldToStringIgnoresWhateverFollowsAnEmbeddedZero) {
  std::array<char, 32> field{};
  memcpy(field.data(), "abc\0\0xyz", 8);
  EXPECT_EQ(field_to_string(field.data(), field.size()), "abc");
  EXPECT_EQ(field_to_string(field.data(), 2), "ab");
  EXPECT_EQ(field_to_string(field.data(), 0), "");
}

TEST(JeefsFields, FormatMacIsUppercaseAndZeroPadded) {
  const std::array<uint8_t, 6> mac{0x00, 0x0A, 0x0B, 0xC0, 0x01, 0xFF};
  EXPECT_EQ(format_mac(mac.data()), "00:0A:0B:C0:01:FF");
  EXPECT_EQ(format_mac_plain(mac.data()), "000A0BC001FF");
}

TEST(JeefsFields, FormatMacMatchesTheUpstreamVectors) {
  EXPECT_EQ(format_mac(V4_HEADER_MINIMAL.data() + HDR_OFF_MAC), "F0:57:8D:10:20:30");
  EXPECT_EQ(format_mac_plain(V4_HEADER_MINIMAL.data() + HDR_OFF_MAC), "F0578D102030");
  EXPECT_EQ(format_mac(V4_HEADER_MAXLEN.data() + HDR_OFF_MAC), "F0:57:8D:AA:BB:CC");
  EXPECT_EQ(format_mac_plain(V3_HEADER_SIGNED.data() + HDR_OFF_MAC), "F0578DAABBCC");
}

TEST(JeefsFields, FormatMacHandlesTheAllZeroAndAllOnesMacs) {
  const std::array<uint8_t, 6> zeros{};
  std::array<uint8_t, 6> ones{};
  ones.fill(0xFF);
  EXPECT_EQ(format_mac(zeros.data()), "00:00:00:00:00:00");
  EXPECT_EQ(format_mac_plain(zeros.data()), "000000000000");
  EXPECT_EQ(format_mac(ones.data()), "FF:FF:FF:FF:FF:FF");
  EXPECT_EQ(format_mac_plain(ones.data()), "FFFFFFFFFFFF");
}

TEST(JeefsFields, FormatMacProducesFixedWidthOutput) {
  const std::array<uint8_t, 6> mac{0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  EXPECT_EQ(format_mac(mac.data()).size(), 17u);
  EXPECT_EQ(format_mac_plain(mac.data()).size(), 12u);
}

}  // namespace
}  // namespace esphome::jethome_board_info::testing
