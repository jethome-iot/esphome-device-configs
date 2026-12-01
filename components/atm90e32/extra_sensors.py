"""JetHome: the sensors this copy adds to upstream's atm90e32 platform (#382).

sensor.py extends upstream's schemas with these and calls the codegen below, so upstream's file
keeps only a few marked lines.
"""

import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import (
    DEVICE_CLASS_POWER,
    DEVICE_CLASS_REACTIVE_ENERGY,
    DEVICE_CLASS_VOLTAGE,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
    UNIT_DEGREES,
    UNIT_VOLT,
    UNIT_VOLT_AMPS_HOURS,
    UNIT_VOLT_AMPS_REACTIVE_HOURS,
    UNIT_WATT,
)
from esphome.types import ConfigType

CONF_VOLTAGE_PHASE_ANGLE = "voltage_phase_angle"
CONF_PEAK_VOLTAGE = "peak_voltage"
CONF_FUNDAMENTAL_POWER = "fundamental_power"
CONF_FORWARD_REACTIVE_ENERGY = "forward_reactive_energy"
CONF_REVERSE_REACTIVE_ENERGY = "reverse_reactive_energy"
CONF_APPARENT_ENERGY = "apparent_energy"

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
)

_PHASE_SETTERS = {
    CONF_VOLTAGE_PHASE_ANGLE: "set_voltage_phase_angle_sensor",
    CONF_PEAK_VOLTAGE: "set_peak_voltage_sensor",
    CONF_FUNDAMENTAL_POWER: "set_fundamental_power_sensor",
    CONF_FORWARD_REACTIVE_ENERGY: "set_forward_reactive_energy_sensor",
    CONF_REVERSE_REACTIVE_ENERGY: "set_reverse_reactive_energy_sensor",
    CONF_APPARENT_ENERGY: "set_apparent_energy_sensor",
}


async def phase_to_code(var: cg.MockObj, phase: int, config: ConfigType) -> None:
    for key, setter in _PHASE_SETTERS.items():
        if sensor_config := config.get(key):
            sens = await sensor.new_sensor(sensor_config)
            cg.add(getattr(var, setter)(phase, sens))
