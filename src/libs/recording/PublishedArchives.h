#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/statusor.h"

// What a run published into a game directory, read without Qt: the grammar of an archive's name, the sidecar
// that states an archive's start, and the names the telemetry database of an archive's run can have. The
// desktop's archive catalog and its Highlights pairing answer from these functions, so that they and
// hstream-shifts read a game alike.
namespace hm::recording {

// An archive's name is GAME-ROUTE_output[-with-audio][--LABEL][-N] and its extension (docs/output-labels.md).
// GAME is the game id as publication spells it: without the blanks at its ends, each run of slashes one `_`.
struct PublishedArchiveName {
  std::string route; // as the name spells it: tracking | program_8k | program_4k | program_mobile | stitched
  std::string kind; // program | program_4k | program_mobile | stitched: tracking and program_8k are program
  std::string label; // the text after `--`, empty where the name has none
  int64_t generation = 0; // 0 where the name has no number, and where its number fits no 64 bits
};
// What `name`, a file's name with its extension, says as an archive of the game. nullopt for any other name:
// another game's, another route's, or an extension that is not `.mp4` in some mix of capital and small letters.
std::optional<PublishedArchiveName> ParsePublishedArchiveName(const std::string& game_id, const std::string& name);

// The sidecar beside an archive: the archive's name and this.
inline constexpr char kArchiveSidecarSuffix[] = ".hstream-archive.json";
std::string ArchiveSidecarName(const std::string& archive_name);
struct ArchiveSidecar {
  int64_t start_time_ms = 0; // game time of the archive's first picture
  std::optional<int64_t> duration_ms;
  std::optional<int> width, height;
  std::optional<std::string> game_id, kind;
};
// Reads the sidecar of the archive at `archive`. It has to be JSON as RFC 8259 writes it (after a byte order
// mark, which is passed over; a member named twice counts once, by its last value), with `schema` the number 1
// and `start_time_ms` a whole number from 0 to 1e15. A whole number may be written as a real: 350000.0 and
// 3.5e5 are 350000. The other members are optional, and one that is not what it should be is left out.
// NotFound where there is no sidecar; every other answer but OK says why the sidecar gives no start.
absl::StatusOr<ArchiveSidecar> ReadArchiveSidecar(const std::filesystem::path& archive);

struct PublishedArchive {
  std::string name; // the file's name in the game directory
  std::string route, kind, label;
  int64_t generation = 0;
  uint64_t size = 0;
  std::optional<int64_t> start_time_ms; // the sidecar's, where there is a sidecar that gives one
  int64_t duration_ms = -1; // the sidecar's, where it states one
  int width = 0, height = 0; // likewise
  std::string sidecar_game_id, sidecar_kind;
};
// The archives of the game in its directory, best first: program, its 4K copy, its mobile copy, the stitched
// panorama, each kind with its highest number first. Regular files directly in the directory that are not
// hidden, not symbolic links and not empty; one whose reservation `_hockeymon/NAME.hstream-pin` still stands
// is being published and is left out.
std::vector<PublishedArchive> DiscoverPublishedArchives(const std::filesystem::path& game, const std::string& game_id);

// The file names the telemetry database of an archive's run can have in the game directory, the most specific
// first: with the archive's label, named by the archive's number as written, by the number, and by the two
// older stems; then the same without the label, because a game's numbers are one series whatever the labels.
// An archive without a number can only have a database of the older stems or the game's number zero. No name
// for a number that fits no 64 bits, or for an empty game id.
std::vector<std::string> TelemetryDatabaseNamesFor(const std::string& game_id, const std::string& archive_name);
// The name to expect of the database where none of those is there: the game's, with the archive's label and
// number. Empty for an archive without a number.
std::string ExpectedTelemetryDatabaseName(const std::string& game_id, const std::string& archive_name);

} // namespace hm::recording
