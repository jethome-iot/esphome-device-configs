# MQTT

Both JXD devices carry an MQTT client. It stays idle until it is set up from the dashboard
(Settings → MQTT), and Home Assistant discovery stays off until it is turned on there. The
native ESPHome API keeps working alongside it either way.

## Setting it up

| Setting | Default | Notes |
| --- | --- | --- |
| Enabled | off | |
| Broker | none | A host name or an IPv4 address, without `mqtt://` and without a port |
| Port | `1883` | |
| Username | none | Up to 64 bytes |
| Password | none | Up to 128 bytes, only with a username. Never shown again once saved; it can be replaced or cleared |
| Client ID | `<node name>-<MAC>` | Empty means the default. Printable ASCII without spaces |
| Topic prefix | `<node name>` | Empty means the default, e.g. `jxd-r6-e1eth-lcd-5c8214`. No `+` or `#`, no leading `$`, no trailing `/` |
| Home Assistant discovery | off | See below |

The dashboard checks the same rules before it saves. The same settings are served at
`/api/device/mqtt` ([openapi.yaml](../components/web_device_dashboard/openapi.yaml)):

```bash
curl --digest -u admin:admin -H 'Content-Type: application/json' \
  -d '{"enabled": true, "broker": "192.168.1.10"}' http://<device>/api/device/mqtt
```

## When a change applies

- The first time MQTT is turned on after the device started, it connects at once, unless the
  effective topic prefix differs from the one the device started with, whether that save or an
  earlier one changed it: then it waits for a reboot.
- Every later change is saved and applies after the next reboot. The dashboard says so and
  offers **Reboot now**. Relays whose Start mode is Off switch off during a reboot, so check
  those first ([ENTITY_SETTINGS.md](ENTITY_SETTINGS.md)).
- Turning Home Assistant discovery off applies at once (see below); turning it on waits for a
  reboot.
- A broker that refuses the connection, or whose address fails at once, is tried again every 10
  seconds; one that does not answer, about every 20 seconds; a broker name that is not found,
  every 5 to 20 seconds. The status says why the client is not connected when the device can
  tell: the broker name was not found, the broker cannot be reached, the connection was lost, or
  the broker refused the protocol version, the client ID, the service, or the username and
  password.
- A firmware update keeps the settings, and so does a rollback, unless the newer firmware saved
  them in a form the older one cannot read: then MQTT stays off until they are saved again, and
  the Home Assistant entries the newer firmware announced stay on the broker.

## Topics

With the default prefix `jxd-r6-e1eth-lcd-5c8214`:

| Topic | What |
| --- | --- |
| `<prefix>/<domain>/<object id>/state` | Each entity's state, e.g. `jxd-r6-e1eth-lcd-5c8214/switch/relay_1/state` |
| `<prefix>/<domain>/<object id>/command` | Commands, for what can be commanded: Relay 1–6 and, on JetHome's builds, Check for updates |
| `<prefix>/status` | `online` while connected, `offline` otherwise (retained) |
| `<prefix>/mqtt_config/cleanup` | The device's own: while it removes its Home Assistant entries it publishes a token of its own here and waits for the broker to hand it back, which tells it the removals arrived. The broker has to let the device subscribe to its own topics; when it does not, the device logs a warning and sends it again every 10 seconds |

A relay that a running thermostat drives refuses a command that would move it: the device log
names the thermostat and the state topic gets the state the relay kept
([CLIMATE.md](CLIMATE.md#a-running-thermostats-relays)). The thermostats and the virtual inputs
are not on MQTT yet ([#146](https://github.com/jethome-iot/esphome-device-configs/issues/146)).

The temperature probes (`Temp N`) publish like any other sensor. There is no log topic and no
`esphome/discover`. The client connects with a clean session, so the broker keeps no
subscriptions of this device between connections. A message over 2 KiB on a topic the device
subscribes to is dropped unread; only the device's log says so
([#373](https://github.com/jethome-iot/esphome-device-configs/issues/373)). So is a message that
arrives while the device has no memory left to take it: the log counts it as a dropped inbound
event, and the device carries on
([#456](https://github.com/jethome-iot/esphome-device-configs/issues/456)).

## Kept off MQTT

Firmware update, Firmware channel, Allow uploads from ESPHome, Network mode, and the Modbus
address, baud rate, parity and stop bits are never on MQTT: no state, no command, no discovery.
They cut the device off its network or its field bus, or install firmware. The dashboard, the display and the native API
still have them.

## Home Assistant discovery

Off by default: Home Assistant sees the device through the native API only. Turned on, Home
Assistant also gets the device's entities over MQTT, with MAC-based unique ids and the status
topic as their availability, so each entity shows up a second time.

Turning discovery off removes this device's entries from the broker at once; if the broker
cannot be reached at that moment, they go the next time it connects. A reboot from the dashboard
or the display gives a removal that is going out up to five seconds to finish. An unreachable
broker keeps them in these cases:

- after a broker or port change, the old broker keeps them;
- after MQTT is turned off: the save says so, and turning MQTT on again later with discovery off
  removes them;
- after a factory reset made while the broker was unreachable: Home Assistant keeps the
  entities as unavailable until they are deleted there or on the broker.

The removal covers the entities the device has in the boot it runs in: a temperature probe whose
slot was forgotten since the entries were announced keeps its entry until it is deleted in Home
Assistant or on the broker.

## Subscriptions

Settings → MQTT → Subscriptions turns MQTT topics into entities of the device: up to 16
subscriptions, each reading one topic into one entity.

| Field | Notes |
| --- | --- |
| Enabled | A disabled subscription keeps its settings and has no entity |
| Name | The entity's name, up to 32 bytes, without `/`. See "Names" below |
| Topic | One exact topic, up to 128 bytes. No `+` or `#` |
| Kind | Number, On/Off or Text |
| JSON path | Optional: where the value sits in a JSON message, up to 6 keys separated by `.`, e.g. `temperature` or `sensors.0.value`; a number picks an element of a list |
| Unit, Decimals | Number only: a unit from the list the firmware offers, and 0 to 4 decimals (1 by default) |
| Payload on, Payload off | On/Off only: the texts meaning On and Off, `ON` and `OFF` by default, compared ignoring the case of Latin letters, up to 32 bytes each |

How a message is read:

- **Number**: a number, also one sent as text. `null`, `none`, `nan`, `unknown` and
  `unavailable` (any case) leave the value unknown, as does an empty message. A `true` or
  `false` at the JSON path reads as 1 or 0; a whole message of `true` is not a number.
- **On/Off**: a whole message is compared as sent with Payload on, then Payload off, and only
  then, without the whitespace around it, with the two again; a value at the JSON path is
  compared as it is. Failing both, a JSON `true` is On and `false` is Off.
  zigbee2mqtt reports a closed door as `"contact": true`, so for "open is On" set Payload on to
  `false` and Payload off to `true`.
- **Text**: the value as sent, a JSON object or list as JSON, cut to 255 bytes. A whole message
  loses the whitespace around it.
- An empty message, such as a cleared retained one, leaves a Number or On/Off value unknown and
  a Text value empty.
- A message over 2 KiB is not read: the device drops it before any subscription sees it, so the
  value stays as it was and only the device's log says why
  ([#373](https://github.com/jethome-iot/esphome-device-configs/issues/373)).

The dashboard shows each subscription's value, the start of its last message, and why the
message could not be read when it could not: not JSON, the key is not there, not a number,
neither On nor Off, or not UTF-8. One the device has too little memory free to read is left
unread, and the value stays as it was. The same subscriptions are served at
`/api/device/mqtt/subscriptions` ([openapi.yaml](../components/web_device_dashboard/openapi.yaml)),
where each is a numbered slot:

```bash
curl --digest -u admin:admin -H 'Content-Type: application/json' \
  -d '{"slot": 1, "enabled": true, "name": "Outdoor temperature", "topic": "zigbee2mqtt/outdoor",
       "kind": "sensor", "json_path": "temperature", "unit": "°C"}' \
  http://<device>/api/device/mqtt/subscriptions
```

### Names

The entity's id comes from its name: Latin letters, lowered, digits, `-` and `_` stay, a space
and everything else become `_`.
Two names giving the same id cannot be used together, so names that differ only in case, or two
Cyrillic names of the same length, clash with each other; adding a Latin letter or a digit tells them apart. A subscription cannot
take the id of another subscription, of another entity of the same kind on the device, of a
temperature probe or of a virtual input: `Temp 1` … `Temp 16` are kept for Number subscriptions
even while fewer probes are attached, and `Virtual input 1` … `Virtual input 16` for On/Off ones
even while no virtual input is set up.

Renaming a subscription so that its id changes makes a new entity: Home Assistant and the
automations that used the old one lose it, and so do a relay bound to it and a virtual input
following it, until they are pointed at the new name. A rename that keeps the id, such as one in
letter case only, keeps them.

A Number subscription cannot be a thermostat's sensor: a value the broker keeps comes back after
every reconnect as though it were a new reading ([#447](https://github.com/jethome-iot/esphome-device-configs/issues/447)).

### When it applies

- A saved subscription applies after the next reboot, through the same **Reboot now**. A change
  to a subscription that stays disabled needs none.
- Subscriptions that are enabled have their entities whether MQTT is on or not. Turning MQTT on
  starts them reading without a reboot when MQTT starts at once; with a changed topic prefix,
  while MQTT is held back after repeated crashes, or while the subscriptions are suspended after
  crashes, they start after a reboot.
- The subscriptions are kept in `/littlefs/mqtt/subscriptions.json`, so a backup carries them
  and a factory reset clears them. A file restored or uploaded there applies after a reboot as
  well.

### The entities

- They sit in the MQTT group on the Entities page and reach Home Assistant through the native
  API. They are never published back over MQTT.
- In automations a Number subscription works as a sensor in its own unit and an On/Off
  subscription as an input ([AUTOMATIONS.md](AUTOMATIONS.md)). An On/Off subscription can also be a relay's Bound
  input or a virtual input's Source ([ENTITY_SETTINGS.md](ENTITY_SETTINGS.md)): then whoever can
  publish to that topic switches the relay.
- The first value an On/Off subscription gets after a start, usually the retained message, and
  the first after a message that left it unknown (one it could not read, an empty one, a JSON
  null) set its state without counting as a press or a release. A Follow binding takes them all
  the same, and while the subscription is unknown, or MQTT is down, the relay stays as it is
  (a flip of its `Inverted` can re-report the last level: [ENTITY_SETTINGS.md](ENTITY_SETTINGS.md)).
  The same value again after a reconnect is no change, so a relay switched by hand meanwhile
  stays as it was switched, as it would for a board input.
- A value stays until the next message: it does not expire when the publisher or the broker
  falls silent, and rules and bindings go on with it.

### Topics and large messages

- Exact topics only, at QoS 0. The client connects with a clean session, so what is published
  while the device is offline is lost, except the retained message, which arrives on every
  connect.
- After each connect the device subscribes again as fast as it has room for the retained
  messages coming back, so the retained values of all 16 arrive whole.
- Pick topics that carry small messages, 2 KiB at most; not `zigbee2mqtt/bridge/…`, camera
  snapshots or `frigate/…`.

## Security

- The device side has no access control of its own: anyone who can log in to the web server
  can point the device at another broker. Change the factory `admin` / `admin` login
  ([web_auth](../components/web_auth/README.md)). A web page open in a browser on the same
  network can reach the device through DNS rebinding, which
  [#107](https://github.com/jethome-iot/esphome-device-configs/issues/107) is about.
- Anyone who can publish to the broker can switch the relays and set what the subscriptions
  show. A retained command runs again on every connection and overrides the relay's Start mode.
- No TLS: credentials and messages cross the network in the clear.

## Factory reset

A factory reset erases the MQTT settings, and the device starts with MQTT off. With discovery on
and the broker reachable, the device removes its Home Assistant entries first. The retained state
topics and the `offline` on the status topic stay on the broker; without discovery entries Home
Assistant ignores them.

## A broker that stops reading

A broker that accepts the connection but no longer reads from it gets a new connection from the
device every 20 to 25 seconds: the device gives up on one it could not write to for 10 seconds and
connects again 10 seconds later. Each connection it gives up on keeps no memory on the device
([#378](https://github.com/jethome-iot/esphome-device-configs/issues/378)).

The device closes every MQTT connection with a reset, so the broker may publish its last will at
any close: `offline` on `<prefix>/status`, which is what the status topic says once the device is
gone anyway. The broker's end of a connection the device gave up on stays open until the broker
reads again or its own keepalive runs out.

## Repeated crashes

If the device crashes twice in a row, each time after MQTT connected and before a connection
lasted a minute, it starts with the subscriptions suspended: their entities stay, but nothing is
subscribed, and the dashboard says so. At three crashes MQTT itself is held back. Either way the status says so and **Reboot now** tries again. A
connection that lasts a minute resets the count.
