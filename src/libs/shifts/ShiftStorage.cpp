#include "hstream/src/libs/shifts/ShiftStorage.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <exception>
#include <set>
#include <thread>

#include "absl/strings/cord.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/RewrittenTime.h"
#include "hstream/src/libs/recording/Database.h"
#include "hstream/src/libs/recording/PublishedArchives.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"
#include "hstream/src/libs/shifts/ShiftTime.h"
#include "yaml-cpp/yaml.h"

namespace hm::shifts {
namespace {
namespace fs = std::filesystem;

constexpr char kShifts[] = "shifts";
constexpr char kLock[] = ".lock";
constexpr char kWork[] = "work";
constexpr char kImported[] = "imported-";
constexpr char kTelemetry[] = "_telemetry";
// A receipt is a few kilobytes; a run's archived configuration is read up to the size its other reader takes.
constexpr size_t kMaximumReceiptBytes = size_t{4} << 20;
constexpr auto kLockPoll = std::chrono::milliseconds(50);
constexpr auto kAdmissionPoll = std::chrono::milliseconds(20);
// What marks the answer of a save whose document has its name: see SavedUnflushed.
constexpr char kSavedUnflushed[] = "hstream-shifts/saved-unflushed";

absl::Status Failure(const std::string& what) {
  return absl::UnknownError(what + ": " + std::strerror(errno));
}

// The answer of a save whose document has its name: see SavedUnflushed.
absl::Status Unflushed(const std::string& said) {
  absl::Status status = absl::UnknownError(said);
  status.SetPayload(kSavedUnflushed, absl::Cord("1"));
  return status;
}

struct Closing {
  int fd;
  ~Closing() {
    if (fd >= 0)
      ::close(fd);
  }
};

bool Digit(char character) {
  return character >= '0' && character <= '9';
}
bool InLabel(char character) {
  return Digit(character) || (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
      character == '_';
}

// What a run's names have after `_telemetry`, and a detection's list after `shifts`: `[--LABEL][-N]`.
struct Suffix {
  std::string label;
  bool numbered = false;
  int64_t run = 0;
};
std::optional<Suffix> ParseSuffix(std::string_view text) {
  Suffix suffix;
  if (text.substr(0, 2) == "--") {
    size_t length = 2;
    while (length < text.size() && InLabel(text[length]))
      ++length;
    if (length == 2)
      return std::nullopt;
    suffix.label = std::string(text.substr(2, length - 2));
    text.remove_prefix(length);
  }
  if (text.empty())
    return suffix;
  if (text[0] != '-' || text.size() == 1)
    return std::nullopt;
  for (const char digit : text.substr(1)) {
    if (!Digit(digit) || suffix.run > (INT64_MAX - (digit - '0')) / 10)
      return std::nullopt;
    suffix.run = suffix.run * 10 + (digit - '0');
  }
  suffix.numbered = true;
  return suffix;
}

bool EndsWith(std::string_view text, std::string_view end) {
  return text.size() >= end.size() && text.substr(text.size() - end.size()) == end;
}
} // namespace

// The lists of a game, by name.
std::vector<ListName> Lists(const fs::path& game) {
  std::vector<ListName> lists;
  const fs::path directory = ShiftDirectory(game);
  DIR* listing = ::opendir(directory.c_str());
  if (!listing)
    return lists;
  while (const dirent* entry = ::readdir(listing)) {
    const std::string_view file = entry->d_name;
    if (!EndsWith(file, ".json"))
      continue;
    auto list = ParseListName(file.substr(0, file.size() - 5));
    struct stat status {};
    if (list && ::lstat((directory / entry->d_name).c_str(), &status) == 0 && S_ISREG(status.st_mode))
      lists.push_back(std::move(*list));
  }
  ::closedir(listing);
  std::sort(
      lists.begin(), lists.end(), [](const ListName& left, const ListName& right) { return left.name < right.name; });
  return lists;
}

namespace {
std::string Named(const std::vector<ListName>& lists) {
  std::string names;
  for (const ListName& list : lists)
    names += (names.empty() ? "" : ", ") + list.name;
  return names;
}

// A member of a YAML document by its path, without adding what is not there.
YAML::Node At(const YAML::Node& node, std::initializer_list<const char*> path) {
  YAML::Node value = node;
  for (const char* name : path) {
    if (!value.IsMap())
      return YAML::Node(YAML::NodeType::Undefined);
    const YAML::Node child = static_cast<const YAML::Node&>(value)[name];
    if (!child.IsDefined())
      return YAML::Node(YAML::NodeType::Undefined);
    value.reset(child);
  }
  return value;
}

// A whole number written in decimal digits and nothing else.
std::optional<int64_t> WholeOf(const YAML::Node& node) {
  if (!node.IsScalar() || node.Scalar().empty())
    return std::nullopt;
  int64_t number = 0;
  for (const char digit : node.Scalar()) {
    if (!Digit(digit) || number > (INT64_MAX - (digit - '0')) / 10)
      return std::nullopt;
    number = number * 10 + (digit - '0');
  }
  return number;
}

// A saved time as a time: as it was written, or as a YAML 1.1 writer left it, a number of seconds.
std::optional<int64_t> SavedTime(const std::string& text) {
  if (const auto spelling = hm::RewrittenTimeSpelling(text))
    return ParseTime(*spelling);
  return ParseTime(text);
}

std::string Milliseconds(int64_t ns) {
  return FormatTime(ns / 1'000'000);
}

// A start is a game time: what a source states past a day of it is no start, and is never multiplied.
constexpr int64_t kDayNs = kMaximumTimeMs * 1'000'000;
constexpr char kPastADay[] = " past a day of game time: it is not used";

// The start that completed receipts of managed runs state for the run that published a file of this name.
// Destinations in a receipt are absolute paths and the game may have moved since: the file's name is what is
// matched.
std::optional<int64_t> ReceiptStartMs(
    const fs::path& game,
    const std::string& file_name,
    std::vector<std::string>* notes) {
  const fs::path state = game_storage::StateDirectory(game);
  std::vector<std::string> receipts;
  if (DIR* listing = ::opendir(state.c_str())) {
    while (const dirent* entry = ::readdir(listing)) {
      const std::string_view name = entry->d_name;
      if (name.substr(0, 12) == "hstream-job-" && EndsWith(name, ".yaml"))
        receipts.emplace_back(name);
    }
    ::closedir(listing);
  }
  std::sort(receipts.begin(), receipts.end());
  std::set<int64_t> starts;
  for (const std::string& receipt : receipts) {
    const auto text = json::ReadFile(state / receipt, kMaximumReceiptBytes, "a receipt");
    if (!text.ok())
      continue;
    try {
      const YAML::Node run = YAML::Load(*text);
      const YAML::Node completed = At(run, {"state"});
      const YAML::Node artifacts = At(run, {"artifacts"});
      if (!completed.IsScalar() || completed.Scalar() != "complete" || !artifacts.IsSequence())
        continue;
      bool names = false;
      for (const YAML::Node& artifact : artifacts) {
        const YAML::Node destination = At(artifact, {"destination"});
        names = names || (destination.IsScalar() && fs::path(destination.Scalar()).filename() == file_name);
      }
      const auto start = WholeOf(At(run, {"start_time_ms"}));
      if (names && start && *start <= kMaximumTimeMs)
        starts.insert(*start);
      else if (names && start)
        notes->push_back("a completed receipt names " + file_name + " with a start" + kPastADay);
    } catch (const YAML::Exception&) {
      // A receipt that cannot be read says nothing.
    }
  }
  if (starts.size() > 1)
    notes->push_back(
        "completed receipts name " + file_name + " with " + std::to_string(starts.size()) +
        " different starts: none of them is used");
  return starts.size() == 1 ? std::optional<int64_t>(*starts.begin()) : std::nullopt;
}

// What a run's database says of the run and of its start.
struct Recorded {
  std::string run_id;
  int64_t sample_count = 0;
  std::optional<int64_t> ns;
  std::string source;
};

// The origin the archived configuration of a run states: its first sample's own time, the start that was
// asked for, or the older desktop's launch argument.
void ReadLaunch(const YAML::Node& archive, Recorded* recorded, std::vector<std::string>* notes) {
  for (const char* member : {"first-sample-time-ns", "start-time-ns"}) {
    const YAML::Node time = At(archive, {"launch", member});
    if (!time.IsDefined())
      continue;
    if (const auto ns = WholeOf(time); ns && *ns <= kDayNs) {
      recorded->ns = *ns;
      recorded->source = std::string("launch.") + member;
      return;
    }
    notes->push_back(
        std::string("the run's launch.") + member +
        " is no whole number of nanoseconds within a day of game time and is not used");
  }
  // The argument is matched by its name: the same list holds another option with the same time as its value.
  const YAML::Node arguments = At(archive, {"game-at-launch", "hstream_ui", "job", "arguments"});
  const YAML::Node saved = At(archive, {"game-at-launch", "hstream_ui", "playback_start_time"});
  std::vector<std::string> starts;
  if (arguments.IsSequence())
    for (const YAML::Node& argument : arguments)
      if (argument.IsScalar() && argument.Scalar().rfind("--start-time=", 0) == 0)
        starts.push_back(argument.Scalar().substr(13));
  if (starts.empty())
    return;
  // The two as times, in milliseconds; what is no time is below zero and equals nothing.
  const int64_t asked = starts.size() == 1 ? ParseTime(starts[0]).value_or(-1) : -1;
  const int64_t kept = saved.IsScalar() ? SavedTime(saved.Scalar()).value_or(-1) : -1;
  if (asked >= 0 && asked == kept && asked <= kMaximumTimeMs) {
    recorded->ns = asked * 1'000'000;
    recorded->source = "launch-arguments";
    return;
  }
  notes->push_back(
      asked >= 0 && asked == kept
          ? std::string("the run's launch has a --start-time argument") + kPastADay
          : "the run's launch has a --start-time argument that is not the playback start saved with it: it is not "
            "used");
}

absl::StatusOr<Recorded> ReadRun(const RunOriginRequest& request, std::vector<std::string>* notes) {
  const std::string name = request.database.string();
  Recorded recorded;
  try {
    recording::Database database(name);
    database.Validate();
    {
      recording::Statement runs(
          database.get(),
          request.run_id.empty()
              ? "SELECT run_id,sample_count FROM runs WHERE completed=1 AND game_id=? ORDER BY run_id"
              : "SELECT run_id,sample_count FROM runs WHERE completed=1 AND run_id=?");
      runs.Bind(1, request.run_id.empty() ? request.game_id : request.run_id);
      if (!runs.Next())
        return absl::NotFoundError(
            name + " holds no completed run " +
            (request.run_id.empty() ? "of the game " + request.game_id : request.run_id));
      recorded.run_id = runs.Text(0);
      recorded.sample_count = runs.Int(1);
      if (runs.Next())
        return absl::FailedPreconditionError(
            name + " holds more than one completed run of the game " + request.game_id + ": name the run");
    }
    recording::Statement configuration(
        database.get(),
        "SELECT artifact_contents FROM config_events WHERE run_id=? AND kind='run-configuration' AND "
        "length(artifact_contents)<=16777216 ORDER BY event_id");
    configuration.Bind(1, recorded.run_id);
    if (!configuration.Next())
      return recorded;
    const std::string text = configuration.Text(0);
    if (configuration.Next()) {
      notes->push_back("the run archived more than one launch configuration: none of them is used");
      return recorded;
    }
    try {
      ReadLaunch(YAML::Load(text), &recorded, notes);
    } catch (const YAML::Exception&) {
      notes->push_back("the run's archived launch configuration cannot be read and is not used");
    }
    return recorded;
  } catch (const std::exception& error) {
    return absl::DataLossError(name + " cannot be read as a telemetry database: " + error.what());
  }
}

// A person's word beside what is recorded: the same to the millisecond, or a refusal with both.
absl::Status Agrees(const std::string& what, int64_t person_ms, const Origin& recorded) {
  if (person_ms == recorded.ns / 1'000'000)
    return absl::OkStatus();
  return absl::InvalidArgumentError(
      "the start given for " + what + ", " + FormatTime(person_ms) + ", is not its recorded start, " +
      Milliseconds(recorded.ns) + " (" + recorded.source + ")");
}

// Removes what a directory holds, directories and what they hold included, `depth` directories deep: an
// export stages its files in a directory of its own. A directory that lies deeper stays, with those above it.
void Empty(int directory, int depth) {
  DIR* listing = ::fdopendir(::dup(directory));
  if (!listing)
    return;
  std::vector<std::string> left;
  while (const dirent* entry = ::readdir(listing))
    if (std::strcmp(entry->d_name, ".") != 0 && std::strcmp(entry->d_name, "..") != 0)
      left.emplace_back(entry->d_name);
  ::closedir(listing);
  for (const std::string& name : left) {
    if (::unlinkat(directory, name.c_str(), 0) == 0 || (errno != EISDIR && errno != EPERM) || depth <= 0)
      continue;
    const int inner = ::openat(directory, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (inner >= 0) {
      Empty(inner, depth - 1);
      ::close(inner);
    }
    ::unlinkat(directory, name.c_str(), AT_REMOVEDIR);
  }
}

std::string Utc(int64_t unix_ms) {
  const std::time_t seconds = static_cast<std::time_t>(unix_ms / 1000);
  struct tm parts {};
  char text[32] = "";
  if (::gmtime_r(&seconds, &parts))
    std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &parts);
  return text;
}
} // namespace

std::filesystem::path ShiftDirectory(const std::filesystem::path& game) {
  return game_storage::StateDirectory(game) / kShifts;
}

std::optional<ListName> ParseListName(std::string_view name) {
  const std::string_view imported = kImported, detected = kShifts;
  ListName list;
  list.name = std::string(name);
  if (name.substr(0, imported.size()) == imported) {
    list.imported = true;
    return IsImportName(name.substr(imported.size())) ? std::optional<ListName>(list) : std::nullopt;
  }
  if (name.substr(0, detected.size()) != detected)
    return std::nullopt;
  const auto suffix = ParseSuffix(name.substr(detected.size()));
  if (!suffix)
    return std::nullopt;
  list.label = suffix->label;
  list.run = suffix->run;
  return list;
}

std::optional<ListName> ListNameForDatabase(const std::string& database_file_name) {
  std::string_view name = database_file_name;
  bool is_database = false;
  for (const std::string_view extension : {".db", ".sqlite", ".sqlite3"})
    if (!is_database && EndsWith(name, extension)) {
      name.remove_suffix(extension.size());
      is_database = true;
    }
  if (!is_database)
    return std::nullopt;
  // The last `_telemetry` that the rest of the name fits, as the discovery of recordings reads a name: a game
  // id can hold the word itself.
  const std::string_view word = kTelemetry;
  for (size_t at = name.rfind(word); at != std::string_view::npos;
       at = at == 0 ? std::string_view::npos : name.rfind(word, at - 1)) {
    const std::string_view stem = name.substr(0, at), rest = name.substr(at + word.size());
    const auto suffix = ParseSuffix(rest);
    // A database of the two older stems may have no number; any other has one.
    if (!suffix || stem.empty() || (!suffix->numbered && stem != "hstream" && stem != "hm"))
      continue;
    ListName list;
    list.name = std::string(kShifts) + std::string(rest);
    list.label = suffix->label;
    list.run = suffix->run;
    return list;
  }
  return std::nullopt;
}

bool IsImportName(std::string_view name) {
  if (name.empty() || name.size() > 32 || name[0] == '_' || name[0] == '-')
    return false;
  for (const char character : name)
    if (!Digit(character) && !(character >= 'a' && character <= 'z') && character != '_' && character != '-')
      return false;
  return true;
}

std::optional<ImportNameConflict> FindImportNameConflict(std::string_view name) {
  // The inventory lists paths from the game's directory on: `_hockeymon/shifts/imported-NAME.json`.
  const fs::path game;
  const std::string directory = game_storage::InventoryRole(ShiftDirectory(game));
  const auto role = [&](std::string_view part) {
    return game_storage::InventoryRole(ListPath(game, ImportedListName(std::string(part))));
  };
  ImportNameConflict conflict;
  conflict.role = role(name);
  if (conflict.role == directory)
    return std::nullopt;
  // The whole name is the last part asked, so a part is always found.
  for (size_t length = 1; length <= name.size() && conflict.word.empty(); ++length)
    for (size_t at = 0; at + length <= name.size() && conflict.word.empty(); ++at)
      if (role(name.substr(at, length)) == conflict.role)
        conflict.word = std::string(name.substr(at, length));
  return conflict;
}

std::string ImportedListName(const std::string& import_name) {
  return kImported + import_name;
}

std::filesystem::path ListPath(const std::filesystem::path& game, const std::string& list_name) {
  return ShiftDirectory(game) / (list_name + ".json");
}

absl::StatusOr<ListName> ChooseAmong(
    const std::vector<ListName>& lists,
    const std::string& named,
    const std::optional<int64_t>& run) {
  if (!named.empty()) {
    const auto wanted = ParseListName(named);
    if (!wanted)
      return absl::InvalidArgumentError(
          "a list is named imported-NAME, or shifts with its run's label and number, such as shifts-3; what was "
          "given is neither");
    for (const ListName& list : lists)
      if (list.name == wanted->name)
        return list;
    return absl::NotFoundError("the game has no list " + wanted->name);
  }
  std::vector<ListName> detected, imported;
  for (const ListName& list : lists)
    (list.imported ? imported : detected).push_back(list);
  if (run) {
    std::vector<ListName> of_run;
    for (const ListName& list : detected)
      if (list.run == *run)
        of_run.push_back(list);
    if (of_run.empty())
      return absl::NotFoundError("the game has no list of run " + std::to_string(*run));
    if (of_run.size() > 1)
      return absl::InvalidArgumentError(
          "the game has more than one list of run " + std::to_string(*run) + ": name one of " + Named(of_run));
    return of_run[0];
  }
  if (!detected.empty()) {
    // The detection of the highest number, whether or not its database is still there.
    int64_t highest = 0;
    for (const ListName& list : detected)
      highest = std::max(highest, list.run);
    std::vector<ListName> newest;
    for (const ListName& list : detected)
      if (list.run == highest)
        newest.push_back(list);
    if (newest.size() > 1)
      return absl::InvalidArgumentError(
          "the game has more than one list of its highest run, " + std::to_string(highest) + ": name one of " +
          Named(newest));
    return newest[0];
  }
  if (imported.empty())
    return absl::NotFoundError("the game has no shift list");
  if (imported.size() > 1)
    return absl::InvalidArgumentError(
        "the game has " + std::to_string(imported.size()) + " imported lists and no detected one: name one of " +
        Named(imported));
  return imported[0];
}

absl::StatusOr<ListName> ChooseList(
    const std::filesystem::path& game,
    const std::string& named,
    const std::optional<int64_t>& run) {
  return ChooseAmong(Lists(game), named, run);
}

absl::StatusOr<std::unique_ptr<ShiftLock>> ShiftLock::Take(const std::filesystem::path& game, const Waiting& waiting) {
  if (const absl::Status state = game_storage::EnsureStateDirectory(game); !state.ok())
    return state;
  const std::string place = ShiftDirectory(game).string();
  const Closing state{
      ::open(game_storage::StateDirectory(game).c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
  if (state.fd < 0)
    return Failure("cannot open the private state of " + game.string());
  if (::mkdirat(state.fd, kShifts, 0700) != 0 && errno != EEXIST)
    return Failure("cannot make " + place);
  // Opened without following a link: the directory has to be the game's own.
  const int directory = ::openat(state.fd, kShifts, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (directory < 0)
    return absl::FailedPreconditionError(place + " is not a directory of the game: " + std::strerror(errno));
  // Opened for writing: over NFS an exclusive lock needs a descriptor that is.
  const int lock = ::openat(directory, kLock, O_RDWR | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
  struct stat status {};
  if (lock < 0 || ::fstat(lock, &status) != 0 || !S_ISREG(status.st_mode)) {
    const absl::Status failure = absl::FailedPreconditionError("cannot open the shift lock " + place + "/" + kLock);
    if (lock >= 0)
      ::close(lock);
    ::close(directory);
    return failure;
  }
  std::unique_ptr<ShiftLock> held(new ShiftLock(directory, lock, place));
  auto told = std::chrono::steady_clock::now();
  while (::flock(lock, LOCK_EX | LOCK_NB) != 0) {
    if (errno == EINTR)
      continue;
    if (errno != EWOULDBLOCK)
      return Failure("cannot take the shift lock " + place + "/" + kLock);
    if (!waiting.wait)
      return Refused(
          Refusal::kLockHeld,
          absl::AbortedError("another shift command holds this game's shift lock, " + place + "/" + kLock));
    if (waiting.cancelled && waiting.cancelled())
      return absl::CancelledError("stopped while waiting for the shift lock");
    const auto now = std::chrono::steady_clock::now();
    if (waiting.told && now - told >= std::chrono::seconds(1)) {
      told = now;
      waiting.told();
    }
    std::this_thread::sleep_for(kLockPoll);
  }
  return held;
}

ShiftLock::~ShiftLock() {
  ::close(lock_);
  ::close(directory_);
}

absl::StatusOr<int> ShiftLock::OpenWork() {
  if (::mkdirat(directory_, kWork, 0700) != 0 && errno != EEXIST)
    return Failure("cannot make " + place_ + "/" + kWork);
  const int work = ::openat(directory_, kWork, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (work < 0)
    return absl::FailedPreconditionError(
        place_ + "/" + kWork + " is not a directory of the game: " + std::strerror(errno));
  // What stands here was written under this lock by a process that died before it gave it its name: files,
  // and an export's directory with its files.
  Empty(work, 1);
  return work;
}

absl::Status ShiftLock::Save(const std::string& file_name, std::string_view bytes) {
  if (file_name.empty() || file_name.find('/') != std::string::npos || file_name[0] == '.' || file_name == kWork)
    return absl::InvalidArgumentError("a shift document has a plain file name");
  const auto opened = OpenWork();
  if (!opened.ok())
    return opened.status();
  const Closing work{*opened};
  const std::string temporary = file_name + ".tmp";
  const std::string written = place_ + "/" + kWork + "/" + temporary;
  const int fd = ::openat(work.fd, temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (fd < 0)
    return Failure("cannot create " + written);
  absl::Status status;
  for (size_t at = 0; at < bytes.size() && status.ok();) {
    const ssize_t count = ::write(fd, bytes.data() + at, bytes.size() - at);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      status = Failure("cannot write " + written);
    else
      at += static_cast<size_t>(count);
  }
  if (status.ok() && ::fsync(fd) != 0)
    status = Failure("cannot synchronize " + written);
  if (::close(fd) != 0 && status.ok())
    status = Failure("cannot close " + written);
  if (status.ok() && ::renameat(work.fd, temporary.c_str(), directory_, file_name.c_str()) != 0)
    status = Failure("cannot put " + place_ + "/" + file_name + " into place");
  if (!status.ok()) {
    ::unlinkat(work.fd, temporary.c_str(), 0);
    return status;
  }
  if (::fsync(directory_) != 0) {
    // The document has its name and every byte of it was synchronized before that: it is not this save's to
    // take back. The flush of the directory is what makes the name itself last through a power cut.
    const std::string why = std::strerror(errno);
    return Unflushed(
        place_ + "/" + file_name +
        " holds the whole document and has its name, but a step after that failed: cannot synchronize " + place_ +
        ": " + why + ". The file is left as it is");
  }
  return absl::OkStatus();
}

bool SavedUnflushed(const absl::Status& status) {
  return status.GetPayload(kSavedUnflushed).has_value();
}

std::filesystem::path CorrectionsPath(const std::filesystem::path& game) {
  return ShiftDirectory(game) / kCorrectionsFileName;
}

absl::Status SaveCorrections(
    ShiftLock* lock,
    const std::filesystem::path& game,
    const LoadedCorrections& loaded,
    const json::Node& edited) {
  // What the file holds now. The lock is held, so nobody writes it between this look and the save.
  std::optional<std::string> now;
  auto bytes = json::ReadFile(CorrectionsPath(game), kMaximumCorrectionsBytes, "a game's corrections");
  if (bytes.ok())
    now = std::move(*bytes);
  else if (!absl::IsNotFound(bytes.status()))
    return bytes.status();
  if (const absl::Status unchanged = CheckNoCompetingSave(loaded, now); !unchanged.ok())
    return unchanged;
  const auto text = PrintCorrectionsForSave(loaded, edited);
  if (!text.ok())
    return text.status();
  return lock->Save(kCorrectionsFileName, *text);
}

std::filesystem::path RosterPath(const std::filesystem::path& game) {
  return ShiftDirectory(game) / kRosterFileName;
}

absl::Status SaveRoster(
    ShiftLock* lock,
    const std::filesystem::path& game,
    const LoadedRoster& loaded,
    const json::Node& edited) {
  // What the file holds now. The lock is held, so nobody writes it between this look and the save.
  std::optional<std::string> now;
  auto bytes = json::ReadFile(RosterPath(game), kMaximumRosterBytes, "a game's roster");
  if (bytes.ok())
    now = std::move(*bytes);
  else if (!absl::IsNotFound(bytes.status()))
    return bytes.status();
  if (const absl::Status unchanged = CheckNoCompetingRosterSave(loaded, now); !unchanged.ok())
    return unchanged;
  const auto text = PrintRosterForSave(loaded, edited);
  if (!text.ok())
    return text.status();
  return lock->Save(kRosterFileName, *text);
}

absl::Status CheckGameIsFree(
    const std::filesystem::path& game,
    std::chrono::milliseconds patience,
    const std::function<bool()>& cancelled) {
  const auto deadline = std::chrono::steady_clock::now() + patience;
  while (true) {
    const auto owner = game_operation::Inspect(game);
    if (owner.ok()) {
      if (!owner->has_value())
        return absl::OkStatus();
      const game_operation::Owner& record = **owner;
      // An owner's record outlives a run that died, on purpose: only the desktop's review releases it.
      return Refused(
          Refusal::kGameOwned,
          absl::AbortedError(
              "an operation owns this game: " + record.kind + " " + record.id + " on " + record.host + ", process " +
              std::to_string(record.process_id) + ", since " + Utc(record.started_unix_ms) +
              ". Try again when it has ended; if it has died, the desktop's Review ownership releases the game"));
    }
    if (!absl::IsUnavailable(owner.status()))
      return owner.status();
    if (cancelled && cancelled())
      return absl::CancelledError("stopped while the game's admission was busy");
    if (std::chrono::steady_clock::now() >= deadline)
      return absl::AbortedError(
          "the game's admission stayed busy for " + std::to_string(patience.count()) +
          " ms: something is changing the game's settings. Try again");
    std::this_thread::sleep_for(kAdmissionPoll);
  }
}

absl::Status WriteDocument(
    const std::filesystem::path& game,
    const std::string& file_name,
    std::string_view bytes,
    std::chrono::milliseconds patience,
    const Waiting& waiting) {
  if (const absl::Status free = CheckGameIsFree(game, patience, waiting.cancelled); !free.ok())
    return free;
  absl::Status saved;
  {
    auto lock = ShiftLock::Take(game, waiting);
    if (!lock.ok())
      return lock.status();
    if (waiting.cancelled && waiting.cancelled())
      return absl::CancelledError("stopped before anything was written");
    saved = (*lock)->Save(file_name, bytes);
    // A document that has its name is written, whatever failed after that: the inventory is to list it.
    if (!saved.ok() && !SavedUnflushed(saved))
      return saved;
  }
  // Once, when the command has written, and outside the lock: a refresh rescans all of the game's state.
  if (const absl::Status refreshed = game_storage::RefreshManifest(game, kShifts); !refreshed.ok()) {
    const std::string unlisted = "the game's inventory could not be refreshed: " + std::string(refreshed.message());
    if (saved.ok())
      return absl::UnknownError(file_name + " is saved, but " + unlisted);
    return Unflushed(std::string(saved.message()) + ". And " + unlisted);
  }
  return saved;
}

absl::StatusOr<Origin> FindRunOrigin(const RunOriginRequest& request) {
  Origin origin;
  const std::string database_name = request.database.filename().string();
  std::error_code error;
  if (fs::exists(request.database, error)) {
    const auto recorded = ReadRun(request, &origin.notes);
    if (!recorded.ok())
      return recorded.status();
    origin.run_id = recorded->run_id;
    origin.sample_count = recorded->sample_count;
    if (recorded->ns) {
      origin.ns = *recorded->ns;
      origin.source = recorded->source;
    }
  }
  if (origin.source.empty() && !request.game.empty()) {
    if (const auto start = ReceiptStartMs(request.game, database_name, &origin.notes)) {
      origin.ns = *start * 1'000'000;
      origin.source = "receipt";
    }
  }
  const auto run = ListNameForDatabase(database_name);
  if (origin.source.empty() && !request.game.empty() && run) {
    // Last of what is recorded: Highlights writes a start its operator typed into a sidecar.
    std::set<int64_t> starts;
    bool past = false;
    for (const auto& archive : recording::DiscoverPublishedArchives(request.game, request.game_id))
      if (archive.label == run->label && archive.generation == run->run && archive.start_time_ms) {
        if (*archive.start_time_ms <= kMaximumTimeMs)
          starts.insert(*archive.start_time_ms);
        else
          past = true;
      }
    if (past)
      origin.notes.push_back(std::string("a sidecar of the run's archives states a start") + kPastADay);
    if (starts.size() == 1) {
      origin.ns = *starts.begin() * 1'000'000;
      origin.source = "sidecar";
    } else if (starts.size() > 1) {
      origin.notes.push_back(
          "the sidecars of the run's archives state " + std::to_string(starts.size()) +
          " different starts: none of them is used");
    }
  }
  if (request.person_ns && (*request.person_ns < 0 || *request.person_ns > kDayNs))
    return absl::InvalidArgumentError("the start given for the run is no time within a day of game time");
  if (!origin.source.empty()) {
    if (request.person_ns)
      if (const absl::Status agrees = Agrees("the run", *request.person_ns / 1'000'000, origin); !agrees.ok())
        return agrees;
    return origin;
  }
  if (request.person_ns) {
    origin.ns = *request.person_ns;
    origin.source = "person";
    return origin;
  }
  // No start is assumed: a run begins minutes into its recording.
  std::string said = "the game time at which the run of " + database_name +
      " begins is not recorded: its database states no launch time, and no completed receipt and no sidecar of "
      "its archives states one";
  for (const std::string& note : origin.notes)
    said += "; " + note;
  return Refused(Refusal::kGameStartWanted, absl::FailedPreconditionError(said));
}

absl::StatusOr<Origin> FindArchiveStart(const ArchiveStartRequest& request) {
  Origin origin;
  if (const auto start = ReceiptStartMs(request.game, request.archive_name, &origin.notes)) {
    origin.ns = *start * 1'000'000;
    origin.source = "receipt";
  }
  // A run's database is asked only for a name that is an archive's of the game. The pairing reads the number at
  // the end of any name: the desktop fills a field with its answer, which its operator can change, and here
  // nobody is asked. A Highlights reel, a player's video or another game's archive that ends in a run's number
  // is not that run's.
  const bool published = recording::ParsePublishedArchiveName(request.game_id, request.archive_name).has_value();
  if (origin.source.empty() && published) {
    // The database of the archive's run, by the first of its possible names that is there.
    for (const std::string& name : recording::TelemetryDatabaseNamesFor(request.game_id, request.archive_name)) {
      struct stat status {};
      if (::stat((request.game / name).c_str(), &status) != 0)
        continue;
      RunOriginRequest run;
      run.game = request.game;
      run.game_id = request.game_id;
      run.database = request.game / name;
      auto found = FindRunOrigin(run);
      if (found.ok()) {
        found->notes.insert(found->notes.begin(), origin.notes.begin(), origin.notes.end());
        origin = std::move(*found);
      } else {
        origin.notes.push_back(
            "the database the archive's name pairs it with gives no start: " + std::string(found.status().message()));
      }
      break;
    }
  }
  if (origin.source.empty()) {
    const auto sidecar = recording::ReadArchiveSidecar(request.game / request.archive_name);
    if (sidecar.ok() && sidecar->start_time_ms <= kMaximumTimeMs) {
      origin.ns = sidecar->start_time_ms * 1'000'000;
      origin.source = "sidecar";
    } else if (sidecar.ok()) {
      origin.notes.push_back(std::string("the archive's sidecar states a start") + kPastADay);
    } else if (!absl::IsNotFound(sidecar.status())) {
      origin.notes.push_back(std::string(sidecar.status().message()));
    }
  }
  if (request.person_ms && (*request.person_ms < 0 || *request.person_ms > kMaximumTimeMs))
    return absl::InvalidArgumentError(
        "the start given for " + request.archive_name + " is no time within a day of game time");
  if (!origin.source.empty()) {
    if (request.person_ms)
      if (const absl::Status agrees = Agrees(request.archive_name, *request.person_ms, origin); !agrees.ok())
        return agrees;
    return origin;
  }
  if (request.person_ms) {
    origin.ns = *request.person_ms * 1'000'000;
    origin.source = "person";
    return origin;
  }
  std::string said = "the game time at which " + request.archive_name + " begins is not recorded: ";
  if (published)
    said += "no completed receipt names it, no database of its run states a start and it has no sidecar that does";
  else
    said +=
        "no completed receipt names it and it has no sidecar that states a start; its name is not that of an "
        "archive of the game " +
        request.game_id + ", so no run's database is asked";
  said += ". No start is assumed";
  for (const std::string& note : origin.notes)
    said += "; " + note;
  return absl::FailedPreconditionError(said);
}

absl::Status CheckRunBinding(
    const ShiftList& list,
    const std::filesystem::path& game,
    const std::filesystem::path& database) {
  if (list.source.kind != "detected")
    return absl::InvalidArgumentError("only a detected list is the list of a run");
  std::error_code error;
  if (!fs::exists(database, error))
    return absl::NotFoundError(database.string() + " is not there");
  RunOriginRequest request;
  request.game = game;
  request.game_id = list.game_id;
  request.database = database;
  request.run_id = list.source.run_id;
  const auto origin = FindRunOrigin(request);
  if (absl::IsNotFound(origin.status()))
    return absl::FailedPreconditionError(
        std::string(origin.status().message()) + ": the list was made from another run, " + list.source.run_id);
  if (!origin.ok())
    return origin.status();
  if (origin->sample_count != list.source.sample_count.value_or(-1))
    return absl::FailedPreconditionError(
        "the run " + list.source.run_id + " of " + database.string() + " has " + std::to_string(origin->sample_count) +
        " samples, and the list was made from " + std::to_string(list.source.sample_count.value_or(0)));
  if (!list.clock.origin_ns)
    return absl::FailedPreconditionError("the list states no origin, so it is the list of no run");
  if (origin->ns / 1'000'000 != *list.clock.origin_ns / 1'000'000)
    return absl::FailedPreconditionError(
        "the run " + list.source.run_id + " begins at " + Milliseconds(origin->ns) + " (" + origin->source +
        "), and the list's clock at " + Milliseconds(*list.clock.origin_ns) + " (" + list.clock.origin_source + ")");
  return absl::OkStatus();
}

absl::Status CheckArchiveBinding(const ShiftList& list, const std::filesystem::path& game) {
  if (!list.source.archive)
    return absl::InvalidArgumentError("the list names no archive");
  const fs::path archive = game / list.source.archive->name;
  struct stat status {};
  if (::lstat(archive.c_str(), &status) != 0)
    return errno == ENOENT ? absl::NotFoundError(archive.string() + " is not there")
                           : Failure("cannot look at " + archive.string());
  if (!S_ISREG(status.st_mode))
    return absl::FailedPreconditionError(archive.string() + " is not a file");
  if (list.source.archive->size && *list.source.archive->size != static_cast<int64_t>(status.st_size))
    return absl::FailedPreconditionError(
        archive.string() + " has " + std::to_string(status.st_size) + " bytes and had " +
        std::to_string(*list.source.archive->size) + " when the list was made: it is another file");
  return absl::OkStatus();
}

} // namespace hm::shifts
