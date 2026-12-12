#include "meter_calibration.h"

#include <cstdio>
#include <ctime>
#include <memory>

#include "esphome/core/log.h"

namespace esphome::meter_calibration {

static const char *const TAG = "meter_calibration";
// The PL constant upstream's setup writes (PLconstH:L 0861H:C468H), which every energy scale of
// the meter assumes.
static constexpr uint32_t FIRMWARE_PLCONST = 140625000;

using jethome_board_info::ReadStatus;

void MeterCalibration::setup() {
  this->outcome_ = this->read_(this->reason_);
  // Logged once, here: nothing reads the EEPROM again until the next boot.
  switch (this->outcome_) {
    case Outcome::OK:
      this->apply_();
      return;
    case Outcome::NO_RECORD:
      ESP_LOGI(TAG, "No factory calibration (%s): the configured calibration runs", this->reason_.c_str());
      return;
    case Outcome::CORRUPT:
      ESP_LOGE(TAG, "%s is corrupt (%s): the configured calibration runs", FILE_NAME, this->reason_.c_str());
      return;
    case Outcome::UNSUPPORTED:
      ESP_LOGW(TAG, "%s is of a format this firmware does not read (%s): the configured calibration runs", FILE_NAME,
               this->reason_.c_str());
      return;
    case Outcome::FOREIGN:
      ESP_LOGW(TAG, "%s belongs to another board (%s): the configured calibration runs", FILE_NAME,
               this->reason_.c_str());
      return;
    case Outcome::UNREADABLE:
      ESP_LOGW(TAG, "%s could not be read (%s): the configured calibration runs", FILE_NAME, this->reason_.c_str());
      return;
  }
}

Outcome MeterCalibration::read_(std::string &reason) {
  // Steps 1-5 of the read procedure are jethome_board_info's: the header, the filesystem version
  // and the walk to the file.
  switch (this->board_->get_header_status()) {
    case ReadStatus::OK:
      break;
    case ReadStatus::NO_HEADER:
      reason = "the EEPROM carries no board header";
      return Outcome::NO_RECORD;
    case ReadStatus::UNSUPPORTED:
      reason = "a board header version this firmware does not read";
      return Outcome::UNSUPPORTED;
    case ReadStatus::CORRUPT:
      reason = "the board header fails its CRC";
      return Outcome::CORRUPT;
    default:
      reason = "the EEPROM does not answer";
      return Outcome::UNREADABLE;
  }
  // Heap, not the loop task's stack: read once, at boot. Without it the YAML's calibration runs.
  RAMUniquePtr<uint8_t[]> data = this->file_buffer_();
  if (!data) {
    reason = "no memory to read it";
    return Outcome::UNREADABLE;
  }
  uint16_t size = 0;
  switch (this->board_->read_file(FILE_NAME, data.get(), MAX_FILE_SIZE, &size)) {
    case ReadStatus::OK:
      break;
    case ReadStatus::NOT_FOUND:
      reason = std::string("no ") + FILE_NAME + " on the EEPROM";
      return Outcome::NO_RECORD;
    case ReadStatus::UNSUPPORTED:
      reason = "a filesystem version this firmware does not read";
      return Outcome::UNSUPPORTED;
    case ReadStatus::TOO_LARGE:
      reason = "larger than 2048 bytes";
      return Outcome::CORRUPT;
    case ReadStatus::CORRUPT:
    case ReadStatus::BAD_NAME:
      reason = "the file chain or the file fails its CRC";
      return Outcome::CORRUPT;
    default:
      reason = "the EEPROM stopped answering";
      return Outcome::UNREADABLE;
  }
  const Outcome parsed = parse_file(data.get(), size, this->record_, reason);
  if (parsed != Outcome::OK)
    return parsed;
  return check_board(this->record_, this->board_->get_header_version(), this->board_->get_board_serial(),
                     this->board_model_, reason);
}

// RAMAllocator answers empty on exhaustion, where new (std::nothrow) aborts on ESP-IDF.
RAMUniquePtr<uint8_t[]> MeterCalibration::file_buffer_() {
  return RAMAllocator<uint8_t>().make_unique_array_for_overwrite(MAX_FILE_SIZE);
}

atm90e32::ATM90E32Component::BoardCalibration MeterCalibration::board_calibration(const MeterCal &record) {
  atm90e32::ATM90E32Component::BoardCalibration out;
  out.current_scale = static_cast<float>(record.i_scale_ratio);
  for (size_t p = 0; p < PHASES; p++) {
    auto &phase = out.phase[p];
    // MMode1's codes: 00 1X, 01 2X, 10 4X.
    phase.pga = record.pga_gain[p] == 4 ? 2 : record.pga_gain[p] == 2 ? 1 : 0;
    if (record.ugain.has_value()) {
      phase.voltage_gain = (*record.ugain)[p];
      phase.current_gain = (*record.igain)[p];
    }
    if (record.uoffset.has_value()) {
      phase.voltage_offset = (*record.uoffset)[p];
      phase.current_offset = (*record.ioffset)[p];
    }
    if (record.poffset.has_value()) {
      phase.active_power_offset = (*record.poffset)[p];
      phase.reactive_power_offset = (*record.qoffset)[p];
    }
    if (record.pqgain.has_value())
      phase.energy_gain = (*record.pqgain)[p];
    if (record.phi_cycles.has_value())
      phase.phase_cycles = (*record.phi_cycles)[p];
  }
  return out;
}

void MeterCalibration::apply_() {
  const MeterCal &record = this->record_;
  if (record.plconst.has_value() && *record.plconst != FIRMWARE_PLCONST) {
    ESP_LOGW(TAG, "%s sets PLconst %u; the meter's energy scale assumes %u, so it is not written", FILE_NAME,
             static_cast<unsigned>(*record.plconst), static_cast<unsigned>(FIRMWARE_PLCONST));
  }
  if (record.line_freq_hz != this->line_frequency_) {
    ESP_LOGI(TAG, "%s was taken at %d Hz and the meter runs at %d Hz: the phase delay is kept in cycles", FILE_NAME,
             record.line_freq_hz, this->line_frequency_);
  }
  this->applied_ = this->meter_->apply_board_calibration(board_calibration(record), &this->written_);
  if (this->applied_) {
    ESP_LOGI(TAG, "Factory calibration of board %s written to the meter", record.board_serial.c_str());
  } else if (this->written_) {
    // The chip holds part of it, or all of it under a register that misreads: neither the record
    // nor the YAML can be said to run.
    ESP_LOGE(TAG, "The factory calibration of board %s was written but does not read back",
             record.board_serial.c_str());
  } else {
    ESP_LOGW(TAG, "The meter did not take the factory calibration of board %s; the configured calibration runs",
             record.board_serial.c_str());
  }
}

void MeterCalibration::dump_config() {
  ESP_LOGCONFIG(TAG, "Meter calibration:");
  ESP_LOGCONFIG(TAG, "  Record: %s", outcome_str(this->outcome_));
  if (this->outcome_ != Outcome::OK) {
    ESP_LOGCONFIG(TAG, "  Reason: %s", this->reason_.c_str());
    return;
  }
  const MeterCal &record = this->record_;
  ESP_LOGCONFIG(TAG, "  Board: %s %s, serial %s", record.board_model.c_str(), record.board_revision.c_str(),
                record.board_serial.c_str());
  // A timestamp the calendar cannot show, or one whose year does not fit, is shown in seconds.
  char when[32];
  const time_t ts = static_cast<time_t>(record.timestamp_unix_s);
  struct tm tm_buf;
  if (gmtime_r(&ts, &tm_buf) == nullptr || strftime(when, sizeof(when), "%Y-%m-%d %H:%M UTC", &tm_buf) == 0)
    snprintf(when, sizeof(when), "%lld s", static_cast<long long>(record.timestamp_unix_s));
  ESP_LOGCONFIG(TAG, "  Calibrated: %s at station %s, %d Hz%s", when, record.station_id.c_str(), record.line_freq_hz,
                record.line_verified ? ", checked on the line" : ", not checked on the line");
  ESP_LOGCONFIG(TAG, "  Groups:%s%s%s%s%s", record.ugain.has_value() ? " gains" : "",
                record.uoffset.has_value() ? " rms-offsets" : "", record.poffset.has_value() ? " power-offsets" : "",
                record.pqgain.has_value() ? " energy-gain" : "", record.phi_cycles.has_value() ? " phase" : "");
  ESP_LOGCONFIG(TAG, "  Applied: %s", this->applied_ ? "YES" : this->written_ ? "written, does not read back" : "NO");
}

}  // namespace esphome::meter_calibration
