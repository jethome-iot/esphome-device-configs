#pragma once

#include "atm90e32_reg.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/spi/spi.h"
#include <cmath>
#include <span>
#include <unordered_map>
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_BINARY_SENSOR  // JetHome: the EMM status flags
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#include "esphome/core/application.h"
#include "esphome/core/component.h"
#include "esphome/core/gpio.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"

namespace esphome::atm90e32 {

inline bool offset_register_value_matches(uint16_t actual, int16_t expected) {
  return actual == static_cast<uint16_t>(expected);
}

struct OffsetCalibration {
  int16_t first_offset{0};
  int16_t second_offset{0};
};

struct GainCalibration {
  uint16_t voltage_gain{1};
  uint16_t current_gain{1};
};

// Stored size of each calibration table; an all-zero payload marks a table as cleared.
static constexpr size_t CALIBRATION_PAYLOAD_SIZE = 12;

static_assert(sizeof(OffsetCalibration[3]) == CALIBRATION_PAYLOAD_SIZE,
              "Offset calibration preference layout must remain compatible");
static_assert(sizeof(GainCalibration[3]) == CALIBRATION_PAYLOAD_SIZE,
              "Gain calibration preference layout must remain compatible");

enum class OffsetCalibrationType : uint8_t {
  OFFSET_CALIBRATION_TYPE_VOLTAGE_CURRENT,
  OFFSET_CALIBRATION_TYPE_POWER,
};

class ATM90E32Component final : public PollingComponent,
                                public spi::SPIDevice<spi::BIT_ORDER_MSB_FIRST, spi::CLOCK_POLARITY_HIGH,
                                                      spi::CLOCK_PHASE_TRAILING, spi::DATA_RATE_1MHZ> {
 public:
  static const uint8_t PHASEA = 0;
  static const uint8_t PHASEB = 1;
  static const uint8_t PHASEC = 2;
  const char *phase_labels[3] = {"A", "B", "C"};
  // these registers are not sucessive, so we can't just do 'base + phase'
  const uint16_t voltage_gain_registers[3] = {ATM90E32_REGISTER_UGAINA, ATM90E32_REGISTER_UGAINB,
                                              ATM90E32_REGISTER_UGAINC};
  const uint16_t current_gain_registers[3] = {ATM90E32_REGISTER_IGAINA, ATM90E32_REGISTER_IGAINB,
                                              ATM90E32_REGISTER_IGAINC};
  const uint16_t voltage_offset_registers[3] = {ATM90E32_REGISTER_UOFFSETA, ATM90E32_REGISTER_UOFFSETB,
                                                ATM90E32_REGISTER_UOFFSETC};
  const uint16_t current_offset_registers[3] = {ATM90E32_REGISTER_IOFFSETA, ATM90E32_REGISTER_IOFFSETB,
                                                ATM90E32_REGISTER_IOFFSETC};
  const uint16_t power_offset_registers[3] = {ATM90E32_REGISTER_POFFSETA, ATM90E32_REGISTER_POFFSETB,
                                              ATM90E32_REGISTER_POFFSETC};
  const uint16_t reactive_power_offset_registers[3] = {ATM90E32_REGISTER_QOFFSETA, ATM90E32_REGISTER_QOFFSETB,
                                                       ATM90E32_REGISTER_QOFFSETC};
  const uint16_t over_voltage_flags[3] = {ATM90E32_STATUS_S0_OVPHASEAST, ATM90E32_STATUS_S0_OVPHASEBST,
                                          ATM90E32_STATUS_S0_OVPHASECST};
  const uint16_t voltage_sag_flags[3] = {ATM90E32_STATUS_S1_SAGPHASEAST, ATM90E32_STATUS_S1_SAGPHASEBST,
                                         ATM90E32_STATUS_S1_SAGPHASECST};
  const uint16_t phase_loss_flags[3] = {ATM90E32_STATUS_S1_PHASELOSSAST, ATM90E32_STATUS_S1_PHASELOSSBST,
                                        ATM90E32_STATUS_S1_PHASELOSSCST};
  void loop() override;
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override;
  void update() override;
  void set_voltage_sensor(int phase, sensor::Sensor *obj) { this->phase_[phase].voltage_sensor_ = obj; }
  void set_current_sensor(int phase, sensor::Sensor *obj) { this->phase_[phase].current_sensor_ = obj; }
  void set_power_sensor(int phase, sensor::Sensor *obj) { this->phase_[phase].power_sensor_ = obj; }
  void set_reactive_power_sensor(int phase, sensor::Sensor *obj) { this->phase_[phase].reactive_power_sensor_ = obj; }
  void set_apparent_power_sensor(int phase, sensor::Sensor *obj) { this->phase_[phase].apparent_power_sensor_ = obj; }
  void set_forward_active_energy_sensor(int phase, sensor::Sensor *obj) {
    this->phase_[phase].forward_active_energy_sensor_ = obj;
  }
  void set_reverse_active_energy_sensor(int phase, sensor::Sensor *obj) {
    this->phase_[phase].reverse_active_energy_sensor_ = obj;
  }
  void set_power_factor_sensor(int phase, sensor::Sensor *obj) { this->phase_[phase].power_factor_sensor_ = obj; }
  void set_phase_angle_sensor(int phase, sensor::Sensor *obj) { this->phase_[phase].phase_angle_sensor_ = obj; }
  void set_harmonic_active_power_sensor(int phase, sensor::Sensor *obj) {
    this->phase_[phase].harmonic_active_power_sensor_ = obj;
  }
  void set_peak_current_sensor(int phase, sensor::Sensor *obj) { this->phase_[phase].peak_current_sensor_ = obj; }
  // JetHome: per-phase quantities upstream leaves out; atm90e32_jethome.cpp reads and publishes them.
  void set_voltage_phase_angle_sensor(int phase, sensor::Sensor *obj) {
    this->jh_phase_[phase].voltage_phase_angle_sensor = obj;
  }
  void set_peak_voltage_sensor(int phase, sensor::Sensor *obj) { this->jh_phase_[phase].peak_voltage_sensor = obj; }
  void set_fundamental_power_sensor(int phase, sensor::Sensor *obj) {
    this->jh_phase_[phase].fundamental_power_sensor = obj;
  }
  void set_forward_reactive_energy_sensor(int phase, sensor::Sensor *obj) {
    this->jh_phase_[phase].forward_reactive_energy_sensor = obj;
  }
  void set_reverse_reactive_energy_sensor(int phase, sensor::Sensor *obj) {
    this->jh_phase_[phase].reverse_reactive_energy_sensor = obj;
  }
  void set_apparent_energy_sensor(int phase, sensor::Sensor *obj) {
    this->jh_phase_[phase].apparent_energy_sensor = obj;
  }
  void set_forward_fundamental_energy_sensor(int phase, sensor::Sensor *obj) {
    this->jh_phase_[phase].forward_fundamental_energy_sensor = obj;
  }
  void set_reverse_fundamental_energy_sensor(int phase, sensor::Sensor *obj) {
    this->jh_phase_[phase].reverse_fundamental_energy_sensor = obj;
  }
  void set_forward_harmonic_energy_sensor(int phase, sensor::Sensor *obj) {
    this->jh_phase_[phase].forward_harmonic_energy_sensor = obj;
  }
  void set_reverse_harmonic_energy_sensor(int phase, sensor::Sensor *obj) {
    this->jh_phase_[phase].reverse_harmonic_energy_sensor = obj;
  }
  // JetHome: whole-meter quantities upstream leaves out: the calculated neutral current and the
  // chip's all-phase sums.
  void set_neutral_current_sensor(sensor::Sensor *obj) { this->jh_chip_.neutral_current_sensor = obj; }
  void set_total_active_power_sensor(sensor::Sensor *obj) { this->jh_chip_.total_active_power_sensor = obj; }
  void set_total_reactive_power_sensor(sensor::Sensor *obj) { this->jh_chip_.total_reactive_power_sensor = obj; }
  void set_total_apparent_power_sensor(sensor::Sensor *obj) { this->jh_chip_.total_apparent_power_sensor = obj; }
  void set_total_power_factor_sensor(sensor::Sensor *obj) { this->jh_chip_.total_power_factor_sensor = obj; }
  void set_total_fundamental_power_sensor(sensor::Sensor *obj) { this->jh_chip_.total_fundamental_power_sensor = obj; }
  void set_total_harmonic_power_sensor(sensor::Sensor *obj) { this->jh_chip_.total_harmonic_power_sensor = obj; }
  void set_total_forward_active_energy_sensor(sensor::Sensor *obj) {
    this->jh_chip_.total_forward_active_energy_sensor = obj;
  }
  void set_total_reverse_active_energy_sensor(sensor::Sensor *obj) {
    this->jh_chip_.total_reverse_active_energy_sensor = obj;
  }
  void set_total_forward_reactive_energy_sensor(sensor::Sensor *obj) {
    this->jh_chip_.total_forward_reactive_energy_sensor = obj;
  }
  void set_total_reverse_reactive_energy_sensor(sensor::Sensor *obj) {
    this->jh_chip_.total_reverse_reactive_energy_sensor = obj;
  }
  void set_total_apparent_energy_sensor(sensor::Sensor *obj) { this->jh_chip_.total_apparent_energy_sensor = obj; }
  // JetHome: the EMM status flags, the IRQ0 and WarnOut pins and the thresholds upstream leaves at
  // their defaults (#382).
#ifdef USE_BINARY_SENSOR
  // reg: 0 EMMState0, 1 EMMState1, 2 CRCErrStatus, 3 the WarnOut pin; mask: the bit in it.
  void add_status_flag(binary_sensor::BinarySensor *sensor, uint8_t reg, uint16_t mask);
#endif
  void set_irq0_pin(GPIOPin *pin) { this->jh_irq0_pin_ = pin; }
  void set_warnout_pin(GPIOPin *pin) { this->jh_warnout_pin_ = pin; }
  void set_threshold_phase_loss_v(float voltage) { this->jh_threshold_phase_loss_v_ = voltage; }
  void set_threshold_neutral_current_a(float current) { this->jh_threshold_neutral_current_a_ = current; }
  // JetHome: the calibration and input registers upstream leaves at power-on values (#383). Each is
  // written only when configured.
  void set_pga_code(int phase, uint8_t code) { this->jh_cal_[phase].pga = code; }
  void set_phase_compensation(int phase, float degrees) { this->jh_cal_[phase].phase_degrees = degrees; }
  void set_energy_gain(int phase, int16_t gain) { this->jh_cal_[phase].energy_gain = gain; }
  void set_fundamental_power_offset(int phase, int16_t offset) {
    this->jh_cal_[phase].fundamental_power_offset = offset;
  }
  void set_fundamental_power_gain(int phase, int16_t gain) { this->jh_cal_[phase].fundamental_power_gain = gain; }
  void set_current_input(int phase, uint8_t source) { this->jh_cal_[phase].current_input = source; }
  void set_voltage_input(int phase, uint8_t source) { this->jh_cal_[phase].voltage_input = source; }
  void set_segment_compensation(int phase, uint8_t phi0, uint8_t phi1, uint8_t phi2, uint8_t gain0, uint8_t gain1,
                                uint8_t gain2) {
    this->jh_cal_[phase].segment = {phi0, phi1, phi2, gain0, gain1, gain2};
  }
  void set_voltage_temperature_compensation(int phase, uint8_t value) {
    this->jh_cal_[phase].voltage_temperature = value;
  }
  void set_compensation_reference(uint16_t f0, int8_t t0, uint8_t log_irms0, uint8_t log_irms1, uint8_t phi_freq) {
    this->jh_compensation_reference_ = {f0, t0, log_irms0, log_irms1, phi_freq};
  }
  // PhiX (48H/4AH/4CH): delay cycles of 2.048 MHz in bits 7:0, bit 15 set to delay the voltage
  // instead of the current. Positive degrees delay the current.
  static uint16_t phase_compensation_register(float degrees, int line_freq);
  // What a run-time write changes on one phase; a field left empty keeps its value.
  struct JetHomeCalibrationUpdate {
    optional<uint16_t> voltage_gain;
    optional<uint16_t> current_gain;
    optional<uint8_t> pga;
    optional<float> phase_degrees;
    optional<int16_t> energy_gain;
    optional<int16_t> fundamental_power_offset;
    optional<int16_t> fundamental_power_gain;
  };
  // Writes the update to the chip at once, under one unlock, and reads it back: true when every
  // register holds what was written. Nothing is stored across a reboot.
  // written, when given, is set once the first register write is sent: false means a refusal
  // left the chip untouched.
  bool apply_phase_calibration(uint8_t phase, const JetHomeCalibrationUpdate &update, bool *written = nullptr);

  // JetHome: a phase's current transformer (#383). The phase's gain_ct holds for reference_turns at
  // reference_pga; the gain for other turns and another PGA scales from it. pga_design_current is
  // the current the automatic PGA sizes the input for, not a limit on what is measured.
  static constexpr uint8_t PGA_AUTO = 0xFF;
  void set_current_transformer_model(int phase, float reference_turns, uint8_t reference_pga, float burden_ohm,
                                     float pga_design_current) {
    auto &ct = this->jh_ct_[phase];
    ct.enabled = true;
    ct.reference_turns = reference_turns;
    ct.reference_pga = reference_pga;
    ct.burden_ohm = burden_ohm;
    ct.pga_design_current = pga_design_current;
  }
  void set_current_transformer(int phase, float turns, float phase_shift, uint8_t pga) {
    auto &ct = this->jh_ct_[phase];
    ct.turns = turns;
    ct.phase_shift = phase_shift;
    ct.pga = pga;
  }
  // The current gain and PGA code for a transformer, or false when no PGA gives a gain that fits
  // 16 bits (and, in auto, keeps the design current within the ADC's 720 mV rms).
  static bool current_transformer_gain(uint16_t reference_gain, float reference_turns, uint8_t reference_pga,
                                       float burden_ohm, float pga_design_current, float turns, uint8_t pga,
                                       uint16_t &gain_out, uint8_t &pga_out);
  // Changes a phase's transformer at run time: its turns, its phase shift, and its PGA (a code, or
  // PGA_AUTO). Writes through apply_phase_calibration(); false when refused or not read back.
  bool apply_current_transformer(uint8_t phase, float turns, float phase_shift, uint8_t pga);
  // JetHome: whether apply_current_transformer() would pass every check it makes before its first
  // write, so a caller can tell a setting the meter cannot take from a write that fails. Writes nothing.
  bool can_apply_current_transformer(uint8_t phase, float turns, float phase_shift, uint8_t pga) const;
  struct CurrentTransformerSetting {
    float turns;
    float phase_shift;
    uint8_t pga;
  };
  // What the phase's transformer is set to now; all zero for a phase without one.
  CurrentTransformerSetting get_current_transformer(uint8_t phase) const {
    if (phase > 2 || !this->jh_ct_[phase].enabled)
      return {0, 0, 0};
    const auto &ct = this->jh_ct_[phase];
    return {ct.turns, ct.phase_shift, ct.pga};
  }
  // JetHome: the board's phase in degrees, which the phase's transformer shift adds to in PhiX; 0
  // for a phase without a transformer.
  float get_board_phase(uint8_t phase) const {
    return phase > 2 || !this->jh_ct_[phase].enabled ? 0.0f : this->jh_ct_[phase].board_phase;
  }
  // JetHome: the measuring board's factory calibration (#383), which meter_calibration reads from
  // meter.cal. Each field applies when present; one left out keeps what the YAML set.
  struct BoardPhaseCalibration {
    optional<uint16_t> voltage_gain;
    optional<uint16_t> current_gain;  // read directly, it measures a transformer of current_scale turns at pga
    optional<int16_t> voltage_offset;
    optional<int16_t> current_offset;
    optional<int16_t> active_power_offset;
    optional<int16_t> reactive_power_offset;
    optional<int16_t> energy_gain;
    optional<int16_t> phase_cycles;  // cycles of 2.048 MHz; positive delays the current
    uint8_t pga{0};                  // the PGA code current_gain holds for
  };
  struct BoardCalibration {
    BoardPhaseCalibration phase[3];
    float current_scale{1};
  };
  // Writes the board's calibration at run time under one unlock and reads it back. On a phase with
  // a current transformer the current gain becomes the transformer's reference, gain_ct for
  // current_scale turns at pga, and the gain and PGA the turns call for are derived from it; on one
  // without, the gain and PGA are written as given. phase_cycles is the board's phase, which a
  // transformer's shift adds to. The station calibrates on the power-on channel maps, so a phase
  // reading another input is refused, as is anything the chip cannot run: nothing is then written.
  // False also when a register does not read back; written, when given, then says the chip holds
  // part or all of it.
  bool apply_board_calibration(const BoardCalibration &calibration, bool *written = nullptr);
  void set_total_forward_fundamental_energy_sensor(sensor::Sensor *obj) {
    this->jh_chip_.total_forward_fundamental_energy_sensor = obj;
  }
  void set_total_reverse_fundamental_energy_sensor(sensor::Sensor *obj) {
    this->jh_chip_.total_reverse_fundamental_energy_sensor = obj;
  }
  void set_total_forward_harmonic_energy_sensor(sensor::Sensor *obj) {
    this->jh_chip_.total_forward_harmonic_energy_sensor = obj;
  }
  void set_total_reverse_harmonic_energy_sensor(sensor::Sensor *obj) {
    this->jh_chip_.total_reverse_harmonic_energy_sensor = obj;
  }
  void set_volt_gain(int phase, uint16_t gain) {
    this->phase_[phase].voltage_gain_ = gain;
    this->has_config_voltage_gain_[phase] = true;
  }
  void set_ct_gain(int phase, uint16_t gain) {
    this->phase_[phase].ct_gain_ = gain;
    this->has_config_current_gain_[phase] = true;
  }
  void set_voltage_offset(uint8_t phase, int16_t offset) {
    this->offset_phase_[phase].first_offset = offset;
    this->has_config_voltage_offset_[phase] = true;
  }
  void set_current_offset(uint8_t phase, int16_t offset) {
    this->offset_phase_[phase].second_offset = offset;
    this->has_config_current_offset_[phase] = true;
  }
  void set_active_power_offset(uint8_t phase, int16_t offset) {
    this->power_offset_phase_[phase].first_offset = offset;
    this->has_config_active_power_offset_[phase] = true;
  }
  void set_reactive_power_offset(uint8_t phase, int16_t offset) {
    this->power_offset_phase_[phase].second_offset = offset;
    this->has_config_reactive_power_offset_[phase] = true;
  }
  void set_peak_current_signed(bool flag) { peak_current_signed_ = flag; }
  void set_threshold_voltage_sag_v(float voltage) { this->threshold_voltage_sag_v_ = voltage; }
  void set_threshold_voltage_peak_v(float voltage) { this->threshold_voltage_peak_v_ = voltage; }
  void set_threshold_current_peak_a(float current) { this->threshold_current_peak_a_ = current; }
  void set_frequency_thresholds(uint16_t low, uint16_t high) {
    this->frequency_low_threshold_ = low;
    this->frequency_high_threshold_ = high;
  }
  void set_line_freq(int freq) { line_freq_ = freq; }
  void set_current_phases(int phases) { current_phases_ = phases; }
  void set_pga_gain(uint16_t gain) { pga_gain_ = gain; }
  void run_offset_calibrations();
  void run_power_offset_calibrations();
  void clear_offset_calibrations();
  void clear_power_offset_calibrations();
  void clear_gain_calibrations();
  void set_enable_offset_calibration(bool flag) { enable_offset_calibration_ = flag; }
  void set_enable_gain_calibration(bool flag) { enable_gain_calibration_ = flag; }
  void set_instance_id(const char *id) { instance_id_ = id; }
  int16_t calibrate_offset(uint8_t phase, bool voltage);
  int16_t calibrate_power_offset(uint8_t phase, bool reactive);
  void run_gain_calibrations();
  // Body of the calibration buttons: logs the button name and the hint lines, then runs action.
  void press_calibration_button(EntityBase *entity, void (ATM90E32Component::*action)(),
                                const LogString *hint = nullptr, const LogString *hint2 = nullptr);
#ifdef USE_NUMBER
  void set_reference_voltage(uint8_t phase, number::Number *ref_voltage) { ref_voltages_[phase] = ref_voltage; }
  void set_reference_current(uint8_t phase, number::Number *ref_current) { ref_currents_[phase] = ref_current; }
#endif
  float get_reference_voltage(uint8_t phase) {
#ifdef USE_NUMBER
    return (phase < 3 && ref_voltages_[phase]) ? ref_voltages_[phase]->state : 120.0;  // Default voltage
#else
    return 120.0;  // Default voltage
#endif
  }
  float get_reference_current(uint8_t phase) {
#ifdef USE_NUMBER
    return (phase < 3 && ref_currents_[phase]) ? ref_currents_[phase]->state : 5.0f;  // Default current
#else
    return 5.0f;  // Default current
#endif
  }
#ifdef USE_TEXT_SENSOR
  void check_phase_status();
  void check_freq_status();
  void set_phase_status_text_sensor(uint8_t phase, text_sensor::TextSensor *sensor) {
    this->phase_status_text_sensor_[phase] = sensor;
  }
#endif
  static uint16_t calculate_voltage_threshold_from_volts(float voltage_rms, uint16_t ugain);
  static uint16_t calculate_current_threshold_from_amps(float current_rms, uint16_t igain);

 protected:
  friend class ATM90E32ThresholdRegisters;
#ifdef USE_NUMBER
  number::Number *ref_voltages_[3]{nullptr, nullptr, nullptr};
  number::Number *ref_currents_[3]{nullptr, nullptr, nullptr};
#endif
  uint16_t read16_(uint16_t a_register);
  int read32_(uint16_t addr_h, uint16_t addr_l);
  void write16_(uint16_t a_register, uint16_t val, bool validate = true);
  float get_local_phase_voltage_(uint8_t phase);
  float get_local_phase_current_(uint8_t phase);
  float get_local_phase_active_power_(uint8_t phase);
  float get_local_phase_reactive_power_(uint8_t phase);
  float get_local_phase_apparent_power_(uint8_t phase);
  float get_local_phase_power_factor_(uint8_t phase);
  float get_local_phase_forward_active_energy_(uint8_t phase);
  float get_local_phase_reverse_active_energy_(uint8_t phase);
  float get_local_phase_angle_(uint8_t phase);
  float get_local_phase_harmonic_active_power_(uint8_t phase);
  float get_local_phase_peak_current_(uint8_t phase);
  float get_phase_voltage_(uint8_t phase);
  float get_phase_voltage_avg_(uint8_t phase);
  float get_phase_current_(uint8_t phase);
  float get_phase_current_avg_(uint8_t phase);
  float get_phase_active_power_(uint8_t phase);
  float get_phase_reactive_power_(uint8_t phase);
  float get_phase_apparent_power_(uint8_t phase);
  float get_phase_power_factor_(uint8_t phase);
  float get_phase_forward_active_energy_(uint8_t phase);
  float get_phase_reverse_active_energy_(uint8_t phase);
  float get_phase_angle_(uint8_t phase);
  float get_phase_harmonic_active_power_(uint8_t phase);
  float get_phase_peak_current_(uint8_t phase);
  float get_frequency_();
  float get_chip_temperature_();
  bool get_publish_interval_flag_() { return publish_interval_flag_; };
  void set_publish_interval_flag_(bool flag) { publish_interval_flag_ = flag; };
  void restore_offset_calibrations_(OffsetCalibrationType type);
  void restore_gain_calibrations_();
  void finish_gain_calibration_(const GainCalibration (&previous)[3]);
  void finish_offset_calibration_(const OffsetCalibration (&previous)[3], OffsetCalibrationType type);
  // Persists verified register values; otherwise rollback() rewrites the previous values and returns their readback.
  // name starts a sentence; noun is used mid-sentence, keeping the log text the calibration helper matches.
  template<typename T, typename F>
  void finish_calibration_(const LogString *name, const LogString *noun, ESPPreferenceObject &preference,
                           const T (&values)[3], bool writes_verified, bool &has_stored, bool &restored,
                           bool (&mismatches)[3], F &&rollback);
  bool clear_calibration_pref_(ESPPreferenceObject &preference, bool &has_stored, bool &restored,
                               bool (&mismatches)[3]);
  void configure_chip_();
  void write_offsets_to_registers_(uint8_t phase, int16_t first_offset, int16_t second_offset,
                                   OffsetCalibrationType type);
  void write_gains_to_registers_();
  void write_thresholds_();
  bool verify_gain_writes_();
  bool verify_offset_writes_(OffsetCalibrationType type);
  bool validate_spi_read_(uint16_t expected, const char *context = nullptr);
  void log_calibration_status_();
  const char *get_calibration_id_();
  void get_cs_summary_(std::span<char, GPIO_SUMMARY_MAX_LEN> buffer);

  struct ATM90E32Phase {
    uint16_t voltage_gain_{0};
    uint16_t ct_gain_{0};
    int16_t voltage_offset_{0};
    int16_t current_offset_{0};
    int16_t active_power_offset_{0};
    int16_t reactive_power_offset_{0};
    float voltage_{0};
    float current_{0};
    float active_power_{0};
    float reactive_power_{0};
    float apparent_power_{0};
    float power_factor_{0};
    float forward_active_energy_{0};
    float reverse_active_energy_{0};
    float phase_angle_{0};
    float harmonic_active_power_{0};
    float peak_current_{0};
    sensor::Sensor *voltage_sensor_{nullptr};
    sensor::Sensor *current_sensor_{nullptr};
    sensor::Sensor *power_sensor_{nullptr};
    sensor::Sensor *reactive_power_sensor_{nullptr};
    sensor::Sensor *apparent_power_sensor_{nullptr};
    sensor::Sensor *power_factor_sensor_{nullptr};
    sensor::Sensor *forward_active_energy_sensor_{nullptr};
    sensor::Sensor *reverse_active_energy_sensor_{nullptr};
    sensor::Sensor *phase_angle_sensor_{nullptr};
    sensor::Sensor *harmonic_active_power_sensor_{nullptr};
    sensor::Sensor *peak_current_sensor_{nullptr};
    uint32_t cumulative_forward_active_energy_{0};
    uint32_t cumulative_reverse_active_energy_{0};
  } phase_[3];

  // JetHome: the per-phase quantities upstream leaves out, and the energies counted from their
  // clear-on-read registers.
  struct JetHomePhase {
    sensor::Sensor *voltage_phase_angle_sensor{nullptr};
    sensor::Sensor *peak_voltage_sensor{nullptr};
    sensor::Sensor *fundamental_power_sensor{nullptr};
    sensor::Sensor *forward_reactive_energy_sensor{nullptr};
    sensor::Sensor *reverse_reactive_energy_sensor{nullptr};
    sensor::Sensor *apparent_energy_sensor{nullptr};
    sensor::Sensor *forward_fundamental_energy_sensor{nullptr};
    sensor::Sensor *reverse_fundamental_energy_sensor{nullptr};
    sensor::Sensor *forward_harmonic_energy_sensor{nullptr};
    sensor::Sensor *reverse_harmonic_energy_sensor{nullptr};
    uint64_t forward_reactive_energy{0};
    uint64_t reverse_reactive_energy{0};
    uint64_t apparent_energy{0};
    uint64_t forward_fundamental_energy{0};
    uint64_t reverse_fundamental_energy{0};
    uint64_t forward_harmonic_energy{0};
    uint64_t reverse_harmonic_energy{0};
  } jh_phase_[3];
  struct JetHomeChip {
    sensor::Sensor *neutral_current_sensor{nullptr};
    sensor::Sensor *total_active_power_sensor{nullptr};
    sensor::Sensor *total_reactive_power_sensor{nullptr};
    sensor::Sensor *total_apparent_power_sensor{nullptr};
    sensor::Sensor *total_power_factor_sensor{nullptr};
    sensor::Sensor *total_fundamental_power_sensor{nullptr};
    sensor::Sensor *total_harmonic_power_sensor{nullptr};
    sensor::Sensor *total_forward_active_energy_sensor{nullptr};
    sensor::Sensor *total_reverse_active_energy_sensor{nullptr};
    sensor::Sensor *total_forward_reactive_energy_sensor{nullptr};
    sensor::Sensor *total_reverse_reactive_energy_sensor{nullptr};
    sensor::Sensor *total_apparent_energy_sensor{nullptr};
    sensor::Sensor *total_forward_fundamental_energy_sensor{nullptr};
    sensor::Sensor *total_reverse_fundamental_energy_sensor{nullptr};
    sensor::Sensor *total_forward_harmonic_energy_sensor{nullptr};
    sensor::Sensor *total_reverse_harmonic_energy_sensor{nullptr};
    uint64_t forward_active_energy{0};
    uint64_t reverse_active_energy{0};
    uint64_t forward_reactive_energy{0};
    uint64_t reverse_reactive_energy{0};
    uint64_t apparent_energy{0};
    uint64_t forward_fundamental_energy{0};
    uint64_t reverse_fundamental_energy{0};
    uint64_t forward_harmonic_energy{0};
    uint64_t reverse_harmonic_energy{0};
  } jh_chip_;
#ifdef USE_BINARY_SENSOR
  struct JetHomeFlag {
    binary_sensor::BinarySensor *sensor;
    uint8_t reg;
    uint16_t mask;
  };
  static constexpr uint8_t JH_MAX_FLAGS = 40;
  JetHomeFlag jh_flags_[JH_MAX_FLAGS]{};
  uint8_t jh_flag_count_{0};
  bool jh_reads_reg_[3]{false, false, false};
  void poll_jethome_status_();
#endif
  GPIOPin *jh_irq0_pin_{nullptr};
  GPIOPin *jh_warnout_pin_{nullptr};
  uint64_t jh_last_irq_ms_{0};
  bool jh_last_warn_{false};
  float jh_threshold_phase_loss_v_{NAN};
  float jh_threshold_neutral_current_a_{NAN};
  void configure_jethome_();
  void dump_jethome_config_();
  void write_jethome_thresholds_(uint16_t min_voltage_gain);
  struct JetHomeSegment {
    uint8_t phi[3];
    uint8_t gain[3];
  };
  struct JetHomeCalibration {
    optional<uint8_t> pga;
    optional<float> phase_degrees;
    optional<int16_t> energy_gain;
    optional<int16_t> fundamental_power_offset;
    optional<int16_t> fundamental_power_gain;
    optional<uint8_t> current_input;
    optional<uint8_t> voltage_input;
    optional<JetHomeSegment> segment;
    optional<uint8_t> voltage_temperature;
  } jh_cal_[3];
  struct JetHomeCompensationReference {
    uint16_t f0;
    int8_t t0;
    uint8_t log_irms0;
    uint8_t log_irms1;
    uint8_t phi_freq;
  };
  optional<JetHomeCompensationReference> jh_compensation_reference_;
  struct JetHomeRegister {
    uint16_t address;
    uint16_t value;
  };
  static constexpr uint8_t JH_MAX_CALIBRATION = 40;
  uint8_t collect_jethome_calibration_(JetHomeRegister (&out)[JH_MAX_CALIBRATION]) const;
  struct JetHomeCurrentTransformer {
    bool enabled{false};
    float reference_turns{0};
    uint8_t reference_pga{0};
    float burden_ohm{0};
    float pga_design_current{0};
    float turns{0};
    float phase_shift{0};
    uint8_t pga{PGA_AUTO};
    float board_phase{0};        // the phase's own phase_compensation, which the shift adds to
    uint16_t reference_gain{0};  // gain_ct as configured
  } jh_ct_[3];
  void prepare_jethome_ct_();
  bool apply_phase_calibration_(uint8_t phase, const JetHomeCalibrationUpdate &update, bool *written);
  // JetHome: the checks before the first write of the two above; each logs why it refuses.
  bool check_phase_calibration_(uint8_t phase, const JetHomeCalibrationUpdate &update) const;
  bool current_transformer_update_(uint8_t phase, float turns, float phase_shift, uint8_t pga,
                                   JetHomeCalibrationUpdate &update) const;
  void write_jethome_calibration_();
  bool verify_jethome_calibration_();
  bool verify_jethome_thresholds_();
  void loop_jethome_();
  void update_jethome_phase_(uint8_t phase);
  void update_jethome_chip_();
  float accumulate_energy_(uint16_t a_register, uint64_t &total);
  bool has_jethome_energy_() const;
  void drain_jethome_energy_();

  OffsetCalibration offset_phase_[3];
  OffsetCalibration config_offset_phase_[3];
  OffsetCalibration power_offset_phase_[3];
  OffsetCalibration config_power_offset_phase_[3];

  GainCalibration gain_phase_[3];
  GainCalibration config_gain_phase_[3];

  bool has_config_voltage_offset_[3]{false, false, false};
  bool has_config_current_offset_[3]{false, false, false};
  bool has_config_active_power_offset_[3]{false, false, false};
  bool has_config_reactive_power_offset_[3]{false, false, false};
  bool has_config_voltage_gain_[3]{false, false, false};
  bool has_config_current_gain_[3]{false, false, false};

  ESPPreferenceObject offset_pref_;
  ESPPreferenceObject power_offset_pref_;
  ESPPreferenceObject gain_calibration_pref_;

  friend class ATM90E32CalibrationTestAccess;

#ifdef USE_TEXT_SENSOR
  text_sensor::TextSensor *phase_status_text_sensor_[3]{nullptr};
#endif
  uint16_t pga_gain_{0x15};
  int line_freq_{60};
  int current_phases_{3};
  bool publish_interval_flag_{false};
  bool peak_current_signed_{false};
  bool enable_offset_calibration_{false};
  bool enable_gain_calibration_{false};
  float threshold_voltage_sag_v_{0.0f};
  float threshold_voltage_peak_v_{0.0f};
  float threshold_current_peak_a_{NAN};  // NAN keeps the legacy OITH register and 65.53 A software limit
  uint16_t frequency_low_threshold_{0};
  uint16_t frequency_high_threshold_{0};
  const char *instance_id_{nullptr};
  bool has_stored_offset_calibration_{false};
  bool has_stored_power_offset_calibration_{false};
  bool has_stored_gain_calibration_{false};
  bool restored_offset_calibration_{false};
  bool restored_power_offset_calibration_{false};
  bool restored_gain_calibration_{false};
  bool calibration_message_printed_{false};
#ifdef USE_TEXT_SENSOR
  bool use_voltage_threshold_flags_{true};
  bool use_current_threshold_flags_{true};
#endif
  bool offset_calibration_mismatch_[3]{false, false, false};
  bool power_offset_calibration_mismatch_[3]{false, false, false};
  bool gain_calibration_mismatch_[3]{false, false, false};

  // Last, so no member below them becomes public
  SUB_SENSOR(freq)
  SUB_SENSOR(chip_temperature)
#ifdef USE_TEXT_SENSOR
  SUB_TEXT_SENSOR(freq_status)
#endif
};

}  // namespace esphome::atm90e32
