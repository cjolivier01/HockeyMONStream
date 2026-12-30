#include "src/apps/hstream-ui/WebJobSpec.h"

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <QtCore/QJsonDocument>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

// The five calls a record goes out through, as the linker hands them on.
extern "C" void __real_flockfile(std::FILE* stream);
extern "C" void __real_funlockfile(std::FILE* stream);
extern "C" int __real_fputs(const char* text, std::FILE* stream);
extern "C" int __real_fputc(int character, std::FILE* stream);
extern "C" int __real_fflush(std::FILE* stream);

// What is held of hm::web::WriteRecord, and how:
// - exactly, by its bytes: a record begins a line of its own;
// - as a pin of the calls it goes out through: both streams are locked from
//   its first byte to the flush after its last;
// - as a race: records written beside a thread that prints stay whole, which
//   shows the two above at work and holds nothing by itself;
// - as text: WebJobMain.cpp names a record only where it publishes one.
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

// A pin of how a record is written. `flockfile`, `funlockfile`, `fputs`,
// `fputc` and `fflush` are wrapped at link time (BUILD.bazel). While a record
// is watched every such call is noted in order with its stream, and at each
// write and flush a second thread tries both streams' locks.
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
// adds bytes, which a_record_begins_its_line refuses.
struct Pin {
  const char* record = nullptr; // the text watched; nothing is noted without one
  std::vector<std::string> calls;
  std::string taken; // the first write or flush at which a lock could be taken: the stream, the call and its place
};
Pin pin;

// The calls of hm::WriteRuntimeRecord for a record without a line end.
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
  // Two of the pinned calls are a flush of stdout and two its line end: the place tells them apart.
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
  const pid_t child = ::pipe(output) == 0 ? ::fork() : -1;
  if (child < 0) {
    std::cerr << "Could not start the child that writes the records: " << std::strerror(errno) << "\n";
    return false;
  }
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
  if (::waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0 && read)
    return true;
  std::cerr << "The child that writes the records did not run to its end (wait status " << status << ")\n";
  return false;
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

// What keeps another writer's line out of a record: both streams locked from
// its first byte to the flush after its last, held by the pin above. The
// SDK's line behind a record's name is a line that begins with the name and
// holds no JSON, and the web supervisor ends the run on it.
int a_record_is_written_as_pinned() {
  const std::string record = row(state(1));
  pin = Pin{};
  pin.record = record.c_str();
  hm::web::WriteRecord(kName, state(1));
  Pin seen;
  std::swap(seen, pin);
  if (seen.calls != kHelperCalls) {
    std::cerr << "The record's writer has another form than the one this case pins, and the case judges no other. "
                 "Whoever changes the form checks that both streams stay locked from the record's first byte to "
                 "the flush after its last, and updates the pin.\n  pinned: "
              << in_a_row(kHelperCalls) << "\n  seen:   " << in_a_row(seen.calls) << "\n";
    return 1;
  }
  if (!seen.taken.empty()) {
    std::cerr << "A record was written while another thread could take " << seen.taken << "\n";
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

// The sessions that publish these records need a GPU, so their statements are
// held as text, by one rule that reads no C++: wherever WebJobMain.cpp holds
// `HSTREAM_`, `WriteRecord("` stands directly before it, white space aside
// (the formatter may break the line behind the parenthesis). Every use of the
// prefix in the file counts: a comment, a string, a macro or an environment
// variable that holds it fails the rule as a record written another way does.
// The rule does not hold:
// - a call that is commented out, or a line comment that ends in
//   `WriteRecord(` with the string on the next line;
// - a function of another name that ends in `WriteRecord`, or a lambda of
//   that name in a block;
// - a record's name built from pieces, written with an escape or a line
//   splice, or taken from another file's constant;
// - what another file writes (the Camera session's event is in
//   WebCameraExperiment.cpp).
int the_sessions_publish_through_it(const char* path) {
  std::string source;
  const int file = path ? ::open(path, O_RDONLY) : -1;
  if (file < 0 || !read_all(file, &source)) {
    const int error = errno;
    std::cerr << "The test could not read WebJobMain.cpp, the source of the sessions, which it takes as its "
                 "argument: "
              << (path ? std::string(path) + ": " + std::strerror(error) : "it was given no path") << "\n";
    return 1;
  }
  ::close(file);
  // The text without its white space, and the line each character is on.
  std::string text;
  std::vector<int> lines;
  int line = 1;
  for (const char c : source) {
    if (!std::isspace(static_cast<unsigned char>(c))) {
      text += c;
      lines.push_back(line);
    }
    line += c == '\n';
  }
  const std::string call = "WriteRecord(\"", name = "HSTREAM_";
  size_t at = text.find(name);
  if (at == std::string::npos) {
    std::cerr << "The test is given WebJobMain.cpp, the source of the sessions, and found no HSTREAM_ in it\n";
    return 1;
  }
  for (; at != std::string::npos; at = text.find(name, at + 1)) {
    if (at < call.size() || text.compare(at - call.size(), call.size(), call) != 0) {
      std::cerr << "WebJobMain.cpp line " << lines[at] << ": WriteRecord(\" does not stand directly before this "
                << "HSTREAM_, white space aside. A record goes out through WriteRecord(\"HSTREAM_...\", ...), and "
                   "this check reads the file as text: every use of the prefix in the file counts, a comment's, a "
                   "string's and a macro's as well.\n";
      return 1;
    }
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

int main(int argc, char** argv) {
  // The forking cases run before the pin's threads: under user-mode emulation a child forked after a join can hang.
  if (const int failed = a_record_begins_its_line())
    return failed;
  if (const int failed = records_stay_whole_beside_a_decoder())
    return failed;
  if (const int failed = a_record_is_written_as_pinned())
    return failed;
  return the_sessions_publish_through_it(argc > 1 ? argv[1] : nullptr);
}
