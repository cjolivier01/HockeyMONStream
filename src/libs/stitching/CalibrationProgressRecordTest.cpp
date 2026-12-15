#include "hstream/src/libs/common/StepTiming.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"

#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

// A calibration progress record stays one line when other threads write
// timing records to stdout and unfinished diagnostics to stderr beside it, as
// the thread creating the rink model's session and an SDK do while the
// stitcher's thread reports that the model runs on the CPU.
int main() {
  constexpr int kReporters = 4;
  constexpr int kRecordsEach = 250;
  const std::string message = "GPU memory exhausted; finding the ice surface on CPU (may take longer)";
  const std::string record = "HSTREAM_CALIBRATION stage=rink-mask status=started message=" + message;
  int output[2];
  if (::pipe(output) != 0)
    return 1;
  const pid_t child = ::fork();
  if (child < 0)
    return 1;
  if (child == 0) {
    ::close(output[0]);
    if (::dup2(output[1], STDOUT_FILENO) < 0 || ::dup2(output[1], STDERR_FILENO) < 0)
      ::_exit(2);
    ::close(output[1]);
    std::atomic<bool> stop{false};
    std::vector<std::thread> others;
    for (int timer = 0; timer < 2; ++timer)
      others.emplace_back([&] {
        while (!stop.load())
          hm::ReportStepTiming("calibration", "mask-capture-read", std::chrono::milliseconds(1), "bands=11");
      });
    others.emplace_back([&] {
      while (!stop.load()) {
        std::fputs("SDK warning fragment ", stderr);
        std::this_thread::yield();
        std::fputs("continued\n", stderr);
      }
    });
    std::vector<std::thread> reporters;
    for (int reporter = 0; reporter < kReporters; ++reporter)
      reporters.emplace_back([&] {
        for (int index = 0; index < kRecordsEach; ++index)
          hm::stitching::report_calibration_progress("rink-mask", "started", message);
      });
    for (auto& reporter : reporters)
      reporter.join();
    stop = true;
    for (auto& other : others)
      other.join();
    hm::stitching::report_calibration_progress("rink-mask", "complete");
    ::_exit(0);
  }
  ::close(output[1]);
  std::string captured;
  char buffer[16384];
  for (;;) {
    const ssize_t count = ::read(output[0], buffer, sizeof(buffer));
    if (count > 0)
      captured.append(buffer, static_cast<size_t>(count));
    else if (count == 0)
      break;
    else if (errno != EINTR)
      return 1;
  }
  ::close(output[0]);
  int status = 0;
  if (::waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
    return 1;
  std::istringstream lines(captured);
  std::string line;
  int whole = 0;
  int mentioned = 0;
  bool without_message = false;
  while (std::getline(lines, line)) {
    whole += line == record;
    mentioned += line.find("HSTREAM_CALIBRATION") != std::string::npos;
    without_message |= line == "HSTREAM_CALIBRATION stage=rink-mask status=complete";
  }
  if (whole != kReporters * kRecordsEach || mentioned != whole + 1 || !without_message) {
    std::cerr << "FAIL: " << whole << " of " << kReporters * kRecordsEach << " progress records were whole lines, and "
              << mentioned << " lines carried one\n";
    return 1;
  }
  return 0;
}
