// A cut's source whose archive stands outside the game: `VideoSourceRequest::archive_file`, and the same file
// handed to `VideoStates` by the archive's name. A caller that is staged a game's documents and holds the
// archive as an open file, which a web job is, names the archive by the name it was published under and says
// where its bytes are. The source, the plan, the cut and the video states from such a file are held to the same
// game with the same file inside it, which is what a desk has: the two have to answer alike in these games,
// none of which holds a run's database. With one, an archive's start can be read from the sidecars of the
// run's archives that stand in the game directory, and a file held elsewhere is not among them
// (docs/shift-videos.md, "For developers"): no case here has that. What `OpenVideoSource` itself refuses of a
// file is held by its sentence; what the index's reader refuses of one by its code, and a start the game does
// not record by its code and the words `No start is assumed`. The archives are MP4s written by hand
// (SyntheticMp4.h). Every game, player and number is made up.
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "hstream/src/libs/media/SyntheticMp4.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftClips.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftShown.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"

namespace fs = std::filesystem;
using namespace hm::shifts;
namespace media = hm::media;

namespace {
bool ok = true;
void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ok = false;
  }
}
void same(const std::string& got, const std::string& wanted, const std::string& what) {
  expect(got == wanted, what + ":\n  wanted " + wanted + "\n  got    " + got);
}
std::string Said(const absl::Status& status) {
  return status.ok() ? "OK"
                     : std::string(absl::StatusCodeToString(status.code())) + ": " + std::string(status.message());
}

fs::path Scratch() {
  const char* root = std::getenv("TEST_TMPDIR");
  std::string pattern = (root && *root ? fs::path(root) : fs::temp_directory_path()) / "shift-cut-source-XXXXXX";
  if (!::mkdtemp(pattern.data()))
    throw std::runtime_error("cannot make a scratch directory");
  return pattern;
}
std::string Slurp(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}
void Spit(const fs::path& path, const std::string& bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}
// Every path below a directory, sorted, one a line.
std::string Tree(const fs::path& directory) {
  std::vector<std::string> paths;
  for (const auto& entry : fs::recursive_directory_iterator(directory))
    paths.push_back(entry.path().lexically_relative(directory).string());
  std::sort(paths.begin(), paths.end());
  std::string text;
  for (const std::string& path : paths)
    text += path + "\n";
  return text;
}
// How many descriptors this process has open, the one that counts them included.
size_t OpenDescriptors() {
  size_t count = 0;
  for (const auto& entry : fs::directory_iterator("/proc/self/fd")) {
    static_cast<void>(entry);
    ++count;
  }
  return count;
}

// The 4K copy, the master and the mobile copy of run 3, and the 4K copy of run 4.
constexpr char kArchive[] = "game-a-program_4k_output-with-audio-3.mp4";
constexpr char kMaster[] = "game-a-program_8k_output-with-audio-3.mp4";
constexpr char kMobile[] = "game-a-program_mobile_output-with-audio-3.mp4";
constexpr char kOtherRun[] = "game-a-program_4k_output-with-audio-4.mp4";
constexpr char kArchiveSidecar[] = ".hstream-archive.json";
constexpr char kStamp[] = "2026-12-29T19:30:02Z";
constexpr char kList[] = "imported-first";
constexpr char kVideo[] = "game-a-shifts-home-17-program_4k-3-v1.mp4";
constexpr CorrectionSettings kCorrect{0.5, 6000};
constexpr ReviewSettings kReview{0.8, 300000};
const PlayerKey kPlayer{"home", "17"};

// An archive's bytes: 30 pictures a second, an IDR picture every third of a second. A minute of them, or as
// many pictures as a case asks for.
std::string Archive(uint32_t pictures = 1800) {
  media::test::SyntheticMp4 shape;
  shape.pictures = pictures;
  shape.index_first = true;
  return media::test::MakeSyntheticMp4(shape);
}

const fs::path& Root() {
  static const fs::path root = Scratch();
  return root;
}
int place_count = 0;
// A game directory named game-a that holds nothing yet, in a directory of its own.
fs::path NewGame() {
  const fs::path game = Root() / ("root-" + std::to_string(++place_count)) / "game-a";
  fs::create_directories(game);
  return game;
}
// A file outside every game, under a name that says nothing of what it holds: where a caller keeps an archive.
fs::path Held(const std::string& bytes) {
  const fs::path directory = Root() / ("held-" + std::to_string(++place_count));
  fs::create_directories(directory);
  Spit(directory / "4f6a9c", bytes);
  return directory / "4f6a9c";
}

// An imported list of home:17 whose own archive is `own`, which begins five minutes into the game: two shifts,
// given as positions in that archive.
ShiftList Imported(const std::string& own = kArchive) {
  ShiftList list;
  list.created_utc = "2026-12-29T03:12:45Z";
  list.game_id = "game-a";
  list.bounds = "stay";
  list.source.kind = "imported";
  list.source.format = "table";
  list.source.sha256 = std::string(64, 'a');
  ArchiveRecord record;
  record.name = own;
  record.start_time_ms = 300000;
  list.source.archive = record;
  list.clock.origin_ns = int64_t{300000} * 1'000'000;
  list.clock.origin_source = "sidecar";
  Player player;
  player.side = "home";
  player.number = "17";
  for (const auto& [start_ms, end_ms] : std::vector<std::pair<int64_t, int64_t>>{{10000, 25000}, {40000, 55000}}) {
    Shift shift;
    shift.start_ms = start_ms + 300000;
    shift.end_ms = end_ms + 300000;
    player.shifts.push_back(shift);
  }
  list.players.push_back(player);
  return list;
}
// Writes a game's list as a command does: under the lock.
void SaveList(const fs::path& game, const ShiftList& list) {
  const auto text = PrintShiftList(list);
  expect(text.ok(), "the list is one: " + Said(text.status()));
  const auto lock = ShiftLock::Take(game, Waiting{});
  expect(lock.ok(), "the shift lock is taken: " + Said(lock.status()));
  if (text.ok() && lock.ok()) {
    const absl::Status saved = (*lock)->Save(std::string(kList) + ".json", *text);
    expect(saved.ok(), "the list is saved: " + Said(saved));
  }
}

// The baseline's values, with no gap that joins two shifts.
VideoSettings Video() {
  VideoSettings settings;
  settings.trim_to_play = true;
  settings.lead_in_ms = 3000;
  settings.tail_ms = 5000;
  settings.maximum_stoppage_ms = 60000;
  settings.merge_gap_ms = 0;
  settings.include_inferred = false;
  settings.minimum_confidence = 0.5;
  settings.routes = {"program_4k", "program", "program_mobile", "stitched"};
  return settings;
}
ShiftSettings Settings() {
  ShiftSettings settings;
  settings.video = Video();
  settings.correct = kCorrect;
  settings.review = kReview;
  settings.patience = std::chrono::milliseconds(1000);
  return settings;
}
VideoExport How() {
  VideoExport how;
  how.patience = std::chrono::milliseconds(1000);
  how.created_utc = kStamp;
  return how;
}

// A request for an archive of a game by its name: of the game directory, or with a caller's own file for it.
VideoSourceRequest Request(const fs::path& game, const std::string& archive = kArchive, const fs::path& file = {}) {
  VideoSourceRequest request;
  request.game = game;
  request.game_id = "game-a";
  request.archive = archive;
  request.archive_file = file;
  request.routes = Video().routes;
  request.correct = kCorrect;
  request.review = kReview;
  return request;
}

// What a source says of its archive and of its clock on one line, or what refused it. The place its bytes are
// read from is not in it: that is what differs between a file of the game and a caller's.
std::string Shape(const absl::StatusOr<VideoSource>& source) {
  if (!source.ok())
    return Said(source.status());
  std::string text = source->archive_name + ", " + source->route + " " + std::to_string(source->generation) +
      ", begins at " + std::to_string(source->times.start_ms) + " (" + source->start_source + "), pictures from " +
      std::to_string(source->times.first_ms) + " to " + std::to_string(source->times.end_ms) + ", " +
      std::to_string(source->index.video.samples()) + " in " + std::to_string(source->index.file_size) +
      " bytes, list " + source->list_name + " " + source->list_sha256;
  for (const std::string& note : source->notes)
    text += " | " + note;
  return text;
}

// What a plan is, on one line: its hash, the names, the cut's size and the sidecar as it will be written.
std::string Shape(const absl::StatusOr<PlayerVideoPlan>& plan) {
  if (!plan.ok())
    return Said(plan.status());
  VideoSidecar sidecar = plan->sidecar;
  sidecar.created_utc = kStamp;
  const auto text = PrintVideoSidecar(sidecar);
  return plan->sha256 + " " + plan->prefix + " next " + plan->next_name + " current [" + plan->current + "] " +
      std::to_string(plan->splice.bytes) + " bytes\n" + (text.ok() ? *text : Said(text.status()));
}

// The video and the sidecar an export of home:17 leaves in a game, or what refused it.
struct Cut {
  std::string said; // OK, or the refusal
  std::string file_name, video, sidecar;
};
Cut Export(const VideoSourceRequest& request) {
  Cut cut;
  const auto source = OpenVideoSource(request);
  if (!source.ok()) {
    cut.said = Said(source.status());
    return cut;
  }
  const auto plan = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain);
  if (!plan.ok()) {
    cut.said = Said(plan.status());
    return cut;
  }
  const auto exported = ExportPlayerVideo(*source, *plan, How());
  cut.said = Said(exported.status());
  if (exported.ok()) {
    expect(exported->outcome == VideoOutcome::kWritten, "the export writes a video");
    cut.file_name = exported->file.filename().string();
    cut.video = Slurp(exported->file);
    cut.sidecar = Slurp(exported->file.string() + kVideoSidecarSuffix);
  }
  return cut;
}

// ---- A cut from a file outside the game is the cut from the same file inside it.

void Equal() {
  const std::string bytes = Archive();
  ShiftList list = Imported();
  list.source.archive->size = static_cast<int64_t>(bytes.size());
  list.source.archive->frames = 1800;

  // A desk's game: the archive stands in the game directory.
  const fs::path desk = NewGame();
  Spit(desk / kArchive, bytes);
  SaveList(desk, list);
  // The same game as a caller is staged it: the documents, and the archive as a file elsewhere.
  const fs::path staged = NewGame();
  SaveList(staged, list);
  const fs::path held = Held(bytes);

  const auto inside = OpenVideoSource(Request(desk));
  const size_t open_before = OpenDescriptors();
  const auto outside = OpenVideoSource(Request(staged, kArchive, held));
  expect(OpenDescriptors() == open_before, "a source of a caller's file leaves no descriptor open");
  expect(inside.ok(), "the desk's game opens: " + Said(inside.status()));
  expect(outside.ok(), "the staged game opens with the caller's file: " + Said(outside.status()));
  if (!inside.ok() || !outside.ok())
    return;
  same(
      Shape(outside),
      std::string(kArchive) + ", program_4k 3, begins at 300000 (sidecar), pictures from 300000 to 360000, 1800 in " +
          std::to_string(bytes.size()) + " bytes, list imported-first " + inside->list_sha256,
      "what the source of a caller's file says of its archive");
  same(Shape(outside), Shape(inside), "the source of the file outside the game, against the file inside it");
  same(outside->archive_path.string(), held.string(), "the bytes are read from the caller's file");
  same(inside->archive_path.string(), (desk / kArchive).string(), "and from the game's without one");

  // The plan: one hash, one name, one sidecar. The name is the archive's stored name, never the file's.
  const auto plan_inside = PlanPlayerVideo(*inside, kPlayer, Video(), Inclusion::kCertain);
  const auto plan_outside = PlanPlayerVideo(*outside, kPlayer, Video(), Inclusion::kCertain);
  expect(plan_inside.ok() && plan_outside.ok(), "both plan: " + Said(plan_outside.status()));
  same(Shape(plan_outside), Shape(plan_inside), "the plan from the file outside the game");
  if (plan_outside.ok()) {
    same(plan_outside->sidecar.archive_name, kArchive, "the sidecar names the archive as it was published");
    same(plan_outside->next_name, kVideo, "the video's name is made of the stored name");
    expect(
        Shape(plan_outside).find(held.filename().string()) == std::string::npos,
        "the plan's names and its sidecar do not name the caller's file");
  }

  // The export: the same bytes under the same name, and the same sidecar.
  const Cut cut_inside = Export(Request(desk));
  const Cut cut_outside = Export(Request(staged, kArchive, held));
  same(cut_inside.said, "OK", "the desk's export");
  same(cut_outside.said, "OK", "the export from the caller's file");
  same(cut_outside.file_name, kVideo, "the exported video's name");
  same(cut_outside.file_name, cut_inside.file_name, "one name for both");
  expect(!cut_inside.video.empty() && cut_outside.video == cut_inside.video, "the two videos are the same bytes");
  expect(!cut_inside.sidecar.empty(), "the desk's video has a sidecar");
  same(cut_outside.sidecar, cut_inside.sidecar, "the two sidecars");
  // Nothing was made beside the caller's file, and the staged game holds no archive.
  same(Tree(held.parent_path()), "4f6a9c\n", "what stands beside the caller's file after an export");
  expect(!fs::exists(fs::symlink_status(staged / kArchive)), "the staged game holds no archive");
  expect(Slurp(held) == bytes, "the caller's file is as it was");

  // Through a link: a caller holds its file open and names it by the descriptor, which is a link to it. The
  // game's own archive of the list may be no link; a caller's file is followed.
  const fs::path second = NewGame();
  SaveList(second, list);
  const int descriptor = ::open(held.c_str(), O_RDONLY | O_CLOEXEC);
  expect(descriptor >= 0, "the caller's file opens");
  const fs::path by_descriptor = fs::path("/proc") / std::to_string(::getpid()) / "fd" / std::to_string(descriptor);
  struct stat named {};
  expect(
      ::lstat(by_descriptor.c_str(), &named) == 0 && S_ISLNK(named.st_mode),
      "a descriptor's name is a link, which the game's own archive may not be");
  const Cut cut_descriptor = Export(Request(second, kArchive, by_descriptor));
  same(cut_descriptor.said, "OK", "the export from a file named by its descriptor");
  expect(cut_descriptor.video == cut_inside.video, "the video cut through a descriptor's name is the same bytes");
  same(cut_descriptor.sidecar, cut_inside.sidecar, "and its sidecar");
  if (descriptor >= 0)
    ::close(descriptor);
  const fs::path third = NewGame();
  SaveList(third, list);
  const fs::path link_to_held = held.parent_path().parent_path() / "a-link";
  fs::create_symlink(held, link_to_held);
  const Cut cut_link = Export(Request(third, kArchive, link_to_held));
  same(cut_link.said, "OK", "the export from a link to the file");
  expect(cut_link.video == cut_inside.video, "the video cut through a link is the same bytes");

  // Without a file, as before: a link of the archive's name in the game is no archive of the list.
  const fs::path linked = NewGame();
  SaveList(linked, list);
  fs::create_symlink(held, linked / kArchive);
  same(
      Said(OpenVideoSource(Request(linked)).status()),
      "FAILED_PRECONDITION: " + (linked / kArchive).string() + " is not a file",
      "a link in the game under the name of the list's own archive, with no file given");
  // With the file given `CheckArchiveBinding` is not called, so the link of that name in the game refuses nothing.
  expect(
      OpenVideoSource(Request(linked, kArchive, held)).ok(),
      "the same game with the caller's file: " + Said(OpenVideoSource(Request(linked, kArchive, held)).status()));
}

// ---- The list's own archive is held to the list's record, by the size it recorded.

void Bound() {
  const std::string bytes = Archive(), shorter = Archive(1790);
  expect(bytes.size() != shorter.size(), "the two archives differ in size");
  ShiftList list = Imported();
  list.source.archive->size = static_cast<int64_t>(bytes.size());
  const fs::path game = NewGame();
  SaveList(game, list);
  const fs::path held = Held(bytes), other = Held(shorter);

  expect(
      OpenVideoSource(Request(game, kArchive, held)).ok(),
      "a file of the size the list recorded: " + Said(OpenVideoSource(Request(game, kArchive, held)).status()));
  // Another size is another file. The refusal names the archive, and no path: the file's is the caller's.
  const absl::Status refused = OpenVideoSource(Request(game, kArchive, other)).status();
  same(
      Said(refused),
      std::string("FAILED_PRECONDITION: ") + kArchive + " has " + std::to_string(shorter.size()) + " bytes and had " +
          std::to_string(bytes.size()) + " when the list was made: it is another file",
      "a file of another size than the list recorded");
  expect(refused.message().find('/') == std::string_view::npos, "the refusal holds no path");
  // The size is the file's own, through a link too.
  const fs::path by_link = other.parent_path() / "a-link";
  fs::create_symlink(other, by_link);
  same(
      Said(OpenVideoSource(Request(game, kArchive, by_link)).status()),
      Said(refused),
      "a link to a file of another size is held to that file's size");

  // A list that recorded no size takes a file of any size, and still holds it to the pictures it recorded.
  list.source.archive->size.reset();
  list.source.archive->frames = 1800;
  SaveList(game, list);
  expect(OpenVideoSource(Request(game, kArchive, held)).ok(), "a list without a size, and its archive");
  same(
      Said(OpenVideoSource(Request(game, kArchive, other)).status()),
      std::string("FAILED_PRECONDITION: ") + kArchive +
          " has 1790 pictures and had 1800 when the list was made: it is another file",
      "a file of other pictures than the list recorded");
  // One that recorded neither takes the file for its archive by the name alone, as it takes a file of the game.
  list.source.archive->frames.reset();
  SaveList(game, list);
  const auto unrecorded = OpenVideoSource(Request(game, kArchive, other));
  expect(
      unrecorded.ok() && unrecorded->index.video.samples() == 1790,
      "a list that recorded nothing of its archive: " + Said(unrecorded.status()));

  // The archive that is named as the list's own is held to the list's record. Another archive of the list's
  // run is held to nothing, whatever the list recorded of its own.
  list.source.archive->size = static_cast<int64_t>(bytes.size());
  list.source.archive->frames = 1800;
  SaveList(game, list);
  const auto of_run = OpenVideoSource(Request(game, kMobile, other));
  expect(
      of_run.ok() && of_run->index.video.samples() == 1790 && of_run->archive_name == kMobile,
      "another archive of the list's run, of another size: " + Said(of_run.status()));

  // Where the game holds a file of the archive's name as well, a caller's file is the archive and the game's
  // is not held to the list's record: here the game's is another file than the list knew, and refused as that
  // without a file.
  Spit(game / kArchive, shorter);
  const auto beside_the_games = OpenVideoSource(Request(game, kArchive, held));
  expect(
      beside_the_games.ok() && beside_the_games->index.video.samples() == 1800 &&
          beside_the_games->archive_path == held,
      "a caller's file beside a file of the game under the archive's name: " + Said(beside_the_games.status()));
  same(
      Said(OpenVideoSource(Request(game)).status()),
      "FAILED_PRECONDITION: " + (game / kArchive).string() + " has " + std::to_string(shorter.size()) +
          " bytes and had " + std::to_string(bytes.size()) + " when the list was made: it is another file",
      "the game's own file of that name, with no file given");

  // A list that states no origin of its clock. Its own archive still has to be the file the list knew, and the
  // size is asked before the start, as of a file of the game. The start is then read as an import reads one,
  // from the game: here the game records none, and then its sidecar of the archive does; nothing calls the
  // archive another run's.
  const fs::path unstated = NewGame();
  list.clock.origin_ns.reset();
  list.clock.origin_source.clear();
  SaveList(unstated, list);
  same(
      Said(OpenVideoSource(Request(unstated, kArchive, other)).status()),
      Said(refused),
      "a file of another size under a list without an origin: the size is asked before the start");
  const absl::Status startless = OpenVideoSource(Request(unstated, kArchive, held)).status();
  expect(
      absl::IsFailedPrecondition(startless) &&
          startless.message().find("No start is assumed") != std::string_view::npos,
      "the list's own archive under a list without an origin, where the game records no start: " + Said(startless));
  Spit(unstated / (std::string(kArchive) + kArchiveSidecar), "{\"schema\": 1, \"start_time_ms\": 123000}\n");
  const auto from_sidecar = OpenVideoSource(Request(unstated, kArchive, held));
  expect(
      from_sidecar.ok() && from_sidecar->times.start_ms == 123000 && from_sidecar->start_source == "sidecar" &&
          from_sidecar->notes.empty(),
      "the same archive begins where the game's sidecar of it says: " + Shape(from_sidecar));
}

// ---- What is refused of a file and of a request that gives one.

void Refused() {
  const std::string bytes = Archive();
  const fs::path game = NewGame();
  SaveList(game, Imported());
  const fs::path held = Held(bytes);
  const std::string for_it = std::string("the file given for ") + kArchive;

  // A file chooses no archive: it comes with the archive's name, and is refused before anything is read.
  const char* const unnamed =
      "INVALID_ARGUMENT: a file is given for no archive: the archive whose bytes it holds has to be named";
  same(Said(OpenVideoSource(Request(game, "", held)).status()), unnamed, "a file without an archive's name");
  VideoSourceRequest by_kind = Request(game, "", held);
  by_kind.route = "program_4k";
  same(Said(OpenVideoSource(by_kind).status()), unnamed, "a file with a kind of archive in the name's place");
  same(
      Said(OpenVideoSource(Request(NewGame(), "", held)).status()),
      unnamed,
      "a file without a name, for a game that has no list");

  // A file that is not there, one that cannot be looked at, and what is no file.
  same(
      Said(OpenVideoSource(Request(game, kArchive, held.parent_path() / "absent")).status()),
      "NOT_FOUND: " + for_it + " is not there",
      "a file that is not there");
  const fs::path dangling = held.parent_path() / "dangling";
  fs::create_symlink(held.parent_path() / "absent", dangling);
  same(
      Said(OpenVideoSource(Request(game, kArchive, dangling)).status()),
      "NOT_FOUND: " + for_it + " is not there",
      "a link that leads nowhere");
  same(
      Said(OpenVideoSource(Request(game, kArchive, held / "below-a-file")).status()),
      "UNKNOWN: cannot look at " + for_it + ": Not a directory",
      "a path that leads through a file");
  same(
      Said(OpenVideoSource(Request(game, kArchive, held.parent_path())).status()),
      "FAILED_PRECONDITION: " + for_it + " is not a file",
      "a directory in the file's place");

  // The archive's name is a name of the game directory as before, whatever file comes with it.
  same(
      Said(OpenVideoSource(Request(game, (held.parent_path() / kArchive).string(), held)).status()),
      "INVALID_ARGUMENT: " + (held.parent_path() / kArchive).string() +
          " is not a file of the game directory: an archive is named by its file name there",
      "an archive named by a path outside the game");
  const auto by_path = OpenVideoSource(Request(game, (game / kArchive).string(), held));
  expect(
      by_path.ok() && by_path->archive_name == kArchive && by_path->archive_path == held,
      "an archive named by its path in the game is taken for its last part: " + Said(by_path.status()));

  // A file that is no MP4 is refused by what reads its index, as a file of the game is.
  const fs::path words = Held("no video at all");
  expect(
      absl::IsDataLoss(OpenVideoSource(Request(game, kArchive, words)).status()),
      "a file that is no MP4: " + Said(OpenVideoSource(Request(game, kArchive, words)).status()));
  // Without a file the game directory is asked, as it was: the staged game holds no archive.
  same(
      Said(OpenVideoSource(Request(game)).status()),
      std::string("NOT_FOUND: ") + kArchive + " is not in the game directory",
      "the same archive with no file given");
}

// ---- Which archive a file is, is said by its name: an archive of the list's run begins where the list's clock
// ---- does, and any other where its start is recorded in the game.

void OtherArchives() {
  const std::string bytes = Archive();
  // The list was made from the master, of which it recorded a size no file here has.
  ShiftList list = Imported(kMaster);
  list.source.archive->size = 12345;
  list.source.archive->frames = 7;
  const fs::path desk = NewGame();
  SaveList(desk, list);
  Spit(desk / kArchive, bytes);
  Spit(desk / kOtherRun, bytes);
  const fs::path staged = NewGame();
  SaveList(staged, list);
  const fs::path held = Held(bytes);
  const std::string beside_held = held.string() + kArchiveSidecar;
  const auto sidecar = [](int64_t start_ms) {
    return "{\"schema\": 1, \"start_time_ms\": " + std::to_string(start_ms) + "}\n";
  };

  // The 4K copy of the run the list is of: another kind, the same label and number. It begins where the list's
  // clock does and is held to nothing of the list's record, with the file outside the game as with it inside.
  const std::string copy_of_run = std::string(kArchive) +
      ", program_4k 3, begins at 300000 (sidecar), pictures from 300000 to 360000, 1800 in " +
      std::to_string(bytes.size()) + " bytes, list imported-first ";
  auto outside = OpenVideoSource(Request(staged, kArchive, held));
  auto inside = OpenVideoSource(Request(desk));
  expect(inside.ok(), "the desk's 4K copy opens: " + Said(inside.status()));
  if (inside.ok())
    same(Shape(outside), copy_of_run + inside->list_sha256, "another kind of the list's run, from a caller's file");
  same(Shape(outside), Shape(inside), "the same, against the file inside the game");

  // A sidecar that stands beside the caller's file is not the game's: it is not read, whatever it states.
  Spit(beside_held, sidecar(123000));
  outside = OpenVideoSource(Request(staged, kArchive, held));
  expect(outside.ok() && outside->notes.empty(), "a sidecar beside the caller's file says nothing: " + Shape(outside));
  // One in the game directory under the archive's name is the game's, and is said as on a desk.
  Spit(staged / (std::string(kArchive) + kArchiveSidecar), sidecar(123000));
  Spit(desk / (std::string(kArchive) + kArchiveSidecar), sidecar(123000));
  outside = OpenVideoSource(Request(staged, kArchive, held));
  inside = OpenVideoSource(Request(desk));
  expect(
      outside.ok() && outside->notes.size() == 1 &&
          outside->notes[0] ==
              "the sidecar of " + std::string(kArchive) +
                  " states another start, 00:02:03.000, which is not used: the list's clock begins at 00:05:00.000",
      "the game's sidecar of the archive states another start: " + Shape(outside));
  same(Shape(outside), Shape(inside), "the same, against the file inside the game");
  Spit(staged / (std::string(kArchive) + kArchiveSidecar), sidecar(300000));
  outside = OpenVideoSource(Request(staged, kArchive, held));
  expect(outside.ok() && outside->notes.empty(), "a sidecar of the game with the list's start: " + Shape(outside));

  // An archive of another run: its start is read as an import reads one, from the game. The staged game
  // records none, and the sidecar beside the caller's file is still not the game's.
  outside = OpenVideoSource(Request(staged, kOtherRun, held));
  inside = OpenVideoSource(Request(desk, kOtherRun));
  expect(
      absl::IsFailedPrecondition(outside.status()) &&
          outside.status().message().find("No start is assumed") != std::string_view::npos &&
          outside.status().message().find("a video is cut only from an archive whose start is known") !=
              std::string_view::npos,
      "another run's archive from a caller's file, with no start recorded in the game: " + Shape(outside));
  same(Shape(outside), Shape(inside), "the same, against the file inside the game");
  Spit(staged / (std::string(kOtherRun) + kArchiveSidecar), sidecar(5000));
  Spit(desk / (std::string(kOtherRun) + kArchiveSidecar), sidecar(5000));
  outside = OpenVideoSource(Request(staged, kOtherRun, held));
  inside = OpenVideoSource(Request(desk, kOtherRun));
  expect(
      outside.ok() && outside->times.start_ms == 5000 && outside->start_source == "sidecar" &&
          outside->generation == 4 && outside->notes.size() == 1 &&
          outside->notes[0] ==
              std::string(kOtherRun) +
                  " is not an archive of the list's own run: it is taken to be on the list's clock",
      "another run's archive begins where the game's sidecar of it says: " + Shape(outside));
  same(Shape(outside), Shape(inside), "the same, against the file inside the game");

  // The list's own archive, the master, named with a file that is not the master the list knew.
  same(
      Said(OpenVideoSource(Request(staged, kMaster, held)).status()),
      std::string("FAILED_PRECONDITION: ") + kMaster + " has " + std::to_string(bytes.size()) +
          " bytes and had 12345 when the list was made: it is another file",
      "the list's own archive by a file of another size");
}

// ---- Whether a video is current, asked of a caller's files by the archives' names: the word is the desk's.

void States() {
  // The mobile copy is another file than the 4K copy, ten pictures shorter, so that a file under the other's
  // name shows.
  const std::string bytes = Archive(), mobile_bytes = Archive(1790);
  ShiftList list = Imported();
  list.source.archive->size = static_cast<int64_t>(bytes.size());
  const ShiftSettings settings = Settings();

  // A desk's game with its 4K copy and its mobile copy, and a video of home:17 cut from each.
  const fs::path desk = NewGame();
  Spit(desk / kArchive, bytes);
  Spit(desk / kMobile, mobile_bytes);
  SaveList(desk, list);
  same(Export(Request(desk)).said, "OK", "the desk's video from the 4K copy");
  same(Export(Request(desk, kMobile)).said, "OK", "the desk's video from the mobile copy");
  const PublishedVideos of_desk = ListVideos(desk);
  expect(of_desk.videos.size() == 2 && of_desk.unread.empty(), "the desk's game has two videos");
  if (of_desk.videos.size() != 2)
    return;

  // The same game staged: the list, each video's sidecar, and for each video an empty file of its name, as a
  // caller that holds the videos elsewhere leaves one in a video's place. No archive.
  const fs::path staged = NewGame();
  SaveList(staged, list);
  fs::create_directories(staged / kVideoDirectory);
  for (const PublishedVideo& video : of_desk.videos) {
    Spit(staged / kVideoDirectory / video.file_name, "");
    fs::copy_file(
        desk / kVideoDirectory / (video.file_name + kVideoSidecarSuffix),
        staged / kVideoDirectory / (video.file_name + kVideoSidecarSuffix));
  }
  const PublishedVideos of_staged = ListVideos(staged);
  expect(
      of_staged.videos.size() == 2 && of_staged.videos[0].present && of_staged.videos[1].present,
      "the staged game lists the two videos as there");
  if (of_staged.videos.size() != 2)
    return;
  const fs::path held = Held(bytes), held_mobile = Held(mobile_bytes);

  // The list as it stands, and as a statement that drops the second shift leaves it.
  const auto shown = OpenShownList(staged, kList, std::nullopt, kCorrect);
  expect(shown.ok(), "the staged list is shown: " + Said(shown.status()));
  if (!shown.ok())
    return;
  Corrections corrections;
  Statement statement;
  statement.action = 1;
  statement.kind = StatementKind::kOffShift;
  statement.side = "home";
  statement.number = "17";
  statement.start_ms = 340000;
  statement.end_ms = 355000;
  statement.created_utc = "2026-12-29T18:04:11Z";
  corrections.statements = {statement};
  const EffectiveList dropped = EffectiveShifts(list, corrections, kCorrect);

  // The words of every video of a game for the two lists, a video a line.
  const auto words = [&](VideoStates& states, const PublishedVideos& videos) {
    std::string text;
    for (const PublishedVideo& video : videos.videos)
      text += video.sidecar.archive_name + ": " + VideoStateName(states.StateOf(&video, shown->effective)) + ", " +
          VideoStateName(states.StateOf(&video, dropped)) + "\n";
    return text;
  };
  const std::string both_current =
      std::string(kArchive) + ": current, out of date\n" + kMobile + ": current, out of date\n";
  VideoStates at_desk(desk, kList, settings);
  same(words(at_desk, of_desk), both_current, "the desk's word of its two videos");
  expect(at_desk.unchecked().empty(), "the desk checked both");

  // With each archive's file by its name, the staged game says the desk's word of each video.
  VideoStates with_files(staged, kList, settings, {{kArchive, held}, {kMobile, held_mobile}});
  same(words(with_files, of_staged), words(at_desk, of_desk), "the word of each video, from the caller's files");
  same(words(with_files, of_staged), both_current, "and what that word is");
  expect(with_files.unchecked().empty(), "nothing went unchecked: " + std::to_string(with_files.unchecked().size()));

  // A cut planned in the staged game from the caller's file finds its video there, by the empty file of the
  // video's name and the sidecar beside it: nothing is cut again.
  const auto source = OpenVideoSource(Request(staged, kArchive, held));
  expect(source.ok(), "the staged game opens: " + Said(source.status()));
  if (source.ok()) {
    const auto plan = PlanPlayerVideo(*source, kPlayer, Video(), Inclusion::kCertain);
    expect(plan.ok(), "and is planned: " + Said(plan.status()));
    if (plan.ok()) {
      same(plan->current, kVideo, "the plan knows the video that stands in the staged game");
      same(plan->next_name, "game-a-shifts-home-17-program_4k-3-v2.mp4", "and what a new one would be called");
      const std::string before = Tree(staged / kVideoDirectory);
      const auto exported = ExportPlayerVideo(*source, *plan, How());
      expect(
          exported.ok() && exported->outcome == VideoOutcome::kCurrent,
          "an export of a plan whose video is there writes nothing: " + Said(exported.status()));
      same(Tree(staged / kVideoDirectory), before, "the staged game's videos after it");
      expect(fs::file_size(staged / kVideoDirectory / kVideo) == 0, "the file of the video's name is as it was");
    }
  }

  // An archive that is given no file is looked for in the game, as without files: its videos are not checked,
  // and the line says why by the archive's name.
  VideoStates with_one(staged, kList, settings, {{kArchive, held}});
  same(
      words(with_one, of_staged),
      std::string(kArchive) + ": current, out of date\n" + kMobile + ": not checked, not checked\n",
      "one archive with a file and one without");
  same(
      with_one.unchecked().size() == 1 ? with_one.unchecked()[0] : std::to_string(with_one.unchecked().size()),
      std::string("whether the videos cut from ") + kMobile + " are current is not checked: " + kMobile +
          " is not in the game directory",
      "the line of the archive without a file");
  VideoStates with_none(staged, kList, settings);
  same(
      words(with_none, of_staged),
      std::string(kArchive) + ": not checked, not checked\n" + kMobile + ": not checked, not checked\n",
      "the staged game with no file at all");
  expect(with_none.unchecked().size() == 2, "a line an archive");
  VideoStates with_no_files(staged, kList, settings, {});
  same(words(with_no_files, of_staged), words(with_none, of_staged), "an empty set of files is no file");
  VideoStates with_empty_paths(staged, kList, settings, {{kArchive, fs::path()}, {kMobile, fs::path()}});
  same(words(with_empty_paths, of_staged), words(with_none, of_staged), "an empty path for an archive is no file");

  // A file under another archive's name serves that name alone.
  VideoStates misnamed(staged, kList, settings, {{kMaster, held}});
  same(words(misnamed, of_staged), words(with_none, of_staged), "a file for an archive no video names");
  // Each archive is asked of the file under its own name. With the two files under each other's names, the
  // list's own archive is another file than the list knew, which is not checked and said in the refusal's
  // words; and a cut from the other file under the mobile copy's name would write another video than the one
  // that was cut from the mobile copy.
  VideoStates swapped(staged, kList, settings, {{kArchive, held_mobile}, {kMobile, held}});
  same(
      words(swapped, of_staged),
      std::string(kArchive) + ": not checked, not checked\n" + kMobile + ": out of date, out of date\n",
      "the two files under each other's names");
  same(
      swapped.unchecked().size() == 1 ? swapped.unchecked()[0] : std::to_string(swapped.unchecked().size()),
      std::string("whether the videos cut from ") + kArchive + " are current is not checked: " + kArchive + " has " +
          std::to_string(mobile_bytes.size()) + " bytes and had " + std::to_string(bytes.size()) +
          " when the list was made: it is another file",
      "the line of the archive whose file is another");
}
} // namespace

int main() {
  Equal();
  Bound();
  Refused();
  OtherArchives();
  States();
  std::error_code error;
  fs::remove_all(Root(), error);
  return ok ? 0 : 1;
}
