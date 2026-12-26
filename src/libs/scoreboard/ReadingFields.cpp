#include "hstream/src/libs/scoreboard/ReadingFields.h"

#include <algorithm>
#include <array>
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
// The dead segments of each digit of a format, as glyph bits: one string of the letters a to g for each digit
// box, in the order of the boxes, and an empty string for a digit that is whole. A numeral that lights no working
// segment could not be told from a dark digit, so no set may hold every segment of one.
std::vector<uint8_t> DeadSegments(const Json& value, size_t digits) {
  if (!value.Has("dead_segments"))
    return std::vector<uint8_t>(digits);
  const auto entries = value.Get("dead_segments").Items();
  Require(entries.size() == digits, "Dead segments need one entry for each digit");
  std::vector<uint8_t> dead;
  for (const auto& entry : entries) {
    int segments = 0;
    for (const char letter : entry.Text()) {
      Require(
          letter >= 'a' && letter <= 'g' && !((segments >> (letter - 'a')) & 1),
          "Dead segments are the letters a to g, each at most once");
      segments |= 1 << (letter - 'a');
    }
    for (int numeral = 0; numeral < 10; ++numeral)
      Require(Glyph(numeral) & ~segments, "Dead segments leave a numeral with no working segment");
    dead.push_back(static_cast<uint8_t>(segments));
  }
  return dead;
}
// `dead` has the dead segments of each item, for digits that have any. A box read with other dead segments is
// another cell.
std::vector<int> Cells(
    const std::vector<Json>& items,
    size_t limit,
    bool dot,
    ReadingLayout* layout,
    const std::vector<uint8_t>* dead = nullptr) {
  Require(items.size() <= limit, "Too many cells in display");
  std::vector<int> indices;
  for (const auto& item : items) {
    auto a = Integers(item, 4, 0, 4096);
    ReadingCell cell{a[0], a[1], a[2], a[3], dot};
    if (dead)
      cell.dead = (*dead)[indices.size()];
    Require(
        cell.w >= (dot ? 1 : 3) && cell.h >= (dot ? 1 : 5) && cell.x + cell.w <= layout->width &&
            cell.y + cell.h <= layout->height,
        "Invalid scoreboard cell extent");
    Require(
        cell.w <= 512 && cell.h <= 512 && (!dot || cell.w * cell.h <= 4096),
        "Scoreboard cell exceeds native sampling limit");
    auto found = std::find_if(layout->cells.begin(), layout->cells.end(), [&](const ReadingCell& c) {
      return c.x == cell.x && c.y == cell.y && c.w == cell.w && c.h == cell.h && c.dot == cell.dot &&
          c.dead == cell.dead;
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
  const auto allowed = clock
      ? std::set<std::string>{"digits", "dots", "dark_dots", "blank_digits", "implicit_decimal", "dead_segments"}
      : std::set<std::string>{"digits", "dead_segments"};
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
  // How many digits a number has before what is dead in them: the order the Python catalog refuses them in.
  Require(!digits.empty(), "Display has no digits");
  Require(digits.size() <= (clock ? 4u : 3u), "Too many cells in display");
  const auto dead = DeadSegments(value, digits.size());
  format.digits = Cells(digits, clock ? 4 : 3, false, layout, &dead);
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
    // By box and not by cell: a digit with dead segments is another cell than an unused digit on its box.
    const auto on_box_of = [&](int digit, int blank) {
      const auto &a = layout->cells[digit], &b = layout->cells[blank];
      return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
    };
    for (int blank : format.blank_digits)
      Require(
          std::none_of(format.digits.begin(), format.digits.end(), [&](int digit) { return on_box_of(digit, blank); }),
          "Implicit decimal requires a separate blank digit");
  }
  return format;
}
std::array<std::vector<int>*, 4> Roles(ReadingFormat& format) {
  return {&format.digits, &format.dots, &format.dark_dots, &format.blank_digits};
}
// A field with a colon of its own follows that colon in place of the game
// clock's lamps, so it reads cells of its own, also where another field has
// the same box. The first eight such fields do; a later one stays with the
// game clock.
void AnchorFields(const std::vector<std::string>& names, ReadingLayout* layout) {
  auto& registration = layout->registration;
  auto& cells = layout->cells;
  const auto colon = [](const ReadingFormat& format) { return format.dots.size() == 2; };
  for (const auto& name : names) {
    auto& formats = layout->fields.at(name);
    const auto first = std::find_if(formats.begin(), formats.end(), colon);
    if (name == "game_clock" || first == formats.end() || registration.local_count == kLocalAnchors)
      continue;
    const int anchor = ++registration.local_count;
    for (auto& format : formats)
      for (auto* role : Roles(format))
        for (int& index : *role) {
          auto cell = cells[index];
          cell.anchor = anchor;
          const auto found = std::find_if(cells.begin(), cells.end(), [&](const ReadingCell& c) {
            return c.x == cell.x && c.y == cell.y && c.w == cell.w && c.h == cell.h && c.dot == cell.dot &&
                c.dead == cell.dead && c.anchor == cell.anchor;
          });
          index = found - cells.begin();
          if (found == cells.end())
            cells.push_back(cell);
        }
    std::copy(first->dots.begin(), first->dots.end(), registration.locals[anchor - 1]);
  }
  if (!registration.local_count)
    return;
  // Keep only the cells a field still reads.
  std::vector<int> moved(cells.size(), -1);
  std::vector<ReadingCell> kept;
  for (auto& [name, formats] : layout->fields)
    for (auto& format : formats)
      for (auto* role : Roles(format))
        for (int& index : *role) {
          if (moved[index] < 0) {
            moved[index] = static_cast<int>(kept.size());
            kept.push_back(cells[index]);
          }
          index = moved[index];
        }
  for (int i = 0; i < registration.local_count; ++i)
    for (int& dot : registration.locals[i])
      dot = moved[dot];
  cells = std::move(kept);
}
bool Numeral(int8_t code) {
  return code >= 0 && code <= 9;
}
// An unlit digit left of a lit one is not dark: the lit one's glow and things
// in front of the board reach it, and it reads unknown or, now and then, as a
// numeral. Under half the brightness of the next numeral it is blank. A cell
// that left the board carries the highest strength, so it never is.
//
// A cell has two strengths, in the light it is read by and in the camera's.
// They are one number except on a board of red LEDs. There a white reflection
// takes most of a lit digit's red light and adds to the camera's, so under one
// a lit digit is dim by its red light, and a clear lit digit is dim in the
// camera's light beside a cell under one. A cell is blank only when both
// strengths put it under half. When they disagree it is unknown.
void BlankDimDigits(const ReadingFormat& format, const std::vector<uint8_t>& strengths, std::vector<int8_t>* cells) {
  auto& read = *cells;
  // The strengths in the camera's light follow the others.
  const uint8_t* const seen = strengths.data() + read.size();
  const auto numeral = [&](int cell) { return Numeral(read[cell]); };
  for (size_t i = 0; i + 1 < format.digits.size(); ++i) {
    const int cell = format.digits[i];
    if (read[cell] == kBlank)
      continue;
    const auto next = std::find_if(format.digits.begin() + i + 1, format.digits.end(), numeral);
    if (next == format.digits.end())
      break;
    const bool dim = 2 * strengths[cell] < strengths[*next], dim_seen = 2 * seen[cell] < seen[*next];
    if (dim != dim_seen)
      read[cell] = kUnreadable;
    if (!dim || !dim_seen)
      break;
    read[cell] = kBlank;
  }
  // An unused digit has no fixed neighbour: it is blank under half of the
  // dimmest numeral, in both lights.
  int dimmest = 256, dimmest_seen = 256;
  for (int cell : format.digits)
    if (numeral(cell)) {
      dimmest = std::min<int>(dimmest, strengths[cell]);
      dimmest_seen = std::min<int>(dimmest_seen, seen[cell]);
    }
  for (int cell : format.blank_digits)
    if (dimmest < 256 && 2 * strengths[cell] < dimmest && 2 * seen[cell] < dimmest_seen)
      read[cell] = kBlank;
}
// What a format shows when its digits are these numerals, or nothing when the format rules that out: a clock whose
// seconds are 60 or more.
std::optional<std::string> Text(const ReadingFormat& format, const std::string& digits) {
  const auto delimiter = format.pattern.find_first_of(":.");
  if (delimiter == std::string::npos)
    return std::to_string(std::stoi(digits));
  // The digits that are lit end at the last position: the separator stands as far from their end as in the pattern.
  const auto position = digits.size() - (format.digits.size() - delimiter);
  const auto first = digits.substr(0, position), last = digits.substr(position);
  const int seconds = std::stoi(format.pattern[delimiter] == ':' ? last : first);
  if (seconds >= 60)
    return std::nullopt;
  return first + format.pattern[delimiter] + last;
}
// What one format reads: no text, one, or the several that digits with dead segments leave it between. A code
// stands for its class, and every choice of one numeral of each class is a text unless the format rules it out.
// More than kMaximumAlternatives texts are no read. Reads its own copy of the cells: what one format takes for
// blank, another need not.
std::vector<std::string> Read(
    const ReadingFormat& format,
    const std::vector<ReadingCell>& boxes,
    std::vector<int8_t> cells,
    const std::vector<uint8_t>& strengths) {
  for (int i : format.dots)
    if (cells[i] != 1)
      return {};
  for (int i : format.dark_dots)
    if (cells[i] != 0)
      return {};
  BlankDimDigits(format, strengths, &cells);
  for (int i : format.blank_digits)
    if (cells[i] != kBlank)
      return {};
  const auto delimiter = format.pattern.find_first_of(":.");
  // The numerals each lit position can hold, lowest first, from the first lit position on.
  std::vector<std::string> choices;
  for (size_t i = 0; i < format.digits.size(); ++i) {
    if (i == delimiter && choices.empty())
      return {};
    const int cell = format.digits[i], value = cells[cell];
    if (value == kBlank && choices.empty())
      continue;
    if (value < 0 || value > 9)
      return {};
    const int numerals = NumeralClass(value, boxes[cell].dead);
    choices.emplace_back();
    for (int numeral = 0; numeral < 10; ++numeral)
      if ((numerals >> numeral) & 1)
        choices.back() += char('0' + numeral);
  }
  if (choices.empty())
    return {};
  std::vector<std::string> texts;
  // Every choice of one numeral for each position, the last position turning fastest.
  std::vector<size_t> chosen(choices.size(), 0);
  while (true) {
    std::string digits;
    for (size_t i = 0; i < choices.size(); ++i)
      digits += choices[i][chosen[i]];
    if (auto text = Text(format, digits)) {
      if (texts.size() == kMaximumAlternatives)
        return {};
      texts.push_back(std::move(*text));
    }
    size_t position = choices.size();
    while (position > 0 && ++chosen[position - 1] == choices[position - 1].size())
      chosen[--position] = 0;
    if (position == 0)
      return texts;
  }
}
} // namespace

LayoutBox MapLayoutBox(LayoutBox cell, LayoutBox source, LayoutBox target) {
  LayoutBox result{};
  for (int axis = 0; axis < 2; ++axis) {
    const auto edge = [&](int pos) {
      return target[axis] + ((pos - source[axis]) * target[axis + 2] + source[axis + 2] / 2) / source[axis + 2];
    };
    result[axis] = edge(cell[axis]);
    result[axis + 2] = edge(cell[axis] + cell[axis + 2]) - result[axis];
  }
  return result;
}

absl::StatusOr<std::string> AlignedReadingProfile(const std::string& profile, LayoutBox target) {
  const auto parsed = ReadingLayout::Parse(profile);
  if (!parsed.ok())
    return parsed.status();
  if (parsed->cells.empty() || target[0] < 0 || target[1] < 0 || target[2] < 1 || target[3] < 1 ||
      target[0] > parsed->width - target[2] || target[1] > parsed->height - target[3])
    return absl::InvalidArgumentError("Keep the alignment inside the scoreboard.");
  LayoutBox source{parsed->width, parsed->height, 0, 0};
  for (const auto& cell : parsed->cells) {
    source[0] = std::min(source[0], cell.x);
    source[1] = std::min(source[1], cell.y);
    source[2] = std::max(source[2], cell.x + cell.w);
    source[3] = std::max(source[3], cell.y + cell.h);
  }
  source[2] -= source[0];
  source[3] -= source[1];
  auto doc = Json::Parse(profile);
  auto fields = doc.Get("fields");
  for (const auto& field : fields.Keys()) {
    auto formats = fields.Get(field.c_str());
    for (const auto& pattern : formats.Keys()) {
      auto format = formats.Get(pattern.c_str());
      for (const char* role : {"digits", "dots", "dark_dots", "blank_digits"}) {
        if (!format.Has(role))
          continue;
        auto boxes = Json::Array();
        for (const auto& value : format.Get(role).Items()) {
          const auto a = Integers(value, 4, 0, 4096);
          auto rect = Json::Array();
          for (int n : MapLayoutBox({a[0], a[1], a[2], a[3]}, source, target))
            rect.Append(n);
          boxes.Append(rect);
        }
        format.Set(role, boxes);
      }
      formats.Set(pattern.c_str(), format);
    }
    fields.Set(field.c_str(), formats);
  }
  doc.Set("fields", fields);
  auto text = doc.Dump();
  const auto valid = ReadingLayout::Parse(text);
  if (!valid.ok())
    return valid.status();
  return text;
}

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
      // Before the game clock's lamps are named: this renumbers the cells.
      AnchorFields(names, &layout);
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
Observation ReadingLayout::Decode(
    uint64_t time_ns,
    const std::vector<int8_t>& cells_read,
    const std::vector<uint8_t>& strengths) const {
  Observation result{name, time_ns, {}};
  for (const auto& [key, formats] : fields) {
    auto& value = result.fields[key];
    if (cells_read.size() != cells.size() || strengths.size() != 2 * cells.size())
      continue;
    // The texts of the one format that reads. Two formats that read are competing interpretations.
    std::vector<std::string> texts;
    for (const auto& format : formats) {
      auto read = Read(format, cells, cells_read, strengths);
      if (read.empty())
        continue;
      if (!texts.empty()) {
        texts.clear();
        break;
      }
      texts = std::move(read);
    }
    if (texts.size() == 1)
      value = std::move(texts.front());
    else if (!texts.empty())
      result.alternatives[key] = std::move(texts);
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
