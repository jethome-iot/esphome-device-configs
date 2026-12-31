#include "payload.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include "esphome/components/mqtt_config/mqtt_record.h"

namespace esphome::mqtt_subscriptions {

static const char *const TOO_LARGE = "message over 2 KiB";
const char *const NO_ROOM = "low on memory";

const JsonDocument *Message::json() {
  if (!this->parsed_) {
    this->parsed_ = true;
    auto document = std::make_unique<Document>();
    if (!deserializeJson(document->doc, this->payload_.data(), this->payload_.size()))
      this->document_ = std::move(document);
  }
  return this->document_ == nullptr ? nullptr : &this->document_->doc;
}

bool utf8_valid(const std::string &text) {
  const auto *p = reinterpret_cast<const uint8_t *>(text.data());
  const auto *end = p + text.size();
  while (p < end) {
    uint32_t cp;
    const size_t len = mqtt_config::utf8_sequence(p, end, cp);
    if (len == 0)
      return false;
    p += len;
  }
  return true;
}

size_t utf8_cut(const std::string &text, size_t max_bytes) {
  if (text.size() <= max_bytes)
    return text.size();
  size_t cut = max_bytes;
  while (cut > 0 && (static_cast<uint8_t>(text[cut]) & 0xC0) == 0x80)
    cut--;
  return cut;
}

size_t raw_preview(const std::string &payload, std::span<char, RAW_MAX> out) {
  size_t written = 0;
  const auto *p = reinterpret_cast<const uint8_t *>(payload.data());
  const auto *end = p + payload.size();
  while (p < end) {
    uint32_t cp;
    const size_t len = mqtt_config::utf8_sequence(p, end, cp);
    const char *piece;
    size_t piece_len = 1;
    if (len == 0) {
      piece = "?";
      p++;
    } else {
      if (cp == '\t' || cp == '\n' || cp == '\r') {
        piece = " ";
      } else if (cp < 0x20 || (cp >= 0x7F && cp <= 0x9F)) {
        piece = "?";
      } else {
        piece = reinterpret_cast<const char *>(p);
        piece_len = len;
      }
      p += len;
    }
    if (written + piece_len > out.size())
      break;
    std::memcpy(out.data() + written, piece, piece_len);
    written += piece_len;
  }
  return written;
}

namespace {

// Where a slot's value sits in a message: the JSON value at its path, or the payload's text.
struct Located {
  std::string error;
  bool json{false};
  JsonVariantConst value;
  std::string text;
};

bool all_digits(const std::string &key) {
  return !key.empty() && std::all_of(key.begin(), key.end(), [](char c) { return c >= '0' && c <= '9'; });
}

Located locate(Message &message, const std::string &json_path) {
  Located out;
  if (json_path.empty()) {
    if (!message.fits(message.payload().size())) {
      out.error = NO_ROOM;
      return out;
    }
    out.text = trim_ascii(message.payload());
    return out;
  }
  const JsonDocument *document = message.json();
  if (document == nullptr) {
    out.error = "not JSON";
    return out;
  }
  JsonVariantConst node = document->as<JsonVariantConst>();
  size_t start = 0;
  while (true) {
    const size_t dot = json_path.find('.', start);
    const std::string key = json_path.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
    if (node.is<JsonArrayConst>()) {
      // Nine digits always fit; a longer index is past any array a message can hold.
      node = all_digits(key) && key.size() <= 9
                 ? node.as<JsonArrayConst>()[static_cast<size_t>(std::strtoul(key.c_str(), nullptr, 10))]
                 : JsonVariantConst();
    } else if (node.is<JsonObjectConst>()) {
      node = node.as<JsonObjectConst>()[key];
    } else {
      node = JsonVariantConst();
    }
    if (node.isUnbound()) {
      out.error = "key '" + json_path + "' not found";
      return out;
    }
    if (dot == std::string::npos)
      break;
    start = dot + 1;
  }
  out.json = true;
  out.value = node;
  return out;
}

bool null_like(const std::string &text) {
  for (const char *word : {"", "nan", "none", "null", "unknown", "unavailable"}) {
    if (equal_ignoring_case(text, word))
      return true;
  }
  return false;
}

float finite_or_nan(float value) { return std::isfinite(value) ? value : NAN; }

// trim_ascii() in place: a second block for the trimmed copy is what fits() does not count.
void trim_in_place(std::string &text) {
  const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; };
  size_t end = text.size();
  while (end > 0 && blank(text[end - 1]))
    end--;
  size_t begin = 0;
  while (begin < end && blank(text[begin]))
    begin++;
  text.erase(end);
  text.erase(0, begin);
}

// The string a JSON value serializes to, in a block of its own size; NO_ROOM when none fits.
std::string serialized(const Message &message, JsonVariantConst value, std::string &error) {
  std::string text;
  const size_t size = measureJson(value);
  if (!message.fits(size)) {
    error = NO_ROOM;
    return text;
  }
  text.reserve(size);
  serializeJson(value, text);
  return text;
}

NumberReading number_from_text(std::string text) {
  trim_in_place(text);
  if (null_like(text))
    return {NAN, ""};
  char *end = nullptr;
  const float value = std::strtof(text.c_str(), &end);
  // The whole text: strtof stops at a NUL inside it as at its end.
  if (end == text.c_str() || end != text.c_str() + text.size())
    return {NAN, "not a number"};
  return {finite_or_nan(value), ""};
}

}  // namespace

NumberReading read_number(Message &message, const std::string &json_path) {
  if (message.payload().size() > PAYLOAD_MAX)
    return {NAN, TOO_LARGE};
  if (message.payload().empty())
    return {NAN, ""};  // a cleared retained message
  Located at = locate(message, json_path);
  if (!at.error.empty())
    return {NAN, at.error};
  if (!at.json)
    return number_from_text(std::move(at.text));
  const JsonVariantConst value = at.value;
  if (value.isNull())
    return {NAN, ""};
  if (value.is<bool>())
    return {value.as<bool>() ? 1.0f : 0.0f, ""};
  if (value.is<float>())
    return {finite_or_nan(value.as<float>()), ""};
  if (value.is<const char *>()) {
    if (!message.fits(value.as<JsonString>().size()))
      return {NAN, NO_ROOM};
    return number_from_text(value.as<std::string>());
  }
  return {NAN, "not a number"};
}

BinaryReading read_binary(Message &message, const std::string &json_path, const std::string &payload_on,
                          const std::string &payload_off) {
  if (message.payload().size() > PAYLOAD_MAX)
    return {{}, TOO_LARGE};
  if (message.payload().empty())
    return {{}, ""};
  Located at = locate(message, json_path);
  if (!at.error.empty())
    return {{}, at.error};
  std::string text;
  optional<bool> literal;
  if (at.json) {
    if (at.value.isNull())
      return {{}, ""};
    if (at.value.is<const char *>()) {
      if (!message.fits(at.value.as<JsonString>().size()))
        return {{}, NO_ROOM};
      text = at.value.as<std::string>();
    } else {
      std::string error;
      text = serialized(message, at.value, error);
      if (!error.empty())
        return {{}, error};
      if (at.value.is<bool>())
        literal = at.value.as<bool>();
    }
  } else {
    // The message as sent first: a payload with a space at an end matches only so. Then trimmed.
    if (equal_ignoring_case(message.payload(), payload_on))
      return {true, ""};
    if (equal_ignoring_case(message.payload(), payload_off))
      return {false, ""};
    text = std::move(at.text);
    // A payload of just `true` or `false` is a JSON bool as well.
    if (text == "true") {
      literal = true;
    } else if (text == "false") {
      literal = false;
    }
  }
  // The payloads first, so a slot can read a bool the other way round.
  if (equal_ignoring_case(text, payload_on))
    return {true, ""};
  if (equal_ignoring_case(text, payload_off))
    return {false, ""};
  if (literal.has_value())
    return {literal, ""};
  return {{}, "neither ON nor OFF"};
}

TextReading read_text(Message &message, const std::string &json_path) {
  if (message.payload().size() > PAYLOAD_MAX)
    return {{}, TOO_LARGE};
  if (message.payload().empty())
    return {std::string(), ""};
  Located at = locate(message, json_path);
  if (!at.error.empty())
    return {{}, at.error};
  std::string text;
  if (!at.json) {
    text = std::move(at.text);
  } else if (at.value.is<const char *>()) {
    if (!message.fits(at.value.as<JsonString>().size()))
      return {{}, NO_ROOM};
    text = at.value.as<std::string>();
  } else {
    std::string error;
    text = serialized(message, at.value, error);
    if (!error.empty())
      return {{}, error};
  }
  if (!utf8_valid(text))
    return {{}, "not UTF-8"};
  text.resize(utf8_cut(text, TEXT_MAX));
  return {std::move(text), ""};
}

}  // namespace esphome::mqtt_subscriptions
