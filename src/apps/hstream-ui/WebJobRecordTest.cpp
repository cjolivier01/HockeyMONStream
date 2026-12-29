#include "src/apps/hstream-ui/WebJobSpec.h"

#include <sys/wait.h>
#include <unistd.h>
#include <QtCore/QJsonDocument>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>

// What is held of hm::web::WriteRecord, and how:
// - exactly, by its bytes: a record begins a line of its own;
// - exactly, asked at each call that carries it to stdout (`fputs` and
//   `fputc` are wrapped at link time): both streams are locked meanwhile;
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

// What the streams' locks are at each stdio call that carries a watched
// record to stdout: every such call asks, from a thread of its own, whether
// either stream's lock can be taken.
struct WatchedRecord {
  std::string text;
  bool on = false;
  int calls = 0; // fputs and fputc on stdout
  int with_text = 0; // of them, the fputs that carried the text
  int unlocked = 0; // of them, those that found a stream another thread could take
};
WatchedRecord watched;

bool another_thread_can_lock(std::FILE* stream) {
  bool taken = false;
  std::thread([&] {
    if (::ftrylockfile(stream) == 0) {
      taken = true;
      ::funlockfile(stream);
    }
  }).join();
  return taken;
}

void watch_call(std::FILE* stream, const char* text) {
  if (!watched.on || stream != stdout)
    return;
  ++watched.calls;
  watched.with_text += text && watched.text == text;
  // Both are asked: one answer must not hide the other.
  const bool out = another_thread_can_lock(stdout), error = another_thread_can_lock(stderr);
  watched.unlocked += out || error;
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

// What keeps another writer's line out of a record: at every call that
// carries the record to stdout, its line ends included, no other thread can
// take stdout's lock or stderr's. The SDK's line behind a record's name is a
// line that begins with the name and holds no JSON, and the web supervisor
// ends the run on it. Exact: nothing here depends on when a thread runs.
int a_record_is_written_with_both_streams_locked() {
  watched = WatchedRecord{row(state(1)), true};
  hm::web::WriteRecord(kName, state(1));
  const WatchedRecord seen = watched;
  watched = WatchedRecord{};
  // At least the line start and the text.
  if (seen.with_text != 1 || seen.calls < 2 || seen.unlocked) {
    std::cerr << "A record was not written with both streams locked: " << seen.calls << " calls on stdout, "
              << seen.with_text << " with the record's text, " << seen.unlocked
              << " at which another thread could take a stream\n";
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
// held as text: in WebJobMain.cpp every literal that begins with a session's
// name is the first argument of a WriteRecord call, and no record is inserted
// into std::cout.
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
  source.erase(
      std::remove_if(source.begin(), source.end(), [](unsigned char c) { return std::isspace(c) != 0; }), source.end());
  const auto count = [&](const std::string& words) {
    int found = 0;
    for (size_t at = source.find(words); at != std::string::npos; at = source.find(words, at + 1))
      ++found;
    return found;
  };
  for (const char* name : {"HSTREAM_HIGHLIGHT_PREVIEW", "HSTREAM_SOURCE_CAMERA"}) {
    const std::string literal = std::string("\"") + name;
    const int named = count(literal), published = count("WriteRecord(" + literal + "\",");
    if (!named || named != published) {
      std::cerr << "WebJobMain.cpp names " << name << " " << named << " times and publishes it through WriteRecord "
                << published << " times\n";
      return 1;
    }
  }
  if (count("std::cout<<\"HSTREAM_")) {
    std::cerr << "WebJobMain.cpp inserts a record into std::cout\n";
    return 1;
  }
  return 0;
}

} // namespace

extern "C" int __real_fputs(const char* text, std::FILE* stream);
extern "C" int __real_fputc(int character, std::FILE* stream);
extern "C" int __wrap_fputs(const char* text, std::FILE* stream) {
  watch_call(stream, text);
  return __real_fputs(text, stream);
}
extern "C" int __wrap_fputc(int character, std::FILE* stream) {
  watch_call(stream, nullptr);
  return __real_fputc(character, stream);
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
