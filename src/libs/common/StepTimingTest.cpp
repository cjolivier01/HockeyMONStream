#include "hstream/src/libs/common/StepTiming.h"

#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <clocale>
#include <iostream>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

bool expect(bool condition, const std::string& message) {
  if (!condition)
    std::cerr << "FAILED: " << message << '\n';
  return condition;
}

} // namespace

int main() {
  // The text a process writes into a log of its own is the record that reaches stdout.
  {
    using namespace std::chrono_literals;
    if (!expect(
            hm::StepTimingRecord("dialog", "leveling-open", 3104560us) ==
                    "HSTREAM_TIMING scope=dialog step=leveling-open ms=3104.6" &&
                hm::StepTimingRecord("dialog", "crop preview", 250ms, "hard\nseam") ==
                    "HSTREAM_TIMING scope=dialog step=crop-preview ms=250.0 detail=hard seam",
            "the record as text"))
      return 1;
  }
  // This process is seconds old at most, and its age grows with the clock.
  using namespace std::chrono_literals;
  const auto age = hm::TimeSinceProcessStart();
  std::this_thread::sleep_for(30ms);
  const auto later = hm::TimeSinceProcessStart();
  if (!expect(age > 0ms && age < 120s, "the age of a process that has just started") ||
      !expect(later - age >= 25ms && later - age < 60s, "the age must advance with the clock"))
    return 1;
  // The text a process writes into a log of its own is the record that reaches stdout.
  if (!expect(
          hm::StepTimingRecord("calibration", "invalidate", 240340us, "manual 14 files") ==
              "HSTREAM_TIMING scope=calibration step=invalidate ms=240.3 detail=manual 14 files",
          "the record as text"))
    return 1;

  int output[2];
  if (::pipe(output) != 0)
    return 1;
  const pid_t child = ::fork();
  if (child < 0)
    return 1;
  if (child == 0) {
    ::close(output[0]);
    if (::dup2(output[1], STDOUT_FILENO) < 0)
      ::_exit(2);
    ::close(output[1]);
    using namespace std::chrono_literals;
    hm::ReportStepTiming("calibration", "tool", 1234567us, "nona");
    hm::ReportStepTiming("calibration stage", "a=b\tc", -5ms, "two\nlines");
    hm::ReportStepTiming("", "", 0ms);
    {
      hm::ScopedStepTimer scoped("calibration", "scoped", "first");
      scoped.set_detail("second detail");
      std::this_thread::sleep_for(20ms);
    }
    {
      hm::ScopedStepTimer stopped("calibration", "stopped");
      stopped.Stop();
      stopped.Stop();
    }
    {
      hm::ScopedStepTimer cancelled("calibration", "cancelled");
      cancelled.Cancel();
    }
    // A comma-decimal locale must not reach the record. en_DK comes with
    // Ubuntu's English language pack. On a host with none of these the case
    // cannot fail, and says so.
    bool comma_locale = false;
    for (const char* name : {"de_DE.UTF-8", "fr_FR.UTF-8", "nl_NL.UTF-8", "de_DE.utf8", "en_DK.UTF-8"})
      if (std::setlocale(LC_ALL, name)) {
        comma_locale = true;
        break;
      }
    if (!comma_locale)
      std::cerr << "note: no comma-decimal locale is installed; the locale case proves nothing here\n";
    hm::ReportStepTiming("locale", "decimal", 1500us);
    std::setlocale(LC_ALL, "C");
    // Records from several threads stay whole lines.
    std::vector<std::thread> workers;
    for (int worker = 0; worker < 8; ++worker)
      workers.emplace_back([worker] {
        for (int index = 0; index < 50; ++index)
          hm::ReportStepTiming("threads", "worker-" + std::to_string(worker), 1ms, std::string(200, 'x'));
      });
    for (auto& worker : workers)
      worker.join();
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

  std::vector<std::string> lines;
  std::istringstream stream(captured);
  for (std::string line; std::getline(stream, line);)
    if (!line.empty())
      lines.push_back(line);
  bool ok = true;
  ok = expect(lines.size() == 6 + 400, "expected six single records and 400 threaded ones") && ok;
  if (lines.size() < 6)
    return 1;
  ok = expect(lines[0] == "HSTREAM_TIMING scope=calibration step=tool ms=1234.6 detail=nona", lines[0]) && ok;
  // Tokens lose spaces, tabs and '='; a negative duration reads as zero; the detail stays on one line.
  ok = expect(lines[1] == "HSTREAM_TIMING scope=calibration-stage step=a-b-c ms=0.0 detail=two lines", lines[1]) && ok;
  ok = expect(lines[2] == "HSTREAM_TIMING scope=unnamed step=unnamed ms=0.0", lines[2]) && ok;
  std::smatch match;
  const std::regex scoped(R"(^HSTREAM_TIMING scope=calibration step=scoped ms=([0-9]+\.[0-9]) detail=second detail$)");
  ok = expect(std::regex_match(lines[3], match, scoped) && std::stod(match[1]) >= 19.0, lines[3]) && ok;
  const std::regex stopped(R"(^HSTREAM_TIMING scope=calibration step=stopped ms=[0-9]+\.[0-9]$)");
  ok = expect(std::regex_match(lines[4], stopped), lines[4]) && ok;
  ok = expect(lines[5] == "HSTREAM_TIMING scope=locale step=decimal ms=1.5", lines[5]) && ok;
  const std::regex threaded(R"(^HSTREAM_TIMING scope=threads step=worker-[0-7] ms=1\.0 detail=x{200}$)");
  for (size_t index = 6; index < lines.size(); ++index)
    ok = expect(std::regex_match(lines[index], threaded), "threaded record " + lines[index]) && ok;
  ok = expect(captured.find("cancelled") == std::string::npos, "a cancelled timer reports nothing") && ok;
  ok = expect(
           captured.find("HSTREAM_CALIBRATION") == std::string::npos, "the record name is not a calibration record") &&
      ok;
  return ok ? 0 : 1;
}
