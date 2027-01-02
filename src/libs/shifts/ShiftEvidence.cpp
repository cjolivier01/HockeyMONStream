#include "hstream/src/libs/shifts/ShiftEvidence.h"

#include <fcntl.h>
#include <sqlite3.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstring>
#include <exception>
#include <fstream>
#include <set>
#include <utility>

#include "absl/strings/cord.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_split.h"
#include "hstream/src/libs/recording/Database.h"
#include "hstream/src/libs/shifts/ShiftGrammar.h"
#include "hstream/src/libs/shifts/ShiftRules.h"

// A look's colour is stored as its numbers' bytes, least significant first: what every host this builds
// for has in memory.
#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "The evidence file's colour blob is written from memory and needs a little-endian host"
#endif

namespace hm::shifts {
namespace {
namespace fs = std::filesystem;

// The tables of version 1. A column that may be NULL holds a value the run did not give.
constexpr char kSchema[] = R"sql(
CREATE TABLE meta (key TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID;
CREATE TABLE instants (k INTEGER PRIMARY KEY, frame INTEGER NOT NULL, sample_id INTEGER NOT NULL,
  pts_ns INTEGER NOT NULL, archive_pts_ns INTEGER NOT NULL, camera_left REAL, camera_top REAL,
  camera_width REAL, camera_height REAL, angle_deg REAL NOT NULL, looks INTEGER NOT NULL);
CREATE TABLE looks (k INTEGER NOT NULL, ordinal INTEGER NOT NULL, track_id INTEGER NOT NULL,
  class_id INTEGER NOT NULL, left REAL NOT NULL, top REAL NOT NULL, width REAL NOT NULL, height REAL NOT NULL,
  score REAL NOT NULL, source_height REAL NOT NULL, in_source INTEGER NOT NULL, inside_box REAL NOT NULL,
  velocity_x REAL, velocity_y REAL, velocity_dt REAL NOT NULL, speed_heights REAL, colour BLOB NOT NULL,
  PRIMARY KEY (k, ordinal)) WITHOUT ROWID;
CREATE TABLE reads (k INTEGER NOT NULL, ordinal INTEGER NOT NULL, reader TEXT NOT NULL, band TEXT NOT NULL,
  inside REAL NOT NULL, overlay INTEGER NOT NULL, text TEXT NOT NULL, confidence REAL NOT NULL,
  logit1 REAL, logit2 REAL, PRIMARY KEY (k, ordinal, reader, band)) WITHOUT ROWID;
CREATE TABLE tracks10 (sample_id INTEGER NOT NULL, ordinal INTEGER NOT NULL, pts_ns INTEGER NOT NULL,
  track_id INTEGER NOT NULL, class_id INTEGER NOT NULL, left REAL NOT NULL, top REAL NOT NULL,
  width REAL NOT NULL, height REAL NOT NULL, score REAL NOT NULL, PRIMARY KEY (sample_id, ordinal)) WITHOUT ROWID;
CREATE TABLE play (start_ns INTEGER PRIMARY KEY, end_ns INTEGER NOT NULL) WITHOUT ROWID;
CREATE TABLE periods (number INTEGER PRIMARY KEY, start_ns INTEGER NOT NULL, end_ns INTEGER NOT NULL) WITHOUT ROWID;
)sql";

constexpr size_t kColourBytes = kEvidenceColourValues * sizeof(float);
constexpr size_t kSqliteHeaderBytes = 100;
constexpr char kSqliteMagic[] = "SQLite format 3";

// A tracker's id is 64 bits without a sign; SQLite's integer has one. The bits are kept.
int64_t Signed(uint64_t id) {
  int64_t value;
  std::memcpy(&value, &id, sizeof value);
  return value;
}
uint64_t Unsigned(int64_t value) {
  uint64_t id;
  std::memcpy(&id, &value, sizeof id);
  return id;
}

bool Reserved(std::string_view key) {
  return key == evidence_key::kBinding || key == evidence_key::kTracks || key == evidence_key::kComplete;
}
// The file's own three meta rows: a reader counts and measures them like a scan's, so a writer leaves them
// their places. The longest of their names, and a mark's "1".
constexpr int64_t kOwnMetaRows = 3;
constexpr size_t kOwnKeyBytes =
    std::max({sizeof evidence_key::kBinding, sizeof evidence_key::kTracks, sizeof evidence_key::kComplete}) - 1;
constexpr size_t kOwnValueBytes = 1;
// What a caller may name a meta row and put into it.
absl::Status CheckMetaRow(std::string_view key, std::string_view value, const EvidenceLimits& limits) {
  if (key.empty() || key.size() > limits.meta_key_bytes || key.find('\n') != std::string_view::npos ||
      key.find('\0') != std::string_view::npos)
    return absl::InvalidArgumentError(
        absl::StrCat("An evidence key is 1 to ", limits.meta_key_bytes, " bytes on one line"));
  if (Reserved(key))
    return absl::InvalidArgumentError(absl::StrCat("The evidence key ", key, " is the file's own"));
  if (value.size() > limits.meta_value_bytes)
    return absl::InvalidArgumentError(
        absl::StrCat("The evidence key ", key, " holds more than ", limits.meta_value_bytes, " bytes"));
  return absl::OkStatus();
}

absl::Status SqliteStatus(sqlite3* db, int code, std::string_view what) {
  const std::string message = absl::StrCat(what, ": ", sqlite3_errmsg(db));
  switch (code) {
    case SQLITE_CONSTRAINT:
      return absl::InvalidArgumentError(message);
    case SQLITE_BUSY:
    case SQLITE_LOCKED:
      return absl::UnavailableError(message);
    case SQLITE_FULL:
      return absl::ResourceExhaustedError(message);
    case SQLITE_CORRUPT:
    case SQLITE_NOTADB:
      return absl::DataLossError(message);
    default:
      return absl::UnknownError(message);
  }
}

// One prepared statement of the writer, finalized by the writer before its connection is closed. A bind
// fails only for a column the statement does not have, for text SQLite cannot take or without memory, and
// leaves the column NULL: a column that takes text or bytes is NOT NULL, so the step fails then.
class Insert {
 public:
  Insert() = default;
  Insert(const Insert&) = delete;
  Insert& operator=(const Insert&) = delete;
  void Finalize() {
    sqlite3_finalize(statement_);
    statement_ = nullptr;
  }
  int Prepare(sqlite3* db, const char* sql) {
    return sqlite3_prepare_v2(db, sql, -1, &statement_, nullptr);
  }
  void Int(int column, int64_t value) {
    sqlite3_bind_int64(statement_, column, value);
  }
  // A NaN is bound as NULL: SQLite does so itself.
  void Real(int column, double value) {
    sqlite3_bind_double(statement_, column, value);
  }
  // Text of no length is text: SQLite would bind NULL for a view that points nowhere.
  void Text(int column, std::string_view value) {
    sqlite3_bind_text64(
        statement_, column, value.empty() ? "" : value.data(), value.size(), SQLITE_TRANSIENT, SQLITE_UTF8);
  }
  void Blob(int column, const void* data, size_t size) {
    sqlite3_bind_blob64(statement_, column, data, size, SQLITE_TRANSIENT);
  }
  // Runs the statement once and makes it ready for the next row, which binds every column anew. SQLITE_OK,
  // or what the step failed with: the reset answers that.
  int Run() {
    sqlite3_step(statement_);
    return sqlite3_reset(statement_);
  }

 private:
  sqlite3_stmt* statement_ = nullptr;
};

absl::Status Exec(sqlite3* db, const char* sql, std::string_view what) {
  const int code = sqlite3_exec(db, sql, nullptr, nullptr, nullptr);
  return code == SQLITE_OK ? absl::OkStatus() : SqliteStatus(db, code, what);
}
// Runs a statement that answers one row and hands the row to `read`. Each statement asked here answers one.
template <class Read>
absl::Status Query(sqlite3* db, const char* sql, std::string_view what, Read read) {
  sqlite3_stmt* statement = nullptr;
  int code = sqlite3_prepare_v2(db, sql, -1, &statement, nullptr);
  if (code == SQLITE_OK)
    code = sqlite3_step(statement);
  if (code == SQLITE_ROW) {
    read(statement);
    code = SQLITE_OK;
  }
  const absl::Status status = code == SQLITE_OK ? absl::OkStatus() : SqliteStatus(db, code, what);
  sqlite3_finalize(statement);
  return status;
}
absl::Status QueryInteger(sqlite3* db, const char* sql, std::string_view what, int64_t* value) {
  return Query(db, sql, what, [value](sqlite3_stmt* row) { *value = sqlite3_column_int64(row, 0); });
}
absl::Status QueryText(sqlite3* db, const char* sql, std::string_view what, std::string* value) {
  return Query(db, sql, what, [value](sqlite3_stmt* row) {
    const auto* text = sqlite3_column_text(row, 0);
    value->assign(text ? reinterpret_cast<const char*>(text) : "", static_cast<size_t>(sqlite3_column_bytes(row, 0)));
  });
}

std::string Named(const fs::path& file) {
  return file.string();
}

// The first hundred bytes of an SQLite file say whose it is and how it is journalled, before SQLite
// itself opens it: a file in write-ahead mode gets two files beside it from any reader.
absl::Status CheckHeader(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in)
    return absl::ErrnoToStatus(errno, "Cannot open " + Named(file));
  std::array<unsigned char, kSqliteHeaderBytes> header;
  in.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size()));
  if (static_cast<size_t>(in.gcount()) < header.size() ||
      std::memcmp(header.data(), kSqliteMagic, sizeof kSqliteMagic) != 0)
    return absl::FailedPreconditionError(Named(file) + " is not a shift evidence file: it is no SQLite database");
  const auto number = [&header](size_t at) {
    return static_cast<int32_t>(
        static_cast<uint32_t>(header[at]) << 24 | static_cast<uint32_t>(header[at + 1]) << 16 |
        static_cast<uint32_t>(header[at + 2]) << 8 | static_cast<uint32_t>(header[at + 3]));
  };
  const int32_t application = number(68), version = number(60);
  if (application != kEvidenceApplicationId)
    return absl::FailedPreconditionError(absl::StrCat(
        Named(file),
        " is not a shift evidence file: its application id is ",
        application,
        ", and evidence has ",
        kEvidenceApplicationId));
  if (version != kEvidenceUserVersion)
    return absl::FailedPreconditionError(absl::StrCat(
        Named(file), " is shift evidence of version ", version, "; this build reads version ", kEvidenceUserVersion));
  // Bytes 18 and 19: 1 for a rollback journal, 2 for a write-ahead log.
  if (header[18] != 1 || header[19] != 1)
    return absl::FailedPreconditionError(
        Named(file) + " is in SQLite's write-ahead mode; an evidence file is written with a rollback journal");
  return absl::OkStatus();
}
// A journal beside the file holds a transaction that did not finish: the file is a scan's work, not a
// finished file, and a reader that may not write cannot undo it.
absl::Status CheckAtRest(const fs::path& file) {
  std::error_code error;
  const fs::path journal = file.string() + "-journal";
  const auto size = fs::file_size(journal, error);
  if (!error && size > 0)
    return absl::FailedPreconditionError(absl::StrCat(
        Named(file),
        " has an unfinished transaction beside it (",
        journal.filename().string(),
        "): it is a scan's work file that was interrupted"));
  return absl::OkStatus();
}

// The meta rows of an open file, within the reader's bounds.
absl::Status ReadMeta(sqlite3* db, const fs::path& file, const EvidenceLimits& limits, EvidenceMeta* meta) {
  recording::Statement rows(db, "SELECT key, value FROM meta ORDER BY key");
  while (rows.Next()) {
    if (static_cast<int64_t>(meta->size()) == limits.meta_rows)
      return absl::FailedPreconditionError(
          absl::StrCat(Named(file), " holds more than ", limits.meta_rows, " meta rows"));
    std::string key = rows.Text(0), value = rows.Text(1);
    if (key.size() > limits.meta_key_bytes || value.size() > limits.meta_value_bytes)
      return absl::FailedPreconditionError(Named(file) + " holds a meta row longer than a reader takes");
    meta->emplace(std::move(key), std::move(value));
  }
  return absl::OkStatus();
}
// Opens a finished file read-only. Everything a reader refuses before it reads a table is refused here: a
// file that is no evidence, one in another journal mode, one with a transaction left open, and one whose
// scan did not finish.
absl::Status OpenFinished(const fs::path& file, std::unique_ptr<recording::Database>* db) {
  if (const auto status = CheckHeader(file); !status.ok())
    return status;
  if (const auto status = CheckAtRest(file); !status.ok())
    return status;
  *db = std::make_unique<recording::Database>(file.string());
  recording::Statement complete((*db)->get(), "SELECT value FROM meta WHERE key = 'complete'");
  if (!complete.Next() || complete.Text(0) != "1")
    return absl::FailedPreconditionError(Named(file) + " is not complete: the scan that wrote it did not finish");
  return absl::OkStatus();
}

absl::Status Damaged(const fs::path& file, const std::string& what) {
  return absl::DataLossError(absl::StrCat(Named(file), ": ", what));
}
absl::Status TooMany(const fs::path& file, const char* what, int64_t most) {
  return absl::FailedPreconditionError(absl::StrCat(Named(file), " holds more than ", most, " ", what));
}
double RealOrNone(const recording::Statement& row, int column) {
  return row.IsNull(column) ? kNoEvidenceValue : row.Real(column);
}

absl::Status ReadTables(sqlite3* db, const fs::path& file, const EvidenceLimits& limits, Evidence* evidence) {
  {
    recording::Statement rows(
        db,
        "SELECT k, frame, sample_id, pts_ns, archive_pts_ns, camera_left, camera_top, "
        "camera_width, camera_height, angle_deg, looks FROM instants ORDER BY k");
    while (rows.Next()) {
      if (static_cast<int64_t>(evidence->instants.size()) == limits.instants)
        return TooMany(file, "instants", limits.instants);
      EvidenceInstant instant;
      instant.k = rows.Int(0);
      instant.frame = rows.Int(1);
      instant.sample_id = rows.Int(2);
      instant.pts_ns = rows.Int(3);
      instant.archive_pts_ns = rows.Int(4);
      instant.camera_left = RealOrNone(rows, 5);
      instant.camera_top = RealOrNone(rows, 6);
      instant.camera_width = RealOrNone(rows, 7);
      instant.camera_height = RealOrNone(rows, 8);
      instant.angle_deg = rows.Real(9);
      instant.looks = rows.Int(10);
      if (instant.k != static_cast<int64_t>(evidence->instants.size()))
        return Damaged(file, absl::StrCat("instant ", evidence->instants.size(), " is numbered ", instant.k));
      if (instant.looks < 0 || instant.looks > limits.looks_an_instant)
        return Damaged(file, absl::StrCat("instant ", instant.k, " states ", instant.looks, " looks"));
      evidence->instants.push_back(instant);
    }
  }
  const int64_t instants = static_cast<int64_t>(evidence->instants.size());
  {
    recording::Statement rows(
        db,
        "SELECT k, ordinal, track_id, class_id, left, top, width, height, score, "
        "source_height, in_source, inside_box, velocity_x, velocity_y, velocity_dt, "
        "speed_heights, colour FROM looks ORDER BY k, ordinal");
    std::vector<int64_t> counted(evidence->instants.size(), 0);
    while (rows.Next()) {
      if (static_cast<int64_t>(evidence->looks.size()) == limits.looks)
        return TooMany(file, "looks", limits.looks);
      EvidenceLook look;
      look.k = rows.Int(0);
      look.ordinal = rows.Int(1);
      look.track_id = Unsigned(rows.Int(2));
      look.class_id = rows.Int(3);
      look.left = rows.Real(4);
      look.top = rows.Real(5);
      look.width = rows.Real(6);
      look.height = rows.Real(7);
      look.score = rows.Real(8);
      look.source_height = rows.Real(9);
      look.in_source = rows.Int(10) != 0;
      look.inside_box = rows.Real(11);
      look.velocity_x = RealOrNone(rows, 12);
      look.velocity_y = RealOrNone(rows, 13);
      look.velocity_dt = rows.Real(14);
      look.speed_heights = RealOrNone(rows, 15);
      if (look.k < 0 || look.k >= instants)
        return Damaged(file, absl::StrCat("a look is of instant ", look.k, ", and the file has ", instants));
      const std::string colour = rows.Bytes(16);
      if (colour.size() != kColourBytes)
        return Damaged(
            file,
            absl::StrCat(
                "the colour of look ",
                look.ordinal,
                " of instant ",
                look.k,
                " is ",
                colour.size(),
                " bytes, not ",
                kColourBytes));
      std::memcpy(look.colour.data(), colour.data(), kColourBytes);
      ++counted[static_cast<size_t>(look.k)];
      evidence->looks.push_back(look);
    }
    for (size_t k = 0; k < counted.size(); ++k)
      if (counted[k] != evidence->instants[k].looks)
        return Damaged(
            file, absl::StrCat("instant ", k, " states ", evidence->instants[k].looks, " looks and has ", counted[k]));
  }
  {
    recording::Statement rows(
        db,
        "SELECT k, ordinal, reader, band, inside, overlay, text, confidence, logit1, "
        "logit2 FROM reads ORDER BY k, ordinal, reader, band");
    size_t look = 0; // the looks are in the same order: each read's look is at or after the last one's
    while (rows.Next()) {
      if (static_cast<int64_t>(evidence->reads.size()) == limits.reads)
        return TooMany(file, "reads", limits.reads);
      EvidenceRead read;
      read.k = rows.Int(0);
      read.ordinal = rows.Int(1);
      read.reader = rows.Text(2);
      read.band = rows.Text(3);
      read.inside = rows.Real(4);
      read.overlay = rows.Int(5) != 0;
      read.text = rows.Text(6);
      read.confidence = rows.Real(7);
      read.logit1 = RealOrNone(rows, 8);
      read.logit2 = RealOrNone(rows, 9);
      while (look < evidence->looks.size() &&
             std::pair(evidence->looks[look].k, evidence->looks[look].ordinal) < std::pair(read.k, read.ordinal))
        ++look;
      if (look == evidence->looks.size() || evidence->looks[look].k != read.k ||
          evidence->looks[look].ordinal != read.ordinal)
        return Damaged(
            file,
            absl::StrCat("a read is of look ", read.ordinal, " of instant ", read.k, ", which the file does not have"));
      if (read.reader.size() > limits.name_bytes || read.band.size() > limits.name_bytes ||
          read.text.size() > limits.text_bytes)
        return Damaged(
            file,
            absl::StrCat(
                "a read of look ", read.ordinal, " of instant ", read.k, " holds a text longer than a reader takes"));
      evidence->reads.push_back(std::move(read));
    }
  }
  {
    recording::Statement rows(
        db,
        "SELECT sample_id, ordinal, pts_ns, track_id, class_id, left, top, width, height, "
        "score FROM tracks10 ORDER BY sample_id, ordinal");
    while (rows.Next()) {
      if (static_cast<int64_t>(evidence->tracks10.size()) == limits.tracks)
        return TooMany(file, "rows of the ten-a-second tracks", limits.tracks);
      EvidenceTrack track;
      track.sample_id = rows.Int(0);
      track.ordinal = rows.Int(1);
      track.pts_ns = rows.Int(2);
      track.track_id = Unsigned(rows.Int(3));
      track.class_id = rows.Int(4);
      track.left = rows.Real(5);
      track.top = rows.Real(6);
      track.width = rows.Real(7);
      track.height = rows.Real(8);
      track.score = rows.Real(9);
      evidence->tracks10.push_back(track);
    }
  }
  {
    recording::Statement rows(db, "SELECT start_ns, end_ns FROM play ORDER BY start_ns");
    while (rows.Next()) {
      if (static_cast<int64_t>(evidence->play.size()) == limits.play_stretches)
        return TooMany(file, "stretches of play", limits.play_stretches);
      const EvidenceStretch stretch{rows.Int(0), rows.Int(1)};
      if (stretch.end_ns <= stretch.start_ns ||
          (!evidence->play.empty() && stretch.start_ns < evidence->play.back().end_ns))
        return Damaged(
            file,
            absl::StrCat(
                "stretch ", evidence->play.size(), " of the play is empty or begins before the one before it ends"));
      evidence->play.push_back(stretch);
    }
  }
  {
    recording::Statement rows(db, "SELECT number, start_ns, end_ns FROM periods ORDER BY number");
    while (rows.Next()) {
      if (static_cast<int64_t>(evidence->periods.size()) == limits.periods)
        return TooMany(file, "periods", limits.periods);
      const EvidencePeriod period{rows.Int(0), rows.Int(1), rows.Int(2)};
      if (period.number != static_cast<int64_t>(evidence->periods.size()) + 1 || period.end_ns <= period.start_ns)
        return Damaged(
            file,
            absl::StrCat("period ", evidence->periods.size() + 1, " is numbered ", period.number, " or is empty"));
      evidence->periods.push_back(period);
    }
  }
  return absl::OkStatus();
}

// Copies `from` to `to`, which is made anew, and syncs it.
absl::Status CopyAndSync(const fs::path& from, const fs::path& to) {
  const int in = ::open(from.c_str(), O_RDONLY | O_CLOEXEC);
  if (in < 0)
    return absl::ErrnoToStatus(errno, "Cannot open " + Named(from));
  const int out = ::open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644);
  if (out < 0) {
    const absl::Status status = absl::ErrnoToStatus(errno, "Cannot create " + Named(to));
    ::close(in);
    return status;
  }
  absl::Status status;
  std::vector<char> buffer(1 << 20);
  while (status.ok()) {
    // The work file is a file on a disk: a read of it waits for nothing a signal could end.
    const ssize_t got = ::read(in, buffer.data(), buffer.size());
    if (got < 0)
      status = absl::ErrnoToStatus(errno, "Cannot read " + Named(from));
    if (got <= 0)
      break;
    for (ssize_t written = 0; written < got && status.ok();) {
      const ssize_t put = ::write(out, buffer.data() + written, static_cast<size_t>(got - written));
      if (put < 0 && errno == EINTR)
        continue;
      if (put < 0)
        status = absl::ErrnoToStatus(errno, "Cannot write " + Named(to));
      else
        written += put;
    }
  }
  if (status.ok() && ::fsync(out) != 0)
    status = absl::ErrnoToStatus(errno, "Cannot sync " + Named(to));
  ::close(in);
  if (::close(out) != 0 && status.ok())
    status = absl::ErrnoToStatus(errno, "Cannot close " + Named(to));
  return status;
}
absl::Status SyncDirectory(const fs::path& directory) {
  const int fd = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0)
    return absl::ErrnoToStatus(errno, "Cannot open " + Named(directory));
  absl::Status status;
  if (::fsync(fd) != 0)
    status = absl::ErrnoToStatus(errno, "Cannot sync " + Named(directory));
  ::close(fd);
  return status;
}

} // namespace

absl::StatusOr<std::string> EvidenceText(const EvidenceMeta& meta, std::string_view key) {
  const auto row = meta.find(std::string(key));
  if (row == meta.end())
    return absl::NotFoundError(absl::StrCat("The evidence has no ", key));
  return row->second;
}

absl::Status CheckEvidenceNames(const EvidenceMeta& meta) {
  // The list's own rules for the members a solve takes from these rows, in the list's words (ShiftList.cpp).
  rules::Rules rules;
  const auto stated = [&meta](const char* key) -> const std::string* {
    const auto row = meta.find(key);
    return row == meta.end() ? nullptr : &row->second;
  };
  if (const std::string* id = stated(evidence_key::kGameId))
    rules.Text(
        !id->empty() && id->size() <= 255 && grammar::IsLine(*id, 255),
        "game_id",
        *id,
        "must be the game's id: a line of at most 255 bytes");
  if (const std::string* database = stated(evidence_key::kDatabaseName))
    rules.File("source.database", *database);
  if (const std::string* archive = stated(evidence_key::kArchiveName))
    rules.File("source.archive.name", *archive);
  // A camera's start is stated under its chapter's name, which becomes a member's name of the list's clock.
  const std::string starts = evidence_key::kSourceStartPrefix;
  for (const auto& [key, value] : meta)
    if (key.size() > starts.size() && key.compare(0, starts.size(), starts) == 0) {
      rules.Text(
          grammar::IsFileName(key.substr(starts.size())),
          "clock.input_start_times",
          key,
          "must name each start by its chapter's file name");
      rules.Text(
          grammar::IsLine(value, 64),
          "clock.input_start_times",
          value,
          "must give each start as a number or as a time's text");
    }
  // The list has the two first chapters or neither.
  const std::string* left = stated(evidence_key::kFirstChapterLeft);
  const std::string* right = stated(evidence_key::kFirstChapterRight);
  if (left != nullptr && right != nullptr && !left->empty() && !right->empty()) {
    rules.File(rules::At("clock.first_chapters", 0), *left);
    rules.File(rules::At("clock.first_chapters", 1), *right);
  }
  const absl::Status kept = rules.status();
  if (kept.ok())
    return kept;
  return absl::InvalidArgumentError(absl::StrCat("a shift list cannot state this run: ", kept.message()));
}

absl::StatusOr<int64_t> EvidenceInteger(const EvidenceMeta& meta, std::string_view key) {
  const auto text = EvidenceText(meta, key);
  if (!text.ok())
    return text.status();
  int64_t value = 0;
  const char* end = text->data() + text->size();
  const auto read = std::from_chars(text->data(), end, value);
  if (read.ec != std::errc() || read.ptr != end)
    return absl::InvalidArgumentError(absl::StrCat("The evidence's ", key, " is not a whole number"));
  return value;
}

// ---- The writer.

struct EvidenceWriter::State {
  fs::path file;
  sqlite3* db = nullptr;
  EvidenceMeta binding;
  EvidenceLimits limits;
  int64_t instants = 0, looks = 0, reads = 0;
  // The scan's meta rows that are in: its binding's keys and what it set.
  std::set<std::string> rows;
  bool has_tracks = false, complete = false, in_transaction = false;
  // Set once SQLite failed in a way that leaves the open transaction unknown: the scan opens the file again.
  absl::Status broken;
  Insert instant, look, read, track, stretch, period, meta;

  ~State() {
    Close();
  }
  // The statements go before their connection, and the connection undoes what was not committed. Closing
  // twice closes once.
  void Close() {
    for (Insert* insert : {&instant, &look, &read, &track, &stretch, &period, &meta})
      insert->Finalize();
    sqlite3_close(db);
    db = nullptr;
  }
  absl::Status Usable() const {
    if (!db)
      return absl::FailedPreconditionError(Named(file) + " is closed: nothing can be added to it");
    if (!broken.ok())
      return broken;
    // A statement SQLite cannot finish for want of room, or of a disk that takes the write, can take the
    // whole transaction with it, and SQLite says so only where it is asked: what was added since the last
    // commit is then not in the file, whichever call lost it.
    if (in_transaction && sqlite3_get_autocommit(db) != 0)
      return absl::UnknownError(
          Named(file) + ": SQLite gave up what was added since the last commit; open the work file again");
    if (complete)
      return absl::FailedPreconditionError(Named(file) + " is complete: nothing can be added to it");
    return absl::OkStatus();
  }
  absl::Status Begin() {
    if (in_transaction)
      return absl::OkStatus();
    const auto status = Exec(db, "BEGIN IMMEDIATE", Named(file));
    in_transaction = status.ok();
    return status;
  }
  // What SQLite refused inside an addition: the addition is undone and the transaction goes on, unless
  // undoing fails too.
  absl::Status Undo(const absl::Status& why) {
    if (!Exec(db, "ROLLBACK TO addition; RELEASE addition", Named(file)).ok())
      broken = absl::UnknownError(Named(file) + ": an addition could not be undone; open the work file again");
    return why;
  }
  absl::Status SetRow(std::string_view key, std::string_view value) {
    meta.Text(1, key);
    meta.Text(2, value);
    const int code = meta.Run();
    return code == SQLITE_OK ? absl::OkStatus() : SqliteStatus(db, code, Named(file));
  }
};

EvidenceWriter::EvidenceWriter(std::unique_ptr<State> state) : state_(std::move(state)) {}
EvidenceWriter::~EvidenceWriter() = default;

int64_t EvidenceWriter::instants() const {
  return state_->instants;
}
bool EvidenceWriter::has_tracks() const {
  return state_->has_tracks;
}
bool EvidenceWriter::complete() const {
  return state_->complete;
}

absl::StatusOr<std::unique_ptr<EvidenceWriter>> EvidenceWriter::Open(
    const fs::path& work_file,
    const EvidenceMeta& binding,
    const EvidenceLimits& limits) {
  // What a writer puts in a reader under the same limits has to take: the file's own three rows are meta
  // rows too, and the row that lists the binding's keys is a value like any other.
  if (limits.meta_rows < kOwnMetaRows || limits.meta_key_bytes < kOwnKeyBytes ||
      limits.meta_value_bytes < kOwnValueBytes)
    return absl::InvalidArgumentError(absl::StrCat(
        "Evidence limits need room for a file's own meta rows: ",
        kOwnMetaRows,
        " rows, a key of ",
        kOwnKeyBytes,
        " bytes and a value of ",
        kOwnValueBytes,
        " byte"));
  const int64_t most = limits.meta_rows - kOwnMetaRows; // of a scan's rows
  if (static_cast<int64_t>(binding.size()) > most)
    return absl::InvalidArgumentError(absl::StrCat("A binding holds at most ", most, " keys"));
  std::string keys;
  for (const auto& [key, value] : binding) {
    if (const auto status = CheckMetaRow(key, value, limits); !status.ok())
      return status;
    absl::StrAppend(&keys, key, "\n");
  }
  if (keys.size() > limits.meta_value_bytes)
    return absl::InvalidArgumentError(
        absl::StrCat("A binding's keys hold at most ", limits.meta_value_bytes, " bytes, a line each"));
  auto state = std::make_unique<State>();
  state->file = work_file;
  state->binding = binding;
  state->limits = limits;
  const std::string name = Named(work_file);
  int code = sqlite3_open_v2(work_file.c_str(), &state->db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
  if (code != SQLITE_OK) {
    const absl::Status status = SqliteStatus(state->db, code, "Cannot open " + name);
    return status;
  }
  sqlite3* db = state->db;
  // Whatever an interrupted writer left is undone by SQLite at the first statement. A file without a page
  // is a new one.
  int64_t pages = 0, application = 0, version = 0;
  std::string journal;
  for (const auto& status :
       {QueryInteger(db, "PRAGMA page_count", name, &pages),
        QueryInteger(db, "PRAGMA application_id", name, &application),
        QueryInteger(db, "PRAGMA user_version", name, &version)})
    if (!status.ok())
      return status;
  if (pages == 0) {
    // A new file: the rollback journal, asked for before the first page is written, then in one transaction
    // the file's kind and its tables. The binding's rows follow below and are committed with them.
    const std::string make = absl::StrCat(
        "PRAGMA journal_mode=DELETE; BEGIN IMMEDIATE; PRAGMA application_id=",
        kEvidenceApplicationId,
        "; PRAGMA user_version=",
        kEvidenceUserVersion,
        ";",
        kSchema);
    if (const auto status = Exec(db, make.c_str(), name); !status.ok())
      return status;
  } else {
    if (application != kEvidenceApplicationId)
      return absl::FailedPreconditionError(name + " is not a shift evidence work file");
    if (version != kEvidenceUserVersion)
      return absl::FailedPreconditionError(absl::StrCat(
          name,
          " is a shift evidence work file of version ",
          version,
          "; this build writes version ",
          kEvidenceUserVersion));
    if (const auto status = QueryText(db, "PRAGMA journal_mode", name, &journal); !status.ok())
      return status;
    if (journal != "delete")
      return absl::FailedPreconditionError(
          absl::StrCat(name, " is journalled as ", journal, "; an evidence work file has a rollback journal"));
  }
  for (const auto& [insert, sql] :
       {std::pair{&state->instant, "INSERT INTO instants VALUES (?,?,?,?,?,?,?,?,?,?,?)"},
        std::pair{&state->look, "INSERT INTO looks VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"},
        std::pair{&state->read, "INSERT INTO reads VALUES (?,?,?,?,?,?,?,?,?,?)"},
        std::pair{&state->track, "INSERT INTO tracks10 VALUES (?,?,?,?,?,?,?,?,?,?)"},
        std::pair{&state->stretch, "INSERT INTO play VALUES (?,?)"},
        std::pair{&state->period, "INSERT INTO periods VALUES (?,?,?)"},
        std::pair{&state->meta, "INSERT OR REPLACE INTO meta VALUES (?,?)"}})
    if (code = insert->Prepare(db, sql); code != SQLITE_OK)
      return SqliteStatus(db, code, name);
  if (pages == 0) {
    for (const auto& [key, value] : binding) {
      if (const auto status = state->SetRow(key, value); !status.ok())
        return status;
      state->rows.insert(key);
    }
    if (const auto status = state->SetRow(evidence_key::kBinding, keys); !status.ok())
      return status;
    if (const auto status = Exec(db, "COMMIT", name); !status.ok())
      return status;
    return std::unique_ptr<EvidenceWriter>(new EvidenceWriter(std::move(state)));
  }

  // A file that is there: the same binding, and where its scan stands.
  EvidenceMeta meta;
  try {
    if (const auto status = ReadMeta(db, work_file, limits, &meta); !status.ok())
      return status;
  } catch (const std::exception& error) {
    return absl::DataLossError(absl::StrCat(name, ": ", error.what()));
  }
  const auto stored = meta.find(evidence_key::kBinding);
  if (stored == meta.end())
    return absl::DataLossError(name + " does not say what its scan was bound to");
  EvidenceMeta before;
  for (const std::string_view line : absl::StrSplit(stored->second, '\n', absl::SkipEmpty())) {
    const std::string key(line);
    const auto row = meta.find(key);
    if (row == meta.end())
      return absl::DataLossError(absl::StrCat(name, " lacks the ", key, " its scan was bound to"));
    before.emplace(key, row->second);
  }
  for (const auto& [key, value] : before) {
    const auto now = binding.find(key);
    if (now == binding.end())
      return absl::FailedPreconditionError(
          absl::StrCat(name, " was made by a scan bound to a ", key, ", which this scan does not state"));
    if (now->second != value)
      return absl::FailedPreconditionError(absl::StrCat(name, " was made by a scan of another ", key));
  }
  for (const auto& [key, value] : binding)
    if (before.find(key) == before.end())
      return absl::FailedPreconditionError(absl::StrCat(name, " was made by a scan that was not bound to a ", key));
  // The scan's rows that are in. The file's own three have their places whether they are written yet or not.
  for (const auto& [key, value] : meta)
    if (!Reserved(key))
      state->rows.insert(key);
  if (static_cast<int64_t>(state->rows.size()) > most)
    return absl::FailedPreconditionError(
        absl::StrCat(name, " holds ", state->rows.size(), " meta rows of its scan, and a writer takes at most ", most));
  int64_t last = -1;
  for (const auto& status :
       {QueryInteger(db, "SELECT count(*) FROM instants", name, &state->instants),
        QueryInteger(db, "SELECT max(k) FROM instants", name, &last),
        QueryInteger(db, "SELECT count(*) FROM looks", name, &state->looks),
        QueryInteger(db, "SELECT count(*) FROM reads", name, &state->reads)})
    if (!status.ok())
      return status;
  if (state->instants > 0 && last != state->instants - 1)
    return absl::DataLossError(absl::StrCat(name, " holds ", state->instants, " instants, and the last is ", last));
  const auto flag = [&meta](const char* key) {
    const auto mark = EvidenceText(meta, key);
    return mark.ok() && *mark == "1";
  };
  state->has_tracks = flag(evidence_key::kTracks);
  state->complete = flag(evidence_key::kComplete);
  return std::unique_ptr<EvidenceWriter>(new EvidenceWriter(std::move(state)));
}

absl::Status EvidenceWriter::AppendInstant(
    const EvidenceInstant& instant,
    const std::vector<EvidenceLook>& looks,
    const std::vector<EvidenceRead>& reads) {
  State& state = *state_;
  const EvidenceLimits& limits = state.limits;
  if (const auto status = state.Usable(); !status.ok())
    return status;
  const auto refused = [&instant](const std::string& what) {
    return absl::InvalidArgumentError(absl::StrCat("Instant ", instant.k, ": ", what));
  };
  if (instant.k != state.instants)
    return absl::InvalidArgumentError(
        absl::StrCat("Instant ", instant.k, " cannot be added: the next instant is ", state.instants));
  if (state.instants == limits.instants)
    return refused(absl::StrCat("an evidence file holds at most ", limits.instants, " instants"));
  if (instant.looks != static_cast<int64_t>(looks.size()))
    return refused(absl::StrCat("it states ", instant.looks, " looks and comes with ", looks.size()));
  if (static_cast<int64_t>(looks.size()) > limits.looks_an_instant)
    return refused(absl::StrCat("an instant holds at most ", limits.looks_an_instant, " looks"));
  if (state.looks + static_cast<int64_t>(looks.size()) > limits.looks)
    return refused(absl::StrCat("an evidence file holds at most ", limits.looks, " looks"));
  if (state.reads + static_cast<int64_t>(reads.size()) > limits.reads)
    return refused(absl::StrCat("an evidence file holds at most ", limits.reads, " reads"));
  std::vector<int64_t> ordinals;
  for (const EvidenceLook& look : looks) {
    if (look.k != instant.k)
      return refused(absl::StrCat("a look of instant ", look.k, " came with it"));
    if (look.ordinal < 0 || (!ordinals.empty() && look.ordinal <= ordinals.back()))
      return refused(absl::StrCat("look ", look.ordinal, " does not come after the look before it"));
    ordinals.push_back(look.ordinal);
  }
  for (const EvidenceRead& read : reads) {
    if (read.k != instant.k)
      return refused(absl::StrCat("a read of instant ", read.k, " came with it"));
    if (!std::binary_search(ordinals.begin(), ordinals.end(), read.ordinal))
      return refused(absl::StrCat("a read is of look ", read.ordinal, ", which did not come with it"));
    if (read.reader.empty() || read.reader.size() > limits.name_bytes || read.band.empty() ||
        read.band.size() > limits.name_bytes)
      return refused(absl::StrCat("a reader's id and a band's name are 1 to ", limits.name_bytes, " bytes"));
    if (read.text.size() > limits.text_bytes)
      return refused(absl::StrCat("a read's text is at most ", limits.text_bytes, " bytes"));
  }

  const std::string name = Named(state.file);
  if (const auto status = state.Begin(); !status.ok())
    return status;
  if (const auto status = Exec(state.db, "SAVEPOINT addition", name); !status.ok())
    return status;
  state.instant.Int(1, instant.k);
  state.instant.Int(2, instant.frame);
  state.instant.Int(3, instant.sample_id);
  state.instant.Int(4, instant.pts_ns);
  state.instant.Int(5, instant.archive_pts_ns);
  state.instant.Real(6, instant.camera_left);
  state.instant.Real(7, instant.camera_top);
  state.instant.Real(8, instant.camera_width);
  state.instant.Real(9, instant.camera_height);
  state.instant.Real(10, instant.angle_deg);
  state.instant.Int(11, instant.looks);
  int code = state.instant.Run();
  for (size_t i = 0; code == SQLITE_OK && i < looks.size(); ++i) {
    const EvidenceLook& look = looks[i];
    state.look.Int(1, look.k);
    state.look.Int(2, look.ordinal);
    state.look.Int(3, Signed(look.track_id));
    state.look.Int(4, look.class_id);
    state.look.Real(5, look.left);
    state.look.Real(6, look.top);
    state.look.Real(7, look.width);
    state.look.Real(8, look.height);
    state.look.Real(9, look.score);
    state.look.Real(10, look.source_height);
    state.look.Int(11, look.in_source ? 1 : 0);
    state.look.Real(12, look.inside_box);
    state.look.Real(13, look.velocity_x);
    state.look.Real(14, look.velocity_y);
    state.look.Real(15, look.velocity_dt);
    state.look.Real(16, look.speed_heights);
    state.look.Blob(17, look.colour.data(), kColourBytes);
    code = state.look.Run();
  }
  for (size_t i = 0; code == SQLITE_OK && i < reads.size(); ++i) {
    const EvidenceRead& read = reads[i];
    state.read.Int(1, read.k);
    state.read.Int(2, read.ordinal);
    state.read.Text(3, read.reader);
    state.read.Text(4, read.band);
    state.read.Real(5, read.inside);
    state.read.Int(6, read.overlay ? 1 : 0);
    state.read.Text(7, read.text);
    state.read.Real(8, read.confidence);
    state.read.Real(9, read.logit1);
    state.read.Real(10, read.logit2);
    code = state.read.Run();
  }
  if (code != SQLITE_OK)
    return state.Undo(SqliteStatus(state.db, code, absl::StrCat("Instant ", instant.k, " of ", name)));
  if (const auto status = Exec(state.db, "RELEASE addition", name); !status.ok())
    return state.Undo(status);
  ++state.instants;
  state.looks += static_cast<int64_t>(looks.size());
  state.reads += static_cast<int64_t>(reads.size());
  return absl::OkStatus();
}

absl::Status EvidenceWriter::WriteTracks(
    const std::vector<EvidenceTrack>& tracks,
    const std::vector<EvidenceStretch>& play,
    const std::vector<EvidencePeriod>& periods) {
  State& state = *state_;
  const EvidenceLimits& limits = state.limits;
  if (const auto status = state.Usable(); !status.ok())
    return status;
  const std::string name = Named(state.file);
  if (state.has_tracks)
    return absl::FailedPreconditionError(name + " holds its ten-a-second tracks, play and periods already");
  if (static_cast<int64_t>(tracks.size()) > limits.tracks)
    return absl::InvalidArgumentError(
        absl::StrCat("An evidence file holds at most ", limits.tracks, " rows of the ten-a-second tracks"));
  if (static_cast<int64_t>(play.size()) > limits.play_stretches)
    return absl::InvalidArgumentError(
        absl::StrCat("An evidence file holds at most ", limits.play_stretches, " stretches of play"));
  if (static_cast<int64_t>(periods.size()) > limits.periods)
    return absl::InvalidArgumentError(absl::StrCat("An evidence file holds at most ", limits.periods, " periods"));
  for (size_t i = 1; i < tracks.size(); ++i)
    if (std::pair(tracks[i].sample_id, tracks[i].ordinal) <= std::pair(tracks[i - 1].sample_id, tracks[i - 1].ordinal))
      return absl::InvalidArgumentError(
          absl::StrCat("Row ", i, " of the ten-a-second tracks does not come after the row before it"));
  for (size_t i = 0; i < play.size(); ++i)
    if (play[i].end_ns <= play[i].start_ns || (i > 0 && play[i].start_ns < play[i - 1].end_ns))
      return absl::InvalidArgumentError(
          absl::StrCat("Stretch ", i, " of the play is empty or begins before the one before it ends"));
  for (size_t i = 0; i < periods.size(); ++i)
    if (periods[i].number != static_cast<int64_t>(i) + 1 || periods[i].end_ns <= periods[i].start_ns)
      return absl::InvalidArgumentError(absl::StrCat("Period ", i + 1, " is numbered otherwise or is empty"));

  if (const auto status = state.Begin(); !status.ok())
    return status;
  if (const auto status = Exec(state.db, "SAVEPOINT addition", name); !status.ok())
    return status;
  int code = SQLITE_OK;
  for (size_t i = 0; code == SQLITE_OK && i < tracks.size(); ++i) {
    const EvidenceTrack& track = tracks[i];
    state.track.Int(1, track.sample_id);
    state.track.Int(2, track.ordinal);
    state.track.Int(3, track.pts_ns);
    state.track.Int(4, Signed(track.track_id));
    state.track.Int(5, track.class_id);
    state.track.Real(6, track.left);
    state.track.Real(7, track.top);
    state.track.Real(8, track.width);
    state.track.Real(9, track.height);
    state.track.Real(10, track.score);
    code = state.track.Run();
  }
  for (size_t i = 0; code == SQLITE_OK && i < play.size(); ++i) {
    state.stretch.Int(1, play[i].start_ns);
    state.stretch.Int(2, play[i].end_ns);
    code = state.stretch.Run();
  }
  for (size_t i = 0; code == SQLITE_OK && i < periods.size(); ++i) {
    state.period.Int(1, periods[i].number);
    state.period.Int(2, periods[i].start_ns);
    state.period.Int(3, periods[i].end_ns);
    code = state.period.Run();
  }
  if (code != SQLITE_OK)
    return state.Undo(SqliteStatus(state.db, code, "The ten-a-second tracks of " + name));
  if (const auto status = state.SetRow(evidence_key::kTracks, "1"); !status.ok())
    return state.Undo(status);
  if (const auto status = Exec(state.db, "RELEASE addition", name); !status.ok())
    return state.Undo(status);
  state.has_tracks = true;
  return absl::OkStatus();
}

absl::Status EvidenceWriter::SetMeta(std::string_view key, std::string_view value) {
  State& state = *state_;
  if (const auto status = state.Usable(); !status.ok())
    return status;
  if (const auto status = CheckMetaRow(key, value, state.limits); !status.ok())
    return status;
  const std::string name(key);
  if (state.binding.find(name) != state.binding.end())
    return absl::InvalidArgumentError(
        absl::StrCat("The evidence key ", key, " is part of what the scan is bound to and cannot be set again"));
  // A row that is in is set again in its place; a new one needs a place beside the file's own three.
  const int64_t most = state.limits.meta_rows - kOwnMetaRows;
  if (state.rows.find(name) == state.rows.end() && static_cast<int64_t>(state.rows.size()) >= most)
    return absl::InvalidArgumentError(
        absl::StrCat("The evidence key ", key, " is one meta row too many: a scan writes at most ", most));
  if (const auto status = state.Begin(); !status.ok())
    return status;
  if (const auto status = state.SetRow(key, value); !status.ok())
    return status;
  state.rows.insert(name);
  return absl::OkStatus();
}

absl::Status EvidenceWriter::Commit() {
  State& state = *state_;
  if (const auto status = state.Usable(); !status.ok())
    return status;
  if (!state.in_transaction)
    return absl::OkStatus();
  const auto status = Exec(state.db, "COMMIT", Named(state.file));
  if (!status.ok()) {
    // What is in and what is not is SQLite's to say now, at the next Open.
    state.broken = absl::Status(status.code(), absl::StrCat(status.message(), "; open the work file again"));
    return status;
  }
  state.in_transaction = false;
  return absl::OkStatus();
}

absl::Status EvidenceWriter::Complete() {
  State& state = *state_;
  if (const auto status = state.Usable(); !status.ok())
    return status;
  if (!state.has_tracks)
    return absl::FailedPreconditionError(
        Named(state.file) + " cannot be complete: its ten-a-second tracks, play and periods are not in");
  if (const auto status = state.Begin(); !status.ok())
    return status;
  if (const auto status = state.SetRow(evidence_key::kComplete, "1"); !status.ok())
    return status;
  if (const auto status = Commit(); !status.ok())
    return status;
  state.complete = true;
  state.Close();
  return absl::OkStatus();
}

// ---- Publication and reading.

// What marks the answer of a publication whose file is in its place: see PublishedUnflushed.
constexpr char kPublishedUnflushed[] = "hstream-shifts/published-unflushed";

absl::Status PublishEvidence(const fs::path& work_file, const fs::path& staging_file, const fs::path& destination) {
  // The staging file is made anew: it must not be the work file under another name.
  std::error_code none;
  if (fs::equivalent(work_file, staging_file, none) || fs::equivalent(work_file, destination, none))
    return absl::InvalidArgumentError(Named(work_file) + " cannot be published onto itself");
  // The work file as a reader would take it: complete, at rest, evidence.
  try {
    std::unique_ptr<recording::Database> db;
    if (const auto status = OpenFinished(work_file, &db); !status.ok())
      return status;
  } catch (const std::exception& error) {
    return absl::FailedPreconditionError(absl::StrCat(Named(work_file), " cannot be published: ", error.what()));
  }
  absl::Status status = CopyAndSync(work_file, staging_file);
  if (status.ok() && ::rename(staging_file.c_str(), destination.c_str()) != 0)
    status =
        absl::ErrnoToStatus(errno, absl::StrCat("Cannot rename ", Named(staging_file), " to ", Named(destination)));
  if (!status.ok()) {
    std::error_code ignored;
    fs::remove(staging_file, ignored);
    return status;
  }
  const fs::path directory = destination.parent_path().empty() ? fs::path(".") : destination.parent_path();
  if (const absl::Status synced = SyncDirectory(directory); !synced.ok()) {
    // The file has its name and every byte of it was synchronized before that: it is not this call's to take
    // back. The sync of the directory is what makes the name itself last through a power cut.
    std::string step(synced.message());
    if (step.rfind("Cannot ", 0) == 0)
      step[0] = 'c';
    absl::Status unflushed(
        synced.code(),
        absl::StrCat(
            Named(destination),
            " holds the whole evidence and has its name, but a step after that failed: ",
            step,
            ". The file is left as it is"));
    unflushed.SetPayload(kPublishedUnflushed, absl::Cord("1"));
    return unflushed;
  }
  return absl::OkStatus();
}

bool PublishedUnflushed(const absl::Status& status) {
  return status.GetPayload(kPublishedUnflushed).has_value();
}

absl::StatusOr<EvidenceMeta> ReadEvidenceMeta(const fs::path& file, const EvidenceLimits& limits) {
  try {
    std::unique_ptr<recording::Database> db;
    if (const auto status = OpenFinished(file, &db); !status.ok())
      return status;
    EvidenceMeta meta;
    if (const auto status = ReadMeta(db->get(), file, limits, &meta); !status.ok())
      return status;
    return meta;
  } catch (const std::exception& error) {
    return Damaged(file, error.what());
  }
}

absl::StatusOr<Evidence> ReadEvidence(const fs::path& file, const EvidenceLimits& limits) {
  try {
    std::unique_ptr<recording::Database> db;
    if (const auto status = OpenFinished(file, &db); !status.ok())
      return status;
    Evidence evidence;
    if (const auto status = ReadMeta(db->get(), file, limits, &evidence.meta); !status.ok())
      return status;
    if (const auto status = ReadTables(db->get(), file, limits, &evidence); !status.ok())
      return status;
    return evidence;
  } catch (const std::exception& error) {
    return Damaged(file, error.what());
  }
}

} // namespace hm::shifts
