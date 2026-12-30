#include "hstream/src/libs/common/RuntimeConsole.h"

#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// The five calls a record goes out through, as the linker hands them on.
extern "C" void __real_flockfile(std::FILE* stream);
extern "C" void __real_funlockfile(std::FILE* stream);
extern "C" int __real_fputs(const char* text, std::FILE* stream);
extern "C" int __real_fputc(int character, std::FILE* stream);
extern "C" int __real_fflush(std::FILE* stream);

namespace {

const char kTiming[] = "HSTREAM_TIMING scope=calibration step=feature-match ms=378.3 detail=pair 3";

// A pin of how the helper writes a record. `flockfile`, `funlockfile`,
// `fputs`, `fputc` and `fflush` are wrapped at link time (BUILD.bazel). While
// a record is watched every such call is noted in order with its stream, and
// at each write and flush a second thread tries both streams' locks.
// - The calls are exactly the helper's and no lock could be taken: the record
//   went out with both streams locked from its first byte to the flush after
//   its last. Nothing in that depends on when a thread runs.
// - The calls are exactly the helper's and a lock could be taken: the case
//   says so, with the call and its place among them.
// - Any other calls: the case fails and says only that the writer's form is
//   not the one it pins. It judges no other form, right or wrong.
// What the pin does not see: a write that goes through none of the wrapped
// functions is neither noted nor asked (`fwrite`, `putc`, `puts`, `printf`,
// an iostream, and a `fputs` of a string literal, which the compiler may turn
// into `fwrite`); an unlock reached through the C library's internal names or
// through a symbol looked up at run time is not seen; and on a stream set to
// locking by the caller (`__fsetlocking`) the locks are held and keep out a
// writer that takes the lock itself, and no other. A write of the first kind
// adds bytes: records_are_framed refuses them in either form of the record,
// and lines_are_whole in the caller's form.
struct Pin {
  const char* record = nullptr; // the text watched; nothing is noted without one
  std::vector<std::string> calls;
  std::string taken; // the first write or flush at which a lock could be taken: the stream, the call and its place
};
Pin pin;

// The helper's calls for a record that has no line end of its own.
const std::vector<std::string> kHelperCalls = {
    "flockfile(stderr)",
    "flockfile(stdout)",
    "fflush(stderr)",
    "fflush(stdout)",
    "fputc(stdout, line end)",
    "fputs(stdout, the record)",
    "fputc(stdout, line end)",
    "fflush(stdout)",
    "funlockfile(stdout)",
    "funlockfile(stderr)"};

const char* name_of(std::FILE* stream) {
  return stream == stdout ? "stdout" : stream == stderr ? "stderr" : stream ? "another stream" : "all streams";
}

bool another_thread_can_lock(std::FILE* stream) {
  bool taken = false;
  std::thread([&] {
    if (::ftrylockfile(stream) == 0) {
      taken = true;
      __real_funlockfile(stream);
    }
  }).join();
  return taken;
}

void note(const std::string& call, bool ask) {
  pin.calls.push_back(call);
  if (!ask || !pin.taken.empty())
    return;
  // Both are asked: one answer must not hide the other.
  const bool out = another_thread_can_lock(stdout), error = another_thread_can_lock(stderr);
  if (!out && !error)
    return;
  // A flush of stdout is pinned twice and, in the caller's ten calls, so is its line end: the place tells them apart.
  const std::string place = " at call " + std::to_string(pin.calls.size()) + " of the pinned sequence, " + call;
  pin.taken = (out && error ? "stdout and stderr" : out ? "stdout" : "stderr") + place;
}

std::string in_a_row(const std::vector<std::string>& calls) {
  std::string row;
  for (const auto& call : calls)
    row += (row.empty() ? "" : ", ") + call;
  // A writer in a shared object is out of the wraps' reach, which is why the test is linked statically.
  return row.empty() ? "none of the wrapped calls, which is also what a test not linked statically with its wraps sees"
                     : row;
}

bool written_as_pinned(const Pin& seen, const std::vector<std::string>& expected) {
  if (seen.calls != expected) {
    std::cerr << "The record's writer has another form than the one this case pins, and the case judges no other. "
                 "Whoever changes the form checks that both streams stay locked from the record's first byte to "
                 "the flush after its last, and updates the pin.\n  pinned: "
              << in_a_row(expected) << "\n  seen:   " << in_a_row(seen.calls) << "\n";
    return false;
  }
  if (!seen.taken.empty()) {
    std::cerr << "A record was written while another thread could take " << seen.taken << "\n";
    return false;
  }
  return true;
}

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

bool read_all(int descriptor, std::string* text) {
  char buffer[4096];
  for (;;) {
    const ssize_t count = ::read(descriptor, buffer, sizeof(buffer));
    if (count > 0)
      text->append(buffer, static_cast<size_t>(count));
    else if (count == 0)
      return true;
    else if (errno != EINTR)
      return false;
  }
}

// What a child process wrote to its two streams: both on one pipe, as a
// runner's are, or stderr on a pipe of its own when `error` is given. The
// separate pipes hold a few lines only, so one is read after the other.
bool captured_from(void (*child_body)(), std::string* captured, std::string* error = nullptr) {
  int output[2], errors[2] = {-1, -1};
  if (::pipe(output) != 0 || (error && ::pipe(errors) != 0))
    return false;
  const pid_t child = ::fork();
  if (child < 0)
    return false;
  if (child == 0) {
    ::close(output[0]);
    if (error)
      ::close(errors[0]);
    if (::dup2(output[1], STDOUT_FILENO) < 0 || ::dup2(error ? errors[1] : output[1], STDERR_FILENO) < 0)
      ::_exit(2);
    ::close(output[1]);
    if (error)
      ::close(errors[1]);
    child_body();
    std::fflush(nullptr);
    ::_exit(0);
  }
  ::close(output[1]);
  if (error)
    ::close(errors[1]);
  bool read = read_all(output[0], captured);
  ::close(output[0]);
  if (error) {
    read = read_all(errors[0], error) && read;
    ::close(errors[0]);
  }
  int status = 0;
  return ::waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0 && read;
}

// Writes when its thread's storage is taken down. A thread that makes one
// before its first write to a stream has it destroyed after the text the
// stream buffer held for that thread.
struct LateWriter {
  ~LateWriter() {
    std::cout << "out, after the thread's text\n";
    std::clog << "log, after the thread's text\n";
  }
};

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
      // A piece that holds line ends: the finished lines go, the rest waits.
      std::cerr << "one\ntwo\nthree" << RecordFromAnotherThread() << " ends\n";
      // A finished std::cout line is in the log when its statement returns,
      // although stdout is a pipe here and stdio would keep it in a block.
      std::cout << "a finished line on stdout\n";
      std::fputs("then a line on stderr\n", stderr);
      // So is text that a flush is asked for.
      std::cout << "flushed text" << std::flush;
      std::fputs("|then stderr\n", stderr);
      // A second object does nothing, when it is made and when it ends.
      { const hm::WholeLineStreams second; }
      std::cerr << "after a second object: " << RecordFromAnotherThread() << "still whole" << std::endl;
      // What a thread left on stdout is flushed when the thread ends.
      std::thread([] { std::cout << "stdout text left by a thread|"; }).join();
      std::fputs("then stderr once more\n", stderr);
      // This thread's unfinished text is written when the object ends.
      std::cerr << "left at the object's end";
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
  expected += std::string("one\ntwo\n\n") + kTiming + "\nthree ends\n";
  expected += "a finished line on stdout\nthen a line on stderr\nflushed text|then stderr\n";
  expected += std::string("\n") + kTiming + "\nafter a second object: still whole\n";
  expected += "stdout text left by a thread|then stderr once more\nleft at the object's end";
  if (whole != expected) {
    std::cerr << "A line written in pieces did not reach the log whole:\n" << whole;
    return 1;
  }
  // Each stream's text reaches its own C stream, also what a thread leaves
  // when it ends and what is written after that; all three are put back.
  std::string out, error;
  const auto routed = [] {
    std::streambuf* const before[] = {std::cout.rdbuf(), std::cerr.rdbuf(), std::clog.rdbuf()};
    {
      const hm::WholeLineStreams streams;
      std::cout << "out " << 1 << '\n';
      std::cerr << "error " << 2 << '\n';
      std::clog << "log " << 3 << '\n';
      std::thread([] {
        thread_local LateWriter late;
        (void)late;
        std::cout << "out, thread end|";
        std::cerr << "error, thread end|";
      }).join();
    }
    if (std::cout.rdbuf() != before[0] || std::cerr.rdbuf() != before[1] || std::clog.rdbuf() != before[2])
      ::_exit(3);
  };
  if (!captured_from(routed, &out, &error))
    return 1;
  if (out != "out 1\nout, thread end|out, after the thread's text\n" ||
      error != "error 2\nlog 3\nerror, thread end|log, after the thread's text\n") {
    std::cerr << "A stream's text did not reach its own C stream:\nstdout:\n" << out << "\nstderr:\n" << error;
    return 1;
  }
  return 0;
}

// What keeps another writer's text out of a record, held without a race: the
// pin above. The records written beside other writers below, and in the web
// job's test, can lose that only by timing.
int a_record_is_written_as_pinned() {
  // As a caller passes a record, and as the GLib handler receives one, with
  // its line end, which the helper then does not add.
  const std::string with_end = std::string(kTiming) + "\n";
  for (const bool handler : {false, true}) {
    pin = Pin{};
    pin.record = handler ? with_end.c_str() : kTiming;
    if (handler)
      hm::WriteRuntimeConsole(with_end.c_str());
    else
      hm::WriteRuntimeRecord(kTiming);
    Pin seen;
    std::swap(seen, pin);
    std::vector<std::string> expected = kHelperCalls;
    if (handler)
      expected.erase(expected.begin() + 6);
    if (!written_as_pinned(seen, expected))
      return 1;
  }
  return 0;
}

} // namespace

extern "C" void __wrap_flockfile(std::FILE* stream) {
  if (pin.record)
    note(std::string("flockfile(") + name_of(stream) + ")", false);
  __real_flockfile(stream);
}
extern "C" void __wrap_funlockfile(std::FILE* stream) {
  if (pin.record)
    note(std::string("funlockfile(") + name_of(stream) + ")", false);
  __real_funlockfile(stream);
}
extern "C" int __wrap_fputs(const char* text, std::FILE* stream) {
  if (pin.record)
    note(
        std::string("fputs(") + name_of(stream) +
            (std::strcmp(text, pin.record) == 0 ? ", the record)" : ", other text)"),
        true);
  return __real_fputs(text, stream);
}
extern "C" int __wrap_fputc(int character, std::FILE* stream) {
  if (pin.record)
    note(std::string("fputc(") + name_of(stream) + (character == '\n' ? ", line end)" : ", another character)"), true);
  return __real_fputc(character, stream);
}
extern "C" int __wrap_fflush(std::FILE* stream) {
  if (pin.record)
    note(std::string("fflush(") + name_of(stream) + ")", true);
  return __real_fflush(stream);
}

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
  // The forking cases run before the pin's threads: under user-mode emulation a child forked after a join can hang.
  if (const int failed = records_are_framed())
    return failed;
  if (const int failed = lines_are_whole())
    return failed;
  return a_record_is_written_as_pinned();
}
