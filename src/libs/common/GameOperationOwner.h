#pragma once

#include <sys/types.h>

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

namespace hm::game_operation {

// This is a durable admission claim, not a process-liveness assertion. In
// particular, a different host cannot retire it by inspecting its local /proc.
struct Owner {
  std::string kind;
  std::string id;
  std::string token;
  std::string host;
  std::string boot_id;
  std::string workflow_directory;
  int64_t process_id{0};
  uint64_t revision{0};
  bool cancel_requested{false};
  int64_t started_unix_ms{0};
  uint64_t process_start_ticks{0};
};

// How a request for a lock that is made without waiting goes on asking while
// somebody else holds the lock. Refused, the request is made again on the
// file it already has open, every few milliseconds, until the refusals have
// lasted `patience` in all or `cancelled`, asked after each refusal, answers
// yes. `refused` is the time spent so, over every request that was handed
// this Asking: the time a caller spends between its requests does not count.
// A request that is handed none is made once.
struct Asking {
  std::chrono::steady_clock::duration patience{};
  std::function<bool()> cancelled;
  std::chrono::steady_clock::duration refused{};
};
// For a request that was just refused because its lock is held: whether to
// make it again. `since` is when the request was first made, or when this was
// last asked about it; the time since then is counted as refused. A yes has
// waited a few milliseconds.
bool AskAgain(Asking* asking, std::chrono::steady_clock::time_point* since);

// Acquire before reading/writing mutable game state. Keep this lock until that
// transaction commits. Durable operations release the lock after Claim and keep
// the owner record until their supervisor proves all work and cleanup stopped.
class Lock final {
 public:
  ~Lock();
  Lock(const Lock&) = delete;
  Lock& operator=(const Lock&) = delete;
  // Without waiting, the request is made once, or asked again as `asking` says.
  static absl::StatusOr<std::unique_ptr<Lock>> Acquire(
      const std::filesystem::path& game,
      bool wait = true,
      Asking* asking = nullptr);
  // Advisory snapshots and ownership observers share admission. A writer still
  // excludes them, and only an exclusive holder can change the owner record.
  static absl::StatusOr<std::unique_ptr<const Lock>> TryAcquireRead(const std::filesystem::path& game);
  // Whether the open directory `state` is the private state directory this
  // admission was taken on. Admission is taken by path, and so is whatever a
  // caller opens afterwards; a caller about to change that state through its
  // own descriptor uses this to prove a game swapped in at the path in between
  // is not changed under another game's admission.
  absl::StatusOr<bool> Guards(int state) const;
  // Whether the open file `descriptor` is this admission's own lock file under
  // another name. A caller about to take a second lock while holding this one
  // must not wait on the file it already has locked: a restored backup can
  // hard-link identical files, and lock files are all empty.
  absl::StatusOr<bool> LockedOn(int descriptor) const;
  absl::StatusOr<std::optional<Owner>> Read() const;
  absl::Status Authorize(const std::string& token) const;
  absl::StatusOr<bool> Revoked(const std::string& token) const;
  absl::Status Claim(Owner& owner);
  absl::Status Handoff(Owner& successor, const std::string& expected_token, uint64_t expected_revision);
  absl::Status RequestCancel(const std::string& token, uint64_t expected_revision);
  // The caller is the owning supervisor and must already have exact shutdown
  // and cleanup proof. A false proof and stale token/revision always fail.
  absl::Status Release(const std::string& token, uint64_t expected_revision, bool stopped_and_clean);
  // Explicit operator abandonment is distinct from verified shutdown. Preserve
  // an audit/tombstone before releasing; never delete outputs or claim success.
  absl::Status Recover(const std::string& token, uint64_t expected_revision, bool force, const std::string& reason);

 private:
  static absl::StatusOr<std::unique_ptr<Lock>> AcquireWithFlags(
      const std::filesystem::path& game,
      int flock_flags,
      Asking* asking = nullptr);
  Lock(int directory, int descriptor) : directory_(directory), descriptor_(descriptor) {}
  absl::Status Write(const Owner& owner) const;
  int directory_{-1};
  int descriptor_{-1};
};

absl::StatusOr<std::optional<Owner>> Inspect(const std::filesystem::path& game);
struct RecoveryInfo {
  std::optional<Owner> owner;
  int64_t updated_unix_ms{0};
  bool local_host{false};
  bool verified_reboot{false};
  bool process_matches{false};
  std::string process_state;
  std::string executable;
  std::string explanation;
};
// Read-only observations. A missing PID or an old timestamp is never proof.
absl::StatusOr<RecoveryInfo> InspectRecovery(const std::filesystem::path& game);
absl::StatusOr<std::unique_ptr<Lock>> Mutation(
    const std::filesystem::path& game,
    bool wait = true,
    Asking* asking = nullptr);
// Hold through publication and destructive completion cleanup. Cancellation
// permits ordinary cleanup mutations, but must never authorize successful output.
absl::StatusOr<std::unique_ptr<Lock>> Completion(const std::filesystem::path& game, bool wait = true);
absl::StatusOr<std::string> NewToken();
Owner LocalOwner(const std::string& kind, const std::string& id, const std::string& token);

// Process-local authorization is registered only after admission. Children
// receive the exact game/token through HSTREAM_GAME_OPERATION_GAME/TOKEN.
void RegisterAuthorization(const std::filesystem::path& game, const std::string& token);
void ForgetAuthorization(const std::filesystem::path& game, const std::string& token);
std::string Authorization(const std::filesystem::path& game);
// Poll from existing control timers, never for each video frame. Unavailable
// observations do not imply cancellation. Revoked/replaced owners do.
bool CancellationRequested();
bool CancellationRequested(const std::filesystem::path& game, const std::string& token);
// How many times CancellationRequested() was called without arguments through
// this copy of the library, a watch's looks among them: for a test of when a
// look is made. The program's copy is the one whose looks a pipeline counts.
uint64_t CancellationLooks();

// The same look, made off the caller's thread. Each look opens the game's
// private state, takes the shared admission and reads the owner record:
// about a dozen file calls, most of which wait on the game's file system,
// and a thread that must not wait (one that sends every frame's metadata to
// a page) cannot make them. While a watch runs, one thread of this library
// calls CancellationRequested() every `period`, counted from the start of
// one look to the start of the next: a look that takes longer is followed at
// once by the next and never by two. `observed` is called once, on that
// thread, when a look first answers that an owner stopped or replaced this
// process's authorization. It must not call back into this library, except
// to stop the watch: that call returns at once, and the watch ends with the
// look that observed.
//
// The watch starts a thread only while this copy of the library has an
// authorization to watch, one registered through it or one that the process
// inherited. It is stopped, and its thread waited for, by
// StopCancellationWatch, by ForgetAuthorization, whichever authorization is
// forgotten, and by ReleaseLocal, also one that then refuses, before they
// retire anything a look reads. Nothing but StartCancellationWatch starts it
// again: until then CancellationObserved() is the caller's own look. A process
// that forks without exec while a watch runs leaves the child without the
// thread.
//
// A look holds the shared admission while it waits on the file system. An
// exclusive admission taken through this copy of the library (Lock::Acquire,
// Mutation, Completion) takes that shared admission away instead of waiting
// for the look, and the look whose admission was taken answers nothing, as a
// busy admission does. While this copy is taking an exclusive admission the
// watch asks for no shared one. Under one that it already holds the watch
// does ask, every period, and the lock refuses it. Each request is one flock
// call under a mutex that an exclusive admission takes while it is taken and
// every admission when it is released: a thread that begins or ends a
// transaction can wait for that one call to return.
//
// All of that is the state of one copy of this library, and a process can
// hold several: each of the pipeline's plugins that uses the library links
// its own, and the program exports none of its own to them. An exclusive
// admission taken through another copy takes nothing away and holds no look
// back. It meets a look as another process's admission would: the waiting
// form waits until the look ends, at most one look, and the non-waiting form
// is refused as busy. So run a watch only for as long as its looks are
// wanted. The pipeline runs one while a stage's loop runs and at no other
// time.
void StartCancellationWatch(
    std::function<void()> observed = {},
    std::chrono::milliseconds period = std::chrono::milliseconds(400));
void StopCancellationWatch();
// Whether a look of the watch has answered that this process's authorization
// was stopped or replaced, since the watch was last started. It reads what
// the watch's thread found and makes no file call. While the watch has no
// thread (none was started, this copy had no authorization when one was, or
// it has been stopped) this is CancellationRequested(): the caller looks
// itself, so that a stop is never missed for want of a thread.
bool CancellationObserved();

// Dedicated CLI processes call this before launching any child. At retirement,
// the caller must have stopped its own launchers and child-status consumers.
// This enables subreaping and permits reaping every child until kernel ECHILD.
// Never use it in a shared Qt process: use per-command guards below instead.
absl::Status EnableIsolatedChildProof();
absl::Status RetireIsolatedChildren(int64_t grace_ms, int64_t poll_ms);

// The UI fences new launches and routes every operation-owned command through
// a guard. A registered authorization alone never proves descendant shutdown.
absl::Status EnableSupervisedChildProof(const std::string& token);
struct SupervisedCommand {
  std::string id;
  std::vector<std::string> arguments;
  // A command may operate on a private candidate instead of the recording
  // that owns the outer operation. Its admission retires with this receipt.
  std::filesystem::path command_game;
  std::string command_token;
};
absl::StatusOr<SupervisedCommand> PrepareSupervisedCommand(
    const std::filesystem::path& game,
    const std::string& token,
    int64_t grace_ms,
    int64_t poll_ms,
    const std::vector<std::string>& command,
    const std::filesystem::path& command_game = {});
// `guard` is the process the launcher started the guard as, when it is the launcher's own child: a request
// then wakes the guard instead of waiting for its next reading of the receipt (process_guard::Wake). The
// number is forgotten when the exit is recorded.
absl::Status SupervisedCommandStarted(const std::string& token, const std::string& id, pid_t guard = 0);
absl::Status SupervisedCommandFinished(const std::string& token, const std::string& id);
absl::StatusOr<bool> SupervisedCommandStopped(const std::string& token, const std::string& id);
absl::StatusOr<bool> SupervisedCommandPaused(const std::string& token, const std::string& id);
// Only QProcess::FailedToStart (or an explicitly abandoned, never-started
// command) may cancel a permit. A launched/crashed guard requires its receipt.
absl::Status CancelUnlaunchedSupervisedCommand(const std::string& token, const std::string& id);
// SIGKILL requests kill descendants, while preserving the guard and its proof.
absl::Status SignalSupervisedCommand(const std::string& token, const std::string& id, int signal);

// Proof is kernel ECHILD in a dedicated scope, or the exact guard receipts.
// Process snapshots are never shutdown authority. Missing proof stays reserved.
absl::StatusOr<bool> LocalChildrenStopped(const std::string& token);
absl::Status SignalLocalChildren(const std::string& token, int signal);
// On successful release, stopped_by_owner reports cancellation or revocation
// observed under the same exclusive lock that retires this token.
absl::Status ReleaseLocal(
    const std::filesystem::path& game,
    const std::string& token,
    bool cleanup_complete,
    bool wait = true,
    bool* stopped_by_owner = nullptr);

} // namespace hm::game_operation
