#include "hstream/src/libs/common/RuntimeConsole.h"

#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

namespace {

const char kTiming[] = "HSTREAM_TIMING scope=calibration step=feature-match ms=378.3 detail=pair 3";

// A piece of a line that has another thread write a record before the next
// piece is inserted. A match worker's timing lands in the runner's line this
// way; here the line is held where the test wants the record.
struct RecordFromAnotherThread {};
std::ostream& operator<<(std::ostream& out, RecordFromAnotherThread) {
  std::thread([] { hm::WriteRuntimeRecord(kTiming); }).join();
  return out;
}

// The lines the calibration failure analysis keeps by name or for the status
// they carry, each written in the pieces of the runner's own statement.
const char* const kLines[] = {
    "Skipping stitching calibration frame pair 3/4: NOT_FOUND: AKAZE produced no usable M-LDB descriptors",
    "Rejected calibrated MAGSAC hypothesis 2 with 7/40 inliers: FAILED_PRECONDITION: too few inliers",
    "Trying stitching calibration frame pair 1/4 with 120 selected control points",
    "OpenCV mapping backend opencv-magsac generated 5760x1080 canvas with 96 fitted control points",
    "HSTREAM_ONNX_FALLBACK provider=cpu reason=cuda-out-of-memory model=detector.onnx",
    "IMU synchronization unavailable: FAILED_PRECONDITION: no samples; falling back to audio",
};

void write_skipped_pair() {
  std::cerr << "Skipping stitching calibration frame pair " << 3 << "/" << 4 << ": " << RecordFromAnotherThread()
            << "NOT_FOUND: AKAZE produced no usable M-LDB descriptors" << std::endl;
}

void write_lines_in_pieces() {
  const RecordFromAnotherThread record;
  write_skipped_pair();
  std::cerr << "Rejected calibrated MAGSAC hypothesis " << 2 << " with " << 7 << record << "/" << 40
            << " inliers: FAILED_PRECONDITION: too few inliers" << '\n';
  std::cerr << "Trying " << record << "stitching calibration frame pair 1/4" << " with " << 120
            << " selected control points" << std::endl;
  std::cout << "OpenCV mapping backend " << "opencv-magsac" << " generated " << record << 5760 << "x" << 1080
            << " canvas with " << 96 << " fitted control points" << std::endl;
  std::clog << "HSTREAM_ONNX_FALLBACK provider=cpu reason=cuda-out-of-memory model=" << record << "detector.onnx"
            << '\n';
  std::cerr << "IMU synchronization unavailable: " << record << "FAILED_PRECONDITION: no samples"
            << "; falling back to audio" << std::endl;
}

// What a child process wrote to its two streams, both on one pipe as a
// runner's are.
bool captured_from(void (*child_body)(), std::string* captured) {
  int output[2];
  if (::pipe(output) != 0)
    return false;
  const pid_t child = ::fork();
  if (child < 0)
    return false;
  if (child == 0) {
    ::close(output[0]);
    if (::dup2(output[1], STDOUT_FILENO) < 0 || ::dup2(output[1], STDERR_FILENO) < 0)
      ::_exit(2);
    ::close(output[1]);
    child_body();
    std::fflush(nullptr);
    ::_exit(0);
  }
  ::close(output[1]);
  char buffer[4096];
  for (;;) {
    const ssize_t count = ::read(output[0], buffer, sizeof(buffer));
    if (count > 0)
      captured->append(buffer, static_cast<size_t>(count));
    else if (count == 0)
      break;
    else if (errno != EINTR)
      return false;
  }
  ::close(output[0]);
  int status = 0;
  return ::waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

int lines_are_whole() {
  // Without the buffer the record cuts the line, as it did in a live run.
  std::string cut;
  if (!captured_from(write_skipped_pair, &cut))
    return 1;
  const std::string expected_cut = std::string("Skipping stitching calibration frame pair 3/4: \n") + kTiming +
      "\nNOT_FOUND: AKAZE produced no usable M-LDB descriptors\n";
  if (cut != expected_cut) {
    std::cerr << "A record written inside a line no longer cuts it without the whole-line streams:\n" << cut;
    return 1;
  }
  std::string whole;
  const auto with_streams = [] {
    std::streambuf* const before = std::cerr.rdbuf();
    {
      const hm::WholeLineStreams streams;
      write_lines_in_pieces();
      // A flush writes what there is, so a record can still follow it.
      std::cerr << "flushed before its end" << std::flush;
      hm::WriteRuntimeRecord("HSTREAM_MARK flushed");
      std::cerr << " and ended" << std::endl;
      // A thread that ends leaves nothing behind.
      std::thread([] { std::cerr << "left by a thread that ended"; }).join();
      hm::WriteRuntimeRecord("HSTREAM_MARK thread");
    }
    if (std::cerr.rdbuf() != before || !(std::cerr.flags() & std::ios_base::unitbuf))
      ::_exit(3);
  };
  if (!captured_from(with_streams, &whole))
    return 1;
  std::string expected;
  for (const char* line : kLines)
    expected += std::string("\n") + kTiming + "\n" + line + "\n";
  expected +=
      "flushed before its end\nHSTREAM_MARK flushed\n and ended\n"
      "left by a thread that ended\nHSTREAM_MARK thread\n";
  if (whole != expected) {
    std::cerr << "A line written in pieces did not reach the log whole:\n" << whole;
    return 1;
  }
  return 0;
}

} // namespace

int records_are_framed() {
  int output[2];
  if (::pipe(output) != 0)
    return 1;
  const std::string record = "HSTREAM_PREVIEW_PRESENTATION {\"payload\":\"" + std::string(32768, 'x') + "\"}";
  const pid_t child = ::fork();
  if (child < 0)
    return 1;
  if (child == 0) {
    ::close(output[0]);
    if (::dup2(output[1], STDOUT_FILENO) < 0 || ::dup2(output[1], STDERR_FILENO) < 0)
      ::_exit(2);
    ::close(output[1]);
    hm::WriteRuntimeConsole(nullptr);
    hm::WriteRuntimeRecord(nullptr);
    hm::WriteRuntimeConsole("ordinary-");
    hm::WriteRuntimeConsole("fragment\n");
    std::fputs("unfinished SDK warning: ", stderr);
    hm::WriteRuntimeConsole("HSTREAM_PREVIEW_PRESENTATION {\"version\":1}\n");
    std::fputs("warning continuation\n", stderr);
    // A record of another name is framed the same way, and so is one with no
    // newline of its own.
    std::fputs("another unfinished warning: ", stderr);
    hm::WriteRuntimeRecord("runtime property hmstitcher0 exposure=0.3");
    std::fputs("second continuation\n", stderr);
    std::atomic<bool> stop{false};
    std::thread warnings([&] {
      while (!stop.load()) {
        std::fputs("SDK warning fragment ", stderr);
        std::this_thread::yield();
        std::fputs("continued\n", stderr);
      }
    });
    for (int index = 0; index < 100; ++index)
      hm::WriteRuntimeConsole(record.c_str());
    stop = true;
    warnings.join();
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
  if (captured.find("ordinary-fragment\nunfinished SDK warning: \nHSTREAM_PREVIEW_PRESENTATION "
                    "{\"version\":1}\nwarning continuation\nanother unfinished warning: \n"
                    "runtime property hmstitcher0 exposure=0.3\nsecond continuation\n") != 0) {
    std::cerr << "Protocol record was not separated from fragmented diagnostics\n";
    return 1;
  }
  std::istringstream lines(captured);
  std::string line;
  int records = 0;
  while (std::getline(lines, line)) {
    if (line == record)
      ++records;
  }
  if (records != 100) {
    std::cerr << "Concurrent diagnostics interrupted a protocol record\n";
    return 1;
  }
  return 0;
}

int main() {
  if (const int failed = records_are_framed())
    return failed;
  return lines_are_whole();
}
