# Architecture

How a device config and its packages form one firmware. The top-level tree is in the README,
"Repository Layout"; what each directory holds is under [Layout](#layout).

A device config (`devices/<family>/<device>.yaml`) holds substitutions and a `packages:` list,
nothing else. The path substitutions (`assets`, `components`, `boards`, `features`, `display`) are
relative to that file; packages use them as `!include ${features}/…`, `${assets}/fonts/…` and
`source: ${components}`.

ESPHome merges every package into one config, so ids, globals, substitutions and
`esphome.on_boot` entries from different files form one program. The contracts below cross file
boundaries; everything else is local to its file.

## Layout

A family's device configs live in `devices/<family>/`, its packages under `packages/`, split by
role:

| Directory            | Contents |
| -------------------- | -------- |
| `packages/boards/`   | Platform and the chips sitting on each board — `jxd-cpu-e1eth.yaml` (ESP32, api/provisioning/ota/logger/web_server, TMP102, LED, FN button, the identity EEPROM) and `jxd-d6-r6-rev1.2.yaml` (PCA9554 expander, 6 relays, 6 inputs, DS2484 1-Wire bridge), `jxd-d3-pm3-3-rev1.2.yaml` (the PM380's metering board: SPI, the ATM90E32 and its entities) |
| `packages/features/` | SoC buses (`i2c.yaml`, `uarts.yaml`) and functionality — `storage`, `entity-settings`, `factory-reset`, `temperature`, `rtc-time`, `vin-measure`, `modbus-server`, `modbus-tcp`, `display-off`, `network`, `reboot-required`, `status-led`, `web-auth`, `web-device-dashboard`, `web-file-browser`, `automations`, `automation-editor`, `climates`, `climate-editor`, `schedules`, `schedule-editor`, `virtual-inputs`, `crash-report`, `firmware-update`, `mqtt`, `mqtt-firmware`, `mqtt-subscriptions` |
| `packages/display/`  | Display, pages, menu and buttons — `display.yaml`, `menu.yaml`, `buttons.yaml`, `menu-items-network.yaml`, `menu-serial.yaml`, `menu-timezone.yaml`, `menu-firmware.yaml`, and the rows of the relay board and its features: `menu-relays.yaml`, `menu-temperatures.yaml`, `menu-automations.yaml`, `menu-thermostats.yaml`, `menu-schedules.yaml`, `menu-modbus.yaml`; `firmware-page.yaml`, `status-page.yaml` (the R6's board page), `meter-page.yaml` (the PM380's), `time-page.yaml`, `blank-page.yaml`, `network-icons.yaml` |
| `packages/qemu/`     | Overlays that `scripts/qemu.sh` layers over the real config to run it in the emulator — never part of a firmware build |

Shared code and tooling stay at the repository root:

| Directory  | Contents |
| ---------- | -------- |
| `components/` | External components: `dallas_scan` (the DS18B20 sensors, created at boot), `automations` (the runtime rule engine), `climate_hub` (the thermostats, each a climate entity), `schedules` (the weekly schedules whose modes run lists of relay and thermostat actions), `littlefs_storage` (the LittleFS partition of `packages/features/storage.yaml`) with its `filesystem_storage_abstract` base, `web_file_browser` (the file API over that partition), `web_automation_editor` (the rule API of `automations`), `web_climate_editor` (the thermostat API of `climate_hub`), `web_schedule_editor` (the schedule API of `schedules`), `crash_report` (the last panic's record, written to that partition at the next boot), `web_device_dashboard` (the web UI at `/` and its device API), `modbus_map` (the Modbus ranges' names that the dashboard lists, checked against the server at build time), `web_auth` (the web server's credentials, changeable at runtime), `mqtt_config` (the MQTT client's settings, set from the dashboard), `mqtt_subscriptions` (the MQTT topics the user subscribes to, each an entity, kept on that partition), `web_origin_guard` (the refusal of a foreign `Host` or a cross-origin request, which every handler on that server answers with), `loop_job` (what a web handler hands the loop task so it does not edit its state from the server's), `jethome_board_info` (a board's identity from its own EEPROM: the CPU board's, and a peripheral board's that carries one) over `i2c_eeprom`, `virtual_display` (the emulator's front panel), `entity_config` (the per-entity settings) with the `config_base` / `config_json` it is built on, `bindings` (an input driving a relay), `virtual_inputs` (inputs that follow a physical one through an on and an off delay, set up at run time), `switch_hold` (who holds a relay, a running thermostat; the panel, Modbus, the rules, the bindings, the schedules and the relay settings ask it before they move one), `jethome_update` (the firmware update entity) over the `jethome_manifest` parser of the firmware server's answer, `firmware_rollback` (booting the firmware in the other app slot, for the dashboard and the display menu), `status_indicator` (the CPU board's LED: on, off, blinking, pulses, and signals that pick one by condition or take turns), `timezone_settings` (the zone in effect: Home Assistant's, the compiled one or one set on the dashboard), `ntp_servers` (the NTP servers the device asks, set on the dashboard), `panel_text` (text fitted to a row of the display menu, and the rules a label follows), `case_fold` (how the thermostats, the schedules and the rules compare names without case, the same table the dashboard's editors use, and how the schedules and the rules count and cut a name's characters), `display_menu_base` with `graphical_display_menu` (upstream's, with the menu options `packages/display/menu.yaml` needs), `ds2484` (upstream's 1-Wire bus, with a status wait that outlasts a 1-Wire reset), `atm90e32` (upstream's ATM90E32AS energy meter, which the meter's own quantities and calibration build on), `meter_calibration` (the measuring board's factory calibration, read from `meter.cal` on its EEPROM and written to that meter), `meter_settings` (that meter's current transformers as the user sets them, kept as `meter.json` in a `config_json` folder), and `mqtt` (upstream's MQTT client) |
| `scripts/` | Generators and tools: `build-dist.py`, `build-icons.py`, `build-timezones.py`, `build-case-fold.py`, `firmware-matrix.py`, `release-version.py`, `vendored-diff.py`, `modbus_probe.py`, `device-files.py` (the `web_file_browser` API from a terminal), `qemu.sh` (the emulator), `mqtt-sink.py` (an MQTT broker for it), `qemu-climate-smoke.py` (the thermostats checked in it), `setup.sh` / `setup.bat` |
| `dist/`    | Generated self-contained configs the ESPHome Builder imports |
| `doc/`     | Guides, and their images in `doc/images/` |
| `.github/` | The workflows of [RELEASE.md](RELEASE.md), and the issue and pull request templates of [DEVELOPMENT.md](DEVELOPMENT.md) |
| `tests/`   | `tests/components/<name>/` is that component's Google Test suite, built for the ESPHome `host` platform and run by `python tests/run.py`; `tests/harness/` is what every suite shares |

## Shared ids

- `web_server.sorting_groups`: `group_network` and `group_system` are declared in
  `boards/jxd-cpu-e1eth.yaml`, the rest by the package whose entities they hold —
  `group_relays` and `group_inputs` in `boards/jxd-d6-r6-rev1.2.yaml`, `group_temperature` in
  `features/temperature.yaml`, `group_climate` in `features/climates.yaml`, `group_modbus` in
  `features/modbus-server.yaml`, `group_modbus_tcp` in `features/modbus-tcp.yaml`,
  `group_meter` and `group_energy` in `boards/jxd-d3-pm3-3-rev1.2.yaml`. Every visible entity
  names one.
- Of the feature packages, these need the relay board, directly or through `temps`:
  `features/virtual-inputs.yaml` (its inputs sit in `group_inputs`), `features/temperature.yaml`
  (the 1-Wire bus `one_wire_bus`) and `features/modbus-server.yaml` (the relays and inputs it
  maps), with `features/modbus-tcp.yaml` on top of it. `features/temperature.yaml` also needs
  `features/web-device-dashboard.yaml`, whose `dallas_scan_id` it sets, and
  `features/modbus-server.yaml` needs `features/temperature.yaml` for `temps`.
- `relays`, `inputs` (`boards/jxd-d6-r6-rev1.2.yaml`) are `globals` that the status page and
  `display/menu-relays.yaml` iterate over. `temps` (`features/temperature.yaml`) is the
  `dallas_scan` component; the status page, `display/menu-temperatures.yaml` and the Modbus map
  read the temperatures through it (`used_slots()`,
  `display_name(slot)`, `sensor(slot)`, `temperature(slot)`), and `forget_temperatures` (a script)
  clears slots. `features/temperature.yaml` also hands it to the dashboard as
  `dallas_scan_id`, for `/api/device/temperature-slots`, which forgets, assigns and sets offsets
  and labels through the component itself.
- `board_info` (`boards/jxd-cpu-e1eth.yaml`) is the `jethome_board_info` component over the
  CPU board's EEPROM `eeprom_cpu`; `display/menu-serial.yaml` reads it for the Serial row and
  `features/web-device-dashboard.yaml` for `/api/device/info`. It is declared as a list item, so
  a peripheral board's package adds an instance for its own EEPROM next to it; change it with
  `- id: !extend board_info`.
- `display1` and `main_page` come from `display/display.yaml`, the panel's controller from its
  `display_model` substitution (`SH1106_128X64` unless the device sets another); the other pages
  attach with `id: !extend display1`. `display/buttons.yaml` opens the board's own page and passes it keys
  through two scripts the board's display package defines: `board_page_show` and
  `board_page_key(button)`. For the R6, `display/status-page.yaml` defines both; for the PM380,
  `display/meter-page.yaml`, which reads the meter's `voltage_l1..3`, `current_l1..3`,
  `power_l1..3`, `line_frequency` and `meter_ok_ms` (`boards/jxd-d3-pm3-3-rev1.2.yaml`).
- `display_menu` (`display/menu.yaml`) holds Info, Settings and the Settings rows every device
  has. The rows of the relay board and its features come from their own packages:
  `menu-relays.yaml` (Relays, Inputs), `menu-temperatures.yaml` (Temperatures, and Settings →
  Temp sensors), `menu-automations.yaml`, `menu-thermostats.yaml` and `menu-schedules.yaml`,
  each filling its rows from a boot lambda, and `menu-modbus.yaml` (Settings → Modbus).
  `info_submenu` and `menu_settings_id` are extension points that these and `menu-items-network.yaml`,
  `menu-serial.yaml`, `menu-timezone.yaml` and `menu-firmware.yaml` fill via `!extend`
  (`firmware_rollback_id`, the instance the Rollback row reads, is local to
  `menu-firmware.yaml`). Rows follow the device config's package order unless a `weight` moves
  them: the root rows and the Settings rows of different packages carry weights of their own, so
  their order does not depend on the package order, and rows added from C++ at boot come after
  all of them. A submenu may be empty, and `info_submenu`, `relays_menu` and `inputs_menu` declare no
  rows of their own: the last two are filled at boot from the `relays` / `inputs` vectors, so the
  menu follows whatever the board package put there, and `inputs_menu` gets a row after them per
  virtual input set up at boot. `temperatures_menu` gets a `Temp N` submenu per
  slot up to the last bound one at boot, named after the slot's label or name; a freed slot's
  submenu only names the slot and says `Free slot`.
  `automations_menu` is filled at boot with a row per loaded rule, or one `No automations` row.
  `thermostats_menu` is filled at boot with a submenu per loaded thermostat, or one
  `No thermostats` row, and `schedules_menu` with a submenu per loaded schedule, or one
  `No schedules` row.
- `automations_engine` (`features/automations.yaml`) is the rule engine; `display/menu-automations.yaml`
  reads `configs()` for the Automations rows and calls `set_enable_automation` from them.
- `climates` (`features/climates.yaml`) is the `climate_hub` component: the thermostats, kept
  on `user_storage` under `climates/`, and each one's saved gain sets under `climates/gains/`,
  dated and named by `pcf8563_time`. A thermostat names its sensor and relays by object id,
  so renaming a relay in YAML, or a `Temp N` slot that stays empty, leaves it not running. The
  QEMU overlay `qemu/climate-plant.yaml` gives it a room to control. `web_climate_editor`
  (`features/climate-editor.yaml`) edits the thermostats under `/climate-editor/api`;
  `display/menu-thermostats.yaml` reads `store()` and `sensor_reading()` for the Thermostats rows and calls
  `set_setpoint`, `apply_preset` and `set_enabled` from them.
- `climates` is also the firmware's `switch_hold` holder: `switch_hold::holder(id(relay_N))`
  names the running thermostat that drives a relay, `""` when none does. Everything that moves
  a relay on its own asks it first — the status page's CENTER (`display/status-page.yaml`), the
  menu's State and Inverted rows (`display/menu-relays.yaml`), the Modbus coils, the MQTT command topics (`mqtt_config`), `automations`,
  `bindings`, `schedules` and the `switch_settings` Inverted field — and `automations` (a rule
  that follows its condition), `bindings` and `schedules` hear from it when a relay is freed. Home Assistant and the web server's REST do
  not ask; the thermostat puts the relay back. The list of writers and what each gets is in
  [CLIMATE.md](CLIMATE.md#a-running-thermostats-relays); a new writer of a relay asks too.
  `features/climates.yaml`, `automations.yaml`, `entity-settings.yaml`, `schedules.yaml` and
  `mqtt.yaml` load `switch_hold`; `display/status-page.yaml`, `display/menu-relays.yaml` and
  `features/modbus-server.yaml` call `switch_hold::` without loading it, so they count on one of
  those being in the same firmware. Each of the menu packages counts on the feature package whose
  rows it shows; `menu-relays.yaml` also on `features/entity-settings.yaml` and
  `features/virtual-inputs.yaml`.
- `schedules_engine` (`features/schedules.yaml`) is the `schedules` component: the weekly
  schedules, kept on `user_storage` under `schedules/` and read against `pcf8563_time` in local
  time. The id cannot be `schedules`, the component's C++ namespace. A schedule's actions name
  relays by object id and thermostats by their `climates` id, so renaming a relay in YAML leaves
  the actions on it skipped; `climates` tells it when a thermostat is created or removed or its
  presets change. `web_schedule_editor` (`features/schedule-editor.yaml`) edits the schedules
  under `/schedule-editor/api`; `display/menu-schedules.yaml` reads `schedules()`, `get()`,
  `state()`, `now_and_next()` and `clock_minute()` for the Schedules rows and calls `set_enabled` from them.
- `${link_icon}` is a substitution holding a C++ expression, defined in `features/network.yaml`
  and expanded inside the main-page lambda in `display/display.yaml`. Package substitutions share
  one namespace with the device config's.
- `display_off_s` (`features/display-off.yaml`) is reset by the `check_blank_page` script
  (`display/display.yaml`), which every button handler runs last.
- `user_storage` (`features/storage.yaml`) is the LittleFS partition mounted at `/littlefs`; code
  that keeps files checks `id(user_storage).is_mounted()` and writes below `get_base_path()`.
  `web_file_browser` (`features/web-file-browser.yaml`) serves the same mount over HTTP under
  `/files`, on the `web_server` port and with its credentials, so anything written there is also
  reachable from the network. The `automations` component (`features/automations.yaml`) keeps its
  rules there and takes its clock from `pcf8563_time`; `web_automation_editor`
  (`features/automation-editor.yaml`) edits those rules under `/automation-editor/api`.
  `crash_report` (`features/crash-report.yaml`) writes the last panic's record to `crash/` there.
- `config_json_keeper` (`features/storage.yaml`) owns the JSON settings files on that partition
  for any component that registers a settings type with it.
- `virtual_input_pool` (`features/virtual-inputs.yaml`) is the `virtual_inputs` component: a pool
  of `binary_sensor`s, `Virtual input N`, each following a physical input through an on and an off
  delay, kept as `virtual_inputs.json` in `config_json_keeper`'s folder. Their labels are
  `binary_sensor_settings`' records, which take no inversion for them. A delete also drops
  `switch_settings`' bindings to the slot, and codegen hands the pool two lambdas over the rule
  engine: one names the rules naming a slot, the other builds or drops them when the slot is set
  up or deleted. `display/menu-relays.yaml` reads `configured()` and `sensor()` for the Inputs rows, and
  `web_device_dashboard` finds the pool in the config for `/api/device/virtual-inputs`.
- `switch_settings` and `binary_sensor_settings` (`features/entity-settings.yaml`) are the
  settings objects the menu's Relay N and Input N rows call, and whose `display_name()` names
  each relay and input there. Those two ids are set explicitly: a generated id cannot be named
  from a lambda.
- `mqtt_client` and `mqtt_settings` (`features/mqtt.yaml`) are the stock MQTT client and the
  `mqtt_config` component that sets it up from the stored settings. `features/mqtt.yaml` and
  `features/mqtt-firmware.yaml` keep entities off MQTT with `state_topic: null` on `!extend` of
  their ids, so those ids are part of the contract: `esphome_ota_allowed`, `network_mode`,
  `modbus_address`, `modbus_baud_rate`, `modbus_parity`, `modbus_stop_bits`, and
  `firmware_update` and `firmware_channel` in the package `dist/` leaves out. The menu's Reboot
  device, Forget HA and Rollback rows and the `run_factory_reset` script
  (`features/factory-reset.yaml`) reach `mqtt_config` through `mqtt_config::global_mqtt_config`
  under `#ifdef USE_MQTT_CONFIG`, not `id()`, which a build without the component could not
  resolve.
- `mqtt_subs` (`features/mqtt-subscriptions.yaml`) is the `mqtt_subscriptions` component, the
  slots that read MQTT topics into entities; it keeps them in `mqtt/` on `user_storage` and
  subscribes through `mqtt_client`. The same package adds the `group_mqtt` sorting group its
  entities sit in.
- `web_auth_credentials` (`features/web-auth.yaml`) holds the credentials the web server checks.
  The `auth:` block in the same file is the factory pair; a pair set through the dashboard is
  kept in the device's flash preferences and replaces it from the next request on, so a factory
  reset brings `admin` / `admin` back.
- `device_timezone` (`features/rtc-time.yaml`) is the `timezone_settings` component, which
  keeps Home Assistant's zone in the `stored_timezone` global and learns of it from
  `homeassistant_time`; `display/menu-timezone.yaml` reads `zone_label()` for the Info row, and
  `web_device_dashboard` finds it in the config for `/api/device/time`. Its `on_clock_set`
  writes `pcf8563_time` after the dashboard set the clock, as the `on_time_sync` of
  `homeassistant_time` and `sntp_time` do after theirs.
- `esphome_ota_allowed` (`boards/jxd-cpu-e1eth.yaml`) is the switch that unlocks
  `esphome_ota`, ESPHome's own OTA, for 30 minutes; `display/menu.yaml` puts it under Settings.
- `device_ntp` (`features/rtc-time.yaml`) is the `ntp_servers` component, which hands
  `sntp_time`'s lwIP client one server at a time and takes `sntp_time`'s own servers as its
  fallback; `web_device_dashboard` finds it in the config and serves it on `/api/device/time`.
- `api_server` (`boards/jxd-cpu-e1eth.yaml`) has `encryption:` with no `key:`, so the key Home
  Assistant writes is kept on the device: the menu's Forget HA (`display/menu.yaml`) and
  `web_device_dashboard`'s `/api/device/system/forget-api-key` clear it. With a key in the YAML
  the route is not built and the row's Confirm only says it failed. The `provisioning:` block
  next to it closes the API, the fallback AP and captive portal of `features/network.yaml`, and
  `esphome_ota_allowed`, 15 minutes after a boot on a device that has no key by then; on one
  whose key is cleared later, at that mark or at once past it.
- `run_factory_reset` (a script in `features/factory-reset.yaml`) is the reset the menu's
  Factory reset runs; the same file runs it when `fn_button` (`boards/jxd-cpu-e1eth.yaml`) is
  held for 10 s, after the 5 s of `fn_factory_reset`.
- `red_led` (`boards/jxd-cpu-e1eth.yaml`) is the `status_indicator` on the CPU board's LED;
  `features/status-led.yaml` adds its signals, which read `fn_factory_reset`, `wifi_id`,
  `pcb_temp`, `sensor_fault_bits` and `reboot_required`.
- `sensor_fault_bits` and `reboot_reason_bits` (`boards/jxd-cpu-e1eth.yaml`) are `globals` that
  carry the reasons of features a device may leave out: each owning package sets and clears its
  own bit from `esphome: on_loop` (`features/temperature.yaml` bit 0 of both,
  `features/climates.yaml` bit 1, `boards/jxd-d3-pm3-3-rev1.2.yaml` bit 2 of
  `sensor_fault_bits`, `features/mqtt.yaml` bit 1 and `features/mqtt-subscriptions.yaml` bit 2 of `reboot_reason_bits`),
  so the status LED and
  `reboot_required` name none of those features. A new reason takes the next free bit, listed in
  the CPU package.
- `reboot_required` (`features/reboot-required.yaml`) is the device's one internal flag for a
  reboot that is due: a saved change that waits for one, or a feature held back after repeated
  crashes until one retries it. It is on while `reboot_reason_bits` has a bit set. A feature with
  such a reason sets its bit and adds its name to `reboot_reasons` in `web_device_dashboard`'s
  `/api/device/status`.
- `web_device_dashboard` (`features/web-device-dashboard.yaml`) is the page at `/`, registered
  ahead of `web_server`'s own. Entity state and control go through `web_server`'s REST and
  `/events`, the Files screen through `web_file_browser` at `/files`, the Automations screen
  through `web_automation_editor` at `/automation-editor`; both prefixes are baked into the page
  at build time and reported at run time by `/api/device/capabilities`, which reports
  `web_climate_editor`'s `/climate-editor` and `web_schedule_editor`'s `/schedule-editor` too.
  Its `storage_id` is `user_storage`, which is what `/api/device/system/factory-reset` wipes —
  the same wipe the menu's Factory reset does.

## Boot order

`on_boot` blocks are spread across packages and ordered by priority:

| Priority | What runs |
| --- | --- |
| 800 | fill the `relays` / `inputs` vectors |
| 700 | `apply_modbus_bus` (the stored baud rate, parity and stop bits into `jxm_uart2`, and the Modbus frame timing re-derived from them), then `modbus_bus_applied = true`; the selects' `on_value` is a no-op before that flag. Build a submenu per entry of those vectors, named after the entity's label or name, with its settings rows, then a read-only row per virtual input in use |
| 600 | derive the fallback-AP SSID and password from the MAC (`set_wifi_ap`); read the RTC (`setup_time`, called from the device config), into the zone `timezone_settings` put in effect at `HARDWARE - 1`. `dallas_scan` sets up at this priority too: after the 1-Wire scan at 999, it binds slots and creates the sensors |
| 599.5 | `climate_hub` sets up: it registers its pool of climate entities, loads the thermostats and starts the enabled ones, so it sits below the `Temp N` sensors (600) and above `automations`, whose rules name thermostats |
| 599.25 | `bindings` sets up and drives the `Follow` relays once, skipping those a thermostat claimed at 599.5 |
| 599 | `automations` sets up: it resolves every rule's entity reference, so it has to stay below the 600 where the `Temp N` sensors are created, and every thermostat a rule names, so below the hub (`DATA - 1` against `DATA - 0.5`). The hub tells the engine of a thermostat only when one is created, restored or removed or a Save or a restore changes its presets, never at load: a rule built ahead of the hub would stay unbuilt until then. `board_info` reads the EEPROM here too, once `eeprom_cpu` (600) has answered |
| 598.5 | `schedules` sets up: it loads the schedules and finds the relays and thermostats they name, so it sits below the hub (`DATA - 1.5` against `DATA - 0.5`), whose changes it then hears of. It runs nothing at setup: the lists of the modes in force run once `pcf8563_time` reads valid, on a loop pass |
| 500 | add a `Temp N` submenu per bound slot to the Temperatures menu; add a row per loaded rule to the Automations menu; add a submenu per loaded thermostat to the Thermostats menu, and one per loaded schedule to the Schedules menu |
| 210 | `mqtt_config` applies the stored MQTT settings: the topic prefix and status topics, discovery, and the broker and credentials when MQTT is on. Ahead of the client's own setup (200) and the entities' MQTT components (`AFTER_CONNECTION`), which build their topics from the prefix; after `dallas_scan` (600), whose `Temp N` it hands to the client |
| 200 | `apply_network_mode`, then `network_mode_applied = true`; the select's `on_value` is a no-op before that flag, because the restored value fires before the interfaces exist |
| -100 | on a device that has its API key, which `api_server` loaded at its setup at `AFTER_WIFI`, mark `provisioning`'s network source provisioned (`boards/jxd-cpu-e1eth.yaml`), so the window never closes on that key however late the network comes up |

`littlefs_storage` mounts at 810, so the rule files are readable by the time `automations` loads
them. A wipe a factory reset asked for runs just before that mount. Three things leave the
partition unmounted with the request as it was, so the next boot tries again: a record NVS
cannot be read at all, a wipe that fails, and a wipe that cannot erase its own request
afterwards. An unreadable record is not "no wipe was asked for" — mounting on one serves the
files the reset promised to erase, on a device that came up on its factory credentials —
and mounting on a standing one takes the files written during that boot and erases them at
the next, saying nothing either time.
`crash_report` sets up at 809, right after the mount and ahead of the `config_json` keeper at
`HARDWARE + 5`, and writes the previous boot's crash record there.
Entity settings ride on `setup_priority` instead, ahead of every `on_boot` block: the
`config_json` keeper loads the files at `HARDWARE + 5`, and one apply component per settings type
pushes the values into the entities at `HARDWARE + 1`, before the switches and binary sensors set
themselves up. `virtual_inputs` sets up between the two, at `HARDWARE + 2`: the keeper has its
folder by then, and the slots in use are named and visible before the `switch` settings hand the
stored bindings to `bindings`, which looks an input up as it takes a binding, and before the
`binary_sensor` settings apply the labels. `bindings` sets up at `DATA - 0.75`, after every entity
and after the thermostats have claimed their relays, and drives the `Follow` relays they left free
once there; until then input changes are ignored. A relay whose start mode closes it at boot
stays closed until its thermostat's first loop pass. See [ENTITY_SETTINGS.md](ENTITY_SETTINGS.md).
The meter's calibration goes on in layers. The `atm90e32` configures the chip from its YAML at
`IO`. `meter_calibration` sets up at `DATA - 2`, once its `jethome_board_info` has read the
measuring board's EEPROM at `DATA - 1`, and writes the board's factory calibration from
`meter.cal` over it; without a usable record the YAML's calibration stays. `meter_settings` sets
up at `DATA - 3`, reads `meter.json` from the keeper's folder itself, as `virtual_inputs` does its
file, and writes the user's current transformers, whose gains derive from the factory
calibration. The file is no settings type of the keeper's, so the entity settings neither list
nor reset it.
`timezone_settings` sets up at `HARDWARE - 1`, right after the globals have restored Home
Assistant's zone at `HARDWARE`, and puts the zone in effect before anything that reads the local
time sets up. `ntp_servers` sets up at `BEFORE_CONNECTION - 1`, right after `sntp_time` has
started lwIP's client on its own servers, and restarts it on the first server to ask.

`mqtt_subscriptions` sets up at `HARDWARE + 3`: after the mount, and before the entity settings
apply at `HARDWARE + 1`, which is what lets a relay's Bound input be a slot's entity. It is also
ahead of `dallas_scan` at `DATA`, so the `Temp N` names are kept free by reservation, since no
probe exists yet, and ahead of the MQTT client, so the connect callback that subscribes the
slots' topics is in place before the first connect. It is the first to ask `mqtt_config` for the crash streak.

## Settings

Template `select` / `number` entities with `optimistic: true` and `restore_value: true`; lambdas
read them at boot, and Network mode and the Modbus settings again on every change.

Per-relay and per-input settings are a separate mechanism — JSON files on the user storage
partition rather than preferences — because there is one record per entity and they are meant to
be readable and editable on the partition. See [ENTITY_SETTINGS.md](ENTITY_SETTINGS.md).

## Temperature slots

The `dallas_scan` component (`components/dallas_scan`, id `temps` in `features/temperature.yaml`)
owns the slots: a slot → ROM address table, kept as a `config_json` file on the user partition
(`storage: file`), and one `sensor::Sensor` per bound slot, `Temp 1` … `Temp 16`, created at
setup rather than declared in YAML. `max_sensors` sizes the table
and the entity slots codegen reserves; `sensors:` hands the first slots to YAML sensors, the
scan fills the rest. Adding slots touches
`max_sensors`, `modbus-server.yaml`, the README and `TEMP_COUNT` in `scripts/modbus_probe.py`;
see "More slots" in [ONEWIRE_WORKFLOW.md](ONEWIRE_WORKFLOW.md).

## Modbus

`modbus_server` on `jxm_uart2`. Coils and discrete inputs share one bit table (a bit is a coil iff
it has a `write_lambda`), holding and input registers share one register table, hence inputs sit
at `0x0010`. A coil's `write_lambda` returns `false`, which `modbus_server` answers with exception
`0x04`, when the write would move a relay a thermostat holds. The ranges' names live in
`modbus_map:` next to the server in `features/modbus-server.yaml`, and the build checks them against
it: a range left unnamed, or a name on an address the server does not serve, fails the build. The
dashboard's Modbus tab lists that map. Keep `scripts/modbus_probe.py` in step with the server.

`modbus_tcp` (`features/modbus-tcp.yaml`) serves the same `modbus_server1` over Modbus TCP: it hands
each request to the server's own handlers, so the map, the exceptions and the thermostat's `0x04`
are the RTU ones. It is off until the `Modbus TCP` switch turns it on; the switch, port and unit ID
apply at once, in the component's next `loop()`, so the entities restore in any order. Each client
it allows is a socket it declares to ESPHome, which sizes `CONFIG_LWIP_MAX_SOCKETS` from that, and
so are its listener and the one that turns away a client past the limit.

## Coupled to upstream internals

- `boards/jxd-cpu-e1eth.yaml` gives the loop task 12288 B (`loop_task_stack_size`) because
  upstream's `web_server_idf` builds each state event for an `/events` client on the stack of
  whatever changed the state (`AsyncEventSourceResponse::send_json_()` and `prepare_json_()`,
  frames of 1072 B and 2448 B from 2026.10.2 through 2026.11.3), and rules set each other off 8
  deep before `automations` cuts them. In QEMU with an `/events` and an API client that takes
  8529 B from a REST switch request, 8737 B from Run now and 9569 B from a Modbus coil write on
  2026.11.3 (#345; 8529 B, 8885 B and 9749 B on 2026.11.0, the same tree), the deepest of the
  entries #328 measured, the panel, the menu, bindings and virtual inputs included. A bump
  measures those three again; #354 is to bring the means into the tree.
  The same 12288 B is `MIN_LOOP_TASK_STACK_SIZE` in `components/automations`, below which the
  build warns: its final validation reads `esp32: framework: advanced: loop_task_stack_size`
  from the validated config and takes 8192, upstream's default for that key, when it is absent;
  and the line `components/automations/README.md`, `components/web_automation_editor/README.md`
  and `doc/DEVELOPMENT.md` tell users to add: a new size goes into all of them.
- `components/chunk_writer` sends an answer with `httpd_resp_send_chunk` and so never goes through
  `web_server_idf`'s `send()`, which adds `DefaultHeaders`: it sets the one header upstream's
  `web_server_base` registers there, `Access-Control-Allow-Origin: *`, itself. A header upstream adds
  to that list goes into `ChunkWriter` too.
- Our components read an entity's name through `get_name_progmem().ram_ref()` (and log it through
  `get_log_name()`), since ESPHome 2026.11 deprecates `get_name()`. `ram_ref()` exists only where
  entity names live in RAM, which is every platform but ESP8266; this firmware builds for ESP32
  and the host.
- `boards/jxd-cpu-e1eth.yaml` marks `provisioning`'s source `0` provisioned at boot when the API
  key is there: that is the network source, which the manager registers in its constructor,
  before any other. Were it not, an added device would again close its window when no network
  came up in 15 minutes. Its `esphome: on_loop:` takes over from the manager, which stops its
  loop for good once the device is provisioned, whenever the device is unprovisioned with the
  window open, as `clear_noise_psk()` leaves it at once, 100 ms before the server stops taking
  the old key. It calls the manager's `loop()` itself, so past the timeout the window closes in
  that same pass. The manager compares the 32-bit `App.get_loop_component_start_time()` with its
  timeout, which that clock's wrap every 49.7 days puts back under it; once `millis_64()` is
  past 2^32 ms, `on_loop:` first sets the timeout to 1 ms, past at any 32-bit reading above 1.
  `provisioning: on_timeout:`, that `on_loop:` when the key it reads through
  `NoiseContext::load_psk()` changes, the menu's Forget HA and `web_device_dashboard`'s
  forget-api-key drop every client in `active_clients()` through
  `APIConnection::on_fatal_error()`: when the window closes upstream only sends them a
  `DisconnectRequest`, which a client can ignore and keep its session. Since 2026.10 it closes
  them itself when a key it makes active takes effect, 100 ms after the change; forget-api-key
  drops them before that, and the `on_loop:` drop only repeats upstream's.
- `components/display_menu_base` and `components/graphical_display_menu` are copies of
  upstream's, carrying `right_for_menu_enter`, the `display_menu.back` action, `fill_row`,
  item `weight`, submenus that may be empty and select and number rows that apply their value
  when the edit ends; naming them in `external_components` shadows the built-in ones.
  `display_menu.back` is one more `automation.register_apply_action` entry beside upstream's own
  menu actions, which have had no C++ class since 2026.10. Every changed hunk is marked
  `JetHome:` and `scripts/vendored-diff.py` prints the whole patch against the pinned ESPHome.
  Dropping the two names from `external_components` builds the upstream components instead.
- `components/ds2484` is a copy of upstream's whose `read_status_()` waits for the busy bit up to
  5 ms by `micros()` rather than for ten back-to-back reads: those ten took about as long as a
  1-Wire reset keeps the chip busy, 1.3 ms measured at 400 kHz, and on ESPHome 2026.10 the
  search at boot lost often enough that a new sensor got no slot (#323). Every changed hunk is
  marked `JetHome:` and `scripts/vendored-diff.py` prints it; dropping `ds2484` from
  `external_components` in `packages/boards/jxd-d6-r6-rev1.2.yaml` builds upstream's again.
- `components/atm90e32` is a copy of upstream's. `ATM90E32Component` is `final`, so the quantities
  and calibration registers upstream leaves out (#382, #383) cannot be added by a subclass. Its
  README records the source and the hash of every copied file and lists the changes. Every changed
  hunk is marked `JetHome:`, and `scripts/vendored-diff.py` prints them.
- `components/mqtt` is a copy of upstream's MQTT client. `MQTTClientComponent` holds its
  `MQTTBackendESP32` by value, and that class is `final`, so how the client's connections close
  and where its inbound events keep their data cannot be changed from outside (#378, #456). Its
  README records the source and the hash of every copied file and lists the changes. Every
  changed hunk is marked `JetHome:`, and `scripts/vendored-diff.py` prints them; dropping `mqtt`
  from `external_components` in `packages/features/mqtt.yaml` builds upstream's again.
- `components/dallas_scan` creates entities at runtime: codegen reserves their places in the
  entity tables (`CORE.register_platform_component`) and registers the device class and unit
  strings, C++ then calls the four-argument `App.register_sensor` and
  `web_server::WebServer::add_entity_config`. The menu rows are `MenuItem`s built by hand.
- Upstream builds ESP-IDF with `CONFIG_VFS_SUPPORT_DIR` off, so `components/littlefs_storage`
  calls `esp32.require_vfs_dir()` to keep `opendir`/`mkdir` from being stubs.
- `components/web_file_browser` sits on web-server internals: `/download` writes straight to
  `esp_http_server` through `AsyncWebServerRequest`'s `httpd_req_t *` conversion, `/upload` takes the
  multipart reader's two `handleUpload()` calls at index 0 as the start of a transfer, and that
  multipart branch exists at all only because `ota: - platform: web_server` defines
  `USE_WEBSERVER_OTA` — which a final-validate check in the component insists on.
- `components/web_device_dashboard` owns `/` only by registering first: it sets up at
  `setup_priority::WIFI - 0.5`, just ahead of `web_server`'s `WIFI - 1`, and `web_server_base`
  asks its handlers in registration order. `web_server` therefore runs without `local: true`:
  the page it would embed is never served. Its `to_code` also reads the validated config of
  `web_file_browser`, `web_automation_editor`, `web_climate_editor` and `web_schedule_editor`
  out of `CORE.config` to report their prefixes, the id of a `modbus_map` to report the map,
  and the id of a `timezone_settings` to serve `/api/device/time`, with an `ntp_servers`
  beside it, and of a `virtual_inputs` and a `meter_settings` to serve their routes.
- `components/modbus_map` derives its ranges from the validated `modbus_server` config: each
  `bits:` and `registers:` entry's `address`, `value_type` and whether it has a `write_lambda`,
  `courtesy_response`, and a value's width from `TYPE_REGISTER_MAP` in `modbus/helpers.py`. Final
  validation keeps nothing, so `to_code` derives them again out of `CORE.config`.
- `components/modbus_tcp` calls `modbus_server`'s public handlers (`on_read_coils`,
  `on_write_registers`, …) and restates for TCP the request parsing upstream's RTU hub keeps
  protected (`ModbusServerHub::process_modbus_client_frame_`), with the hub's length rule
  `client_pdu_length()`. On an ESPHome bump, diff that function: a function code, limit or
  exception the hub changes has to change in `mbap.cpp` too. Its fallback-AP filter finds the
  access point's subnet through ESP-IDF's default netif key `WIFI_AP_DEF`, and reads an IPv6
  link-local peer off lwIP's `in6_addr` (`un.u8_addr`). On an ESP-IDF bump, check both: without
  the key every client is refused while the access point is up. Its socket tests run the host's
  main-loop wait themselves through `esphome::internal::wakeable_delay()` and clear
  `esphome::internal::g_read_fds` to make the next pass see what a device does; both are internals
  of `esphome/core/wake.h`, so on an ESPHome bump the tests may need them renamed or replaced.
- `components/firmware_rollback`, behind the dashboard's `/api/device/system/rollback` and the
  display's Rollback row, reads otadata the way the bootloader does: the other slot is a target
  only when its entry is one `bootloader_common_ota_select_valid` would boot, so an entry marked
  invalid or aborted, or none at all, is no target. That a half-written slot reads as none is
  ESPHome's OTA backend's doing, which erases the other slot's otadata entry as an update begins.
  That the bootloader then guards the boot is ESPHome's too: `esp32`'s `enable_ota_rollback`
  defaults on wherever `ota:` and `safe_mode` are present, and `safe_mode` marks a boot good only
  when the running firmware is also the boot partition, so the firmware a rollback switched to is
  not confirmed before it has booted.
- `components/web_origin_guard` applies the rule upstream's `web_server_base` applies, since
  2026.11, to every handler `WebServerBase::add_handler()` registers (its
  `GuardMiddlewareHandler`), as it stands with no `allowed_origins` and no allow-any-origin build:
  no `Origin` passes, an `Origin` whose authority is the `Host` passes, anything else gets a
  `403`. Ahead of that rule it refuses a `Host` that does not name the device
  (`host_names_device()`, against `App.get_name()`), which upstream does not check, except for a
  `GET` that comes in on the access point's address while `captive_portal` is active. Upstream
  does not wrap what `add_handler_without_auth()` registers, `captive_portal` among it, so only
  the catch-all covers that; for everything else the two checks run one after the other (#348).
  The catch-all sits in front of every handler only because it sets up at `setup_priority::WIFI`,
  above `web_server` and ours at `WIFI - 1` and above the web_server OTA platform at
  `AFTER_WIFI`, and registers without auth, so it answers before upstream's wrapper of the
  handler behind it. It writes its `403` through `httpd_resp_*`, as it did when
  `AsyncWebServerRequest::send()` mapped `403` to a 500. `send()` still maps every
  status outside 200, 204, 400, 401, 403, 404, 409 and 422 to a 500, which is why
  `web_device_dashboard` and the three editors each carry a `send_status_` of their own and
  `web_file_browser` writes its `405` through `httpd_resp_set_status`.
- `components/web_auth` replaces the two `const char *` upstream's `WebServerBase` keeps and
  never copies, so the strings it hands over must outlive every request and the setters are
  called again after each change. Upstream reads them on every request (an unset pair lets the
  request through), but only a compiled `auth:` block defines `USE_WEBSERVER_AUTH`, without
  which there is no check and no setters at all; the block also carries the factory default. A
  final-validate check in the component insists on it.
- `components/virtual_display` (emulator only, see [QEMU.md](QEMU.md)) renders through
  `DisplayBuffer`'s protected `init_internal_` / `do_update_` and serves its endpoints as a
  `web_server_base` handler, setting the 405 status line through ESP-IDF's
  `httpd_resp_set_status` because the IDF response layer maps no such code.
- `components/climate_hub` has one climate entity per thermostat and nothing upstream lets a
  component add, remove or rename an entity after setup. So codegen reserves `max_controllers`
  places (`CORE.register_platform_component`, before any `await` in `to_code`), and `setup()`
  registers a pool of that many through the four-argument `App.register_climate`, each
  internal under the name `climate_hub/free` and in the web server's sorting map already. A
  thermostat that starts takes a slot, one that stops gives it back, internal again but under
  its own name. It leans on:
  - `EntityBase::configure_entity_` staying protected and callable from a subclass with this
    signature: the entity calls it again to rename a slot, show it or hide it, with the key the
    hub picks. Upstream keeps a pointer to the name, not a copy.
  - The API key being what `fnv1_hash_object_id` gives, as codegen's is: a thermostat gets the
    one its name gives unless another thermostat's name gives it too, another climate has it or
    another name had it since boot, else one hashed from its id. Upstream means to hash keys
    from the raw name instead (its partial revert `add18d4e3` put that off for 2026.8); a bump
    that brings it rekeys every YAML entity and leaves the thermostats on this one until
    `key_for_` follows.
  - `is_internal()` being read when the API and the web server list and push, not cached at
    setup (MQTT caches it, which is one reason the component has no MQTT support). The API
    reads it when it queues an entity for a client but reads the name and key only when it
    encodes it, so hiding a slot changes the internal bit alone, and a slot once shown never
    goes back under the placeholder: a hidden one whose name a running thermostat is renamed to
    takes that thermostat's old name and key.
  - `web_server` matching a climate by name on its own task, the first one that is not
    internal (since 2026.11; `include_internal`, which would change that, is refused), and a `/`
    never reaching a URL segment: a hidden slot answers no URL. The name
    and the traits change only on the loop task, the panel's menu included, so that task may be
    mid-read: the slot keeps them in fixed buffers, and a rename writes the one not in use.
  - `StaticVector::capacity()` for the room check, and `ClimateTraits` built with no custom
    modes: `get_traits()` adds the custom presets as a pointer to the slot's own list, so a copy
    owns none. The slot sets that list only through `set_supported_custom_presets_static()`,
    which points upstream's `ConstVector` at a table of the slot's, eight pointers to its fixed
    name buffers, and changes nothing but the length; the copying setter would allocate a new
    array and free the old one on every call. The names are rewritten in place, so `web_server`
    reading the list on its own task never follows a freed pointer. The static setter is meant
    for codegen and does not free an earlier copy, which holds because the slot never makes one.
  - `api::APIServer::active_clients()`, `APIConnection::send_message(DisconnectRequest)` and
    `on_fatal_error()`: after a structural change the component asks Home Assistant to
    reconnect with the request upstream sends when the provisioning window closes, and drops a
    client that cannot take it, since a client lists entities only on connect.
- `components/virtual_inputs` registers its pool the way `climate_hub` does: codegen reserves
  `max_inputs` places (`CORE.register_platform_component`, before any `await` in `to_code`), and
  `setup()` registers every slot through the four-argument `App.register_binary_sensor`,
  internal, under its fixed name. Showing and hiding a slot calls the protected
  `EntityBase::configure_entity_` again with the same name and hash 0, so it leans on
  `is_internal()` being read when the API and the web server list and push, as `climate_hub`
  does, and on the same reconnect to make Home Assistant list the change. `web_server`'s REST
  matches no internal entity by URL since 2026.11, so a free slot answers `404`.
- `components/timezone_settings` reads the zone Home Assistant sent one loop pass after the
  `homeassistant` clock's sync callback fires, in a named `defer`: upstream's
  `APIConnection::on_get_time_response` runs the sync callbacks (through `set_epoch_time()`)
  before it calls `time::set_global_tz()` with the zone the answer carries, so the callback
  itself still sees the old one. While the device follows Home Assistant, the zone in force at
  the second read is taken for its own; while it does not, a change between the two reads is the
  only sign that one arrived. `configure()` makes a read still pending first, so its own change
  is never taken for Home Assistant's zone. The `stored_timezone` global is the raw
  `time::ParsedTimezone`, which a restoring global stores by size: a change to the struct drops
  the stored zone once. The parser in `posix_tz_parse.cpp` is a port of
  `aioesphomeapi.posix_tz`, which ESPHome runs at build time; its suite fails when the pinned
  `aioesphomeapi` parses differently. It refuses an offset more than 24 hours from UTC, which
  Python takes: `RealTimeClock::dump_config()` and `ESPTime::timezone_offset()` negate the
  offset in 32 bits.
- `components/timezone_settings` sets the clock through a `time::RealTimeClock` subclass of its
  own that is never registered, calling the protected `synchronize_epoch_()`: that keeps the
  platform's `settimeofday` call and its skip within a second upstream's. It returns nothing, so
  the component reads the clock back to tell whether it took. The `uint32_t` it takes would
  end the range in 2106; the PCF8563's two-digit year ends it in 2100.
- `components/ntp_servers` takes lwIP's SNTP client over from upstream's `sntp` platform:
  `SNTPComponent::setup()` fills one slot per configured server and starts it, and the
  component, setting up right after, clears every slot and restarts it on one server. It does so
  with lwIP's own `sntp_stop()`, `sntp_setserver()`, `sntp_setservername()` and `sntp_init()`
  in one `esp_netif_tcpip_exec()` call (`lwip_sntp.cpp`): `esp_sntp.h`'s wrappers queue the stop
  and the start for lwIP's task but, with TCP/IP core locking, set the slots at once, so a reply
  could be taken under the new name before the stop, and the header hides the plain names. lwIP
  keeps the name's pointer, so the component hands it a string of its own and rewrites it only
  once no slot points there. Left with several servers, lwIP stays on whichever answered
  last, never returns to the first, and cannot say which one answered; with one it can do
  neither wrong. The component replaces upstream's `esp_sntp_set_time_sync_notification_cb()`
  callback with one that does what upstream's does, deferring the public
  `SNTPComponent::time_synced()` to the loop task, and first reads slot 0's name on lwIP's task,
  so the answer is credited to the server that sent it. A sync with no reply before it is
  upstream's first loop pass reporting a clock that was already set, after a software restart,
  and counts for nothing. lwIP times its next poll from the reply, ahead of the loop task, so
  the component goes back to the first server 5 s before that poll. ESP-IDF polls no more often
  than every 15 s whatever `update_interval` says.
- `components/automations` names entities by `fnv1_hash` of their object id and walks
  `App.get_binary_sensors()` / `get_sensors()` / `get_switches()` itself, so the hash and
  `EntityBase::get_object_id_to` are part of the on-disk rule format.
- `components/automations` conditions read an input's, a switch's or a sensor's state from inside
  that entity's own callback, when a rule it fires or a condition trigger watching it reads it,
  taking upstream at its word that the state is stored before the callbacks run.
- `tests/harness/main.cpp` is upstream's `tests/components/main.cpp`: the writer keeps what is
  outside its marker comments and puts the generated setup code into `original_setup()`, which
  is never called. `App` sizes its entity lists from the YAML and drops a registration past
  that, so each `tests/components/<name>/test.yaml` declares at least what its cases register.
  An entity's state update calls the controllers `esphome_controllers()` lists, the API server
  among them, in the static storage `original_setup()` would construct them in, so `setup()`
  constructs them there itself, never set up, and leaves `api::global_api_server` to the cases.
- `components/entity_config` force-defines `USE_BINARY_SENSOR_FILTER` so the filter chain compiles
  without YAML filters, appends a `binary_sensor::Filter` at run time, and keys every stored
  record on `fnv1_hash(object_id) == EntityBase::get_object_id_hash()`, an equality upstream does
  not promise.
- `components/config_base` schedules its debounced save with a named string timeout and flushes
  from `on_shutdown()`.
- `components/loop_job` reaches into `App.scheduler.set_timeout()` because `Component::defer()`
  is protected and the owner is not the dispatcher, and it takes the scheduler at its word that
  another task may schedule into it.
- `components/bindings` subscribes once per input with `add_full_state_callback` and never
  unsubscribes: upstream has no callback removal, so rebinding goes through its own table.
- `components/automations` adds `add_full_state_callback` to the inputs a condition trigger reads,
  because the plain state callback is called neither for an input's first state when it does not
  trigger on it nor for a lost state.
- `components/crash_report` takes the crash record the one way upstream hands it out, as log
  lines: it checks `esp32::crash_handler_has_data()`, catches what `esp32::crash_handler_log()`
  prints through a logger listener (`logger.request_log_listener()`, `add_log_callback`), then
  calls `esp32::crash_handler_clear()`. The file carries the formatted lines tagged
  `esp32.crash`, cut after the first `]: ` and stripped of colour codes, so the tag, the log
  line layout and `crash_handler_log()`'s wording are part of the report format the decoder
  reads.
- `components/mqtt_config` runs the stock `mqtt` client from settings it stores, and leans on
  how that client works:
  - esp-mqtt takes the broker and credentials when the client first connects and keeps them for
    the boot, so they are pushed once, before the first start; every later change waits for a
    reboot. Command topics are subscribed at the entities' setup with the boot's prefix, so a
    first start waits too once the effective prefix differs from the boot's, whichever save
    changed it. `disable()` does not take an ESP32 client off
    the broker, so nothing calls it.
  - `set_topic_prefix()` stores the prefix as given: codegen decides the MAC, passing
    `App.get_name()` when the YAML prefix is the node name and `name_add_mac_suffix` is on, and
    builds the birth, will and shutdown topics on it the same way (`esphome/mqtt_topics.py`), so
    all of them carry the MAC; final_validate holds the YAML to that. A stored prefix re-targets
    the three status topics at boot.
  - The default client id has no getter: the component rebuilds it with the client
    constructor's formula (node name, `-`, MAC).
  - `state_topic: null` hides an entity because an empty custom state topic makes
    `compute_is_internal_()` true, and `call_setup()` caches that before it registers the
    component. The `Temp N` bridge creates `MQTTSensorComponent`s itself and calls their
    `call_setup()`.
  - Removing Home Assistant entries is the client's own clean mode (`set_discovery_info(…,
    clean=true)`) plus `schedule_resend_state()` on every component. Once the client is
    connected and no component `is_resend_pending()` (which never reads true early, because
    `is_connected()` turns true in the same loop pass that schedules the resends), a probe goes
    to `<prefix>/mqtt_config/cleanup`, which the client subscribes to, and its echo finishes
    the cleanup; a probe with no echo after 10 s is sent again. It leans on the broker passing a
    client's messages on in the order they came, and on the client's async send task keeping
    that order.
  - Why a connection failed comes from the ESP32 backend's log lines under the tag `mqtt`,
    `Connection refused error: 0x%x` and `socket errno:`, read through a logger listener; a
    reworded line degrades the reason to "unreachable". `set_on_connect` and
    `set_on_disconnect` add to lists and run on the loop task.
  - `USE_NETWORK_IPV6` is defined with a value, `false` on these builds, so it is tested with
    `#if`, never `#ifdef`.
  - Upstream's default `clean_session: false` would keep removed topics subscribed on the
    broker; final_validate requires `true`.
  - Upstream's `MQTTSwitchComponent` is `final`, so a switch's commands cannot be checked against
    `switch_hold` inside it. Codegen gives every visible switch a `HoldAwareSwitch` with the same
    options instead, whose setup, discovery and state copy upstream's, and `setup()` sets an
    empty state topic on upstream's own, which makes it internal at its later setup: it neither
    subscribes nor publishes. A change to upstream's switch component is copied there.
  - final_validate requires `idf_send_async: true` on ESP32: the client then publishes from a
    task of its own through a queue of 29, so a broker that stops reading blocks that task, not
    the loop. A publish that finds the queue full is dropped; a component's resend, discovery
    included, comes back on the next loop pass, a state change in between does not.
  - final_validate caps `max_payload_size` at 2048 and wants esp-mqtt's buffer at least 256
    bytes larger. ESPHome sets no buffer size, which leaves esp-mqtt's 1024 bytes, and a packet
    larger than the buffer reaches the client as several of the 31 events its backend queues,
    while the client's subscribe pacing (`subscribe_fits()`) leaves room for one per retained
    message: a burst of larger ones drops events, and the client joins what is left by offset
    alone (#367). 2048 bytes of payload, the header and a topic of up to 251 bytes fill 2304
    bytes at QoS 0, which every subscription here uses, on topics of 247 bytes at most. A QoS 1
    packet carries two bytes more, and a wildcard filter bounds no topic, so an `on_message`
    trigger added in YAML with either can still see a message near the cap as two events. Each
    queued event keeps room for the largest piece it has carried, up to about 31 × 2.3 KiB after
    a burst of 2 KiB messages; the copy in `components/mqtt` keeps it in PSRAM where there is
    some, and drops a message it finds no room for instead of aborting (#378, #456). Before
    2026.11 the client buffered a message whole, and 48 KiB aborted the device.
  - final_validate refuses a `transport` other than `tcp` and every option upstream's
    `_derive_tls()` turns TLS on for: the certificates, `verify_ssl`, `skip_cert_cn_check: true`
    and `tls: true`. The device's settings, port 1883 by default, are for plain MQTT. An option
    upstream adds to that list has to be added to `TLS_KEYS` or `TLS_FLAGS`.
  - The package turns on `CONFIG_MBEDTLS_DYNAMIC_BUFFER`: mbedTLS sizes each record's buffer to
    it and frees it after use, instead of holding 16 KiB and 4 KiB for a session. The firmware
    update check's session meets a burst of retained messages at boot, with the rules' share
    already taken (#378). It sits in the MQTT package because the memory it saves is what the
    client needs; PM380, which has no MQTT, keeps its TLS buffers as they were.
- `components/mqtt_subscriptions` creates its entities at run time the way `dallas_scan` does
  (reserved table places, the four-argument `App.register_*` with hash 0, `add_entity_config`),
  and gives them no MQTT component, so they never reach the broker. Its name check builds object
  ids with `EntityBase`'s per-byte rule (`to_snake_case_char`, then `to_sanitized_char`). An
  On/Off slot is a level on its first value because of `set_trigger_on_initial_state(false)`:
  `StatefulEntityBase` skips the plain callbacks on a first state, also the first after
  `invalidate_state()`, and always calls the full-state ones. It relies on the client calling
  subscription callbacks on the loop task with the whole payload; the client buffers it whole
  first, up to `max_payload_size`, and the crash guard's suspension stage answers a crash in
  that path.
  - The client sends its whole subscription list at once on every connect, and the ESP32
    backend queues inbound events in a pool of 31 that the loop drains one per pass: 16 retained
    values on top of the command topics overflowed it. So the slots' topics enter the list only
    once the client is connected, four at a time, the next four once each has had its message
    or none has come for a second, and leave it on every disconnect.
  - Leaving means erasing our entries from the client's protected list, reached through an
    explicit template instantiation (which may name a protected member; the class is `final`)
    and told apart by their topic source's builder, a function of ours. They hold nothing the
    client frees on its own removal: the topic source points at our topic string, and the
    callback is one pointer, which the client stores inline rather than boxed. The client's
    `unsubscribe()` would ask the broker, an error while disconnected, and drop a command topic
    of the same name too.
- `tests/harness/components/mqtt` stands in for upstream's `mqtt` on the host: its schema and
  codegen are upstream's own module, its C++ copies the client's setters, topic matching,
  discovery info, resend pass, how it keeps a subscription and when one goes out. A signature
  drift shows in the ESP32 builds; a behaviour drift only by re-reading upstream's
  `mqtt_client.cpp`, `mqtt_topic_match.h` and `mqtt_component.cpp`.

Re-check each of these on every ESPHome bump.
