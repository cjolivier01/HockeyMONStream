// hstream-shifts scan: reads the sweater numbers of a finished run from one of its Program archives and its
// telemetry database into the game's evidence file. The command is the program hstream-shifts-scan
// (ScanMain.cpp), which the tool starts (ScanProgram.cpp).
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/shifts/NumberReader.h"
#include "hstream/src/libs/shifts/ReaderCpus.h"
#include "hstream/src/libs/shifts/ShiftEvidence.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftNumbersRead.h"
#include "hstream/src/libs/shifts/ShiftProgress.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"
#include "hstream/src/libs/shifts/ShiftRun.h"
#include "hstream/src/libs/shifts/ShiftScan.h"
#include "hstream/src/libs/shifts/ShiftScanSettings.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftTime.h"
#include "hstream/src/libs/shifts/ShiftWorkDirectory.h"
#include "src/apps/hstream-shifts/Commands.h"

namespace hm::shifts_tool {
namespace {
namespace fs = std::filesystem;

constexpr char kWorkSuffix[] = ".evidence-work";
// How many of the numbers that were read most the summary names.
constexpr size_t kSummaryNumbers = 40;

void Say(const std::string& text) {
  std::cerr << "hstream-shifts scan: " + text + "\n";
}

// A scan's status as the tool's: a build that cannot decode and a model that cannot be had are things
// that are missing, whatever code they come with.
int Fail(const absl::Status& status, const std::string& kept = "") {
  if (absl::IsCancelled(status)) {
    Say("stopped" + (kept.empty() ? std::string("; nothing was written") : "; " + kept));
    return kStopped;
  }
  Say(std::string(status.message()) + (kept.empty() ? "" : " (" + kept + ")"));
  SayRefusal(status);
  if (absl::IsUnimplemented(status))
    return kMissing;
  return ExitStatusOf(status);
}

// How long a busy game admission is asked again: the baseline's poll interval. The key has no fallback here.
std::optional<std::chrono::milliseconds> AdmissionPatience(const YAML::Node& baseline) {
  // The key's text. A key that is not there is a node that throws when it is asked for its text, and has
  // none; neither has a list or a map.
  std::string text;
  try {
    text = baseline["workflow"]["poll_interval_ms"].Scalar();
  } catch (const YAML::Exception&) {
  }
  // Up to five digits; no digit at all is an interval of nothing, which is below the least.
  int64_t interval = 0;
  bool usable = text.size() <= 5;
  for (const char digit : text) {
    usable = usable && digit >= '0' && digit <= '9';
    interval = interval * 10 + (digit - '0');
  }
  if (!usable || interval < 1 || interval > 60000)
    return std::nullopt;
  return std::chrono::milliseconds(interval);
}

void Progress(const shifts::ScanProgress& progress) {
  shifts::ProgressLine line;
  line.stage = progress.stage;
  line.done = static_cast<uint64_t>(progress.done);
  line.total = static_cast<uint64_t>(progress.total);
  std::cout << shifts::FormatProgressLine(line) + "\n" << std::flush;
}

// The work files of a run in the work directory, by their names. A directory that cannot be listed may hold
// work this scan would neither go on with nor name: it is no empty directory.
absl::StatusOr<std::vector<fs::path>> WorkFilesOf(const fs::path& directory, const std::string& run_id) {
  DIR* listing = ::opendir(directory.c_str());
  if (listing == nullptr)
    return absl::InternalError(
        "the scan's work directory " + directory.string() + " cannot be read: " + std::strerror(errno));
  std::vector<fs::path> files;
  const std::string start = run_id + "-", end = kWorkSuffix;
  while (const dirent* entry = ::readdir(listing)) {
    const std::string name = entry->d_name;
    if (name.size() > start.size() + end.size() && name.rfind(start, 0) == 0 &&
        name.compare(name.size() - end.size(), end.size(), end) == 0)
      files.push_back(directory / name);
  }
  ::closedir(listing);
  return files;
}

// One scan of a run at a time works in a work directory: a second would write the same work file, and one
// started with --restart would take the first one's work away under it. The lock is a file beside the work,
// held for the command's life.
class RunLock {
 public:
  // Aborted where another scan of the run holds it.
  static absl::StatusOr<std::unique_ptr<RunLock>> Take(const fs::path& directory, const std::string& run_id) {
    const fs::path file = directory / (run_id + ".scanning");
    for (int attempt = 0; attempt < 16; ++attempt) {
      const int fd = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
      if (fd < 0)
        return absl::InternalError("the scan's lock " + file.string() + " cannot be made: " + std::strerror(errno));
      if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        const int error = errno;
        ::close(fd);
        if (error == EWOULDBLOCK)
          return shifts::Refused(
              shifts::Refusal::kScanAtWork,
              absl::AbortedError(
                  "another scan of this run is at work in " + directory.string() +
                  ": wait until it has ended, or stop it and scan again"));
        return absl::InternalError("the scan's lock " + file.string() + " cannot be taken: " + std::strerror(error));
      }
      // A scan that ended between the open and the lock took its file away: the lock has to be on the file
      // of this name.
      struct stat held {
      }, named{};
      if (::fstat(fd, &held) == 0 && ::stat(file.c_str(), &named) == 0 && held.st_ino == named.st_ino &&
          held.st_dev == named.st_dev)
        return std::unique_ptr<RunLock>(new RunLock(fd, file));
      ::close(fd);
    }
    return absl::AbortedError("the scan's lock " + file.string() + " keeps changing hands: scan again");
  }
  ~RunLock() {
    ::close(fd_);
  }
  // Takes the file away, with the lock still held: a scan that left no work leaves no lock either.
  void Remove() {
    ::unlink(file_.c_str());
  }

 private:
  RunLock(int fd, fs::path file) : fd_(fd), file_(std::move(file)) {}
  int fd_;
  fs::path file_;
};

// Removes a work file and the journal SQLite may have left beside it.
void RemoveWork(const fs::path& file) {
  std::error_code ignored;
  fs::remove(file, ignored);
  fs::remove(fs::path(file.string() + "-journal"), ignored);
}

// A file's size as a person reads it: megabytes, or kilobytes below one.
std::string Size(uint64_t bytes) {
  if (bytes < 1000000)
    return std::to_string((bytes + 999) / 1000) + " kB";
  return std::to_string((bytes + 500000) / 1000000) + " MB";
}

// A count with what is counted: "1 thread", "7 threads".
std::string Counted(int64_t count, const std::string& one) {
  return std::to_string(count) + " " + one + (count == 1 ? "" : "s");
}

// The work file of a scan: named for the run and for everything the scan is bound to, so that a scan under
// other conditions has another.
std::string WorkFileName(const shifts::EvidenceMeta& binding) {
  std::string bound;
  for (const auto& [key, value] : binding)
    bound += key + "=" + value + "\n";
  return binding.at(shifts::evidence_key::kRunId) + "-" + shifts::json::Sha256Hex(bound).substr(0, 16) + kWorkSuffix;
}

// Whether a scan under this binding was begun and its work is kept, in the directory a person names or in
// one of the places a scan looks at.
bool WorkWasBegun(const std::optional<std::string>& named, const std::string& work_file) {
  std::vector<fs::path> places = shifts::DefaultWorkCandidates();
  if (named)
    places = {fs::path(*named)};
  for (const fs::path& place : places) {
    struct stat status {};
    if (::stat((place / shifts::WorkDirectoryName() / work_file).c_str(), &status) == 0)
      return true;
  }
  return false;
}

// The most memory the process held, in megabytes of a million bytes, as a file's size is said: the kernel
// counts it in units of 1024 bytes.
double PeakResidentMegabytes() {
  struct rusage usage {};
  ::getrusage(RUSAGE_SELF, &usage);
  return static_cast<double>(usage.ru_maxrss) * 1024.0 / 1e6;
}

std::string OneDecimal(double value) {
  char text[32];
  std::snprintf(text, sizeof text, "%.1f", value);
  return text;
}
} // namespace

int Scan(const std::vector<std::string>& words) {
  const Arguments arguments(
      words,
      {"--run", "--database", "--archive", "--work-dir", "--game-start", "--game-id"},
      {"--pairing-asserted", "--allow-drawn-picture", "--restart", "--can-scan"});
  // Whether this build can scan at all, asked before anything is named: no game, no baseline, no model. Yes is
  // the command's result and ends it well; no is the refusal a scan of any archive would end with here.
  if (arguments.Flag("--can-scan")) {
    if (words.size() != 1)
      throw UsageError{"--can-scan asks whether this build can scan at all: it goes alone"};
    if (const absl::Status decodes = shifts::CheckScanDecoder(); !decodes.ok())
      return Fail(decodes);
    const absl::Status printed =
        PrintCommandResult("this build can scan: it decodes an archive's pictures on the CPU\n", "the answer");
    if (!printed.ok())
      Say(std::string(printed.message()));
    return printed.ok() ? kDone : ExitStatusOf(printed);
  }
  if (arguments.plain().size() != 1)
    throw UsageError{"scan takes a game directory"};
  shifts::GameScanRequest request;
  request.game = arguments.plain()[0];
  const fs::path normal = request.game.lexically_normal();
  request.game_id =
      arguments.Value("--game-id")
          .value_or((normal.filename().empty() ? normal.parent_path().filename() : normal.filename()).string());
  if (request.game_id.empty() || request.game_id == "." || request.game_id == "..")
    throw UsageError{"the game's id cannot be read from its directory: give --game-id"};
  if (const auto run = arguments.Value("--run")) {
    int64_t number = 0;
    bool whole = !run->empty() && run->size() <= 18;
    for (const char digit : *run) {
      whole = whole && digit >= '0' && digit <= '9';
      number = number * 10 + (digit - '0');
    }
    if (!whole)
      throw UsageError{"--run is the run's number, as its database and its archives carry it"};
    request.run = number;
  }
  if (const auto database = arguments.Value("--database"))
    request.database = *database;
  if (const auto archive = arguments.Value("--archive"))
    request.archive = *archive;
  if (request.database.has_value() != request.archive.has_value())
    throw UsageError{"--database FILE and --archive FILE name a pair: give both or neither"};
  if (request.run && request.database)
    throw UsageError{"--run names the game's run by its number; --database and --archive name its files"};
  request.pairing_asserted = arguments.Flag("--pairing-asserted");
  if (request.pairing_asserted && !request.database)
    throw UsageError{"--pairing-asserted goes with --database and --archive: it says the two are of one run"};
  if (const auto start = arguments.Value("--game-start")) {
    const int64_t time = shifts::ParseTime(*start).value_or(-1);
    if (time < 0 || time > shifts::kMaximumTimeMs)
      throw UsageError{"--game-start is the game time at which the run begins: [[H:]MM:]SS[.mmm]"};
    request.game_start_ns = time * 1'000'000;
  }
  const auto work_named = arguments.Value("--work-dir");
  // A directory a person names is looked at now and made use of later: the pass over the telemetry is long,
  // and a mistyped directory is not to be named only after it.
  if (work_named)
    if (const absl::Status there = shifts::CheckNamedWorkDirectory(*work_named); !there.ok())
      return Fail(there);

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
  const auto settings = shifts::ResolveScanSettings(baseline->values);
  if (!settings.ok())
    return of_baseline(std::string(settings.status().message()));
  const auto play = shifts::ResolvePlaySettings(baseline->values);
  if (!play.ok())
    return of_baseline(std::string(play.status().message()));
  const auto patience = AdmissionPatience(baseline->values);
  if (!patience)
    return of_baseline("workflow.poll_interval_ms must be a whole number of milliseconds from 1 to 60000");

  const auto sources = shifts::FindGameScanSources(request, *settings);
  if (!sources.ok())
    return Fail(sources.status());
  for (const std::string& note : sources->origin.notes)
    Say(note);

  // The archive: the first of the routes that a scan takes and that can be the run's.
  auto run = shifts::RunReader::Open(sources->database, "");
  if (!run.ok())
    return Fail(run.status());
  std::optional<shifts::ArchiveLooks> archive;
  shifts::ScanSources scanned;
  absl::Status refused;
  for (const auto& candidate : sources->archives) {
    auto looks = shifts::LookAtArchive(candidate.path, *settings);
    absl::Status status = looks.status();
    if (status.ok())
      status = shifts::CheckPair((*run)->header(), *looks);
    if (!status.ok()) {
      // The first refusal is the command's answer where no archive is taken.
      if (refused.ok())
        refused = shifts::Reworded(status, candidate.path.filename().string() + ": " + std::string(status.message()));
      Say(candidate.path.filename().string() + " is not scanned: " + std::string(status.message()));
      continue;
    }
    archive = std::move(*looks);
    scanned.archive = candidate.path;
    scanned.archive_route = candidate.route;
    scanned.pairing = candidate.pairing;
    break;
  }
  if (!archive) {
    // Each archive's refusal is said above; the word is the first one's, as the status is.
    SayRefusal(refused);
    return ExitStatusOf(refused) == kDone ? kRefused : ExitStatusOf(refused);
  }
  // A list of this run states the game's id as the run recorded it and the two files' names, and a list's
  // texts keep a list's rules. A run whose list could not be written is refused here, before a model is
  // fetched and a picture read, and not after the scan and the solve.
  if (const absl::Status named = shifts::CheckEvidenceNames(
          {{shifts::evidence_key::kGameId, (*run)->header().game_id},
           {shifts::evidence_key::kDatabaseName, sources->database.filename().string()},
           {shifts::evidence_key::kArchiveName, scanned.archive.filename().string()}});
      !named.ok())
    return Fail(named);
  scanned.game_id = request.game_id;
  scanned.database = sources->database;
  scanned.origin = sources->origin;
  scanned.allow_drawn_picture = arguments.Flag("--allow-drawn-picture");

  // Whether this build decodes the archive at all is known before the long pass over the telemetry.
  const shifts::PictureSourceFactory pictures = shifts::ArchivePictures(scanned.archive, archive->index);
  {
    const auto probe = pictures();
    if (!probe.ok())
      return Fail(probe.status());
  }
  const bool managed = [] {
    const char* value = std::getenv("HSTREAM_JOB_MANAGED_RUNTIME");
    return value != nullptr && std::string(value) == "1";
  }();
  const shifts::ScanThreads threads =
      shifts::SplitScanThreads(*settings, static_cast<int>(shifts::AllowedCpus().size()), managed);
  // The first scan of a home fetches the reader's model: a line a second says how far that is, and none is
  // said where the model is there.
  shifts::StageTeller fetch("model", [](const std::string& line) { std::cout << line + "\n" << std::flush; });
  auto opened = shifts::OpenNumberReader(
      {threads.reader, settings->batch},
      StopRequested,
      shifts::ReleasedReaderModel(),
      [&fetch](const shifts::ReaderModelFetch& fetched) {
        fetch.Told(fetched.received, fetched.total, fetched.complete);
      });
  if (!opened.ok()) {
    if (absl::IsCancelled(opened.status()))
      return Fail(opened.status());
    Say("the number reader's model could not be had: " + std::string(opened.status().message()));
    SayRefusal(opened.status());
    return kMissing;
  }
  // What the scan is bound to is known before the pass over the telemetry, and with it what the run's launch
  // rules out: a run that is refused for its launch is refused here, whatever the command was asked.
  const fs::path evidence_file = shifts::ShiftDirectory(request.game) / sources->evidence_name;
  const auto bound = shifts::ScanBinding(scanned, (*run)->header(), *archive, *settings, *play, opened->model.sha256);
  if (!bound.ok())
    return Fail(bound.status());
  // The same of everything the scan is bound to, the cameras' chapters of the run's launch among it.
  if (const absl::Status named = shifts::CheckEvidenceNames(*bound); !named.ok())
    return Fail(named);
  // A game that holds this scan's evidence already has nothing to scan: the same run, archive, reader and
  // settings give the same file. A scan of the same that was begun since, with --restart, goes on all the
  // same: its work is kept to be gone on with.
  if (!arguments.Flag("--restart")) {
    const auto held = shifts::ReadEvidenceMeta(evidence_file);
    bool current = held.ok();
    if (held.ok()) {
      for (const auto& [key, value] : *bound) {
        const auto found = held->find(key);
        current = current && found != held->end() && found->second == value;
      }
    }
    if (current && !WorkWasBegun(work_named, WorkFileName(*bound))) {
      std::cout << evidence_file.string() +
              " is the evidence of this run, archive, reader and settings already: nothing was scanned. --restart "
              "scans the run anew\n"
                << std::flush;
      return kDone;
    }
  }
  // Said once the command knows that it goes on to the telemetry: a game that holds this scan's evidence and
  // a launch that rules the scan out have been answered.
  Say("scanning " + scanned.archive.filename().string() + " (" + scanned.archive_route + ", paired by " +
      scanned.pairing + ") with " + scanned.database.filename().string() + ": " +
      Counted(static_cast<int64_t>(archive->frames.size()), "key picture") + ", " + Counted(threads.reader, "thread") +
      " reading and " + std::to_string(threads.decoders) + " decoding");

  const auto planning = std::chrono::steady_clock::now();
  const auto plan =
      shifts::PlanScan(scanned, **run, *archive, *settings, *play, opened->model.sha256, Progress, StopRequested);
  if (!plan.ok())
    return Fail(plan.status());
  const double planned_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - planning).count();
  run->reset(); // the database is read
  for (const std::string& warning : plan->warnings)
    Say("warning: " + warning);

  // The work file: on a local disk that stays, named for the run and for what the scan is bound to.
  shifts::WorkDirectoryRequest where;
  if (work_named)
    where.named = fs::path(*work_named);
  where.candidates = shifts::DefaultWorkCandidates();
  where.needed_bytes = plan->estimated_bytes;
  const auto work_directory = shifts::ChooseWorkDirectory(where);
  if (!work_directory.ok())
    return Fail(work_directory.status());
  for (const std::string& warning : work_directory->warnings)
    Say("warning: " + warning);
  const std::string run_id = plan->binding.at(shifts::evidence_key::kRunId);
  const fs::path work_file = work_directory->directory / WorkFileName(plan->binding);
  const auto lock = RunLock::Take(work_directory->directory, run_id);
  if (!lock.ok())
    return Fail(lock.status());
  const auto begun_before = WorkFilesOf(work_directory->directory, run_id);
  if (!begun_before.ok())
    return Fail(begun_before.status());
  for (const fs::path& other : *begun_before) {
    if (arguments.Flag("--restart")) {
      RemoveWork(other);
      continue;
    }
    if (other == work_file)
      continue;
    // A scan of this run that was begun under other conditions: say which, and leave it to the person.
    const auto begun = shifts::EvidenceWriter::Open(other, plan->binding);
    return Fail(shifts::Refused(
        shifts::Refusal::kScanWorkDiffers,
        absl::FailedPreconditionError(
            "a scan of this run was begun under other conditions and its work is kept in " + other.string() + ": " +
            std::string(begun.ok() ? "it differs" : begun.status().message()) +
            ". --restart drops that work and scans the run anew")));
  }
  auto writer = shifts::EvidenceWriter::Open(work_file, plan->binding);
  if (!writer.ok())
    return Fail(
        shifts::Refused(shifts::Refusal::kScanWorkDiffers, writer.status()),
        "--restart drops this work and scans the run anew");
  const std::string kept = "the work is kept in " + work_file.string() + ": scan again to go on";
  if ((*writer)->instants() > 0 && !(*writer)->complete())
    Say("going on after instant " + std::to_string((*writer)->instants()) + " of " +
        std::to_string(plan->instants.size()));

  const auto began = std::chrono::steady_clock::now();
  shifts::ScanCounts counts;
  if (!(*writer)->complete()) {
    const absl::Status scan =
        shifts::RunScan(*plan, threads, *opened->reader, pictures, **writer, Progress, StopRequested, &counts);
    if (!scan.ok())
      return Fail(scan, kept);
    if (const absl::Status complete = (*writer)->Complete(); !complete.ok())
      return Fail(complete, kept);
  }
  writer->reset();
  const auto scanned_at = std::chrono::steady_clock::now();
  const double seconds = std::chrono::duration<double>(scanned_at - began).count();

  // The owner check, the lock, the copy into the game.
  shifts::Waiting waiting;
  waiting.wait = !NoWait();
  waiting.cancelled = StopRequested;
  waiting.told = [] { Say("waiting for another shift command that changes this game"); };
  const absl::Status published =
      shifts::PublishGameEvidence(request.game, work_file, sources->evidence_name, *patience, waiting);
  // Two failures come after the evidence has its name: the sync of its directory, which makes the name last
  // through a power cut, and the refresh of the game's inventory. The evidence is then published and is said
  // to be, the work is kept beside it so that a scan again can publish it once more, and the command fails.
  const bool in_the_game = shifts::GameEvidenceIsPublished(published);
  if (in_the_game) {
    Say(std::string(published.message()) + " (the scan's work is kept too, in " + work_file.string() +
        ": scan again to publish it once more)");
  } else if (!published.ok()) {
    return Fail(
        published, "the scan is complete and its work is kept in " + work_file.string() + ": scan again to publish it");
  } else {
    RemoveWork(work_file);
    (*lock)->Remove();
  }
  const double published_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - scanned_at).count();

  struct stat status {};
  const uint64_t bytes = ::stat(evidence_file.c_str(), &status) == 0 ? static_cast<uint64_t>(status.st_size) : 0;
  std::string said = "scanned " + std::to_string(plan->instants.size()) + " instants and " +
      std::to_string(plan->looks.size()) + " looks, of which the gate kept " + std::to_string(plan->looks_read) + ": " +
      evidence_file.string() + " (" + Size(bytes) + ")\n";
  if (counts.instants > 0)
    said += "this run of the command added " + std::to_string(counts.instants) + " instants in " + OneDecimal(seconds) +
        " s: " + std::to_string(counts.pictures) + " pictures decoded (" + OneDecimal(counts.decode_seconds) +
        " s of the decoding threads), " + std::to_string(counts.bands) + " bands read (" +
        OneDecimal(counts.read_seconds) + " s), " + std::to_string(counts.flagged) +
        " reads marked as lying where the run drew, " + std::to_string(counts.not_finite) +
        " answers that were no numbers\n";
  said += "the telemetry took " + OneDecimal(planned_seconds) + " s, the scan " + OneDecimal(seconds) +
      " s, publishing " + OneDecimal(published_seconds) + " s; peak memory " + OneDecimal(PeakResidentMegabytes()) +
      " MB\n";
  // The numbers that were read most: what a roster is typed from.
  const auto evidence = shifts::ReadEvidence(evidence_file);
  if (evidence.ok()) {
    const auto numbers = shifts::NumbersRead(*evidence, settings->summary_confidence);
    if (numbers.empty()) {
      said +=
          "no number was read with a confidence of " + shifts::NumberText(settings->summary_confidence) + " or more\n";
    } else {
      said += shifts::NumbersSummary(numbers, kSummaryNumbers) + "\n";
    }
  } else {
    Say("the evidence is published, but could not be read back for the summary: " +
        std::string(evidence.status().message()));
  }
  std::cout << said << std::flush;
  return in_the_game ? kFailed : kDone;
}
} // namespace hm::shifts_tool
