"""JetHome: the sensors this copy adds to upstream's atm90e32 platform (#382).

sensor.py extends upstream's schemas with these and calls the codegen below, so upstream's file
keeps only a few marked lines.
"""

import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    DEVICE_CLASS_APPARENT_POWER,
    DEVICE_CLASS_CURRENT,
    DEVICE_CLASS_ENERGY,
    DEVICE_CLASS_POWER_FACTOR,
    DEVICE_CLASS_REACTIVE_POWER,
    DEVICE_CLASS_POWER,
    DEVICE_CLASS_REACTIVE_ENERGY,
    DEVICE_CLASS_VOLTAGE,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
    UNIT_AMPERE,
    UNIT_DEGREES,
    UNIT_VOLT,
    UNIT_VOLT_AMPS,
    UNIT_VOLT_AMPS_HOURS,
    UNIT_VOLT_AMPS_REACTIVE,
    UNIT_VOLT_AMPS_REACTIVE_HOURS,
    UNIT_WATT_HOURS,
    UNIT_WATT,
)
from esphome.types import ConfigType

CONF_VOLTAGE_PHASE_ANGLE = "voltage_phase_angle"
CONF_PEAK_VOLTAGE = "peak_voltage"
CONF_FUNDAMENTAL_POWER = "fundamental_power"
CONF_FORWARD_REACTIVE_ENERGY = "forward_reactive_energy"
CONF_REVERSE_REACTIVE_ENERGY = "reverse_reactive_energy"
CONF_APPARENT_ENERGY = "apparent_energy"
CONF_FORWARD_FUNDAMENTAL_ENERGY = "forward_fundamental_energy"
CONF_REVERSE_FUNDAMENTAL_ENERGY = "reverse_fundamental_energy"
CONF_FORWARD_HARMONIC_ENERGY = "forward_harmonic_energy"
CONF_REVERSE_HARMONIC_ENERGY = "reverse_harmonic_energy"
_ACTIVE_ENERGY_PARTS = (
    CONF_FORWARD_FUNDAMENTAL_ENERGY,
    CONF_REVERSE_FUNDAMENTAL_ENERGY,
    CONF_FORWARD_HARMONIC_ENERGY,
    CONF_REVERSE_HARMONIC_ENERGY,
)

PHASE_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_VOLTAGE_PHASE_ANGLE): sensor.sensor_schema(
            unit_of_measurement=UNIT_DEGREES,
            accuracy_decimals=1,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        cv.Optional(CONF_PEAK_VOLTAGE): sensor.sensor_schema(
            unit_of_measurement=UNIT_VOLT,
            accuracy_decimals=1,
            device_class=DEVICE_CLASS_VOLTAGE,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        cv.Optional(CONF_FUNDAMENTAL_POWER): sensor.sensor_schema(
            unit_of_measurement=UNIT_WATT,
            accuracy_decimals=2,
            device_class=DEVICE_CLASS_POWER,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        cv.Optional(CONF_FORWARD_REACTIVE_ENERGY): sensor.sensor_schema(
            unit_of_measurement=UNIT_VOLT_AMPS_REACTIVE_HOURS,
            accuracy_decimals=2,
            device_class=DEVICE_CLASS_REACTIVE_ENERGY,
            state_class=STATE_CLASS_TOTAL_INCREASING,
        ),
        cv.Optional(CONF_REVERSE_REACTIVE_ENERGY): sensor.sensor_schema(
            unit_of_measurement=UNIT_VOLT_AMPS_REACTIVE_HOURS,
            accuracy_decimals=2,
            device_class=DEVICE_CLASS_REACTIVE_ENERGY,
            state_class=STATE_CLASS_TOTAL_INCREASING,
        ),
        # No device class: Home Assistant's energy class takes Wh only, and it has none for VAh.
        cv.Optional(CONF_APPARENT_ENERGY): sensor.sensor_schema(
            unit_of_measurement=UNIT_VOLT_AMPS_HOURS,
            accuracy_decimals=2,
            state_class=STATE_CLASS_TOTAL_INCREASING,
        ),
    }
).extend(
    {
        cv.Optional(key): sensor.sensor_schema(
            unit_of_measurement=UNIT_WATT_HOURS,
            accuracy_decimals=2,
            device_class=DEVICE_CLASS_ENERGY,
            state_class=STATE_CLASS_TOTAL_INCREASING,
        )
        for key in _ACTIVE_ENERGY_PARTS
    }
)

_PHASE_SETTERS = {
    CONF_VOLTAGE_PHASE_ANGLE: "set_voltage_phase_angle_sensor",
    CONF_PEAK_VOLTAGE: "set_peak_voltage_sensor",
    CONF_FUNDAMENTAL_POWER: "set_fundamental_power_sensor",
    CONF_FORWARD_REACTIVE_ENERGY: "set_forward_reactive_energy_sensor",
    CONF_REVERSE_REACTIVE_ENERGY: "set_reverse_reactive_energy_sensor",
    CONF_APPARENT_ENERGY: "set_apparent_energy_sensor",
    **{key: f"set_{key}_sensor" for key in _ACTIVE_ENERGY_PARTS},
}


async def phase_to_code(var: cg.MockObj, phase: int, config: ConfigType) -> None:
    for key, setter in _PHASE_SETTERS.items():
        if sensor_config := config.get(key):
            sens = await sensor.new_sensor(sensor_config)
            cg.add(getattr(var, setter)(phase, sens))


def _measurement(unit, device_class=None, decimals=2):
    kwargs = {
        "unit_of_measurement": unit,
        "accuracy_decimals": decimals,
        "state_class": STATE_CLASS_MEASUREMENT,
    }
    if device_class is not None:
        kwargs["device_class"] = device_class
    return sensor.sensor_schema(**kwargs)


def _energy(unit, device_class=None):
    kwargs = {
        "unit_of_measurement": unit,
        "accuracy_decimals": 2,
        "state_class": STATE_CLASS_TOTAL_INCREASING,
    }
    if device_class is not None:
        kwargs["device_class"] = device_class
    return sensor.sensor_schema(**kwargs)


# Whole-meter sensors, at the platform's top level beside upstream's frequency.
CHIP_SENSORS = {
    "neutral_current": _measurement(UNIT_AMPERE, DEVICE_CLASS_CURRENT, 3),
    "total_active_power": _measurement(UNIT_WATT, DEVICE_CLASS_POWER),
    "total_reactive_power": _measurement(
        UNIT_VOLT_AMPS_REACTIVE, DEVICE_CLASS_REACTIVE_POWER
    ),
    "total_apparent_power": _measurement(UNIT_VOLT_AMPS, DEVICE_CLASS_APPARENT_POWER),
    "total_power_factor": sensor.sensor_schema(
        accuracy_decimals=3,
        device_class=DEVICE_CLASS_POWER_FACTOR,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    "total_fundamental_power": _measurement(UNIT_WATT, DEVICE_CLASS_POWER),
    "total_harmonic_power": _measurement(UNIT_WATT, DEVICE_CLASS_POWER),
    "total_forward_active_energy": _energy(UNIT_WATT_HOURS, DEVICE_CLASS_ENERGY),
    "total_reverse_active_energy": _energy(UNIT_WATT_HOURS, DEVICE_CLASS_ENERGY),
    "total_forward_reactive_energy": _energy(
        UNIT_VOLT_AMPS_REACTIVE_HOURS, DEVICE_CLASS_REACTIVE_ENERGY
    ),
    "total_reverse_reactive_energy": _energy(
        UNIT_VOLT_AMPS_REACTIVE_HOURS, DEVICE_CLASS_REACTIVE_ENERGY
    ),
    # No device class, as for the per-phase apparent energy.
    "total_apparent_energy": _energy(UNIT_VOLT_AMPS_HOURS),
    **{
        f"total_{key}": _energy(UNIT_WATT_HOURS, DEVICE_CLASS_ENERGY)
        for key in _ACTIVE_ENERGY_PARTS
    },
}

CHIP_SCHEMA = cv.Schema(
    {cv.Optional(key): schema for key, schema in CHIP_SENSORS.items()}
)


async def chip_to_code(var: cg.MockObj, config: ConfigType) -> None:
    for key in CHIP_SENSORS:
        if sensor_config := config.get(key):
            sens = await sensor.new_sensor(sensor_config)
            cg.add(getattr(var, f"set_{key}_sensor")(sens))
