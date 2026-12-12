#include "meter_cal.h"

#include <ArduinoJson.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <utility>

namespace esphome::meter_calibration {

const char *outcome_str(Outcome outcome) {
  switch (outcome) {
    case Outcome::OK:
      return "ok";
    case Outcome::NO_RECORD:
      return "no record";
    case Outcome::CORRUPT:
      return "corrupt";
    case Outcome::UNSUPPORTED:
      return "unsupported";
    case Outcome::FOREIGN:
      return "foreign";
    case Outcome::UNREADABLE:
      return "unreadable";
  }
  return "unknown";
}

// --- RFC 8259, strictly ---
//
// ArduinoJson parses more than JSON: single quotes, bare keys, trailing bytes. A file that only it
// reads is corrupt to the format, so the text is checked here first. ArduinoJson also keeps the
// last of two equal keys without a word, so the keys are counted here and compared with what it
// kept.

// Deeper than any version 1 file (two levels) and than the nesting the parse below allows.
static constexpr int MAX_DEPTH = 16;

namespace {

struct Scanner {
  const uint8_t *at;
  const uint8_t *end;
  size_t keys{0};

  bool done() const { return this->at >= this->end; }
  uint8_t peek() const { return this->done() ? 0 : *this->at; }
  void skip_space() {
    while (!this->done() && (*this->at == ' ' || *this->at == '\t' || *this->at == '\n' || *this->at == '\r'))
      this->at++;
  }
  bool take(uint8_t c) {
    if (this->peek() != c)
      return false;
    this->at++;
    return true;
  }

  static bool is_hex(uint8_t c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
  static bool is_continuation(uint8_t c) { return (c & 0xC0) == 0x80; }

  // One UTF-8 sequence past a lead byte of 0x80 or more: no overlong form, no surrogate, nothing
  // past U+10FFFF.
  bool take_utf8(uint8_t lead) {
    size_t more;
    uint8_t low = 0x80, high = 0xBF;
    if (lead >= 0xC2 && lead <= 0xDF) {
      more = 1;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
      more = 2;
      if (lead == 0xE0)
        low = 0xA0;
      if (lead == 0xED)
        high = 0x9F;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
      more = 3;
      if (lead == 0xF0)
        low = 0x90;
      if (lead == 0xF4)
        high = 0x8F;
    } else {
      return false;
    }
    for (size_t i = 0; i < more; i++) {
      if (this->done())
        return false;
      const uint8_t c = *this->at++;
      if (i == 0 ? (c < low || c > high) : !is_continuation(c))
        return false;
    }
    return true;
  }

  bool string() {
    if (!this->take('"'))
      return false;
    while (!this->done()) {
      const uint8_t c = *this->at++;
      if (c == '"')
        return true;
      if (c < 0x20)
        return false;
      if (c == '\\') {
        if (this->done())
          return false;
        const uint8_t e = *this->at++;
        if (e == 'u') {
          for (int i = 0; i < 4; i++) {
            if (this->done() || !is_hex(*this->at++))
              return false;
          }
        } else if (std::strchr("\"\\/bfnrt", e) == nullptr || e == 0) {
          return false;
        }
      } else if (c >= 0x80 && !this->take_utf8(c)) {
        return false;
      }
    }
    return false;
  }

  bool digits() {
    if (this->done() || *this->at < '0' || *this->at > '9')
      return false;
    while (!this->done() && *this->at >= '0' && *this->at <= '9')
      this->at++;
    return true;
  }

  bool number() {
    this->take('-');
    if (this->take('0')) {
      if (!this->done() && *this->at >= '0' && *this->at <= '9')
        return false;  // no leading zero
    } else if (!this->digits()) {
      return false;
    }
    if (this->take('.') && !this->digits())
      return false;
    if (this->take('e') || this->take('E')) {
      if (!this->take('+'))
        this->take('-');
      if (!this->digits())
        return false;
    }
    return true;
  }

  bool literal(const char *word) {
    const size_t len = std::strlen(word);
    if (static_cast<size_t>(this->end - this->at) < len || std::memcmp(this->at, word, len) != 0)
      return false;
    this->at += len;
    return true;
  }

  bool value(int depth) {
    this->skip_space();
    switch (this->peek()) {
      case '{':
        return depth < MAX_DEPTH && this->object(depth + 1);
      case '[':
        return depth < MAX_DEPTH && this->array(depth + 1);
      case '"':
        return this->string();
      case 't':
        return this->literal("true");
      case 'f':
        return this->literal("false");
      case 'n':
        return this->literal("null");
      default:
        return this->number();
    }
  }

  bool object(int depth) {
    this->at++;  // '{'
    this->skip_space();
    if (this->take('}'))
      return true;
    for (;;) {
      this->skip_space();
      if (!this->string())
        return false;
      this->keys++;
      this->skip_space();
      if (!this->take(':') || !this->value(depth))
        return false;
      this->skip_space();
      if (this->take('}'))
        return true;
      if (!this->take(','))
        return false;
    }
  }

  bool array(int depth) {
    this->at++;  // '['
    this->skip_space();
    if (this->take(']'))
      return true;
    for (;;) {
      if (!this->value(depth))
        return false;
      this->skip_space();
      if (this->take(']'))
        return true;
      if (!this->take(','))
        return false;
    }
  }
};

// The keys ArduinoJson kept, every object counted.
size_t count_keys(JsonVariantConst v) {
  size_t n = 0;
  if (v.is<JsonObjectConst>()) {
    for (JsonPairConst pair : v.as<JsonObjectConst>())
      n += 1 + count_keys(pair.value());
  } else if (v.is<JsonArrayConst>()) {
    for (JsonVariantConst item : v.as<JsonArrayConst>())
      n += count_keys(item);
  }
  return n;
}

// --- Version 1's schema (meter-calibration-v1.schema.json) ---

bool is_text(const char *s) {
  for (; *s != '\0'; s++) {
    if (*s < 0x20 || *s > 0x7E)
      return false;
  }
  return true;
}

// Integers are written without a fraction or exponent, so a number that has one is not an integer.
bool read_int(JsonVariantConst v, int64_t min, int64_t max, int64_t &out) {
  if (!v.is<int64_t>())
    return false;
  const int64_t x = v.as<int64_t>();
  if (x < min || x > max)
    return false;
  out = x;
  return true;
}

bool read_text(JsonVariantConst v, size_t min_len, size_t max_len, std::string &out) {
  if (!v.is<const char *>())
    return false;
  const char *s = v.as<const char *>();
  const size_t len = std::strlen(s);
  // A NUL inside the JSON string would end it early here: compare with the length ArduinoJson knows.
  if (len != v.as<JsonString>().size() || len < min_len || len > max_len || !is_text(s))
    return false;
  out = s;
  return true;
}

template<typename T> bool read_ints(JsonVariantConst v, int64_t min, int64_t max, Triple<T> &out) {
  if (!v.is<JsonArrayConst>() || v.size() != PHASES)
    return false;
  for (size_t i = 0; i < PHASES; i++) {
    int64_t x;
    if (!read_int(v[i], min, max, x))
      return false;
    out[i] = static_cast<T>(x);
  }
  return true;
}

bool read_numbers(JsonVariantConst v, Triple<float> &out) {
  if (!v.is<JsonArrayConst>() || v.size() != PHASES)
    return false;
  for (size_t i = 0; i < PHASES; i++) {
    if (!v[i].is<double>())
      return false;
    out[i] = v[i].as<float>();
  }
  return true;
}

const char *const ROOT_KEYS[] = {
    "format_version", "chip",           "board_model",       "board_revision",   "board_serial",
    "ref_voltage_mv", "ref_current_ua", "i_scale_ratio",     "line_freq_hz",     "line_verified",
    "ambient_temp_c", "station_id",     "ref_instrument_id", "timestamp_unix_s", "operator_code",
    "atm90e32as",
};
const char *const BODY_KEYS[] = {
    "pga_gain", "ugain",      "igain",   "uoffset",     "ioffset",       "poffset",       "qoffset",
    "pqgain",   "phi_cycles", "plconst", "err_pf1_pct", "err_pf05l_pct", "err_worst_pct",
};

// The key is in the object. A JSON key may hold a NUL, so the length counts too.
bool present(JsonObjectConst object, const char *key) {
  const size_t len = std::strlen(key);
  for (JsonPairConst pair : object) {
    if (pair.key().size() == len && std::strcmp(pair.key().c_str(), key) == 0)
      return true;
  }
  return false;
}

template<size_t N> bool unknown_key(JsonObjectConst object, const char *const (&known)[N], std::string &reason) {
  for (JsonPairConst pair : object) {
    const char *key = pair.key().c_str();
    // A key with a NUL in it would otherwise pass for the name before the NUL.
    if (std::strlen(key) != pair.key().size() ||
        std::none_of(std::begin(known), std::end(known), [key](const char *k) { return std::strcmp(k, key) == 0; })) {
      reason = std::string("unknown key '") + key + "'";
      return true;
    }
  }
  return false;
}

Outcome corrupt(std::string &reason, const std::string &why) {
  reason = why;
  return Outcome::CORRUPT;
}

Outcome bad(std::string &reason, const char *key, const char *what) {
  return corrupt(reason, std::string("'") + key + "' " + what);
}

// Step 10: the version 1 schema over a root that passed steps 7-9.
Outcome check_schema(JsonObjectConst root, MeterCal &cal, std::string &reason) {
  if (unknown_key(root, ROOT_KEYS, reason))
    return Outcome::CORRUPT;
  for (const char *key : ROOT_KEYS) {
    if (root[key].isNull())
      return bad(reason, key, "is missing");
  }
  constexpr int64_t U32 = 4294967295LL;
  int64_t freq;
  if (!read_text(root["board_model"], 1, SIZE_MAX, cal.board_model))
    return bad(reason, "board_model", "is not printable ASCII text");
  if (!read_text(root["board_revision"], 1, SIZE_MAX, cal.board_revision))
    return bad(reason, "board_revision", "is not printable ASCII text");
  if (!read_text(root["board_serial"], 1, 32, cal.board_serial))
    return bad(reason, "board_serial", "is not printable ASCII text of 1-32 characters");
  if (!read_text(root["station_id"], 1, SIZE_MAX, cal.station_id))
    return bad(reason, "station_id", "is not printable ASCII text");
  if (!read_text(root["ref_instrument_id"], 0, SIZE_MAX, cal.ref_instrument_id))
    return bad(reason, "ref_instrument_id", "is not printable ASCII text");
  if (!read_int(root["ref_voltage_mv"], 1, U32, cal.ref_voltage_mv))
    return bad(reason, "ref_voltage_mv", "is not an integer of 1-4294967295");
  if (!read_int(root["ref_current_ua"], 1, U32, cal.ref_current_ua))
    return bad(reason, "ref_current_ua", "is not an integer of 1-4294967295");
  if (!read_int(root["i_scale_ratio"], 1, 65535, cal.i_scale_ratio))
    return bad(reason, "i_scale_ratio", "is not an integer of 1-65535");
  if (!read_int(root["line_freq_hz"], 50, 60, freq) || (freq != 50 && freq != 60))
    return bad(reason, "line_freq_hz", "is not 50 or 60");
  cal.line_freq_hz = static_cast<int>(freq);
  if (!root["line_verified"].is<bool>())
    return bad(reason, "line_verified", "is not a boolean");
  cal.line_verified = root["line_verified"].as<bool>();
  if (!root["ambient_temp_c"].is<double>())
    return bad(reason, "ambient_temp_c", "is not a number");
  cal.ambient_temp_c = root["ambient_temp_c"].as<double>();
  if (!read_int(root["timestamp_unix_s"], 0, INT64_MAX, cal.timestamp_unix_s))
    return bad(reason, "timestamp_unix_s", "is not an integer of 0 or more");
  if (!read_int(root["operator_code"], 0, U32, cal.operator_code))
    return bad(reason, "operator_code", "is not an integer of 0-4294967295");

  if (!root["atm90e32as"].is<JsonObjectConst>())
    return bad(reason, "atm90e32as", "is not an object");
  JsonObjectConst body = root["atm90e32as"];
  if (unknown_key(body, BODY_KEYS, reason)) {
    reason += " in atm90e32as";
    return Outcome::CORRUPT;
  }
  // Present, whatever its value: a null is a key of the wrong type, not a group left out.
  auto has = [&body](const char *key) { return present(body, key); };
  if (!has("pga_gain"))
    return bad(reason, "pga_gain", "is missing");
  if (!read_ints(body["pga_gain"], 1, 4, cal.pga_gain) ||
      std::any_of(cal.pga_gain.begin(), cal.pga_gain.end(), [](uint8_t g) { return g == 3; }))
    return bad(reason, "pga_gain", "is not three of 1, 2 or 4");
  // A group is calibrated when its keys are present; one key of two is a writer's error.
  for (const auto &pair :
       {std::make_pair("ugain", "igain"), std::make_pair("uoffset", "ioffset"), std::make_pair("poffset", "qoffset")}) {
    if (has(pair.first) != has(pair.second))
      return corrupt(reason, std::string("'") + pair.first + "' and '" + pair.second + "' are not both there");
  }
  auto u16 = [&](const char *key, optional<Triple<uint16_t>> &out) {
    if (!has(key))
      return true;
    Triple<uint16_t> v;
    if (!read_ints(body[key], 1, 65535, v))
      return false;
    out = v;
    return true;
  };
  auto i16 = [&](const char *key, int64_t limit_low, int64_t limit_high, optional<Triple<int16_t>> &out) {
    if (!has(key))
      return true;
    Triple<int16_t> v;
    if (!read_ints(body[key], limit_low, limit_high, v))
      return false;
    out = v;
    return true;
  };
  auto pct = [&](const char *key, optional<Triple<float>> &out) {
    if (!has(key))
      return true;
    Triple<float> v;
    if (!read_numbers(body[key], v))
      return false;
    out = v;
    return true;
  };
  if (!u16("ugain", cal.ugain))
    return bad(reason, "ugain", "is not three integers of 1-65535");
  if (!u16("igain", cal.igain))
    return bad(reason, "igain", "is not three integers of 1-65535");
  const std::pair<const char *, optional<Triple<int16_t>> *> words[] = {
      {"uoffset", &cal.uoffset}, {"ioffset", &cal.ioffset}, {"poffset", &cal.poffset},
      {"qoffset", &cal.qoffset}, {"pqgain", &cal.pqgain},
  };
  for (const auto &word : words) {
    if (!i16(word.first, -32768, 32767, *word.second))
      return bad(reason, word.first, "is not three integers of -32768-32767");
  }
  if (!i16("phi_cycles", -255, 255, cal.phi_cycles))
    return bad(reason, "phi_cycles", "is not three integers of -255-255");
  if (has("plconst")) {
    int64_t plconst;
    if (!read_int(body["plconst"], 1, 4294967295LL, plconst))
      return bad(reason, "plconst", "is not an integer of 1-4294967295");
    cal.plconst = static_cast<uint32_t>(plconst);
  }
  if (!pct("err_pf1_pct", cal.err_pf1_pct))
    return bad(reason, "err_pf1_pct", "is not three numbers");
  if (!pct("err_pf05l_pct", cal.err_pf05l_pct))
    return bad(reason, "err_pf05l_pct", "is not three numbers");
  if (!pct("err_worst_pct", cal.err_worst_pct))
    return bad(reason, "err_worst_pct", "is not three numbers");
  return Outcome::OK;
}

}  // namespace

Outcome parse_file(const uint8_t *data, size_t size, MeterCal &out, std::string &reason,
                   ArduinoJson::Allocator *allocator) {
  // Step 6: an erased or zeroed file is no record.
  if (std::all_of(data, data + size, [](uint8_t b) { return b == 0x00; }) ||
      std::all_of(data, data + size, [](uint8_t b) { return b == 0xFF; })) {
    reason = "the file is empty";
    return Outcome::NO_RECORD;
  }
  // Step 7.
  if (size > MAX_FILE_SIZE)
    return corrupt(reason, "larger than 2048 bytes");
  Scanner scan{data, data + size};
  if (!scan.value(0))
    return corrupt(reason, "not JSON");
  scan.skip_space();
  if (!scan.done())
    return corrupt(reason, "not JSON: bytes after the value");
  JsonDocument doc = allocator != nullptr ? JsonDocument(allocator) : JsonDocument();
  const DeserializationError error =
      deserializeJson(doc, reinterpret_cast<const char *>(data), size, DeserializationOption::NestingLimit(MAX_DEPTH));
  // The scanner took the bytes as JSON: a parser short of heap says nothing about the file.
  if (error == DeserializationError::NoMemory) {
    reason = "no memory to parse it";
    return Outcome::UNREADABLE;
  }
  if (error)
    return corrupt(reason, std::string("not JSON: ") + error.c_str());
  if (count_keys(doc.as<JsonVariantConst>()) != scan.keys)
    return corrupt(reason, "a duplicate key");
  if (!doc.is<JsonObjectConst>())
    return corrupt(reason, "the root is not an object");
  JsonObjectConst root = doc.as<JsonObjectConst>();
  // Steps 8 and 9: the version and the chip decide how the rest reads, so they come first.
  if (root["format_version"].isNull() || !root["format_version"].is<int64_t>())
    return corrupt(reason, "'format_version' is missing or not an integer");
  if (root["format_version"].as<int64_t>() != FORMAT_VERSION) {
    reason = "format version " + std::to_string(root["format_version"].as<int64_t>());
    return Outcome::UNSUPPORTED;
  }
  if (!root["chip"].is<const char *>())
    return corrupt(reason, "'chip' is missing or not a string");
  // Compared with its JSON length: "atm90e32as\u0000x" is another chip.
  const JsonString chip = root["chip"].as<JsonString>();
  if (chip.size() != std::strlen(CHIP) || std::strcmp(chip.c_str(), CHIP) != 0) {
    reason = std::string("chip '") + chip.c_str() + "'";
    return Outcome::UNSUPPORTED;
  }
  // Step 10.
  MeterCal cal;
  const Outcome outcome = check_schema(root, cal, reason);
  if (outcome == Outcome::OK)
    out = std::move(cal);
  return outcome;
}

Outcome check_board(const MeterCal &cal, uint8_t header_version, const std::string &header_serial,
                    const std::string &board_model, std::string &reason) {
  if (header_version != HEADER_VERSION_V4) {
    reason = "the board header is v" + std::to_string(header_version) + ", which carries no board serial";
    return Outcome::FOREIGN;
  }
  if (cal.board_serial != header_serial) {
    reason = "it is board " + cal.board_serial + "'s, this is " + header_serial;
    return Outcome::FOREIGN;
  }
  if (!board_model.empty() && cal.board_model != board_model) {
    reason = "it is for " + cal.board_model + ", this firmware for " + board_model;
    return Outcome::FOREIGN;
  }
  return Outcome::OK;
}

}  // namespace esphome::meter_calibration
