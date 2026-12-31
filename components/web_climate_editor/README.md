# web_climate_editor

The JSON/REST API of the `climate_hub` thermostats, served on the device's own web server under
`/climate-editor/api/`. List, read, create, change, start, stop and delete thermostats, bring one
back from a backup under its own id, edit and pick their presets, move a target, calibrate a PID
thermostat and keep its relays' gains as saved sets, watch the control loop, and discover the
sensors and relays a thermostat may name —
everything a browser editor does, and everything `curl` can do without one.
ESP-IDF only.

```yaml
external_components:
  - source:
      type: git
      url: https://github.com/jethome-iot/esphome-device-configs
      ref: master
      path: components
    components: [filesystem_storage_abstract, littlefs_storage, case_fold, climate_hub, loop_job, switch_hold, web_origin_guard, chunk_writer, web_climate_editor]

web_server:
  port: 80

littlefs_storage:
  id: user_storage

climate_hub:
  storage: user_storage

web_climate_editor:
```

## Options

| Option           | Default           | Meaning                                                                  |
| ---------------- | ----------------- | ------------------------------------------------------------------------ |
| `climate_hub_id` | the only `climate_hub` | The hub to edit                                                     |
| `url_prefix`     | `/climate-editor` | The routes live at `<url_prefix>/api/`. A path web_server answers itself (`/climate`, `/switch`, `/events`, …), anything overlapping `/api/device`, and a path on or below another component's `url_prefix` are refused |

The handler registers on the shared `web_server_base`, so it answers on the same port as
`web_server` and behind its `auth:` credentials. Those credentials come from the `web_server:`
block and from nowhere else: with no `web_server:`, or no `auth:` in it, anything that can reach
the port can rewrite every thermostat and switch the relays they drive. The configs in this
repository set them, and [`web_auth`](../web_auth/README.md) lets the device replace the pair.
Every route is also behind [`web_origin_guard`](../web_origin_guard/README.md), which answers
`403` to a request whose `Host` does not name the device or whose `Origin` is not that `Host`,
so a page on another site cannot use the credentials a browser has cached. Clients that send no
`Origin` and reach the device by its IP, its name or a name under it, `curl` among them, are
unaffected.

## REST

Routes match on the exact URL path under `<url_prefix>/api/`, and each answers the one method
below. A `GET` or `POST` the route does not take, and an `OPTIONS`, is `405` with an `Allow`
header naming the one it does. The server takes no other method to any path: a `PUT`, `DELETE`,
`HEAD` or `PATCH` gets its own `405`, with an HTML sentence for a body, no `Allow` and no JSON,
and the connection closed. Any other path under the prefix is `404`.

Every route that touches the thermostats runs its whole read or write on the loop task, which
owns them, and answers `503 Service Unavailable` when the loop does not get to it within five
seconds. Nothing was read or written then, and the call can simply be made again. `schema` and
`ping` answer from build-time data and never wait for the loop. `gains` opens the sets file on the
loop task and reads it as the answer goes out, a set at a time. `list` and `status` go out 512
bytes at a time, so neither needs a block of memory its own size; one whose answer did not fit
the free memory is `503` too, `Device is low on memory; try again`, and so is a request whose JSON
body, or the parse of it, did not fit.

| Method | Path | |
|---|---|---|
| GET | `list` | `{"success": true, "count", "max_controllers", "controllers": [{"id", "name", "enabled", "kind", "mode", "sensor_id", "heat_relay_id", "cool_relay_id", "running", "revision", "waiting", "active_preset", "active_preset_name"}, ...], "home_assistant": ["2026.7.3"]}`; `home_assistant` gives the version of each Home Assistant connection open now; `revision` is the document's, so an open editor sees the device move it on; `waiting` says why an enabled thermostat does not run, `""` when it runs or is disabled; `active_preset` is the key of the preset picked last and `active_preset_name` its name, both `""` for none |
| GET | `get?id=` | One thermostat, in the file format of [climate_hub](../climate_hub/README.md#a-thermostat), its presets included |
| POST | `save` | A thermostat as a JSON body. `id` absent or `""` creates one, an existing `id` replaces that one, renamed or not. Answers `{"success": true, "message", "id"}`, and a `warning` when it was saved enabled but does not run |
| POST | `import` | A thermostat as `get` answers it, `id` included, as a JSON body: the thermostat with that `id` is replaced, otherwise one is created under it, with its presets' keys and its active preset. Answers as `save` does; see [Import](#import) |
| POST | `delete?id=` | Stops the thermostat and removes its file. `{"success": true, "message", "persisted"}`; `persisted` is `false` when the thermostat is gone but its file is not, so the next boot brings it back |
| POST | `enable?id=&value=true\|false[&take_over=true]` | Starts or stops it and stores the flag. `{"success": true, "message", "persisted"}`; `persisted` is `false` when the change is live but the flag did not reach flash. A `warning` comes as from `save` when it was enabled but does not run |
| POST | `setpoint?id=&value=` | Moves the target, clamped into the thermostat's range, whether it runs or not |
| POST | `preset?id=&key=` | Picks the preset with that `key`, whether the thermostat runs or not: its target, its mode unless `keep`, and the label, as a pick from Home Assistant. A stopped thermostat keeps it and starts in it. `{"success": true, "message", "persisted"}`; `404` `Preset not found` for a key it has no preset under |
| POST | `autotune?id=&value=true\|false[&direction=heat\|cool][&rule=]` | Starts or cancels the calibration of a running PID thermostat, below. `direction` may be left out: it is always the mode's. `rule` is `zn_pi` (the default), `zn_pid`, `pessen`, `some_overshoot` or `no_overshoot` |
| GET | `gains?id=[&after=][&limit=]` | The thermostat's [gain sets](#gain-sets), oldest first: `{"success": true, "sets": [...], "more"}`, those with an `n` above `after` (`0`), at most `limit` (1 to 200, `200`); `more` says others follow |
| POST | `gains/add?id=[&direction=heat\|cool]` | Saves the gains the relay of `direction`, the mode's when left out, has now as a new set; an optional body `{"name"}`. `{"success": true, "message", "set"}` |
| POST | `gains/rename?id=&set=` | Renames set `set`; a body `{"name"}`. Answers as `gains/add` |
| POST | `gains/delete?id=&set=` | Deletes set `set`. `{"success": true, "message"}` |
| POST | `gains/apply?id=&set=` | Puts set `set`'s gains into its relay and moves the `revision` on. `{"success": true, "message", "revision", "persisted"}` |
| POST | `gains/derive?id=&set=&rule=[&apply=true]` | A new set of `rule`'s gains for set `set`'s Ku and Pu, applied too with `apply=true`; an optional body `{"name"}`. `{"success": true, "message", "set"}`, with `revision` and `persisted` when applied |
| GET | `status[?id=]` | `{"success": true, "controllers": [...]}`: per thermostat whether it runs and the `waiting` of `list`, what its relays do (`off`, `idle`, `heating`, `cooling`), its fault, the room temperature and its age, the target, the active preset as `list` gives it, the range, the bang-bang switching points, the heat and cool duty and relay state, what holds each relay away from where the thermostat wants it (`heat_relay_wait`, `cool_relay_wait`: `min_off` before it may close, `min_on` before it may open, `other_relay` before it may close while the thermostat's other relay is still closed, `none` otherwise and while a relay switched from elsewhere waits to be put back), a running PID's terms with the relay whose gains they come from (`pid.direction`, `heat` or `cool`), and its last calibration since boot as `autotune`. A stopped thermostat still reports its sensor's reading, its active preset and its last calibration |
| GET | `entities` | `{"success": true, "sensors": [{"object_id", "name", "unit"}], "switches": [{"object_id", "name", "claimed_by"}]}`; `claimed_by` is the id of the running thermostat that holds the relay, or `""`; an enabled one that waits reserves its relays all the same (`list` shows which). Internal entities and config switches are left out, and so is a sensor that does not report °C or is an MQTT subscription |
| GET | `schema` | The kinds, modes and faults, `max_controllers`, `name_max_length`, `presets` (`{"max_count": 8, "modes": ["keep", "off", "heat", "cool"], "standard": ["eco", "away", "boost", "comfort", "home", "sleep", "activity"]}`), and every tunable number with its label, unit, default, range, step and hint, grouped as a form shows them: the table the device clamps against |
| GET | `ping` | `{"status": "ok"}` |

`save` and `import` read a raw JSON body, so they need a `Content-Type` that is not a form:
`application/json`. A form body (`application/x-www-form-urlencoded`, or no `Content-Type` at
all) is parsed into fields by the server instead: up to 1024 bytes it is answered
`Empty request body`, and a longer one gets the server's own bare `400` before it reaches this
API. A JSON body over 8 KiB is `413`. A missing key, in a nested object too, takes its default
and every number is clamped into its range, so a partial document is accepted: `name`,
`sensor_id` and `heat.relay_id` (or `cool.relay_id` with a `mode` that uses it) are enough.
`presets` left out, or `null`, is none, so a Save without them removes them.

The device gives the presets their keys: a create makes every key from its preset's name, and a
Save keeps the key of every preset that comes back with it and makes one for a new preset. A
form sends back the key it got and none for a new preset. `active_preset` is the thermostat's
state, not the form's: a Save ignores it, keeps the active preset while its key is in the list,
and applies that preset's new target and mode at once. So is `last_on_mode`, the mode an
automation rule's turn-on goes back to: a Save ignores it, though a word that is not `heat` or
`cool` is `400`, and a create starts it from its own mode. `heat_cool`, the mode an older
firmware had, is `400` wherever a mode goes: `mode`, `last_on_mode` and a preset's `mode`.

Each relay has its own gains, `pid.heat` and `pid.cool`. A form sends both; the bare `pid.kp`,
`pid.ki` and `pid.kd` that `get` answers beside them are a copy of the gains of the relay the
thermostat turns on in, for a firmware from before each relay had its own, and a Save reads them
only for a relay whose own gains the body leaves out.

A document carries a `revision`, `0` until a calibration writes new gains or an
[import](#import) replaces the thermostat, the only things that move it on; a Save never does. A
Save whose body has a `revision` other than the thermostat's is `409`, `The device changed this
thermostat since it was read; reload it`: the form was read before, and would write the old
document back. One without it is not checked, and a create ignores it.

The refusals come in this order, and the first one a document meets is the answer:

1. `400`: the body is empty or not JSON, or the document breaks a rule of the file format — the
   thermostat's structure first, then its presets, then its name rules (`Name is required`,
   `Name cannot contain '/'`, …). A preset's sentence names its row from 1:
   `Preset 2: "none" is reserved`;
2. `404` for an `id` no thermostat has, `409` for one whose file a newer firmware wrote
   (`A newer firmware wrote this thermostat; update the firmware to change it`), `409` for a
   `revision` that is not the thermostat's, or `507` when a create would pass `max_controllers`;
3. `409` for a name another thermostat or a YAML climate answers to, compared without case and
   extra spaces (`Кухня` and `КУХНЯ` are one name; `Room 1` and `Room_1` are two, and so are
   `Кухня` and `Ванна`), and on a
   create for a name whose every id is taken by a file in the folder;
4. for an enabled thermostat, `400` when its sensor is an MQTT subscription
   (`"Outdoor" is an MQTT subscription, which a thermostat does not run on`, #447) or does not
   report °C (`"Uptime" reports s, not °C`), then `409` when a running thermostat holds its relay:
   `"Relay 1" is already driven by "Living Room"`, and then when another enabled thermostat that
   waits names it: `"Relay 1" is reserved by "Attic", which is enabled and waits to start`. A
   relay the thermostat holds already is never refused;
5. `413` when the file the document makes would be over 8 KiB, a guard no document within the
   rules reaches.

An enabled thermostat whose sensor or a relay is not on the device is no refusal: it is saved,
stays enabled and waits without running, and a running one is stopped. The answer is `200` with
a `warning` that names what is missing, and the message repeats it:

```json
{"success": true, "message": "Thermostat created; not started: sensor 'attic' not found",
 "id": "attic-room", "warning": "not started: sensor 'attic' not found"}
```

It starts at the next boot that finds what it names, or at a Save or an `enable` that finds it
there. The same `warning` comes, as `not started: no free climate entity`, if no climate entity
is free. Until it starts or is stopped, `list` and `status` show it enabled, not running and with
no fault, with the latest reason in `waiting`. One the boot left waiting shows there too, and the
boot has three reasons more: a sensor not in °C (`not started: sensor 'uptime' reports s, not °C`),
an MQTT subscription for a sensor
(`not started: sensor 'outdoor' is an MQTT subscription, which a thermostat does not run on`)
and a relay another thermostat holds (`not started: relay 'relay_1' is held by 'living-room'`).
Files written by hand or a restore bring these about, and the MQTT one also a subscription saved
under the name of a sensor a thermostat waits for.

One that waits for a relay starts as soon as the relay is free, the first by id when several
wait for it, and one that still cannot start gets the reason it has now. One that waits for a
climate entity starts the same way when an `enable`, `delete`, `save` or `import` stops another
thermostat, after the ones that wait for a relay that change freed. The answer to the change
names who started, before any `warning` of its own: `Thermostat disabled; "Winter" started`.

`enable` starts a thermostat as a Save of it would: `400` when its sensor is an MQTT subscription
or does not report °C, then `409` when a running thermostat holds its relay or an enabled one that waits names it, and
one whose sensor or a relay is not on the device is stored enabled and waits, with the same
`warning` beside `persisted`, whether it was stored enabled before or not. With
`take_over=true` each of those is stored as disabled first, the running one stopped, in the
same step, and the answer names them, the running one first:
`Thermostat enabled; "Living Room" and "Attic" stopped`. A relay the stopped one drove alone is
then free for whoever waits for it, after this one has started, and so is a climate entity it
does not run in. A take-over by one whose sensor or a relay is not on the device is `400`
instead (`No sensor "attic" on this device`), and nothing changes; so is a `409`
(`No free climate entity to run it in`) when only waiting thermostats name its relays and every
climate entity is taken. With no other enabled thermostat on its relays, `take_over=true`
changes nothing.

An `id` is the thermostat's slug (`a-z`, `0-9`, single dashes, at most 48): a missing one is
`Missing id parameter`, anything else `Invalid id parameter`. The `key` of `preset` is a slug as
well, `Missing key parameter` or `Invalid key parameter` otherwise; both are read before the
thermostat is looked up. `value` and `take_over` of `enable` are `true` or `false` exactly, and
`value` of `setpoint` a plain decimal number; `nan`, `inf`, hex and padding are refused. A `+` in
it goes as `%2B`: the server decodes a bare `+` to a space.

A thermostat whose file a newer firmware wrote is listed, read and run like any other, and
`enable`, `setpoint`, `preset` and `delete` act on it, but only `delete` reaches the file: the
rest lasts until the next reboot. `enable` answers `"persisted": false` when it changed the flag
or took a relay over; the thermostats it stopped, running or waiting, then stay enabled in their
files. `preset` answers `"persisted": false` when the pick changed the target, the mode or the
label. Its `version` in `get` is the file's own, higher than this firmware's `5`.

Every failure is `{"success": false, "error"}`, with the sentence an editor shows: `400` for a
bad request, `404` for an unknown `id` or path, `405` for a `GET` or `POST` the route does not
take, `409` for a name or a relay in use or reserved, a thermostat a newer firmware wrote or an id
a file holds that the boot did not load, `413` for an oversized body or file, `500` when nothing
could be written, `503` when the loop was busy, an answer or a body did not fit the free memory or
the gain sets were being read, and `507` at `max_controllers` or, for a new gain set, with less
than 64 KiB free. A `500` changed nothing: `The thermostat's file could not be
written`, or `Thermostat storage is not available`
when the storage was not usable at boot — then every write gets it, a save or an import before
its body is even read. A gain-set listing the device has no memory to answer is a `500` too,
`Out of memory`, with nothing sent; a retry may work. The same contract,
machine-readable: [openapi.yaml](openapi.yaml) (OpenAPI 3.1).

A rename reaches Home Assistant as a new entity, and a thermostat that starts, stops, is removed
or renamed makes Home Assistant reconnect: [doc/CLIMATE.md](../../doc/CLIMATE.md).

A firmware with an `auth:` block wants the credentials on every one of these; `--digest -u`
covers what the configs in this repository build.

```sh
A='--digest -u admin:admin'
curl $A 'http://<device>/climate-editor/api/list'
curl -X POST $A 'http://<device>/climate-editor/api/save' -H 'Content-Type: application/json' \
  --data-binary @living-room.json
curl -X POST $A 'http://<device>/climate-editor/api/import' -H 'Content-Type: application/json' \
  --data-binary @backup/climates/living-room.json
curl -X POST $A 'http://<device>/climate-editor/api/setpoint?id=living-room&value=21.5' -d ''
curl -X POST $A 'http://<device>/climate-editor/api/preset?id=living-room&key=eco' -d ''
curl -X POST $A 'http://<device>/climate-editor/api/enable?id=guest-room&value=true&take_over=true' -d ''
curl -X POST $A 'http://<device>/climate-editor/api/autotune?id=living-room&value=true&rule=zn_pi' -d ''
curl $A 'http://<device>/climate-editor/api/status?id=living-room'
```

A POST without a body needs `-d ''`: `curl` then sends the `Content-Length: 0` that
ESP-IDF's server insists on (`411` without it), as a browser's `fetch` does on its own.

### Import

`import` is what a restore sends: a thermostat's document as `get` answers it, or as a backup's
file holds it, with its `id`. The thermostat with that id is replaced, as a Save replaces it, and
runs on in the same climate entity, the relays it keeps never let go; with no thermostat by that
id, one is created under it. Either way the thermostat comes back as the document has it:

- its presets keep their keys and `active_preset` stays, so the automation rules that name them
  still find them; a preset without a key gets one from its name, and an `active_preset` no
  preset has is none;
- its target and its mode are the document's, the active preset's values not applied again;
- so is `last_on_mode`, read as a file's is: one the relays do not serve, or none, gives way to
  the mode, or to `heat` (`cool` for a cooling-only thermostat) when that is `off`;
- `version` is not read: the file is written in this firmware's format, so what a newer firmware
  added to it is dropped;
- `revision` is not read either: a replaced thermostat's moves on by one, so a Save of a form read
  before the import is `409`, and a new one starts at `0`.

Keys left out take their defaults and every number is clamped, as on `save`, and a calibration the
replaced thermostat runs ends as at a Save. The answer is a Save's, `"Thermostat created"` or
`"Thermostat replaced"` with the `id`, a `warning` when it was stored enabled but does not run, and
the thermostats that started on a relay or a climate entity it freed:

```json
{"success": true, "message": "Thermostat replaced", "id": "living-room"}
```

The refusals are a Save's, in the same order, with the id's own rules in front: `id is required`
and `id must be a slug: lowercase letters, digits and single dashes` are checked first, and
`id 'new' is reserved` once the rest of the document is sound. Then `409` for a thermostat whose
file a newer firmware wrote, `507` for a new one past `max_controllers`, and `409` for an id that
a file in the thermostat folder holds which the boot did not load
(`The id "living-room" is taken by a file in the thermostat folder that was not loaded`): that
file is left as it is. The name, the sensor's unit and the relays follow, as in a Save: a relay a
running thermostat holds, or one another enabled thermostat waits for, is `409`.

## Calibration

`autotune?id=&value=true` calibrates a running PID thermostat. The relay of its mode closes fully
once the room is 0.25 °C under the target and opens 0.25 °C over it (a cooling relay the other way
round), the other relay held open, with its minimum on and off times and the cut-out temperature
kept, and every reading feeds the run. After the sixth switch it has the room's ultimate gain and
period, the `rule` turns them into kp, ki and kd, and the device writes them into the thermostat as
that relay's gains, `pid.heat` or `pid.cool`, moves its `revision` on and runs with them; the other
relay keeps its own. It also saves them as a [gain set](#gain-sets). A room with radiators takes about an hour and a half, a floor heating eight to
ten hours; start near the target, since a floor that takes more than 6 hours to reach the band ends
the run as `no_switch` before its first swing. A `direction` given has to be the mode's. Home
Assistant sees heating (cooling for a cool run) while the relay is closed, idle otherwise.

A run ends without gains on `value=false`, a target or a mode changed from anywhere, a Save or an
import, the thermostat stopped or taken over, any fault, 24 hours in all, 6 hours without a relay
switch, or readings that cross the target more than 65 times, as a noisy probe at the target makes
them; the thermostat goes back to its PID with the gains it had. It lives in memory only, so a
reboot ends it too.

`status` shows the last run as `autotune` until the next one, a delete or a reboot: `state`
(`running`, `succeeded`, `failed`), the `reason` a failed one ended (`cancelled`, `target_changed`,
`mode_changed`, `saved`, `stopped`, `taken_over`, `sensor_stale`, `overtemp`, `relay_contested`,
`timeout`, `no_switch`, `noisy`), `direction`, `rule`, `setpoint`, the target it swings around
(kept when a later target ended it or moved on), `phase` (`on` or `off`) and `aim`, the reading
that switches the relay next, while it runs; `swings`, `elapsed_s`, the `extremes` of each swing in
order (`at_s`, `temperature`), `ku` and `pu` (seconds) once it succeeded, the `flags` that warn
about a result (`asymmetric`: the room rose and fell at very different rates; `uneven`: the swings
differed, something else moved the room; `clamped`: a gain had to be held in its range), the
gains it replaced as `old` and wrote as `new`, `persisted`, false when they did not reach the
file, and `set`, `{"n", "name"}` of the gain set it saved its result as, under the name the set has
now; `null` while it runs, when it failed, when the storage had no room for a set, and once that
set is deleted. The device writes them once more, within three seconds or at shutdown, whichever comes
first; if that fails too, they wait for a later change of the thermostat or the start of its next
calibration. `persisted` turns true once the thermostat's file is written, by that retry or by any
later change.

The parameters are read first: `400` for a missing or malformed `id` or `value`, or a `direction`
or `rule` it does not know. A start is then `404`, `409` for a bang-bang or stopped thermostat,
one whose file a newer firmware wrote, one calibrating already or one in mode off, `400` for a
`direction` that is not the mode's
(`direction 'cool' does not match mode heat: a calibration swings the relay of the current mode`),
and `409` while it reports a fault. A cancel is `404`, or `409` `No calibration is running`.

## Gain sets

Every calibration that succeeds saves the gains it found as a set of the thermostat's, and a
client may save the gains a relay has now, rename a set, delete it, put its gains back into its
relay, or make another rule's gains from its Ku and Pu without calibrating again. A thermostat keeps
any number of them. A set is:

```json
{"n": 12, "name": "2026-10-26 14:05 ZN PI", "direction": "heat", "source": "calibration",
 "rule": "zn_pi", "ku": 12.5, "pu": 3600, "kp": 5.625, "ki": 0.001875, "kd": 0,
 "flags": ["uneven"], "time": 1793023500, "from": null}
```

- `n`: its number, from 1; a deleted set's is never given again, so `set=` always means the one
  it meant.
- `source`: `calibration`, `derived` (another rule over a set's Ku and Pu; `from` is that set's
  `n`) or `manual` (the gains a relay had); `rule`, `ku` and `pu` are `null` for a `manual` one.
- `flags`: a calibration's warnings, as `status` words them; a derived set keeps its parent's
  `asymmetric` and `uneven`, and has `clamped` when its own rule had to hold a gain in its range.
- `time`: when it was saved, UTC seconds, `null` while the device's clock was not set.
- `name`: 1 to 48 characters in any script, trimmed, no control characters; two sets may share
  one. A set saved without one is named after the local date and time, `2026-11-06 14:05 manual`
  or `… ZN PI` for a rule, and while the clock is not set after its relay and number,
  `Heat manual #3`.

`gains` answers oldest first, a page at a time: ask again with `after` set to the last `n` while
`more` is true.

`gains/apply` writes the set's gains as its relay's, `pid.heat` or `pid.cool`, the other relay
keeping its own, and moves the `revision` on as a calibration does: an editor page opened before
cannot Save the old gains back (`409`), and `list` shows the new revision. A running PID goes on
with them from its next pass, as after a Save. The set stays. `persisted` is false when the
thermostat's file did not take them; they run, and the device writes them again as it does a
calibration's.

The refusals, after the parameters (`Missing set parameter`, `Invalid set parameter`, a `direction`
or `rule` it does not know, a body that is not a JSON object with a string `name`):

- `400` for a name that breaks the rules: `Name is required` (a rename), `Name is longer than 48
  characters`, `Name is not valid UTF-8`, `Name cannot contain control characters`;
- `404` `Thermostat not found` or `Gain set not found`;
- `409` for `gains/add` in a direction the thermostat has no relay for (`The thermostat has no
  cooling relay`); for `gains/apply`, and `gains/derive` with `apply=true`, a thermostat whose file
  a newer firmware wrote, one that no longer has the set's relay, and one that calibrates (`A
  calibration is running; apply a gain set once it ends or is cancelled`); for `gains/derive`, a
  set without Ku and Pu (`This set has no Ku and Pu`). A derive whose apply is refused adds
  nothing;
- `413` for a body over 8 KiB; `500` when the sets could not be written; `503` for `gains/rename`
  and `gains/delete` while another task, a lambda's call say, has the gain sets of any thermostat
  open for a reading (`The gain sets are being read; try again`), nothing changed;
- `507` for a new set, added or derived, when less than 64 KiB is free on the storage: `Less than
  64 KiB is free on the storage; delete gain sets or files to make room for another`. A
  calibration then saves no set, and its `set` stays `null`; its gains go into the thermostat all
  the same.

```sh
curl $A 'http://<device>/climate-editor/api/gains?id=living-room'
curl -X POST $A 'http://<device>/climate-editor/api/gains/add?id=living-room&direction=heat' \
  -H 'Content-Type: application/json' -d '{"name": "Winter"}'
curl -X POST $A 'http://<device>/climate-editor/api/gains/apply?id=living-room&set=12' -d ''
curl -X POST $A 'http://<device>/climate-editor/api/gains/derive?id=living-room&set=12&rule=zn_pid' -d ''
```

## client/

`client/climateApi.ts` is the TypeScript client for these routes, `client/types.ts` the wire
types, `client/naming.ts` the name rules an editor needs to predict the device (which names are
refused, which collide, which id a create gets, which preset names are refused or built in, and
which key a preset gets), and `client/mock/climateMock.ts` a dependency-free in-memory
implementation of the same routes, with a simulated room per sensor, on which a calibration takes
minutes, for a dev server or unit tests; its `control()` sets a running thermostat's mode, target or preset by name the way Home
Assistant does, and its `seed` option replaces the thermostats it starts with, one from a newer
firmware among them if its `version` says so. It keeps the gain sets in memory, dated by its own
clock, and has no storage to run out of, so it never answers `507`. They are the contract a browser
client codes against
and they live here so they change with the C++ that they mirror. Nothing in this repository builds
or type-checks them yet.

## Testing

`python tests/run.py web_climate_editor` builds the handler for the ESPHome `host` platform
over the real hub, a directory standing in for the flash and the harness's `web_server_base`
stand-in, and drives every route through it; the cases are in
`tests/components/web_climate_editor/`. See [doc/TESTING.md](../../doc/TESTING.md). What the
host cannot reach is ESP-IDF's side of the answer: the status lines written by hand, the hop
from the server's task to the loop task, and the methods the server answers itself.

`tests/components/web_climate_editor/contract.json` lists requests and the answers the device
gives them. The suite sends each one through the handler, and the dashboard runs the same file
against `client/mock`, so a change to an answer goes into the file, the C++ and the mock
together. Its format, and which cases go in it, are in
[doc/TESTING.md](../../doc/TESTING.md#thermostat-editor-cases).
