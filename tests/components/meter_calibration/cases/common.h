#pragma once

#include <gtest/gtest.h>
#include <algorithm>
#include <fstream>
#include <iterator>
#include <memory>
#include <ostream>
#include <string>
#include <vector>

#include "esphome/components/atm90e32/atm90e32.h"
#include "esphome/components/i2c_eeprom/i2c_eeprom.h"
#include "esphome/components/jethome_board_info/jethome_board_info.h"
#include "esphome/components/logger/logger.h"
#include "esphome/components/meter_calibration/meter_calibration.h"
#include "esphome/components/spi/spi.h"
#include "fake_atm90e32.h"

namespace esphome::meter_calibration {

// Found by gtest through ADL, so a failed comparison names the outcome.
inline void PrintTo(Outcome outcome, std::ostream *os) { *os << outcome_str(outcome); }

}  // namespace esphome::meter_calibration

namespace esphome::meter_calibration::testing {

using atm90e32::ATM90E32Component;
using atm90e32::testing::FakeATM90E32;

// The bytes of a file under vectors/, relative to the suite, where tests/run.py runs it.
inline std::vector<uint8_t> vector_file(const std::string &path) {
  std::ifstream in("vectors/" + path, std::ios::binary);
  EXPECT_TRUE(in.good()) << "vectors/" << path;
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

inline std::string vector_text(const std::string &path) {
  const auto bytes = vector_file(path);
  return std::string(bytes.begin(), bytes.end());
}

// The measuring board's 64 Kbit EEPROM at 0x56: a two-byte write sets the address pointer, a read
// streams from there.
class FakeEepromBus : public i2c::I2CBus {
 public:
  static constexpr uint8_t ADDRESS = 0x56;
  std::vector<uint8_t> image;
  bool present{true};
  size_t transfers{0};

  i2c::ErrorCode write_readv(uint8_t addr, const uint8_t *write_buffer, size_t write_count, uint8_t *read_buffer,
                             size_t read_count) override {
    this->transfers++;
    if (!this->present || addr != ADDRESS)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    if (write_count != 0) {
      if (write_count != 2)
        return i2c::ERROR_INVALID_ARGUMENT;
      this->pointer_ = (static_cast<size_t>(write_buffer[0]) << 8) | write_buffer[1];
    }
    for (size_t i = 0; i < read_count; i++, this->pointer_++)
      read_buffer[i] = this->pointer_ < this->image.size() ? this->image[this->pointer_] : 0xFF;
    return i2c::ERROR_OK;
  }

 protected:
  size_t pointer_{0};
};

// Every line logged since clear(), by level. Registered once: the logger keeps its listeners.
class LogCapture {
 public:
  std::vector<std::string> errors;
  std::vector<std::string> warnings;
  std::vector<std::string> infos;

  static LogCapture &instance() {
    static LogCapture *capture = [] {
      auto *c = new LogCapture();
      logger::global_logger->add_log_callback(c, &LogCapture::on_log);
      return c;
    }();
    return *capture;
  }
  void clear() {
    this->errors.clear();
    this->warnings.clear();
    this->infos.clear();
  }
  bool has_error(const char *needle) const { return has(this->errors, needle); }
  bool has_warning(const char *needle) const { return has(this->warnings, needle); }
  bool has_info(const char *needle) const { return has(this->infos, needle); }

 protected:
  static bool has(const std::vector<std::string> &lines, const char *needle) {
    return std::any_of(lines.begin(), lines.end(),
                       [needle](const std::string &line) { return line.find(needle) != std::string::npos; });
  }
  static void on_log(void *self, uint8_t level, const char *, const char *message, size_t len) {
    auto *capture = static_cast<LogCapture *>(self);
    if (level == ESPHOME_LOG_LEVEL_ERROR) {
      capture->errors.emplace_back(message, len);
    } else if (level == ESPHOME_LOG_LEVEL_WARN) {
      capture->warnings.emplace_back(message, len);
    } else if (level == ESPHOME_LOG_LEVEL_INFO) {
      capture->infos.emplace_back(message, len);
    }
  }
};

inline LogCapture &log() { return LogCapture::instance(); }

// The calibration with its protected parts in the case's hands.
class TestMeterCalibration : public MeterCalibration {
 public:
  using MeterCalibration::apply_;
  using MeterCalibration::record_;
  // A heap without room for the file's buffer, as RAMAllocator answers one.
  bool no_heap{false};

 protected:
  RAMUniquePtr<uint8_t[]> file_buffer_() override {
    return this->no_heap ? RAMUniquePtr<uint8_t[]>() : MeterCalibration::file_buffer_();
  }
};

// The YAML's calibration, which the meter runs without a record: apart from every value the
// vectors' full.json carries, so a case can tell which one runs.
static constexpr uint16_t YAML_VOLTAGE_GAIN = 40000;
static constexpr uint16_t YAML_CURRENT_GAIN = 48995;

// A PM380: the measuring board's EEPROM, its board info, the meter over the fake chip with a
// 3000-turn transformer on phase A and B and none on C, and the calibration.
struct Rig {
  FakeEepromBus bus;
  i2c_eeprom::I2CEeprom eeprom;
  jethome_board_info::JetHomeBoardInfo board;
  FakeATM90E32 chip;
  spi::NullPin cs;
  ATM90E32Component meter;
  TestMeterCalibration calibration;

  explicit Rig(std::vector<uint8_t> image) {
    this->bus.image = std::move(image);
    this->eeprom.set_i2c_bus(&this->bus);
    this->eeprom.set_i2c_address(FakeEepromBus::ADDRESS);
    this->eeprom.set_size(8192);
    this->board.set_eeprom(&this->eeprom);
    this->board.set_required(false);

    this->meter.set_cs_pin(&this->cs);
    this->meter.set_host_target(&this->chip);
    this->meter.set_instance_id("test");
    for (uint8_t phase = 0; phase < 3; phase++) {
      this->meter.set_volt_gain(phase, YAML_VOLTAGE_GAIN);
      this->meter.set_ct_gain(phase, YAML_CURRENT_GAIN);
    }
    this->meter.set_line_freq(50);
    this->meter.set_current_phases(3);
    // 4X on A and B, 1X on C: apart from the record's 4X there, so a case can tell which runs.
    this->meter.set_pga_gain(0x0A);
    this->meter.set_current_transformer_model(0, 3000, 2, 4.8f, 100.0f);
    this->meter.set_current_transformer(0, 3000, 0.0f, ATM90E32Component::PGA_AUTO);
    this->meter.set_current_transformer_model(1, 3000, 2, 0.0f, 0.0f);
    this->meter.set_current_transformer(1, 3000, 0.05f, 2);

    this->calibration.set_meter(&this->meter);
    this->calibration.set_board_info(&this->board);
    this->calibration.set_board_model("JXD-D3-PM3-3");
    this->calibration.set_line_frequency(50);
    log().clear();
  }

  // The firmware's order: the meter at IO, the EEPROM at DATA, the board info at DATA - 1, the
  // calibration at DATA - 2.
  void boot() {
    this->meter.setup();
    this->eeprom.setup();
    this->board.setup();
    this->calibration.setup();
  }

  uint16_t reg(uint16_t address) const { return this->chip.reg(address); }
};

inline std::unique_ptr<Rig> boot_image(const std::string &image) {
  auto rig = std::make_unique<Rig>(vector_file("images/" + image + ".bin"));
  rig->boot();
  return rig;
}

inline Outcome parse(const std::string &text, MeterCal *out = nullptr, std::string *why = nullptr) {
  MeterCal cal;
  std::string reason;
  const Outcome outcome = parse_file(reinterpret_cast<const uint8_t *>(text.data()), text.size(), cal, reason);
  if (out != nullptr)
    *out = cal;
  if (why != nullptr)
    *why = reason;
  return outcome;
}

// full.json with one piece of text replaced; the case fails if the piece is not there once.
inline std::string full_with(const std::string &from, const std::string &to) {
  std::string text = vector_text("files/full.json");
  const size_t at = text.find(from);
  EXPECT_NE(at, std::string::npos) << from;
  EXPECT_EQ(text.find(from, at + 1), std::string::npos) << from;
  if (at != std::string::npos)
    text.replace(at, from.size(), to);
  return text;
}

}  // namespace esphome::meter_calibration::testing
