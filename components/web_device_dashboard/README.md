# web_device_dashboard

The device's web UI at `/` — overview, the entities and their settings, automations, the
device log, the file manager and the device settings — plus the device API it needs under
`/api/device/`. The page is a Vue app built in
[jethome-devices-web-dashboard](https://github.com/jethome-iot/jethome-devices-web-dashboard)
and embedded here, gzipped, as `dashboard_index.h`, so a device config needs no Node.js.
ESP-IDF only.

```yaml
external_components:
  - source:
      type: git
      url: https://github.com/jethome-iot/esphome-device-configs
      ref: master
      path: components
    components: [web_device_dashboard, web_origin_guard, loop_job, firmware_rollback, chunk_writer]

web_server:
  port: 80
  version: 3

web_device_dashboard:
  board_info_id: board_info   # optional: the jethome_board_info to report
  storage_id: user_storage    # optional: the mount a factory reset wipes
  dallas_scan_id: temps       # optional: the temperature slots, their offsets and labels
```

`board_info_id` names a `jethome_board_info`; with it `/api/device/info` carries the identity the
firmware read from the CPU board's EEPROM. `storage_id` names a `filesystem_storage_abstract`
mount: `/api/device/system/factory-reset` wipes it, and `/api/device/capabilities` reports it.
Both are optional and no route disappears without them — `/api/device/info` omits the board
block, and a factory reset clears only the stored settings. `dallas_scan_id` names a
[`dallas_scan`](../dallas_scan/README.md); without it the temperature-slot routes are `404`.

The Files, Automations and Climate screens need no option of their own: the component reads
the `url_prefix` of a `web_file_browser`, a `web_automation_editor` and a `web_climate_editor`
off the config and reports whichever of them this firmware has in `/api/device/capabilities`.
A [`modbus_map`](../modbus_map/README.md) is picked up the same way, and so are a
[`timezone_settings`](../timezone_settings/README.md), which brings `/api/device/time`, with
beside it an [`ntp_servers`](../ntp_servers/README.md), which adds the NTP servers there, a
[`virtual_inputs`](../virtual_inputs/README.md), which brings `/api/device/virtual-inputs`, and a
[`meter_settings`](../meter_settings/README.md), which brings `/api/device/meter`.

The **Settings → Network** tab shows the entities of the `web_server` sorting group named
`Network`, and **Settings → Modbus** those of `Modbus` and `Modbus TCP`, a card for each; the
Entities screen leaves those groups out. It also leaves out `Firmware channel` and
`Check for updates` while **Settings → Firmware** shows them. The Modbus tab is there when either
of its groups has an entity or the firmware has a `modbus_map`, which the tab lists beside the
settings.

The handler registers on the shared `web_server_base` ahead of `web_server`'s, so `/` is the
dashboard and `web_server`'s own page is not reachable; its REST routes, `/events` and its
`auth:` stay as they are, and the dashboard uses them for entity state and control and for the
log. On a firmware with an `auth:` block the page and every route here are behind it, so the
browser asks for the credentials before the page loads, and
[`web_origin_guard`](../web_origin_guard/README.md) answers `403` to a request whose `Host` does
not name the device or whose `Origin` is not that `Host`, so those credentials cannot be steered
here by a page on another site. The page still reaches the Automations and Files screens at the
prefixes baked into it at build time (`/automation-editor`, `/files`), and shows them whether or
not the firmware serves them.

## Updating the page

`dashboard_index.h` is generated, never edit it. `npm run build` in the dashboard repository
writes `dist/dashboard_index.h`: copy it here and commit. That repository's Release workflow,
run by hand, opens the same change as a pull request. The comment at the top of the file names the
dashboard commit it was built from.

## REST

Reads answer GET and writes POST, `auth`, `entity-settings`, `time`, `mqtt` and
`mqtt/subscriptions` both; the wrong method is `405` with an `Allow` header, an unknown route
under `/api/device/` `404`, a body over 4 KiB `413`, and every failure
`{"success": false, "error"}`. The same contract, machine-readable:
[openapi.yaml](openapi.yaml) (OpenAPI 3.1).

| Method | Path | |
|---|---|---|
| GET | `/api/device/info` | `{"name", "base_mac_address", "mac_address", "version"}`; with `board_info_id` also `serial_number`, `device_model`, `hw_revision` and `board` — what `jethome_board_info` read, verbatim, plus the chip's eFuses |
| GET | `/api/device/status` | `{"ha_connected", "uptime_s", "reset_reason", "connection_type", "rssi", "ip_address", "reboot_required", "reboot_reasons"}`: `reboot_reasons` names what waits for a restart — `temperature_slots` after a forget or an assign, `mqtt` while a saved MQTT setting or subscription slot waits, or MQTT or its subscriptions are held back after repeated crashes — and is absent when nothing does; with an `mqtt_config` also the client's `mqtt` block |
| GET | `/api/device/network` | `{"hostname", "connection_type", "ip_address", "gateway", "subnet", "dns1", "dns2", "ssid", "rssi", "ethernet_connected"}` |
| GET | `/api/device/capabilities` | what this firmware has, below |
| POST | `/api/device/system/reboot` | restart, nothing cleared; what waits for a restart applies |
| POST | `/api/device/system/factory-reset` | clear the stored settings and restart, wiping the storage on the way back up (with a `storage_id`) |
| POST | `/api/device/system/rollback` | boot the other app slot — after an update, the firmware it replaced |
| POST | `/api/device/system/forget-api-key` | clear the API key Home Assistant set and restart, so Home Assistant can add the device again; settings and files stay. Only with `api: encryption:` and no `key:`, else `404` |

### Capabilities

`/api/device/capabilities` answers which screens a client can draw and which routes exist. It is
meant to be read on load, not polled. A key is there only when the capability is, so the test is
`if (caps.files)`; one that has no detail to carry is `true`. `reboot` and `factory_reset` are
always there, the latter with `clears_storage` — whether a reset also takes the uploaded files and
the automation rules with it. `rollback` names the other app slot and the ESPHome version of the
image in it; that version is what a confirmation dialog should show, because after one rollback the
other slot is the *newer* firmware. It is there when
[`firmware_rollback`](../firmware_rollback/README.md) finds a firmware to go back to, and absent
after a serial flash, a failed or interrupted update, a rollback the bootloader did itself, or while
a switch waits for its reboot. `forget_api_key` is there when the firmware keeps the key Home
Assistant sets — `api: encryption:` with no `key:` — rather than one compiled in. `storage`, `files`,
`automations`, `climates`, `entity_settings`, `board_info`, `temperature_slots`, `modbus`, `time`,
`virtual_inputs`, `meter`, `mqtt` and `mqtt_subscriptions` follow the components the firmware
was built with; `mqtt` is `true` and draws **Settings → MQTT**, and `mqtt_subscriptions` carries
`max_slots` and adds the Subscriptions card there.
`storage` says what the mount is, not how full it is: usage is live and this route is not polled,
so the byte counts stay in the file API's own `info`. `modbus` is the Modbus server's address map
as a `modbus_map` names it: the bit and register ranges, each with its first and last address, how
many values it holds, whether it is writable and its name, a register range also with its
`value_type` and, where the map gives them, `scale`, `unit` and `no_value`; and, when the server
has one enabled, the `courtesy_response` an unmapped register gets.

The embedded page will not draw its **Settings → System** tab without this: a firmware old
enough to answer `404` here gets a message saying so rather than buttons that cannot work. It
uses `factory_reset.clears_storage` to say whether a reset takes the uploaded files with it.
Its **Settings → Firmware** tab uses `rollback` to name the slot a rollback would boot — with
no key there, the action stays disabled instead of offering a `503`. Since that key moves, the
page reads this route again whenever it shows the rollback, and after an update fails or a
rollback is refused, rather than only on load. Its **Settings → Temperature** tab is gone once
this route answers without `temperature_slots`.

### System actions

Each takes `{"confirm": true, "confirm_token": "DD:EE:FF"}` — the last three octets of
`/api/device/info`'s `base_mac_address`, in either case. Not `mac_address`, which on a build
with Ethernet is a different MAC; the `403` says so. Without `confirm` the answer is `400`, and
without `Content-Type: application/json` a `415`.
The token is not a secret. It is derived from the MAC, which also ends the device's hostname
when the configuration sets `name_add_mac_suffix`, and mDNS publishes it besides — anyone who
can address the device can spell it. It is there so a single stray POST does not reboot a
device; what keeps other sites out is the `web_server:` `auth:` block and
[`web_origin_guard`](../web_origin_guard/README.md).

Each answers before it restarts, so the caller gets its answer. With an `mqtt_config`, a
removal of this device's Home Assistant entries that is going out gets up to five seconds to
finish first, and a factory reset with discovery on removes them while the broker is connected.
A factory reset does what
**Settings → Factory reset** on the display does, in the same order; the files it takes are
gone once the device is back, not when it answers. A rollback selects the
other app slot, checking the image while the request is still open — a slot that is not whole
is a `500` here rather than a device that comes back unchanged — and the firmware it boots gets
one monitored boot: if it fails before it marks itself good, the bootloader returns to this
one. `503` means there is nothing to roll back to, or that the device was too busy to take the
request (`Device busy`) and selected nothing. Forgetting the API key does what **Settings →
Forget HA** on the display does: it clears the key while the request is still open, closes every
native API connection open at the time, and restarts only once the key is gone. Home Assistant's
old key then stops connecting, and Home Assistant can add the device again — on a firmware with a
`provisioning:` block, within the window it opens after the boot. `500` means the API server did
not clear the key, and the device does not restart; `503`, that the device was too busy to take
the request and cleared nothing.

With a [`web_auth`](../web_auth/README.md), the web server's own credentials; without one
these routes are `404`:

| Method | Path | |
|---|---|---|
| GET | `/api/device/auth` | `{"username", "password_length", "is_default"}` — never the password |
| POST | `/api/device/auth` | `{"username", "password"}` replaces both; needs `Content-Type: application/json`, which no HTML form can send. Answers `200` for a pair it accepted, under the old credentials; the change itself happens on the next turn of the main loop, and the `GET` confirms it |

With a `dallas_scan_id`, the temperature slots; without one these routes are `404`:

| Method | Path | |
|---|---|---|
| GET | `/api/device/temperature-slots` | `{"max_slots", "reboot_required", "can_forget_all", "max_offset", "offset_step", "max_label_length", "slots": [{"slot", "name", "free", "listed", "address", "can_forget", "pending", "running_address", "offset", "label"}]}`: slots 1 up to the last one bound at boot, held in the saved table or holding an offset or a label, a free slot between them included. `free`, `address` and `can_forget` describe the saved table; `pending` marks a slot that differs from boot, and `running_address` is the ROM its sensor reads until the reboot. `address` is the ROM as a hex string, absent for a free slot and a listed sensor that is not a 1-Wire one. `offset` is the slot's offset in °C, in force already; absent on a listed slot. `label` is what the panel and the page show in place of `name`, `""` for none; absent on a listed slot. `max_label_length` (24) and the rows' `label` are there only with `dallas_scan`'s `storage: file`, which keeps labels. `can_forget_all` says whether a forget of every slot would change anything — a device, an offset or a label on an unlisted slot, and a table that can be written. `503` when the loop task does not take the read, or the answer does not fit the free memory (`Device is low on memory; try again`) |
| POST | `/api/device/temperature-slots/forget` | `{"slot": N}` empties that slot, `{"all": true}` every slot but the listed ones — what the panel's forget rows do, without the restart: the change is saved and applies after a reboot. `all` also clears every offset and label, at once; one slot keeps its own. Takes the system actions' confirmation; a request that would change nothing — a free or listed slot, or nothing to forget at all — is `409`; a table that cannot be written is `503`, a write that fails `500`; `503` too when the loop task does not take it |
| POST | `/api/device/temperature-slots/assign` | `{"slot": N, "address": "0x…"}` puts that device into slot N, applied after a reboot. A device already in another slot swaps with what slot N held; a new address takes slot N from its device, which takes the lowest free slot at the next boot if it is still on the bus. Same confirmation; an address that is not a thermometer ROM with a valid CRC is `400`, a listed slot or device, or a device already there, `409`, a table that cannot be written `503`, a write that fails `500`, a loop task that does not take it `503` |
| POST | `/api/device/temperature-slots/offset` | `{"slot": N, "offset": x}` sets slot N's offset, -5.0 to +5.0 °C, rounded to 0.1; `0` removes it. Saved and in force at once, with no confirmation and no reboot: the slot's reading is published again with it. A free slot takes one for the sensor that takes it later. A slot out of range or an offset that is not a number within the range is `400`, a listed slot `409`, a table that cannot be written or a slot file that did not load at boot `503`, a write that fails `500`, a loop task that does not take it `503` |
| POST | `/api/device/temperature-slots/label` | `{"slot": N, "label": "text"}` sets slot N's label, trimmed of the spaces at both ends; `""` clears it. At most 24 characters, well-formed UTF-8 with no control character, as a relay's label. Saved and shown at once, with no confirmation and no reboot; Home Assistant, Modbus, the rules and the thermostats keep `Temp N`. A free slot takes one for the sensor that takes it later. Without `storage: file` it is `404`; a slot out of range or a label the rules refuse is `400`, a listed slot `409`, a table that cannot be written or a slot file that did not load at boot `503`, a write that fails `500`, a loop task that does not take it `503` |

Slots are numbered from 1, as the `Temp N` sensors are. A forget or an assign answers
`{"success", "message", "reboot_required"}`; changes add up until a reboot applies them all, and
one that puts the table back as the device booted leaves nothing waiting. An offset answers
`{"success", "message", "offset"}`, the offset the slot now holds, and a label
`{"success", "message", "label"}`, the label as stored. A slot's reading is
not here: it is the state of the sensor of that `name` on `web_server`'s `/events`.

With a [`timezone_settings`](../timezone_settings/README.md), the clock and the timezone; without
one this route is `404`:

| Method | Path | |
|---|---|---|
| GET | `/api/device/time` | `{"time", "utc_offset", "dst", "clock_source", "follow_homeassistant", "zone_source", "zone", "posix", "default_zone"}`: `time` is the device's clock in UTC epoch seconds, `null` until a clock has set it; `utc_offset` the seconds east of UTC in effect then (local time is `time + utc_offset`), the standard offset while `time` is `null`; `dst` whether that offset is summer time. `clock_source` names the network clock that synced last, `homeassistant` or `sntp`, or `dashboard` when the time was set here since; it is `rtc` (the battery-backed clock) until one of them has set the time since boot, or once the RTC reads back another time than the one they set (writing it failed), and `null` until any clock has. `zone_source` is where the zone in effect comes from: `homeassistant`, `default` (the compiled `default_zone`, as written in the configuration, while following Home Assistant until it first sets the clock) or `manual` (the chosen one); a Home Assistant older than 2026.3 sends no zone, and the one in effect when it answers counts as its own. `zone` and `posix` are the chosen zone, kept while the device follows Home Assistant; `null` when none was ever chosen, and `zone` also when only `posix` was given. With an `ntp_servers`, `ntp` too: `{"servers", "fallback", "fallback_servers", "current", "last_sync"}`, the servers set here, whether the firmware's own (`fallback_servers`) are asked after them, the one being asked or that answered last (`null` with none to ask), and the last answer since boot, `{"time", "server"}` or `null`. Read on the loop task: `503` when it does not get to it |
| POST | `/api/device/time` | `{"follow_homeassistant": true}` follows Home Assistant, keeping the chosen zone, and asks Home Assistant for its zone at once; `{"follow_homeassistant": false, "zone": "Europe/Berlin", "posix": "CET-1CEST,M3.5.0,M10.5.0/3"}` chooses that zone and applies it at once; `{"follow_homeassistant": false}` applies the chosen zone. `posix`, with an optional `zone`, sent while the device follows Home Assistant is kept for later and not applied. Stored before applied, kept across reboots, no confirmation. `{"time": 1791369125}`, alone or beside the others, sets the device's clock to that UTC epoch at once and runs `timezone_settings`' `on_clock_set`, which writes the RTC in this repository's configs; `clock_source` is then `dashboard` until Home Assistant or SNTP sets the time, or the RTC reads back a time of its own. With an `ntp_servers`, `{"ntp": {"servers": ["ntp.example.com"], "fallback": true}}` sets the servers asked ahead of the firmware's own and whether those are asked, either key alone keeping the other; stored before it takes effect, and the first server is asked at once. Answers what `GET` would after it. Everything in the body is checked before anything changes: a body that is not JSON, a field of the wrong type (`time` not an integer, `ntp.servers` not a list of strings) or none of the keys is `400`; more than 3 servers, or one that is no host name or IPv4 address, is over 63 bytes or repeats another, is `422`; a `posix` the device cannot parse, a `posix` or `zone` over 63 bytes, a `zone` with a control character or without `posix`, not following with no zone chosen, and a `time` before 2019 or from 2100 on are `422`; a zone store that fails is `500` and changes nothing; an NTP store that fails is `500` too, with a zone sent beside it already applied; a clock that does not take the time is `500` as well, with a zone and servers sent beside it already applied; `503` when the loop task does not take it |

`posix` is what the device runs on; `zone` is only the name it was picked as, which the panel
shows. The dashboard sends both from its own table of zones.
`time` is for a device that has neither NTP nor Home Assistant to set its clock; either of them
sets it again when it answers.

With a [`virtual_inputs`](../virtual_inputs/README.md), the virtual inputs; without one these
routes are `404`:

| Method | Path | |
|---|---|---|
| GET | `/api/device/virtual-inputs` | `{"max_inputs", "max_delay", "can_save", "inputs": [{"slot", "object_id", "name", "label", "source", "on_delay", "off_delay", "state", "problem", "used_by": {"rules", "relays"}}], "sources": [{"object_id", "name", "label"}]}`: the slots in use, in slot order, and the inputs a slot may follow: the physical inputs and the On/Off MQTT subscriptions that run this boot. `object_id` (`virtual_input_N`) and `name` (`Virtual input N`) stay whatever the label; `label` is the `binary_sensor` entity settings' record, set through `/api/device/entity-settings`. Delays are whole seconds up to `max_delay` (86400). `state` is the one it had when read, `null` until its source reported; `problem` says why one is off whatever its source does, `""` while it follows it. `used_by` is what a delete stops: the names of the rules whose trigger or condition names it, built or not, and the relays bound to it, by label or name. `can_save` is false when a write would be `503` for want of storage or of a file that loaded. Read on the loop task: `503` when it does not get to it, or the answer does not fit the free memory (`Device is low on memory; try again`) |
| POST | `/api/device/virtual-inputs/save` | `{"slot": N, "source": "input_3", "on_delay": s, "off_delay": s}` sets up slot N or changes it, in force at once with its delays counted from the save; without `slot` it takes the lowest free one no rule and no relay's binding names, or the lowest free one when every free one is named. A delay left out is `0` on a new slot and kept on one in use. Answers `{"success", "message", "input"}`, the slot as it now stands. No confirmation. A slot out of range, a `source` that is neither a physical input nor an On/Off MQTT subscription that runs this boot (a virtual input, a relay, nothing) or a delay that is not a whole number of seconds up to 86400 is `400`, no free slot `409`, a partition that did not mount or a file that did not load at boot `503`, a write that fails `500`, a loop task that does not take it `503` |
| POST | `/api/device/virtual-inputs/delete` | `{"slot": N}` frees slot N: its binary sensor is hidden, its label dropped, and every relay bound to it loses that binding (Bind to: None) and stays as it is; a rule that names it stops until a virtual input is set up in that slot again. No confirmation. A slot out of range is `400`, a free one `409`, `503` and `500` as for a save |

A new slot and a deleted one make Home Assistant reconnect a moment later, to list it or drop it.

With a [`meter_settings`](../meter_settings/README.md), the meter's current transformers; without
one these routes are `404`:

| Method | Path | |
|---|---|---|
| GET | `/api/device/meter` | `{"phases": [{"phase", "turns", "phase_shift", "pga", "defaults": {"turns", "phase_shift", "pga"}, "stored", "applied"}], "limits": {"turns_max", "phase_shift_max"}, "can_save"}`: every phase of the meter with a current transformer, in phase order (`A`, `B`, `C`), as in force and, under `defaults`, as the YAML has it. `turns` may have a fraction, up to `turns_max` (100000); `phase_shift` is in degrees, and with the board's own phase (the factory calibration's, else the YAML's compensation) at most `phase_shift_max` either way (2.241 at 50 Hz); `pga` is `auto`, `1x`, `2x` or `4x`. `stored` says the user set something on the phase; `applied` is false while that record waits in `meter.json` without the chip running it (not taken at boot, or while the meter failed its setup), the values shown being what the chip runs. `can_save` is false when a write would be `503` for want of storage or of a file that loaded. Read on the loop task: `503` when it does not get to it |
| POST | `/api/device/meter/save` | `{"phase": "A", "turns": 2500, "phase_shift": 0.1, "pga": "4x"}`, any of the three fields, the rest kept; on a phase whose record the chip does not run (`applied: false`) the fields go over the values shown. Written to the chip and, once the chip took it, to `meter.json`, at once, with no confirmation. Answers what `GET` would after it. Anything but `200` leaves the record and the file as they were, except a `500` for a file that was not written: the chip then runs the change until the next reboot, unless a later save or reset succeeds and writes it. A body that is not JSON, a `phase` that is not `A`, `B` or `C` or has no transformer, no field, a field out of range (`null` included), or a setting the chip cannot run — a gain past 16 bits, a phase shift past what the chip can delay, a gain that leaves no room for the over-current threshold — is `400`; a meter that failed its setup, a write the chip did not read back (its setting is written again; if that does not read back either, the chip may hold part of each) or a file that was not written `500`; a partition that did not mount, a `meter.json` that is there but did not load whole at boot (it waits for a person to fix it and a reboot) or a loop task that does not take it `503` |
| POST | `/api/device/meter/reset` | `{"phase": "A"}` writes the phase's YAML values to the chip and, once the chip took them, drops what the user set from `meter.json`. Answers what `GET` would after it. A bad `phase` or one without a transformer is `400`; `400`, `500` and `503` otherwise as for a save |

With a `config_json` store (`entity_config`'s `switch` and `binary_sensor` types), the entity
settings too; without one these routes are `404`:

| Method | Path | |
|---|---|---|
| GET | `/api/device/entities` | per settings type, `[{"source_name", "name", "label"}]`: object id, name and label of every entity of that type that takes settings (an internal or a config one does not), the label empty when it has none; a virtual input's entry also carries `"virtual": true`, since it takes a label and no `inverted`. Read on the loop task, which owns the records — `503` when it does not get to it |
| GET | `/api/device/entity-settings?type=switch[&source_name=relay_1]` | the stored records of a type, or one of them. Read on the loop task, which owns the records — `503` when it does not get to it |
| POST | `/api/device/entity-settings` | `{"type", "source_name", "settings": {...}}` updates and applies a record; `{"type", "source_name", "action": "delete"}` removes it. A change of a relay's `inverted` while a running thermostat drives it is `409`, naming the thermostat. A type whose file was there at boot and did not load is `503`: a write would drop the records it holds. Needs `Content-Type: application/json`, as every route here that reads a body does |
| GET | `/api/device/entity-settings-meta` | the form fields of every settings type |

Both types take a `label`, which the panel and the page show in place of the entity's name: a
string of at most 24 characters (code points), valid UTF-8 with no control character, trimmed
of the spaces at both ends; empty clears it. The meta describes it as a `string` field with
`max_length: 24`. A bad one is the `400` `Failed to update settings record`, and an update that
leaves it out keeps it. The name, the object id and `web_server`'s routes do not change.

With an [`mqtt_config`](../mqtt_config/README.md), the MQTT client's settings; without one these
routes are `404`. Behaviour for a user: [doc/MQTT.md](../../doc/MQTT.md).

| Method | Path | |
|---|---|---|
| GET | `/api/device/mqtt` | the stored settings, never the password (`password_set` instead), the defaults for an empty `client_id` and `topic_prefix`, the client's `state` and `last_error`, what runs this boot (`running`), and whether a save applies now (`apply_now`), a change waits for a restart (`reboot_required`) and the Home Assistant entries are being removed (`discovery_cleanup`). Read on the loop task: `503` when it does not get to it |
| POST | `/api/device/mqtt` | a partial update of `enabled`, `broker`, `port`, `username`, `password` (`""` clears it), `client_id`, `topic_prefix` and `discovery`. The first enable in a boot connects at once, unless the client is held back after repeated crashes or the effective topic prefix differs from the one this boot started with; later changes wait for a restart, but for one that turns discovery off, turns MQTT off or moves to another broker or port while discovery runs: the Home Assistant entries are removed at once, or on the next connect (after a move to another broker, in this boot only), and discovery stays off until the restart. Answers `{"success", "message", "reboot_required", "started", "discovery_cleanup"}`; `400` with the rule a value breaks, `500` when flash refused it, `503` when the loop task did not take it. Needs `Content-Type: application/json` |

With an [`mqtt_subscriptions`](../mqtt_subscriptions/README.md), its slots; without one the
route is `404`.

| Method | Path | |
|---|---|---|
| GET | `/api/device/mqtt/subscriptions` | every slot, `1` to `max_slots`, as saved (an empty one has `topic: ""`), with `pending`, true when the next restart changes what it runs, the entity it runs as (`entity`, `null` when none) and its `status`: `state`, `value`, the start of the last message (`raw`), why it could not be read or why the slot does not run (`error`) and `age_s`. Also `max_slots`, `units`, `reserved_names`, `reboot_required`, `suspended` and `file_error`. Read on the loop task, the file again when its size or time changed: `503` when the loop does not get to it or the device is low on memory |
| POST | `/api/device/mqtt/subscriptions` | `{"slot", "enabled", "name", "topic", "kind", ...}` saves one slot, `{"slot", "action": "clear"}` empties it; saved slots apply after a restart. Answers `{"success", "message", "reboot_required"}`; `400` with the rule a value breaks, `503` when the storage is unavailable, the file is newer firmware's, the device is low on memory, or the loop task did not take it. Needs `Content-Type: application/json` |

## client/

`client/device` is the TypeScript client for these routes and `client/rest` the client for
`web_server`'s entity routes and the wire types of its `/events` stream; the dashboard
repository builds against them through its `firmware` link, so they change with the C++ they
mirror. Nothing in this repository builds or type-checks them. `client/device/timezones.ts`, the
zones the Date & Time screen offers with the POSIX string each is sent as, is generated by
`scripts/build-timezones.py`. `client/mock/virtualInputsMock.ts` answers the virtual input routes
for the dashboard's dev server, with the firmware's refusals and messages; it boots with slot 1
following `motion` with a 10 min off delay, the input the automation mock's "Comfort while someone
is home" rule follows. `client/mock/meterMock.ts` answers the meter routes the same way, over a
model of each phase's transformer from which it refuses what the chip would; `PM380_PHASES` is the
PM380's.

## Tests

`tests/components/web_device_dashboard/` drives the handler on the host through the
`web_server_base` stand-in: the URLs it claims, the route table and its method matrix, the body
accumulation and its 4 KiB cap, the JSON every route answers with, the confirmation the system
actions take, a factory reset wiping a stand-in storage and the preferences before it restarts,
the API key forgotten before the restart, through a stand-in for the call into ESPHome's API
server, and refused by a real server that was never set up, and the
temperature slots listed, forgotten and assigned and their offsets and labels set on a real
`dallas_scan` over the harness's 1-Wire bus, with `/status` reporting what waits, booted again to
see what the table kept, the time route over a real `timezone_settings` on a clock the cases
set and a real `ntp_servers`, every body it takes and refuses, and the virtual input routes over a real `virtual_inputs`
whose file sits in a directory, every body they take and refuse, and the MQTT routes over the
harness's `mqtt` stand-in, the system actions waiting for its Home Assistant cleanup and the
subscription slots over a directory of their own included. The meter routes are driven in
`tests/components/meter_settings/`, over a real `meter_settings` and a fake meter chip. Out of
reach there is the ESP-IDF half — the `Allow` header, URL
decoding, the reset reason and the IP lookups, the eFuse block, a live WiFi or Ethernet link, the
real reboot, the LittleFS format, and the rollback's reads and switch, which the tests stand
in for; the rule that decides is covered by [`firmware_rollback`](../firmware_rollback/README.md)'s
own suite. The MQTT client's own connection, NVS and the RTC memory are ESP-IDF only: the tests
stand in for them here, as [`mqtt_config`](../mqtt_config/README.md)'s own do.
