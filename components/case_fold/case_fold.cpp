#include "case_fold.h"
#include <algorithm>
#include <iterator>
#include "case_fold_table.h"

namespace esphome::case_fold {

namespace {

// The sequence of one to three bytes at `i` and its code point, or 0 when there is none there.
// Nothing at U+10000 or above folds, so a four-byte one passes byte by byte.
size_t decode(std::string_view text, size_t i, uint32_t *code_point) {
  const auto lead = static_cast<uint8_t>(text[i]);
  if (lead < 0x80) {
    *code_point = lead;
    return 1;
  }
  size_t length;
  // An overlong form is not UTF-8 and passes as it is. A surrogate decodes, but nothing there
  // folds.
  uint8_t low = 0x80;
  if (lead >= 0xC2 && lead <= 0xDF) {
    length = 2;
  } else if (lead >= 0xE0 && lead <= 0xEF) {
    length = 3;
    if (lead == 0xE0)
      low = 0xA0;
  } else {
    return 0;
  }
  if (text.size() - i < length)
    return 0;
  uint32_t value = lead & (0x7F >> length);
  for (size_t k = 1; k < length; k++) {
    const auto next = static_cast<uint8_t>(text[i + k]);
    if (next < (k == 1 ? low : 0x80) || next > 0xBF)
      return 0;
    value = (value << 6) | (next & 0x3F);
  }
  *code_point = value;
  return length;
}

// Two or three bytes: the table is 16-bit, and nothing but ASCII folds into ASCII.
void append_utf8(std::string &out, uint32_t code_point) {
  if (code_point < 0x800) {
    out += static_cast<char>(0xC0 | (code_point >> 6));
  } else {
    out += static_cast<char>(0xE0 | (code_point >> 12));
    out += static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
  }
  out += static_cast<char>(0x80 | (code_point & 0x3F));
}

}  // namespace

uint32_t fold_code_point(uint32_t code_point) {
  // Only the last range that starts at or before the code point can hold it.
  const auto *after = std::upper_bound(std::begin(FOLD_RANGES), std::end(FOLD_RANGES), code_point,
                                       [](uint32_t c, const FoldRange &range) { return c < range.first; });
  if (after == std::begin(FOLD_RANGES))
    return code_point;
  const FoldRange &range = *std::prev(after);
  if (code_point > range.last || (code_point - range.first) % range.stride != 0)
    return code_point;
  return static_cast<uint32_t>(static_cast<int32_t>(code_point) + range.delta);
}

std::string fold_case(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size();) {
    uint32_t code_point = 0;
    const size_t length = decode(text, i, &code_point);
    if (length == 0) {
      out += text[i++];
      continue;
    }
    const uint32_t folded = fold_code_point(code_point);
    if (folded == code_point) {
      out.append(text.data() + i, length);
    } else if (folded < 0x80) {
      out += static_cast<char>(folded);
    } else {
      append_utf8(out, folded);
    }
    i += length;
  }
  return out;
}

bool next_char(std::string_view text, size_t *i, uint32_t *out) {
  const auto lead = static_cast<unsigned char>(text[*i]);
  size_t width;
  uint32_t value;
  uint32_t least;
  if (lead < 0x80) {
    *out = lead;
    *i += 1;
    return true;
  }
  if ((lead & 0xE0) == 0xC0) {
    width = 2;
    value = lead & 0x1F;
    least = 0x80;
  } else if ((lead & 0xF0) == 0xE0) {
    width = 3;
    value = lead & 0x0F;
    least = 0x800;
  } else if ((lead & 0xF8) == 0xF0) {
    width = 4;
    value = lead & 0x07;
    least = 0x10000;
  } else {
    return false;
  }
  if (*i + width > text.size())
    return false;
  for (size_t k = 1; k < width; k++) {
    const auto next = static_cast<unsigned char>(text[*i + k]);
    if ((next & 0xC0) != 0x80)
      return false;
    value = (value << 6) | (next & 0x3F);
  }
  if (value < least || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF))
    return false;
  *out = value;
  *i += width;
  return true;
}

bool count_chars(std::string_view text, size_t *chars, bool *control) {
  *chars = 0;
  *control = false;
  for (size_t i = 0; i < text.size(); (*chars)++) {
    uint32_t c;
    if (!next_char(text, &i, &c))
      return false;
    *control = *control || c < 0x20 || (c >= 0x7F && c <= 0x9F);
  }
  return true;
}

std::string cut_chars(std::string_view text, size_t chars) {
  size_t i = 0;
  for (size_t n = 0; n < chars && i < text.size(); n++) {
    uint32_t c;
    if (!next_char(text, &i, &c))
      break;
  }
  return std::string(text.substr(0, i));
}

}  // namespace esphome::case_fold
