"""The switch's YAML schema: what it defaults to and the restore modes it refuses."""

import itertools
import unittest
from pathlib import Path

import esphome.config_validation as cv
from esphome import loader
from esphome.core import CORE

# External components import each other as esphome.components.<name>: give them the finder
# that external_components: installs when a config names the directory.
loader.install_meta_finder(Path(__file__).resolve().parents[3] / "components")

from esphome.components.storage_erase import switch as storage_erase  # noqa: E402

# ESPHome refuses a second entity of the same name within a run: every validation names its own.
NAMES = (f"Erase storage {n}" for n in itertools.count())


class Schema(unittest.TestCase):
    def setUp(self):
        CORE.config_path = Path(__file__)

    def validate(self, **overrides):
        return storage_erase.CONFIG_SCHEMA(
            {"name": next(NAMES), "storage": "user_storage", **overrides}
        )

    def test_the_defaults_make_a_config_switch_that_starts_off(self):
        config = self.validate()
        self.assertEqual(str(config["restore_mode"]), "ALWAYS_OFF")
        self.assertEqual(str(config["entity_category"]), "config")
        self.assertEqual(config["icon"], "mdi:delete-alert")

    def test_a_restored_request_is_refused(self):
        # A request restored at boot would erase the files at an ordinary update later.
        for mode in ("RESTORE_DEFAULT_OFF", "RESTORE_DEFAULT_ON", "ALWAYS_ON"):
            with (
                self.subTest(mode=mode),
                self.assertRaisesRegex(
                    cv.Invalid, "never restored: .* restore_mode can only be ALWAYS_OFF"
                ),
            ):
                self.validate(restore_mode=mode)

    def test_inverted_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "Inverted is not supported"):
            self.validate(inverted=True)

    def test_the_storage_is_required(self):
        with self.assertRaisesRegex(cv.Invalid, "required key not provided"):
            storage_erase.CONFIG_SCHEMA({"name": next(NAMES)})


if __name__ == "__main__":
    unittest.main()
