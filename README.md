# ESPHome Device Configurations made by JetHome

![ESPHome](https://img.shields.io/badge/ESPHome-2026.11.0-blue)

Open-source ESPHome firmware for the JetHome JXD DIN-rail controllers, to build, change and flash
yourself. For JetHome's proprietary firmware, with more features and support, see the
[JetHome website](https://jethome.com/).

The main point is what the controller does on its own: automations, thermostats and weekly
schedules are made in its web dashboard and run on the device itself, with no Home Assistant and
no recompile.

| Device | Config |
| --- | --- |
| **JXD-R6-E1ETH-LCD**, with a 128x64 OLED, a menu and front-panel buttons | `devices/JXD/jxd-r6-e1eth-lcd.yaml` |
| **JXD-R6-E1ETH**, the same controller without the display | `devices/JXD/jxd-r6-e1eth.yaml` |

## Hardware

- ESP32 with 16 MB flash and PSRAM
- 6 relays and 6 digital inputs
- Ethernet (LAN8720) and WiFi
- PCF8563 RTC with battery backup
- Onboard TMP102 and up to 16 Dallas DS18B20 on a 1-Wire bus
- Input voltage measurement
- 2 UARTs for add-on modules; Modbus RTU runs on the RS-485 connector JXM2
- SSD1306/SH1106 128x64 OLED on the LCD variant

## What it does

- **Automations**: rules that drive relays and thermostats from inputs, sensors, relays or the
  clock, kept and run on the device ([Automations](doc/AUTOMATIONS.md))
- **Thermostats**: hysteresis or PID control of a relay from any temperature sensor, run on the
  device; each is also a climate entity in Home Assistant ([Thermostats](doc/CLIMATE.md))
- **Schedules**: switch points through the week, each starting a mode: a list of relay and
  thermostat actions ([Schedules](doc/SCHEDULES.md))
- **Web dashboard** at `http://<device>/`: entities and their settings, automations, thermostats,
  schedules, the log, files and the device settings ([details](components/web_device_dashboard/README.md))
- **Home Assistant**: native ESPHome API; Home Assistant discovers the device and adds it
  ([Home Assistant](doc/HOME_ASSISTANT.md))
- **Relay and input settings**: inversion, start mode, an input bound to a relay, labels, and
  virtual inputs with on and off delays ([Entity settings](doc/ENTITY_SETTINGS.md))
- **Dallas sensors**: found at boot, numbered once and kept across reboots, with an offset and a
  label per slot ([1-Wire sensors](doc/ONEWIRE_WORKFLOW.md))
- **Modbus RTU server**: relays, inputs and temperatures for a PLC or SCADA ([Modbus](doc/MODBUS.md))
- **Time**: the RTC set from Home Assistant, NTP or by hand ([Time](doc/TIME.md))
- **Display**: status, clock and a settings menu on the LCD variant ([Display](doc/DISPLAY.md))
- **Firmware updates**: the firmware checks fw.jethome.com for a newer build and installs it on
  request, with a rollback to the previous one ([details](doc/RELEASE.md#updates-on-the-device))
- **Files and crash reports**: a 4 MB user partition, kept across updates and served over HTTP;
  after a crash the device saves a report there ([files](components/web_file_browser/README.md),
  [crash reports](components/crash_report/README.md)). **Erase storage on the next update**, off
  at every boot, has the next successful firmware update erase it

## Getting started

### Build and flash

You need Python 3.12, 3.13, 3.14 or 3.15 and, for the first flash, a USB cable or a serial
adapter. The setup script installs ESPHome 2026.11.0, the version these configs are pinned to. On
Windows run `scripts\setup.bat`, then `.venv\Scripts\activate`.

```bash
git clone https://github.com/jethome-iot/esphome-device-configs.git
cd esphome-device-configs
./scripts/setup.sh && source .venv/bin/activate
esphome run devices/JXD/jxd-r6-e1eth-lcd.yaml   # first flash, over USB
```

Later builds go over the network while **Allow uploads from ESPHome** is on
([Uploads from ESPHome](doc/HOME_ASSISTANT.md#uploads-from-esphome)). A change to the partition
table still needs USB: OTA keeps the table it finds.

```bash
esphome run devices/JXD/jxd-r6-e1eth-lcd.yaml --device <IP_ADDRESS>
```

The ESPHome Builder add-on imports these configs from `dist/`. A firmware built there is yours to
update: it gets no updates from JetHome.

### Moving from 2026.11 or earlier

Releases after 2026.11.0.0 lay out the flash the way JetHome's other firmware for these boards
does. A board flashed with 2026.11.0.0 or an earlier release keeps its old layout, because an
update over the network cannot change it. Offered the new release, such a board installs it,
fails to start it and goes back to its firmware by itself, and the update stays on offer.

Move it once over USB: erase the whole flash, then write the factory image of the release from
its GitHub release page.

```bash
python -m esptool --chip esp32 --port <PORT> erase-flash
python -m esptool --chip esp32 --port <PORT> write-flash 0x0 jxd-r6-e1eth-lcd-<version>-factory.bin
```

From the sources, `esphome run devices/JXD/<device>.yaml` over USB after the erase does the
same. The move clears the settings, the network, the Home Assistant key and the files, and the
web password goes back to `admin` / `admin`.

A firmware built in the ESPHome Builder from an older `dist/` is in the same position: after
importing the new one, install it once over USB, after the same erase.

### First steps

1. **Connect it.** Ethernet works out of the box. For WiFi, switch **Settings → Network** on the
   display or the dashboard to `WiFi` or `Auto`, then give the device your network through its
   access point ([WiFi Setup](doc/WIFI_SETUP.md)).
2. **Add it to Home Assistant within 15 minutes of power-on.** Home Assistant discovers it through
   the ESPHome integration. Missed the window: reboot the device and add it then
   ([Home Assistant](doc/HOME_ASSISTANT.md)).
3. **Change the web password.** The dashboard at `http://<device>/` takes `admin` / `admin` out of
   the factory; set your own under **Settings → Security**.

### Factory reset

**Settings → Factory reset** on the display, **Settings → System** on the dashboard, or the FN
button on the CPU board held for 10 seconds on a running device clears the settings, the WiFi
network, the Home Assistant key and the user partition, and puts the web password back to the
factory one. FN needs neither the display nor the password, so it is the way back from a forgotten
one. After FN the LED blinks fast for 5 seconds before the reset; letting go does not stop it,
cutting the power does.

## Display

<img src="doc/images/jxd-r6-main-page-ui.svg" width="400" alt="Main Page">

The LCD variant boots into the main page: name, address, uptime, input voltage, and the network and
Home Assistant icons. LEFT shows the relays, inputs and temperatures, RIGHT the clock, CENTER opens
the menu, and HOME comes back from anywhere. Every page, the menu and the buttons:
[Display](doc/DISPLAY.md).

## Documentation

Using the device:

- [WiFi Setup](doc/WIFI_SETUP.md): the network mode and the captive portal
- [Home Assistant](doc/HOME_ASSISTANT.md): adding the device, moving it, uploads from ESPHome
- [Display](doc/DISPLAY.md): pages, menu and buttons
- [Time](doc/TIME.md): timezone, NTP and setting the clock
- [Modbus](doc/MODBUS.md): connecting a PLC or SCADA
- [Entity Settings](doc/ENTITY_SETTINGS.md): what a relay and an input remember, and virtual inputs
- [OneWire Temperature Sensors](doc/ONEWIRE_WORKFLOW.md): how DS18B20 sensors get their slots
- [Runtime Automations](doc/AUTOMATIONS.md), [Thermostats](doc/CLIMATE.md), [Schedules](doc/SCHEDULES.md)

Working on the firmware:

- [Development](doc/DEVELOPMENT.md): setup, commands, checks and the rules
- [Architecture](doc/ARCHITECTURE.md): how the packages fit together, and what every directory holds
- [Testing](doc/TESTING.md), [QEMU](doc/QEMU.md), [Release Workflow](doc/RELEASE.md),
  [dist/ and new devices](doc/DIST.md)

## Repository Layout

```
devices/JXD/      device configs and their packages
components/       external components
scripts/          generators and tools
tests/            Google Test suites, one per component
doc/              guides
dist/             generated configs the ESPHome Builder imports
assets/           fonts and generated icons
firmwares.yaml    the firmwares CI builds and releases
```

What each directory, package and component holds: [Architecture](doc/ARCHITECTURE.md#layout). The
BDF display fonts in `assets/fonts/` come from [IT-Studio-Rech/bdf-fonts](https://github.com/IT-Studio-Rech/bdf-fonts).

## Contributing

Contributions are welcome. Every change starts as an issue: open one, then a pull request that
says `Closes #N` or `Part of #N`. Most pull requests target `dev`, where development happens;
`master` is the source of truth a release is built from, and only the release machinery and the
rules go straight there. Issues, pull requests, commit messages and documentation are in
English. The rules, with the templates in `.github/`, are in [Development](doc/DEVELOPMENT.md) —
start there for the setup and checks too, then [Architecture](doc/ARCHITECTURE.md) for how the
packages fit together and [dist/ and new devices](doc/DIST.md) to add a device.

## License

This project is open-source.

## Related Links

- [ESPHome Official Documentation](https://esphome.io/)
- [JetHome Official Website](https://jethome.com/) - Proprietary firmware version with additional features
- [JetHome AliExpress Store](https://aliexpress.ru/store/1105052969)

## Support

For issues related to:

- **Open-source firmware**: [open an issue](https://github.com/jethome-iot/esphome-device-configs/issues/new/choose) here — a bug report or a feature request
- **Hardware or proprietary firmware**: Contact [JetHome support](mailto:sales@jethome.com)
