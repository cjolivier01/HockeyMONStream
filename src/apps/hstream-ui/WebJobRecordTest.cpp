#include "src/apps/hstream-ui/WebJobSpec.h"

#include <sys/wait.h>
#include <unistd.h>
#include <QtCore/QJsonDocument>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>

// The four calls a record goes out through, as the linker hands them on.
extern "C" int __real_fputs(const char* text, std::FILE* stream);
extern "C" int __real_fputc(int character, std::FILE* stream);
extern "C" int __real_fflush(std::FILE* stream);
extern "C" void __real_funlockfile(std::FILE* stream);

// What is held of hm::web::WriteRecord, and how:
// - exactly, by its bytes: a record begins a line of its own;
// - exactly, asked of the calls it goes out through, which are wrapped at
//   link time: both streams are locked from its first call to its flush;
// - as a race: records written beside a thread that prints stay whole, which
//   shows the two above at work and holds nothing by itself;
// - as text: WebJobMain.cpp publishes its sessions' records through it.
namespace {

// The authored preview's records: the web supervisor parses every line of the
// run's log that begins with this name, and ends the run on one it cannot.
const char kName[] = "HSTREAM_HIGHLIGHT_PREVIEW";
// What the SDK's video plugin prints, with puts, each time one of its
// decoders or encoders opens.
const char kDecoder[] = "Opening in BLOCKING MODE ";
constexpr int kRecords = 2000;
// After every twentieth record the other thread prints before the next one.
constexpr int kMeeting = 20;

// The preview's state, as hstream-web-job publishes it at every pass of its
// loop. Every 97th carries a long text of the test's own: a writer that
// inserts the name before it has the JSON spends that long behind the name.
QJsonObject state(int index) {
  QJsonObject value{
      {"version", 1},
      {"kind", "state"},
      {"run", "0f43c0de-0000-4000-8000-000000000001"},
      {"stage", 0},
      {"generation", 1},
      {"position_ms", index * 53 % 2000},
      {"duration_ms", 2000},
      {"item", 0},
      {"waiting", false},
      {"finished", false},
      {"presented", QString::number(index * 3 / 2)}};
  if (index % 97 == 0)
    value.insert("text", QString(65536, QChar('x')));
  return value;
}

std::string row(const QJsonObject& value) {
  return std::string(kName) + " " + QJsonDocument(value).toJson(QJsonDocument::Compact).toStdString();
}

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
  std::string text;
  bool on = false;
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
  if (!watched.on || stream != stdout)
    return;
  ++watched.calls;
  watched.with_text += text && watched.text == text;
  ask_the_locks();
}

void watch_flush(std::FILE* stream) {
  if (!watched.on || stream != stdout || !watched.with_text)
    return;
  ++watched.flushes;
  ask_the_locks();
}

void watch_release(std::FILE* stream) {
  if (watched.on && watched.calls && !watched.flushes && (stream == stdout || stream == stderr))
    ++watched.released;
}

bool read_all(int descriptor, std::string* text) {
  char buffer[65536];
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

// What a child process wrote to its two streams, both on one pipe, as a
// run's are in one log.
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
  const bool read = read_all(output[0], captured);
  ::close(output[0]);
  int status = 0;
  return ::waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0 && read;
}

void write_behind_unfinished_lines() {
  // A diagnostic that its writer sends to stderr in two calls, as an SDK's
  // can be, with the first call made.
  std::fputs("(hstream-web-job:1): GStreamer-WARNING **: ", stderr);
  hm::web::WriteRecord(kName, state(1));
  std::fputs("the rest of the warning\n", stderr);
  // Text that another writer left on stdout without its line end.
  std::fputs("Opening in ", stdout);
  hm::web::WriteRecord(kName, state(2));
  std::fputs("BLOCKING MODE \n", stdout);
}

// A record that starts no line of its own begins inside whatever another
// writer left unfinished, and the reader passes over it: the session never
// starts, or a command's acknowledgment is lost. Exact.
int a_record_begins_its_line() {
  std::string captured;
  if (!captured_from(write_behind_unfinished_lines, &captured))
    return 1;
  const std::string expected = "(hstream-web-job:1): GStreamer-WARNING **: \n" + row(state(1)) +
      "\nthe rest of the warning\nOpening in \n" + row(state(2)) + "\nBLOCKING MODE \n";
  if (captured != expected) {
    std::cerr << "A record did not get a line of its own:\n" << captured;
    return 1;
  }
  return 0;
}

// What keeps another writer's line out of a record: both streams are locked
// from the record's first call to its flush (see WatchedRecord for what is
// asked). The SDK's line behind a record's name is a line that begins with
// the name and holds no JSON, and the web supervisor ends the run on it.
// Exact: nothing here depends on when a thread runs.
int a_record_is_written_with_both_streams_locked() {
  watched = WatchedRecord{row(state(1)), true};
  hm::web::WriteRecord(kName, state(1));
  const WatchedRecord seen = watched;
  watched = WatchedRecord{};
  if (!seen.calls) {
    std::cerr << "The record reached no fputs or fputc of this test, so its locks cannot be asked: the test sees "
                 "only a writer that is linked into it statically and writes with those calls\n";
    return 1;
  }
  // The line start, the text and the line end, then one flush.
  if (seen.calls != 3 || seen.with_text != 1 || seen.flushes != 1 || seen.unlocked || seen.released) {
    std::cerr << "A record was not written with both streams locked from its first call to its flush: " << seen.calls
              << " calls on stdout (3 expected), " << seen.with_text << " with the record's text, " << seen.flushes
              << " flushes after it, " << seen.unlocked
              << " calls or flushes at which another thread could take a stream, " << seen.released
              << " unlocks before the flush\n";
    return 1;
  }
  return 0;
}

void write_beside_a_decoder() {
  std::atomic<bool> stop{false};
  std::atomic<long> printed{0};
  std::thread decoder([&] {
    while (!stop.load()) {
      std::puts(kDecoder);
      ++printed;
      std::this_thread::yield();
    }
  });
  for (int index = 0; index < kRecords; ++index) {
    hm::web::WriteRecord(kName, state(index));
    if (index % kMeeting == 0) {
      // Two more of its calls return: the second began after this record.
      const long seen = printed.load();
      while (printed.load() < seen + 2)
        std::this_thread::yield();
    }
  }
  stop = true;
  decoder.join();
}

// The failure as a run met it: records beside a thread that prints the SDK's
// line. This case is a race and holds nothing by itself. A writer with the
// locks cannot lose it; one that writes in pieces loses it where each thread
// has a processor, and may pass where the two share one.
int records_stay_whole_beside_a_decoder() {
  std::string captured;
  if (!captured_from(write_beside_a_decoder, &captured))
    return 1;
  std::unordered_set<std::string> expected;
  for (int index = 0; index < kRecords; ++index)
    expected.insert(row(state(index)));
  std::istringstream lines(captured);
  std::string line, unexpected;
  int records = 0, between = 0, others = 0;
  while (std::getline(lines, line)) {
    if (expected.erase(line)) {
      ++records;
    } else if (line == kDecoder) {
      between += records > 0 && records < kRecords;
    } else if (!line.empty()) {
      if (!others++)
        unexpected = line.substr(0, 200);
    }
  }
  if (records != kRecords || others) {
    std::cerr << "Another writer's line landed in a record: " << records << " of " << kRecords << " records whole, "
              << others << " lines that are neither a record nor the decoder's, the first:\n"
              << unexpected << "\n";
    return 1;
  }
  // The meetings put the other thread's lines between the records.
  if (between < kRecords / kMeeting) {
    std::cerr << "Only " << between << " decoder lines were written between the records\n";
    return 1;
  }
  return 0;
}

// A source's code: its comments dropped, and its white space outside
// literals.
std::string code_of(const std::string& source) {
  std::string code;
  for (size_t at = 0; at < source.size();) {
    const char c = source[at];
    if (c == '"' || c == '\'') {
      const size_t begin = at++;
      while (at < source.size() && source[at] != c)
        at += source[at] == '\\' ? 2 : 1;
      at = std::min(at + 1, source.size());
      code.append(source, begin, at - begin);
    } else if (source.compare(at, 2, "//") == 0) {
      at = std::min(source.find('\n', at), source.size());
    } else if (source.compare(at, 2, "/*") == 0) {
      const size_t end = source.find("*/", at + 2);
      at = end == std::string::npos ? source.size() : end + 2;
    } else {
      if (!std::isspace(static_cast<unsigned char>(c)))
        code += c;
      ++at;
    }
  }
  return code;
}

// The sessions that publish these records need a GPU, so their statements are
// held as text: in the code of WebJobMain.cpp every literal that begins with
// a session's name is the first argument of a WriteRecord call, and no
// literal that begins with HSTREAM_ is inserted into std::cout. That refuses
// a statement put back as it was. It does not hold a record of another name
// written another way (through printf, through a constant, into a reference
// to std::cout), and the Camera session's statement is in another file,
// WebCameraExperiment.cpp.
int the_sessions_publish_through_it(const char* path) {
  std::string source;
  if (path) {
    std::ifstream file(path);
    source.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  }
  if (source.empty()) {
    std::cerr << "The test is given WebJobMain.cpp, the source of the sessions\n";
    return 1;
  }
  const std::string code = code_of(source);
  const auto count = [&](const std::string& words) {
    int found = 0;
    for (size_t at = code.find(words); at != std::string::npos; at = code.find(words, at + 1))
      ++found;
    return found;
  };
  for (const char* name : {"HSTREAM_HIGHLIGHT_PREVIEW", "HSTREAM_SOURCE_CAMERA"}) {
    const std::string literal = std::string("\"") + name;
    const int named = count(literal), published = count("WriteRecord(" + literal + "\",");
    if (!named || named != published) {
      std::cerr << "WebJobMain.cpp has " << named << " literals that begin with " << name << " and " << published
                << " calls of WriteRecord with that name first: each literal has to be such a call\n";
      return 1;
    }
  }
  if (count("std::cout<<\"HSTREAM_")) {
    std::cerr << "WebJobMain.cpp inserts a literal that begins with HSTREAM_ into std::cout\n";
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

int main(int argc, char** argv) {
  if (const int failed = a_record_begins_its_line())
    return failed;
  if (const int failed = a_record_is_written_with_both_streams_locked())
    return failed;
  if (const int failed = records_stay_whole_beside_a_decoder())
    return failed;
  return the_sessions_publish_through_it(argc > 1 ? argv[1] : nullptr);
}
