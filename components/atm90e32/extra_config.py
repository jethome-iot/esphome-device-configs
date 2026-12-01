"""JetHome: what this copy adds to upstream's atm90e32 configuration.

The IRQ0 and WarnOut pins and two thresholds (#382), and the calibration and input registers
(#383). sensor.py extends upstream's schemas with these and calls the codegen below.
"""

import logging
import math

import esphome.codegen as cg
from esphome import automation
from esphome import pins
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_LINE_FREQUENCY,
    CONF_PHASE_A,
    CONF_PHASE_B,
    CONF_PHASE_C,
)
from esphome.core import CORE
from esphome.types import ConfigType

from . import CONF_ATM90E32_ID, ATM90E32Component, atm90e32_ns

_LOGGER = logging.getLogger(__name__)

CONF_IRQ0_PIN = "irq0_pin"
CONF_WARNOUT_PIN = "warnout_pin"
CONF_VOLTAGE_PHASE_LOSS_V = "voltage_phase_loss_v"
CONF_NEUTRAL_CURRENT_WARNING = "neutral_current_warning"

# Both are the chip's outputs, high when asserted; a board that inverts them says so in the pin.
PIN_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_IRQ0_PIN): pins.gpio_input_pin_schema,
        cv.Optional(CONF_WARNOUT_PIN): pins.gpio_input_pin_schema,
    }
)

THRESHOLDS_SCHEMA = cv.Schema(
    {
        # PhaseLossTh (09H): a phase whose voltage falls below this is lost (p. 45).
        cv.Optional(CONF_VOLTAGE_PHASE_LOSS_V): cv.All(
            cv.voltage, cv.positive_not_null_float
        ),
        # InWarnTh (0AH): the calculated neutral current above which INOv0ST sets, in mA (p. 46).
        cv.Optional(CONF_NEUTRAL_CURRENT_WARNING): cv.All(
            cv.current, cv.float_range(min=0, min_included=False, max=65.535)
        ),
    }
)


PHASES = (CONF_PHASE_A, CONF_PHASE_B, CONF_PHASE_C)

CONF_GAIN_PGA = "gain_pga"
CONF_PHASE_COMPENSATION = "phase_compensation"
CONF_GAIN_ENERGY = "gain_energy"
CONF_OFFSET_FUNDAMENTAL_POWER = "offset_fundamental_power"
CONF_GAIN_FUNDAMENTAL_POWER = "gain_fundamental_power"
CONF_CURRENT_INPUT = "current_input"
CONF_VOLTAGE_INPUT = "voltage_input"
CONF_SEGMENT_COMPENSATION = "segment_compensation"
CONF_VOLTAGE_TEMPERATURE_COMPENSATION = "voltage_temperature_compensation"
CONF_COMPENSATION_REFERENCE = "compensation_reference"

# MMode1 codes (p. 57) for one ADC input.
PGA_CODES = {"1X": 0, "2X": 1, "4X": 2}
# ChannelMapI/U source codes (pp. 42-43). Code 3 and 7 are both a fixed zero.
INPUTS = {"I0": 0, "I1": 1, "I2": 2, "ZERO": 3, "U0": 4, "U1": 5, "U2": 6}
DEFAULT_CURRENT_INPUTS = ("I0", "I1", "I2")

# The section 3.9 fields are register bytes: the datasheet gives their formulas but not whether
# the chip reads them signed, so they go in as written.
REGISTER_BYTE = cv.int_range(min=0, max=255)
REGISTER_WORD_SIGNED = cv.int_range(min=-32768, max=32767)
THREE_BYTES = cv.All(cv.ensure_list(REGISTER_BYTE), cv.Length(min=3, max=3))

PHASE_CALIBRATION_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_GAIN_PGA): cv.enum(PGA_CODES, upper=True),
        # Degrees; positive delays the current, negative the voltage (PhiX bit 15).
        cv.Optional(CONF_PHASE_COMPENSATION): cv.float_,
        cv.Optional(CONF_GAIN_ENERGY): REGISTER_WORD_SIGNED,  # PQGainX
        cv.Optional(CONF_OFFSET_FUNDAMENTAL_POWER): REGISTER_WORD_SIGNED,  # PoffsetXF
        cv.Optional(CONF_GAIN_FUNDAMENTAL_POWER): REGISTER_WORD_SIGNED,  # PGainXF
        cv.Optional(CONF_CURRENT_INPUT): cv.enum(INPUTS, upper=True),
        cv.Optional(CONF_VOLTAGE_INPUT): cv.enum(INPUTS, upper=True),
        # Segments 0 (above Irms0), 1 and 2 (below Irms1): PhiXIrms01/2 and GainXIrms01/2.
        cv.Optional(CONF_SEGMENT_COMPENSATION): cv.Schema(
            {cv.Required("phase"): THREE_BYTES, cv.Required("gain"): THREE_BYTES}
        ),
        cv.Optional(CONF_VOLTAGE_TEMPERATURE_COMPENSATION): REGISTER_BYTE,  # UGainTX
    }
)

CHIP_CALIBRATION_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_COMPENSATION_REFERENCE): cv.Schema(
            {
                # F0 in 0.01 Hz; left out, the line frequency.
                cv.Optional("nominal_frequency"): cv.All(
                    cv.frequency, cv.float_range(min=0, max=655.35)
                ),
                cv.Optional("nominal_temperature", default=25): cv.int_range(
                    min=-128, max=127
                ),
                cv.Optional("log_irms0", default=0): REGISTER_BYTE,
                cv.Optional("log_irms1", default=0): REGISTER_BYTE,
                cv.Optional("frequency_phase", default=0): REGISTER_BYTE,  # PhiFreqComp
            }
        ),
    }
)


def max_phase_compensation(line_frequency: int) -> float:
    """PhiX's 255 cycles of 2.048 MHz, in degrees of the line: 2.241 at 50 Hz, 2.689 at 60 Hz."""
    return 255 * 360 * line_frequency / 2.048e6


def validate_calibration(config: ConfigType) -> ConfigType:
    line_frequency = int(config[CONF_LINE_FREQUENCY].enum_value)
    limit = max_phase_compensation(line_frequency)
    pga_by_input: dict[str, tuple[str, str]] = {}
    for index, phase in enumerate(PHASES):
        conf = config.get(phase)
        if conf is None:
            continue
        degrees = conf.get(CONF_PHASE_COMPENSATION)
        if degrees is not None and abs(degrees) > limit:
            raise cv.Invalid(
                f"{phase}.{CONF_PHASE_COMPENSATION} ({degrees}) is past the {limit:.3f} degrees "
                f"the chip can delay a channel at {line_frequency} Hz."
            )
        pga = conf.get(CONF_GAIN_PGA)
        if pga is None:
            continue
        source = str(conf.get(CONF_CURRENT_INPUT, DEFAULT_CURRENT_INPUTS[index]))
        if source not in DEFAULT_CURRENT_INPUTS:
            raise cv.Invalid(
                f"{phase}.{CONF_GAIN_PGA} needs a current input (I0-I2) to set; "
                f"{phase}.{CONF_CURRENT_INPUT} is {source}."
            )
        # The PGA belongs to an ADC input, not a phase: two phases on one input share it.
        if source in pga_by_input and pga_by_input[source][1] != str(pga):
            other = pga_by_input[source][0]
            raise cv.Invalid(
                f"{phase} and {other} read current input {source} with different {CONF_GAIN_PGA}; "
                "the PGA belongs to the input."
            )
        pga_by_input[source] = (phase, str(pga))
    return config


def validate_thresholds(config: ConfigType) -> ConfigType:
    """Refuses a phase loss level PhaseLossTh cannot hold, as upstream refuses a sag level."""
    level = config["thresholds"].get(CONF_VOLTAGE_PHASE_LOSS_V)
    if level is None:
        return config
    gains = [
        config[phase]["gain_voltage"]
        for phase in (CONF_PHASE_A, CONF_PHASE_B, CONF_PHASE_C)
        if phase in config
    ]
    if not gains or 0 in gains:
        raise cv.Invalid(
            f"thresholds.{CONF_VOLTAGE_PHASE_LOSS_V} needs at least one phase and a nonzero "
            "gain_voltage on every configured phase."
        )
    # The register is written at the lowest gain, which gives the lowest ceiling.
    limit = 65535 * min(gains) / (100 * math.sqrt(2) * 16384)
    if level > limit:
        raise cv.Invalid(
            f"thresholds.{CONF_VOLTAGE_PHASE_LOSS_V} ({level:.1f}) cannot fit the 16-bit register "
            f"with gain_voltage: {min(gains)}; the highest value that fits is {limit:.1f}."
        )
    return config


def _has_status_flags(meter_id: str) -> bool:
    for entry in CORE.config.get("binary_sensor", []) or []:
        if entry.get("platform") != "atm90e32":
            continue
        ref = entry.get(CONF_ATM90E32_ID)
        if ref is not None and str(ref) == meter_id:
            return True
    return False


async def to_code(var: cg.MockObj, config: ConfigType, thresholds: ConfigType) -> None:
    for index, phase in enumerate(PHASES):
        conf = config.get(phase)
        if conf is None:
            continue
        for key, setter in (
            (CONF_GAIN_PGA, var.set_pga_code),
            (CONF_PHASE_COMPENSATION, var.set_phase_compensation),
            (CONF_GAIN_ENERGY, var.set_energy_gain),
            (CONF_OFFSET_FUNDAMENTAL_POWER, var.set_fundamental_power_offset),
            (CONF_GAIN_FUNDAMENTAL_POWER, var.set_fundamental_power_gain),
            (CONF_CURRENT_INPUT, var.set_current_input),
            (CONF_VOLTAGE_INPUT, var.set_voltage_input),
            (
                CONF_VOLTAGE_TEMPERATURE_COMPENSATION,
                var.set_voltage_temperature_compensation,
            ),
        ):
            if key in conf:
                cg.add(setter(index, conf[key]))
        if segment := conf.get(CONF_SEGMENT_COMPENSATION):
            cg.add(
                var.set_segment_compensation(index, *segment["phase"], *segment["gain"])
            )
    if reference := config.get(CONF_COMPENSATION_REFERENCE):
        f0 = reference.get("nominal_frequency", config[CONF_LINE_FREQUENCY].enum_value)
        cg.add(
            var.set_compensation_reference(
                round(f0 * 100),
                reference["nominal_temperature"],
                reference["log_irms0"],
                reference["log_irms1"],
                reference["frequency_phase"],
            )
        )
    # The pins only make the status flags immediate; without the binary_sensor platform they do
    # nothing, which a config should not have to discover on the meter.
    pins = [key for key in (CONF_IRQ0_PIN, CONF_WARNOUT_PIN) if key in config]
    if pins and not _has_status_flags(str(config[CONF_ID])):
        _LOGGER.warning(
            "atm90e32 %s: %s set, but no atm90e32 binary_sensor reads this meter's status flags; "
            "the pins do nothing without one.",
            config[CONF_ID],
            " and ".join(pins),
        )
    if CONF_IRQ0_PIN in config:
        cg.add(var.set_irq0_pin(await cg.gpio_pin_expression(config[CONF_IRQ0_PIN])))
    if CONF_WARNOUT_PIN in config:
        cg.add(
            var.set_warnout_pin(await cg.gpio_pin_expression(config[CONF_WARNOUT_PIN]))
        )
    if CONF_VOLTAGE_PHASE_LOSS_V in thresholds:
        cg.add(var.set_threshold_phase_loss_v(thresholds[CONF_VOLTAGE_PHASE_LOSS_V]))
    if CONF_NEUTRAL_CURRENT_WARNING in thresholds:
        cg.add(
            var.set_threshold_neutral_current_a(
                thresholds[CONF_NEUTRAL_CURRENT_WARNING]
            )
        )


# atm90e32.set_calibration: one phase's gains and calibration registers, written at run time.
SetCalibrationAction = atm90e32_ns.class_("SetCalibrationAction", automation.Action)
CONF_PHASE = "phase"
PHASE_CODES = {"A": 0, "B": 1, "C": 2}
# The higher of the two lines' ceilings; the chip clamps to its field at the line in use.
MAX_PHASE_COMPENSATION = max_phase_compensation(60)

_ACTION_VALUES = (
    ("gain_voltage", cv.uint16_t, cg.uint16, "set_gain_voltage"),
    ("gain_ct", cv.uint16_t, cg.uint16, "set_gain_ct"),
    (CONF_GAIN_PGA, cv.enum(PGA_CODES, upper=True), cg.uint8, "set_gain_pga"),
    (
        CONF_PHASE_COMPENSATION,
        cv.float_range(min=-MAX_PHASE_COMPENSATION, max=MAX_PHASE_COMPENSATION),
        cg.float_,
        "set_phase_compensation",
    ),
    (CONF_GAIN_ENERGY, REGISTER_WORD_SIGNED, cg.int16, "set_gain_energy"),
    (
        CONF_OFFSET_FUNDAMENTAL_POWER,
        REGISTER_WORD_SIGNED,
        cg.int16,
        "set_offset_fundamental_power",
    ),
    (
        CONF_GAIN_FUNDAMENTAL_POWER,
        REGISTER_WORD_SIGNED,
        cg.int16,
        "set_gain_fundamental_power",
    ),
)

SET_CALIBRATION_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Required(CONF_ID): cv.use_id(ATM90E32Component),
            cv.Required(CONF_PHASE): cv.enum(PHASE_CODES, upper=True),
            **{
                cv.Optional(key): cv.templatable(validator)
                for key, validator, _, _ in _ACTION_VALUES
            },
        }
    ),
    cv.has_at_least_one_key(*(key for key, _, _, _ in _ACTION_VALUES)),
)


@automation.register_action(
    "atm90e32.set_calibration",
    SetCalibrationAction,
    SET_CALIBRATION_SCHEMA,
    synchronous=True,
)
async def set_calibration_to_code(config, action_id, template_arg, args):
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])
    cg.add(var.set_phase(config[CONF_PHASE].enum_value))
    for key, _, type_, setter in _ACTION_VALUES:
        if key in config:
            value = await cg.templatable(config[key], args, type_)
            cg.add(getattr(var, setter)(value))
    return var
