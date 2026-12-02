"""The component's YAML schema: what it accepts, what it refuses, and with which message."""

import hashlib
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

from esphome.components import meter_calibration  # noqa: E402

VECTORS = Path(__file__).resolve().parent / "vectors"


def setUpModule():
    # only_on() reads the target platform; the suite builds for host.
    CORE.data.setdefault(KEY_CORE, {})[KEY_TARGET_PLATFORM] = PLATFORM_HOST


BASE = {"meter_id": "meter", "board_info_id": "meter_board"}


class Schema(unittest.TestCase):
    def test_the_meter_and_the_board_info_are_required(self):
        config = meter_calibration.CONFIG_SCHEMA(dict(BASE))
        self.assertNotIn(meter_calibration.CONF_BOARD_MODEL, config)
        for key in BASE:
            missing = {k: v for k, v in BASE.items() if k != key}
            with (
                self.subTest(key=key),
                self.assertRaisesRegex(cv.Invalid, "required key not provided"),
            ):
                meter_calibration.CONFIG_SCHEMA(missing)

    def test_a_board_model_is_printable_ascii(self):
        config = meter_calibration.CONFIG_SCHEMA(
            {**BASE, "board_model": "JXD-D3-PM3-3"}
        )
        self.assertEqual(config["board_model"], "JXD-D3-PM3-3")
        for model in ("", "JXD\tD3", "Счётчик"):
            with (
                self.subTest(model=model),
                self.assertRaisesRegex(cv.Invalid, "printable ASCII text, not empty"),
            ):
                meter_calibration.CONFIG_SCHEMA({**BASE, "board_model": model})

    def test_a_key_the_component_does_not_have_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "extra keys not allowed"):
            meter_calibration.CONFIG_SCHEMA({**BASE, "required": False})

    def test_it_reads_through_jethome_board_info(self):
        self.assertEqual(meter_calibration.DEPENDENCIES, ["jethome_board_info"])

    def test_other_platforms_are_refused(self):
        CORE.data[KEY_CORE][KEY_TARGET_PLATFORM] = PLATFORM_ESP8266
        try:
            with self.assertRaisesRegex(
                cv.Invalid, r"This feature is only available on \[.*'esp32'.*'host'.*\]"
            ):
                meter_calibration.CONFIG_SCHEMA(dict(BASE))
        finally:
            CORE.data[KEY_CORE][KEY_TARGET_PLATFORM] = PLATFORM_HOST


def meter(**config):
    return {"platform": "atm90e32", "id": ID("meter", is_declaration=True), **config}


class FinalValidate(unittest.TestCase):
    def validate(self, sensors, required=False):
        token = fv.full_config.set(
            {
                "sensor": sensors,
                "jethome_board_info": [
                    {"id": ID("board_info"), "required": True},
                    {"id": ID("meter_board"), "required": required},
                ],
            }
        )
        try:
            return meter_calibration.FINAL_VALIDATE_SCHEMA(
                {"meter_id": ID("meter"), "board_info_id": ID("meter_board")}
            )
        finally:
            fv.full_config.reset(token)

    def test_a_meter_on_the_power_on_inputs_passes(self):
        self.validate(
            [
                {"platform": "template", "id": ID("meter_like")},
                meter(
                    enable_gain_calibration=False,
                    phase_a={"current_input": "I0", "voltage_input": "U0"},
                    phase_c={"current_input": "I2"},
                ),
            ]
        )

    def test_a_board_info_that_must_find_a_header_is_refused(self):
        with self.assertRaisesRegex(
            cv.Invalid,
            "jethome_board_info 'meter_board' needs required: false: a measuring board's "
            "EEPROM is blank until the station has calibrated it",
        ):
            self.validate([meter()], required=True)

    def test_an_id_that_is_not_an_atm90e32_is_refused(self):
        with self.assertRaisesRegex(
            cv.Invalid, "'meter' is not an atm90e32 sensor platform"
        ):
            self.validate([{"platform": "template", "id": ID("meter")}])

    def test_upstreams_stored_calibration_is_refused(self):
        for key in ("enable_gain_calibration", "enable_offset_calibration"):
            with (
                self.subTest(key=key),
                self.assertRaisesRegex(
                    cv.Invalid,
                    f"atm90e32 'meter' has {key}: the factory calibration writes the "
                    "same registers",
                ),
            ):
                self.validate([meter(**{key: True})])

    def test_a_phase_on_another_input_is_refused(self):
        for phase, key, source in (
            ("phase_b", "current_input", "I0"),
            ("phase_a", "voltage_input", "U2"),
            ("phase_c", "current_input", "ZERO"),
        ):
            with (
                self.subTest(phase=phase, key=key),
                self.assertRaisesRegex(
                    cv.Invalid,
                    f"atm90e32 'meter' {phase} reads another {key} than the station "
                    "calibrates on",
                ),
            ):
                self.validate([meter(**{phase: {key: source}})])


class Vectors(unittest.TestCase):
    """The suite tests jeefs's bytes: they stay what vectors/README.md says was copied."""

    def test_every_vector_is_the_one_copied(self):
        listed = {}
        for line in (VECTORS / "SHA256SUMS").read_text().splitlines():
            digest, name = line.split(maxsplit=1)
            listed[name] = digest
        on_disk = {
            str(path.relative_to(VECTORS))
            for path in VECTORS.rglob("*")
            if path.is_file() and path.name not in ("SHA256SUMS", "README.md")
        }
        self.assertEqual(set(listed), on_disk)
        for name, digest in listed.items():
            with self.subTest(name=name):
                self.assertEqual(
                    hashlib.sha256((VECTORS / name).read_bytes()).hexdigest(), digest
                )


if __name__ == "__main__":
    unittest.main()
