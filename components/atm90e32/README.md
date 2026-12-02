# atm90e32

A copy of upstream's `atm90e32` energy meter component (ATM90E32AS over SPI). The meter needs
quantities, calibration registers and run-time writes that upstream does not have (#382, #383).
`ATM90E32Component` is `final` upstream, so a subclass cannot add them. Listing `atm90e32` in
`external_components` shadows the copy that ships with ESPHome. The configuration is upstream's,
and every change to it is listed below.

```yaml
external_components:
  - source:
      type: git
      url: https://github.com/jethome-iot/esphome-device-configs
      ref: master
      path: components
    components: [atm90e32]
```

## Source

ESPHome 2026.11.0, the version this repository pins (`requirements.txt`):
<https://github.com/esphome/esphome/tree/2026.11.0/esphome/components/atm90e32>, tag commit
`1feda1bcaa861a5f2e933f2c65d599e44f4b132b`. The files as copied, byte for byte:

| File | SHA-256 |
| --- | --- |
| `__init__.py` | `9bffc77bcb57d2b376ed3be5f6a7b827492071d89bc9fc94dde2f88accde7175` |
| `atm90e32.cpp` | `51f8a243247f7c1ffccfd3c491025631b9ef9b67dc12ff500f7110ea7f96b018` |
| `atm90e32.h` | `a0b2fc82ef427ac9047e5fd4118e2e11535842488854f35795adf3a33f65591e` |
| `atm90e32_reg.h` | `b83eae74fb8648253e69db27a554c67c9d29303c0dca5376e6853d7be44f415f` |
| `button.py` | `25d1c694df3ad517174f7f08dc1358dcc1dd416ab8141c8356865e2e426d55fc` |
| `number/__init__.py` | `734ae8c0a2b854a49e59bb2e25fad5ed87fd0fcfdc03b8109160279b0358d9d9` |
| `number/atm90e32_number.h` | `e5b0bd749437d673857486fd14488f22a9d1e443a223568c6e2f92a11afbcaad` |
| `sensor.py` | `f9c8c520e8973a410e78ad8ff304de052e3ac0f012cd66c00c10fc2f8ea28ecd` |
| `text_sensor.py` | `709cd6bc064644bff057140ee39c0071a064f4c2a2e8f27b1f2769e58b946d71` |

Every hunk that differs from these is marked `JetHome:`. `scripts/vendored-diff.py atm90e32`
prints the whole patch against the installed ESPHome, and its `--check` fails on an unmarked
hunk.

## Changes

- `ATM90E32_REGISTER_IRMSN` is DCH, as the datasheet's register list has it (Atmel-46003,
  p. 38). Upstream's D8H is not a register. Upstream never reads it.
- `current_phases: 2` clears EnPB in MMode0, so phase B, which has no current transformer, stays
  out of the all-phase sums. Upstream ORs in a zero, which leaves the bit set.
- The peak current scales by the current gain in the chip (IPeakX, p. 71). Upstream scales it by
  the YAML's `gain_ct`, which a gain calibration leaves behind.
- Registers 14H-2FH carry the datasheet's names: the DC offsets, the temperature and frequency
  compensation, and the current-segment compensation of section 3.9, which upstream does not
  define. Upstream's `PMOFFSETA`...`PMIRMSLSB` there name another chip's registers, and its
  `PMCONFIG` is 10BH, which is not a register; nothing used them.
- Per-phase sensors upstream leaves out, each optional under `phase_a/b/c` and read only when
  configured:

  | Key | Register | Unit |
  | --- | --- | --- |
  | `voltage_phase_angle` | UangleX FDH-FFH | ° (within ±180; phase A is 0) |
  | `peak_voltage` | UPeakX F1H-F3H, × Ugain / (100 × 2¹³) | V |
  | `fundamental_power` | PmeanXF D1H-D3H with E1H-E3H | W |
  | `forward_reactive_energy`, `reverse_reactive_energy` | RPenergyX 89H-8BH, RNenergyX 8DH-8FH | varh |
  | `apparent_energy` | SenergyX 91H-93H | VAh |
  | `forward_fundamental_energy`, `reverse_fundamental_energy` | APenergyXF A1H-A3H, ANenergyXF A5H-A7H | Wh |
  | `forward_harmonic_energy`, `reverse_harmonic_energy` | APenergyXH A9H-ABH, ANenergyXH ADH-AFH | Wh |

  Energies count from boot, as upstream's active energy does. Their 16-bit registers hold only
  204.8 Wh, so a timer drains every configured one into its total each second, whatever the update
  interval. Upstream's own per-phase active energies are still read only at the update. The code is in
  `atm90e32_jethome.cpp` and `extra_sensors.py`.
- Whole-meter sensors, each optional at the platform's top level and read only when configured:

  | Key | Register | Unit |
  | --- | --- | --- |
  | `neutral_current` | IrmsN DCH, calculated from the phases | A |
  | `total_active_power`, `total_reactive_power`, `total_apparent_power` | PmeanT B0H, QmeanT B4H, SmeanT B8H, with their low words | W, var, VA |
  | `total_power_factor` | PFmeanT BCH | — |
  | `total_fundamental_power`, `total_harmonic_power` | PmeanTF D0H, PmeanTH D4H, with their low words | W |
  | `total_forward_active_energy`, `total_reverse_active_energy` | APenergyT 80H, ANenergyT 84H | Wh |
  | `total_forward_reactive_energy`, `total_reverse_reactive_energy` | RPenergyT 88H, RNenergyT 8CH | varh |
  | `total_apparent_energy` | SAenergyT 90H | VAh |
  | `total_forward_fundamental_energy`, `total_reverse_fundamental_energy` | APenergyTF A0H, ANenergyTF A4H | Wh |
  | `total_forward_harmonic_energy`, `total_reverse_harmonic_energy` | APenergyTH A8H, ANenergyTH ACH | Wh |

  The sums are the chip's: MMode0 decides which phases count into them. The datasheet gives
  them the per-phase scale; that is still to be confirmed on a meter.
- A `binary_sensor` platform for the chip's status flags (EMMState0/1, pp. 60-61, and
  CRCErrStatus, p. 66), each optional:
  - per phase, under `phase_a/b/c`: `over_current`, `over_voltage`, `voltage_sag`, `phase_loss`,
    `active_energy_reverse`, `reactive_energy_reverse`;
  - for the meter: `voltage_sequence_error`, `current_sequence_error`, `neutral_over_current`,
    `active_no_load`, `reactive_no_load`, `apparent_no_load`, `cf1_reverse`...`cf4_reverse`,
    `frequency_high`, `frequency_low`, `total_active_energy_reverse`,
    `total_reactive_energy_reverse`, `configuration_crc_error`, `internal_crc_error` and
    `warning` (the WarnOut output: its pin when given, otherwise the two CRC error bits).

  The flags are read at each update, only from the registers they need.

  ```yaml
  binary_sensor:
    - platform: atm90e32
      atm90e32_id: meter
      phase_a:
        phase_loss:
          name: Phase Loss L1
      neutral_over_current:
        name: Neutral Over Current
  ```
- `irq0_pin` and `warnout_pin`, optional, on the sensor platform. With `irq0_pin` the chip raises
  IRQ0 for every configured flag that changes (EMMIntEn0/1), and IRQ1 is merged into it
  (IRQ0MergeCfg). The component then clears the latched events and reads the flags at once, at most
  every 100 ms. WarnOut is a level, so it is never merged into IRQ0: with `warnout_pin` the flags
  are read when it changes, without it the CRC bits are read at each update. A board that inverts
  the lines, as an optocoupler does, marks the pins `inverted`.
- `thresholds:` takes `voltage_phase_loss_v` (PhaseLossTh, scaled as the sag threshold is, rewritten
  with the gains after a calibration, and refused at build time past what the register holds at the
  lowest `gain_voltage`) and `neutral_current_warning` (InWarnTh, in A, up to 65.535). Left out,
  the chip keeps its own.
- Calibration and input registers upstream leaves at their power-on values (#383), each written at
  setup only when configured:
  - per phase, under `phase_a/b/c`:
    - `gain_pga` (`1X`, `2X`, `4X`): the PGA of the ADC input the phase reads (MMode1, p. 57). The
      inputs no phase sets keep the platform's `gain_pga`. Two phases on one input must agree, and
      the phase's `current_input` must be one of I0-I2.
    - `phase_compensation`: degrees, written to PhiX (p. 58) in cycles of 2.048 MHz. Positive
      delays the current, negative the voltage. At most 255 cycles: 2.241° at 50 Hz, 2.689° at
      60 Hz.
    - `gain_energy` (PQGainX), `offset_fundamental_power` (PoffsetXF), `gain_fundamental_power`
      (PGainXF): signed register words.
    - `current_input`, `voltage_input` (`I0`-`I2`, `U0`-`U2`, `ZERO`): ChannelMapI/U
      (pp. 42-43). Left out, the power-on map: phase A reads I0 and U0, and so on.
    - `segment_compensation: {phase: [s0, s1, s2], gain: [s0, s1, s2]}` (PhiXIrms01/2,
      GainXIrms01/2) and `voltage_temperature_compensation` (UGainTX): the register bytes of
      section 3.9.
  - `compensation_reference` at the top level: `nominal_frequency` (F0, the line frequency when
    left out), `nominal_temperature` (T0, 25 °C), `log_irms0`, `log_irms1` and `frequency_phase`
    (PhiFreqComp), the section 3.9 references.

  The datasheet gives the section 3.9 formulas but not whether the chip reads those bytes as
  signed, so they go in as written, 0-255, until a meter shows it.
- Run-time writes, for one phase at a time, with nothing stored across a reboot (a caller that
  wants them kept stores them and writes them again after boot):
  - `ATM90E32Component::apply_phase_calibration(phase, update)` takes any of the voltage and
    current gains, the PGA code (0-2), the phase compensation in degrees, the energy gain and
    the fundamental power offset and gain. It writes them at once under one unlock, rewrites
    the thresholds the gains scale, locks the configuration again (which relatches the CRC,
    p. 39) and reads everything back. It returns false when a register does not hold what was
    written. It refuses, writing nothing, an out-of-range phase, PGA code or phase
    compensation (past 255 cycles at the line frequency), a PGA for a phase whose current input
    is not I0-I2, and gains while `enable_gain_calibration` is on: upstream's gain calibration
    stores every phase's gain from the same cache, so its next run would save them.
  - The `atm90e32.set_calibration` action calls it:

    ```yaml
    - atm90e32.set_calibration:
        id: meter
        phase: B
        gain_ct: !lambda "return id(ct_gain_b).state;"
        phase_compensation: 0.12
    ```

    Every field but `id` and `phase` is optional and templatable. At least one is given.
- `current_transformer:` under a phase describes the phase's transformer (#383), and the gain the
  chip runs is derived from it:

  ```yaml
  phase_a:
    gain_ct: 48995            # the current gain for reference_turns at reference_pga
    current_transformer:
      turns: 3000             # nominal, or the exact count a calibration measured
      phase_shift: 0          # degrees, from the transformer's calibration
      pga: auto               # auto, 1X, 2X or 4X
      reference_turns: 3000   # left out: turns
      reference_pga: 4X       # left out: the platform's gain_pga
      burden: 4.8 ohm         # the board's burden resistor (auto only)
      pga_design_current: 100 A  # auto only
  ```

  - The current gain is `gain_ct × turns / reference_turns × reference_PGA / PGA`. It must fit
    16 bits.
  - `phase_shift` adds to the phase's `phase_compensation` in PhiX.
  - `pga: auto` takes the highest PGA at which `pga_design_current` still fits the ADC's 720 mV rms
    (application note 46103, 4.2.4: PGA × burden × current / turns) and the gain fits 16 bits.
  - `pga_design_current` is the current the PGA is sized for, not a limit on what the meter
    measures: a current above it reads until the ADC itself clips.
  - A config the gain cannot follow is refused at build time. So is a transformer together with the
    phase's own `gain_pga`, a current input it shares with another phase, or
    `enable_gain_calibration`.
  - Polarity is not a setting: a transformer that faces the wrong way is turned round on the
    conductor.
  - `ATM90E32Component::apply_current_transformer(phase, turns, phase_shift, pga)` and the
    `atm90e32.set_current_transformer` action (`turns`, `phase_shift`, `pga`, each optional and
    templatable) change it at run time. The gain is derived again from `gain_ct`, not from the
    gain of the moment. Nothing is stored. `can_apply_current_transformer()`, with the same
    arguments, writes nothing and says whether the change passes every check made before the
    first write: a setting the chip cannot run is refused there, a write it does not read back
    only after.
  - On a phase with a transformer, `apply_phase_calibration()` and `atm90e32.set_calibration`
    refuse a current gain or PGA, which the transformer sets. Their `phase_compensation` is the
    board's phase, and the transformer's shift is added to it.
- `ATM90E32Component::apply_board_calibration(calibration, written)` writes the measuring board's
  factory calibration at run time, as [`meter_calibration`](../meter_calibration/README.md) reads
  it: per phase, any of the voltage and current gains, the voltage, current, active and reactive
  power offsets, the energy gain and the phase in 2.048 MHz cycles, with the PGA the current gain
  holds for, and for all phases the turns of a transformer the current gains read directly. On a
  phase with a transformer the current gain becomes its reference, and the gain and PGA its turns
  call for are derived from it, then and at every later change; on one without, the gain and PGA
  go in as given. The cycles become the board's phase, under the transformer's shift. A field left
  out keeps the YAML's value. Everything goes under one unlock and is read back; false with its
  `written` argument set means the chip holds part or all of it but a register misreads. It
  refuses, writing nothing, a chip that failed setup, gains or offsets that
  `enable_gain_calibration` or `enable_offset_calibration` own, a phase on another input than the
  power-on one, and anything the chip cannot run: a transformer no PGA fits, a phase past 255
  cycles, gains that leave `current_peak` or a voltage threshold no room in its register.
