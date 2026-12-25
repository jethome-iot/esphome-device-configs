// In-process mock for the web_automation_editor HTTP API — the dev/QA/test double
// for the contract in ../automationApi.ts + ../types.ts. Lives WITH the SDK so the
// mock, the types, and the client stay one unit and cannot drift apart.
//
// This file is the transport-agnostic CORE and stays dependency-free (client/ has
// no package.json / node_modules): seed data + a stateful dispatcher + a FetchImpl
// adapter. The Vite dev-server glue is thin and env-specific, so it lives in each
// consumer's vite.config.ts (which actually depends on vite) and just wraps
// createAutomationMockStore() — see the dashboard's vite.config.ts, at its root.
//
// Behaviour mirrors web_automation_editor.cpp (verified): save, delete, run and
// reboot answer POST only and the rest GET only (405 otherwise); get/save/delete/run
// return 400/404 with a {success:false,error} body, a run the device would not start
// 409; /ping returns {status:"ok"} (not the success envelope). Nothing fires a rule
// here but /run: a run lasts as long as the delays of its actions, on `now`.
import type {
  AutomationAction,
  AutomationCondition,
  AutomationConfig,
  AutomationSaveInput,
  AutomationTrigger,
  AutomationEntitiesResponse,
  AutomationSchema
} from '../types'
import type { FetchImpl } from '../automationApi'
import { normalizeCron, validateCronExpression } from '../cron'
import { isNameTaken, NAME_MAX_LENGTH, nameFits, nameProblem } from '../naming'

// The firmware does NOT store what was posted — it parses the rule and RE-SERIALISES
// it on every read, so a cron `1,7` comes back as `*/6` and an input or switch
// condition's state always as the string "true" or "false". Reproduce that here so
// the dev/QA loop sees the same round-trip the hardware does. What the device would
// refuse is refused in /save before this runs.
function normalizeStoredCondition(c: AutomationCondition): AutomationCondition {
  if (c.type === 'input' || c.type === 'switch') return { ...c, state: String(c.state ?? true) }
  // Only a group's members were checked; a leaf's stray `conditions` is ignored, as on the device.
  const group = c.type === 'and' || c.type === 'or' || c.type === 'xor'
  return group && Array.isArray(c.conditions) ? { ...c, conditions: c.conditions.map(normalizeStoredCondition) } : c
}

function normalizeStored(cfg: AutomationConfig): AutomationConfig {
  const triggers = cfg.triggers.map((t) => {
    if (t.source === 'cron' && typeof t.cron === 'string') return { ...t, cron: normalizeCron(t.cron) }
    // The device writes a condition trigger as its source alone, whatever else came with it.
    return t.source === 'condition' ? { source: 'condition' } : t
  })
  // A null condition is stored as none: the device writes no `condition` then.
  const { condition, ...rest } = cfg
  return { ...rest, triggers, ...(condition ? { condition: normalizeStoredCondition(condition) } : {}) }
}

// --- Seed data ---------------------------------------------------------------
// Typed against the SDK contract, so these double as canonical example payloads
// AND cannot silently drift from ../types.ts (a shape change fails tsc here).
export const seedAutomations: AutomationConfig[] = [
  {
    id: 1,
    name: 'Porch light at sunset',
    enabled: true,
    mode: 'single',
    triggers: [{ source: 'cron', cron: '0 0 18 * * *', cron_preset: 'daily' }],
    condition: { type: 'input', object_id: 'front_door', state: 'true' },
    actions: [{ source: 'switch', type: 'turn_on', object_id: 'porch_light' }],
    else_actions: [{ source: 'switch', type: 'turn_off', object_id: 'porch_light' }]
  },
  {
    id: 2,
    name: 'Fan on when hot',
    enabled: false,
    mode: 'restart',
    triggers: [{ source: 'temperature', type: 'above', object_id: 'room_temp', threshold: 28 }],
    actions: [
      { source: 'switch', type: 'turn_on', object_id: 'fan' },
      { source: 'delay', delay_ms: 300000 },
      { source: 'switch', type: 'turn_off', object_id: 'fan' }
    ]
  },
  {
    id: 3,
    name: 'Porch light follows the fan',
    enabled: true,
    mode: 'single',
    triggers: [{ source: 'switch', type: 'state_change', object_id: 'fan' }],
    actions: [
      { source: 'switch', type: 'follow', object_id: 'porch_light', invert: false },
      { source: 'switch', type: 'follow', object_id: 'relay_3', invert: true }
    ]
  },
  // Follows a virtual input rather than the motion sensor itself: someone is home until 10 min
  // after the last motion, so a pause does not flip the thermostat to Eco. The device mock's
  // virtual inputs (web_device_dashboard/client/mock/virtualInputsMock.ts, SOMEONE_HOME) set it up
  // in slot 1 on `motion`.
  {
    id: 4,
    name: 'Comfort while someone is home',
    enabled: true,
    mode: 'single',
    triggers: [{ source: 'input', type: 'state_change', object_id: 'virtual_input_1' }],
    actions: [
      {
        source: 'climate',
        type: 'follow',
        climate: 'living-room',
        on: { type: 'set_preset', preset: 'comfort' },
        off: { type: 'set_preset', preset: 'eco' }
      }
    ]
  },
  // An interlock: a condition reads a switch, so motion drives relay 3 only while the fan is off.
  {
    id: 5,
    name: 'Relay 3 on motion while the fan is off',
    enabled: true,
    mode: 'single',
    triggers: [{ source: 'input', type: 'press', object_id: 'motion' }],
    condition: { type: 'switch', object_id: 'fan', state: 'false' },
    actions: [{ source: 'switch', type: 'turn_on', object_id: 'relay_3' }]
  },
  // A latch: the rule follows its condition. The door turns the porch light on, the light holds
  // itself on, motion turns it off, the door open or not.
  {
    id: 6,
    name: 'Porch light latches on the door',
    enabled: true,
    mode: 'restart',
    triggers: [{ source: 'condition' }],
    condition: {
      type: 'and',
      conditions: [
        {
          type: 'or',
          conditions: [
            { type: 'input', object_id: 'front_door', state: 'true' },
            { type: 'switch', object_id: 'porch_light', state: 'true' }
          ]
        },
        { type: 'input', object_id: 'motion', state: 'false' }
      ]
    },
    actions: [{ source: 'switch', type: 'turn_on', object_id: 'porch_light' }],
    else_actions: [{ source: 'switch', type: 'turn_off', object_id: 'porch_light' }]
  }
]

export const seedEntities: AutomationEntitiesResponse = {
  binary_sensors: [
    { object_id: 'front_door', name: 'Front Door' },
    { object_id: 'motion', name: 'Motion Sensor' },
    // Slot 1 of the device mock's virtual inputs, which follows `motion` with a 10 min off delay.
    { object_id: 'virtual_input_1', name: 'Virtual input 1' }
  ],
  sensors: [
    { object_id: 'room_temp', name: 'Room Temperature', unit: '°C' },
    { object_id: 'humidity', name: 'Humidity', unit: '%' }
  ],
  switches: [
    { object_id: 'porch_light', name: 'Porch Light' },
    { object_id: 'fan', name: 'Fan' },
    { object_id: 'relay_3', name: 'Relay 3' }
  ],
  climates: [
    {
      id: 'living-room',
      name: 'Living Room',
      presets: [
        { key: 'comfort', name: 'Comfort' },
        { key: 'eco', name: 'Eco' }
      ]
    },
    { id: 'garage', name: 'Garage', presets: [] }
  ]
}

export const seedSchema: AutomationSchema = {
  triggers: [
    { type: 'input', subtypes: ['press', 'release', 'click', 'state_change'] },
    { type: 'temperature', subtypes: ['above', 'below', 'range'] },
    { type: 'cron', subtypes: [] },
    { type: 'startup', subtypes: [] },
    { type: 'switch', subtypes: ['turn_on', 'turn_off', 'state_change'] },
    { type: 'condition', subtypes: [] }
  ],
  conditions: [
    { type: 'input' },
    { type: 'switch' },
    { type: 'temperature', subtypes: ['above', 'below', 'range'] },
    { type: 'and' },
    { type: 'or' },
    { type: 'xor' }
  ],
  actions: [
    { type: 'switch', subtypes: ['turn_on', 'turn_off', 'toggle', 'follow'] },
    { type: 'delay' },
    { type: 'climate', subtypes: ['turn_on', 'turn_off', 'set_preset', 'set_target', 'follow'] }
  ],
  cron_presets: ['daily', 'hourly', 'every_n_minutes', 'weekly', 'monthly', 'custom'],
  name_max_length: NAME_MAX_LENGTH
}

// --- What the device's deserialize refuses -----------------------------------
// The words come from the same catalog /schema serves; thresholds, object ids and
// the like are not checked. A thermostat and its preset keys are, against /entities,
// as the device refuses a rule that names one it does not have.
function knownType(entries: Array<{ type: string; subtypes?: string[] }>, type: unknown, subtype: unknown): boolean {
  const entry = entries.find((e) => e.type === type)
  if (!entry) return false
  if (!entry.subtypes || entry.subtypes.length === 0) return true
  return typeof subtype === 'string' && entry.subtypes.includes(subtype)
}

function validTrigger(t: AutomationTrigger): boolean {
  if (!knownType(seedSchema.triggers, t.source, t.type)) return false
  return t.source !== 'cron' || validateCronExpression(t.cron ?? '') === null
}

function validAction(a: AutomationAction): boolean {
  if (!knownType(seedSchema.actions as Array<{ type: string; subtypes?: string[] }>, a.source, a.type)) return false
  return a.source !== 'climate' || validClimateAction(a)
}

const nonEmpty = (value: unknown): value is string => typeof value === 'string' && value !== ''

// What the device's parser asks of a climate action: the thermostat, and what its type needs.
// A follow's steps hold while the trigger's state lasts: a mode or a preset, nothing else.
function validClimateAction(a: AutomationAction): boolean {
  if (!nonEmpty(a.climate)) return false
  if (a.type === 'set_preset') return nonEmpty(a.preset)
  if (a.type === 'set_target') return typeof a.target === 'number'
  if (a.type !== 'follow') return true
  return [a.on, a.off].every(
    (step) =>
      !!step &&
      typeof step === 'object' &&
      (step.type === 'turn_on' || step.type === 'turn_off' || (step.type === 'set_preset' && nonEmpty(step.preset)))
  )
}

// As the device quotes a thermostat id or a preset key in a reason (automations/quoted.h):
// its first 64 bytes of UTF-8, cut at a character boundary, and an ellipsis when it was longer.
const QUOTED_MAX = 64
const utf8 = new TextEncoder()
function quoted(text: string): string {
  let bytes = 0
  let kept = ''
  for (const ch of text) {
    bytes += utf8.encode(ch).length
    if (bytes > QUOTED_MAX) return `"${kept}\u2026"`
    kept += ch
  }
  return `"${kept}"`
}

// RuntimeAutomation::build's refusal for what the mock knows: a condition trigger with no
// condition to watch, a thermostat or a preset key that /entities does not list. "" when the
// rule builds.
function buildError(cfg: AutomationSaveInput): string {
  const watching = cfg.triggers.findIndex((t) => t.source === 'condition')
  if (watching >= 0 && !cfg.condition) return `Trigger ${watching + 1}: no condition to watch`
  const lists: Array<[string, AutomationAction[]]> = [
    ['Action', cfg.actions],
    ['Else action', cfg.else_actions ?? []]
  ]
  for (const [label, actions] of lists) {
    for (const [i, action] of actions.entries()) {
      if (action.source !== 'climate') continue
      const who = `thermostat ${quoted(action.climate ?? '')}`
      const thermostat = seedEntities.climates.find((c) => c.id === action.climate)
      if (!thermostat) return `${label} ${i + 1}: ${who} not found`
      // What it plays: a follow's two branches, or its one step; the device reads no others.
      for (const step of action.type === 'follow' ? [action.on, action.off] : [action]) {
        if (step?.type === 'set_preset' && !thermostat.presets.some((p) => p.key === step.preset)) {
          return `${label} ${i + 1}: ${who} has no preset ${quoted(step.preset ?? '')}`
        }
      }
    }
  }
  return ''
}

// Absent or null is true. The device reads a boolean as its JSON text, so true and false pass.
function validState(state: unknown): boolean {
  return state === undefined || state === null || state === 'true' || state === 'false' || typeof state === 'boolean'
}

function validCondition(c: AutomationCondition): boolean {
  if (c.type === 'input' || c.type === 'switch') return typeof c.object_id === 'string' && validState(c.state)
  if (c.type === 'temperature') {
    return knownType(seedSchema.conditions as Array<{ type: string; subtypes?: string[] }>, c.type, c.temperature_type)
  }
  if (c.type === 'and' || c.type === 'or' || c.type === 'xor') {
    return Array.isArray(c.conditions) && c.conditions.length > 0 && c.conditions.every(validCondition)
  }
  return false
}

function validRule(cfg: unknown): cfg is AutomationSaveInput {
  if (!cfg || typeof cfg !== 'object') return false
  const c = cfg as Partial<AutomationSaveInput>
  return (
    typeof c.name === 'string' &&
    Array.isArray(c.triggers) &&
    c.triggers.every(validTrigger) &&
    Array.isArray(c.actions) &&
    c.actions.every(validAction) &&
    (c.else_actions === undefined || (Array.isArray(c.else_actions) && c.else_actions.every(validAction))) &&
    // The device reads a null condition as none, so buildError gives its own refusal for it.
    (c.condition === undefined || c.condition === null || validCondition(c.condition))
  )
}

// The device's id parameter: the whole value, decimal, non-zero.
function idParam(search: URLSearchParams): number | MockResult {
  const raw = search.get('id')
  if (raw === null) return { status: 400, body: { success: false, error: 'Missing id parameter' } }
  if (!/^\d+$/.test(raw) || Number(raw) === 0 || Number(raw) > 0xffffffff) {
    return { status: 400, body: { success: false, error: 'Invalid id parameter' } }
  }
  return Number(raw)
}

const MAX_BODY_BYTES = 16384
// The rules the device's add stops at (automations' MAX_RULES_TO_ADD).
const MAX_RULES = 32
// The copies a parallel rule runs at once on the device.
const MAX_RUNS = 8

// The device's longest delay: one below the scheduler's "never".
const MAX_DELAY_MS = 0xffffffff - 1

// One delay as the device reads it: delay_ms, else the older delay_s, clamped to its range.
function delayMs(a: AutomationAction): number {
  const ms = a.delay_ms !== undefined ? a.delay_ms : (a.delay_s ?? 0) * 1000
  return ms > 0 ? Math.min(ms, MAX_DELAY_MS) : 0
}

// How long a run of the actions takes: their delays, the only steps that wait.
function runLength(actions: AutomationAction[]): number {
  return actions.reduce((total, a) => total + (a.source === 'delay' ? delayMs(a) : 0), 0)
}

// --- Stateful core -----------------------------------------------------------
export interface MockResult {
  status: number
  body: unknown
}

export interface AutomationMockStore {
  /**
   * Dispatch one API call. `endpoint` is the path AFTER the api base, e.g.
   * '/list', '/get'. `method` must match the route, as on the device. `body` is
   * the raw request body (used by /save).
   */
  handle(method: string, endpoint: string, search: URLSearchParams, body: string): MockResult
}

export interface AutomationMockStoreOptions {
  /** Clock the runs are timed on, in ms. Default Date.now. */
  now?: () => number
}

/** Fresh, isolated mock state (seed is deep-copied, so instances never share state). */
export function createAutomationMockStore(options: AutomationMockStoreOptions = {}): AutomationMockStore {
  const now = options.now ?? (() => Date.now())
  const automations: AutomationConfig[] = structuredClone(seedAutomations)
  let nextId = automations.reduce((max, a) => Math.max(max, a.id), 0) + 1
  // By rule id: when each run under way ends, and when the last one started. Neither is kept
  // in a file on the device, so a fresh store has run nothing.
  const runs = new Map<number, number[]>()
  const lastRun = new Map<number, number>()

  const mutating = new Set(['/save', '/delete', '/run', '/reboot'])

  function runsUnderWay(id: number): number[] {
    const t = now()
    const left = (runs.get(id) ?? []).filter((end) => end > t)
    runs.set(id, left)
    return left
  }

  function secondsSinceRun(id: number): number | null {
    const started = lastRun.get(id)
    // A clock that stepped back reads 0, as on the device.
    return started === undefined ? null : Math.max(0, Math.floor((now() - started) / 1000))
  }

  function handle(method: string, endpoint: string, search: URLSearchParams, body: string): MockResult {
    if (method.toUpperCase() !== (mutating.has(endpoint) ? 'POST' : 'GET')) {
      return { status: 405, body: { success: false, error: 'Method not allowed' } }
    }
    switch (endpoint) {
      case '/list':
        return {
          status: 200,
          body: {
            automations: automations.map((a) => ({
              id: a.id,
              name: a.name,
              enabled: a.enabled,
              trigger_count: a.triggers.length,
              action_count: a.actions.length,
              else_action_count: a.else_actions?.length ?? 0,
              mode: a.mode,
              built: buildError(a) === '',
              build_error: buildError(a),
              running: runsUnderWay(a.id).length > 0,
              last_run_s: secondsSinceRun(a.id)
            })),
            // The mock's store has room for every rule it holds.
            not_loaded: []
          }
        }

      case '/get': {
        const id = idParam(search)
        if (typeof id !== 'number') return id
        const found = automations.find((a) => a.id === id)
        return found
          ? { status: 200, body: found }
          : { status: 404, body: { success: false, error: 'Automation not found' } }
      }

      case '/entities':
        return { status: 200, body: seedEntities }

      case '/schema':
        return { status: 200, body: seedSchema }

      case '/export':
        // The mock's store has room for every rule it holds.
        return { status: 200, body: { version: 1, automations, not_loaded: [] } }

      case '/ping':
        return { status: 200, body: { status: 'ok' } }

      case '/reboot':
        // The device keeps neither across a boot.
        runs.clear()
        lastRun.clear()
        return { status: 200, body: { success: true, message: 'Rebooting device...' } }

      case '/save': {
        if (new TextEncoder().encode(body).length > MAX_BODY_BYTES) {
          return { status: 413, body: { success: false, error: 'Request body over 16 KiB' } }
        }
        if (!body) {
          return { status: 400, body: { success: false, error: 'Empty request body' } }
        }
        let parsed: unknown
        try {
          parsed = JSON.parse(body)
        } catch {
          return { status: 400, body: { success: false, error: 'JSON parse error' } }
        }
        // As the device: a name's length in characters, checked on the parsed body before the rule.
        const name = (parsed as { name?: unknown } | null)?.name
        if (typeof name === 'string' && !nameFits(name)) {
          return { status: 400, body: { success: false, error: `Name is longer than ${NAME_MAX_LENGTH} characters` } }
        }
        if (!validRule(parsed)) {
          return { status: 400, body: { success: false, error: 'Failed to parse automation config' } }
        }
        // The device fills the defaults a client leaves out.
        const cfg: AutomationConfig = { ...parsed, id: parsed.id ?? 0, enabled: parsed.enabled ?? true, mode: parsed.mode ?? 'single' }
        // An id no rule has first, then the rule limit, then a name clash by storage key, as the backend
        // checks them.
        if (cfg.id > 0 && !automations.some((a) => a.id === cfg.id)) {
          return { status: 404, body: { success: false, error: 'Automation not found' } }
        }
        if (cfg.id === 0 && automations.length >= MAX_RULES) {
          return {
            status: 507,
            body: { success: false, error: `This device allows ${MAX_RULES} automations; delete one to add another` }
          }
        }
        if (isNameTaken(cfg.name, cfg.id, automations)) {
          return {
            status: 400,
            body: { success: false, error: `An automation named "${cfg.name}" already exists` }
          }
        }
        // A name the rule already has passes, as on the device.
        const problem = automations.some((a) => a.id === cfg.id && a.name === cfg.name) ? '' : nameProblem(cfg.name)
        if (problem) return { status: 400, body: { success: false, error: problem } }
        // Fail closed: a rule naming what the device does not have is refused with the reason.
        const missing = buildError(cfg)
        if (missing) return { status: 400, body: { success: false, error: missing } }
        if (cfg.id > 0) {
          const i = automations.findIndex((a) => a.id === cfg.id)
          automations[i] = normalizeStored({ ...cfg })
          // The device rebuilds the rule: what it was running stops, when it last ran stays.
          runs.delete(cfg.id)
          return { status: 200, body: { success: true, message: 'Automation updated', persisted: true } }
        }
        const id = nextId++
        automations.push(normalizeStored({ ...cfg, id }))
        return { status: 200, body: { success: true, message: 'Automation created', id } }
      }

      case '/delete': {
        const id = idParam(search)
        if (typeof id !== 'number') return id
        const i = automations.findIndex((a) => a.id === id)
        if (i < 0) {
          return { status: 404, body: { success: false, error: 'Automation not found' } }
        }
        automations.splice(i, 1)
        runs.delete(id)
        lastRun.delete(id)
        // The mock's store never refuses a write, so a delete always lasts.
        return { status: 200, body: { success: true, message: 'Automation deleted', persisted: true } }
      }

      case '/run': {
        const id = idParam(search)
        if (typeof id !== 'number') return id
        const rule = automations.find((a) => a.id === id)
        if (!rule) return { status: 404, body: { success: false, error: 'Automation not found' } }
        const missing = buildError(rule)
        if (missing) return { status: 409, body: { success: false, error: `Automation cannot run: ${missing}` } }
        // Enabled or not, and whatever the condition says: the actions, as the mode allows. A
        // rule with a condition trigger plays the branch its condition gives on the device; with
        // no entity states here, the mock times it on the actions.
        let underWay = runsUnderWay(id)
        if (underWay.length > 0 && rule.mode === 'single') {
          return { status: 409, body: { success: false, error: 'Automation is already running' } }
        }
        if (underWay.length >= MAX_RUNS && rule.mode === 'parallel') {
          return {
            status: 409,
            body: { success: false, error: `Automation is already running ${MAX_RUNS} copies` }
          }
        }
        if (rule.mode === 'restart') underWay = []
        const t = now()
        runs.set(id, [...underWay, t + runLength(rule.actions)])
        // A run with nothing to play has not run.
        if (rule.actions.length > 0) lastRun.set(id, t)
        return { status: 200, body: { success: true, message: 'Automation started' } }
      }

      default:
        return { status: 404, body: { success: false, error: 'Unknown endpoint' } }
    }
  }

  return { handle }
}

export interface AutomationMockOptions extends AutomationMockStoreOptions {
  /**
   * URL prefix the SDK calls, WITHOUT the trailing endpoint. Default '/api'.
   * - Standalone editor (app served at the url_prefix root): '/api'.
   * - Dashboard embedding the editor as a sibling: '/automation-editor/api'.
   */
  apiBase?: string
}

// --- Transport: FetchImpl (programmatic / unit tests) ------------------------
/**
 * A `FetchImpl` backed by a fresh mock store — inject into createAutomationApi()
 * to exercise the SDK with no dev server:
 *   const api = createAutomationApi({ base: '/api', fetchImpl: createMockFetch() })
 */
export function createMockFetch(options: AutomationMockOptions = {}): FetchImpl {
  const apiBase = options.apiBase ?? '/api'
  const store = createAutomationMockStore(options)
  return async (url, init) => {
    const u = new URL(url, 'http://localhost')
    const endpoint = u.pathname.startsWith(apiBase) ? u.pathname.slice(apiBase.length) : u.pathname
    const body = typeof init?.body === 'string' ? init.body : ''
    const { status, body: payload } = store.handle(init?.method ?? 'GET', endpoint, u.searchParams, body)
    return new Response(JSON.stringify(payload), {
      status,
      headers: { 'Content-Type': 'application/json' }
    })
  }
}
