// hstream-shifts stills: one picture of a player, a crop for each of his shifts at the surest read of his
// number, numbered as `list` numbers them, so that the shift that shows somebody else stands out on one
// grid. The crops are cut out of key pictures of the archive the list was scanned from, which takes the
// decoder: the command is a command of the program hstream-shifts-scan (ScanMain.cpp), which the tool starts
// (ScanProgram.cpp). docs/shift-videos.md, "A grid of stills".
//
// The picture shows children. Where it goes is the person's to say: by default GAME/shifts/, with --out the
// file that names. On its way into GAME/shifts/ the grid is staged under the game's private state, as
// `_hockeymon/shifts/work/stills.png`, and has left there when it has its name; a command that is killed in
// between leaves the staged file until the next command that saves a list, the corrections or the roster,
// writes a player's video or writes a grid without --out, each of which empties that directory first. --out
// stages in the directory of the file it names, and refuses a file under `_hockeymon`.
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/program/ProgramFileOutput.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftProgress.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftShown.h"
#include "hstream/src/libs/shifts/ShiftStills.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "src/apps/hstream-shifts/Commands.h"

namespace hm::shifts_tool {
namespace {
namespace fs = std::filesystem;

void Say(const std::string& text) {
  std::cerr << "hstream-shifts stills: " + text + "\n";
}
// A build that cannot decode is a thing that is missing, whatever code it comes with, as for a scan.
int Fail(const absl::Status& status) {
  Say(absl::IsCancelled(status) ? "stopped; no grid was written" : std::string(status.message()));
  return absl::IsUnimplemented(status) ? kMissing : ExitStatusOf(status);
}

// The progress lines of the reading: the first picture, the last, and one a second between them, each written
// by the library's one writer of such a line (ShiftProgress.h).
class Told {
 public:
  explicit Told(shifts::PlayerKey player) : player_(std::move(player)) {}
  void operator()(size_t done, size_t total) {
    const auto now = std::chrono::steady_clock::now();
    if (done != 0 && done != total && now - last_ < std::chrono::seconds(1))
      return;
    last_ = now;
    shifts::ProgressLine line;
    line.stage = "stills";
    line.player = player_;
    line.done = done;
    line.total = total;
    std::cout << shifts::FormatProgressLine(line) + "\n" << std::flush;
  }

 private:
  shifts::PlayerKey player_;
  std::chrono::steady_clock::time_point last_;
};

// A new file that holds these bytes, where a person named it: written into a temporary of its directory,
// synchronized, and given its name without replacing a file, as `sheet --out` writes its file. AlreadyExists
// where the name is taken, and nothing is written then. `named` says whether the file has its name where a
// step after that failed: every byte was written and synchronized before, so the file is whole, and it is not
// this command's to take back.
absl::Status WriteNewFile(const fs::path& destination, std::string_view bytes, bool* named) {
  *named = false;
  auto output = program::ProgramFileOutput::Create(destination);
  if (!output.ok())
    return output.status();
  // The mode any new file of this user gets; the temporary is private. A filesystem that keeps no modes is
  // no reason to fail.
  const mode_t mask = ::umask(0);
  ::umask(mask);
  ::fchmod((*output)->fd(), 0666 & ~mask);
  while (!bytes.empty()) {
    const ssize_t count = ::write((*output)->fd(), bytes.data(), bytes.size());
    if (count >= 0)
      bytes.remove_prefix(static_cast<size_t>(count));
    else if (errno != EINTR)
      return absl::UnavailableError(std::strerror(errno));
  }
  // A stop is looked for where the file is given its name: before it is synchronized, and after.
  struct stat file {};
  const bool known = ::fstat((*output)->fd(), &file) == 0;
  const absl::Status committed = (*output)->Commit(StopRequested);
  struct stat entry {};
  *named = !committed.ok() && known && ::lstat(destination.c_str(), &entry) == 0 && S_ISREG(entry.st_mode) &&
      entry.st_dev == file.st_dev && entry.st_ino == file.st_ino;
  if (committed.ok() && !(*output)->uncleaned_temporary().empty())
    Say((*output)->uncleaned_temporary());
  return committed;
}

// Whether a path is a directory or lies below it, both as they are once every link is followed.
bool Inside(const fs::path& path, const fs::path& directory) {
  const fs::path relative = path.lexically_relative(directory);
  return !relative.empty() && *relative.begin() != "..";
}
} // namespace

int Stills(const std::vector<std::string>& words) {
  const Arguments arguments(words, {"--player", "--shifts", "--run", "--out", "--game-id"}, {});
  if (arguments.plain().size() != 1)
    throw UsageError{"stills takes a game directory"};
  const fs::path game = arguments.plain()[0];
  const auto named = arguments.Value("--player");
  if (!named)
    throw UsageError{"stills takes whose grid to make: --player SIDE:NUMBER"};
  const auto player = shifts::ParsePlayerKey(*named);
  if (!player)
    throw UsageError{"--player is SIDE:NUMBER, such as home:17"};
  shifts::GameStillsRequest request;
  request.game = game;
  request.list = arguments.Value("--shifts").value_or("");
  if (const auto run = arguments.Value("--run")) {
    if (!request.list.empty())
      throw UsageError{"--shifts names a list and --run a run's: one of the two"};
    request.run = RunNumber(*run);
  }
  const auto out = arguments.Value("--out");
  if (out && fs::path(*out).filename().empty())
    throw UsageError{"--out names the file the grid is written to"};
  request.game_id = GameIdOf(game, arguments.Value("--game-id"));

  // Every value comes from the baseline, and none has a fallback here.
  const auto baseline = baseline_config::load();
  if (!baseline.ok()) {
    Say(std::string(baseline.status().message()));
    return kConfiguration;
  }
  const auto of_baseline = [&](const std::string& fault) {
    Say(fault + " (the baseline is " + baseline->path.string() + ")");
    return kConfiguration;
  };
  const auto settings = shifts::ResolveStillSettings(baseline->values);
  if (!settings.ok())
    return of_baseline(std::string(settings.status().message()));
  const auto correct = shifts::ResolveCorrectionSettings(baseline->values);
  if (!correct.ok())
    return of_baseline(std::string(correct.status().message()));
  std::string fault;
  const auto patience = AdmissionPatience(*baseline, &fault);
  if (!patience) {
    Say(fault);
    return kConfiguration;
  }
  request.correct = *correct;

  // Whether this build decodes pictures at all is asked before anything of the game is read: the command line
  // and the baseline are read by then, and a fault of either is said first.
  if (const absl::Status decoder = shifts::CheckStillDecoder(); !decoder.ok())
    return Fail(decoder);

  std::error_code error;
  if (!fs::is_directory(game, error))
    return Fail(absl::NotFoundError(game.string() + " is not a game directory"));
  // A file a person names is looked at now, before a picture is read.
  bool into_game = true;
  if (out) {
    if (const absl::Status usable = shifts::CheckStillsOutput(game, *out); !usable.ok())
      return Fail(usable);
    struct stat entry {};
    if (::lstat(out->c_str(), &entry) == 0)
      return Fail(absl::AlreadyExistsError(*out + " exists, and stills does not replace a file"));
    const fs::path directory = fs::path(*out).has_parent_path() ? fs::path(*out).parent_path() : fs::path(".");
    into_game = Inside(fs::weakly_canonical(directory, error), fs::weakly_canonical(game, error));
  }

  const auto stills = shifts::OpenGameStills(request);
  if (!stills.ok())
    return Fail(stills.status());
  for (const std::string& note : stills->notes)
    Say(note);
  if (!shifts::FindPlayer(stills->effective, *player))
    return Fail(
        absl::NotFoundError("the list " + stills->list_name + " holds no player " + shifts::PlayerName(*player)));
  const auto cells = shifts::PlanStills(stills->list, stills->corrections, stills->effective, *player);
  if (!cells.ok())
    return Fail(cells.status());

  // What the grid holds: his shifts and the candidates nobody has answered, and what each shows.
  size_t shifts = 0, candidates = 0, reads = 0, places = 0;
  size_t why[6] = {};
  for (const shifts::StillCell& cell : *cells) {
    ++(cell.candidate ? candidates : shifts);
    reads += cell.kind == shifts::StillKind::kRead;
    places += cell.kind == shifts::StillKind::kPlace;
    ++why[static_cast<size_t>(cell.reason)];
  }
  const std::string holds = shifts::PlayerName(*player) + " in the list " + stills->list_name + ": " +
      shifts::Counted(shifts, "shift", "shifts") + " and " + shifts::Counted(candidates, "candidate", "candidates");
  std::string without;
  for (const shifts::StillReason reason :
       {shifts::StillReason::kNoRead,
        shifts::StillReason::kNotInPicture,
        shifts::StillReason::kTakenOut,
        shifts::StillReason::kAdded,
        shifts::StillReason::kImported})
    if (const size_t count = why[static_cast<size_t>(reason)]; count > 0)
      without += (without.empty() ? "" : ", ") + std::to_string(count) + " " + shifts::StillReasonWords(reason);
  // A grid without a picture shows nothing: it is not written, and why is said.
  if (reads + places == 0) {
    Say(cells->empty() ? shifts::PlayerName(*player) + " has no shift and no candidate in the list " +
                stills->list_name + ": a grid of his would hold nothing"
                       : holds + ", and the list holds a look of none of them (" + without +
                "): a grid of his would hold no picture");
    return kRefused;
  }

  // The archive the list was scanned from, held to the list, and its pictures.
  const auto index = shifts::ReadGameStillArchive(*stills);
  if (!index.ok())
    return Fail(index.status());
  auto pictures = shifts::OpenStillPictures(stills->archive_path, *index);
  if (!pictures.ok())
    return Fail(pictures.status());
  Told told(*player);
  const auto crops = shifts::ReadStillCrops(
      *cells, **pictures, *settings, StopRequested, [&](size_t done, size_t total) { told(done, total); });
  if (!crops.ok())
    return Fail(crops.status());
  pictures->reset();

  shifts::StillGrid grid;
  grid.title = shifts::PlayerName(*player) + "  " + stills->list_name;
  grid.archive_start_ms = stills->archive_start_ms;
  const auto drawn = shifts::DrawStillGrid(*crops, grid, *settings);
  if (!drawn.ok())
    return Fail(drawn.status());
  const auto png = shifts::EncodeStillPng(*drawn);
  if (!png.ok())
    return Fail(png.status());
  if (StopRequested())
    return Fail(absl::CancelledError(""));

  fs::path written;
  if (out) {
    // A file inside the game is a write into the game: who owns the game is asked first.
    if (into_game)
      if (const absl::Status free = shifts::CheckGameIsFree(game, *patience, StopRequested); !free.ok())
        return Fail(free);
    written = *out;
    bool has_name = false;
    const absl::Status status = WriteNewFile(written, *png, &has_name);
    if (absl::IsAlreadyExists(status))
      return Fail(absl::AlreadyExistsError(*out + " exists, and stills does not replace a file"));
    if (has_name) {
      Say(written.string() + " holds the whole grid and has its name, but a step after that failed: " +
          std::string(status.message()) + ". The file is left as it is");
      return kFailed;
    }
    // A stop among them: the status keeps its kind, by which a stop is said as one.
    if (!status.ok())
      return Fail(
          absl::Status(status.code(), "cannot write " + written.string() + ": " + std::string(status.message())));
  } else {
    const std::string prefix = shifts::StillsPrefix(game, *stills, *player);
    if (prefix.empty())
      return Fail(absl::InvalidArgumentError(
          "the name of the game directory gives a grid no name: it holds no letter and no digit; --out names a "
          "file"));
    shifts::StillsPublication how;
    how.patience = *patience;
    how.waiting.wait = !NoWait();
    how.waiting.cancelled = StopRequested;
    how.waiting.told = [] { Say("waiting for another shift command that changes this game"); };
    const auto published = shifts::PublishGameStills(game, prefix, *png, how);
    if (!published.ok())
      return Fail(published.status());
    written = *published;
    // The grid is registered nowhere, as no video is. The command took the game's shift lock and staged the
    // grid under the game's private state, so the inventory is refreshed once, as after a video.
    if (const absl::Status refreshed = game_storage::RefreshManifest(game, "shifts"); !refreshed.ok()) {
      Say(written.string() +
          " is written, but the game's inventory could not be refreshed: " + std::string(refreshed.message()));
      return kFailed;
    }
  }

  std::string said = "wrote " + written.string() + ": " + holds + "; " + shifts::Counted(reads, "read", "reads") +
      (places > 0 ? ", " + shifts::Counted(places, "place", "places") : std::string()) +
      (without.empty() ? std::string() : "; without a look: " + without) + "\n" + "the grid is " +
      std::to_string(drawn->width) + "x" + std::to_string(drawn->height) + " pixels, " + std::to_string(png->size()) +
      " bytes, cut out of " + stills->archive_name + "\n";
  // What the command says is how a person learns the grid's name, which the command chose: it goes through
  // the tool's writer of a result (Commands.h), and where it cannot be written the command fails and says
  // that the grid is.
  if (const absl::Status printed = PrintCommandResult(said, "what it holds"); !printed.ok()) {
    Say(absl::IsCancelled(printed) ? "stopped after the grid was written: " + written.string()
                                   : written.string() + " is written; " + std::string(printed.message()));
    return ExitStatusOf(printed);
  }
  return kDone;
}
} // namespace hm::shifts_tool
