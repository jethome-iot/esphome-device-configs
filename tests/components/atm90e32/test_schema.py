"""The component's YAML schema, which this copy keeps as upstream's: its defaults and refusals."""

import unittest
from pathlib import Path

import esphome.config_validation as cv
from esphome import loader

COMPONENTS = Path(__file__).resolve().parents[3] / "components"
loader.install_meta_finder(COMPONENTS)

from esphome.components.atm90e32 import binary_sensor as flags  # noqa: E402
from esphome.components.atm90e32 import extra_config, extra_sensors  # noqa: E402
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


class StatusFlags(unittest.TestCase):
    def test_every_flag_names_a_register_and_a_bit_the_datasheet_has(self):
        for key, (reg, *bits) in flags.PHASE_FLAGS.items():
            with self.subTest(key=key):
                self.assertIn(reg, (flags.EMMSTATE0, flags.EMMSTATE1))
                self.assertEqual(len(bits), 3)
                self.assertTrue(all(0 <= b <= 15 for b in bits))
        for key, (reg, bit) in flags.CHIP_FLAGS.items():
            with self.subTest(key=key):
                self.assertIn(reg, (0, 1, 2, 3))
                self.assertTrue(0 <= bit <= 15)

    def test_no_two_flags_share_a_bit(self):
        seen = set()
        for reg, *bits in flags.PHASE_FLAGS.values():
            seen.update((reg, b) for b in bits)
        for reg, bit in flags.CHIP_FLAGS.values():
            self.assertNotIn((reg, bit), seen)
            seen.add((reg, bit))
        self.assertEqual(len(seen), 3 * len(flags.PHASE_FLAGS) + len(flags.CHIP_FLAGS))

    def test_phase_flags_sit_under_a_phase_and_whole_meter_flags_at_the_top(self):
        top = {str(k) for k in flags.CONFIG_SCHEMA.schema}
        phase = {str(k) for k in flags.PHASE_SCHEMA.schema}
        self.assertEqual(phase, set(flags.PHASE_FLAGS))
        self.assertTrue(set(flags.CHIP_FLAGS) <= top)
        self.assertFalse(set(flags.PHASE_FLAGS) & top)

    def test_the_problems_are_diagnostic_problem_sensors(self):
        config = flags.PHASE_SCHEMA({"phase_loss": {"name": "loss"}})
        self.assertEqual(config["phase_loss"]["device_class"], "problem")
        config = flags.PHASE_SCHEMA({"active_energy_reverse": {"name": "rev"}})
        self.assertNotIn("device_class", config["active_energy_reverse"])


class FlagTable(unittest.TestCase):
    def test_the_limit_is_the_component_s_table(self):
        header = (COMPONENTS / "atm90e32" / "atm90e32.h").read_text()
        self.assertIn(f"JH_MAX_FLAGS = {flags.MAX_FLAGS};", header)

    def test_every_flag_once_fits(self):
        self.assertLessEqual(
            3 * len(flags.PHASE_FLAGS) + len(flags.CHIP_FLAGS), flags.MAX_FLAGS
        )

    def run_final(self, entries, meter="meter"):
        from esphome import final_validate as fv

        token = fv.full_config.set({"binary_sensor": entries})
        try:
            return flags._final_validate({flags.CONF_ATM90E32_ID: meter})
        finally:
            fv.full_config.reset(token)

    def all_flags(self, meter):
        entry = {"platform": "atm90e32", flags.CONF_ATM90E32_ID: meter}
        entry.update({key: {} for key in flags.CHIP_FLAGS})
        for phase in ("phase_a", "phase_b", "phase_c"):
            entry[phase] = {key: {} for key in flags.PHASE_FLAGS}
        return entry

    def test_one_block_with_every_flag_passes(self):
        self.run_final([self.all_flags("meter")])

    def test_two_blocks_past_the_table_are_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "at most 40"):
            self.run_final([self.all_flags("meter"), self.all_flags("meter")])

    def test_another_meter_s_blocks_do_not_count(self):
        self.run_final([self.all_flags("meter"), self.all_flags("other")])


class AddedThresholds(unittest.TestCase):
    def test_a_neutral_warning_past_the_register_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "65.535"):
            atm90e32.THRESHOLDS_SCHEMA({"neutral_current_warning": 70})

    def test_a_phase_loss_level_of_zero_is_refused(self):
        with self.assertRaises(cv.Invalid):
            atm90e32.THRESHOLDS_SCHEMA({"voltage_phase_loss_v": 0})

    def test_the_new_thresholds_sit_beside_upstream_s(self):
        config = atm90e32.THRESHOLDS_SCHEMA(
            {
                "voltage_phase_loss_v": "110V",
                "neutral_current_warning": "20A",
                "current_peak": 30,
            }
        )
        self.assertEqual(config["voltage_phase_loss_v"], 110)
        self.assertEqual(config["neutral_current_warning"], 20)


class PhaseLossRange(unittest.TestCase):
    def config(self, level, gain=7305):
        return {
            "thresholds": {"voltage_phase_loss_v": level},
            "phase_a": {"gain_voltage": gain},
            "phase_b": {"gain_voltage": gain + 1000},
        }

    def test_a_level_that_fits_the_register_at_the_lowest_gain_passes(self):
        extra_config.validate_thresholds(self.config(100))

    def test_a_level_past_the_register_at_the_lowest_gain_is_refused(self):
        # 65535 * 7305 / (100 * sqrt(2) * 16384) is about 206.6 V.
        with self.assertRaisesRegex(cv.Invalid, "206.6"):
            extra_config.validate_thresholds(self.config(250))

    def test_a_zero_gain_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "nonzero gain_voltage"):
            extra_config.validate_thresholds(self.config(100, gain=0))

    def test_no_level_needs_no_gain(self):
        extra_config.validate_thresholds({"thresholds": {}})


class InertPins(unittest.TestCase):
    def setUp(self):
        from esphome.core import CORE

        self.core = CORE
        self.saved = CORE.config
        self.addCleanup(setattr, CORE, "config", self.saved)

    def test_a_meter_with_an_atm90e32_binary_sensor_has_status_flags(self):
        self.core.config = {
            "binary_sensor": [
                {"platform": "gpio"},
                {"platform": "atm90e32", "atm90e32_id": "meter"},
            ]
        }
        self.assertTrue(extra_config._has_status_flags("meter"))

    def test_another_meter_s_flags_do_not_count(self):
        self.core.config = {
            "binary_sensor": [{"platform": "atm90e32", "atm90e32_id": "other"}]
        }
        self.assertFalse(extra_config._has_status_flags("meter"))

    def test_the_lookup_uses_the_key_the_platform_declares(self):
        self.assertIn(
            flags.CONF_ATM90E32_ID, {str(k) for k in flags.CONFIG_SCHEMA.schema}
        )
        self.core.config = {
            "binary_sensor": [{"platform": "atm90e32", flags.CONF_ATM90E32_ID: "meter"}]
        }
        self.assertTrue(extra_config._has_status_flags("meter"))

    def test_no_binary_sensor_block_means_no_flags(self):
        self.core.config = {}
        self.assertFalse(extra_config._has_status_flags("meter"))


class Calibration(unittest.TestCase):
    def config(self, line="50HZ", **phases):
        return {
            "line_frequency": cv.enum(atm90e32.LINE_FREQS, upper=True)(line),
            **phases,
        }

    def test_the_phase_keys_are_accepted(self):
        conf = atm90e32.ATM90E32_PHASE_SCHEMA(
            {
                "gain_pga": "2x",
                "phase_compensation": 0.5,
                "gain_energy": -100,
                "offset_fundamental_power": 3,
                "gain_fundamental_power": -3,
                "current_input": "i2",
                "voltage_input": "zero",
                "segment_compensation": {"phase": [1, 2, 3], "gain": [4, 5, 6]},
                "voltage_temperature_compensation": 200,
            }
        )
        self.assertEqual(conf["gain_pga"].enum_value, 1)
        self.assertEqual(conf["current_input"].enum_value, 2)
        self.assertEqual(conf["voltage_input"].enum_value, 3)

    def test_a_register_byte_past_255_is_refused(self):
        with self.assertRaises(cv.Invalid):
            atm90e32.ATM90E32_PHASE_SCHEMA({"voltage_temperature_compensation": 256})
        with self.assertRaises(cv.Invalid):
            atm90e32.ATM90E32_PHASE_SCHEMA(
                {"segment_compensation": {"phase": [1, 2], "gain": [4, 5, 6]}}
            )

    def test_an_energy_gain_past_16_bits_is_refused(self):
        with self.assertRaises(cv.Invalid):
            atm90e32.ATM90E32_PHASE_SCHEMA({"gain_energy": 40000})

    def test_phase_compensation_within_255_cycles_passes(self):
        extra_config.validate_calibration(
            self.config(phase_a={"phase_compensation": -2.2})
        )

    def test_phase_compensation_past_255_cycles_is_refused_for_the_line(self):
        with self.assertRaisesRegex(cv.Invalid, "2.241"):
            extra_config.validate_calibration(
                self.config(phase_a={"phase_compensation": 2.3})
            )
        # A cycle is more of a 60 Hz period, so the ceiling is higher there.
        extra_config.validate_calibration(
            self.config("60HZ", phase_b={"phase_compensation": 2.5})
        )
        with self.assertRaisesRegex(cv.Invalid, "2.689"):
            extra_config.validate_calibration(
                self.config("60HZ", phase_b={"phase_compensation": 2.8})
            )

    def test_two_phases_on_one_input_with_different_pga_are_refused(self):
        pga = cv.enum(extra_config.PGA_CODES, upper=True)
        inp = cv.enum(extra_config.INPUTS, upper=True)
        with self.assertRaisesRegex(cv.Invalid, "the PGA belongs to the input"):
            extra_config.validate_calibration(
                self.config(
                    phase_a={"gain_pga": pga("1X")},
                    phase_b={"gain_pga": pga("2X"), "current_input": inp("I0")},
                )
            )

    def test_two_phases_on_one_input_with_the_same_pga_pass(self):
        pga = cv.enum(extra_config.PGA_CODES, upper=True)
        inp = cv.enum(extra_config.INPUTS, upper=True)
        extra_config.validate_calibration(
            self.config(
                phase_a={"gain_pga": pga("2X")},
                phase_b={"gain_pga": pga("2X"), "current_input": inp("I0")},
            )
        )

    def test_a_pga_on_a_phase_reading_no_current_input_is_refused(self):
        pga = cv.enum(extra_config.PGA_CODES, upper=True)
        inp = cv.enum(extra_config.INPUTS, upper=True)
        with self.assertRaisesRegex(cv.Invalid, "needs a current input"):
            extra_config.validate_calibration(
                self.config(
                    phase_c={"gain_pga": pga("2X"), "current_input": inp("ZERO")}
                )
            )

    def test_the_reference_defaults(self):
        conf = extra_config.CHIP_CALIBRATION_SCHEMA({"compensation_reference": {}})
        ref = conf["compensation_reference"]
        self.assertEqual(ref["nominal_temperature"], 25)
        self.assertNotIn("nominal_frequency", ref)


class SetCalibrationAction(unittest.TestCase):
    def test_an_action_with_a_phase_and_a_field_passes(self):
        conf = extra_config.SET_CALIBRATION_SCHEMA(
            {"id": "meter", "phase": "b", "gain_ct": 30000, "gain_pga": "4x"}
        )
        self.assertEqual(conf["phase"].enum_value, 1)
        self.assertEqual(conf["gain_pga"].enum_value, 2)

    def test_an_action_that_sets_nothing_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "at least one of"):
            extra_config.SET_CALIBRATION_SCHEMA({"id": "meter", "phase": "a"})

    def test_a_phase_past_c_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "valid options are 'A', 'B', 'C'"):
            extra_config.SET_CALIBRATION_SCHEMA(
                {"id": "meter", "phase": "d", "gain_ct": 1}
            )

    def test_a_constant_phase_compensation_past_either_line_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "2.689"):
            extra_config.SET_CALIBRATION_SCHEMA(
                {"id": "meter", "phase": "a", "phase_compensation": 3}
            )


class CurrentTransformer(unittest.TestCase):
    PGA = staticmethod(cv.enum(extra_config.PGA_CODES, upper=True))
    MODES = staticmethod(cv.enum(extra_config.CT_PGA_MODES, upper=True))

    def config(self, ct=None, **phase_a):
        ct_conf = {
            "turns": 3000.0,
            "phase_shift": 0.0,
            "pga": self.MODES("AUTO"),
            "burden": 4.8,
            "pga_design_current": 100.0,
        }
        ct_conf.update(ct or {})
        return {
            "line_frequency": cv.enum(atm90e32.LINE_FREQS, upper=True)("50HZ"),
            "gain_pga": cv.enum(atm90e32.PGA_GAINS, upper=True)("4X"),
            "phase_a": {"gain_ct": 48995, "current_transformer": ct_conf, **phase_a},
        }

    def test_the_formula_matches_the_firmware_s(self):
        auto = extra_config.PGA_AUTO
        f = extra_config.current_transformer_gain
        self.assertEqual(f(48995, 3000, 2, 4.8, 100, 3000, auto), (48995, 2))
        self.assertEqual(f(48995, 3000, 2, 4.8, 100, 2000, auto), (65327, 1))
        self.assertIsNone(f(48995, 3000, 2, 4.8, 100, 6000, auto))
        self.assertEqual(f(48995, 3000, 2, None, None, 1500, 2), (24498, 2))
        # 3.6 ohm x 200 A / 1000 turns is 0.72 V in double but 0.71999998 V from float inputs,
        # which the firmware holds: 1X fits there, as it does on the device.
        self.assertEqual(f(16000, 1000, 0, 3.6, 200, 1000, auto), (16000, 0))
        # 13980.5 rounds away from zero, as the firmware's std::round does.
        self.assertEqual(f(27961, 3000, 2, None, None, 1500, 2), (13981, 2))

    def test_the_pm380_transformer_passes(self):
        extra_config.validate_calibration(self.config())

    def test_turns_no_pga_can_carry_are_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "no PGA gives a current gain"):
            extra_config.validate_calibration(
                self.config({"turns": 6000.0, "reference_turns": 3000.0})
            )

    def test_auto_without_burden_or_design_current_is_refused(self):
        conf = self.config()
        del conf["phase_a"]["current_transformer"]["burden"]
        with self.assertRaisesRegex(cv.Invalid, "pga auto needs burden"):
            extra_config.validate_calibration(conf)

    def test_a_phase_gain_pga_beside_a_transformer_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "chooses the phase's PGA"):
            extra_config.validate_calibration(self.config(gain_pga=self.PGA("2X")))

    def test_upstream_gain_calibration_beside_a_transformer_is_refused(self):
        conf = self.config()
        conf["enable_gain_calibration"] = True
        with self.assertRaisesRegex(cv.Invalid, "enable_gain_calibration"):
            extra_config.validate_calibration(conf)

    def test_a_shared_current_input_is_refused(self):
        conf = self.config()
        conf["phase_b"] = {
            "current_input": cv.enum(extra_config.INPUTS, upper=True)("I0")
        }
        with self.assertRaisesRegex(cv.Invalid, "to itself"):
            extra_config.validate_calibration(conf)

    def test_a_transformer_on_a_non_current_input_is_refused(self):
        inp = cv.enum(extra_config.INPUTS, upper=True)
        with self.assertRaisesRegex(cv.Invalid, "needs a current input"):
            extra_config.validate_calibration(self.config(current_input=inp("U0")))

    def test_compensation_and_shift_together_past_the_ceiling_are_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "add to 2.400"):
            extra_config.validate_calibration(
                self.config({"phase_shift": 1.2}, phase_compensation=1.2)
            )

    def thresholds_config(self, ct, peak):
        conf = self.config(ct)
        conf["phase_a"]["gain_voltage"] = 39470
        conf["thresholds"] = atm90e32.THRESHOLDS_SCHEMA({"current_peak": peak})
        return conf

    def test_upstream_s_current_peak_check_uses_the_derived_gain(self):
        # 1000 turns at 4X: gain 16332, room for about 46 A, where gain_ct would allow 139 A.
        low = {"turns": 1000.0, "reference_turns": 3000.0, "pga": self.MODES("4X")}
        with self.assertRaisesRegex(cv.Invalid, "gain_ct: 16332"):
            atm90e32._validate_thresholds(self.thresholds_config(low, 60.0))
        atm90e32._validate_thresholds(self.thresholds_config(low, 40.0))

    def test_a_derived_gain_above_gain_ct_allows_a_higher_current_peak(self):
        # gain_ct 10000 at 4X for 3000 turns, run at 1X: gain 40000, room for about 113 A.
        conf = self.thresholds_config(
            {"pga": self.MODES("1X"), "reference_pga": self.PGA("4X")}, 60.0
        )
        conf["phase_a"]["gain_ct"] = 10000
        self.assertEqual(extra_config.effective_gain(conf, "phase_a", "gain_ct"), 40000)
        atm90e32._validate_thresholds(conf)

    def test_the_action_needs_a_field(self):
        with self.assertRaisesRegex(cv.Invalid, "at least one of"):
            extra_config.SET_CURRENT_TRANSFORMER_SCHEMA({"id": "meter", "phase": "a"})
        conf = extra_config.SET_CURRENT_TRANSFORMER_SCHEMA(
            {"id": "meter", "phase": "c", "turns": 2500, "pga": "auto"}
        )
        self.assertEqual(conf["pga"].enum_value, extra_config.PGA_AUTO)


class Pins(unittest.TestCase):
    def test_the_platform_takes_both_pins(self):
        keys = {str(k) for k in atm90e32.CONFIG_SCHEMA.validators[0].schema}
        self.assertIn(extra_config.CONF_IRQ0_PIN, keys)
        self.assertIn(extra_config.CONF_WARNOUT_PIN, keys)


if __name__ == "__main__":
    unittest.main()
