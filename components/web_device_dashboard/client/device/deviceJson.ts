// JSON as the device's ArduinoJson reads and writes it, for the mock: an object's members in
// their order (JavaScript objects put index-like keys first), a number's kind as written (1.0 is
// a float, never an int64_t), more than 10 nested arrays and objects refused as the whole
// document, and the escapes serializeJson() writes. The grammar is plain JSON with nothing after
// the value, where ArduinoJson takes more (single quotes, bare keys) and stops reading at the
// value's end. Dependency-free.

/** ArduinoJson's DEFAULT_NESTING_LIMIT: a deeper container fails the whole document. */
export const JSON_NESTING_LIMIT = 10

/** A number as written: `integer` when it is digits alone and fits an int64_t or uint64_t. */
// Fields set in the constructor's body: node's type stripping takes no parameter properties.
export class JsonNumber {
  readonly value: number
  readonly text: string
  readonly integer: boolean

  constructor(value: number, text: string, integer: boolean) {
    this.value = value
    this.text = text
    this.integer = integer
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

const SIMPLE_ESCAPES: Record<string, string> = { '"': '"', '\\': '\\', '/': '/', b: '\b', f: '\f', n: '\n', r: '\r', t: '\t' }
const INTEGER = /^-?\d+$/
const NUMBER = /^-?(0|[1-9]\d*)(\.\d+)?([eE][+-]?\d+)?/

/** The document; undefined when it is not JSON or nests too deep. Text after the value is refused. */
export function readJson(text: string): JsonNode | undefined {
  let i = 0
  const space = () => {
    while (i < text.length && ' \t\n\r'.includes(text[i]!)) i++
  }
  const fail = (): never => {
    throw new SyntaxError()
  }
  const string = (): string => {
    let out = ''
    for (i++; text[i] !== '"'; ) {
      const c = text[i]
      if (c === undefined || c < ' ') fail()
      if (c !== '\\') {
        out += c
        i++
        continue
      }
      const e = text[i + 1]!
      const hex = text.slice(i + 2, i + 6)
      if (e in SIMPLE_ESCAPES) {
        out += SIMPLE_ESCAPES[e]
        i += 2
      } else if (e === 'u' && /^[0-9a-fA-F]{4}$/.test(hex)) {
        out += String.fromCharCode(parseInt(hex, 16))
        i += 6
      } else fail()
    }
    i++
    return out
  }
  const value = (depth: number): JsonNode => {
    space()
    const c = text[i]
    if (c === '{' || c === '[') {
      if (depth >= JSON_NESTING_LIMIT) fail()
      i++
      space()
      const close = c === '{' ? '}' : ']'
      const members: Array<[string, JsonNode]> = []
      const items: JsonNode[] = []
      if (text[i] === close) {
        i++
      } else {
        for (;;) {
          if (c === '{') {
            space()
            if (text[i] !== '"') fail()
            const key = string()
            space()
            if (text[i++] !== ':') fail()
            const v = value(depth + 1)
            const at = members.findIndex(([k]) => k === key)
            if (at < 0) members.push([key, v])
            else members[at] = [key, v]
          } else {
            items.push(value(depth + 1))
          }
          space()
          const sep = text[i++]
          if (sep === close) break
          if (sep !== ',') fail()
        }
      }
      return c === '{' ? new JsonObject(members) : items
    }
    if (c === '"') return string()
    for (const [word, v] of [['true', true], ['false', false], ['null', null]] as const) {
      if (text.startsWith(word, i)) {
        i += word.length
        return v
      }
    }
    const m = NUMBER.exec(text.slice(i))
    if (!m) fail()
    const token = m![0]
    i += token.length
    const n = INTEGER.test(token) ? BigInt(token) : null
    const integer = n !== null && n >= -(2n ** 63n) && n < 2n ** 64n
    return new JsonNumber(Number(token), token, integer)
  }
  try {
    const out = value(0)
    space()
    return i === text.length ? out : undefined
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

/** A plain value as the device would have read it: a whole number an integer while it fits an
 *  int64_t or a uint64_t, as JSON.stringify() writes it; a larger one a float. */
export function nodeOf(value: unknown): JsonNode {
  if (typeof value === 'number') {
    if (!Number.isInteger(value)) return new JsonNumber(value, String(value), false)
    const n = BigInt(value)
    return new JsonNumber(value, n.toString(), n >= -(2n ** 63n) && n < 2n ** 64n)
  }
  if (Array.isArray(value)) return value.map(nodeOf)
  if (value !== null && typeof value === 'object') {
    return new JsonObject(Object.entries(value).map(([k, v]) => [k, nodeOf(v)]))
  }
  return value as JsonNode
}

// serializeJson()'s escapes: the two-character ones and NUL; every other byte as it is.
const ESCAPES: Record<string, string> = { '"': '\\"', '\\': '\\\\', '\b': '\\b', '\f': '\\f', '\n': '\\n', '\r': '\\r', '\t': '\\t', '\0': '\\u0000' }
const quoted = (s: string): string => `"${s.replace(/["\\\b\f\n\r\t\0]/g, (c) => ESCAPES[c]!)}"`

/** serializeJson(): compact, members in their order. */
export function writeJson(node: JsonNode): string {
  if (node === null) return 'null'
  if (typeof node === 'boolean') return node ? 'true' : 'false'
  if (typeof node === 'string') return quoted(node)
  if (node instanceof JsonNumber) return node.integer ? BigInt(node.text).toString() : JSON.stringify(node.value)
  if (node instanceof JsonObject) return `{${node.members.map(([k, v]) => `${quoted(k)}:${writeJson(v)}`).join(',')}}`
  return `[${node.map(writeJson).join(',')}]`
}
