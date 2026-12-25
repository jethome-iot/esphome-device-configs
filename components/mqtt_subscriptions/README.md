# mqtt_subscriptions

Reads MQTT topics into entities. A fixed number of slots is set over the device API (the
dashboard's Settings → MQTT → Subscriptions); each enabled slot is one entity, a sensor (Number),
a binary sensor (On/Off) or a text sensor (Text), named after the slot and created when the
device starts. Slot changes apply after a reboot. Needs [`mqtt_config`](../mqtt_config/README.md)
and a filesystem storage. ESP32 only. How it behaves for a user: [doc/MQTT.md](../../doc/MQTT.md).
The example goes with the `mqtt:` and `mqtt_config:` blocks of the `mqtt_config` README.

```yaml
external_components:
  - source:
      type: git
      url: https://github.com/jethome-iot/esphome-device-configs
      ref: master
      path: components
    components: [filesystem_storage_abstract, littlefs_storage, mqtt_config, switch_hold, mqtt_subscriptions]

littlefs_storage:
  id: user_storage

web_server:
  version: 3
  sorting_groups:
    - id: group_mqtt
      name: "MQTT"
      sorting_weight: 37

mqtt_subscriptions:
  id: mqtt_subs
  storage: user_storage
  max_slots: 16
  web_server:
    sorting_group_id: group_mqtt
    sorting_weight: 1
```

## Options

| Option           | Default | Meaning |
| ---------------- | ------- | ------- |
| `id`             |         | The component, for lambdas                             |
| `storage`        | required | The filesystem storage the slots are saved on |
| `folder_path`    | `mqtt`  | One folder name below the storage. Not a folder another component keeps on the same storage (`automations`, `climate_hub`, `schedules`, `crash_report`, `config_json`) |
| `max_slots`      | `16`    | 1 to 16 |
| `units`          | 27 common units (`°C`, `%`, `W`, `kWh`, `ppm`, `µg/m³`, …) | What a Number slot may show: up to 32, each 1 to 16 bytes without a NUL, none twice |
| `web_server`     |         | The sorting group and weight of the slots' entities; slot N sorts at weight + N − 1. Needs `web_server` version 3 |
| `mqtt_config_id` | the one `mqtt_config` | The MQTT settings whose client it subscribes through |

Every slot takes a place in each of the sensor, binary sensor and text sensor tables, so
`max_slots` is what the firmware reserves.

## The file

The slots are `<storage>/<folder_path>/subscriptions.json`:

```json
{
  "version": 1,
  "slots": [
    {"slot": 1, "enabled": true, "name": "Outdoor temperature", "topic": "zigbee2mqtt/outdoor",
     "kind": "sensor", "json_path": "temperature", "unit": "°C", "decimals": 1,
     "payload_on": "ON", "payload_off": "OFF"}
  ]
}
```

- Only configured slots are listed. `kind` is `sensor`, `binary_sensor` or `text_sensor`.
- A file restored from a backup or written by hand is looked at every 30 seconds and read again
  once its size or its time (to the second) changed; one rewritten keeping both is seen at the
  next save or reboot. Its changes, like any other, apply after a reboot. A slot in it that
  breaks a rule does not run, and the device API says why. An entry that cannot be read as a
  slot at all (no slot number, one past `max_slots` or listed twice, a field of the wrong type, a
  string longer than a save takes) is dropped with a line in the log (past the first eight of one
  file, a count of the rest), and the next save leaves it out of the file.
- A file that is not valid is renamed to `subscriptions.json.bad` at boot or at the next save,
  and the slots start empty. One that cannot be renamed stays and refuses saves until it is
  moved or replaced; a boot that finds it runs no slot, while slots that ran when it broke go on
  until the reboot. One that could not be read just now (the storage, or too little
  memory left to read it) is left as it is: a save is refused and the next look tries again. At
  boot that means no slot runs; later, the slots that run go on until the reboot.
- A read of the slots looks at the file and reads it again only when its size or time changed, or
  when the last read did not finish. It
  is refused with a `503` when the device has too little internal memory left to answer, and so
  is a save that would leave too little to write the file anew.
- A file written by newer firmware is left as it is and saves are refused. A boot that finds it
  runs no slot; slots that ran when it appeared go on until the reboot.
- A factory reset formats the storage, so the slots go with it.

## Tests

`tests/components/mqtt_subscriptions/` covers the schema, the shared-folder check and codegen
from Python and, over the harness's `mqtt` stand-in and a directory in place of the storage, the
slot record and its rules, reading payloads, the entities each slot gets, subscribing once and
again on every reconnect as the client paces it, delivering, the crash guard, saving and
clearing through the device API, the file and its mishaps, and slots driving automations, a
relay's bound input and a virtual input's source. LittleFS and esp-mqtt are ESP-IDF only and out of the host's reach.
