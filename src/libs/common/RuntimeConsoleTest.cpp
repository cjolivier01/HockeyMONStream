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

// The four calls a record goes out through, as the linker hands them on.
extern "C" int __real_fputs(const char* text, std::FILE* stream);
extern "C" int __real_fputc(int character, std::FILE* stream);
extern "C" int __real_fflush(std::FILE* stream);
extern "C" void __real_funlockfile(std::FILE* stream);

namespace {

const char kTiming[] = "HSTREAM_TIMING scope=calibration step=feature-match ms=378.3 detail=pair 3";

// What is asked of a record on its way to stdout. `fputs`, `fputc`, `fflush`
// and `funlockfile` are wrapped at link time (BUILD.bazel). While a record is
// watched, from its first `fputs` or `fputc` on stdout to the `fflush` of
// stdout that follows its text:
// - at each of those calls, that flush included, a second thread tries both
//   streams' locks and must get neither;
// - neither stream is unlocked in between.
// Nothing here depends on when a thread runs. It sees a record only where its
// writer is linked into the test statically and writes with these calls.
struct WatchedRecord {
  const char* text = nullptr;
  int calls = 0; // fputs and fputc on stdout
  int with_text = 0; // of them, the fputs that carried the text
  int flushes = 0; // fflush of stdout once the text is written
  int unlocked = 0; // calls and flushes at which another thread could take a stream
  int released = 0; // funlockfile of either stream between the first call and that flush
};
WatchedRecord watched;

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

void ask_the_locks() {
  // Both are asked: one answer must not hide the other.
  const bool out = another_thread_can_lock(stdout), error = another_thread_can_lock(stderr);
  watched.unlocked += out || error;
}

void watch_write(std::FILE* stream, const char* text) {
  if (!watched.text || stream != stdout)
    return;
  ++watched.calls;
  watched.with_text += text && std::strcmp(text, watched.text) == 0;
  ask_the_locks();
}

void watch_flush(std::FILE* stream) {
  if (!watched.text || stream != stdout || !watched.with_text)
    return;
  ++watched.flushes;
  ask_the_locks();
}

void watch_release(std::FILE* stream) {
  if (watched.text && watched.calls && !watched.flushes && (stream == stdout || stream == stderr))
    ++watched.released;
}

// Whether the record went out as the helper writes it: `calls` times through
// `fputs` and `fputc`, once with its text, then one flush, and all of it with
// both streams locked.
bool written_locked(const WatchedRecord& seen, int calls) {
  if (!seen.calls) {
    std::cerr << "The record reached no fputs or fputc of this test, so its locks cannot be asked: the test sees "
                 "only a writer that is linked into it statically and writes with those calls\n";
    return false;
  }
  if (seen.calls == calls && seen.with_text == 1 && seen.flushes == 1 && !seen.unlocked && !seen.released)
    return true;
  std::cerr << "A record was not written with both streams locked from its first call to its flush: " << seen.calls
            << " calls on stdout (" << calls << " expected), " << seen.with_text << " with the record's text, "
            << seen.flushes << " flushes after it, " << seen.unlocked
            << " calls or flushes at which another thread could take a stream, " << seen.released
            << " unlocks before the flush\n";
  return false;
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

// What keeps another writer's text out of a record, held without a race: see
// WatchedRecord for what is asked. The records written beside other writers
// below, and in the web job's test, can lose that only by timing.
int a_record_is_written_with_both_streams_locked() {
  // As a caller passes a record, and as the GLib handler receives one, with
  // its line end: the line start, the text, and the line end the first lacks.
  const std::string with_end = std::string(kTiming) + "\n";
  for (const bool handler : {false, true}) {
    watched = WatchedRecord{handler ? with_end.c_str() : kTiming};
    if (handler)
      hm::WriteRuntimeConsole(with_end.c_str());
    else
      hm::WriteRuntimeRecord(kTiming);
    const WatchedRecord seen = watched;
    watched = WatchedRecord{};
    if (!written_locked(seen, handler ? 2 : 3))
      return 1;
  }
  return 0;
}

} // namespace

extern "C" int __wrap_fputs(const char* text, std::FILE* stream) {
  watch_write(stream, text);
  return __real_fputs(text, stream);
}
extern "C" int __wrap_fputc(int character, std::FILE* stream) {
  watch_write(stream, nullptr);
  return __real_fputc(character, stream);
}
extern "C" int __wrap_fflush(std::FILE* stream) {
  watch_flush(stream);
  return __real_fflush(stream);
}
extern "C" void __wrap_funlockfile(std::FILE* stream) {
  watch_release(stream);
  __real_funlockfile(stream);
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
  if (const int failed = a_record_is_written_with_both_streams_locked())
    return failed;
  if (const int failed = records_are_framed())
    return failed;
  return lines_are_whole();
}
