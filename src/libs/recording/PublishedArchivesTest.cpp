#include "hstream/src/libs/recording/PublishedArchives.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace hm::recording;

namespace {
bool ok = true;
void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ok = false;
  }
}

fs::path Scratch() {
  const char* root = std::getenv("TEST_TMPDIR");
  std::string pattern = (root && *root ? fs::path(root) : fs::temp_directory_path()) / "published-archives-XXXXXX";
  if (!::mkdtemp(pattern.data()))
    throw std::runtime_error("cannot make a scratch directory");
  return pattern;
}

void Write(const fs::path& path, const std::string& bytes) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << bytes;
}

std::string Shown(const std::vector<std::string>& names) {
  std::string text;
  for (const auto& name : names)
    text += (text.empty() ? "" : ", ") + name;
  return text;
}

// What a name says, as one line: route, kind, label and number; or `no archive`.
std::string Parsed(const std::string& game, const std::string& name) {
  const auto parsed = ParsePublishedArchiveName(game, name);
  if (!parsed)
    return "no archive";
  return parsed->route + " " + parsed->kind + " [" + parsed->label + "] " + std::to_string(parsed->generation);
}

void Names() {
  const std::vector<std::vector<std::string>> rows = {
      // The five routes, of which two are the Program archive.
      {"game", "game-tracking_output-with-audio-7.mp4", "tracking program [] 7"},
      {"game", "game-program_8k_output-with-audio-7.mp4", "program_8k program [] 7"},
      {"game", "game-program_4k_output-with-audio-7.mp4", "program_4k program_4k [] 7"},
      {"game", "game-program_mobile_output-with-audio-7.mp4", "program_mobile program_mobile [] 7"},
      {"game", "game-stitched_output-with-audio-7.mp4", "stitched stitched [] 7"},
      // Without sound, without a number, with a label, with both.
      {"game", "game-stitched_output.mp4", "stitched stitched [] 0"},
      {"game", "game-stitched_output-12.mp4", "stitched stitched [] 12"},
      {"game", "game-tracking_output-with-audio.mp4", "tracking program [] 0"},
      {"game", "game-program_8k_output-with-audio--first-8.mp4", "program_8k program [first] 8"},
      {"game", "game-program_8k_output-with-audio--trial_2-10.mp4", "program_8k program [trial_2] 10"},
      {"game",
       "game-program_8k_output-with-audio--lookahead_Trial_2-31.mp4",
       "program_8k program [lookahead_Trial_2] 31"},
      {"game", "game-program_8k_output--first-8.mp4", "program_8k program [first] 8"},
      {"game", "game-program_8k_output-with-audio--first.mp4", "program_8k program [first] 0"},
      // A label is letters of either case, digits and underscores, and nothing else.
      {"game", "game-stitched_output--AZ_az_09-3.mp4", "stitched stitched [AZ_az_09] 3"},
      {"game", "game-stitched_output--_-3.mp4", "stitched stitched [_] 3"},
      {"game", "game-stitched_output--a{b-3.mp4", "no archive"},
      {"game", "game-stitched_output--a[b-3.mp4", "no archive"},
      {"game", "game-stitched_output--a@b-3.mp4", "no archive"},
      {"game", "game-stitched_output--a`b-3.mp4", "no archive"},
      {"game", "game-stitched_output--a/b-3.mp4", "no archive"},
      {"game", "game-stitched_output--a:b-3.mp4", "no archive"},
      {"game", "game-stitched_output--a.b-3.mp4", "no archive"},
      {"game", "game-stitched_output--{-3.mp4", "no archive"},
      {"game", "game-stitched_output-3:.mp4", "no archive"},
      {"game", "game-stitched_output-/3.mp4", "no archive"},
      {"game", "game-stitched_output-:.mp4", "no archive"},
      {"game", "game-stitched_output-/.mp4", "no archive"},
      // A label can be digits; the number is then the one after it, or none.
      {"game", "game-stitched_output--12-3.mp4", "stitched stitched [12] 3"},
      {"game", "game-stitched_output--12.mp4", "stitched stitched [12] 0"},
      // A number is read as a number: zeros before it count for nothing, and one no 64 bits hold reads as none.
      {"game", "game-tracking_output-with-audio-0007.mp4", "tracking program [] 7"},
      {"game", "game-tracking_output-with-audio-0.mp4", "tracking program [] 0"},
      {"game", "game-tracking_output-9223372036854775807.mp4", "tracking program [] 9223372036854775807"},
      {"game", "game-tracking_output-9223372036854775808.mp4", "tracking program [] 0"},
      {"game", "game-tracking_output-99999999999999999999999.mp4", "tracking program [] 0"},
      // The extension in any mix of capital and small letters, and no other.
      {"game", "game-program_4k_output-with-audio-3.MP4", "program_4k program_4k [] 3"},
      {"game", "game-program_4k_output-with-audio-3.Mp4", "program_4k program_4k [] 3"},
      {"game", "game-program_4k_output-with-audio-3.mP4", "program_4k program_4k [] 3"},
      {"game", "game-program_4k_output-with-audio-3.mp4 ", "no archive"},
      {"game", "game-program_4k_output-with-audio-3.mp4\n", "no archive"},
      {"game", "game-program_4k_output-with-audio-3.mp5", "no archive"},
      {"game", "game-program_4k_output-with-audio-3.mkv", "no archive"},
      {"game", "game-program_4k_output-with-audio-3", "no archive"},
      {"game", "game-program_4k_output-with-audio-3.mp4.hstream-archive.json", "no archive"},
      {"game", ".mp4", "no archive"},
      {"game", "mp4", "no archive"},
      {"game", "", "no archive"},
      // What is not the grammar.
      {"game", "game-tracking_output-partial.mp4", "no archive"},
      // A name has one route; a second one behind it, no route at all, and a point that is no point are none.
      {"game", "game-program_4k_outputprogram_8k_output-3.mp4", "no archive"},
      {"game", "game-tracking_outputstitched_output-3.mp4", "no archive"},
      {"game", "game-tracking_outputprogram_mobile_output.mp4", "no archive"},
      {"game", "game--3.mp4", "no archive"},
      {"game", "game-.mp4", "no archive"},
      {"game", "game--with-audio-3.mp4", "no archive"},
      {"game", "game---first-8.mp4", "no archive"},
      {"game", "game-_output-3.mp4", "no archive"},
      {"game", "game-tracking_output-3xmp4", "no archive"},
      {"game", "game-tracking_output-3mp4", "no archive"},
      {"game", "xmp4", "no archive"},
      {"game", "game-tracking_output-with-audio-.mp4", "no archive"},
      {"game", "game-tracking_output-with-audio--.mp4", "no archive"},
      {"game", "game-tracking_output-with-audio---3.mp4", "no archive"},
      {"game", "game-tracking_output-with-audio--a-b.mp4", "no archive"},
      {"game", "game-tracking_output-with-audio--a b-3.mp4", "no archive"},
      {"game", "game-tracking_output-with-audio-3-4.mp4", "no archive"},
      {"game", "game-tracking_output-with-audio-3x.mp4", "no archive"},
      {"game", "game-tracking_output-with-audio--first-8-1.mp4", "no archive"},
      {"game", "game-tracking_output-with-audio-with-audio-3.mp4", "no archive"},
      {"game", "game-tracking_output--with-audio-3.mp4", "no archive"},
      {"game", "game-tracking_outputs-3.mp4", "no archive"},
      {"game", "game-tracking-3.mp4", "no archive"},
      {"game", "game-program_output-3.mp4", "no archive"},
      {"game", "game-Tracking_output-3.mp4", "no archive"},
      {"game", "game-reel-program-3-1.mp4", "no archive"},
      {"game", "game_tracking_output-3.mp4", "no archive"},
      {"game", "gametracking_output-3.mp4", "no archive"},
      {"game", "-tracking_output-3.mp4", "no archive"},
      {"game", "tracking_output-3.mp4", "no archive"},
      // Another game's archive, and a game whose id is the beginning or the end of this one's.
      {"game", "other-game-tracking_output-with-audio-1.mp4", "no archive"},
      {"game", "game-b-tracking_output-with-audio-1.mp4", "no archive"},
      {"game-b", "game-b-tracking_output-with-audio-1.mp4", "tracking program [] 1"},
      {"game-b", "game-tracking_output-with-audio-1.mp4", "no archive"},
      {"Game", "game-tracking_output-with-audio-1.mp4", "no archive"},
      // A game id is free text: what a pattern would read as its own is read as it stands.
      {"ga[1]?x", "ga[1]?x-tracking_output-with-audio-1.mp4", "tracking program [] 1"},
      {"ga[1]?x", "ga1x-tracking_output-with-audio-1.mp4", "no archive"},
      {"ga[1]?x", "gax-tracking_output-with-audio-1.mp4", "no archive"},
      {"a.b", "a.b-tracking_output-1.mp4", "tracking program [] 1"},
      {"a.b", "axb-tracking_output-1.mp4", "no archive"},
      {"a+b (2)", "a+b (2)-tracking_output-1.mp4", "tracking program [] 1"},
      // Publication spells each run of slashes in a game id as one `_`.
      {"a/b", "a_b-tracking_output-with-audio-1.mp4", "tracking program [] 1"},
      {"a//b\\c", "a_b_c-tracking_output-with-audio-1.mp4", "tracking program [] 1"},
      {"a/\\/b", "a_b-tracking_output-with-audio-1.mp4", "tracking program [] 1"},
      {"a/b", "a/b-tracking_output-with-audio-1.mp4", "no archive"},
      {"a/b", "a__b-tracking_output-with-audio-1.mp4", "no archive"},
      // The blanks at the two ends of a game id are not part of it: those of ASCII and the separators of
      // Unicode, as the desktop has always trimmed an id. A blank inside it stays.
      {"game ", "game-tracking_output-with-audio-1.mp4", "tracking program [] 1"},
      {" \t\r\n\v\fgame\f\v\n\r\t ", "game-tracking_output-with-audio-1.mp4", "tracking program [] 1"},
      {"game\xc2\xa0", "game-tracking_output-with-audio-1.mp4", "tracking program [] 1"},
      {"\xc2\x85\xe1\x9a\x80\xe2\x80\x80\xe2\x80\x8agame\xe2\x80\xa8\xe2\x80\xa9\xe2\x80\xaf\xe2\x81\x9f\xe3\x80\x80",
       "game-tracking_output-with-audio-1.mp4",
       "tracking program [] 1"},
      // Blanks of two kinds at one end take two looks, whichever stands outermost.
      {" \tgame", "game-tracking_output-with-audio-1.mp4", "tracking program [] 1"},
      {"\t game", "game-tracking_output-with-audio-1.mp4", "tracking program [] 1"},
      {"game\t ", "game-tracking_output-with-audio-1.mp4", "tracking program [] 1"},
      {"game \t", "game-tracking_output-with-audio-1.mp4", "tracking program [] 1"},
      {"\xe3\x80\x80\tgame\t\xe3\x80\x80", "game-tracking_output-with-audio-1.mp4", "tracking program [] 1"},
      {"my game", "my game-tracking_output-with-audio-1.mp4", "tracking program [] 1"},
      {"my game", "mygame-tracking_output-with-audio-1.mp4", "no archive"},
      // A zero-width space is no separator and stays; so does a blank behind a slash that was replaced.
      {"game\xe2\x80\x8b", "game-tracking_output-with-audio-1.mp4", "no archive"},
      {"game\xe2\x80\x8b", "game\xe2\x80\x8b-tracking_output-with-audio-1.mp4", "tracking program [] 1"},
      {"a / b", "a _ b-tracking_output-1.mp4", "tracking program [] 1"},
      // An id of blanks alone, or none, names no game.
      {"", "-tracking_output-1.mp4", "no archive"},
      {" \t", "-tracking_output-1.mp4", "no archive"},
      {"\xc2\xa0", "-tracking_output-1.mp4", "no archive"},
  };
  for (const auto& row : rows)
    expect(
        Parsed(row[0], row[1]) == row[2],
        "The name " + row[1] + " of game [" + row[0] + "] must read as " + row[2] + ", not as " +
            Parsed(row[0], row[1]));
  // Each of the blanks by itself, before the id and after it.
  const std::vector<std::string> blanks = {
      "\t",           "\n",           "\v",           "\f",           "\r",           " ",
      "\xc2\x85",     "\xc2\xa0",     "\xe1\x9a\x80", "\xe2\x80\x80", "\xe2\x80\x81", "\xe2\x80\x82",
      "\xe2\x80\x83", "\xe2\x80\x84", "\xe2\x80\x85", "\xe2\x80\x86", "\xe2\x80\x87", "\xe2\x80\x88",
      "\xe2\x80\x89", "\xe2\x80\x8a", "\xe2\x80\xa8", "\xe2\x80\xa9", "\xe2\x80\xaf", "\xe2\x81\x9f",
      "\xe3\x80\x80",
  };
  for (size_t i = 0; i < blanks.size(); ++i)
    expect(
        Parsed(blanks[i] + "game", "game-tracking_output-1.mp4") == "tracking program [] 1" &&
            Parsed("game" + blanks[i], "game-tracking_output-1.mp4") == "tracking program [] 1" &&
            Parsed("ga" + blanks[i] + "me", "game-tracking_output-1.mp4") == "no archive",
        "The blank number " + std::to_string(i) + " is taken from an id's two ends and from nowhere else");
  // What stands next to a blank in the tables of characters is no blank: U+2010 after the spaces, U+00A1 after
  // the no-break space, U+3001 after the wide space.
  for (const std::string& near : std::vector<std::string>{"\xe2\x80\x90", "\xc2\xa1", "\xe3\x80\x81", "\xe2\x80\x8b"})
    expect(
        Parsed("game" + near, "game-tracking_output-1.mp4") == "no archive" &&
            Parsed(near + "game", "game-tracking_output-1.mp4") == "no archive",
        "What is no blank stays part of an id");
}

// What a sidecar gives, as one line; for a refusal its code and what it says.
std::string Sidecar(const fs::path& archive, const std::string& bytes) {
  Write(archive.string() + ".hstream-archive.json", bytes);
  const auto sidecar = ReadArchiveSidecar(archive);
  if (!sidecar.ok()) {
    std::string message(sidecar.status().message());
    const std::string path = archive.string() + ".hstream-archive.json";
    if (const size_t at = message.find(path); at != std::string::npos)
      message.replace(at, path.size(), "PATH");
    return std::string(absl::StatusCodeToString(sidecar.status().code())) + ": " + message;
  }
  const auto number = [](const auto& value) { return value ? std::to_string(*value) : std::string("-"); };
  return std::to_string(sidecar->start_time_ms) + " " + number(sidecar->duration_ms) + " " + number(sidecar->width) +
      "x" + number(sidecar->height) + " [" + sidecar->game_id.value_or("-") + "] [" + sidecar->kind.value_or("-") + "]";
}

void Sidecars(const fs::path& root) {
  const fs::path archive = root / "game-program_4k_output-with-audio-1.mp4";
  const std::string no_start = "INVALID_ARGUMENT: Archive sidecar at PATH has no usable start time";
  const std::string other_schema = "INVALID_ARGUMENT: Unsupported archive sidecar schema at PATH";
  const auto invalid = [](const std::string& why) {
    return "INVALID_ARGUMENT: Invalid archive sidecar at PATH: " + why;
  };
  const std::vector<std::pair<std::string, std::string>> rows = {
      // As publication and the desktop write one.
      {"{\n    \"duration_ms\": 3662000,\n    \"game_id\": \"game\",\n    \"kind\": \"program_4k\",\n    \"schema\": 1,\n"
       "    \"start_time\": \"00:02:51\",\n    \"start_time_ms\": 171000\n}\n",
       "171000 3662000 -x- [game] [program_4k]"},
      {"{\"schema\":1,\"game_id\":\"game\",\"kind\":\"program-4k\",\"start_time_ms\":372000}\n",
       "372000 - -x- [game] [program-4k]"},
      {"{\"schema\": 1, \"start_time_ms\": 596000, \"duration_ms\": 172757, \"width\": 3840, \"height\": 2160}",
       "596000 172757 3840x2160 [-] [-]"},
      {"{\"schema\": 1, \"start_time_ms\": 0}", "0 - -x- [-] [-]"},
      // A whole number written as a real is that number; the schema too.
      {"{\"schema\": 1, \"start_time_ms\": 350000.0}", "350000 - -x- [-] [-]"},
      {"{\"schema\": 1, \"start_time_ms\": 3.5e5}", "350000 - -x- [-] [-]"},
      {"{\"schema\": 1.0, \"start_time_ms\": 5, \"duration_ms\": 2.0e3, \"width\": 1.92e3, \"height\": 1080.0}",
       "5 2000 1920x1080 [-] [-]"},
      {"{\"schema\": 1e0, \"start_time_ms\": -0.0}", "0 - -x- [-] [-]"},
      {"{\"schema\": 1, \"start_time_ms\": 1e15}", "1000000000000000 - -x- [-] [-]"},
      {"{\"schema\": 1, \"start_time_ms\": 1000000000000000}", "1000000000000000 - -x- [-] [-]"},
      // A start that is no whole number from 0 to 1e15 is no start.
      {"{\"schema\": 1, \"start_time_ms\": 350000.5}", no_start},
      {"{\"schema\": 1, \"start_time_ms\": -1}", no_start},
      {"{\"schema\": 1, \"start_time_ms\": -0.5}", no_start},
      {"{\"schema\": 1, \"start_time_ms\": 1000000000000001}", no_start},
      {"{\"schema\": 1, \"start_time_ms\": 1.0000000000000002e15}", no_start},
      {"{\"schema\": 1, \"start_time_ms\": \"5\"}", no_start},
      {"{\"schema\": 1, \"start_time_ms\": null}", no_start},
      {"{\"schema\": 1, \"start_time_ms\": true}", no_start},
      {"{\"schema\": 1, \"start_time_ms\": [5]}", no_start},
      {"{\"schema\": 1, \"start_time_ms\": {\"ms\": 5}}", no_start},
      {"{\"schema\": 1}", no_start},
      {"{\"schema\": 1, \"start_time\": \"00:00:05\"}", no_start},
      // Another schema, or none, is refused before the start is looked at.
      {"{\"schema\": 2, \"start_time_ms\": 1}", other_schema},
      {"{\"schema\": 0, \"start_time_ms\": 1}", other_schema},
      {"{\"schema\": 1.5, \"start_time_ms\": 1}", other_schema},
      {"{\"schema\": \"1\", \"start_time_ms\": 1}", other_schema},
      {"{\"schema\": true, \"start_time_ms\": 1}", other_schema},
      {"{\"schema\": [1], \"start_time_ms\": 1}", other_schema},
      {"{\"start_time_ms\": 1}", other_schema},
      {"{}", other_schema},
      // An optional member that is not what it should be is left out, and the start stands.
      {"{\"schema\": 1, \"start_time_ms\": 5, \"duration_ms\": -1, \"width\": 3840.5, \"height\": -2}",
       "5 - -x- [-] [-]"},
      {"{\"schema\": 1, \"start_time_ms\": 5, \"duration_ms\": 1e16, \"width\": 2147483648, \"height\": 2147483647}",
       "5 - -x2147483647 [-] [-]"},
      {"{\"schema\": 1, \"start_time_ms\": 5, \"duration_ms\": \"7\", \"width\": \"8\", \"game_id\": 9, \"kind\": null}",
       "5 - -x- [-] [-]"},
      {"{\"schema\": 1, \"start_time_ms\": 5, \"game_id\": \"\", \"kind\": \"\"}", "5 - -x- [] []"},
      // A byte order mark is passed over, and of a member named twice the last value counts.
      {"\xef\xbb\xbf{\"schema\": 1, \"start_time_ms\": 5}", "5 - -x- [-] [-]"},
      {"{\"schema\": 1, \"start_time_ms\": 5, \"start_time_ms\": 7}", "7 - -x- [-] [-]"},
      {"{\"schema\": 2, \"schema\": 1, \"start_time_ms\": 7}", "7 - -x- [-] [-]"},
      {"{\"schema\": 1, \"schema\": 2, \"start_time_ms\": 7}", other_schema},
      // What is not JSON gives no start, whichever JSON library is installed: 1.8 of the one in use reads each
      // of the first five as a start.
      {"{\"schema\": 1, \"start_time_ms\": 010}", invalid("byte 32: a number does not begin with a zero")},
      {"{\"schema\": 1, \"start_time_ms\": 0x10}", invalid("byte 33: an object needs a comma or its end here")},
      {"{'schema': 1, 'start_time_ms': 5}", invalid("byte 2: an object needs a member's name here")},
      {"{\"schema\": 1, \"start_time_ms\": 5}{}", invalid("byte 34: something follows the value")},
      {"{\"schema\": 1, /* five */ \"start_time_ms\": 5}", invalid("byte 15: an object needs a member's name here")},
      {"{\"schema\": 1, \"start_time_ms\": 5.}", invalid("byte 34: a number needs a digit after its point")},
      {"{\"schema\": 1, \"start_time_ms\": 5", invalid("byte 33: the text ends inside an object")},
      {"", invalid("byte 1: the text ends where a value is expected")},
      {"\xef\xbb\xbf", invalid("byte 1: the text ends where a value is expected")},
      {"schema: 1\nstart_time_ms: 5\n", invalid("byte 1: a value is expected here")},
      {"{\"schema\": 1, \"start_time_ms\": 5, \"duration_ms\": 99999999999999999999}",
       invalid("byte 50: a whole number does not fit 64 bits")},
      // JSON that is no object.
      {"[{\"schema\": 1, \"start_time_ms\": 5}]", invalid("it is not an object")},
      {"5", invalid("it is not an object")},
      {"null", invalid("it is not an object")},
      // More than a megabyte is no sidecar, even where it would read as one.
      {"{\"schema\": 1, \"start_time_ms\": 5}" + std::string(size_t{1} << 20, ' '),
       invalid("it is larger than a sidecar")},
      {"{\"schema\": 1, \"start_time_ms\": 5}" + std::string((size_t{1} << 20) - 33, ' '), "5 - -x- [-] [-]"},
  };
  for (const auto& [bytes, said] : rows)
    expect(
        Sidecar(archive, bytes) == said,
        "The sidecar " + bytes.substr(0, 80) + " must give " + said + ", not " + Sidecar(archive, bytes));

  // What a sidecar says of its text holds nothing of the text.
  const std::string named = Sidecar(archive, "{\"schema\": 1, \"start_time_ms\": SOMEBODY}");
  expect(named == invalid("byte 32: a value is expected here"), "A refusal names a byte and not the text: " + named);

  // No sidecar is not the same as one that cannot be read.
  const auto none = ReadArchiveSidecar(root / "game-stitched_output.mp4");
  expect(
      absl::IsNotFound(none.status()) &&
          none.status().message() ==
              "No archive sidecar at " + (root / "game-stitched_output.mp4.hstream-archive.json").string(),
      "An archive without a sidecar must say so: " + none.status().ToString());
  Write(root / "a-file", "a file where a directory would be");
  const auto below = ReadArchiveSidecar(root / "a-file" / "below.mp4");
  expect(
      absl::IsNotFound(below.status()) &&
          below.status().message() ==
              "No archive sidecar at " + (root / "a-file" / "below.mp4.hstream-archive.json").string(),
      "A sidecar below a file is no sidecar: " + below.status().ToString());
  // A sidecar that may not be opened is there and cannot be read. (Whoever may open anything is not asked.)
  if (::geteuid() != 0) {
    Write(root / "closed.mp4.hstream-archive.json", "{\"schema\": 1, \"start_time_ms\": 42}");
    ::chmod((root / "closed.mp4.hstream-archive.json").c_str(), 0);
    const auto closed = ReadArchiveSidecar(root / "closed.mp4");
    ::chmod((root / "closed.mp4.hstream-archive.json").c_str(), 0600);
    expect(
        absl::IsUnknown(closed.status()) &&
            closed.status().message() ==
                "Could not read " + (root / "closed.mp4.hstream-archive.json").string() + ": Permission denied",
        "A sidecar that may not be opened cannot be read: " + closed.status().ToString());
  }
  fs::create_symlink(root / "nowhere", root / "dangling.mp4.hstream-archive.json");
  expect(absl::IsNotFound(ReadArchiveSidecar(root / "dangling.mp4").status()), "A link to nowhere is no sidecar");
  fs::create_directory(root / "directory.mp4.hstream-archive.json");
  const auto directory = ReadArchiveSidecar(root / "directory.mp4");
  expect(
      absl::IsUnknown(directory.status()) &&
          directory.status().message() ==
              "Could not read " + (root / "directory.mp4.hstream-archive.json").string() + ": it is not a file",
      "A directory in a sidecar's place cannot be read: " + directory.status().ToString());
  // A sidecar reached through a link is read, as it has always been.
  Write(root / "elsewhere.json", "{\"schema\": 1, \"start_time_ms\": 42}");
  fs::create_symlink(root / "elsewhere.json", root / "linked.mp4.hstream-archive.json");
  const auto linked = ReadArchiveSidecar(root / "linked.mp4");
  expect(linked.ok() && linked->start_time_ms == 42, "A sidecar behind a link must be read");
  expect(
      ArchiveSidecarName("game-stitched_output-1.mp4") == "game-stitched_output-1.mp4.hstream-archive.json",
      "The sidecar stands beside the archive under a predictable name");
}

void Discovery(const fs::path& root) {
  const fs::path game = root / "game";
  // What is discovered, and what is not: another game, a name outside the grammar, an empty file, a link, a
  // directory, a hidden file, and an archive whose reservation still stands.
  Write(game / "game-a-tracking_output-with-audio-1.mp4", "a");
  Write(game / "game-a-program_8k_output-with-audio-2.mp4", "ab");
  Write(game / "game-a-program_4k_output-with-audio-1.mp4", "abc");
  Write(game / "game-a-program_mobile_output-with-audio-1.mp4", "abcd");
  Write(game / "game-a-stitched_output.mp4", "abcde");
  Write(game / "game-a-tracking_output-with-audio-9.mp4", "a");
  Write(game / "_hockeymon/game-a-tracking_output-with-audio-9.mp4.hstream-pin", "pinned");
  Write(game / "game-a-tracking_output-with-audio-8.mp4", "");
  Write(game / "game-a-tracking_output-partial.mp4", "a");
  Write(game / "other-game-tracking_output-with-audio-1.mp4", "a");
  fs::create_symlink(
      game / "game-a-tracking_output-with-audio-1.mp4", game / "game-a-tracking_output-with-audio-7.mp4");
  fs::create_directory(game / "game-a-tracking_output-with-audio-6.mp4");
  Write(
      game / "game-a-program_4k_output-with-audio-1.mp4.hstream-archive.json",
      "{\"schema\": 1, \"start_time_ms\": 596000, \"duration_ms\": 172757, \"width\": 3840, \"height\": 2160, "
      "\"game_id\": \"another\", \"kind\": \"program-4k\"}");
  Write(game / "game-a-stitched_output.mp4.hstream-archive.json", "{\"schema\": 2, \"start_time_ms\": 1}");
  const auto list = [&](const std::string& id) {
    std::vector<std::string> lines;
    for (const auto& archive : DiscoverPublishedArchives(game, id))
      lines.push_back(
          archive.name + " " + archive.route + " " + archive.kind + " [" + archive.label + "] " +
          std::to_string(archive.generation) + " " + std::to_string(archive.size) + " " +
          (archive.start_time_ms ? std::to_string(*archive.start_time_ms) : std::string("-")) + " " +
          std::to_string(archive.duration_ms) + " " + std::to_string(archive.width) + "x" +
          std::to_string(archive.height) + " [" + archive.sidecar_game_id + "] [" + archive.sidecar_kind + "]");
    return lines;
  };
  const std::vector<std::string> expected = {
      "game-a-program_8k_output-with-audio-2.mp4 program_8k program [] 2 2 - -1 0x0 [] []",
      "game-a-tracking_output-with-audio-1.mp4 tracking program [] 1 1 - -1 0x0 [] []",
      "game-a-program_4k_output-with-audio-1.mp4 program_4k program_4k [] 1 3 596000 172757 3840x2160 [another] "
      "[program-4k]",
      "game-a-program_mobile_output-with-audio-1.mp4 program_mobile program_mobile [] 1 4 - -1 0x0 [] []",
      "game-a-stitched_output.mp4 stitched stitched [] 0 5 - -1 0x0 [] []",
  };
  expect(list("game-a") == expected, "The game's archives must be discovered best first: " + Shown(list("game-a")));
  expect(list(" game-a\t") == expected, "A game id is trimmed before it is matched");
  expect(
      list("other-game").size() == 1 && list("game").empty() && list("missing").empty(),
      "Each game has its own archives");
  expect(list("").empty() && list(" ").empty(), "No game id finds nothing");
  expect(DiscoverPublishedArchives("", "game-a").empty(), "No directory finds nothing");
  expect(DiscoverPublishedArchives(root / "absent", "game-a").empty(), "A directory that is not there finds nothing");
  expect(
      DiscoverPublishedArchives(game / "game-a-stitched_output.mp4", "game-a").empty(),
      "A file in the directory's place finds nothing");

  // The H.264 copy comes before the panorama whatever their numbers: fidelity first, then the number. And a
  // sidecar that states a start and nothing else gives a start and nothing else.
  const fs::path by_fidelity = root / "by-fidelity";
  Write(by_fidelity / "game-a-stitched_output-with-audio-9.mp4", "a");
  Write(by_fidelity / "game-a-program_mobile_output-with-audio-1.mp4", "a");
  Write(by_fidelity / "game-a-program_4k_output-with-audio-2.mp4", "a");
  Write(by_fidelity / "game-a-program_4k_output-with-audio-12.mp4", "a");
  Write(by_fidelity / "game-a-tracking_output-with-audio-3.mp4", "a");
  Write(by_fidelity / "game-a-program_8k_output-with-audio-3.mp4", "a");
  Write(
      by_fidelity / "game-a-stitched_output-with-audio-9.mp4.hstream-archive.json",
      "{\"schema\": 1, \"start_time_ms\": 7}");
  std::string fidelity;
  for (const auto& archive : DiscoverPublishedArchives(by_fidelity, "game-a"))
    fidelity += archive.route + "-" + std::to_string(archive.generation) + " ";
  expect(
      fidelity == "program_8k-3 tracking-3 program_4k-12 program_4k-2 program_mobile-1 stitched-9 ",
      "Archives stand by fidelity, then by number, then by name: " + fidelity);
  const auto bare = DiscoverPublishedArchives(by_fidelity, "game-a").back();
  expect(
      bare.start_time_ms == 7 && bare.duration_ms == -1 && bare.width == 0 && bare.height == 0 &&
          bare.sidecar_game_id.empty() && bare.sidecar_kind.empty(),
      "A sidecar that states a start alone gives nothing else");

  // The reservation counts whatever it is: a file, a directory, a link to nowhere. Once it is gone the archive
  // is there.
  fs::remove(game / "_hockeymon/game-a-tracking_output-with-audio-9.mp4.hstream-pin");
  expect(
      list("game-a").size() == 6 && list("game-a")[0].rfind("game-a-tracking_output-with-audio-9.mp4 ", 0) == 0,
      "An archive whose reservation is gone must be discovered, and first by its number");
  fs::create_symlink(root / "nowhere", game / "_hockeymon/game-a-tracking_output-with-audio-9.mp4.hstream-pin");
  expect(list("game-a") == expected, "A reservation that is a link to nowhere still stands");
  fs::remove(game / "_hockeymon/game-a-tracking_output-with-audio-9.mp4.hstream-pin");
  fs::create_directory(game / "_hockeymon/game-a-tracking_output-with-audio-9.mp4.hstream-pin");
  expect(list("game-a") == expected, "A reservation that is a directory still stands");

  // Within a kind the highest number is first, whatever the labels; archives that rank alike stand by name,
  // capitals before small letters.
  const fs::path ranked = root / "ranked";
  for (const char* name :
       {"g-program_8k_output-with-audio--first-8.mp4",
        "g-program_8k_output-with-audio--trial_2-10.mp4",
        "g-program_8k_output-with-audio-9.mp4",
        "g-tracking_output-with-audio-9.mp4",
        "g-tracking_output-with-audio-9.MP4",
        "g-stitched_output-with-audio-11.mp4",
        "g-program_mobile_output-with-audio-12.mp4",
        "g-program_4k_output-with-audio-2.mp4",
        "g-program_4k_output-with-audio--z-2.mp4",
        ".g-program_8k_output-with-audio-13.mp4"})
    Write(ranked / name, "video");
  std::vector<std::string> order;
  for (const auto& archive : DiscoverPublishedArchives(ranked, "g"))
    order.push_back(archive.name);
  expect(
      order ==
          std::vector<std::string>{
              "g-program_8k_output-with-audio--trial_2-10.mp4",
              "g-program_8k_output-with-audio-9.mp4",
              "g-tracking_output-with-audio-9.MP4",
              "g-tracking_output-with-audio-9.mp4",
              "g-program_8k_output-with-audio--first-8.mp4",
              "g-program_4k_output-with-audio--z-2.mp4",
              "g-program_4k_output-with-audio-2.mp4",
              "g-program_mobile_output-with-audio-12.mp4",
              "g-stitched_output-with-audio-11.mp4"},
      "Archives must stand by kind, then by number, then by name: " + Shown(order));
  // A hidden game's archives are hidden files, which a listing of the directory leaves out.
  expect(DiscoverPublishedArchives(ranked, ".g").empty(), "A hidden file is not listed");
}

void Pairing() {
  const auto names = [](const std::string& game, const std::string& archive) {
    return Shown(TelemetryDatabaseNamesFor(game, archive)) + " | " + ExpectedTelemetryDatabaseName(game, archive);
  };
  const std::vector<std::vector<std::string>> rows = {
      // An archive's number names its run's database: the game's own name first, then the two older stems.
      {"game",
       "game-tracking_output-with-audio-7.mp4",
       "game_telemetry-7.db, hstream_telemetry-7.db, hm_telemetry-7.db | game_telemetry-7.db"},
      {"game",
       "game-stitched_output-with-audio-8.mp4",
       "game_telemetry-8.db, hstream_telemetry-8.db, hm_telemetry-8.db | game_telemetry-8.db"},
      // A number written with zeros before it: the name as written, then the name by the number.
      {"game",
       "game-tracking_output-with-audio-0007.mp4",
       "game_telemetry-0007.db, game_telemetry-7.db, hstream_telemetry-0007.db, hm_telemetry-0007.db | "
       "game_telemetry-7.db"},
      {"game",
       "game-tracking_output-with-audio-0.mp4",
       "game_telemetry-0.db, hstream_telemetry-0.db, hm_telemetry-0.db | game_telemetry-0.db"},
      // Without a number: an older stem's unnumbered database, or the game's number zero; nothing to expect.
      {"game", "game-tracking_output-with-audio.mp4", "hstream_telemetry.db, hm_telemetry.db, game_telemetry-0.db | "},
      // With a label: the labelled names first, then the same without the label.
      {"game",
       "game-program_8k_output-with-audio--lookahead-9.mp4",
       "game_telemetry--lookahead-9.db, hstream_telemetry--lookahead-9.db, hm_telemetry--lookahead-9.db, "
       "game_telemetry-9.db, hstream_telemetry-9.db, hm_telemetry-9.db | game_telemetry--lookahead-9.db"},
      {"game",
       "game-stitched_output--trial_2-012.mp4",
       "game_telemetry--trial_2-012.db, game_telemetry--trial_2-12.db, hstream_telemetry--trial_2-012.db, "
       "hm_telemetry--trial_2-012.db, game_telemetry-012.db, game_telemetry-12.db, hstream_telemetry-012.db, "
       "hm_telemetry-012.db | game_telemetry--trial_2-12.db"},
      // A label is read only at its place in a name of this game. A label without a number is none.
      {"game",
       "game-program_8k_output-with-audio--lookahead.mp4",
       "hstream_telemetry.db, hm_telemetry.db, game_telemetry-0.db | "},
      {"game",
       "other-program_8k_output-with-audio--lookahead-9.mp4",
       "game_telemetry-9.db, hstream_telemetry-9.db, hm_telemetry-9.db | game_telemetry-9.db"},
      {"a--b",
       "a--b-tracking_output-with-audio-3.mp4",
       "a--b_telemetry-3.db, hstream_telemetry-3.db, hm_telemetry-3.db | a--b_telemetry-3.db"},
      {"a--b",
       "a--b-tracking_output-with-audio--c-3.mp4",
       "a--b_telemetry--c-3.db, hstream_telemetry--c-3.db, hm_telemetry--c-3.db, a--b_telemetry-3.db, "
       "hstream_telemetry-3.db, hm_telemetry-3.db | a--b_telemetry--c-3.db"},
      // A name of digits alone has no hyphen before its number: it has none.
      {"game", "123.mp4", "hstream_telemetry.db, hm_telemetry.db, game_telemetry-0.db | "},
      {"game", "123", "hstream_telemetry.db, hm_telemetry.db, game_telemetry-0.db | "},
      // Any name that ends in a number is paired by that number, a file that is no archive included; the
      // extension is whatever stands after the name's last point.
      {"game",
       "game-reel-program-3-1.mp4",
       "game_telemetry-1.db, hstream_telemetry-1.db, hm_telemetry-1.db | game_telemetry-1.db"},
      {"game",
       "game-tracking_output-with-audio-7.MP4",
       "game_telemetry-7.db, hstream_telemetry-7.db, hm_telemetry-7.db | game_telemetry-7.db"},
      {"game",
       "game-tracking_output-with-audio-7",
       "game_telemetry-7.db, hstream_telemetry-7.db, hm_telemetry-7.db | game_telemetry-7.db"},
      {"game",
       "game-tracking_output-with-audio-7.tar.gz",
       "hstream_telemetry.db, hm_telemetry.db, game_telemetry-0.db | "},
      {"game", ".mp4", "hstream_telemetry.db, hm_telemetry.db, game_telemetry-0.db | "},
      {"game", "", "hstream_telemetry.db, hm_telemetry.db, game_telemetry-0.db | "},
      // The largest number 64 bits hold, and one more.
      {"game",
       "game-tracking_output-18446744073709551615.mp4",
       "game_telemetry-18446744073709551615.db, hstream_telemetry-18446744073709551615.db, "
       "hm_telemetry-18446744073709551615.db | game_telemetry-18446744073709551615.db"},
      {"game", "game-tracking_output-18446744073709551616.mp4", " | "},
      // The database's name takes the game id as it is, with its slashes replaced; the label is looked for
      // under the id without the blanks at its ends.
      {"a/b",
       "a_b-tracking_output-with-audio--x-2.mp4",
       "a_b_telemetry--x-2.db, hstream_telemetry--x-2.db, hm_telemetry--x-2.db, a_b_telemetry-2.db, "
       "hstream_telemetry-2.db, hm_telemetry-2.db | a_b_telemetry--x-2.db"},
      {"game ",
       "game-tracking_output-with-audio--x-2.mp4",
       "game _telemetry--x-2.db, hstream_telemetry--x-2.db, hm_telemetry--x-2.db, game _telemetry-2.db, "
       "hstream_telemetry-2.db, hm_telemetry-2.db | game _telemetry--x-2.db"},
      // No game, no name.
      {"", "game-tracking_output-with-audio-7.mp4", " | "},
      {std::string("ga\0me", 5), "game-tracking_output-with-audio-7.mp4", " | "},
  };
  for (const auto& row : rows)
    expect(
        names(row[0], row[1]) == row[2],
        "The archive " + row[1] + " of game [" + row[0] + "] must pair with " + row[2] + ", not with " +
            names(row[0], row[1]));
}

// How many descriptors this process holds open, the one that counts them included.
size_t Descriptors() {
  size_t count = 0;
  for (const auto& entry : fs::directory_iterator("/proc/self/fd")) {
    (void)entry;
    ++count;
  }
  return count;
}
} // namespace

int main() {
  // A read that does not end ends the test: the whole of it takes a tenth of a second.
  ::alarm(60);
  const fs::path root = Scratch();
  // What reads a sidecar or lists a directory gives back the descriptor it opened.
  const size_t open = Descriptors();
  Names();
  Sidecars(root);
  Discovery(root);
  Pairing();
  expect(
      Descriptors() == open,
      "No descriptor must stay open: " + std::to_string(Descriptors()) + " are, " + std::to_string(open) + " were");
  fs::remove_all(root);
  return ok ? 0 : 1;
}
