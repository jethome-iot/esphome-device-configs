#include "meter_settings.h"

#include <cmath>

#include "esphome/core/alloc_helpers.h"
#include "esphome/core/log.h"

namespace esphome::meter_settings {

static const char *const TAG = "meter_settings";
static_assert(PGA_AUTO == atm90e32::ATM90E32Component::PGA_AUTO, "meter.json's auto is the meter's");

// The select's options, in the order of its index: auto, then the PGA codes 0-2.
static const char *const PGA_OPTIONS[] = {"auto", "1x", "2x", "4x"};

static size_t pga_index(uint8_t pga) { return pga == PGA_AUTO ? 0 : pga + 1u; }

// --- The entities ---

void MeterNumber::control(float value) { this->parent_->control_number_(this->phase_, this->field_, value); }

MeterSelect::MeterSelect(MeterSettings *parent, uint8_t phase) : parent_(parent), phase_(phase) {
  this->traits.set_options_static(PGA_OPTIONS, 4);
}

void MeterSelect::control(size_t index) { this->parent_->control_pga_(this->phase_, index); }

// --- Setup ---

void MeterSettings::setup() {
  // Before any change: what reset() goes back to.
  for (uint8_t phase = 0; phase < PHASES; phase++) {
    const auto ct = this->meter_->get_current_transformer(phase);
    this->has_[phase] = ct.turns > 0;
    this->defaults_[phase] = {ct.turns, ct.phase_shift, ct.pga};
    // The build sized the shift's range around the YAML's board phase; a factory calibration
    // written since may have put another there, and PhiX holds the two together.
    if (this->entities_[phase].phase_shift != nullptr && this->has_[phase]) {
      const float board = this->meter_->get_board_phase(phase);
      auto &traits = this->entities_[phase].phase_shift->traits;
      traits.set_min_value(std::round((-this->max_phase_shift() - board) * 1000.0f) / 1000.0f);
      traits.set_max_value(std::round((this->max_phase_shift() - board) * 1000.0f) / 1000.0f);
    }
  }
  this->load_();
  for (uint8_t phase = 0; phase < PHASES; phase++) {
    const PhaseRecord record = this->file_.record(phase);
    if (record.empty())
      continue;
    const char name = phase_letter(phase);
    // A record that is not applied stays in the table, so the next write of the file keeps it: a
    // chip that failed or refused once may take it at the next boot, and another firmware may have
    // the transformer this one lacks.
    if (!this->has_[phase]) {
      ESP_LOGW(TAG, "meter.json: phase %c has no current transformer; its record is kept, not applied", name);
      continue;
    }
    this->applied_[phase] = false;
    if (this->meter_->is_failed()) {
      ESP_LOGW(TAG, "meter.json: phase %c not applied, the meter failed setup; the record is kept", name);
      continue;
    }
    if (this->write_(phase, this->merge_(phase, record))) {
      this->applied_[phase] = true;
    } else {
      ESP_LOGW(TAG, "meter.json: the meter refused phase %c's record; it is kept, and the YAML values run", name);
    }
  }
  for (uint8_t phase = 0; phase < PHASES; phase++) {
    if (this->has_[phase])
      this->publish_(phase);
  }
}

void MeterSettings::load_() {
  this->file_loaded_ = true;
  // The keeper has set up by now: no mount means it failed, and there is no file to read.
  if (!this->can_save()) {
    ESP_LOGW(TAG, "Storage unavailable: meter.json not read, the YAML values run");
    return;
  }
  if (!this->file_.load_from_file(this->keeper_->get_storage(), this->keeper_->get_config_dir())) {
    // Left as it is for a person to fix: a save would write over the calibration it holds.
    this->file_loaded_ = false;
    for (uint8_t phase = 0; phase < PHASES; phase++)
      this->file_.set_record(phase, PhaseRecord{});
    ESP_LOGE(TAG, "meter.json did not load: the YAML values run, and no change is taken until it is fixed and "
                  "the device rebooted");
  } else if (!this->file_.whole()) {
    // Its records run; a write would drop what this firmware skipped, so none is made.
    this->file_loaded_ = false;
    ESP_LOGE(TAG, "meter.json holds what this firmware does not read: the records it read run, and no change is "
                  "taken until it is fixed and the device rebooted");
  }
}

void MeterSettings::dump_config() {
  ESP_LOGCONFIG(TAG, "Meter settings:");
  for (uint8_t phase = 0; phase < PHASES; phase++) {
    if (!this->has_[phase])
      continue;
    const Setting setting = this->setting(phase);
    ESP_LOGCONFIG(TAG, "  Phase %c: %.2f turns, phase shift %.3f°, PGA %s%s", phase_letter(phase), setting.turns,
                  setting.phase_shift, pga_name(setting.pga),
                  !this->stored(phase)    ? ""
                  : this->applied_[phase] ? " (meter.json)"
                                          : " (meter.json, not applied)");
  }
}

// --- Reading and changing ---

MeterSettings::Setting MeterSettings::merge_(uint8_t phase, const PhaseRecord &record) const {
  const Setting &defaults = this->defaults_[phase];
  return {record.turns.value_or(defaults.turns), record.phase_shift.value_or(defaults.phase_shift),
          record.pga.value_or(defaults.pga)};
}

MeterSettings::Setting MeterSettings::setting(uint8_t phase) const {
  return this->merge_(phase, this->file_.record(phase));
}

MeterSettings::Setting MeterSettings::active(uint8_t phase) const {
  // A meter that failed setup runs nothing of ours: its YAML values stand, and a stored record
  // shows as not applied.
  if (this->meter_ == nullptr || this->meter_->is_failed())
    return this->defaults_[phase];
  const auto running = this->meter_->get_current_transformer(phase);
  return {running.turns, running.phase_shift, running.pga};
}

static bool same(const atm90e32::ATM90E32Component::CurrentTransformerSetting &a,
                 const atm90e32::ATM90E32Component::CurrentTransformerSetting &b) {
  return a.turns == b.turns && a.phase_shift == b.phase_shift && a.pga == b.pga;
}

bool MeterSettings::write_(uint8_t phase, const Setting &next) {
  const auto before = this->meter_->get_current_transformer(phase);
  if (this->meter_->apply_current_transformer(phase, next.turns, next.phase_shift, next.pga))
    return true;
  // A write the chip did not read back still moved the meter's model: back to what it ran.
  if (!same(before, this->meter_->get_current_transformer(phase)) &&
      !this->meter_->apply_current_transformer(phase, before.turns, before.phase_shift, before.pga))
    ESP_LOGE(TAG, "Phase %c: the previous transformer setting did not go back either", phase_letter(phase));
  return false;
}

bool MeterSettings::save_file_() {
  this->keeper_->ensure_config_dir();
  return this->file_.save_to_file(this->keeper_->get_storage(), this->keeper_->get_config_dir());
}

static MeterSettings::Result fail(MeterSettings::Result result, std::string why, std::string *error) {
  ESP_LOGW(TAG, "%s", why.c_str());
  if (error != nullptr)
    *error = std::move(why);
  return result;
}

MeterSettings::Result MeterSettings::commit_(uint8_t phase, const PhaseRecord &record, std::string *error) {
  const char name = phase_letter(phase);
  if (!this->file_loaded_)
    return fail(Result::UNAVAILABLE, "meter.json did not load whole; fix it and reboot", error);
  if (this->meter_->is_failed())
    return fail(Result::FAILED, "The meter failed its setup; nothing was written", error);
  const Setting next = this->merge_(phase, record);
  // Asked before anything is written: a setting the chip cannot run is the request's fault, a write
  // that fails after it the device's.
  if (!this->meter_->can_apply_current_transformer(phase, next.turns, next.phase_shift, next.pga)) {
    return fail(
        Result::REFUSED,
        str_sprintf("The meter refused phase %c at %.2f turns, phase shift %.3f, PGA %s; the device log says why", name,
                    next.turns, next.phase_shift, pga_name(next.pga)),
        error);
  }
  // The chip first: a write it does not read back puts the meter back on what it ran, and nothing
  // else has moved. Only a setting the chip runs reaches the record and the file.
  if (!this->write_(phase, next)) {
    this->publish_(phase);
    return fail(Result::FAILED, str_sprintf("The meter did not take phase %c's setting; the device log says why", name),
                error);
  }
  const bool changed = !(record == this->file_.record(phase));
  this->file_.set_record(phase, record);
  this->applied_[phase] = true;
  this->publish_(phase);
  if (!this->can_save()) {
    ESP_LOGW(TAG, "Storage unavailable: phase %c's change lasts until the next reboot only", name);
  } else if (changed || this->file_behind_) {
    // A file behind the table is written even when this record did not change: a retry of the same
    // save is what a person does after a "not written".
    if (!this->save_file_()) {
      // The chip runs it and the table holds it, so the next save of any phase that succeeds keeps it.
      this->file_behind_ = true;
      ESP_LOGW(TAG,
               "meter.json was not written: phase %c's change lasts until the next reboot unless a later save "
               "succeeds",
               name);
      return fail(Result::FAILED, "meter.json was not written; the change runs until the next reboot", error);
    }
    this->file_behind_ = false;
  }
  return Result::OK;
}

MeterSettings::Result MeterSettings::change(uint8_t phase, const PhaseRecord &update, std::string *error) {
  if (!this->has_phase(phase)) {
    return fail(Result::REFUSED,
                str_sprintf("Phase %c has no current transformer", phase < PHASES ? phase_letter(phase) : '?'), error);
  }
  if (update.empty())
    return fail(Result::REFUSED, "Nothing to change: give turns, phase_shift or pga", error);
  if (update.turns.has_value() && !valid_turns(*update.turns))
    return fail(Result::REFUSED, str_sprintf("'turns' must be above 0 and at most %.0f", MAX_TURNS), error);
  if (update.phase_shift.has_value() && !valid_phase_shift(*update.phase_shift))
    return fail(Result::REFUSED, "'phase_shift' must be a number of degrees", error);
  if (update.pga.has_value() && pga_name(*update.pga) == nullptr)
    return fail(Result::REFUSED, "'pga' must be auto, 1x, 2x or 4x", error);

  // A record the chip does not run is not what the user sees: the change goes over the values that
  // run, and the whole setting replaces the record.
  PhaseRecord record = this->file_.record(phase);
  if (!this->applied_[phase]) {
    const Setting running = this->active(phase);
    record = PhaseRecord{running.turns, running.phase_shift, running.pga};
  }
  if (update.turns.has_value())
    record.turns = update.turns;
  if (update.phase_shift.has_value())
    record.phase_shift = update.phase_shift;
  if (update.pga.has_value())
    record.pga = update.pga;
  const Result result = this->commit_(phase, record, error);
  if (result == Result::OK) {
    const Setting next = this->setting(phase);
    ESP_LOGI(TAG, "Phase %c: %.2f turns, phase shift %.3f, PGA %s", phase_letter(phase), next.turns, next.phase_shift,
             pga_name(next.pga));
  }
  return result;
}

MeterSettings::Result MeterSettings::reset(uint8_t phase, std::string *error) {
  if (!this->has_phase(phase)) {
    return fail(Result::REFUSED,
                str_sprintf("Phase %c has no current transformer", phase < PHASES ? phase_letter(phase) : '?'), error);
  }
  // The chip takes the YAML values first; only then does the record go.
  const Result result = this->commit_(phase, PhaseRecord{}, error);
  if (result == Result::OK)
    ESP_LOGI(TAG, "Phase %c back to its YAML values", phase_letter(phase));
  return result;
}

void MeterSettings::publish_(uint8_t phase) {
  const Setting setting = this->active(phase);
  const Entities &entities = this->entities_[phase];
  if (entities.turns != nullptr)
    entities.turns->publish_state(setting.turns);
  if (entities.phase_shift != nullptr)
    entities.phase_shift->publish_state(setting.phase_shift);
  if (entities.pga != nullptr)
    entities.pga->publish_state(pga_index(setting.pga));
}

void MeterSettings::control_number_(uint8_t phase, NumberField field, float value) {
  PhaseRecord update;
  if (field == NumberField::TURNS) {
    update.turns = value;
  } else {
    update.phase_shift = value;
  }
  // A refused value: the entity shows the one still in force.
  if (this->change(phase, update) != Result::OK)
    this->publish_(phase);
}

void MeterSettings::control_pga_(uint8_t phase, size_t index) {
  PhaseRecord update;
  update.pga = index == 0 ? PGA_AUTO : static_cast<uint8_t>(index - 1);
  if (this->change(phase, update) != Result::OK)
    this->publish_(phase);
}

}  // namespace esphome::meter_settings
