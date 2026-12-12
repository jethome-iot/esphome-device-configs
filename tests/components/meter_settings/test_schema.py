"""The component's YAML schema: what it accepts, what it refuses, and with which message."""

import unittest
from pathlib import Path

import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome import loader
from esphome.const import (
    KEY_CORE,
    KEY_TARGET_PLATFORM,
    PLATFORM_ESP8266,
    PLATFORM_HOST,
)
from esphome.core import CORE, ID

# External components import each other as esphome.components.<name>: give them the finder
# that external_components: installs when a config names the directory.
loader.install_meta_finder(Path(__file__).resolve().parents[3] / "components")

from esphome.components import meter_settings  # noqa: E402


def setUpModule():
    # only_on() reads the target platform; the suite builds for host.
    CORE.data.setdefault(KEY_CORE, {})[KEY_TARGET_PLATFORM] = PLATFORM_HOST


class Schema(unittest.TestCase):
    def test_only_the_meter_is_required(self):
        config = meter_settings.CONFIG_SCHEMA({"meter_id": "meter"})
        self.assertIn(meter_settings.CONF_CONFIG_JSON_ID, config)
        for phase in ("phase_a", "phase_b", "phase_c"):
            self.assertNotIn(phase, config)

    def test_the_meter_is_required(self):
        with self.assertRaisesRegex(cv.Invalid, "required key not provided"):
            meter_settings.CONFIG_SCHEMA({})

    def test_a_phase_takes_two_numbers_and_a_select(self):
        config = meter_settings.CONFIG_SCHEMA(
            {
                "meter_id": "meter",
                "phase_b": {
                    "turns": {"name": "CT Turns L2"},
                    "phase_shift": {"name": "CT Phase Shift L2"},
                    "pga": {"name": "CT PGA L2"},
                },
            }
        )
        phase = config["phase_b"]
        # A box, not a slider, unless the YAML asks; config entities.
        self.assertEqual(phase["turns"]["mode"], "BOX")
        self.assertEqual(phase["phase_shift"]["mode"], "BOX")
        self.assertEqual(phase["phase_shift"]["unit_of_measurement"], "°")
        for key in ("turns", "phase_shift", "pga"):
            self.assertEqual(phase[key]["entity_category"], "config")

    def test_a_key_the_component_does_not_have_is_refused(self):
        for config, message in (
            ({"meter_id": "meter", "phase_d": {}}, "extra keys not allowed"),
            (
                {"meter_id": "meter", "phase_a": {"burden": {"name": "B"}}},
                "extra keys not allowed",
            ),
            (
                {"meter_id": "meter", "phase_a": {"turns": 3000}},
                "expected a dictionary",
            ),
            (
                {"meter_id": "meter", "phase_a": {"pga": {"name": "P", "options": []}}},
                "extra keys not allowed",
            ),
        ):
            with (
                self.subTest(config=config),
                self.assertRaisesRegex(cv.Invalid, message),
            ):
                meter_settings.CONFIG_SCHEMA(config)

    def test_it_lives_in_a_config_json_folder(self):
        self.assertEqual(meter_settings.DEPENDENCIES, ["config_json"])

    def test_other_platforms_are_refused(self):
        CORE.data[KEY_CORE][KEY_TARGET_PLATFORM] = PLATFORM_ESP8266
        try:
            with self.assertRaisesRegex(
                cv.Invalid, r"This feature is only available on \[.*'esp32'.*'host'.*\]"
            ):
                meter_settings.CONFIG_SCHEMA({"meter_id": "meter"})
        finally:
            CORE.data[KEY_CORE][KEY_TARGET_PLATFORM] = PLATFORM_HOST


TRANSFORMER = {"turns": 3000, "pga": "AUTO"}


def meter(**phases):
    return {"platform": "atm90e32", "id": ID("meter", is_declaration=True), **phases}


class FinalValidate(unittest.TestCase):
    def validate(self, sensors, **config):
        token = fv.full_config.set({"sensor": sensors})
        try:
            return meter_settings.FINAL_VALIDATE_SCHEMA(
                {"meter_id": ID("meter"), **config}
            )
        finally:
            fv.full_config.reset(token)

    def test_a_phase_with_a_transformer_passes(self):
        sensors = [
            {"platform": "template", "id": ID("meter_like")},
            meter(
                phase_a={"current_transformer": TRANSFORMER},
                phase_b={"gain_ct": 1},
            ),
        ]
        self.validate(sensors)
        self.validate(sensors, phase_a={"turns": {"name": "T"}})

    def test_a_phase_without_a_transformer_is_refused(self):
        with self.assertRaisesRegex(
            cv.Invalid, "atm90e32 'meter' has no current_transformer on phase_b"
        ):
            self.validate(
                [meter(phase_a={"current_transformer": TRANSFORMER}, phase_b={})],
                phase_b={"turns": {"name": "T"}},
            )
        with self.assertRaisesRegex(
            cv.Invalid, "atm90e32 'meter' has no current_transformer on phase_c"
        ):
            self.validate(
                [meter(phase_a={"current_transformer": TRANSFORMER})],
                phase_c={"pga": {"name": "P"}},
            )

    def test_a_meter_without_any_transformer_is_refused(self):
        with self.assertRaisesRegex(
            cv.Invalid,
            "atm90e32 'meter' has no phase with a current_transformer: there is nothing to set",
        ):
            self.validate([meter(phase_a={"gain_ct": 1})])

    def test_an_id_that_is_not_an_atm90e32_is_refused(self):
        with self.assertRaisesRegex(
            cv.Invalid, "'meter' is not an atm90e32 sensor platform"
        ):
            self.validate([{"platform": "template", "id": ID("meter")}])


class PhaseShiftBounds(unittest.TestCase):
    MAX = 2.241

    def test_without_board_compensation_the_range_is_the_chip_s(self):
        self.assertEqual(
            meter_settings.phase_shift_bounds({"phase_a": {}}, "phase_a", self.MAX),
            (-2.241, 2.241),
        )

    def test_the_board_s_compensation_moves_the_range(self):
        meter = {"phase_a": {"phase_compensation": 0.1}}
        low, high = meter_settings.phase_shift_bounds(meter, "phase_a", self.MAX)
        self.assertEqual((low, high), (-2.341, 2.141))
        # -2.3 with +0.1 on the board is -2.2 in PhiX: within the chip's 2.241.
        self.assertLessEqual(low, -2.3)


if __name__ == "__main__":
    unittest.main()
