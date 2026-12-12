#pragma once

#include <gtest/gtest.h>
#include <sys/stat.h>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "esphome/components/atm90e32/atm90e32.h"
#include "esphome/components/config_json/config_json.h"
#include "esphome/components/dir_storage/dir_storage.h"
#include "esphome/components/logger/logger.h"
#include "esphome/components/meter_settings/meter_settings.h"
#include "esphome/components/spi/spi.h"
#include "esphome/core/application.h"
#include "fake_atm90e32.h"

namespace esphome::meter_settings::testing {

using atm90e32::ATM90E32Component;
using atm90e32::testing::FakeATM90E32;

static const char *const FOLDER = ".storage/meter";
static const char *const FILE_PATH = ".storage/meter/config/meter.json";

// What was logged at warning level and above. Registered once: the logger keeps its listeners.
class LogCapture {
 public:
  std::vector<std::string> errors;
  std::vector<std::string> warnings;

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
  }
  bool has_warning(const char *needle) const { return has(this->warnings, needle); }
  bool has_error(const char *needle) const { return has(this->errors, needle); }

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
    }
  }
};

inline LogCapture &log() { return LogCapture::instance(); }

// The settings with their writes of meter.json in the case's hands.
class TestMeterSettings : public MeterSettings {
 public:
  // Each write of the file takes the next answer: false fails it and leaves the disk alone. Past the
  // list, writes go through.
  std::vector<bool> writes;

 protected:
  bool save_file_() override {
    if (!this->writes.empty()) {
      const bool ok = this->writes.front();
      this->writes.erase(this->writes.begin());
      if (!ok)
        return false;
    }
    return MeterSettings::save_file_();
  }
};

// One device: the meter over the fake chip, as test.yaml configures it, the keeper over a
// directory, and the settings with their entities. Never freed: the keeper registered itself as the
// global one the dashboard reads.
struct Rig {
  FakeATM90E32 chip;
  spi::NullPin cs;
  ATM90E32Component meter;
  dir_storage::DirStorage storage;
  config_json::ConfigJsonKeeper keeper;
  TestMeterSettings settings;
  MeterNumber turns_a{&settings, 0, NumberField::TURNS};
  MeterNumber shift_a{&settings, 0, NumberField::PHASE_SHIFT};
  MeterSelect pga_a{&settings, 0};
  MeterNumber turns_b{&settings, 1, NumberField::TURNS};

  Rig() {
    this->meter.set_cs_pin(&this->cs);
    this->meter.set_host_target(&this->chip);
    this->meter.set_instance_id("test");
    for (uint8_t phase = 0; phase < 3; phase++) {
      this->meter.set_volt_gain(phase, 39470);
      this->meter.set_ct_gain(phase, 48995);
    }
    this->meter.set_line_freq(50);
    this->meter.set_current_phases(3);
    this->meter.set_pga_gain(0x2A);
    this->meter.set_current_transformer_model(0, 3000, 2, 4.8f, 100.0f);
    this->meter.set_current_transformer(0, 3000, 0.0f, ATM90E32Component::PGA_AUTO);
    this->meter.set_current_transformer_model(1, 3000, 2, 0.0f, 0.0f);
    this->meter.set_current_transformer(1, 3000, 0.05f, 2);

    this->storage.set_base_path(FOLDER);
    this->keeper.set_storage(&this->storage);
    this->settings.set_meter(&this->meter);
    this->settings.set_keeper(&this->keeper);
    this->settings.set_line_frequency(50);
    // What codegen gives the entities.
    for (MeterNumber *turns : {&this->turns_a, &this->turns_b}) {
      turns->traits.set_min_value(0.01f);
      turns->traits.set_max_value(100000.0f);
      turns->traits.set_step(0.01f);
    }
    this->shift_a.traits.set_min_value(-2.241f);
    this->shift_a.traits.set_max_value(2.241f);
    this->shift_a.traits.set_step(0.001f);
    this->settings.set_turns_number(0, &this->turns_a);
    this->settings.set_phase_shift_number(0, &this->shift_a);
    this->settings.set_pga_select(0, &this->pga_a);
    this->settings.set_turns_number(1, &this->turns_b);
  }

  // The firmware's order: the meter at IO, the storage, the keeper at HARDWARE + 5, the settings
  // at DATA - 3.
  void boot() {
    this->meter.setup();
    this->storage.setup();
    this->keeper.setup();
    this->settings.setup();
  }
};

inline std::vector<Rig *> &rigs() {
  static auto *all = new std::vector<Rig *>();
  return *all;
}

inline std::string read_file() {
  std::ifstream in(FILE_PATH);
  std::stringstream text;
  text << in.rdbuf();
  return text.str();
}

inline void write_file(const std::string &text) {
  mkdir(".storage", 0755);
  mkdir(FOLDER, 0755);
  mkdir((std::string(FOLDER) + "/config").c_str(), 0755);
  std::ofstream(FILE_PATH) << text;
}

inline bool file_exists() {
  struct stat st;
  return stat(FILE_PATH, &st) == 0;
}

class Settings : public ::testing::Test {
 protected:
  void SetUp() override {
    // The storage makes its own folder, not the .storage above it, which a case run alone lacks.
    mkdir(".storage", 0755);
    remove(FILE_PATH);
    log().clear();
    this->rig = new Rig();
    rigs().push_back(this->rig);
  }

  // The fake chip's registers for a phase.
  uint16_t gain(uint8_t phase) const {
    static const uint16_t REGISTERS[] = {atm90e32::ATM90E32_REGISTER_IGAINA, atm90e32::ATM90E32_REGISTER_IGAINB,
                                         atm90e32::ATM90E32_REGISTER_IGAINC};
    return this->rig->chip.reg(REGISTERS[phase]);
  }
  uint8_t pga(uint8_t phase) const {
    return (this->rig->chip.reg(atm90e32::ATM90E32_REGISTER_MMODE1) >> (2 * phase)) & 0x3;
  }
  uint16_t phi(uint8_t phase) const {
    static const uint16_t REGISTERS[] = {atm90e32::ATM90E32_REGISTER_PHIA, atm90e32::ATM90E32_REGISTER_PHIB,
                                         atm90e32::ATM90E32_REGISTER_PHIC};
    return this->rig->chip.reg(REGISTERS[phase]);
  }

  Rig *rig{nullptr};
};

}  // namespace esphome::meter_settings::testing
