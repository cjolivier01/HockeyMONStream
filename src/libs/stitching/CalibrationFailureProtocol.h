#pragma once

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/stitching/CalibrationFailure.h"

namespace hm::stitching::failure {
inline constexpr char kBindingEnvironment[] = "HSTREAM_FAILURE_BINDING";
inline constexpr char kScopePrefix[] = "HSTREAM_FAILURE_SCOPE ";
inline constexpr char kContextPrefix[] = "HSTREAM_FAILURE_CONTEXT ";
inline constexpr std::size_t kMaximumRecordBytes = 4096;
inline constexpr std::size_t kMaximumLineBytes = 65536;
inline constexpr std::size_t kMaximumLogBytes = 16 * 1024 * 1024;
inline constexpr unsigned kMaximumGenerations = 32;
bool HexIdentity(const std::string& value, std::size_t size);
absl::Status ValidateContext(const Context& context);
absl::StatusOr<std::string> ScopeRecord(
    const std::string& binding,
    const std::string& invocation,
    unsigned generation,
    int stage,
    unsigned instances);
absl::StatusOr<std::string> ContextRecord(
    const std::string& binding,
    const std::string& invocation,
    unsigned generation,
    const Context& context);

// One instance per admitted process invocation. Ordinary native stages and
// configuration generations do not reset evidence or solve/restart outcomes.
class Session {
 public:
  explicit Session(std::string binding = {}) : binding_(std::move(binding)) {}
  absl::Status Record(const std::string& line);
  Diagnosis Analyze(const std::string& terminal, const Context* fallback = nullptr, const std::string& stage = {})
      const;
  const Evidence& evidence() const {
    return evidence_;
  }
  const std::string& invocation() const {
    return invocation_;
  }
  const std::string& error() const {
    return error_;
  }
  bool has_context() const {
    return !contexts_.empty();
  }
  // Whether the invocation's own records can say what a failure was a failure
  // of: it printed a context, and no record of it was rejected.
  bool has_verdict() const {
    return has_context() && error_.empty();
  }
  const std::map<std::uint64_t, std::string>& records() const {
    return records_;
  }

 private:
  std::string binding_, invocation_, error_;
  std::uint64_t generation_{};
  Evidence evidence_;
  std::map<std::uint64_t, Context> contexts_;
  std::map<std::uint64_t, std::string> records_;
};

// What an invocation that ended is a failure of, for the two programs that
// present it: the desktop window and the web's diagnosis helper.
// `calibration_unfinished` is the launch owner's own record that the launch
// had a calibration to make and had not finished it when the invocation
// ended: the desktop's pending state, or the web supervisor's launch
// statement less a solve and restart the log shows complete. The analysis
// stands when the invocation has a verdict. An invocation that ends before
// its context, in synchronization or configuration, or whose records were
// rejected, has none, and then the owner's record decides: an unfinished
// calibration is a failed one.
std::string TerminalApplicability(const Session& session, const Diagnosis& diagnosis, bool calibration_unfinished);

// What the same two programs tell the analysis when the process of a calibration that was still owed ended
// and neither it nor its owner named a cause: how the process ended, in one sentence, so that the window and
// the browser cannot word one event twice. `status` is the exit status of a process that exited, or the
// signal that ended one that did not (`signaled`): what QProcess gives the window, and what the web's
// supervisor has of its runner. The analysis keeps the sentence as the reported cause only where the output
// offers nothing better.
std::string EndedBeforeFinished(int status, bool signaled);
} // namespace hm::stitching::failure
