// JSON as the device's ArduinoJson 7.4.3 reads and writes it, for the mock. deserializeJson()
// takes more than plain JSON: single quotes, bare keys, a raw control character in a string,
// numbers such as +1, 01, .5 and 1., and anything after the value unless the value is a number.
// A NUL ends the text, as the device's reader hands one over as the end. A number becomes an
// integer, a float or a double as parseNumber() makes it, a \u escape a code point as
// Utf16::Codepoint pairs it, an object keeps its members in their order (JavaScript objects put
// index-like keys first), and more than 10 nested arrays and objects fail the whole document.
// writeJson() is serializeJson(): its escapes, and its numbers. Dependency-free.

/** ArduinoJson's DEFAULT_NESTING_LIMIT: a deeper container fails the whole document. */
export const JSON_NESTING_LIMIT = 10

/** A number as the device holds it: an integer while it is digits alone and fits an int64_t or
 *  a uint64_t, else a float, or a double where a float would not hold the value. */
// Fields set in the constructor's body: node's type stripping takes no parameter properties.
export class JsonNumber {
  /** The value; an integer's is exact only up to 2^53, its `text` always. */
  readonly value: number
  /** An integer's digits; a float's text as written. */
  readonly text: string
  readonly integer: boolean
  /** Held as a double: serializeJson() writes one with 9 decimal places, a float with 6. */
  readonly double: boolean

  constructor(value: number, text: string, integer: boolean, double = false) {
    this.value = value
    this.text = text
    this.integer = integer
    this.double = double
  }

  /** is<int64_t>(): an integer from -2^63 to 2^63 - 1. */
  isInt64(): boolean {
    if (!this.integer) return false
    const n = BigInt(this.text)
    return n >= -(2n ** 63n) && n < 2n ** 63n
  }
}

/** An object, its members in their order; a repeated key keeps its first place and its last value. */
export class JsonObject {
  readonly members: Array<[string, JsonNode]>

  constructor(members: Array<[string, JsonNode]>) {
    this.members = members
  }

  get(key: string): JsonNode | undefined {
    return this.members.find(([k]) => k === key)?.[1]
  }

  has(key: string): boolean {
    return this.members.some(([k]) => k === key)
  }
}

export type JsonNode = null | boolean | string | JsonNumber | JsonNode[] | JsonObject

// --- Numbers: parseNumber() and make_float() (Numbers/parseNumber.hpp, FloatTraits.hpp) ---------

const UINT64_MAX = 2n ** 64n - 1n
const DOUBLE_MANTISSA_MAX = 2n ** 52n - 1n
const FLOAT_MANTISSA_MAX = 2n ** 23n - 1n
const DOUBLE_EXPONENT_MAX = 308
const FLOAT_EXPONENT_MAX = 38
// FloatTraits' tables; the float ones are these rounded to a float.
const POWERS = [1e1, 1e2, 1e4, 1e8, 1e16, 1e32, 1e64, 1e128, 1e256]
const NEGATIVE_POWERS = [1e-1, 1e-2, 1e-4, 1e-8, 1e-16, 1e-32, 1e-64, 1e-128, 1e-256]

// One multiplication per bit of the exponent, each rounded, so a result can miss the nearest
// float or double by a step, as the device's does.
function makeFloat(m: number, e: number, single: boolean): number {
  const powers = e > 0 ? POWERS : NEGATIVE_POWERS
  for (let index = 0, n = Math.abs(e); n !== 0; index++, n >>= 1) {
    if (index >= (single ? 6 : 9)) return NaN
    if (n & 1) m = single ? Math.fround(m * Math.fround(powers[index]!)) : m * powers[index]!
  }
  return m
}

const integerNumber = (n: bigint): JsonNumber => new JsonNumber(Number(n), n.toString(), true)

// setFloat(): a double that a float holds exactly is stored as a float (Variant/VariantImpl.hpp).
const floatNumber = (value: number, text: string): JsonNumber =>
  new JsonNumber(value, text, false, Math.fround(value) !== value)

function parseNumber(s: string): JsonNumber | undefined {
  let i = 0
  const negative = s[0] === '-'
  if (s[0] === '-' || s[0] === '+') i++
  const digit = (): number => {
    const d = s.charCodeAt(i) - 48
    return d >= 0 && d <= 9 ? d : -1
  }
  if (digit() < 0 && s[i] !== '.') return undefined

  let mantissa = 0n
  let offset = 0
  // As the device: a digit that would overflow stays unread, after the mantissa took its place.
  for (let d = digit(); d >= 0; i++, d = digit()) {
    if (mantissa > UINT64_MAX / 10n) break
    mantissa *= 10n
    if (mantissa > UINT64_MAX - BigInt(d)) break
    mantissa += BigInt(d)
  }
  if (i === s.length) {
    if (!negative) return integerNumber(mantissa)
    if (mantissa <= 2n ** 63n) return integerNumber(-mantissa)
  }
  while (mantissa > DOUBLE_MANTISSA_MAX) {
    mantissa /= 10n
    offset++
  }
  for (; digit() >= 0; i++) offset++
  if (s[i] === '.') {
    i++
    for (let d = digit(); d >= 0; i++, d = digit()) {
      if (mantissa < DOUBLE_MANTISSA_MAX / 10n) {
        mantissa = mantissa * 10n + BigInt(d)
        offset--
      }
    }
  }
  let exponent = 0
  if (s[i] === 'e' || s[i] === 'E') {
    i++
    const negativeExponent = s[i] === '-'
    if (s[i] === '-' || s[i] === '+') i++
    for (let d = digit(); d >= 0; i++, d = digit()) {
      exponent = exponent * 10 + d
      if (exponent + offset > DOUBLE_EXPONENT_MAX) {
        const limit = negativeExponent ? 0 : Infinity
        return floatNumber(negative ? -limit : limit, s)
      }
    }
    if (negativeExponent) exponent = -exponent
  }
  exponent += offset
  if (i !== s.length) return undefined

  const isDouble = exponent < -FLOAT_EXPONENT_MAX || exponent > FLOAT_EXPONENT_MAX || mantissa > FLOAT_MANTISSA_MAX
  const magnitude = makeFloat(Number(mantissa), exponent, !isDouble)
  return floatNumber(negative ? -magnitude : magnitude, s)
}

// --- Reading: JsonDeserializer -------------------------------------------------------------

const UNESCAPES: Record<string, string> = { '/': '/', "'": "'", '"': '"', '\\': '\\', b: '\b', f: '\f', n: '\n', r: '\r', t: '\t' }
const NUMBER_CHAR = /^[0-9+\-.eE]$/
const BARE_KEY_CHAR = /^[0-9A-Z_`a-z]$/
// parseNumericValue()'s buffer: a longer number leaves a character unread, which fails it.
const NUMBER_MAX = 63

// decodeHex(), which takes ':' to '?' as 10 to 15 and '`' as 9 besides the hex digits.
function hexValue(c: string): number | undefined {
  const code = c.charCodeAt(0)
  if (code === 0 || code > 0x7f) return undefined
  const v = (code < 0x41 ? code - 0x30 : (code & ~0x20) - 0x41 + 10) & 0xff
  return v <= 15 ? v : undefined
}

/** The document; undefined where deserializeJson() fails, a container nesting too deep included. */
export function readJson(text: string): JsonNode | undefined {
  let i = 0
  const current = (): string => text[i] ?? '\0'
  const fail = (): never => {
    throw new SyntaxError()
  }
  // The end of the text is an error wherever the deserializer skips spaces.
  const space = () => {
    for (let c = current(); c !== '\0'; c = current()) {
      if (c !== ' ' && c !== '\t' && c !== '\r' && c !== '\n') return
      i++
    }
    fail()
  }
  const string = (): string => {
    const stop = current()
    let out = ''
    // Utf16::Codepoint: a high surrogate waits unwritten, and a low one pairs with the last
    // high one this string had, or with none.
    let high = 0
    for (i++; ; ) {
      let c = current()
      i++
      if (c === stop) return out
      if (c === '\0') fail()
      if (c === '\\') {
        c = current()
        if (c === '\0') fail()
        if (c === 'u') {
          let unit = 0
          for (let k = 0; k < 4; k++) {
            i++
            unit = (unit << 4) | (hexValue(current()) ?? fail())
          }
          i++
          if (unit >= 0xd800 && unit < 0xdc00) high = unit & 0x3ff
          else if (unit >= 0xdc00 && unit < 0xe000) out += String.fromCodePoint(0x10000 + ((high << 10) | (unit & 0x3ff)))
          else out += String.fromCharCode(unit)
          continue
        }
        c = UNESCAPES[c] ?? fail()
        i++
      }
      out += c
    }
  }
  const bareKey = (): string => {
    const start = i
    while (BARE_KEY_CHAR.test(current())) i++
    if (i === start) fail()
    return text.slice(start, i)
  }
  const keyword = <T>(word: string, v: T): T => {
    for (const c of word) {
      if (current() !== c) fail()
      i++
    }
    return v
  }
  const number = (): JsonNumber => {
    const start = i
    while (i - start < NUMBER_MAX && NUMBER_CHAR.test(current())) i++
    return parseNumber(text.slice(start, i)) ?? fail()
  }
  const value = (depth: number): JsonNode => {
    space()
    const c = current()
    if (c === '{' || c === '[') {
      if (depth >= JSON_NESTING_LIMIT) fail()
      i++
      space()
      const close = c === '{' ? '}' : ']'
      const members: Array<[string, JsonNode]> = []
      const items: JsonNode[] = []
      if (current() === close) {
        i++
      } else {
        for (;;) {
          if (c === '{') {
            const key = current() === '"' || current() === "'" ? string() : bareKey()
            space()
            if (current() !== ':') fail()
            i++
            const v = value(depth + 1)
            const at = members.findIndex(([k]) => k === key)
            if (at < 0) members.push([key, v])
            else members[at] = [key, v]
          } else {
            items.push(value(depth + 1))
          }
          space()
          const sep = current()
          i++
          if (sep === close) break
          if (sep !== ',') fail()
          if (c === '{') space()
        }
      }
      return c === '{' ? new JsonObject(members) : items
    }
    if (c === '"' || c === "'") return string()
    if (c === 't') return keyword('true', true)
    if (c === 'f') return keyword('false', false)
    if (c === 'n') return keyword('null', null)
    return number()
  }
  try {
    const out = value(0)
    // Nothing after the value is read, but a number has to end the text (JsonDeserializer.hpp:37).
    return out instanceof JsonNumber && current() !== '\0' ? undefined : out
  } catch {
    return undefined
  }
}

/** A plain JavaScript value of the node. */
export function plainJson(node: JsonNode): unknown {
  if (node instanceof JsonNumber) return node.value
  if (node instanceof JsonObject) return Object.fromEntries(node.members.map(([k, v]) => [k, plainJson(v)]))
  if (Array.isArray(node)) return node.map(plainJson)
  return node
}

/** A plain value as the device reads the text JSON.stringify() writes of it: an undefined member
 *  left out, NaN a null, a number of the kind parseNumber() gives it. Throws where
 *  JSON.stringify() does (a bigint) or writes nothing, and on nesting the device refuses. */
export function nodeOf(value: unknown): JsonNode {
  const text = JSON.stringify(value)
  if (text === undefined) throw new TypeError(`${typeof value} is no JSON value`)
  const node = readJson(text)
  if (node === undefined) throw new RangeError(`nested deeper than ${JSON_NESTING_LIMIT}`)
  return node
}

// --- Writing: serializeJson() -------------------------------------------------------------

// serializeJson()'s escapes: the two-character ones and NUL; every other byte as it is.
const ESCAPES: Record<string, string> = { '"': '\\"', '\\': '\\\\', '\b': '\\b', '\f': '\\f', '\n': '\\n', '\r': '\\r', '\t': '\\t', '\0': '\\u0000' }
const quoted = (s: string): string => `"${s.replace(/["\\\b\f\n\r\t\0]/g, (c) => ESCAPES[c]!)}"`

// FloatParts' normalize(), in double whichever type the value had.
function normalize(value: number): [number, number] {
  let index = 8
  let bit = 1 << index
  let powersOf10 = 0
  if (value >= 1e7) {
    for (; index >= 0; index--, bit >>= 1) {
      if (value >= POWERS[index]!) {
        value *= NEGATIVE_POWERS[index]!
        powersOf10 += bit
      }
    }
  }
  if (value > 0 && value <= 1e-5) {
    for (; index >= 0; index--, bit >>= 1) {
      if (value < NEGATIVE_POWERS[index]! * 10) {
        value *= POWERS[index]!
        powersOf10 -= bit
      }
    }
  }
  return [value, powersOf10]
}

/** TextFormatter::writeFloat(): 6 decimal places for a float, 9 for a double, fewer by the
 *  integral digits, trailing zeros dropped; an exponent from 1e7 and up to 1e-5; NaN and the
 *  infinities as null, and -0 as 0. */
export function writeFloat(value: number, double: boolean): string {
  if (!Number.isFinite(value)) return 'null'
  const sign = value < 0 ? '-' : ''
  const [normal, powersOf10] = normalize(Math.abs(value))
  let exponent = powersOf10
  let places = double ? 9 : 6
  let maxDecimal = 10 ** places
  let integral = Math.trunc(normal)
  for (let tmp = integral; tmp >= 10; tmp = Math.floor(tmp / 10)) {
    maxDecimal /= 10
    places--
  }
  let remainder = (normal - integral) * maxDecimal
  let decimal = Math.trunc(remainder)
  remainder -= decimal
  decimal += Math.trunc(remainder * 2)
  if (decimal >= maxDecimal) {
    decimal = 0
    integral++
    if (exponent !== 0 && integral >= 10) {
      exponent++
      integral = 1
    }
  }
  while (decimal % 10 === 0 && places > 0) {
    decimal /= 10
    places--
  }
  const fraction = places > 0 ? `.${String(decimal).padStart(places, '0')}` : ''
  return `${sign}${integral}${fraction}${exponent !== 0 ? `e${exponent}` : ''}`
}

/** serializeJson(): compact, members in their order. */
export function writeJson(node: JsonNode): string {
  if (node === null) return 'null'
  if (typeof node === 'boolean') return node ? 'true' : 'false'
  if (typeof node === 'string') return quoted(node)
  if (node instanceof JsonNumber) return node.integer ? BigInt(node.text).toString() : writeFloat(node.value, node.double)
  if (node instanceof JsonObject) return `{${node.members.map(([k, v]) => `${quoted(k)}:${writeJson(v)}`).join(',')}}`
  return `[${node.map(writeJson).join(',')}]`
}
