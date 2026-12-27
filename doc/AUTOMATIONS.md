# Runtime Automations

Rules that run on the device without recompiling. They live as JSON files on the LittleFS
partition, are loaded at boot and can be created, changed and removed while the device runs:
over HTTP under `/automation-editor/api` ([the routes](../components/web_automation_editor/README.md)),
from a lambda, or by writing into the folder by hand. The file format and the C++ API are in
[components/automations/README.md](../components/automations/README.md).

## What a rule can do

- **Triggers** (any of them fires the rule): input press / release / click / state change,
  switch turn on / off / state change, a sensor above / below / in range (fires on the
  crossing, once), cron (six fields, seconds first), startup, and condition change.
- **Condition change** makes the rule a state rather than an event: "relay 1 is on while
  (input 1 and input 2) or not input 3" is one rule. It fires whenever the condition's result
  changes, running the actions on true and the `else` actions on false, and once with the
  current result when the rule starts watching: at boot, when it is added, changed or enabled,
  and when it is built again because an input or a thermostat it names came back. An input
  with no state yet reads as off, and a sensor with no reading as outside every range. A rule
  with this trigger needs a condition, and wants mode `restart`: in `single`, a change that comes
  while the rule still runs, in a delay or with a thermostat action waiting for the next loop
  pass, is ignored.
- **Condition** (optional): input is on/off, switch is on/off, a sensor above / below / in
  range (`above` and `below` are strict, a range includes both ends), and `and` / `or` / `xor`
  groups of those, nested up to 4 groups deep. When false, the `else` actions run. A switch
  condition reads any switch a rule may name, the one the rule drives included: with "only while
  relay 1 is off", the rule turns relay 2 on only while relay 1 is off. Without a condition change
  trigger it is read once, when the rule starts, and Run now skips it; with one the rule follows it.
  Either way Home Assistant, the panel, Modbus and other rules can still turn relay 2 on.
- **Actions**: switch turn on / off / toggle / follow (copies the state the trigger
  carried, optionally inverted), delay. A switch action on a relay a running thermostat drives
  does nothing; the log names the rule and the thermostat, and the rest of the rule runs
  ([Thermostats](CLIMATE.md#a-running-thermostats-relays)). When the thermostat lets the relay
  go, a rule with a condition trigger sets it where its branch for the current result leaves
  it (its steps on that relay played through: a toggle turns over the step before it, and one
  with no step before it sets nothing), so the relay goes where the condition says; nothing
  else in the rule plays again. While the run started last is under way, the relay goes where
  that run has got to, and the run sets it further when it reaches its next step on it, after its
  delays.
- **Thermostat actions**: turn off, turn on (back in the mode it was in before it went off),
  pick a preset, set the target, and follow: one preset or on/off while the trigger's state is
  on, another while it is off. A preset that keeps the mode does not turn an off thermostat on:
  for on and off plus a preset, use two actions. They act on the thermostat whether it runs or
  not, on the next loop pass. A new target or mode ends a calibration the thermostat runs, as
  one from Home Assistant does ([Thermostats](CLIMATE.md#calibrating-a-pid-thermostat)).
- **Mode**: `single` ignores a trigger while the rule is running, `restart` starts over,
  `parallel` runs up to 8 copies. A trigger `single` ignores still hands its state to a follow
  that has not played yet, so the target ends where the trigger is.
- **Run now**: plays a rule's actions at once, skipping its triggers and its condition, even
  while the rule is disabled; the mode applies as for a trigger, so `single` refuses while a
  run is under way. A follow has no trigger state to copy unless a trigger arrives while the
  run plays. A rule with a condition trigger plays the branch its condition gives now instead,
  as the trigger would. A rule that is not built cannot run.

Rules that keep setting each other off, such as one toggling the switch that triggers it, are
cut 8 nested events deep: the next event is dropped, with a warning naming the rule, and the
switches stay where the loop left them until something sets it off again, which is cut the same
way.

A sensor is any numeric one that is not internal, not only a temperature, and its thresholds
are in its own unit. A switch is any that is not internal and not one of the device's own
settings, such as **Allow uploads from ESPHome**: a rule naming one of those is not built.

Cron follows the device's clock, wherever its time comes from. A jump forward of up to 15
minutes fires every cron time it skipped at once, and a longer one skips them; a jump back of
more than 15 minutes fires the times in between again as the clock passes them, and a shorter
one fires nothing until the clock is back where it was.

A DST switch is not a jump. A cron time whose hour field is `*` (every hour, every few minutes)
keeps to the time that passes. One at given hours (daily, weekly, monthly) runs once for the
hour the clocks skip, right after they go forward, and does not run again in the hour they
repeat when they go back, a restart inside that hour included; a device that was off when the
clocks went back runs that hour's times again. A new time zone more than 15 minutes and up to an
hour away counts as a DST switch, one further away as a jump.

A timetable, what relays and thermostats do by the time of day and the day of the week, is a
[schedule](SCHEDULES.md) rather than a rule.

MQTT subscriptions ([MQTT.md](MQTT.md#subscriptions)) work like the device's own entities: a
Number subscription is a sensor, with thresholds in its own unit, and an On/Off subscription an
input. The first value an On/Off subscription gets after a start, or after a message that left
it unknown (one it could not read, an empty one, a JSON null), is its state, not a press or a
release. Until then a condition on it reads it as Off.

## Storage

Rules are `/littlefs/automations/<name>.json` on the LittleFS partition from
`features/storage.yaml`, one file per rule, named after the rule. Two rules cannot share a
name, whatever the spacing and the case of Latin, Greek and Cyrillic letters: `Свет на кухне`
and `СВЕТ НА КУХНЕ` are one. A name is at most 48 characters, as a thermostat's or a schedule's;
a rule saved by an older firmware with a longer one has it cut to 48 characters when the device
starts, with a line in the log, and then saves and switches on and off as any other; when a cut name
is another rule's, one of the two takes a number. A rule added or edited is
written to its file before it changes on the device, as a thermostat or a schedule is: a save the
partition refuses, full or failing, or one whose file the memory cannot hold, is refused with `The
automation's file could not be written` and changes nothing. Switching a rule on or off on the
display is put back when its file cannot be written. A delete, or a rename, whose old file can be
neither removed nor blanked says the rule comes back at the next boot.
OTA updates keep the files; a factory reset —
**Settings → Factory reset → Confirm** on
the display, the FN button held for 10 seconds, or `POST /api/device/system/factory-reset` —
formats the partition, so the rules go with it.

Entities are named by object id, so renaming a relay, an input or a sensor leaves
the rules that used it unbuilt — the boot log says which, and their files are kept exactly as
written until the entity is back. A [virtual input](ENTITY_SETTINGS.md#virtual-inputs) comes and
goes while the device runs, and the rules that name it follow: a delete stops them, files kept,
and a virtual input set up in that slot starts them again.

The rules share the device's internal memory with the network, the web server and the API. A
save that would leave too little of it is refused, `Not enough free memory on the device to save
this rule`; a save in the editor that switches a rule off or cuts it down is refused for that only
when the memory has no single piece left that holds the rule's lists together, or too little free
to read the rule at all, and otherwise when its file cannot be written, the memory unable to hold the file's document included. The switch on
the display is put back when its file cannot be written. At boot, the rules that do
not fit stay on flash, not loaded, and do not run: the editor lists their files, and no rule can be
added or renamed until they are dealt with, by deleting other rules and restarting, or by deleting
or moving their files over the file API, which takes no restart. The device boots either way.

No rule can be added once there are 32, those on flash past the limits below counted: `This device
allows 32 automations; delete one to add another`. Measured on a JXD-R6-E1ETH-LCD with rules of
about 350 bytes, the device starts with 31 or all 32 while MQTT is off and with about 30 while it is
on, when saves are refused for memory from about 29 rules, or 23 on a busy device; with larger rules
it may start with fewer. A device that already has more than 32 keeps them, and they are edited and
deleted as before.

A rule holds at most 64 triggers, 128 actions and 128 more for when its condition is false, and 64
conditions, every group and member counted, so that no list of it needs a larger piece of memory
than the device keeps. The editor refuses a larger rule with the limit it passes, `More than 64
triggers`. A rule an older firmware saved past them stays on flash at boot and does not run: the
editor lists its file with the rules left for lack of memory, but the others still load. It counts
toward the 32 rules above. Delete it, or cut it down to the limits, over the file API.
Condition groups nest at most 4 deep, as deep as a rule's file reads back: the editor refuses a
deeper body as it parses it, `JSON parse error: TooDeep`.

A thermostat is named by its id, which a rename leaves as it is, and a preset by its key. A
rule naming a thermostat or a preset that is not there cannot be saved. One that loses it —
the thermostat deleted, the preset removed — stops running and keeps its file, and runs again
as soon as a thermostat or a preset with that id or key is back, created or restored from a
backup. The editor's rule list says which rules do not run and why.

## Over HTTP

`features/automation-editor.yaml` serves the rules on the web server port under
`/automation-editor/api`: the routes and their contract are in
[components/web_automation_editor/openapi.yaml](../components/web_automation_editor/openapi.yaml),
the usage in [its README](../components/web_automation_editor/README.md). The rule list says
which rules are running and how long ago each last ran, from a trigger or Run now; a run with no
action to play does not count, and none of it is kept across a reboot.

## Testing without hardware

```bash
python tests/run.py automations [-- --gtest_filter='Storage.*']
python tests/run.py web_automation_editor
python tests/run.py automations_no_climate
```

Builds the engine for the host platform into a Google Test binary and runs
`tests/components/automations/cases/`:
the JSON and cron parsers, rules driven by hand with every delay held back until the test fires
it, the cron tick against a clock the test moves and switches for DST, and the whole component over a directory that
stands in for the flash. The second suite drives every HTTP route through the handler, over the
real engine and a stand-in for the web server. The third builds both on a firmware without
thermostats. How to add a case: [TESTING.md](TESTING.md).
