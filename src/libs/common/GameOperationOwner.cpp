#include "hstream/src/libs/common/GameOperationOwner.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <sstream>
#include <system_error>
#include <thread>
#include <vector>

#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/ProcessGuard.h"
#include "yaml-cpp/yaml.h"

namespace hm::game_operation {
namespace {
constexpr size_t kMaximumOwnerBytes = 16384;
constexpr const char* kOwner = "game-operation.yaml";
std::mutex authorizations_mutex;
std::map<std::string, std::string> authorizations;
struct CommandProof {
  int descriptor{-1};
  std::filesystem::path path;
  std::string header;
  bool launched{false};
  bool exited{false};
  bool complete{false};
  bool retiring_unlaunched{false};
  // The guard's process while its launcher holds it unreaped, else 0.
  pid_t guard{0};
  std::filesystem::path command_game;
  std::optional<Owner> command_owner;
  ~CommandProof() {
    if (descriptor >= 0)
      ::close(descriptor);
  }
};
struct LocalAdmission {
  pid_t process_id{0};
  bool supervised{false};
  std::map<std::string, std::shared_ptr<CommandProof>> commands;
};
std::map<std::string, LocalAdmission> local_admissions;

// The cancellation watch (see the header). `mutex` guards every member.
struct Watch {
  std::mutex mutex;
  std::condition_variable wake;
  std::condition_variable stopped;
  std::thread thread;
  bool running{false};
  bool stop{false};
  bool joining{false};
  std::function<void()> observed;
  std::chrono::milliseconds period{400};
  // The shared admission a look of the watch holds, by its descriptor and
  // the lock file it is on, and how often one was taken away from it. An
  // exclusive admission taken through this copy of the library unlocks `held`
  // from its own thread: flock belongs to the open file description, not to
  // the thread.
  int held{-1};
  dev_t device{0};
  ino_t inode{0};
  uint64_t taken{0};
  // Exclusive admissions that are being taken through this copy now: a look
  // does not ask for its shared admission while there is one.
  int exclusive{0};
};
Watch watch;
std::atomic<bool> watch_observed{false};
// Whether the watch has a thread, read without the watch's mutex: a thread
// that must not wait asks, and the watch holds that mutex while it asks for
// its shared admission.
std::atomic<bool> watch_alive{false};
// True on the watch's own thread, whose shared admissions give way.
thread_local bool watching = false;
// What `watch.taken` was when this thread's look took its shared admission.
thread_local uint64_t looked_at = 0;
// How many looks this copy of the library has made, whichever thread made them.
std::atomic<uint64_t> looks_made{0};

std::string key(const std::filesystem::path& game) {
  std::error_code error;
  auto resolved = std::filesystem::canonical(game, error);
  return error ? std::filesystem::absolute(game).lexically_normal().string() : resolved.string();
}

absl::Status io(const char* operation) {
  return absl::InternalError(std::string(operation) + ": " + std::strerror(errno));
}

bool identity(const std::string& value, size_t maximum = 160) {
  return !value.empty() && value.size() <= maximum &&
      value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.:-") ==
      std::string::npos;
}

int64_t now_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

uint64_t process_start(int64_t pid, std::string* state = nullptr) {
  if (pid <= 0)
    return 0;
  std::ifstream input("/proc/" + std::to_string(pid) + "/stat");
  std::string line;
  if (!std::getline(input, line) || line.size() > 4096)
    return 0;
  const auto end = line.rfind(')');
  if (end == std::string::npos)
    return 0;
  std::istringstream fields(line.substr(end + 1));
  std::string field;
  for (int number = 3; number <= 21; ++number) {
    if (!(fields >> field))
      return 0;
    if (number == 3 && state)
      *state = field;
  }
  uint64_t ticks = 0;
  return fields >> ticks ? ticks : 0;
}

std::string revoked_name(const std::string& token) {
  return "game-operation-revoked-" + token + ".yaml";
}

absl::StatusOr<bool> revoked(int directory, const std::string& token) {
  if (!identity(token))
    return absl::InvalidArgumentError("Invalid game operation token");
  struct stat st{};
  if (::fstatat(directory, revoked_name(token).c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0)
    return true;
  if (errno == ENOENT)
    return false;
  return io("Cannot inspect ownership recovery record");
}

absl::Status not_revoked(int directory, const std::string& token) {
  if (token.empty())
    return absl::OkStatus();
  const auto result = revoked(directory, token);
  if (!result.ok())
    return result.status();
  return *result
      ? absl::FailedPreconditionError("Game operation ownership was released by recovery; old authorization is revoked")
      : absl::OkStatus();
}

RecoveryInfo recovery_info(const Owner& owner) {
  RecoveryInfo result;
  result.owner = owner;
  const auto local = LocalOwner("mutation", "inspect", "inspect");
  result.local_host = !local.host.empty() && local.host == owner.host;
  result.verified_reboot = result.local_host && !local.boot_id.empty() && local.boot_id != owner.boot_id &&
      owner.kind != "workflow" && owner.workflow_directory.empty();
  if (!result.local_host) {
    result.explanation =
        "Remote host has not been inspected. An unreachable host or missing progress does not prove shutdown.";
  } else if (result.verified_reboot) {
    result.explanation =
        "This host has rebooted since this local operation. Its old processes cannot still be running.";
  } else if (owner.kind == "workflow" || owner.kind == "program-job") {
    result.explanation = "The workflow may own remote tasks. Use its workflow monitor to cancel and verify cleanup.";
  } else {
    const auto start = process_start(owner.process_id, &result.process_state);
    result.process_matches =
        start && owner.process_start_ticks && start == owner.process_start_ticks && local.boot_id == owner.boot_id;
    if (result.process_matches) {
      std::error_code error;
      result.executable =
          std::filesystem::read_symlink("/proc/" + std::to_string(owner.process_id) + "/exe", error).string();
      result.explanation =
          "The recorded process still exists. Process state is not a measurement of processing progress.";
    } else if (start && !owner.process_start_ticks) {
      result.explanation = "This PID exists, but the legacy record cannot distinguish its owner from a reused PID.";
    } else {
      result.explanation =
          "The original process could not be verified. Its absence alone does not prove descendant cleanup.";
    }
  }
  return result;
}

absl::Status validate(const Owner& owner) {
  if ((owner.kind != "workflow" && owner.kind != "program-job" && owner.kind != "pipeline" && owner.kind != "int8" &&
       owner.kind != "mutation" && owner.kind != "experiment") ||
      !identity(owner.id) || !identity(owner.token) || !identity(owner.host, 255) || !identity(owner.boot_id) ||
      owner.process_id < 0 || owner.revision == 0 || owner.started_unix_ms < 0 ||
      owner.workflow_directory.size() > 4096 || owner.workflow_directory.find('\0') != std::string::npos ||
      (!owner.workflow_directory.empty() && !std::filesystem::path(owner.workflow_directory).is_absolute()))
    return absl::InvalidArgumentError("Invalid game operation owner");
  return absl::OkStatus();
}
} // namespace

Lock::~Lock() {
  if (descriptor_ >= 0) {
    {
      // The watch's admission is forgotten before its descriptor is closed,
      // so that no exclusive admission unlocks a number that was reused.
      std::lock_guard<std::mutex> guard(watch.mutex);
      if (watch.held == descriptor_)
        watch.held = -1;
    }
    ::flock(descriptor_, LOCK_UN);
    ::close(descriptor_);
  }
  if (directory_ >= 0)
    ::close(directory_);
}

absl::StatusOr<bool> Lock::Guards(int state) const {
  struct stat admitted{}, other{};
  if (::fstat(directory_, &admitted) != 0 || ::fstat(state, &other) != 0)
    return io("Cannot inspect game admission directory");
  return admitted.st_dev == other.st_dev && admitted.st_ino == other.st_ino;
}

absl::StatusOr<bool> Lock::LockedOn(int descriptor) const {
  struct stat held{}, other{};
  if (::fstat(descriptor_, &held) != 0 || ::fstat(descriptor, &other) != 0)
    return io("Cannot inspect game admission lock");
  return held.st_dev == other.st_dev && held.st_ino == other.st_ino;
}

bool AskAgain(Asking* asking, std::chrono::steady_clock::time_point* since) {
  if (!asking)
    return false;
  const auto spend = [asking, since] {
    const auto now = std::chrono::steady_clock::now();
    asking->refused += now - *since;
    *since = now;
  };
  spend();
  if ((asking->cancelled && asking->cancelled()) || asking->refused >= asking->patience)
    return false;
  // Short against a look at the game's operation record, which holds the
  // shared admission for a millisecond on a local disk and for a tenth of a
  // second on a slow file server, and long enough not to load that server.
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  spend();
  return true;
}

absl::StatusOr<std::unique_ptr<Lock>> Lock::Acquire(const std::filesystem::path& game, bool wait, Asking* asking) {
  return AcquireWithFlags(game, LOCK_EX | (wait ? 0 : LOCK_NB), wait ? nullptr : asking);
}

absl::StatusOr<std::unique_ptr<const Lock>> Lock::TryAcquireRead(const std::filesystem::path& game) {
  return AcquireWithFlags(game, LOCK_SH | LOCK_NB);
}

absl::StatusOr<std::unique_ptr<Lock>> Lock::AcquireWithFlags(
    const std::filesystem::path& game,
    int flock_flags,
    Asking* asking) {
  auto status = game_storage::EnsureStateDirectory(game);
  if (!status.ok())
    return status;
  const int directory =
      ::open(game_storage::StateDirectory(game).c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (directory < 0)
    return io("Cannot open game admission directory");
  const int descriptor = ::openat(directory, ".game-operation.lock", O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (descriptor < 0) {
    const auto error = io("Cannot open game admission lock");
    ::close(directory);
    return error;
  }
  auto lock = std::unique_ptr<Lock>(new Lock(directory, descriptor));
  auto asked = std::chrono::steady_clock::now();
  struct stat metadata{};
  if (::fstat(descriptor, &metadata) != 0 || !S_ISREG(metadata.st_mode))
    return absl::FailedPreconditionError("Game admission lock is not a regular file");
  const bool exclusive = (flock_flags & LOCK_EX) != 0;
  // A look of the watch holds its shared admission while it waits on the
  // file system. An exclusive admission taken through this copy of the
  // library takes it away rather than wait for that look, and keeps the watch
  // from asking again until it has its own. The look whose admission was
  // taken answers nothing. Another copy in the same process, as each of the
  // pipeline's plugins has, is not this one: its admissions meet the look as
  // another process's would.
  struct Wanted {
    bool counted;
    ~Wanted() {
      if (counted) {
        std::lock_guard<std::mutex> guard(watch.mutex);
        --watch.exclusive;
      }
    }
  } wanted{exclusive};
  if (exclusive) {
    std::lock_guard<std::mutex> guard(watch.mutex);
    ++watch.exclusive;
    if (watch.held >= 0 && watch.device == metadata.st_dev && watch.inode == metadata.st_ino) {
      ::flock(watch.held, LOCK_UN);
      watch.held = -1;
      ++watch.taken;
    }
  }
  std::unique_lock<std::mutex> looking(watch.mutex, std::defer_lock);
  if (watching && !exclusive) {
    // Asked for and recorded under the watch's mutex, so that an exclusive
    // admission either sees this one or is seen by it. The call does not
    // wait for another holder; an exclusive admission that arrives during it
    // waits for this one call, not for the look.
    looking.lock();
    if (watch.exclusive)
      return absl::UnavailableError("Game admission is busy");
  }
  while (::flock(descriptor, flock_flags) != 0) {
    if (errno == EINTR)
      continue;
    if (errno == EWOULDBLOCK || errno == EAGAIN) {
      // Asked again here, the request waits for a holder that comes and goes,
      // as a look at the operation record does, without anything before it
      // being done again.
      if (AskAgain(asking, &asked))
        continue;
      return absl::UnavailableError("Game admission is busy");
    }
    return io("Cannot lock game admission");
  }
  if (looking.owns_lock()) {
    watch.held = descriptor;
    watch.device = metadata.st_dev;
    watch.inode = metadata.st_ino;
    looked_at = watch.taken;
  }
  return lock;
}

absl::StatusOr<std::optional<Owner>> Lock::Read() const {
  const int file = ::openat(directory_, kOwner, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
  if (file < 0)
    return errno == ENOENT ? absl::StatusOr<std::optional<Owner>>(std::nullopt)
                           : absl::StatusOr<std::optional<Owner>>(io("Cannot read game admission"));
  struct Close {
    int fd;
    ~Close() {
      ::close(fd);
    }
  } close{file};
  struct stat before{}, after{}, final{};
  if (::fstat(file, &before) != 0 || !S_ISREG(before.st_mode) || before.st_size <= 0 ||
      before.st_size > static_cast<off_t>(kMaximumOwnerBytes))
    return absl::FailedPreconditionError("Game operation owner is not a bounded regular file");
  std::string contents(static_cast<size_t>(before.st_size), '\0');
  size_t offset = 0;
  while (offset < contents.size()) {
    const ssize_t count = ::read(file, contents.data() + offset, contents.size() - offset);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return absl::AbortedError("Game operation owner changed while reading");
    offset += static_cast<size_t>(count);
  }
  if (::fstat(file, &after) != 0 || ::fstatat(directory_, kOwner, &final, AT_SYMLINK_NOFOLLOW) != 0 ||
      before.st_dev != after.st_dev || before.st_ino != after.st_ino || before.st_size != after.st_size ||
      before.st_mtim.tv_sec != after.st_mtim.tv_sec || before.st_mtim.tv_nsec != after.st_mtim.tv_nsec ||
      before.st_ctim.tv_sec != after.st_ctim.tv_sec || before.st_ctim.tv_nsec != after.st_ctim.tv_nsec ||
      after.st_dev != final.st_dev || after.st_ino != final.st_ino)
    return absl::AbortedError("Game operation owner changed while reading");
  try {
    const auto node = YAML::Load(contents);
    const int schema = node["schema"].as<int>();
    if (!node.IsMap() || !((schema == 1 && node.size() == 11) || (schema == 2 && node.size() == 13)))
      return absl::FailedPreconditionError("Unsupported game operation owner; recovery is required");
    Owner result{
        node["kind"].as<std::string>(),
        node["id"].as<std::string>(),
        node["token"].as<std::string>(),
        node["host"].as<std::string>(),
        node["boot_id"].as<std::string>(),
        node["workflow_directory"].as<std::string>(),
        node["process_id"].as<int64_t>(),
        node["revision"].as<uint64_t>(),
        node["cancel_requested"].as<bool>()};
    if (schema == 2) {
      result.started_unix_ms = node["started_unix_ms"].as<int64_t>();
      result.process_start_ticks = node["process_start_ticks"].as<uint64_t>();
    }
    if (node["game_admission"].as<std::string>() != "exclusive")
      return absl::FailedPreconditionError("Invalid game admission mode");
    const auto valid = validate(result);
    if (!valid.ok())
      return valid;
    return std::optional<Owner>(std::move(result));
  } catch (const YAML::Exception& error) {
    return absl::FailedPreconditionError(
        std::string("Unreadable game operation owner; recovery is required: ") + error.what());
  }
}

absl::Status Lock::Write(const Owner& owner) const {
  const auto valid = validate(owner);
  if (!valid.ok())
    return valid;
  YAML::Node node;
  node["schema"] = 2;
  node["game_admission"] = "exclusive";
  node["kind"] = owner.kind;
  node["id"] = owner.id;
  node["token"] = owner.token;
  node["host"] = owner.host;
  node["boot_id"] = owner.boot_id;
  node["workflow_directory"] = owner.workflow_directory;
  node["process_id"] = owner.process_id;
  node["revision"] = owner.revision;
  node["cancel_requested"] = owner.cancel_requested;
  node["started_unix_ms"] = owner.started_unix_ms;
  node["process_start_ticks"] = owner.process_start_ticks;
  const std::string contents = YAML::Dump(node) + '\n';
  auto nonce = NewToken();
  if (!nonce.ok())
    return nonce.status();
  const std::string pending = ".game-operation-" + *nonce;
  const int fd = ::openat(directory_, pending.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (fd < 0)
    return io("Cannot stage game admission");
  struct Cleanup {
    int fd, directory;
    std::string name;
    ~Cleanup() {
      ::close(fd);
      ::unlinkat(directory, name.c_str(), 0);
    }
  } cleanup{fd, directory_, pending};
  size_t offset = 0;
  while (offset < contents.size()) {
    const ssize_t count = ::write(fd, contents.data() + offset, contents.size() - offset);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return io("Cannot write game admission");
    offset += static_cast<size_t>(count);
  }
  if (::fsync(fd) != 0 || ::renameat(directory_, pending.c_str(), directory_, kOwner) != 0 || ::fsync(directory_) != 0)
    return io("Cannot publish game admission");
  return absl::OkStatus();
}

absl::StatusOr<bool> Lock::Revoked(const std::string& token) const {
  return revoked(directory_, token);
}

absl::Status Lock::Authorize(const std::string& token) const {
  const auto allowed = not_revoked(directory_, token);
  if (!allowed.ok())
    return allowed;
  auto owner = Read();
  if (!owner.ok())
    return owner.status();
  if (*owner && (token.empty() || (**owner).token != token))
    return absl::FailedPreconditionError(
        "Game is owned by " + (**owner).kind + " " + (**owner).id +
        "; wait for confirmed completion or cancellation cleanup");
  return absl::OkStatus();
}

absl::Status Lock::Claim(Owner& owner) {
  const auto allowed = not_revoked(directory_, owner.token);
  if (!allowed.ok())
    return allowed;
  auto current = Read();
  if (!current.ok())
    return current.status();
  if (*current)
    return absl::AlreadyExistsError("Game already has an active " + (**current).kind + " owner");
  owner.revision = 1;
  return Write(owner);
}

absl::Status Lock::Handoff(Owner& successor, const std::string& token, uint64_t revision) {
  const auto previous_allowed = not_revoked(directory_, token);
  if (!previous_allowed.ok())
    return previous_allowed;
  const auto allowed = not_revoked(directory_, successor.token);
  if (!allowed.ok())
    return allowed;
  auto current = Read();
  if (!current.ok())
    return current.status();
  if (!*current || (**current).token != token || (**current).revision != revision || (**current).cancel_requested)
    return absl::AbortedError("Game admission changed before handoff");
  if (successor.id != (**current).id || successor.kind != (**current).kind || successor.token == token)
    return absl::InvalidArgumentError("Game handoff requires the same operation and a new exact token");
  if (revision == std::numeric_limits<uint64_t>::max())
    return absl::ResourceExhaustedError("Game admission revision exhausted");
  successor.revision = revision + 1;
  return Write(successor);
}

absl::Status Lock::RequestCancel(const std::string& token, uint64_t revision) {
  const auto allowed = not_revoked(directory_, token);
  if (!allowed.ok())
    return allowed;
  auto current = Read();
  if (!current.ok())
    return current.status();
  if (!*current || (**current).token != token || (**current).revision != revision)
    return absl::AbortedError("Game admission changed before cancellation");
  Owner changed = **current;
  if (changed.revision == std::numeric_limits<uint64_t>::max())
    return absl::ResourceExhaustedError("Game admission revision exhausted");
  changed.cancel_requested = true;
  ++changed.revision;
  return Write(changed);
}

absl::Status Lock::Release(const std::string& token, uint64_t revision, bool stopped_and_clean) {
  if (!stopped_and_clean)
    return absl::FailedPreconditionError("Game owner remains in recovery until shutdown and cleanup are verified");
  auto current = Read();
  if (!current.ok())
    return current.status();
  if (!*current || (**current).token != token || (**current).revision != revision)
    return absl::AbortedError("Game admission changed before release");
  if (::unlinkat(directory_, kOwner, 0) != 0 || ::fsync(directory_) != 0)
    return io("Cannot release game admission");
  return absl::OkStatus();
}

absl::StatusOr<std::optional<Owner>> Inspect(const std::filesystem::path& game) {
  std::error_code error;
  if (!std::filesystem::exists(game_storage::StateDirectory(game), error) && !error)
    return std::optional<Owner>{};
  auto lock = Lock::TryAcquireRead(game);
  return lock.ok() ? (*lock)->Read() : absl::StatusOr<std::optional<Owner>>(lock.status());
}

absl::StatusOr<RecoveryInfo> InspectRecovery(const std::filesystem::path& game) {
  std::error_code error;
  if (!std::filesystem::exists(game_storage::StateDirectory(game), error) && !error)
    return RecoveryInfo{};
  auto lock = Lock::TryAcquireRead(game);
  if (!lock.ok())
    return lock.status();
  auto owner = (*lock)->Read();
  if (!owner.ok())
    return owner.status();
  if (!*owner)
    return RecoveryInfo{};
  auto result = recovery_info(**owner);
  struct stat st{};
  if (::lstat((game_storage::StateDirectory(game) / kOwner).c_str(), &st) != 0)
    return io("Cannot inspect ownership timestamp");
  result.updated_unix_ms = int64_t(st.st_mtim.tv_sec) * 1000 + st.st_mtim.tv_nsec / 1000000;
  return result;
}

absl::Status Lock::Recover(const std::string& token, uint64_t revision, bool force, const std::string& reason) {
  if (reason.empty() || reason.size() > 1024 || reason.find('\0') != std::string::npos)
    return absl::InvalidArgumentError("Ownership recovery requires a bounded reason");
  const auto current = Read();
  if (!current.ok())
    return current.status();
  if (!*current || (**current).token != token || (**current).revision != revision)
    return absl::AbortedError("Game ownership changed; inspect the current owner before releasing it");
  if (!force && !recovery_info(**current).verified_reboot)
    return absl::FailedPreconditionError(
        "Shutdown is not verified. Only an explicit force release can abandon this owner");
  YAML::Node record;
  record["schema"] = 1;
  record["disposition"] = force ? "force-released" : "host-rebooted";
  record["reason"] = reason;
  record["released_unix_ms"] = now_ms();
  const auto actor = LocalOwner("mutation", "recovery", "recovery");
  record["actor_host"] = actor.host;
  record["actor_pid"] = actor.process_id;
  const auto& owner = **current;
  for (const auto& item : std::vector<std::pair<std::string, std::string>>{
           {"kind", owner.kind},
           {"id", owner.id},
           {"token", owner.token},
           {"host", owner.host},
           {"boot_id", owner.boot_id},
           {"workflow_directory", owner.workflow_directory}})
    record["owner"][item.first] = item.second;
  record["owner"]["process_id"] = owner.process_id;
  record["owner"]["revision"] = owner.revision;
  record["owner"]["cancel_requested"] = owner.cancel_requested;
  record["owner"]["started_unix_ms"] = owner.started_unix_ms;
  record["owner"]["process_start_ticks"] = owner.process_start_ticks;
  record["owner"]["schema"] = 2;
  record["owner"]["game_admission"] = "exclusive";
  const auto name = revoked_name(token);
  auto nonce = NewToken();
  if (!nonce.ok())
    return nonce.status();
  const auto pending = ".ownership-recovery-" + *nonce;
  const int file = ::openat(directory_, pending.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (file < 0)
    return io("Cannot create ownership recovery record");
  struct Cleanup {
    int directory, file;
    std::string name;
    ~Cleanup() {
      ::close(file);
      ::unlinkat(directory, name.c_str(), 0);
    }
  } cleanup{directory_, file, pending};
  const auto contents = YAML::Dump(record) + '\n';
  size_t offset = 0;
  while (offset < contents.size()) {
    const auto count = ::write(file, contents.data() + offset, contents.size() - offset);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return io("Cannot write ownership recovery record");
    offset += count;
  }
  if (::fsync(file) != 0)
    return io("Cannot sync ownership recovery record");
  // Exclusive publication preserves the first audit even on a retry after a
  // crash. A preexisting tombstone must not be overwritten or followed.
  if (::linkat(directory_, pending.c_str(), directory_, name.c_str(), 0) != 0) {
    if (errno != EEXIST)
      return io("Cannot publish ownership recovery record");
    const int previous = ::openat(directory_, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (previous < 0)
      return io("Cannot inspect interrupted ownership recovery");
    struct stat st{};
    std::string bytes(kMaximumOwnerBytes, '\0');
    const bool regular = ::fstat(previous, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 &&
        st.st_size <= static_cast<off_t>(bytes.size());
    const auto count = regular ? ::pread(previous, bytes.data(), st.st_size, 0) : -1;
    ::close(previous);
    if (!regular || count != st.st_size)
      return absl::FailedPreconditionError("Invalid ownership recovery record; ownership retained");
    try {
      const auto saved = YAML::Load(bytes.substr(0, count));
      if (saved["schema"].as<int>() != 1 || saved["owner"]["token"].as<std::string>() != token ||
          saved["owner"]["revision"].as<uint64_t>() != revision ||
          YAML::Dump(saved["owner"]) != YAML::Dump(record["owner"]) ||
          (saved["disposition"].as<std::string>() != "force-released" &&
           saved["disposition"].as<std::string>() != "host-rebooted"))
        return absl::FailedPreconditionError("Ownership recovery record belongs to another release");
    } catch (const YAML::Exception&) {
      return absl::FailedPreconditionError("Unreadable ownership recovery record; ownership retained");
    }
  }
  if (::fsync(directory_) != 0)
    return io("Cannot persist ownership revocation");
  return Release(token, revision, true);
}

absl::StatusOr<std::unique_ptr<Lock>> Mutation(const std::filesystem::path& game, bool wait, Asking* asking) {
  auto lock = Lock::Acquire(game, wait, asking);
  if (!lock.ok())
    return lock.status();
  const auto allowed = (*lock)->Authorize(Authorization(game));
  if (!allowed.ok())
    return allowed;
  return std::move(*lock);
}

absl::StatusOr<std::unique_ptr<Lock>> Completion(const std::filesystem::path& game, bool wait) {
  auto lock = Mutation(game, wait);
  if (!lock.ok())
    return lock.status();
  const auto owner = (*lock)->Read();
  if (!owner.ok())
    return owner.status();
  if (*owner && (**owner).cancel_requested)
    return absl::CancelledError("Game operation cancelled; working outputs retained");
  return std::move(*lock);
}

absl::StatusOr<std::string> NewToken() {
  unsigned char bytes[24];
  size_t offset = 0;
  while (offset < sizeof(bytes)) {
    const ssize_t count = ::getrandom(bytes + offset, sizeof(bytes) - offset, 0);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return io("Cannot create game admission identity");
    offset += static_cast<size_t>(count);
  }
  static constexpr char digits[] = "0123456789abcdef";
  std::string result;
  for (unsigned char value : bytes) {
    result.push_back(digits[value >> 4]);
    result.push_back(digits[value & 15]);
  }
  return result;
}

Owner LocalOwner(const std::string& kind, const std::string& id, const std::string& token) {
  Owner result;
  result.kind = kind;
  result.id = id;
  result.token = token;
  char host[256]{};
  if (::gethostname(host, sizeof(host) - 1) == 0)
    result.host = host;
  std::ifstream boot("/proc/sys/kernel/random/boot_id");
  std::getline(boot, result.boot_id);
  result.process_id = ::getpid();
  result.started_unix_ms = now_ms();
  result.process_start_ticks = process_start(result.process_id);
  return result;
}

void RegisterAuthorization(const std::filesystem::path& game, const std::string& token) {
  std::lock_guard<std::mutex> lock(authorizations_mutex);
  authorizations[key(game)] = token;
  if (!local_admissions.count(token))
    local_admissions.emplace(token, LocalAdmission{::getpid(), false, {}});
}

void ForgetAuthorization(const std::filesystem::path& game, const std::string& token) {
  // No look goes on with an authorization that this copy no longer has.
  StopCancellationWatch();
  std::lock_guard<std::mutex> lock(authorizations_mutex);
  const auto found = authorizations.find(key(game));
  if (found != authorizations.end() && found->second == token)
    authorizations.erase(found);
  local_admissions.erase(token);
}

bool CancellationRequested(const std::filesystem::path& game, const std::string& token) {
  const auto lock = Lock::TryAcquireRead(game);
  if (!lock.ok())
    return false;
  const auto abandoned = (*lock)->Revoked(token);
  bool requested = abandoned.ok() && *abandoned;
  if (!requested) {
    const auto owner = (*lock)->Read();
    requested = owner.ok() && (!*owner || (**owner).token != token || (**owner).cancel_requested);
  }
  if (requested && watching) {
    // What a look of the watch read after its admission was taken away is
    // not an observation: the admission is what makes the record whole.
    std::lock_guard<std::mutex> guard(watch.mutex);
    if (watch.taken != looked_at)
      return false;
  }
  return requested;
}

bool CancellationRequested() {
  looks_made.fetch_add(1, std::memory_order_relaxed);
  std::map<std::string, std::string> bindings;
  {
    std::lock_guard<std::mutex> lock(authorizations_mutex);
    bindings = authorizations;
  }
  const char* game = std::getenv("HSTREAM_GAME_OPERATION_GAME");
  const char* token = std::getenv("HSTREAM_GAME_OPERATION_TOKEN");
  if (game && *game && token && *token)
    bindings.emplace(game, token);
  for (const auto& [path, expected] : bindings)
    if (CancellationRequested(path, expected))
      return true;
  return false;
}

uint64_t CancellationLooks() {
  return looks_made.load(std::memory_order_relaxed);
}

namespace {
void watch_loop() {
  watching = true;
  std::unique_lock<std::mutex> guard(watch.mutex);
  while (!watch.stop) {
    const auto started = std::chrono::steady_clock::now();
    guard.unlock();
    const bool requested = CancellationRequested();
    guard.lock();
    // A look that ended after the watch was stopped is not reported.
    if (watch.stop)
      break;
    if (requested && !watch_observed.exchange(true) && watch.observed) {
      const auto observed = watch.observed;
      guard.unlock();
      observed();
      guard.lock();
    }
    // The next look starts a period after this one started, or at once when
    // this one took longer: one thread makes them, so there is never a second.
    watch.wake.wait_until(guard, started + watch.period, [] { return watch.stop; });
  }
}
} // namespace

void StartCancellationWatch(std::function<void()> observed, std::chrono::milliseconds period) {
  // One start at a time: a second one, between the first one's stop and its
  // new thread, would give the watch a thread while it still has one.
  static std::mutex starting;
  std::lock_guard<std::mutex> start(starting);
  StopCancellationWatch();
  // A process that exits while a watch runs stops it first: registered here,
  // this runs before the registry a look reads is destroyed.
  static std::once_flag at_exit;
  std::call_once(at_exit, [] { std::atexit([] { StopCancellationWatch(); }); });
  bool authorized = false;
  {
    std::lock_guard<std::mutex> lock(authorizations_mutex);
    authorized = !authorizations.empty();
  }
  const char* game = std::getenv("HSTREAM_GAME_OPERATION_GAME");
  const char* token = std::getenv("HSTREAM_GAME_OPERATION_TOKEN");
  authorized = authorized || (game && *game && token && *token);
  std::lock_guard<std::mutex> guard(watch.mutex);
  watch_observed.store(false);
  // Without an authorization there is nothing a look could read, and no thread.
  if (!authorized)
    return;
  watch.stop = false;
  watch.observed = std::move(observed);
  watch.period = period;
  try {
    watch.thread = std::thread(watch_loop);
  } catch (const std::system_error&) {
    // No thread could be started: CancellationObserved() looks itself.
    watch.observed = nullptr;
    return;
  }
  watch.running = true;
  watch_alive.store(true);
}

void StopCancellationWatch() {
  std::unique_lock<std::mutex> guard(watch.mutex);
  if (watching) {
    // From the watch's own thread (its observer): it ends after this look,
    // and a caller on another thread waits for it.
    watch.stop = true;
    return;
  }
  // Every caller returns only once the thread is gone, also one that arrives
  // while another is already waiting for it.
  watch.stopped.wait(guard, [] { return !watch.joining; });
  if (!watch.running)
    return;
  watch.stop = true;
  watch.running = false;
  watch.joining = true;
  std::thread thread = std::move(watch.thread);
  guard.unlock();
  watch.wake.notify_all();
  // The look in progress ends by itself: its calls are not interrupted.
  thread.join();
  watch_alive.store(false);
  guard.lock();
  watch.observed = nullptr;
  watch.joining = false;
  guard.unlock();
  watch.stopped.notify_all();
}

bool CancellationObserved() {
  if (watch_observed.load())
    return true;
  if (watch_alive.load())
    return false;
  // No watch has a thread: none was started, this copy had no authorization,
  // registered through it or inherited, when one was, or it has been stopped.
  // The caller then looks itself, as it did before there was a watch, so that
  // a stop is never missed for want of a thread.
  return CancellationRequested();
}

std::string Authorization(const std::filesystem::path& game) {
  const auto path = key(game);
  {
    std::lock_guard<std::mutex> lock(authorizations_mutex);
    const auto found = authorizations.find(path);
    if (found != authorizations.end())
      return found->second;
  }
  const char* inherited_game = std::getenv("HSTREAM_GAME_OPERATION_GAME");
  const char* inherited_token = std::getenv("HSTREAM_GAME_OPERATION_TOKEN");
  return inherited_game && inherited_token && key(inherited_game) == path ? inherited_token : "";
}
namespace {
absl::StatusOr<LocalAdmission*> local_admission(const std::string& token) {
  const auto found = local_admissions.find(token);
  if (found == local_admissions.end() || found->second.process_id != ::getpid())
    return absl::FailedPreconditionError("No exact local game admission is registered");
  return &found->second;
}
absl::StatusOr<std::shared_ptr<CommandProof>> command_proof(const std::string& token, const std::string& id) {
  const auto admission = local_admission(token);
  if (!admission.ok())
    return admission.status();
  const auto found = (*admission)->commands.find(id);
  if (!(*admission)->supervised || found == (*admission)->commands.end())
    return absl::FailedPreconditionError("No exact guarded command is registered");
  return found->second;
}
absl::Status release_command_game(CommandProof& proof) {
  if (!proof.command_owner)
    return absl::OkStatus();
  auto lock = Lock::Acquire(proof.command_game, false);
  if (!lock.ok())
    return lock.status();
  const auto released = (*lock)->Release(proof.command_owner->token, proof.command_owner->revision, true);
  if (released.ok())
    proof.command_owner.reset();
  return released;
}
absl::Status retire_unlaunched_command(CommandProof& proof) {
  if (proof.complete)
    return absl::FailedPreconditionError("Completed guard is not an unlaunched command");
  if (::flock(proof.descriptor, LOCK_EX | LOCK_NB) != 0)
    return absl::FailedPreconditionError("A supervisor has consumed this command permit");
  struct Unlock {
    int descriptor;
    ~Unlock() {
      if (descriptor >= 0)
        ::flock(descriptor, LOCK_UN);
    }
  } unlock{proof.descriptor};
  const auto state = process_guard::ReadReceipt(proof.descriptor, proof.path, proof.header);
  if (!state.ok())
    return state.status();
  if (proof.launched || *state != 'P')
    return absl::FailedPreconditionError("Launched guard requires exact descendant completion proof");
  // FailedToStart has established that this permit was never launched. Keep
  // retrying its fenced retirement if a workspace reader briefly holds a lock.
  proof.retiring_unlaunched = true;
  const auto released = release_command_game(proof);
  if (!released.ok())
    return released;
  if (::unlink(proof.path.c_str()) != 0)
    return io("Cannot retire unlaunched guarded command");
  proof.complete = true;
  ::flock(unlock.descriptor, LOCK_UN);
  unlock.descriptor = -1;
  ::close(proof.descriptor);
  proof.descriptor = -1;
  return absl::OkStatus();
}
// A request is a byte in the command's receipt. The guard reads the receipt once per poll interval, so the guard
// this process launched is also woken: the request then takes effect now and not up to an interval later.
absl::Status request_signal(const CommandProof& proof, int signal) {
  const auto requested = process_guard::RequestSignal(proof.descriptor, proof.path, proof.header, signal);
  if (requested.ok())
    process_guard::Wake(proof.guard);
  return requested;
}
absl::StatusOr<char> proof_state(CommandProof& proof) {
  if (proof.complete)
    return 'C';
  if (proof.retiring_unlaunched) {
    const auto retired = retire_unlaunched_command(proof);
    if (!retired.ok())
      return retired;
    return 'C';
  }
  const auto state = process_guard::ReadReceipt(proof.descriptor, proof.path, proof.header);
  if (state.ok() && *state == 'C') {
    // The CLI inherited this claim, so even forced startup cancellation cannot
    // leave a separate pipeline owner behind in the candidate workspace.
    const auto released = release_command_game(proof);
    if (!released.ok())
      return released;
    // The exact kernel completion proof is immutable once observed. Retire its
    // descriptor so large sequential experiment batches do not exhaust RLIMIT_NOFILE.
    proof.complete = true;
    ::close(proof.descriptor);
    proof.descriptor = -1;
    ::unlink(proof.path.c_str());
  }
  if (state.ok() && *state != 'C' && proof.exited)
    return absl::FailedPreconditionError("Supervisor exited without descendant cleanup proof; game needs recovery");
  return state;
}
} // namespace

absl::Status EnableIsolatedChildProof() {
  return process_guard::Enable();
}

absl::Status RetireIsolatedChildren(int64_t grace_ms, int64_t poll_ms) {
  return process_guard::Retire(grace_ms, poll_ms);
}

absl::Status EnableSupervisedChildProof(const std::string& token) {
  std::lock_guard<std::mutex> lock(authorizations_mutex);
  const auto admission = local_admission(token);
  if (!admission.ok())
    return admission.status();
  if (process_guard::Enabled())
    return absl::FailedPreconditionError("Cannot mix isolated and shared process scopes");
  (*admission)->supervised = true;
  return absl::OkStatus();
}

absl::StatusOr<SupervisedCommand> PrepareSupervisedCommand(
    const std::filesystem::path& game,
    const std::string& token,
    int64_t grace_ms,
    int64_t poll_ms,
    const std::vector<std::string>& command,
    const std::filesystem::path& command_game) {
  if (command.empty() || command.front().empty() || grace_ms <= 0 || poll_ms <= 0 || poll_ms > grace_ms ||
      grace_ms > 24 * 60 * 60 * 1000LL)
    return absl::InvalidArgumentError("Invalid guarded command or explicit cleanup timing");
  for (const auto& argument : command)
    if (argument.find('\0') != std::string::npos)
      return absl::InvalidArgumentError("Command contains NUL");
  // Check durable authority before issuing any new helper permit. Existing
  // permits remain supervised; publication checks authority again at commit.
  auto authority = Completion(game);
  if (!authority.ok())
    return authority.status();
  std::lock_guard<std::mutex> lock(authorizations_mutex);
  const auto admission = local_admission(token);
  if (!admission.ok())
    return admission.status();
  const auto allowed = authorizations.find(key(game));
  if (!(*admission)->supervised || allowed == authorizations.end() || allowed->second != token)
    return absl::FailedPreconditionError("Guarded command does not belong to this game admission");
  const auto nonce = NewToken();
  if (!nonce.ok())
    return nonce.status();
  auto proof = std::make_shared<CommandProof>();
  proof->path = game_storage::StateDirectory(game) / (".game-operation-proof-" + *nonce);
  proof->header = process_guard::ReceiptHeader(token, *nonce);
  proof->descriptor = ::open(proof->path.c_str(), O_CREAT | O_EXCL | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (proof->descriptor < 0)
    return io("Cannot create guarded command permit");
  const std::string contents = proof->header + "0P";
  if (::write(proof->descriptor, contents.data(), contents.size()) != static_cast<ssize_t>(contents.size()) ||
      ::fsync(proof->descriptor) != 0) {
    const auto failed = io("Cannot persist guarded command permit");
    ::unlink(proof->path.c_str());
    return failed;
  }
  if (!command_game.empty() && key(command_game) != key(game)) {
    proof->command_game = key(command_game);
    auto workspace = Lock::Acquire(proof->command_game, false);
    if (!workspace.ok()) {
      ::unlink(proof->path.c_str());
      return workspace.status();
    }
    auto owner = LocalOwner("pipeline", *nonce, *nonce);
    const auto claimed = (*workspace)->Claim(owner);
    if (!claimed.ok()) {
      ::unlink(proof->path.c_str());
      return claimed;
    }
    proof->command_owner = std::move(owner);
  }
  (*admission)->commands.emplace(*nonce, proof);
  SupervisedCommand result{
      *nonce,
      {"--receipt",
       proof->path.string(),
       "--token",
       token,
       "--nonce",
       *nonce,
       "--parent-pid",
       std::to_string(::getpid()),
       "--grace-ms",
       std::to_string(grace_ms),
       "--poll-ms",
       std::to_string(poll_ms),
       "--"},
      proof->command_game,
      proof->command_owner ? proof->command_owner->token : std::string()};
  result.arguments.insert(result.arguments.end(), command.begin(), command.end());
  return result;
}

absl::Status SupervisedCommandStarted(const std::string& token, const std::string& id, pid_t guard) {
  std::lock_guard<std::mutex> lock(authorizations_mutex);
  const auto proof = command_proof(token, id);
  if (!proof.ok())
    return proof.status();
  (*proof)->launched = true;
  (*proof)->guard = guard > 0 ? guard : 0;
  return absl::OkStatus();
}

absl::Status SupervisedCommandFinished(const std::string& token, const std::string& id) {
  std::lock_guard<std::mutex> lock(authorizations_mutex);
  const auto proof = command_proof(token, id);
  if (!proof.ok())
    return proof.status();
  (*proof)->exited = true;
  (*proof)->guard = 0;
  return absl::OkStatus();
}

absl::StatusOr<bool> SupervisedCommandStopped(const std::string& token, const std::string& id) {
  std::lock_guard<std::mutex> lock(authorizations_mutex);
  const auto proof = command_proof(token, id);
  if (!proof.ok())
    return proof.status();
  const auto state = proof_state(**proof);
  if (!state.ok())
    return state.status();
  if (*state == 'F')
    return absl::FailedPreconditionError("Process guard could not prove cleanup; game stays reserved");
  return *state == 'C';
}

absl::StatusOr<bool> SupervisedCommandPaused(const std::string& token, const std::string& id) {
  std::lock_guard<std::mutex> lock(authorizations_mutex);
  const auto proof = command_proof(token, id);
  if (!proof.ok())
    return proof.status();
  const auto state = proof_state(**proof);
  if (!state.ok())
    return state.status();
  if (*state == 'F')
    return absl::FailedPreconditionError("Process guard could not prove cleanup; game stays reserved");
  return *state == 'S';
}

absl::Status CancelUnlaunchedSupervisedCommand(const std::string& token, const std::string& id) {
  std::lock_guard<std::mutex> lock(authorizations_mutex);
  const auto proof = command_proof(token, id);
  if (!proof.ok())
    return proof.status();
  // Keep completion queryable until the outer admission retires. Qt's error
  // handlers can ask again after the FailedToStart callback has returned.
  return retire_unlaunched_command(**proof);
}

absl::Status SignalSupervisedCommand(const std::string& token, const std::string& id, int signal) {
  std::lock_guard<std::mutex> lock(authorizations_mutex);
  const auto proof = command_proof(token, id);
  if (proof.ok() && (*proof)->complete)
    return absl::OkStatus();
  return proof.ok() ? request_signal(**proof, signal) : proof.status();
}

absl::StatusOr<bool> LocalChildrenStopped(const std::string& token) {
  std::lock_guard<std::mutex> lock(authorizations_mutex);
  const auto admission = local_admission(token);
  if (!admission.ok())
    return admission.status();
  if (process_guard::Enabled())
    return process_guard::Reap();
  if (!(*admission)->supervised)
    return absl::FailedPreconditionError("No kernel-backed local child scope is available; game stays reserved");
  bool complete = true;
  for (const auto& [id, proof] : (*admission)->commands) {
    const auto state = proof_state(*proof);
    if (!state.ok())
      return state.status();
    if (*state == 'F')
      return absl::FailedPreconditionError("Process guard could not prove cleanup; game stays reserved");
    complete &= *state == 'C';
  }
  return complete;
}

absl::Status SignalLocalChildren(const std::string& token, int signal) {
  std::lock_guard<std::mutex> lock(authorizations_mutex);
  const auto admission = local_admission(token);
  if (!admission.ok())
    return admission.status();
  if (process_guard::Enabled())
    return process_guard::Signal(signal);
  if (!(*admission)->supervised)
    return absl::FailedPreconditionError("No exact local child scope is available");
  for (const auto& [id, proof] : (*admission)->commands) {
    if (proof->complete)
      continue;
    const auto status = request_signal(*proof, signal);
    if (!status.ok())
      return status;
  }
  return absl::OkStatus();
}

absl::Status ReleaseLocal(
    const std::filesystem::path& game,
    const std::string& token,
    bool cleanup_complete,
    bool wait,
    bool* stopped_by_owner) {
  if (!cleanup_complete)
    return absl::FailedPreconditionError("Local cleanup is incomplete");
  // The watch's thread is gone before the owner record it reads is retired.
  StopCancellationWatch();
  auto stopped = LocalChildrenStopped(token);
  if (!stopped.ok())
    return stopped.status();
  if (!*stopped)
    return absl::FailedPreconditionError("Local helpers remain alive; game stays reserved");
  auto lock = Lock::Acquire(game, wait);
  if (!lock.ok())
    return lock.status();
  auto owner = (*lock)->Read();
  if (!owner.ok())
    return owner.status();
  const auto abandoned = (*lock)->Revoked(token);
  if (!abandoned.ok())
    return abandoned.status();
  if ((!*owner || (**owner).token != token) && !*abandoned)
    return absl::AbortedError("Local game owner changed");
  // Explicit recovery may have admitted a successor. Retire only our proven
  // local scope; never remove that successor's claim.
  auto result =
      *owner && (**owner).token == token ? (*lock)->Release(token, (**owner).revision, true) : absl::OkStatus();
  if (result.ok()) {
    {
      std::lock_guard<std::mutex> guard(authorizations_mutex);
      const auto found = local_admissions.find(token);
      if (found != local_admissions.end())
        for (const auto& [id, proof] : found->second.commands)
          ::unlink(proof->path.c_str());
    }
    ForgetAuthorization(game, token);
    if (stopped_by_owner)
      *stopped_by_owner = *abandoned || (*owner && (**owner).cancel_requested);
  }
  return result;
}
} // namespace hm::game_operation
