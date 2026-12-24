#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace hm::scoreboard {
// Decides what the reader publishes from what it reads. A digit that changes shows its old and new segments
// together for about five frames, and a camera that is bumped smears the board, so one frame can read a value the
// board never showed. The reader therefore reads every 100 ms, and every frame while the game clock is in its last
// minute. Each read gives a text or nothing for each field, the offset the kernel applied to the game clock's
// cells, and whether it found the clock's lamps there (registered).
//
// Every field
// - The first read after a reset is published as it is, for 260 ms, so a still image and the first sample after a
//   seek have values.
// - Only registered reads say where the board is. The board moved when a registered read's offset differs by more
//   than 3 pixels from that of a registered read in the last 120 ms (or, with none, from the previous registered
//   read if that is at most 260 ms old). Such a read is smeared, and counts only for what it repeats: a field's
//   value when the field's reads confirmed that value, or for a clock in whole seconds the value one second above
//   it, at most 460 ms ago. Its other fields are discarded. A read that is not registered was taken at the layout's
//   own position; it is discarded when the newest registered read since the reset put the board more than 3 pixels
//   from there.
// - A discarded field counts as read without a value.
// - A digit with dead segments shows some numerals alike, and a read then leaves a field between several texts:
//   its alternatives. For a clock in whole seconds such a read counts for the one alternative it repeats, in the
//   same sense: the value the field's reads confirmed, or the value one second below it, at most 460 ms ago. A
//   text with more digits than the confirmed value repeats nothing: it has a digit lit that was not. When none
//   repeats, or more than one, the field counts as read without a value. So a read with alternatives keeps a
//   clock's value and moves it on by a second, and starts nothing: not as a first read either. A number and a
//   clock in tenths take nothing from alternatives.
//
// Numbers (score, period, shots, player number)
// - A value is confirmed when an earlier read, 95 to 260 ms before, had it too. It is published for 1,000 ms after
//   its newest confirmation.
//
// Clocks showing whole seconds
// - A value is confirmed by an earlier read, 95 to 460 ms before, with the same value or exactly one second more.
//   The window is wider than a number's: a digit can take two reads to change, and the clock changes once a
//   second. It is published for 260 ms after its newest confirmation.
//
// Clocks showing tenths
// A digit that changes leaves a ghost of the old one for most of a tenth, so single reads are wrong more often than
// right. The filter keeps a model instead, which each tenths read updates from the tenths reads of the last 700 ms:
// - Running. A spell is the reads of one value with no other value read between them. The last read of a spell
//   whose value is no longer being read marks where that value's tenth may have run out. A ghost can only make that
//   late, so for the values the display really held, value * 100 ms + that time is the same instant: the end of the
//   line, where the clock reads zero. An end is left out when reads of two other values lie below its line, taken
//   25 ms later: no ghost shows a value before the display reaches it. When three different values agree on the
//   end of the line within 40 ms (among equal sets the earliest), the clock runs through the latest of them. Such
//   a set replaces the line in use; so does an earlier line that two values agree on when the line in use was
//   started from one. A line up to 25 ms earlier changes nothing, because the last clean frame of a value falls
//   anywhere in the frame before its end; and a later one that would put the value back up waits until both lines
//   show the same value, unless it is a whole tenth later.
// - Stopped. Either the display still shows a value a whole tenth after the line left it, in one run of reads with
//   none unread between them that began before the line left (a ghost of that value is shorter); or 14 reads in a
//   row agree over 200 ms (two ghosts in a row that look like the same digit are shorter). A value that ends in 8
//   needs more: the 8 that becomes a 7 and the 7 that becomes a 6 both still look like an 8, and so does the 0 that
//   becomes a 9, so such a run has to reach two tenths and 40 ms past the line, or last 440 ms. A stopped clock
//   stays stopped while its value is read, and values that ran out before its newest such read start no line.
// - Starting from one value. A stopped clock, and a clock confirmed in whole seconds, held a known value up to its
//   last read. The first tenths read that is not above the line through that point starts the clock on it, or on
//   the latest line that shows the value read at this read when that is earlier; a read more than two tenths below
//   starts nothing.
// - A read of the value the line shows keeps the line. The model is forgotten 500 ms after the last read that
//   kept, replaced or started it. While it lasts, the published value is what it shows at that time; once it is
//   forgotten the clock is unknown until the next model. A line at or past its end shows zero only while zero is
//   what is being read.
//
// Times are integer nanoseconds of game time. Reads are pushed in the order of their times: a caller whose time
// goes back resets the filter first. A field keeps its reads of the last 700 ms and the filter the offsets of the
// registered reads of the last 260 ms, at most 512 of either. scripts/scoreboard_reading_filter.py is the same
// filter for the offline reader, and both tests replay the reads in testdata/reading_filter.
class ReadingFilter {
 public:
  // A value per field name, as the display's text. A field with no key or an empty optional has none.
  using Values = std::map<std::string, std::optional<std::string>>;
  // The texts a read leaves a field between, per field name, for the fields it gives no value.
  using Alternatives = std::map<std::string, std::vector<std::string>>;

  // True marks a clock, whose text is minutes:seconds or seconds.tenths with at most four digits on each side; any
  // other text is a read without a value. A field marked false is a number.
  explicit ReadingFilter(const std::map<std::string, bool>& clocks);

  // Forgets every read. The next one is the first again.
  void Reset();
  // Whether to read the frame at this time: every 100 ms, and every frame for two seconds after the game clock
  // read tenths or at most 1:01.
  bool Wants(int64_t time_ns) const;
  // One read: what each field gave, the offset the kernel applied to the game clock's cells, and whether it found
  // the clock's lamps there. A field without a value may have alternatives.
  void Push(
      int64_t time_ns,
      const Values& values,
      int dx,
      int dy,
      bool registered,
      const Alternatives& alternatives = {});
  // Every field's value at this time, empty where the reads give none. What is published at a time depends only
  // on the reads pushed before it.
  Values Publish(int64_t time_ns) const;

 private:
  // Wider than the times the filter is given: a time plus the span a clock counts down does not fit 64 bits at
  // the top of their range.
  using Time = __int128;
  // One field's value in one read. spell counts the field's spells up to this read. tenths and shows_tenths are a
  // clock's; a number has neither.
  struct Read {
    Time time;
    std::string text;
    int64_t spell;
    int64_t tenths;
    bool shows_tenths;
  };
  // The value a field publishes, with the time of the read that confirmed it.
  struct Confirmed {
    Time time;
    std::string text;
    int64_t tenths;
    bool shows_tenths;
  };
  // The newest unbroken run of equal reads: its text, the time of its first read and how many.
  struct Run {
    std::string text;
    Time start;
    int64_t count;
  };
  // The model of a clock in tenths, with the time of the read that last kept, replaced or started it. A stopped
  // clock stands at tenths. A running one counts down the line that reaches zero at end; support is how many
  // values agreed on that line, 1 for a line started from one known value.
  struct Model {
    bool running;
    int64_t tenths;
    Time end;
    Time time;
    int support;
  };
  struct Field {
    std::string name;
    bool clock{false};
    // The reads of the last 700 ms that gave a value, oldest first.
    std::deque<Read> reads;
    // How many spells have begun, and the text of the newest read that gave a value.
    int64_t spells{0};
    std::optional<std::string> last;
    std::optional<Run> run;
    std::optional<Confirmed> confirmed;
    // Whether the confirmed value came from the rules and not from the first read.
    bool firm{false};
    // Tenths only: the model, and the time of the newest read that found the clock stopped.
    std::optional<Model> model;
    std::optional<Time> since;
    void Reset();
    void Push(Time time, const std::string* text, bool first);
    // Whether text is the value this field's reads confirmed at most 460 ms ago, or, for a clock in whole
    // seconds, one second below it.
    bool Repeats(Time time, const std::string* text) const;
    void Tenths(Time time, int64_t tenths);
    std::optional<int64_t> ModelValue(Time time) const;
    std::optional<std::string> Publish(Time time) const;
  };
  struct Offset {
    Time time;
    int dx, dy;
  };
  std::vector<Field> fields_;
  bool first_{true};
  std::optional<Time> next_read_;
  // The registered reads of the last 260 ms, oldest first, and the offset of the newest registered read.
  std::deque<Offset> offsets_;
  std::optional<std::pair<int, int>> position_;
  // The time of the newest game clock read, if it was in its last minute.
  std::optional<Time> last_minute_;
};
} // namespace hm::scoreboard
