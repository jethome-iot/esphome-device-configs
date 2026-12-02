"""The component's YAML schema: what it needs and what it refuses."""

import unittest
from pathlib import Path

import esphome.config_validation as cv
from esphome import loader, yaml_util

# External components import each other as esphome.components.<name>: give them the finder
# that external_components: installs when a config names the directory.
loader.install_meta_finder(Path(__file__).resolve().parents[3] / "components")

from esphome.components import jethome_board_info  # noqa: E402


class Schema(unittest.TestCase):
    def test_the_eeprom_is_required(self):
        with self.assertRaisesRegex(cv.Invalid, "required key not provided"):
            jethome_board_info.CONFIG_SCHEMA({})

    def test_a_complete_config_passes(self):
        config = jethome_board_info.CONFIG_SCHEMA({"eeprom_id": "eeprom_cpu"})
        self.assertEqual(
            str(config[jethome_board_info.CONF_EEPROM_ID].id), "eeprom_cpu"
        )

    def test_the_eeprom_is_write_protected_by_default(self):
        config = jethome_board_info.CONFIG_SCHEMA({"eeprom_id": "eeprom_cpu"})
        self.assertIs(config[jethome_board_info.CONF_PROTECT_EEPROM], True)

    def test_the_protection_can_be_turned_off(self):
        config = jethome_board_info.CONFIG_SCHEMA(
            {"eeprom_id": "eeprom_cpu", "protect_eeprom": "no"}
        )
        self.assertIs(config[jethome_board_info.CONF_PROTECT_EEPROM], False)

    def test_a_protection_that_is_not_a_boolean_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "Expected boolean"):
            jethome_board_info.CONFIG_SCHEMA(
                {"eeprom_id": "eeprom_cpu", "protect_eeprom": "sometimes"}
            )

    def test_the_eeprom_is_required_by_default(self):
        config = jethome_board_info.CONFIG_SCHEMA({"eeprom_id": "eeprom_cpu"})
        self.assertIs(config[jethome_board_info.CONF_REQUIRED], True)

    def test_an_eeprom_can_be_optional(self):
        config = jethome_board_info.CONFIG_SCHEMA(
            {"eeprom_id": "eeprom_meter", "required": False}
        )
        self.assertIs(config[jethome_board_info.CONF_REQUIRED], False)

    def test_a_required_that_is_not_a_boolean_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "Expected boolean"):
            jethome_board_info.CONFIG_SCHEMA(
                {"eeprom_id": "eeprom_meter", "required": "maybe"}
            )

    # A metering board carries its own EEPROM next to the CPU board's.
    def test_several_instances_are_allowed(self):
        self.assertIs(jethome_board_info.MULTI_CONF, True)

    def test_unknown_keys_are_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "address"):
            jethome_board_info.CONFIG_SCHEMA(
                {"eeprom_id": "eeprom_cpu", "address": 0x54}
            )


class OurBoardPackage(unittest.TestCase):
    """The R6 firmwares get board_info from the CPU board package: one instance, as before."""

    def test_the_cpu_board_package_declares_one_required_protected_instance(self):
        board = yaml_util.load_yaml(
            Path(__file__).resolve().parents[3]
            / "devices/JXD/packages/boards/jxd-cpu-e1eth.yaml"
        )
        instances = board["jethome_board_info"]
        # A list, so a peripheral board's package adds its instance instead of replacing this one.
        self.assertIsInstance(instances, list)
        self.assertEqual(len(instances), 1)
        config = jethome_board_info.CONFIG_SCHEMA(instances[0])
        self.assertEqual(str(config["id"].id), "board_info")
        self.assertEqual(
            str(config[jethome_board_info.CONF_EEPROM_ID].id), "eeprom_cpu"
        )
        self.assertIs(config[jethome_board_info.CONF_PROTECT_EEPROM], True)
        self.assertIs(config[jethome_board_info.CONF_REQUIRED], True)


if __name__ == "__main__":
    unittest.main()
