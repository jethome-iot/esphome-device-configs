// meter_settings for a dev server's mock device, behind GET /meter and POST /meter/save and
// /reset: each phase's current transformer, with the firmware's refusals, in its order, with its
// codes and messages. The chip's own refusal is the firmware's gain and PGA rule over the phase's
// model; a current_peak threshold the gain cannot hold, and the 500s (a meter that failed its
// setup, a write the chip does not read back, a file not written), are device-only. Lives with the client it mocks so the two change together. No Vue, no app aliases
// and no timers, so node's test runner takes it as it is.
import type {
  MeterPga,
  MeterPhase,
  MeterPhaseName,
  MeterSettings,
  MeterTransformer
} from '../device/types'

export interface MockReply {
  status: number
  body: Record<string, unknown>
}

/** A phase with a current transformer, as the atm90e32's YAML describes it. */
export interface MeterPhaseModel {
  phase: MeterPhaseName
  /** The `current_transformer:` block's turns, phase_shift and pga. */
  defaults: MeterTransformer
  /** `gain_ct`, which holds for `referenceTurns` at `referencePga`. */
  referenceGain: number
  /** `reference_turns`; the default turns when left out. */
  referenceTurns?: number
  /** `reference_pga`. */
  referencePga: Exclude<MeterPga, 'auto'>
  /** `burden` in ohms and `pga_design_current` in amperes, which `auto` needs. */
  burden?: number
  designCurrent?: number
  /** The phase's own `phase_compensation`, in degrees, which the shift adds to. */
  boardPhase?: number
}

export interface MeterMockOptions {
  /** The phases with a transformer, in phase order. */
  phases: readonly MeterPhaseModel[]
  /** The meter's `line_frequency`; 50 when left out. */
  lineFrequency?: 50 | 60
  /** meter.json at power-on: what the user set, a field left out following the YAML. */
  stored?: ReadonlyArray<Partial<MeterTransformer> & { phase: MeterPhaseName }>
  /** `nostorage` (the partition did not mount), `badfile` (meter.json is there but did not load whole)
   *  or `busy` (the loop task misses every other request); anything else is a working device. */
  mode?: string
}

/** The most turns a transformer may have. */
export const MAX_TURNS = 100000

/** The PM380: ZEMCTK05 3000:1 on every phase, a 4.8 ohm burden, the PGA sized for 100 A. */
export const PM380_PHASES: readonly MeterPhaseModel[] = (['A', 'B', 'C'] as const).map((phase) => ({
  phase,
  defaults: { turns: 3000, phase_shift: 0, pga: 'auto' },
  referenceGain: 48995,
  referencePga: '4x',
  burden: 4.8,
  designCurrent: 100
}))

const NOT_ALLOWED: MockReply = { status: 405, body: { success: false, error: 'Method not allowed' } }
const PGA_CODES: Record<Exclude<MeterPga, 'auto'>, number> = { '1x': 0, '2x': 1, '4x': 2 }
const isPga = (pga: string): boolean => pga === 'auto' || Object.prototype.hasOwnProperty.call(PGA_CODES, pga)
// What the firmware's loader keeps of a meter.json record: one that sets something, each field valid
// as the float it reads.
const loads = (record: Partial<MeterTransformer>): boolean => {
  const turns = record.turns === undefined ? undefined : Math.fround(record.turns)
  return (
    Object.keys(record).length > 0 &&
    (turns === undefined || (Number.isFinite(turns) && turns > 0 && turns <= MAX_TURNS)) &&
    (record.phase_shift === undefined || Number.isFinite(Math.fround(record.phase_shift))) &&
    (record.pga === undefined || (typeof record.pga === 'string' && isPga(record.pga.toLowerCase())))
  )
}
// ArduinoJson writes a float with 6 decimals less one per integral digit past the first: 0.05 and
// 2987.35, not Math.fround's 0.05000000074505806 and 2987.35009765625. Turns and shifts stay within
// the range it writes without an exponent.
const onWire = (value: number): number => {
  const integralDigits = Math.max(1, String(Math.trunc(Math.abs(value))).length)
  return Number(value.toFixed(Math.max(0, 7 - integralDigits)))
}
// The ADC takes 720 mV rms at its input.
const ADC_INPUT_MAX_VRMS = 0.72

/** The firmware's current_transformer_gain(): whether some PGA gives the turns a 16-bit gain, and in
 *  auto keeps the design current within the ADC's range. */
export function chipTakes(model: MeterPhaseModel, turns: number, pga: MeterPga): boolean {
  const f = Math.fround
  const referenceTurns = f(model.referenceTurns ?? model.defaults.turns)
  const gainAt = (code: number) =>
    Math.round(
      (model.referenceGain * (f(turns) / referenceTurns) * 2 ** PGA_CODES[model.referencePga]) / 2 ** code
    )
  const fits = (gain: number) => gain >= 1 && gain <= 65535
  if (pga !== 'auto') return fits(gainAt(PGA_CODES[pga]))
  const burden = f(model.burden ?? 0)
  const current = f(model.designCurrent ?? 0)
  if (!(burden > 0) || !(current > 0)) return false
  for (let code = 2; code >= 0; code--) {
    if ((2 ** code * burden * current) / f(turns) < ADC_INPUT_MAX_VRMS && fits(gainAt(code))) return true
  }
  return false
}

export function createMeterMock(options: MeterMockOptions) {
  const mode = options.mode ?? ''
  const storage = mode !== 'nostorage'
  const fileLoaded = storage && mode !== 'badfile'
  const maxShift = Math.fround((255 * 360 * (options.lineFrequency ?? 50)) / 2.048e6)
  const model = (phase: MeterPhaseName) => options.phases.find((p) => p.phase === phase)

  // What the user set, per phase; a field left out follows the YAML.
  const records = new Map<MeterPhaseName, Partial<MeterTransformer>>()
  const merge = (m: MeterPhaseModel, record: Partial<MeterTransformer> = {}): MeterTransformer => ({
    ...m.defaults,
    ...record
  })
  const chipRuns = (m: MeterPhaseModel, t: MeterTransformer) =>
    chipTakes(m, t.turns, t.pga) && Math.abs(Math.fround((m.boardPhase ?? 0) + t.phase_shift)) <= maxShift
  // Records the chip does not run at boot: kept, and the YAML values run until a change or a reset.
  const waiting = new Set<MeterPhaseName>()
  // Neither a partition that did not mount nor a file that did not load gives the boot any record.
  // A file with a record the firmware skips or a phase listed twice runs what it read and is not
  // written over, as one that did not load.
  let whole = true
  const listed = new Set<MeterPhaseName>()
  if (fileLoaded) {
    for (const { phase, ...record } of options.stored ?? []) {
      const m = model(phase)
      if (!loads(record)) {
        whole = false
        continue
      }
      if (listed.has(phase)) whole = false
      listed.add(phase)
      if (!m) continue
      const kept = { ...record }
      if (kept.turns !== undefined) kept.turns = Math.fround(kept.turns)
      if (kept.phase_shift !== undefined) kept.phase_shift = Math.fround(kept.phase_shift)
      // The firmware reads a stored pga in any case, and answers it in lower case.
      if (kept.pga !== undefined) kept.pga = kept.pga.toLowerCase() as MeterPga
      // Of two records for one phase the later wins, as in the firmware.
      records.set(phase, kept)
      waiting.delete(phase)
      if (!chipRuns(m, merge(m, kept))) waiting.add(phase)
    }
  }

  const missed = { read: false, write: false }
  const busy = (kind: keyof typeof missed) => {
    if (mode !== 'busy') return false
    missed[kind] = !missed[kind]
    return missed[kind]
  }
  const refuse = (status: number, error: string): MockReply => ({ status, body: { success: false, error } })

  function settings(): MeterSettings {
    const phases: MeterPhase[] = options.phases.map((m) => {
      const runs = waiting.has(m.phase) ? m.defaults : merge(m, records.get(m.phase))
      return {
        phase: m.phase,
        ...runs,
        turns: onWire(runs.turns),
        phase_shift: onWire(runs.phase_shift),
        defaults: { ...m.defaults },
        stored: records.has(m.phase),
        applied: !waiting.has(m.phase)
      }
    })
    return { phases, limits: { turns_max: MAX_TURNS, phase_shift_max: onWire(maxShift) }, can_save: fileLoaded && whole }
  }
  const ok = (): MockReply => ({ status: 200, body: settings() as unknown as Record<string, unknown> })

  /** GET /meter */
  function get(): MockReply {
    if (busy('read')) return refuse(503, 'Device busy')
    return ok()
  }

  /** The body as the firmware's read_json_body_ takes it: an object, or `Invalid JSON`. */
  function parse(raw: string): Record<string, unknown> | null {
    try {
      const value: unknown = JSON.parse(raw)
      return value !== null && typeof value === 'object' && !Array.isArray(value)
        ? (value as Record<string, unknown>)
        : null
    } catch {
      return null
    }
  }

  /** What every POST checks first, in the firmware's order: the body, the storage, the file, the
   *  phase. */
  function request(raw: string): { body: Record<string, unknown>; phase: MeterPhaseName } | MockReply {
    const body = parse(raw)
    if (!body) return refuse(400, 'Invalid JSON')
    if (!storage) return refuse(503, 'Meter settings storage unavailable')
    if (!fileLoaded || !whole) return refuse(503, 'meter.json did not load whole; fix it and reboot')
    const phase = typeof body.phase === 'string' ? body.phase.toUpperCase() : ''
    if (phase !== 'A' && phase !== 'B' && phase !== 'C') return refuse(400, "'phase' must be A, B or C")
    return { body, phase }
  }

  const noTransformer = (phase: MeterPhaseName) => refuse(400, `Phase ${phase} has no current transformer`)
  const turnsError = `'turns' must be above 0 and at most ${MAX_TURNS}`

  /** POST /meter/save, from its raw body. */
  function save(raw: string): MockReply {
    const req = request(raw)
    if ('status' in req) return req
    const { body, phase } = req
    const update: Partial<MeterTransformer> = {}
    if ('turns' in body) {
      if (typeof body.turns !== 'number') return refuse(400, turnsError)
      update.turns = Math.fround(body.turns)
    }
    if ('phase_shift' in body) {
      if (typeof body.phase_shift !== 'number') return refuse(400, "'phase_shift' must be a number of degrees")
      update.phase_shift = Math.fround(body.phase_shift)
    }
    if ('pga' in body) {
      const pga = typeof body.pga === 'string' ? body.pga.toLowerCase() : ''
      if (!isPga(pga)) return refuse(400, "'pga' must be auto, 1x, 2x or 4x")
      update.pga = pga as MeterPga
    }
    if (busy('write')) return refuse(503, 'Device busy')
    const m = model(phase)
    if (!m) return noTransformer(phase)
    if (Object.keys(update).length === 0) return refuse(400, 'Nothing to change: give turns, phase_shift or pga')
    if (update.turns !== undefined && !(Number.isFinite(update.turns) && update.turns > 0 && update.turns <= MAX_TURNS))
      return refuse(400, turnsError)
    if (update.phase_shift !== undefined && !Number.isFinite(update.phase_shift))
      return refuse(400, "'phase_shift' must be a number of degrees")
    // Over what is shown while the chip does not run the record; the whole setting replaces it.
    const record = { ...(waiting.has(phase) ? m.defaults : records.get(phase)), ...update }
    const next = merge(m, record)
    if (!chipRuns(m, next))
      return refuse(
        400,
        `The meter refused phase ${phase} at ${next.turns.toFixed(2)} turns, phase shift ` +
          `${next.phase_shift.toFixed(3)}, PGA ${next.pga}; the device log says why`
      )
    records.set(phase, record)
    waiting.delete(phase)
    return ok()
  }

  /** POST /meter/reset, from its raw body. */
  function reset(raw: string): MockReply {
    const req = request(raw)
    if ('status' in req) return req
    if (busy('write')) return refuse(503, 'Device busy')
    const m = model(req.phase)
    if (!m) return noTransformer(req.phase)
    const yaml = m.defaults
    if (!chipRuns(m, yaml))
      return refuse(
        400,
        `The meter refused phase ${req.phase} at ${yaml.turns.toFixed(2)} turns, phase shift ` +
          `${yaml.phase_shift.toFixed(3)}, PGA ${yaml.pga}; the device log says why`
      )
    records.delete(req.phase)
    waiting.delete(req.phase)
    return ok()
  }

  /** One request below `/api/device/`; `null` for a route that is not one of these three. */
  function handle(method: string, route: string, raw = ''): MockReply | null {
    if (route === 'meter') return method === 'GET' ? get() : NOT_ALLOWED
    if (route === 'meter/save') return method === 'POST' ? save(raw) : NOT_ALLOWED
    if (route === 'meter/reset') return method === 'POST' ? reset(raw) : NOT_ALLOWED
    return null
  }

  return { get, save, reset, handle }
}
