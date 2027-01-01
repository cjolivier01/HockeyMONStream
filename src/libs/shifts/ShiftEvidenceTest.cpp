// Holds the evidence file to what its header says: what goes in comes out, to the bit; a scan that was
// interrupted goes on where its last commit stood, whether its process was killed or its writer destroyed; a
// work file made under one binding is not continued under another; only a complete file is published and
// read; a published file is read without a write and with nothing left beside it; and what a file may not
// hold is refused by name. Every number here is made up.
#include "hstream/src/libs/shifts/ShiftEvidence.h"

#include <fcntl.h>
#include <signal.h>
#include <sqlite3.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "hstream/src/libs/recording/Database.h"

namespace {
namespace fs = std::filesystem;
using namespace hm::shifts;

int failures = 0;
void Expect(bool ok, const std::string& what) {
  if (ok)
    return;
  ++failures;
  std::cerr << "FAILED: " << what << '\n';
}
void Require(bool ok, const std::string& what) {
  if (ok)
    return;
  std::cerr << "FAILED: " << what << '\n';
  std::exit(1);
}
void Fine(const absl::Status& status, const std::string& what) {
  Require(status.ok(), what + ": " + status.ToString());
}
template <class T>
T Take(absl::StatusOr<T> value, const std::string& what) {
  Fine(value.status(), what);
  return std::move(*value);
}
// The sentences a refusal has to be one of, from its first letter to its last, where a case holds it by its
// words (Refuses, below), with * where a file's name, a number, a key or the words of SQLite or of the system
// stand. The library says more than these, and a case that holds a refusal by its code alone, or by its
// failing, does not ask the list.
const char* const kSentences[] = {
    "An evidence key is 1 to * bytes on one line",
    "The evidence key * is the file's own",
    "The evidence key * holds more than * bytes",
    "The evidence key * is part of what the scan is bound to and cannot be set again",
    "The evidence has no *",
    "The evidence's * is not a whole number",
    "Cannot open *: *",
    "Cannot create *: *",
    "Cannot write *: *",
    "Cannot sync *: *",
    "Cannot rename * to *: *",
    "* is not a shift evidence file: it is no SQLite database",
    "* is not a shift evidence file: its application id is *, and evidence has 1213416790",
    "* is shift evidence of version *; this build reads version 1",
    "* is in SQLite's write-ahead mode; an evidence file is written with a rollback journal",
    "* has an unfinished transaction beside it (*): it is a scan's work file that was interrupted",
    "* holds more than * meta rows",
    "* holds a meta row longer than a reader takes",
    "* is not complete: the scan that wrote it did not finish",
    "*: instant * is numbered *",
    "*: instant * states * looks",
    "*: instant * states * looks and has *",
    "*: a look is of instant *, and the file has *",
    "*: the colour of look * of instant * is * bytes, not 276",
    "*: a read is of look * of instant *, which the file does not have",
    "*: a read of look * of instant * holds a text longer than a reader takes",
    "*: stretch * of the play is empty or begins before the one before it ends",
    "*: period * is numbered * or is empty",
    "* holds more than * instants",
    "* holds more than * looks",
    "* holds more than * reads",
    "* holds more than * rows of the ten-a-second tracks",
    "* holds more than * stretches of play",
    "* holds more than * periods",
    "* is closed: nothing can be added to it",
    "* is complete: nothing can be added to it",
    "Evidence limits need room for a file's own meta rows: * rows, a key of * bytes and a value of * byte",
    "A binding holds at most * keys",
    "A binding's keys hold at most * bytes, a line each",
    "The evidence key * is one meta row too many: a scan writes at most *",
    "* holds * meta rows of its scan, and a writer takes at most *",
    "* is not a shift evidence work file",
    "* is a shift evidence work file of version *; this build writes version 1",
    "* is journalled as *; an evidence work file has a rollback journal",
    "* does not say what its scan was bound to",
    "* lacks the * its scan was bound to",
    "* was made by a scan bound to a *, which this scan does not state",
    "* was made by a scan of another *",
    "* was made by a scan that was not bound to a *",
    "* holds * instants, and the last is *",
    "Instant * cannot be added: the next instant is *",
    "Instant *: an evidence file holds at most * instants",
    "Instant *: it states * looks and comes with *",
    "Instant *: an instant holds at most * looks",
    "Instant *: an evidence file holds at most * looks",
    "Instant *: an evidence file holds at most * reads",
    "Instant *: a look of instant * came with it",
    "Instant *: look * does not come after the look before it",
    "Instant *: a read of instant * came with it",
    "Instant *: a read is of look *, which did not come with it",
    "Instant *: a reader's id and a band's name are 1 to * bytes",
    "Instant *: a read's text is at most * bytes",
    "* holds its ten-a-second tracks, play and periods already",
    "An evidence file holds at most * rows of the ten-a-second tracks",
    "An evidence file holds at most * stretches of play",
    "An evidence file holds at most * periods",
    "Row * of the ten-a-second tracks does not come after the row before it",
    "Stretch * of the play is empty or begins before the one before it ends",
    "Period * is numbered otherwise or is empty",
    "* cannot be complete: its ten-a-second tracks, play and periods are not in",
    "* cannot be published onto itself",
    "* cannot be published: *",
    // What SQLite refuses, in its words after the library's.
    "Instant * of *: UNIQUE constraint failed: *",
    "Instant * of *: NOT NULL constraint failed: *",
    "The ten-a-second tracks of *: UNIQUE constraint failed: *",
    "The ten-a-second tracks of *: NOT NULL constraint failed: *",
    "*: database is locked",
    "*: file is not a database",
    "*: no such table: *",
    "*: no such column: *",
    "Instant * of *: attempt to write a readonly database",
    "The ten-a-second tracks of *: attempt to write a readonly database",
    "*: attempt to write a readonly database",
    "Instant * of *: disk I/O error",
    "*: disk I/O error",
    // What a writer says once SQLite has left its transaction in a state the writer cannot know.
    "*: disk I/O error; open the work file again",
    "*: an addition could not be undone; open the work file again",
    "*: SQLite gave up what was added since the last commit; open the work file again",
};
// Whether `text` is `pattern`, in which * stands for anything.
bool Like(std::string_view text, std::string_view pattern) {
  size_t t = 0, p = 0, star = std::string_view::npos, mark = 0;
  while (t < text.size()) {
    if (p < pattern.size() && pattern[p] == '*') {
      star = p++;
      mark = t;
    } else if (p < pattern.size() && pattern[p] == text[t]) {
      ++p;
      ++t;
    } else if (star != std::string_view::npos) {
      p = star + 1;
      t = ++mark;
    } else {
      return false;
    }
  }
  while (p < pattern.size() && pattern[p] == '*')
    ++p;
  return p == pattern.size();
}
// A refusal has its code, holds the words, and is one of the library's sentences.
bool Refuses(const absl::Status& status, absl::StatusCode code, const std::string& words) {
  if (status.code() != code || status.message().find(words) == std::string_view::npos)
    return false;
  for (const char* sentence : kSentences)
    if (Like(status.message(), sentence))
      return true;
  std::cerr << "Not one of the library's sentences: " << status.message() << '\n';
  return false;
}

fs::path Scratch(const std::string& name) {
  static const fs::path root = [] {
    const char* base = std::getenv("TEST_TMPDIR");
    std::string pattern = std::string(base ? base : "/tmp") + "/shift-evidence-XXXXXX";
    Require(::mkdtemp(pattern.data()) != nullptr, "A scratch directory");
    return fs::path(pattern);
  }();
  const fs::path directory = root / name;
  fs::create_directories(directory);
  return directory;
}
std::string Bytes(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  std::ostringstream bytes;
  bytes << in.rdbuf();
  return bytes.str();
}
std::set<std::string> Listing(const fs::path& directory) {
  std::set<std::string> names;
  for (const auto& entry : fs::directory_iterator(directory))
    names.insert(entry.path().filename().string());
  return names;
}
// Runs SQL on a file with SQLite itself, as something other than this library would.
void Sql(const fs::path& file, const std::string& sql) {
  sqlite3* db = nullptr;
  Require(sqlite3_open(file.c_str(), &db) == SQLITE_OK, "SQLite opens " + file.string());
  char* error = nullptr;
  const int code = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &error);
  Require(code == SQLITE_OK, sql + ": " + (error ? error : "failed"));
  sqlite3_close(db);
}

// ---- Made-up evidence.

struct Dice {
  uint64_t state;
  uint64_t Next() {
    uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  uint64_t Below(uint64_t n) {
    return Next() % n;
  }
  // A number a single-precision value holds, as the scan's are.
  double Real(double scale) {
    return static_cast<double>(static_cast<float>(static_cast<double>(Below(2000001)) / 1000000.0 * scale - scale / 2));
  }
};

const EvidenceMeta& Binding() {
  static const EvidenceMeta binding = {
      {evidence_key::kRunId, "00000000-0000-4000-8000-000000000001"},
      {evidence_key::kGameId, "game-a"},
      {evidence_key::kDatabaseName, "game-a_telemetry-3.db"},
      {evidence_key::kRunSamples, "4321"},
      {evidence_key::kArchiveName, "game-a-program_4k_output-with-audio-3.mp4"},
      {std::string(evidence_key::kReaderPrefix) + "stock", "value-one"},
      {evidence_key::kPlayModel, "play-v1"},
  };
  return binding;
}

// `looks_each`: 0 for a made-up number between none and twelve an instant.
Evidence MadeUp(size_t instants, size_t looks_each = 0, uint64_t seed = 7) {
  Dice dice{seed};
  Evidence evidence;
  for (size_t k = 0; k < instants; ++k) {
    EvidenceInstant instant;
    instant.k = static_cast<int64_t>(k);
    instant.frame = static_cast<int64_t>(k * 30 + k / 9);
    instant.sample_id = instant.frame + 1;
    instant.pts_ns = instant.sample_id * 16683333;
    instant.archive_pts_ns = instant.pts_ns / 1000000 * 1000000;
    if (k > 0) { // the first instant has no camera
      instant.camera_left = dice.Real(4000) + 2000;
      instant.camera_top = dice.Real(400);
      instant.camera_width = 3840.5;
      instant.camera_height = 2160.25;
    }
    instant.angle_deg = k % 5 == 0 ? dice.Real(2) : 0;
    const size_t looks = looks_each ? looks_each : (k * 7) % 13;
    instant.looks = static_cast<int64_t>(looks);
    evidence.instants.push_back(instant);
    for (size_t j = 0; j < looks; ++j) {
      EvidenceLook look;
      look.k = instant.k;
      look.ordinal = static_cast<int64_t>(k % 2 ? 2 * j + 1 : j); // ordinals ascend; they need not be dense
      // Ids of every size: small ones, and ones that need the sixty-fourth bit.
      look.track_id = j == 0 ? 0x8000000000000000ull + k : j == 1 ? 0xffffffffffffffffull - k : dice.Below(12000);
      look.class_id = static_cast<int64_t>(dice.Below(3));
      look.left = dice.Real(8000) + 4000;
      look.top = dice.Real(1000) + 800;
      look.width = dice.Real(100) + 120;
      look.height = dice.Real(200) + 260;
      look.score = dice.Real(1) + 0.5;
      look.source_height = dice.Real(300) + 200;
      look.in_source = dice.Below(4) != 0;
      look.inside_box = dice.Real(1) + 0.5;
      if (dice.Below(6) != 0) {
        look.velocity_x = dice.Real(900);
        look.velocity_y = dice.Real(300);
        look.velocity_dt = 0.5005;
        look.speed_heights = dice.Real(2) + 1;
      }
      for (size_t c = 0; c < look.colour.size(); ++c)
        look.colour[c] = static_cast<float>(dice.Real(255));
      if (j % 4 == 3) { // a region outside the picture, and a zero with a sign
        look.colour[10] = std::nanf("");
        look.colour[11] = -0.0f;
      }
      evidence.looks.push_back(look);
      // Reads: none, one reader in two bands, or two readers in two bands. The reader orders them by look,
      // reader and band, so they are made in that order.
      const uint64_t readers = dice.Below(3);
      for (uint64_t r = 0; r < readers; ++r)
        for (const char* band : {"band", "torso"}) {
          EvidenceRead read;
          read.k = look.k;
          read.ordinal = look.ordinal;
          read.reader = r == 0 ? "pinned" : "stock";
          read.band = band;
          read.inside = dice.Real(1) + 0.5;
          read.overlay = dice.Below(10) == 0;
          if (dice.Below(3) != 0) {
            read.text = std::to_string(dice.Below(100));
            read.confidence = dice.Real(1) + 0.5;
            read.logit1 = dice.Real(30);
            read.logit2 = dice.Real(30);
          }
          evidence.reads.push_back(read);
        }
    }
  }
  for (size_t row = 0; row < 500; ++row) {
    EvidenceTrack track;
    track.sample_id = static_cast<int64_t>(1 + 6 * (row / 12));
    track.ordinal = static_cast<int64_t>(row % 12);
    track.pts_ns = (track.sample_id - 1) * 16683333;
    track.track_id = row % 50 == 0 ? 0xfffffffffffffff0ull + row % 7 : dice.Below(9000);
    track.class_id = static_cast<int64_t>(dice.Below(3));
    track.left = dice.Real(8000) + 4000;
    track.top = dice.Real(1000) + 800;
    track.width = dice.Real(100) + 120;
    track.height = dice.Real(200) + 260;
    track.score = dice.Real(1) + 0.5;
    evidence.tracks10.push_back(track);
  }
  for (int64_t i = 0; i < 5; ++i)
    evidence.play.push_back({(10 + 60 * i) * 1000000000ll, (50 + 60 * i) * 1000000000ll});
  evidence.periods = {{1, 10000000000, 110000000000}, {2, 130000000000, 170000000000}, {3, 190000000000, 290000000000}};
  return evidence;
}

std::vector<EvidenceLook> LooksOf(const Evidence& evidence, int64_t k) {
  std::vector<EvidenceLook> looks;
  for (const EvidenceLook& look : evidence.looks)
    if (look.k == k)
      looks.push_back(look);
  return looks;
}
std::vector<EvidenceRead> ReadsOf(const Evidence& evidence, int64_t k) {
  std::vector<EvidenceRead> reads;
  for (const EvidenceRead& read : evidence.reads)
    if (read.k == k)
      reads.push_back(read);
  return reads;
}
absl::Status Append(EvidenceWriter& writer, const Evidence& evidence, int64_t k) {
  return writer.AppendInstant(evidence.instants[static_cast<size_t>(k)], LooksOf(evidence, k), ReadsOf(evidence, k));
}
// Adds the instants [from, until), committing after every `commit_every` of them.
void AppendRange(EvidenceWriter& writer, const Evidence& evidence, int64_t from, int64_t until, int64_t commit_every) {
  for (int64_t k = from; k < until; ++k) {
    Fine(Append(writer, evidence, k), "instant " + std::to_string(k) + " is added");
    if ((k + 1) % commit_every == 0)
      Fine(writer.Commit(), "a commit");
  }
}
std::unique_ptr<EvidenceWriter> Open(const fs::path& work, const EvidenceMeta& binding = Binding()) {
  return Take(EvidenceWriter::Open(work, binding), "the work file opens");
}
// A whole made-up file at `work`, complete.
void WriteWhole(const fs::path& work, const Evidence& evidence) {
  auto writer = Open(work);
  AppendRange(*writer, evidence, 0, static_cast<int64_t>(evidence.instants.size()), 7);
  Fine(writer->WriteTracks(evidence.tracks10, evidence.play, evidence.periods), "the tracks are added");
  Fine(writer->Complete(), "the file is completed");
}

// The same number: equal, or both no number. (A negative zero is a zero.)
bool Same(double a, double b) {
  return a == b || (std::isnan(a) && std::isnan(b));
}
// What differs between what was written and what was read, in a few words; nothing when nothing does.
std::string Difference(const Evidence& a, const Evidence& b) {
  if (a.instants.size() != b.instants.size())
    return "the number of instants";
  for (size_t i = 0; i < a.instants.size(); ++i) {
    const auto& x = a.instants[i];
    const auto& y = b.instants[i];
    if (x.k != y.k || x.frame != y.frame || x.sample_id != y.sample_id || x.pts_ns != y.pts_ns ||
        x.archive_pts_ns != y.archive_pts_ns || !Same(x.camera_left, y.camera_left) ||
        !Same(x.camera_top, y.camera_top) || !Same(x.camera_width, y.camera_width) ||
        !Same(x.camera_height, y.camera_height) || !Same(x.angle_deg, y.angle_deg) || x.looks != y.looks)
      return "instant " + std::to_string(i);
  }
  if (a.looks.size() != b.looks.size())
    return "the number of looks";
  for (size_t i = 0; i < a.looks.size(); ++i) {
    const auto& x = a.looks[i];
    const auto& y = b.looks[i];
    if (x.k != y.k || x.ordinal != y.ordinal || x.track_id != y.track_id || x.class_id != y.class_id ||
        !Same(x.left, y.left) || !Same(x.top, y.top) || !Same(x.width, y.width) || !Same(x.height, y.height) ||
        !Same(x.score, y.score) || !Same(x.source_height, y.source_height) || x.in_source != y.in_source ||
        !Same(x.inside_box, y.inside_box) || !Same(x.velocity_x, y.velocity_x) || !Same(x.velocity_y, y.velocity_y) ||
        !Same(x.velocity_dt, y.velocity_dt) || !Same(x.speed_heights, y.speed_heights) ||
        std::memcmp(x.colour.data(), y.colour.data(), sizeof(float) * x.colour.size()) != 0)
      return "look " + std::to_string(i);
  }
  if (a.reads.size() != b.reads.size())
    return "the number of reads";
  for (size_t i = 0; i < a.reads.size(); ++i) {
    const auto& x = a.reads[i];
    const auto& y = b.reads[i];
    if (x.k != y.k || x.ordinal != y.ordinal || x.reader != y.reader || x.band != y.band || !Same(x.inside, y.inside) ||
        x.overlay != y.overlay || x.text != y.text || !Same(x.confidence, y.confidence) || !Same(x.logit1, y.logit1) ||
        !Same(x.logit2, y.logit2))
      return "read " + std::to_string(i);
  }
  if (a.tracks10.size() != b.tracks10.size())
    return "the number of tracks";
  for (size_t i = 0; i < a.tracks10.size(); ++i) {
    const auto& x = a.tracks10[i];
    const auto& y = b.tracks10[i];
    if (x.sample_id != y.sample_id || x.ordinal != y.ordinal || x.pts_ns != y.pts_ns || x.track_id != y.track_id ||
        x.class_id != y.class_id || !Same(x.left, y.left) || !Same(x.top, y.top) || !Same(x.width, y.width) ||
        !Same(x.height, y.height) || !Same(x.score, y.score))
      return "track " + std::to_string(i);
  }
  if (a.play.size() != b.play.size())
    return "the number of stretches";
  for (size_t i = 0; i < a.play.size(); ++i)
    if (a.play[i].start_ns != b.play[i].start_ns || a.play[i].end_ns != b.play[i].end_ns)
      return "stretch " + std::to_string(i);
  if (a.periods.size() != b.periods.size())
    return "the number of periods";
  for (size_t i = 0; i < a.periods.size(); ++i)
    if (a.periods[i].number != b.periods[i].number || a.periods[i].start_ns != b.periods[i].start_ns ||
        a.periods[i].end_ns != b.periods[i].end_ns)
      return "period " + std::to_string(i);
  return "";
}

// ---- What goes in comes out.

void RoundTrip() {
  const fs::path directory = Scratch("round-trip");
  const fs::path work = directory / "work.sqlite-work";
  const Evidence made = MadeUp(40);
  Require(made.looks.size() > 200 && made.reads.size() > 300, "The made-up evidence has looks and reads to speak of");
  {
    auto writer = Open(work);
    Expect(writer->instants() == 0 && !writer->has_tracks() && !writer->complete(), "A new work file is empty");
    AppendRange(*writer, made, 0, 40, 7);
    Expect(writer->instants() == 40, "Forty instants are in");
    Fine(writer->SetMeta(evidence_key::kLooksPerSecond, "2.107"), "a row of what the scan found");
    Fine(writer->SetMeta(evidence_key::kInstantsBeforeCamera, "1"), "another");
    Fine(writer->SetMeta(evidence_key::kLooksPerSecond, "2.1"), "a row is set again");
    Fine(writer->WriteTracks(made.tracks10, made.play, made.periods), "the tracks are added");
    Expect(writer->has_tracks(), "The tracks are in");
    Fine(writer->Complete(), "the file is completed");
    Expect(writer->complete(), "The writer says that the file is complete");
    Expect(
        Refuses(Append(*writer, made, 0), absl::StatusCode::kFailedPrecondition, "closed") &&
            Refuses(writer->SetMeta("late", "1"), absl::StatusCode::kFailedPrecondition, "closed") &&
            Refuses(writer->Commit(), absl::StatusCode::kFailedPrecondition, "closed"),
        "Nothing is added to a completed file");
  }
  Expect(
      Listing(directory) == std::set<std::string>{"work.sqlite-work"}, "A completed work file has nothing beside it");

  // The work file itself reads as evidence, and so does what is published from it.
  const fs::path published = directory / "published";
  fs::create_directories(published / "work");
  const fs::path destination = published / "shifts-3.evidence";
  Fine(PublishEvidence(work, published / "work" / "shifts-3.part", destination), "the file is published");
  Expect(
      Listing(published) == std::set<std::string>({"shifts-3.evidence", "work"}) && Listing(published / "work").empty(),
      "Publication leaves the file and nothing else");
  Expect(
      Bytes(destination) == Bytes(work) && fs::exists(work), "The published file is the work file's bytes, which stay");
  for (const fs::path& file : {work, destination}) {
    const Evidence read = Take(ReadEvidence(file), file.string() + " reads");
    Expect(Difference(made, read).empty(), "What was written is read back: " + Difference(made, read));
    // The meta rows: the binding, what the scan set, and the file's own three.
    EvidenceMeta expected = Binding();
    std::string keys;
    for (const auto& [key, value] : Binding())
      keys += key + "\n";
    expected[evidence_key::kBinding] = keys;
    expected[evidence_key::kTracks] = "1";
    expected[evidence_key::kComplete] = "1";
    expected[evidence_key::kLooksPerSecond] = "2.1";
    expected[evidence_key::kInstantsBeforeCamera] = "1";
    Expect(read.meta == expected, "The meta rows are the binding, the scan's rows and the file's own");
    Expect(Take(ReadEvidenceMeta(file), "the meta rows read") == expected, "The meta rows read alone are the same");
  }
  Expect(
      Listing(published) == std::set<std::string>({"shifts-3.evidence", "work"}),
      "Reading a published file leaves nothing beside it");

  // A tracker's id keeps all 64 bits.
  const Evidence read = Take(ReadEvidence(destination), "the published file reads");
  bool high = false, highest = false;
  for (const EvidenceLook& look : read.looks) {
    high = high || look.track_id == 0x8000000000000003ull;
    highest = highest || look.track_id == 0xffffffffffffffffull - 1;
  }
  Expect(high && highest, "A tracker id above 2^63 is kept bit for bit in the looks");
  Expect(
      read.tracks10[0].track_id == 0xfffffffffffffff0ull && read.tracks10[50].track_id == 0xfffffffffffffff1ull,
      "And in the ten-a-second tracks");
  // What is no number in the structs: the first instant's camera, a look without a velocity, a read without
  // an input, a colour outside the picture.
  Expect(
      std::isnan(read.instants[0].camera_left) && std::isnan(read.instants[0].camera_height) &&
          !std::isnan(read.instants[1].camera_left),
      "An instant without a camera has none");
  bool without_velocity = false, without_logit = false, colour_gap = false, signed_zero = false;
  for (const EvidenceLook& look : read.looks) {
    without_velocity =
        without_velocity || (std::isnan(look.velocity_x) && std::isnan(look.speed_heights) && look.velocity_dt == 0);
    colour_gap = colour_gap || std::isnan(look.colour[10]);
    signed_zero = signed_zero || (look.colour[11] == 0 && std::signbit(look.colour[11]));
  }
  for (const EvidenceRead& entry : read.reads)
    without_logit = without_logit || (std::isnan(entry.logit1) && std::isnan(entry.logit2) && entry.text.empty());
  Expect(
      without_velocity && without_logit && colour_gap && signed_zero,
      "What a look or a read does not have comes back as no number, and a colour comes back bit for bit");

  // The meta helpers.
  Expect(
      Take(EvidenceText(read.meta, evidence_key::kGameId), "a text") == "game-a" &&
          Take(EvidenceInteger(read.meta, evidence_key::kRunSamples), "a number") == 4321,
      "A meta row reads as text and as a whole number");
  Expect(
      Refuses(EvidenceText(read.meta, "origin.ns").status(), absl::StatusCode::kNotFound, "origin.ns") &&
          Refuses(EvidenceInteger(read.meta, "origin.ns").status(), absl::StatusCode::kNotFound, "origin.ns"),
      "A row the file lacks is named");
  for (const char* key : {evidence_key::kGameId, evidence_key::kLooksPerSecond})
    Expect(
        Refuses(EvidenceInteger(read.meta, key).status(), absl::StatusCode::kInvalidArgument, key),
        std::string("A row that is no whole number is named: ") + key);
  EvidenceMeta odd = {{"empty", ""}, {"signed", "-12"}, {"spaced", " 12"}, {"trailing", "12 "}};
  Expect(
      Take(EvidenceInteger(odd, "signed"), "a negative number") == -12 && !EvidenceInteger(odd, "empty").ok() &&
          !EvidenceInteger(odd, "spaced").ok() && !EvidenceInteger(odd, "trailing").ok(),
      "A whole number is digits and a sign, and nothing else");

  // An evidence file is no telemetry database: its name is not a recording's, and the recording library's
  // own check refuses it.
  Expect(!hm::recording::IsSqliteRecordingPath(destination.string()), "An evidence file's name is no recording's");
  bool refused = false;
  try {
    hm::recording::Database database(destination.string());
    database.Validate();
  } catch (const std::exception&) {
    refused = true;
  }
  Expect(refused, "The telemetry library takes an evidence file for no telemetry database");
  Expect(kEvidenceApplicationId != 1213027156, "Evidence has an application id of its own");
}

// ---- A scan that was interrupted goes on.

void Resumption() {
  const fs::path directory = Scratch("resumption");
  const fs::path work = directory / "work.sqlite-work";
  const fs::path journal = directory / "work.sqlite-work-journal";
  // Instants large enough that an open transaction reaches the disk before it is committed: 400 looks each,
  // so the twenty instants the killed writer leaves uncommitted are twice what SQLite keeps in memory.
  const Evidence made = MadeUp(60, 400);

  // A writer that is destroyed loses what it did not commit, and no more.
  {
    auto writer = Open(work);
    AppendRange(*writer, made, 0, 10, 5);
    Fine(writer->SetMeta(evidence_key::kInstantsSkipped, "4"), "a row with the committed instants");
    Fine(writer->Commit(), "a commit");
    AppendRange(*writer, made, 10, 14, 1000);
    Fine(writer->SetMeta(evidence_key::kLooksPerSecond, "never committed"), "a row with the uncommitted ones");
    Expect(writer->instants() == 14, "Fourteen instants were added");
  }
  {
    auto writer = Open(work);
    Expect(
        writer->instants() == 10 && !writer->has_tracks() && !writer->complete(),
        "The next writer goes on after the tenth instant, the last that was committed");
    Expect(
        Refuses(Append(*writer, made, 12), absl::StatusCode::kInvalidArgument, "the next instant is 10"),
        "And takes no other instant than the next");
  }

  // A process that is killed in the middle of a transaction. The child goes on from instant 10, commits
  // through 24, adds 25 to 44 without a commit and is killed there.
  const pid_t child = ::fork();
  Require(child >= 0, "A process can be forked");
  if (child == 0) {
    auto writer = EvidenceWriter::Open(work, Binding());
    if (!writer.ok() || (*writer)->instants() != 10)
      ::_exit(3);
    for (int64_t k = 10; k < 45; ++k) {
      if (!Append(**writer, made, k).ok())
        ::_exit(4);
      if (k == 24 && !(*writer)->Commit().ok())
        ::_exit(5);
    }
    ::kill(::getpid(), SIGKILL);
    ::_exit(6);
  }
  int status = 0;
  Require(::waitpid(child, &status, 0) == child, "The child is waited for");
  Require(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL, "The child was killed in the middle of its transaction");
  std::error_code error;
  Expect(fs::file_size(journal, error) > 0 && !error, "The killed writer left its journal: a transaction stands open");
  // Such a file is no evidence: it is not read and not published.
  Expect(
      Refuses(ReadEvidence(work).status(), absl::StatusCode::kFailedPrecondition, "unfinished transaction"),
      "A work file with an open transaction is not read");
  Expect(
      Refuses(
          PublishEvidence(work, directory / "part", directory / "published.evidence"),
          absl::StatusCode::kFailedPrecondition,
          "unfinished transaction") &&
          !fs::exists(directory / "part") && !fs::exists(directory / "published.evidence"),
      "And not published");
  {
    auto writer = Open(work);
    Expect(writer->instants() == 25, "After the kill the work stands at the last commit: 25 instants, not 45");
    Expect(!fs::exists(journal), "And the open transaction is undone");
    AppendRange(*writer, made, 25, 60, 16);
    // The tracks are a unit of their own: added and not committed, they are not in.
    Fine(writer->WriteTracks(made.tracks10, made.play, made.periods), "the tracks are added");
    Expect(writer->has_tracks(), "The tracks are in for this writer");
  }
  {
    auto writer = Open(work);
    Expect(
        writer->instants() == 48 && !writer->has_tracks(),
        "A writer destroyed after instant 59 without a commit stands at the last commit, 48, without the tracks");
    AppendRange(*writer, made, 48, 60, 1000);
    Fine(writer->WriteTracks(made.tracks10, made.play, made.periods), "the tracks are added again");
    Fine(writer->Commit(), "a commit");
  }
  {
    auto writer = Open(work);
    Expect(writer->instants() == 60 && writer->has_tracks() && !writer->complete(), "Committed tracks are in");
    Expect(
        Refuses(
            writer->WriteTracks(made.tracks10, made.play, made.periods),
            absl::StatusCode::kFailedPrecondition,
            "already"),
        "The tracks are added once");
    Fine(writer->Complete(), "the file is completed");
  }
  {
    // A complete file opens under its binding, says that it is complete and takes nothing more.
    auto writer = Open(work);
    Expect(writer->complete() && writer->instants() == 60 && writer->has_tracks(), "A complete file says so");
    Expect(
        Refuses(writer->SetMeta("late", "1"), absl::StatusCode::kFailedPrecondition, "complete"),
        "And takes nothing more");
  }
  // Interrupted twice, the file holds what one writer without an interruption writes.
  const Evidence read = Take(ReadEvidence(work), "the resumed file reads");
  Expect(
      Difference(made, read).empty(),
      "A scan that was interrupted writes the same evidence: " + Difference(made, read));
  Expect(
      read.meta.count(evidence_key::kInstantsSkipped) == 1 && read.meta.count(evidence_key::kLooksPerSecond) == 0,
      "A row set with committed instants is in; one set with uncommitted instants is not");
  const fs::path whole = directory / "whole.sqlite-work";
  WriteWhole(whole, made);
  Expect(
      Difference(Take(ReadEvidence(whole), "the uninterrupted file reads"), read).empty(),
      "The resumed file and an uninterrupted one read alike");

  // Two writers on one work file: the second cannot add while the first has additions open.
  const fs::path shared = directory / "shared.sqlite-work";
  auto first = Open(shared);
  Fine(Append(*first, made, 0), "the first writer adds");
  auto second = Open(shared);
  Expect(
      Append(*second, made, 0).code() == absl::StatusCode::kUnavailable,
      "A second writer is told that the file is taken");
  Fine(first->Commit(), "the first writer commits");
  Expect(
      Refuses(Append(*second, made, 0), absl::StatusCode::kInvalidArgument, "Instant 0"),
      "And cannot add an instant that is in by now");
}

// ---- A work file made under one binding is not continued under another.

void ChangedBinding() {
  const fs::path directory = Scratch("binding");
  const fs::path work = directory / "work.sqlite-work";
  const Evidence made = MadeUp(12);
  {
    auto writer = Open(work);
    AppendRange(*writer, made, 0, 6, 3);
  }
  const std::string reader = std::string(evidence_key::kReaderPrefix) + "stock";
  {
    // Another reader file: the key is named, neither value is.
    EvidenceMeta changed = Binding();
    changed[reader] = "value-two";
    const auto refused = EvidenceWriter::Open(work, changed);
    Expect(
        Refuses(refused.status(), absl::StatusCode::kFailedPrecondition, "was made by a scan of another " + reader),
        "A changed binding is refused by the key that changed: " + refused.status().ToString());
    Expect(
        refused.status().message().find("value-one") == std::string_view::npos &&
            refused.status().message().find("value-two") == std::string_view::npos,
        "And neither value is said");
  }
  {
    EvidenceMeta fewer = Binding();
    fewer.erase(evidence_key::kPlayModel);
    Expect(
        Refuses(
            EvidenceWriter::Open(work, fewer).status(),
            absl::StatusCode::kFailedPrecondition,
            "bound to a play.model, which this scan does not state"),
        "A binding that lacks a key of the file's is refused by that key");
    EvidenceMeta more = Binding();
    more[evidence_key::kSettingsSha256] = "0123";
    Expect(
        Refuses(
            EvidenceWriter::Open(work, more).status(),
            absl::StatusCode::kFailedPrecondition,
            "was not bound to a settings.sha256"),
        "A binding with a key the file lacks is refused by that key");
    EvidenceMeta empty_value = Binding();
    empty_value[evidence_key::kGameId] = "";
    Expect(
        EvidenceWriter::Open(work, empty_value).status().code() == absl::StatusCode::kFailedPrecondition,
        "An emptied value is a changed one");
  }
  {
    // The refusals wrote nothing: the file goes on under its own binding.
    auto writer = Open(work);
    Expect(writer->instants() == 6, "A refused binding leaves the work file as it was");
    AppendRange(*writer, made, 6, 12, 4);
    // A key of the binding is not set again, and the file's own keys are nobody's to set.
    Expect(
        Refuses(
            writer->SetMeta(evidence_key::kGameId, "game-b"),
            absl::StatusCode::kInvalidArgument,
            "part of what the scan is bound to"),
        "A key of the binding cannot be set again");
    for (const char* key : {evidence_key::kComplete, evidence_key::kTracks, evidence_key::kBinding})
      Expect(
          Refuses(writer->SetMeta(key, "1"), absl::StatusCode::kInvalidArgument, "the file's own"),
          std::string("The file's own key cannot be set: ") + key);
    Expect(
        writer->SetMeta("", "1").code() == absl::StatusCode::kInvalidArgument &&
            writer->SetMeta("two\nlines", "1").code() == absl::StatusCode::kInvalidArgument &&
            writer->SetMeta(std::string("nul\0", 4), "1").code() == absl::StatusCode::kInvalidArgument &&
            writer->SetMeta(std::string(129, 'k'), "1").code() == absl::StatusCode::kInvalidArgument &&
            writer->SetMeta("long", std::string(65537, 'v')).code() == absl::StatusCode::kInvalidArgument,
        "A key is 1 to 128 bytes on one line, a value at most 65536 bytes");
    Fine(writer->SetMeta(std::string(128, 'k'), std::string(65536, 'v')), "the longest key and value");
    Fine(writer->WriteTracks(made.tracks10, made.play, made.periods), "the tracks");
    Fine(writer->Complete(), "complete");
  }
  Expect(
      Take(ReadEvidenceMeta(work), "the meta rows")[std::string(128, 'k')].size() == 65536,
      "The longest row reads back");
  // A binding is checked before a file is made: nothing is created for one that cannot be.
  const fs::path never = directory / "never.sqlite-work";
  for (const auto& bad :
       std::vector<EvidenceMeta>{{{"complete", "1"}}, {{"", "1"}}, {{"a\nb", "1"}}, {{"binding", "x"}}})
    Expect(
        EvidenceWriter::Open(never, bad).status().code() == absl::StatusCode::kInvalidArgument && !fs::exists(never),
        "A binding with a key nobody may set makes no file");
  // No binding at all is a binding too.
  const fs::path unbound = directory / "unbound.sqlite-work";
  { auto writer = Open(unbound, {}); }
  Expect(Open(unbound, {})->instants() == 0, "A file made without a binding opens without one");
  Expect(
      Refuses(
          EvidenceWriter::Open(unbound, Binding()).status(), absl::StatusCode::kFailedPrecondition, "was not bound to"),
      "And not with one");
}

// ---- Only a complete file is published.

void Publication() {
  const fs::path directory = Scratch("publication");
  const fs::path work = directory / "work.sqlite-work";
  const fs::path part = directory / "shifts-3.part", destination = directory / "shifts-3.evidence";
  const Evidence made = MadeUp(12);
  {
    auto writer = Open(work);
    AppendRange(*writer, made, 0, 12, 4);
    Expect(
        Refuses(writer->Complete(), absl::StatusCode::kFailedPrecondition, "tracks"),
        "A file without its tracks cannot be completed");
    Fine(writer->WriteTracks(made.tracks10, made.play, made.periods), "the tracks");
    Fine(writer->Commit(), "a commit");
    // Everything is in and committed, and the file is not complete: it is not published.
    Expect(
        Refuses(PublishEvidence(work, part, destination), absl::StatusCode::kFailedPrecondition, "not complete"),
        "A file that is not complete is not published");
    Expect(Listing(directory) == std::set<std::string>{"work.sqlite-work"}, "And nothing is written for it");
    Fine(writer->Complete(), "complete");
  }
  Expect(
      PublishEvidence(directory / "absent", part, destination).code() == absl::StatusCode::kNotFound,
      "A work file that is not there is said to be missing");
  Expect(
      PublishEvidence(work, directory / "missing" / "part", destination).code() == absl::StatusCode::kNotFound &&
          !fs::exists(destination),
      "A staging name in no directory fails, and nothing is published");
  Expect(
      Refuses(PublishEvidence(work, work, destination), absl::StatusCode::kInvalidArgument, "onto itself") &&
          Refuses(PublishEvidence(work, part, work), absl::StatusCode::kInvalidArgument, "onto itself"),
      "A work file is not published onto itself");
  Expect(Take(ReadEvidence(work), "the work file is whole").instants.size() == 12, "And is whole after those refusals");
  // A staging file and a destination that are there are replaced.
  std::ofstream(part) << "what a process that died left";
  std::ofstream(destination) << "an older file";
  Fine(PublishEvidence(work, part, destination), "publication replaces");
  Expect(
      Listing(directory) == std::set<std::string>({"work.sqlite-work", "shifts-3.evidence"}) &&
          Bytes(destination) == Bytes(work),
      "The destination is the new file and the staging name is gone");
  Expect(Difference(made, Take(ReadEvidence(destination), "the published file reads")).empty(), "It reads as written");
  // A destination that cannot be renamed onto: a directory with something in it.
  const fs::path blocked = directory / "blocked";
  fs::create_directories(blocked / "inside");
  Expect(
      !PublishEvidence(work, part, blocked).ok() && !fs::exists(part),
      "A destination that cannot be replaced fails, and the staging file is removed");
  // The staging file must not be a link out of the place the caller named.
  fs::create_symlink(directory / "elsewhere", part);
  Expect(
      !PublishEvidence(work, part, destination).ok() && !fs::exists(directory / "elsewhere"),
      "A staging name that is a link is not written through");
  fs::remove(part);
  // A file that only looks complete: something that is no evidence under the work file's name.
  const fs::path other = directory / "other.sqlite-work";
  Sql(other,
      "PRAGMA application_id=1213027156; PRAGMA user_version=1; CREATE TABLE meta (key TEXT, value TEXT); "
      "INSERT INTO meta VALUES ('complete', '1');");
  Expect(
      Refuses(
          PublishEvidence(other, part, directory / "other.evidence"),
          absl::StatusCode::kFailedPrecondition,
          "application id") &&
          !fs::exists(directory / "other.evidence"),
      "A file of another kind is not published, complete or not");
}

// ---- A published file is read without a write.

void ReadOnly() {
  const fs::path directory = Scratch("read-only");
  const fs::path work = directory / "work.sqlite-work";
  const fs::path home = directory / "game";
  fs::create_directories(home);
  const fs::path file = home / "shifts-3.evidence";
  const Evidence made = MadeUp(20);
  WriteWhole(work, made);
  Fine(PublishEvidence(work, home / "part", file), "published");
  // Neither the file nor its directory can be written.
  fs::permissions(file, fs::perms::owner_read | fs::perms::group_read | fs::perms::others_read);
  fs::permissions(home, fs::perms::owner_read | fs::perms::owner_exec);
  const auto read = ReadEvidence(file);
  const auto meta = ReadEvidenceMeta(file);
  const std::set<std::string> listing = Listing(home);
  fs::permissions(home, fs::perms::owner_all);
  fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write);
  Fine(read.status(), "a file that cannot be written reads");
  Fine(meta.status(), "and its meta rows");
  Expect(Difference(made, *read).empty(), "A read-only file reads as written");
  Expect(
      listing == std::set<std::string>{"shifts-3.evidence"},
      "Reading leaves no -journal, -wal or -shm beside a published file");

  // A file that was switched to SQLite's write-ahead mode would get two files beside it from any reader. It
  // is refused before SQLite opens it.
  const fs::path ahead = directory / "ahead";
  fs::create_directories(ahead);
  const fs::path switched = ahead / "shifts-3.evidence";
  fs::copy_file(file, switched);
  Sql(switched, "PRAGMA journal_mode=WAL; INSERT INTO meta VALUES ('written.in.wal', '1');");
  Require(Listing(ahead) == std::set<std::string>{"shifts-3.evidence"}, "SQLite tidied its own files away");
  const std::string header = Bytes(switched).substr(0, 20);
  Require(header[18] == 2 && header[19] == 2, "The file is in write-ahead mode");
  Expect(
      Refuses(ReadEvidence(switched).status(), absl::StatusCode::kFailedPrecondition, "write-ahead") &&
          Refuses(ReadEvidenceMeta(switched).status(), absl::StatusCode::kFailedPrecondition, "write-ahead"),
      "A file in write-ahead mode is refused by name");
  Expect(Listing(ahead) == std::set<std::string>{"shifts-3.evidence"}, "And nothing appears beside it");
  Expect(
      Refuses(
          EvidenceWriter::Open(switched, Binding()).status(),
          absl::StatusCode::kFailedPrecondition,
          "journalled as wal"),
      "A writer does not continue such a file either");
  Expect(
      Refuses(
          PublishEvidence(switched, ahead / "part", ahead / "again.evidence"),
          absl::StatusCode::kFailedPrecondition,
          "write-ahead"),
      "And it is not published");
}

// ---- What a reader refuses.

void ReaderRefusals() {
  const fs::path directory = Scratch("refusals");
  const fs::path work = directory / "work.sqlite-work";
  const Evidence made = MadeUp(20);
  WriteWhole(work, made);
  int copies = 0;
  // A copy of the good file, changed by SQL.
  const auto changed = [&](const std::string& sql) {
    const fs::path copy = directory / ("changed-" + std::to_string(copies++) + ".evidence");
    fs::copy_file(work, copy);
    Sql(copy, sql);
    return copy;
  };
  const auto refuses =
      [](const fs::path& file, absl::StatusCode code, const std::string& words, const std::string& what) {
        const auto read = ReadEvidence(file);
        Expect(
            Refuses(read.status(), code, words) &&
                read.status().message().find(file.string()) != std::string_view::npos,
            what + ": " + read.status().ToString());
      };

  Expect(
      ReadEvidence(directory / "absent.evidence").status().code() == absl::StatusCode::kNotFound &&
          ReadEvidenceMeta(directory / "absent.evidence").status().code() == absl::StatusCode::kNotFound,
      "A file that is not there is said to be missing");
  const fs::path words = directory / "words.evidence";
  std::ofstream(words) << std::string(4096, 'x');
  refuses(words, absl::StatusCode::kFailedPrecondition, "no SQLite database", "A file of anything else is no evidence");
  const fs::path stub = directory / "stub.evidence";
  std::ofstream(stub) << "SQLite format 3";
  refuses(
      stub, absl::StatusCode::kFailedPrecondition, "no SQLite database", "A file shorter than SQLite's header is none");
  const fs::path nothing = directory / "nothing.evidence";
  std::ofstream(nothing) << "";
  refuses(nothing, absl::StatusCode::kFailedPrecondition, "no SQLite database", "Nor is an empty file");

  // Another application id: the telemetry database's own.
  const fs::path telemetry = directory / "telemetry.evidence";
  Sql(telemetry, "PRAGMA application_id=1213027156; PRAGMA user_version=1; CREATE TABLE meta (key TEXT, value TEXT);");
  refuses(
      telemetry,
      absl::StatusCode::kFailedPrecondition,
      "its application id is 1213027156",
      "A telemetry database is no evidence");
  refuses(
      changed("PRAGMA application_id=0"),
      absl::StatusCode::kFailedPrecondition,
      "its application id is 0",
      "A file without an application id is no evidence");
  refuses(
      changed("PRAGMA user_version=2"),
      absl::StatusCode::kFailedPrecondition,
      "of version 2; this build reads version 1",
      "Evidence of another version is refused by its version");
  refuses(
      changed("PRAGMA user_version=0"),
      absl::StatusCode::kFailedPrecondition,
      "of version 0",
      "And so is evidence of no version");

  // A file whose scan did not finish.
  refuses(
      changed("DELETE FROM meta WHERE key = 'complete'"),
      absl::StatusCode::kFailedPrecondition,
      "not complete",
      "A file without its mark is not complete");
  refuses(
      changed("UPDATE meta SET value = '0' WHERE key = 'complete'"),
      absl::StatusCode::kFailedPrecondition,
      "not complete",
      "Nor is one whose mark says no");
  const fs::path unfinished = directory / "unfinished.sqlite-work";
  {
    auto writer = Open(unfinished);
    AppendRange(*writer, made, 0, 20, 20);
    Fine(writer->WriteTracks(made.tracks10, made.play, made.periods), "the tracks");
    Fine(writer->Commit(), "a commit");
  }
  refuses(
      unfinished, absl::StatusCode::kFailedPrecondition, "not complete", "A scan's work file that was never completed");
  Expect(
      Refuses(ReadEvidenceMeta(unfinished).status(), absl::StatusCode::kFailedPrecondition, "not complete"),
      "Its meta rows are not read either");

  // What the tables rule out.
  refuses(
      changed("UPDATE looks SET colour = x'0011' WHERE k = 3"),
      absl::StatusCode::kDataLoss,
      "colour",
      "A colour of another size");
  refuses(
      changed("UPDATE instants SET looks = looks + 1 WHERE k = 2"),
      absl::StatusCode::kDataLoss,
      "instant 2 states",
      "An instant that states more looks than it has");
  refuses(
      changed("UPDATE instants SET looks = looks - 1 WHERE k = 2"),
      absl::StatusCode::kDataLoss,
      "instant 2 states",
      "An instant that states fewer");
  refuses(
      changed("UPDATE instants SET looks = -1 WHERE k = 0"),
      absl::StatusCode::kDataLoss,
      "instant 0 states -1",
      "An instant with fewer looks than none");
  refuses(
      changed("DELETE FROM instants WHERE k = 4"),
      absl::StatusCode::kDataLoss,
      "instant 4 is numbered 5",
      "Instants that are not numbered from 0 on");
  refuses(
      changed("UPDATE instants SET k = 100 WHERE k = 19"),
      absl::StatusCode::kDataLoss,
      "instant 19 is numbered 100",
      "An instant numbered past the end");
  refuses(
      changed("DELETE FROM instants WHERE k = 19"),
      absl::StatusCode::kDataLoss,
      "a look is of instant 19",
      "A look of an instant the file lacks");
  refuses(
      changed("UPDATE looks SET k = -1 WHERE k = 19"),
      absl::StatusCode::kDataLoss,
      "a look is of instant -1",
      "A look of an instant before the first");
  refuses(
      changed("INSERT INTO reads VALUES (3, 999, 'stock', 'band', 1, 0, '17', 0.9, 1, 2)"),
      absl::StatusCode::kDataLoss,
      "a read is of look 999 of instant 3",
      "A read of a look the file lacks");
  refuses(
      changed("INSERT INTO reads VALUES (99, 0, 'stock', 'band', 1, 0, '17', 0.9, 1, 2)"),
      absl::StatusCode::kDataLoss,
      "a read is of look 0 of instant 99",
      "A read past the last look");
  refuses(
      changed("UPDATE reads SET text = '123456789' WHERE k = 5"),
      absl::StatusCode::kDataLoss,
      "longer than a reader takes",
      "A read's text of nine bytes");
  refuses(
      changed("UPDATE reads SET reader = reader || '" + std::string(28, 'r') + "' WHERE k = 5"),
      absl::StatusCode::kDataLoss,
      "longer than a reader takes",
      "A reader's id of 33 bytes");
  refuses(
      changed("UPDATE reads SET band = band || '" + std::string(29, 'b') + "' WHERE k = 5"),
      absl::StatusCode::kDataLoss,
      "longer than a reader takes",
      "A band's name of 33 bytes");
  refuses(
      changed("INSERT INTO play VALUES (1, 1)"),
      absl::StatusCode::kDataLoss,
      "stretch 0 of the play",
      "A stretch of no length");
  refuses(
      changed("INSERT INTO play VALUES (20000000000, 30000000000)"),
      absl::StatusCode::kDataLoss,
      "stretch 1 of the play",
      "A stretch that begins inside the one before it");
  refuses(
      changed("UPDATE periods SET number = 7 WHERE number = 3"),
      absl::StatusCode::kDataLoss,
      "period 3 is numbered 7",
      "Periods that are not numbered from 1 on");
  refuses(
      changed("UPDATE periods SET end_ns = start_ns WHERE number = 2"),
      absl::StatusCode::kDataLoss,
      "period 2",
      "A period of no length");
  refuses(changed("DROP TABLE tracks10"), absl::StatusCode::kDataLoss, "tracks10", "A file without one of its tables");
  // What the tables allow reads: a stretch that begins where the one before it ends, a text of eight bytes.
  Expect(
      ReadEvidence(changed("INSERT INTO play VALUES (50000000000, 60000000000)")).ok() &&
          ReadEvidence(changed(
                           "UPDATE reads SET text = '12345678', reader = substr(reader || '" + std::string(32, 'r') +
                           "', 1, 32) WHERE k = 5"))
              .ok(),
      "What the tables allow is read");

  // What a reader takes at most. The made-up file within limits of exactly its size, and one less of each.
  EvidenceLimits fit;
  fit.instants = static_cast<int64_t>(made.instants.size());
  fit.looks_an_instant = 12;
  fit.looks = static_cast<int64_t>(made.looks.size());
  fit.reads = static_cast<int64_t>(made.reads.size());
  fit.tracks = static_cast<int64_t>(made.tracks10.size());
  fit.play_stretches = static_cast<int64_t>(made.play.size());
  fit.periods = static_cast<int64_t>(made.periods.size());
  const EvidenceMeta meta = Take(ReadEvidenceMeta(work), "the meta rows");
  fit.meta_rows = static_cast<int64_t>(meta.size());
  fit.meta_key_bytes = 0;
  fit.meta_value_bytes = 0;
  for (const auto& [key, value] : meta) {
    fit.meta_key_bytes = std::max(fit.meta_key_bytes, key.size());
    fit.meta_value_bytes = std::max(fit.meta_value_bytes, value.size());
  }
  fit.name_bytes = 6; // "pinned"
  fit.text_bytes = 2;
  Expect(
      Difference(made, Take(ReadEvidence(work, fit), "the file reads within limits of its own size")).empty(),
      "A file of exactly the limits' size is read");
  Expect(Take(ReadEvidenceMeta(work, fit), "and its meta rows") == meta, "And so are its meta rows");
  const auto over = [&](int64_t EvidenceLimits::*limit, absl::StatusCode code, const std::string& words) {
    EvidenceLimits less = fit;
    less.*limit -= 1;
    const auto read = ReadEvidence(work, less);
    Expect(Refuses(read.status(), code, words), "One less than the file holds is refused: " + read.status().ToString());
  };
  over(&EvidenceLimits::instants, absl::StatusCode::kFailedPrecondition, "holds more than 19 instants");
  over(&EvidenceLimits::looks, absl::StatusCode::kFailedPrecondition, " looks");
  over(&EvidenceLimits::reads, absl::StatusCode::kFailedPrecondition, " reads");
  over(
      &EvidenceLimits::tracks,
      absl::StatusCode::kFailedPrecondition,
      "holds more than 499 rows of the ten-a-second tracks");
  over(&EvidenceLimits::play_stretches, absl::StatusCode::kFailedPrecondition, "holds more than 4 stretches of play");
  over(&EvidenceLimits::periods, absl::StatusCode::kFailedPrecondition, "holds more than 2 periods");
  over(&EvidenceLimits::meta_rows, absl::StatusCode::kFailedPrecondition, " meta rows");
  over(&EvidenceLimits::looks_an_instant, absl::StatusCode::kDataLoss, "states 12 looks");
  const auto longer = [&](size_t EvidenceLimits::*limit, absl::StatusCode code, const std::string& words) {
    EvidenceLimits less = fit;
    less.*limit -= 1;
    const auto read = ReadEvidence(work, less);
    Expect(
        Refuses(read.status(), code, words),
        "One byte less than the file holds is refused: " + read.status().ToString());
    return less;
  };
  const EvidenceLimits short_key =
      longer(&EvidenceLimits::meta_key_bytes, absl::StatusCode::kFailedPrecondition, "meta row longer");
  longer(&EvidenceLimits::meta_value_bytes, absl::StatusCode::kFailedPrecondition, "meta row longer");
  longer(&EvidenceLimits::name_bytes, absl::StatusCode::kDataLoss, "longer than a reader takes");
  longer(&EvidenceLimits::text_bytes, absl::StatusCode::kDataLoss, "longer than a reader takes");
  Expect(
      Refuses(ReadEvidenceMeta(work, short_key).status(), absl::StatusCode::kFailedPrecondition, "meta row longer"),
      "The meta rows alone are held to the limits too");
  // The limits a caller does not name are the header's.
  const EvidenceLimits limits;
  Expect(
      limits.instants == 131072 && limits.looks_an_instant == 1024 && limits.looks == 2097152 &&
          limits.reads == 8388608 && limits.tracks == 8388608 && limits.play_stretches == 4096 &&
          limits.periods == 16 && limits.meta_rows == 4096 && limits.meta_key_bytes == 128 &&
          limits.meta_value_bytes == 65536 && limits.name_bytes == 32 && limits.text_bytes == 8,
      "The limits of a caller that names none");
}

// ---- What a writer refuses.

void WriterRefusals() {
  const fs::path directory = Scratch("writer");
  const fs::path work = directory / "work.sqlite-work";
  const Evidence made = MadeUp(12);
  auto writer = Open(work);
  AppendRange(*writer, made, 0, 5, 2);
  const EvidenceInstant instant = made.instants[5];
  const std::vector<EvidenceLook> looks = LooksOf(made, 5);
  const std::vector<EvidenceRead> reads = ReadsOf(made, 5);
  Require(looks.size() >= 4 && reads.size() >= 2, "The sixth instant has looks and reads to change");
  const auto refused = [&](const EvidenceInstant& changed_instant,
                           const std::vector<EvidenceLook>& changed_looks,
                           const std::vector<EvidenceRead>& changed_reads,
                           const std::string& words,
                           const std::string& what) {
    const auto status = writer->AppendInstant(changed_instant, changed_looks, changed_reads);
    Expect(
        Refuses(status, absl::StatusCode::kInvalidArgument, words) && writer->instants() == 5,
        what + ": " + status.ToString());
  };
  {
    EvidenceInstant other = instant;
    other.k = 6;
    refused(other, looks, reads, "Instant 6 cannot be added: the next instant is 5", "An instant that is not the next");
    other.k = 4;
    refused(other, looks, reads, "Instant 4 cannot be added", "An instant that is in already");
    other = instant;
    other.looks += 1;
    refused(
        other,
        looks,
        reads,
        "it states " + std::to_string(other.looks) + " looks and comes with",
        "A count that is not the looks'");
    other = instant;
    other.angle_deg = kNoEvidenceValue;
    refused(other, looks, reads, "instants.angle_deg", "An angle that is no number");
  }
  {
    auto changed = looks;
    changed[1].k = 4;
    refused(instant, changed, reads, "a look of instant 4 came with it", "A look of another instant");
    changed = looks;
    changed[2].ordinal = changed[1].ordinal;
    refused(instant, changed, reads, "does not come after the look before it", "Two looks of one ordinal");
    changed = looks;
    std::swap(changed[0], changed[1]);
    refused(instant, changed, reads, "does not come after the look before it", "Looks out of order");
    changed = looks;
    changed[0].ordinal = -1;
    refused(instant, changed, reads, "look -1", "A look before the first");
    for (double EvidenceLook::*member :
         {&EvidenceLook::left,
          &EvidenceLook::top,
          &EvidenceLook::width,
          &EvidenceLook::height,
          &EvidenceLook::score,
          &EvidenceLook::source_height,
          &EvidenceLook::inside_box,
          &EvidenceLook::velocity_dt}) {
      changed = looks;
      changed[3].*member = kNoEvidenceValue;
      refused(instant, changed, reads, "NOT NULL constraint failed: looks.", "A look's number that may not be none");
    }
  }
  {
    auto changed = reads;
    changed[0].k = 4;
    refused(instant, looks, changed, "a read of instant 4 came with it", "A read of another instant");
    changed = reads;
    changed[0].ordinal = 9999;
    refused(instant, looks, changed, "a read is of look 9999, which did not come with it", "A read of no look");
    changed = reads;
    changed.push_back(changed[1]);
    refused(
        instant,
        looks,
        changed,
        "UNIQUE constraint failed: reads.",
        "A second read of one look by one reader in one band");
    changed = reads;
    changed[1].reader = "";
    refused(instant, looks, changed, "a reader's id and a band's name are 1 to 32 bytes", "A reader without a name");
    changed[1].reader = std::string(33, 'r');
    refused(instant, looks, changed, "are 1 to 32 bytes", "A reader's id of 33 bytes");
    changed = reads;
    changed[1].band = "";
    refused(instant, looks, changed, "are 1 to 32 bytes", "A band without a name");
    changed[1].band = std::string(33, 'b');
    refused(instant, looks, changed, "are 1 to 32 bytes", "A band's name of 33 bytes");
    changed = reads;
    changed[1].text = "123456789";
    refused(instant, looks, changed, "a read's text is at most 8 bytes", "A text of nine bytes");
    for (double EvidenceRead::*member : {&EvidenceRead::inside, &EvidenceRead::confidence}) {
      changed = reads;
      changed[1].*member = kNoEvidenceValue;
      refused(instant, looks, changed, "NOT NULL constraint failed: reads.", "A read's number that may not be none");
    }
  }
  // After all of that the instant goes in as it is, the longest names with it, and the file is the one an
  // untroubled writer makes.
  {
    auto changed = reads;
    changed[1].reader = std::string(32, 'r');
    changed[1].band = std::string(32, 'b');
    changed[1].text = "12345678";
    const fs::path longest = directory / "longest.sqlite-work";
    auto other = Open(longest);
    AppendRange(*other, made, 0, 5, 2);
    Fine(other->AppendInstant(instant, looks, changed), "the longest names are taken");
  }
  Fine(Append(*writer, made, 5), "the instant goes in unchanged");
  AppendRange(*writer, made, 6, 12, 4);

  // The tracks, the play and the periods.
  const auto tracks_refused = [&](const std::vector<EvidenceTrack>& tracks,
                                  const std::vector<EvidenceStretch>& play,
                                  const std::vector<EvidencePeriod>& periods,
                                  const std::string& words) {
    const auto status = writer->WriteTracks(tracks, play, periods);
    Expect(
        Refuses(status, absl::StatusCode::kInvalidArgument, words) && !writer->has_tracks(),
        words + ": " + status.ToString());
  };
  {
    auto tracks = made.tracks10;
    std::swap(tracks[3], tracks[4]);
    tracks_refused(
        tracks, made.play, made.periods, "Row 4 of the ten-a-second tracks does not come after the row before it");
    tracks = made.tracks10;
    tracks[4] = tracks[3];
    tracks_refused(tracks, made.play, made.periods, "Row 4 of the ten-a-second tracks");
    tracks = made.tracks10;
    tracks[7].score = kNoEvidenceValue;
    tracks_refused(tracks, made.play, made.periods, "NOT NULL constraint failed: tracks10.score");
    auto play = made.play;
    play[2].end_ns = play[2].start_ns;
    tracks_refused(made.tracks10, play, made.periods, "Stretch 2 of the play is empty");
    play = made.play;
    play[3].start_ns = play[2].end_ns - 1;
    tracks_refused(made.tracks10, play, made.periods, "Stretch 3 of the play");
    auto periods = made.periods;
    periods[1].number = 3;
    tracks_refused(made.tracks10, made.play, periods, "Period 2 is numbered otherwise");
    periods = made.periods;
    periods[0].end_ns = periods[0].start_ns;
    tracks_refused(made.tracks10, made.play, periods, "Period 1");
  }
  // Stretches may touch, and a run may have no play at all.
  auto touching = made.play;
  touching[1].start_ns = touching[0].end_ns;
  Fine(writer->WriteTracks(made.tracks10, touching, made.periods), "stretches that touch are taken");
  Fine(writer->Complete(), "complete");
  Evidence expected = made;
  expected.play = touching;
  Expect(
      Difference(expected, Take(ReadEvidence(work), "the file reads")).empty(),
      "What was refused left no trace in the file");
  const fs::path bare = directory / "bare.sqlite-work";
  {
    auto none = Open(bare);
    Fine(none->WriteTracks({}, {}, {}), "no tracks, no play and no period are tracks all the same");
    Fine(none->Complete(), "complete");
  }
  const Evidence empty = Take(ReadEvidence(bare), "a file without an instant reads");
  Expect(
      empty.instants.empty() && empty.looks.empty() && empty.tracks10.empty() && empty.play.empty(),
      "A complete file may hold no instant");

  // What a writer puts in at most.
  EvidenceLimits small;
  small.instants = 3;
  small.looks_an_instant = 12;
  small.looks = 30;
  small.reads = 40;
  small.tracks = 499;
  small.play_stretches = 4;
  small.periods = 2;
  small.meta_rows = 7; // a binding of three keys, one row a scan sets, and the file's own three
  small.meta_key_bytes = 10;
  small.meta_value_bytes = 12;
  small.name_bytes = 5;
  small.text_bytes = 1;
  const EvidenceMeta tiny = {{"a", "1"}, {"b", "2"}, {"c", "3"}};
  const fs::path bounded = directory / "bounded.sqlite-work";
  Expect(
      Refuses(
          EvidenceWriter::Open(bounded, {{"a", "1"}, {"b", "2"}, {"c", "3"}, {"d", "4"}, {"e", "5"}}, small).status(),
          absl::StatusCode::kInvalidArgument,
          "A binding holds at most 4 keys") &&
          Refuses(
              EvidenceWriter::Open(bounded, {{"a-key-of-11", "1"}}, small).status(),
              absl::StatusCode::kInvalidArgument,
              "1 to 10 bytes") &&
          Refuses(
              EvidenceWriter::Open(bounded, {{"a", "a value of 13"}}, small).status(),
              absl::StatusCode::kInvalidArgument,
              "more than 12 bytes") &&
          Refuses(
              EvidenceWriter::Open(bounded, {{"aaaaaa", "1"}, {"b", "2"}, {"c", "3"}, {"d", "4"}}, small).status(),
              absl::StatusCode::kInvalidArgument,
              "A binding's keys hold at most 12 bytes, a line each") &&
          !fs::exists(bounded),
      "A binding is held to the limits before a file is made");
  const auto too_much = [&](const absl::Status& status, const std::string& words) {
    Expect(Refuses(status, absl::StatusCode::kInvalidArgument, words), words + ": " + status.ToString());
  };
  {
    // Limits without room for the file's own three rows make no file: two rows, a key of seven bytes, a
    // value of none. With exactly that room a file is made, takes no row of a scan's, opens again and reads.
    const auto limits = [](int64_t rows, size_t key_bytes, size_t value_bytes) {
      EvidenceLimits least;
      least.meta_rows = rows;
      least.meta_key_bytes = key_bytes;
      least.meta_value_bytes = value_bytes;
      return least;
    };
    const fs::path file = directory / "least.sqlite-work";
    const std::string room =
        "Evidence limits need room for a file's own meta rows: 3 rows, a key of 8 bytes and a value of 1 byte";
    for (const EvidenceLimits& without : {limits(2, 8, 1), limits(3, 7, 1), limits(3, 8, 0)})
      too_much(EvidenceWriter::Open(file, {}, without).status(), room);
    Expect(!fs::exists(file), "Limits without room for a file's own meta rows make no file");
    const EvidenceLimits least = limits(3, 8, 1);
    too_much(EvidenceWriter::Open(file, {{"a", "1"}}, least).status(), "A binding holds at most 0 keys");
    {
      auto none = Take(EvidenceWriter::Open(file, {}, least), "a writer with room for the file's own rows alone");
      too_much(none->SetMeta("a", "1"), "The evidence key a is one meta row too many: a scan writes at most 0");
      Fine(none->WriteTracks({}, {}, {}), "the tracks' mark");
      Fine(none->Complete(), "the file's mark");
    }
    const auto again = EvidenceWriter::Open(file, {}, least);
    const auto meta = ReadEvidenceMeta(file, least);
    Expect(
        again.ok() && (*again)->complete() && meta.ok() && meta->size() == 3 && ReadEvidence(file, least).ok(),
        "A file of its own three rows opens again and reads under limits of three rows: " + again.status().ToString() +
            " " + meta.status().ToString());
  }
  {
    // A binding of as many keys as the limits take, whose keys are together as long as a value may be: the
    // file takes no row of the scan's beside them, and opens again and reads under the same limits.
    const EvidenceMeta four = {{"aaaaa", "1"}, {"b", "2"}, {"c", "3"}, {"d", "4"}};
    const fs::path file = directory / "four.sqlite-work";
    {
      auto full = Take(EvidenceWriter::Open(file, four, small), "a binding that fills the limits");
      too_much(full->SetMeta("e", "1"), "The evidence key e is one meta row too many: a scan writes at most 4");
      Fine(full->WriteTracks({}, {}, {}), "the tracks' mark");
      Fine(full->Complete(), "the file's mark");
    }
    const auto again = EvidenceWriter::Open(file, four, small);
    const auto meta = ReadEvidenceMeta(file, small);
    Expect(
        again.ok() && (*again)->complete() && meta.ok() && meta->size() == 7 &&
            meta->at(evidence_key::kBinding) == "aaaaa\nb\nc\nd\n" && ReadEvidence(file, small).ok(),
        "A file whose binding fills the limits opens again and reads under them: " + again.status().ToString() + " " +
            meta.status().ToString());
  }
  auto limited = Take(EvidenceWriter::Open(bounded, tiny, small), "a writer with small limits");
  const auto one = [&](int64_t k,
                       size_t count,
                       const std::string& reader = "stock",
                       const std::string& text = "7",
                       bool read = true) {
    EvidenceInstant made_up = made.instants[static_cast<size_t>(k)];
    made_up.looks = static_cast<int64_t>(count);
    std::vector<EvidenceLook> some;
    std::vector<EvidenceRead> read_twice;
    for (size_t j = 0; j < count; ++j) {
      EvidenceLook look = made.looks[0];
      look.k = k;
      look.ordinal = static_cast<int64_t>(j);
      some.push_back(look);
      for (const char* band : {"band", "torso"}) {
        EvidenceRead entry;
        entry.k = k;
        entry.ordinal = look.ordinal;
        entry.reader = reader;
        entry.band = band;
        entry.text = text;
        if (read)
          read_twice.push_back(entry);
      }
    }
    return limited->AppendInstant(made_up, some, read_twice);
  };
  too_much(one(0, 13), "an instant holds at most 12 looks");
  too_much(one(0, 2, "pinned"), "are 1 to 5 bytes");
  too_much(one(0, 2, "stock", "17"), "a read's text is at most 1 bytes");
  Fine(one(0, 12), "twelve looks and 24 reads");
  too_much(one(1, 9), "an evidence file holds at most 40 reads"); // 24 + 18 reads
  Fine(one(1, 8), "eight more looks and 16 more reads: 20 and 40");
  too_much(one(2, 11, "stock", "7", false), "an evidence file holds at most 30 looks");
  Fine(one(2, 10, "stock", "7", false), "ten more looks without a read: 30");
  too_much(one(3, 0), "an evidence file holds at most 3 instants");
  too_much(limited->WriteTracks(made.tracks10, {}, {}), "at most 499 rows of the ten-a-second tracks");
  too_much(limited->WriteTracks({}, made.play, {}), "at most 4 stretches of play");
  too_much(limited->WriteTracks({}, {}, made.periods), "at most 2 periods");
  too_much(limited->SetMeta("a-key-of-11", "1"), "1 to 10 bytes");
  too_much(limited->SetMeta("d", "a value of 13"), "more than 12 bytes");
  // The scan's rows: the binding's three and one more. That one is set again in its place; another is one
  // too many, committed or not.
  Fine(limited->SetMeta("d", "4"), "the one row of the scan's that the limits have room for");
  Fine(limited->SetMeta("d", "twelve bytes"), "the same row again, with a value of twelve bytes");
  too_much(limited->SetMeta("e", "1"), "The evidence key e is one meta row too many: a scan writes at most 4");
  Fine(limited->Commit(), "a commit");
  too_much(limited->SetMeta("e", "1"), "The evidence key e is one meta row too many: a scan writes at most 4");
  Fine(limited->SetMeta("d", "5"), "the row that is in, set once more");
  Fine(
      limited->WriteTracks(
          std::vector<EvidenceTrack>(made.tracks10.begin(), made.tracks10.end() - 1),
          std::vector<EvidenceStretch>(made.play.begin(), made.play.end() - 1),
          std::vector<EvidencePeriod>(made.periods.begin(), made.periods.end() - 1)),
      "tracks, play and periods of exactly the limits' size");
  Fine(limited->Complete(), "the file's mark");
  {
    // What a writer put in under its limits, the next writer and a reader take under the same: every count
    // is the limits' own.
    const auto again = EvidenceWriter::Open(bounded, tiny, small);
    Expect(
        again.ok() && (*again)->complete() && (*again)->instants() == 3,
        "A file filled to its writer's limits opens again under them: " + again.status().ToString());
    const auto taken = ReadEvidence(bounded, small);
    Expect(
        taken.ok() && taken->meta.size() == 7 && taken->meta.at("d") == "5" && taken->instants.size() == 3 &&
            taken->looks.size() == 30 && taken->reads.size() == 40 && taken->tracks10.size() == 499 &&
            taken->play.size() == 4 && taken->periods.size() == 2,
        "And a reader under the writer's limits takes all of it: " + taken.status().ToString());
  }
  {
    // A file that is opened again knows the scan's rows that are in: the row that is in is set again, and a
    // new one is one too many.
    const fs::path file = directory / "resumed.sqlite-work";
    {
      auto first = Take(EvidenceWriter::Open(file, tiny, small), "a work file with small limits");
      Fine(first->SetMeta("d", "4"), "the scan's one row");
      Fine(first->Commit(), "a commit");
    }
    auto next = Take(EvidenceWriter::Open(file, tiny, small), "the work file again");
    Fine(next->SetMeta("d", "5"), "the row that is in, set again");
    too_much(next->SetMeta("e", "1"), "The evidence key e is one meta row too many: a scan writes at most 4");
  }

  // What is no work file is not continued, and is left as it is.
  const fs::path words = directory / "words.sqlite-work";
  std::ofstream(words) << std::string(4096, 'x');
  Expect(
      !EvidenceWriter::Open(words, Binding()).ok() && Bytes(words) == std::string(4096, 'x'),
      "A file of anything else is not taken for a work file, and not touched");
  const fs::path telemetry = directory / "telemetry.sqlite-work";
  Sql(telemetry, "PRAGMA application_id=1213027156; PRAGMA user_version=1; CREATE TABLE meta (key TEXT, value TEXT);");
  Expect(
      Refuses(
          EvidenceWriter::Open(telemetry, Binding()).status(),
          absl::StatusCode::kFailedPrecondition,
          "is not a shift evidence work file"),
      "A database of another kind is no work file");
  const fs::path newer = directory / "newer.sqlite-work";
  { auto none = Open(newer); }
  Sql(newer, "PRAGMA user_version=2");
  Expect(
      Refuses(
          EvidenceWriter::Open(newer, Binding()).status(),
          absl::StatusCode::kFailedPrecondition,
          "work file of version 2; this build writes version 1"),
      "A work file of another version is not continued");
  const fs::path unbound = directory / "unbound.sqlite-work";
  { auto none = Open(unbound); }
  Sql(unbound, "DELETE FROM meta WHERE key = 'binding'");
  Expect(
      Refuses(EvidenceWriter::Open(unbound, Binding()).status(), absl::StatusCode::kDataLoss, "bound to"),
      "A work file that does not say what it was bound to is damaged");
  const fs::path holed = directory / "holed.sqlite-work";
  { auto none = Open(holed); }
  Sql(holed, "DELETE FROM meta WHERE key = 'game.id'");
  Expect(
      Refuses(EvidenceWriter::Open(holed, Binding()).status(), absl::StatusCode::kDataLoss, "lacks the game.id"),
      "And so is one that lacks a row it was bound to");
  const fs::path gapped = directory / "gapped.sqlite-work";
  {
    auto some = Open(gapped);
    AppendRange(*some, made, 0, 6, 3);
  }
  Sql(gapped, "DELETE FROM looks WHERE k = 2; DELETE FROM reads WHERE k = 2; DELETE FROM instants WHERE k = 2");
  Expect(
      Refuses(
          EvidenceWriter::Open(gapped, Binding()).status(),
          absl::StatusCode::kDataLoss,
          "holds 5 instants, and the last is 5"),
      "And one whose instants do not run from 0 on");
  Expect(
      !EvidenceWriter::Open(directory / "no-such-directory" / "work", Binding()).ok(),
      "A work file in no directory cannot be made");
}

} // namespace

// ---- Corners: a file changed behind the library's back, a disk that takes no more, a careless caller.

// How many descriptors the process holds. Counting takes one itself, the same one every time.
size_t OpenDescriptors() {
  size_t count = 0;
  for (const auto& entry : fs::directory_iterator("/proc/self/fd")) {
    (void)entry;
    ++count;
  }
  return count;
}

// A small file by hand: three instants whose looks are numbered 0 and 1, 5 and 7, and 0, with one read a look.
Evidence Small() {
  Evidence evidence;
  const std::vector<std::vector<int64_t>> ordinals = {{0, 1}, {5, 7}, {0}};
  for (size_t k = 0; k < ordinals.size(); ++k) {
    EvidenceInstant instant{};
    instant.k = static_cast<int64_t>(k);
    instant.frame = instant.k * 30;
    instant.sample_id = instant.frame + 1;
    instant.pts_ns = instant.sample_id * 16683333;
    instant.archive_pts_ns = instant.pts_ns;
    instant.looks = static_cast<int64_t>(ordinals[k].size());
    evidence.instants.push_back(instant);
    for (const int64_t ordinal : ordinals[k]) {
      EvidenceLook look{};
      look.k = instant.k;
      look.ordinal = ordinal;
      look.track_id = static_cast<uint64_t>(100 + ordinal);
      look.height = 300;
      look.velocity_dt = 0.5;
      evidence.looks.push_back(look);
      EvidenceRead read{};
      read.k = instant.k;
      read.ordinal = ordinal;
      read.reader = "stock";
      read.band = "band";
      read.inside = 1;
      evidence.reads.push_back(read);
    }
  }
  // Names and a text of exactly the lengths a file may hold, for the last look: a second read of it, before
  // the first, since a file's reads come back by reader.
  EvidenceRead longest = evidence.reads.back();
  longest.reader = std::string(EvidenceLimits().name_bytes, 'r');
  longest.band = std::string(EvidenceLimits().name_bytes, 'b');
  longest.text = std::string(EvidenceLimits().text_bytes, '8');
  evidence.reads.insert(evidence.reads.end() - 1, longest);
  evidence.play = {{0, 10}};
  evidence.periods = {{1, 0, 10}};
  return evidence;
}

void Corners() {
  const fs::path directory = Scratch("corners");
  const fs::path small = directory / "small.evidence";
  WriteWhole(small, Small());
  Expect(
      Difference(Small(), Take(ReadEvidence(small), "the small file reads")).empty(),
      "A file made by hand reads as made");
  int copies = 0;
  const auto changed = [&](const fs::path& from, const std::string& sql) {
    const fs::path copy = directory / ("changed-" + std::to_string(copies++) + ".evidence");
    fs::copy_file(from, copy);
    if (!sql.empty())
      Sql(copy, sql);
    return copy;
  };
  // A status with this code and these words, and no others.
  const auto says = [](const absl::Status& status, absl::StatusCode code, const std::string& words) {
    return Refuses(status, code, words) && status.message() == words;
  };
  const auto reader =
      [&](const fs::path& file, absl::StatusCode code, const std::string& words, const std::string& what) {
        const absl::Status status = ReadEvidence(file).status();
        Expect(says(status, code, file.string() + words), what + ": " + status.ToString());
      };

  // The looks an instant states are counted, the first instant's too, and no instant states fewer than none.
  reader(
      changed(small, "UPDATE instants SET looks = 3 WHERE k = 0"),
      absl::StatusCode::kDataLoss,
      ": instant 0 states 3 looks and has 2",
      "The first instant's looks are counted");
  reader(
      changed(small, "UPDATE instants SET looks = -1 WHERE k = 2"),
      absl::StatusCode::kDataLoss,
      ": instant 2 states -1 looks",
      "An instant cannot state a negative number of looks");
  // A read belongs to a look of its own instant and number: not to the next look in the file, whether that
  // one has the read's number in another instant, another number in the read's instant, or is not there.
  const auto read_of = [](int k, int ordinal) {
    return "INSERT INTO reads VALUES (" + std::to_string(k) + ", " + std::to_string(ordinal) +
        ", 'stock', 'torso', 0.5, 0, '', 0.5, NULL, NULL)";
  };
  reader(
      changed(small, read_of(0, 5)),
      absl::StatusCode::kDataLoss,
      ": a read is of look 5 of instant 0, which the file does not have",
      "A read whose number the next instant's first look has");
  reader(
      changed(small, read_of(1, 6)),
      absl::StatusCode::kDataLoss,
      ": a read is of look 6 of instant 1, which the file does not have",
      "A read between two looks of its instant");
  reader(
      changed(small, read_of(2, 9)),
      absl::StatusCode::kDataLoss,
      ": a read is of look 9 of instant 2, which the file does not have",
      "A read after every look");

  // A journal beside a file: an empty one holds no transaction, any other does.
  const fs::path rest = changed(small, "");
  const fs::path journal = rest.string() + "-journal";
  std::ofstream(journal) << "";
  Expect(ReadEvidence(rest).ok() && ReadEvidenceMeta(rest).ok(), "A file with an empty journal beside it reads");
  std::ofstream(journal) << "x";
  reader(
      rest,
      absl::StatusCode::kFailedPrecondition,
      " has an unfinished transaction beside it (" + journal.filename().string() +
          "): it is a scan's work file that was interrupted",
      "A journal of one byte is an unfinished transaction");
  fs::remove(journal);
  // The header's two bytes of the journal mode, each by itself.
  for (const std::streamoff at : {18, 19}) {
    const fs::path copy = changed(small, "");
    {
      std::fstream out(copy, std::ios::in | std::ios::out | std::ios::binary);
      out.seekp(at);
      out.put(2);
    }
    reader(
        copy,
        absl::StatusCode::kFailedPrecondition,
        " is in SQLite's write-ahead mode; an evidence file is written with a rollback journal",
        "Byte " + std::to_string(at) + " of the header says write-ahead");
  }
  // A file cut right after the hundred bytes of its header is SQLite's to refuse; one cut within them is no
  // SQLite file.
  const std::string bytes = Bytes(small);
  const fs::path hundred = directory / "hundred.evidence", fewer = directory / "fewer.evidence";
  std::ofstream(hundred, std::ios::binary) << bytes.substr(0, 100);
  std::ofstream(fewer, std::ios::binary) << bytes.substr(0, 99);
  Expect(
      ReadEvidence(hundred).status().code() == absl::StatusCode::kDataLoss,
      "A file of a header alone is damaged: " + ReadEvidence(hundred).status().ToString());
  reader(
      fewer,
      absl::StatusCode::kFailedPrecondition,
      " is not a shift evidence file: it is no SQLite database",
      "A file of 99 bytes is no SQLite file");

  // A meta row as a whole number.
  const EvidenceMeta numbers = {{"big", "99999999999999999999"}, {"none", ""}, {"tail", "12x"}, {"fine", "-12"}};
  Expect(
      Take(EvidenceInteger(numbers, "fine"), "a whole number") == -12, "A meta row that is a whole number reads as it");
  for (const std::string key : {"big", "none", "tail"})
    Expect(
        says(
            EvidenceInteger(numbers, key).status(),
            absl::StatusCode::kInvalidArgument,
            "The evidence's " + key + " is not a whole number"),
        "A meta row that is too large, empty or more than a number is no whole number: " + key);
  Expect(
      says(EvidenceText(numbers, "absent").status(), absl::StatusCode::kNotFound, "The evidence has no absent") &&
          says(EvidenceInteger(numbers, "absent").status(), absl::StatusCode::kNotFound, "The evidence has no absent"),
      "A meta row that is not there is said to be missing");

  // A work file of anything else, and one in no directory.
  const fs::path words = directory / "words.sqlite-work";
  std::ofstream(words) << std::string(8192, 'x');
  const absl::Status garbage = EvidenceWriter::Open(words, Binding()).status();
  Expect(
      says(garbage, absl::StatusCode::kDataLoss, words.string() + ": file is not a database"),
      "A work file that is no SQLite file is damaged: " + garbage.ToString());
  const fs::path nowhere = directory / "missing" / "work.sqlite-work";
  const absl::Status unopened = EvidenceWriter::Open(nowhere, Binding()).status();
  Expect(
      says(unopened, absl::StatusCode::kUnknown, "Cannot open " + nowhere.string() + ": unable to open database file"),
      "A work file in no directory cannot be opened: " + unopened.ToString());

  // A work file under a binding of one key, with five rows of its own.
  const EvidenceMeta one_key = {{evidence_key::kRunId, "run-a"}};
  const fs::path work = directory / "work.sqlite-work";
  const Evidence made = MadeUp(4);
  {
    auto writer = Take(EvidenceWriter::Open(work, one_key), "a work file");
    // Nothing to commit is nothing wrong, as often as it is asked.
    Fine(writer->Commit(), "a commit of nothing");
    Fine(writer->Commit(), "and another");
    Fine(Append(*writer, made, 0), "the first instant");
    for (const char* key : {"a", "b", "c", "d", "e"})
      Fine(writer->SetMeta(key, "1"), "a meta row");
    Fine(writer->Commit(), "a commit");
    // What is added and not committed goes with the writer.
    Fine(Append(*writer, made, 1), "a second instant");
  }
  const auto opens = [&](const fs::path& file,
                         absl::StatusCode code,
                         const std::string& words,
                         const std::string& what,
                         const EvidenceLimits& limits = {}) {
    const absl::Status status = EvidenceWriter::Open(file, one_key, limits).status();
    Expect(says(status, code, words), what + ": " + status.ToString());
  };
  {
    auto writer = Take(EvidenceWriter::Open(work, one_key), "the work file again");
    Expect(
        writer->instants() == 1 && !writer->has_tracks() && !writer->complete(),
        "An instant that was not committed is not in the file: " + std::to_string(writer->instants()));
  }
  // The file holds seven meta rows: the binding's key, the row that lists it and the scan's five. Limits of
  // six take no file of seven. Limits of eight take the seven and not the two marks that are still to come:
  // the scan's six rows and the file's own three are nine.
  EvidenceLimits few;
  few.meta_rows = 6;
  opens(
      work,
      absl::StatusCode::kFailedPrecondition,
      work.string() + " holds more than 6 meta rows",
      "A work file with more meta rows than its writer takes",
      few);
  few.meta_rows = 8;
  opens(
      work,
      absl::StatusCode::kFailedPrecondition,
      work.string() + " holds 6 meta rows of its scan, and a writer takes at most 5",
      "A work file whose marks the limits have no room for",
      few);
  few.meta_rows = 9;
  Expect(
      Take(EvidenceWriter::Open(work, one_key, few), "the work file under limits of nine meta rows")->instants() == 1,
      "A work file whose rows and marks the limits have room for is continued");
  const fs::path unbound = changed(work, "DELETE FROM meta WHERE key = 'binding'");
  opens(
      unbound,
      absl::StatusCode::kDataLoss,
      unbound.string() + " does not say what its scan was bound to",
      "A work file without its binding's keys");
  const fs::path lacking =
      changed(work, "UPDATE meta SET value = 'run.id' || char(10) || 'absent' || char(10) WHERE key = 'binding'");
  opens(
      lacking,
      absl::StatusCode::kDataLoss,
      lacking.string() + " lacks the absent its scan was bound to",
      "A work file that lacks a row its binding names");
  const fs::path renumbered = changed(work, "UPDATE instants SET k = 5");
  opens(
      renumbered,
      absl::StatusCode::kDataLoss,
      renumbered.string() + " holds 1 instants, and the last is 5",
      "A work file whose one instant is not the first");
  const fs::path tableless = changed(work, "DROP TABLE meta");
  opens(
      tableless,
      absl::StatusCode::kUnknown,
      tableless.string() + ": no such table: meta",
      "A work file without a table the writer writes");
  const fs::path respelled = changed(work, "ALTER TABLE meta RENAME COLUMN value TO worth");
  opens(
      respelled,
      absl::StatusCode::kDataLoss,
      respelled.string() + ": no such column: value",
      "A work file whose meta rows cannot be read");
  {
    // The binding's keys are a line each; the last line needs no end.
    const fs::path endless = changed(work, "UPDATE meta SET value = 'run.id' WHERE key = 'binding'");
    Expect(
        Take(EvidenceWriter::Open(endless, one_key), "a binding without its last line end")->instants() == 1,
        "A work file opens under a binding whose last key has no line end");
  }
  {
    // The two marks are set by 1 and by nothing else.
    auto whole = Open(small);
    Expect(whole->complete() && whole->has_tracks(), "A complete file says so to its writer");
    auto unmarked = Open(changed(small, "UPDATE meta SET value = '0' WHERE key = 'complete'"));
    Expect(!unmarked->complete() && unmarked->has_tracks(), "A mark that is not 1 is no mark");
  }
  {
    // The play's first stretch is held to the rule as the others are, and two stretches may touch.
    const fs::path file = directory / "tracks.sqlite-work";
    auto writer = Open(file);
    using Stretches = std::vector<EvidenceStretch>;
    Expect(
        says(
            writer->WriteTracks({}, Stretches{{5, 5}}, {}),
            absl::StatusCode::kInvalidArgument,
            "Stretch 0 of the play is empty or begins before the one before it ends") &&
            says(
                writer->WriteTracks({}, Stretches{{0, 10}, {9, 20}}, {}),
                absl::StatusCode::kInvalidArgument,
                "Stretch 1 of the play is empty or begins before the one before it ends"),
        "A first stretch that is empty and a second that begins early are refused by their numbers");
    Fine(writer->WriteTracks({}, Stretches{{0, 10}, {10, 20}}, {}), "stretches that touch");
    // A meta row of no text is a row, whatever the view of no text points at.
    Fine(writer->SetMeta("nothing", std::string_view()), "a meta row of a view that points nowhere");
    Fine(writer->SetMeta("empty", ""), "a meta row of no text");
    Fine(writer->Complete(), "complete");
    const EvidenceMeta meta = Take(ReadEvidenceMeta(file), "the file's meta rows");
    Expect(
        meta.count("nothing") == 1 && meta.count("empty") == 1 && meta.at("nothing").empty() &&
            meta.at("empty").empty(),
        "A meta row of no text reads as no text");
    Expect(
        says(
            writer->WriteTracks({}, {}, {}),
            absl::StatusCode::kFailedPrecondition,
            file.string() + " is closed: nothing can be added to it"),
        "A completed file takes no tracks");
    Expect(
        says(
            writer->Complete(),
            absl::StatusCode::kFailedPrecondition,
            file.string() + " is closed: nothing can be added to it"),
        "And is not completed twice");
  }

  {
    // Two writers of one file. While one holds additions that are not committed, each call of the other
    // is told that the file is locked, in the file's name alone: nothing of the call was tried.
    const fs::path file = directory / "shared.sqlite-work";
    auto first = Open(file), second = Open(file);
    Fine(Append(*first, made, 0), "the first writer's instant");
    const std::string locked = file.string() + ": database is locked";
    Expect(
        says(Append(*second, made, 0), absl::StatusCode::kUnavailable, locked) &&
            says(second->WriteTracks(made.tracks10, made.play, made.periods), absl::StatusCode::kUnavailable, locked) &&
            says(second->SetMeta("late", "1"), absl::StatusCode::kUnavailable, locked),
        "A second writer is told that the file is locked");
    Fine(first->WriteTracks(made.tracks10, made.play, made.periods), "the first writer's tracks");
    Fine(first->Commit(), "its commit");
    // The second writer was opened before those tracks were in and does not know of them: its own are
    // refused by the table's key, in SQLite's words, and it has none.
    const absl::Status twice = second->WriteTracks(made.tracks10, made.play, made.periods);
    Expect(
        says(
            twice,
            absl::StatusCode::kInvalidArgument,
            "The ten-a-second tracks of " + file.string() +
                ": UNIQUE constraint failed: tracks10.sample_id, tracks10.ordinal") &&
            !second->has_tracks(),
        "A second writer's tracks are refused once the first writer's are in: " + twice.ToString());
    second.reset();
    auto third = Open(file);
    Fine(Append(*first, made, 1), "another instant of the first writer");
    Expect(
        says(third->Complete(), absl::StatusCode::kUnavailable, locked) && !third->complete(),
        "And cannot complete the file meanwhile");
  }

  // ---- Publication's failures.
  const fs::path big = directory / "big.sqlite-work";
  WriteWhole(big, MadeUp(60));
  Require(fs::file_size(big) > (128u << 10), "A file larger than the next case's limit");
  const auto publishes = [&](const absl::Status& status, absl::StatusCode code, const std::string& begins) {
    return Refuses(status, code, begins) && status.message().compare(0, begins.size(), begins) == 0;
  };
  Expect(
      publishes(
          PublishEvidence(directory / "absent", directory / "a.part", directory / "a.evidence"),
          absl::StatusCode::kNotFound,
          "Cannot open " + (directory / "absent").string() + ": ") &&
          publishes(
              PublishEvidence(big, directory / "missing" / "part", directory / "a.evidence"),
              absl::StatusCode::kNotFound,
              "Cannot create " + (directory / "missing" / "part").string() + ": ") &&
          !fs::exists(directory / "a.evidence"),
      "A work file that is not there cannot be opened, and a staging name in no directory cannot be created");
  {
    // A disk that takes 32 KiB of the copy: the status says what could not be written, the copy is removed
    // and the destination is as it was.
    const fs::path part = directory / "limited.part", destination = directory / "limited.evidence";
    std::ofstream(destination) << "an older file";
    struct rlimit limit;
    Require(::getrlimit(RLIMIT_FSIZE, &limit) == 0, "The limit on a file's size");
    const rlim_t usual = limit.rlim_cur;
    limit.rlim_cur = 32u << 10;
    Require(::setrlimit(RLIMIT_FSIZE, &limit) == 0, "A smaller limit");
    const absl::Status status = PublishEvidence(big, part, destination);
    limit.rlim_cur = usual;
    Require(::setrlimit(RLIMIT_FSIZE, &limit) == 0, "The usual limit again");
    Expect(
        publishes(status, absl::StatusCode::kOutOfRange, "Cannot write " + part.string() + ": ") && !fs::exists(part) &&
            Bytes(destination) == "an older file",
        "A copy that cannot be written whole is removed, and the destination stays: " + status.ToString());
  }
  {
    // A destination that is a directory with something in it is not replaced.
    const fs::path part = directory / "taken.part", taken = directory / "taken";
    fs::create_directory(taken);
    std::ofstream(taken / "kept") << "kept";
    const absl::Status status = PublishEvidence(big, part, taken);
    Expect(
        !status.ok() &&
            publishes(status, status.code(), "Cannot rename " + part.string() + " to " + taken.string() + ": ") &&
            !fs::exists(part) && fs::exists(taken / "kept"),
        "A copy that cannot be renamed is removed: " + status.ToString());
  }
  {
    // Names without a directory are of the directory the process is in.
    const fs::path home = fs::current_path();
    fs::current_path(directory);
    const absl::Status status = PublishEvidence("big.sqlite-work", "bare.part", "bare.evidence");
    fs::current_path(home);
    Expect(
        status.ok() && Bytes(directory / "bare.evidence") == Bytes(big) && !fs::exists(directory / "bare.part"),
        "A file is published under a name without a directory: " + status.ToString());
  }
  if (::geteuid() != 0) {
    // A directory that takes files and cannot be read: the file is in, and the status says that it is, and
    // that its directory could not be opened to be synced. That answer alone carries the mark of a file that
    // is published all the same.
    const fs::path sealed = directory / "sealed";
    fs::create_directory(sealed);
    fs::permissions(sealed, fs::perms::owner_write | fs::perms::owner_exec);
    const absl::Status status = PublishEvidence(big, sealed / "part", sealed / "published.evidence");
    fs::permissions(sealed, fs::perms::owner_all);
    Expect(
        status.code() == absl::StatusCode::kPermissionDenied &&
            status.message() ==
                (sealed / "published.evidence").string() +
                    " holds the whole evidence and has its name, but a step after that failed: cannot open " +
                    sealed.string() + ": Permission denied. The file is left as it is" &&
            Listing(sealed) == std::set<std::string>{"published.evidence"} &&
            Bytes(sealed / "published.evidence") == Bytes(big),
        "A directory that cannot be synced is said, after the file that stands in it: " + status.ToString());
    const absl::Status absent = PublishEvidence(directory / "absent", directory / "a.part", directory / "a.evidence");
    const absl::Status missing = PublishEvidence(big, directory / "missing" / "part", directory / "a.evidence");
    Expect(
        PublishedUnflushed(status) && !PublishedUnflushed(absl::OkStatus()) && !PublishedUnflushed(absent) &&
            !PublishedUnflushed(missing) &&
            !PublishedUnflushed(absl::PermissionDeniedError(std::string(status.message()))),
        "The answer of a file that is published all the same is told from every other, and not by its words");
  }
  {
    // A complete file SQLite cannot read is not published and not read, in SQLite's words each time.
    const fs::path unreadable = changed(big, "ALTER TABLE meta RENAME COLUMN value TO worth");
    const absl::Status unpublished = PublishEvidence(unreadable, directory / "u.part", directory / "u.evidence");
    Expect(
        says(
            unpublished,
            absl::StatusCode::kFailedPrecondition,
            unreadable.string() + " cannot be published: no such column: value") &&
            !fs::exists(directory / "u.part") && !fs::exists(directory / "u.evidence"),
        "A file that cannot be read is not published: " + unpublished.ToString());
    Expect(
        says(
            ReadEvidence(unreadable).status(),
            absl::StatusCode::kDataLoss,
            unreadable.string() + ": no such column: value") &&
            says(
                ReadEvidenceMeta(unreadable).status(),
                absl::StatusCode::kDataLoss,
                unreadable.string() + ": no such column: value"),
        "And is damaged to a reader of the tables and to a reader of the meta rows");
  }
}

// Every descriptor a writer, a publication and a reader open is closed again, after what they refuse too.
void NothingLeftOpen() {
  const fs::path directory = Scratch("descriptors");
  const Evidence made = MadeUp(6);
  size_t before = 0;
  for (int round = 0; round < 3; ++round) {
    // The first round is not counted: whatever a library opens once and keeps is open after it.
    if (round == 1)
      before = OpenDescriptors();
    const fs::path work = directory / ("work-" + std::to_string(round)), published = directory / "published.evidence";
    WriteWhole(work, made);
    { auto again = Open(work); }
    {
      auto abandoned = Open(directory / ("abandoned-" + std::to_string(round)));
      Fine(Append(*abandoned, made, 0), "an instant that is not committed");
    }
    Fine(PublishEvidence(work, directory / "part", published), "the file is published");
    Take(ReadEvidence(published), "the published file reads");
    Take(ReadEvidenceMeta(published), "and its meta rows");
    Expect(
        !ReadEvidence(directory / "absent").ok() && !ReadEvidence(work.string() + "-none").ok() &&
            !PublishEvidence(work, directory / "missing" / "part", published).ok() &&
            !PublishEvidence(directory / ("abandoned-" + std::to_string(round)), directory / "part", published).ok() &&
            !EvidenceWriter::Open(directory / "missing" / "work", Binding()).ok(),
        "What is not there is refused");
  }
  const size_t after = OpenDescriptors();
  Expect(
      after == before,
      "No descriptor stays open: " + std::to_string(before) + " before, " + std::to_string(after) + " after");
}

// ---- A disk that refuses. A directory that takes no change lets SQLite make no journal and remove none; a
// limit on a file's size lets a journal take one page and no more.

void Failures() {
  if (::geteuid() == 0) {
    std::cout << "shift_evidence_test: a directory refuses root nothing, so the cases of a refusing disk are not run\n";
    return;
  }
  const Evidence made = MadeUp(8);
  const auto says = [](const absl::Status& status, absl::StatusCode code, const std::string& words) {
    return Refuses(status, code, words) && status.message() == words;
  };
  {
    const fs::path locked = Scratch("locked");
    const fs::path file = locked / "work.sqlite-work";
    const auto lock = [&] { fs::permissions(locked, fs::perms::owner_read | fs::perms::owner_exec); };
    const auto unlock = [&] { fs::permissions(locked, fs::perms::owner_all); };
    auto writer = Open(file);
    Fine(Append(*writer, made, 0), "the first instant");
    Fine(writer->Commit(), "a commit");
    const fs::path blank = locked / "blank.sqlite-work";
    std::ofstream(blank) << "";
    // No journal can be made: nothing is added, each call says so in SQLite's words, and the writer goes
    // on where it was once the directory takes changes again. A file without a page gets no tables.
    lock();
    const absl::Status unmade = EvidenceWriter::Open(blank, Binding()).status();
    const absl::Status instant = Append(*writer, made, 1);
    const absl::Status tracks = writer->WriteTracks(made.tracks10, made.play, made.periods);
    const absl::Status none = writer->WriteTracks({}, {}, {});
    const absl::Status row = writer->SetMeta("late", "1");
    unlock();
    const std::string no_journal = ": attempt to write a readonly database";
    Expect(
        says(unmade, absl::StatusCode::kUnknown, blank.string() + no_journal),
        "A work file whose tables cannot be written is not made: " + unmade.ToString());
    Expect(
        says(instant, absl::StatusCode::kUnknown, "Instant 1 of " + file.string() + no_journal),
        "An instant SQLite cannot journal is not added: " + instant.ToString());
    Expect(
        says(tracks, absl::StatusCode::kUnknown, "The ten-a-second tracks of " + file.string() + no_journal),
        "Nor are the tracks: " + tracks.ToString());
    Expect(
        says(none, absl::StatusCode::kUnknown, file.string() + no_journal),
        "Nor tracks of no row, whose mark alone is written: " + none.ToString());
    Expect(says(row, absl::StatusCode::kUnknown, file.string() + no_journal), "Nor is a meta row: " + row.ToString());
    Expect(writer->instants() == 1 && !writer->has_tracks(), "The writer stands where it stood");
    Fine(Append(*writer, made, 1), "the second instant, once the directory takes changes");
    Fine(writer->WriteTracks(made.tracks10, made.play, made.periods), "the tracks");
    Fine(writer->Commit(), "a commit");
    lock();
    const absl::Status mark = writer->Complete();
    unlock();
    Expect(
        says(mark, absl::StatusCode::kUnknown, file.string() + no_journal) && !writer->complete(),
        "A file whose mark cannot be written is not complete: " + mark.ToString());
    // A commit SQLite cannot finish: its journal cannot be removed. The writer says so, takes nothing more,
    // and the next writer of the file finds what was committed before.
    Fine(Append(*writer, made, 2), "a third instant, with its journal");
    lock();
    const absl::Status commit = writer->Commit();
    const absl::Status after = Append(*writer, made, 3), again = writer->Commit(), late = writer->SetMeta("later", "1");
    unlock();
    const std::string unknown = file.string() + ": disk I/O error; open the work file again";
    Expect(
        says(commit, absl::StatusCode::kUnknown, file.string() + ": disk I/O error"),
        "A commit that fails says so: " + commit.ToString());
    Expect(
        says(after, absl::StatusCode::kUnknown, unknown) && says(again, absl::StatusCode::kUnknown, unknown) &&
            says(late, absl::StatusCode::kUnknown, unknown),
        "And the writer takes nothing after it: " + after.ToString());
    writer.reset();
    auto next = Open(file);
    Expect(
        next->instants() == 2 && next->has_tracks() && !next->complete(),
        "The next writer finds what was committed: " + std::to_string(next->instants()) + " instants");
  }
  {
    // A file's completion whose commit cannot finish: the file is not complete, to this writer and to the next.
    const fs::path locked = Scratch("locked-at-the-end");
    const fs::path file = locked / "work.sqlite-work";
    auto writer = Open(file);
    Fine(writer->WriteTracks(made.tracks10, made.play, made.periods), "the tracks");
    Fine(writer->Commit(), "a commit");
    Fine(Append(*writer, made, 0), "an instant, with its journal");
    fs::permissions(locked, fs::perms::owner_read | fs::perms::owner_exec);
    const absl::Status mark = writer->Complete();
    fs::permissions(locked, fs::perms::owner_all);
    Expect(
        says(mark, absl::StatusCode::kUnknown, file.string() + ": disk I/O error") && !writer->complete(),
        "A completion whose commit fails is none: " + mark.ToString());
    writer.reset();
    auto next = Open(file);
    Expect(
        next->instants() == 0 && next->has_tracks() && !next->complete(),
        "And the next writer finds the file as it was");
  }
  {
    // A journal that may not grow past its first page: the instant is not added, SQLite gives up the whole
    // transaction, and the writer, which cannot know what is in, takes nothing more.
    const fs::path directory = Scratch("full");
    const fs::path file = directory / "work.sqlite-work";
    auto writer = Open(file);
    Fine(Append(*writer, made, 0), "the first instant");
    Fine(writer->Commit(), "a commit");
    struct rlimit limit;
    Require(::getrlimit(RLIMIT_FSIZE, &limit) == 0, "The limit on a file's size");
    const rlim_t usual = limit.rlim_cur;
    limit.rlim_cur = 4096;
    Require(::setrlimit(RLIMIT_FSIZE, &limit) == 0, "A limit of one page");
    const absl::Status refused = Append(*writer, made, 1);
    const absl::Status after = Append(*writer, made, 1);
    limit.rlim_cur = usual;
    Require(::setrlimit(RLIMIT_FSIZE, &limit) == 0, "The usual limit again");
    Expect(
        says(refused, absl::StatusCode::kUnknown, "Instant 1 of " + file.string() + ": disk I/O error"),
        "An instant whose journal cannot be written is not added: " + refused.ToString());
    Expect(
        says(
            after,
            absl::StatusCode::kUnknown,
            file.string() + ": an addition could not be undone; open the work file again"),
        "And the writer takes nothing after it: " + after.ToString());
    writer.reset();
    Expect(Open(file)->instants() == 1, "The next writer finds the instant that was committed");
  }
  // While one of these lives no file of the process grows past one page.
  struct OnePage {
    struct rlimit limit;
    rlim_t usual;
    OnePage() {
      Require(::getrlimit(RLIMIT_FSIZE, &limit) == 0, "The limit on a file's size");
      usual = limit.rlim_cur;
      limit.rlim_cur = 4096;
      Require(::setrlimit(RLIMIT_FSIZE, &limit) == 0, "A limit of one page");
    }
    ~OnePage() {
      limit.rlim_cur = usual;
      Require(::setrlimit(RLIMIT_FSIZE, &limit) == 0, "The usual limit again");
    }
  };
  const std::string gave_up = ": SQLite gave up what was added since the last commit; open the work file again";
  {
    // A meta row whose journal cannot be written. SQLite gives up the whole transaction with it, the two
    // instants that were added and not committed too, so the writer's count is of instants that are gone:
    // the row is not set, whatever is asked next is refused, and the next writer finds the last commit.
    const fs::path directory = Scratch("full-at-a-row");
    const fs::path file = directory / "work.sqlite-work";
    auto writer = Open(file);
    Fine(Append(*writer, made, 0), "the first instant");
    Fine(writer->Commit(), "a commit");
    Fine(Append(*writer, made, 1), "a second instant");
    Fine(Append(*writer, made, 2), "a third");
    absl::Status row;
    {
      const OnePage limit;
      row = writer->SetMeta("late", "1");
    }
    const absl::Status instant = Append(*writer, made, 3);
    const absl::Status tracks = writer->WriteTracks(made.tracks10, made.play, made.periods);
    const absl::Status later = writer->SetMeta("later", "1");
    const absl::Status commit = writer->Commit();
    const absl::Status mark = writer->Complete();
    Expect(
        says(row, absl::StatusCode::kUnknown, file.string() + ": disk I/O error"),
        "A meta row whose journal cannot be written is not set: " + row.ToString());
    const std::string unknown = file.string() + gave_up;
    Expect(
        says(instant, absl::StatusCode::kUnknown, unknown) && says(tracks, absl::StatusCode::kUnknown, unknown) &&
            says(later, absl::StatusCode::kUnknown, unknown) && says(commit, absl::StatusCode::kUnknown, unknown) &&
            says(mark, absl::StatusCode::kUnknown, unknown) && !writer->has_tracks() && !writer->complete(),
        "And the writer takes nothing after it, not an instant, the tracks, a row, a commit or the file's mark: " +
            instant.ToString() + " " + tracks.ToString() + " " + later.ToString() + " " + commit.ToString() + " " +
            mark.ToString());
    writer.reset();
    {
      const auto next = EvidenceWriter::Open(file, Binding());
      Expect(
          next.ok() && (*next)->instants() == 1 && !(*next)->has_tracks() && !(*next)->complete() &&
              (*next)->WriteTracks(made.tracks10, made.play, made.periods).ok() && (*next)->Complete().ok(),
          "The next writer finds the instant that was committed and nothing of what came after, and completes " +
              std::string("the file: ") + next.status().ToString());
    }
    const auto read = ReadEvidence(file);
    Expect(
        read.ok() && read->instants.size() == 1 && read->meta.count("late") == 0 && read->meta.count("later") == 0,
        "And the file holds neither row and no instant that was not committed: " + read.status().ToString());
  }
  {
    // The file's mark whose journal cannot be written, with two instants added and not committed. No call
    // completed the file: it is not complete to this writer, to a reader, to a publication or to the next
    // writer, however often the mark is asked for.
    const fs::path directory = Scratch("full-at-the-mark");
    const fs::path file = directory / "work.sqlite-work";
    auto writer = Open(file);
    Fine(Append(*writer, made, 0), "the first instant");
    Fine(writer->WriteTracks(made.tracks10, made.play, made.periods), "the tracks");
    Fine(writer->Commit(), "a commit");
    Fine(Append(*writer, made, 1), "a second instant");
    Fine(Append(*writer, made, 2), "a third");
    absl::Status mark;
    {
      const OnePage limit;
      mark = writer->Complete();
    }
    const absl::Status again = writer->Complete();
    Expect(
        says(mark, absl::StatusCode::kUnknown, file.string() + ": disk I/O error") && !writer->complete(),
        "A mark whose journal cannot be written is not set: " + mark.ToString());
    Expect(
        says(again, absl::StatusCode::kUnknown, file.string() + gave_up) && !writer->complete(),
        "And asking again completes nothing: " + again.ToString());
    writer.reset();
    const absl::Status unread = ReadEvidence(file).status();
    const absl::Status unpublished = PublishEvidence(file, directory / "part", directory / "published.evidence");
    Expect(
        Refuses(unread, absl::StatusCode::kFailedPrecondition, "not complete") &&
            Refuses(unpublished, absl::StatusCode::kFailedPrecondition, "not complete") &&
            Listing(directory) == std::set<std::string>{"work.sqlite-work"},
        "A file whose mark was not set is not read and not published: " + unread.ToString() + " " +
            unpublished.ToString());
    const auto next = EvidenceWriter::Open(file, Binding());
    Expect(
        next.ok() && (*next)->instants() == 1 && (*next)->has_tracks() && !(*next)->complete(),
        "And the next writer finds the last commit: one instant, the tracks, no mark: " + next.status().ToString());
  }
}

// ---- A copy that is interrupted. The staging name is a pipe with a slow reader: a write waits for the
// reader, a signal every millisecond ends the wait, and the copy has to go on with what is left of its
// bytes. A pipe cannot be synced: the publication says so, removes the staging name and publishes nothing.

// What a list takes from evidence: the names a solve copies into it are held to the list's own rules, and a
// fault is said in the list's words, which name the list's member and never repeat the text.
void ListNames() {
  const std::string lead = "INVALID_ARGUMENT: a shift list cannot state this run: ";
  const auto said = [](const EvidenceMeta& meta) { return CheckEvidenceNames(meta).ToString(); };
  const EvidenceMeta plain = {
      {evidence_key::kGameId, "game-a"},
      {evidence_key::kDatabaseName, "game-a_telemetry-3.db"},
      {evidence_key::kArchiveName, "game-a-program_4k_output-with-audio-3.mp4"},
      {std::string(evidence_key::kSourceStartPrefix) + "GX010001.MP4", "00:00:12.500"},
      {std::string(evidence_key::kSourceStartPrefix) + "GX010002.MP4", "3"},
      {evidence_key::kFirstChapterLeft, "GX010001.MP4"},
      {evidence_key::kFirstChapterRight, "GX010002.MP4"},
      {evidence_key::kRunId, "0f000000-0000-4000-8000-00000000000a"}};
  Expect(said(plain) == "OK", "Names a list can state: " + said(plain));
  Expect(said({}) == "OK", "Rows that state no name are not asked: " + said({}));
  // A name in UTF-8 that is no ASCII is a name like any other.
  EvidenceMeta accented = plain;
  accented[evidence_key::kGameId] = "game-\xc3\xa9";
  accented[evidence_key::kArchiveName] = "game-\xc3\xa9-program_4k_output-with-audio-3.mp4";
  Expect(said(accented) == "OK", "Names in UTF-8: " + said(accented));
  struct Row {
    const char* key;
    const char* value;
    const char* fault;
  };
  const Row rows[] = {
      {evidence_key::kGameId, "game-\xe9", "game_id must be UTF-8"},
      {evidence_key::kGameId, "", "game_id must be the game's id: a line of at most 255 bytes"},
      {evidence_key::kGameId, "two\nlines", "game_id must be the game's id: a line of at most 255 bytes"},
      {evidence_key::kDatabaseName, "game-\xe9_telemetry-3.db", "source.database must be UTF-8"},
      {evidence_key::kDatabaseName,
       "runs/game-a_telemetry-3.db",
       "source.database must be a file's name without a path"},
      {evidence_key::kArchiveName, "x\xff.mp4", "source.archive.name must be UTF-8"},
      {evidence_key::kArchiveName, "..", "source.archive.name must be a file's name without a path"},
      {evidence_key::kFirstChapterLeft, "GX\xc3.MP4", "clock.first_chapters[0] must be UTF-8"},
      {evidence_key::kFirstChapterRight, "CH\xc3.MP4", "clock.first_chapters[1] must be UTF-8"},
      {"source_start.GX010001.MP4", "12\x80", "clock.input_start_times must be UTF-8"},
      {"source_start.GX010001.MP4",
       "a\tb",
       "clock.input_start_times must give each start as a number or as a time's text"},
  };
  for (const Row& row : rows) {
    EvidenceMeta meta = plain;
    meta[row.key] = row.value;
    Expect(said(meta) == lead + row.fault, std::string("A ") + row.key + " no list can state: " + said(meta));
  }
  // A start under a chapter's name that is no file's name, and one whose name is not UTF-8.
  EvidenceMeta chapter = plain;
  chapter[std::string(evidence_key::kSourceStartPrefix) + "a/b.MP4"] = "1";
  Expect(
      said(chapter) == lead + "clock.input_start_times must name each start by its chapter's file name",
      "A start named for a path: " + said(chapter));
  chapter = plain;
  chapter[std::string(evidence_key::kSourceStartPrefix) + "GX\xe9.MP4"] = "1";
  Expect(said(chapter) == lead + "clock.input_start_times must be UTF-8", "A start named in Latin-1: " + said(chapter));
  // The first fault is said: the game's id before a file's name. And a first chapter alone goes into no list.
  EvidenceMeta both = plain;
  both[evidence_key::kGameId] = "game-\xe9";
  both[evidence_key::kArchiveName] = "x\xff.mp4";
  Expect(said(both) == lead + "game_id must be UTF-8", "Two names no list can state: " + said(both));
  EvidenceMeta alone = plain;
  alone.erase(evidence_key::kFirstChapterRight);
  alone[evidence_key::kFirstChapterLeft] = "GX\xc3.MP4";
  Expect(said(alone) == "OK", "A first chapter without the other: " + said(alone));
}

void Interrupts(int) {}

void InterruptedCopy() {
  const fs::path directory = Scratch("pipe");
  const fs::path work = directory / "work.sqlite-work";
  const fs::path part = directory / "pipe.part", destination = directory / "pipe.evidence";
  WriteWhole(work, MadeUp(60));
  const std::string bytes = Bytes(work);
  Require(bytes.size() > (256u << 10), "A work file of several times what a pipe holds");
  // The pipe has its reader before the publication opens it, so that the opening does not wait.
  Require(::mkfifo(part.c_str(), 0600) == 0, "A pipe");
  const int reading = ::open(part.c_str(), O_RDONLY | O_NONBLOCK);
  Require(reading >= 0, "The pipe's reading end");
  const pid_t reader = ::fork();
  Require(reader >= 0, "A reader");
  if (reader == 0) {
    // Four kibibytes every other millisecond, and at the end whether they were the work file's bytes.
    ::fcntl(reading, F_SETFL, ::fcntl(reading, F_GETFL) & ~O_NONBLOCK);
    std::string got;
    char buffer[4096];
    // The first read may find no writer yet, which reads as an end: wait for the first byte, twenty seconds
    // at most.
    bool begun = false;
    for (int waits = 0; waits < 10000; ++waits) {
      const ssize_t count = ::read(reading, buffer, sizeof buffer);
      if (count > 0) {
        begun = true;
        waits = 0;
        got.append(buffer, static_cast<size_t>(count));
      } else if (begun) {
        break;
      }
      ::usleep(2000);
    }
    ::_exit(got == bytes ? 0 : 1);
  }
  ::close(reading);
  struct sigaction interrupt = {}, before = {};
  interrupt.sa_handler = Interrupts; // without SA_RESTART: a call that waits returns
  Require(::sigaction(SIGALRM, &interrupt, &before) == 0, "A signal that ends a wait");
  const struct itimerval every = {{0, 1000}, {0, 1000}}, never = {};
  Require(::setitimer(ITIMER_REAL, &every, nullptr) == 0, "A signal every millisecond");
  const absl::Status status = PublishEvidence(work, part, destination);
  ::setitimer(ITIMER_REAL, &never, nullptr);
  ::sigaction(SIGALRM, &before, nullptr);
  int ended = 0;
  while (::waitpid(reader, &ended, 0) < 0 && errno == EINTR) {
  }
  Expect(
      WIFEXITED(ended) && WEXITSTATUS(ended) == 0,
      "A copy whose writes are interrupted writes every byte once and in order");
  const std::string words = "Cannot sync " + part.string() + ": Invalid argument";
  Expect(
      Refuses(status, absl::StatusCode::kInvalidArgument, words) && status.message() == words && !fs::exists(part) &&
          !fs::exists(destination),
      "A copy that cannot be synced is removed and not published: " + status.ToString());
}

int main() {
  // No file of this test is larger than 20 MB. A copy that is wrong can write without end: past 256 MB a
  // write fails here, and the test with it, before a disk fills.
  const struct rlimit largest = {256u << 20, 256u << 20};
  Require(
      ::setrlimit(RLIMIT_FSIZE, &largest) == 0 && ::signal(SIGXFSZ, SIG_IGN) != SIG_ERR, "A bound on a file's size");
  RoundTrip();
  Resumption();
  ChangedBinding();
  Publication();
  ReadOnly();
  ReaderRefusals();
  WriterRefusals();
  Corners();
  Failures();
  ListNames();
  InterruptedCopy();
  NothingLeftOpen();
  if (failures) {
    std::cerr << failures << " expectations failed\n";
    return 1;
  }
  std::cout << "shift_evidence_test: all expectations hold\n";
  return 0;
}
