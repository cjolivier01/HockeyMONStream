#include "src/apps/hstream-ui/WebJobSpec.h"

#include <sys/wait.h>
#include <unistd.h>
#include <QtCore/QJsonDocument>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>

namespace {

// The authored preview's records: the web supervisor parses every line of the
// run's log that begins with this name, and ends the run on one it cannot.
const char kName[] = "HSTREAM_HIGHLIGHT_PREVIEW";
// What the SDK's decoder plugin prints, with puts, each time a decoder opens.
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

// A record that begins inside another writer's line is one the reader passes
// over: the session never starts, or a command's acknowledgment is lost.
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

// The decoder's line behind a record's name is a line that begins with the
// name and holds no JSON, and the web supervisor ends the run on such a line.
// This case is a race. A writer that holds the stream's lock for the whole
// record cannot lose it; one that writes in pieces loses it where each thread
// has a processor, and may pass where the two share one.
int no_line_lands_in_a_record() {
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

} // namespace

int main() {
  if (const int failed = a_record_begins_its_line())
    return failed;
  return no_line_lands_in_a_record();
}
