# meter_settings

The current transformers of an [`atm90e32`](../atm90e32/README.md) meter as the user sets them:
each phase's turns, phase shift and PGA, set from Home Assistant or the dashboard, written to the
chip at once and kept across reboots. The YAML's `current_transformer:` blocks are the values a
phase starts from and goes back to. On a meter with [`meter_calibration`](../meter_calibration/README.md),
the transformers' gains derive from the board's factory calibration, which is written first.

```yaml
external_components:
  - source:
      type: git
      url: https://github.com/jethome-iot/esphome-device-configs
      ref: master
      path: components
    components: [atm90e32, filesystem_storage_abstract, littlefs_storage, config_base, config_json, meter_settings]

config_json:
  id: config_json_keeper
  storage: user_storage

meter_settings:
  id: ct_settings
  meter_id: atm90e32_meter
  phase_a:
    turns:
      name: "CT Turns L1"
    phase_shift:
      name: "CT Phase Shift L1"
    pga:
      name: "CT PGA L1"
```

## Options

| Option           | Meaning |
| ---------------- | ------- |
| `meter_id`       | The `atm90e32` sensor platform; at least one of its phases has a `current_transformer:` |
| `config_json_id` | The [`config_json`](../config_json/README.md) keeper whose folder holds the file; may be left out with a single `config_json:` |
| `phase_a`, `phase_b`, `phase_c` | The phase's entities, each optional: `turns` and `phase_shift`, numbers, and `pga`, a select |

The id cannot be `meter_settings`, the component's own name. Every phase of the meter with a
`current_transformer:` can be set, from the dashboard at least, whether or not it is listed here.
A phase listed here without a `current_transformer:` is refused at build time. The entities are
`config` entities, shown as boxes rather than sliders unless their `mode:` says otherwise:

- `turns`: 0.01 to 100000, in hundredths: a calibration measures fractions of a turn.
- `phase_shift`: degrees, within what the chip can shift at the line frequency (±2.241° at 50 Hz,
  ±2.689° at 60 Hz), in thousandths. The phase's own `phase_compensation` adds to it, or the
  board's phase from its factory calibration, and the range moves by it: the one in force at
  boot.
- `pga`: `auto`, `1x`, `2x` or `4x`. `auto` takes the highest PGA the transformer's
  `pga_design_current` fits, and is refused on a phase whose `current_transformer` lacks
  `burden` or `pga_design_current`.

## Changes

A change is checked against what the chip can run first: a gain past 16 bits, a phase shift past
what the chip can delay or a gain that leaves no room for the over-current threshold is refused,
and the phase keeps what it had. Then the chip is written, and only once it took the setting are
the record and the file. A chip that does not read the write back is written the setting it had
again, and the record and the file do not change; if that write does not read back either, the log
says so and the chip may hold part of each. A file that cannot be written leaves the chip on the
change and the record holding it: the change runs until the next reboot, unless a later save of any
phase succeeds and writes it, and the dashboard answers `500` saying so. An entity whose value is
refused shows the one in force again, and the dashboard says why. Without the partition a change
from an entity or a lambda still applies, and the log says it lasts until the next reboot; the
dashboard refuses changes and resets with `503`.

A change on a phase whose record the chip does not run goes over the values that run, which the
dashboard and the entities show, and the whole setting becomes the record.

A reset writes the YAML values to the chip the same way, and drops the record once the chip took
them. If the chip does not take them, the phase keeps its setting and its record, and the reset can
be tried again. The dashboard shows what the chip runs. The entities follow the changes and resets
made here, not a write by the meter's own `atm90e32.set_current_transformer` action, and neither
does the record. While the meter has failed its setup, both show the YAML values, and a stored
record as not applied.

Polarity is not a setting: a transformer that faces the wrong way is turned round on the conductor.

## Storage

`<config_dir>/meter.json` in the keeper's folder, one record per phase with only the fields the
user set; a field left out takes the YAML value:

```json
{"version": 1, "records": [{"phase": "A", "turns": 2998.5, "phase_shift": 0.12, "pga": "auto"}]}
```

`turns` is above 0 and at most 100000, `phase_shift` a number of degrees, `pga` one of `auto`, `1x`,
`2x` and `4x`. A record that breaks a rule is skipped and the rest load; of two records for one
phase the later runs. A file that held such a record, a second record for a phase, a key this
firmware does not know or a `version` other than the number 1 is not written over: its records run,
and changes and resets are refused until it is fixed and the device rebooted, since a write would
drop the rest. A file without a `version` is version 1. A record the chip refuses at boot, and every
record while the meter failed its own setup, are kept but not applied: the phase runs its YAML
values, the dashboard shows the record stored and not applied, and every later write of the file
keeps it, so a chip that refused once can take it at the next boot. A change or a reset on the phase
settles it. A record for a phase without a transformer is kept in the file the same way and not run;
the dashboard does not list such a phase, and changes and resets refuse it.

Without the file every phase runs its YAML values. A file that is there but does not load leaves
every phase at its YAML values too, and is not written over: changes and resets are refused until
it is fixed and the device rebooted.

The file is read at boot. It is the component's own: the keeper only lends its folder, so the entity
settings neither list it nor clear it. It lives on the user partition: an OTA update keeps it, a
factory reset wipes it, and a backup of the partition carries it.

## From lambdas

Phases are 0-2 (A-C). Everything runs on the loop task.

- `has_phase(phase)`: the meter has a current transformer there
- `setting(phase)`, `defaults(phase)`: `turns`, `phase_shift` and `pga`, the record over the YAML
  values and the YAML values alone; `pga` is a code 0-2 (1x-4x) or `PGA_AUTO`
- `active(phase)`: what the meter runs on the phase: the setting, the YAML values for a record the
  chip did not take and while the meter failed its setup, or what a direct
  `atm90e32.set_current_transformer` write left on the meter
- `stored(phase)`: the phase has a record, from the file or from a change since boot;
  `applied(phase)`: the chip runs it, or there is none
- `max_phase_shift()`: the most the chip can shift a phase at the line frequency, in degrees
- `can_save()`: the keeper's folder can be written; `file_loaded()`: the file loaded whole at boot,
  or there was none
- `change(phase, update, &error)`: write the fields set in a `PhaseRecord` and keep them
- `reset(phase, &error)`: drop the phase's record and run its YAML values

Both answer a `Result`: `REFUSED` for a phase without a transformer, a field out of range or a
setting the chip cannot run; `UNAVAILABLE` for a file that did not load whole at boot; `FAILED` for
a meter that failed its setup, a write the chip did not read back or a file that was not written.
Nothing changes unless it is `OK`, except a `FAILED` for a file that was not written: the chip runs
the change and the record holds it until the next reboot, and the next change or reset that
succeeds writes the file, the same one included; and a `FAILED` for a write the chip did not read
back, whose restore did not read back either: the chip may then hold part of each.

[`web_device_dashboard`](../web_device_dashboard/README.md) reads, changes and resets them over
HTTP under `/api/device/meter`.

## Tests

`tests/components/meter_settings/` boots the meter over the harness's fake ATM90E32AS, the keeper
over a directory that stands in for the partition, and the settings with their entities, in the
firmware's priority order: the file applied to the chip, the records it skips, changes from the API
and the entities, refused ones, a write the chip does not read back, the reset, a file that did not
load, storage that is not there and the keeper's own settings; and `web_device_dashboard`'s meter routes over them, every body they take and refuse.
The real LittleFS is out of reach on the host.
