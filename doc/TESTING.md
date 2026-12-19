# Testing

Every component with tests has a Google Test suite under `tests/components/<name>/`, built for
ESPHome's `host` platform by `esphome compile`, so nothing here needs an ESP toolchain.
`tests/run.py` finds the suites and builds and runs each one; CI does the same in the
`unit-test` job.

```bash
python tests/run.py                                    # every suite
python tests/run.py automations                        # one component
python tests/run.py automations -- --gtest_filter='Storage.*'
```

## Through the registry mirror

The suites take googletest and ArduinoJson from the PlatformIO registry, which answers a busy
runner 429. The `Unit tests` job takes them through the registry mirror on cr instead, which
caches them, on an ESPHome patched to be pointed at it (`tests/harness/esphome-patches/`). To
run the suites the same way, from the internal network (the mirror serves 10.0.0.0/8 only):

```bash
python tests/patch_esphome.py apply
ESPHOME_PLATFORMIO_REGISTRY_URL=https://cr.int.jethome.com:8444 python tests/run.py
```

The patched ESPHome behaves as before while the variable is unset. With it set, the lookups go
to the mirror alone, so a mirror that is down fails the build. After switching between the
registry and the mirror, every suite fetches its libraries once more: ESPHome names a library's
directory after the URL it came from. PlatformIO keeps each lookup's answer for an hour, whichever
of the two gave it, and its download URLs with it: for an hour after a switch the downloads go
where the previous answers point, unless you delete `~/.platformio/.cache/http` first (#483).

## Layout

```
tests/
  run.py                    # finds the suites under tests/components/, builds and runs each
  patch_esphome.py          # patches the installed ESPHome from harness/esphome-patches/
  harness/
    main.cpp                # upstream's tests/components/main.cpp: runs the tests instead of setup()
    environment.cpp         # constructs App, which that setup would have done
    fake_atm90e32.h         # an ATM90E32AS behind the spi stand-in; a suite that drives one
                            # lists it in its includes
    googletest.yaml         # the googletest version every suite builds against, as a package
    esphome-patches/        # what the Unit tests job patches the pinned ESPHome with, the
                            # version and file hashes each patch is for in manifest.json
    components/
      chunk_writer_host     # test-only key that pulls chunk_writer into a host build
      dir_storage           # test-only storage backend: a directory on the host
      display_menu_host     # test-only key that pulls display_menu_base into a host build
      loop_job_host         # the same for loop_job
      switch_hold_host      # the same for switch_hold
      mqtt                  # stand-in for upstream's, which builds for ESP platforms only: a client
                            # and entity components a test drives in place of a broker
      one_wire_host         # test-only 1-Wire bus: the cases set what the boot scan found
      pid_host              # test-only key that pulls upstream's pid in: climate_hub's
                            # autotuner is checked against upstream's own
      spi                   # stand-in for upstream's, which validates for ESP and RP2 only: an
                            # SPI device builds on the host and talks to the case's fake chip
      web_server            # stand-in for upstream's, which builds for ESP platforms only
      web_server_base       # stand-in for upstream's, so HTTP handlers run on the host
  components/
    atm90e32/                 # the copy over a fake ATM90E32AS: frames, lock, registers after setup
    atm90e32_no_flags/        # the copy on a firmware without its binary_sensor platform
    automations/
      test.yaml             # host config: the component under test, its entities, the harness
      cases/                # the tests; common.h holds what they share
      test_schema.py        # the component's YAML schema, run with unittest by run.py
    automations_no_climate/   # automations and web_automation_editor on a firmware without
                              # climate_hub; their own suites build with it
    bindings/               # the same layout, one suite per component
    case_fold/                # fold_cases.tsv: every code point the table folds, and some it must
                              # not, which the dashboard holds the clients' table to as well;
                              # written by scripts/build-case-fold.py
    chunk_writer/
    climate_hub/
    config_json/
    crash_report/
    dallas_scan/
    display_menu_base/
    ds2484/                   # the status wait, over a fake DS2484 whose busy bit lasts a set time
    entity_config/
    firmware_rollback/
    i2c_eeprom/
    jethome_board_info/
    jethome_manifest/
    jethome_update/           # test_schema.py alone: the entity needs ota.http_request, which
                              # upstream refuses on the host platform
    littlefs_storage/         # test_schema.py alone: the C++ is ESP-IDF only
    loop_job/
    meter_calibration/        # meter.cal from a fake EEPROM through jethome_board_info to the
                              # harness's fake ATM90E32AS, booted in the firmware's priority order;
                              # vectors/ holds jeefs's test vectors, as copied
    meter_settings/           # the settings over the harness's fake ATM90E32AS, booted in the
                              # firmware's priority order, and web_device_dashboard's meter routes
    modbus_map/               # test_schema.py alone: the class only holds what the build derived,
                              # and web_device_dashboard's suite reads one
    modbus_tcp/               # MBAP framing, requests answered by a server built like the relay
                              # board's, and the server on loopback sockets, pumped through the
                              # host's select() the way the main loop runs it
    mqtt_config/
    ntp_servers/
    panel_text/
    schedules/
    schedules_no_climate/     # schedules on a firmware without climate_hub; its own suite
                              # builds with it
    status_indicator/
    switch_hold/
    timezone_settings/        # posix_tz_cases.tsv: what ESPHome's Python parser makes of every
                              # zone in tzdata, which the device's parser is held to; written by
                              # generate_fixture.py, rerun after a tzdata or aioesphomeapi bump
    virtual_display/          # test_schema.py alone: the C++ includes <esp_http_server.h>,
                              # which the host platform has no header for
    virtual_inputs/           # the cases boot the pool, the entity settings, the bindings and the
                              # rules in the firmware's priority order
    web_auth/
    web_automation_editor/
    web_climate_editor/       # contract.json: requests and their answers, which the dashboard
                              # also runs against the client mock (see below)
    web_device_dashboard/
    web_file_browser/
    web_origin_guard/
    web_schedule_editor/      # contract.json as the thermostat editor's, with a clock (see below)
```

## Adding a suite for a new component

1. `tests/components/<name>/test.yaml`: copy `automations/test.yaml`, keep the `googletest`
   package (`tests/harness/googletest.yaml` pins the version for every suite) and the `esphome:`
   block (name it `<name>-test`, keep `includes` and the sanitizer flags), replace the
   `external_components` and component sections with the component under test and whatever it
   needs, and declare at least the entities the cases will register.
2. `tests/components/<name>/cases/`: the tests, in `esphome::<name>::testing`, as upstream's.
3. `tests/components/<name>/test_*.py` for the schema: what a bad config is refused with.
4. Nothing else: `run.py` and CI pick the directory up. A component the host platform cannot
   build gets a directory with `test_*.py` and no `test.yaml`; the runner then skips the build.

## Thermostat editor cases

`web_climate_editor` keeps its cases in two places. A request whose answer the dashboard's client
mock must give as well goes in `contract.json`: the suite sends it through the handler, and the
dashboard runs the same file against the mock. What only the device can show stays in `cases/`:
the files on disk, the log, a job reaching the loop task, the relays' states.

`contract.json` holds:

- `$comment`: free text.
- `environment`: what both sides have: `max_controllers`, the YAML `climates`, the `sensors`
  (`object_id`, `name`, `unit`) and `switches` (`object_id`, `name`) a case may name, and the
  ids neither has (`missing`).
- `fixtures`: thermostat documents by name. A case's `setup` lists the ones it needs, each
  POSTed to `save` in that order and answered `200`.
- `cases`: each one starts on a device with no thermostat but its `setup`:
  - `name`: a sentence, unique.
  - `setup`: fixture names, optional.
  - `device_only`: a state only the device can be put in: `loop_busy`, `storage_failed`,
    `storage_unwritable`, `file_cap`, `no_free_entity`, `file_stays`, `newer_file`, where a
    newer firmware wrote the files of the `setup`, as version 9, and the device booted on them,
    `calibrated`, where every thermostat of the `setup` has a calibration's result as its gain set
    1 (heat, `zn_pi`, Ku 10, Pu 1200, kp 4.5, ki 0.0045, kd 0, `uneven`, named `Measured`), or
    `low_space`, where the storage has less than 64 KiB free. The mock skips the case. The state
    holds for the case's own request, not for `then`; `calibrated`'s set stays.
  - `method`, `path`: `GET`, `POST` or `OPTIONS`, and the route below `<url_prefix>/api/` with
    its query, sent as written.
  - `body`: `null` for none, a string as written, anything else as its JSON.
  - `pad_to`: blanks appended to the body up to that many bytes, optional.
  - `status`: the HTTP status.
  - `error`: the exact error of a failure; or `error_prefix`, how it starts, when the rest is
    not the API's own words (the JSON parser's name for what it refused).
  - `headers`: headers the answer carries, by name.
  - `expect`: dotted paths into the answer and the value found there, numbers to a float's
    precision and `null` for a null that is there. A segment is a key, an array index, or
    `key=value` for the first element whose `key` has that value.
  - `absent`: paths the answer does not have.
  - `then`: requests that follow, each with the keys from `method` to `absent` and no other: no
    `name`, `setup` or `device_only`.

A key not listed here fails the suite, a misspelt one included.

## Schedule editor cases

`web_schedule_editor` splits its cases the same way: a request whose answer the dashboard's
client mock must give as well goes in `contract.json`, what only the device can show stays in
`cases/`. The file has the thermostat editor's keys, with these differences:

- `environment`: `max_schedules`; `now`, the device's local clock as
  `{"day": "wed", "time": "10:15:42"}`; the `relays` (`object_id`, `name`) and `thermostats` a
  case may name, each thermostat as `targets` answers it without `scheduled_by`; and the ids
  neither side has (`missing`). The suite checks that its device is the one described.
- `fixtures`: schedule documents by name, POSTed to `save` as a case's `setup` lists them.
- `clock`, in a case: the device's clock for the whole case, its `setup` and `then` included, in
  place of `now`; `null` is a device that has no valid time yet.
- `held`, in a case: relays a running thermostat holds for the whole case, as
  `{"<relay object_id>": "<thermostat name>"}`; each a relay of the environment.
- `climate_hub`, in a case: `false` runs the whole case on a firmware without climate_hub: no
  thermostats, and every thermostat action is skipped.
- `device_only`: `loop_busy`, `storage_failed`, `storage_unwritable`, `file_cap` and
  `newer_file` as above.

No wait of a mode's list ends within a case, on either side: an answer is what the list did up
to its first wait.

A key that neither section lists fails the suite.

## Before a thermostat pull request

The host suites restart a thermostat over a directory that stands in for the flash; only QEMU
shows it across a power cut on the real LittleFS, and as Home Assistant sees it over the native
API. Before a pull request that touches the thermostats, run the QEMU smoke check as well; CI
does not:

```bash
.venv/bin/python scripts/qemu-climate-smoke.py
```

What it checks and its options are in [QEMU.md](QEMU.md#the-thermostat-smoke-check).

## Rules every suite lives by

- Nothing declared in `test.yaml` is set up: the harness `main.cpp` runs the tests instead of
  the generated setup, and `environment.cpp` constructs `App` because that setup would have.
  The YAML only pulls the sources in and sets the `USE_*` defines.
- `App` sizes its entity lists from the YAML and silently drops a registration past that. A new
  entity in the cases needs a matching declaration in the YAML.
- A component that subscribed to an entity has to outlive the process: the entity keeps a
  callback into it. Keep such objects alive across tests instead of destroying them.
- Nothing runs the scheduler, so a `set_timeout`, `set_interval` or `defer` never fires unless a
  test calls `App.scheduler.call(millis())` itself after letting the clock advance, as the
  config_json debounce test does. Otherwise a component gives the tests a seam instead: a virtual
  they override, or a step they call.
- Logger listeners exist only when the YAML asks for them: `test.yaml` carries
  `-DUSE_LOG_LISTENERS -DESPHOME_LOG_MAX_LISTENERS=1` so a suite can read what was logged. A
  component that requests a listener slot of its own (`crash_report`, `mqtt_config`) gets them
  from codegen instead, and the hand-set flags would clash with it. A suite that has such a
  component and reads the log itself sizes a slot of its own with a `logger: on_message:`
  trigger, as `crash_report`'s does; the list drops a listener past its size without a word.
- The host preferences keep no record over 255 bytes. A component that stores a larger one
  (`mqtt_config`) reads and writes it through a virtual seam the tests override.
- A suite that needs `mqtt:` loads the `mqtt` stand-in from `tests/harness/components`. Every
  entity then gets a stand-in MQTT component, as on a device; `connect_for_test()`,
  `drop_for_test()`, `deliver_for_test()` and `process_resends_for_test()` on the client play
  the broker, and `published` holds what went out.
- An I2C component validates on the host only with an `i2c:` bus that names a `device:`;
  nothing opens it. The suite drives the component over a fake `i2c::I2CBus` of its own.
- An SPI component validates on the host with the harness `spi` in `external_components` and
  an `spi:` block that has only an `id`; the device keeps upstream's `cs_pin`. The case attaches
  a `spi::HostSPITarget` with `set_host_target()`, and every byte the component clocks goes to
  it, chip select as `select()`.
- A 1-Wire component needs `one_wire: - platform: one_wire_host` from the harness: upstream's
  `gpio` bus compiles on the host but does not link. The case sets the devices the boot scan
  found with `set_devices()`; every device answers all ones, so no scratch pad passes its
  checksum and a reading is never published.
- Entity strings (units, device classes, icons) are indices into tables codegen builds from the
  YAML: declare the unit in `test.yaml` and pass its index in `entity_fields`.
