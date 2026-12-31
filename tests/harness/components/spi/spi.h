#pragma once

// Host stand-in for upstream's spi.h: the names an SPI device component uses, with every
// transfer going to the fake chip a case attaches. Enum values are upstream's.

#include <cstddef>
#include <cstdint>

#include "esphome/core/component.h"
#include "esphome/core/gpio.h"

namespace esphome::spi {

enum SPIBitOrder {
  BIT_ORDER_LSB_FIRST,
  BIT_ORDER_MSB_FIRST,
};

enum SPIClockPolarity {
  CLOCK_POLARITY_LOW = false,
  CLOCK_POLARITY_HIGH = true,
};

enum SPIClockPhase {
  CLOCK_PHASE_LEADING,
  CLOCK_PHASE_TRAILING,
};

enum SPIMode {
  MODE0 = 0,
  MODE1 = 1,
  MODE2 = 2,
  MODE3 = 3,
};

enum SPIDataRate : uint32_t {
  DATA_RATE_1KHZ = 1000,
  DATA_RATE_75KHZ = 75000,
  DATA_RATE_200KHZ = 200000,
  DATA_RATE_1MHZ = 1000000,
  DATA_RATE_2MHZ = 2000000,
  DATA_RATE_4MHZ = 4000000,
  DATA_RATE_5MHZ = 5000000,
  DATA_RATE_8MHZ = 8000000,
  DATA_RATE_10MHZ = 10000000,
  DATA_RATE_20MHZ = 20000000,
  DATA_RATE_40MHZ = 40000000,
  DATA_RATE_80MHZ = 80000000,
};

// What a case puts at the far end of the bus. select(true) is chip select going low.
class HostSPITarget {
 public:
  virtual ~HostSPITarget() = default;
  virtual void select(bool selected) = 0;
  virtual uint8_t transfer(uint8_t mosi) = 0;
};

// A chip select that is not wired: a case that only drives the fake chip needs no real pin.
class NullPin : public GPIOPin {
 public:
  void setup() override {}
  void pin_mode(gpio::Flags flags) override {}
  gpio::Flags get_flags() const override { return gpio::Flags::FLAG_NONE; }
  bool digital_read() override { return false; }
  void digital_write(bool value) override {}
  size_t dump_summary(char *buffer, size_t len) const override {
    if (len > 0)
      buffer[0] = '\0';
    return 0;
  }
};

class SPIComponent : public Component {
 public:
  float get_setup_priority() const override { return setup_priority::BUS; }
};

class SPIClient {
 public:
  virtual ~SPIClient() = default;

  virtual void spi_setup() {}
  virtual void spi_teardown() {}

  void set_spi_parent(SPIComponent *parent) { this->parent_ = parent; }
  void set_cs_pin(GPIOPin *cs) { this->cs_ = cs; }
  void set_data_rate(uint32_t data_rate) {}
  void set_mode(SPIMode mode) {}
  void set_release_device(bool release) {}
  void set_write_only(bool write_only) {}

  // Stand-in only: where the bytes go. With none attached, reads return zeros.
  void set_host_target(HostSPITarget *target) { this->target_ = target; }

  void enable() {
    if (this->target_ != nullptr)
      this->target_->select(true);
  }
  void disable() {
    if (this->target_ != nullptr)
      this->target_->select(false);
  }

  uint8_t transfer_byte(uint8_t data) { return this->target_ != nullptr ? this->target_->transfer(data) : 0; }
  uint8_t read_byte() { return this->transfer_byte(0); }
  void write_byte(uint8_t data) { this->transfer_byte(data); }

  void transfer_array(uint8_t *data, size_t length) {
    for (size_t i = 0; i < length; i++)
      data[i] = this->transfer_byte(data[i]);
  }
  void write_array(const uint8_t *data, size_t length) {
    for (size_t i = 0; i < length; i++)
      this->transfer_byte(data[i]);
  }
  void read_array(uint8_t *data, size_t length) {
    for (size_t i = 0; i < length; i++)
      data[i] = this->transfer_byte(0);
  }

 protected:
  SPIComponent *parent_{nullptr};
  GPIOPin *cs_{nullptr};
  HostSPITarget *target_{nullptr};
};

template<SPIBitOrder BIT_ORDER, SPIClockPolarity CLOCK_POLARITY, SPIClockPhase CLOCK_PHASE, SPIDataRate DATA_RATE>
class SPIDevice : public SPIClient {};

}  // namespace esphome::spi
