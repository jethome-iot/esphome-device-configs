"""The component's YAML schema: a GPIO output and its blink and pulse times, the signals it
shows on its own, and the actions that drive it."""

import re
import unittest
from pathlib import Path

import esphome.config_validation as cv
from esphome import automation, loader, yaml_util
from esphome.config import path_context
from esphome.const import (
    KEY_CORE,
    KEY_TARGET_PLATFORM,
    KEY_VARIANT,
    PLATFORM_ESP32,
    PLATFORM_HOST,
)
from esphome.core import CORE, Lambda

# Registering the pin schemas of the two platforms the tests validate for.
import esphome.components.esp32.gpio  # noqa: F401
import esphome.components.host.gpio  # noqa: F401
from esphome.components.esp32.const import KEY_BOARD, KEY_ESP32, VARIANT_ESP32

# External components import each other as esphome.components.<name>: give them the finder
# that external_components: installs when a config names the directory.
loader.install_meta_finder(Path(__file__).resolve().parents[3] / "components")

from esphome.components import status_indicator  # noqa: E402

TIMES = (
    "slow_on_time",
    "slow_off_time",
    "fast_on_time",
    "fast_off_time",
    "pulse_duration",
)


def setUpModule():
    # A pin records the config path it was validated under.
    path_context.set(["status_indicator"])


def ms(period):
    return period.total_milliseconds


class Schema(unittest.TestCase):
    def setUp(self):
        CORE.data.setdefault(KEY_CORE, {})[KEY_TARGET_PLATFORM] = PLATFORM_HOST

    def validate(self, **options):
        return status_indicator.CONFIG_SCHEMA({"pin": "GPIO2", **options})

    def test_a_pin_is_all_it_needs(self):
        config = self.validate()
        self.assertEqual(config["pin"]["number"], 2)
        self.assertTrue(config["pin"]["mode"]["output"])
        self.assertEqual(config["id"].type, status_indicator.StatusIndicator)
        self.assertEqual(
            {key: ms(config[key]) for key in TIMES},
            {
                "slow_on_time": 500,
                "slow_off_time": 500,
                "fast_on_time": 200,
                "fast_off_time": 200,
                "pulse_duration": 200,
            },
        )

    def test_it_takes_an_id(self):
        self.assertEqual(self.validate(id="red_led")["id"].id, "red_led")

    def test_the_pin_is_required(self):
        with self.assertRaisesRegex(
            cv.Invalid, r"required key not provided @ data\['pin'\]"
        ):
            status_indicator.CONFIG_SCHEMA({})

    def test_each_time_takes_any_unit(self):
        for key in TIMES:
            with self.subTest(key=key):
                self.assertEqual(ms(self.validate(**{key: "1.5s"})[key]), 1500)

    def test_a_zero_or_negative_time_is_refused(self):
        for key in TIMES:
            for value in ("0ms", "-100ms"):
                with (
                    self.subTest(key=key, value=value),
                    self.assertRaisesRegex(cv.Invalid, "value must be higher than 0s"),
                ):
                    self.validate(**{key: value})

    def test_a_time_without_a_unit_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, r"has no time \*unit\*"):
            self.validate(slow_on_time=500)

    def test_a_time_finer_than_a_millisecond_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "Maximum precision is milliseconds"):
            self.validate(fast_on_time="1.5ms")

    def test_an_unknown_key_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "extra keys not allowed"):
            self.validate(blink_time="1s")


class Esp32Pin(unittest.TestCase):
    def setUp(self):
        CORE.data.setdefault(KEY_CORE, {})[KEY_TARGET_PLATFORM] = PLATFORM_ESP32
        CORE.data[KEY_ESP32] = {KEY_VARIANT: VARIANT_ESP32, KEY_BOARD: "esp32dev"}

    def tearDown(self):
        CORE.data[KEY_CORE][KEY_TARGET_PLATFORM] = PLATFORM_HOST
        del CORE.data[KEY_ESP32]

    # The JXD CPU board's LED is on GPIO2, a strapping pin.
    def test_a_strapping_pin_warns_unless_told_not_to(self):
        with self.assertLogs(level="WARNING") as logs:
            status_indicator.CONFIG_SCHEMA({"pin": "GPIO2"})
        # Upstream's casing of this warning changed in 2026.10 ("PIN" to "pin"): match the words.
        self.assertIn("gpio2 is a strapping pin", logs.output[0].casefold())
        with self.assertNoLogs(level="WARNING"):
            config = status_indicator.CONFIG_SCHEMA(
                {"pin": {"number": "GPIO2", "ignore_strapping_warning": True}}
            )
        self.assertTrue(config["pin"]["ignore_strapping_warning"])

    def test_an_input_only_pin_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "does not support output pin mode"):
            status_indicator.CONFIG_SCHEMA({"pin": "GPIO34"})


BLINK_N_TIMES = ("on_time", "off_time", "pause_time")


# A plain string is a lambda only once the YAML loader has marked where it came from.
def holds(code="return true;"):
    return {"lambda": Lambda(code)}


def signal(**options):
    return {"condition": holds(), **options}


class Signals(unittest.TestCase):
    def setUp(self):
        CORE.data.setdefault(KEY_CORE, {})[KEY_TARGET_PLATFORM] = PLATFORM_HOST

    def validate(self, *signals, **options):
        return status_indicator.CONFIG_SCHEMA(
            {"pin": "GPIO2", "signals": list(signals), **options}
        )

    def signal(self, **options):
        return self.validate(signal(**options))["signals"][0]

    def test_none_by_default_and_a_poll_every_half_second(self):
        config = status_indicator.CONFIG_SCHEMA({"pin": "GPIO2"})
        self.assertEqual(config["signals"], [])
        self.assertEqual(ms(config["update_interval"]), 500)

    def test_it_takes_an_update_interval(self):
        config = self.validate(signal(count=1), update_interval="2s")
        self.assertEqual(ms(config["update_interval"]), 2000)

    def test_they_keep_their_order(self):
        config = self.validate(signal(count=4), signal(state="ON"))
        self.assertEqual(config["signals"][0]["count"], 4)
        self.assertEqual(config["signals"][1]["state"], "ON")

    def test_one_needs_no_list(self):
        config = status_indicator.CONFIG_SCHEMA(
            {"pin": "GPIO2", "signals": signal(count=1)}
        )
        self.assertEqual(len(config["signals"]), 1)

    def test_the_condition_is_any_condition(self):
        config = self.signal(
            condition={"for": {"time": "30s", "condition": holds()}}, count=1
        )
        self.assertEqual(ms(config["condition"]["for"]["time"]), 30000)
        self.assertIsInstance(config["condition"]["for"]["condition"]["lambda"], Lambda)

    def test_a_list_of_conditions_is_an_and(self):
        config = self.signal(
            condition=[holds(), holds("return false;")], state="BLINK_SLOW"
        )
        self.assertEqual(len(config["condition"]["and"]), 2)

    def test_a_count_takes_the_blink_n_actions_times(self):
        config = self.signal(count=2)
        self.assertEqual(config["count"], 2)
        self.assertNotIn("state", config)
        self.assertEqual(
            {key: ms(config[key]) for key in BLINK_N_TIMES},
            {"on_time": 200, "off_time": 200, "pause_time": 1500},
        )

    def test_a_count_takes_its_own_times(self):
        config = self.signal(
            count=255, on_time="250ms", off_time="0.35s", pause_time="2s"
        )
        self.assertEqual(config["count"], 255)
        self.assertEqual(
            {key: ms(config[key]) for key in BLINK_N_TIMES},
            {"on_time": 250, "off_time": 350, "pause_time": 2000},
        )

    def test_a_state_is_on_or_a_blink_in_any_case_and_has_no_times(self):
        for state in ("ON", "BLINK_SLOW", "BLINK_FAST"):
            for spelling in (state, state.lower()):
                with self.subTest(state=spelling):
                    config = self.signal(state=spelling)
                    self.assertEqual(config["state"], state)
                    self.assertNotIn("count", config)
                    for key in BLINK_N_TIMES:
                        self.assertNotIn(key, config)

    # YAML reads a bare ON as a boolean.
    def test_a_state_takes_on_as_a_boolean(self):
        self.assertEqual(self.signal(state=True)["state"], "ON")

    # OFF is what no signal shows, BLINK_N is a count, and a pulse would end on its own.
    def test_the_other_states_are_refused(self):
        for value, state in (
            ("OFF", "OFF"),
            (False, "OFF"),
            ("blink_n", "BLINK_N"),
            ("PULSE", "PULSE"),
        ):
            with (
                self.subTest(value=value),
                self.assertRaisesRegex(
                    cv.Invalid,
                    "A signal shows ON, BLINK_SLOW or BLINK_FAST, or a count, "
                    rf"not {state} for dictionary value @ data\['signals'\]\[0\]\['state'\]",
                ),
            ):
                self.signal(state=value)

    def test_an_unknown_state_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "Unknown value 'BLINK'"):
            self.signal(state="blink")

    def test_it_needs_a_state_or_a_count(self):
        with self.assertRaisesRegex(
            cv.Invalid,
            r"Must contain exactly one of state, count. @ data\['signals'\]\[0\]",
        ):
            self.signal()

    def test_it_refuses_both_a_state_and_a_count(self):
        with self.assertRaisesRegex(
            cv.Invalid, "Cannot specify more than one of state, count"
        ):
            self.signal(state="ON", count=2)

    def test_a_time_goes_with_a_count_only(self):
        for key in BLINK_N_TIMES:
            with (
                self.subTest(key=key),
                self.assertRaisesRegex(
                    cv.Invalid,
                    rf"{key} goes with count, not with state "
                    rf"@ data\['signals'\]\[0\]\['{key}'\]",
                ),
            ):
                self.signal(state="BLINK_FAST", **{key: "1s"})

    def test_a_count_out_of_a_byte_or_zero_is_refused(self):
        for count, message in (
            (0, "at least 1"),
            (256, "at most 255"),
            (-1, "at least 1"),
        ):
            with (
                self.subTest(count=count),
                self.assertRaisesRegex(cv.Invalid, message),
            ):
                self.signal(count=count)

    def test_a_zero_time_is_refused(self):
        for key in BLINK_N_TIMES:
            with (
                self.subTest(key=key),
                self.assertRaisesRegex(
                    cv.Invalid,
                    rf"value must be higher than 0s .*\['signals'\]\[0\]\['{key}'\]",
                ),
            ):
                self.signal(count=2, **{key: "0ms"})

    def test_a_condition_is_required(self):
        with self.assertRaisesRegex(
            cv.Invalid,
            r"required key not provided @ data\['signals'\]\[0\]\['condition'\]",
        ):
            self.validate({"count": 2})

    def test_an_unknown_condition_is_refused(self):
        with self.assertRaisesRegex(
            cv.Invalid, "Unable to find condition with the name 'led.is_lit'"
        ):
            self.signal(condition={"led.is_lit": "red_led"}, count=2)

    def test_an_error_names_the_signal(self):
        with self.assertRaisesRegex(cv.Invalid, r"@ data\['signals'\]\[1\]\['count'\]"):
            self.validate(signal(count=1), signal(count=0))

    def test_an_unknown_key_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "extra keys not allowed"):
            self.signal(count=2, colour="red")


class Cycle(unittest.TestCase):
    def setUp(self):
        CORE.data.setdefault(KEY_CORE, {})[KEY_TARGET_PLATFORM] = PLATFORM_HOST

    def validate(self, *signals, **options):
        return status_indicator.CONFIG_SCHEMA(
            {"pin": "GPIO2", "signals": list(signals), **options}
        )

    def test_none_by_default(self):
        self.assertNotIn("cycle", self.validate(signal(count=1)))

    def test_it_takes_a_round_pause(self):
        config = self.validate(
            signal(count=1), signal(count=4), cycle={"pause_time": "4s"}
        )
        self.assertEqual(ms(config["cycle"]["pause_time"]), 4000)

    # Left out, the last count of a round keeps its own pause.
    def test_the_round_pause_is_optional(self):
        config = self.validate(signal(count=1), signal(count=4), cycle={})
        self.assertEqual(config["cycle"], {})

    # YAML reads a bare cycle: as null.
    def test_a_bare_cycle_has_no_round_pause(self):
        config = self.validate(signal(count=1), signal(count=4), cycle=None)
        self.assertEqual(config["cycle"], {})

    def test_a_zero_round_pause_is_refused(self):
        with self.assertRaisesRegex(
            cv.Invalid,
            r"value must be higher than 0s .*\['cycle'\]\['pause_time'\]",
        ):
            self.validate(signal(count=1), cycle={"pause_time": "0ms"})

    def test_an_unknown_key_is_refused(self):
        with self.assertRaisesRegex(
            cv.Invalid, r"extra keys not allowed @ data\['cycle'\]\['pause'\]"
        ):
            self.validate(signal(count=1), cycle={"pause": "4s"})

    def test_states_before_counts_are_accepted(self):
        config = self.validate(
            signal(state="BLINK_FAST"),
            signal(state="ON"),
            signal(count=1),
            signal(count=4),
            cycle={},
        )
        self.assertEqual(len(config["signals"]), 4)

    # A state never ends, so it cannot take a turn after a count.
    def test_a_state_after_a_count_is_refused(self):
        with self.assertRaisesRegex(
            cv.Invalid,
            "^With cycle, a signal with state comes before every signal with count "
            r"@ data\['signals'\]\[2\]\['state'\]$",
        ):
            self.validate(
                signal(state="ON"),
                signal(count=1),
                signal(state="BLINK_FAST"),
                cycle={"pause_time": "4s"},
            )

    # Without a cycle the first that holds wins, whatever it shows.
    def test_without_it_a_state_may_follow_a_count(self):
        config = self.validate(signal(count=1), signal(state="BLINK_FAST"))
        self.assertEqual(config["signals"][1]["state"], "BLINK_FAST")


def action(name, value):
    return automation.ACTION_REGISTRY[f"status_indicator.{name}"].schema(value)


SIMPLE = ("turn_on", "turn_off", "blink_slow", "blink_fast", "blink_n", "pulse")


class Actions(unittest.TestCase):
    def test_they_are_registered(self):
        for name in (*SIMPLE, "set_state"):
            with self.subTest(name=name):
                self.assertIn(f"status_indicator.{name}", automation.ACTION_REGISTRY)

    def test_each_takes_the_id_on_its_own_or_as_a_key(self):
        for name in SIMPLE:
            for value in ("red_led", {"id": "red_led"}):
                with self.subTest(name=name, value=value):
                    config = action(name, value)
                    self.assertEqual(config["id"].id, "red_led")
                    self.assertFalse(config["id"].is_declaration)

    # The one instance, as upstream's actions find a component declared once.
    def test_each_works_without_an_id(self):
        for name in SIMPLE:
            for value in ({}, None):
                with self.subTest(name=name, value=value):
                    config = action(name, value)
                    self.assertIsNone(config["id"].id)
                    self.assertEqual(
                        config["id"].type, status_indicator.StatusIndicator
                    )

    def test_each_refuses_an_unknown_key(self):
        for name in (*SIMPLE, "set_state"):
            with (
                self.subTest(name=name),
                self.assertRaisesRegex(cv.Invalid, "extra keys not allowed"),
            ):
                action(name, {"id": "red_led", "state": "ON", "colour": "red"})

    def test_blink_n_defaults(self):
        config = action("blink_n", "red_led")
        self.assertEqual(config["count"], 3)
        self.assertEqual(ms(config["on_time"]), 200)
        self.assertEqual(ms(config["off_time"]), 200)
        self.assertEqual(ms(config["pause_time"]), 1500)

    def test_blink_n_takes_its_fields(self):
        config = action(
            "blink_n",
            {
                "id": "red_led",
                "count": 255,
                "on_time": "50ms",
                "off_time": "1s",
                "pause_time": "5s",
            },
        )
        self.assertEqual(config["count"], 255)
        self.assertEqual(ms(config["on_time"]), 50)
        self.assertEqual(ms(config["off_time"]), 1000)
        self.assertEqual(ms(config["pause_time"]), 5000)

    def test_blink_n_takes_a_lambda_for_each_field(self):
        for key in ("count", "on_time", "off_time", "pause_time"):
            with self.subTest(key=key):
                config = action("blink_n", {"id": "red_led", key: Lambda("return 2;")})
                self.assertIsInstance(config[key], Lambda)

    def test_blink_n_refuses_a_count_out_of_a_byte_or_zero(self):
        for count, message in (
            (0, "at least 1"),
            (256, "at most 255"),
            (-1, "at least 1"),
        ):
            with (
                self.subTest(count=count),
                self.assertRaisesRegex(cv.Invalid, message),
            ):
                action("blink_n", {"id": "red_led", "count": count})

    def test_blink_n_refuses_a_count_that_is_no_number(self):
        with self.assertRaisesRegex(cv.Invalid, "Expected integer"):
            action("blink_n", {"id": "red_led", "count": "many"})

    def test_blink_n_refuses_a_zero_time(self):
        for key in ("on_time", "off_time", "pause_time"):
            with (
                self.subTest(key=key),
                self.assertRaisesRegex(cv.Invalid, "value must be higher than 0s"),
            ):
                action("blink_n", {"id": "red_led", key: "0ms"})

    # Left out, the duration is the instance's pulse_duration, decided on the device.
    def test_pulse_has_no_default_duration(self):
        self.assertNotIn("duration", action("pulse", "red_led"))

    def test_pulse_takes_a_duration(self):
        config = action("pulse", {"id": "red_led", "duration": "2s"})
        self.assertEqual(ms(config["duration"]), 2000)
        config = action("pulse", {"id": "red_led", "duration": Lambda("return 10;")})
        self.assertIsInstance(config["duration"], Lambda)

    def test_pulse_refuses_a_zero_duration(self):
        with self.assertRaisesRegex(cv.Invalid, "value must be higher than 0s"):
            action("pulse", {"id": "red_led", "duration": "0s"})

    def test_set_state_takes_every_state_in_any_case(self):
        for state in status_indicator.INDICATOR_STATES:
            for spelling in (state, state.lower()):
                with self.subTest(state=spelling):
                    config = action("set_state", {"id": "red_led", "state": spelling})
                    self.assertEqual(config["state"], state)

    # YAML reads a bare ON or OFF as a boolean.
    def test_set_state_takes_on_and_off_as_booleans(self):
        for value, state in ((True, "ON"), (False, "OFF")):
            with self.subTest(value=value):
                config = action("set_state", {"id": "red_led", "state": value})
                self.assertEqual(config["state"], state)

    def test_set_state_takes_a_lambda(self):
        config = action(
            "set_state",
            {
                "id": "red_led",
                "state": Lambda("return status_indicator::IndicatorState::ON;"),
            },
        )
        self.assertIsInstance(config["state"], Lambda)

    def test_set_state_refuses_an_unknown_state(self):
        with self.assertRaisesRegex(cv.Invalid, "Unknown value 'BLINK'"):
            action("set_state", {"id": "red_led", "state": "blink"})

    def test_set_state_needs_a_state(self):
        with self.assertRaisesRegex(
            cv.Invalid, r"required key not provided @ data\['state'\]"
        ):
            action("set_state", {"id": "red_led"})
        with self.assertRaisesRegex(cv.Invalid, "expected a dictionary"):
            action("set_state", "red_led")


PACKAGES = Path(__file__).resolve().parents[3] / "devices/JXD/packages"
FLAGS = ("sensor_fault_bits", "reboot_reason_bits")
# The packages that read a flag, each the one it reads.
READERS = {
    "features/status-led.yaml": "sensor_fault_bits",
    "features/reboot-required.yaml": "reboot_reason_bits",
}
# The packages that own a reason, and the flags they set it in.
OWNERS = {
    "features/temperature.yaml": ("sensor_fault_bits", "reboot_reason_bits"),
    "features/climates.yaml": ("sensor_fault_bits",),
    "boards/jxd-d3-pm3-3-rev1.2.yaml": ("sensor_fault_bits",),
    "features/mqtt.yaml": ("reboot_reason_bits",),
    "features/mqtt-subscriptions.yaml": ("reboot_reason_bits",),
}


def owner_lambda(name):
    """The on_loop lambda through which a package sets its bits."""
    doc = yaml_util.load_yaml(PACKAGES / name)
    (entry,) = doc["esphome"]["on_loop"]
    return str(entry["lambda"])


class OurStatusFeatures(unittest.TestCase):
    """The status LED and reboot_required read the reasons of features a device may leave out
    through the CPU package's flag bits, never by those features' ids: ESPHome refuses a lambda
    naming an id the config lacks, even inside an #ifdef."""

    def test_the_readers_read_the_flags_and_no_feature_id(self):
        for name, flag in READERS.items():
            text = (PACKAGES / name).read_text(encoding="utf-8")
            with self.subTest(package=name):
                self.assertIn(f"id({flag}) != 0", text)
                self.assertNotRegex(
                    text, rf"\bid\(\s*{flag}\s*\)\s*(\|=|&=|\^=|=(?!=))"
                )
                for feature_id in ("temps", "climates", "atm90e32_meter"):
                    self.assertNotRegex(text, rf"\bid\({feature_id}\)")

    def test_each_owner_sets_and_clears_a_bit_of_its_own(self):
        taken = {}
        for name, flags in OWNERS.items():
            code = owner_lambda(name)
            (shift,) = map(int, re.findall(r"const uint32_t bit = 1u << (\d+);", code))
            self.assertLess(shift, 32, f"{name}: bit {shift} does not fit a uint32_t")
            for flag in flags:
                with self.subTest(package=name, flag=flag):
                    self.assertIn(f"id({flag}) |= bit;", code)
                    self.assertIn(f"id({flag}) &= ~bit;", code)
                    other = taken.setdefault((flag, shift), name)
                    self.assertEqual(other, name, f"bit {shift} of {flag} taken twice")

    def test_every_package_that_names_a_flag_reads_it_or_owns_a_bit(self):
        named = [
            (path.relative_to(PACKAGES).as_posix(), flag)
            for path in sorted(PACKAGES.rglob("*.yaml"))
            for flag in FLAGS
            if re.search(rf"\bid\(\s*{flag}\s*\)", path.read_text(encoding="utf-8"))
        ]
        self.assertTrue(named, "no package names the flags through id()")
        for name, flag in named:
            if READERS.get(name) == flag:
                continue
            with self.subTest(package=name, flag=flag):
                self.assertIn(
                    flag,
                    OWNERS.get(name, ()),
                    f"{name} names {flag}: a package that reads it goes in READERS, one that "
                    "sets a bit in OWNERS, with the next free bit listed in the CPU package",
                )


if __name__ == "__main__":
    unittest.main()
