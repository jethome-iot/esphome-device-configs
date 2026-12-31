#pragma once

// An ATM90E32AS behind the host SPI stand-in, as the datasheet (Atmel-46003) describes its
// register interface: 4-byte frames (address with the read flag in bit 15, then the data word),
// LastSPIData (78H) holding the last word read or written, energy registers that clear on read
// (80H-AFH), write-1-to-clear interrupt status (73H, 74H), a soft reset by 789AH at 70H, and
// configuration registers (00H-6FH) that take writes only while CfgRegAccEn (7FH) is 55AAH.
// Whether the real chip ignores a locked write is to be measured; the model ignores it and counts
// it, so a case can insist the component never makes one.

#include <array>
#include <cstdint>
#include <vector>

#include "esphome/components/spi/spi.h"

namespace esphome::atm90e32::testing {

class FakeATM90E32 : public spi::HostSPITarget {
 public:
  static constexpr uint16_t SOFTRESET = 0x70;
  static constexpr uint16_t EMMINTSTATE0 = 0x73;
  static constexpr uint16_t EMMINTSTATE1 = 0x74;
  static constexpr uint16_t LASTSPIDATA = 0x78;
  static constexpr uint16_t CFGREGACCEN = 0x7F;
  static constexpr uint16_t UNLOCK = 0x55AA;

  struct Write {
    uint16_t address;
    uint16_t value;
    bool accepted;
  };

  FakeATM90E32() { this->reset(); }

  // Power-on values the component relies on (datasheet, register descriptions).
  void reset() {
    this->registers_.fill(0);
    this->registers_[0x01] = 0x0210;  // ChannelMapI
    this->registers_[0x31] = 0x0861;  // PLconstH
    this->registers_[0x32] = 0xC468;  // PLconstL
    this->registers_[0x33] = 0x0087;  // MMode0
  }

  uint16_t reg(uint16_t address) const { return this->registers_[address & 0x3FF]; }
  // Sets a register as the chip's own measurement would, bypassing the bus and the lock.
  void set(uint16_t address, uint16_t value) { this->registers_[address & 0x3FF] = value; }

  const std::vector<Write> &writes() const { return this->writes_; }
  void clear_writes() { this->writes_.clear(); }
  size_t locked_writes() const {
    size_t n = 0;
    for (const auto &w : this->writes_)
      n += w.accepted ? 0 : 1;
    return n;
  }
  size_t reads() const { return this->reads_; }
  // A register whose writes do not take, as a bad bus or a chip ignoring them would show.
  void stick(uint16_t address) { this->stuck_[address & 0x3FF] = true; }

  void select(bool selected) override { this->index_ = 0; }

  uint8_t transfer(uint8_t mosi) override {
    uint8_t miso = 0;
    switch (this->index_) {
      case 0:
        this->frame_[0] = mosi;
        break;
      case 1:
        this->frame_[1] = mosi;
        this->address_ = static_cast<uint16_t>(((this->frame_[0] & 0x03) << 8) | mosi);
        if (this->frame_[0] & 0x80)
          this->word_ = this->read_(this->address_);
        break;
      case 2:
        if (this->frame_[0] & 0x80) {
          miso = static_cast<uint8_t>(this->word_ >> 8);
        } else {
          this->frame_[2] = mosi;
        }
        break;
      case 3:
        if (this->frame_[0] & 0x80) {
          miso = static_cast<uint8_t>(this->word_);
        } else {
          this->write_(this->address_, static_cast<uint16_t>((this->frame_[2] << 8) | mosi));
        }
        break;
      default:
        break;
    }
    this->index_++;
    return miso;
  }

 protected:
  uint16_t read_(uint16_t address) {
    this->reads_++;
    const uint16_t value = this->registers_[address];
    if (address >= 0x80 && address <= 0xAF)
      this->registers_[address] = 0;
    this->registers_[LASTSPIDATA] = value;
    return value;
  }

  void write_(uint16_t address, uint16_t value) {
    this->registers_[LASTSPIDATA] = value;
    if (address == SOFTRESET) {
      this->writes_.push_back({address, value, true});
      if (value == 0x789A) {
        this->reset();
        this->registers_[LASTSPIDATA] = value;
      }
      return;
    }
    if (address <= 0x6F && this->registers_[CFGREGACCEN] != UNLOCK) {
      this->writes_.push_back({address, value, false});
      return;
    }
    this->writes_.push_back({address, value, true});
    if (this->stuck_[address])
      return;
    if (address == EMMINTSTATE0 || address == EMMINTSTATE1) {
      this->registers_[address] &= static_cast<uint16_t>(~value);
    } else if (address <= 0x6F || address == 0x75 || address == 0x76 || address == 0x7A || address == CFGREGACCEN) {
      this->registers_[address] = value;
    }
    // Everything else is read-only: the write only reaches LastSPIData.
  }

  std::array<uint16_t, 1024> registers_{};
  std::array<bool, 1024> stuck_{};
  std::vector<Write> writes_;
  size_t reads_{0};
  uint8_t index_{0};
  uint8_t frame_[3]{};
  uint16_t address_{0};
  uint16_t word_{0};
};

}  // namespace esphome::atm90e32::testing
