"""The table the component carries, what it accepts, and the configs it refuses.

The component only hands ESP-IDF a CSV and an offset, so there is no host build: the table file
and the validators are what this suite can reach.
"""

import unittest
from pathlib import Path

import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome import loader
from esphome.const import (
    KEY_CORE,
    KEY_TARGET_FRAMEWORK,
    KEY_TARGET_PLATFORM,
    PLATFORM_ESP32,
    PLATFORM_HOST,
)
from esphome.core import CORE

# External components import each other as esphome.components.<name>: give them the finder
# that external_components: installs when a config names the directory.
loader.install_meta_finder(Path(__file__).resolve().parents[3] / "components")

from esphome.components import jethome_partitions  # noqa: E402


def esp32_config(**overrides):
    config = {"flash_size": "16MB", "framework": {"sdkconfig_options": {}}}
    config.update(overrides)
    return {"esp32": config, "jethome_partitions": {}}


class Table(unittest.TestCase):
    def test_the_file_is_jetcontrol_cpps_copy_unedited(self):
        # A change is copied from jetcontrol-cpp together with its hash, never made here.
        self.assertEqual(
            jethome_partitions.table_sha256(), jethome_partitions.TABLE_SHA256
        )

    def test_the_rows_are_the_fleet_layout(self):
        rows = {row.name: row for row in jethome_partitions.partitions()}
        self.assertEqual(
            list(rows),
            [
                "nvs_key",
                "nvs",
                "otadata",
                "phy_init",
                "esp_secure_cert",
                "fctry",
                "ota_0",
                "ota_1",
                "jc_store",
                "coredump",
                "jc_hist",
                "jc_nvs",
            ],
        )
        self.assertEqual(
            (rows["ota_0"].offset, rows["ota_0"].size), (0x40000, 0x500000)
        )
        self.assertEqual(
            (rows["ota_1"].offset, rows["ota_1"].size), (0x540000, 0x500000)
        )
        self.assertEqual((rows["nvs"].offset, rows["nvs"].size), (0x10000, 0x20000))
        self.assertEqual(
            (rows["jc_store"].type, rows["jc_store"].offset, rows["jc_store"].size),
            ("data", 0xA40000, 0x400000),
        )

    def test_the_rows_fit_the_flash_and_do_not_overlap(self):
        rows = sorted(jethome_partitions.partitions(), key=lambda row: row.offset)
        self.assertGreaterEqual(
            rows[0].offset, jethome_partitions.TABLE_OFFSET + 0x1000
        )
        for before, after in zip(rows, rows[1:]):
            with self.subTest(before=before.name, after=after.name):
                self.assertLessEqual(before.offset + before.size, after.offset)
        self.assertLessEqual(rows[-1].offset + rows[-1].size, 16 * 1024 * 1024)

    def test_a_label_finds_its_row(self):
        self.assertEqual(jethome_partitions.find_partition("jc_store").subtype, "0x4a")
        self.assertIsNone(jethome_partitions.find_partition("littlefs"))


class Schema(unittest.TestCase):
    # CORE is a process-wide singleton, so the platform this suite needs goes back the way it
    # was: the next module discovered in this directory gets an untouched one.
    def setUp(self):
        self.core = CORE.data.get(KEY_CORE)
        CORE.data[KEY_CORE] = {
            **(self.core or {}),
            KEY_TARGET_PLATFORM: PLATFORM_ESP32,
            KEY_TARGET_FRAMEWORK: "esp-idf",
        }

    def tearDown(self):
        if self.core is None:
            CORE.data.pop(KEY_CORE, None)
        else:
            CORE.data[KEY_CORE] = self.core

    def validate(self, full_config):
        token = fv.full_config.set(full_config)
        try:
            return jethome_partitions.FINAL_VALIDATE_SCHEMA({})
        finally:
            fv.full_config.reset(token)

    def test_it_takes_no_options(self):
        self.assertEqual(jethome_partitions.CONFIG_SCHEMA({}), {})
        with self.assertRaisesRegex(cv.Invalid, "extra keys not allowed"):
            jethome_partitions.CONFIG_SCHEMA({"offset": 0x8000})

    def test_another_platform_is_refused(self):
        CORE.data[KEY_CORE][KEY_TARGET_PLATFORM] = PLATFORM_HOST
        with self.assertRaisesRegex(cv.Invalid, "only available on"):
            jethome_partitions.CONFIG_SCHEMA({})

    def test_arduino_is_refused(self):
        CORE.data[KEY_CORE][KEY_TARGET_FRAMEWORK] = "arduino"
        with self.assertRaisesRegex(cv.Invalid, "only available with framework"):
            jethome_partitions.CONFIG_SCHEMA({})

    def test_a_16mb_esp32_with_no_table_of_its_own_passes(self):
        self.validate(esp32_config())

    def test_a_table_of_the_esp32_block_is_refused(self):
        # add_extra_build_file keeps the first partitions.csv: one of the two would go silently.
        for partitions in (
            "partitions.csv",
            [{"name": "extra", "type": 1, "subtype": 0x81}],
        ):
            with (
                self.subTest(partitions=partitions),
                self.assertRaisesRegex(
                    cv.Invalid, "remove 'partitions:' from 'esp32:'"
                ),
            ):
                self.validate(esp32_config(partitions=partitions))

    def test_another_flash_size_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "lays out 16MB of flash; .* is 4MB"):
            self.validate(esp32_config(flash_size="4MB"))

    def test_another_table_offset_is_refused(self):
        for offset in ("0x8000", "32768", "abc"):
            with (
                self.subTest(offset=offset),
                self.assertRaisesRegex(
                    cv.Invalid, f"places the table at 0xE000; .* is {offset}"
                ),
            ):
                self.validate(
                    esp32_config(
                        framework={
                            "sdkconfig_options": {
                                "CONFIG_PARTITION_TABLE_OFFSET": offset
                            }
                        }
                    )
                )

    def test_the_same_offset_however_written_passes(self):
        for offset in ("0xE000", "0xe000", "57344"):
            with self.subTest(offset=offset):
                self.validate(
                    esp32_config(
                        framework={
                            "sdkconfig_options": {
                                "CONFIG_PARTITION_TABLE_OFFSET": offset
                            }
                        }
                    )
                )


class CodeGeneration(unittest.TestCase):
    """What the component hands the build: the table file and the offset."""

    def setUp(self):
        from esphome.components.esp32 import const as esp32_const

        self.esp32_const = esp32_const
        self.saved = CORE.data.get(esp32_const.KEY_ESP32)
        CORE.data[esp32_const.KEY_ESP32] = {
            esp32_const.KEY_EXTRA_BUILD_FILES: {},
            esp32_const.KEY_SDKCONFIG_OPTIONS: {},
        }

    def tearDown(self):
        if self.saved is None:
            CORE.data.pop(self.esp32_const.KEY_ESP32, None)
        else:
            CORE.data[self.esp32_const.KEY_ESP32] = self.saved

    def test_the_table_and_its_offset_reach_the_build(self):
        import asyncio

        asyncio.run(jethome_partitions.to_code({}))
        data = CORE.data[self.esp32_const.KEY_ESP32]
        build_file = data[self.esp32_const.KEY_EXTRA_BUILD_FILES]["partitions.csv"]
        self.assertEqual(Path(build_file["path"]), jethome_partitions.TABLE_FILE)
        offset = data[self.esp32_const.KEY_SDKCONFIG_OPTIONS][
            "CONFIG_PARTITION_TABLE_OFFSET"
        ]
        # Written unquoted as 0xE000: a quoted string would not be a Kconfig hex value.
        self.assertEqual(str(offset), "0xE000")


if __name__ == "__main__":
    unittest.main()
