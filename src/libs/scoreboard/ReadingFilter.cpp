#include "hstream/src/libs/scoreboard/ReadingFilter.h"

#include <algorithm>
#include <cstdlib>

namespace hm::scoreboard {
namespace {
constexpr int64_t kMs = 1000000;
// The reader reads this often outside the game clock's last minute.
constexpr int64_t kReadInterval = 100 * kMs;
// A read confirms an equal one taken this much later.
constexpr int64_t kConfirmMin = 95 * kMs;
constexpr int64_t kConfirmMax = 260 * kMs;
// A clock in whole seconds has longer: a digit can take two reads to change, and the clock changes once a second.
// A read of a moving board repeats a value confirmed at most this long ago.
constexpr int64_t kClockConfirmMax = 460 * kMs;
// How long a confirmed value is published. The first read is published as long as a clock.
constexpr int64_t kHoldClock = 260 * kMs;
constexpr int64_t kHoldNumber = 1000 * kMs;
constexpr int64_t kTenth = 100 * kMs;
// The tenths reads the model looks at.
constexpr int64_t kTenthsWindow = 700 * kMs;
// A clock is stopped when its newest reads agree: at least this many in a row, over at least this long.
constexpr int64_t kStopReads = 14;
constexpr int64_t kStopSpan = 200 * kMs;
// A value that ends in 8 is imitated for longer than any other: the 8 that becomes a 7 and the 7 that becomes a 6
// both still look like an 8, and so does the 0 that becomes a 9. Its run has to last this long.
constexpr int64_t kStopSpanEight = 440 * kMs;
// A clock runs when this many values agree, within kRunSpread, on where their line ends.
constexpr int kRunValues = 3;
constexpr int64_t kRunSpread = 40 * kMs;
// A value's tenth runs out up to a frame after its last read. A line is put this long after that read.
constexpr int64_t kRunMargin = 8 * kMs;
// A line up to this much earlier than another is the same line: the last read of a value falls anywhere in the
// frame before its tenth runs out.
constexpr int64_t kRunKeep = 25 * kMs;
// A model lasts this long after the last read that kept, replaced or started it.
constexpr int64_t kRunAge = 500 * kMs;
// The board moved when its offset differs by more than kMotion pixels from that of a registered read in the last
// kMotionWindow, or, with none, from the registered read before it if that is at most kConfirmMax old.
constexpr int kMotion = 3;
constexpr int64_t kMotionWindow = 120 * kMs;
// Every frame is read while the game clock shows tenths or at most 1:01, and for kModeMemory after it last did.
constexpr int64_t kLastMinuteTenths = 610;
constexpr int64_t kModeMemory = 2000 * kMs;
// Reads kept per field, and registered offsets kept. Their windows hold fewer below 730 reads a second, and a
// caller that repeats one timestamp cannot grow them past this.
constexpr size_t kMaxReads = 512;
// A layout's clock has at most four digits, so neither side has more.
constexpr size_t kClockDigits = 4;

struct Clock {
  int64_t tenths;
  bool shows_tenths;
};

// Clock text to tenths of a second and whether the display shows tenths. Empty for other text.
std::optional<Clock> ParseClock(const std::string& text) {
  const auto separator = text.find_first_of(":.");
  if (separator == std::string::npos)
    return std::nullopt;
  const auto number = [&text](size_t begin, size_t end) -> std::optional<int64_t> {
    if (end == begin || end - begin > kClockDigits)
      return std::nullopt;
    int64_t value = 0;
    for (size_t i = begin; i < end; ++i) {
      if (text[i] < '0' || text[i] > '9')
        return std::nullopt;
      value = 10 * value + (text[i] - '0');
    }
    return value;
  };
  const auto first = number(0, separator), second = number(separator + 1, text.size());
  if (!first || !second)
    return std::nullopt;
  if (text[separator] == ':')
    return Clock{(*first * 60 + *second) * 10, false};
  return Clock{*first * 10 + *second, true};
}

std::string TenthsText(int64_t tenths) {
  return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10);
}

// The whole tenths in a span, rounded down: past the end of a line the span is negative and so is the value.
__int128 TenthsIn(__int128 span) {
  return span / kTenth - (span % kTenth < 0 ? 1 : 0);
}
} // namespace

void ReadingFilter::Field::Reset() {
  reads.clear();
  spells = 0;
  last.reset();
  run.reset();
  confirmed.reset();
  firm = false;
  model.reset();
  since.reset();
}

void ReadingFilter::Field::Push(Time time, const std::string* text, bool first) {
  while (!reads.empty() && time - reads.front().time > kTenthsWindow)
    reads.pop_front();
  Clock parsed{0, false};
  if (text && clock) {
    // Not a clock: a read without a value.
    if (const auto value = ParseClock(*text))
      parsed = *value;
    else
      text = nullptr;
  }
  if (!text) {
    run.reset();
    return;
  }
  if (run && run->text == *text)
    ++run->count;
  else
    run = Run{*text, time, 1};
  if (last != *text) {
    last = *text;
    ++spells;
  }
  if (reads.size() == kMaxReads)
    reads.pop_front();
  reads.push_back(Read{time, *text, spells, parsed.tenths, parsed.shows_tenths});
  if (first) {
    confirmed = Confirmed{time, *text, parsed.tenths, parsed.shows_tenths};
    firm = false;
  }
  if (parsed.shows_tenths) {
    Tenths(time, parsed.tenths);
    if (const auto tenths = ModelValue(time)) {
      confirmed = Confirmed{time, TenthsText(*tenths), *tenths, true};
      firm = true;
    }
    return;
  }
  if (first)
    return;
  for (const auto& earlier : reads) {
    const Time gap = time - earlier.time;
    if (gap < kConfirmMin || gap > (clock ? kClockConfirmMax : kConfirmMax))
      continue;
    const bool tick = clock && !earlier.shows_tenths && earlier.tenths - parsed.tenths == 10;
    if (earlier.text == *text || tick) {
      confirmed = Confirmed{time, *text, parsed.tenths, false};
      firm = true;
      // The display is back to whole seconds.
      model.reset();
      return;
    }
  }
}

// One tenths read of the value w at this time: updates the model.
void ReadingFilter::Field::Tenths(Time time, int64_t w) {
  const bool current = model && time - model->time <= kRunAge;
  const std::optional<int64_t> stopped = current && !model->running ? std::optional(model->tenths) : std::nullopt;
  const std::optional<Model> line = current && model->running ? model : std::nullopt;
  const bool eight = w % 10 == 8;
  bool halted =
      stopped == w || (run->count >= kStopReads && time - run->start >= (eight ? kStopSpanEight : kStopSpan));
  if (line && !halted) {
    // The line shows w up to this time. A run of w that began before then and is still read a whole tenth
    // later is no ghost; two tenths and the spread of a line later when w ends in 8.
    const Time left = line->end - w * kTenth;
    halted = run->start <= left && time >= left + (eight ? 2 * kTenth + kRunSpread : kTenth);
  }
  if (halted) {
    model = Model{false, w, 0, time, 0};
    since = time;
    return;
  }
  // Where each spell of a value that is no longer being read ended, as the end of the line it implies. What ended
  // before the clock was last found stopped says nothing about how it runs now, and an end is left out when reads
  // of two other values are below its line: it is late.
  struct End {
    Time end;
    int64_t tenths;
  };
  // The last read of each spell. The reads of a spell are next to one another.
  std::vector<const Read*> last_reads;
  for (const auto& read : reads) {
    if (!read.shows_tenths || read.tenths == w || (since && read.time < *since))
      continue;
    if (!last_reads.empty() && last_reads.back()->spell == read.spell)
      last_reads.back() = &read;
    else
      last_reads.push_back(&read);
  }
  std::vector<End> ends;
  for (const Read* read : last_reads) {
    const Time through = read->tenths * kTenth + read->time + kRunMargin;
    // How many other values were read below the line, up to two.
    int below = 0;
    int64_t first_below = 0;
    for (const auto& other : reads) {
      if (!other.shows_tenths || other.tenths == read->tenths ||
          other.tenths >= TenthsIn(through - other.time - kRunKeep))
        continue;
      if (below && other.tenths != first_below) {
        below = 2;
        break;
      }
      first_below = other.tenths;
      below = 1;
    }
    if (below < 2)
      ends.push_back({read->tenths * kTenth + read->time, read->tenths});
  }
  std::sort(ends.begin(), ends.end(), [](const End& a, const End& b) {
    return a.end != b.end ? a.end < b.end : a.tenths < b.tenths;
  });
  // The most values that agree within kRunSpread, and the latest end of the earliest such set: a ghost only makes
  // an end late.
  int best = 0;
  Time top = 0;
  std::vector<int64_t> agreeing;
  for (size_t i = 0, j = 0; i < ends.size(); ++i) {
    while (ends[i].end - ends[j].end > kRunSpread)
      ++j;
    agreeing.clear();
    for (size_t k = j; k <= i; ++k)
      agreeing.push_back(ends[k].tenths);
    std::sort(agreeing.begin(), agreeing.end());
    const int values = static_cast<int>(std::unique(agreeing.begin(), agreeing.end()) - agreeing.begin());
    if (values > best) {
      best = values;
      top = ends[i].end;
    }
  }
  const Time end = top + kRunMargin;
  const int values = std::min(best, kRunValues);
  if (line) {
    const Time running = line->end;
    const int support = line->support;
    if (values == kRunValues || (values > support && end < running)) {
      if (running - kRunKeep <= end && end <= running)
        // The ends differ by a frame: keep the latest seen.
        model = Model{true, 0, running, time, std::max(support, values)};
      else if (end < running || end - running >= kTenth || TenthsIn(end - time) == TenthsIn(running - time))
        model = Model{true, 0, end, time, values};
      else
        // The later line would put the value back up: wait.
        model = Model{true, 0, running, time, support};
    } else if (w == std::max<Time>(0, TenthsIn(running - time))) {
      // This read is what the line shows.
      model = Model{true, 0, running, time, support};
    }
    return;
  }
  if (values == kRunValues) {
    model = Model{true, 0, end, time, values};
    return;
  }
  // One value is enough to start from a value the display is known to have held: a stopped clock's, or the whole
  // seconds a clock was confirmed at. The line goes through the last read of that value, or earlier when this read
  // shows that a lower value had already begun.
  int64_t known;
  if (stopped)
    known = *stopped;
  else if (firm && confirmed && !confirmed->shows_tenths)
    known = confirmed->tenths;
  else
    return;
  const auto held = std::find_if(reads.rbegin(), reads.rend(), [&](const Read& read) {
    return read.tenths == known && read.shows_tenths == stopped.has_value();
  });
  if (held == reads.rend())
    return;
  const Time anchor = known * kTenth + held->time + kRunMargin;
  // The latest line that shows w at this read.
  const Time begun = time + (w + 1) * kTenth - 1;
  if (w <= TenthsIn(anchor - time) && anchor - begun <= 2 * kTenth)
    model = Model{true, 0, std::min(anchor, begun), time, 1};
}

// Tenths the model shows at this time. Empty without a model or past the end of its line.
std::optional<int64_t> ReadingFilter::Field::ModelValue(Time time) const {
  if (!model || time - model->time > kRunAge)
    return std::nullopt;
  if (!model->running)
    return model->tenths;
  const Time tenths = TenthsIn(model->end - time);
  if (tenths > 0)
    return static_cast<int64_t>(tenths);
  // The end of the line is zero, and zero says the period is over: only when that is what is being read, however
  // the board spells it. A board that lights a leading zero shows 00.0.
  const auto read = run ? ParseClock(run->text) : std::nullopt;
  if (read && read->shows_tenths && read->tenths == 0)
    return 0;
  return std::nullopt;
}

bool ReadingFilter::Field::Repeats(Time time, const std::string* text) const {
  if (!text || !confirmed || !firm || time - confirmed->time > kClockConfirmMax)
    return false;
  if (!clock)
    return *text == confirmed->text;
  const auto parsed = ParseClock(*text);
  if (!parsed || parsed->shows_tenths || confirmed->shows_tenths)
    return false;
  const int64_t above = confirmed->tenths - parsed->tenths;
  return above == 0 || above == 10;
}

std::optional<std::string> ReadingFilter::Field::Publish(Time time) const {
  if (clock) {
    if (const auto tenths = ModelValue(time))
      return TenthsText(*tenths);
    // Tenths are published from their model alone: an older value is no longer what the clock shows.
    if (firm && confirmed && confirmed->shows_tenths)
      return std::nullopt;
  }
  const int64_t hold = firm && !clock ? kHoldNumber : kHoldClock;
  if (confirmed && time - confirmed->time <= hold)
    return confirmed->text;
  return std::nullopt;
}

ReadingFilter::ReadingFilter(const std::map<std::string, bool>& clocks) {
  fields_.reserve(clocks.size());
  for (const auto& [name, clock] : clocks) {
    fields_.emplace_back();
    fields_.back().name = name;
    fields_.back().clock = clock;
  }
}

void ReadingFilter::Reset() {
  for (auto& field : fields_)
    field.Reset();
  first_ = true;
  next_read_.reset();
  offsets_.clear();
  position_.reset();
  last_minute_.reset();
}

bool ReadingFilter::Wants(int64_t time_ns) const {
  const Time time = time_ns;
  if (!next_read_ || time >= *next_read_)
    return true;
  return last_minute_ && time - *last_minute_ <= kModeMemory;
}

void ReadingFilter::Push(
    int64_t time_ns,
    const Values& values,
    int dx,
    int dy,
    bool registered,
    const Alternatives& alternatives) {
  const Time time = time_ns;
  const auto apart = [](int64_t ax, int64_t ay, int64_t bx, int64_t by) {
    return std::max(std::abs(ax - bx), std::abs(ay - by)) > kMotion;
  };
  while (!offsets_.empty() && time - offsets_.front().time > kConfirmMax)
    offsets_.pop_front();
  bool moved = false;
  if (registered) {
    // The board moved if its offset differs from that of any registered read in the last kMotionWindow, or, when
    // there was none, from the registered read before this one.
    bool near = false;
    for (const auto& offset : offsets_) {
      if (time - offset.time > kMotionWindow)
        continue;
      near = true;
      moved = moved || apart(dx, dy, offset.dx, offset.dy);
    }
    if (!near && !offsets_.empty())
      moved = apart(dx, dy, offsets_.back().dx, offsets_.back().dy);
    if (offsets_.size() == kMaxReads)
      offsets_.pop_front();
    offsets_.push_back({time, dx, dy});
    position_ = {dx, dy};
  } else {
    // Read at the layout's own position: useless when the board is known to be elsewhere.
    moved = position_ && apart(position_->first, position_->second, 0, 0);
  }
  // What a field read: its value, or, for a clock, of its alternatives the one text the field repeats, when there
  // is one such text and no other. A first digit that has lit as a numeral that shows like 0 leaves the value its
  // reads confirmed among the alternatives, and the board shows another value: 85 after 5, 85:23 after 5:23. So a
  // text with more digits than the confirmed one repeats nothing, and a number, whose text has no leading zero to
  // tell by, takes nothing from alternatives.
  const auto read = [&](const Field& field) -> const std::string* {
    const auto value = values.find(field.name);
    if (value != values.end() && value->second)
      return &*value->second;
    const auto choices = alternatives.find(field.name);
    if (choices == alternatives.end() || !field.clock)
      return nullptr;
    const std::string* repeated = nullptr;
    for (const auto& text : choices->second) {
      if (!field.Repeats(time, &text) || text.size() > field.confirmed->text.size() || (repeated && *repeated == text))
        continue;
      if (repeated)
        return nullptr;
      repeated = &text;
    }
    return repeated;
  };
  // A read of a moving board is smeared: it counts only for a field whose value it repeats. A read that did not
  // find the lamps while the board is elsewhere counts for nothing. A field that is discarded has no value.
  const std::string* game_clock = nullptr;
  for (auto& field : fields_) {
    const std::string* text = read(field);
    if (moved && !(registered && field.Repeats(time, text)))
      text = nullptr;
    if (field.name == "game_clock")
      game_clock = text;
    field.Push(time, text, first_);
  }
  first_ = false;
  if (game_clock) {
    if (const auto clock = ParseClock(*game_clock)) {
      if (clock->shows_tenths || clock->tenths <= kLastMinuteTenths)
        last_minute_ = time;
      else
        last_minute_.reset();
    }
  }
  if (!next_read_)
    next_read_ = time;
  // The first multiple of the interval after this read, counted from the first read.
  if (*next_read_ <= time)
    *next_read_ += ((time - *next_read_) / kReadInterval + 1) * kReadInterval;
}

ReadingFilter::Values ReadingFilter::Publish(int64_t time_ns) const {
  Values result;
  for (const auto& field : fields_)
    result.emplace_hint(result.end(), field.name, field.Publish(time_ns));
  return result;
}
} // namespace hm::scoreboard
