#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include "esphome/core/optional.h"
#include "slot_config.h"

namespace esphome::mqtt_subscriptions {

// mqtt_config holds the client's max_payload_size to this, so a larger message never gets here
// (#367); a client without that cap still has nothing larger read.
static constexpr size_t PAYLOAD_MAX = 2048;
// What a slot keeps of its last message, for the dashboard.
static constexpr size_t RAW_MAX = 64;
static constexpr size_t TEXT_MAX = 255;
// A slot's error for a message whose copy, or the block its start is kept in, would not fit the
// largest free block: std::string and std::vector abort without one, so the message is not read and
// the slot keeps its value. Short enough for std::string's own buffer, so saying so takes no block
// either.
extern const char *const NO_ROOM;

// One message as every slot on its topic reads it: the JSON is parsed once, by the first slot
// that has a path. `room` gives the largest free block now: asked at each copy, after the parse
// and the slots before have taken theirs.
class Message {
 public:
  explicit Message(const std::string &payload, std::function<size_t()> room = nullptr)
      : payload_(payload), room_(std::move(room)) {}

  const std::string &payload() const { return this->payload_; }
  // The parsed payload, nullptr when it is not JSON.
  const JsonDocument *json();
  // Whether a string of `size` bytes and its nul fit the room.
  bool fits(size_t size) const { return !this->room_ || size < this->room_(); }

 protected:
  const std::string &payload_;
  std::function<size_t()> room_;
  std::unique_ptr<Document> document_;
  bool parsed_{false};
};

// NaN is unknown: an empty payload, a null-like value, or one that failed to read.
struct NumberReading {
  float value;
  std::string error;
};
// No value is unknown.
struct BinaryReading {
  optional<bool> value;
  std::string error;
};
// No value leaves the text sensor as it was.
struct TextReading {
  optional<std::string> value;
  std::string error;
};

NumberReading read_number(Message &message, const std::string &json_path);
BinaryReading read_binary(Message &message, const std::string &json_path, const std::string &payload_on,
                          const std::string &payload_off);
TextReading read_text(Message &message, const std::string &json_path);

// The first RAW_MAX bytes into `out`, cut on a character, with stray bytes and control characters
// as '?' (tabs and line breaks as spaces); returns how many it wrote. Takes nothing from the heap.
size_t raw_preview(const std::string &payload, std::span<char, RAW_MAX> out);

// Well-formed UTF-8: no overlong forms, surrogates, code points past U+10FFFF or cut sequences.
bool utf8_valid(const std::string &text);
// The length of the longest prefix of at most `max_bytes` that ends on a character boundary.
size_t utf8_cut(const std::string &text, size_t max_bytes);

}  // namespace esphome::mqtt_subscriptions
