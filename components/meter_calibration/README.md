# meter_calibration

The factory calibration of a meter's measuring board. The calibration station measures each
board and writes the coefficients as `meter.cal`, a JSON file in the JEEFS filesystem of the
board's own EEPROM. The format is jethome-iot/jeefs `docs/format/meter-calibration-v1.md`. The
device reads the file once at boot and writes it to its `atm90e32`. Nothing here writes the
EEPROM.

```yaml
i2c_eeprom:
  - id: eeprom_meter
    size: 64KB           # 64 Kbit, as i2c_eeprom names parts: 8192 bytes
    address: 0x56

jethome_board_info:
  - id: meter_board
    eeprom_id: eeprom_meter
    required: false        # a board that was never calibrated may be blank

meter_calibration:
  meter_id: meter
  board_info_id: meter_board
  board_model: JXD-D3-PM3-3
```

## Options

| Option          | Default | Meaning |
| --------------- | ------- | ------- |
| `meter_id`      |         | The `atm90e32` sensor platform to calibrate |
| `board_info_id` |         | The `jethome_board_info` over the measuring board's EEPROM, with `required: false` |
| `board_model`   |         | A record for another board model is foreign. Left out, any model is taken |

A meter with `enable_gain_calibration` or `enable_offset_calibration` is refused at build time:
those store the same registers and write them at every boot. So is a phase that reads another
input (`current_input`, `voltage_input`) than the power-on one the station calibrates on.

## What it does

The read follows the format's procedure and ends in one of these:

| Outcome       | Meaning | Log |
| ------------- | ------- | --- |
| `ok`          | The record is this board's | info |
| `no record`   | A blank EEPROM, no JEEFS filesystem, no `meter.cal`, or a file of all `00` or all `FF` | info |
| `corrupt`     | A CRC that fails, not JSON, a duplicate or unknown key, a key missing, a value of the wrong type or out of range, a group with one of its two keys, or more than 2048 bytes | error |
| `unsupported` | A board header, filesystem, format version or chip this firmware does not read | warning |
| `foreign`     | The board header is not v4, its board serial is not the record's, or the record names another `board_model` | warning |
| `unreadable`  | The EEPROM does not answer, or the heap has no room to read the file or to parse it | warning |

Anything but `ok` leaves the meter on the calibration its YAML sets, and says why once, at boot.

An `ok` record goes to the meter at once and is read back. Each group the
station calibrated is written; a group it left out keeps the YAML's values:

- gains: `ugain` to UgainX. `igain` holds for `i_scale_ratio` turns at the record's `pga_gain`.
  On a phase with a `current_transformer`, they become its reference (`gain_ct`,
  `reference_turns`, `reference_pga`), and the gain and PGA its turns call for are derived from
  them, at boot and at every later change. On a phase without one, `igain` and the PGA are
  written as they are.
- rms offsets: `uoffset`, `ioffset` to UoffsetX, IoffsetX.
- power offsets: `poffset`, `qoffset` to PoffsetX, QoffsetX.
- energy gain: `pqgain` to PQGainX.
- phase: `phi_cycles` is the board's phase in 2.048 MHz cycles, which a transformer's
  `phase_shift` adds to. A delay in cycles is a time, so it holds at the meter's line frequency
  whatever frequency the station used.

The offsets hold at the record's gain and PGA. The format gives no rule to move them to another
one, so they are written as they are. `plconst` other than 140625000, the PL constant every energy
scale of the meter assumes, is logged and not written. The acceptance results (`err_*_pct`), the
reference point and the rest of the station's details change nothing: `get_record()` holds them,
and `dump_config` shows the board, the station, the time, the line frequency and the groups.

A record the meter refuses, such as a gain no PGA can give for a transformer's turns, writes
nothing, and the YAML's calibration runs. A record written whose registers do not read back is
an error: the chip then holds part of it.

`meter_settings`, when the device has it, writes the user's transformers after this, so their
gains derive from the factory calibration.

## From lambdas

- `get_outcome()`: `Outcome::OK`, `NO_RECORD`, `CORRUPT`, `UNSUPPORTED`, `FOREIGN` or `UNREADABLE`
- `is_applied()`: the meter runs the record
- `is_written()`: the record went to the chip, read back or not
- `get_record()`: the record as read, when the outcome is `OK`
