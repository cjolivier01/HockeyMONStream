#include "hstream/src/libs/common/JsonSyntax.h"

#include <charconv>
#include <cstdint>
#include <set>
#include <system_error>

namespace hm {
namespace {

class Checker {
 public:
  Checker(std::string_view text, const JsonSyntax& rules) : text_(text), rules_(rules) {}

  std::string Check() {
    Blanks();
    if (!Value(1))
      return error_;
    Blanks();
    if (at_ != text_.size())
      Fail("something follows the value");
    return error_;
  }

 private:
  // The first fault stands: what is said later of the same text is a consequence of it.
  bool Fail(const char* what) {
    if (error_.empty())
      error_ = "byte " + std::to_string(at_ + 1) + ": " + what;
    return false;
  }
  bool More() const {
    return at_ < text_.size();
  }
  // Past the text's end this is a NUL, which is no character of the grammar.
  char Peek() const {
    return More() ? text_[at_] : '\0';
  }
  void Blanks() {
    while (More() && (text_[at_] == ' ' || text_[at_] == '\t' || text_[at_] == '\n' || text_[at_] == '\r'))
      ++at_;
  }
  bool Digit() const {
    return Peek() >= '0' && Peek() <= '9';
  }

  bool Value(size_t depth) {
    switch (Peek()) {
      case '{':
        return Object(depth);
      case '[':
        return Array(depth);
      case '"':
        return String(nullptr);
      case 't':
        return Word("true");
      case 'f':
        return Word("false");
      case 'n':
        return Word("null");
      default:
        if (Peek() == '-' || Digit())
          return Number();
        return Fail(More() ? "a value is expected here" : "the text ends where a value is expected");
    }
  }

  bool Word(std::string_view word) {
    if (text_.substr(at_, word.size()) != word)
      return Fail("a value is expected here");
    at_ += word.size();
    return true;
  }

  bool Number() {
    const size_t begin = at_;
    const bool negative = Peek() == '-';
    if (negative)
      ++at_;
    if (!Digit())
      return Fail("a number needs a digit here");
    const size_t digits = at_;
    if (Peek() == '0') {
      ++at_;
      if (Digit()) {
        at_ = digits;
        return Fail("a number does not begin with a zero");
      }
    } else {
      while (Digit())
        ++at_;
    }
    bool integer = true;
    const size_t whole_end = at_;
    if (Peek() == '.') {
      integer = false;
      ++at_;
      if (!Digit())
        return Fail("a number needs a digit after its point");
      while (Digit())
        ++at_;
    }
    if (Peek() == 'e' || Peek() == 'E') {
      integer = false;
      ++at_;
      if (Peek() == '+' || Peek() == '-')
        ++at_;
      if (!Digit())
        return Fail("a number needs a digit in its exponent");
      while (Digit())
        ++at_;
    }
    if (integer) {
      // The largest magnitude a signed 64-bit integer holds: one more below zero than above it.
      const uint64_t limit = uint64_t{9223372036854775807} + (negative ? 1 : 0);
      uint64_t magnitude = 0;
      for (size_t i = digits; i < whole_end; ++i) {
        const uint64_t digit = static_cast<uint64_t>(text_[i] - '0');
        if (magnitude > (limit - digit) / 10) {
          at_ = begin;
          return Fail("a whole number does not fit 64 bits");
        }
        magnitude = magnitude * 10 + digit;
      }
      return true;
    }
    double value = 0;
    const auto parsed = std::from_chars(text_.data() + begin, text_.data() + at_, value);
    if (parsed.ec != std::errc()) {
      at_ = begin;
      return Fail("a number is outside what a double holds");
    }
    return true;
  }

  static int Hex(char character) {
    if (character >= '0' && character <= '9')
      return character - '0';
    if (character >= 'a' && character <= 'f')
      return character - 'a' + 10;
    if (character >= 'A' && character <= 'F')
      return character - 'A' + 10;
    return -1;
  }

  // The four hexadecimal digits of a \u escape, the `\u` already read. -1 when they are not four.
  int Unit() {
    int unit = 0;
    for (int i = 0; i < 4; ++i) {
      const int digit = Hex(Peek());
      if (digit < 0) {
        Fail("a \\u escape needs four hexadecimal digits");
        return -1;
      }
      unit = unit * 16 + digit;
      ++at_;
    }
    return unit;
  }

  static void Append(std::string* out, uint32_t point) {
    if (!out)
      return;
    if (point < 0x80) {
      out->push_back(static_cast<char>(point));
    } else if (point < 0x800) {
      out->push_back(static_cast<char>(0xC0 | (point >> 6)));
      out->push_back(static_cast<char>(0x80 | (point & 0x3F)));
    } else if (point < 0x10000) {
      out->push_back(static_cast<char>(0xE0 | (point >> 12)));
      out->push_back(static_cast<char>(0x80 | ((point >> 6) & 0x3F)));
      out->push_back(static_cast<char>(0x80 | (point & 0x3F)));
    } else {
      out->push_back(static_cast<char>(0xF0 | (point >> 18)));
      out->push_back(static_cast<char>(0x80 | ((point >> 12) & 0x3F)));
      out->push_back(static_cast<char>(0x80 | ((point >> 6) & 0x3F)));
      out->push_back(static_cast<char>(0x80 | (point & 0x3F)));
    }
  }

  // One character that the text holds as UTF-8 bytes, the first of them `lead` and 0x80 or above.
  bool Bytes(unsigned char lead, std::string* out) {
    const size_t begin = at_;
    // The bytes that may follow a lead byte: well-formed UTF-8 has no overlong form, no half of a surrogate
    // pair and nothing above U+10FFFF.
    int more = 0;
    unsigned char low = 0x80, high = 0xBF;
    if (lead >= 0xC2 && lead <= 0xDF) {
      more = 1;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
      more = 2;
      low = lead == 0xE0 ? 0xA0 : 0x80;
      high = lead == 0xED ? 0x9F : 0xBF;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
      more = 3;
      low = lead == 0xF0 ? 0x90 : 0x80;
      high = lead == 0xF4 ? 0x8F : 0xBF;
    } else {
      return Fail("a string is not UTF-8 here");
    }
    ++at_;
    for (int i = 0; i < more; ++i) {
      const unsigned char next = static_cast<unsigned char>(Peek());
      if (!More() || next < low || next > high) {
        at_ = begin;
        return Fail("a string is not UTF-8 here");
      }
      low = 0x80;
      high = 0xBF;
      ++at_;
    }
    if (out)
      out->append(text_.substr(begin, at_ - begin));
    return true;
  }

  // A string, its opening quote at the cursor. `out`, where it is given, gets the characters it stands for.
  bool String(std::string* out) {
    ++at_;
    while (true) {
      if (!More())
        return Fail("the text ends inside a string");
      const unsigned char character = static_cast<unsigned char>(text_[at_]);
      if (character == '"') {
        ++at_;
        return true;
      }
      if (character < 0x20)
        return Fail("a string holds a control character that is not escaped");
      if (character >= 0x80) {
        if (!Bytes(character, out))
          return false;
        continue;
      }
      ++at_;
      if (character != '\\') {
        if (out)
          out->push_back(static_cast<char>(character));
        continue;
      }
      const size_t escape = at_ - 1;
      const char kind = Peek();
      ++at_;
      const char* plain = "\"\\/";
      if (kind != '\0' && (kind == plain[0] || kind == plain[1] || kind == plain[2])) {
        if (out)
          out->push_back(kind);
      } else if (kind == 'b' || kind == 'f' || kind == 'n' || kind == 'r' || kind == 't') {
        if (out)
          out->push_back(kind == 'b' ? '\b' : kind == 'f' ? '\f' : kind == 'n' ? '\n' : kind == 'r' ? '\r' : '\t');
      } else if (kind == 'u') {
        const int unit = Unit();
        if (unit < 0)
          return false;
        uint32_t point = static_cast<uint32_t>(unit);
        if (unit >= 0xD800 && unit <= 0xDBFF) {
          if (text_.substr(at_, 2) != "\\u") {
            at_ = escape;
            return Fail("half of a surrogate pair stands alone");
          }
          at_ += 2;
          const int second = Unit();
          if (second < 0)
            return false;
          if (second < 0xDC00 || second > 0xDFFF) {
            at_ = escape;
            return Fail("half of a surrogate pair stands alone");
          }
          point = 0x10000 + ((point - 0xD800) << 10) + static_cast<uint32_t>(second - 0xDC00);
        } else if (unit >= 0xDC00 && unit <= 0xDFFF) {
          at_ = escape;
          return Fail("half of a surrogate pair stands alone");
        } else if (unit == 0) {
          at_ = escape;
          return Fail("a string holds the character U+0000");
        }
        Append(out, point);
      } else {
        at_ = escape;
        return Fail(
            escape + 1 < text_.size() ? "a string holds an escape JSON does not have"
                                      : "the text ends inside a string");
      }
    }
  }

  bool Array(size_t depth) {
    if (depth > rules_.maximum_depth)
      return Fail("arrays and objects are nested too deep");
    ++at_;
    Blanks();
    if (Peek() == ']') {
      ++at_;
      return true;
    }
    while (true) {
      Blanks();
      if (!Value(depth + 1))
        return false;
      Blanks();
      if (Peek() == ']') {
        ++at_;
        return true;
      }
      if (Peek() != ',')
        return Fail(More() ? "an array needs a comma or its end here" : "the text ends inside an array");
      ++at_;
    }
  }

  bool Object(size_t depth) {
    if (depth > rules_.maximum_depth)
      return Fail("arrays and objects are nested too deep");
    ++at_;
    Blanks();
    if (Peek() == '}') {
      ++at_;
      return true;
    }
    std::set<std::string> names;
    while (true) {
      Blanks();
      if (Peek() != '"')
        return Fail(More() ? "an object needs a member's name here" : "the text ends inside an object");
      const size_t name_at = at_;
      std::string name;
      if (!String(rules_.repeated_members ? nullptr : &name))
        return false;
      if (!rules_.repeated_members && !names.insert(std::move(name)).second) {
        at_ = name_at;
        return Fail("an object names a member twice");
      }
      Blanks();
      if (Peek() != ':')
        return Fail(More() ? "a member needs a colon after its name" : "the text ends inside an object");
      ++at_;
      Blanks();
      if (!Value(depth + 1))
        return false;
      Blanks();
      if (Peek() == '}') {
        ++at_;
        return true;
      }
      if (Peek() != ',')
        return Fail(More() ? "an object needs a comma or its end here" : "the text ends inside an object");
      ++at_;
    }
  }

  std::string_view text_;
  const JsonSyntax& rules_;
  size_t at_ = 0;
  std::string error_;
};

} // namespace

std::string JsonSyntaxError(std::string_view text, const JsonSyntax& rules) {
  return Checker(text, rules).Check();
}

} // namespace hm
