"""The YAML surface the two components add over upstream's: the options, the back action,
the item weights and the submenu that may stay empty; and our display packages built on it: the
R6's menu order across its packages and the board page the buttons call."""

import re
import unittest
from pathlib import Path

from esphome import automation, loader, yaml_util
from esphome.config import resolve_extend_remove
from esphome.config_helpers import Extend, merge_config
import esphome.config_validation as cv

loader.install_meta_finder(Path(__file__).resolve().parents[3] / "components")

from esphome.components import display_menu_base, graphical_display_menu  # noqa: E402

ITEMS = [{"type": "label", "text": "Row"}]


def menu(**options):
    return display_menu_base.DISPLAY_MENU_BASE_SCHEMA({"items": ITEMS, **options})


def label(text, **options):
    return {"type": "label", "text": text, **options}


def order(*rows):
    """The texts of a root's items, in the order validation put them in."""
    return [item["text"] for item in menu(items=list(rows))["items"]]


def graphical(**options):
    return graphical_display_menu.CONFIG_SCHEMA(
        {"font": "menu_font", "items": ITEMS, **options}
    )


class RightForMenuEnter(unittest.TestCase):
    def test_it_is_on_by_default(self):
        self.assertTrue(menu()["right_for_menu_enter"])

    def test_it_can_be_turned_off(self):
        self.assertFalse(menu(right_for_menu_enter=False)["right_for_menu_enter"])

    def test_a_non_boolean_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "Expected boolean"):
            menu(right_for_menu_enter="sometimes")


class FillRow(unittest.TestCase):
    def test_it_is_off_by_default(self):
        self.assertFalse(graphical()["fill_row"])

    def test_it_can_be_turned_on(self):
        self.assertTrue(graphical(fill_row=True)["fill_row"])

    def test_a_non_boolean_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "Expected boolean"):
            graphical(fill_row="wide")


class BackAction(unittest.TestCase):
    def test_it_is_registered(self):
        self.assertIn("display_menu.back", automation.ACTION_REGISTRY)

    def test_it_takes_the_menu_id_on_its_own(self):
        config = automation.ACTION_REGISTRY["display_menu.back"].schema("display_menu")
        self.assertEqual(config["id"].id, "display_menu")


class Weight(unittest.TestCase):
    def test_items_are_sorted_by_it(self):
        self.assertEqual(
            order(label("C", weight=3), label("A", weight=1), label("B", weight=2)),
            ["A", "B", "C"],
        )

    def test_every_item_type_takes_one(self):
        for item in (
            {"type": "label"},
            {"type": "back"},
            {"type": "menu"},
            {"type": "select", "select": "a_select"},
            {"type": "number", "number": "a_number"},
            {"type": "switch", "switch": "a_switch"},
            {"type": "command"},
            {"type": "custom"},
        ):
            with self.subTest(type=item["type"]):
                config = menu(items=[{**item, "text": "Row", "weight": 7}])
                self.assertEqual(config["items"][0]["weight"], 7)

    def test_it_sorts_items_of_different_types_together(self):
        config = menu(
            items=[
                {"type": "command", "text": "Command", "weight": 2},
                {"type": "menu", "text": "Menu", "weight": 1},
            ]
        )
        self.assertEqual(
            [item["text"] for item in config["items"]], ["Menu", "Command"]
        )

    def test_equal_weights_keep_their_declaration_order(self):
        self.assertEqual(
            order(label("B", weight=2), label("A", weight=2), label("C", weight=2)),
            ["B", "A", "C"],
        )

    def test_absent_weights_keep_their_declaration_order(self):
        self.assertEqual(order(label("B"), label("A"), label("C")), ["B", "A", "C"])

    def test_an_item_without_one_sorts_as_zero(self):
        self.assertEqual(
            order(label("Late", weight=1), label("Middle"), label("Early", weight=-1)),
            ["Early", "Middle", "Late"],
        )

    def test_a_negative_weight_sorts_first(self):
        self.assertEqual(
            order(label("A"), label("B"), label("Top", weight=-1)),
            ["Top", "A", "B"],
        )

    def test_it_has_no_default(self):
        self.assertNotIn("weight", menu()["items"][0])

    def test_a_nested_menu_sorts_independently_of_its_parent(self):
        config = menu(
            items=[
                label("Last", weight=5),
                {
                    "type": "menu",
                    "text": "Sub",
                    "weight": 1,
                    "items": [label("Inner", weight=2), label("First", weight=-1)],
                },
            ]
        )

        self.assertEqual([item["text"] for item in config["items"]], ["Sub", "Last"])
        self.assertEqual(
            [item["text"] for item in config["items"][0]["items"]], ["First", "Inner"]
        )

    def test_a_non_integer_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "Expected integer"):
            order(label("A", weight="heavy"))

    def test_a_fractional_weight_is_refused(self):
        with self.assertRaisesRegex(cv.Invalid, "only accepts integers"):
            order(label("A", weight=1.5))


class EmptyMenu(unittest.TestCase):
    def test_a_submenu_takes_an_empty_items_list(self):
        config = menu(items=[{"type": "menu", "text": "Sub", "items": []}])

        self.assertEqual(config["items"][0]["items"], [])

    def test_a_submenu_takes_no_items_key_at_all(self):
        config = menu(items=[{"type": "menu", "text": "Sub"}])

        self.assertNotIn("items", config["items"][0])

    def test_a_submenu_of_a_submenu_may_be_empty_too(self):
        config = menu(
            items=[
                {
                    "type": "menu",
                    "text": "Sub",
                    "items": [{"type": "menu", "text": "Deeper", "items": []}],
                }
            ]
        )

        self.assertEqual(config["items"][0]["items"][0]["items"], [])

    def test_the_root_refuses_an_empty_items_list(self):
        with self.assertRaisesRegex(cv.Invalid, "at least 1"):
            menu(items=[])

    def test_the_root_refuses_a_missing_items_key(self):
        with self.assertRaisesRegex(cv.Invalid, "required key not provided"):
            display_menu_base.DISPLAY_MENU_BASE_SCHEMA({})


def info_menu(*rows):
    """A package declaring the Info submenu, as menu.yaml does."""
    return {"items": [{"type": "menu", "id": "info_submenu", "items": list(rows)}]}


def extends_info(*rows):
    """A package appending to it by id, as menu-items-network.yaml and menu-serial.yaml do."""
    return {"items": [{"id": Extend("info_submenu"), "items": list(rows)}]}


class WeightAcrossPackages(unittest.TestCase):
    """A weight has to survive package merge, which is the only reason menu-serial.yaml works.

    ESPHome concatenates the two `items:` lists while merging packages and resolves `!extend`
    before it validates the component, so the sort sees one merged list. Both are upstream
    internals a version bump could move, and if either did, the weighted rows would quietly
    drift up the menu instead of failing a build.
    """

    def info_rows(self, *packages):
        # Each package is rebuilt per merge: resolving an !extend deletes the marker off it.
        merged = {}
        for build in packages:
            merged = merge_config(merged, build())
        resolve_extend_remove(merged)
        config = display_menu_base.DISPLAY_MENU_BASE_SCHEMA(merged)
        return [row["text"] for row in config["items"][0]["items"]]

    def test_a_weighted_row_stays_last_whatever_the_package_order(self):
        base = lambda: info_menu()  # noqa: E731
        network = lambda: extends_info(label("IP"), label("MAC"))  # noqa: E731
        serial = lambda: extends_info(label("Serial", weight=10))  # noqa: E731

        for name, order_of in (
            ("network first", (network, serial)),
            ("serial first", (serial, network)),
        ):
            with self.subTest(packages=name):
                self.assertEqual(
                    self.info_rows(base, *order_of), ["IP", "MAC", "Serial"]
                )

    def test_without_a_weight_the_package_order_decides(self):
        base = lambda: info_menu()  # noqa: E731
        network = lambda: extends_info(label("IP"), label("MAC"))  # noqa: E731
        serial = lambda: extends_info(label("Serial"))  # noqa: E731

        self.assertEqual(self.info_rows(base, serial, network), ["Serial", "IP", "MAC"])


REPO = Path(__file__).resolve().parents[3]
DISPLAY = REPO / "devices/JXD/packages/display"
# The packages every device with the display carries, in the R6 LCD config's order.
SHARED = [
    "menu.yaml",
    "menu-firmware.yaml",
    "menu-items-network.yaml",
    "menu-serial.yaml",
    "menu-timezone.yaml",
]
# The relay board's and its features' rows, in the R6 LCD config's order.
BOARD = [
    "menu-relays.yaml",
    "menu-temperatures.yaml",
    "menu-automations.yaml",
    "menu-thermostats.yaml",
    "menu-schedules.yaml",
    "menu-modbus.yaml",
]


class OurMenuPackages(unittest.TestCase):
    """The R6's menu rows come from several packages and keep their order through weights alone,
    so a device that leaves the relay board's packages out, or lists them elsewhere, does not
    move the rows it keeps."""

    def rows(self, files):
        merged = {}
        for name in files:
            doc = yaml_util.load_yaml(DISPLAY / name)
            merged = merge_config(
                merged, {"graphical_display_menu": doc["graphical_display_menu"]}
            )
        resolve_extend_remove(merged)
        root = display_menu_base.sort_by_weight(
            merged["graphical_display_menu"]["items"]
        )
        settings = next(item for item in root if item.get("id") == "menu_settings_id")
        return (
            [item["text"] for item in root],
            [
                item["text"]
                for item in display_menu_base.sort_by_weight(settings["items"])
            ],
        )

    def test_the_lists_are_the_r6_lcd_configs_menu_packages(self):
        config = (REPO / "devices/JXD/jxd-r6-e1eth-lcd.yaml").read_text()
        self.assertEqual(
            re.findall(r"!include \$\{display\}/(menu[\w-]*\.yaml)", config),
            SHARED + BOARD,
        )

    def test_the_r6_rows_keep_their_order_wherever_the_board_packages_are_listed(self):
        expected = (
            [
                "Relays",
                "Inputs",
                "Temperatures",
                "Automations",
                "Thermostats",
                "Schedules",
                "Info",
                "Settings",
            ],
            [
                "Display off",
                "Network",
                "ESPHome OTA",
                "Modbus",
                "Firmware",
                "Temp sensors",
                "Forget HA",
                "Reset WiFi creds",
                "Reboot device",
                "Factory reset",
            ],
        )
        for name, files in (
            ("as the R6 lists them", SHARED + BOARD),
            ("board packages reversed", SHARED + BOARD[::-1]),
            ("board packages first", BOARD + SHARED),
        ):
            with self.subTest(packages=name):
                self.assertEqual(self.rows(files), expected)

    def test_without_the_board_packages_only_the_shared_rows_are_left(self):
        self.assertEqual(
            self.rows(SHARED),
            (
                ["Info", "Settings"],
                [
                    "Display off",
                    "Network",
                    "ESPHome OTA",
                    "Firmware",
                    "Forget HA",
                    "Reset WiFi creds",
                    "Reboot device",
                    "Factory reset",
                ],
            ),
        )


class BoardPage(unittest.TestCase):
    """The buttons reach the board's own page only through board_page_show and
    board_page_key; the R6's status page and the PM380's meter page provide both."""

    def test_the_buttons_name_nothing_of_the_relay_board(self):
        buttons = (DISPLAY / "buttons.yaml").read_text()
        for name in (
            "relays",
            "inputs",
            "status_page",
            "status_relay_sel",
            "status_temp_scroll",
            "switch_hold",
        ):
            with self.subTest(id=name):
                self.assertNotRegex(buttons, rf"\b{name}\b")
        self.assertIn("id(board_page_show)->execute()", buttons)

    def test_each_board_page_provides_both_scripts(self):
        for name in ("status-page.yaml", "meter-page.yaml"):
            scripts = {
                script["id"]: script
                for script in yaml_util.load_yaml(DISPLAY / name)["script"]
            }
            with self.subTest(page=name):
                self.assertNotIn("parameters", scripts["board_page_show"])
                self.assertEqual(
                    scripts["board_page_key"]["parameters"], {"button": "string"}
                )

    def test_every_key_the_buttons_pass_is_one_the_status_page_handles(self):
        buttons = (DISPLAY / "buttons.yaml").read_text()
        passed = re.findall(r'id\(board_page_key\)->execute\("(\w+)"\)', buttons)
        self.assertEqual(sorted(passed), ["center", "down", "left", "right", "up"])
        # The keys the branch conditions of board_page_key test, not the ones the branches use.
        conditions = re.findall(
            r"if \((.*)\) \{", (DISPLAY / "status-page.yaml").read_text()
        )
        handled = set(re.findall(r'button == "(\w+)"', " ".join(conditions)))
        self.assertEqual(handled, set(passed))


if __name__ == "__main__":
    unittest.main()
