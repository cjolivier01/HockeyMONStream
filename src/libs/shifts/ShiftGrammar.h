#pragma once

#include <cstddef>
#include <string_view>

// What the texts of a shift document have to be: the grammars its members share. A document's reader and its
// rules ask these; none of them repeats a text.
namespace hm::shifts::grammar {

inline bool Digit(char character) {
  return character >= '0' && character <= '9';
}
inline bool Small(char character) {
  return character >= 'a' && character <= 'z';
}

// A word a program wrote: a small letter, then small letters, digits, points, underscores and hyphens.
inline bool IsWord(std::string_view text, size_t maximum) {
  if (text.empty() || text.size() > maximum || !Small(text[0]))
    return false;
  for (const char character : text)
    if (!Small(character) && !Digit(character) && character != '.' && character != '_' && character != '-')
      return false;
  return true;
}

inline bool IsHash(std::string_view text) {
  if (text.size() != 64)
    return false;
  for (const char character : text)
    if (!Digit(character) && !(character >= 'a' && character <= 'f'))
      return false;
  return true;
}

// Whether a text is well-formed UTF-8: no overlong form, no half of a surrogate pair, nothing above U+10FFFF and
// no character cut short. A list is written as JSON, and a reader refuses a document whose strings hold other
// bytes before it reads a member of it: the JSON gate of common/JsonSyntax.cpp draws this line, and
// shift_documents_test holds the two to each other. So a text that is not UTF-8 has no place in a list. A
// game's id and an archive's name can be such a text: the one is a directory's name, the other a word of a
// command line.
inline bool IsUtf8(std::string_view text) {
  for (size_t at = 0; at < text.size();) {
    const unsigned char lead = static_cast<unsigned char>(text[at]);
    // How many bytes follow the first of a character, and what the first of them may be.
    size_t more = 0;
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
    } else if (lead >= 0x80) {
      return false;
    }
    if (text.size() - at <= more)
      return false;
    for (size_t i = 1; i <= more; ++i) {
      const unsigned char next = static_cast<unsigned char>(text[at + i]);
      if (next < low || next > high)
        return false;
      low = 0x80;
      high = 0xBF;
    }
    at += more + 1;
  }
  return true;
}

// A file's name in the game directory: no path, in UTF-8.
inline bool IsFileName(std::string_view text) {
  if (text.empty() || text.size() > 255 || text == "." || text == ".." || !IsUtf8(text))
    return false;
  for (const char character : text)
    if (character == '/' || static_cast<unsigned char>(character) < 0x20 || character == 0x7f)
      return false;
  return true;
}

// Text on one line: UTF-8, no control character, and at most so many characters, each of which UTF-8 holds in
// up to four bytes.
inline bool IsLine(std::string_view text, size_t maximum_characters) {
  if (!IsUtf8(text))
    return false;
  size_t characters = 0;
  for (const char character : text) {
    const unsigned char byte = static_cast<unsigned char>(character);
    if (byte < 0x20 || byte == 0x7f)
      return false;
    characters += (byte & 0xC0) != 0x80;
  }
  return characters <= maximum_characters;
}

// An identifier a run was given: letters, digits, points, underscores and hyphens.
inline bool IsIdentifier(std::string_view text, size_t maximum) {
  if (text.empty() || text.size() > maximum)
    return false;
  for (const char character : text)
    if (!Small(character) && !Digit(character) && !(character >= 'A' && character <= 'Z') && character != '.' &&
        character != '_' && character != '-')
      return false;
  return true;
}

// YYYY-MM-DDTHH:MM:SSZ.
inline bool IsUtcStamp(std::string_view text) {
  constexpr std::string_view shape = "dddd-dd-ddTdd:dd:ddZ";
  if (text.size() != shape.size())
    return false;
  for (size_t i = 0; i < shape.size(); ++i)
    if (shape[i] == 'd' ? !Digit(text[i]) : text[i] != shape[i])
      return false;
  return true;
}

} // namespace hm::shifts::grammar
