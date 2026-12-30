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

// A file's name in the game directory: no path.
inline bool IsFileName(std::string_view text) {
  if (text.empty() || text.size() > 255 || text == "." || text == "..")
    return false;
  for (const char character : text)
    if (character == '/' || static_cast<unsigned char>(character) < 0x20 || character == 0x7f)
      return false;
  return true;
}

// Text on one line: no control character, and at most so many characters, which UTF-8 holds in up to four
// bytes each.
inline bool IsLine(std::string_view text, size_t maximum_characters) {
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
