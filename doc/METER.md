# Power meter (JXD-PM380-E1ETH)

The JXD-PM380-E1ETH measures a three-phase line through its metering board, the JXD-D3-PM3-3
(an ATM90E32AS), on the same CPU board as the R6. Like the R6, it reaches Home Assistant over
Ethernet or WiFi, takes firmware uploads over the network (from the web dashboard, or from
ESPHome once Home Assistant has set the API key) and has the web dashboard, the display and the
status LED. It has no relays, inputs or 1-Wire, which come with the R6's relay board, and none
of the thermostats, automations and schedules that act on them. It has no Modbus either: the
metering board takes the connector pins of its UARTs.

## Boards

CPU board JXD-CPU-E1ETH 1.4 with the metering board JXD-D3-PM3-3 rev 1.2, which selects the chip
on GPIO15. On this CPU board GPIO15 does not reset the Ethernet PHY, so the firmware runs the PHY
without a reset pin; another CPU board revision needs a check of where its GPIO15 goes first.

The firmware is preliminary and is not published to the update server, so its update check
finds nothing to install and **Firmware update** reads as up to date. Install it from a GitHub
release: `jxd-pm380-e1eth-<version>-factory.bin` over USB, or
`jxd-pm380-e1eth-<version>-ota.bin` as a firmware upload from the web dashboard.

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
| Status (diagnostic) | text: `Okay`, or what holds of `Over Current`, `Over Voltage`, `Voltage Sag`, `Phase Loss`, joined by `; ` |

The line also has Frequency (Hz) with its Frequency Status (`Normal`, `HIGH` or `LOW`), and the
chip's Meter Temperature. Readings update every 2 s. The web dashboard groups them under Meter
and Energy, and Meter Temperature under System.

- **Energy counts from the last boot.** A reboot starts every counter at zero again. Home
  Assistant treats the drop as a meter reset, so its own totals keep counting. A counter kept
  across reboots comes with the FRAM store (#302).
- **Current transformers.** The gains are for the board's dividers and ZEMCTK05 1.5(6) A /
  0.5 mA transformers (3000:1). Current reads at most 65.535 A a phase: the chip reports it in mA
  in a 16-bit register. Other transformers read wrong by the ratio of their turns to 3000: they
  need another `meter_gain_ct`. Past about 4000:1 the current gain no longer fits its 16-bit
  register even at the chip's highest PGA, 4X, so the board cannot take them. There is
  no calibration on the device yet: not per board, not per transformer, not from the dashboard
  (#302).
- **Wiring.** On a line that only draws power, negative power on a phase, or a phase angle
  beyond ±90°, means that phase's current transformer faces the wrong way or sits on another
  phase's conductor. Where power flows back to the line, as from solar panels, both are normal
  and Returned Energy counts it.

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
