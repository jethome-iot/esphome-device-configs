"""The factory calibration of a meter's measuring board, read from meter.cal on its EEPROM and written to the atm90e32."""

import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.const import (
    CONF_ID,
    CONF_LINE_FREQUENCY,
    CONF_PHASE_A,
    CONF_PHASE_B,
    CONF_PHASE_C,
    CONF_PLATFORM,
    PLATFORM_ESP32,
    PLATFORM_HOST,
)
from esphome.core import CORE

CODEOWNERS = ["@jethome-iot"]
DEPENDENCIES = ["jethome_board_info"]
AUTO_LOAD = ["json"]

CONF_METER_ID = "meter_id"
CONF_BOARD_INFO_ID = "board_info_id"
CONF_BOARD_MODEL = "board_model"
CONF_REQUIRED = "required"
# The atm90e32 keys that would give the record's registers a second owner.
CONF_ENABLE_GAIN_CALIBRATION = "enable_gain_calibration"
CONF_ENABLE_OFFSET_CALIBRATION = "enable_offset_calibration"
CONF_CURRENT_INPUT = "current_input"
CONF_VOLTAGE_INPUT = "voltage_input"
# The power-on channel maps the station calibrates on: phase A reads I0 and U0, and so on.
POWER_ON_INPUTS = {
    CONF_PHASE_A: {CONF_CURRENT_INPUT: "I0", CONF_VOLTAGE_INPUT: "U0"},
    CONF_PHASE_B: {CONF_CURRENT_INPUT: "I1", CONF_VOLTAGE_INPUT: "U1"},
    CONF_PHASE_C: {CONF_CURRENT_INPUT: "I2", CONF_VOLTAGE_INPUT: "U2"},
}

meter_calibration_ns = cg.esphome_ns.namespace("meter_calibration")
MeterCalibration = meter_calibration_ns.class_("MeterCalibration", cg.Component)
# Named here rather than imported, as meter_settings does.
ATM90E32Component = cg.esphome_ns.namespace("atm90e32").class_(
    "ATM90E32Component", cg.Component
)
JetHomeBoardInfo = cg.esphome_ns.namespace("jethome_board_info").class_(
    "JetHomeBoardInfo", cg.Component
)


def printable_ascii(value):
    value = cv.string_strict(value)
    if not value or any(not 0x20 <= ord(c) <= 0x7E for c in value):
        raise cv.Invalid("a board model is printable ASCII text, not empty")
    return value


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(MeterCalibration),
            cv.Required(CONF_METER_ID): cv.use_id(ATM90E32Component),
            cv.Required(CONF_BOARD_INFO_ID): cv.use_id(JetHomeBoardInfo),
            cv.Optional(CONF_BOARD_MODEL): printable_ascii,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on([PLATFORM_ESP32, PLATFORM_HOST]),  # host: the test suite
)


def meter_config(full_config, meter_id):
    """The atm90e32 sensor platform entry with that id, or None."""
    for entry in full_config.get("sensor") or []:
        if entry.get(CONF_PLATFORM) == "atm90e32" and str(entry.get(CONF_ID)) == str(
            meter_id
        ):
            return entry
    return None


def _final_validate(config):
    full_config = fv.full_config.get()
    board_id = config[CONF_BOARD_INFO_ID]
    for board in full_config.get("jethome_board_info") or []:
        # Left required, a blank part fails the board info with an error at every boot.
        if str(board.get(CONF_ID)) == str(board_id) and board.get(CONF_REQUIRED, True):
            raise cv.Invalid(
                f"jethome_board_info '{board_id}' needs required: false: a measuring board's "
                "EEPROM is blank until the station has calibrated it",
                path=[CONF_BOARD_INFO_ID],
            )
    meter_id = config[CONF_METER_ID]
    meter = meter_config(full_config, meter_id)
    if meter is None:
        raise cv.Invalid(
            f"'{meter_id}' is not an atm90e32 sensor platform", path=[CONF_METER_ID]
        )
    for key in (CONF_ENABLE_GAIN_CALIBRATION, CONF_ENABLE_OFFSET_CALIBRATION):
        if meter.get(key):
            raise cv.Invalid(
                f"atm90e32 '{meter_id}' has {key}: the factory calibration writes the "
                "same registers",
                path=[CONF_METER_ID],
            )
    for phase, power_on in POWER_ON_INPUTS.items():
        conf = meter.get(phase) or {}
        for key, source in power_on.items():
            if key in conf and str(conf[key]) != source:
                raise cv.Invalid(
                    f"atm90e32 '{meter_id}' {phase} reads another {key} than the station "
                    "calibrates on",
                    path=[CONF_METER_ID],
                )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_meter(await cg.get_variable(config[CONF_METER_ID])))
    cg.add(var.set_board_info(await cg.get_variable(config[CONF_BOARD_INFO_ID])))
    if model := config.get(CONF_BOARD_MODEL):
        cg.add(var.set_board_model(model))
    meter = meter_config(CORE.config, config[CONF_METER_ID])
    cg.add(var.set_line_frequency(meter[CONF_LINE_FREQUENCY].enum_value))
