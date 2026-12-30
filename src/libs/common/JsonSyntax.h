#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace hm {

// What a reader checks of a text before it hands it to a JSON library.
//
// JSON-GLib reads more than JSON, and what more depends on its version. 1.8 reads `010` as eight, `0x10` as
// sixteen, a number no 64-bit integer holds as another number, strings in single quotes, comments, and a second
// value behind the first, which it drops. 1.10 refuses some of these and reads the second value as an array of
// both. A text that passes here is read alike by both, and as any other JSON reader reads it.
struct JsonSyntax {
  // Arrays and objects inside one another, the outermost counted.
  size_t maximum_depth = 64;
  // Whether one object may name a member twice. A library then keeps the last value.
  bool repeated_members = false;
};

// Empty when `text` is one JSON value as RFC 8259 writes it, with nothing before or after it but blanks.
// Otherwise what is wrong and the byte it was found at, counted from one, and nothing of the text itself.
//
// Four rules are stricter than the RFC, because the libraries behind this cannot hold what it allows: a number
// written without a fraction or an exponent fits a signed 64-bit integer; a number written with one is a double
// that is neither infinite nor too small to tell from zero; no string holds the character U+0000, however it
// is written; and a \u escape that is half of a surrogate pair stands beside its other half.
std::string JsonSyntaxError(std::string_view text, const JsonSyntax& rules = {});

} // namespace hm
