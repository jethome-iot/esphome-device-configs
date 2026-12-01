"""The component's YAML schema, which this copy keeps as upstream's: its defaults and refusals."""

import unittest
from pathlib import Path

import esphome.config_validation as cv
from esphome import loader

COMPONENTS = Path(__file__).resolve().parents[3] / "components"
loader.install_meta_finder(COMPONENTS)

from esphome.components.atm90e32 import extra_sensors  # noqa: E402
from esphome.components.atm90e32 import sensor as atm90e32  # noqa: E402


class Copy(unittest.TestCase):
    def test_the_schema_is_this_repository_s_copy(self):
        self.assertEqual(
            Path(atm90e32.__file__).resolve(), COMPONENTS / "atm90e32" / "sensor.py"
        )


class PhaseSchema(unittest.TestCase):
    def test_a_phase_with_no_keys_gets_upstream_s_gains_and_zero_offsets(self):
        config = atm90e32.ATM90E32_PHASE_SCHEMA({})
        self.assertEqual(config["gain_voltage"], 7305)
        self.assertEqual(config["gain_ct"], 27961)
        for key in (
            "offset_voltage",
            "offset_current",
            "offset_active_power",
            "offset_reactive_power",
        ):
            self.assertEqual(config[key], 0)

    def test_a_gain_past_16_bits_is_refused(self):
        for key in ("gain_voltage", "gain_ct"):
            with (
                self.subTest(key=key),
                self.assertRaisesRegex(cv.Invalid, "65535"),
            ):
                atm90e32.ATM90E32_PHASE_SCHEMA({key: 65536})


class ThresholdsSchema(unittest.TestCase):
    def test_sag_given_both_as_a_percentage_and_in_volts_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "voltage_sag_threshold"):
            atm90e32.THRESHOLDS_SCHEMA({"voltage_sag_pct": "80%", "voltage_sag_v": 180})

    def test_a_current_peak_past_the_register_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "65.53"):
            atm90e32.THRESHOLDS_SCHEMA({"current_peak": 70})


class AddedPhaseSensors(unittest.TestCase):
    KEYS = (
        "voltage_phase_angle",
        "peak_voltage",
        "fundamental_power",
        "forward_reactive_energy",
        "reverse_reactive_energy",
        "apparent_energy",
        "forward_fundamental_energy",
        "reverse_fundamental_energy",
        "forward_harmonic_energy",
        "reverse_harmonic_energy",
    )

    def test_each_added_sensor_is_accepted_on_a_phase(self):
        for key in self.KEYS:
            with self.subTest(key=key):
                config = atm90e32.ATM90E32_PHASE_SCHEMA({key: {"name": key}})
                self.assertIn(key, config)

    def test_an_added_sensor_that_is_not_a_sensor_block_is_refused(self):
        for key in self.KEYS:
            with self.subTest(key=key), self.assertRaises(cv.Invalid):
                atm90e32.ATM90E32_PHASE_SCHEMA({key: 5})

    def test_the_energies_count_up_and_carry_their_units(self):
        config = atm90e32.ATM90E32_PHASE_SCHEMA(
            {
                "forward_reactive_energy": {"name": "q"},
                "apparent_energy": {"name": "s"},
            }
        )
        self.assertEqual(
            config["forward_reactive_energy"]["unit_of_measurement"], "varh"
        )
        self.assertEqual(
            config["forward_reactive_energy"]["state_class"], "total_increasing"
        )
        self.assertEqual(config["apparent_energy"]["unit_of_measurement"], "VAh")
        self.assertNotIn("device_class", config["apparent_energy"])


class AddedChipSensors(unittest.TestCase):
    def test_each_whole_meter_sensor_is_accepted(self):
        for key in extra_sensors.CHIP_SENSORS:
            with self.subTest(key=key):
                config = extra_sensors.CHIP_SCHEMA({key: {"name": key}})
                self.assertIn(key, config)

    def test_a_whole_meter_sensor_that_is_not_a_sensor_block_is_refused(self):
        for key in extra_sensors.CHIP_SENSORS:
            with self.subTest(key=key), self.assertRaises(cv.Invalid):
                extra_sensors.CHIP_SCHEMA({key: 5})

    def test_the_platform_schema_takes_them_beside_upstream_s_keys(self):
        keys = {str(k) for k in atm90e32.CONFIG_SCHEMA.validators[0].schema}
        for key in extra_sensors.CHIP_SENSORS:
            self.assertIn(key, keys)
        self.assertIn("frequency", keys)


if __name__ == "__main__":
    unittest.main()
