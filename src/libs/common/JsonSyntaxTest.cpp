#include "hstream/src/libs/common/JsonSyntax.h"

#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {
bool expect(bool condition, const std::string& message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

std::string shown(const std::string& text) {
  static const char hex[] = "0123456789abcdef";
  std::string result;
  for (const unsigned char value : text) {
    if (value >= 0x20 && value < 0x7f) {
      result += static_cast<char>(value);
    } else {
      result += "\\x";
      result += hex[value >> 4];
      result += hex[value & 15];
    }
  }
  return result;
}

std::string nested(size_t depth, char open, char close) {
  return std::string(depth, open) + std::string(depth, close);
}

// Objects inside one another, each the one member `a` of the one around it: five bytes a level.
std::string objects(size_t depth) {
  std::string text;
  for (size_t i = 0; i + 1 < depth; ++i)
    text += "{\"a\":";
  return text + "{}" + std::string(depth - 1, '}');
}
} // namespace

int main() {
  using hm::JsonSyntax;
  using hm::JsonSyntaxError;
  bool ok = true;

  // JSON as the RFC writes it.
  const std::vector<std::string> taken = {
      "{}",
      "[]",
      "1",
      "\"x\"",
      "null",
      "true",
      "false",
      " \t\r\n{\"a\" : [1 , 2.5, -0, -0.0, 1e5, 1E+2, 1.0E-2, 0e0, 350000.0, 3.5e5], \"b\":{\"c\":null}}\n\n",
      "{\"a\":\"\\u00e9\\ud83d\\ude00 \\\" \\\\ \\/ \\b \\f \\n \\r \\t\"}",
      "{\"a\":\"\xc3\xa9 \xe2\x82\xac \xf0\x9f\x98\x80 \x7f\"}",
      "{\"\":1}",
      "9223372036854775807",
      "-9223372036854775808",
      "[0, 10, 100, -1, 1.7976931348623157e308, 4.9e-324]",
      "[1.0000000000000000000000000000000000000001, 123456789012345678901234567890.5]",
      "{\"a\":1,\"A\":1,\"a \":1}",
      nested(64, '[', ']'),
      objects(64),
  };
  for (const std::string& text : taken)
    ok &= expect(JsonSyntaxError(text).empty(), "JSON must be taken: " + shown(text) + ": " + JsonSyntaxError(text));

  // What is no JSON, with the byte at which each is found out. The first twelve are texts that JSON-GLib 1.8
  // reads as something: a second value, single quotes, three bases, numbers without a part, a comment, a
  // number that wraps around, an infinity, a control character, an escape of its own.
  const std::vector<std::pair<std::string, std::string>> refused = {
      {"{\"a\":1}{}", "byte 8: something follows the value"},
      {"{'a':1}", "byte 2: an object needs a member's name here"},
      {"{\"a\":0x10}", "byte 7: an object needs a comma or its end here"},
      {"{\"a\":010}", "byte 6: a number does not begin with a zero"},
      {"{\"a\":0b11}", "byte 7: an object needs a comma or its end here"},
      {"{\"a\":$FF}", "byte 6: a value is expected here"},
      {"{\"a\":1.}", "byte 8: a number needs a digit after its point"},
      {"{\"a\":.5}", "byte 6: a value is expected here"},
      {"/* c */ {\"a\":1}", "byte 1: a value is expected here"},
      {"{\"a\":9223372036854775808}", "byte 6: a whole number does not fit 64 bits"},
      {"{\"a\":1e400}", "byte 6: a number is outside what a double holds"},
      {"{\"a\":\"\t\"}", "byte 7: a string holds a control character that is not escaped"},
      {"{\"a\":\"\\x41\"}", "byte 7: a string holds an escape JSON does not have"},
      {"", "byte 1: the text ends where a value is expected"},
      {" ", "byte 2: the text ends where a value is expected"},
      {"{\"a\":1} x", "byte 9: something follows the value"},
      {"{\"a\":1} // c", "byte 9: something follows the value"},
      {"# c\n{\"a\":1}", "byte 1: a value is expected here"},
      {"\xef\xbb\xbf{\"a\":1}", "byte 1: a value is expected here"},
      {std::string("{\"a\":1}\0", 8), "byte 8: something follows the value"},
      {"{\"a\":1}\f", "byte 8: something follows the value"},
      {"{\"a\":1,}", "byte 8: an object needs a member's name here"},
      {"[1,]", "byte 4: a value is expected here"},
      {"{a:1}", "byte 2: an object needs a member's name here"},
      {"{,}", "byte 2: an object needs a member's name here"},
      {"[,]", "byte 2: a value is expected here"},
      {"{\"a\":}", "byte 6: a value is expected here"},
      {"{\"a\"}", "byte 5: a member needs a colon after its name"},
      {"{\"a\" 1}", "byte 6: a member needs a colon after its name"},
      {"{\"a\":1 \"b\":2}", "byte 8: an object needs a comma or its end here"},
      {"{\"a\":[1 2]}", "byte 9: an array needs a comma or its end here"},
      {"{", "byte 2: the text ends inside an object"},
      {"{\"a\"", "byte 5: the text ends inside an object"},
      {"{\"a\":1", "byte 7: the text ends inside an object"},
      {"{\"a\":1,", "byte 8: the text ends inside an object"},
      {"[", "byte 2: the text ends where a value is expected"},
      {"[1", "byte 3: the text ends inside an array"},
      {"{\"a\":\"", "byte 7: the text ends inside a string"},
      {"{\"a\":\"\\", "byte 7: the text ends inside a string"},
      {"{\"a\":+1}", "byte 6: a value is expected here"},
      {"{\"a\":-}", "byte 7: a number needs a digit here"},
      {"{\"a\":--1}", "byte 7: a number needs a digit here"},
      {"{\"a\":- 1}", "byte 7: a number needs a digit here"},
      {"{\"a\":-01}", "byte 7: a number does not begin with a zero"},
      {"{\"a\":00}", "byte 6: a number does not begin with a zero"},
      {"{\"a\":0.}", "byte 8: a number needs a digit after its point"},
      {"{\"a\":1e}", "byte 8: a number needs a digit in its exponent"},
      {"{\"a\":1e+}", "byte 9: a number needs a digit in its exponent"},
      {"{\"a\":0.0e}", "byte 10: a number needs a digit in its exponent"},
      {"{\"a\":NaN}", "byte 6: a value is expected here"},
      {"{\"a\":Infinity}", "byte 6: a value is expected here"},
      {"{\"a\":TRUE}", "byte 6: a value is expected here"},
      {"{\"a\":tru}", "byte 6: a value is expected here"},
      {"{\"a\":nul}", "byte 6: a value is expected here"},
      {"{\"a\":truer}", "byte 10: an object needs a comma or its end here"},
      {"{\"a\":-9223372036854775809}", "byte 6: a whole number does not fit 64 bits"},
      {"{\"a\":18446744073709551616}", "byte 6: a whole number does not fit 64 bits"},
      {"{\"a\":100000000000000000000000000000}", "byte 6: a whole number does not fit 64 bits"},
      {"{\"a\":-1e400}", "byte 6: a number is outside what a double holds"},
      {"{\"a\":1e-400}", "byte 6: a number is outside what a double holds"},
      {std::string("{\"a\":\"x\0y\"}", 11), "byte 8: a string holds a control character that is not escaped"},
      {"{\"a\":\"\x01\"}", "byte 7: a string holds a control character that is not escaped"},
      {"{\"a\":\"\n\"}", "byte 7: a string holds a control character that is not escaped"},
      {"{\"a\":\"\\q\"}", "byte 7: a string holds an escape JSON does not have"},
      {"{\"a\":\"\\U0041\"}", "byte 7: a string holds an escape JSON does not have"},
      {"{\"a\":\"\\u12\"}", "byte 11: a \\u escape needs four hexadecimal digits"},
      {"{\"a\":\"\\u12g4\"}", "byte 11: a \\u escape needs four hexadecimal digits"},
      {"{\"a\":\"\\u0000\"}", "byte 7: a string holds the character U+0000"},
      {"{\"a\":\"\\ud800\"}", "byte 7: half of a surrogate pair stands alone"},
      {"{\"a\":\"\\ud800x\"}", "byte 7: half of a surrogate pair stands alone"},
      {"{\"a\":\"\\ud800\\u0041\"}", "byte 7: half of a surrogate pair stands alone"},
      {"{\"a\":\"\\ud800\\ud800\"}", "byte 7: half of a surrogate pair stands alone"},
      {"{\"a\":\"\\udc00\"}", "byte 7: half of a surrogate pair stands alone"},
      {"{\"a\":\"\\udfff\\ud800\"}", "byte 7: half of a surrogate pair stands alone"},
      {"{\"a\":\"\\ud800\\u12\"}", "byte 17: a \\u escape needs four hexadecimal digits"},
      {"{\"a\":\"\xff\"}", "byte 7: a string is not UTF-8 here"},
      {"{\"a\":\"\x80\"}", "byte 7: a string is not UTF-8 here"},
      {"{\"a\":\"\xc3\"}", "byte 7: a string is not UTF-8 here"},
      {"{\"a\":\"\xc3", "byte 7: a string is not UTF-8 here"},
      {"{\"a\":\"\xc0\x80\"}", "byte 7: a string is not UTF-8 here"},
      {"{\"a\":\"\xc1\xbf\"}", "byte 7: a string is not UTF-8 here"},
      {"{\"a\":\"\xe0\x9f\xbf\"}", "byte 7: a string is not UTF-8 here"},
      {"{\"a\":\"\xed\xa0\x80\"}", "byte 7: a string is not UTF-8 here"},
      {"{\"a\":\"\xe2\x82\"}", "byte 7: a string is not UTF-8 here"},
      {"{\"a\":\"\xf0\x8f\xbf\xbf\"}", "byte 7: a string is not UTF-8 here"},
      {"{\"a\":\"\xf4\x90\x80\x80\"}", "byte 7: a string is not UTF-8 here"},
      {"{\"a\":\"\xf5\x80\x80\x80\"}", "byte 7: a string is not UTF-8 here"},
      {"{\"a\":\"\xf0\x9f\x98\"}", "byte 7: a string is not UTF-8 here"},
      {"{\"a\":1,\"a\":2}", "byte 8: an object names a member twice"},
      {"{\"a\":1,\"\\u0061\":2}", "byte 8: an object names a member twice"},
      {"{\"\xc3\xa9\":1,\"\\u00e9\":2}", "byte 9: an object names a member twice"},
      {"{\"\xf0\x9f\x98\x80\":1,\"\\ud83d\\ude00\":2}", "byte 11: an object names a member twice"},
      {"{\"a\":{\"b\":1,\"c\":2,\"b\":3}}", "byte 19: an object names a member twice"},
      {nested(65, '[', ']'), "byte 65: arrays and objects are nested too deep"},
      {objects(65), "byte 321: arrays and objects are nested too deep"},
  };
  for (const auto& [text, error] : refused)
    ok &= expect(
        JsonSyntaxError(text) == error,
        "What is no JSON must be refused: " + shown(text) + ": " + JsonSyntaxError(text) + " instead of " + error);

  // The edges of the two number rules.
  ok &= expect(JsonSyntaxError("[1.7976931348623157e308]").empty(), "The largest double must be taken");
  ok &= expect(!JsonSyntaxError("[1.8e308]").empty(), "A number above the largest double must be refused");
  ok &= expect(JsonSyntaxError("[9223372036854775807.0]").empty(), "A number with a fraction is a double");
  ok &= expect(JsonSyntaxError("[9223372036854775808.0, 1e19]").empty(), "A double may be above every integer");

  // An object may name a member twice only where the reader says so; the same name in two objects is no repeat.
  JsonSyntax repeats;
  repeats.repeated_members = true;
  ok &= expect(
      JsonSyntaxError("{\"a\":1,\"a\":2,\"\\u0061\":3}", repeats).empty(),
      "A repeated member must pass where it is allowed");
  ok &= expect(
      !JsonSyntaxError("{\"a\":1,\"a\":01}", repeats).empty(), "A repeated member's value is checked like any other");
  ok &= expect(
      JsonSyntaxError("{\"a\":{\"a\":1},\"b\":{\"a\":2},\"c\":[{\"a\":3},{\"a\":4}]}").empty(),
      "One name in two objects is not a repeated member");

  // The depth a reader asks for: arrays and objects count together, the outermost as the first.
  JsonSyntax shallow;
  shallow.maximum_depth = 2;
  ok &= expect(JsonSyntaxError("{\"a\":[1,2,\"x\"],\"b\":{}}", shallow).empty(), "Two levels must pass a limit of two");
  ok &= expect(
      JsonSyntaxError("{\"a\":[{}]}", shallow) == "byte 7: arrays and objects are nested too deep",
      "A third level must be refused at a limit of two: " + JsonSyntaxError("{\"a\":[{}]}", shallow));
  ok &= expect(
      JsonSyntaxError("[[[]]]", shallow) == "byte 3: arrays and objects are nested too deep",
      "A third array must be refused at a limit of two");
  shallow.maximum_depth = 0;
  ok &= expect(JsonSyntaxError("17", shallow).empty(), "A value that is no array and no object has no depth");
  ok &= expect(!JsonSyntaxError("[]", shallow).empty(), "An array is one level");

  // What is said of a text holds nothing of it: such files hold cells with a person's name.
  for (const std::string text :
       {"{\"player\": SOMEBODY}",
        "[\"SOMEBODY\", SOMEBODY]",
        "{\"SOMEBODY\":1,\"SOMEBODY\":2}",
        "{\"a\":\"SOMEBODY\\q\"}",
        "SOMEBODY"})
    ok &= expect(
        !JsonSyntaxError(text).empty() && JsonSyntaxError(text).find("SOMEBODY") == std::string::npos,
        "A refusal must not repeat the text: " + JsonSyntaxError(text));

  return ok ? 0 : 1;
}
