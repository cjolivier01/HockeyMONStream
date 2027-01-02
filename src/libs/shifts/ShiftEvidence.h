#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

// The evidence of one run: what a scan of its Program archive and its telemetry saw, kept in one file so
// that shifts can be solved again without the archive and without the 3 GB database. A scan fills the
// tables below through EvidenceWriter; a solver gets them whole from ReadEvidence. docs/shift-detection.md
// describes the file.
//
// The file is an SQLite database of a kind of its own. It is no telemetry database: it has another
// application id, its name ends in none of the suffixes a recording is found by, and nothing publishes it
// as a run's output. This library knows no game directory: its callers name every path.
namespace hm::shifts {

inline constexpr int32_t kEvidenceApplicationId = 0x48534556; // the letters HSEV
inline constexpr int32_t kEvidenceUserVersion = 1;

// The version of the scan this build runs, which a file's `scanner.version` row states and a list solved from
// the file records by its number. A change that makes a scan store other values for the same run gets another
// version.
inline constexpr char kScannerVersion[] = "scan-1";

// How many numbers a look's colour descriptor has.
inline constexpr size_t kEvidenceColourValues = 69;

// What a writer puts into a file at most and a reader takes out of one. A game of an hour and a half has
// about 11,000 instants, 160,000 looks and 750,000 rows of the ten-a-second tracks. A caller that names no
// limits gets these.
struct EvidenceLimits {
  int64_t instants = 131072;
  int64_t looks_an_instant = 1024;
  int64_t looks = 2097152;
  int64_t reads = 8388608;
  int64_t tracks = 8388608;
  int64_t play_stretches = 4096;
  int64_t periods = 16;
  // Meta rows, the file's own three among them (evidence_key::kBinding, kTracks and kComplete), so a scan's
  // rows, its binding's keys and what it sets with SetMeta, are at most three fewer. A reader measures the
  // file's own rows like a scan's: a writer is given limits of three rows, 8 bytes a key and 1 byte a value
  // at least, and a binding whose keys, listed a line each in the row kBinding, are no longer than a value.
  int64_t meta_rows = 4096;
  size_t meta_key_bytes = 128, meta_value_bytes = 65536;
  size_t name_bytes = 32; // a reader's id, a band's name
  size_t text_bytes = 8; // what was read: one or two digits, or nothing
};

// A value that telemetry or the picture does not give is NaN in these structs and NULL in the file. Only
// the members that say so may be NaN.
inline constexpr double kNoEvidenceValue = std::numeric_limits<double>::quiet_NaN();

// One key frame of the archive that the scan looked at. Times are the run's clock in nanoseconds.
struct EvidenceInstant {
  int64_t k = 0; // 0, 1, 2 and so on, in time order
  int64_t frame = 0; // the archive's picture, from 0
  int64_t sample_id = 0; // the telemetry sample that picture shows
  int64_t pts_ns = 0; // that sample's time
  int64_t archive_pts_ns = 0; // the picture's own time in the archive
  // The sample's Program camera in canvas pixels. NaN where the sample has none: no look of this instant
  // has a place in the picture then.
  double camera_left = kNoEvidenceValue, camera_top = kNoEvidenceValue;
  double camera_width = kNoEvidenceValue, camera_height = kNoEvidenceValue;
  double angle_deg = 0; // the Program picture's rotation
  int64_t looks = 0; // the tracked boxes at this instant: the instant's rows of `looks`
};

// One tracked box at one instant.
struct EvidenceLook {
  int64_t k = 0; // the instant
  int64_t ordinal = 0; // the box's place among the instant's boxes, as telemetry orders them
  uint64_t track_id = 0; // the tracker's id: all 64 bits, compared for equality and nothing else
  int64_t class_id = 0;
  double left = 0, top = 0, width = 0, height = 0; // canvas pixels
  double score = 0;
  double source_height = 0; // the box's height in pixels of the picture it was cut from
  bool in_source = false; // the box lies inside the picture
  double inside_box = 0; // the share of the box that does
  // Canvas pixels a second, from the same id's boxes before and after the instant. NaN without them.
  double velocity_x = kNoEvidenceValue, velocity_y = kNoEvidenceValue;
  double velocity_dt = 0; // seconds between those two boxes; 0 without them
  double speed_heights = kNoEvidenceValue; // body heights a second; NaN without them
  // The sweater's colour descriptor. A number is NaN where its region has no pixel in the picture.
  std::array<float, kEvidenceColourValues> colour{};
};

// What one reader read in one band of a look.
struct EvidenceRead {
  int64_t k = 0, ordinal = 0; // the look
  std::string reader, band;
  double inside = 0; // the share of the band inside the picture
  bool overlay = false; // the band meets something the run drew into its own picture
  std::string text; // one or two digits, or nothing
  double confidence = 0;
  // The largest raw value of the first and of the second position. NaN where the band had no input.
  double logit1 = kNoEvidenceValue, logit2 = kNoEvidenceValue;
};

// One tracked box of the ten-a-second grid.
struct EvidenceTrack {
  int64_t sample_id = 0, ordinal = 0, pts_ns = 0;
  uint64_t track_id = 0;
  int64_t class_id = 0;
  double left = 0, top = 0, width = 0, height = 0, score = 0;
};

// A stretch of play, [start, end), and a period.
struct EvidenceStretch {
  int64_t start_ns = 0, end_ns = 0;
};
struct EvidencePeriod {
  int64_t number = 0; // from 1
  int64_t start_ns = 0, end_ns = 0;
};

// The meta rows: a key and its text.
using EvidenceMeta = std::map<std::string, std::string>;

// The keys. Values are text; a number is written in decimal.
namespace evidence_key {
// Written by the library itself, and refused from a caller:
inline constexpr char kBinding[] = "binding"; // the keys the scan was bound to, a line each
inline constexpr char kTracks[] = "tracks"; // "1" once the ten-a-second tracks, the play and the periods are in
inline constexpr char kComplete[] = "complete"; // "1" in a file whose scan finished

// What a scan is bound to. A scan hands these to EvidenceWriter::Open, and a work file is continued only
// under the same ones.
inline constexpr char kRunId[] = "run.id"; // the run's UUID
inline constexpr char kGameId[] = "game.id"; // the game id the database records
inline constexpr char kDatabaseName[] = "database.name"; // the telemetry database's file name
inline constexpr char kDatabaseSize[] = "database.size"; // its bytes
inline constexpr char kRunSamples[] = "run.samples"; // the run's sample count
inline constexpr char kRunFramePeriodNs[] = "run.frame_period_ns"; // the time between two of its samples
inline constexpr char kCanvasWidth[] = "canvas.width"; // the stitched canvas, in pixels
inline constexpr char kCanvasHeight[] = "canvas.height";
inline constexpr char kClassPrefix[] = "class."; // then a class id: the class's name
inline constexpr char kArchiveName[] = "archive.name"; // the archive's file name
inline constexpr char kArchiveSize[] = "archive.size"; // its bytes
inline constexpr char kArchiveFrames[] = "archive.frames"; // its pictures
inline constexpr char kArchiveRoute[] = "archive.route"; // program_4k, program, ...
inline constexpr char kArchiveWidth[] = "archive.width"; // its picture, in pixels
inline constexpr char kArchiveHeight[] = "archive.height";
inline constexpr char kArchivePairing[] = "archive.pairing"; // how it was taken for the run's: name, receipt, asserted
inline constexpr char kOriginNs[] = "origin.ns"; // the game time of the run's first sample
inline constexpr char kOriginSource[] = "origin.source"; // which record gave it
inline constexpr char kOffsetLeftNs[] = "offset.left_ns"; // the stitcher's two offsets
inline constexpr char kOffsetRightNs[] = "offset.right_ns";
inline constexpr char kSourceStartPrefix[] = "source_start."; // then a camera chapter's name: its start
inline constexpr char kFirstChapterLeft[] = "first_chapter.left"; // each camera's first chapter
inline constexpr char kFirstChapterRight[] = "first_chapter.right";
inline constexpr char kReaderPrefix[] = "reader."; // then a reader's id: the SHA-256 of the file it loaded
inline constexpr char kBandPrefix[] = "band."; // then a band's name: its four fractions of the box
inline constexpr char kSettingsSha256[] = "settings.sha256"; // the hash of the scan's settings
inline constexpr char kScannerVersion[] = "scanner.version";
inline constexpr char kOverlayPrefix[] = "overlay."; // then a name: a rectangle the run drew into, and its launch keys
inline constexpr char kPlayModel[] = "play.model"; // the play model's id
inline constexpr char kGateModel[] = "gate.model"; // the gate model's id
inline constexpr char kGateShare[] = "gate.share"; // the share of the looks that is read
inline constexpr char kColourColumns[] = "colour.columns"; // the names of a look's 69 colour numbers, in order
inline constexpr char kDetectorLabels[] = "detector.labels"; // the label file's name the run's launch states
inline constexpr char kDetectorClasses[] = "detector.classes"; // and its count of classes

// What a scan found and what a person allowed. A scan writes these with EvidenceWriter::SetMeta.
inline constexpr char kInstantsBeforeCamera[] = "instants.before_camera"; // instants before the first camera row
inline constexpr char kInstantsSkipped[] = "instants.skipped"; // instants skipped after it
inline constexpr char kLargestRotationDeg[] = "rotation.largest_deg";
inline constexpr char kLooksPerSecond[] = "looks_per_second"; // what the archive gave
inline constexpr char kDetectorBf16[] = "detector.bf16"; // "1": the run's detector was a BF16 engine
inline constexpr char kPlayRateUnfitted[] = "play.rate_unfitted"; // "1": a frame rate the play model was not fitted on
inline constexpr char kAllowedDrawnPicture[] = "allowed.drawn_picture"; // "1": scanned on a person's word
inline constexpr char kGateThreshold[] = "gate.threshold"; // the score from which a look was read
inline constexpr char kLooksRead[] = "looks.read"; // how many looks the gate kept
} // namespace evidence_key

// A meta row's text, and the same as a whole number. NotFound names a key the rows lack; InvalidArgument
// one whose text is no whole number.
absl::StatusOr<std::string> EvidenceText(const EvidenceMeta& meta, std::string_view key);
absl::StatusOr<int64_t> EvidenceInteger(const EvidenceMeta& meta, std::string_view key);

// Whether a shift list can state what evidence states of its run. A solve copies the game's id, the file names
// of the run's database and of its archive and the cameras' chapters from the evidence into the run's list,
// and a list keeps its rules for them (ShiftList.h: each is UTF-8, and a file's name is one without a path):
// a list that does not is refused when it is written, which is after the scan and after the solve. So a scan
// asks this of what it is bound to before it reads a picture, and a solve of the evidence it is given before
// it solves. InvalidArgument, "a shift list cannot state this run: " and the list's own rule, which names the
// list's member and never repeats its text. A key the rows lack is not asked.
absl::Status CheckEvidenceNames(const EvidenceMeta& meta);

// Everything a file holds. Instants in order of k; looks by instant and ordinal; reads by look, reader and
// band; tracks by sample and ordinal; play and periods in time order.
struct Evidence {
  EvidenceMeta meta;
  std::vector<EvidenceInstant> instants;
  std::vector<EvidenceLook> looks;
  std::vector<EvidenceRead> reads;
  std::vector<EvidenceTrack> tracks10;
  std::vector<EvidenceStretch> play;
  std::vector<EvidencePeriod> periods;
};

// Builds an evidence file as a work file, which its caller places on a local disk. The file is in SQLite's
// rollback-journal mode from its first byte and is never switched to another, so that the finished file
// is one file with nothing beside it.
//
// The unit of resumption is the instant. AppendInstant adds an instant with all its looks and reads, or
// nothing of it. Commit makes everything added since the last commit durable, in one transaction, so a
// scan that commits every so many instants loses at most those when it is interrupted: the next Open of
// the same file under the same binding answers how many instants are in (`instants()`), and the scan goes
// on with the instant of that index. The ten-a-second tracks, the play and the periods are one such unit
// together (WriteTracks, `has_tracks()`). What was added and not committed is gone after an interruption,
// whether the process ended or the writer was destroyed.
//
// What SQLite refuses comes back in SQLite's words after the file's name: InvalidArgument for a row a table
// rules out, Unavailable for a file another writer has locked, ResourceExhausted where SQLite calls the disk
// full, DataLoss where it calls the file damaged, Unknown for anything else, such as a directory in which no
// journal can be made. One exception: whatever SQLite refuses while Open reads the meta rows of a file that
// is there is DataLoss, whichever code SQLite gives it, as it is to a reader. An addition SQLite refuses is
// undone alone and the writer stands where it stood. Where SQLite gives up the whole transaction with a
// statement (a write that fails), whichever call the statement was of, or cannot finish a commit, the writer
// no longer knows what is in the file: every later call that adds, sets, commits or completes answers a
// status that ends in "open the work file again", and the next Open answers what SQLite kept.
//
// One writer a file, used from one thread.
class EvidenceWriter {
 public:
  // Creates the work file, or continues the one that is there. `binding` is what the scan is bound to: the
  // run, the archive, the readers, the settings. A new file records it. A file that is there is continued
  // only under the same binding, key for key and value for value: FailedPrecondition names the first key
  // that differs and never a value. A file that is no evidence work file is refused by name too. A file
  // that another writer is adding to answers Unavailable at the next addition. InvalidArgument, before any
  // file is made, for limits without room for a file's own meta rows and for a binding the limits do not
  // take; FailedPrecondition for a file that holds more meta rows than the limits take.
  static absl::StatusOr<std::unique_ptr<EvidenceWriter>> Open(
      const std::filesystem::path& work_file,
      const EvidenceMeta& binding,
      const EvidenceLimits& limits = EvidenceLimits());
  ~EvidenceWriter();
  EvidenceWriter(const EvidenceWriter&) = delete;
  EvidenceWriter& operator=(const EvidenceWriter&) = delete;

  // Where the work stands: the instants that are in, which is the next instant's k; whether the
  // ten-a-second tracks, the play and the periods are in; whether the file is complete.
  int64_t instants() const;
  bool has_tracks() const;
  bool complete() const;

  // Adds the next instant: `instant.k` is `instants()`, `instant.looks` the number of `looks`, each look and
  // read is of this instant, the looks' ordinals ascend, and each read is of one of the looks.
  // InvalidArgument names what is not so, a number that is NaN where it may not be, and a second read of
  // one look by one reader in one band; nothing of the instant is kept then.
  absl::Status AppendInstant(
      const EvidenceInstant& instant,
      const std::vector<EvidenceLook>& looks,
      const std::vector<EvidenceRead>& reads);
  // Adds the ten-a-second tracks (by sample and ordinal), the play (ascending, apart) and the periods
  // (numbered from 1), once.
  absl::Status WriteTracks(
      const std::vector<EvidenceTrack>& tracks,
      const std::vector<EvidenceStretch>& play,
      const std::vector<EvidencePeriod>& periods);
  // Sets a meta row that is not part of the binding, with what was added since the last commit. A row that
  // was set is set again in its place. InvalidArgument for a key or a value the limits do not take, and for
  // a new row where the scan's rows are as many as the limits take.
  absl::Status SetMeta(std::string_view key, std::string_view value);
  // Makes what was added since the last commit durable.
  absl::Status Commit();
  // Marks the file complete, commits and closes it. FailedPrecondition while the tracks are not in.
  // Nothing can be added afterwards; the file is ready for PublishEvidence.
  absl::Status Complete();

 private:
  struct State;
  explicit EvidenceWriter(std::unique_ptr<State> state);
  std::unique_ptr<State> state_;
};

// Publishes a complete work file: copies it to `staging_file`, syncs the copy, renames it to `destination`
// and syncs the directory. The caller names both: `staging_file` is a name of its own on the destination's
// file system (a file of that name is replaced), and a `destination` that exists is replaced whole.
// FailedPrecondition for a work file that is not complete, is still being written or is no evidence file:
// nothing is written then. A copy that cannot be made, written, synced or renamed is removed and the
// destination stays as it was; the status has the system's code and says which of them failed. One failure
// comes after the rename, the directory's sync: the file is then in its place, whole, and is not taken back.
// The answer has the system's code too, says that the file stands and what failed after it had its name, and
// `PublishedUnflushed` tells it from every other. The work file stays where it is.
absl::Status PublishEvidence(
    const std::filesystem::path& work_file,
    const std::filesystem::path& staging_file,
    const std::filesystem::path& destination);
// Whether a publication's answer is of a file that is published all the same: it has its name and holds every
// byte, and the sync of its directory after that failed. A caller that gets it has published the file: it
// does what follows a publication, and fails.
bool PublishedUnflushed(const absl::Status& status);

// Reads a published file, read-only, and leaves nothing beside it. NotFound for a file that is not there.
// FailedPrecondition names a file that is not evidence (no SQLite database, another application id), one of
// another version, one in SQLite's write-ahead mode, one with a journal beside it, one a scan did not
// finish, and one that holds more rows of a table than a reader takes or a meta row longer than it takes.
// DataLoss names what a file holds that its tables rule out, and three of the limits are among that: an
// instant that states more looks than `looks_an_instant`, and a reader's id, a band's name or a read's text
// longer than `name_bytes` and `text_bytes`. DataLoss is also whatever SQLite refuses while the file is read.
absl::StatusOr<Evidence> ReadEvidence(
    const std::filesystem::path& file,
    const EvidenceLimits& limits = EvidenceLimits());
// The meta rows alone, under those of ReadEvidence's refusals that need no other table: a file that is not
// there, its kind, its version, its journal mode, a journal beside it, its mark, the limits on meta rows, and
// what SQLite refuses while the meta rows are read.
absl::StatusOr<EvidenceMeta> ReadEvidenceMeta(
    const std::filesystem::path& file,
    const EvidenceLimits& limits = EvidenceLimits());

} // namespace hm::shifts
