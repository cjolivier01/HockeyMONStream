#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "yaml-cpp/yaml.h"

namespace hm::scoreboard {
// A run's scoreboard timeline is a text file of JSON lines: one header, then the readings the run published, each
// as Observation::JsonLine() writes it. The publication of a run names it `<game-id>_scoreboard-N.jsonl`, with the
// number of the run's archives. `hstream-read-scoreboard` prints the same reading lines without a header, so its
// output is read as a timeline too.
//
// A reading's time is game time: the position in the synchronized recording, whatever the run's playback start.
inline constexpr char kTimelineSchema[] = "hstream-scoreboard-timeline-v1";
inline constexpr char kReadingSchema[] = "hstream-scoreboard-reading-v1";

struct TimelineHeader {
  std::string game_id;
  // The run's playback start in the recording, as its archives' sidecars give it.
  int64_t start_time_ms = 0;
};

struct TimelineReading {
  int64_t time_ns = 0;
  // Every field of the layout: a number as the board showed it, a clock in milliseconds, and nothing for a field
  // the reader gave no value.
  std::map<std::string, std::optional<int64_t>> fields;
};

struct Timeline {
  // Absent for the output of `hstream-read-scoreboard`.
  std::optional<TimelineHeader> header;
  // Common layout of the readings, empty when the run switched layouts.
  std::string layout;
  // Ordered by time. Of two readings of one time the later line stands: a seek back reads the same frames again.
  std::vector<TimelineReading> readings;
};

// rink.scoreboard.readings.record_max_bytes of an effective configuration: the most a run keeps of its readings,
// which is the size of the file it writes. Names the key it refuses. The key is at most kMaximumTimelineBytes,
// which is what a reader reads: a reader takes any file a run can write, whatever configuration the run had, and
// reads no more of a file than that, in a desktop too.
inline constexpr uint64_t kMinimumTimelineBytes = 1024, kMaximumTimelineBytes = 64 * 1024 * 1024;
absl::StatusOr<uint64_t> ResolveTimelineBytes(const YAML::Node& config);

// What a timeline's numbers can be: a time, a number of the board and a clock are whole numbers a JSON reader
// keeps exactly. A reading names at most this many fields, and a line is at most this long.
inline constexpr int64_t kMaximumTimelineNumber = int64_t{1} << 53;
inline constexpr size_t kMaximumReadingFields = 64;
inline constexpr size_t kMaximumTimelineLineBytes = 64 * 1024;
// The values the two scores settle on, the ones a timeline opens with among them, that events are derived from.
// A day of games has a few hundred.
inline constexpr size_t kMaximumScoreChanges = 4096;

// Refuses a line that is not one of the two records or is longer than kMaximumTimelineLineBytes, a second header,
// a header after a reading, a number past kMaximumTimelineNumber and a reading of more than kMaximumReadingFields
// fields.
absl::StatusOr<Timeline> ParseTimeline(std::string_view text);
// Reads at most `maximum_bytes` of the file; a longer file is refused.
absl::StatusOr<Timeline> ReadTimeline(const std::string& path, size_t maximum_bytes);

// Collects a run's reading lines in memory and writes them once, so that no frame waits for a disk. Appending is
// safe from any thread. Lines past `maximum_bytes` are counted and dropped.
class TimelineRecorder {
 public:
  explicit TimelineRecorder(size_t maximum_bytes, bool editable_layout = false);
  // One reading line, without its newline. A line a reader would refuse is refused here: one that is not a
  // reading record, is longer than a timeline's line may be, names more fields or larger numbers than a reader
  // takes, or changes layout in a run with a fixed layout.
  absl::Status Append(std::string_view line);
  size_t readings() const;
  size_t dropped() const;
  // Writes the header and the readings to a new file of at most `maximum_bytes`, synchronized before it returns,
  // and says how many readings it holds: the header takes room too, so the last readings a full recorder kept can
  // be dropped here, and are counted. Refuses an existing file.
  absl::StatusOr<size_t> Write(const std::string& path, const TimelineHeader& header);

 private:
  const size_t maximum_bytes_;
  mutable std::mutex mutex_;
  std::vector<std::string> lines_;
  size_t bytes_ = 0;
  size_t dropped_ = 0;
  const bool editable_layout_;
  bool multiple_layouts_ = false;
  // The layout of the last reading kept.
  std::string layout_;
};

// What the board says happened, read from a whole timeline. Nothing is decided while a game is encoded: the board
// changes seconds after the play, a scorer takes a goal back, and one wrong value that the reader's reads agreed on
// is published. Each rule below therefore asks for a value to stand, and looks both ways from where it changed.
//
// Every time the rules use comes from `rink.scoreboard.events` of the baseline, which has no compiled-in fallback.
struct GameEventSettings {
  // A score one above the last holds this long before it is a goal. So does a penalty clock that lights.
  int64_t confirm_ns;
  // Any other change of a score holds this long: a correction, a board that was reset, a digit read wrong.
  int64_t correction_ns;
  // A game clock that shows one value this long stands, with or without readings in between.
  int64_t standing_ns;
  // Readings further apart than this leave the time of a change between them unknown.
  int64_t gap_ns;
  // With the game clock running at the change, the play is taken to be this long before the board changed.
  int64_t lead_ns;
  // A clock that had stood for longer than this when the board changed did not stop for the change: a shootout, a
  // board whose clock is not run.
  int64_t stop_age_ns;
  // A clock in whole seconds, read at times that are not the board's own, can show this much more or less than the
  // time between two readings accounts for.
  int64_t clock_slack_ms;
  // A penalty clock counts with the game clock. This much between the two is still the same penalty.
  int64_t penalty_slack_ms;
  // How long a penalty row can go unread and still be taken for the penalty it showed, where no game clock says.
  int64_t penalty_unread_ns;
  // A penalty row seen longer ago than this says nothing about a row that lights now.
  int64_t penalty_memory_ns;
  // A period starts at a whole minute, and at no less than this.
  int64_t shortest_period_ms;
  // Both scores set to nothing within this of each other are a board set for another game.
  int64_t board_reset_ns;
  // A score that is back, within this, at the value it fell from was read wrong in between. On a board set for
  // another game that takes both scores back; one score back is that game's goal.
  int64_t misread_ns;
  // The board names the period it plays within this of the play's start, and an event's period is the one the
  // board showed within this of the event.
  int64_t period_named_ns;
  // A game clock that leaves the value it stood at for another countdown and is set back to that value within
  // this stood all the while: a timeout.
  int64_t timeout_ns;
};
// Reads `rink.scoreboard.events` of an effective configuration, and names the key it refuses.
absl::StatusOr<GameEventSettings> ResolveGameEventSettings(const YAML::Node& config);

struct GameEvent {
  // Names the event among its timeline's: a goal by the score it left, a penalty by its side, period and game
  // clock, a period by its number, with "#2" and so on where a timeline has the same more than once. Two timelines
  // that read the same games give a goal the same id; one that begins after an earlier game on the board numbers
  // the later game's goals as that game's own. They can give a penalty ids a second apart: its clock is the one
  // the readings caught.
  std::string id;
  // "goal", "penalty", "period-start" or "period-end".
  std::string kind;
  // "home" or "away"; empty for a period.
  std::string side;
  // Where a clip of the event is anchored: the whistle of the stoppage the board changed in, where that began no
  // longer than `stop_age_ns` before the change, or else `lead_ns` before the change. A stoppage goes on through
  // a clock that is set while it stands, through a timeout's countdown, and through readings that went unread
  // where the clock shows one value on both sides of them.
  int64_t time_ns = 0;
  // When the board first showed the change.
  int64_t seen_ns = 0;
  // Whether `time_ns` is a stop of the game clock.
  bool at_clock_stop = false;
  // The change lies between two readings more than `gap_ns` apart, so its time is not known.
  bool uncertain = false;
  // The period the board showed within `period_named_ns` of the event, and its game clock: the clock that stood
  // when the board changed, where the event is anchored at a stoppage, or the clock when the board changed.
  // Nothing where the board showed none.
  std::optional<int64_t> period, clock_ms;
  // A goal: the score it left, as the timeline's goals and the scores it opens with give it. More than one goal
  // when the score rose by more than one at once.
  std::optional<int64_t> home_score, away_score;
  int64_t count = 1;
  // A penalty: the player its row showed last by the time it had stayed lit for `confirm_ns`, and the clock the
  // row first showed.
  std::optional<int64_t> player, penalty_ms;
};

struct GameInterval {
  int64_t begin_ns = 0, end_ns = 0;
};

struct GameEvents {
  // Ordered by `time_ns`.
  std::vector<GameEvent> events;
  // The whistle-to-whistle play of the periods: where the game clock ran, from the last reading that showed it
  // standing to the first that shows it standing again or at nothing. A period is play the board names a period
  // for: a warm-up, a minute between two periods or a timeout runs the clock too, and is not play. The guide's
  // Limits (docs/scoreboard-readings.md) name the countdowns that read as play all the same.
  std::vector<GameInterval> play;
};

// Refuses a timeline whose scores settle on more than kMaximumScoreChanges values.
absl::StatusOr<GameEvents> DeriveGameEvents(const Timeline& timeline, const GameEventSettings& settings);

// One event as a JSON line of schema `hstream-game-event-v1`: its fields under their names here, nothing where the
// board gave none, and its label with the two team names.
std::string EventJsonLine(const GameEvent& event, std::string_view home, std::string_view away);

// "7:43" for a clock in milliseconds, rounded down to the second.
std::string ClockText(int64_t milliseconds);
// One line for an event: "Goal: Bears, 2-1, period 2 at 7:43". The score is the home team's first.
std::string EventLabel(const GameEvent& event, std::string_view home, std::string_view away);
} // namespace hm::scoreboard
