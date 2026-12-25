# web_automation_editor

The JSON/REST API of the `automations` component, served on the device's own web server under
`/automation-editor/api/`. List, read, create, update, delete, run and export the rules, discover
the entities a rule may name, and read what the editor may offer — everything a browser editor
does, and everything `curl` can do without one. ESP-IDF only.

```yaml
external_components:
  - source:
      type: git
      url: https://github.com/jethome-iot/esphome-device-configs
      ref: master
      path: components
    components: [filesystem_storage_abstract, littlefs_storage, case_fold, automations, loop_job, switch_hold, web_origin_guard, chunk_writer, web_automation_editor]

web_server:
  port: 80

littlefs_storage:
  id: user_storage

automations:
  storage: user_storage

web_automation_editor:
```

With `web_server`, the loop task needs `esp32: framework: advanced: loop_task_stack_size:
12288`, as [automations](../automations/README.md) says; the build warns below it.

## Options

| Option           | Default              | Meaning                                                                  |
| ---------------- | -------------------- | ------------------------------------------------------------------------ |
| `automations_id` | the only `automations` | The engine to edit                                                     |
| `url_prefix`     | `/automation-editor` | The routes live at `<url_prefix>/api/`. A dashboard bakes this in at build time, so changing it needs the client rebuilt |

The handler registers on the shared `web_server_base`, so it answers on the same port as
`web_server` and behind its `auth:` credentials. Those credentials come from the `web_server:`
block and from nowhere else: with no `web_server:`, or no `auth:` in it, anything that can reach
the port can rewrite every rule and reboot the device. The configs in this repository set them,
and [`web_auth`](../web_auth/README.md) lets the device replace the pair. Credentials alone do
not settle it: a browser attaches them to whatever a page on another site makes it fetch, so
every route here is also behind [`web_origin_guard`](../web_origin_guard/README.md), which
answers `403` to a request whose `Host` does not name the device or whose `Origin` is not that
`Host`. Clients that send no `Origin` and reach the device by its IP, its name or a name under
it, `curl` among them, are unaffected.

## REST

Routes match on the exact URL path under `<url_prefix>/api/`, and each answers the one method
below: anything else is `405` with an `Allow` header.

Every route that touches the rules, and `entities` for the thermostats, reads and writes them on
the loop task, which owns them, and answers `503 Service Unavailable` when the loop does not get to
it within five seconds. Nothing was read or written then, and the call can
simply be made again. A `get` whose answer did not fit the free memory is `503` too, `Device is
low on memory; try again`, and so is a `save` whose body, or the parse of it, did not fit.

The rule list, a rule, the export and a refusal go out 512 bytes at a time, so none of them needs
a block of memory its own size, however many rules there are. `list` and `export` read the rule ids, then the rules a few at a time, so neither
holds all of them in memory at once either. A loop task that does not take the ids is `503`; once
they are read the answer is `200`, and a loop task that stops taking the reads, or a part that does
not fit the free memory, ends it short of valid JSON, the first part included, and the call can be
made again.

| Method | Path | |
|---|---|---|
| GET | `list` | `{"automations": [{"id", "name", "enabled", "trigger_count", "action_count", "else_action_count", "mode", "built", "build_error", "running", "last_run_s"}, ...], "not_loaded": ["<file>", ...]}`; `built` is false for a rule on the device that cannot be built, and `build_error` says why (`Action 1: thermostat "attic" not found`), `""` when it runs. `running` is true while a run is under way; `last_run_s` is the seconds since a run that played an action last started, from a trigger or from `run`, `null` when none has since boot. `not_loaded` names the files the boot left on flash, for lack of memory or because their rule is past the engine's limits, less those deleted or moved out of the folder since, `[]` when none: their rules do not run, and an add or a rename is refused while any waits for memory |
| GET | `get?id=` | One rule, in the file format of [automations](../automations/README.md#a-rule) |
| POST | `save` | A rule as a JSON body; `id` absent or `0` creates, an existing `id` replaces that rule, renamed or not. Answers `{"success": true, "message", "id"}` on create, `{"success": true, "message", "persisted"}` on update: `persisted` is false, and the message says the rule comes back under its old name at the next boot, when a rename left its old file neither removed nor blanked |
| POST | `delete?id=` | Removes the rule and its file. Answers `{"success": true, "message", "persisted"}`; `persisted` is false, and the message says the rule comes back at the next boot, when its file could be neither removed nor blanked. `Failed to delete automation` when the engine refuses |
| POST | `run?id=` | Plays the rule's actions now, skipping its triggers and its condition, enabled or not; a rule with a `condition` trigger plays the branch its condition gives now. Answers `{"success": true, "message": "Automation started"}` once the run has started; `409` when it cannot |
| GET | `export` | `{"version": 1, "automations": [...], "not_loaded": [...]}`, every rule as `get` returns it — the backup file a client re-imports rule by rule through `save`, with each `id` dropped so the rules are created; `save` takes them up to 32 rules, so a device that kept more exports more than it takes back. A rule the boot left on flash, for lack of memory or past the limits, is not in it: its file stays on the device, and `not_loaded` names it as the list does |
| GET | `entities` | `{"binary_sensors", "sensors", "switches"}`, each `[{"object_id", "name"}, ...]`, sensors with `"unit"`; internal entities and config switches are left out. `"climates"`: the thermostats, `[{"id", "name", "presets": [{"key", "name"}, ...]}, ...]`, by the id and keys a climate action names; empty on a firmware without them |
| GET | `schema` | The trigger, condition and action types and subtypes and the cron presets the engine parses, for an editor's menus, and `name_max_length`, the most characters a rule's name may have. The `climate` action only on a firmware with thermostats (`climate_hub`) |
| POST | `reboot` | Answers, then `App.safe_reboot()` |
| GET | `ping` | `{"status": "ok"}` |

`save` reads a raw JSON body, so it needs a `Content-Type` that is not a form:
`application/json`. A form-encoded body is parsed into fields by the server and answered
`Empty request body`; a body over 16 KiB, the engine's own ceiling on a rule file, is `413`. A
name another rule already owns — names collide by the file name they spell before it is cut to
fit, so `Porch light` and `porch-LIGHT` are one, and so are `Свет` and `СВЕТ` — is refused with the
reason, and so is a name with a control character in it, a rule that names something the device
does not have, an entity, a thermostat or a preset key: `Action 1: thermostat "attic" not found`,
and one with a `condition` trigger and no condition: `Trigger 1: no condition to watch`. A name is
at most 48 characters, counted as characters, not bytes; a longer one is `400` with
`Name is longer than 48 characters`, checked on the parsed body before anything else. A rule past
the engine's limits, 64 triggers, 128 actions and 128 else actions, 64 conditions, is `400` with the
one it passes, `More than 64 triggers`, counted on the parsed body before the rule is built. A string
longer than its key takes, an object id past 127 bytes, a thermostat id or a preset key past 48, an
enum word past its enum's longest, or a value there that is not a string, is `400` with the reason,
`"object_id" is longer than 127 bytes`, before anything copies it. A rule an
older firmware saved with a longer name has it cut to 48 characters at boot; an import of an export
taken before that is refused until the name is shortened. A reason quotes a name whole, and a
thermostat id or a preset key up to its first 64 bytes, ending it with `…` when it was longer. A
save that would leave the device too little memory is `507` with `Not enough free memory on the
device to save this rule`, and so is one whose lists no block of the memory holds together, or
that the free memory cannot read; an update that holds no more than the rule it replaces takes no
room, but still needs that block and that memory. An
add while files the boot left for lack of memory wait on flash (`not_loaded` in the list names
them with the files past the limits, which do not wait but count toward the 32 rules),
or an update that renames the rule to another file, which the next boot could leave on flash in its
place, is `507` too, with `N saved rules were not loaded for lack of memory; delete them, or make
room and restart, before adding or renaming a rule` (`1 saved rule was not loaded …; delete it, …`
for one): the automations README says how to drop such a file over the file API, which takes no
restart. An add once the device has 32 rules, the files past the limits counted, is `507` with
`This device allows 32 automations; delete one to add another`; deleting such a file frees a place
as a rule does. A save whose file the flash refuses, or whose document the memory cannot hold, is
`500` with `The automation's file could not be written`, and changes nothing: the rule is written
before it is put in place, as a thermostat or a schedule is. The engine's other refusals (a file
the loader had refused under that name, a call from inside a running rule) come back as
`Failed to create automation` / `Failed to update automation`.

`run` is the editor's Run now. The run starts with no trigger state, so a `follow` has none to
copy unless a trigger arrives while it plays; a rule with a `condition` trigger carries the
result its condition gives now, as the trigger does. The rule's mode decides as it does for a
trigger: `restart` starts over, `parallel` adds a copy,
and `single` refuses while a run is under way — `409` with `Automation is already running`
(`Automation is already running 8 copies` for a `parallel` rule at its limit). A rule that is
not built cannot run: `409` with `Automation cannot run: ` and its `build_error`.

Every failure is `{"success": false, "error"}`: `400` for a bad request (an `id` that is missing
or not a plain non-zero number included), `404` for an `id` no
rule has (`get`, `delete`, `run`, and a `save` carrying one), `405` for the wrong method, `409`
for a `run` the rule cannot start, `413` for an oversized body, `500` for a save whose file could
not be written, `507` for a save the device has no memory for, an add past 32 rules, or an add or a
rename while files wait on flash. The same contract,
machine-readable: [openapi.yaml](openapi.yaml) (OpenAPI 3.1).

A firmware with an `auth:` block wants the credentials on every one of these; `--digest -u`
covers what the configs in this repository build.

```sh
A='--digest -u admin:admin'
curl $A 'http://<device>/automation-editor/api/list'
curl -X POST $A 'http://<device>/automation-editor/api/save' -H 'Content-Type: application/json' \
  --data-binary @porch-light.json
curl -X POST $A 'http://<device>/automation-editor/api/delete?id=3' -d ''
curl -X POST $A 'http://<device>/automation-editor/api/run?id=3' -d ''
curl $A 'http://<device>/automation-editor/api/export' > automations.json
```

A POST without a body needs `-d ''`: `curl` then sends the `Content-Length: 0` that
ESP-IDF's server insists on (`411` without it), as a browser's `fetch` does on its own.

## client/

`client/automationApi.ts` is the TypeScript client for these routes, `client/types.ts` the wire
types, `client/cron.ts` and `client/naming.ts` what an editor needs to predict the device (how a
cron expression comes back re-serialized, which names collide), and
`client/mock/automationMock.ts` a dependency-free in-memory implementation of the same routes
for a dev server or unit tests. They are the contract a browser client codes against and they
live here so they change with the C++ that they mirror. Nothing in this repository builds or
type-checks them yet.

## Testing

`python tests/run.py web_automation_editor` builds the handler for the ESPHome `host` platform
over the real engine, a directory standing in for the flash and the harness's `web_server_base`
stand-in, and drives every route through it; the cases are in
`tests/components/web_automation_editor/`. `python tests/run.py automations_no_climate` does
the same on a firmware without `climate_hub`. See [doc/TESTING.md](../../doc/TESTING.md).
