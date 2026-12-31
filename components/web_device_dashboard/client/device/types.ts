// Wire contract of the JetHome device API under /api/device, as the dashboard knows it:
// device identity and status, network, MQTT, and per-entity settings. A firmware
// implements a subset — this one's is openapi.yaml. The app reaches these via the @da alias.

// --- Device identity / runtime status ---

/** What jethome_board_info read from the EEPROM, verbatim, plus the chip's own eFuses. Only
 *  `valid` is present when the header failed its checks. */
export interface BoardInfo {
  valid: boolean
  header_version?: number
  boardname?: string
  boardversion?: string
  /** v4 headers only; a v3 header keeps the device serial here and it goes to `serial_number`. */
  board_serial?: string
  usid?: string
  /** The chip's factory MAC as the factory wrote it, `AA:BB:CC:DD:EE:FF`. */
  cpuid?: string
  /** The chip's custom MAC as the factory wrote it, `AABBCCDDEEFF`. */
  mac?: string
  timestamp?: number
  /** 0 on a board that was never signed; otherwise `signature` is the factory signature, hex. */
  signature_version?: number
  signature?: string
  /** The `device.id` record, the product's identity; null on a board without one. */
  identity?: {
    model: string
    serial: string
    hw_revision: string
  } | null
  /** The chip's eFuses, in the two formats above. Null when the eFuse could not be read. */
  efuse?: { factory_mac: string | null; custom_mac: string | null }
}

export interface DeviceInfo {
  /** Device serial: from the signed `device.id` record, or from the EEPROM header on a
   *  board that predates it, where production put the device serial by convention. */
  serial_number?: string
  /** Effective display name — the override if set, else the compiled `friendly_name`.
   *  The same string HA and MQTT discovery announce. */
  name: string
  /** The compiled `friendly_name`, i.e. what `name` falls back to. Present only
   *  when the firmware stores a device-name override, so its presence is also what
   *  tells the dashboard the name is editable. */
  default_name?: string
  base_mac_address: string
  mac_address?: string
  /** Product model from the signed `device.id` record. */
  device_model?: string
  /** Product hardware revision from `device.id`, alongside `device_model`. */
  hw_revision?: string
  /** The CPU board's EEPROM identity; absent when the firmware has no jethome_board_info wired
   *  in. */
  board?: BoardInfo
  version?: string
  compilation_time?: string
  /** Ordered object_ids the firmware marks as important for the Overview
   *  ("featured"). Device-declared via the web_device_api `overview_group:` option
   *  (a groups reference); the backend resolves the group's members to object_ids
   *  at request time. The Overview renders them regardless of entity_category. If
   *  absent/empty the Overview shows nothing featured — there is no client-side
   *  heuristic fallback. Ids are object_ids (name slugs), the same key
   *  /api/entities uses — NOT the ESPHome config id:. */
  featured_entities?: string[]
  /** Device-declared Entities-screen cards, in the order the screen renders them.
   *  Declared via the web_device_api `cards:` option. Entities no card claims fall
   *  through to the dashboard's built-in auto-categorization; a device that
   *  declares no cards is categorized entirely by it. */
  cards?: DeviceCard[]
  /** object_ids the Entities screen must not show at all, resolved by the backend
   *  from every `hide:` predicate's `entities:` + `groups:`. Hiding is applied
   *  before any card distribution, so a hidden entity reaches neither a declared
   *  card nor the auto-categorized ones. It only affects the Entities screen —
   *  other screens (e.g. the Overview Network card) still address these entities
   *  by object_id. */
  hidden_members?: string[]
  /** Predicate half of `hide:` — one entry per declared `hide:` item that carries a
   *  `filter:`. An entity is hidden when it matches ANY entry (the entries are a
   *  union; axes WITHIN an entry are an AND, see CardFilter). Evaluated
   *  client-side, so entities created at runtime are hidden too. */
  hidden_filters?: CardFilter[]
  /** object_ids whose control must be confirmed before the dashboard issues its
   *  command, resolved by the backend from every `confirm:` predicate's `entities:`
   *  + `groups:`. It gates the command, not the display: the row renders as usual,
   *  but the first interaction only arms a `Confirm` step, and the command
   *  reports itself in a toast once the device answers.
   *
   *  Applies wherever the dashboard renders its shared control widget — a button
   *  press, a switch toggle, a select change. Two controls draw themselves and
   *  call the API directly, so a rule naming them has no effect: the Entities
   *  screen's own thermostat block, and the firmware-type dropdown in Settings. */
  confirm_members?: string[]
  /** Predicate half of `confirm:` — one entry per declared `confirm:` item that
   *  carries a `filter:`. An entity is gated when it matches ANY entry (the entries
   *  are a union; axes WITHIN an entry are an AND, see CardFilter). Evaluated
   *  client-side, so entities created at runtime are gated too. */
  confirm_filters?: CardFilter[]
  /** The device's `groups:` that declare an `icon:`, in declaration order. Their
   *  members inherit that icon for their row (see DeviceGroup). Groups without an
   *  icon are not carried — they have nothing a row can read. Absent when no group
   *  declares one. */
  groups?: DeviceGroup[]
}

// --- Device-declared Entities-screen cards ---

/** The icon vocabulary a device may name in `cards: - icon:`. Material Design Icon
 *  names — the same vocabulary ESPHome entities and Home Assistant already use, so
 *  a config author writes the name they know rather than a dashboard-private one.
 *  The dashboard draws its own glyph for each (see CARD_GLYPH); it does not ship
 *  MDI artwork, which is filled where the dashboard's icon set is stroked.
 *
 *  This array is the single source of truth for the vocabulary: web_device_api's
 *  __init__.py parses it at codegen time to validate `icon:` (an unknown name fails
 *  `esphome compile`), and the dashboard maps it with an exhaustive Record keyed by
 *  CardIcon (a name with no glyph fails `vue-tsc`). Add a name here first. */
export const CARD_ICONS = [
  'mdi:sine-wave',
  'mdi:current-ac',
  'mdi:flash',
  'mdi:angle-acute',
  'mdi:gauge',
  'mdi:counter',
  'mdi:thermometer',
  'mdi:water-percent',
  'mdi:tune',
  'mdi:cog',
  'mdi:toggle-switch',
  'mdi:electric-switch',
  'mdi:power-plug',
  'mdi:gesture-tap-button',
  'mdi:login',
  'mdi:chart-line',
  'mdi:lightbulb',
  'mdi:fan',
  'mdi:lock',
  'mdi:lan-connect',
  'mdi:wifi',
  'mdi:clock-outline',
  'mdi:harddisk',
  'mdi:bell',
  'mdi:tag',
  'mdi:information-outline',
  'mdi:alert'
] as const

export type CardIcon = (typeof CARD_ICONS)[number]

/** Membership predicate for a card (or for a `hide:` / `confirm:` entry). An entity matches when
 *  it satisfies EVERY specified axis; within one axis, being in the listed set is
 *  enough. Applied client-side against the live entity store, so a predicate card
 *  tracks entities that appear at runtime.
 *
 *  The axis order also drives row order inside a card: members are grouped by which
 *  `device_classes` entry they matched, then by `domains`, then by `categories`,
 *  and within a group they keep the order /api/entities returned them in.
 *
 *  Note `device_classes` only ever matches sensor / binary_sensor / event — those
 *  are the only domains whose REST payload carries a device_class. */
export interface CardFilter {
  /** ESPHome domains: sensor, binary_sensor, switch, number, select, button, … */
  domains?: string[]
  /** device_class names: voltage, current, power, reactive_power, energy, … */
  device_classes?: string[]
  /** entity_category: 0 = NONE, 1 = CONFIG, 2 = DIAGNOSTIC. */
  categories?: number[]
}

/** One device-declared card on the Entities screen (see DeviceInfo.cards).
 *
 *  Cards are rendered in declaration order and claim entities in that same order:
 *  the first card an entity matches takes it, and no later card — nor the built-in
 *  auto-categorization — sees it again. Rows within a card run `members` (the
 *  explicit `entities:` then whole `groups:`, de-duplicated, in declaration order)
 *  followed by whatever `filter` matched. A card that ends up with no rows is not
 *  rendered. */
export interface DeviceCard {
  /** Stable identity for the card (the dashboard's list key) — a slug of the title,
   *  suffixed if two titles slug alike. */
  key: string
  /** Card heading. */
  title: string
  /** Optional icon (see CARD_ICONS). */
  icon?: CardIcon
  /** Explicit member object_ids — name slugs, the key /api/entities uses, NOT the
   *  ESPHome config `id:`. Resolved by the backend from the card's `entities:` and
   *  `groups:` at request time, so runtime members of a referenced group (e.g.
   *  Dallas probes) are included. Empty for a pure `filter` card. */
  members: string[]
  /** Optional predicate membership, unioned with `members`. */
  filter?: CardFilter
}

/** One `groups:` group that declares an `icon:` (see DeviceInfo.groups).
 *
 *  It exists on the wire for one reason: a row whose entity carries no device_class
 *  and no `icon:` of its own — every relay and every digital input on a controller —
 *  would otherwise fall through to its domain glyph, drawing a whole card of
 *  identical pictures. The group says what those entities are.
 *
 *  Resolution for a row: device_class → the entity's own `icon:` → this group icon →
 *  unit → domain. An entity in several icon-bearing groups takes the FIRST declared
 *  one, which is what keeps a broad group (an `overview_group:` holding relays AND
 *  inputs) from overriding the specific ones — leave the broad group's icon unset
 *  and it is not on the wire at all. */
export interface DeviceGroup {
  /** The group's `name:`, for identification only — rows are matched by member id. */
  name: string
  /** The icon its members inherit (see CARD_ICONS). Validated by web_device_api at
   *  compile time; the fork's `groups` component itself accepts any MDI name. */
  icon: CardIcon
  /** Member object_ids — name slugs, the key /api/entities uses, NOT the ESPHome
   *  config `id:`. Resolved at request time, so a group's runtime members (e.g.
   *  Dallas probes) are included. */
  members: string[]
}

/** Which group of saved-but-unapplied settings is waiting for a restart. */
export type RebootReason = 'network' | 'wifi' | 'mqtt' | 'auth' | 'api' | 'temperature_slots'

export interface DeviceStatus {
  /** An API client is connected. Absent — not false — on a build with no API server. */
  ha_connected?: boolean
  uptime_s: number
  reset_reason: string
  connection_type: 'wifi' | 'ethernet' | 'none'
  ip_address: string | null
  rssi: number | null
  /** A saved change waits for a restart, or MQTT or its subscriptions are held back and a
   *  restart retries them; `reboot_reasons` names what. Modbus and Network mode, which also
   *  apply on restart, are not tracked. */
  reboot_required: boolean
  /** Omitted when nothing is waiting. This firmware names `temperature_slots` and `mqtt`. */
  reboot_reasons?: RebootReason[]
  /** The MQTT client as it runs this boot. Absent on a build without MQTT. */
  mqtt?: MqttLiveStatus
  /** `available` = the API can be turned off here. No `connected`: see ha_connected. */
  api?: {
    available: boolean
    enabled: boolean
  }
}

/** Envelope every mutating route answers with. */
export interface MutationResponse {
  success: boolean
  message?: string
  /** Set by a route whose change can wait for a restart: /temperature-slots/forget and
   *  /assign, and POST /mqtt and /mqtt/subscriptions. */
  reboot_required?: boolean
}

/** POST /name — set the display name, or clear the override with `reset: true`. A union,
 *  because the device rejects both `{}` and `{ reset: false }`.
 *  Trimmed, printable ASCII, 1..32 chars; the compiled name clears the override. */
export type DeviceNameUpdate = { name: string; reset?: false } | { reset: true; name?: never }

/** Body required by the confirm-gated system actions (reboot/rollback/factory-reset/
 *  forget-api-key).
 *  `confirm_token` is the last three octets of `DeviceInfo.base_mac_address`, e.g.
 *  `"DD:EE:FF"` — matched in either case. NOT `mac_address`, which on a build with Ethernet
 *  is a different MAC. A wrong or missing one is `403`, a body without
 *  `confirm: true` is `400`. It is a guard against a stray POST, not an authorization
 *  scheme: whatever reaches the port and can read /info can send it. */
export interface ConfirmPayload {
  confirm: true
  confirm_token: string
}

// --- Capabilities ---

/** The mount the Files screen browses and a factory reset wipes. What it is, not how full
 *  it is: for live usage call `info` on the file API at `Capabilities.files.url_prefix`. */
export interface StorageCapability {
  /** `"LittleFS"` on a device; whatever the storage component calls itself. */
  type: string
  base_path: string
  /** False when the partition failed to mount: the Files screen has nothing to show. */
  mounted: boolean
}

/**
 * GET /capabilities — what this firmware has, so the page knows which screens to draw and
 * which routes exist. Read on load, not polled; read again where `rollback` may have moved.
 *
 * A key is present only when the capability is, so `if (caps.files)` is the test; one that
 * has no detail to carry is `true`. A `404` on this route is a firmware from before it
 * existed, not a device without capabilities.
 */
export interface Capabilities {
  /** POST /system/reboot is served. Always true — every device can reboot. */
  reboot: true
  /** POST /system/factory-reset is served. `clears_storage` says whether it also wipes the
   *  user partition, which is what the confirmation dialog has to warn about. */
  factory_reset: { clears_storage: boolean }
  /** The slot POST /system/rollback would boot: after an update the firmware it replaced,
   *  after a rollback the newer one. Absent after a serial flash, a failed or interrupted
   *  update, a rollback the bootloader did itself, or while a switch waits for its reboot;
   *  then that route answers `503`. `version` is the ESPHome version string of that image,
   *  comparable to `DeviceInfo.version` — show it, because after one rollback the other slot
   *  is the NEWER firmware. */
  rollback?: {
    /** The partition label, e.g. `"app1"`. */
    partition: string
    version?: string
    /** The name the image was built under, the device's node name, e.g. `"jxd-r6-e1eth-lcd"`. */
    project_name?: string
  }
  /** POST /system/forget-api-key is served: the firmware keeps the API key Home Assistant sets,
   *  rather than one compiled in. Without it that route is `404`. */
  forget_api_key?: true
  /** Present with a storage component; then `factory_reset.clears_storage` is true. */
  storage?: StorageCapability
  /** Present when the firmware serves the file API the Files screen uses. */
  files?: { url_prefix: string }
  /** Present when the firmware serves the automations API the Automations screen uses. */
  automations?: { url_prefix: string }
  /** Present when the firmware serves the thermostat API the Climate screens use. */
  climates?: { url_prefix: string }
  /** Present when the firmware serves the schedule API the Schedules screens use. */
  schedules?: { url_prefix: string }
  /** Present with a `config_json` store; `types` are the keys `/entity-settings` takes. */
  entity_settings?: { types: string[] }
  /** The CPU board's EEPROM identity is in `/info`. */
  board_info?: true
  /** A `dallas_scan` is wired in: GET /temperature-slots and POST /temperature-slots/forget,
   *  /assign and /offset answer, and /label too when GET carries `max_label_length` (not with
   *  `storage: nvs`). Without it all five are `404`. */
  temperature_slots?: true
  /** The Modbus server's address map, as ranges; present when a `modbus_map` is wired in. */
  modbus?: ModbusMap
  /** GET and POST /time answer: the device clock, and a timezone this page can choose. */
  time?: true
  /** A `virtual_inputs` is wired in: GET /virtual-inputs and POST /virtual-inputs/save and /delete
   *  answer. Without it all three are `404`. */
  virtual_inputs?: true
  /** A `meter_settings` is wired in: GET /meter and POST /meter/save and /reset answer. Without it
   *  all three are `404`. */
  meter?: true
  /** GET/POST /mqtt are served. */
  mqtt?: true
  /** GET/POST /mqtt/subscriptions are served, with this many slots. */
  mqtt_subscriptions?: { max_slots: number }
}

// --- Time ---

/** What last set the device clock; `dashboard` is a POST /time with `time`, until NTP or Home
 *  Assistant sets it again. */
export type ClockSource = 'homeassistant' | 'sntp' | 'rtc' | 'dashboard'

/** Where the timezone in effect came from: Home Assistant, the zone chosen with POST /time, or
 *  the one compiled in (`default_zone`), which runs until Home Assistant first sets the clock. */
export type ZoneSource = 'homeassistant' | 'manual' | 'default'

/** GET /time, and what POST /time answers after its change. */
export interface DeviceTime {
  /** UTC, seconds since the epoch; null while the clock is not set. */
  time: number | null
  /** Seconds east of UTC in effect now: the device's local time is `time + utc_offset`. */
  utc_offset: number
  /** Daylight saving time is in effect now. */
  dst: boolean
  /** What last set the clock; null when nothing has. */
  clock_source: ClockSource | null
  /** The timezone comes from Home Assistant, the default. */
  follow_homeassistant: boolean
  zone_source: ZoneSource
  /** The zone chosen with POST /time, kept while following Home Assistant: its IANA name and its
   *  POSIX TZ string. Both null when none was chosen; `zone` is null too when only `posix` was sent. */
  zone: string | null
  posix: string | null
  /** The zone compiled into the firmware, as its config writes it, e.g. `"UTC"`. */
  default_zone: string
  /** The NTP servers the device asks; present on a firmware with an `ntp_servers`. */
  ntp?: DeviceNtp
}

/** The NTP servers, in the order the device asks them: `servers`, then `fallback_servers` when
 *  `fallback` is on. One is asked at a time; the next when it gives no answer, and the first
 *  again at the poll after an answer from another. */
export interface DeviceNtp {
  /** Set with POST /time, at most NTP_SERVERS_MAX; empty when none was. */
  servers: string[]
  /** The firmware's own servers are asked after `servers`. On until POST /time turns it off. */
  fallback: boolean
  /** The firmware's own servers, e.g. `0.pool.ntp.org`; empty when it has none. */
  fallback_servers: string[]
  /** The server being asked now, or the one that answered last; null when the list is empty. */
  current: string | null
  /** The last answer since boot: when, as the clock read once it was set, and which server gave it. */
  last_sync: { time: number; server: string } | null
}

/** POST /time's `ntp`: the servers to ask ahead of the firmware's own, and whether to ask those
 *  at all; whichever is left out stays. Each is a host name or an IPv4 address, at most
 *  NTP_SERVER_NAME_MAX bytes, none twice (case aside). A change is in force at once: the device
 *  asks the first server again; the same servers again change nothing. */
export type NtpUpdate = { servers: string[]; fallback?: boolean } | { fallback: boolean; servers?: never }

/** POST /time. `posix` (with the zone's name, for display, or `null`) replaces the chosen zone,
 *  which is in force unless the device follows Home Assistant. `follow_homeassistant: true`
 *  follows Home Assistant and keeps the chosen zone; `false` puts the chosen one in force. `time`,
 *  alone or with the rest, sets the clock to that UTC epoch in whole seconds and writes the RTC.
 *  `ntp`, on a firmware whose GET has it, sets the NTP servers.
 *  `422` for `false` with no zone stored or sent, a `zone` without `posix`, a POSIX string the
 *  device cannot parse, a string over 63 bytes, a `time` before CLOCK_TIME_MIN or from
 *  CLOCK_TIME_END on, or NTP servers it refuses; `400` for a malformed body or a `time` that is
 *  no integer; `500` when the zone or the servers could not be stored, or the clock not set (a
 *  zone sent with it is in force all the same). */
export type DeviceTimeUpdate =
  | { posix: string; zone?: string | null; follow_homeassistant?: boolean; time?: number; ntp?: NtpUpdate }
  | { follow_homeassistant: boolean; posix?: never; zone?: never; time?: number; ntp?: NtpUpdate }
  | { time: number; follow_homeassistant?: never; posix?: never; zone?: never; ntp?: NtpUpdate }
  | { ntp: NtpUpdate; follow_homeassistant?: never; posix?: never; zone?: never; time?: never }

/** How many servers `ntp.servers` holds. */
export const NTP_SERVERS_MAX = 3
/** The longest server name `ntp.servers` takes, in bytes. */
export const NTP_SERVER_NAME_MAX = 63

/** The earliest `time` POST /time takes: 2019-01-01T00:00:00Z. */
export const CLOCK_TIME_MIN = 1546300800
/** The first `time` POST /time refuses: 2100-01-01T00:00:00Z. */
export const CLOCK_TIME_END = 4102444800

// --- Modbus map ---

/** One run of consecutive addresses that mean one thing, e.g. relays 1–6. */
export interface ModbusRange {
  /** First address of the run. */
  address: number
  /** Last address of the run, inclusive; for registers it counts every word of the last value. */
  last_address: number
  /** How many values the run holds: bits on a bit run, values on a register run. */
  count: number
  /** False when a write answers exception 02. */
  writable: boolean
  name: string
}

export interface ModbusRegisterRange extends ModbusRange {
  /** ESPHome's `value_type`, e.g. `"S_WORD"`. */
  value_type: string
  /** What one raw unit is worth, e.g. `0.1`. */
  scale?: number
  unit?: string
  /** The raw word that means "no reading", e.g. `0x8000`. */
  no_value?: number
}

/** FC 01 and 02 read the one bit table, FC 03 and 04 the one register table. */
export interface ModbusMap {
  bits: ModbusRange[]
  registers: ModbusRegisterRange[]
  /** Unmapped registers up to `last_address` read `value` instead of answering exception 02. */
  courtesy_response?: { last_address: number; value: number }
}

// --- Temperature slots ---

/** One `dallas_scan` slot. `slot` numbers from 1, as the `Temp N` sensors do. `free`,
 *  `address` and `can_forget` describe the saved table, the one the next boot binds; the
 *  sensors read the table the device booted with until then, and `pending` says the two differ. */
export interface TemperatureSlot {
  slot: number
  /** The slot's sensor name — the entity web_server serves, and so the key to its reading on
   *  `/events` — or `<prefix> N` for a slot with no sensor. */
  name: string
  /** The saved table holds no device here: forgotten, and nothing took it since. */
  free: boolean
  /** Taken by a sensor from `dallas_scan`'s `sensors:`: the YAML fixes it there, and nothing
   *  here forgets it. */
  listed: boolean
  /** The 1-Wire ROM as `0x` and 16 lowercase hex digits — a string, because 64 bits do not
   *  survive a JS number. Absent for a free slot and for a listed sensor that is not 1-Wire. */
  address?: string
  /** POST /temperature-slots/forget with this slot would empty it: it holds a device, is not
   *  listed, and the table can be written. Whether the device still answers does not matter: an
   *  unplugged sensor is the usual reason to forget one. */
  can_forget: boolean
  /** A forget or an assign changed this slot since boot; it applies after a reboot. */
  pending: boolean
  /** The ROM this slot's sensor reads until the reboot. Only on a `pending` slot that had a
   *  device at boot. */
  running_address?: string
  /** °C added to the reading of whatever sensor is in this slot, in force already: it belongs
   *  to the slot number, not to the device. Absent on a listed slot, which the YAML corrects. */
  offset?: number
  /** What the panel and the page show in place of `name`, `''` for none; like the offset it
   *  belongs to the slot number. `name` stays the key to the sensor. Absent on a listed slot,
   *  which the YAML names, and in an answer without `max_label_length`. */
  label?: string
}

/** GET /temperature-slots — slots 1 up to the last one bound at boot, held in the saved table
 *  or holding an offset or a label, a free slot between them included. */
export interface TemperatureSlots {
  /** The size of the table, `dallas_scan`'s `max_sensors`. */
  max_slots: number
  /** Some slot is `pending`: `/status` names `temperature_slots` too. */
  reboot_required: boolean
  /** POST /temperature-slots/forget with `all` would change something: an unlisted slot holds a
   *  device, an offset or a label, and the table can be written. The rows' `can_forget` does not
   *  say it: offsets and labels alone are something to forget for every slot, not for one. */
  can_forget_all: boolean
  /** An offset runs from `-max_offset` to `max_offset` °C, in steps of `offset_step`. */
  max_offset: number
  offset_step: number
  /** A label's most characters (code points). Present only when the slots take labels: absent
   *  with `storage: nvs` and on firmware older than labels, where POST /temperature-slots/label
   *  is `404`. */
  max_label_length?: number
  slots: TemperatureSlot[]
}

/** What POST /temperature-slots/forget and /assign answer. */
export interface TemperatureSlotChangeResult extends MutationResponse {
  /** The saved table differs from the one the device booted with, after this change. */
  reboot_required: boolean
}

/** POST /temperature-slots/forget — one slot, or every slot but the listed ones, under the
 *  system actions' confirmation. The device empties them in the saved table and writes it; the
 *  change applies after a reboot, and a write that fails is `500`. `all` clears every unlisted
 *  slot's offset and label too, at once; one slot keeps its own. One that would change nothing (a
 *  free or listed slot, or no device, offset or label left to forget) is `409`, which a slot's
 *  `can_forget` and `can_forget_all` say beforehand; a slot out of range, `all` that is not
 *  `true`, or both keys or neither, is `400`; a table that cannot be written is `503`. */
export type ForgetSlotsPayload = ConfirmPayload & ({ slot: number; all?: never } | { all: true; slot?: never })

/** POST /temperature-slots/assign — put the device with `address` into `slot` (from 1), under
 *  the same confirmation: the saved table is written and the change applies after a reboot, or
 *  `500` when the write fails. A device already in another slot swaps with what `slot` held; a
 *  new address takes `slot` from its device, which takes the lowest free slot at the next boot
 *  if it is still on the bus. `address` is `0x` and 16 hex digits, the prefix
 *  optional. `400` for a malformed or non-thermometer ROM (family or CRC), `409` for a listed
 *  slot or device, or a device that is in `slot` already, `503` for a table that cannot be
 *  written. */
export type AssignSlotPayload = ConfirmPayload & { slot: number; address: string }

/** POST /temperature-slots/offset — set `slot`'s offset (from 1) in °C, rounded to
 *  `offset_step`; `0` removes it. No confirmation: it is written and in force at once, the
 *  slot's reading published again with it. `400` for a slot out of range or an offset outside
 *  ±`max_offset`, `409` for a listed slot, `503` for a table that cannot be written or a slot
 *  file that did not load at boot (left for a person to fix), `500` when the write fails. */
export interface SlotOffsetPayload {
  slot: number
  offset: number
}

/** What POST /temperature-slots/offset answers. */
// Never reboot_required: an offset is in force at once.
export interface TemperatureSlotOffsetResult extends Omit<MutationResponse, 'reboot_required'> {
  /** The offset the slot holds now, after the rounding. */
  offset: number
}

/** POST /temperature-slots/label — set `slot`'s label (from 1); `''` clears it. The device trims
 *  the spaces at both ends. No confirmation: it is written and shown at once, with no reboot.
 *  `400` for a slot out of range, or a label that is not a string, is over `max_label_length`
 *  characters once trimmed, or holds a control character or malformed UTF-8; `404` without
 *  `max_label_length`; `409` for a listed slot; `503` for a table that cannot be written or a
 *  slot file that did not load at boot; `500` when the write fails. */
export interface SlotLabelPayload {
  slot: number
  label: string
}

/** What POST /temperature-slots/label answers. */
// Never reboot_required: a label shows at once.
export interface TemperatureSlotLabelResult extends Omit<MutationResponse, 'reboot_required'> {
  /** The label the slot holds now, trimmed; `''` for none. */
  label: string
}

// --- Virtual inputs ---

/** One virtual input in use: a `binary_sensor` that follows a physical input or an On/Off MQTT
 *  subscription through an on and an off delay. `slot` numbers from 1, as its name does. */
export interface VirtualInput {
  slot: number
  /** `virtual_input_<slot>`, whatever the label: what rules, bindings and the entity settings name
   *  it by, and the key of its label in POST /entity-settings (type `binary_sensor`). */
  object_id: string
  /** `Virtual input <slot>`: the entity web_server serves, and so the key to its state on `/events`. */
  name: string
  /** What the panel and the page show in place of `name`, `''` for none: the entity settings'. */
  label: string
  /** The physical input or On/Off MQTT subscription it follows, by object id. */
  source: string
  /** Seconds the source has to stay on before it turns on. */
  on_delay: number
  /** Seconds it stays on after the source last went off; every new pulse starts them again. */
  off_delay: number
  /** Its state when read; `null` until its source has reported. Live, it is on `/events`. */
  state: boolean | null
  /** Why it is off whatever its source does (`Source 'input_9' not found`), or why it has no
   *  state yet; `''` while it follows its source. */
  problem: string
  /** What a delete stops. */
  used_by: VirtualInputUsers
}

/** What names a virtual input, by what the page shows. */
export interface VirtualInputUsers {
  /** The rules whose trigger or condition names it, one the firmware could not build included:
   *  from a delete on they find no input. */
  rules: string[]
  /** The relays bound to it, by label or else by name, in the firmware's order: a delete drops
   *  their binding. */
  relays: string[]
}

/** An input a virtual input may follow: a visible `binary_sensor` that is not a virtual input. */
export interface VirtualInputSource {
  object_id: string
  name: string
  /** The entity settings' label, `''` for none. */
  label: string
}

/** GET /virtual-inputs — the slots in use, slot order, and what they may follow. */
export interface VirtualInputs {
  /** The pool, `virtual_inputs`' `max_inputs`: slots run from 1 to it. */
  max_inputs: number
  /** The longest on or off delay, in seconds. */
  max_delay: number
  /** A save or a delete can be kept: false when the user partition did not mount or the file is
   *  there but did not load at boot, and then both are `503`. */
  can_save: boolean
  inputs: VirtualInput[]
  sources: VirtualInputSource[]
}

/** POST /virtual-inputs/save — set up a slot, or change one in use. Without `slot` it takes the
 *  lowest free one nothing names (no rule, no relay's binding), else the lowest free one, and
 *  `409` when none is free. A delay left out is `0` on a new slot and kept on one in
 *  use. Written and in force at once, no confirmation: the delays count from the save. `400` for a
 *  slot out of range, a `source` that is not the object id of a physical input or of an On/Off
 *  MQTT subscription that runs this boot (a virtual input, a relay or nothing at all), or a delay that is not a whole number of seconds up to `max_delay`;
 *  `503` when `can_save` is false or the loop task is busy, `500` when the write fails. */
export interface VirtualInputSavePayload {
  slot?: number
  source: string
  on_delay?: number
  off_delay?: number
}

/** What POST /virtual-inputs/save answers. */
// Never reboot_required: a virtual input is in force at once.
export interface VirtualInputSaveResult extends Omit<MutationResponse, 'reboot_required'> {
  /** The slot as it stands after the save. */
  input: VirtualInput
}

/** POST /virtual-inputs/delete — free a slot: its entity is hidden, its label dropped and every
 *  relay bound to it unbound, the relay left as it is; a rule that names it stops until a virtual
 *  input is set up in that slot again. `used_by` names both beforehand. `400` for a slot out of
 *  range, `409` for a free one, `503` and `500` as for a save. */
export interface VirtualInputDeletePayload {
  slot: number
}

// --- Meter (current transformers) ---

/** A meter phase, as the chip names it. */
export type MeterPhaseName = 'A' | 'B' | 'C'

/** The PGA of a phase's current input: `auto` takes the highest one the transformer's
 *  `pga_design_current` fits. */
export type MeterPga = 'auto' | '1x' | '2x' | '4x'

/** One phase's current transformer. */
export interface MeterTransformer {
  /** Turns, fractions included: a calibration measures them. Above 0, at most `turns_max`. */
  turns: number
  /** Degrees; the board's own phase adds to it: the factory calibration's, else the YAML's
   *  compensation. */
  phase_shift: number
  pga: MeterPga
}

/** A phase with a current transformer: what is in force, and what the YAML gives it. */
export interface MeterPhase extends MeterTransformer {
  phase: MeterPhaseName
  /** The YAML's values, which a reset goes back to and a field the user never set follows. */
  defaults: MeterTransformer
  /** The user set something on the phase: it has a record in `meter.json`. */
  stored: boolean
  /** The chip runs that record, or there is none. False while a stored record waits — the chip
   *  did not take it at boot, or the meter failed its setup — and the values above are then the
   *  ones that run; a change or a reset settles it. */
  applied: boolean
}

/** GET /meter — the phases with a current transformer, phase order. A save and a reset answer the
 *  same. */
export interface MeterSettings {
  phases: MeterPhase[]
  limits: {
    /** The most turns a transformer may have. */
    turns_max: number
    /** The most the chip can shift a phase, in degrees at the line frequency (2.241 at 50 Hz);
     *  the board's own phase counts against it too. */
    phase_shift_max: number
  }
  /** A save or a reset can be kept: false when the user partition did not mount or `meter.json`
   *  is there but did not load whole at boot, and then both are `503`. */
  can_save: boolean
}

/** POST /meter/save — change a phase's transformer: any of the three fields, the rest kept (over the
 *  values shown while `applied` is false). Written to the chip and, once it took it, to `meter.json`.
 *  Anything but `200` leaves the record and the file as they were, except a `500` for a file that was
 *  not written: the chip then runs the change until the next reboot, unless a later save writes it.
 *  `400` for a phase without a transformer, a field out of range or a setting the chip cannot run
 *  (the error says which); `500` for a meter that failed its setup, a write the chip did not read
 *  back or that file; `503` when `can_save` is false or the loop task is busy. */
export interface MeterSavePayload {
  phase: MeterPhaseName
  turns?: number
  phase_shift?: number
  pga?: MeterPga
}

/** POST /meter/reset — run a phase's YAML values and, once the chip took them, drop what the user set.
 *  `400`, `500` and `503` as for a save. */
export interface MeterResetPayload {
  phase: MeterPhaseName
}

// --- Network (live status + saved config) ---

export interface NetworkLiveStatus {
  hostname: string
  connection_type: 'wifi' | 'ethernet' | 'none'
  ip_address: string | null
  gateway: string | null
  subnet: string | null
  dns1: string | null
  dns2: string | null
  ssid: string | null
  rssi: number | null
  ethernet_connected: boolean
}

export interface ManualIPConfig {
  static_ip: string
  gateway: string
  subnet: string
  dns1: string
  dns2: string
}

export interface SavedWifiNetwork {
  ssid: string
  has_password: boolean
  priority: number
}

export interface SavedWifiNetworkInput {
  ssid: string
  password?: string
  priority: number
}

/** One access point found by a WiFi scan. */
export interface WifiScanNetwork {
  ssid: string
  rssi: number
  encryption: 'open' | 'wpa2'
  /** True when this SSID is already in the saved network list. */
  known: boolean
}

/**
 * WiFi scan result, returned by both POST (start) and GET (poll) on the scan
 * endpoint. `scanning: true` means a scan is in flight (poll again);
 * `scanning: false` carries the results of the last completed scan.
 *
 * The device only starts a fresh scan when WiFi is not the active link — scanning
 * re-associates the radio and would drop a live WiFi connection. When WiFi IS the
 * link, POST answers `scanning: false` and the results are whatever the device's
 * own last scan found, which may be an empty list.
 */
export interface WifiScanResponse {
  scanning: boolean
  networks?: WifiScanNetwork[]
}

export interface NetworkSavedConfig {
  network_type: 'wifi' | 'ethernet'
  use_dhcp: boolean
  manual_ip: ManualIPConfig
  wifi_networks: SavedWifiNetwork[]
  /** The native API server starts at boot. Absent on a build with no API server. */
  api_enabled?: boolean
}

export interface NetworkConfigUpdate {
  network_type?: 'wifi' | 'ethernet'
  use_dhcp?: boolean
  manual_ip?: ManualIPConfig
  wifi_networks?: SavedWifiNetworkInput[]
  /** Turns the native API server on/off. Applied at the next boot. */
  api_enabled?: boolean
}

// --- MQTT (mqtt_config) ---

export type MqttState = 'not_configured' | 'off' | 'connecting' | 'connected' | 'disconnected'
/** Why the client is not connected, as far as the firmware can tell. */
export type MqttError =
  | 'dns'
  | 'unreachable'
  | 'connection_lost'
  | 'protocol'
  | 'identifier_rejected'
  | 'server_unavailable'
  | 'bad_credentials'
  | 'not_authorized'
  | 'crash_guard'
/** Removing this device's retained Home Assistant entries from the broker: `running` while
 *  they go out, `pending` while one is due but the broker is not connected. */
export type MqttDiscoveryCleanup = 'none' | 'running' | 'pending'

/** GET /status `mqtt`: the client as it runs this boot. */
export interface MqttLiveStatus {
  available: true
  /** The client was started this boot. */
  enabled: boolean
  connected: boolean
  state: MqttState
  last_error: MqttError | null
}

/** What runs this boot, with the defaults filled in. */
export interface MqttRunning {
  broker: string
  port: number
  client_id: string
  topic_prefix: string
  /** `<topic_prefix>/status`: `online` / `offline`. */
  status_topic: string
  discovery: boolean
}

/** GET /mqtt: the stored settings (never the password), and what runs this boot. */
export interface MqttSettings {
  enabled: boolean
  broker: string
  port: number
  username: string
  password_set: boolean
  /** '' = `client_id_default`. */
  client_id: string
  client_id_default: string
  /** '' = `topic_prefix_default`. */
  topic_prefix: string
  topic_prefix_default: string
  /** Home Assistant discovery. */
  discovery: boolean
  state: MqttState
  last_error: MqttError | null
  /** Null while the client was not started this boot. */
  running: MqttRunning | null
  /** A save that turns MQTT on connects at once: the client has not started this boot, is not
   *  held back, and the effective topic prefix is still the one this boot started with. A save
   *  that changes that prefix waits for a reboot all the same. */
  apply_now: boolean
  /** A saved change waits for a restart, or MQTT is held back and a restart retries it. */
  reboot_required: boolean
  discovery_cleanup: MqttDiscoveryCleanup
  /** `newer_firmware`: the stored fields show the defaults and MQTT is off. `invalid: …`: the
   *  stored record breaks a rule of this firmware, runs anyway, and the next save must fix it. */
  stored_notice: 'newer_firmware' | `invalid: ${string}` | null
}

/** POST /mqtt: an absent key is unchanged; `password: ''` clears the stored one. */
export interface MqttSettingsUpdate {
  enabled?: boolean
  broker?: string
  port?: number
  username?: string
  password?: string
  client_id?: string
  topic_prefix?: string
  discovery?: boolean
}

/** POST /mqtt's 200. `message` is one of MQTT_SAVE_MESSAGES (mqttRules.ts). */
export interface MqttSaveResult extends MutationResponse {
  reboot_required: boolean
  /** This save started the client: it is connecting now, no reboot needed. */
  started: boolean
  discovery_cleanup: MqttDiscoveryCleanup
}

// --- MQTT subscription slots (mqtt_subscriptions) ---

/** The entity a slot runs as, by its domain: Number, On/Off and Text in the dashboard. */
export type MqttSlotKind = 'sensor' | 'binary_sensor' | 'text_sensor'
/** `off`: runs nothing this boot (disabled, empty, breaking a rule, no room). `suspended`: its
 *  entity runs but nothing is subscribed after repeated crashes. `waiting`: MQTT is not
 *  connected or no message came yet. `error`: the last message could not be read. */
export type MqttSlotState = 'off' | 'waiting' | 'ok' | 'error' | 'suspended'

/** A slot's settings. `unit` and `decimals` are a sensor's, the payloads a binary_sensor's;
 *  for the other kinds they hold their defaults. An empty slot has `topic: ''`. The limits below
 *  hold for what a save takes. A slot read from a restored or hand-edited file may break the
 *  others: a boot that finds it enabled and breaking one runs nothing for it, with
 *  `status.error` naming the rule. An entry with a string longer than its limit is dropped as the
 *  file is read, and its slot reads as empty. */
export interface MqttSlotFields {
  enabled: boolean
  /** The entity's name: at most 32 bytes, no `/`, trimmed. */
  name: string
  /** One exact topic: at most 128 bytes, no `+` or `#`. */
  topic: string
  kind: MqttSlotKind
  /** Up to 6 keys separated by `.`; a number picks a list element. '' reads the whole message. */
  json_path: string
  /** One of `MqttSubscriptions.units`, or ''. */
  unit: string
  /** 0–4. */
  decimals: number
  payload_on: string
  payload_off: string
}

/** What a slot runs as this boot. */
export interface MqttSlotEntity {
  domain: MqttSlotKind
  /** The name web_server serves it under: join entities on it, not on the saved name. */
  name: string
}

export interface MqttSlotStatus {
  state: MqttSlotState
  /** As the device shows it: `21.5 °C`, `On`, the text; '' while unknown. */
  value: string
  /** The start of the last message, at most 64 bytes of whole characters once cleaned: a tab, LF
   *  or CR as a space, stray bytes and other control characters as `?`. */
  raw: string
  /** Why the slot does not run (`invalid: …`, `no room in the entity table`) or why the last
   *  message could not be read (`not JSON`, `key 'a.b' not found`, `not a number`, `neither ON
   *  nor OFF`, `not UTF-8`), or that it was not read for too little memory (`low on memory`: the
   *  value, the last message and its age stay). A message over 2 KiB never reaches a slot: it
   *  changes none of these, and only the device's log says so. */
  error: string | null
  /** Seconds since the last message; null before one. */
  age_s: number | null
}

/** One slot of GET /mqtt/subscriptions: the saved fields, and what runs. */
export interface MqttSlot extends MqttSlotFields {
  /** 1-based. */
  slot: number
  /** The next restart changes what the slot runs: it is saved enabled and differs from what
   *  runs, or it runs and the saved slot differs. One that runs nothing and is saved disabled is
   *  never pending. */
  pending: boolean
  entity: MqttSlotEntity | null
  status: MqttSlotStatus
}

/** `newer_firmware`: saves are refused; a boot that finds it runs no slot, while slots that ran
 *  when it appeared run on until the restart. `unreadable`: the file was read and is broken; the
 *  next save or restart sets it aside, or, when it cannot be renamed, leaves it and refuses every
 *  save until it is moved or replaced: a boot that finds it runs no slot, while slots that ran
 *  when it broke run on until the restart. The renamed form: set aside, at boot or by a save whatever
 *  that save answered; a save that writes the file clears it. `unavailable`: the storage is not
 *  mounted, or the file could not be read just now and is left as it is; the slots are those of
 *  the last read (empty when there was none), so read them again before sending one back. */
export type MqttSlotFileError =
  | 'newer_firmware'
  | 'unreadable'
  | 'unreadable: renamed to subscriptions.json.bad'
  | 'unavailable'

/** The names temperature probes take, `<prefix> 1` … `<prefix> <count>`, which a Number slot
 *  cannot have. */
export interface MqttReservedNames {
  prefix: string
  count: number
}

/** GET /mqtt/subscriptions. */
export interface MqttSubscriptions {
  max_slots: number
  /** A slot is pending, or the slots are suspended and a restart retries them. */
  reboot_required: boolean
  /** After two crashes in a row, each after an MQTT connect and before a connection lasted a
   *  minute, nothing is subscribed this boot. */
  suspended: boolean
  file_error: MqttSlotFileError | null
  /** The units a sensor slot may take. */
  units: string[]
  /** Null on a firmware without temperature probes. */
  reserved_names: MqttReservedNames | null
  /** Always `max_slots` entries, slot 1 first. */
  slots: MqttSlot[]
}

/** POST /mqtt/subscriptions: one slot, whole. Left-out optional fields take their defaults. */
export type MqttSlotSave = Pick<MqttSlotFields, 'enabled' | 'name' | 'topic' | 'kind'> &
  Partial<Pick<MqttSlotFields, 'json_path' | 'unit' | 'decimals' | 'payload_on' | 'payload_off'>> & {
    slot: number
  }

/** POST /mqtt/subscriptions: empty one slot. */
export interface MqttSlotClear {
  slot: number
  action: 'clear'
}

/** POST /mqtt/subscriptions's 200. `message` is one of SLOT_SAVE_MESSAGES (mqttRules.ts). */
export interface MqttSlotSaveResult extends MutationResponse {
  reboot_required: boolean
}

// --- Auth (web_auth) ---

export interface AuthStatus {
  username: string
  /** Characters in the stored password; the password itself is never answered. */
  password_length: number
  /** Still the pair the firmware was built with. */
  is_default: boolean
}

// --- Entity settings (per-entity user config) ---

export interface EntitySettingsFieldOption {
  value: string
  label: string
}

export interface EntitySettingsFieldDef {
  type: 'string' | 'boolean' | 'enum' | 'number'
  label: string
  /** Short help text; the dashboard shows it as a tooltip beside the label. */
  description?: string
  options?: EntitySettingsFieldOption[]
  default?: unknown
  min?: number
  max?: number
  unit?: string
  display_unit?: string
  display_factor?: number
  /** For `string`: the most characters (code points, not bytes) the field takes. */
  max_length?: number
}

export interface EntitySettingsMetaResponse {
  /** Fields every type shares; the device emits none today. */
  common?: Record<string, EntitySettingsFieldDef>
  settings: Record<string, Record<string, EntitySettingsFieldDef>>
}

export interface EntitySettingsRecord {
  source_name: string
  [field: string]: unknown
}

export interface EntitySettingsGetResponse {
  type: string
  records: EntitySettingsRecord[]
}

// --- Entity index (object_id <-> name) ---

/** One settable entity. `source_name` is the object_id the entity-settings records
 *  are keyed by; `name` is the display name the web_server REST and SSE use; `label`
 *  is what to show in place of `name`, empty when the entity has none. */
export interface EntityIndexEntry {
  source_name: string
  name: string
  label: string
  /** A virtual input (`binary_sensor` only): it takes a label and no `inverted`. */
  virtual?: true
}

/** GET /entities — settable entities per settings type (`switch`, `binary_sensor`, ...). */
export type EntityIndexResponse = Record<string, EntityIndexEntry[]>
