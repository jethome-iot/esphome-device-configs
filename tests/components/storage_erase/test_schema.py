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

    def test_a_restore_state_or_initial_state_is_refused(self):
        for key, value in (
            ("restore_state", {"state": "keep"}),
            ("initial_state", "ON"),
        ):
            with (
                self.subTest(key=key),
                self.assertRaisesRegex(
                    cv.Invalid,
                    f"never restored: every boot starts with it off, so it takes no {key}",
                ),
            ):
                self.validate(**{key: value})

    def test_inverted_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "Inverted is not supported"):
            self.validate(inverted=True)

    def test_the_storage_is_required(self):
        with self.assertRaisesRegex(cv.Invalid, "required key not provided"):
            storage_erase.CONFIG_SCHEMA({"name": next(NAMES)})


class CodeGeneration(unittest.TestCase):
    """What to_code binds: without the OTA listeners the switch would never hear an update."""

    def run_to_code(self, integrations):
        import asyncio
        from unittest import mock

        var = mock.MagicMock()
        storage = mock.MagicMock()
        storage.__str__.return_value = "user_storage"
        with (
            mock.patch.object(
                storage_erase.switch, "new_switch", mock.AsyncMock(return_value=var)
            ),
            mock.patch.object(storage_erase.cg, "register_component", mock.AsyncMock()),
            mock.patch.object(
                storage_erase.cg, "get_variable", mock.AsyncMock(return_value=storage)
            ),
            mock.patch.object(storage_erase.cg, "add"),
            mock.patch.object(storage_erase.CORE, "loaded_integrations", integrations),
            mock.patch.object(
                storage_erase.ota, "request_ota_state_listeners"
            ) as listeners,
        ):
            asyncio.run(storage_erase.to_code({"storage": "user_storage"}))
        return var, listeners

    def test_it_binds_the_storage_and_asks_for_the_ota_listeners(self):
        var, listeners = self.run_to_code({"web_server_base"})
        listeners.assert_called_once()
        self.assertIn(
            "user_storage->release()", str(var.set_releaser.call_args.args[0])
        )
        self.assertIn(
            "user_storage->erase_partition()", str(var.set_eraser.call_args.args[0])
        )
        # The web server's file API writes on its own task: it is stopped before the erase.
        self.assertIn("get_server()->end()", str(var.set_quiesce.call_args.args[0]))

    def test_without_a_web_server_there_is_nothing_to_stop(self):
        var, _ = self.run_to_code(set())
        var.set_quiesce.assert_not_called()


if __name__ == "__main__":
    unittest.main()
