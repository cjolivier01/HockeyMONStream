#include "hstream/src/libs/recording/PublishedArchives.h"

#include <dirent.h>
#include <fcntl.h>
#include <json-glib/json-glib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstring>
#include <string_view>

#include "hstream/src/libs/common/JsonSyntax.h"
#include "hstream/src/libs/recording/Database.h"

namespace hm::recording {
namespace {
namespace fs = std::filesystem;

// A sidecar is a few lines. This bounds what is read of a file that is something else.
constexpr size_t kMaximumSidecarBytes = size_t{1} << 20;

// The blanks the desktop takes from the two ends of a game id, as UTF-8: the six of ASCII and the separators
// of Unicode. The desktop has always matched a game's archives with its id trimmed so.
constexpr std::string_view kBlanks[] = {
    "\t",           "\n",           "\v",           "\f",           "\r",           " ",
    "\xc2\x85",     "\xc2\xa0",     "\xe1\x9a\x80", "\xe2\x80\x80", "\xe2\x80\x81", "\xe2\x80\x82",
    "\xe2\x80\x83", "\xe2\x80\x84", "\xe2\x80\x85", "\xe2\x80\x86", "\xe2\x80\x87", "\xe2\x80\x88",
    "\xe2\x80\x89", "\xe2\x80\x8a", "\xe2\x80\xa8", "\xe2\x80\xa9", "\xe2\x80\xaf", "\xe2\x81\x9f",
    "\xe3\x80\x80",
};

bool Consume(std::string_view* text, std::string_view prefix) {
  if (text->substr(0, prefix.size()) != prefix)
    return false;
  text->remove_prefix(prefix.size());
  return true;
}

std::string_view Trimmed(std::string_view text) {
  for (bool taken = true; taken;) {
    taken = false;
    for (const std::string_view blank : kBlanks) {
      if (Consume(&text, blank))
        taken = true;
      if (text.size() >= blank.size() && text.substr(text.size() - blank.size()) == blank) {
        text.remove_suffix(blank.size());
        taken = true;
      }
    }
  }
  return text;
}

// The game id as an archive's name spells it. Empty for an id that names no game.
std::string SafeGameId(const std::string& game_id) {
  std::string safe;
  bool separator = false;
  for (const char character : Trimmed(game_id)) {
    const bool slash = character == '/' || character == '\\';
    if (!slash)
      safe.push_back(character);
    else if (!separator)
      safe.push_back('_');
    separator = slash;
  }
  return safe;
}

bool Digits(std::string_view text) {
  for (const char character : text)
    if (character < '0' || character > '9')
      return false;
  return !text.empty();
}

// What a name without its extension says as an archive of the game whose id is spelled `safe`.
struct Stem {
  PublishedArchiveName name;
  bool numbered = false;
};
std::optional<Stem> ParseStem(const std::string& safe, std::string_view stem) {
  if (safe.empty() || !Consume(&stem, safe) || !Consume(&stem, "-"))
    return std::nullopt;
  Stem parsed;
  for (const char* route : {"tracking", "stitched", "program_4k", "program_mobile", "program_8k"}) {
    std::string_view rest = stem;
    if (Consume(&rest, route) && Consume(&rest, "_output")) {
      parsed.name.route = route;
      stem = rest;
      break;
    }
  }
  if (parsed.name.route.empty())
    return std::nullopt;
  parsed.name.kind =
      parsed.name.route == "tracking" || parsed.name.route == "program_8k" ? "program" : parsed.name.route;
  Consume(&stem, "-with-audio");
  if (Consume(&stem, "--")) {
    size_t length = 0;
    const auto in_label = [](char character) {
      return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') ||
          (character >= '0' && character <= '9') || character == '_';
    };
    while (length < stem.size() && in_label(stem[length]))
      ++length;
    if (length == 0)
      return std::nullopt;
    parsed.name.label = std::string(stem.substr(0, length));
    stem.remove_prefix(length);
  }
  if (Consume(&stem, "-")) {
    if (!Digits(stem))
      return std::nullopt;
    parsed.numbered = true;
    // A number no 64 bits hold reads as none, as the desktop has always read it.
    int64_t generation = 0;
    for (const char digit : stem) {
      if (generation > (INT64_MAX - (digit - '0')) / 10) {
        generation = 0;
        break;
      }
      generation = generation * 10 + (digit - '0');
    }
    parsed.name.generation = generation;
    stem = {};
  }
  if (!stem.empty())
    return std::nullopt;
  return parsed;
}

// Archives by fidelity: the full-resolution Program output first, then its 4K reduction, then its H.264 copy,
// then the stitched panorama. Codec is what keeps the H.264 copy last where the baseline gives it and the 4K
// copy the same size: the two bit rates are set independently and neither order is guaranteed. A Program copy
// of any size comes before the panorama.
int KindRank(const std::string& kind) {
  if (kind == "program")
    return 0;
  if (kind == "program_4k")
    return 1;
  if (kind == "program_mobile")
    return 2;
  return 3;
}

struct Closing {
  int fd;
  ~Closing() {
    if (fd >= 0)
      ::close(fd);
  }
};

// A member's number, written as an integer or as a real. nullopt where the member is absent or no number.
std::optional<double> NumberOf(JsonObject* object, const char* member) {
  JsonNode* node = json_object_get_member(object, member);
  if (!node || !JSON_NODE_HOLDS_VALUE(node))
    return std::nullopt;
  const GType type = json_node_get_value_type(node);
  if (type == G_TYPE_INT64)
    return static_cast<double>(json_node_get_int(node));
  if (type == G_TYPE_DOUBLE)
    return json_node_get_double(node);
  return std::nullopt;
}

// A whole number from zero to `limit`, however it is written.
template <typename Integer>
std::optional<Integer> WholeNumberOf(JsonObject* object, const char* member, double limit) {
  const auto number = NumberOf(object, member);
  if (!number || *number < 0 || *number > limit || *number != static_cast<double>(static_cast<Integer>(*number)))
    return std::nullopt;
  return static_cast<Integer>(*number);
}

std::optional<std::string> TextOf(JsonObject* object, const char* member) {
  JsonNode* node = json_object_get_member(object, member);
  if (!node || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_STRING)
    return std::nullopt;
  return std::string(json_node_get_string(node));
}

// An archive's name without its extension: all of it before its last point.
std::string_view WithoutExtension(std::string_view name) {
  const size_t point = name.rfind('.');
  return point == std::string_view::npos ? name : name.substr(0, point);
}

// What the pairing reads of an archive's name: the number at its end and, of a name of this game, its label.
struct Pairing {
  bool usable = false; // false for an empty game id and for a number no 64 bits hold
  bool numbered = false; // the name ends in `-N`
  std::string written; // `-N` as the name has it, leading zeros kept
  std::string number; // `-N` with the number as a number
  std::string label; // `--LABEL` or empty
  std::string stem; // GAME_telemetry
};
Pairing ReadPairing(const std::string& game_id, const std::string& archive_name) {
  Pairing pairing;
  if (game_id.empty() || game_id.find('\0') != std::string::npos)
    return pairing;
  const std::string_view name = WithoutExtension(archive_name);
  const size_t dash = name.rfind('-');
  if (dash != std::string_view::npos && Digits(name.substr(dash + 1))) {
    uint64_t generation = 0;
    for (const char digit : name.substr(dash + 1)) {
      const uint64_t value = static_cast<uint64_t>(digit - '0');
      if (generation > (UINT64_MAX - value) / 10)
        return pairing;
      generation = generation * 10 + value;
    }
    pairing.numbered = true;
    pairing.written = std::string(name.substr(dash));
    pairing.number = "-" + std::to_string(generation);
  }
  // A label is read only at its place in a name of this game, whose id can hold hyphens of its own. A name
  // has a label only before a number.
  const auto parsed = ParseStem(SafeGameId(game_id), name);
  if (parsed && parsed->numbered && !parsed->name.label.empty())
    pairing.label = "--" + parsed->name.label;
  // The database's stem takes the game id as it is given: only its slashes are replaced.
  pairing.stem = TelemetryDatabaseStem(game_id);
  pairing.usable = true;
  return pairing;
}
} // namespace

std::optional<PublishedArchiveName> ParsePublishedArchiveName(const std::string& game_id, const std::string& name) {
  constexpr std::string_view kExtension = ".mp4";
  if (name.size() < kExtension.size())
    return std::nullopt;
  const size_t point = name.size() - kExtension.size();
  for (size_t i = 0; i < kExtension.size(); ++i) {
    const char character = name[point + i];
    if ((character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character) != kExtension[i])
      return std::nullopt;
  }
  const auto parsed = ParseStem(SafeGameId(game_id), std::string_view(name).substr(0, point));
  if (!parsed)
    return std::nullopt;
  return parsed->name;
}

std::string ArchiveSidecarName(const std::string& archive_name) {
  return archive_name + kArchiveSidecarSuffix;
}

absl::StatusOr<ArchiveSidecar> ReadArchiveSidecar(const std::filesystem::path& archive) {
  const std::string path = ArchiveSidecarName(archive.string());
  const Closing file{::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC)};
  if (file.fd < 0) {
    const int code = errno;
    if (code == ENOENT || code == ENOTDIR)
      return absl::NotFoundError("No archive sidecar at " + path);
    return absl::UnknownError("Could not read " + path + ": " + std::strerror(code));
  }
  struct stat status {};
  if (::fstat(file.fd, &status) != 0 || !S_ISREG(status.st_mode))
    return absl::UnknownError("Could not read " + path + ": it is not a file");
  std::string text;
  while (text.size() <= kMaximumSidecarBytes) {
    char buffer[4096];
    const ssize_t count = ::read(file.fd, buffer, sizeof(buffer));
    if (count < 0 && errno == EINTR)
      continue;
    if (count < 0)
      return absl::UnknownError("Could not read " + path + ": " + std::strerror(errno));
    if (count == 0)
      break;
    text.append(buffer, static_cast<size_t>(count));
  }
  const auto invalid = [&](const std::string& why) {
    return absl::InvalidArgumentError("Invalid archive sidecar at " + path + ": " + why);
  };
  if (text.size() > kMaximumSidecarBytes)
    return invalid("it is larger than a sidecar");
  std::string_view json = text;
  Consume(&json, "\xef\xbb\xbf");
  JsonSyntax rules;
  rules.repeated_members = true;
  if (const std::string error = JsonSyntaxError(json, rules); !error.empty())
    return invalid(error);
  JsonParser* parser = json_parser_new();
  struct Unref {
    JsonParser* parser;
    ~Unref() {
      g_object_unref(parser);
    }
  } unref{parser};
  GError* failure = nullptr;
  if (!json_parser_load_from_data(parser, json.data(), static_cast<gssize>(json.size()), &failure)) {
    // The text is JSON, so this is the library's own failure. What it says of a text can repeat the text.
    g_clear_error(&failure);
    return invalid("it cannot be read");
  }
  JsonNode* root = json_parser_get_root(parser);
  if (!root || !JSON_NODE_HOLDS_OBJECT(root))
    return invalid("it is not an object");
  JsonObject* object = json_node_get_object(root);
  if (NumberOf(object, "schema") != 1.0)
    return absl::InvalidArgumentError("Unsupported archive sidecar schema at " + path);
  const auto start = WholeNumberOf<int64_t>(object, "start_time_ms", 1e15);
  if (!start)
    return absl::InvalidArgumentError("Archive sidecar at " + path + " has no usable start time");
  ArchiveSidecar sidecar;
  sidecar.start_time_ms = *start;
  sidecar.duration_ms = WholeNumberOf<int64_t>(object, "duration_ms", 1e15);
  sidecar.width = WholeNumberOf<int>(object, "width", INT_MAX);
  sidecar.height = WholeNumberOf<int>(object, "height", INT_MAX);
  sidecar.game_id = TextOf(object, "game_id");
  sidecar.kind = TextOf(object, "kind");
  return sidecar;
}

std::vector<PublishedArchive> DiscoverPublishedArchives(const std::filesystem::path& game, const std::string& game_id) {
  std::vector<PublishedArchive> archives;
  if (game.empty() || SafeGameId(game_id).empty())
    return archives;
  DIR* directory = ::opendir(game.c_str());
  if (!directory)
    return archives;
  std::vector<std::string> names;
  while (const dirent* entry = ::readdir(directory))
    if (entry->d_name[0] != '.')
      names.emplace_back(entry->d_name);
  ::closedir(directory);
  // By name first: two archives that rank alike keep this order.
  std::sort(names.begin(), names.end());
  for (const std::string& name : names) {
    const auto parsed = ParsePublishedArchiveName(game_id, name);
    if (!parsed)
      continue;
    struct stat status {};
    if (::lstat((game / name).c_str(), &status) != 0 || !S_ISREG(status.st_mode) || status.st_size <= 0)
      continue;
    // Publication reserves a destination before it links the archive there and removes the reservation when
    // the archive is whole.
    struct stat guard {};
    if (::lstat((game / "_hockeymon" / (name + ".hstream-pin")).c_str(), &guard) == 0)
      continue;
    PublishedArchive archive;
    archive.name = name;
    archive.route = parsed->route;
    archive.kind = parsed->kind;
    archive.label = parsed->label;
    archive.generation = parsed->generation;
    archive.size = static_cast<uint64_t>(status.st_size);
    if (const auto sidecar = ReadArchiveSidecar(game / name); sidecar.ok()) {
      archive.start_time_ms = sidecar->start_time_ms;
      archive.duration_ms = sidecar->duration_ms.value_or(-1);
      archive.width = sidecar->width.value_or(0);
      archive.height = sidecar->height.value_or(0);
      archive.sidecar_game_id = sidecar->game_id.value_or("");
      archive.sidecar_kind = sidecar->kind.value_or("");
    }
    archives.push_back(std::move(archive));
  }
  std::stable_sort(archives.begin(), archives.end(), [](const PublishedArchive& left, const PublishedArchive& right) {
    const int left_rank = KindRank(left.kind), right_rank = KindRank(right.kind);
    if (left_rank != right_rank)
      return left_rank < right_rank;
    return left.generation > right.generation;
  });
  return archives;
}

std::vector<std::string> TelemetryDatabaseNamesFor(const std::string& game_id, const std::string& archive_name) {
  std::vector<std::string> names;
  const Pairing pairing = ReadPairing(game_id, archive_name);
  if (!pairing.usable)
    return names;
  const auto add = [&](const std::string& name) {
    if (std::find(names.begin(), names.end(), name) == names.end())
      names.push_back(name);
  };
  const auto recorded = [&](const std::string& label) {
    if (pairing.numbered) {
      add(pairing.stem + label + pairing.written + ".db");
      add(pairing.stem + label + pairing.number + ".db");
    }
    add("hstream_telemetry" + label + pairing.written + ".db");
    add("hm_telemetry" + label + pairing.written + ".db");
    // An earlier recording could carry the number zero; no writer makes one now.
    if (!pairing.numbered)
      add(pairing.stem + label + "-0.db");
  };
  recorded(pairing.label);
  if (!pairing.label.empty())
    recorded("");
  return names;
}

std::string ExpectedTelemetryDatabaseName(const std::string& game_id, const std::string& archive_name) {
  const Pairing pairing = ReadPairing(game_id, archive_name);
  if (!pairing.usable || !pairing.numbered)
    return {};
  return pairing.stem + pairing.label + pairing.number + ".db";
}

} // namespace hm::recording
