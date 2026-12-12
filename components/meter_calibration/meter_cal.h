#pragma once
// The meter.cal file of the JEEFS format (jethome-iot/jeefs, docs/format/meter-calibration-v1.md):
// steps 6-11 of its read procedure. Free of the I2C and the chip, so the host suite can feed it
// bytes directly.

#include <ArduinoJson.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "esphome/core/optional.h"

namespace esphome::meter_calibration {

static const char *const FILE_NAME = "meter.cal";
static constexpr size_t MAX_FILE_SIZE = 2048;
static constexpr int64_t FORMAT_VERSION = 1;
static const char *const CHIP = "atm90e32as";
static constexpr size_t PHASES = 3;
static constexpr uint8_t HEADER_VERSION_V4 = 4;

/// How a read ends. The first five are the format's; UNREADABLE is a part that stopped answering,
/// or no memory to read the file or to parse it.
enum class Outcome : uint8_t { OK, NO_RECORD, CORRUPT, UNSUPPORTED, FOREIGN, UNREADABLE };
const char *outcome_str(Outcome outcome);

template<typename T> using Triple = std::array<T, PHASES>;

/// A version 1 file as read. The optional groups are present only when the station calibrated them.
struct MeterCal {
  std::string board_model;
  std::string board_revision;
  std::string board_serial;
  std::string station_id;
  std::string ref_instrument_id;
  int64_t ref_voltage_mv{0};
  int64_t ref_current_ua{0};
  int64_t i_scale_ratio{0};
  int64_t timestamp_unix_s{0};
  int64_t operator_code{0};
  int line_freq_hz{0};
  bool line_verified{false};
  double ambient_temp_c{0};
  Triple<uint8_t> pga_gain{};  // 1, 2 or 4
  optional<Triple<uint16_t>> ugain;
  optional<Triple<uint16_t>> igain;
  optional<Triple<int16_t>> uoffset;
  optional<Triple<int16_t>> ioffset;
  optional<Triple<int16_t>> poffset;
  optional<Triple<int16_t>> qoffset;
  optional<Triple<int16_t>> pqgain;
  optional<Triple<int16_t>> phi_cycles;
  optional<uint32_t> plconst;
  optional<Triple<float>> err_pf1_pct;
  optional<Triple<float>> err_pf05l_pct;
  optional<Triple<float>> err_worst_pct;
};

/// Steps 6-10 over the file's bytes: OK fills @p out, anything else leaves it alone and says why in
/// @p reason. A heap the parser runs out of is UNREADABLE; @p allocator is the heap, ArduinoJson's
/// own when null.
Outcome parse_file(const uint8_t *data, size_t size, MeterCal &out, std::string &reason,
                   ArduinoJson::Allocator *allocator = nullptr);

/// Step 11: the record is this board's when the header is v4 and carries its serial, and, for a
/// reader built for one board model (@p board_model not empty), the record names that model.
Outcome check_board(const MeterCal &cal, uint8_t header_version, const std::string &header_serial,
                    const std::string &board_model, std::string &reason);

}  // namespace esphome::meter_calibration
