#pragma once

#include <array>
#include <cstdint>

#include "esphome/components/config_json/settings_base_json.h"
#include "esphome/core/optional.h"

namespace esphome::meter_settings {

static constexpr uint8_t PHASES = 3;
/// The most turns a transformer may have; a calibration measures fractions, so turns are a float.
static constexpr float MAX_TURNS = 100000.0f;
/// The automatic PGA, as atm90e32's PGA_AUTO; codes 0-2 are 1X, 2X and 4X.
static constexpr uint8_t PGA_AUTO = 0xFF;

/// What the user changed on one phase's transformer; a field left empty takes the YAML value.
struct PhaseRecord {
  optional<float> turns;
  optional<float> phase_shift;  // degrees
  optional<uint8_t> pga;        // a code 0-2, or PGA_AUTO

  bool empty() const { return !this->turns.has_value() && !this->phase_shift.has_value() && !this->pga.has_value(); }
  bool operator==(const PhaseRecord &other) const {
    return this->turns == other.turns && this->phase_shift == other.phase_shift && this->pga == other.pga;
  }
};

/// Above 0 and at most MAX_TURNS.
bool valid_turns(float turns);
/// Finite; the meter decides how far the chip can shift the phase.
bool valid_phase_shift(float degrees);
/// "auto", "1x", "2x" or "4x"; nullptr for any other value.
const char *pga_name(uint8_t pga);
/// One of pga_name()'s answers, in any case.
bool parse_pga(const char *text, uint8_t &pga);
/// "A", "B" or "C", in any case, as 0-2.
bool parse_phase(const char *text, uint8_t &phase);
inline char phase_letter(uint8_t phase) { return static_cast<char>('A' + phase); }

/// meter.json: {"version": 1, "records": [{"phase": "A", "turns": 3000, "phase_shift": 0.0, "pga": "auto"}]},
/// one record per phase, each with only the fields the user changed.
class MeterFile : public config_json::SettingsBaseJson {
 public:
  const char *get_key() override { return "meter"; }
  bool parse_json(JsonObject root, uint32_t version) override;
  void write_json(JsonObject root, uint32_t version) override;
  // MeterSettings loads and saves the file itself and writes the records to the chip; a keeper
  // never holds it.
  void apply() override {}
  size_t size() override;
  void reset() override;

  const PhaseRecord &record(uint8_t phase) const { return this->table_[phase]; }
  void set_record(uint8_t phase, const PhaseRecord &record) { this->table_[phase] = record; }
  /// The last parse kept everything the file holds: no record skipped, no key or version this
  /// firmware does not know, no phase listed twice. A write of a file that is not whole drops
  /// the rest.
  bool whole() const { return this->whole_; }

 protected:
  std::array<PhaseRecord, PHASES> table_{};
  bool whole_{true};
};

}  // namespace esphome::meter_settings
