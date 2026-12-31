# Running device firmware in QEMU

Boots a **real** JXD device config in Espressif's QEMU fork, with working networking and a
browser front panel for the LCD. The emulated device serves its web server and REST API on a
forwarded host port and keeps its flash state (NVS, LittleFS) across restarts — no hardware
involved.

```bash
./scripts/qemu.sh run jxd-r6-e1eth-lcd --daemon --wait-http 240
# → http://127.0.0.1:8080          the dashboard, with web_server's REST and /events
# → http://127.0.0.1:8080/panel    the 128x64 screen and its joystick
# both ask for the web server's credentials: admin / admin on a freshly built image
./scripts/qemu.sh stop                              # when you are done
```

## Prerequisites

The JetHome build of Espressif's QEMU fork, [jethome-iot/qemu](https://github.com/jethome-iot/qemu):
Espressif's `esp32` machine, which upstream `qemu-system-xtensa` lacks, plus I2C chips that
can be attached from the command line, which Espressif's own build lacks. It unpacks next to
any Espressif install, and needs libslirp for user-mode networking:

```bash
./scripts/qemu.sh install-qemu     # → ~/.espressif/tools/qemu-xtensa/<version>/
sudo apt install libslirp0         # the binary will not start without it (macOS: brew install libslirp)
```

The script prefers a JetHome build over a newer stock one, refuses an upstream build, and
takes `QEMU_XTENSA=...` as an override. Compiling uses the repo venv (`requirements.txt`),
which the script activates itself.

## Commands

```bash
./scripts/qemu.sh list                       # device configs, marking the running ones
./scripts/qemu.sh run <device>               # compile, build the flash image, boot
./scripts/qemu.sh run <device> --no-build    # boot what was built last
./scripts/qemu.sh run <device> --fresh       # wipe emulated flash first (factory device)
./scripts/qemu.sh build <device>             # compile only
./scripts/qemu.sh image <device>             # (re)create the padded flash image only
./scripts/qemu.sh stop [<device>]            # stop instances, keep flash state and build
./scripts/qemu.sh clean [<device>]           # stop instances, drop wrappers and flash images
./scripts/qemu.sh install-qemu               # fetch the JetHome QEMU build for this machine
```

`<device>` is the bare name of a config under `devices/<family>/`, e.g. `jxd-r6-e1eth-lcd`.

Options: `--http-port` (default 8080), `--api-port` (6053), `--ota-port` (3232),
`--modbus-port` (5020, to the device's Modbus TCP port 502), `--psram 2M|4M|none`, `--eeprom <file>`
(below), `--no-wdt`, `--daemon`, `--wait-http <sec>`. Exit an interactive session with `Ctrl-A x`.
Each instance holds all four forwarded ports, so a second one needs its own set — a clash is caught
before QEMU starts and names the port:

```bash
./scripts/qemu.sh run <device> --http-port 8091 --api-port 6064 --ota-port 3243 --modbus-port 5031 --daemon
```

Modbus TCP is off until the `Modbus TCP` switch is turned on, and the forward follows port 502 only:
a device moved to another port is out of reach through it.

### Stop what you started

A `--daemon` instance outlives the session that started it, and it is not idle scenery: it
keeps its ports and keeps writing back into its flash image. The next `run` of the *same*
device clears it away, and a `--wait-http` timeout stops the instance it just started rather
than leaving it holding the ports; `image` refuses outright instead of rewriting a flash file
the live instance would write back over. Anything else just sees ports taken. `stop` leaves the
build and the flash alone, so the device comes back with its saved state via `run --no-build`;
`clean` throws the flash away too.

## How a real config gets into QEMU

No QEMU-specific device config is maintained. `scripts/qemu.sh` generates a throwaway wrapper —
`devices/<family>/<device>.qemu.yaml`, gitignored — whose `packages:` are the real config, then
`packages/qemu/qemu.yaml`, then `packages/qemu/qemu-<device>.yaml` if it exists. Packages merge
in order and later ones win, so the overlays override the device; `!remove` drops keys the new
schema rejects and `!extend` patches list entries by id.

The wrapper sits next to the device config because fonts, icons and `${components}` resolve
against the main config's directory. The build is renamed `<device>-qemu`, so the emulator gets
its own build directory instead of forcing a full ESP-IDF rebuild on every switch.

## What the overlays change, and why

`packages/qemu/qemu.yaml` — only what QEMU physically cannot do:

| Override | Reason |
|---|---|
| `ethernet: type: OPENETH`, every PHY key removed | The board drives a LAN8720 through the ESP32 EMAC, which QEMU has no model for. OPENETH is the virtual OpenCores MAC behind `-nic model=open_eth`, and its schema takes no PHY keys — including `clk:`, so removing `clk_mode:` instead would be a silent no-op that fails validation. |
| `network_mode`: `restore_value: false`, `initial_option: Ethernet` | No radio is emulated. Ethernet is the one mode that never touches the WiFi stack, and pinning it keeps a mode restored from emulated NVS from calling `esp_wifi_init()`. The select is still there and still switchable — switching to Auto or WiFi at runtime is untested. |
| `esp32: flash_mode: dio` | QEMU's flash model serves the bootloader path fine but hands the runtime driver garbage in QIO, so LittleFS reports "Corrupted dir pair" and format never succeeds. |
| `vin_meas` / `poe_voltage`: `update_interval: never` | **Fatal otherwise.** No ADC, and the conversion never completes: `ADCSensor::sample()` spins with interrupts off until the interrupt watchdog reboots the chip — a boot loop, not a failed component. The entities stay (`input_voltage` reads both) and just never sample, so the screen shows `VIN: nanV`. |
| `fn_button`: `template`, its pin removed | GPIO0 reads low in emulation, which the inverted pin takes as a button held from boot, so FN could never be pressed. As a template sensor it starts released, and the panel's `fn` key presses and releases it. |
| `esphome: name_add_mac_suffix: false` | QEMU burns no eFuse MAC, so the suffix is `-000000` everywhere; it also costs 7 of the 31 hostname characters the `-qemu` rename needs. |

ESP-IDF's own messages are compiled out below `ERROR` by default. To see driver-level detail while
diagnosing an emulation problem, add `esp32: framework: log_level: DEBUG` to the overlay; ESPHome's
`logger: logs: esp-idf:` cannot bring them back on its own. At that level a burst of lines can
reset the emulated device with `Interrupt wdt timeout` in the UART interrupt, so turn it back down
once the detail is caught; hardware has not shown this.

The board overlays in `packages/qemu/` replace what hangs off the I2C expanders. Each device's
`packages/qemu/qemu-<device>.yaml` pulls in the ones it needs, the R6's with a room for the
thermostats, and stands in itself for what else the emulator lacks, as the PM380's does:

| Overlay | |
|---|---|
| `board-d6-r6.yaml` | The six relays and six inputs become `template`, keeping every id, name and automation — a relay then toggles over REST and holds. A `template` input cannot change on its own, so six `Drive input N` switches publish onto them over REST. With nothing left pointing at the expander it is removed too, which is where most of the log noise went. |
| `panel-jxd-display.yaml` | The panel becomes a [`virtual_display`](../components/virtual_display/README.md) and the joystick becomes `template` sensors the front panel publishes into. |
| `qemu-jxd-pm380-e1eth.yaml` | The meter's ATM90E32 has no model in the emulator: its setup fails, its entities stay unknown, it is never polled, and after a minute the status LED shows code 3. The meter page shows `--`. |
| `climate-plant.yaml` | A room for the thermostats: the `QEMU Room Temperature` sensor warms while `Relay 1` is on and cools towards 15 °C otherwise, since no `Temp N` probe exists here. What the relay does reaches it ten seconds later, so a calibration has a delay to measure, and takes a few minutes. |

The panel overlay patches the joystick sensors by id, so every button in
`packages/display/buttons.yaml` needs one.

## Talking to the emulated device

The web server wants the credentials of [`web_auth`](../components/web_auth/README.md), Digest
and `admin`/`admin` on a freshly built image, so every request below carries `--digest -u`. Note
that the web server matches REST entities by **name**, not object id, so the path segment is
the display name URL-encoded, and the ESP-IDF httpd rejects a POST with no `Content-Length`
(`-d ""`):

```bash
A='--digest -u admin:admin'
curl -s   $A 'http://127.0.0.1:8080/switch/Relay%201'                  # {"id":"switch/Relay 1",...}
curl -sX POST -d "" $A 'http://127.0.0.1:8080/switch/Relay%201/turn_on'
curl -sX POST -d "" $A 'http://127.0.0.1:8080/switch/Drive%20input%203/turn_on'   # raises Input 3
```

A password set from the dashboard is kept in flash, so it outlives a restart of the emulator
but not a fresh image.

A device without an API key, a fresh image among them, turns every native API client away from
15 minutes after its boot, as stock `provisioning:` has it: attach Home Assistant or
aioesphomeapi before then and set a key, or restart the emulator first.

The `Drive input N` switches are listed like any other entity, in the dashboard, in `/events`
and among the switches the editors offer: `web_server` reaches no internal entity by URL, so
they could not stay hidden and still take a command.

## The thermostat smoke check

Run it before a pull request that touches the thermostats. CI does not run it.

```bash
.venv/bin/python scripts/qemu-climate-smoke.py                       # compile, boot, check, stop
.venv/bin/python scripts/qemu-climate-smoke.py --no-build            # the last build, on the flash it left
.venv/bin/python scripts/qemu-climate-smoke.py --no-build --fresh    # the last build, on blank flash
.venv/bin/python scripts/qemu-climate-smoke.py jxd-r6-e1eth          # another device
```

It boots `jxd-r6-e1eth-lcd` unless given another device, creates a thermostat named
`QEMU Smoke` with presets over the [climate editor's API](../components/web_climate_editor/README.md),
on the room of `climate-plant.yaml` and the first relay that no enabled thermostat names, and
checks from the native API, as Home Assistant sees it, that:

- the built-in and custom presets are listed;
- a pick, from the API or the editor, applies the preset's target and mode, and a preset that
  keeps the mode leaves it as it was;
- a values-only edit of the presets makes no client reconnect, and the active preset's new target
  applies at once;
- gain sets are saved, renamed (in another script), applied into the thermostat's file and
  deleted, and a deleted set's number is not given again; a sets file written back over the file
  API, as a restore writes it, lists whole in chunks and pages by `after` and `limit`;
- the active preset, the applied set's gains and the sets survive a restart of the emulator;
- deleting the thermostat deletes its sets.

It prints one line per check and stops at the first failure with exit status 1. On the way out,
Ctrl-C and a closed terminal included, it deletes the thermostat, or warns that it could not
when the device no longer answers, and stops the emulator; `--keep-running` leaves the emulator
up. A start replaces an instance of the same device that is already running, as `run` does.

A compiling run boots blank flash, since every compile makes a new firmware image. `--no-build`
boots the flash the last run left, and `--fresh` blanks it there. Each run stops the emulator
within a minute of a boot, which safe mode counts as a failed one: after several `--no-build` runs
in a row the device comes up in safe mode, the check says so, and `--fresh` clears it.

A start that nothing answers within `--boot-timeout` (180 s) is taken for a QEMU hang and made
again, three starts in all; each hung start that is retried leaves its log as `qemu.log.<n>`, the
last start's stays in `qemu.log`, and the `PASS` line counts the retries. A device that answers
but never lists its thermostats in that time fails without a retry.

The ports, the web credentials and the native API's encryption key are options (`--help`), the
last two also `DEVICE_USER` and `DEVICE_API_KEY`; aioesphomeapi comes with ESPHome, so the repo
venv runs it as is.

## The front panel

The device serves its screen at `/panel`: the 128x64 canvas, with the joystick and FN as
on-screen buttons (clickable, or arrows/Enter/Escape on the keyboard). It is the real UI — the same
pages, fonts and `graphical_display_menu` the hardware runs, rendering into a framebuffer
served over HTTP instead of pushed at a chip, with keys injected into the binary sensors the
joystick drives, so every `on_press` fires exactly as on the device.

```bash
A='--digest -u admin:admin'
curl -s $A http://127.0.0.1:8080/panel/info                # {"width":128,"height":64,"keys":[...]}
curl -s $A http://127.0.0.1:8080/panel/frame -o frame.bin  # 1024 bytes, 1bpp
curl -sX POST -d "" $A http://127.0.0.1:8080/panel/key/down   # ?action=down|up to hold and release
```

A frame is `((width + 7) / 8) * height` bytes: pixel `(x, y)` is bit `7 - (x & 7)` of byte
`y * 16 + (x >> 3)`. Endpoints and options are in the
[component README](../components/virtual_display/README.md).

QEMU cannot help here: the machine models no SH1106 and no joystick expander, so the real
drivers would have nothing to talk to.

## The CPU board's EEPROM

`--eeprom <file>` attaches the part `jethome_board_info` reads, backed by a host file, so
the identity the device reports is whatever the file says:

```bash
./scripts/qemu.sh run jxd-r6-e1eth-lcd --daemon --wait-http 240 --eeprom /tmp/eeprom.bin
```

The file is the part byte for byte: 8192 bytes, the 64 Kbit chip the config declares. `run`
creates an erased one where the file does not exist, which the firmware refuses like a blank
board — Info → Serial stays at `--`. An image that carries a board header is read as on
hardware: Info → Serial shows the serial, `/api/device/info` carries the `board` block, and
what the page shows follows what the header holds, down to one written for another chip.
Images come from a dump of a real part or from JetHome's board tooling; v3 and v4 are both
read.

## MQTT

`scripts/mqtt-sink.py` is a broker to point the emulated device at: one file, no
dependencies, and it prints every connection and message it gets. The device reaches the host
at `10.0.2.2`:

```bash
scripts/mqtt-sink.py serve                       # on the host, 127.0.0.1:1883
A='--digest -u admin:admin'
curl -s $A -H 'Content-Type: application/json' -d '{"enabled": true, "broker": "10.0.2.2"}' \
  http://127.0.0.1:8080/api/device/mqtt
# once the sink prints the device's `SUB … switch/relay_1/command` line:
scripts/mqtt-sink.py pub jxd-r6-e1eth-lcd-qemu/switch/relay_1/command ON   # Relay 1 on
scripts/mqtt-sink.py sub 'homeassistant/#'       # the retained discovery entries, if any
```

The first enable after a start connects at once, unless the effective topic prefix differs from
the one the device started with; a later change waits for a restart, which here is `stop` and
then `run --no-build`: **Reboot now** on the dashboard is a software reset, and the emulator
falls over on those (below). Settings → MQTT in the dashboard does the same as the `curl` above.

| Option | |
|---|---|
| `serve --port <p>` | listen on another port; set the same `port` on the device |
| `serve --login USER:PASSWORD` | let in only those credentials and refuse the rest as "not authorized", as mosquitto 2 does |
| `serve --refuse <code>` | refuse every connection with that CONNACK code: 4 is a bad username or password, 5 not authorized |
| `serve --stall` | stop reading from a client once it is connected, so what it sends backs up; the session ends when the client connects again or, on Linux, closes the connection |
| `serve --topic <filter>` | print only the messages matching the filter; repeatable |
| `pub --retain`, `--size <n>`, `--file <path>` | keep the message on the sink; send `n` bytes, or a file, as the payload |
| `sub --wait <s>`, `--count <n>` | how long to listen, or how many messages to wait for |

The sink keeps retained messages until it stops, so `sub` shows what Home Assistant would find
there. A device that connects again with its client ID replaces its older session, whose will
goes out first. The device has no MAC here (see below) and no MAC suffix in its name, so the topic prefix
is `jxd-r6-e1eth-lcd-qemu`, the client ID `jxd-r6-e1eth-lcd-qemu-000000000000`, and every
emulated device announces the same unique IDs to Home Assistant.

## What works and what is dead

| Works | Dead in QEMU |
|---|---|
| `web_server` and the REST API, over the real device's entity set | The PCF8563 RTC — `pcf8563.time` fails at setup, time comes from SNTP only |
| The display and its keys, via `/panel` | ADC (`vin_meas`, `poe_voltage` — never sampled) |
| Relays and inputs — state flips over REST and holds | 1-Wire: the bus reads as held low, the DS2484 scan finds nothing and no `Temp N` entity is created |
| `PCB Temp` — QEMU's own TMP105 at `0x48`, a constant 25 °C | Wi-Fi and BT; Modbus sees an emulated UART with nothing on it |
| `jethome_board_info`, reading the file `--eeprom` attaches | Without `--eeprom`: no chip answers at `0x54`, `i2c_eeprom` fails at setup and Info → Serial reads `--` |
| Ethernet on 10.0.2.15, native API on 6053, OTA, outbound HTTPS | |
| MQTT, to a broker on the host at `10.0.2.2` (above) | |
| NVS and `preferences`; flash state survives restarts | |

Two traps worth knowing:

- **The MAC is all zeros.** QEMU burns no eFuse MAC, so the base MAC reads
  `00:00:00:00:00:00`, the Ethernet MAC `00:00:00:00:00:03`, and anything keyed off the MAC
  sees the same value everywhere. Every read also logs
  `Failed to read a valid MAC address from eFuse`, which mDNS does constantly — that one line
  is the bulk of a run's log.
- **A software reset is where QEMU regularly falls over**, panicking right after the bootloader
  loads the app. The same image boots fine from a cold start — `stop`, then `run --no-build`.

## Flash state

The flash image (`devices/<family>/.esphome/build/<device>-qemu/qemu-flash.bin`) is a full
16 MB image padded with `0xFF`, and QEMU writes back into it, so NVS keys and LittleFS files
survive restarts. It is rebuilt from the firmware whenever that firmware is newer, so **any
rebuild starts from blank flash**; `--fresh` forces the same on demand, and `run --no-build`
keeps state across a code change. The padding matters — `truncate` would pad with zeros and
leave NVS and LittleFS reading garbage instead of blank flash.
