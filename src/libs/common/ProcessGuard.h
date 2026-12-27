#pragma once

#include <sys/types.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

namespace hm::process_guard {
// Dedicated process only. Reaping consumes all of this process's child statuses.
absl::Status Enable();
bool Enabled();
// An expired deadline permits one nonretrying proof read, never another signal.
using Deadline = std::chrono::steady_clock::time_point;
absl::StatusOr<bool> Reap(Deadline deadline = Deadline::max());
absl::Status Signal(int number, Deadline deadline = Deadline::max());
absl::Status Retire(int64_t grace_ms, int64_t poll_ms);

std::string ReceiptHeader(const std::string& token, const std::string& nonce);
absl::StatusOr<char> ReadReceipt(int descriptor, const std::filesystem::path& path, const std::string& header);
// SIGSTOP/SIGCONT affect the worker group only; the guard remains responsive.
// The request is a byte in the receipt, which the guard reads once per poll
// interval; Wake() below makes it read now.
absl::Status RequestSignal(int descriptor, const std::filesystem::path& path, const std::string& header, int number);
// Ends the sleep of a guard between two readings of its receipt, so that a
// request just written is acted on at once. `guard` is the process the caller
// launched the guard as. Nothing is sent unless that process is the caller's
// own child, not yet reaped and still running: a guard somebody else launched,
// one that has exited, or a number that has passed to a process that is not the
// caller's child, is left alone and the request waits for the next reading as
// before. The wake is a
// SIGCHLD, which the guard already sleeps on and every other program ignores
// unless it asked for it.
void Wake(pid_t guard);

// The command inherits stdin/stdout/stderr unchanged. Completion is recorded
// only after the root and every adopted descendant have exited and been reaped.
absl::StatusOr<int> Run(
    const std::filesystem::path& receipt,
    const std::string& token,
    const std::string& nonce,
    int64_t parent_pid,
    int64_t grace_ms,
    int64_t poll_ms,
    const std::vector<std::string>& command,
    int executable_descriptor = -1);
} // namespace hm::process_guard
