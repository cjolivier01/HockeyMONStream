#include "hstream/src/libs/common/RuntimeConsole.h"

#include <cstdio>
#include <cstring>
#include <iostream>
#include <streambuf>
#include <string>

namespace hm {
namespace {

// The three standard streams, in the order of the arrays below.
enum Stream { kOut, kError, kLog, kStreams };

std::FILE* file_of(int stream) {
  return stream == kOut ? stdout : stderr;
}

void write_text(std::FILE* file, std::string& text, size_t count, bool flush) {
  if (count) {
    // One call under the stream's lock: WriteRuntimeRecord holds the same lock
    // for a whole record, so neither can land inside the other.
    ::flockfile(file);
    std::fwrite(text.data(), 1, count, file);
    if (flush)
      std::fflush(file);
    ::funlockfile(file);
    text.erase(0, count);
  } else if (flush) {
    std::fflush(file);
  }
}

// Set once this thread's text is gone. It has no destructor, so it can still
// be read by whatever the thread destroys after that.
thread_local bool thread_text_gone = false;

// What this thread has written to each stream since the stream's last line
// end. A thread that ends with text left writes it then.
struct ThreadText {
  std::string text[kStreams];
  ~ThreadText() {
    for (int stream = 0; stream < kStreams; ++stream)
      write_text(file_of(stream), text[stream], text[stream].size(), true);
    thread_text_gone = true;
  }
};

std::string& pending(int stream) {
  thread_local ThreadText thread;
  return thread.text[stream];
}

// Holds no state of its own: every thread appends to its own text, so the
// streams stay usable from several threads at once.
class LineBuffer : public std::streambuf {
 public:
  explicit LineBuffer(int stream) : stream_(stream) {}

 protected:
  int_type overflow(int_type character) override {
    if (!traits_type::eq_int_type(character, traits_type::eof())) {
      const char value = traits_type::to_char_type(character);
      Append(&value, 1);
    }
    return traits_type::not_eof(character);
  }
  std::streamsize xsputn(const char* text, std::streamsize count) override {
    if (count > 0)
      Append(text, static_cast<size_t>(count));
    return count;
  }
  // An explicit flush writes what there is, finished line or not.
  int sync() override {
    if (thread_text_gone) {
      std::fflush(file_of(stream_));
      return 0;
    }
    auto& text = pending(stream_);
    write_text(file_of(stream_), text, text.size(), true);
    return 0;
  }

 private:
  void Append(const char* added, size_t count) {
    if (thread_text_gone) {
      // The thread is ending and its text has been written: nothing to hold.
      std::fwrite(added, 1, count, file_of(stream_));
      return;
    }
    auto& text = pending(stream_);
    text.append(added, count);
    // A finished line is flushed. In a run stdout is a pipe, which stdio
    // writes a block at a time: a line left in the block is cut where the
    // block ends, and another thread's stderr line lands in the cut. Of 20,000
    // `std::cout` lines written beside such lines, 363 and 389 were cut without
    // this flush and none with it.
    if (std::memchr(added, '\n', count))
      write_text(file_of(stream_), text, text.rfind('\n') + 1, true);
  }
  const int stream_;
};

// Never destroyed: a thread may still be inside an insertion when `main`
// returns.
LineBuffer* line_buffer(int stream) {
  static LineBuffer* const buffers[kStreams] = {new LineBuffer(kOut), new LineBuffer(kError), new LineBuffer(kLog)};
  return buffers[stream];
}

std::ostream* stream_of(int stream) {
  return stream == kOut ? &std::cout : stream == kError ? &std::cerr : &std::clog;
}

std::streambuf* replaced[kStreams] = {};
bool error_was_unit_buffered = false;

} // namespace

WholeLineStreams::WholeLineStreams() {
  if (replaced[kOut])
    return;
  installed_ = true;
  for (int stream = 0; stream < kStreams; ++stream) {
    stream_of(stream)->flush();
    replaced[stream] = stream_of(stream)->rdbuf(line_buffer(stream));
  }
  // std::cerr flushes after every insertion, which would write each piece.
  error_was_unit_buffered = (std::cerr.flags() & std::ios_base::unitbuf) != 0;
  std::cerr.unsetf(std::ios_base::unitbuf);
}

WholeLineStreams::~WholeLineStreams() {
  if (!installed_)
    return;
  for (int stream = 0; stream < kStreams; ++stream) {
    stream_of(stream)->flush();
    stream_of(stream)->rdbuf(replaced[stream]);
    replaced[stream] = nullptr;
  }
  if (error_was_unit_buffered)
    std::cerr.setf(std::ios_base::unitbuf);
}

void WriteRuntimeConsole(const char* message) {
  if (!message)
    return;
  if (std::strncmp(message, "HSTREAM_", 8) != 0) {
    std::fputs(message, stdout);
    std::fflush(stdout);
    return;
  }
  WriteRuntimeRecord(message);
}

void WriteRuntimeRecord(const char* message) {
  if (!message)
    return;
  // GStreamer may print a warning in several stderr calls. Even a single
  // stdout write can then begin inside that warning's unfinished line.
  // Lock stderr before stdout, flush older fragments, and frame the entire
  // protocol record while both streams are held, including large JSON graphs.
  ::flockfile(stderr);
  ::flockfile(stdout);
  std::fflush(stderr);
  std::fflush(stdout);
  std::fputc('\n', stdout);
  std::fputs(message, stdout);
  const size_t length = std::strlen(message);
  if (length && message[length - 1] != '\n')
    std::fputc('\n', stdout);
  std::fflush(stdout);
  ::funlockfile(stdout);
  ::funlockfile(stderr);
}

} // namespace hm
