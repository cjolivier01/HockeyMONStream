#include "hstream/src/libs/recording/Database.h"
#include <sys/random.h>
#include <array>
#include <cerrno>
#include <iomanip>
#include <limits>
#include <regex>
#include <sstream>
#include "hstream/src/libs/common/OutputLabel.h"
#include "hstream/src/libs/recording/Schema.h"

namespace hm::recording {
Statement::Statement(sqlite3* db, const std::string& sql) {
  if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement_, nullptr) != SQLITE_OK)
    throw std::runtime_error(sqlite3_errmsg(db));
}
Statement::~Statement() {
  sqlite3_finalize(statement_);
}
void Statement::Check(int code) const {
  if (code != SQLITE_OK)
    throw std::runtime_error(sqlite3_errmsg(sqlite3_db_handle(statement_)));
}
void Statement::Bind(int c, const std::string& v) {
  Check(sqlite3_bind_text(statement_, c, v.data(), v.size(), SQLITE_TRANSIENT));
}
void Statement::Blob(int c, const std::string& v) {
  Check(sqlite3_bind_blob(statement_, c, v.data(), v.size(), SQLITE_TRANSIENT));
}
void Statement::Bind(int c, double v) {
  Check(sqlite3_bind_double(statement_, c, v));
}
void Statement::Bind(int c, uint64_t v) {
  if (v > uint64_t(std::numeric_limits<int64_t>::max()))
    throw std::runtime_error("Telemetry integer exceeds SQLite range");
  Check(sqlite3_bind_int64(statement_, c, v));
}
void Statement::Bind(int c, int v) {
  Check(sqlite3_bind_int(statement_, c, v));
}
void Statement::Null(int c) {
  Check(sqlite3_bind_null(statement_, c));
}
bool Statement::Next() {
  const int code = sqlite3_step(statement_);
  if (code == SQLITE_ROW)
    return true;
  if (code == SQLITE_DONE)
    return false;
  throw std::runtime_error(sqlite3_errmsg(sqlite3_db_handle(statement_)));
}
void Statement::Execute() {
  if (Next())
    throw std::runtime_error("Unexpected SQL row");
  Reset();
}
void Statement::Reset() {
  Check(sqlite3_reset(statement_));
  Check(sqlite3_clear_bindings(statement_));
}
std::string Statement::Text(int c) const {
  const auto* p = sqlite3_column_text(statement_, c);
  return p ? std::string(reinterpret_cast<const char*>(p), sqlite3_column_bytes(statement_, c)) : std::string();
}
std::string Statement::Bytes(int c) const {
  const auto* p = sqlite3_column_blob(statement_, c);
  return p ? std::string(static_cast<const char*>(p), sqlite3_column_bytes(statement_, c)) : std::string();
}
int64_t Statement::Int(int c) const {
  return sqlite3_column_int64(statement_, c);
}
double Statement::Real(int c) const {
  return sqlite3_column_double(statement_, c);
}
bool Statement::IsNull(int c) const {
  return sqlite3_column_type(statement_, c) == SQLITE_NULL;
}
Database::Database(const std::string& path, bool writable) {
  const int code =
      sqlite3_open_v2(path.c_str(), &db_, writable ? SQLITE_OPEN_READWRITE : SQLITE_OPEN_READONLY, nullptr);
  if (code != SQLITE_OK) {
    const std::string error = db_ ? sqlite3_errmsg(db_) : "Cannot allocate SQLite connection";
    sqlite3_close(db_);
    db_ = nullptr;
    throw std::runtime_error(path + ": " + error);
  }
  sqlite3_busy_timeout(db_, 5000);
  Exec("PRAGMA foreign_keys=ON");
}
Database::~Database() {
  sqlite3_close_v2(db_);
}
void Database::Exec(const std::string& sql) {
  char* message = nullptr;
  if (sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &message) != SQLITE_OK) {
    std::string error = message ? message : sqlite3_errmsg(db_);
    sqlite3_free(message);
    throw std::runtime_error(error);
  }
}
void Database::Validate() {
  Statement app(db_, "PRAGMA application_id");
  Statement version(db_, "PRAGMA user_version");
  if (!app.Next() || app.Int(0) != 1213027156 || !version.Next() || version.Int(0) != 1)
    throw std::runtime_error("Unsupported hockey telemetry database schema");
}
std::string NewGuid() {
  std::array<unsigned char, 16> bytes{};
  size_t offset = 0;
  while (offset < bytes.size()) {
    const auto n = getrandom(bytes.data() + offset, bytes.size() - offset, 0);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      throw std::runtime_error("Cannot generate recording GUID");
    offset += n;
  }
  bytes[6] = (bytes[6] & 15) | 64;
  bytes[8] = (bytes[8] & 63) | 128;
  std::ostringstream out;
  for (size_t i = 0; i < bytes.size(); ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10)
      out << '-';
    out << std::hex << std::setw(2) << std::setfill('0') << int(bytes[i]);
  }
  return out.str();
}
const char* Schema() {
  return kRecordingSchema;
}
bool IsSqliteRecordingPath(const std::string& path) {
  const auto has_suffix = [&path](const char* suffix) {
    const size_t length = std::char_traits<char>::length(suffix);
    return path.size() >= length && path.compare(path.size() - length, length, suffix) == 0;
  };
  return has_suffix(".db") || has_suffix(".sqlite") || has_suffix(".sqlite3");
}
std::string TelemetryDatabaseStem(const std::string& game_id) {
  if (game_id.empty() || game_id.find('\0') != std::string::npos)
    throw std::runtime_error("Telemetry requires a nonempty game ID without NUL characters");
  static const std::regex separators(R"([\\/]+)");
  return std::regex_replace(game_id, separators, "_") + "_telemetry";
}
std::string TelemetryDatabaseFilename(const std::string& game_id, uint64_t generation) {
  if (generation == 0)
    throw std::invalid_argument("Telemetry version must start at one");
  return TelemetryDatabaseStem(game_id) + "-" + std::to_string(generation) + ".db";
}
std::optional<uint64_t> TelemetryDatabaseGeneration(const std::string& filename) {
  // A run's label stands between the stem and the number, in either of its published forms. The older stems
  // without a number are from before a run could plan its camera: they take a label behind two dashes, as they did.
  static const std::string label = std::string(hm::output_label::kPublishedPattern) + "?";
  static const std::regex numbered(R"(^.+_telemetry)" + label + R"(-([0-9]+)\.(?:db|sqlite|sqlite3)$)");
  static const std::regex legacy(
      R"(^(?:hstream|hm)_telemetry(?:--[A-Za-z0-9_]+)?(?:-([0-9]+))?\.(?:db|sqlite|sqlite3)$)");
  std::smatch match;
  if (!std::regex_match(filename, match, numbered) && !std::regex_match(filename, match, legacy))
    return std::nullopt;
  return match[1].matched ? std::stoull(match[1]) : 0;
}
} // namespace hm::recording
