#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/media/KeyframeReader.h"
#include "hstream/src/libs/media/Mp4Splice.h"
#include "hstream/src/libs/shifts/NumberReader.h"
#include "hstream/src/libs/shifts/PlayStretches.h"
#include "hstream/src/libs/shifts/ShiftEvidence.h"
#include "hstream/src/libs/shifts/ShiftGate.h"
#include "hstream/src/libs/shifts/ShiftLaunch.h"
#include "hstream/src/libs/shifts/ShiftRun.h"
#include "hstream/src/libs/shifts/ShiftScanSettings.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"

// The scan: one pass over what a finished run published, its telemetry database and a Program archive of the
// same run, into an evidence file. At the archive's key pictures it reads the number on the tracked boxes
// that are worth a read and the colour of the sweaters it sees; with the run's play and periods it writes
// them so that shifts can be solved, and solved again, without the archive and without the database.
//
// It is two steps. PlanScan reads the telemetry and decides everything that needs no picture: which pictures
// are looked at, where each tracked box lies in them, which looks the gate keeps, the play; and it refuses
// what a scan does not take, before a picture is decoded. RunScan decodes the pictures, reads the bands and
// adds one instant after another to an evidence writer, from the instant the writer stands at: a scan that
// was stopped goes on where its work file ends. Reading, planning and scanning take explicit paths; only
// the functions at the end of this header know a game's layout. docs/shift-detection.md describes it all.
namespace hm::shifts {

// The reader's name in an evidence file. The version of the scan, what `scanner.version` states, is
// `kScannerVersion` of ShiftEvidence.h, where a program that only reads evidence finds it too.
inline constexpr char kScanReader[] = "stock";

// How far a step is, for a line a second: `done` of `total` of `stage`.
struct ScanProgress {
  std::string stage; // telemetry | scan
  int64_t done = 0, total = 0;
};
using ScanTold = std::function<void(const ScanProgress&)>;

// ---- The archive alone.

// The key pictures of an archive that a scan looks at.
struct ArchiveLooks {
  media::Mp4Index index;
  // The archive's pictures that are looked at, from 0, ascending: every sync sample that lies at least the
  // look interval after the last one taken.
  std::vector<int64_t> frames;
  // How many of them a second.
  double looks_per_second = 0;
};
// Reads the archive's index and chooses its looks. Refused by name, with FailedPrecondition, beside what
// media::ReadMp4Index refuses: an archive whose stream may show its pictures in another order than its
// samples have, and one that gives fewer looks a second than `refuse_below_looks_per_second`, with the
// rate it gives.
absl::StatusOr<ArchiveLooks> LookAtArchive(const std::filesystem::path& archive, const ScanSettings& settings);

// Whether the archive can be the run's, by content: it lacks at most the run's last eight pictures, and each
// picture that is looked at has the time of its sample, picture n of sample n + 1, to a millisecond and a
// half. This can only refute: another run of the same recording passes it. FailedPrecondition says which
// does not hold.
absl::Status CheckPair(const RunHeader& run, const ArchiveLooks& archive);

// ---- The plan.

struct ScanSources {
  std::string game_id; // as the evidence states it
  std::filesystem::path database, archive;
  std::string archive_route; // program_4k | program | program_mobile, as the archive's name says
  std::string pairing; // how the archive was taken for the run's: name | receipt | asserted
  Origin origin; // the game time of the run's first sample, and which record gave it
  // The run's launch drew into its picture, and a person says to scan it all the same.
  bool allow_drawn_picture = false;
};

// One look as the plan knows it.
struct PlannedLook {
  RunLook look;
  PictureBox box; // in the picture; no size where the look has no place in it
  float source_height = 0, inside_box = 0, in_torso = 0;
  bool read = false; // the gate keeps it
};
struct PlannedInstant {
  int64_t frame = 0, sample_id = 0, pts_ns = 0, archive_pts_ns = 0;
  bool placed = false; // the sample has a Program camera and a rotation: its looks have a place
  bool has_camera = false;
  CanvasBox camera;
  double angle_deg = 0;
  size_t first_look = 0, looks = 0;
};

struct ScanPlan {
  // What the work file is bound to, and the rows the scan sets when it is through: what it found and what
  // a person allowed.
  EvidenceMeta binding, notes;
  // What a person should read before the scan starts, each one sentence.
  std::vector<std::string> warnings;
  int picture_width = 0, picture_height = 0;
  std::vector<PlannedInstant> instants;
  std::vector<PlannedLook> looks;
  std::vector<ScanBand> bands;
  std::vector<OverlayRectangle> overlays;
  double gate_threshold = 0;
  int64_t looks_read = 0;
  // The ten-a-second tracks, the play and the periods, as the evidence takes them.
  std::vector<EvidenceTrack> tracks;
  std::vector<EvidenceStretch> play;
  std::vector<EvidencePeriod> periods;
  // The evidence's size, estimated from its rows, for the room a work directory needs.
  uint64_t estimated_bytes = 0;
};

// What a scan of `run` from `archive` is bound to: the run, the archive, the reader, the settings, what the
// launch drew. It needs no pass over the run's tracks, so a caller can tell, before the long pass, that the
// evidence a game holds is this scan's already. The same refusals as PlanScan's, as far as they need no
// tracks: the pair, the launch, the model ids.
absl::StatusOr<EvidenceMeta> ScanBinding(
    const ScanSources& sources,
    const RunHeader& run,
    const ArchiveLooks& archive,
    const ScanSettings& settings,
    const PlaySettings& play,
    const std::string& reader_sha256);

// Plans the scan of `run` from `archive`. `reader_sha256` is the hash of the recogniser's file, which the
// evidence is bound to. Refused by name, with FailedPrecondition, before a picture is read: a pair CheckPair
// refuses; a launch that drew on its players or burnt a rink map in, unless the sources allow it; a run
// launched without the Program crop; a run none of whose instants has a Program camera and a rotation; a
// model id the build lacks (NotFound); a run in which nothing moves, which has no play. `told` hears how far
// the pass over the telemetry is; `cancelled` ends it with Cancelled.
absl::StatusOr<ScanPlan> PlanScan(
    const ScanSources& sources,
    RunReader& run,
    const ArchiveLooks& archive,
    const ScanSettings& settings,
    const PlaySettings& play,
    const std::string& reader_sha256,
    const ScanTold& told,
    const std::function<bool()>& cancelled);

// ---- The pictures.

// The key pictures of an archive, one at a time. One source is for one thread.
class PictureSource {
 public:
  virtual ~PictureSource() = default;
  // Picture `frame` of the archive, of the size the plan states.
  virtual absl::StatusOr<media::RgbPicture> Read(int64_t frame) = 0;
};
// Makes one source for each decoding thread.
using PictureSourceFactory = std::function<absl::StatusOr<std::unique_ptr<PictureSource>>()>;
// Sources over media::KeyframeReader. Unimplemented, by name, in a build whose libavcodec decodes neither
// codec in software, which is the Jetson's: a scan runs on a desktop.
PictureSourceFactory ArchivePictures(const std::filesystem::path& archive, const media::Mp4Index& index);
// Whether this build can scan at all, asked without an archive: OK where its libavcodec decodes H.264 or HEVC
// on the CPU. Unimplemented, in the words a scan of an archive says it in, where it decodes neither, which is
// the Jetson's build. It opens nothing and loads no model.
absl::Status CheckScanDecoder();
// What `CheckScanDecoder` answers of a build whose libavcodec decodes H.264 and HEVC on the CPU or does not,
// with the names of its decoders for each that do not: the answer by itself, so that a test on a build that
// decodes holds what a build that does not is told.
absl::Status ScanDecoderAnswer(bool h264, const std::string& h264_others, bool hevc, const std::string& hevc_others);

// ---- The scan.

struct ScanCounts {
  int64_t instants = 0; // added by this call
  int64_t pictures = 0; // decoded
  int64_t bands = 0; // read
  int64_t not_finite = 0; // answers of the recogniser that were no numbers
  int64_t flagged = 0; // reads marked as meeting something the run drew
  double decode_seconds = 0, read_seconds = 0; // summed over the threads that decode; of the reading thread
};

// Scans from the instant `writer` stands at to the last, `threads.decoders` threads decoding ahead of the
// thread that calls, which reads the bands and adds the instants in their order. The ten-a-second tracks,
// the play and the periods go in first where the file lacks them. Work is committed every 512 instants and
// when the scan ends, however it ends: Cancelled where `cancelled` said so, with every instant that was
// added kept; any other failure likewise. `cancelled` is asked between two groups of bands, so a stop is
// answered when the group that is being read is through. When the last instant is in, the plan's notes are
// set; the caller completes the writer. At most `threads.decoders` pictures and the bands of 40 instants are
// held, whatever the game's length.
absl::Status RunScan(
    const ScanPlan& plan,
    const ScanThreads& threads,
    NumberReader& reader,
    const PictureSourceFactory& pictures,
    EvidenceWriter& writer,
    const ScanTold& told,
    const std::function<bool()>& cancelled,
    ScanCounts* counts);

// ---- A game's layout: which files a scan of a game reads, and where its evidence goes.

struct GameScanRequest {
  std::filesystem::path game;
  std::string game_id;
  // The run's number, where the game has more than one database; or both files by name, which may then be
  // of another label or number than each other.
  std::optional<int64_t> run;
  std::optional<std::filesystem::path> database, archive;
  // A person's word that the named archive is the named database's run's.
  bool pairing_asserted = false;
  // A person's word for the game time at which the run begins, where nothing recorded says.
  std::optional<int64_t> game_start_ns;
};
struct GameScanSources {
  std::filesystem::path database;
  // The archives to try, in the order of `shifts.scan.routes`, each with its route and how it was paired.
  struct Archive {
    std::filesystem::path path;
    std::string route, pairing;
  };
  std::vector<Archive> archives;
  Origin origin;
  // The evidence file's name in the game's shift directory: `shifts[--label]-N.evidence`.
  std::string evidence_name;
};
// The database and the archives of a game's run. With neither a run nor files: the game's only telemetry
// database. An archive is the run's by its name: the database's label and number, one of the routes, not
// still being published. Files named by a person that are of another label or number need proof, a
// completed receipt of a managed run that names both, or the person's word. NotFound says what the game does
// not hold: the directory itself, a named file, a telemetry database of a completed run (of the run that was
// named, where one was), an archive of the run that a scan reads. FailedPrecondition says what does not fit
// and what to pass instead.
absl::StatusOr<GameScanSources> FindGameScanSources(const GameScanRequest& request, const ScanSettings& settings);

// Publishes a complete work file as the game's evidence: the look for an owner of the game, the shift lock,
// a copy into `_hockeymon/shifts/work/`, synced and renamed to `evidence_name`, the directory synced, and
// the game's inventory refreshed. The work file stays; the caller removes it. The inventory is refreshed for
// evidence that has its name and whose directory could not be synced as well: the answer is then that
// publication's (`PublishedUnflushed`), with what the refresh said where it failed too. Where the refresh
// alone fails, the answer says that the evidence is published and what the refresh said.
// `GameEvidenceIsPublished` tells those three answers from every other: the evidence is in the game, and a
// step after it had its name failed.
absl::Status PublishGameEvidence(
    const std::filesystem::path& game,
    const std::filesystem::path& work_file,
    const std::string& evidence_name,
    std::chrono::milliseconds patience,
    const Waiting& waiting);
// Whether an answer of `PublishGameEvidence` is of evidence that is in the game all the same: its directory
// could not be synced after it had its name, the game's inventory could not be refreshed, or both. A caller
// that gets it has published: it does what follows a publication, and fails.
bool GameEvidenceIsPublished(const absl::Status& status);

} // namespace hm::shifts
