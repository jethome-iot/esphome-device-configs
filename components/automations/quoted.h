#pragma once

#include <algorithm>
#include <cstddef>
#include <string>

namespace esphome::automations {

/// How much of a thermostat id or a preset key a message quotes: enough to tell which one, never
/// the 16 KiB a rule's file may hold. A message carrying all of it would need a block of its own size, twice
/// over while it is put together.
static constexpr size_t QUOTED_MAX = 64;

/// `text` in double quotes, cut after QUOTED_MAX bytes at a character boundary and marked with
/// an ellipsis when it was longer.
inline std::string quoted(const std::string &text) {
  size_t n = std::min(text.size(), QUOTED_MAX);
  // Not inside a UTF-8 sequence: back up over its continuation bytes.
  if (n < text.size()) {
    while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80)
      n--;
  }
  std::string out;
  out.reserve(n + 5);
  out += '"';
  out.append(text, 0, n);
  if (n < text.size())
    out += "\xE2\x80\xA6";
  out += '"';
  return out;
}

}  // namespace esphome::automations
