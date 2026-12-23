#include "hstream/src/libs/scoreboard/ReadingFields.h"

#include <algorithm>
#include <cctype>
#include <regex>
#include <set>
#include <stdexcept>

#include "hstream/src/libs/runtime_worker/Json.h"

namespace hm::scoreboard {
namespace {
using runtime_worker::Json;
void Require(bool condition, const char* detail) {
  if (!condition)
    throw std::invalid_argument(detail);
}

std::set<std::string> Keys(const Json& object) {
  const auto keys = object.Keys();
  return {keys.begin(), keys.end()};
}
bool Clock(const std::string& field) {
  return field.size() >= 6 && field.compare(field.size() - 6, 6, "_clock") == 0;
}
std::vector<int> Integers(const Json& array, size_t count, int low, int high) {
  auto values = array.Items();
  Require(values.size() == count, "Invalid scoreboard coordinate count");
  std::vector<int> result;
  for (const auto& item : values) {
    const auto n = item.Integer();
    Require(n >= low && n <= high, "Scoreboard coordinate outside limits");
    result.push_back(static_cast<int>(n));
  }
  return result;
}
std::vector<int> Cells(const std::vector<Json>& items, size_t limit, bool dot, ReadingLayout* layout) {
  Require(items.size() <= limit, "Too many cells in display");
  std::vector<int> indices;
  for (const auto& item : items) {
    auto a = Integers(item, 4, 0, 4096);
    const ReadingCell cell{a[0], a[1], a[2], a[3], dot};
    Require(
        cell.w >= (dot ? 1 : 3) && cell.h >= (dot ? 1 : 5) && cell.x + cell.w <= layout->width &&
            cell.y + cell.h <= layout->height,
        "Invalid scoreboard cell extent");
    Require(
        cell.w <= 512 && cell.h <= 512 && (!dot || cell.w * cell.h <= 4096),
        "Scoreboard cell exceeds native sampling limit");
    auto found = std::find_if(layout->cells.begin(), layout->cells.end(), [&](const ReadingCell& c) {
      return c.x == cell.x && c.y == cell.y && c.w == cell.w && c.h == cell.h && c.dot == cell.dot;
    });
    indices.push_back(found - layout->cells.begin());
    if (found == layout->cells.end()) {
      Require(layout->cells.size() < 512, "Scoreboard profile exceeds 512 distinct cells");
      layout->cells.push_back(cell);
    }
  }
  return indices;
}
absl::StatusOr<ReadingFormat> Format(
    const Json& value,
    const std::string& pattern,
    bool clock,
    const std::string& label,
    ReadingLayout* layout) {
  ReadingFormat format;
  format.pattern = pattern;
  const auto allowed = clock ? std::set<std::string>{"digits", "dots", "dark_dots", "blank_digits", "implicit_decimal"}
                             : std::set<std::string>{"digits"};
  const auto keys = Keys(value);
  Require(std::includes(allowed.begin(), allowed.end(), keys.begin(), keys.end()), "Unknown display property");
  auto boxes = [&](const char* role) { return value.Has(role) ? value.Get(role).Items() : std::vector<Json>{}; };
  const auto digits = boxes("digits");
  const auto dots = boxes("dots");
  bool implicit = false;
  if (clock) {
    const bool minutes = pattern == "m:ss" || pattern == "mm:ss";
    Require(minutes || pattern == "s.t" || pattern == "ss.t", "Unknown clock format");
    if (value.Has("implicit_decimal")) {
      Require(!minutes, "An implicit decimal is only valid for a tenths display");
      implicit = value.Boolean("implicit_decimal");
    }
    const size_t expected_digits = pattern.size() - 1;
    const size_t expected_dots = minutes ? 2 : (implicit ? 0 : 1);
    if (digits.size() != expected_digits || dots.size() != expected_dots) {
      std::string message = label + " has " + std::to_string(digits.size()) + " of " + std::to_string(expected_digits) +
          " Digit boxes and " + std::to_string(dots.size()) + " of " + std::to_string(expected_dots) +
          " Lit separator boxes. Use Digit for each numeral, left to right. ";
      if (minutes)
        message += "Use Lit separator for the upper and lower colon dots.";
      else if (implicit)
        message += "Leave Lit separator empty for an implicit decimal.";
      else
        message += "Use Lit separator for the decimal point.";
      if (digits.size() > expected_digits || dots.size() > expected_dots)
        message += " Remove the extra boxes.";
      return absl::InvalidArgumentError(message);
    }
  }
  format.digits = Cells(digits, clock ? 4 : 3, false, layout);
  Require(!format.digits.empty(), "Display has no digits");
  int previous = -1;
  for (const int index : format.digits) {
    const auto& c = layout->cells[index];
    Require(2 * c.x + c.w > previous, "Digits must be ordered left to right");
    previous = 2 * c.x + c.w;
  }
  if (!clock) {
    Require(pattern == "number", "Expected numeric scoreboard display");
    return format;
  }
  const auto dark = boxes("dark_dots");
  const auto blank = boxes("blank_digits");
  if (implicit && (dark.size() != 2 || blank.empty()))
    return absl::InvalidArgumentError(
        label + " has " + std::to_string(dark.size()) + " of 2 Dark separator boxes and " +
        std::to_string(blank.size()) +
        " Blank digit boxes. Map both unlit colon dots as Dark separator and at least one unused digit as Blank digit.");
  format.dots = Cells(dots, 2, true, layout);
  format.dark_dots = Cells(dark, 2, true, layout);
  std::set<int> distinct(format.dots.begin(), format.dots.end());
  distinct.insert(format.dark_dots.begin(), format.dark_dots.end());
  Require(distinct.size() == format.dots.size() + format.dark_dots.size(), "Duplicate clock separator cell");
  format.blank_digits = Cells(blank, 4, false, layout);
  if (implicit) {
    for (int blank : format.blank_digits)
      Require(
          std::find(format.digits.begin(), format.digits.end(), blank) == format.digits.end(),
          "Implicit decimal requires a separate blank digit");
  }
  return format;
}
std::optional<std::string> Read(const ReadingFormat& format, const std::vector<int8_t>& cells) {
  for (int i : format.dots)
    if (cells[i] != 1)
      return {};
  for (int i : format.dark_dots)
    if (cells[i] != 0)
      return {};
  for (int i : format.blank_digits)
    if (cells[i] != kBlank)
      return {};
  const auto delimiter = format.pattern.find_first_of(":.");
  std::string text;
  for (size_t i = 0; i < format.digits.size(); ++i) {
    if (i == delimiter) {
      if (text.empty())
        return {};
      text += format.pattern[i];
    }
    const int value = cells[format.digits[i]];
    if (value == kBlank && text.empty())
      continue;
    if (value < 0 || value > 9)
      return {};
    text += char('0' + value);
  }
  if (text.empty())
    return {};
  if (delimiter == std::string::npos)
    return std::to_string(std::stoi(text));
  const auto position = text.find_first_of(":.");
  const int seconds =
      text[position] == ':' ? std::stoi(text.substr(position + 1)) : std::stoi(text.substr(0, position));
  return seconds < 60 ? std::optional<std::string>(text) : std::nullopt;
}
} // namespace

absl::StatusOr<ReadingLayout> ReadingLayout::Parse(const std::string& text) {
  try {
    Require(text.size() <= 65536, "Scoreboard profile exceeds 64 KiB");
    const auto doc = Json::Parse(text);
    auto keys = Keys(doc);
    const bool red_only = keys.erase("illumination");
    if (red_only)
      Require(doc.Text("illumination") == "red", "Unknown scoreboard illumination");
    const bool register_clock = keys.erase("clock_registration_radius");
    Require(
        keys == std::set<std::string>{"schema", "name", "size", "fields"} &&
            doc.Text("schema") == "hstream-scoreboard-layout-v1",
        "Unknown scoreboard layout schema");
    ReadingLayout layout;
    layout.red_only = red_only;
    if (register_clock) {
      const auto radius = doc.Get("clock_registration_radius").Integer();
      Require(radius >= 0 && radius <= 32, "Clock registration radius must be an integer from 0 to 32");
      layout.registration.radius = static_cast<int>(radius);
    }
    layout.name = doc.Text("name");
    Require(!layout.name.empty() && layout.name.size() <= 128, "Invalid scoreboard layout name");
    const auto size = Integers(doc.Get("size"), 2, 2, 4096);
    layout.width = size[0];
    layout.height = size[1];
    const auto fields = doc.Get("fields");
    const auto names = fields.Keys();
    Require(!names.empty() && names.size() <= 64, "Invalid scoreboard field count");
    static const std::regex field_name(
        "(game_clock|period|(home|away)_(score|shots|penalty_[1-9][0-9]?_(player|clock)))");
    for (const auto& name : names) {
      Require(std::regex_match(name, field_name), "Unknown scoreboard field");
      const auto formats = fields.Get(name.c_str());
      const auto patterns = formats.Keys();
      Require(!patterns.empty() && patterns.size() <= 4, "Invalid scoreboard display formats");
      auto field_label = name;
      std::replace(field_label.begin(), field_label.end(), '_', ' ');
      field_label.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(field_label.front())));
      for (const auto& pattern : patterns) {
        const auto label = field_label + " (" + pattern + ")";
        try {
          auto format = Format(formats.Get(pattern.c_str()), pattern, Clock(name), label, &layout);
          if (!format.ok())
            return format.status();
          layout.fields[name].push_back(std::move(*format));
        } catch (const std::exception& error) {
          return absl::InvalidArgumentError(label + ": " + error.what());
        }
      }
    }
    const auto clock = layout.fields.find("game_clock");
    if (layout.registration.radius && clock != layout.fields.end()) {
      const auto& formats = clock->second;
      const bool colon = std::any_of(formats.begin(), formats.end(), [](const auto& f) { return f.dots.size() == 2; });
      for (const auto& format : formats) {
        // A lone lamp can be a partial colon. Require the separate unused
        // digit when both kinds of punctuation are available for registration.
        if (format.dots.empty() || (colon && format.dots.size() == 1 && format.blank_digits.empty()))
          continue;
        auto& anchor = layout.registration.formats[layout.registration.count++];
        anchor.dot_count = static_cast<int>(format.dots.size());
        std::copy(format.dots.begin(), format.dots.end(), anchor.dots);
        anchor.blank_count = static_cast<int>(format.blank_digits.size());
        std::copy(format.blank_digits.begin(), format.blank_digits.end(), anchor.blanks);
      }
    }
    return layout;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}
Observation ReadingLayout::Decode(uint64_t time_ns, const std::vector<int8_t>& cells_read) const {
  Observation result{name, time_ns, {}};
  for (const auto& [key, formats] : fields) {
    auto& value = result.fields[key];
    if (cells_read.size() != cells.size())
      continue;
    for (const auto& format : formats) {
      if (auto candidate = Read(format, cells_read)) {
        if (value) {
          value.reset();
          break;
        }
        value = std::move(candidate);
      }
    }
  }
  return result;
}
std::string Observation::JsonLine() const {
  Json record, values;
  record.Set("schema", "hstream-scoreboard-reading-v1");
  record.Set("layout", layout);
  record.Set("time_ns", static_cast<int64_t>(time_ns));
  for (const auto& [key, value] : fields) {
    if (!value) {
      values.Null(key.c_str());
      continue;
    }
    if (!Clock(key)) {
      values.Set(key.c_str(), static_cast<int64_t>(std::stoi(*value)));
      continue;
    }
    const auto pos = value->find_first_of(":.");
    const auto first = std::stoi(value->substr(0, pos)), last = std::stoi(value->substr(pos + 1));
    Json clock;
    clock.Set("display", *value);
    clock.Set("milliseconds", int64_t((*value)[pos] == ':' ? (60 * first + last) * 1000 : 1000 * first + 100 * last));
    values.Set(key.c_str(), clock);
  }
  record.Set("fields", values);
  return record.Dump();
}
} // namespace hm::scoreboard
