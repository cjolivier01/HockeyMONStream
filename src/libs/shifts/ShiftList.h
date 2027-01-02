#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/ShiftJson.h"

// The shift list: which player was on the ice from when to when, as a detection or an import found it. One
// JSON document a run or an import, under a game's `_hockeymon/shifts/`. It is derived output: nobody edits
// it, and a new detection or a new import of its name replaces it. docs/shift-videos.md describes it member
// by member.
//
// Times are game time, the position in the synchronized recording, in whole milliseconds. A player is a side
// and the number worn; a list has no member for a person's name, a note or a title.
namespace hm::shifts {

inline constexpr char kShiftListSchema[] = "hstream-shifts-v1";

// The limits of a list, on read and on write, whichever is met first.
inline constexpr size_t kMaximumShiftListBytes = size_t{4} << 20;
inline constexpr size_t kMaximumPlayersASide = 64;
inline constexpr size_t kMaximumShiftsAPlayer = 256;
inline constexpr size_t kMaximumCandidatesAPlayer = 256;
inline constexpr size_t kMaximumPlayStretches = 4096;
inline constexpr size_t kMaximumPeriods = 16;
inline constexpr size_t kMaximumUnnamedRows = 4096;
inline constexpr size_t kMaximumOffRosterRows = 256;
inline constexpr size_t kMaximumWarnings = 64;
inline constexpr size_t kMaximumWarningCharacters = 256;
inline constexpr size_t kMaximumReportedNumbers = 128;

// A player: `home` or `away`, and the number worn in this game. A number is one or two digits with a zero
// before it kept (`7`, `07` and `00` are three numbers), or `u1` to `u9` for a sweater that shows none.
struct PlayerKey {
  std::string side, number;
};
bool IsSide(std::string_view text);
bool IsPlayerNumber(std::string_view text);
// A player written SIDE:NUMBER, as a command line names one.
std::optional<PlayerKey> ParsePlayerKey(std::string_view text);

// From `start_ms` up to and not including `end_ms`.
struct Span {
  int64_t start_ms = 0, end_ms = 0;
};

// The surest read of a player's number inside a shift or a candidate: when, on which sample of the run, where
// on the canvas and where in the pixels of the list's own archive (left, top, width, height), and what was
// read.
struct Look {
  int64_t time_ms = 0, sample_id = 0;
  std::array<int64_t, 4> box{}, archive_box{};
  std::string text;
  double confidence = 0;
};

struct Shift {
  int64_t start_ms = 0, end_ms = 0;
  double confidence = 1; // the probability that the player is on for most of it; 1 where a source gives none
  bool inferred = false; // no read of the number supports it
  std::optional<int64_t> reads;
  // What the detector's vote says of it: the mean number of its decoders that agree, and one decoder's mean
  // probability that the player is on.
  std::optional<double> votes, posterior;
  std::optional<Look> best_look;
};

// What exactly one of the detector's decoders shows and its vote therefore drops. Not a shift; where the ice
// time nobody is named for mostly is.
struct Candidate {
  int64_t start_ms = 0, end_ms = 0;
  std::string decoder;
  double confidence = 0;
  std::optional<int64_t> reads;
  std::optional<double> posterior;
  // Where it has reads: the surest of them, as a shift has its own.
  std::optional<Look> best_look;
};

struct Player {
  std::string side, number;
  std::string role; // skater | goalie; empty reads as skater
  std::vector<Shift> shifts;
  std::vector<Candidate> candidates;
};

// Time on the ice that could not be named. A row has a side, or it has none and a number: the time of a
// number both teams wear whose team could not be told. `empty_places`, the document's `slots`, is how many of
// a side's places on the ice stood empty. (Qt reads the word `slots` as its own: no name here is that.)
struct UnnamedRow {
  std::string side, number;
  int64_t start_ms = 0, end_ms = 0;
  std::optional<int64_t> reads, empty_places;
};

// A number read often that no roster holds, with the side whose sweaters it was read on where that is known.
struct OffRosterRow {
  std::string number, side;
  int64_t reads = 0;
};

struct Period {
  int64_t number = 0, start_ms = 0, end_ms = 0;
};

// What defines game time for the list. `origin_ns` is the game time of the run's first sample or, for an
// import, of the first picture of the archive its times were given in; `origin_source` says where that was
// read. The other members are what a run's synchronization was: each is there or is not.
struct Clock {
  std::optional<int64_t> origin_ns;
  std::string origin_source;
  std::optional<std::pair<int64_t, int64_t>> frame_rate;
  std::optional<int64_t> left_offset_ns, right_offset_ns;
  json::Node input_start_times; // an object as the run's configuration had it, or no node
  std::vector<std::string> first_chapters;
};
// A document's `clock` object, which a list and a game's corrections both have: read from its JSON, held to
// its rules, and written. `ReadClock` keeps the first fault in `fault`, as the reads of `json::Fields` do; a
// fault of either names the member as `clock.NAME`. `BuildClock` answers an object without members for a
// clock that says nothing.
Clock ReadClock(const json::Node& object, absl::Status* fault);
absl::Status ValidateClock(const Clock& clock);
json::Node BuildClock(const Clock& clock);

// An archive by its name in the game directory, and what was known of it when the list was made.
struct ArchiveRecord {
  std::string name;
  std::string route; // as the name spells it; empty where the name is no published archive's
  std::string pairing; // how it was tied to the run: name | receipt | asserted; empty for an import
  std::optional<int64_t> frames, size, start_time_ms, width, height;
};
struct EvidenceRecord {
  std::string name, sha256;
  int64_t looks = 0;
};
struct Generator {
  std::string revision, solver, play_model, parameters_sha256, roster_sha256;
  std::optional<int64_t> scanner;
};
struct Source {
  std::string kind; // detected | imported
  // Of a detected list: the run it was detected in.
  std::string database, run_id, started_utc;
  std::optional<int64_t> sample_count;
  std::optional<EvidenceRecord> evidence;
  std::optional<Generator> generator;
  // Of an imported list: the format of what was imported and the hash of its bytes.
  std::string format, sha256;
  std::optional<ArchiveRecord> archive;
};

// What a detection says of one side beside its shifts: how it told the side's sweaters from the other's, the
// sweaters' colour, and what it found of the roster.
struct DiscoveredNumber {
  std::string number;
  std::optional<int64_t> looks, segments;
  std::optional<double> explained;
};
struct TeamReport {
  std::string decided_by;
  std::optional<int64_t> matched_numbers;
  std::optional<std::array<int64_t, 3>> sweater_rgb;
  std::vector<DiscoveredNumber> discovered; // numbers that were found and that the roster lacks
  std::vector<std::string> replaced; // listed numbers a discovered one took the place of
  std::vector<std::string> never_read; // listed numbers no look read
};

struct ShiftList {
  std::string created_utc; // YYYY-MM-DDTHH:MM:SSZ
  std::string game_id;
  std::string bounds; // stay: a stay on the ice | clip: the interval is what a video shows, as it stands
  Clock clock;
  Source source;
  std::optional<TeamReport> home, away;
  std::string play_source;
  std::vector<Period> periods;
  std::optional<std::vector<Span>> play; // the stretches of play; no value where the list carries none
  std::vector<Player> players;
  std::vector<UnnamedRow> unnamed;
  std::vector<OffRosterRow> off_roster;
  std::vector<std::string> warnings;
};

// The rules a list has to keep, whoever made it: grammars, ranges, orders and limits. A fault names the
// member, such as `players[3].shifts[0].end_ms`, and what it has to be. Every text of a list is UTF-8: a list
// is written as JSON, and its reader takes no document that holds other bytes.
absl::Status ValidateShiftList(const ShiftList& list);

// A list from its text. DataLoss for a text that is not JSON; InvalidArgument for a document of another
// schema, said by the schema's name, and for one that breaks a rule. Members this build does not know are
// passed over.
absl::StatusOr<ShiftList> ParseShiftList(std::string_view text);
// The same from a file, each fault with the file's path before it. NotFound where the file is not there.
absl::StatusOr<ShiftList> ReadShiftList(const std::filesystem::path& path);
// The list as the text of its file. InvalidArgument for a list that breaks a rule or whose text is larger
// than a list may be.
absl::StatusOr<std::string> PrintShiftList(const ShiftList& list);

// The length of a set of spans with whatever they share counted once, and of what they share with play.
int64_t CoveredMilliseconds(std::vector<Span> spans);
int64_t PlayedMilliseconds(std::vector<Span> spans, const std::vector<Span>& play);

} // namespace hm::shifts
