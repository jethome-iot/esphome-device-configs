# Power meter (JXD-PM380-E1ETH)

The JXD-PM380-E1ETH measures a three-phase line through its metering board, the JXD-D3-PM3-3
(an ATM90E32AS), on the same CPU board as the R6. Like the R6, it reaches Home Assistant over
Ethernet or WiFi, takes firmware uploads over the network (from the web dashboard, or from
ESPHome once Home Assistant has set the API key) and has the web dashboard, the display and the
status LED. It has no relays, inputs, 1-Wire, thermostats, automations,
schedules or Modbus: the metering board uses the connector pins those would need.

## Boards

CPU board JXD-CPU-E1ETH 1.4 with the metering board JXD-D3-PM3-3 rev 1.2, which selects the chip
on GPIO15.

The firmware is preliminary and is not published to the update server, so **Check for updates**
finds nothing. Install it from a GitHub release: `jxd-pm380-e1eth-<version>-factory.bin` over
USB, or `jxd-pm380-e1eth-<version>-ota.bin` as a firmware upload from the web dashboard.

## What it measures

Per phase L1, L2 and L3:

| Entity | Unit |
| --- | --- |
| Voltage | V |
| Current | A |
| Power, Reactive Power, Apparent Power | W, var, VA |
| Power Factor | — |
| Phase Angle | ° |
| Energy, Returned Energy | Wh |
| Status (diagnostic) | text: phase loss, over current, over voltage, sag |

The line also has Frequency (Hz) with its Frequency Status, and the chip's Meter Temperature.
Readings update every 2 s. The web dashboard groups them under Meter and Energy.

- **Energy counts from the last boot.** A reboot starts every counter at zero again. Home
  Assistant treats the drop as a meter reset, so its own totals keep counting. A counter kept
  across reboots comes with the FRAM store (#302).
- **Current transformers.** The gains are for the board's dividers and ZEMCTK05 1.5(6) A /
  0.5 mA transformers (3000:1), and measure up to about 112 A a phase. Other transformers read
  wrong by the ratio of their turns to 3000. There is no calibration on the device yet: not per board, not per transformer, not from
  the dashboard (#302).
- **Wiring.** Connect it as the installation guide says. Negative power on a phase, or a phase
  angle beyond ±100°, means that phase's current transformer faces the wrong way or sits on
  another phase's conductor.

## Display

LEFT from the main page opens the meter page: voltage, current and power of each phase, and the
frequency. The rest of the display, the menu and the buttons work as on the R6
([Display](DISPLAY.md)), without the R6's relay, input, temperature, thermostat, automation,
schedule and Modbus rows.

## Status LED

The CPU board's LED is green, with red codes over it: a fast blink while FN is held for a factory
reset, or a number of red blinks for each code that holds, in turn:

| Code | Meaning |
| --- | --- |
| 1 | no network, and no WiFi setup access point |
| 2 | no network, the WiFi setup access point is up |
| 3 | for a minute, a sensor has given no readings: PCB Temp or the metering chip |

The meter page shows `--` once the metering chip has not answered for 5 s.
