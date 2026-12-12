#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// Names are compared without case in Latin, Greek and Cyrillic, and as they are in any other
// script. The dashboard's clients fold with the same table (client/caseFold.ts): a browser knows
// more of Unicode than the device, and the two must never disagree on whether two names are one.
namespace esphome::case_fold {

// What `code_point` folds to: its simple case folding when the table has it, itself otherwise.
uint32_t fold_code_point(uint32_t code_point);

// `text` with every code point folded; bytes that are not well-formed UTF-8 stay as they are.
std::string fold_case(std::string_view text);

// Decodes the character at `*i` and moves past it; false on anything that is not UTF-8,
// overlong forms and surrogates included.
bool next_char(std::string_view text, size_t *i, uint32_t *out);

// The characters of `text`, as the rules and the schedules count a name's length; false for one
// that is not UTF-8, `chars` then counting those before the first byte that breaks it. `control`
// says whether a C0, DEL or C1 character is among them.
bool count_chars(std::string_view text, size_t *chars, bool *control);

// At most `chars` characters of `text`, never half of one; it stops where `text` is not UTF-8.
std::string cut_chars(std::string_view text, size_t chars);

}  // namespace esphome::case_fold
