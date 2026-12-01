"""JetHome: the chip's EMM status flags as binary sensors (#382).

Each flag is a bit of EMMState0 or EMMState1 (datasheet pp. 60-61), of CRCErrStatus (p. 66), or
the WarnOut output. The component reads them at each update, and at once when its IRQ0 pin fires.
"""

import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_PHASE_A,
    CONF_PHASE_B,
    CONF_PHASE_C,
    DEVICE_CLASS_PROBLEM,
    ENTITY_CATEGORY_DIAGNOSTIC,
)
from esphome.types import ConfigType

from .sensor import ATM90E32Component

CONF_ATM90E32_ID = "atm90e32_id"

EMMSTATE0, EMMSTATE1, CRCERRSTATUS, WARNOUT = 0, 1, 2, 3

# Per phase A, B, C: (register, bit of phase A, bit of phase B, bit of phase C).
PHASE_FLAGS = {
    "over_current": (EMMSTATE0, 15, 14, 13),
    "over_voltage": (EMMSTATE0, 12, 11, 10),
    "voltage_sag": (EMMSTATE1, 14, 13, 12),
    "phase_loss": (EMMSTATE1, 10, 9, 8),
    # PERegXPST / QERegXPST: set while the phase's energy register counts negative.
    "active_energy_reverse": (EMMSTATE1, 2, 1, 0),
    "reactive_energy_reverse": (EMMSTATE1, 6, 5, 4),
}

# Whole meter: (register, bit).
CHIP_FLAGS = {
    "voltage_sequence_error": (EMMSTATE0, 9),
    "current_sequence_error": (EMMSTATE0, 8),
    "neutral_over_current": (EMMSTATE0, 7),
    "reactive_no_load": (EMMSTATE0, 6),
    "active_no_load": (EMMSTATE0, 5),
    "apparent_no_load": (EMMSTATE0, 4),
    "cf1_reverse": (EMMSTATE0, 3),
    "cf2_reverse": (EMMSTATE0, 2),
    "cf3_reverse": (EMMSTATE0, 1),
    "cf4_reverse": (EMMSTATE0, 0),
    "frequency_high": (EMMSTATE1, 15),
    "frequency_low": (EMMSTATE1, 11),
    "total_reactive_energy_reverse": (EMMSTATE1, 7),
    "total_active_energy_reverse": (EMMSTATE1, 3),
    "configuration_crc_error": (CRCERRSTATUS, 0),
    "internal_crc_error": (CRCERRSTATUS, 1),
    "warning": (WARNOUT, 0),
}

# The errors are problems; the rest are states a meter is expected to pass through.
PROBLEMS = {
    "over_current",
    "over_voltage",
    "voltage_sag",
    "phase_loss",
    "voltage_sequence_error",
    "current_sequence_error",
    "neutral_over_current",
    "frequency_high",
    "frequency_low",
    "configuration_crc_error",
    "internal_crc_error",
    "warning",
}


def _flag_schema(key: str) -> cv.Schema:
    if key in PROBLEMS:
        return binary_sensor.binary_sensor_schema(
            device_class=DEVICE_CLASS_PROBLEM,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        )
    return binary_sensor.binary_sensor_schema(
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC
    )


PHASE_SCHEMA = cv.Schema({cv.Optional(key): _flag_schema(key) for key in PHASE_FLAGS})

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ATM90E32_ID): cv.use_id(ATM90E32Component),
        cv.Optional(CONF_PHASE_A): PHASE_SCHEMA,
        cv.Optional(CONF_PHASE_B): PHASE_SCHEMA,
        cv.Optional(CONF_PHASE_C): PHASE_SCHEMA,
        **{cv.Optional(key): _flag_schema(key) for key in CHIP_FLAGS},
    }
)


async def to_code(config: ConfigType) -> None:
    parent = await cg.get_variable(config[CONF_ATM90E32_ID])
    for phase, phase_key in enumerate((CONF_PHASE_A, CONF_PHASE_B, CONF_PHASE_C)):
        for key, (reg, *bits) in PHASE_FLAGS.items():
            if flag_config := config.get(phase_key, {}).get(key):
                sens = await binary_sensor.new_binary_sensor(flag_config)
                cg.add(parent.add_status_flag(sens, reg, 1 << bits[phase]))
    for key, (reg, bit) in CHIP_FLAGS.items():
        if flag_config := config.get(key):
            sens = await binary_sensor.new_binary_sensor(flag_config)
            cg.add(parent.add_status_flag(sens, reg, 1 << bit))
