#include "hstream/src/libs/scoreboard/ReadingFields.h"

#include <algorithm>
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
std::vector<int> Cells(const Json& array, size_t limit, bool dot, ReadingLayout* layout) {
  auto items = array.Items();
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
ReadingFormat Format(const Json& value, const std::string& pattern, bool clock, ReadingLayout* layout) {
  ReadingFormat format;
  format.pattern = pattern;
  const auto allowed = clock ? std::set<std::string>{"digits", "dots", "dark_dots", "blank_digits", "implicit_decimal"}
                             : std::set<std::string>{"digits"};
  const auto keys = Keys(value);
  Require(std::includes(allowed.begin(), allowed.end(), keys.begin(), keys.end()), "Unknown display property");
  format.digits = Cells(value.Get("digits"), clock ? 4 : 3, false, layout);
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
  const bool minutes = pattern == "m:ss" || pattern == "mm:ss";
  Require(minutes || pattern == "s.t" || pattern == "ss.t", "Unknown clock format");
  bool implicit = false;
  if (value.Has("implicit_decimal")) {
    Require(!minutes, "An implicit decimal is only valid for a tenths display");
    implicit = value.Boolean("implicit_decimal");
  }
  if (value.Has("dots"))
    format.dots = Cells(value.Get("dots"), 2, true, layout);
  Require(
      format.digits.size() == pattern.size() - 1 &&
          format.dots.size() ==
              (implicit      ? 0u
                   : minutes ? 2u
                             : 1u),
      "Wrong number of clock cells");
  if (value.Has("dark_dots"))
    format.dark_dots = Cells(value.Get("dark_dots"), 2, true, layout);
  std::set<int> distinct(format.dots.begin(), format.dots.end());
  distinct.insert(format.dark_dots.begin(), format.dark_dots.end());
  Require(distinct.size() == format.dots.size() + format.dark_dots.size(), "Duplicate clock separator cell");
  if (value.Has("blank_digits"))
    format.blank_digits = Cells(value.Get("blank_digits"), 4, false, layout);
  if (implicit) {
    Require(
        format.dark_dots.size() == 2 && !format.blank_digits.empty(),
        "Implicit decimal requires two dark colon dots and a blank spare digit");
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
    Require(
        keys == std::set<std::string>{"schema", "name", "size", "fields"} &&
            doc.Text("schema") == "hstream-scoreboard-layout-v1",
        "Unknown scoreboard layout schema");
    ReadingLayout layout;
    layout.red_only = red_only;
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
      for (const auto& pattern : patterns)
        layout.fields[name].push_back(Format(formats.Get(pattern.c_str()), pattern, Clock(name), &layout));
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
