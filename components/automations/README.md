# automations

Rules the device runs without a recompile. They are JSON files on a filesystem storage, loaded
at boot into entity pointers and driven by entity state callbacks, a one-second cron tick and a
startup event. Rules can be added, changed, enabled and removed while the device runs.

```yaml
external_components:
  - source:
      type: git
      url: https://github.com/jethome-iot/esphome-device-configs
      ref: master
      path: components
    components: [filesystem_storage_abstract, littlefs_storage, case_fold, automations, loop_job, switch_hold]

i2c:
  sda: 5
  scl: 4

time:
  - platform: pcf8563
    id: pcf8563_time

littlefs_storage:
  id: user_storage

automations:
  storage: user_storage
  time_id: pcf8563_time
```

With `web_server` on ESP32, give the loop task 12288 B, `esp32: framework: advanced:
loop_task_stack_size: 12288`: rules that set each other off nest 8 deep on that stack, and while
a client holds `/events` open each relay state they change is sent from there too, which
overflows ESPHome's default 8192 B (#345). Below 12288 B the build warns.

## Options

| Option        | Default       | Meaning                                                                    |
| ------------- | ------------- | -------------------------------------------------------------------------- |
| `storage`     |               | A `filesystem_storage_abstract` backend, `littlefs_storage` on a device; required |
| `time_id`     |               | A `time` platform. Without one cron triggers are refused at boot, the rest still run |
| `folder_path` | `automations` | The folder below the backend's base path that holds the rule files         |

## A rule

```json
{
  "id": 1,
  "name": "Porch light",
  "enabled": true,
  "mode": "single",
  "triggers": [{"source": "input", "type": "click", "object_id": "input_1"}],
  "condition": {"type": "input", "object_id": "input_3", "state": "true"},
  "actions": [
    {"source": "switch", "type": "turn_on", "object_id": "relay_1"},
    {"source": "delay", "delay_ms": 5000},
    {"source": "switch", "type": "turn_off", "object_id": "relay_1"}
  ]
}
```

A name is any text in any script, without control characters, of at most 48 characters
(characters, not bytes: 48 Cyrillic letters fit), as for thermostats and schedules. A rule an
older firmware saved with a longer name has it cut to 48 characters at boot (see Storage), and then
saves as any other; an import of an export taken before that is refused until the name is
shortened. Entities are named by their
object id. Any trigger fires the rule; the condition, when there is one, picks `actions` or
`else_actions`.

A rule holds at most 64 triggers, 128 actions in `actions` and 128 in `else_actions`, and 64
conditions, every group and every member counted. These keep each list a rule builds to a block the
memory the engine keeps can give (see Memory). A rule past one is refused whole, before any of it is
built: a save with the limit it passes, `More than 64 triggers`, `More than 128 actions`, `More
than 128 else actions` or `More than 64 conditions`, and at boot its file stays on flash (see
Memory).

Each string a rule carries is at most as long as its key can be: an object id 127 bytes, as upstream
writes it, a thermostat id and a preset key 48, as the hub has them, and an enum word
its enum's longest (`state_change`, 12). A longer one, or a value there that is not a string, is
refused with the reason before anything copies it: `"object_id" is longer than 127 bytes`, `"mode"
is not a string`. A save answers it `400`; at boot the file is refused as one with a word the
engine does not know (see Storage).

| Key                 | Values                                                                      |
| ------------------- | --------------------------------------------------------------------------- |
| `triggers[].source` | `input` (`press`, `release`, `click`, `state_change`), `switch` (`turn_on`, `turn_off`, `state_change`), `temperature` — any numeric sensor, despite the key (`below` / `above` with `threshold`, `range` with `min_threshold` and `max_threshold`, in the sensor's unit), `cron`, `startup`, `condition` |
| `condition.type`    | `input` and `switch` with `state` (`"true"` when absent), `temperature` with `temperature_type` — any numeric sensor, as for the trigger (`below` / `above` with `threshold`, `range` with `min_threshold` and `max_threshold`), and `and` / `or` / `xor` over a `conditions` list, nested up to 4 groups deep, 64 conditions in all |
| `actions[].source`  | `switch` (`turn_on`, `turn_off`, `toggle`, `follow` with `invert`), `delay` with `delay_ms`, `climate` with `climate` (`turn_on`, `turn_off`, `set_preset` with `preset`, `set_target` with `target`, `follow` with `on` and `off`) |
| `mode`              | `single` ignores a trigger while the rule runs, `restart` starts over, `parallel` runs up to 8 copies |
| `enabled`           | `true` when absent; a disabled rule is loaded and listed but never fires |
| `cron_preset`       | The editor's own note about the form it offered: `daily`, `hourly`, `every_n_minutes`, `weekly`, `monthly`, `custom`. The engine never reads it, and writes it back only when the file had one |

A `click` is a press between 200 and 1000 ms. A `temperature` trigger fires on the crossing and
arms again when the value goes back. `above` and `below` are strict, a range includes both ends,
for triggers and conditions alike. `follow` drives its target from the state the trigger
carried; in `single` mode a trigger ignored while the rule runs still hands its state to a
`follow` that has not played yet. A `switch` condition reads the switch as it is when the rule
fires, the one the rule drives included, so `"state": "false"` on another relay keeps the rule
from driving its own while that one is on. Without a `condition` trigger it is read once, when
the run starts, and `run_automation()` skips it; with one the rule follows it. Either way it holds
back no other writer of the relay. A `switch` action on a relay a running thermostat drives (a
[`switch_hold`](../switch_hold/switch_hold.h) holder) does nothing but log the rule and the
thermostat, and the run goes on. `cron` is six fields, seconds first — `"*/2 * * * * *"`,
`"0 30 6,18 1 * *"` — with `*`, `*/N`, `X-Y`, `X-Y/N` and lists; a field that matches nothing
is rejected.

A jump of the `time_id` clock back by more than 15 minutes is not handled: the moments it
passes again fire a second time.

A DST switch, the local offset moving by more than 15 minutes and at most an hour while the
time runs on, is not a jump. A `cron` trigger whose hours field is `*` keeps to the time that
passes. A rule's triggers at given hours run it once, at the switch, for the times the clocks
skip forward, and not again for the times they repeat going back. What has run is kept in one
preference record, written when the clocks go back, so a restart inside the repeated hour keeps
it; a device off at the switch has no record and runs the repeated times again.

## Condition triggers

A `condition` trigger takes no parameters and makes the rule a state rather than an event. It
fires whenever the condition's result changes, and once with the current result when the rule
starts watching: at the startup event, when it is added, updated or enabled after it, and when
it is built again because an input or a thermostat it names came back. `actions` run on true and
`else_actions` on false, the result being the state the run carries, so a switch that mirrors
the condition is a `turn_on` in one and a `turn_off` in the other, and a `follow` in each copies
the result. The engine watches every entity the condition reads, an input's first state and its
loss included; an input with no state reads as off, and a sensor with no reading is outside
every range. A rule with this trigger and no `condition` is not built (`Trigger 1: no condition
to watch`). Give it `restart`: in `single`, a change that comes while the rule still runs, in a
`delay` or with a thermostat action waiting for the next loop pass, is ignored.

Run now plays the branch the condition gives at that moment. When a running thermostat lets a
relay go, a watching rule sets it where its branch for the current result leaves it, as a
binding's `follow` does: its `turn_on`, `turn_off`, `follow` and `toggle` steps on that relay
played through, a `toggle` with no step before it setting nothing. The rest of the branch does
not play again. While the run started last is under way, the relay goes where that run has got
to, and the run's later steps on it play when it reaches them: a `delay` before them still holds.
An older run still in a delay, as `parallel` can leave, does not count.

A condition may read the switch the rule drives. Input 1, start, turns relay 1 on and the relay
holds itself on; input 2, stop, turns it off, input 1 held or not, as a motor's stop button wins
over its start button:

```json
{
  "name": "Latch",
  "mode": "restart",
  "triggers": [{"source": "condition"}],
  "condition": {"type": "and", "conditions": [
    {"type": "or", "conditions": [
      {"type": "input", "object_id": "input_1", "state": "true"},
      {"type": "switch", "object_id": "relay_1", "state": "true"}
    ]},
    {"type": "input", "object_id": "input_2", "state": "false"}
  ]},
  "actions": [{"source": "switch", "type": "turn_on", "object_id": "relay_1"}],
  "else_actions": [{"source": "switch", "type": "turn_off", "object_id": "relay_1"}]
}
```

A rule whose result its own actions keep flipping, `relay_1 = NOT relay_1`, is cut at the
nesting bound like any other loop; the rules on that chain take the result they stop at as seen,
so only a real change sets the loop off again.

## Thermostat actions

A `climate` action acts on a [`climate_hub`](../climate_hub/README.md) thermostat, running or
not, as Home Assistant would. A firmware without `climate_hub` has no thermostat to name, so a
rule with such an action is never built there.

```json
{"source": "climate", "type": "set_preset", "climate": "living-room", "preset": "eco"}
{"source": "climate", "type": "follow", "climate": "living-room",
 "on": {"type": "set_preset", "preset": "comfort"}, "off": {"type": "set_preset", "preset": "eco"}}
```

- `climate` is the thermostat's id, the name of its file, never its entity: renaming the
  thermostat leaves the rule working. `preset` is a preset's key.
- `turn_off` sets mode off. `turn_on` sets the mode it was in before it went off, which its file
  keeps across a reboot.
- `set_target` sets the target to `target`, in °C, held inside the thermostat's range.
- `follow` takes `on` while the state the trigger carried is on and `off` while it is off, each
  `{"type": "turn_on"}`, `{"type": "turn_off"}` or `{"type": "set_preset", "preset": "<key>"}`.
  A trigger that carries no state leaves the thermostat alone. A preset that keeps the mode does
  not turn an off thermostat on: for on and off plus a preset, use two actions.
- A thermostat moves on the next loop pass, not inside the callback that fired the rule; the
  actions after it in the run follow on that pass. A rule restarted or stopped before then does
  not move it.

A switch action calls the rules that trigger on that switch before it returns. Such calls are
cut 8 deep: the event that would go deeper reaches no rule, and a warning names the innermost
rule.

## Storage

One file per rule, `<base_path>/<folder_path>/<name>.json`, the name case-folded (its Latin, Greek
and Cyrillic letters) with runs of spaces, dashes and underscores collapsed into one `_`; past 48
bytes it is cut and ends in `-<id>`. Two rules cannot have names that come out the same before
that cut.

The folder is meant to be writable by hand, so what it holds is repaired at boot: a rule in a
file named after something else is moved to its own file, unless files wait on flash for lack of
memory (see Memory), a missing or repeated `id` is
restamped, a name past what a save takes is cut to it, and a second rule claiming a taken name
becomes `<name> 2`, the name cut short where the number would take it past 48 characters. The cut
keeps whole characters, 48 of them, all before any byte that is not UTF-8; a name that is not UTF-8
within its first 48 characters is cut at 192 bytes instead. The log names the rule and its new
name, and its file is written to match, moved to the new name's file where that differs; a rule
naming a missing entity keeps its file as it is (see Missing entities and thermostats) and is cut
again at each boot. A cut name another rule has is told apart with a number as above. A name that
is not UTF-8, which only a file written by hand or by an older firmware holds, is otherwise not cut:
it keeps every byte and takes the number after them, giving up bytes at its end only where the
number would take it past 192 bytes.

A file that is empty, larger than 16 KiB, not valid JSON, that spells any of the words above in a
way the engine does not know, or that carries a string longer than its key takes is refused whole and left exactly as it is: the log names the
word and the file. Nothing is loaded from it, so a rule with one typo never runs half of what it
says — and a repair never writes the engine's guess over what its author wrote.

A removal or a rename that the partition refuses to carry out leaves the file empty rather than
whole, so the rule does not come back at the next boot; when the file cannot be blanked either, the
removal or the update says so (`persisted` false), and the rule does come back. A name short enough
to be that file stays taken until it is deleted by hand.

## Memory

The rules live in internal RAM, as everything `new` and `std::string` allocate does in this
firmware, and so do the network stack, the web server and the API. The engine keeps them room:

- **At boot** the files are read in name order while the internal heap keeps 130 KiB free above
  what the rules loaded so far will take once built, and a 40 KiB block, for the services that set
  up after the rules, the TLS session of the update check among them. Past that, the rest of the
  files stay on flash, not loaded and not changed, whatever their size; none of their rules runs.
  The log names each file, and for the first the free memory and the largest block, with what the
  floor needed when it was the floor that held it back; `dump_config` counts them, and the
  editor's `list` and `export` name them under `not_loaded`. A file that is empty or over 16 KiB
  is refused whole without being read, and holds back no other.
- **A rule past the limits** (see A rule), one an older firmware saved, is not loaded either, and
  its file stays on flash as it is: the log names it and the limit, `dump_config` counts it apart,
  and `not_loaded` names it with the others. No memory loads it, so the files after it still
  load, but it counts toward the 32 rules below and the 255 the boot takes. Delete it, or move it
  out of the folder, as below, or cut it down to the limits over the file API; it loads at the next
  boot.
- **An add** is refused once the device has 32 rules, the files past the limits counted: `This
  device allows 32 automations; delete one to add another`. An add goes through again once fewer
  than 32 are left, rules and such files together. The rules there are edited, switched and deleted
  as ever, and the boot loads up to 255, as the memory allows, so a device that has more than 32
  keeps them.
- **While files wait on flash** an add or a rename is refused, since the rule would take a place
  before some of them at the next boot, or its own after them: `N saved rules were not loaded for
  lack of memory; delete them, or make room and restart, before adding or renaming a rule`, or
  `1 saved rule was not loaded for lack of memory; delete it, …`. A rule loaded from a file named
  after something else stays in it meanwhile. Deleting rules that run and restarting loads more of
  them. To drop a file that waits, delete it, or move it out of the folder to keep it, with the file
  API (`web_file_browser`), its path below the partition's root; once none waits, an add goes
  through without a restart, up to the 32 rules above. A `.json` file moved or written inside the
  folder is read at the next boot, in its name's place, so keep it out of the folder; one with
  another name is not read:

  ```sh
  A='--digest -u <user>:<password>'
  curl -X POST $A 'http://<device>/files/delete' -d 'path=/automations/030.json'
  curl -X POST $A 'http://<device>/files/rename' -d 'old_path=/automations/030.json&new_path=/030.json'
  ```
- **Any save**, an update that does not grow the rule included, is refused when no block of the
  memory holds the lists the rule takes together, in the config the editor builds from its body or
  in the rule built from that, or its name: `Not enough free memory on the device to save this
  rule`. The editor asks for the config's block before it builds any of it, and for free memory
  for all the config takes, its cron triggers' fields and its climate actions with the lists, on
  any save as well. At the limits the config's lists
  take 14.5 KiB and the rule's 13.5 KiB.
- **A save**, an add or an update that grows the rule, is refused unless 64 KiB stay free above
  three times what the rule holds in memory (its config, the rule built from it and the document
  its file is written from), less what the rule it replaces frees. The 64 KiB are room for the
  services, a broker that stops reading among them. An update that holds no more than the rule it
  replaces takes no room, so switching a rule off or cutting it down is never refused for the
  64 KiB; its file is still written first, and a document the memory cannot hold refuses it then
  (see the API below). The reason is `Not enough free memory on the device to save this rule`, and
  the log has a warning with the free memory, what the save needed and the largest block.

What the rules take, measured on a JXD-R6-E1ETH-LCD with MQTT on, rules of about 350 bytes, and
API, `/events`, HTTP and Modbus TCP clients connected (bytes of the internal RAM `new` draws on):

| Rules | Free / largest block once they are loaded | Free / largest block / least free a minute later | Free before a save, idle / under load |
| --- | --- | --- | --- |
| 0 | 168 460 / 110 592 | 89 684 / 81 920 / 39 912 | 93 172 / 86 408 |
| 10 | 159 208 / 110 592 | 75 632 / 53 248 / 43 108 | 80 940 / 74 164 |
| 20 | 150 052 / 110 592 | 66 748 / 45 056 / 29 712 | 71 132 / 65 984 |
| 30 | 140 760 / 110 592 | 52 216 / 26 624 / 13 736 | 58 240 / 55 276 |

A rule of that size takes about 920 bytes as it loads and about 1 250 once the services run. The
boot loads 30 or 31 of them with MQTT on and 16 subscriptions set up, and 31 or all 32 with MQTT
off. With MQTT on the 64 KiB stop saves before the 32 rules do: at 29 rules idle and 23 under load
in a later run than the table's, a few more or fewer in another, as the free memory moves by a few
KB. Larger rules, or MQTT turned on once the rules are there, can leave some of the rules saved on
flash at the next boot: `not_loaded` names them.

Each rule's config sits in a block of its own, so adding one never needs a block for all of them.

## Missing entities and thermostats

Every entity reference is the `fnv1_hash` of an object id, resolved once at boot. A rule naming
an entity that is not there, or a config switch (`entity_category: config`), stays on disk but
is not built — the log says why and `dump_config` marks it `(not built: <why>)`. Renaming an
entity orphans the rules that used it. A virtual input comes and goes while the device runs, and
takes the rules that name it along, as a thermostat does (below).

Such a file is never rewritten, not even to restamp its `id` or move it to its own name: a file
holds the object ids, memory holds only their hashes, so a rewrite would blank the names. Put
the entity back and the next boot repairs the file as usual.

A rule naming a thermostat, or a preset key, that the hub does not have is refused when it is
added or changed, and at boot it is not built either, its file kept. Thermostats come and go
while the device runs, so the rule follows: it is built once the hub creates that thermostat or
a Save gives it that preset again, and drops out, file kept, when the thermostat is removed or
the preset goes. A rule that builds before and after keeps running. The thermostat's id is kept
as written, so such a file is repaired at boot like any other.

Why a rule is not built, in a sentence the editor shows, is its config's `build_error`:
`Trigger 1: input not found`, `Action 2: thermostat "attic" not found`,
`Else action 1: thermostat "living-room" has no preset "eco"`; `""` when it is built.

## From lambdas

`esphome::global_automation_storage` is the component. The mutators may be called from any task;
they run on the loop task and block the caller. From inside a rule's own action (a switch
callback, say) they refuse and return false.

Build condition groups no deeper than 4. `add_automation()` and `update_automation()` refuse a
deeper chain before they walk it past that depth, but a config passed by reference is copied
first, and whatever else walks a built chain, such as copying it, destroying it,
`has_room_to_save()`, `serialize()` or `heap_bytes()`, takes a stack frame per group: a long enough
chain overflows the stack of the task that walks it, moved into the call or not, the loop task's
for a lambda of the device's YAML. Only such a lambda can build one; the editor and the rule files
cannot.

- `add_automation(config, &error)`: the assigned id, `0` on failure; `error`, when given, says
  why the rule cannot be built, when that is why, the limit it passes, `More than 64 triggers` (see
  A rule: a config built here meets the limits a document does, or the next boot would leave its
  file on flash), that its condition groups nest more than 4 deep, `Conditions nested more than 4
  groups deep` (a file reads back no deeper: the next boot would not load it), that memory is short
  (`NO_MEMORY_TO_SAVE`), or
  that the device has 32 rules (`TOO_MANY_RULES`), that files wait on flash
  (`files_wait_reason()`), or that its file could not be written
  (`NOT_WRITTEN`): the partition refused it, or the memory could not hold its document. The file is
  written before the rule is put in place, the folder made again if it is gone, so a refused add
  leaves nothing behind
- `update_automation(id, config, &error, persisted = nullptr)`, the same, the room weighed only when
  the rule grows and the block for its lists on any update, and files waiting on flash refuse it
  only when it moves the rule to another file; a refused update leaves the rule as it was, running and on flash. `persisted` is false when a
  rename left the old file whole, neither removed nor blanked: the rule comes back under its old
  name at the next boot
- `remove_automation(id, persisted = nullptr)`: the rule goes from memory either way; `persisted`
  says whether its file is gone, or blanked so the loader refuses it. When it is neither, the rule
  comes back at the next boot
- `has_room_to_save(config, replaced = nullptr)`: whether a save of it keeps the room above,
  counting what the rule it replaces frees, and finds a block that holds the lists its build takes
  together; an update that does not grow it needs only the block
- `has_block_to_parse(RuleCounts::of(obj))`: whether a block holds the lists
  `AutomationConfig::deserialize(obj)` takes together and the memory has room for all it takes,
  asked before it builds any; `RuleCounts::within_limits()`
  says whether the document is within the limits
- `left_on_flash()`: the files the boot left on flash for lack of memory, less those deleted or
  moved out of the folder since; `past_limits()`: those it left because their rule is past the
  limits, the same way; `not_loaded()`: both, in name order; `files_wait_reason()`: why an add or a
  rename is refused while any file waits for memory, `""` when none does. All on the loop task
- `set_enable_automation(id, enable, persisted = nullptr)`: `persisted` says whether it reached flash
- `reset_all()`: remove every rule and its file, those left on flash too, past the limits or not
- `run_automation(id)`: play the rule's actions now, skipping its triggers and its condition,
  enabled or not; the mode applies as for a trigger, and a `follow` has no state to copy unless
  a trigger arrives while the run plays. A rule with a `condition` trigger plays the branch its
  condition gives, carrying that result. `RunResult::STARTED`, else `NOT_FOUND`, `NOT_BUILT`,
  `ALREADY_RUNNING` (single with a run under way, parallel at 8 copies) or `REFUSED` (the
  engine failed at boot, the loop never took it, or the call came from inside a rule's own
  action)
- `is_name_taken(name, exclude_id = 0)`: names collide by the file name they spell before the cut
- `check_name(name, &error)`: false for a name that is not UTF-8, is longer than 48 characters
  or carries a control character; `add_automation` refuses such a name with that reason, and so
  does `update_automation` unless the rule already had it and it is not too long
- `name_fits(name, &error)`: false for a name longer than 48 characters, counted up to the first byte
  that is not UTF-8, or longer than 192 bytes
- `rules_naming_binary_sensor(key)`: the names of the rules whose trigger or condition names the
  binary sensor with that object id hash, built or not; loop task
- `rebuild_rules_naming_binary_sensor(key)`: that sensor came or went, so those rules are built or
  dropped to match; loop task
- `configs()`: the loaded `AutomationConfig`s, including the ones that did not build, each with
  its `build_error` and `last_run_ms`: the `uptime_ms()` at which a run with an action to play
  last started, from a trigger that the mode let through or from `run_automation`, unset until
  one has since boot
- `is_running(id)`: a run of the rule is under way
- `run_on_loop(job)`: runs `job` on the loop task and blocks; `false` when the loop never got to it

`configs()`, `is_name_taken()` and `is_running()` read the list where it lives, so they are for
the loop task — a mutator called from a lambda there reallocates it under a reader on any other.
A caller that is not the loop task reads through `run_on_loop`, together with whatever it
decides from the read, so that its answer describes one state of the list.

## Testing

`python tests/run.py automations` builds the engine for the ESPHome `host` platform into a Google
Test binary and runs it, with a directory standing in for the flash; the cases are in
`tests/components/automations/`. `python tests/run.py automations_no_climate` builds it on a
firmware without `climate_hub`. See [doc/TESTING.md](../../doc/TESTING.md).
